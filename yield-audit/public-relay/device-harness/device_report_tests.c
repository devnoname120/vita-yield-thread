#include "device_report.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    DeviceReport report = {0};
    report.tests[0] = (DeviceTestResult){
        .name = "quoted \"test\"",
        .passed = 1,
        .expected = -5,
        .observed = -5,
        .mismatch = SIZE_MAX,
    };
    report.test_count = 1;
    report.equal_trace[0] = 0;
    report.equal_trace[1] = 1;
    report.equal_trace[2] = 2;
    report.equal_trace_count = 3;
    report.round_trace[0] = 0;
    report.round_trace[1] = 1;
    report.round_trace[2] = 2;
    report.round_trace_count = 3;
    report.baseline_timing_count = 10;
    report.relay_timing_count = 10;
    report.delay_timing_count = 10;
    report.baseline_timing = (HarnessStats){.minimum = 1, .median = 1, .p95 = 2, .p99 = 2, .maximum = 2, .sum = 10, .mean = 1};
    report.relay_timing = (HarnessStats){.minimum = 3, .median = 4, .p95 = 5, .p99 = 6, .maximum = 6, .sum = 40, .mean = 4};
    report.delay_timing = (HarnessStats){.minimum = 200, .median = 201, .p95 = 205, .p99 = 210, .maximum = 210, .sum = 2010, .mean = 201};

    char json[HARNESS_JSON_CAPACITY];
    assert(vyr_format_device_report(&report, json, sizeof(json)) == 0);
    assert(strstr(json, "\"overall_pass\":true"));
    assert(strstr(json, "\"harness_source_sha256\":\"unknown\""));
    assert(strstr(json, "\"priority\":160"));
    assert(strstr(json, "\"affinity_mask\":65536"));
    assert(strstr(json, "\"time_source\":\"sceKernelGetSystemTimeWide\""));
    assert(strstr(json, "\"delay_function_nid\":\"0x4B675D05\""));
    assert(strstr(json, "quoted \\\"test\\\""));
    assert(strstr(json, "\"relay_adjusted_mean_us\":3"));
    assert(strstr(json, "\"delay_adjusted_mean_us\":200"));
    assert(strstr(json, "\"delay_request_200us\":"));
    assert(!strstr(json, "\"delay_200us\":"));
    assert(strstr(json, "\"mismatch\":null"));
    assert(strstr(json, "\"expected\":-5,\"observed\":-5"));

    char summary[2048];
    assert(vyr_format_device_summary(&report, summary, sizeof(summary)) == 0);
    assert(strstr(summary, "Overall: PASS"));
    assert(strstr(summary, "quoted \"test\": PASS"));

    char tiny[8];
    assert(vyr_format_device_report(&report, tiny, sizeof(tiny)) == VYR_DEVICE_ERROR_REPORT);
    report.tests[0].passed = 0;
    assert(!vyr_report_passed(&report));
    report.tests[0].passed = 1;
    report.fatal_error = -1;
    assert(!vyr_report_passed(&report));

    report.fatal_error = 0;
    report.equal_trace_count = VYR_DEVICE_MAX_EQUAL_TRACE + 1;
    assert(vyr_format_device_report(&report, json, sizeof(json)) == VYR_DEVICE_ERROR_ARGUMENT);
    report.equal_trace_count = 3;
    report.round_trace_count = VYR_DEVICE_MAX_ROUND_TRACE + 1;
    assert(vyr_format_device_summary(&report, summary, sizeof(summary)) == VYR_DEVICE_ERROR_ARGUMENT);
    report.round_trace_count = 3;
    report.tests[0].name = NULL;
    assert(vyr_format_device_report(&report, json, sizeof(json)) == VYR_DEVICE_ERROR_ARGUMENT);

    puts(json);
    return 0;
}
