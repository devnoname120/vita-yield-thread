# Timer-free public-API relay for PS Vita

This is a restricted user-space alternative to the private kernel yield implementation. It uses existing mutex, condition-variable and thread APIs. It does not patch the kernel, write executable memory, hook `sceKernelDelayThread`, or create a timer wait.

**Status, 2026-10-09:** the current source-hashed low-level relay passes AddressSanitizer/UndefinedBehaviorSanitizer, ThreadSanitizer, repeated stress and all 36 admitted scheduler-model cases; the model still reproduces the intentionally rejected lower-priority-helper counterexample. The persistent one-call frontend and hook policy pass their host suites, and VitaSDK GCC 15.2.0 builds the combined static library and SUPRX for hard-float and soft-float ABIs without an external atomic runtime. The direct-relay VPK passed 9/9 hardware tests. The corrected per-title SUPRX and `VYRP00001` integration harness also passed hardware validation: 8/8 top-level tests, exact one-to-four-owner cyclic fairness, correct fallback/cleanup accounting, and no measurable steady hook penalty at the timer's resolution. The temporary test-only taiHEN section and active SUPRX were removed after validation, with the active config restored byte-for-byte to the preserved pre-test content. This validates the requested user-mode library and per-title plugin scope; it does not complete the separate private kernel-switch publisher.

## Device harness

The standalone harness uses title ID `VYRL00001`, embeds exact relay and harness source identities, exercises same-core FIFO/guard/lifecycle behavior, and writes JSON/text reports under `ux0:/data/`. Its package verifier checks SFO metadata, exact VPK contents, safe ZIP paths, eboot/SELF identity, artifact hashes, and the embedded build identity. Running this VPK does not activate the private kernel prototype.

## Delay-hook plugin harness

The separate `VYRP00001` harness validates `plugin/vita-yield-thread.suprx` and
the one-call frontend through generated weak imports rather than statically
linking the relay. The first device launch exposed an unavailable `SceLibc`
dependency in the SUPRX; the corrected plugin uses a fixed 64-entry static
relay pool. The corrected source-bound run passed all tests and exact fairness
traces for one through four owners. Direct and hooked steady medians were both
92 microseconds, while aggregate throughput remained approximately 9.3--9.4k
operations per second as owner count increased. Evidence is preserved under
`plugin-harness/device-runs/run-20261009T100605Z/`.

## Contract

Each relay belongs to the thread that creates it. That thread must use a stable effective priority in the admitted range 1..254 and must explicitly select exactly one user CPU. In the public ABI the masks are `SCE_KERNEL_CPU_MASK_USER_0` (`0x00010000`), `USER_1` (`0x00020000`) or `USER_2` (`0x00040000`), not the kernel's low-bit masks. Create and destroy the relay outside performance-critical loops; reuse it for subsequent handoffs.

No other thread may call yield or destroy on the same relay. Multiple threads may each own independent relays. The application must keep the owner's priority and affinity stable throughout each call, must not externally modify the helper, and must destroy the relay before its owner exits or the containing code is unloaded. In particular, priority inheritance or another thread changing affinity after an admission check is not made atomic by these public APIs. The checks detect observed configuration changes; they do not prevent concurrent changes.

Callbacks that can reenter the relay, asynchronous cancellation/forced termination, external deletion of its synchronization objects, and corrupted handles are outside the supported contract. The implementation is not a general kernel-callable primitive, an IRQ-safe operation, or a replacement for dispatch-disabled code. Helper wait errors are reported through the shared predicate and reply notification; failure of the recovery primitives themselves can still strand an already-waiting owner. No recovery guarantee covers arbitrary simultaneous or persistent synchronization failures. There is no watchdog timer or periodic poll concealed in the implementation.

## Interface

```c
VitaYieldRelay *relay = NULL;
int result = vitaYieldRelayCreate(&relay);
if (result == VYR_OK) {
    result = vitaYieldRelayYield(relay);
}
if (relay != NULL) {
    int cleanup_result = vitaYieldRelayDestroy(&relay);
}
```

