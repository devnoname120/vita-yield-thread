#include "vita_tests.h"
#include "../vita_yield_relay.h"

#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr/semaphore.h>
#include <psp2/kernel/threadmgr/thread.h>

#include <stdatomic.h>
#include <string.h>

#define DEVICE_PRIORITY VYR_DEVICE_PRIORITY
#define DEVICE_LOWER_PRIORITY 161
#define DEVICE_STACK_SIZE 0x10000
#define DEVICE_CPU VYR_DEVICE_AFFINITY_MASK
#define DEVICE_OTHER_CPU SCE_KERNEL_CPU_MASK_USER_1
#define DEVICE_WAIT_US 5000000U
#define DEVICE_LIFECYCLE_CYCLES 256

static atomic_size_t equal_index;
static atomic_uchar equal_atomic_trace[VYR_DEVICE_MAX_EQUAL_TRACE];
static atomic_int lower_ran;
static atomic_int wrong_owner_result;
static atomic_size_t round_index;
static atomic_uchar round_atomic_trace[VYR_DEVICE_MAX_ROUND_TRACE];
static atomic_int round_worker_results[VYR_DEVICE_OWNER_COUNT];
static atomic_int round_worker_cleanups[VYR_DEVICE_OWNER_COUNT];

static int first_error(int current, int candidate)
{
    return current ? current : candidate;
}

static DeviceTestResult *begin_test(DeviceReport *report, const char *name)
{
    if (!report || !name || report->test_count >= VYR_DEVICE_MAX_TESTS) {
        if (report && !report->fatal_error)
            report->fatal_error = VYR_DEVICE_ERROR_CAPACITY;
        return NULL;
    }
    DeviceTestResult *result = &report->tests[report->test_count++];
    *result = (DeviceTestResult){
        .name = name,
        .mismatch = SIZE_MAX,
    };
    return result;
}

static void finish_test(DeviceTestResult *result, int primary, int cleanup,
                        int64_t expected, int64_t observed, size_t mismatch)
{
    if (!result)
        return;
    result->primary_error = primary;
    result->cleanup_error = cleanup;
    result->expected = expected;
    result->observed = observed;
    result->mismatch = mismatch;
    result->passed = primary == 0 && cleanup == 0;
}

static int stop_after_cleanup_failure(DeviceReport *report)
{
    if (!report || !report->test_count)
        return 0;
    int cleanup = report->tests[report->test_count - 1].cleanup_error;
    if (cleanup >= 0)
        return 0;
    report->fatal_error = cleanup;
    return 1;
}

static int configure_current(void)
{
    SceUID thread = sceKernelGetThreadId();
    if (thread < 0)
        return thread;
    int result = sceKernelChangeThreadCpuAffinityMask(thread, DEVICE_CPU);
    if (result < 0)
        return result;
    result = sceKernelChangeThreadPriority(thread, DEVICE_PRIORITY);
    if (result < 0)
        return result;
    result = sceKernelGetThreadCurrentPriority();
    if (result < 0)
        return result;
    if (result != DEVICE_PRIORITY)
        return VYR_DEVICE_ERROR_ARGUMENT;
    result = sceKernelGetThreadCpuAffinityMask(thread);
    if (result < 0)
        return result;
    return result == DEVICE_CPU ? 0 : VYR_DEVICE_ERROR_ARGUMENT;
}

static int finish_thread(SceUID thread, int started, int *status)
{
    if (thread < 0)
        return 0;
    int wait_result = 0;
    if (started) {
        wait_result = sceKernelWaitThreadEnd(thread, status, NULL);
    }
    int delete_result = sceKernelDeleteThread(thread);
    return wait_result < 0 ? wait_result : delete_result;
}

