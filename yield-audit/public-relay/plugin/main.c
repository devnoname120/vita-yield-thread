#include "delay_hook_policy.h"
#include "vita_yield_thread_plugin.h"

#include <psp2/kernel/modulemgr.h>
#include <psp2/kernel/threadmgr/thread.h>
#include <stdatomic.h>
#include <taihen.h>

#define SCE_THREADMGR_LIB_NID 0x859A24B1U
#define SCE_THREADMGR_COREDUMP_TIME_LIB_NID 0x5E8D0E22U
#define SCE_KERNEL_DELAY_THREAD_NID 0x4B675D05U
#define SCE_KERNEL_EXIT_DELETE_THREAD_NID 0x1D17DECFU
#define SCE_KERNEL_EXIT_THREAD_NID 0x0C8A38E1U

#ifndef VYR_PLUGIN_SOURCE_SHA256
#define VYR_PLUGIN_SOURCE_SHA256 "unknown"
#endif

static SceUID delay_hook_uid = -1;
static SceUID exit_delete_hook_uid = -1;
static SceUID exit_hook_uid = -1;
static tai_hook_ref_t delay_hook_ref;
static tai_hook_ref_t exit_delete_hook_ref;
static tai_hook_ref_t exit_hook_ref;
static _Atomic int delay_continue_ready;
static _Atomic int exit_delete_continue_ready;
static _Atomic int exit_continue_ready;

int module_start(SceSize argc, const void *args);
int module_stop(SceSize argc, const void *args);

const char *vyrPluginSourceIdentity(void)
{
    return VYR_PLUGIN_SOURCE_SHA256;
}

static int call_original(unsigned usec, void *context)
{
    (void)context;
    /* taiHEN makes the target import callable before it publishes the
       continuation reference. Use this SUPRX's independent import instead. */
    if (atomic_load_explicit(&delay_continue_ready, memory_order_acquire))
        return TAI_CONTINUE(int, delay_hook_ref, usec);
    return sceKernelDelayThread(usec);
}

static int call_yield(VitaYieldDisposition *disposition, void *context)
{
    (void)context;
    return vitaYieldThreadEx(disposition);
}

static int sceKernelDelayThreadHook(unsigned usec)
{
    return vyrHookDelay(usec, 0, call_original, call_yield, NULL);
}

static int sceKernelExitDeleteThreadHook(int status)
{
    vitaYieldThreadCleanup();
    if (atomic_load_explicit(&exit_delete_continue_ready, memory_order_acquire))
        return TAI_CONTINUE(int, exit_delete_hook_ref, status);
    /* This module's import is independent of the main executable's hook. */
    return sceKernelExitDeleteThread(status);
}

static int sceKernelExitThreadHook(int status)
{
    vitaYieldThreadCleanup();
    if (atomic_load_explicit(&exit_continue_ready, memory_order_acquire))
        return TAI_CONTINUE(int, exit_hook_ref, status);
    /* Avoid taiHEN's continuation-publication window on this exit path too. */
    return sceKernelExitThread(status);
}

#ifndef VYR_HOST_TEST
int _start(SceSize argc, const void *args)
    __attribute__((weak, alias("module_start")));
#endif

int module_start(SceSize argc, const void *args)
{
    (void)argc;
    (void)args;
    delay_hook_uid = taiHookFunctionImport(&delay_hook_ref, TAI_MAIN_MODULE,
                                           SCE_THREADMGR_LIB_NID,
                                           SCE_KERNEL_DELAY_THREAD_NID,
                                           sceKernelDelayThreadHook);
    /* A negative user result can occur after the kernel hook is already live
       but before taiHEN creates its user UID. Never let the loader free us. */
    if (delay_hook_uid < 0) return SCE_KERNEL_START_SUCCESS;
    if (delay_hook_ref)
        atomic_store_explicit(&delay_continue_ready, 1, memory_order_release);

    exit_delete_hook_uid = taiHookFunctionImport(&exit_delete_hook_ref,
                                                  TAI_MAIN_MODULE,
                                                  SCE_THREADMGR_LIB_NID,
                                                  SCE_KERNEL_EXIT_DELETE_THREAD_NID,
                                                  sceKernelExitDeleteThreadHook);
    if (exit_delete_hook_uid >= 0 && exit_delete_hook_ref)
        atomic_store_explicit(&exit_delete_continue_ready, 1, memory_order_release);
    exit_hook_uid = taiHookFunctionImport(&exit_hook_ref, TAI_MAIN_MODULE,
                                          SCE_THREADMGR_COREDUMP_TIME_LIB_NID,
                                          SCE_KERNEL_EXIT_THREAD_NID,
                                          sceKernelExitThreadHook);
    if (exit_hook_uid >= 0 && exit_hook_ref)
        atomic_store_explicit(&exit_continue_ready, 1, memory_order_release);
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize argc, const void *args)
{
    (void)argc;
    (void)args;
    /* Releasing an import hook does not prove that no CPU can still enter or
       return through this module. Keep the plugin resident until process exit. */
    return SCE_KERNEL_STOP_CANCEL;
}
