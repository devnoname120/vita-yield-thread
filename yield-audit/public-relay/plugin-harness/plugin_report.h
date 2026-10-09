#ifndef VITA_YIELD_PLUGIN_REPORT_H
#define VITA_YIELD_PLUGIN_REPORT_H

#include "../device-harness/harness_core.h"

#include <stddef.h>
#include <stdint.h>

#define VYRP_TITLE_ID "VYRP00001"
#define VYRP_APP_NAME "Vita Yield Plugin Test"
#define VYRP_VERSION "01.00"
#define VYRP_MAX_TESTS 20
#define VYRP_MAX_OWNER_RUNS 4
#define VYRP_MAX_OWNERS 4
#define VYRP_OWNER_ROUNDS 64
#define VYRP_MAX_TRACE (VYRP_MAX_OWNERS * VYRP_OWNER_ROUNDS)
#define VYRP_MAX_TIMING_SAMPLES 2048
#define VYRP_JSON_CAPACITY 65536
#define VYRP_PLUGIN_IDENTITY_CAPACITY 65
#define VYRP_TEST_PRIORITY 160
#define VYRP_TEST_AFFINITY_MASK 0x00010000U

#ifndef VYRP_EXPECTED_PLUGIN_SOURCE_SHA256
#define VYRP_EXPECTED_PLUGIN_SOURCE_SHA256 "unknown"
#endif
#ifndef VYRP_HARNESS_SOURCE_SHA256
#define VYRP_HARNESS_SOURCE_SHA256 "unknown"
#endif

enum {
    VYRP_ERROR_ARGUMENT = -29185,
    VYRP_ERROR_CAPACITY = -29186,
    VYRP_ERROR_TRACE = -29187,
    VYRP_ERROR_CLOCK = -29188,
    VYRP_ERROR_REPORT = -29189,
    VYRP_ERROR_PLUGIN_IDENTITY = -29190,
    VYRP_ERROR_PLUGIN_INACTIVE = -29191,
    VYRP_ERROR_WATCHDOG = -29192
};

typedef struct PluginHarnessTestResult {
    const char *name;
    int passed;
    int primary_error;
    int cleanup_error;
    int64_t expected;
    int64_t observed;
    size_t mismatch;
} PluginHarnessTestResult;

typedef struct PluginOwnerRun {
    unsigned owners;
    unsigned rounds;
    int passed;
    int primary_error;
    int cleanup_error;
    size_t mismatch;
    unsigned live_before;
    unsigned live_peak;
    unsigned live_after;
    uint64_t operations;
    uint64_t total_wall_us;
    uint64_t operations_per_second;
    uint64_t first_call_us[VYRP_MAX_OWNERS];
    size_t first_call_count;
    uint64_t completions[VYRP_MAX_OWNERS];
    HarnessStats steady;
    size_t steady_count;
    uint8_t trace[VYRP_MAX_TRACE];
    size_t trace_count;
} PluginOwnerRun;

typedef struct PluginHarnessReport {
    char observed_plugin_source_sha256[VYRP_PLUGIN_IDENTITY_CAPACITY];
    PluginHarnessTestResult tests[VYRP_MAX_TESTS];
    size_t test_count;
    PluginOwnerRun owner_runs[VYRP_MAX_OWNER_RUNS];
    size_t owner_run_count;
    uint64_t direct_first_us;
    uint64_t hooked_first_us;
    HarnessStats baseline;
    HarnessStats tls_lookup;
    HarnessStats thread_id;
    HarnessStats direct_steady;
    HarnessStats hooked_steady;
    HarnessStats delay2;
    HarnessStats delay200;
    size_t baseline_count;
    size_t tls_lookup_count;
    size_t thread_id_count;
    size_t direct_steady_count;
    size_t hooked_steady_count;
    size_t delay2_count;
    size_t delay200_count;
    int fatal_error;
} PluginHarnessReport;

int vyrp_report_passed(const PluginHarnessReport *report);
int vyrp_identity_matches(const char *observed, const char *expected);
int vyrp_format_report(const PluginHarnessReport *report, char *json, size_t capacity);
int vyrp_format_summary(const PluginHarnessReport *report, char *text, size_t capacity);

#endif
