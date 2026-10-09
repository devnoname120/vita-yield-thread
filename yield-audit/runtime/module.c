/* Diagnostic-only: this module does not activate the private scheduler copy. */
#include <stddef.h>
#include <stdint.h>
#include <psp2kern/kernel/debug.h>
#include <psp2kern/kernel/modulemgr.h>
#include <psp2kern/kernel/sysclib.h>
#include "yield_builder.h"
#include "../yield_entry.h"

#define KERNEL_PID 0x10005

extern uint32_t __stack_chk_guard;
static YieldBuildWorkspace workspace;
static uint32_t diagnostic_profile;
static int diagnostic_status = YBUILD_UNSUPPORTED;

static int read_image(const char *name, YieldImage *image)
{
    *image = (YieldImage){0};
    SceUID module = ksceKernelSearchModuleByName(name);
    if (module < 0)
        return YBUILD_BAD_IMAGE;
    SceKernelModuleInfo info = {0};
    info.size = sizeof(info);
    if (ksceKernelGetModuleInfo(KERNEL_PID, module, &info) < 0 ||
        strncmp(info.module_name, name, sizeof(info.module_name)) != 0)
        return YBUILD_BAD_IMAGE;
    unsigned text_count = 0, data_count = 0;
    for (unsigned i = 0; i < 4; ++i) {
        const SceKernelSegmentInfo *segment = &info.segments[i];
        if (!segment->memsz)
            continue;
        uint32_t address = (uint32_t)(uintptr_t)segment->vaddr;
        if (!address || (address & 3U) ||
            (uint64_t)address + segment->memsz > (UINT64_C(1) << 32))
            return YBUILD_BAD_IMAGE;
        unsigned permissions = segment->perms & 7U;
        if (permissions == 5U) {
            ++text_count;
            image->text = segment->vaddr;
            image->text_address = address;
            image->text_size = segment->memsz;
        } else if (permissions == 6U) {
            ++data_count;
            image->data_address = address;
            image->data_size = segment->memsz;
        } else {
            return YBUILD_BAD_IMAGE;
        }
    }
    image->stack_guard_address = (uint32_t)(uintptr_t)&__stack_chk_guard;
    return text_count == 1 && data_count == 1 ? YBUILD_OK : YBUILD_BAD_IMAGE;
}

static int inspect_kernel(uint32_t *profile)
{
    YieldImage threadmgr, intrmgr;
    if (read_image("SceKernelThreadMgr", &threadmgr) ||
        read_image("SceKernelIntrMgr", &intrmgr))
        return YBUILD_BAD_IMAGE;
    const YieldSwitchProfile *selected = NULL;
    for (size_t i = 0; i < yield_switch_profile_count; ++i) {
        const YieldSwitchProfile *candidate = &yield_switch_profiles[i];
        if (yield_validate_image(&threadmgr, &candidate->image, &workspace) == YBUILD_OK) {
            if (selected)
                return YBUILD_UNSUPPORTED;
            selected = candidate;
        }
    }
    if (!selected)
        return YBUILD_UNSUPPORTED;
    for (size_t i = 0; i < yield_context_profile_count; ++i) {
        const YieldContextProfile *context = &yield_context_profiles[i];
        if (context->image.id == selected->image.id &&
            yield_validate_image(&intrmgr, &context->image, &workspace) == YBUILD_OK) {
            *profile = selected->image.id;
            return YBUILD_OK;
        }
    }
    return YBUILD_UNSUPPORTED;
}

int module_start(SceSize argc, const void *args)
{
    (void)argc;
    (void)args;
    uint32_t profile = 0;
    int result = inspect_kernel(&profile);
    __atomic_store_n(&diagnostic_profile, profile, __ATOMIC_RELAXED);
    __atomic_store_n(&diagnostic_status, result, __ATOMIC_RELEASE);
    ksceDebugPrintf("VitaYield diagnostic: status %d, profile %03x; yielding is NOT enabled\n",
                    result, profile);
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize argc, const void *args)
{
    (void)argc;
    (void)args;
    return SCE_KERNEL_STOP_CANCEL;
}

int ksceVitaYieldDiagnosticStatus(void)
{
    return __atomic_load_n(&diagnostic_status, __ATOMIC_ACQUIRE);
}

int ksceVitaYieldDiagnosticProfile(void)
{
    int status = __atomic_load_n(&diagnostic_status, __ATOMIC_ACQUIRE);
    return status == YBUILD_OK ? (int)__atomic_load_n(&diagnostic_profile, __ATOMIC_RELAXED) : status;
}

int ksceKernelYieldThread(void)
{
    return YIELD_NOT_READY;
}