This example assumes that the caller has already configured its required fixed priority and one-core affinity. The library never changes the caller's scheduling policy or affinity. It creates a helper using the sampled priority and public affinity mask, then verifies the helper's observed configuration before returning successful creation.

`vitaYieldRelayCreate` requires a null output pointer value. An error can leave a non-null descriptor when cleanup could not complete; retain it and call destroy again, not yield. `vitaYieldRelayDestroy` closes the descriptor before attempting resource cleanup and nulls the pointer only after the helper has exited and all owned kernel objects have been deleted. A teardown error leaves the descriptor available for retry; further yields return `VYR_CLOSED` without using partially torn-down handles. Do not reuse aliases after successful destruction.

The library reserves `VYR_ARGUMENT`, `VYR_OWNER`, `VYR_CONFIGURATION`, `VYR_CLOSED`, `VYR_MEMORY` and `VYR_PROTOCOL`. Native negative results are otherwise retained, including scheduling-query errors. A query error before the transaction does not poison an idle relay. Once a synchronization error poisons a relay, subsequent admitted yield calls report that error rather than pretending a handoff occurred. Once destruction starts, `VYR_CLOSED` takes precedence for the owner.

The `CMakeLists.txt` declares a static library and propagates `SceLibKernel_stub` and `SceKernelThreadMgr_stub` as link dependencies. Build it with the same VitaSDK floating-point ABI as its application. The host adapter and test sources are not part of the Vita library target. `SceLibKernel_stub` provides the creation, wait, lock and query entries used here; `SceKernelThreadMgr_stub` provides the deletion, signalling, unlock and affinity entries. The similarly named `SceThreadmgr_stub` archive does not exist in the current VitaSDK distribution.

An optional `VYR_BUILD_LINK_CHECK=ON` target links `vita-yield-relay-link-check.elf`. Its `link_check.c` retains references to the explicit relay API and the one-call frontend but never calls them. This distinguishes a successful archive build from successful resolution of the archive's dependencies by a consumer. The check passes with the current hard-float and soft-float VitaSDK images. It is not a Vita scheduling test and is not packaged or installed. Linking the installed raw archive outside this CMake project requires the application to supply the listed stub libraries; a static archive does not carry CMake's transitive link metadata.

## Handoff and scheduling semantics

Both condition variables share one private non-recursive mutex. The caller sets the request predicate and signals the request condition while holding that mutex, then enters a condition wait for acknowledgement. The helper cannot acknowledge until it acquires the same mutex. It clears the request, sets the acknowledgement predicate, signals the reply condition, and waits for another request. Predicate loops handle spurious wakes and requests signalled before the helper starts waiting.

With the fixed same-core/same-priority contract, the helper is ready before the owner blocks. Existing eligible peers at that priority remain ahead of the helper. Acknowledgement wakes the owner onto the native ready-queue tail. Once the helper blocks again, the highest-priority ready thread is selected. With no peers this introduces an owner-to-helper-to-owner handoff; it is not a zero-cost instruction.

Higher-priority work retains precedence. Lower-priority work is not intentionally admitted by the handoff. A same-priority peer that never blocks or yields can prevent completion indefinitely, as can higher-priority runnable work. There is no minimum timer duration or latency bound. On the tested Vita the latest source-bound run measured a 92-microsecond median and 93-microsecond mean, versus 373/376 microseconds for an ordinary `sceKernelDelayThread(200)` request. These are descriptive measurements for one device state, not a general bound.

This consumes one helper thread with a requested 16 KiB stack, one mutex and two condition variables per owner. The application and helper execute several synchronization syscalls per handoff. It is consequently not a performance-equivalent substitute for a direct scheduler yield.

## Intercepting `sceKernelDelayThread(1)`

Import interception is a separate integration layer from the library. The relay
may be called directly by an application, while the implemented taiHEN user
plugin under `plugin/` hooks the configured title's main-module
`sceKernelDelayThread` import and conditionally replaces only calls whose
argument is `1`.

