#include "vita_yield_relay.h"
int vitaYieldRelayCreate(VitaYieldRelay **relay)
{
    if (!relay || *relay) return VYR_ARGUMENT;
    return VYR_CONFIGURATION;
}
int vitaYieldRelayYield(VitaYieldRelay *relay)
{
    return relay ? VYR_CLOSED : VYR_ARGUMENT;
}
int vitaYieldRelayDestroy(VitaYieldRelay **relay)
{
    return relay ? VYR_OK : VYR_ARGUMENT;
}
