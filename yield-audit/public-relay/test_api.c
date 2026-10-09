#include "test_api.h"
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define LIMIT 8192
#define TEST_FAILURE -9000

typedef struct {
    int kind, priority, affinity, started, joined;
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    pthread_t thread;
    SceUID mutex_id;
    _Atomic int owner;
    SceKernelThreadEntry entry;
    void *args;
    size_t args_size;
    int exit_status;
} Object;

typedef struct {
    pthread_t thread;
    int identity;
    int used;
} IdentitySlot;

static Object objects[LIMIT];
static pthread_mutex_t table_lock = PTHREAD_MUTEX_INITIALIZER;
static IdentitySlot identities[LIMIT];
static pthread_mutex_t identity_lock = PTHREAD_MUTEX_INITIALIZER;
static _Thread_local int identity = 1;
static _Thread_local int priority = 160;
static _Thread_local int affinity = 0x10000;
static _Thread_local uint32_t tls_slots[256];
static _Thread_local uintptr_t tls_token_override;
static _Thread_local int is_helper;
static _Thread_local int last_request, last_helper, owner_wait_forbidden;
static _Thread_local TestOwnerLockHook owner_lock_hook;
static _Thread_local void *owner_lock_hook_context;
static _Thread_local int owner_lock_hook_result;
static _Atomic int next_id = 2, creation_target, creations, deletion_target, deletions;
static _Atomic unsigned live, owner_waits;
static _Atomic unsigned tls_addr_calls;
static _Atomic int spurious;
static _Atomic int owner_wait_failure;
static _Atomic int mutex_info_failure;
static _Atomic int helper_wait_failure;
static _Atomic int before_owner_lock_failure;
static _Atomic int operation_targets[2][TEST_OPERATION_COUNT];
static _Atomic int operation_counts[2][TEST_OPERATION_COUNT];

static int current_identity(void)
{
    pthread_t current = pthread_self();
    int result = identity;
    assert(!pthread_mutex_lock(&identity_lock));
    for (int index = 0; index < LIMIT; index++) {
        if (identities[index].used && pthread_equal(identities[index].thread, current)) {
            result = identities[index].identity;
            break;
        }
    }
    assert(!pthread_mutex_unlock(&identity_lock));
    return result;
}

void test_fail_operation(enum TestOperation operation, int helper, int target)
{
    assert(operation < TEST_OPERATION_COUNT && (helper == 0 || helper == 1));
    atomic_store(&operation_counts[helper][operation], 0);
    atomic_store(&operation_targets[helper][operation], target);
}

int test_failure_consumed(enum TestOperation operation, int helper)
{
    int target = atomic_load(&operation_targets[helper][operation]);
    return target > 0 && atomic_load(&operation_counts[helper][operation]) >= target;
}

int test_operation_count(enum TestOperation operation, int helper)
{
    assert(operation < TEST_OPERATION_COUNT && (helper == 0 || helper == 1));
    return atomic_load(&operation_counts[helper][operation]);
}

void test_clear_operation_failures(void)
{
    for (int role = 0; role < 2; ++role)
        for (int operation = 0; operation < TEST_OPERATION_COUNT; ++operation)
            test_fail_operation(operation, role, 0);
}

static int operation_fails(enum TestOperation operation)
{
    int target = atomic_load(&operation_targets[is_helper][operation]);
    int count = atomic_fetch_add(&operation_counts[is_helper][operation], 1) + 1;
    return target > 0 && count == target;
}

static int creation_fails(void)
{
    return ++creations == creation_target;
}

static int allocate(int kind)
{
    if (creation_fails()) return TEST_FAILURE;
    pthread_mutex_lock(&table_lock);
    int id = next_id++;
    assert(id < LIMIT);
    memset(&objects[id], 0, sizeof(objects[id]));
    objects[id].kind = kind;
    atomic_fetch_add(&live, 1);
    pthread_mutex_unlock(&table_lock);
    return id;
}

static Object *object(int id, int kind)
{
    assert(id > 1 && id < next_id && objects[id].kind == kind);
    return &objects[id];
}

static void release(Object *o)
{
    o->kind = 0;
    atomic_fetch_sub(&live, 1);
}

static int deletion_fails(void)
{
    return ++deletions == deletion_target;
}

