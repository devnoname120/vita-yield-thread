# Vita Yield Library and SUPRX Design

Date: 2026-10-08

## Scope

Turn the hardware-validated user-mode relay in `yield-audit/public-relay/` into two consumable forms:

1. a statically linkable library with a direct per-thread yield API;
2. a taiHEN SUPRX that redirects the main executable's ordinary `sceKernelDelayThread(1)` import to that API.

A custom SKPRX is not required for this per-title user-mode design. The unfinished private scheduler implementation remains a separate kernel project and is not activated by these deliverables.

The broad policy requested by the user is intentional: every intercepted call whose argument is exactly `1` is treated as a yield request. Other values, including `0`, callback variants, and compatibility variants, retain their original behavior.

## Existing foundation

The low-level relay remains authoritative:

```c
int vitaYieldRelayCreate(VitaYieldRelay **relay);
int vitaYieldRelayYield(VitaYieldRelay *relay);
int vitaYieldRelayDestroy(VitaYieldRelay **relay);
```

Each relay belongs to one owner thread. It creates one same-priority, same-CPU helper thread and uses one mutex plus two condition variables to perform a timer-free handoff. The corrected device harness has already validated no-peer operation, equal-priority FIFO order, lower-priority exclusion, ownership/configuration guards, lifecycle stress, three-owner round robin, and latency on hardware.

## Deliverable 1: static library

### Public API

Keep the explicit low-level handle API and add a convenience layer:

```c
int vitaYieldThread(void);
int vitaYieldThreadCleanup(void);
```

`vitaYieldThread()` lazily creates one relay for the current thread and reuses it on subsequent calls. `vitaYieldThreadCleanup()` destroys only the current thread's relay and must be called by that thread before it exits when deterministic cleanup is required.

Compiler TLS is unavailable in the Vita GCC configuration. The implemented frontend uses a bounded lock-free slot table keyed by the address returned from `sceKernelGetTLSAddr(0)`. It treats that address only as a stable current-thread identity token and never reads or writes the TLS slot's contents. Hard-float and soft-float builds must demonstrate inline atomic lowering and successful consumer linkage without an external atomic runtime.

### Failure semantics

Creation and pre-transaction admission failures are returned unchanged. Once a relay request has been successfully published, the convenience layer never adds a timed delay afterward, because that could double-block a call that already performed or partially performed a handoff.

The low-level API remains available to applications that need explicit lifecycle control, custom error policy, or deterministic resource accounting.

## Deliverable 2: taiHEN SUPRX

### Hook target

The plugin installs an import hook in `TAI_MAIN_MODULE`:

- library: `SceThreadmgr`, NID `0x859A24B1`;
- function: `sceKernelDelayThread`, NID `0x4B675D05`.

The hook function implements:

```text
usec != 1  -> continue the hook chain after publication; otherwise use the SUPRX's own import
usec == 1  -> attempt vitaYieldThread()
```

The callback-aware and compatibility imports are not hooked:

- `sceKernelDelayThread200`, `0x97C4A7C4`;
- `sceKernelDelayThreadCB`, `0x9C0180E1`;
- `sceKernelDelayThreadCB200`, `0x34938242`.

The plugin hooks only the main executable in the first release. Calls made through another PRX's independent import are outside this release's coverage. The implementation and documentation must not claim process-wide interception.

The normal deployment path is title-config loading before the process main thread starts. Manual late loading into an already-running title is unsupported because no live import-patch quiescence protocol is established.

taiHEN activates a new hook before publishing its continuation reference to the user plugin. Each replacement therefore uses the SUPRX's own independent ThreadMgr import until a release/acquire ready flag proves that a successful install returned a nonzero reference. It then uses `TAI_CONTINUE` so other hooks in the chain are preserved. A negative user result is treated as potentially post-activation because user-UID creation follows kernel-hook installation; the module remains resident instead of returning start-failure and risking a live pointer into unloaded text.

### Per-thread state

The first intercepted `DelayThread(1)` on a thread lazily creates that thread's persistent relay/helper. Later calls reuse it. A recursion guard prevents the hook from re-entering itself during initialization or cleanup.

A process-wide atomic count caps live relays. If the cap is reached, initialization fails, or the caller does not satisfy the relay's fixed single-CPU affinity and ordinary priority contract, the hook calls the original delay because no relay transaction began.

### Thread and module lifetime

The plugin also attempts import hooks for explicit `sceKernelExitDeleteThread` and `sceKernelExitThread` calls from the main executable. Those hooks call `vitaYieldThreadCleanup()`, then use the same independent-import-before-publication and continuation-after-publication rule.

A thread that simply returns from its entry function may bypass those imports. Its helper and synchronization objects can therefore remain until process exit. This is a documented bounded process-lifetime leak, counted against the relay cap. The operating system reclaims the process's user threads and objects at process termination.

