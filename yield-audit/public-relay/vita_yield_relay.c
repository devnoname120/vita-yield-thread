#include "vita_yield_relay.h"
#include "vita_yield_relay_internal.h"
#include <stddef.h>
#include <stdatomic.h>
#ifndef VYR_RELAY_POOL_CAPACITY
#include <stdlib.h>
#endif
#ifdef VYR_HOST_TEST
#include "test_api.h"
#else
#include <psp2/kernel/threadmgr/thread.h>
#include <psp2/kernel/threadmgr/mutex.h>
#include <psp2/kernel/threadmgr/cond.h>
#endif

struct VitaYieldRelay {
    SceUID owner, helper, mutex, request, reply;
    int priority, affinity, started, joined, closing;
    int initialized, pending, acknowledged, stopping;
    _Atomic int fault;
};

#ifdef VYR_RELAY_POOL_CAPACITY
_Static_assert(VYR_RELAY_POOL_CAPACITY > 0,
               "VYR_RELAY_POOL_CAPACITY must be positive");

typedef struct VitaYieldRelayPoolSlot {
    _Atomic unsigned claimed;
    VitaYieldRelay relay;
} VitaYieldRelayPoolSlot;

static VitaYieldRelayPoolSlot relay_pool[VYR_RELAY_POOL_CAPACITY];
#endif

static void zero_bytes(void *pointer, size_t size)
{
    /* Volatile stores prevent a freestanding SUPRX build from synthesizing a
       dependency on the optional SceLibc memset import. */
    volatile unsigned char *bytes = pointer;
    while (size--)
        *bytes++ = 0;
}

static void initialize_relay(VitaYieldRelay *relay, SceUID owner,
                             int priority, int affinity)
{
    relay->owner = owner;
    relay->helper = -1;
    relay->mutex = -1;
    relay->request = -1;
    relay->reply = -1;
    relay->priority = priority;
    relay->affinity = affinity;
    relay->started = 0;
    relay->joined = 0;
    relay->closing = 0;
    relay->initialized = 0;
    relay->pending = 0;
    relay->acknowledged = 0;
    relay->stopping = 0;
    atomic_init(&relay->fault, 0);
}

static VitaYieldRelay *allocate_relay(void)
{
#ifdef VYR_RELAY_POOL_CAPACITY
    for (unsigned index = 0; index < VYR_RELAY_POOL_CAPACITY; ++index) {
        unsigned expected = 0;
        if (atomic_compare_exchange_strong_explicit(
                &relay_pool[index].claimed, &expected, 1U,
                memory_order_acq_rel, memory_order_acquire))
            return &relay_pool[index].relay;
    }
    return NULL;
#else
    return calloc(1, sizeof(VitaYieldRelay));
#endif
}

static void release_relay(VitaYieldRelay *relay)
{
#ifdef VYR_RELAY_POOL_CAPACITY
    for (unsigned index = 0; index < VYR_RELAY_POOL_CAPACITY; ++index) {
        if (&relay_pool[index].relay == relay) {
            atomic_store_explicit(&relay_pool[index].claimed, 0U,
                                  memory_order_release);
            return;
        }
    }
#else
    free(relay);
#endif
}

static int configuration(const VitaYieldRelay *relay, SceUID current)
{
    int value = sceKernelGetThreadCurrentPriority();
    if (value < 0) return value;
    if (value != relay->priority) return VYR_CONFIGURATION;
    value = sceKernelGetThreadCpuAffinityMask(current);
    if (value < 0) return value;
    return value == relay->affinity ? VYR_OK : VYR_CONFIGURATION;
}

static int remember_error(VitaYieldRelay *relay, int error)
{
    int expected = 0;
    atomic_compare_exchange_strong(&relay->fault, &expected, error);
    return error;
}

static int release_owned(VitaYieldRelay *relay)
{
    /* Some native wait errors return without reacquiring the associated mutex. */
    SceKernelMutexInfo info;
    zero_bytes(&info, sizeof(info));
    info.size = sizeof(info);
    int result = sceKernelGetMutexInfo(relay->mutex, &info);
    if (result < 0) return result;
    SceUID current = sceKernelGetThreadId();
    if (current < 0) return current;
    return info.currentOwnerId == current ?
           sceKernelUnlockMutex(relay->mutex, 1) : 0;
}

static int helper_error(VitaYieldRelay *relay, int error)
{
    /* Public mutex unlock checks ownership; wait errors may have lost ownership. */
    sceKernelUnlockMutex(relay->mutex, 1);
    int locked = sceKernelLockMutex(relay->mutex, 1, NULL);
    if (locked < 0) return remember_error(relay, error);
    remember_error(relay, error);
    /* Publish the error under the predicate mutex, otherwise a wake can be lost. */
    sceKernelSignalCond(relay->reply);
    sceKernelUnlockMutex(relay->mutex, 1);
    return error;
}