SceUID sceKernelGetThreadId(void)
{
    return operation_fails(TEST_ID) ? TEST_FAILURE : current_identity();
}
void *sceKernelGetTLSAddr(int key)
{
    assert(key >= 0 && key < 256);
    atomic_fetch_add(&tls_addr_calls, 1);
    if (operation_fails(TEST_TLS)) return NULL;
    return tls_token_override ? (void *)tls_token_override : &tls_slots[key];
}
void test_set_identity(int value)
{
    identity = value;
    pthread_t current = pthread_self();
    int available = -1;
    assert(!pthread_mutex_lock(&identity_lock));
    for (int index = 0; index < LIMIT; index++) {
        if (identities[index].used && pthread_equal(identities[index].thread, current)) {
            identities[index].identity = value;
            assert(!pthread_mutex_unlock(&identity_lock));
            return;
        }
        if (!identities[index].used && available < 0) available = index;
    }
    assert(available >= 0);
    identities[available].thread = current;
    identities[available].identity = value;
    identities[available].used = 1;
    assert(!pthread_mutex_unlock(&identity_lock));
}
int sceKernelGetThreadCurrentPriority(void)
{
    return operation_fails(TEST_PRIORITY) ? TEST_FAILURE : priority;
}
int sceKernelGetThreadCpuAffinityMask(SceUID id)
{
    if (operation_fails(TEST_AFFINITY)) return TEST_FAILURE;
    return id == 0 || id == current_identity() ? affinity : object(id, 3)->affinity;
}
void test_set_priority(int value) { priority = value; }
void test_set_affinity(int value) { affinity = value; }
void test_fail_creation(int target) { creation_target = target; creations = 0; }
void test_fail_deletion(int target) { deletion_target = target; deletions = 0; }
unsigned test_live_objects(void) { return atomic_load(&live); }
unsigned test_owner_waits(void) { return atomic_load(&owner_waits); }
unsigned test_tls_addr_calls(void) { return atomic_load(&tls_addr_calls); }
void test_set_tls_token(uintptr_t token) { tls_token_override = token; }
void test_spurious_once(void) { atomic_store(&spurious, 1); }
void test_fail_owner_wait(int mode) { atomic_store(&owner_wait_failure, mode); }
void test_fail_helper_wait(int mode) { atomic_store(&helper_wait_failure, mode); }
void test_fail_before_owner_lock(int mode)
{
    atomic_store(&before_owner_lock_failure, mode);
    owner_wait_forbidden = 0;
}
void test_set_owner_lock_hook(TestOwnerLockHook hook, void *context)
{
    owner_lock_hook = hook;
    owner_lock_hook_context = context;
    owner_lock_hook_result = 0;
}
int test_owner_lock_hook_result(void) { return owner_lock_hook_result; }