static int create_started_thread(const char *name, SceKernelThreadEntry entry,
                                 int priority, int affinity,
                                 SceSize argument_size, void *arguments,
                                 SceUID *thread)
{
    if (!name || !entry || !thread)
        return VYR_DEVICE_ERROR_ARGUMENT;
    *thread = sceKernelCreateThread(name, entry, priority, DEVICE_STACK_SIZE,
                                    0, affinity, NULL);
    if (*thread < 0)
        return *thread;
    int result = sceKernelStartThread(*thread, argument_size, arguments);
    if (result < 0) {
        int cleanup = sceKernelDeleteThread(*thread);
        if (cleanup < 0)
            return cleanup;
        *thread = -1;
        return result;
    }
    return 0;
}

static int destroy_relay(VitaYieldRelay **relay)
{
    if (!relay || !*relay)
        return 0;
    int first = vitaYieldRelayDestroy(relay);
    if (first == 0 && *relay)
        return VYR_DEVICE_ERROR_RELAY_STATE;
    if (first < 0 && *relay)
        vitaYieldRelayDestroy(relay);
    return first;
}

static int create_relay(VitaYieldRelay **relay)
{
    if (!relay || *relay)
        return VYR_DEVICE_ERROR_ARGUMENT;
    int result = vitaYieldRelayCreate(relay);
    return result == 0 && !*relay ? VYR_DEVICE_ERROR_RELAY_STATE : result;
}

typedef struct RecordContext {
    uint8_t id;
    atomic_size_t *index;
    atomic_uchar *trace;
    size_t capacity;
    atomic_int *ran;
} RecordContext;

static int record_worker(SceSize bytes, void *arguments)
{
    if (bytes != sizeof(RecordContext) || !arguments)
        return VYR_DEVICE_ERROR_ARGUMENT;
    RecordContext context;
    memcpy(&context, arguments, sizeof(context));
    if (context.ran)
        atomic_store_explicit(context.ran, 1, memory_order_release);
    if (context.index) {
        size_t position = atomic_fetch_add_explicit(context.index, 1, memory_order_relaxed);
        if (!context.trace || position >= context.capacity)
            return VYR_DEVICE_ERROR_CAPACITY;
        atomic_store_explicit(&context.trace[position], context.id,
                              memory_order_release);
    }
    return 0;
}

typedef struct WrongOwnerContext {
    VitaYieldRelay *relay;
    atomic_int *result;
} WrongOwnerContext;

static int wrong_owner_worker(SceSize bytes, void *arguments)
{
    if (bytes != sizeof(WrongOwnerContext) || !arguments)
        return VYR_DEVICE_ERROR_ARGUMENT;
    WrongOwnerContext context;
    memcpy(&context, arguments, sizeof(context));
    if (!context.result)
        return VYR_DEVICE_ERROR_ARGUMENT;
    atomic_store_explicit(context.result, vitaYieldRelayYield(context.relay),
                          memory_order_release);
    return 0;
}

static void test_smoke(DeviceReport *report)
{
    DeviceTestResult *test = begin_test(report, "smoke_no_peer");
    VitaYieldRelay *relay = NULL;
    int primary = create_relay(&relay);
    if (primary == 0)
        primary = vitaYieldRelayYield(relay);
    int cleanup = destroy_relay(&relay);
    finish_test(test, primary, cleanup, 0, primary, SIZE_MAX);
}

