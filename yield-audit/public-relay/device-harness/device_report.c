#include "device_report.h"

#include <stdarg.h>
#include <stdio.h>

#ifndef VYR_RELAY_SOURCE_SHA256
#define VYR_RELAY_SOURCE_SHA256 "unknown"
#endif
#ifndef VYR_HARNESS_SOURCE_SHA256
#define VYR_HARNESS_SOURCE_SHA256 "unknown"
#endif

static int report_shape_valid(const DeviceReport *report)
{
    if (!report || report->test_count > VYR_DEVICE_MAX_TESTS ||
        report->equal_trace_count > VYR_DEVICE_MAX_EQUAL_TRACE ||
        report->round_trace_count > VYR_DEVICE_MAX_ROUND_TRACE ||
        report->relay_timing_count > VYR_DEVICE_RELAY_TIMING_SAMPLES ||
        report->delay_timing_count > VYR_DEVICE_DELAY_TIMING_SAMPLES ||
        report->baseline_timing_count > VYR_DEVICE_BASELINE_TIMING_SAMPLES)
        return 0;
    for (size_t i = 0; i < report->test_count; ++i) {
        if (!report->tests[i].name)
            return 0;
    }
    return 1;
}

int vyr_report_passed(const DeviceReport *report)
{
    if (!report_shape_valid(report) || report->fatal_error || !report->test_count)
        return 0;
    for (size_t i = 0; i < report->test_count; ++i) {
        if (!report->tests[i].passed)
            return 0;
    }
    return 1;
}

static int json_stats(HarnessJson *json, size_t count, const HarnessStats *stats)
{
    if (harness_json_append(json, "{\"count\":") < 0 ||
        harness_json_append_u64(json, count) < 0 ||
        harness_json_append(json, ",\"minimum_us\":") < 0 ||
        harness_json_append_u64(json, stats->minimum) < 0 ||
        harness_json_append(json, ",\"median_us\":") < 0 ||
        harness_json_append_u64(json, stats->median) < 0 ||
        harness_json_append(json, ",\"p95_us\":") < 0 ||
        harness_json_append_u64(json, stats->p95) < 0 ||
        harness_json_append(json, ",\"p99_us\":") < 0 ||
        harness_json_append_u64(json, stats->p99) < 0 ||
        harness_json_append(json, ",\"maximum_us\":") < 0 ||
        harness_json_append_u64(json, stats->maximum) < 0 ||
        harness_json_append(json, ",\"mean_us\":") < 0 ||
        harness_json_append_u64(json, stats->mean) < 0 ||
        harness_json_append(json, "}") < 0)
        return -1;
    return 0;
}

static int json_trace(HarnessJson *json, const uint8_t *trace, size_t count)
{
    if (harness_json_append(json, "[") < 0)
        return -1;
    for (size_t i = 0; i < count; ++i) {
        if ((i && harness_json_append(json, ",") < 0) ||
            harness_json_append_u64(json, trace[i]) < 0)
            return -1;
    }
    return harness_json_append(json, "]");
}

