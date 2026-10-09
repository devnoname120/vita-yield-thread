#ifndef YIELD_RUNTIME_H
#define YIELD_RUNTIME_H

#include "yield_builder.h"
#include "../yield_entry.h"

typedef struct YieldPrepared {
    YieldEntryBindings entry;
    uint32_t selector_bindings[5];
    uint32_t profile;
    uint32_t code_size;
} YieldPrepared;

int yield_prepare_runtime(const YieldImage *threadmgr, const YieldImage *intrmgr,
                           uint32_t destination, uint32_t equal_selector, uint32_t proxies,
                           YieldBuildWorkspace *workspace, YieldPrepared *prepared);

#endif