static void test_equal_fifo(DeviceReport *report)
{
    DeviceTestResult *test = begin_test(report, "equal_priority_fifo");
    VitaYieldRelay *relay = NULL;
    SceUID threads[VYR_DEVICE_MAX_EQUAL_TRACE] = {-1, -1, -1};
    int started[VYR_DEVICE_MAX_EQUAL_TRACE] = {0};
    int primary = create_relay(&relay);
    int cleanup = 0;
    atomic_store_explicit(&equal_index, 0, memory_order_relaxed);
    for (size_t i = 0; i < VYR_DEVICE_MAX_EQUAL_TRACE; ++i)
        atomic_store_explicit(&equal_atomic_trace[i], 0xFF, memory_order_relaxed);
    RecordContext contexts[VYR_DEVICE_MAX_EQUAL_TRACE];
    if (primary == 0) {
        for (size_t i = 0; i < VYR_DEVICE_MAX_EQUAL_TRACE; ++i) {
            contexts[i] = (RecordContext){
                .id = (uint8_t)i,
                .index = &equal_index,
                .trace = equal_atomic_trace,
                .capacity = VYR_DEVICE_MAX_EQUAL_TRACE,
            };
            int result = create_started_thread("VYR equal peer", record_worker,
                                               DEVICE_PRIORITY, DEVICE_CPU,
                                               sizeof(contexts[i]), &contexts[i],
                                               &threads[i]);
            if (result < 0) {
                primary = result;
                break;
            }
            started[i] = 1;
        }
    }
    size_t before = atomic_load_explicit(&equal_index, memory_order_acquire);
    if (primary == 0 && before != 0)
        primary = VYR_DEVICE_ERROR_PREEMPTED;
    if (primary == 0)
        primary = vitaYieldRelayYield(relay);
    size_t observed = atomic_load_explicit(&equal_index, memory_order_acquire);
    size_t copied = observed < VYR_DEVICE_MAX_EQUAL_TRACE ?
                    observed : VYR_DEVICE_MAX_EQUAL_TRACE;
    for (size_t i = 0; i < copied; ++i)
        report->equal_trace[i] = atomic_load_explicit(&equal_atomic_trace[i],
                                                       memory_order_acquire);
    size_t mismatch = SIZE_MAX;
    if (primary == 0 && (observed != VYR_DEVICE_MAX_EQUAL_TRACE ||
                         harness_validate_round_robin(report->equal_trace, observed,
                                                      VYR_DEVICE_MAX_EQUAL_TRACE,
                                                      &mismatch) < 0))
        primary = VYR_DEVICE_ERROR_TRACE;
    report->equal_trace_count = copied;
    for (size_t i = 0; i < VYR_DEVICE_MAX_EQUAL_TRACE; ++i) {
        int status = 0;
        cleanup = first_error(cleanup, finish_thread(threads[i], started[i], &status));
        if (status < 0)
            primary = first_error(primary, status);
    }
    cleanup = first_error(cleanup, destroy_relay(&relay));
    finish_test(test, primary, cleanup, VYR_DEVICE_MAX_EQUAL_TRACE,
                observed, mismatch);
}

static void test_lower_priority(DeviceReport *report)
{
    DeviceTestResult *test = begin_test(report, "lower_priority_exclusion");
    VitaYieldRelay *relay = NULL;
    SceUID thread = -1;
    int started = 0;
    atomic_store_explicit(&lower_ran, 0, memory_order_relaxed);
    RecordContext context = {.ran = &lower_ran};
    int primary = create_relay(&relay);
    if (primary == 0) {
        primary = create_started_thread("VYR lower peer", record_worker,
                                        DEVICE_LOWER_PRIORITY, DEVICE_CPU,
                                        sizeof(context), &context, &thread);
        if (primary == 0)
            started = 1;
    }
    if (primary == 0 && atomic_load_explicit(&lower_ran, memory_order_acquire) != 0)
        primary = VYR_DEVICE_ERROR_PREEMPTED;
    if (primary == 0)
        primary = vitaYieldRelayYield(relay);
    int observed_before_wait = atomic_load_explicit(&lower_ran, memory_order_acquire);
    if (primary == 0 && observed_before_wait != 0)
        primary = VYR_DEVICE_ERROR_TRACE;
    int status = 0;
    int cleanup = finish_thread(thread, started, &status);
    int observed_after_wait = atomic_load_explicit(&lower_ran, memory_order_acquire);
    if (primary == 0 && observed_after_wait != 1)
        primary = VYR_DEVICE_ERROR_TRACE;
    if (status < 0)
        primary = first_error(primary, status);
    cleanup = first_error(cleanup, destroy_relay(&relay));
    finish_test(test, primary, cleanup, 0, observed_before_wait, SIZE_MAX);
}