The ordinary import belongs to library `SceThreadmgr` NID `0x859A24B1`; the function NID is `0x4B675D05`. A user import hook should target those NIDs with `taiHookFunctionImport`, not a compiler-generated veneer address. The related entries are distinct imports and require separate policy if they are ever handled:

| Entry | Function NID | Replacement policy |
|---|---:|---|
| `sceKernelDelayThread` | `0x4B675D05` | A targeted `usec == 1` substitution is mechanically possible. |
| `sceKernelDelayThread200` | `0x97C4A7C4` | Do not assume the ordinary hook catches it. |
| `sceKernelDelayThreadCB` | `0x9C0180E1` | Do not substitute with this relay; callback-check semantics would be lost. |
| `sceKernelDelayThreadCB200` | `0x34938242` | Separate import and callback semantics. |

VitaSDK may emit a local symbol such as `__sceKernelDelayThread_from_thumb` when Thumb code calls the ARM-mode import stub. It is a linker-generated interworking veneer: the Thumb caller branches to the veneer, the veneer switches instruction sets, and execution continues at the same ordinary `sceKernelDelayThread` import stub. It has no independent NID or kernel implementation. Its address is local to one linked module and may be absent from ARM-only callers, so it is not a stable or complete hook target. Hooking the import catches calls routed through that veneer as well as direct ARM callers in the same importing module.

IDA inspection of the 3.60 and 3.65 ThreadMgr implementations shows that the ordinary entry normalizes nonzero requests from 1 through 199 microseconds to 200 microseconds before entering the timed-wait path. A request of zero follows the documented immediate-return path and does not yield. The separate `sceKernelDelayThread200` compatibility entry first changes requests less than or equal to 200 to 201 microseconds. Consequently, the device harness's ordinary 200-microsecond delay measurements are the relevant comparison for an ordinary `sceKernelDelayThread(1)` call on the inspected firmwares.

Replacing that call is not semantically transparent. A timed delay removes the caller until its deadline and can therefore allow lower-priority threads to run. The relay intentionally transfers execution only through a same-priority, same-core helper and excludes lower-priority work while eligible higher/equal-priority work exists. It has no timer, callback processing or latency guarantee, and a permanently runnable equal- or higher-priority peer can prevent completion indefinitely. Code that uses a one-microsecond delay for actual elapsed-time semantics must not be rewritten as a relay yield.

A safe targeted hook needs at least the following integration policy:

- whitelist titles, importing modules and preferably audited call sites that use `sceKernelDelayThread(1)` as a scheduling idiom;
- keep one relay per calling thread, because a relay is owned by the thread that created it and cannot be shared by arbitrary callers;
- create the relay only for a caller with a stable direct priority and an explicit one-CPU affinity, and use the original import when creation or pre-transaction admission fails;
- do not blindly call the original delay after an operational relay failure: the relay may already have performed part or all of a handoff, so adding a timed wait can double-block the caller and conceal a poisoned synchronization state;
- call the original continuation for every argument other than `1`, during recursion avoidance, and for ineligible threads;
- release per-thread relay state before thread exit or plugin unload, and hook every PRX whose own import must be covered rather than assuming the main executable's import is process-global.

With taiHEN already present, the implemented per-title import redirection lives
in a user plugin and requires no new custom kernel plugin. Its corrected
hardware run validates the main-executable import path and the documented
fallback/cleanup policy for `VYRP00001`. A transparent system-wide replacement
across arbitrary processes, hooks for independently importing PRXs, or a true
native scheduler yield callable from kernel context crosses a different
boundary and requires additional integration. The current user-space relay
must not be called from kernel context, and the diagnostic kernel module in the
sibling `runtime/` directory does not implement the unfinished native switch.

## Native ordering evidence

The following was inspected in the existing IDBs rather than inferred from function names:

| Native operation | Firmware 3.60 | Firmware 3.65 |
|---|---|---|
| Non-callback condition-wait wrapper | `0xBC03A8` | `0x81020434` |
| Condition-wait worker | `0xBBFA28` | `0x8101FAB4` |
| Associated mutex release while the condition lock remains held | `0xBBFD06` | `0x8101FD92` |
| Publish WAITING state | `0xBB0230` | `0x810102BC` |
| Publish ordinary wait-list links | `0xBB023C..0xBB0244` | `0x810102C8..0x810102D0` |
| Release the condition-object lock | `0xBB0260` | `0x810102EC` |
| Enter native wait/release scheduling | `0xBB0286` | `0x81010312` |

On 3.60, condition signalling takes that condition lock at `0xBC041A` and the selected waiter's TCB lock at `0xBC048E`. The native waiter retains its TCB lock through publication and into scheduler release. The local wake path tail-enqueues at `0xBA1C2C` and only requests preemption for a strictly higher-priority waiter. The public affinity getter shifts the result left by 16 at `0xBCC4CC`.

The 3.60 user `sceKernelGetThreadCurrentPriority` at `0x811588CC` reads the priority cached in the user thread-control area. ThreadMgr initializes that slot from the internal priority at `0xBA2080..0xBA208C` and refreshes it on effective-priority changes at `0xBA3A18` and `0xBA3B2E`. The creation core accepts direct priorities 1..254 at `0xBA62A8..0xBA62AE`; tagged user priorities take a separate mapping path. The raw creation wrapper at `0xBCE708` validates the public affinity encoding, shifts the mask right by 16 at `0xBCE7C8`, and forwards the priority argument. Native creation errors are propagated, and the helper's startup handshake checks that its actual effective priority and public affinity match the owner's sampled configuration. The public thread-end wait at `0xBCE85C` accepts null status and timeout arguments, matching the relay's teardown call.

A null timeout follows the no-timer branch of the shared wait worker. Using the kernel's complete condition-wait operation establishes the wait-list/GUID bookkeeping required by scheduler reason 4; this is not the previously rejected manual READY-enqueue plus reason-4 composition.

These static observations support the protocol argument. The corrected device report supplies the corresponding hardware test for the admitted cases; the host pthread scheduler still does not emulate Vita priorities or affinity.

## Verification and corrected defects

The current suite exercises repeated handoffs, eight concurrent owner/helper pairs, spurious wakes, all three public user-CPU masks, wrong-owner rejection, observed priority/affinity drift, publication-before-lock, synchronization/query/teardown failures, partial-creation cleanup and repeated creation/destruction. It also injects thread-ID failure while cleanup must recover a caller-owned mutex. The adapter asserts mutex ownership and waits for helper completion before permitting thread deletion. It tracks owned kernel-object counts.

The tests exposed a cleanup defect: a condition-wait error followed by a failed mutex-ownership query could leave the caller holding the mutex, and destroy then attempted to lock it recursively. Destruction now checks and releases caller-owned residual mutex state before starting its stop/join sequence. The failing trace is retained in `.reverse-tmp/yield-build/relay-recovery-before.txt`.

A separate IDA/header cross-check exposed a test-adapter ABI error: both the adapter and initial implementation used kernel-format affinity masks. The public ABI uses the mask shifted left by 16. The corrected adapter and tests reject raw kernel masks and accept all three public masks. The negative trace is retained in `.reverse-tmp/yield-build/relay-affinity-before.txt`.

`host-results.txt` and `tsan-results.txt` are the current post-correction sanitizer logs. `scheduler_model.py` separately checks 36 idealized FIFO schedules across nine priority values and one, two, three or eight owners. It also reproduces a counterexample where a lower-priority helper permits lower-priority application work to run first. `verification.json` binds those results, both Vita ABI link checks, and the corrected hardware report to exact source and artifact hashes. The model still does not reproduce Vita machine code, simultaneous SMP or memory ordering.

`unimplemented.c` is an intentionally nonfunctional negative baseline and is excluded from the production library target. Its test fails at successful creation. No proprietary firmware bytes are included in this directory.