The plugin does not claim safe live unloading in any state. An empty relay count does not prove that no CPU is entering, executing, or returning through replacement code. `module_stop` always returns stop-cancel; process termination is the only supported lifetime boundary.

### Error policy

- Before a relay request is published: fall back to the original `sceKernelDelayThread(1)`.
- After a request is published: never call the original delay in the same invocation.
- A completed handoff is reported as success even if post-handoff bookkeeping poisons the per-thread relay; the next call falls back after cleanup/reinitialization when possible.
- An indeterminate post-publication failure is returned as an error rather than hidden behind a second wait.

The convenience layer records enough transaction state to make this distinction; the plugin does not infer it from the numeric error code alone.

## Deliverable 3: SKPRX decision

No custom SKPRX is produced for the requested per-title integration. taiHEN's existing kernel service provides the import-hook mechanism, while the replacement function and relay execute inside the target user process.

A custom SKPRX would be required only for one of these materially different goals:

- a true global scheduler primitive callable from kernel context;
- kernel callers of delay/yield;
- automatic injection/coordination across every process and dynamically loaded module;
- completion of the private native scheduler-switch implementation.

Those goals remain outside this design.

## Build layout

```text
yield-audit/public-relay/
  vita_yield_relay.c/.h          low-level relay
  vita_yield_thread.c/.h         per-thread convenience API
  plugin/
    main.c                        taiHEN hooks and policy
    CMakeLists.txt
    vita-yield-thread.yml
  plugin-harness/
    ...                           standalone VPK stress/benchmark app
```

The static library contains both the low-level and convenience layers. The SUPRX statically links that library and `taihen_stub`.

## SUPRX test VPK

A dedicated VPK validates the plugin integration rather than calling only the low-level relay directly. Its title ID is distinct from the earlier relay harness so both can remain installed.

### Functional coverage

- `sceKernelDelayThread(1)` returns through the plugin and rotates equal-priority peers;
- `sceKernelDelayThread(2)` and `sceKernelDelayThread(200)` retain timed-delay behavior;
- wrong priority and multi-CPU affinity cause pre-transaction fallback rather than partial relay execution;
- multiple calling threads each obtain independent relay state;
- explicit per-thread cleanup permits recreation;
- repeated initialization and cleanup do not exhaust handles.

### Multithread performance coverage

Run 1, 2, 3, and 4 owner threads pinned to one CPU at the same priority. Each owner performs warmup followed by a fixed number of intercepted calls. Record:

- first-call initialization latency;
- steady-state per-call minimum, median, p95, p99, maximum, and mean;
- aggregate calls per second;
- total wall time;
- per-owner progress and fairness;
- live relay/helper count before, during, and after explicit cleanup;
- failures, stalls, and cleanup errors.

A control phase measures the same computation/synchronization workload with no `DelayThread(1)` calls. A pass-through phase measures `DelayThread(2)` while the hook is installed. Performance results are descriptive; correctness, bounded completion, no starvation, and no resource growth after explicit cleanup are pass/fail criteria.

The report is written atomically as JSON and text under `ux0:/data/`, with exact source identities and artifact hashes. A watchdog produces a fatal report instead of hanging indefinitely.

## Testing strategy

### Host tests

- Preserve all existing ASan/UBSan, TSan, failure-injection, stress, and scheduler-model tests.
- Add tests for lazy per-thread creation, independent token-keyed state, recursion prevention, cap handling, explicit cleanup, safe fallback classification, and post-publication no-fallback behavior.
- Build a host shim for taiHEN continuation and activation ordering. It must invoke replacements before publishing references, model optional hook failure and post-activation user-UID failure, verify hook-chain continuation after publication, and require permanent module residency.

### Vita builds

- Build and consumer-link static archives for hard-float and soft-float VitaSDK ABIs.
- Build the SUPRX and inspect imports, module metadata, ARM attributes, undefined symbols, and atomic lowering.
- Build the plugin harness VPK with hard-float VitaSDK and perform a soft-float compile/link check.

### Hardware tests

- Install the SUPRX under the harness title in `config.txt`.
- Run the plugin harness and retrieve its source-bound reports.
- Repeat the multithread benchmark to detect large variance or resource growth.
- Preserve the earlier direct-relay 9/9 PASS report as a separate baseline.

## Explicit limits

- The SUPRX does not hook imports in arbitrary secondary PRXs in this release.
- A thread that returns without using an intercepted exit API may retain its helper until process exit.
- The plugin does not alter callback-aware delay calls.
- The broad `usec == 1` substitution intentionally changes timed-wait semantics for configured titles.
- No custom kernel plugin or native scheduler patch is included.