static void test_wrong_owner(DeviceReport *report)
{
    DeviceTestResult *test = begin_test(report, "wrong_owner_guard");
    VitaYieldRelay *relay = NULL;
    SceUID thread = -1;
    int started = 0;
    atomic_store_explicit(&wrong_owner_result, VYR_DEVICE_ERROR_ARGUMENT,
                          memory_order_relaxed);
    WrongOwnerContext context = {.result = &wrong_owner_result};
    int primary = create_relay(&relay);
    context.relay = relay;
    if (primary == 0) {
        primary = create_started_thread("VYR wrong owner", wrong_owner_worker,
                                        DEVICE_PRIORITY, DEVICE_CPU,
                                        sizeof(context), &context, &thread);
        if (primary == 0)
            started = 1;
    }
    int status = 0;
    int cleanup = finish_thread(thread, started, &status);
    int observed = atomic_load_explicit(&wrong_owner_result, memory_order_acquire);
    if (primary == 0 && observed != VYR_OWNER)
        primary = observed < 0 ? observed : VYR_DEVICE_ERROR_TRACE;
    if (primary == 0)
        primary = vitaYieldRelayYield(relay);
    if (status < 0)
        primary = first_error(primary, status);
    cleanup = first_error(cleanup, destroy_relay(&relay));
    finish_test(test, primary, cleanup, VYR_OWNER, observed, SIZE_MAX);
}

static void test_affinity_drift(DeviceReport *report)
{
    DeviceTestResult *test = begin_test(report, "affinity_drift_guard");
    VitaYieldRelay *relay = NULL;
    SceUID current = sceKernelGetThreadId();
    int primary = current < 0 ? current : create_relay(&relay);
    int observed = VYR_DEVICE_ERROR_ARGUMENT;
    if (primary == 0)
        primary = harness_normalize_nonnegative_status(
            sceKernelChangeThreadCpuAffinityMask(current, DEVICE_OTHER_CPU));
    if (primary == 0) {
        observed = vitaYieldRelayYield(relay);
        if (observed != VYR_CONFIGURATION)
            primary = observed < 0 ? observed : VYR_DEVICE_ERROR_TRACE;
    }
    int restore = current < 0 ? 0 : harness_normalize_nonnegative_status(
        sceKernelChangeThreadCpuAffinityMask(current, DEVICE_CPU));
    primary = first_error(primary, restore);
    if (primary == 0)
        primary = vitaYieldRelayYield(relay);
    int cleanup = destroy_relay(&relay);
    finish_test(test, primary, cleanup, VYR_CONFIGURATION, observed, SIZE_MAX);
}

static void test_priority_drift(DeviceReport *report)
{
    DeviceTestResult *test = begin_test(report, "priority_drift_guard");
    VitaYieldRelay *relay = NULL;
    SceUID current = sceKernelGetThreadId();
    int primary = current < 0 ? current : create_relay(&relay);
    int observed = VYR_DEVICE_ERROR_ARGUMENT;
    if (primary == 0)
        primary = sceKernelChangeThreadPriority(current, DEVICE_LOWER_PRIORITY);
    if (primary == 0) {
        observed = vitaYieldRelayYield(relay);
        if (observed != VYR_CONFIGURATION)
            primary = observed < 0 ? observed : VYR_DEVICE_ERROR_TRACE;
    }
    int restore = current < 0 ? 0 : sceKernelChangeThreadPriority(current, DEVICE_PRIORITY);
    primary = first_error(primary, restore);
    if (primary == 0)
        primary = vitaYieldRelayYield(relay);
    int cleanup = destroy_relay(&relay);
    finish_test(test, primary, cleanup, VYR_CONFIGURATION, observed, SIZE_MAX);
}