int vyr_format_device_report(const DeviceReport *report, char *json, size_t capacity)
{
    if (!report_shape_valid(report) || !json || !capacity)
        return VYR_DEVICE_ERROR_ARGUMENT;
    HarnessJson builder;
    harness_json_init(&builder, json, capacity);
    if (harness_json_append(&builder, "{\"schema\":1,\"title_id\":") < 0 ||
        harness_json_append_string(&builder, VYR_DEVICE_TITLE_ID) < 0 ||
        harness_json_append(&builder, ",\"name\":") < 0 ||
        harness_json_append_string(&builder, VYR_DEVICE_APP_NAME) < 0 ||
        harness_json_append(&builder, ",\"version\":") < 0 ||
        harness_json_append_string(&builder, VYR_DEVICE_VERSION) < 0 ||
        harness_json_append(&builder, ",\"relay_source_sha256\":") < 0 ||
        harness_json_append_string(&builder, VYR_RELAY_SOURCE_SHA256) < 0 ||
        harness_json_append(&builder, ",\"harness_source_sha256\":") < 0 ||
        harness_json_append_string(&builder, VYR_HARNESS_SOURCE_SHA256) < 0 ||
        harness_json_append(&builder, ",\"configuration\":{\"priority\":") < 0 ||
        harness_json_append_i64(&builder, VYR_DEVICE_PRIORITY) < 0 ||
        harness_json_append(&builder, ",\"affinity_mask\":") < 0 ||
        harness_json_append_u64(&builder, VYR_DEVICE_AFFINITY_MASK) < 0 ||
        harness_json_append(&builder, ",\"cpu_index\":") < 0 ||
        harness_json_append_i64(&builder, VYR_DEVICE_CPU_INDEX) < 0 ||
        harness_json_append(&builder, ",\"time_source\":") < 0 ||
        harness_json_append_string(&builder, VYR_DEVICE_TIME_SOURCE) < 0 ||
        harness_json_append(&builder, ",\"time_unit\":") < 0 ||
        harness_json_append_string(&builder, VYR_DEVICE_TIME_UNIT) < 0 ||
        harness_json_append(&builder, ",\"delay_function_nid\":") < 0 ||
        harness_json_append_string(&builder, VYR_DEVICE_DELAY_FUNCTION_NID) < 0 ||
        harness_json_append(&builder, ",\"delay_requested_us\":") < 0 ||
        harness_json_append_i64(&builder, VYR_DEVICE_DELAY_REQUEST_US) < 0 ||
        harness_json_append(&builder, "}") < 0 ||
        harness_json_append(&builder, ",\"overall_pass\":") < 0 ||
        harness_json_append(&builder, vyr_report_passed(report) ? "true" : "false") < 0 ||
        harness_json_append(&builder, ",\"fatal_error\":") < 0 ||
        harness_json_append_i64(&builder, report->fatal_error) < 0 ||
        harness_json_append(&builder, ",\"tests\":[") < 0)
        return VYR_DEVICE_ERROR_REPORT;
    for (size_t i = 0; i < report->test_count; ++i) {
        const DeviceTestResult *test = &report->tests[i];
        if ((i && harness_json_append(&builder, ",") < 0) ||
            harness_json_append(&builder, "{\"name\":") < 0 ||
            harness_json_append_string(&builder, test->name) < 0 ||
            harness_json_append(&builder, ",\"passed\":") < 0 ||
            harness_json_append(&builder, test->passed ? "true" : "false") < 0 ||
            harness_json_append(&builder, ",\"primary_error\":") < 0 ||
            harness_json_append_i64(&builder, test->primary_error) < 0 ||
            harness_json_append(&builder, ",\"cleanup_error\":") < 0 ||
            harness_json_append_i64(&builder, test->cleanup_error) < 0 ||
            harness_json_append(&builder, ",\"expected\":") < 0 ||
            harness_json_append_i64(&builder, test->expected) < 0 ||
            harness_json_append(&builder, ",\"observed\":") < 0 ||
            harness_json_append_i64(&builder, test->observed) < 0 ||
            harness_json_append(&builder, ",\"mismatch\":") < 0)
            return VYR_DEVICE_ERROR_REPORT;
        if (test->mismatch == SIZE_MAX) {
            if (harness_json_append(&builder, "null") < 0)
                return VYR_DEVICE_ERROR_REPORT;
        } else if (harness_json_append_u64(&builder, test->mismatch) < 0) {
            return VYR_DEVICE_ERROR_REPORT;
        }
        if (harness_json_append(&builder, "}") < 0)
            return VYR_DEVICE_ERROR_REPORT;
    }
    if (harness_json_append(&builder, "],\"equal_trace\":") < 0 ||
        json_trace(&builder, report->equal_trace, report->equal_trace_count) < 0 ||
        harness_json_append(&builder, ",\"round_trace\":") < 0 ||
        json_trace(&builder, report->round_trace, report->round_trace_count) < 0 ||
        harness_json_append(&builder, ",\"timing\":{\"baseline\":") < 0 ||
        json_stats(&builder, report->baseline_timing_count, &report->baseline_timing) < 0 ||
        harness_json_append(&builder, ",\"relay\":") < 0 ||
        json_stats(&builder, report->relay_timing_count, &report->relay_timing) < 0 ||
        harness_json_append(&builder, ",\"delay_request_200us\":") < 0 ||
        json_stats(&builder, report->delay_timing_count, &report->delay_timing) < 0 ||
        harness_json_append(&builder, ",\"relay_adjusted_mean_us\":") < 0)
        return VYR_DEVICE_ERROR_REPORT;
    uint64_t relay_adjusted = report->relay_timing.mean > report->baseline_timing.mean ?
                              report->relay_timing.mean - report->baseline_timing.mean : 0;
    uint64_t delay_adjusted = report->delay_timing.mean > report->baseline_timing.mean ?
                              report->delay_timing.mean - report->baseline_timing.mean : 0;
    if (harness_json_append_u64(&builder, relay_adjusted) < 0 ||
        harness_json_append(&builder, ",\"delay_adjusted_mean_us\":") < 0 ||
        harness_json_append_u64(&builder, delay_adjusted) < 0 ||
        harness_json_append(&builder, "}}") < 0)
        return VYR_DEVICE_ERROR_REPORT;
    return builder.failed ? VYR_DEVICE_ERROR_REPORT : 0;
}

