#include "plugin_report.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static int valid_identity(const char *identity)
{
    if (!identity || strlen(identity) != 64)
        return 0;
    for (unsigned i = 0; i < 64; ++i) {
        char value = identity[i];
        if (!((value >= '0' && value <= '9') ||
              (value >= 'a' && value <= 'f')))
            return 0;
    }
    return 1;
}

int vyrp_identity_matches(const char *observed, const char *expected)
{
    return valid_identity(observed) && valid_identity(expected) &&
           strcmp(observed, expected) == 0;
}

static int report_shape_valid(const PluginHarnessReport *report)
{
    if (!report || report->test_count > VYRP_MAX_TESTS ||
        report->owner_run_count > VYRP_MAX_OWNER_RUNS ||
        report->observed_plugin_source_sha256[VYRP_PLUGIN_IDENTITY_CAPACITY - 1] != '\0' ||
        report->baseline_count > VYRP_MAX_TIMING_SAMPLES ||
        report->tls_lookup_count > VYRP_MAX_TIMING_SAMPLES ||
        report->thread_id_count > VYRP_MAX_TIMING_SAMPLES ||
        report->direct_steady_count > VYRP_MAX_TIMING_SAMPLES ||
        report->hooked_steady_count > VYRP_MAX_TIMING_SAMPLES ||
        report->delay2_count > VYRP_MAX_TIMING_SAMPLES ||
        report->delay200_count > VYRP_MAX_TIMING_SAMPLES)
        return 0;
    for (size_t i = 0; i < report->test_count; ++i) {
        if (!report->tests[i].name)
            return 0;
    }
    for (size_t i = 0; i < report->owner_run_count; ++i) {
        const PluginOwnerRun *run = &report->owner_runs[i];
        if (!run->owners || run->owners > VYRP_MAX_OWNERS ||
            run->first_call_count > run->owners ||
            run->trace_count > VYRP_MAX_TRACE ||
            run->steady_count > VYRP_MAX_TIMING_SAMPLES)
            return 0;
    }
    return 1;
}

int vyrp_report_passed(const PluginHarnessReport *report)
{
    if (!report_shape_valid(report) || report->fatal_error || !report->test_count ||
        report->owner_run_count != VYRP_MAX_OWNER_RUNS)
        return 0;
    for (size_t i = 0; i < report->test_count; ++i) {
        if (!report->tests[i].passed)
            return 0;
    }
    for (size_t i = 0; i < report->owner_run_count; ++i) {
        if (!report->owner_runs[i].passed)
            return 0;
    }
    return 1;
}

