#include "vita_yield_relay.h"
#include "test_api.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>

static void *wrong_owner(void *arg)
{
    VitaYieldRelay *relay = arg;
    test_set_identity(8000);
    assert(vitaYieldRelayYield(relay) == VYR_OWNER);
    assert(vitaYieldRelayDestroy(&relay) == VYR_OWNER && relay == arg);
    return NULL;
}

static void *parallel_owner(void *arg)
{
    test_set_identity(10000 + (int)(intptr_t)arg);
    VitaYieldRelay *relay = NULL;
    assert(vitaYieldRelayCreate(&relay) == 0);
    for (int i = 0; i < 500; ++i) assert(vitaYieldRelayYield(relay) == 0);
    assert(vitaYieldRelayDestroy(&relay) == 0 && !relay);
    return NULL;
}

static void disposition_contract(void)
{
    VitaYieldRelay *relay = NULL;
    VitaYieldDisposition disposition = VYR_NOT_STARTED;

    assert(vitaYieldRelayCreate(&relay) == 0);
    assert(vitaYieldRelayYieldEx(relay, &disposition) == 0);
    assert(disposition == VYR_COMPLETED);
    assert(vitaYieldRelayDestroy(&relay) == 0 && !relay);

    assert(vitaYieldRelayCreate(&relay) == 0);
    disposition = VYR_COMPLETED;
    test_fail_operation(TEST_LOCK, 0, 1);
    assert(vitaYieldRelayYieldEx(relay, &disposition) == -9000);
    assert(disposition == VYR_NOT_STARTED);
    test_clear_operation_failures();
    assert(vitaYieldRelayDestroy(&relay) == 0 && !relay);

    assert(vitaYieldRelayCreate(&relay) == 0);
    disposition = VYR_COMPLETED;
    test_fail_operation(TEST_SIGNAL, 0, 1);
    assert(vitaYieldRelayYieldEx(relay, &disposition) == -9000);
    assert(disposition == VYR_NOT_STARTED);
    test_clear_operation_failures();
    assert(vitaYieldRelayDestroy(&relay) == 0 && !relay);

    assert(vitaYieldRelayCreate(&relay) == 0);
    disposition = VYR_NOT_STARTED;
    test_fail_owner_wait(1);
    assert(vitaYieldRelayYieldEx(relay, &disposition) == -9000);
    assert(disposition == VYR_INDETERMINATE);
    assert(vitaYieldRelayDestroy(&relay) == 0 && !relay);

    assert(vitaYieldRelayCreate(&relay) == 0);
    disposition = VYR_NOT_STARTED;
    test_fail_operation(TEST_UNLOCK, 0, 1);
    assert(vitaYieldRelayYieldEx(relay, &disposition) == -9000);
    assert(disposition == VYR_COMPLETED);
    test_clear_operation_failures();
    assert(vitaYieldRelayDestroy(&relay) == 0 && !relay);
}

