#ifndef VYR_HOST_TAIHEN_H
#define VYR_HOST_TAIHEN_H

#include <stdint.h>
#include <psp2/kernel/modulemgr.h>

typedef uintptr_t tai_hook_ref_t;

#define TAI_MAIN_MODULE 0

SceUID taiHookFunctionImport(tai_hook_ref_t *reference, SceUID module,
                             uint32_t library_nid, uint32_t function_nid,
                             const void *replacement);
int taiHookRelease(SceUID hook, tai_hook_ref_t reference);
int vyrHostContinue(tai_hook_ref_t reference, unsigned argument);

#define TAI_CONTINUE(type, reference, ...) \
    ((type)vyrHostContinue((reference), __VA_ARGS__))

#endif
