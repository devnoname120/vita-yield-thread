#include "vita_yield_relay.h"
#include "vita_yield_thread.h"

int main(void)
{
    /* Volatile references retain the archive's API without invoking the relay. */
    int (*volatile create)(VitaYieldRelay **) = vitaYieldRelayCreate;
    int (*volatile yield)(VitaYieldRelay *) = vitaYieldRelayYield;
    int (*volatile yield_ex)(VitaYieldRelay *, VitaYieldDisposition *) =
        vitaYieldRelayYieldEx;
    int (*volatile destroy)(VitaYieldRelay **) = vitaYieldRelayDestroy;
    int (*volatile thread_yield)(void) = vitaYieldThread;
    int (*volatile thread_yield_ex)(VitaYieldDisposition *) = vitaYieldThreadEx;
    int (*volatile thread_cleanup)(void) = vitaYieldThreadCleanup;
    int (*volatile thread_has_relay)(void) = vitaYieldThreadHasRelay;
    unsigned (*volatile thread_live_count)(void) = vitaYieldThreadLiveCount;
    return !create || !yield || !yield_ex || !destroy || !thread_yield ||
           !thread_yield_ex || !thread_cleanup || !thread_has_relay ||
           !thread_live_count;
}
