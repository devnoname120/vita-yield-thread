# Vita Yield Library and SUPRX Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Deliver a statically linkable per-thread yield API, a taiHEN SUPRX that redirects the main executable's `sceKernelDelayThread(1)` import, and a source-bound multithread VPK that validates correctness and performance on hardware.

**Architecture:** Preserve the existing hardware-validated owner/helper relay as the low-level primitive. Add a compiler-TLS convenience layer with explicit cleanup and transaction-disposition reporting, then link it into a main-module taiHEN import hook. No custom SKPRX is built because the replacement executes entirely in the target user process.

**Tech Stack:** C11, VitaSDK GCC 15, taiHEN user hooks, CMake/Ninja, host pthread adapter, ASan/UBSan, TSan, Python package verification, hard-float and soft-float Vita ABI builds.

**Workspace note:** This is a Codexify scratch workspace, not a Git repository. Replace commit steps with source-hash manifests, `show_diff`, and frozen verification bundles.

---

## File structure

### Existing files modified

- `yield-audit/public-relay/vita_yield_relay.c` — add transaction-disposition reporting while preserving the existing API.
- `yield-audit/public-relay/vita_yield_relay.h` — publish the disposition enum and extended low-level call.
- `yield-audit/public-relay/CMakeLists.txt` — include the convenience layer and expanded link check.
- `yield-audit/public-relay/link_check.c` — retain every exported static-library symbol.
- `yield-audit/public-relay/test_api.c/.h` — host adapter counters and deterministic failures needed by new tests.
- `yield-audit/public-relay/README.md` — static API, SUPRX policy, lifetime limits, and build instructions.
- `yield-audit/RUNTIME_STATUS.md` — record completed user-mode flavors and unchanged kernel gap.

### New static-library files

- `yield-audit/public-relay/vita_yield_thread.c` — compiler-TLS lazy relay, recursion guard, live-count cap, and cleanup.
- `yield-audit/public-relay/vita_yield_thread.h` — one-call API and introspection required by the plugin/tests.
- `yield-audit/public-relay/thread_api_tests.c` — host multithread/TLS/disposition tests.

### New SUPRX files

- `yield-audit/public-relay/plugin/hook_policy.c/.h` — platform-neutral `usec == 1` decision logic.
- `yield-audit/public-relay/plugin/hook_policy_tests.c` — host policy tests using fake continuation/yield callbacks.
- `yield-audit/public-relay/plugin/main.c` — taiHEN hook installation, delay hook, explicit-exit cleanup hooks, module lifetime.
- `yield-audit/public-relay/plugin/CMakeLists.txt` — SUPRX build.
- `yield-audit/public-relay/plugin/vita-yield-thread.yml` — module metadata.
- `yield-audit/public-relay/plugin/README.md` — `config.txt` examples and limitations.

### New plugin-harness files

- `yield-audit/public-relay/plugin-harness/CMakeLists.txt`
- `yield-audit/public-relay/plugin-harness/main.c`
- `yield-audit/public-relay/plugin-harness/plugin_tests.c/.h`
- `yield-audit/public-relay/plugin-harness/plugin_report.c/.h`
- `yield-audit/public-relay/plugin-harness/plugin_report_tests.c`
- `yield-audit/public-relay/plugin-harness/verify_package.py`
- `yield-audit/public-relay/plugin-harness/verify_package_tests.py`
- `yield-audit/public-relay/plugin-harness/verify_local.sh`
- `yield-audit/public-relay/plugin-harness/README.md`

---

### Task 1: Add transaction disposition to the low-level relay

**Files:**
- Modify: `yield-audit/public-relay/vita_yield_relay.h`
- Modify: `yield-audit/public-relay/vita_yield_relay.c`
- Modify: `yield-audit/public-relay/relay_tests.c`

- [ ] **Step 1: Add failing disposition assertions to the host suite**

Add tests that call an extended API and require these outcomes:

