#ifndef VITA_YIELD_HARNESS_CORE_H
#define VITA_YIELD_HARNESS_CORE_H

#include <stddef.h>
#include <stdint.h>

#define HARNESS_MAX_SAMPLES 2048
#define HARNESS_JSON_CAPACITY 32768

typedef struct HarnessStats {
    uint64_t minimum;
    uint64_t median;
    uint64_t p95;
    uint64_t p99;
    uint64_t maximum;
    uint64_t sum;
    uint64_t mean;
} HarnessStats;

typedef struct HarnessJson {
    char *data;
    size_t length;
    size_t capacity;
    int failed;
} HarnessJson;

int harness_normalize_nonnegative_status(int result);
int harness_compute_stats(const uint64_t *values, size_t count, HarnessStats *out);
int harness_validate_round_robin(const uint8_t *trace, size_t count,
                                 unsigned owners, size_t *mismatch);

void harness_json_init(HarnessJson *json, char *buffer, size_t capacity);
int harness_json_append(HarnessJson *json, const char *text);
int harness_json_append_string(HarnessJson *json, const char *text);
int harness_json_append_u64(HarnessJson *json, uint64_t value);
int harness_json_append_i64(HarnessJson *json, int64_t value);

#endif
