# Vita Yield Relay Device Harness Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build a standalone diagnostic PS Vita VPK that validates the public user-space yield relay on hardware and writes deterministic JSON/text reports, without deploying it in this pass.

**Architecture:** Keep platform-independent statistics, sequence validation, and JSON formatting in a small core compiled on both host and Vita. Keep Vita thread/semaphore orchestration in a separate module that links the existing relay source directly. Package a headless VPK with a dedicated title ID, then verify its ELF/VPK contents and hashes locally.

**Tech Stack:** C11, VitaSDK GCC 15.2.0, Vita public ThreadMgr/LibKernel/I/O APIs, CMake/Ninja, Python 3 package verification, host Clang sanitizers.

---

## File map

- Create `yield-audit/public-relay/device-harness/harness_core.h`: result/statistics/sequence interfaces shared by host tests and Vita code.
- Create `yield-audit/public-relay/device-harness/harness_core.c`: sorting, percentile calculation, trace comparison, bounded JSON string builder.
- Create `yield-audit/public-relay/device-harness/harness_core_tests.c`: host unit tests for every pure function and buffer boundary.
- Create `yield-audit/public-relay/device-harness/vita_tests.h`: Vita test-runner entry and report structure.
- Create `yield-audit/public-relay/device-harness/vita_tests.c`: thread, semaphore, relay, lifecycle, FIFO, guard, and timing tests.
- Create `yield-audit/public-relay/device-harness/main.c`: coordinator thread, report publication, application exit.
- Create `yield-audit/public-relay/device-harness/CMakeLists.txt`: host-core test target plus Vita ELF/SELF/VPK targets.
- Create `yield-audit/public-relay/device-harness/verify_package.py`: ZIP/SFO/ELF/hash verification manifest.
- Create `yield-audit/public-relay/device-harness/README.md`: exact local build commands, report location, and no-deploy warning.
- Modify `yield-audit/public-relay/README.md`: link the device harness and preserve the distinction from the kernel implementation.

### Task 1: Pure statistics and trace validation

**Files:**
- Create: `yield-audit/public-relay/device-harness/harness_core.h`
- Create: `yield-audit/public-relay/device-harness/harness_core.c`
- Create: `yield-audit/public-relay/device-harness/harness_core_tests.c`

- [x] **Step 1: Write failing host tests**

Define tests for:

```c
static void test_stats(void)
{
    uint64_t values[] = {9, 1, 5, 3, 7};
    HarnessStats stats;
    assert(harness_compute_stats(values, 5, &stats) == 0);
    assert(stats.minimum == 1);
    assert(stats.median == 5);
    assert(stats.p95 == 9);
    assert(stats.p99 == 9);
    assert(stats.maximum == 9);
    assert(stats.sum == 25);
}

static void test_round_robin_trace(void)
{
    const uint8_t trace[] = {0, 1, 2, 0, 1, 2};
    size_t mismatch = SIZE_MAX;
    assert(harness_validate_round_robin(trace, 6, 3, &mismatch) == 0);
    assert(mismatch == SIZE_MAX);
}

static void test_fifo_trace_failure(void)
{
    const uint8_t trace[] = {0, 2, 1};
    size_t mismatch = SIZE_MAX;
    assert(harness_validate_round_robin(trace, 3, 3, &mismatch) == -1);
    assert(mismatch == 1);
}
```

Also test zero samples, one sample, even-sized median selection, invalid owner count, null pointers, and sample-count overflow.

- [x] **Step 2: Run tests and verify RED**

Run:

```sh
clang -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
  harness_core_tests.c harness_core.c -o harness-core-tests
```

Expected: compile failure because the files/interfaces are not implemented.

- [x] **Step 3: Implement the minimal core**

Expose:

```c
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

int harness_compute_stats(const uint64_t *values, size_t count, HarnessStats *out);
int harness_validate_round_robin(const uint8_t *trace, size_t count,
                                 unsigned owners, size_t *mismatch);
```

