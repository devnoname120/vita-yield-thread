#ifndef VITA_YIELD_RELAY_INTERNAL_H
#define VITA_YIELD_RELAY_INTERNAL_H

#include "vita_yield_relay.h"

#if defined(__GNUC__)
#define VYR_INTERNAL __attribute__((visibility("hidden")))
#else
#define VYR_INTERNAL
#endif

VYR_INTERNAL int vyrRelayYieldForCurrent(VitaYieldRelay *relay, int current,
                                         VitaYieldDisposition *disposition);
VYR_INTERNAL int vyrRelayYieldTrustedCurrent(VitaYieldRelay *relay,
                                            VitaYieldDisposition *disposition);
VYR_INTERNAL int vyrRelayDestroyTrustedCurrent(VitaYieldRelay **relay);

#endif
