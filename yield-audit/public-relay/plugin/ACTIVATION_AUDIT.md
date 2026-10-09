# Vita Yield Thread SUPRX activation and lifetime audit

Date: 2026-10-08. Scope: the per-title user-mode SUPRX and taiHEN commit `309b3800bcb8ebbd5e4f5e5e920af3da3590b829`. This is separate from the unfinished private kernel-switch implementation.

## Verdict

The original plugin was not safe to unload, its pass-through paths depended on continuation references that taiHEN publishes after making a new hook callable, and its linked `SceLibc` dependency was unavailable in the target title. All three classes of defect now have direct negative evidence.

The corrected plugin remains resident until process termination. During hook installation it calls the SUPRX's own independent ThreadMgr imports. After a successful hook call has returned a nonzero reference, an acquire/release ready flag enables `TAI_CONTINUE`, preserving later hook-chain semantics. Explicit exit hooks use the same two-phase rule. A negative delay-hook installation result is treated as an ambiguous potentially-post-activation failure, so module start reports success and keeps the code resident rather than allowing a live hook target to disappear. The SUPRX allocator is now a bounded static pool, eliminating its previous `SceLibc` imports.

## 1. taiHEN continuation publication window

The user hook syscall stores the kernel hook result in a local `k_ref`, calls the kernel installer, then copies the reference into target user memory and creates a user UID:

- `.reverse-tmp/taihen-source/taihen-user.c:105-136`;
- kernel hook call at line 120;
- user reference copy at line 122;
- user UID creation at line 123.

The kernel installer activates a first hook before initializing and flushing all continuation fields:

- `.reverse-tmp/taihen-source/patches.c:389-421`;
- target patch installation at line 396;
- chain metadata initialization at lines 398-402.

The caller-visible kernel reference is assigned only at `patches.c:573`. `TAI_CONTINUE` immediately dereferences the supplied reference and its `next`/`old` fields at `taihen.h:345-352`.

A hook that passes through with `TAI_CONTINUE` can therefore run before its user reference exists if the target import is concurrently executed. The deterministic host test invokes each replacement from inside the mocked install operation, before writing its reference. The old delay pass-through fails on a zero-reference assertion. Negative trace: `.reverse-tmp/vyr-plugin-publication-red.QrQkGJ/output.txt`.

### Correction

The delay and exit hooks use their own module's ordinary ThreadMgr imports while their per-hook ready flag is clear. Those imports are distinct from the main executable import targeted by `TAI_MAIN_MODULE`.

On a normal successful return from `taiHookFunctionImport`, module start verifies that the copied reference is nonzero, then stores the ready flag with release semantics. Hook-side acquire loads gate all later `TAI_CONTINUE` calls. The host test verifies both phases:

1. replacement invocation before reference publication uses the SUPRX import;
2. invocation after module start uses the continuation chain;
3. a negative post-activation result leaves the hook permanently on the independent-import path.

The four-case lifecycle matrix passes under AddressSanitizer and UndefinedBehaviorSanitizer: ordinary success, optional exit-hook failure, pre-activation delay-hook failure, and simulated post-activation user-UID failure.

## 2. Negative user result can follow kernel activation

`taiHookFunctionImportForUser` creates the kernel hook before creating the user UID. If `ksceKernelCreateUserUid` fails at `taihen-user.c:123`, the function returns an error even though the kernel hook has already been installed. No rollback appears on that path.

The old module returned `SCE_KERNEL_START_FAILED` for every negative delay-hook result. That permits the loader to discard module text even when the main import already points into it. A host test simulates activation followed by a negative user result; the old module-start result fails the residency assertion. Negative trace: `.reverse-tmp/vyr-plugin-post-activation-red.hqkK3F/output.txt`.

The corrected module treats every negative result from the mandatory hook attempt as ambiguous and returns start-success while keeping continuation readiness disabled. A genuine pre-activation failure therefore leaves a small inert resident module; a post-activation failure leaves a valid resident replacement that uses its independent original import. Safety takes precedence over reporting a load failure that cannot prove rollback.

## 3. Live unloading is not established

Idle relay count is not proof that no CPU is currently entering, executing, or returning through a hook function. Releasing hooks sequentially also creates mixed partial states and does not supply a user-process quiescence protocol.

The old `module_stop` released hooks whenever the live-relay count was zero. The host test starts the plugin with no relays and requires stop-cancel without any release call. The old implementation fails this assertion. Negative trace: `.reverse-tmp/vyr-plugin-lifetime-red.Vk7457/output.txt`.

