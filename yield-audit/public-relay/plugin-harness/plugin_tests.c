#include "plugin_tests.h"
#include "../plugin/vita_yield_thread_plugin.h"

#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr/semaphore.h>
#include <psp2/kernel/threadmgr/thread.h>

#include <stdatomic.h>
#include <string.h>

#define PLUGIN_STACK_SIZE 0x10000
#define PLUGIN_WAIT_US 10000000U
#define PLUGIN_LIFECYCLE_CYCLES 128
#define PLUGIN_BASELINE_SAMPLES 1000
#define PLUGIN_LOOKUP_SAMPLES 1000
#define PLUGIN_STEADY_SAMPLES 512
#define PLUGIN_DELAY_SAMPLES 256
#define PLUGIN_MULTI_AFFINITY \
    (SCE_KERNEL_CPU_MASK_USER_0 | SCE_KERNEL_CPU_MASK_USER_1)

static atomic_size_t owner_trace_index;
static atomic_uchar owner_trace[VYRP_MAX_TRACE];
static atomic_int owner_primary[VYRP_MAX_OWNERS];
static atomic_int owner_cleanup[VYRP_MAX_OWNERS];
static atomic_uint owner_first_us[VYRP_MAX_OWNERS];
static atomic_uint owner_completions[VYRP_MAX_OWNERS];
static atomic_uint owner_steady_us[VYRP_MAX_OWNERS][VYRP_OWNER_ROUNDS - 1];

static int first_error(int current, int candidate)
{
    return current ? current : candidate;
}

static int normalize_nonnegative(int result)
{
    return result < 0 ? result : 0;
}

static PluginHarnessTestResult *begin_test(PluginHarnessReport *report,
                                            const char *name)
{
    if (!report || !name || report->test_count >= VYRP_MAX_TESTS) {
        if (report && !report->fatal_error)
            report->fatal_error = VYRP_ERROR_CAPACITY;
        return NULL;
    }
    PluginHarnessTestResult *test = &report->tests[report->test_count++];
    *test = (PluginHarnessTestResult){
        .name = name,
        .mismatch = SIZE_MAX,
    };
    return test;
}

static void finish_test(PluginHarnessTestResult *test, int primary, int cleanup,
                        int64_t expected, int64_t observed, size_t mismatch)
{
    if (!test)
        return;
    test->primary_error = primary;
    test->cleanup_error = cleanup;
    test->expected = expected;
    test->observed = observed;
    test->mismatch = mismatch;
    test->passed = primary == 0 && cleanup == 0;
}

static int configure_current(void)
{
    SceUID thread = sceKernelGetThreadId();
    if (thread < 0)
        return thread;
    int result = normalize_nonnegative(
        sceKernelChangeThreadCpuAffinityMask(thread, VYRP_TEST_AFFINITY_MASK));
    if (result < 0)
        return result;
    result = sceKernelChangeThreadPriority(thread, VYRP_TEST_PRIORITY);
    if (result < 0)
        return result;
    result = sceKernelGetThreadCurrentPriority();
    if (result < 0)
        return result;
    if (result != VYRP_TEST_PRIORITY)
        return VYRP_ERROR_ARGUMENT;
    result = sceKernelGetThreadCpuAffinityMask(thread);
    if (result < 0)
        return result;
    return (unsigned)result == VYRP_TEST_AFFINITY_MASK ? 0 : VYRP_ERROR_ARGUMENT;
}

static int clock_now(uint64_t *value)
{
    if (!value)
        return VYRP_ERROR_ARGUMENT;
    SceInt64 now = sceKernelGetSystemTimeWide();
    if (now < 0)
        return VYRP_ERROR_CLOCK;
    *value = (uint64_t)now;
    return 0;
}

static int elapsed(uint64_t before, uint64_t after, uint64_t *value)
{
    if (!value || after < before)
        return VYRP_ERROR_CLOCK;
    *value = after - before;
    return 0;
}

