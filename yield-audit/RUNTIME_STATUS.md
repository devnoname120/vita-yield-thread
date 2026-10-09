# Vita yield runtime integration status

Updated: 2026-10-09.

## Current boundary

`runtime/module.c` now exists as a diagnostic-only module. It reads and fingerprints loaded modules; `ksceKernelYieldThread` returns `YIELD_NOT_READY`. It is not the blocked executable publisher, and no working private-switch kernel plugin has been built or deployed.

Subsequent work implemented the materially different user-space relay in `public-relay/`. The 2026-10-08 audit reproduced and corrected helper-publication, unlock, teardown-closure, helper-exit, native-query and residual-ownership failures. The current low-level relay passes ASan/UBSan, TSan, repeated stress and the 36-case scheduler model. The one-call frontend separately passes normal and cap-exhaustion ASan/UBSan and TSan suites. VitaSDK GCC 15.2.0 builds and consumer-links the combined library for hard-float and soft-float ABIs; atomics lower inline without an external atomic runtime. The current direct-relay VPK completed a source-bound hardware run with `overall_pass=true`, `fatal_error=0`, 9/9 passing tests, an exact 192-entry round-robin trace, and measured means of 93 microseconds for the relay versus 376 microseconds for an ordinary 200-microsecond delay request. The installed `eboot.bin` was downloaded and matched the verified local SELF byte-for-byte. See `public-relay/ERROR_RECOVERY.md`, `public-relay/verification.json`, and `public-relay/device-harness/dist/verification/device-run-3-verification.json`. This completes validation of the restricted direct relay, not the private kernel runtime.

The separate `VYRP00001` delay-hook hardware launch initially failed before report publication. Its complete PSP2 core records a null-PC prefetch abort from the first weak plugin import, while the TTY records `Library not found: [SceLibc, ver=1]`. The old SUPRX imported `calloc`, `free`, and `memset`, so it did not complete export registration. The corrected SUPRX uses a plugin-only 64-entry static relay pool and contains no `SceLibc` dependency; the ordinary static library remains heap-backed. Two complete local verifier runs pass across host sanitizers, analyzer, hard/soft SUPRX builds, weak imports and package/source identities. The corrected hardware relaunch completed with `overall_pass=true`, `fatal_error=0`, and 8/8 passing tests. Exact cyclic fairness passed for one through four owners, every owner completed 64 operations, peak/final live-relay accounting matched, and aggregate throughput remained approximately 9.3--9.4k operations per second. Direct and hooked steady medians were both 92 microseconds, with means of 93 and 92 microseconds. The retrieved SUPRX and installed `eboot.bin` match the corrected frozen artifacts byte-for-byte and no new core dump was created. After validation, the user requested cleanup: the `*VYRP00001` config stanza and active SUPRX were removed, and the 726-byte active config again matches the preserved pre-test SHA-256. See `public-relay/plugin-harness/device-runs/run-20261009T100605Z/hardware-verification.json`, `public-relay/plugin-harness/dist/verification/failed-scelibc-20261009/ROOT_CAUSE.md`, `public-relay/plugin-harness/deployment/crash-fix-deployment-20261009T090755Z.json`, and `public-relay/plugin-harness/deployment/removal-20261009T102810Z.json`.

The remaining sections record the earlier private-runtime pass, dated 2026-10-07; its test results were not refreshed by the public-relay work.

## Changes saved in this pass

- `runtime/yield_runtime.c` implements `yield_prepare_runtime`. It validates non-overlapping ThreadMgr/IntrMgr images, finds compatible allowlisted profiles, rejects invalid or overlapping code/helper/proxy destinations, constructs the private switch through the existing C builder, and returns an unpublished binding table. Failure clears the output bindings. Preparation never sets readiness.
- `runtime_prepare_checks.py` adds checks for supported preparation, stale-output clearing, invalid destinations, overlapping images/storage, modified regions, and preservation of unpublished readiness. This suite has not completed execution.
- `yield_entry.S` now executes `ISB` after the acquire-side `DMB` following its readiness load. The producer's pipeline synchronization cannot substitute for synchronization on the executing CPU.
- `yield_prefix.S` allows a `YIELD_RUNTIME` build to omit the rejected prefix-only experiment while retaining the equal-priority helper.

The runtime preparation code is not a module loader or executable-code publisher. It stages bytes and metadata only.

## Completed native context verification

`native_context_checks.py` completed successfully against both supplied 3.60 and 3.65 IntrMgr/ThreadMgr fixtures. Per firmware, the no-FP, full-layout FP, and tagged-layout FP configurations each completed 248 native exception returns, for 744 per firmware and 1,488 total.

Each configuration includes 72 no-peer calls, 16 rotation traces with five checked prior-call resumptions per trace, and 96 migrated resumptions. D8-D15, FPSCR and FPEXC restoration are checked in the FP configurations. CPU identity, time, locks and PMU/debug coprocessor state remain modeled; the MMU is disabled and there is no simultaneous hardware SMP or interrupt delivery.

The successful run predates the later reader-side ISB edit. It must not be described as a post-edit regression run. Results are in `native-context-results.json` and the corresponding command log at `.reverse-tmp/yield-build/native-context-latest.txt`.

IDA reinspection of 3.60 IntrMgr `0xA34A84..0xA34DD8` confirms that ordinary restoration exits through `RFEFD`; the bad-user-return path panics. No ordinary function return was found. The entry's unexpected-return trap therefore remains appropriate for the inspected restore implementation.

## Blocked operations and unverified changes

The first invocation of `runtime_prepare_checks.py` was blocked because the tool could not determine its safety status. A later command submitted compilation of the runtime shared library and the changed entry object, but its completion result could not be obtained: polling was also blocked. No successful build or test result is claimed for the final runtime-preparation source or the ISB edit.

A `write_file` request to create `runtime/module.c`, containing the private executable-text publisher and syscall-module integration, was explicitly blocked by the tool's safety checks. That publisher was not written or rerouted through another tool or command. A later, separately requested diagnostic-only module was saved at that path; it does not activate the private switch.

No SKPRX or completed private syscall module was produced. The public-relay diagnostic VPK is a separate user-space artifact and does not activate the private switch; its successful hardware execution is not evidence that the private runtime is deployable. Safe private-code publication, module exports/lifetime integration, final private-runtime builds, startup-failure tests and hardware validation remain outstanding.

## Architectural reference

Arm explains the executing-core pipeline synchronization requirement in [Caches and self-modifying code: working with threads](https://developer.arm.com/community/arm-community-blogs/b/architectures-and-processors-blog/posts/caches-self-modifying-code-working-with-threads). The article uses AArch64 examples and explicitly notes that the concepts also apply to AArch32. The Vita-specific cache implementation still needs to be bound to a completed, verified publisher; adding the consumer ISB alone is not a complete publication protocol.
