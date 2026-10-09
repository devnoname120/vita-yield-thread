#include "vita_yield_relay.h"
#include "test_api.h"

#include <assert.h>
#include <stdio.h>

#ifndef VYR_RELAY_POOL_CAPACITY
#error "relay_pool_tests requires VYR_RELAY_POOL_CAPACITY"
#endif

int main(void)
{
    VitaYieldRelay *first = NULL;
    VitaYieldRelay *second = NULL;
    VitaYieldRelay *third = NULL;

    assert(VYR_RELAY_POOL_CAPACITY == 2);
    assert(vitaYieldRelayCreate(&first) == VYR_OK && first);
    assert(vitaYieldRelayCreate(&second) == VYR_OK && second);
    assert(vitaYieldRelayCreate(&third) == VYR_MEMORY && !third);

    assert(vitaYieldRelayDestroy(&first) == VYR_OK && !first);
    assert(vitaYieldRelayCreate(&third) == VYR_OK && third);

    assert(vitaYieldRelayDestroy(&second) == VYR_OK && !second);
    assert(vitaYieldRelayDestroy(&third) == VYR_OK && !third);
    assert(test_live_objects() == 0);

    puts("Relay static pool PASS");
    return 0;
}
