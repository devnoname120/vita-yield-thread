#ifndef YIELD_ENTRY_H
#define YIELD_ENTRY_H

#define YIELD_ENTRY_ABI 1
#define YIELD_ENTRY_READY 1
#define YIELD_BIND_READY 0
#define YIELD_BIND_ABI 4
#define YIELD_BIND_SAVE 8
#define YIELD_BIND_SWITCH 12
#define YIELD_BIND_RESTORE 16
#define YIELD_BIND_SIZE 20

#define YIELD_OK 0
#define YIELD_NOT_READY -1
#define YIELD_BAD_CONTEXT -2
#define YIELD_BAD_PRIORITY -3
#define YIELD_FOREIGN_SELECTION -4
#define YIELD_BAD_BINDING -5

#ifndef __ASSEMBLER__
#include <stddef.h>
#include <stdint.h>

/* Only trusted resident kernel code may supply this immutable, published table. */
typedef struct YieldEntryBindings {
    uint32_t ready;
    uint32_t abi;
    uint32_t save_context;
    uint32_t private_switch;
    uint32_t restore_context;
} YieldEntryBindings;

_Static_assert(offsetof(YieldEntryBindings, ready) == YIELD_BIND_READY, "ready ABI");
_Static_assert(offsetof(YieldEntryBindings, abi) == YIELD_BIND_ABI, "version ABI");
_Static_assert(offsetof(YieldEntryBindings, save_context) == YIELD_BIND_SAVE, "save ABI");
_Static_assert(offsetof(YieldEntryBindings, private_switch) == YIELD_BIND_SWITCH, "switch ABI");
_Static_assert(offsetof(YieldEntryBindings, restore_context) == YIELD_BIND_RESTORE, "restore ABI");
_Static_assert(sizeof(YieldEntryBindings) == YIELD_BIND_SIZE, "binding ABI size");

/* The non-local continuation stays in assembly; this interface returns once. */
int yield_enter_checked(const YieldEntryBindings *bindings);
#endif
#endif