static int helper_main(SceSize bytes, void *args)
{
    VitaYieldRelay *relay;
    if (bytes != sizeof(relay) || !args) return VYR_ARGUMENT;
    relay = *(VitaYieldRelay *const *)args;
    int result = sceKernelLockMutex(relay->mutex, 1, NULL);
    if (result < 0) return helper_error(relay, result);
    relay->initialized = 1;
    result = configuration(relay, 0);
    if (result < 0) remember_error(relay, result);
    result = sceKernelSignalCond(relay->reply);
    if (result < 0) return helper_error(relay, result);
    while (!relay->stopping && !atomic_load(&relay->fault)) {
        while (!relay->pending && !relay->stopping && !atomic_load(&relay->fault)) {
            result = sceKernelWaitCond(relay->request, NULL);
            if (result < 0) return helper_error(relay, result);
        }
        if (relay->stopping || atomic_load(&relay->fault)) break;
        relay->pending = 0;
        relay->acknowledged = 1;
        result = sceKernelSignalCond(relay->reply);
        if (result < 0) return helper_error(relay, result);
    }
    result = sceKernelUnlockMutex(relay->mutex, 1);
    /* An unlock error must not leave a terminated helper owning the mutex. */
    return result < 0 ? helper_error(relay, result) : atomic_load(&relay->fault);
}

int vitaYieldRelayCreate(VitaYieldRelay **out)
{
    if (!out || *out) return VYR_ARGUMENT;
    SceUID owner = sceKernelGetThreadId();
    if (owner < 0) return owner;
    int priority = sceKernelGetThreadCurrentPriority();
    if (priority < 0) return priority;
    int affinity = sceKernelGetThreadCpuAffinityMask(0);
    if (affinity < 0) return affinity;
    if (priority < 1 || priority > 254 ||
        (affinity != SCE_KERNEL_CPU_MASK_USER_0 &&
         affinity != SCE_KERNEL_CPU_MASK_USER_1 &&
         affinity != SCE_KERNEL_CPU_MASK_USER_2)) return VYR_CONFIGURATION;
    VitaYieldRelay *relay = allocate_relay();
    if (!relay) return VYR_MEMORY;
    initialize_relay(relay, owner, priority, affinity);
    *out = relay;
    int result;
    relay->mutex = sceKernelCreateMutex("VitaYieldRelayMutex", 0, 0, NULL);
    if (relay->mutex < 0) { result = relay->mutex; goto fail; }
    relay->request = sceKernelCreateCond("VitaYieldRelayRequest", 0, relay->mutex, NULL);
    if (relay->request < 0) { result = relay->request; goto fail; }
    relay->reply = sceKernelCreateCond("VitaYieldRelayReply", 0, relay->mutex, NULL);
    if (relay->reply < 0) { result = relay->reply; goto fail; }
    relay->helper = sceKernelCreateThread("VitaYieldRelayHelper", helper_main, priority,
                                          0x4000, 0, affinity, NULL);
    if (relay->helper < 0) { result = relay->helper; goto fail; }
    result = sceKernelLockMutex(relay->mutex, 1, NULL);
    if (result < 0) goto fail;
    result = sceKernelStartThread(relay->helper, sizeof(relay), &relay);
    if (result < 0) { release_owned(relay); goto fail; }
    relay->started = 1;
    while (!relay->initialized && !atomic_load(&relay->fault)) {
        result = sceKernelWaitCond(relay->reply, NULL);
        if (result < 0) {
            remember_error(relay, result);
            release_owned(relay);
            goto fail;
        }
    }
    result = atomic_load(&relay->fault);
    if (!result) result = configuration(relay, owner);
    int unlock_result = sceKernelUnlockMutex(relay->mutex, 1);
    if (!result) result = unlock_result;
    if (!result) return VYR_OK;
fail:
    /* Keep the descriptor if teardown cannot prove that the helper has exited. */
    vitaYieldRelayDestroy(out);
    return result;
}

int vitaYieldRelayYieldEx(VitaYieldRelay *relay, VitaYieldDisposition *disposition)
{
    if (disposition) *disposition = VYR_NOT_STARTED;
    SceUID current = sceKernelGetThreadId();
    if (current < 0) return current;
    return vyrRelayYieldForCurrent(relay, current, disposition);
}