static int timed_delay(unsigned usec, uint64_t *sample)
{
    uint64_t before = 0, after = 0;
    int result = clock_now(&before);
    if (result == 0)
        result = sceKernelDelayThread(usec);
    if (result == 0)
        result = clock_now(&after);
    return result == 0 ? elapsed(before, after, sample) : result;
}

static int timed_direct(uint64_t *sample)
{
    uint64_t before = 0, after = 0;
    int result = clock_now(&before);
    if (result == 0)
        result = vitaYieldThread();
    if (result == 0)
        result = clock_now(&after);
    return result == 0 ? elapsed(before, after, sample) : result;
}

static int cleanup_current(void)
{
    int result = vitaYieldThreadCleanup();
    if (result == 0 && vitaYieldThreadHasRelay())
        return VYRP_ERROR_TRACE;
    return result;
}

static int finish_thread(SceUID thread, int started, int *status)
{
    if (thread < 0)
        return 0;
    int wait_result = 0;
    if (started)
        wait_result = sceKernelWaitThreadEnd(thread, status, NULL);
    int delete_result = sceKernelDeleteThread(thread);
    return wait_result < 0 ? wait_result : delete_result;
}

static int create_started_thread(const char *name, SceKernelThreadEntry entry,
                                 int priority, int affinity,
                                 SceSize argument_size, void *arguments,
                                 SceUID *thread)
{
    if (!name || !entry || !thread)
        return VYRP_ERROR_ARGUMENT;
    *thread = sceKernelCreateThread(name, entry, priority, PLUGIN_STACK_SIZE,
                                    0, affinity, NULL);
    if (*thread < 0)
        return *thread;
    int result = sceKernelStartThread(*thread, argument_size, arguments);
    if (result < 0) {
        int cleanup = sceKernelDeleteThread(*thread);
        *thread = -1;
        return cleanup < 0 ? cleanup : result;
    }
    return 0;
}

static int test_plugin_identity(PluginHarnessReport *report)
{
    PluginHarnessTestResult *test = begin_test(report, "plugin_source_identity");
    const char *identity = vyrPluginSourceIdentity();
    int primary = vyrp_identity_matches(identity,
                                        VYRP_EXPECTED_PLUGIN_SOURCE_SHA256) ?
                  0 : VYRP_ERROR_PLUGIN_IDENTITY;
    if (primary == 0) {
        memcpy(report->observed_plugin_source_sha256, identity, 64);
        report->observed_plugin_source_sha256[64] = '\0';
    } else if (identity) {
        size_t length = strlen(identity);
        if (length > 64)
            length = 64;
        memcpy(report->observed_plugin_source_sha256, identity, length);
        report->observed_plugin_source_sha256[length] = '\0';
    }
    finish_test(test, primary, 0, 1, primary == 0, SIZE_MAX);
    return primary;
}

static void test_hook_smoke(PluginHarnessReport *report)
{
    PluginHarnessTestResult *test = begin_test(report, "hooked_delay1_smoke");
    int primary = cleanup_current();
    unsigned before = vitaYieldThreadLiveCount();
    if (primary == 0 && before != 0)
        primary = VYRP_ERROR_TRACE;
    if (primary == 0)
        primary = sceKernelDelayThread(1);
    int active = vitaYieldThreadHasRelay() && vitaYieldThreadLiveCount() == 1;
    if (primary == 0 && !active)
        primary = VYRP_ERROR_PLUGIN_INACTIVE;
    int cleanup = cleanup_current();
    if (cleanup == 0 && vitaYieldThreadLiveCount() != 0)
        cleanup = VYRP_ERROR_TRACE;
    finish_test(test, primary, cleanup, 1, active, SIZE_MAX);
}

