#include "vita_yield_thread.h"
#include "vita_yield_relay_internal.h"

#include <stddef.h>
#include <stdatomic.h>

#ifdef VYR_HOST_TEST
#include "test_api.h"
#else
#include <psp2/kernel/threadmgr/thread.h>
#endif

#ifndef VYR_MAX_LIVE_RELAYS
#define VYR_MAX_LIVE_RELAYS 64U
#endif

_Static_assert(VYR_MAX_LIVE_RELAYS > 0U, "VYR_MAX_LIVE_RELAYS must be positive");

typedef struct VitaYieldThreadState {
    VitaYieldRelay *relay;
    int busy;
    int poisoned;
} VitaYieldThreadState;

typedef struct VitaYieldThreadSlot {
    _Atomic uintptr_t token;
    VitaYieldThreadState state;
} VitaYieldThreadSlot;

static VitaYieldThreadSlot slots[VYR_MAX_LIVE_RELAYS];
static _Atomic unsigned live_relays;

static unsigned slot_index(uintptr_t token, unsigned offset)
{
    uintptr_t mixed = token >> 2;
    mixed ^= mixed >> 16;
    unsigned start = (unsigned)mixed * 2654435761U;
    return (start + offset) % VYR_MAX_LIVE_RELAYS;
}

static int slot_for_current(int create, VitaYieldThreadSlot **out)
{
    if (!out) return VYR_ARGUMENT;
    *out = NULL;
    uintptr_t token = (uintptr_t)sceKernelGetTLSAddr(0);
    if (!token) return VYR_THREAD_STORAGE;

    for (unsigned offset = 0; offset < VYR_MAX_LIVE_RELAYS; ++offset) {
        unsigned index = slot_index(token, offset);
        if (atomic_load_explicit(&slots[index].token, memory_order_acquire) == token) {
            *out = &slots[index];
            return VYR_OK;
        }
    }
    if (!create) return VYR_OK;

    for (unsigned offset = 0; offset < VYR_MAX_LIVE_RELAYS; ++offset) {
        unsigned index = slot_index(token, offset);
        uintptr_t expected = 0;
        if (atomic_compare_exchange_strong_explicit(&slots[index].token,
                                                    &expected, token,
                                                    memory_order_acq_rel,
                                                    memory_order_acquire)) {
            slots[index].state = (VitaYieldThreadState){0};
            *out = &slots[index];
            return VYR_OK;
        }
        if (expected == token) {
            *out = &slots[index];
            return VYR_OK;
        }
    }
    return VYR_THREAD_STORAGE;
}

static void release_slot(VitaYieldThreadSlot *slot)
{
    slot->state = (VitaYieldThreadState){0};
    atomic_store_explicit(&slot->token, 0, memory_order_release);
}

static int destroy_relay(VitaYieldThreadState *state)
{
    if (!state->relay) {
        state->poisoned = 0;
        return VYR_OK;
    }
    VitaYieldRelay *relay = state->relay;
    int result = vyrRelayDestroyTrustedCurrent(&relay);
    state->relay = relay;
    if (result == VYR_OK && relay == NULL) {
        state->poisoned = 0;
        atomic_fetch_sub_explicit(&live_relays, 1U, memory_order_acq_rel);
        return VYR_OK;
    }
    state->poisoned = 1;
    return result == VYR_OK ? VYR_PROTOCOL : result;
}

static int prepare_relay(VitaYieldThreadState *state)
{
    if (state->relay) return state->poisoned ? VYR_PROTOCOL : VYR_OK;
    VitaYieldRelay *relay = NULL;
    int result = vitaYieldRelayCreate(&relay);
    if (relay) {
        state->relay = relay;
        state->poisoned = result != VYR_OK;
        atomic_fetch_add_explicit(&live_relays, 1U, memory_order_acq_rel);
    }
    if (result != VYR_OK) return result;
    return relay ? VYR_OK : VYR_PROTOCOL;
}

int vitaYieldThreadEx(VitaYieldDisposition *disposition)
{
    if (disposition) *disposition = VYR_NOT_STARTED;
    VitaYieldThreadSlot *slot;
    int result = slot_for_current(1, &slot);
    if (result != VYR_OK) return result;

    VitaYieldThreadState *state = &slot->state;
    if (state->busy) return VYR_PROTOCOL;
    state->busy = 1;

    if (state->poisoned) result = destroy_relay(state);
    if (result == VYR_OK) result = prepare_relay(state);

    VitaYieldDisposition local = VYR_NOT_STARTED;
    if (result == VYR_OK)
        result = vyrRelayYieldTrustedCurrent(state->relay, &local);
    if (disposition) *disposition = local;
    if (result != VYR_OK) {
        state->poisoned = state->relay != NULL;
        if (local == VYR_COMPLETED) result = VYR_OK;
    }

    int release = state->relay == NULL;
    state->busy = 0;
    if (release) release_slot(slot);
    return result;
}

int vitaYieldThread(void)
{
    return vitaYieldThreadEx(NULL);
}

int vitaYieldThreadCleanup(void)
{
    VitaYieldThreadSlot *slot;
    int result = slot_for_current(0, &slot);
    if (result != VYR_OK || !slot) return result;

    VitaYieldThreadState *state = &slot->state;
    if (state->busy) return VYR_PROTOCOL;
    state->busy = 1;
    result = destroy_relay(state);
    int release = result == VYR_OK && state->relay == NULL;
    state->busy = 0;
    if (release) release_slot(slot);
    return result;
}

int vitaYieldThreadHasRelay(void)
{
    VitaYieldThreadSlot *slot;
    return slot_for_current(0, &slot) == VYR_OK && slot && slot->state.relay;
}

unsigned vitaYieldThreadLiveCount(void)
{
    return atomic_load_explicit(&live_relays, memory_order_acquire);
}