The corrected `module_stop` always returns `SCE_KERNEL_STOP_CANCEL`. The normal lifetime boundary is process termination.

## 4. Startup loading is quiescent with respect to the main thread

For title-config loading, taiHEN hooks `SceModulemgrForKernel` NID `0x432DCC7A`. `start_preloaded_modules_patched` first continues the original `ksceKernelStartPreloadingModules`, then synchronously calls `taiLoadPluginsForTitleForKernel` before returning (`hen.c:360-380`).

The 3.60 Processmgr path independently confirms the ordering. `fun_ProcessPreloadThreadEntry` calls `ksceKernelStartPreloadingModules` at `0xAF31D6`; only after that call returns and process bookkeeping succeeds does it start the process main thread at `0xAF3210`. Thus a SUPRX loaded through the normal title section patches the main executable's import before that main thread runs.

This evidence does not justify manually loading the SUPRX into an already-running title. Live late installation remains unsupported because no all-thread quiescence or instruction-patch transaction was demonstrated.

## 5. Exit cleanup and bounded leaks

The optional main-module hooks for `sceKernelExitDeleteThread` and `sceKernelExitThread` perform current-thread cleanup, then call the SUPRX's own independent exit import until their continuation is ready. After publication they continue the taiHEN chain.

Only main-module imports are covered. Threads that return from their entry point or exit through a secondary PRX import can retain a helper and synchronization objects until process termination. The fixed slot cap bounds this behavior. Explicit library users can call `vitaYieldThreadCleanup` directly.

## 6. A source-linked dependency can prevent export registration

The first `VYRP00001` hardware launch produced a complete PSP2 core before the
harness wrote reports. The crash thread had PC `0x00000000`, LR `0x81021401`,
and a page-translation prefetch abort. IDA maps LR to the instruction following
the harness's first call through the weak plugin import,
`vyrPluginSourceIdentity()` at linked address `0x810013FC`.

The coredump TTY ends with `Library not found: [SceLibc, ver=1]`. The deployed
SUPRX input contained `SceLibc` stubs for `calloc`, `free`, and `memset`. Its
module image was present, but loading stopped before the plugin export library
was registered. The weak import therefore remained null. This is distinct from
the already-correct weak-import ordering: a weak consumer import cannot recover
from a producer module that fails before export registration.

The SUPRX now builds with `VYR_RELAY_POOL_CAPACITY=64`, uses a lock-free static
relay pool and explicit initialization, and no longer links `SceLibc_stub`.
The normal static-library build remains heap-backed. The verifier rejects
`SceLibc`, `calloc`, `free`, or `memset` in both hard-float and soft-float SUPRX
artifacts. A separate host regression checks pool exhaustion and reuse; pooled
frontend suites pass under ASan/UBSan and TSan. Parsed crash evidence is frozen
under `../plugin-harness/dist/verification/failed-scelibc-20261009/`.

## Verification boundary

The current local verifier covers:

- delay-hook policy under ASan/UBSan;
- four activation/lifetime cases under ASan/UBSan;
- one-call frontend normal and two-slot-cap cases under ASan/UBSan and TSan;
- plugin static-pool allocation/reuse and pooled frontend cases under ASan/UBSan and TSan;
- hard-float and soft-float SUPRX builds;
- strict GCC analyzer checks;
- ELF ABI, undefined-symbol, external-atomic-runtime and forbidden-`SceLibc` checks.

The superseded SUPRX was executed once and failed at load time as described
above. The corrected SUPRX and matching harness `eboot.bin` were then installed,
byte-verified, and executed. The corrected report has `overall_pass=true`,
`fatal_error=0`, and all eight top-level tests pass. The report's observed
plugin identity matches the corrected source identity, and the post-run SUPRX
and installed `eboot.bin` downloads match the frozen artifacts byte-for-byte.

The integration harness validates main-module delay-hook activation, non-`1`
pass-through, multi-affinity fallback, cleanup/recreation, 128 lifecycle
cycles, direct-versus-hooked timing, and exact one-to-four-owner cyclic
fairness. Live-relay counts return to zero after every owner case. Direct and
hooked steady medians are both 92 microseconds on the tested device state. The
source-bound run is archived at
`../plugin-harness/device-runs/run-20261009T100605Z/hardware-verification.json`.

This does not prove safe live unload, secondary-PRX import coverage, arbitrary
title compatibility, or system-wide semantics. Those remain outside the
audited main-executable, per-title boundary.
