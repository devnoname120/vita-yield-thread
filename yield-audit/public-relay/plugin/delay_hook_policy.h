#ifndef VYR_DELAY_HOOK_POLICY_H
#define VYR_DELAY_HOOK_POLICY_H

#include "../vita_yield_relay.h"

typedef int (*VyrHookOriginal)(unsigned usec, void *context);
typedef int (*VyrHookYield)(VitaYieldDisposition *disposition, void *context);

int vyrHookDelay(unsigned usec, int recursion,
                 VyrHookOriginal original, VyrHookYield yield,
                 void *context);

#endif
