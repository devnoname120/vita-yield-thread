# Vita Yield Relay Device Harness Design

Date: 2026-10-08

## Scope

Build a standalone diagnostic PS Vita VPK that links the public user-space relay in `yield-audit/public-relay/` and validates its behavior on real hardware. The harness must remain isolated from the unfinished private kernel-yield implementation and must not patch, hook, or load kernel code.

This implementation pass is local-only. It may build and inspect the VPK, but it must not upload, install, launch, or otherwise deploy it to the Vita until the user explicitly asks.

## Deliverables

- A minimal VPK with a dedicated title ID and no interactive UI dependency.
- A deterministic test runner using public Vita APIs only.
- A JSON report written to `ux0:/data/vita-yield-relay-results.json`.
- A human-readable summary written to `ux0:/data/vita-yield-relay-summary.txt`.
- Hard-float and soft-float compile/link checks; the deployable VPK uses the normal hard-float VitaSDK image.
- Local verification scripts that inspect the packaged VPK and ensure the relay archive is linked into the test executable.

## Architecture

### Application entry

`main` creates one coordinator thread and waits for it to finish. The coordinator is pinned to `SCE_KERNEL_CPU_MASK_USER_0` and uses a fixed ordinary user priority of 160. It owns the report writer and runs single-owner tests. Multi-owner tests create additional priority-160 threads pinned to the same CPU.

No test depends on the launch thread's inherited priority or affinity.

### Test runner

Tests return structured records rather than aborting. Every record includes:

- test name;
- pass/fail status;
- native or relay error code;
- expected and observed sequence where relevant;
- iteration count;
- timing statistics where relevant.

The runner stops only when continuing could invalidate later results, such as failure to create the coordinator or report file. Individual behavioral failures are recorded and later tests continue when cleanup succeeds.

### Report writer

The harness accumulates bounded results in memory, writes one complete JSON document to a temporary path, closes it, and publishes it with `sceIoRename`. The report includes build identity, title ID, relay source hash, test configuration, all test records, and an overall result.

A short plain-text summary is written beside the JSON report. The JSON file is authoritative.

## Behavioral tests

### 1. API smoke and no-peer handoff

Create a relay in the pinned coordinator, perform warmup handoffs, then perform a bounded number of measured handoffs with no application peer. Every call must return `VYR_OK`; destruction must clear the relay pointer.

### 2. Equal-priority FIFO peers

Create two or three peer threads at the owner's priority and affinity. Make them ready in a known order while the owner remains running. Each peer records its ID and blocks/exits. The owner then calls the relay. Existing equal-priority peers must execute in their ready order before the relay returns to the owner.

### 3. Multi-owner round robin

Create three owner threads, each with its own relay, at priority 160 on the same CPU. A semaphore barrier releases them in deterministic order. Each owner records its ID immediately before every relay call. The expected trace is repeated `0,1,2` rotation for the configured number of rounds. Each owner destroys only its own relay.

### 4. Lower-priority exclusion

Make one lower-priority peer ready before the owner calls the relay. The relay must return before the lower-priority peer records execution. The coordinator then blocks to permit cleanup and verifies that the peer eventually ran.

### 5. Ownership and configuration guards

- A non-owner thread calling `vitaYieldRelayYield` must receive `VYR_OWNER`.
- Temporarily observed affinity or priority drift must return `VYR_CONFIGURATION` without poisoning an otherwise valid relay.
- After restoration, the relay must remain usable.

### 6. Lifecycle stress

Repeatedly create, yield, and destroy relays. This checks resource cleanup on the real kernel and catches handle exhaustion or teardown failures not represented by the host adapter.

## Timing tests

Use a monotonic Vita system/process-time API with microsecond resolution. After warmup, record individual durations for:

- no-peer relay handoff;
- `sceKernelDelayThread(200)` under the same affinity and priority;
- an empty timing-loop baseline.

Report count, minimum, median, 95th percentile, 99th percentile, maximum, arithmetic mean, and baseline-adjusted mean. Preserve raw bounded samples in the report only if the report remains reasonably small.

Timing is descriptive, not a pass/fail criterion except for clock monotonicity and successful calls. The harness must not claim the relay is faster until measured on hardware.

## Synchronization

Use kernel semaphores or event flags for setup barriers and cleanup. Setup synchronization occurs outside measured relay intervals. Shared trace indexes use C11 atomics that are already verified to lower to inline ARM exclusives in the relay build.

Tests must avoid `sceKernelDelayThread` except for the explicit comparison benchmark. No polling delay is used to establish ordering.

## Error handling and cleanup

Every acquired relay, thread, semaphore/event flag, and file descriptor has one owner and one cleanup path. Cleanup errors are recorded separately from the primary test failure. A retained relay descriptor after failed destruction is never yielded again.

The application writes the best report possible before exit. A fatal setup failure writes a minimal report with the native error code.

## Build and packaging

The harness lives under `yield-audit/public-relay/device-harness/` and consumes the relay source as a CMake subdirectory or direct static target. It links the actual user stubs established by the consumer-link audit:

- `SceLibKernel_stub`;
- `SceKernelThreadMgr_stub`;
- file I/O and app/runtime stubs required by the harness.

CMake builds an ELF, SELF, and VPK. The VPK uses a dedicated test title ID and contains no proprietary firmware data.

## Local verification

Before any future deployment:

1. build with hard-float VitaSDK GCC 15.2.0 using `-Wall -Wextra -Werror`;
2. link and package the VPK;
3. inspect ELF attributes and unresolved symbols;
4. list VPK contents and validate the generated SFO/title ID;
5. run host tests and scheduler model against the same relay source hash;
6. record artifact hashes in a harness verification manifest.

## Explicit non-goals

- No kernel plugin or executable-text publisher.
- No hook of `sceKernelDelayThread`.
- No attempt to emulate interrupt or dispatch-disabled contexts.
- No automatic deployment in this pass.
- No claim of scheduler fairness outside the fixed same-priority, same-core contract.