```c
VitaYieldDisposition disposition = VYR_NOT_STARTED;
assert(vitaYieldRelayYieldEx(relay, &disposition) == 0);
assert(disposition == VYR_COMPLETED);

/* An owner/configuration/initial-lock failure never publishes a request. */
disposition = VYR_COMPLETED;
test_fail_operation(TEST_LOCK, 0, 1);
assert(vitaYieldRelayYieldEx(relay, &disposition) == -9000);
assert(disposition == VYR_NOT_STARTED);

/* A reply-wait failure happens after request publication. */
disposition = VYR_NOT_STARTED;
test_fail_owner_wait(1);
assert(vitaYieldRelayYieldEx(relay, &disposition) == -9000);
assert(disposition == VYR_INDETERMINATE);
```

- [ ] **Step 2: Run the host test and verify RED**

Run:

```sh
clang -std=c11 -O1 -g -Wall -Wextra -Werror -DVYR_HOST_TEST -pthread \
  -fsanitize=address,undefined \
  yield-audit/public-relay/vita_yield_relay.c \
  yield-audit/public-relay/test_api.c \
  yield-audit/public-relay/relay_tests.c \
  -o .reverse-tmp/vyr-relay-disposition-red
.reverse-tmp/vyr-relay-disposition-red
```

Expected: compile failure because `VitaYieldDisposition` and `vitaYieldRelayYieldEx` do not exist.

- [ ] **Step 3: Publish the enum and extended API**

Add to the header:

```c
typedef enum VitaYieldDisposition {
    VYR_NOT_STARTED = 0,
    VYR_COMPLETED = 1,
    VYR_INDETERMINATE = 2
} VitaYieldDisposition;

int vitaYieldRelayYieldEx(VitaYieldRelay *relay, VitaYieldDisposition *disposition);
```

Keep `vitaYieldRelayYield()` as a compatibility wrapper.

- [ ] **Step 4: Implement exact transition points**

At entry, set `*disposition = VYR_NOT_STARTED`. After `sceKernelSignalCond(request)` succeeds, set it to `VYR_INDETERMINATE`. After the acknowledgement predicate is observed, set it to `VYR_COMPLETED` before unlocking. Never infer disposition from the returned numeric error.

```c
int vitaYieldRelayYield(VitaYieldRelay *relay)
{
    return vitaYieldRelayYieldEx(relay, NULL);
}
```

- [ ] **Step 5: Run ASan/UBSan and TSan**

Expected: both suites print the relay PASS banner with no sanitizer diagnostics.

---

### Task 2: Add the lazy per-thread static API

**Files:**
- Create: `yield-audit/public-relay/vita_yield_thread.h`
- Create: `yield-audit/public-relay/vita_yield_thread.c`
- Create: `yield-audit/public-relay/thread_api_tests.c`
- Modify: `yield-audit/public-relay/test_api.c`
- Modify: `yield-audit/public-relay/test_api.h`

- [ ] **Step 1: Write failing one-thread and multi-thread tests**

The test must cover:

```c
assert(vitaYieldThreadHasRelay() == 0);
assert(vitaYieldThread() == 0);
assert(vitaYieldThreadHasRelay() == 1);
assert(vitaYieldThread() == 0);
assert(vitaYieldThreadCleanup() == 0);
assert(vitaYieldThreadHasRelay() == 0);
```

Create eight pthread owners with distinct test identities. Each performs 500 calls, observes a private TLS relay, cleans it up, and leaves the global live count at zero. Add recursion injection and cap-exhaustion tests.

- [ ] **Step 2: Run the new test and verify RED**

Expected: missing `vita_yield_thread.h`/symbols.

- [ ] **Step 3: Define the convenience API**

```c
#ifndef VITA_YIELD_THREAD_H
#define VITA_YIELD_THREAD_H

#include "vita_yield_relay.h"

#ifdef __cplusplus
extern "C" {
#endif

int vitaYieldThread(void);
int vitaYieldThreadEx(VitaYieldDisposition *disposition);
int vitaYieldThreadCleanup(void);
int vitaYieldThreadHasRelay(void);
unsigned vitaYieldThreadLiveCount(void);

#ifdef __cplusplus
}
#endif
#endif
```