static void test_lifecycle(DeviceReport *report)
{
    DeviceTestResult *test = begin_test(report, "lifecycle_stress");
    int primary = 0;
    int cleanup = 0;
    size_t completed = 0;
    for (; completed < DEVICE_LIFECYCLE_CYCLES; ++completed) {
        VitaYieldRelay *relay = NULL;
        int result = create_relay(&relay);
        if (result == 0)
            result = vitaYieldRelayYield(relay);
        int destroyed = destroy_relay(&relay);
        cleanup = first_error(cleanup, destroyed);
        if (result < 0) {
            primary = result;
            break;
        }
        if (destroyed < 0)
            break;
    }
    if (primary == 0 && cleanup == 0 && completed != DEVICE_LIFECYCLE_CYCLES)
        primary = VYR_DEVICE_ERROR_TRACE;
    finish_test(test, primary, cleanup, DEVICE_LIFECYCLE_CYCLES,
                completed, SIZE_MAX);
}

typedef struct RoundOwnerContext {
    uint8_t id;
    SceUID ready;
    SceUID start;
    unsigned rounds;
    atomic_size_t *index;
    atomic_uchar *trace;
    size_t capacity;
    atomic_int *result;
    atomic_int *cleanup;
} RoundOwnerContext;

static int round_owner_worker(SceSize bytes, void *arguments)
{
    if (bytes != sizeof(RoundOwnerContext) || !arguments)
        return VYR_DEVICE_ERROR_ARGUMENT;
    RoundOwnerContext context;
    memcpy(&context, arguments, sizeof(context));
    int primary = 0;
    int cleanup = 0;
    VitaYieldRelay *relay = NULL;
    primary = create_relay(&relay);
    int result = sceKernelSignalSema(context.ready, 1);
    primary = first_error(primary, result);
    SceUInt timeout = DEVICE_WAIT_US;
    result = sceKernelWaitSema(context.start, 1, &timeout);
    primary = first_error(primary, result);
    for (unsigned i = 0; primary == 0 && i < context.rounds; ++i) {
        size_t position = atomic_fetch_add_explicit(context.index, 1, memory_order_relaxed);
        if (position >= context.capacity) {
            primary = VYR_DEVICE_ERROR_CAPACITY;
            break;
        }
        atomic_store_explicit(&context.trace[position], context.id,
                              memory_order_release);
        primary = vitaYieldRelayYield(relay);
    }
    cleanup = destroy_relay(&relay);
    if (context.result)
        atomic_store_explicit(context.result, primary, memory_order_release);
    if (context.cleanup)
        atomic_store_explicit(context.cleanup, cleanup, memory_order_release);
    return primary ? primary : cleanup;
}

