#include "vita_yield_thread.h"
#include "test_api.h"

#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>

#ifndef VYR_CAP_TEST

#define OWNER_COUNT 8
#define OWNER_YIELDS 500

typedef struct OwnerResult {
    int identity;
    int result;
    int cleanup;
    int had_relay;
} OwnerResult;

static void *owner_main(void *argument)
{
    OwnerResult *owner = argument;
    test_set_identity(owner->identity);
    assert(vitaYieldThreadHasRelay() == 0);
    for (int i = 0; i < OWNER_YIELDS && owner->result == 0; ++i)
        owner->result = vitaYieldThread();
    owner->had_relay = vitaYieldThreadHasRelay();
    owner->cleanup = vitaYieldThreadCleanup();
    assert(vitaYieldThreadHasRelay() == 0);
    return NULL;
}

static int nested_yield(void *context)
{
    (void)context;
    VitaYieldDisposition disposition = VYR_COMPLETED;
    int result = vitaYieldThreadEx(&disposition);
    assert(disposition == VYR_NOT_STARTED);
    return result;
}

static void test_one_thread(void)
{
    assert(vitaYieldThreadLiveCount() == 0);
    assert(vitaYieldThreadHasRelay() == 0);
    assert(vitaYieldThread() == 0);
    assert(vitaYieldThreadHasRelay() == 1);
    assert(vitaYieldThreadLiveCount() == 1);
    int id_calls = test_operation_count(TEST_ID, 0);
    unsigned tls_calls = test_tls_addr_calls();
    assert(vitaYieldThread() == 0);
    assert(test_operation_count(TEST_ID, 0) - id_calls == 0);
    assert(test_tls_addr_calls() - tls_calls == 1);
    assert(vitaYieldThreadCleanup() == 0);
    assert(vitaYieldThreadHasRelay() == 0);
    assert(vitaYieldThreadLiveCount() == 0);
}

static void test_tls_lookup_failure(void)
{
    VitaYieldDisposition disposition = VYR_COMPLETED;
    test_fail_operation(TEST_TLS, 0, 1);
    assert(vitaYieldThreadEx(&disposition) == VYR_THREAD_STORAGE);
    assert(disposition == VYR_NOT_STARTED);
    assert(vitaYieldThreadHasRelay() == 0);
    assert(test_failure_consumed(TEST_TLS, 0));
    test_clear_operation_failures();
}

static void test_recursion_guard(void)
{
    test_set_owner_lock_hook(nested_yield, NULL);
    assert(vitaYieldThread() == 0);
    assert(test_owner_lock_hook_result() == VYR_PROTOCOL);
    assert(vitaYieldThreadCleanup() == 0);
}

static void test_disposition_policy(void)
{
    VitaYieldDisposition disposition = VYR_NOT_STARTED;

    assert(vitaYieldThread() == 0);
    test_fail_operation(TEST_UNLOCK, 0, 1);
    assert(vitaYieldThreadEx(&disposition) == 0);
    assert(disposition == VYR_COMPLETED);
    test_clear_operation_failures();
    assert(vitaYieldThread() == 0);
    assert(vitaYieldThreadCleanup() == 0);

    assert(vitaYieldThread() == 0);
    test_fail_owner_wait(1);
    disposition = VYR_NOT_STARTED;
    assert(vitaYieldThreadEx(&disposition) == -9000);
    assert(disposition == VYR_INDETERMINATE);
    assert(vitaYieldThread() == 0);
    assert(vitaYieldThreadCleanup() == 0);

    assert(vitaYieldThread() == 0);
    test_set_priority(161);
    disposition = VYR_COMPLETED;
    assert(vitaYieldThreadEx(&disposition) == VYR_CONFIGURATION);
    assert(disposition == VYR_NOT_STARTED);
    test_set_priority(160);
    assert(vitaYieldThread() == 0);
    assert(vitaYieldThreadCleanup() == 0);
}

static void test_parallel_owners(void)
{
    pthread_t threads[OWNER_COUNT];
    OwnerResult owners[OWNER_COUNT] = {0};
    for (int i = 0; i < OWNER_COUNT; ++i) {
        owners[i].identity = 10000 + i;
        assert(!pthread_create(&threads[i], NULL, owner_main, &owners[i]));
    }
    for (int i = 0; i < OWNER_COUNT; ++i) {
        assert(!pthread_join(threads[i], NULL));
        assert(owners[i].result == 0);
        assert(owners[i].cleanup == 0);
        assert(owners[i].had_relay == 1);
    }
    assert(vitaYieldThreadLiveCount() == 0);
    assert(test_live_objects() == 0);
}

typedef struct ReuseCase {
    int first_identity;
    int second_identity;
    int affinity;
    int first_result;
    int second_result;
    int retry_result;
    int cleanup;
} ReuseCase;

