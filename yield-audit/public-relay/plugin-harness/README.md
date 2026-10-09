# Vita Yield Plugin Integration Harness

This directory builds a standalone title that exercises the source-bound `vita-yield-thread.suprx` through its exported API and its `sceKernelDelayThread(1)` import hook. It does not contain, load, or validate the unfinished private kernel-switch implementation.

**Deployment status:** the corrected source-bound SUPRX and installed harness
completed an all-green hardware run on the Vita at `192.168.1.146`. The
then-active SUPRX, installed `eboot.bin`, reports, and config were retrieved
after execution and verified against the frozen bundle. The first hardware
launch used a superseded SUPRX that imported unavailable `SceLibc` and crashed
before report publication. The static-pool correction eliminated that
dependency and the relaunch passed. After verification, the test-only
`*VYRP00001` section and active SUPRX were removed at the user's request; the
active config again matches the preserved pre-test config. Deployment records are
[`deployment/deployment-20261009T082810Z.json`](deployment/deployment-20261009T082810Z.json)
and
[`deployment/crash-fix-deployment-20261009T090755Z.json`](deployment/crash-fix-deployment-20261009T090755Z.json).
Cleanup evidence is
[`deployment/removal-20261009T102810Z.json`](deployment/removal-20261009T102810Z.json).
The passing device run is under
[`device-runs/run-20261009T100605Z/`](device-runs/run-20261009T100605Z/).
Both the frozen bundle and device-run `SHA256SUMS` manifests pass.

## Artifacts and binding

- Title ID: `VYRP00001`
- Name: `Vita Yield Plugin Test`
- Version: `01.00`
- Fixed priority: 160
- Fixed affinity: `SCE_KERNEL_CPU_MASK_USER_0`
- Expected plugin source identity: supplied by the matching plugin build
- Frozen plugin source identity: `ebd68c1c25a174a731083dd5a5663886b4275fe8afaedde58bd61a0352fae930`
- Frozen harness source identity: `ceda1872d0271109066ff8a0258d2133883ec70b16c43945f106ad15991c4356`
- Frozen SUPRX SHA-256: `f85e7d5b79fc24eceb73f8a00562f81cdd85841e1ef1b89ad2a188e33fc6a64a`
- Frozen VPK SHA-256: `30556f26b3ae48bc25480c5b03148acbe91896c298b76bb6e3441b8d48302dbc`

### First hardware crash and corrected dependency boundary

The first device run produced a complete PSP2 core rather than a report. The
coordinator crashed with a page-translation prefetch abort at PC zero; its LR
mapped to the instruction following the first call to
`vyrPluginSourceIdentity()`. The core TTY reported
`Library not found: [SceLibc, ver=1]`. The old SUPRX imported `calloc`, `free`,
and `memset` from `SceLibc`, so it did not complete export registration and the
harness weak import remained null.

The SUPRX now uses a 64-entry static relay pool and explicit initialization.
The verifier rejects any `SceLibc`, `calloc`, `free`, or `memset` dependency in
both hard-float and soft-float plugin artifacts. The static-library flavor is
unchanged and remains heap-backed. Parsed crash evidence and the failed bundle
are under `dist/verification/failed-scelibc-20261009/`.

## Corrected hardware result

The corrected report has `overall_pass=true`, `fatal_error=0`, and eight of
eight passing top-level tests. Plugin and harness source identities match the
frozen build. Hook activation, non-`1` pass-through, multi-affinity fallback,
cleanup/recreation, 128 lifecycle cycles, timing, and all multithread runs pass.

For one through four equal-priority owners, every owner completed 64 operations
in exact cyclic order. Peak live-relay counts matched owner count and returned
to zero after cleanup. Aggregate throughput remained approximately 9.3--9.4k
operations per second. Steady hooked and direct single-thread medians were both
92 microseconds; their means were 92 and 93 microseconds respectively. The
hook therefore added no measurable steady-state penalty at this timer
resolution. First-call creation measured 626 microseconds through the hook and
640 microseconds directly.

The retrieved active SUPRX SHA-256 is
`f85e7d5b79fc24eceb73f8a00562f81cdd85841e1ef1b89ad2a188e33fc6a64a`;
the installed `eboot.bin` SHA-256 is
`63470ee256cf3bb33168eceaa8ddcb98ec4c8706afe987ee2446077ace03c323`.
No new core dump accompanied the passing report.