static void test_non_one_passthrough(PluginHarnessReport *report)
{
    PluginHarnessTestResult *test = begin_test(report, "non_one_passthrough");
    int primary = cleanup_current();
    if (primary == 0)
        primary = sceKernelDelayThread(2);
    if (primary == 0)
        primary = sceKernelDelayThread(200);
    unsigned observed = vitaYieldThreadLiveCount();
    if (primary == 0 && (observed != 0 || vitaYieldThreadHasRelay()))
        primary = VYRP_ERROR_TRACE;
    finish_test(test, primary, 0, 0, observed, SIZE_MAX);
}

static void test_configuration_fallback(PluginHarnessReport *report)
{
    PluginHarnessTestResult *test = begin_test(report, "multi_cpu_affinity_fallback");
    int primary = cleanup_current();
    SceUID current = sceKernelGetThreadId();
    if (primary == 0 && current < 0)
        primary = current;
    if (primary == 0)
        primary = normalize_nonnegative(
            sceKernelChangeThreadCpuAffinityMask(current, PLUGIN_MULTI_AFFINITY));
    if (primary == 0)
        primary = sceKernelDelayThread(1);
    unsigned observed = vitaYieldThreadLiveCount();
    if (primary == 0 && (observed != 0 || vitaYieldThreadHasRelay()))
        primary = VYRP_ERROR_TRACE;
    int restore = current < 0 ? 0 : normalize_nonnegative(
        sceKernelChangeThreadCpuAffinityMask(current, VYRP_TEST_AFFINITY_MASK));
    primary = first_error(primary, restore);
    if (primary == 0)
        primary = sceKernelDelayThread(1);
    int cleanup = cleanup_current();
    finish_test(test, primary, cleanup, 0, observed, SIZE_MAX);
}

static void test_cleanup_recreation(PluginHarnessReport *report)
{
    PluginHarnessTestResult *test = begin_test(report, "cleanup_recreation");
    int primary = cleanup_current();
    unsigned completed = 0;
    for (unsigned i = 0; primary == 0 && i < 2; ++i) {
        primary = sceKernelDelayThread(1);
        if (primary == 0 && !vitaYieldThreadHasRelay())
            primary = VYRP_ERROR_PLUGIN_INACTIVE;
        int cleanup = cleanup_current();
        primary = first_error(primary, cleanup);
        if (primary == 0)
            ++completed;
    }
    int cleanup = cleanup_current();
    finish_test(test, primary, cleanup, 2, completed, SIZE_MAX);
}

static void test_lifecycle(PluginHarnessReport *report)
{
    PluginHarnessTestResult *test = begin_test(report, "plugin_lifecycle_stress");
    int primary = cleanup_current();
    unsigned completed = 0;
    for (; primary == 0 && completed < PLUGIN_LIFECYCLE_CYCLES; ++completed) {
        primary = sceKernelDelayThread(1);
        if (primary == 0)
            primary = cleanup_current();
        if (primary == 0 && vitaYieldThreadLiveCount() != 0)
            primary = VYRP_ERROR_TRACE;
    }
    int cleanup = cleanup_current();
    finish_test(test, primary, cleanup, PLUGIN_LIFECYCLE_CYCLES,
                completed, SIZE_MAX);
}