Copy samples into a fixed local array, insertion-sort them, use nearest-rank percentiles, and reject counts above `HARNESS_MAX_SAMPLES`.

- [x] **Step 4: Run tests and verify GREEN**

Run the sanitizer binary and require exit 0 with `Harness core PASS`.

### Task 2: Bounded JSON report generation

**Files:**
- Modify: `yield-audit/public-relay/device-harness/harness_core.h`
- Modify: `yield-audit/public-relay/device-harness/harness_core.c`
- Modify: `yield-audit/public-relay/device-harness/harness_core_tests.c`

- [x] **Step 1: Write failing builder tests**

Test exact escaping and capacity behavior:

```c
char buffer[128];
HarnessJson json;
harness_json_init(&json, buffer, sizeof(buffer));
assert(harness_json_append_string(&json, "a\"b\\c\n") == 0);
assert(strcmp(buffer, "\"a\\\"b\\\\c\\n\"") == 0);

char tiny[4];
harness_json_init(&json, tiny, sizeof(tiny));
assert(harness_json_append_string(&json, "abcd") == -1);
assert(json.failed);
```

Test decimal signed/unsigned appends and that no operation writes beyond capacity.

- [x] **Step 2: Verify RED**

Run the same host sanitizer command. Expected: undefined builder symbols.

- [x] **Step 3: Implement builder**

Expose:

```c
typedef struct HarnessJson {
    char *data;
    size_t length;
    size_t capacity;
    int failed;
} HarnessJson;

void harness_json_init(HarnessJson *json, char *buffer, size_t capacity);
int harness_json_append(HarnessJson *json, const char *text);
int harness_json_append_string(HarnessJson *json, const char *text);
int harness_json_append_u64(HarnessJson *json, uint64_t value);
int harness_json_append_i64(HarnessJson *json, int64_t value);
```

Do not use dynamic allocation or locale-sensitive formatting. Implement decimal conversion with a local reverse buffer.

- [x] **Step 4: Verify GREEN**

Require sanitizer test exit 0 and exact expected strings.

### Task 3: Vita test-runner skeleton and fatal-report path

**Files:**
- Create: `yield-audit/public-relay/device-harness/vita_tests.h`
- Create: `yield-audit/public-relay/device-harness/vita_tests.c`
- Create: `yield-audit/public-relay/device-harness/main.c`

- [x] **Step 1: Define the report model**

Use bounded structures:

```c
#define VYR_DEVICE_MAX_TESTS 16
#define VYR_DEVICE_MAX_TRACE 1024
#define VYR_DEVICE_TIMING_SAMPLES 1000

typedef struct DeviceTestResult {
    const char *name;
    int passed;
    int primary_error;
    int cleanup_error;
    size_t mismatch;
    size_t observed_count;
} DeviceTestResult;

typedef struct DeviceReport {
    DeviceTestResult tests[VYR_DEVICE_MAX_TESTS];
    size_t test_count;
    uint8_t trace[VYR_DEVICE_MAX_TRACE];
    HarnessStats relay_timing;
    HarnessStats delay_timing;
    HarnessStats baseline_timing;
    int fatal_error;
} DeviceReport;

int vyr_run_device_tests(DeviceReport *report);
int vyr_format_device_report(const DeviceReport *report, char *json, size_t capacity);
```

- [x] **Step 2: Implement coordinator-only smoke path**

The coordinator thread must:

```c
sceKernelChangeThreadCpuAffinityMask(0, SCE_KERNEL_CPU_MASK_USER_0);
sceKernelChangeThreadPriority(0, 160);
VitaYieldRelay *relay = NULL;
int result = vitaYieldRelayCreate(&relay);
if (result == VYR_OK)
    result = vitaYieldRelayYield(relay);
int cleanup = vitaYieldRelayDestroy(&relay);
```

Record both primary and cleanup errors. Never discard a retained descriptor.