The harness links the generated `libvita_yield_thread_stub_weak.a`; it does not statically compile the relay or frontend. The weak import is required by the actual title-plugin load order. On 3.60, Modulemgr's initial import pass puts a missing weak library on the unresolved-import list (`0xB8C6BE`) but rejects a missing strong library (`0xB8C788`). Registering the SUPRX export later walks that list and links compatible imports (`0xB8C1DC`, `0xB8C220`, `0xB8C22E`). Processmgr calls the taiHEN-hooked preloading entry at `0xAF31DA` and starts the process main thread only afterward at `0xAF3214`. taiHEN's hook synchronously loads and starts each title plugin before returning from that preload call. Consequently the SUPRX export is registered and the weak import is resolved before this harness's `main` can execute. A strong import would fail during the earlier preloaded-module link pass, before taiHEN could satisfy it.

The package verifier checks the weak bit in the generated archive records, the linked input ELF records, and the converted VELF import descriptor. At runtime the harness calls `vyrPluginSourceIdentity()` and requires an exact match with the plugin identity embedded in the harness ELF. A mismatched SUPRX is therefore reported as a test failure rather than silently benchmarked.

The local verifier builds the plugin and harness together, verifies the generated import stub, embeds both source identities, validates the package, builds hard-float and soft-float variants, and performs no deployment:

```sh
sh yield-audit/public-relay/plugin-harness/verify_local.sh
```

## taiHEN configuration

The harness must be loaded with the matching SUPRX before its main thread starts. The sample configuration is:

```text
*VYRP00001
ur0:tai/vita-yield-thread.suprx
```

Use the frozen SUPRX from this harness bundle. Manual late loading into an already-running title is unsupported because no live import-patch quiescence protocol has been established.

The sample section is not currently active on the validation Vita. Reinstalling
it is an explicit future deployment operation, not part of the preserved
hardware-validation state.

## Device coverage

When run with the matching plugin, the harness tests:

- exported plugin source identity;
- activation of the `sceKernelDelayThread(1)` hook;
- unchanged pass-through for requests of `2` and `200` microseconds;
- multi-CPU-affinity fallback to the native delay path without creating a relay;
- explicit cleanup followed by lazy relay recreation;
- repeated plugin lifecycle creation/yield/cleanup;
- first-call and steady-state latency for direct `vitaYieldThread()` and hooked delay-1 calls;
- timing of `sceKernelGetTLSAddr(0)` and `sceKernelGetThreadId()`;
- one through four independent same-priority owners, each with a persistent relay;
- exact fairness traces, per-owner completion counts, peak and final live-relay counts, wall time and aggregate operations per second.

Reports are atomically written to:

- `ux0:/data/vita-yield-plugin-results.json`
- `ux0:/data/vita-yield-plugin-summary.txt`

The VPK uses the plugin's generated weak import stub. If the configured SUPRX is absent or cannot satisfy the library before the main thread starts, calls through the unresolved stubs are not valid; the title may fail before writing a diagnostic report. The weak import exists only to bridge Modulemgr's preloaded-main/taiHEN-plugin registration order, not to provide a no-plugin fallback. The benchmark still never substitutes statically linked relay code.

## Local verification

The all-in-one verifier performs:

- the plugin's hook-policy, activation/lifetime, frontend and cap tests under ASan/UBSan and TSan;
- plugin hard-float and soft-float SUPRX builds without `SceLibc`;
- static-pool exhaustion/reuse plus pooled frontend ASan/UBSan and TSan tests;
- plugin strict GCC analyzer and binary checks;
- plugin-report ASan/UBSan tests plus Python JSON parsing;
- package-verifier unit tests;
- hard-float ELF/SELF/VPK build against the matching generated stub;
- soft-float ELF link against the matching soft-float stub;
- strict GCC analyzer checks for all harness runtime sources;
- package/SFO/source-identity verification;
- weak deferred plugin-import verification in the generated archive, linked ELF and converted VELF;
- hard/soft ABI, strong-undefined-symbol and external-atomic-runtime checks;
- rejection of embedded device addresses and deployment commands;
- a complete SHA-256 manifest.

The frozen bundle also preserves the matching hard/soft plugin and harness
ELFs, VELFs, SUPRX files, generated weak stub, package/source manifest,
sanitizer logs, analyzer output and binary-header inspections. The old
strong-import package is not retained as a deployable artifact; its rejection
trace remains in `.reverse-tmp/vyr-plugin-strong-import-before.txt`.

A successful local run proves build, link, package and source-binding properties.
The archived corrected hardware run additionally validates the SUPRX import
hook, one-call frontend, stated fallback/cleanup paths, one-to-four-owner
fairness, and descriptive timing on the tested Vita/firmware/load state. It is
not a universal latency guarantee and does not validate the separate unfinished
private kernel-switch implementation.
