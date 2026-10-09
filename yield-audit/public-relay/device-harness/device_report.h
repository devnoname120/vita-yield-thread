#ifndef VITA_YIELD_DEVICE_REPORT_H
#define VITA_YIELD_DEVICE_REPORT_H

#include "harness_core.h"

#include <stddef.h>
#include <stdint.h>

#define VYR_DEVICE_TITLE_ID "VYRL00001"
#define VYR_DEVICE_APP_NAME "Vita Yield Relay Test"
#define VYR_DEVICE_VERSION "01.00"
#define VYR_DEVICE_PRIORITY 160
#define VYR_DEVICE_AFFINITY_MASK UINT32_C(0x00010000)
#define VYR_DEVICE_CPU_INDEX 0
#define VYR_DEVICE_DELAY_REQUEST_US 200
#define VYR_DEVICE_DELAY_FUNCTION_NID "0x4B675D05"
#define VYR_DEVICE_TIME_SOURCE "sceKernelGetSystemTimeWide"
#define VYR_DEVICE_TIME_UNIT "microseconds"
#define VYR_DEVICE_MAX_TESTS 16
#define VYR_DEVICE_MAX_EQUAL_TRACE 3
#define VYR_DEVICE_OWNER_COUNT 3
#define VYR_DEVICE_OWNER_ROUNDS 64
#define VYR_DEVICE_MAX_ROUND_TRACE (VYR_DEVICE_OWNER_COUNT * VYR_DEVICE_OWNER_ROUNDS)
#define VYR_DEVICE_RELAY_TIMING_SAMPLES 1000
#define VYR_DEVICE_DELAY_TIMING_SAMPLES 256
#define VYR_DEVICE_BASELINE_TIMING_SAMPLES 1000

enum {
    VYR_DEVICE_ERROR_ARGUMENT = -28929,
    VYR_DEVICE_ERROR_CAPACITY = -28930,
    VYR_DEVICE_ERROR_TRACE = -28931,
    VYR_DEVICE_ERROR_PREEMPTED = -28932,
    VYR_DEVICE_ERROR_CLOCK = -28933,
    VYR_DEVICE_ERROR_REPORT = -28934,
    VYR_DEVICE_ERROR_RELAY_STATE = -28935
};

typedef struct DeviceTestResult {
    const char *name;
    int passed;
    int primary_error;
    int cleanup_error;
    int64_t expected;
    int64_t observed;
    size_t mismatch;
} DeviceTestResult;

typedef struct DeviceReport {
    DeviceTestResult tests[VYR_DEVICE_MAX_TESTS];
    size_t test_count;
    uint8_t equal_trace[VYR_DEVICE_MAX_EQUAL_TRACE];
    size_t equal_trace_count;
    uint8_t round_trace[VYR_DEVICE_MAX_ROUND_TRACE];
    size_t round_trace_count;
    HarnessStats relay_timing;
    HarnessStats delay_timing;
    HarnessStats baseline_timing;
    size_t relay_timing_count;
    size_t delay_timing_count;
    size_t baseline_timing_count;
    int fatal_error;
} DeviceReport;

int vyr_report_passed(const DeviceReport *report);
int vyr_format_device_report(const DeviceReport *report, char *json, size_t capacity);
int vyr_format_device_summary(const DeviceReport *report, char *text, size_t capacity);

#endif