- [x] **Step 3: Implement atomic report publication**

`main.c` creates a priority-160, CPU-0 coordinator, waits for it, formats JSON and text, writes temporary files, closes them, removes stale final files, then calls `sceIoRename`.

Paths:

```c
#define REPORT_JSON "ux0:/data/vita-yield-relay-results.json"
#define REPORT_JSON_TMP "ux0:/data/vita-yield-relay-results.json.tmp"
#define REPORT_TEXT "ux0:/data/vita-yield-relay-summary.txt"
#define REPORT_TEXT_TMP "ux0:/data/vita-yield-relay-summary.txt.tmp"
```

A failed report write returns a nonzero application exit code but does not retry indefinitely.

- [x] **Step 4: Compile-only Vita check**

Compile these sources with the relay and exact stubs. Expected: clean `-Wall -Wextra -Werror` build before behavioral tests are added.

### Task 4: Equal-priority and lower-priority scheduling tests

**Files:**
- Modify: `yield-audit/public-relay/device-harness/vita_tests.c`

- [x] **Step 1: Implement ordered peer worker**

Each worker receives a small immutable context containing its ID, one shared atomic trace index, one trace buffer, and the completion semaphore used by its test. It records exactly once, signals completion when configured by that test, and exits.

- [x] **Step 2: Implement equal-priority FIFO test**

Create three priority-160 CPU-0 peers in ID order, start them while the coordinator remains running, then call the relay. Verify trace `0,1,2` before the relay returns. Join and delete every peer regardless of assertion outcome.

- [x] **Step 3: Implement lower-priority exclusion test**

Create and start one priority-161 CPU-0 peer. Call the relay and verify its record flag remains zero immediately after return. Then wait for the peer, allowing it to run during coordinator blocking, and verify it records exactly once.

- [x] **Step 4: Add report serialization**

Include expected/observed counts and first mismatch index in JSON.

### Task 5: Ownership, configuration, and lifecycle tests

**Files:**
- Modify: `yield-audit/public-relay/device-harness/vita_tests.c`

- [x] **Step 1: Wrong-owner test**

Create a relay in the coordinator. Start a same-priority worker that calls `vitaYieldRelayYield(relay)`. Require `VYR_OWNER`, then verify the owner can still yield and destroy successfully.

- [x] **Step 2: Affinity drift test**

Change the coordinator affinity from USER_0 to USER_1, require `VYR_CONFIGURATION`, restore USER_0, require a successful yield, then destroy.

- [x] **Step 3: Priority drift test**

Change from priority 160 to 161, require `VYR_CONFIGURATION`, restore 160, require a successful yield, then destroy.

- [x] **Step 4: Lifecycle stress**

Perform 256 create/yield/destroy cycles. Stop on first error, record the cycle index and cleanup outcome.

### Task 6: Three-owner round-robin test

**Files:**
- Modify: `yield-audit/public-relay/device-harness/vita_tests.c`

- [x] **Step 1: Create barrier semaphores**

Use one ready semaphore initialized to 0 and one start semaphore initialized to 0 with maximum 3. Every owner creates its relay, signals ready, waits for one start token, then begins.

- [x] **Step 2: Create owner contexts**

Each owner has ID 0–2, 64 rounds, shared atomic trace index and a 192-byte trace buffer. All owners use priority 160 and USER_0.

- [x] **Step 3: Release and collect**

The coordinator waits for three ready signals, signals three start tokens, then waits for all owner threads. Validate exact repeated `0,1,2` with `harness_validate_round_robin`.

- [x] **Step 4: Cleanup**

Delete owner threads and semaphores even when a worker reported a relay error. Record the first worker and cleanup error separately.

### Task 7: Timing benchmark

**Files:**
- Modify: `yield-audit/public-relay/device-harness/vita_tests.c`

- [x] **Step 1: Add monotonic measurement helper**

Use `sceKernelGetProcessTimeWide()` around one operation and reject a decreasing clock.