static void test_single_thread_timing(PluginHarnessReport *report)
{
    PluginHarnessTestResult *test = begin_test(report, "single_thread_timing");
    uint64_t baseline[PLUGIN_BASELINE_SAMPLES];
    uint64_t tls_lookup[PLUGIN_LOOKUP_SAMPLES];
    uint64_t thread_id[PLUGIN_LOOKUP_SAMPLES];
    uint64_t direct[PLUGIN_STEADY_SAMPLES];
    uint64_t hooked[PLUGIN_STEADY_SAMPLES];
    uint64_t delay2[PLUGIN_DELAY_SAMPLES];
    uint64_t delay200[PLUGIN_DELAY_SAMPLES];
    int primary = cleanup_current();

    for (size_t i = 0; primary == 0 && i < PLUGIN_BASELINE_SAMPLES; ++i) {
        uint64_t before = 0, after = 0;
        primary = clock_now(&before);
        if (primary == 0)
            primary = clock_now(&after);
        if (primary == 0)
            primary = elapsed(before, after, &baseline[i]);
        if (primary == 0)
            report->baseline_count = i + 1;
    }
    for (size_t i = 0; primary == 0 && i < PLUGIN_LOOKUP_SAMPLES; ++i) {
        uint64_t before = 0, after = 0;
        primary = clock_now(&before);
        void *value = primary == 0 ? sceKernelGetTLSAddr(0) : NULL;
        if (primary == 0 && !value)
            primary = VYRP_ERROR_TRACE;
        if (primary == 0)
            primary = clock_now(&after);
        if (primary == 0)
            primary = elapsed(before, after, &tls_lookup[i]);
        if (primary == 0)
            report->tls_lookup_count = i + 1;
    }
    for (size_t i = 0; primary == 0 && i < PLUGIN_LOOKUP_SAMPLES; ++i) {
        uint64_t before = 0, after = 0;
        primary = clock_now(&before);
        SceUID value = primary == 0 ? sceKernelGetThreadId() : -1;
        if (primary == 0 && value < 0)
            primary = value;
        if (primary == 0)
            primary = clock_now(&after);
        if (primary == 0)
            primary = elapsed(before, after, &thread_id[i]);
        if (primary == 0)
            report->thread_id_count = i + 1;
    }

    if (primary == 0)
        primary = timed_direct(&report->direct_first_us);
    for (unsigned i = 0; primary == 0 && i < 32; ++i)
        primary = vitaYieldThread();
    for (size_t i = 0; primary == 0 && i < PLUGIN_STEADY_SAMPLES; ++i) {
        primary = timed_direct(&direct[i]);
        if (primary == 0)
            report->direct_steady_count = i + 1;
    }
    primary = first_error(primary, cleanup_current());

    if (primary == 0)
        primary = timed_delay(1, &report->hooked_first_us);
    for (unsigned i = 0; primary == 0 && i < 32; ++i)
        primary = sceKernelDelayThread(1);
    for (size_t i = 0; primary == 0 && i < PLUGIN_STEADY_SAMPLES; ++i) {
        primary = timed_delay(1, &hooked[i]);
        if (primary == 0)
            report->hooked_steady_count = i + 1;
    }
    primary = first_error(primary, cleanup_current());

    for (size_t i = 0; primary == 0 && i < PLUGIN_DELAY_SAMPLES; ++i) {
        primary = timed_delay(2, &delay2[i]);
        if (primary == 0)
            report->delay2_count = i + 1;
    }
    for (size_t i = 0; primary == 0 && i < PLUGIN_DELAY_SAMPLES; ++i) {
        primary = timed_delay(200, &delay200[i]);
        if (primary == 0)
            report->delay200_count = i + 1;
    }

    if (primary == 0)
        primary = harness_compute_stats(baseline, report->baseline_count,
                                        &report->baseline);
    if (primary == 0)
        primary = harness_compute_stats(tls_lookup, report->tls_lookup_count,
                                        &report->tls_lookup);
    if (primary == 0)
        primary = harness_compute_stats(thread_id, report->thread_id_count,
                                        &report->thread_id);
    if (primary == 0)
        primary = harness_compute_stats(direct, report->direct_steady_count,
                                        &report->direct_steady);
    if (primary == 0)
        primary = harness_compute_stats(hooked, report->hooked_steady_count,
                                        &report->hooked_steady);
    if (primary == 0)
        primary = harness_compute_stats(delay2, report->delay2_count,
                                        &report->delay2);
    if (primary == 0)
        primary = harness_compute_stats(delay200, report->delay200_count,
                                        &report->delay200);

    uint64_t expected = PLUGIN_BASELINE_SAMPLES + 2U * PLUGIN_LOOKUP_SAMPLES +
                        2U * PLUGIN_STEADY_SAMPLES + 2U * PLUGIN_DELAY_SAMPLES;
    uint64_t observed = report->baseline_count + report->tls_lookup_count +
                        report->thread_id_count + report->direct_steady_count +
                        report->hooked_steady_count + report->delay2_count +
                        report->delay200_count;
    int cleanup = cleanup_current();
    finish_test(test, primary, cleanup, (int64_t)expected,
                (int64_t)observed, SIZE_MAX);
}