- [ ] **Step 4: Implement compiler-TLS state**

Use one focused TLS record:

```c
typedef struct VitaYieldThreadState {
    VitaYieldRelay *relay;
    int busy;
    int poisoned;
} VitaYieldThreadState;

static _Thread_local VitaYieldThreadState current;
static _Atomic unsigned live_relays;
```

`vitaYieldThreadEx` rejects recursion with `VYR_PROTOCOL`, lazily creates the relay after atomically reserving a live slot, calls `vitaYieldRelayYieldEx`, and preserves the relay only while reusable. Cleanup is owner-only and decrements the count only after successful destruction.

Use a compile-time default cap:

```c
#ifndef VYR_MAX_LIVE_RELAYS
#define VYR_MAX_LIVE_RELAYS 64U
#endif
```

- [ ] **Step 5: Encode post-publication policy**

- `VYR_NOT_STARTED` error: return the error and leave fallback possible.
- `VYR_COMPLETED`: return success for the yield call; if low-level bookkeeping failed, mark the TLS relay poisoned so the next invocation cleans/recreates before starting another transaction.
- `VYR_INDETERMINATE`: return the low-level error and mark the relay poisoned; callers must not add a timed wait to the same invocation.

- [ ] **Step 6: Run host tests under ASan/UBSan and TSan**

Expected: all TLS owners finish, live count returns to zero, and no race/leak assertion fires.

---

### Task 3: Add platform-neutral SUPRX hook policy tests

**Files:**
- Create: `yield-audit/public-relay/plugin/hook_policy.h`
- Create: `yield-audit/public-relay/plugin/hook_policy.c`
- Create: `yield-audit/public-relay/plugin/hook_policy_tests.c`

- [ ] **Step 1: Write the failing policy matrix**

Test callback-driven policy without taiHEN:

```c
/* usec != 1 always calls original exactly once. */
/* usec == 1 + yield success never calls original. */
/* NOT_STARTED failure calls original exactly once. */
/* COMPLETED/INDETERMINATE failure never calls original. */
/* recursion bypass calls original exactly once. */
```

- [ ] **Step 2: Run and verify RED**

Expected: missing `hook_policy` implementation.

- [ ] **Step 3: Implement the policy boundary**

```c
typedef int (*VyrHookOriginal)(unsigned usec, void *context);
typedef int (*VyrHookYield)(VitaYieldDisposition *disposition, void *context);

int vyrHookDelay(unsigned usec, int recursion,
                 VyrHookOriginal original, VyrHookYield yield,
                 void *context);
```

The function contains no taiHEN or Vita headers, making every branch host-testable.

- [ ] **Step 4: Run ASan/UBSan policy tests**

Expected: complete matrix PASS.

---

### Task 4: Build the taiHEN SUPRX

**Files:**
- Create: `yield-audit/public-relay/plugin/main.c`
- Create: `yield-audit/public-relay/plugin/CMakeLists.txt`
- Create: `yield-audit/public-relay/plugin/vita-yield-thread.yml`
- Create: `yield-audit/public-relay/plugin/README.md`

- [ ] **Step 1: Implement hook state with all UIDs initialized to -1**

Define delay, exit-delete, and exit hook references. Use:

```c
#define SCE_THREADMGR_LIB_NID 0x859A24B1U
#define SCE_THREADMGR_COREDUMP_TIME_LIB_NID 0x5E8D0E22U
#define SCE_KERNEL_DELAY_THREAD_NID 0x4B675D05U
#define SCE_KERNEL_EXIT_DELETE_THREAD_NID 0x1D17DECFU
#define SCE_KERNEL_EXIT_THREAD_NID 0x0C8A38E1U
```