static void public_api_failures(void)
{
    VitaYieldRelay *relay = NULL;
    const enum TestOperation yield_operations[] = {TEST_UNLOCK, TEST_LOCK, TEST_SIGNAL};
    for (unsigned i = 0; i < sizeof(yield_operations) / sizeof(yield_operations[0]); ++i) {
        assert(vitaYieldRelayCreate(&relay) == 0);
        test_fail_operation(yield_operations[i], 0, 1);
        assert(vitaYieldRelayYield(relay) == -9000);
        assert(test_failure_consumed(yield_operations[i], 0));
        assert(vitaYieldRelayYield(relay) == -9000);
        test_clear_operation_failures();
        assert(vitaYieldRelayDestroy(&relay) == 0 && !relay && !test_live_objects());
    }
    assert(vitaYieldRelayCreate(&relay) == 0);
    test_fail_operation(TEST_UNLOCK, 0, 1);
    assert(vitaYieldRelayYield(relay) == -9000);
    assert(test_failure_consumed(TEST_UNLOCK, 0));
    test_fail_operation(TEST_ID, 0, 2);
    assert(vitaYieldRelayDestroy(&relay) == -9000 && relay);
    assert(test_failure_consumed(TEST_ID, 0));
    test_clear_operation_failures();
    assert(vitaYieldRelayDestroy(&relay) == 0 && !relay && !test_live_objects());
    const enum TestOperation destroy_operations[] = {TEST_UNLOCK, TEST_LOCK, TEST_SIGNAL, TEST_JOIN, TEST_INFO};
    for (unsigned i = 0; i < sizeof(destroy_operations) / sizeof(destroy_operations[0]); ++i) {
        assert(vitaYieldRelayCreate(&relay) == 0);
        test_fail_operation(destroy_operations[i], 0, 1);
        assert(vitaYieldRelayDestroy(&relay) == -9000 && relay);
        assert(test_failure_consumed(destroy_operations[i], 0));
        assert(vitaYieldRelayYield(relay) == VYR_CLOSED);
        test_clear_operation_failures();
        assert(vitaYieldRelayDestroy(&relay) == 0 && !relay && !test_live_objects());
    }
    const enum TestOperation query_operations[] = {TEST_PRIORITY, TEST_AFFINITY};
    for (unsigned i = 0; i < sizeof(query_operations) / sizeof(query_operations[0]); ++i) {
        for (int helper = 0; helper <= 1; ++helper) {
            test_fail_operation(query_operations[i], helper, 1);
            assert(vitaYieldRelayCreate(&relay) == -9000 && !relay && !test_live_objects());
            assert(test_failure_consumed(query_operations[i], helper));
            test_clear_operation_failures();
        }
        assert(vitaYieldRelayCreate(&relay) == 0);
        test_fail_operation(query_operations[i], 0, 1);
        assert(vitaYieldRelayYield(relay) == -9000);
        assert(test_failure_consumed(query_operations[i], 0));
        test_clear_operation_failures();
        assert(vitaYieldRelayYield(relay) == 0);
        assert(vitaYieldRelayDestroy(&relay) == 0 && !relay && !test_live_objects());
    }
    test_fail_operation(TEST_ID, 0, 1);
    assert(vitaYieldRelayCreate(&relay) == -9000 && !relay && !test_live_objects());
    assert(test_failure_consumed(TEST_ID, 0));
    test_clear_operation_failures();

    int helper_id_calls = test_operation_count(TEST_ID, 1);
    assert(vitaYieldRelayCreate(&relay) == 0);
    assert(test_operation_count(TEST_ID, 1) == helper_id_calls);
    test_fail_operation(TEST_ID, 0, 1);
    assert(vitaYieldRelayYield(relay) == -9000);
    assert(test_failure_consumed(TEST_ID, 0));
    test_clear_operation_failures();
    assert(vitaYieldRelayYield(relay) == 0);
    assert(vitaYieldRelayDestroy(&relay) == 0 && !relay && !test_live_objects());

    test_fail_operation(TEST_LOCK, 1, 1);
    assert(vitaYieldRelayCreate(&relay) == -9000 && !relay && !test_live_objects());
    assert(test_failure_consumed(TEST_LOCK, 1));
    test_clear_operation_failures();
    test_fail_operation(TEST_SIGNAL, 1, 1);
    assert(vitaYieldRelayCreate(&relay) == -9000 && !relay && !test_live_objects());
    assert(test_failure_consumed(TEST_SIGNAL, 1));
    test_clear_operation_failures();
    assert(vitaYieldRelayCreate(&relay) == 0);
    test_fail_operation(TEST_SIGNAL, 1, 1);
    assert(vitaYieldRelayYield(relay) == -9000);
    assert(test_failure_consumed(TEST_SIGNAL, 1));
    test_clear_operation_failures();
    assert(vitaYieldRelayDestroy(&relay) == 0 && !relay && !test_live_objects());
    assert(vitaYieldRelayCreate(&relay) == 0);
    test_fail_operation(TEST_UNLOCK, 1, 1);
    assert(vitaYieldRelayDestroy(&relay) == 0 && !relay && !test_live_objects());
    assert(test_failure_consumed(TEST_UNLOCK, 1));
    test_clear_operation_failures();
    for (int step = 2; step <= 5; ++step) {
        test_fail_creation(step);
        test_fail_deletion(1);
        assert(vitaYieldRelayCreate(&relay) == -9000 && relay);
        assert(vitaYieldRelayYield(relay) == VYR_CLOSED);
        test_fail_creation(0);
        test_fail_deletion(0);
        assert(vitaYieldRelayDestroy(&relay) == 0 && !relay && !test_live_objects());
    }
}