typedef struct OwnerContext {
    unsigned id;
    SceUID ready;
    SceUID start;
    SceUID done;
    SceUID cleanup;
} OwnerContext;

static int owner_worker(SceSize bytes, void *arguments)
{
    if (bytes != sizeof(OwnerContext) || !arguments)
        return VYRP_ERROR_ARGUMENT;
    OwnerContext context;
    memcpy(&context, arguments, sizeof(context));
    int primary = configure_current();
    int signaled = sceKernelSignalSema(context.ready, 1);
    primary = first_error(primary, signaled);
    SceUInt timeout = PLUGIN_WAIT_US;
    int result = sceKernelWaitSema(context.start, 1, &timeout);
    primary = first_error(primary, result);

    for (unsigned i = 0; primary == 0 && i < VYRP_OWNER_ROUNDS; ++i) {
        size_t position = atomic_fetch_add_explicit(&owner_trace_index, 1,
                                                    memory_order_relaxed);
        if (position >= VYRP_MAX_TRACE) {
            primary = VYRP_ERROR_CAPACITY;
            break;
        }
        atomic_store_explicit(&owner_trace[position], (unsigned char)context.id,
                              memory_order_release);
        uint64_t sample = 0;
        primary = timed_delay(1, &sample);
        if (primary == 0) {
            if (sample > UINT32_MAX) {
                primary = VYRP_ERROR_CLOCK;
                break;
            }
            if (i == 0)
                atomic_store_explicit(&owner_first_us[context.id],
                                      (unsigned)sample, memory_order_release);
            else
                atomic_store_explicit(&owner_steady_us[context.id][i - 1],
                                      (unsigned)sample, memory_order_release);
            atomic_store_explicit(&owner_completions[context.id], i + 1,
                                  memory_order_release);
        }
    }
    atomic_store_explicit(&owner_primary[context.id], primary,
                          memory_order_release);
    result = sceKernelSignalSema(context.done, 1);
    if (result < 0 && primary == 0) {
        primary = result;
        atomic_store_explicit(&owner_primary[context.id], primary,
                              memory_order_release);
    }
    timeout = PLUGIN_WAIT_US;
    result = sceKernelWaitSema(context.cleanup, 1, &timeout);
    int cleanup = result < 0 ? result : vitaYieldThreadCleanup();
    atomic_store_explicit(&owner_cleanup[context.id], cleanup,
                          memory_order_release);
    return primary ? primary : cleanup;
}

static void reset_owner_state(void)
{
    atomic_store_explicit(&owner_trace_index, 0, memory_order_relaxed);
    for (size_t i = 0; i < VYRP_MAX_TRACE; ++i)
        atomic_store_explicit(&owner_trace[i], 0xFF, memory_order_relaxed);
    for (unsigned owner = 0; owner < VYRP_MAX_OWNERS; ++owner) {
        atomic_store_explicit(&owner_primary[owner], 0, memory_order_relaxed);
        atomic_store_explicit(&owner_cleanup[owner], 0, memory_order_relaxed);
        atomic_store_explicit(&owner_first_us[owner], 0, memory_order_relaxed);
        atomic_store_explicit(&owner_completions[owner], 0, memory_order_relaxed);
        for (unsigned sample = 0; sample < VYRP_OWNER_ROUNDS - 1; ++sample)
            atomic_store_explicit(&owner_steady_us[owner][sample], 0,
                                  memory_order_relaxed);
    }
}