static void test_round_robin(DeviceReport *report)
{
    DeviceTestResult *test = begin_test(report, "three_owner_round_robin");
    SceUID ready = sceKernelCreateSema("VYR owners ready", 0, 0,
                                       VYR_DEVICE_OWNER_COUNT, NULL);
    SceUID start = ready < 0 ? -1 : sceKernelCreateSema("VYR owners start", 0, 0,
                                                        VYR_DEVICE_OWNER_COUNT, NULL);
    int primary = ready < 0 ? ready : start < 0 ? start : 0;
    int cleanup = 0;
    SceUID threads[VYR_DEVICE_OWNER_COUNT] = {-1, -1, -1};
    int started[VYR_DEVICE_OWNER_COUNT] = {0};
    RoundOwnerContext contexts[VYR_DEVICE_OWNER_COUNT];
    for (unsigned i = 0; i < VYR_DEVICE_OWNER_COUNT; ++i) {
        atomic_store_explicit(&round_worker_results[i], 0, memory_order_relaxed);
        atomic_store_explicit(&round_worker_cleanups[i], 0, memory_order_relaxed);
    }
    atomic_store_explicit(&round_index, 0, memory_order_relaxed);
    for (size_t i = 0; i < VYR_DEVICE_MAX_ROUND_TRACE; ++i)
        atomic_store_explicit(&round_atomic_trace[i], 0xFF, memory_order_relaxed);
    if (primary == 0) {
        for (unsigned i = 0; i < VYR_DEVICE_OWNER_COUNT; ++i) {
            contexts[i] = (RoundOwnerContext){
                .id = (uint8_t)i,
                .ready = ready,
                .start = start,
                .rounds = VYR_DEVICE_OWNER_ROUNDS,
                .index = &round_index,
                .trace = round_atomic_trace,
                .capacity = VYR_DEVICE_MAX_ROUND_TRACE,
                .result = &round_worker_results[i],
                .cleanup = &round_worker_cleanups[i],
            };
            int result = create_started_thread("VYR round owner", round_owner_worker,
                                               DEVICE_PRIORITY, DEVICE_CPU,
                                               sizeof(contexts[i]), &contexts[i],
                                               &threads[i]);
            if (result < 0) {
                primary = result;
                break;
            }
            started[i] = 1;
        }
    }
    unsigned started_count = 0;
    for (unsigned i = 0; i < VYR_DEVICE_OWNER_COUNT; ++i)
        started_count += started[i] != 0;
    if (started_count) {
        if (primary == 0) {
            SceUInt timeout = DEVICE_WAIT_US;
            primary = sceKernelWaitSema(ready, (int)started_count, &timeout);
        }
        int released = sceKernelSignalSema(start, (int)started_count);
        primary = first_error(primary, released);
    }
    for (unsigned i = 0; i < VYR_DEVICE_OWNER_COUNT; ++i) {
        int status = 0;
        cleanup = first_error(cleanup, finish_thread(threads[i], started[i], &status));
        primary = first_error(primary, atomic_load_explicit(&round_worker_results[i],
                                                            memory_order_acquire));
        cleanup = first_error(cleanup, atomic_load_explicit(&round_worker_cleanups[i],
                                                            memory_order_acquire));
        if (status < 0)
            primary = first_error(primary, status);
    }
    if (start >= 0)
        cleanup = first_error(cleanup, sceKernelDeleteSema(start));
    if (ready >= 0)
        cleanup = first_error(cleanup, sceKernelDeleteSema(ready));
    size_t observed = atomic_load_explicit(&round_index, memory_order_acquire);
    size_t copied = observed < VYR_DEVICE_MAX_ROUND_TRACE ?
                    observed : VYR_DEVICE_MAX_ROUND_TRACE;
    for (size_t i = 0; i < copied; ++i)
        report->round_trace[i] = atomic_load_explicit(&round_atomic_trace[i],
                                                       memory_order_acquire);
    report->round_trace_count = copied;
    size_t mismatch = SIZE_MAX;
    if (primary == 0 && (observed != VYR_DEVICE_MAX_ROUND_TRACE ||
                         harness_validate_round_robin(report->round_trace,
                                                      observed,
                                                      VYR_DEVICE_OWNER_COUNT,
                                                      &mismatch) < 0))
        primary = VYR_DEVICE_ERROR_TRACE;
    finish_test(test, primary, cleanup, VYR_DEVICE_MAX_ROUND_TRACE,
                observed, mismatch);
}

static int clock_now(uint64_t *value)
{
    if (!value)
        return VYR_DEVICE_ERROR_ARGUMENT;
    SceInt64 now = sceKernelGetSystemTimeWide();
    if (now < 0)
        return VYR_DEVICE_ERROR_CLOCK;
    *value = (uint64_t)now;
    return 0;
}

static int record_delta(uint64_t before, uint64_t after, uint64_t *sample)
{
    if (!sample || after < before)
        return VYR_DEVICE_ERROR_CLOCK;
    *sample = after - before;
    return 0;
}

