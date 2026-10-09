#include "../../vita_yield_thread.h"
#include "../vita_yield_thread_plugin.h"
#include <psp2/kernel/modulemgr.h>
#include <psp2/kernel/threadmgr/thread.h>
#include <taihen.h>

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

int module_start(SceSize argc, const void *args);
int module_stop(SceSize argc, const void *args);

static int import_results[3];
static unsigned import_calls;
static unsigned release_calls;
static unsigned original_calls;
static unsigned exit_delete_calls;
static unsigned exit_calls;
static unsigned cleanup_calls;
static unsigned continue_calls;
static int (*delay_replacement)(unsigned);
static int (*exit_delete_replacement)(int);
static int (*exit_replacement)(int);

int sceKernelDelayThread(unsigned usec)
{
    ++original_calls;
    return 7000 + (int)usec;
}

int sceKernelExitDeleteThread(int status)
{
    ++exit_delete_calls;
    return 8000 + status;
}

int sceKernelExitThread(int status)
{
    ++exit_calls;
    return 9000 + status;
}

SceUID taiHookFunctionImport(tai_hook_ref_t *reference, SceUID module,
                             uint32_t library_nid, uint32_t function_nid,
                             const void *replacement)
{
    assert(reference);
    assert(module == TAI_MAIN_MODULE);
    assert(library_nid != 0);
    assert(function_nid != 0);
    assert(replacement);
    assert(import_calls < 3);
    int result = import_results[import_calls++];
#if defined(VYR_TEST_POST_ACTIVATION_FAILURE)
    int activated = result >= 0 || import_calls == 1;
#else
    int activated = result >= 0;
#endif
    if (activated && function_nid == 0x4B675D05U) {
        int (*delay_hook)(unsigned) = replacement;
        delay_replacement = delay_hook;
        assert(delay_hook(200) == 7200);
        assert(original_calls == 1);
    } else if (activated && function_nid == 0x1D17DECFU) {
        int (*exit_delete_hook)(int) = replacement;
        exit_delete_replacement = exit_delete_hook;
        assert(exit_delete_hook(17) == 8017);
        assert(exit_delete_calls == 1);
    } else if (activated && function_nid == 0x0C8A38E1U) {
        int (*exit_hook)(int) = replacement;
        exit_replacement = exit_hook;
        assert(exit_hook(19) == 9019);
        assert(exit_calls == 1);
    } else if (activated) {
        assert(!"Unexpected hook NID");
    }
    if (activated)
        *reference = (tai_hook_ref_t)(0x1000U + (unsigned)result);
    return result;
}

int taiHookRelease(SceUID hook, tai_hook_ref_t reference)
{
    assert(hook >= 0);
    assert(reference != 0);
    ++release_calls;
    return 0;
}

int vyrHostContinue(tai_hook_ref_t reference, unsigned argument)
{
    assert(reference != 0);
    ++continue_calls;
    return 10000 + (int)argument;
}

int vitaYieldThreadEx(VitaYieldDisposition *disposition)
{
    if (disposition)
        *disposition = VYR_COMPLETED;
    return VYR_OK;
}

int vitaYieldThreadCleanup(void)
{
    ++cleanup_calls;
    return VYR_OK;
}

unsigned vitaYieldThreadLiveCount(void)
{
    return 0;
}

int main(void)
{
    assert(strcmp(vyrPluginSourceIdentity(),
                  "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef") == 0);
#if defined(VYR_TEST_DELAY_FAILURE)
    import_results[0] = -10;
    assert(module_start(0, NULL) == SCE_KERNEL_START_SUCCESS);
    assert(import_calls == 1);
    assert(original_calls == 0);
    assert(cleanup_calls == 0);
    assert(module_stop(0, NULL) == SCE_KERNEL_STOP_CANCEL);
    assert(release_calls == 0);
    puts("Plugin delay failure PASS");
    return 0;
#elif defined(VYR_TEST_POST_ACTIVATION_FAILURE)
    import_results[0] = -10;
    assert(module_start(0, NULL) == SCE_KERNEL_START_SUCCESS);
    assert(import_calls == 1);
    assert(original_calls == 1);
    assert(delay_replacement);
    assert(delay_replacement(200) == 7200);
    assert(original_calls == 2);
    assert(continue_calls == 0);
    assert(module_stop(0, NULL) == SCE_KERNEL_STOP_CANCEL);
    assert(release_calls == 0);
    puts("Plugin post-activation failure PASS");
    return 0;
#elif defined(VYR_TEST_OPTIONAL_FAILURE)
    import_results[0] = 10;
    import_results[1] = -11;
    import_results[2] = -12;

    assert(module_start(0, NULL) == SCE_KERNEL_START_SUCCESS);
    assert(import_calls == 3);
    assert(original_calls == 1);
    assert(cleanup_calls == 0);
#else
    import_results[0] = 10;
    import_results[1] = 11;
    import_results[2] = 12;

    assert(module_start(0, NULL) == SCE_KERNEL_START_SUCCESS);
    assert(import_calls == 3);
    assert(cleanup_calls == 2);
    assert(delay_replacement && exit_delete_replacement && exit_replacement);
    assert(delay_replacement(200) == 10200);
    assert(exit_delete_replacement(23) == 10023);
    assert(exit_replacement(29) == 10029);
    assert(continue_calls == 3);
    assert(original_calls == 1);
    assert(exit_delete_calls == 1);
    assert(exit_calls == 1);
    assert(cleanup_calls == 4);
#endif

    assert(module_stop(0, NULL) == SCE_KERNEL_STOP_CANCEL);
    assert(release_calls == 0);

    puts("Plugin lifetime PASS");
    return 0;
}