- [x] **Step 2: Warm up**

Run 64 unmeasured relay handoffs and 8 unmeasured `sceKernelDelayThread(200)` calls.

- [x] **Step 3: Collect samples**

Collect 1000 relay samples, 256 delay samples and 1000 empty baseline samples. Use the shared statistics core. Preserve counts and aggregate statistics, not all raw samples, in JSON.

- [x] **Step 4: Keep timing descriptive**

Only API failures and nonmonotonic time fail the timing test. Do not assert that relay latency is below 200 microseconds.

### Task 8: CMake, VPK packaging, and local package verifier

**Files:**
- Create: `yield-audit/public-relay/device-harness/CMakeLists.txt`
- Create: `yield-audit/public-relay/device-harness/verify_package.py`
- Create: `yield-audit/public-relay/device-harness/README.md`
- Modify: `yield-audit/public-relay/README.md`

- [x] **Step 1: Add build targets**

Use title ID `VYRL00001`, app name `Vita Yield Relay Test`, version `01.00`.

```cmake
add_executable(vita-yield-relay-device-test
  main.c vita_tests.c harness_core.c ../vita_yield_relay.c)
target_include_directories(vita-yield-relay-device-test PRIVATE .. .)
target_compile_options(vita-yield-relay-device-test PRIVATE -O2 -Wall -Wextra -Werror)
target_link_libraries(vita-yield-relay-device-test PRIVATE
  SceLibKernel_stub SceKernelThreadMgr_stub SceIofilemgr_stub)
vita_create_self(vita-yield-relay-device-test.self vita-yield-relay-device-test UNSAFE)
vita_create_vpk(vita-yield-relay-device-test.vpk VYRL00001
  vita-yield-relay-device-test.self VERSION 01.00 NAME "Vita Yield Relay Test")
```

- [x] **Step 2: Add host-core test target**

A normal host Clang command builds `harness_core_tests.c`; do not try to combine host and Vita toolchains in one CMake cache.

- [x] **Step 3: Implement package verifier**

`verify_package.py` must:

- reject missing `eboot.bin` or `sce_sys/param.sfo`;
- reject duplicate or absolute ZIP paths and `..` traversal;
- extract title ID/name/version from SFO using `vita-mksfoex`-compatible structure parsing;
- SHA-256 hash the VPK, SELF, ELF and relay source;
- write `device-harness-verification.json`.

- [x] **Step 4: Build hard-float VPK**

Run in `vitasdk/vitasdk:latest` with Ninja. Expected: ELF, SELF and VPK all produced.

- [x] **Step 5: Soft-float compile/link check**

Build the ELF/link target with the local soft-float image. Do not package a second VPK; the only deployable test VPK is the normal hard-float build.

- [x] **Step 6: Verify no deployment**

The build script must contain no FTP, Vita Companion, `curl`, `nc`, launch, install, or promote command. Do not contact `192.168.1.146` in this implementation pass.

### Task 9: Final regression and documentation

**Files:**
- Modify: `yield-audit/public-relay/device-harness/README.md`
- Modify: `yield-audit/public-relay/README.md`
- Modify: `yield-audit/public-relay/verification.json`

- [x] **Step 1: Run all host relay regressions**

Run current ASan/UBSan, TSan, 20 repeated unsanitized runs, and scheduler model.

- [x] **Step 2: Run harness core sanitizers**

Require `Harness core PASS` under ASan/UBSan and TSan.

- [x] **Step 3: Rebuild hard/soft Vita artifacts**

Require no warnings, no external atomic runtime references, and successful consumer link.

- [x] **Step 4: Run package verifier**

Require title ID `VYRL00001`, app name `Vita Yield Relay Test`, version `01.00`, and exact expected VPK entries.

- [x] **Step 5: Record verification limits**

Documentation must state that the VPK was built and inspected but not uploaded, installed, launched, or executed on hardware. Hardware report and latency remain pending until explicit deployment approval.