static void run_owner_case(PluginHarnessReport *report, unsigned owners)
{
    if (!report || report->owner_run_count >= VYRP_MAX_OWNER_RUNS ||
        !owners || owners > VYRP_MAX_OWNERS) {
        if (report && !report->fatal_error)
            report->fatal_error = VYRP_ERROR_ARGUMENT;
        return;
    }
    PluginOwnerRun *run = &report->owner_runs[report->owner_run_count++];
    *run = (PluginOwnerRun){
        .owners = owners,
        .rounds = VYRP_OWNER_ROUNDS,
        .mismatch = SIZE_MAX,
    };
    reset_owner_state();
    int primary = cleanup_current();
    int cleanup = 0;
    run->live_before = vitaYieldThreadLiveCount();
    if (primary == 0 && run->live_before != 0)
        primary = VYRP_ERROR_TRACE;

    SceUID ready = sceKernelCreateSema("VYRP owners ready", 0, 0,
                                       (int)owners, NULL);
    SceUID start = ready < 0 ? -1 : sceKernelCreateSema("VYRP owners start", 0, 0,
                                                        (int)owners, NULL);
    SceUID done = start < 0 ? -1 : sceKernelCreateSema("VYRP owners done", 0, 0,
                                                       (int)owners, NULL);
    SceUID release = done < 0 ? -1 : sceKernelCreateSema("VYRP owners cleanup", 0, 0,
                                                         (int)owners, NULL);
    if (ready < 0)
        primary = first_error(primary, ready);
    if (start < 0)
        primary = first_error(primary, start);
    if (done < 0)
        primary = first_error(primary, done);
    if (release < 0)
        primary = first_error(primary, release);

    SceUID threads[VYRP_MAX_OWNERS] = {-1, -1, -1, -1};
    int started[VYRP_MAX_OWNERS] = {0};
    OwnerContext contexts[VYRP_MAX_OWNERS];
    unsigned started_count = 0;
    if (primary == 0) {
        for (unsigned i = 0; i < owners; ++i) {
            contexts[i] = (OwnerContext){
                .id = i,
                .ready = ready,
                .start = start,
                .done = done,
                .cleanup = release,
            };
            int result = create_started_thread("VYRP owner", owner_worker,
                                               VYRP_TEST_PRIORITY,
                                               VYRP_TEST_AFFINITY_MASK,
                                               sizeof(contexts[i]), &contexts[i],
                                               &threads[i]);
            if (result < 0) {
                primary = result;
                break;
            }
            started[i] = 1;
            ++started_count;
        }
    }

    uint64_t wall_before = 0, wall_after = 0;
    if (started_count) {
        SceUInt timeout = PLUGIN_WAIT_US;
        if (primary == 0)
            primary = sceKernelWaitSema(ready, (int)started_count, &timeout);
        if (primary == 0)
            primary = clock_now(&wall_before);
        int result = sceKernelSignalSema(start, (int)started_count);
        primary = first_error(primary, result);
        timeout = PLUGIN_WAIT_US;
        if (primary == 0)
            primary = sceKernelWaitSema(done, (int)started_count, &timeout);
        if (primary == 0)
            primary = clock_now(&wall_after);
        run->live_peak = vitaYieldThreadLiveCount();
        if (primary == 0 && run->live_peak != owners)
            primary = VYRP_ERROR_TRACE;
        result = sceKernelSignalSema(release, (int)started_count);
        primary = first_error(primary, result);
    }

    for (unsigned i = 0; i < owners; ++i) {
        int status = 0;
        cleanup = first_error(cleanup, finish_thread(threads[i], started[i], &status));
        primary = first_error(primary,
            atomic_load_explicit(&owner_primary[i], memory_order_acquire));
        cleanup = first_error(cleanup,
            atomic_load_explicit(&owner_cleanup[i], memory_order_acquire));
        if (status < 0)
            primary = first_error(primary, status);
        run->first_call_us[i] = atomic_load_explicit(&owner_first_us[i],
                                                     memory_order_acquire);
        run->completions[i] = atomic_load_explicit(&owner_completions[i],
                                                   memory_order_acquire);
    }
    run->first_call_count = owners;
    if (release >= 0)
        cleanup = first_error(cleanup, sceKernelDeleteSema(release));
    if (done >= 0)
        cleanup = first_error(cleanup, sceKernelDeleteSema(done));
    if (start >= 0)
        cleanup = first_error(cleanup, sceKernelDeleteSema(start));
    if (ready >= 0)
        cleanup = first_error(cleanup, sceKernelDeleteSema(ready));

    run->trace_count = atomic_load_explicit(&owner_trace_index,
                                            memory_order_acquire);
    size_t copied = run->trace_count < VYRP_MAX_TRACE ?
                    run->trace_count : VYRP_MAX_TRACE;
    for (size_t i = 0; i < copied; ++i)
        run->trace[i] = atomic_load_explicit(&owner_trace[i],
                                             memory_order_acquire);
    run->operations = (uint64_t)owners * VYRP_OWNER_ROUNDS;
    if (wall_after >= wall_before)
        run->total_wall_us = wall_after - wall_before;
    else
        primary = first_error(primary, VYRP_ERROR_CLOCK);
    if (run->total_wall_us)
        run->operations_per_second = run->operations * UINT64_C(1000000) /
                                     run->total_wall_us;
    if (primary == 0 && (run->trace_count != run->operations ||
        harness_validate_round_robin(run->trace, run->trace_count, owners,
                                     &run->mismatch) < 0))
        primary = VYRP_ERROR_TRACE;
    for (unsigned i = 0; primary == 0 && i < owners; ++i) {
        if (run->completions[i] != VYRP_OWNER_ROUNDS)
            primary = VYRP_ERROR_TRACE;
    }

    uint64_t samples[VYRP_MAX_OWNERS * (VYRP_OWNER_ROUNDS - 1)];
    size_t count = 0;
    for (unsigned owner = 0; owner < owners; ++owner) {
        for (unsigned sample = 0; sample < VYRP_OWNER_ROUNDS - 1; ++sample) {
            samples[count++] = atomic_load_explicit(
                &owner_steady_us[owner][sample], memory_order_acquire);
        }
    }
    run->steady_count = count;
    if (primary == 0)
        primary = harness_compute_stats(samples, count, &run->steady);
    run->live_after = vitaYieldThreadLiveCount();
    if (primary == 0 && run->live_after != 0)
        primary = VYRP_ERROR_TRACE;
    run->primary_error = primary;
    run->cleanup_error = cleanup;
    run->passed = primary == 0 && cleanup == 0;
}