int vyrRelayYieldForCurrent(VitaYieldRelay *relay, int current,
                            VitaYieldDisposition *disposition)
{
    if (current < 0) {
        if (disposition) *disposition = VYR_NOT_STARTED;
        return current;
    }
    if (!relay) {
        if (disposition) *disposition = VYR_NOT_STARTED;
        return VYR_ARGUMENT;
    }
    if (current != relay->owner) {
        if (disposition) *disposition = VYR_NOT_STARTED;
        return VYR_OWNER;
    }
    return vyrRelayYieldTrustedCurrent(relay, disposition);
}

int vyrRelayYieldTrustedCurrent(VitaYieldRelay *relay,
                                VitaYieldDisposition *disposition)
{
    if (disposition) *disposition = VYR_NOT_STARTED;
    if (!relay) return VYR_ARGUMENT;
    if (relay->closing) return VYR_CLOSED;
    int result = configuration(relay, 0);
    if (result < 0) return result;
    result = atomic_load(&relay->fault);
    if (result) return result;
    result = sceKernelLockMutex(relay->mutex, 1, NULL);
    if (result < 0) return remember_error(relay, result);
    /* A helper fault can be published while this caller is acquiring the mutex. */
    result = atomic_load(&relay->fault);
    if (result) {
        sceKernelUnlockMutex(relay->mutex, 1);
        return result;
    }
    if (relay->stopping) result = VYR_CLOSED;
    else if (!relay->initialized || relay->pending) result = VYR_PROTOCOL;
    else {
        relay->acknowledged = 0;
        relay->pending = 1;
        result = sceKernelSignalCond(relay->request);
        if (result < 0) {
            relay->pending = 0;
            remember_error(relay, result);
        } else {
            if (disposition) *disposition = VYR_INDETERMINATE;
            /* The helper cannot acknowledge while the caller still owns this mutex. */
            do {
                result = sceKernelWaitCond(relay->reply, NULL);
                if (result < 0) {
                    remember_error(relay, result);
                    release_owned(relay);
                    return result;
                }
            } while (!relay->acknowledged && !atomic_load(&relay->fault));
            if (relay->acknowledged && disposition) *disposition = VYR_COMPLETED;
            result = atomic_load(&relay->fault);
        }
    }
    int unlocked = sceKernelUnlockMutex(relay->mutex, 1);
    if (unlocked < 0) remember_error(relay, unlocked);
    return result ? result : unlocked;
}

int vitaYieldRelayYield(VitaYieldRelay *relay)
{
    return vitaYieldRelayYieldEx(relay, NULL);
}

int vitaYieldRelayDestroy(VitaYieldRelay **out)
{
    if (!out) return VYR_ARGUMENT;
    VitaYieldRelay *relay = *out;
    if (!relay) return VYR_OK;
    SceUID current = sceKernelGetThreadId();
    if (current < 0) return current;
    if (current != relay->owner) return VYR_OWNER;
    return vyrRelayDestroyTrustedCurrent(out);
}

int vyrRelayDestroyTrustedCurrent(VitaYieldRelay **out)
{
    if (!out) return VYR_ARGUMENT;
    VitaYieldRelay *relay = *out;
    if (!relay) return VYR_OK;
    /* A failed teardown must not reopen an object with partially deleted handles. */
    relay->closing = 1;
    int result;
    if (relay->mutex >= 0) {
        result = release_owned(relay);
        if (result < 0) return result;
    }
    if (relay->started && !relay->joined) {
        result = sceKernelLockMutex(relay->mutex, 1, NULL);
        if (result < 0) return result;
        relay->stopping = 1;
        result = sceKernelSignalCond(relay->request);
        int unlocked = sceKernelUnlockMutex(relay->mutex, 1);
        if (result < 0) return result;
        if (unlocked < 0) return unlocked;
        result = sceKernelWaitThreadEnd(relay->helper, NULL, NULL);
        if (result < 0) return result;
        relay->joined = 1;
    }
    if (relay->helper >= 0) {
        result = sceKernelDeleteThread(relay->helper);
        if (result < 0) return result;
        relay->helper = -1;
    }
    if (relay->reply >= 0) {
        result = sceKernelDeleteCond(relay->reply);
        if (result < 0) return result;
        relay->reply = -1;
    }
    if (relay->request >= 0) {
        result = sceKernelDeleteCond(relay->request);
        if (result < 0) return result;
        relay->request = -1;
    }
    if (relay->mutex >= 0) {
        result = sceKernelDeleteMutex(relay->mutex);
        if (result < 0) return result;
        relay->mutex = -1;
    }
    release_relay(relay);
    *out = NULL;
    return VYR_OK;
}