int main(void)
{
    alarm(30);
    VitaYieldRelay *relay = NULL;
    assert(vitaYieldRelayCreate(NULL) == VYR_ARGUMENT);
    assert(vitaYieldRelayYield(NULL) == VYR_ARGUMENT);
    assert(vitaYieldRelayDestroy(NULL) == VYR_ARGUMENT);
    assert(vitaYieldRelayDestroy(&relay) == VYR_OK);
    const int rejected_masks[] = {0, 1, 2, 3, 4, 8, 0x30000, 0x70000, 0x80000, 0x10001, -1};
    for (unsigned i = 0; i < sizeof(rejected_masks) / sizeof(rejected_masks[0]); ++i) {
        test_set_affinity(rejected_masks[i]);
        int expected = rejected_masks[i] < 0 ? rejected_masks[i] : VYR_CONFIGURATION;
        assert(vitaYieldRelayCreate(&relay) == expected && !relay);
    }
    for (int mask = 0x10000; mask <= 0x40000; mask <<= 1) {
        test_set_affinity(mask);
        assert(vitaYieldRelayCreate(&relay) == 0);
        assert(vitaYieldRelayYield(relay) == 0);
        assert(vitaYieldRelayDestroy(&relay) == 0 && !relay);
    }
    test_set_affinity(0x10000);
    const int rejected_priorities[] = {0, 255, 256};
    for (unsigned i = 0; i < sizeof(rejected_priorities) / sizeof(rejected_priorities[0]); ++i) {
        test_set_priority(rejected_priorities[i]);
        assert(vitaYieldRelayCreate(&relay) == VYR_CONFIGURATION && !relay);
    }
    test_set_priority(-9000);
    assert(vitaYieldRelayCreate(&relay) == -9000 && !relay);
    const int admitted_priorities[] = {1, 127, 128, 160, 251, 252, 254};
    for (unsigned i = 0; i < sizeof(admitted_priorities) / sizeof(admitted_priorities[0]); ++i) {
        test_set_priority(admitted_priorities[i]);
        assert(vitaYieldRelayCreate(&relay) == 0);
        assert(vitaYieldRelayYield(relay) == 0);
        assert(vitaYieldRelayDestroy(&relay) == 0 && !relay);
    }
    test_set_priority(160);
    for (int step = 1; step <= 5; ++step) {
        test_fail_creation(step);
        assert(vitaYieldRelayCreate(&relay) < 0);
        if (relay) assert(vitaYieldRelayDestroy(&relay) == 0);
        assert(!relay && !test_live_objects());
    }
    test_fail_creation(0);
    disposition_contract();
    public_api_failures();
    for (int mode = 1; mode <= 2; ++mode) {
        assert(vitaYieldRelayCreate(&relay) == 0);
        test_fail_before_owner_lock(mode);
        assert(vitaYieldRelayYield(relay) == -9000);
        test_fail_before_owner_lock(0);
        assert(vitaYieldRelayDestroy(&relay) == 0 && !relay && !test_live_objects());
    }
    assert(vitaYieldRelayCreate(&relay) == 0 && relay);
    VitaYieldRelay *original = relay;
    assert(vitaYieldRelayCreate(&relay) == VYR_ARGUMENT && relay == original);
    unsigned before = test_owner_waits();
    for (int i = 0; i < 2000; ++i) {
        if (i % 17 == 0) test_spurious_once();
        assert(vitaYieldRelayYield(relay) == 0);
    }
    assert(test_owner_waits() >= before + 2000);
    test_set_priority(161);
    assert(vitaYieldRelayYield(relay) == VYR_CONFIGURATION);
    test_set_priority(160);
    test_set_affinity(0x20000);
    assert(vitaYieldRelayYield(relay) == VYR_CONFIGURATION);
    test_set_affinity(0x10000);
    pthread_t stranger;
    assert(!pthread_create(&stranger, NULL, wrong_owner, relay));
    assert(!pthread_join(stranger, NULL));
    assert(vitaYieldRelayYield(relay) == 0);
    assert(vitaYieldRelayDestroy(&relay) == 0 && !relay && !test_live_objects());
    for (int i = 0; i < 100; ++i) {
        assert(vitaYieldRelayCreate(&relay) == 0);
        assert(vitaYieldRelayYield(relay) == 0);
        assert(vitaYieldRelayDestroy(&relay) == 0 && !relay);
    }
    assert(!test_live_objects());
    for (int mode = 1; mode <= 3; ++mode) {
        assert(vitaYieldRelayCreate(&relay) == 0);
        test_fail_owner_wait(mode);
        assert(vitaYieldRelayYield(relay) == -9000);
        assert(vitaYieldRelayYield(relay) == -9000);
        assert(vitaYieldRelayDestroy(&relay) == 0 && !relay && !test_live_objects());
    }
    for (int step = 1; step <= 4; ++step) {
        assert(vitaYieldRelayCreate(&relay) == 0);
        test_fail_deletion(step);
        assert(vitaYieldRelayDestroy(&relay) < 0 && relay);
        assert(vitaYieldRelayYield(relay) == VYR_CLOSED);
        test_fail_deletion(0);
        assert(vitaYieldRelayDestroy(&relay) == 0 && !relay && !test_live_objects());
    }
    for (int mode = 1; mode <= 2; ++mode) {
        assert(vitaYieldRelayCreate(&relay) == 0);
        printf("Testing helper wait failure %d\n", mode);
        fflush(stdout);
        test_fail_helper_wait(mode);
        assert(vitaYieldRelayYield(relay) == -9000);
        assert(vitaYieldRelayDestroy(&relay) == 0 && !relay && !test_live_objects());
    }
    pthread_t owners[8];
    for (int i = 0; i < 8; ++i)
        assert(!pthread_create(&owners[i], NULL, parallel_owner, (void *)(intptr_t)i));
    for (int i = 0; i < 8; ++i) assert(!pthread_join(owners[i], NULL));
    assert(!test_live_objects());
    alarm(0);
    puts("Relay protocol PASS: repeated handoffs; eight concurrent owner/helper pairs; spurious wakeups; publication-before-lock race; creation, synchronization, query and teardown failures; partial-creation cleanup; public affinity ABI; owner/configuration guards");
    return 0;
}
