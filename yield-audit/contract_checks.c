#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "yield_contract.h"

int main(void)
{
    for (uint32_t priority = 0; priority < 65536U; ++priority) {
        assert(vita_yield_priority_admissible(priority) ==
               (priority >= 1U && priority <= 254U));
    }
    const uint32_t extremes[] = {0x7fffffffU, 0x80000000U, 0xfffffffeU, 0xffffffffU};
    for (size_t i = 0; i < sizeof(extremes) / sizeof(extremes[0]); ++i) {
        assert(!vita_yield_priority_admissible(extremes[i]));
    }
    puts("65540 priority admission checks passed");
    return 0;
}