SceUID sceKernelCreateMutex(const char *name, SceUInt attr, int count, void *opt)
{
    (void)name; assert(!attr && !count && !opt);
    int id = allocate(1);
    if (id >= 0) assert(!pthread_mutex_init(&objects[id].mutex, NULL));
    return id;
}
int sceKernelDeleteMutex(SceUID id)
{
    Object *o = object(id, 1);
    if (deletion_fails()) return TEST_FAILURE;
    assert(!atomic_load(&o->owner));
    assert(!pthread_mutex_destroy(&o->mutex));
    release(o); return 0;
}
int sceKernelLockMutex(SceUID id, int count, unsigned *timeout)
{
    assert(count == 1 && !timeout);
    Object *o = object(id, 1);
    if (!is_helper && owner_lock_hook) {
        TestOwnerLockHook hook = owner_lock_hook;
        void *context = owner_lock_hook_context;
        owner_lock_hook = NULL;
        owner_lock_hook_context = NULL;
        owner_lock_hook_result = hook(context);
    }
    if (operation_fails(TEST_LOCK)) return TEST_FAILURE;
    int caller = current_identity();
    int failure = caller == 1 ? atomic_exchange(&before_owner_lock_failure, 0) : 0;
    if (failure) {
        atomic_store(&helper_wait_failure, failure);
        assert(!pthread_mutex_lock(&o->mutex));
        assert(!atomic_exchange(&o->owner, caller));
        assert(sceKernelSignalCond(last_request) == 0);
        assert(sceKernelUnlockMutex(id, 1) == 0);
        int status = 0;
        assert(sceKernelWaitThreadEnd(last_helper, &status, NULL) == 0);
        assert(status == TEST_FAILURE);
        owner_wait_forbidden = 1;
    }
    assert(atomic_load(&o->owner) != caller);
    assert(!pthread_mutex_lock(&o->mutex));
    assert(!atomic_exchange(&o->owner, caller));
    return 0;
}
int sceKernelUnlockMutex(SceUID id, int count)
{
    assert(count == 1);
    Object *o = object(id, 1);
    if (atomic_load(&o->owner) != current_identity()) return -9001;
    if (operation_fails(TEST_UNLOCK)) return TEST_FAILURE;
    atomic_store(&o->owner, 0);
    assert(!pthread_mutex_unlock(&o->mutex));
    return 0;
}
int sceKernelGetMutexInfo(SceUID id, SceKernelMutexInfo *info)
{
    assert(info && info->size == sizeof(*info));
    if (operation_fails(TEST_INFO)) return TEST_FAILURE;
    if (atomic_exchange(&mutex_info_failure, 0)) return TEST_FAILURE;
    info->currentOwnerId = atomic_load(&object(id, 1)->owner);
    return 0;
}
SceUID sceKernelCreateCond(const char *name, SceUInt attr, SceUID mutex_id, const void *opt)
{
    (void)name; assert(!attr && !opt); object(mutex_id, 1);
    int id = allocate(2);
    if (id >= 0) {
        objects[id].mutex_id = mutex_id;
        assert(!pthread_cond_init(&objects[id].condition, NULL));
        if (strcmp(name, "VitaYieldRelayRequest") == 0) last_request = id;
    }
    return id;
}
int sceKernelDeleteCond(SceUID id)
{
    Object *o = object(id, 2);
    if (deletion_fails()) return TEST_FAILURE;
    assert(!pthread_cond_destroy(&o->condition));
    release(o); return 0;
}
int sceKernelWaitCond(SceUID id, unsigned *timeout)
{
    assert(!timeout);
    Object *o = object(id, 2), *m = object(o->mutex_id, 1);
    int caller = current_identity();
    assert(atomic_load(&m->owner) == caller);
    int failure = 0;
    if (caller == 1) {
        assert(!owner_wait_forbidden && "Owner attempted to wait after the helper exited");
        atomic_fetch_add(&owner_waits, 1);
        failure = atomic_exchange(&owner_wait_failure, 0);
        if (failure == 3) {
            atomic_store(&mutex_info_failure, 1);
            return TEST_FAILURE;
        }
        if (failure == 1) return TEST_FAILURE;
        if (atomic_exchange(&spurious, 0)) return 0;
    }
    atomic_store(&m->owner, 0);
    assert(!pthread_cond_wait(&o->condition, &m->mutex));
    assert(!atomic_exchange(&m->owner, caller));
    if (is_helper) failure = atomic_exchange(&helper_wait_failure, 0);
    if (failure == 1) return TEST_FAILURE;
    if (failure == 2) {
        atomic_store(&m->owner, 0);
        assert(!pthread_mutex_unlock(&m->mutex));
        return TEST_FAILURE;
    }
    return 0;
}
int sceKernelSignalCond(SceUID id)
{
    Object *o = object(id, 2);
    assert(atomic_load(&object(o->mutex_id, 1)->owner) == current_identity());
    if (operation_fails(TEST_SIGNAL)) return TEST_FAILURE;
    assert(!pthread_cond_signal(&o->condition));
    return 0;
}
SceUID sceKernelCreateThread(const char *name, SceKernelThreadEntry entry, int p,
                             SceSize size, SceUInt attr, int mask, const void *opt)
{
    (void)name; assert(entry && size >= 4096 && !attr && !opt);
    int id = allocate(3);
    if (id >= 0) {
        objects[id].entry = entry; objects[id].priority = p; objects[id].affinity = mask;
        last_helper = id;
    }
    return id;
}
static void *thread_main(void *arg)
{
    int id = (int)(intptr_t)arg;
    Object *o = object(id, 3);
    test_set_identity(id); priority = o->priority; affinity = o->affinity;
    is_helper = 1;
    o->exit_status = o->entry(o->args_size, o->args);
    free(o->args); o->args = NULL;
    return NULL;
}
int sceKernelStartThread(SceUID id, SceSize size, void *args)
{
    Object *o = object(id, 3);
    if (creation_fails()) return TEST_FAILURE;
    assert(!o->started);
    o->args = malloc(size); assert(o->args);
    memcpy(o->args, args, size); o->args_size = size;
    int rc = pthread_create(&o->thread, NULL, thread_main, (void *)(intptr_t)id);
    assert(!rc); o->started = 1;
    return 0;
}
int sceKernelWaitThreadEnd(SceUID id, int *status, unsigned *timeout)
{
    Object *o = object(id, 3); assert(!timeout && o->started);
    if (operation_fails(TEST_JOIN)) return TEST_FAILURE;
    if (!o->joined) { assert(!pthread_join(o->thread, NULL)); o->joined = 1; }
    if (status) *status = o->exit_status;
    return 0;
}
int sceKernelDeleteThread(SceUID id)
{
    Object *o = object(id, 3); assert(!o->started || o->joined);
    if (deletion_fails()) return TEST_FAILURE;
    release(o); return 0;
}