static void *abandon_relay(void *argument)
{
    ReuseCase *reuse = argument;
    test_set_identity(reuse->first_identity);
    test_set_affinity(reuse->affinity);
    test_set_tls_token((uintptr_t)reuse);
    reuse->first_result = vitaYieldThread();
    return NULL;
}

static void *reuse_relay(void *argument)
{
    ReuseCase *reuse = argument;
    test_set_identity(reuse->second_identity);
    test_set_affinity(reuse->affinity);
    test_set_tls_token((uintptr_t)reuse);
    reuse->second_result = vitaYieldThread();
    if (reuse->second_result == VYR_CONFIGURATION)
        reuse->retry_result = vitaYieldThread();
    reuse->cleanup = vitaYieldThreadCleanup();
    return NULL;
}

static void test_reused_thread_id_adopts_or_rebuilds(void)
{
    pthread_t thread;
    ReuseCase same = {
        .first_identity = 30000,
        .second_identity = 30002,
        .affinity = SCE_KERNEL_CPU_MASK_USER_0,
    };
    assert(!pthread_create(&thread, NULL, abandon_relay, &same));
    assert(!pthread_join(thread, NULL));
    assert(same.first_result == 0);
    assert(vitaYieldThreadLiveCount() == 1);
    assert(!pthread_create(&thread, NULL, reuse_relay, &same));
    assert(!pthread_join(thread, NULL));
    assert(same.second_result == 0);
    assert(same.cleanup == 0);
    assert(vitaYieldThreadLiveCount() == 0);

    ReuseCase changed = {
        .first_identity = 30001,
        .second_identity = 30003,
        .affinity = SCE_KERNEL_CPU_MASK_USER_0,
    };
    assert(!pthread_create(&thread, NULL, abandon_relay, &changed));
    assert(!pthread_join(thread, NULL));
    assert(changed.first_result == 0);
    changed.affinity = SCE_KERNEL_CPU_MASK_USER_1;
    assert(!pthread_create(&thread, NULL, reuse_relay, &changed));
    assert(!pthread_join(thread, NULL));
    assert(changed.second_result == VYR_CONFIGURATION);
    assert(changed.retry_result == 0);
    assert(changed.cleanup == 0);
    assert(vitaYieldThreadLiveCount() == 0);
    assert(test_live_objects() == 0);
}

#endif

#ifdef VYR_CAP_TEST
static pthread_mutex_t cap_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cap_condition = PTHREAD_COND_INITIALIZER;
static int cap_ready;
static int cap_release;

static void *cap_owner_main(void *argument)
{
    int identity = (int)(intptr_t)argument;
    test_set_identity(identity);
    assert(vitaYieldThread() == 0);
    assert(!pthread_mutex_lock(&cap_mutex));
    ++cap_ready;
    assert(!pthread_cond_broadcast(&cap_condition));
    while (!cap_release)
        assert(!pthread_cond_wait(&cap_condition, &cap_mutex));
    assert(!pthread_mutex_unlock(&cap_mutex));
    assert(vitaYieldThreadCleanup() == 0);
    return NULL;
}

static void test_live_cap(void)
{
    pthread_t first, second;
    assert(!pthread_create(&first, NULL, cap_owner_main, (void *)(intptr_t)20001));
    assert(!pthread_create(&second, NULL, cap_owner_main, (void *)(intptr_t)20002));
    assert(!pthread_mutex_lock(&cap_mutex));
    while (cap_ready != 2)
        assert(!pthread_cond_wait(&cap_condition, &cap_mutex));
    assert(!pthread_mutex_unlock(&cap_mutex));

    assert(vitaYieldThreadLiveCount() == 2);
    VitaYieldDisposition disposition = VYR_COMPLETED;
    assert(vitaYieldThreadEx(&disposition) == VYR_THREAD_STORAGE);
    assert(disposition == VYR_NOT_STARTED);
    assert(vitaYieldThreadHasRelay() == 0);

    assert(!pthread_mutex_lock(&cap_mutex));
    cap_release = 1;
    assert(!pthread_cond_broadcast(&cap_condition));
    assert(!pthread_mutex_unlock(&cap_mutex));
    assert(!pthread_join(first, NULL));
    assert(!pthread_join(second, NULL));
    assert(vitaYieldThreadLiveCount() == 0);
    assert(test_live_objects() == 0);
}
#endif

int main(void)
{
    test_set_identity(1);
#ifdef VYR_CAP_TEST
    test_live_cap();
    puts("Thread API cap PASS");
#else
    test_one_thread();
    test_tls_lookup_failure();
    test_recursion_guard();
    test_disposition_policy();
    test_parallel_owners();
    test_reused_thread_id_adopts_or_rebuilds();
    puts("Thread API PASS");
#endif
    return 0;
}