static void test_timing(DeviceReport *report)
{
    DeviceTestResult *test = begin_test(report, "timing");
    VitaYieldRelay *relay = NULL;
    int primary = create_relay(&relay);
    int cleanup = 0;
    uint64_t relay_samples[VYR_DEVICE_RELAY_TIMING_SAMPLES];
    uint64_t delay_samples[VYR_DEVICE_DELAY_TIMING_SAMPLES];
    uint64_t baseline_samples[VYR_DEVICE_BASELINE_TIMING_SAMPLES];
    for (unsigned i = 0; primary == 0 && i < 64; ++i)
        primary = vitaYieldRelayYield(relay);
    for (unsigned i = 0; primary == 0 && i < 8; ++i)
        primary = sceKernelDelayThread(VYR_DEVICE_DELAY_REQUEST_US);
    for (size_t i = 0; primary == 0 && i < VYR_DEVICE_BASELINE_TIMING_SAMPLES; ++i) {
        uint64_t before = 0, after = 0;
        primary = clock_now(&before);
        if (primary == 0)
            primary = clock_now(&after);
        if (primary == 0)
            primary = record_delta(before, after, &baseline_samples[i]);
        if (primary == 0)
            report->baseline_timing_count = i + 1;
    }
    for (size_t i = 0; primary == 0 && i < VYR_DEVICE_RELAY_TIMING_SAMPLES; ++i) {
        uint64_t before = 0, after = 0;
        primary = clock_now(&before);
        if (primary == 0)
            primary = vitaYieldRelayYield(relay);
        if (primary == 0)
            primary = clock_now(&after);
        if (primary == 0)
            primary = record_delta(before, after, &relay_samples[i]);
        if (primary == 0)
            report->relay_timing_count = i + 1;
    }
    for (size_t i = 0; primary == 0 && i < VYR_DEVICE_DELAY_TIMING_SAMPLES; ++i) {
        uint64_t before = 0, after = 0;
        primary = clock_now(&before);
        if (primary == 0)
            primary = sceKernelDelayThread(VYR_DEVICE_DELAY_REQUEST_US);
        if (primary == 0)
            primary = clock_now(&after);
        if (primary == 0)
            primary = record_delta(before, after, &delay_samples[i]);
        if (primary == 0)
            report->delay_timing_count = i + 1;
    }
    if (primary == 0)
        primary = harness_compute_stats(baseline_samples,
                                        report->baseline_timing_count,
                                        &report->baseline_timing);
    if (primary == 0)
        primary = harness_compute_stats(relay_samples,
                                        report->relay_timing_count,
                                        &report->relay_timing);
    if (primary == 0)
        primary = harness_compute_stats(delay_samples,
                                        report->delay_timing_count,
                                        &report->delay_timing);
    cleanup = destroy_relay(&relay);
    int64_t expected = VYR_DEVICE_BASELINE_TIMING_SAMPLES +
                       VYR_DEVICE_RELAY_TIMING_SAMPLES +
                       VYR_DEVICE_DELAY_TIMING_SAMPLES;
    int64_t observed = (int64_t)(report->baseline_timing_count +
                                 report->relay_timing_count +
                                 report->delay_timing_count);
    finish_test(test, primary, cleanup, expected, observed, SIZE_MAX);
}

int vyr_run_device_tests(DeviceReport *report)
{
    if (!report)
        return VYR_DEVICE_ERROR_ARGUMENT;
    memset(report, 0, sizeof(*report));
    int result = configure_current();
    if (result < 0) {
        report->fatal_error = result;
        return result;
    }
    test_smoke(report);
    if (stop_after_cleanup_failure(report))
        return report->fatal_error;
    test_equal_fifo(report);
    if (stop_after_cleanup_failure(report))
        return report->fatal_error;
    test_lower_priority(report);
    if (stop_after_cleanup_failure(report))
        return report->fatal_error;
    test_wrong_owner(report);
    if (stop_after_cleanup_failure(report))
        return report->fatal_error;
    test_affinity_drift(report);
    if (stop_after_cleanup_failure(report))
        return report->fatal_error;
    result = configure_current();
    if (result < 0) {
        report->fatal_error = result;
        return result;
    }
    test_priority_drift(report);
    if (stop_after_cleanup_failure(report))
        return report->fatal_error;
    result = configure_current();
    if (result < 0) {
        report->fatal_error = result;
        return result;
    }
    test_lifecycle(report);
    if (stop_after_cleanup_failure(report))
        return report->fatal_error;
    test_round_robin(report);
    if (stop_after_cleanup_failure(report))
        return report->fatal_error;
    result = configure_current();
    if (result < 0) {
        report->fatal_error = result;
        return result;
    }
    test_timing(report);
    if (stop_after_cleanup_failure(report))
        return report->fatal_error;
    return 0;
}