int vyrp_run_device_tests(PluginHarnessReport *report)
{
    if (!report)
        return VYRP_ERROR_ARGUMENT;
    memset(report, 0, sizeof(*report));
    int result = configure_current();
    if (result < 0) {
        report->fatal_error = result;
        return result;
    }

    result = test_plugin_identity(report);
    if (result < 0) {
        report->fatal_error = result;
        return result;
    }
    test_hook_smoke(report);
    test_non_one_passthrough(report);
    test_configuration_fallback(report);
    result = configure_current();
    if (result < 0) {
        report->fatal_error = result;
        return result;
    }
    test_cleanup_recreation(report);
    test_lifecycle(report);
    test_single_thread_timing(report);
    result = configure_current();
    if (result < 0) {
        report->fatal_error = result;
        return result;
    }

    PluginHarnessTestResult *owners_test = begin_test(report, "multithread_owner_runs");
    unsigned passed = 0;
    for (unsigned owners = 1; owners <= VYRP_MAX_OWNERS; ++owners) {
        run_owner_case(report, owners);
        if (report->owner_runs[owners - 1].passed)
            ++passed;
    }
    finish_test(owners_test, passed == VYRP_MAX_OWNER_RUNS ? 0 : VYRP_ERROR_TRACE,
                0, VYRP_MAX_OWNER_RUNS, passed, SIZE_MAX);

    int cleanup = cleanup_current();
    if (cleanup < 0 && !report->fatal_error)
        report->fatal_error = cleanup;
    return report->fatal_error;
}