static int summary_append(char *text, size_t capacity, size_t *length,
                          const char *format, ...)
{
    if (!text || !capacity || !length || *length >= capacity)
        return -1;
    va_list arguments;
    va_start(arguments, format);
    int written = vsnprintf(text + *length, capacity - *length, format, arguments);
    va_end(arguments);
    if (written < 0 || (size_t)written >= capacity - *length)
        return -1;
    *length += (size_t)written;
    return 0;
}

int vyr_format_device_summary(const DeviceReport *report, char *text, size_t capacity)
{
    if (!report_shape_valid(report) || !text || !capacity)
        return VYR_DEVICE_ERROR_ARGUMENT;
    size_t length = 0;
    text[0] = '\0';
    if (summary_append(text, capacity, &length,
                       "%s\nOverall: %s\nFatal error: %d\n",
                       VYR_DEVICE_APP_NAME,
                       vyr_report_passed(report) ? "PASS" : "FAIL",
                       report->fatal_error) < 0)
        return VYR_DEVICE_ERROR_REPORT;
    for (size_t i = 0; i < report->test_count; ++i) {
        const DeviceTestResult *test = &report->tests[i];
        if (summary_append(text, capacity, &length,
                           "%s: %s primary=%d cleanup=%d expected=%lld observed=%lld\n",
                           test->name, test->passed ? "PASS" : "FAIL",
                           test->primary_error, test->cleanup_error,
                           (long long)test->expected,
                           (long long)test->observed) < 0)
            return VYR_DEVICE_ERROR_REPORT;
    }
    if (summary_append(text, capacity, &length,
                       "Relay latency us: min=%llu median=%llu p95=%llu p99=%llu max=%llu mean=%llu\n"
                       "Delay(200) us: min=%llu median=%llu p95=%llu p99=%llu max=%llu mean=%llu\n",
                       (unsigned long long)report->relay_timing.minimum,
                       (unsigned long long)report->relay_timing.median,
                       (unsigned long long)report->relay_timing.p95,
                       (unsigned long long)report->relay_timing.p99,
                       (unsigned long long)report->relay_timing.maximum,
                       (unsigned long long)report->relay_timing.mean,
                       (unsigned long long)report->delay_timing.minimum,
                       (unsigned long long)report->delay_timing.median,
                       (unsigned long long)report->delay_timing.p95,
                       (unsigned long long)report->delay_timing.p99,
                       (unsigned long long)report->delay_timing.maximum,
                       (unsigned long long)report->delay_timing.mean) < 0)
        return VYR_DEVICE_ERROR_REPORT;
    return 0;
}
