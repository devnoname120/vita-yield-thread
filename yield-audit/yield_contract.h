#ifndef VITA_YIELD_CONTRACT_H
#define VITA_YIELD_CONTRACT_H

#include <stdbool.h>
#include <stdint.h>

static inline bool vita_yield_priority_admissible(uint32_t priority)
{
    return priority - 1U <= 253U;
}

#endif
