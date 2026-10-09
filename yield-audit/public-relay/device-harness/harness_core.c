#include "harness_core.h"

#include <limits.h>
#include <string.h>

static int json_reserve(HarnessJson *json, size_t bytes)
{
    if (!json || json->failed || !json->data || !json->capacity ||
        json->length >= json->capacity ||
        bytes > json->capacity - json->length - 1) {
        if (json) {
            json->failed = 1;
            if (json->data && json->capacity) {
                size_t end = json->length < json->capacity ? json->length : json->capacity - 1;
                json->data[end] = '\0';
            }
        }
        return -1;
    }
    return 0;
}

static int json_append_char(HarnessJson *json, char value)
{
    if (json_reserve(json, 1) < 0)
        return -1;
    json->data[json->length++] = value;
    json->data[json->length] = '\0';
    return 0;
}

static int json_append_unsigned(HarnessJson *json, uint64_t value)
{
    char reversed[20];
    size_t count = 0;
    do {
        reversed[count++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    if (json_reserve(json, count) < 0)
        return -1;
    while (count)
        json->data[json->length++] = reversed[--count];
    json->data[json->length] = '\0';
    return 0;
}

int harness_normalize_nonnegative_status(int result)
{
    return result < 0 ? result : 0;
}

int harness_compute_stats(const uint64_t *values, size_t count, HarnessStats *out)
{
    if (!values || !out || !count || count > HARNESS_MAX_SAMPLES)
        return -1;
    uint64_t sorted[HARNESS_MAX_SAMPLES];
    uint64_t sum = 0;
    for (size_t i = 0; i < count; ++i) {
        if (UINT64_MAX - sum < values[i])
            return -1;
        sum += values[i];
        sorted[i] = values[i];
    }
    for (size_t i = 1; i < count; ++i) {
        uint64_t value = sorted[i];
        size_t position = i;
        while (position && sorted[position - 1] > value) {
            sorted[position] = sorted[position - 1];
            --position;
        }
        sorted[position] = value;
    }
    size_t p95 = (count * 95 + 99) / 100;
    size_t p99 = (count * 99 + 99) / 100;
    uint64_t median;
    if (count & 1) {
        median = sorted[count / 2];
    } else {
        uint64_t low = sorted[count / 2 - 1];
        uint64_t high = sorted[count / 2];
        median = low + (high - low) / 2;
    }
    *out = (HarnessStats){
        .minimum = sorted[0],
        .median = median,
        .p95 = sorted[p95 - 1],
        .p99 = sorted[p99 - 1],
        .maximum = sorted[count - 1],
        .sum = sum,
        .mean = sum / count,
    };
    return 0;
}

int harness_validate_round_robin(const uint8_t *trace, size_t count,
                                 unsigned owners, size_t *mismatch)
{
    if (!trace || !mismatch || !owners || owners > UINT8_MAX) {
        if (mismatch)
            *mismatch = 0;
        return -1;
    }
    *mismatch = SIZE_MAX;
    for (size_t i = 0; i < count; ++i) {
        if (trace[i] != i % owners) {
            *mismatch = i;
            return -1;
        }
    }
    return 0;
}

void harness_json_init(HarnessJson *json, char *buffer, size_t capacity)
{
    if (!json)
        return;
    *json = (HarnessJson){
        .data = buffer,
        .capacity = capacity,
        .failed = !buffer || !capacity,
    };
    if (buffer && capacity)
        buffer[0] = '\0';
}

int harness_json_append(HarnessJson *json, const char *text)
{
    if (!text) {
        if (json)
            json->failed = 1;
        return -1;
    }
    size_t length = strlen(text);
    if (json_reserve(json, length) < 0)
        return -1;
    memcpy(json->data + json->length, text, length + 1);
    json->length += length;
    return 0;
}

int harness_json_append_string(HarnessJson *json, const char *text)
{
    if (!text) {
        if (json)
            json->failed = 1;
        return -1;
    }
    static const char hex[] = "0123456789abcdef";
    size_t required = 2;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        size_t extra = (*p == '"' || *p == '\\' || *p == '\b' || *p == '\f' ||
                        *p == '\n' || *p == '\r' || *p == '\t') ? 2 : (*p < 0x20 ? 6 : 1);
        if (required > SIZE_MAX - extra) {
            if (json)
                json->failed = 1;
            return -1;
        }
        required += extra;
    }
    if (json_reserve(json, required) < 0)
        return -1;
    json_append_char(json, '"');
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        switch (*p) {
        case '"': harness_json_append(json, "\\\""); break;
        case '\\': harness_json_append(json, "\\\\"); break;
        case '\b': harness_json_append(json, "\\b"); break;
        case '\f': harness_json_append(json, "\\f"); break;
        case '\n': harness_json_append(json, "\\n"); break;
        case '\r': harness_json_append(json, "\\r"); break;
        case '\t': harness_json_append(json, "\\t"); break;
        default:
            if (*p < 0x20) {
                char escaped[] = {'\\', 'u', '0', '0', hex[*p >> 4], hex[*p & 0xF], '\0'};
                harness_json_append(json, escaped);
            } else {
                json_append_char(json, (char)*p);
            }
            break;
        }
    }
    return json_append_char(json, '"');
}

int harness_json_append_u64(HarnessJson *json, uint64_t value)
{
    return json_append_unsigned(json, value);
}

int harness_json_append_i64(HarnessJson *json, int64_t value)
{
    if (value >= 0)
        return json_append_unsigned(json, (uint64_t)value);
    if (json_append_char(json, '-') < 0)
        return -1;
    uint64_t magnitude = (uint64_t)(-(value + 1)) + 1;
    return json_append_unsigned(json, magnitude);
}