static int json_stats(HarnessJson *json, size_t count, const HarnessStats *stats)
{
    return harness_json_append(json, "{\"count\":") < 0 ||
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
           harness_json_append(json, "}") < 0 ? -1 : 0;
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

static int json_u64_array(HarnessJson *json, const uint64_t *values, size_t count)
{
    if (harness_json_append(json, "[") < 0)
        return -1;
    for (size_t i = 0; i < count; ++i) {
        if ((i && harness_json_append(json, ",") < 0) ||
            harness_json_append_u64(json, values[i]) < 0)
            return -1;
    }
    return harness_json_append(json, "]");
}

static int json_test(HarnessJson *json, const PluginHarnessTestResult *test)
{
    if (harness_json_append(json, "{\"name\":") < 0 ||
        harness_json_append_string(json, test->name) < 0 ||
        harness_json_append(json, ",\"passed\":") < 0 ||
        harness_json_append(json, test->passed ? "true" : "false") < 0 ||
        harness_json_append(json, ",\"primary_error\":") < 0 ||
        harness_json_append_i64(json, test->primary_error) < 0 ||
        harness_json_append(json, ",\"cleanup_error\":") < 0 ||
        harness_json_append_i64(json, test->cleanup_error) < 0 ||
        harness_json_append(json, ",\"expected\":") < 0 ||
        harness_json_append_i64(json, test->expected) < 0 ||
        harness_json_append(json, ",\"observed\":") < 0 ||
        harness_json_append_i64(json, test->observed) < 0 ||
        harness_json_append(json, ",\"mismatch\":") < 0)
        return -1;
    if (test->mismatch == SIZE_MAX) {
        if (harness_json_append(json, "null") < 0)
            return -1;
    } else if (harness_json_append_u64(json, test->mismatch) < 0) {
        return -1;
    }
    return harness_json_append(json, "}");
}

static int json_owner_run(HarnessJson *json, const PluginOwnerRun *run)
{
    if (harness_json_append(json, "{\"owners\":") < 0 ||
        harness_json_append_u64(json, run->owners) < 0 ||
        harness_json_append(json, ",\"rounds\":") < 0 ||
        harness_json_append_u64(json, run->rounds) < 0 ||
        harness_json_append(json, ",\"passed\":") < 0 ||
        harness_json_append(json, run->passed ? "true" : "false") < 0 ||
        harness_json_append(json, ",\"primary_error\":") < 0 ||
        harness_json_append_i64(json, run->primary_error) < 0 ||
        harness_json_append(json, ",\"cleanup_error\":") < 0 ||
        harness_json_append_i64(json, run->cleanup_error) < 0 ||
        harness_json_append(json, ",\"mismatch\":") < 0)
        return -1;
    if (run->mismatch == SIZE_MAX) {
        if (harness_json_append(json, "null") < 0)
            return -1;
    } else if (harness_json_append_u64(json, run->mismatch) < 0) {
        return -1;
    }
    if (harness_json_append(json, ",\"live_before\":") < 0 ||
        harness_json_append_u64(json, run->live_before) < 0 ||
        harness_json_append(json, ",\"live_peak\":") < 0 ||
        harness_json_append_u64(json, run->live_peak) < 0 ||
        harness_json_append(json, ",\"live_after\":") < 0 ||
        harness_json_append_u64(json, run->live_after) < 0 ||
        harness_json_append(json, ",\"operations\":") < 0 ||
        harness_json_append_u64(json, run->operations) < 0 ||
        harness_json_append(json, ",\"total_wall_us\":") < 0 ||
        harness_json_append_u64(json, run->total_wall_us) < 0 ||
        harness_json_append(json, ",\"operations_per_second\":") < 0 ||
        harness_json_append_u64(json, run->operations_per_second) < 0 ||
        harness_json_append(json, ",\"first_call_us\":") < 0 ||
        json_u64_array(json, run->first_call_us, run->first_call_count) < 0 ||
        harness_json_append(json, ",\"completions\":") < 0 ||
        json_u64_array(json, run->completions, run->owners) < 0 ||
        harness_json_append(json, ",\"steady\":") < 0 ||
        json_stats(json, run->steady_count, &run->steady) < 0 ||
        harness_json_append(json, ",\"trace\":") < 0 ||
        json_trace(json, run->trace, run->trace_count) < 0 ||
        harness_json_append(json, "}") < 0)
        return -1;
    return 0;
}

int vyrp_format_report(const PluginHarnessReport *report, char *json, size_t capacity)
{
    if (!report_shape_valid(report) || !json || !capacity)
        return VYRP_ERROR_ARGUMENT;
    HarnessJson builder;
    harness_json_init(&builder, json, capacity);
    if (harness_json_append(&builder, "{\"schema\":1,\"title_id\":") < 0 ||
        harness_json_append_string(&builder, VYRP_TITLE_ID) < 0 ||
        harness_json_append(&builder, ",\"name\":") < 0 ||
        harness_json_append_string(&builder, VYRP_APP_NAME) < 0 ||
        harness_json_append(&builder, ",\"version\":") < 0 ||
        harness_json_append_string(&builder, VYRP_VERSION) < 0 ||
        harness_json_append(&builder, ",\"harness_source_sha256\":") < 0 ||
        harness_json_append_string(&builder, VYRP_HARNESS_SOURCE_SHA256) < 0 ||
        harness_json_append(&builder, ",\"expected_plugin_source_sha256\":") < 0 ||
        harness_json_append_string(&builder, VYRP_EXPECTED_PLUGIN_SOURCE_SHA256) < 0 ||
        harness_json_append(&builder, ",\"observed_plugin_source_sha256\":") < 0 ||
        harness_json_append_string(&builder, report->observed_plugin_source_sha256) < 0 ||
        harness_json_append(&builder, ",\"configuration\":{\"priority\":") < 0 ||
        harness_json_append_i64(&builder, VYRP_TEST_PRIORITY) < 0 ||
        harness_json_append(&builder, ",\"affinity_mask\":") < 0 ||
        harness_json_append_u64(&builder, VYRP_TEST_AFFINITY_MASK) < 0 ||
        harness_json_append(&builder, ",\"owner_rounds\":") < 0 ||
        harness_json_append_u64(&builder, VYRP_OWNER_ROUNDS) < 0 ||
        harness_json_append(&builder, "},\"overall_pass\":") < 0 ||
        harness_json_append(&builder, vyrp_report_passed(report) ? "true" : "false") < 0 ||
        harness_json_append(&builder, ",\"fatal_error\":") < 0 ||
        harness_json_append_i64(&builder, report->fatal_error) < 0 ||
        harness_json_append(&builder, ",\"tests\":[") < 0)
        return VYRP_ERROR_REPORT;
    for (size_t i = 0; i < report->test_count; ++i) {
        if ((i && harness_json_append(&builder, ",") < 0) ||
            json_test(&builder, &report->tests[i]) < 0)
            return VYRP_ERROR_REPORT;
    }
    if (harness_json_append(&builder, "],\"benchmarks\":{\"direct_first_us\":") < 0 ||
        harness_json_append_u64(&builder, report->direct_first_us) < 0 ||
        harness_json_append(&builder, ",\"hooked_first_us\":") < 0 ||
        harness_json_append_u64(&builder, report->hooked_first_us) < 0 ||
        harness_json_append(&builder, ",\"baseline\":") < 0 ||
        json_stats(&builder, report->baseline_count, &report->baseline) < 0 ||
        harness_json_append(&builder, ",\"tls_lookup\":") < 0 ||
        json_stats(&builder, report->tls_lookup_count, &report->tls_lookup) < 0 ||
        harness_json_append(&builder, ",\"thread_id\":") < 0 ||
        json_stats(&builder, report->thread_id_count, &report->thread_id) < 0 ||
        harness_json_append(&builder, ",\"direct_steady\":") < 0 ||
        json_stats(&builder, report->direct_steady_count, &report->direct_steady) < 0 ||
        harness_json_append(&builder, ",\"hooked_steady\":") < 0 ||
        json_stats(&builder, report->hooked_steady_count, &report->hooked_steady) < 0 ||
        harness_json_append(&builder, ",\"delay_request_2us\":") < 0 ||
        json_stats(&builder, report->delay2_count, &report->delay2) < 0 ||
        harness_json_append(&builder, ",\"delay_request_200us\":") < 0 ||
        json_stats(&builder, report->delay200_count, &report->delay200) < 0 ||
        harness_json_append(&builder, "},\"owner_runs\":[") < 0)
        return VYRP_ERROR_REPORT;
    for (size_t i = 0; i < report->owner_run_count; ++i) {
        if ((i && harness_json_append(&builder, ",") < 0) ||
            json_owner_run(&builder, &report->owner_runs[i]) < 0)
            return VYRP_ERROR_REPORT;
    }
    if (harness_json_append(&builder, "]}") < 0)
        return VYRP_ERROR_REPORT;
    return builder.failed ? VYRP_ERROR_REPORT : 0;
}

static int summary_append(char *text, size_t capacity, size_t *length,
                          const char *format, ...)
{
    if (!text || !capacity || !length || *length >= capacity)
        return -1;
    va_list args;
    va_start(args, format);
    int written = vsnprintf(text + *length, capacity - *length, format, args);
    va_end(args);
    if (written < 0 || (size_t)written >= capacity - *length)
        return -1;
    *length += (size_t)written;
    return 0;
}

int vyrp_format_summary(const PluginHarnessReport *report, char *text, size_t capacity)
{
    if (!report_shape_valid(report) || !text || !capacity)
        return VYRP_ERROR_ARGUMENT;
    size_t length = 0;
    text[0] = '\0';
    if (summary_append(text, capacity, &length,
                       "%s\nOverall: %s\nFatal error: %d\nPlugin: %s\n",
                       VYRP_APP_NAME,
                       vyrp_report_passed(report) ? "PASS" : "FAIL",
                       report->fatal_error,
                       report->observed_plugin_source_sha256) < 0)
        return VYRP_ERROR_REPORT;
    for (size_t i = 0; i < report->test_count; ++i) {
        const PluginHarnessTestResult *test = &report->tests[i];
        if (summary_append(text, capacity, &length,
                           "%s: %s primary=%d cleanup=%d expected=%lld observed=%lld\n",
                           test->name, test->passed ? "PASS" : "FAIL",
                           test->primary_error, test->cleanup_error,
                           (long long)test->expected,
                           (long long)test->observed) < 0)
            return VYRP_ERROR_REPORT;
    }
    for (size_t i = 0; i < report->owner_run_count; ++i) {
        const PluginOwnerRun *run = &report->owner_runs[i];
        if (summary_append(text, capacity, &length,
                           "owners=%u: %s operations=%llu wall_us=%llu ops_s=%llu live=%u/%u/%u\n",
                           run->owners, run->passed ? "PASS" : "FAIL",
                           (unsigned long long)run->operations,
                           (unsigned long long)run->total_wall_us,
                           (unsigned long long)run->operations_per_second,
                           run->live_before, run->live_peak, run->live_after) < 0)
            return VYRP_ERROR_REPORT;
    }
    if (summary_append(text, capacity, &length,
                       "First direct/hooked us: %llu/%llu\n"
                       "Steady direct us median=%llu p95=%llu mean=%llu\n"
                       "Steady hooked us median=%llu p95=%llu mean=%llu\n",
                       (unsigned long long)report->direct_first_us,
                       (unsigned long long)report->hooked_first_us,
                       (unsigned long long)report->direct_steady.median,
                       (unsigned long long)report->direct_steady.p95,
                       (unsigned long long)report->direct_steady.mean,
                       (unsigned long long)report->hooked_steady.median,
                       (unsigned long long)report->hooked_steady.p95,
                       (unsigned long long)report->hooked_steady.mean) < 0)
        return VYRP_ERROR_REPORT;
    return 0;
}