- [ ] **Step 2: Implement the delay hook**

Wrap `TAI_CONTINUE` and `vitaYieldThreadEx` with the tested `vyrHookDelay` policy. The hook itself must not allocate except through the lazy relay path and must never log in the hot path.

- [ ] **Step 3: Implement explicit-exit cleanup hooks**

Call `vitaYieldThreadCleanup()` before continuing to the original exit function. Cleanup failure must not prevent thread exit.

- [ ] **Step 4: Implement start/stop fail-closed behavior**

`module_start` succeeds only if the ordinary delay import hook installs. Missing explicit-exit imports are nonfatal and documented. On partial start failure, release previously installed hooks in reverse order.

`module_stop` returns stop-cancel when `vitaYieldThreadLiveCount() != 0`; otherwise release hooks in reverse order and return stop-success.

- [ ] **Step 5: Add module metadata**

```yaml
vita_yield_thread:
  attributes: 0
  version:
    major: 1
    minor: 0
  main:
    start: module_start
    stop: module_stop
```

- [ ] **Step 6: Cross-build hard-float SUPRX**

Use `vitasdk/vitasdk:latest`, `-Wall -Wextra -Werror`, `taihen_stub`, `SceLibKernel_stub`, and `SceKernelThreadMgr_stub`.

Expected artifact: `vita-yield-thread.suprx`.

- [ ] **Step 7: Inspect the SUPRX**

Verify:

- hard-float ABI;
- module metadata and start/stop exports;
- expected taiHEN and ThreadMgr imports;
- no strong unresolved symbols;
- no external `__atomic` runtime;
- TLS section/segment and supported ARM TLS relocations;
- no embedded device address or deployment command.

- [ ] **Step 8: Cross-build soft-float ELF/SELF check**

The deployable SUPRX remains hard-float; soft-float is a compile/link compatibility check.

---

### Task 5: Integrate the convenience layer into the static library

**Files:**
- Modify: `yield-audit/public-relay/CMakeLists.txt`
- Modify: `yield-audit/public-relay/link_check.c`
- Modify: `yield-audit/public-relay/README.md`

- [ ] **Step 1: Add `vita_yield_thread.c` to the archive**

Install both public headers and keep the low-level API ABI intact.

- [ ] **Step 2: Expand the consumer link check**

Retain volatile references to:

```c
vitaYieldRelayCreate;
vitaYieldRelayYield;
vitaYieldRelayYieldEx;
vitaYieldRelayDestroy;
vitaYieldThread;
vitaYieldThreadEx;
vitaYieldThreadCleanup;
vitaYieldThreadHasRelay;
vitaYieldThreadLiveCount;
```

- [ ] **Step 3: Build hard-float and soft-float archives and consumer ELFs**

Expected: both link successfully with the propagated Vita stubs.

- [ ] **Step 4: Inspect archives and linked consumers**

Record SHA-256, ABI attributes, undefined symbols, TLS relocations, and absence of external atomic runtime calls.

---

### Task 6: Build the multithread plugin VPK

**Files:**
- Create: `yield-audit/public-relay/plugin-harness/CMakeLists.txt`
- Create: `yield-audit/public-relay/plugin-harness/main.c`
- Create: `yield-audit/public-relay/plugin-harness/plugin_tests.c`
- Create: `yield-audit/public-relay/plugin-harness/plugin_tests.h`
- Create: `yield-audit/public-relay/plugin-harness/plugin_report.c`
- Create: `yield-audit/public-relay/plugin-harness/plugin_report.h`
- Create: `yield-audit/public-relay/plugin-harness/plugin_report_tests.c`

- [ ] **Step 1: Write host report/statistics tests first**

Require valid JSON for 1, 2, 3, and 4 owner records, signed error values, bounded traces, source identities, and overflow rejection.

- [ ] **Step 2: Run and verify RED**

Expected: missing plugin report implementation.

- [ ] **Step 3: Implement device phases**

The Vita runner must perform:

1. hook-detection smoke: `sceKernelDelayThread(1)` latency/result;
2. pass-through checks for `2` and `200`;
3. one owner first-call versus steady-state timing;
4. 1–4 same-priority/same-CPU owners, each with its own persistent relay;
5. fairness/progress trace and fixed operation count per owner;
6. explicit cleanup followed by recreation;
7. configuration-fallback tests;
8. lifecycle/resource-growth stress.

- [ ] **Step 4: Record multithread performance**

For each owner count, record first-call latency, steady-state min/median/p95/p99/max/mean, aggregate operations per second, total wall time, per-owner completions, fairness mismatch, and cleanup result.

Correctness pass criteria:

- all owners reach the requested operation count;
- no watchdog timeout;
- no starvation or malformed trace;
- no relay/helper count growth after explicit cleanup;
- non-1 delays succeed through the original implementation.

Performance values are descriptive and compared against the earlier direct-relay hardware baseline.

- [ ] **Step 5: Publish reports atomically**

Write:

```text
ux0:/data/vita-yield-plugin-results.json
ux0:/data/vita-yield-plugin-summary.txt
```

Include exact plugin, relay, and harness source identities.

- [ ] **Step 6: Add a watchdog coordinator**

Use a 120-second outer timeout and write a minimal fatal report if the worker does not finish.

---

### Task 7: Add complete local verification and packaging

**Files:**
- Create: `yield-audit/public-relay/plugin-harness/verify_package.py`
- Create: `yield-audit/public-relay/plugin-harness/verify_package_tests.py`
- Create: `yield-audit/public-relay/plugin-harness/verify_local.sh`
- Create: `yield-audit/public-relay/plugin-harness/README.md`

- [ ] **Step 1: Package-verifier tests**

Reject path traversal, duplicate entries, wrong title ID, SELF mismatch, missing source identities, and unexpected VPK contents.

- [ ] **Step 2: Implement all-in-one local verifier**

Run:

- existing relay ASan/UBSan and TSan;
- new thread API tests under both sanitizers;
- hook policy tests;
- 20 repeated unsanitized runs;
- scheduler model;
- plugin-report host tests;
- hard-float static library/SUPRX/VPK builds;
- soft-float compile/link checks;
- strict `-fanalyzer` build;
- binary/import/TLS/atomic inspection;
- package and embedded-source verification.

- [ ] **Step 3: Freeze a source-bound bundle**

Copy ELF/SELF/VPK/SUPRX, headers/archive, logs, manifests, analyzer output, and `SHA256SUMS` under `plugin-harness/dist/`.

The script must end with:

```text
Deployment: NOT PERFORMED
```

and contain no FTP, install, launch, or device-address string.

---

### Task 8: Hardware verification

**Files:**
- Modify after run: `yield-audit/public-relay/verification.json`
- Modify after run: `yield-audit/public-relay/plugin-harness/README.md`
- Modify after run: `yield-audit/RUNTIME_STATUS.md`

- [ ] **Step 1: Upload artifacts only after local verification**

Use `ux0:/0VPK/` for the VPK and a user-selected plugin path for the SUPRX. Do not install or edit `config.txt` without explicit approval at that point.

- [ ] **Step 2: Configure the harness title**

Add the SUPRX only under the plugin-harness title ID, reboot/reload taiHEN as required, and preserve the previous config.

- [ ] **Step 3: Run and retrieve reports**

Retrieve both report files and verify embedded source identities against the frozen manifest before interpreting results.

- [ ] **Step 4: Analyze correctness and performance**

Compare 1–4 owner throughput and steady-state latency against the earlier direct-relay hardware report. Distinguish helper multiplication cost, hook overhead, scheduler contention, and first-call initialization cost.

- [ ] **Step 5: Record the exact boundary**

If every functional test passes, mark the static library and main-module SUPRX complete for their documented contract. Keep the private kernel implementation and secondary-PRX interception explicitly unfinished.
