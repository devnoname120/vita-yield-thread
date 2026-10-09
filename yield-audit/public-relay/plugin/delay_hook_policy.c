#include "delay_hook_policy.h"

int vyrHookDelay(unsigned usec, int recursion,
                 VyrHookOriginal original, VyrHookYield yield,
                 void *context)
{
    if (!original || !yield) return VYR_ARGUMENT;
    if (usec != 1U || recursion) return original(usec, context);
    VitaYieldDisposition disposition = VYR_NOT_STARTED;
    int result = yield(&disposition, context);
    if (result != VYR_OK && disposition == VYR_NOT_STARTED)
        return original(usec, context);
    return result;
}
