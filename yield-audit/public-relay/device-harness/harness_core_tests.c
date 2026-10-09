#include "harness_core.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static void test_nonnegative_status_normalization(void)
{
    assert(harness_normalize_nonnegative_status(-7) == -7);
    assert(harness_normalize_nonnegative_status(0) == 0);
    assert(harness_normalize_nonnegative_status(0x00010000) == 0);
}

static void test_stats_odd(void)
{
    const uint64_t values[] = {9, 1, 5, 3, 7};
    HarnessStats stats;
    assert(harness_compute_stats(values, 5, &stats) == 0);
    assert(stats.minimum == 1);
    assert(stats.median == 5);
    assert(stats.p95 == 9);
    assert(stats.p99 == 9);
    assert(stats.maximum == 9);
    assert(stats.sum == 25);
    assert(stats.mean == 5);
    assert(values[0] == 9 && values[1] == 1);
}

static void test_stats_even_and_single(void)
{
    const uint64_t even[] = {10, 2, 8, 4};
    HarnessStats stats;
    assert(harness_compute_stats(even, 4, &stats) == 0);
    assert(stats.minimum == 2);
    assert(stats.median == 6);
    assert(stats.p95 == 10);
    assert(stats.p99 == 10);
    assert(stats.maximum == 10);
    assert(stats.sum == 24);
    assert(stats.mean == 6);

    const uint64_t one[] = {42};
    assert(harness_compute_stats(one, 1, &stats) == 0);
    assert(stats.minimum == 42 && stats.median == 42);
    assert(stats.p95 == 42 && stats.p99 == 42);
    assert(stats.maximum == 42 && stats.sum == 42 && stats.mean == 42);
}

static void test_stats_rejections(void)
{
    HarnessStats stats;
    uint64_t values[HARNESS_MAX_SAMPLES + 1] = {0};
    const uint64_t overflow[] = {UINT64_MAX, 1};
    assert(harness_compute_stats(NULL, 1, &stats) == -1);
    assert(harness_compute_stats(values, 0, &stats) == -1);
    assert(harness_compute_stats(values, 1, NULL) == -1);
    assert(harness_compute_stats(values, HARNESS_MAX_SAMPLES + 1, &stats) == -1);
    assert(harness_compute_stats(overflow, 2, &stats) == -1);
}

static void test_round_robin(void)
{
    const uint8_t trace[] = {0, 1, 2, 0, 1, 2};
    size_t mismatch = SIZE_MAX;
    assert(harness_validate_round_robin(trace, sizeof(trace), 3, &mismatch) == 0);
    assert(mismatch == SIZE_MAX);
}

static void test_round_robin_failure(void)
{
    const uint8_t trace[] = {0, 2, 1};
    size_t mismatch = SIZE_MAX;
    assert(harness_validate_round_robin(trace, sizeof(trace), 3, &mismatch) == -1);
    assert(mismatch == 1);
    assert(harness_validate_round_robin(NULL, 1, 3, &mismatch) == -1);
    assert(harness_validate_round_robin(trace, sizeof(trace), 0, &mismatch) == -1);
    assert(harness_validate_round_robin(trace, sizeof(trace), 256, &mismatch) == -1);
    assert(harness_validate_round_robin(trace, sizeof(trace), 3, NULL) == -1);
}

static void test_json_strings(void)
{
    char buffer[128];
    HarnessJson json;
    harness_json_init(&json, buffer, sizeof(buffer));
    assert(harness_json_append_string(&json, "a\"b\\c\n\t\r\b\f") == 0);
    assert(strcmp(buffer, "\"a\\\"b\\\\c\\n\\t\\r\\b\\f\"") == 0);
    assert(json.length == strlen(buffer));
    assert(!json.failed);
}

static void test_json_numbers_and_append(void)
{
    char buffer[128];
    HarnessJson json;
    harness_json_init(&json, buffer, sizeof(buffer));
    assert(harness_json_append(&json, "[") == 0);
    assert(harness_json_append_i64(&json, INT64_MIN) == 0);
    assert(harness_json_append(&json, ",") == 0);
    assert(harness_json_append_u64(&json, UINT64_MAX) == 0);
    assert(harness_json_append(&json, "]") == 0);
    assert(strcmp(buffer, "[-9223372036854775808,18446744073709551615]") == 0);
}

static void test_json_capacity(void)
{
    struct {
        char before;
        char data[4];
        char after;
    } guarded = {'L', {0}, 'R'};
    HarnessJson json;
    harness_json_init(&json, guarded.data, sizeof(guarded.data));
    assert(harness_json_append_string(&json, "abcd") == -1);
    assert(json.failed);
    assert(guarded.before == 'L' && guarded.after == 'R');
    assert(guarded.data[sizeof(guarded.data) - 1] == '\0');
    assert(harness_json_append(&json, "x") == -1);

    harness_json_init(&json, NULL, 0);
    assert(json.failed);
    assert(harness_json_append(&json, "x") == -1);

    char corrupted[8] = "safe";
    harness_json_init(&json, corrupted, sizeof(corrupted));
    json.length = SIZE_MAX;
    assert(harness_json_append(&json, "x") == -1);
    assert(json.failed);
    assert(corrupted[sizeof(corrupted) - 1] == '\0');
}

int main(void)
{
    test_nonnegative_status_normalization();
    test_stats_odd();
    test_stats_even_and_single();
    test_stats_rejections();
    test_round_robin();
    test_round_robin_failure();
    test_json_strings();
    test_json_numbers_and_append();
    test_json_capacity();
    puts("Harness core PASS");
    return 0;
}
