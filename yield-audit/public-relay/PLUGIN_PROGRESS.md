# Vita Yield Thread Delivery: Investigation and Progress

Updated: 2026-10-09

This file is the durable handoff for the static convenience API, user-mode taiHEN plugin, and plugin benchmark VPK. Read it before continuing after any context loss. It supplements, but does not replace, the design and implementation plan:

- `docs/superpowers/specs/2026-10-08-vita-yield-library-plugin-design.md`
- `docs/superpowers/plans/2026-10-08-vita-yield-library-plugin.md`

## Goal

Deliver three clearly separated results:

1. a static library exposing a one-call per-thread yield API;
2. a user-mode SUPRX that substitutes `sceKernelDelayThread(1)` in the configured title's main module;
3. a separate multithread VPK that measures correctness and performance with the plugin active.

No custom SKPRX is required for this per-title integration. The unfinished private kernel-switch publisher remains a separate project and is not activated by these artifacts.

## Current plan status

- [x] Add transaction disposition to the low-level relay.
- [x] Add and host-test the persistent per-thread one-call frontend.
- [x] Add and host-test the platform-neutral delay-hook policy.
- [x] Finish SUPRX build/ABI/lifetime inspection.
- [x] Finish static-library export and hard-float/soft-float consumer verification.
- [x] Implement the plugin-specific multithread benchmark VPK.
- [x] Run the complete local verifier and freeze source-bound artifacts.
- [x] Upload and configure the approved SUPRX/VPK deployment with byte-for-byte verification.
- [x] Install/reload/launch on hardware and retrieve the source-bound reports.

## Completed work

### Low-level transaction disposition

`vitaYieldRelayYieldEx()` reports one of:

- `VYR_NOT_STARTED`: the request was not published;
- `VYR_INDETERMINATE`: publication occurred but completion is not proven;
- `VYR_COMPLETED`: the helper acknowledged the handoff.

The compatibility `vitaYieldRelayYield()` remains. The host failure matrix covers initial lock/signal failure, reply-wait failure, and a post-completion unlock failure. The expanded relay suite passed under ASan/UBSan and TSan.

### One-call frontend

The public frontend is:

```c
int vitaYieldThread(void);
int vitaYieldThreadEx(VitaYieldDisposition *disposition);
int vitaYieldThreadCleanup(void);
int vitaYieldThreadHasRelay(void);
unsigned vitaYieldThreadLiveCount(void);
```

It lazily creates one relay per calling thread, reuses it, prevents recursive entry, retains poisoned descriptors for owner-side cleanup, and caps live relays at 64 by default. Host tests cover repeated use, eight concurrent owners, recursion, disposition/error recovery, cap exhaustion, and explicit cleanup.

The current implementation uses a bounded lock-free slot table keyed by the address returned from `sceKernelGetTLSAddr(0)`. It treats the address only as an opaque, stable per-thread identity and does not read or write the TLS slot's contents.

### Hook policy

The platform-neutral hook policy uses transaction disposition instead of guessing from numeric errors:

- delay other than `1`: continue to the original function exactly once;
- successful relay handoff: return success without calling the original delay;
- `VYR_NOT_STARTED` error: continue to the original delay exactly once;
- `VYR_COMPLETED` or `VYR_INDETERMINATE`: never add another timed wait;
- recursive hook entry: continue to the original function.

The policy matrix passes under ASan/UBSan.

## Thread-ID investigation

### Native `sceKernelDelayThread` does not call the public thread-ID API

In the 3.60 `SceKernelThreadMgr` IDB:

- `ksceKernelDelayThread` / alternative name `sceKernelDelayThread` is at `0xBA4AD8` and enters the common worker at `0xBA4748`.
- The worker reads the current TCB directly from CP15 thread/CPU-local state at `0xBA4766`.
- No call to `sceKernelGetThreadId()` appears in the native delay path.

Therefore, obtaining a public thread UID is not a scheduling requirement. It is frontend bookkeeping introduced by the relay implementation.

### Why the earlier frontend called `sceKernelGetThreadId()`

The explicit low-level relay API stores an owner UID so that a relay handle cannot be yielded or destroyed by another thread. The first bounded frontend also used the UID as its slot-table key. It obtained the UID once per frontend call and passed the already obtained value into the relay, avoiding a second getter call.

For the one-call frontend, this was defensive bookkeeping rather than a fundamental requirement. The user's concern about its hot-path cost was valid.

### Compiler TLS is unavailable in the Vita GCC toolchain

A native `_Thread_local` attempt was audited with the hard-float VitaSDK GCC 15.2.0 toolchain. The compiler configuration contains `--disable-tls`; `-fno-emulated-tls` is not recognized. The native-TLS CMake probe failed before compilation. This is why the implementation moved from compiler TLS to a bounded UID-keyed registry.

Relevant local evidence:

- `.reverse-tmp/vyr-plugin-native-tls.2xcm7n/CMakeCache.txt`
- `.reverse-tmp/vyr-plugin-native-tls.2xcm7n/CMakeFiles/CMakeConfigureLog.yaml`

### Kernel TLS address removes the steady-state UID lookup

`ksceKernelGetTLSAddr` at `0xBA6028` reads the current TCB directly and accepts key indexes `0..255`. For a valid current thread it returns:

```text
thread_tls_base - 2048 + 4 * key
```

The public `sceKernelGetTLSAddr(key)` therefore offers a current-thread address without first asking for a UID.

The frontend now calls `sceKernelGetTLSAddr(0)` and hashes the returned address into its bounded registry. It never claims key zero, never reads the slot value, and never writes the slot. The address is unique for simultaneously live OS threads and remains stable for one thread's lifetime. If the kernel later reuses the TLS area for a new thread, the idle relay can be adopted or rebuilt under the same rules already tested for thread-lifetime reuse.

The public affinity getter at `0xBCC4B4` also accepts UID `0` to mean the current thread. It converts a nonzero UID, but directly forwards zero to the kernel getter and shifts only a successful result into the public mask format. Consequently, steady configuration validation no longer needs a thread-ID lookup either.

### Why this does not reserve or collide with a TLS key

The TLS slots do not expose an allocation API in the inspected public headers. VitaSDK newlib uses slot `0x89` for its reentrancy pointer. `vitasdk_get_tls_data(0)` and `vitasdk_get_pthread_data(0)` are layered on that runtime state, and cannot be overwritten blindly.

A fixed plugin-selected key would only be safe if its ownership were established against:

- the application runtime;
- statically linked libraries;
- other user plugins;
- threads created before and after plugin load.

The implementation avoids that problem entirely: it uses the address of key zero as a thread identity token, while leaving the key's contents untouched. It therefore does not compete with newlib, the application, or another plugin for storage.

The explicit low-level relay continues to validate owner UIDs. Only the hidden one-call frontend path skips the UID check after obtaining its relay from the current TLS-address token. Creation still records the owner once, and error cleanup may query the UID; the normal steady yield path does not.

Fresh host evidence after this change:

- second steady frontend call: zero `sceKernelGetThreadId()` calls;
- one `sceKernelGetTLSAddr(0)` lookup per frontend call;
- ASan/UBSan and TSan: PASS for the normal frontend suite;
- ASan/UBSan and TSan: PASS for two-slot cap exhaustion;
- low-level relay ASan/UBSan and TSan regressions: PASS;
- deterministic reuse of one TLS-address token by a later, differently identified thread: PASS.

## SUPRX state

The current plugin source is under `yield-audit/public-relay/plugin/`.

It:

- hooks the main module's `sceKernelDelayThread` import;
- substitutes only requests of exactly `1` microsecond;
- optionally hooks explicit thread-exit imports to call frontend cleanup;
- uses independent SUPRX imports until taiHEN continuation references are published;
- preserves the taiHEN hook chain after publication;
- refuses every live-unload request;
- remains resident after ambiguous negative hook-install results;
- contains no custom SKPRX.

The activation and lifetime audit is `plugin/ACTIVATION_AUDIT.md`. It reproduces and corrects five independent hazards: continuation-reference publication, unload with reachable module text, negative user-UID result after kernel activation, permanent chain bypass, and a load-time dependency on an unavailable user library.

The current source-bound hard-float and soft-float builds, host logs, analyzer output, binary inspections and negative traces are frozen under `plugin/dist/`. The local verifier is:

```sh
sh yield-audit/public-relay/plugin/verify_local.sh
```

The verifier passes:

- hook policy under ASan/UBSan;
- ordinary, optional-hook-failure, pre-activation-failure and simulated post-activation-failure lifecycle cases under ASan/UBSan;
- normal and two-slot-cap one-call frontend suites under ASan/UBSan and TSan;
- plugin-only static-relay-pool allocation, exhaustion, reuse and concurrent frontend cases under ASan/UBSan and TSan;
- strict GCC analyzer checks;
- hard-float and soft-float SUPRX builds;
- ARM ABI, undefined-symbol, external-atomic-runtime and forbidden-`SceLibc` checks.

The corrected SUPRX was uploaded and byte-verified under a temporary
`*VYRP00001` taiHEN section. Its first, superseded build was executed once and
crashed before report publication; the corrected build subsequently passed the
complete hardware harness. After verification, the user requested cleanup: the
test section was removed and `ur0:tai/vita-yield-thread.suprx` was deleted.
The active config now matches the preserved pre-test SHA-256
`0c09159d2fa0d5e16d62b62ffbdf15595d8e4b862efe033d6decaad77d4bc9b9`.

## Plugin integration harness

The dedicated source-bound harness is implemented under
`yield-audit/public-relay/plugin-harness/` with title ID `VYRP00001`. It
exercises the exported frontend and the main-module
`sceKernelDelayThread(1)` hook without statically linking the relay or
frontend implementation.

The completed device plan covers:

- plugin source-identity resolution;
- hook activation and non-`1` pass-through;
- unsupported multi-CPU-affinity fallback;
- cleanup and lazy recreation;
- repeated relay lifecycle operations;
- direct-versus-hooked first-call and steady-state timing;
- isolated `sceKernelGetTLSAddr(0)` and `sceKernelGetThreadId()` timing;
- exact fairness, throughput and cleanup accounting for one through four
  independent equal-priority owners.

### Strong-import load-order defect found and corrected

The first locally frozen harness linked the generated strong plugin import
archive. That cannot satisfy the actual title-plugin load order. On 3.60,
Modulemgr rejects a missing strong library during the preloaded main-module
import pass (`0xB8C788`), while a missing weak import is retained on the
process unresolved-import list (`0xB8C6BE`). Registering the plugin export
later walks and links that list (`0xB8C1DC`, `0xB8C220`, `0xB8C22E`).

Processmgr calls the taiHEN-hooked preloading operation at `0xAF31DA` and
starts the process main thread only afterward at `0xAF3214`. taiHEN's hook
synchronously calls `ksceKernelLoadStartModuleForPid` for each configured
title plugin before returning. The generated weak archive is therefore the
correct bridge for the title-plugin registration order, but only if the SUPRX
itself loads and registers its export library successfully.

The harness now links `libvita_yield_thread_stub_weak.a`. Its verifier rejects
the old strong archive and checks all three generated representations:

- the archive contains six weak imports for plugin library NID `0x27698507`;
- the linked harness ELF contains five weak imports actually used by the test;
- the converted VELF import descriptor has flags `0x0008`, version `1`, and
  function count `5`.

The old bundle fails the new verifier with `strong plugin import NID
0xa94ea885`, preserving a direct negative baseline for the defect.

### Frozen local bundle

The current corrected, locally verified source-bound bundle is under
`plugin-harness/dist/`. The recursive `SHA256SUMS` manifest passes for every
frozen artifact and verification log.

- plugin source identity:
  `ebd68c1c25a174a731083dd5a5663886b4275fe8afaedde58bd61a0352fae930`;
- harness source identity:
  `ceda1872d0271109066ff8a0258d2133883ec70b16c43945f106ad15991c4356`;
- hard-float SUPRX SHA-256:
  `f85e7d5b79fc24eceb73f8a00562f81cdd85841e1ef1b89ad2a188e33fc6a64a`;
- hard-float harness ELF SHA-256:
  `9abe0ec2f84d7a0ca29aaaa6013953ed0bdcacf72f16388c807a59ef98022dba`;
- harness SELF SHA-256:
  `63470ee256cf3bb33168eceaa8ddcb98ec4c8706afe987ee2446077ace03c323`;
- frozen VPK SHA-256:
  `30556f26b3ae48bc25480c5b03148acbe91896c298b76bb6e3441b8d48302dbc`.

The complete verifier passes the plugin host suites, hard-float and soft-float
SUPRX builds, report tests, scheduler model, strict analyzer, hard-float
ELF/SELF/VPK build, soft-float harness link, source identities, weak import
records, ABI checks, undefined-symbol checks, atomic-runtime checks, package
contents and recursive artifact hashes. It performs no deployment.

### First hardware launch: `SceLibc` load failure

The first `VYRP00001` launch crashed before either report was written. The
captured PSP2 core is structurally complete and has SHA-256
`0357352b3c9ef1740c61ec632113b8c477657b9eca9a9e67e63ddca675b5ee4e`.
It records a page-translation prefetch abort at PC `0x00000000`, with LR
`0x81021401`. IDA maps that LR to the instruction following the harness's first
weak-import call, `vyrPluginSourceIdentity()` at linked address `0x810013FC`.
The dump TTY ends with `Library not found: [SceLibc, ver=1]`.

The old SUPRX linked strong `SceLibc` imports for `calloc`, `free`, and
`memset`. The module image appeared in the dump, but loading stopped before its
export library was registered. Consequently the harness's weak import remained
null and branched to address zero.

The correction leaves the standalone static library heap-based while compiling
the SUPRX with a 64-entry lock-free static relay pool and explicit
initialization. The SUPRX no longer contains `SceLibc`, `calloc`, `free`, or
`memset` imports. Two complete local verification runs pass, including a new
pool exhaustion/reuse regression, pooled frontend ASan/UBSan and TSan, strict
analyzer checks, both Vita ABIs, weak imports and package/source identities.
Parsed crash evidence and the failed bundle are preserved under
`plugin-harness/dist/verification/failed-scelibc-20261009/`.

### Authorized deployment state

On 2026-10-09 the user explicitly authorized deployment to the Vita at
`192.168.1.146`. The following operations completed successfully over FTP:

- uploaded `vita-yield-thread.suprx` to
  `ur0:tai/vita-yield-thread.suprx`;
- added only the `*VYRP00001` section to `ur0:tai/config.txt`;
- uploaded `vita-yield-plugin-test.vpk` to
  `ux0:/0VPK/vita-yield-plugin-test.vpk`;
- downloaded every final remote file and verified it byte-for-byte;
- preserved the original config at both
  `ur0:tai/config.txt.vyrp-backup-20261009T082810Z` and
  `ur0:tai/config.txt.vyrp-original-20261009T082810Z`.

The exact original transfer/config evidence is recorded in
`plugin-harness/deployment/deployment-20261009T082810Z.json`. After the failed
launch, corrected artifacts were uploaded and independently downloaded for
byte-for-byte verification:

- then-active corrected SUPRX:
  `f85e7d5b79fc24eceb73f8a00562f81cdd85841e1ef1b89ad2a188e33fc6a64a`;
- installed `eboot.bin`:
  `63470ee256cf3bb33168eceaa8ddcb98ec4c8706afe987ee2446077ace03c323`;
- archived VPK:
  `30556f26b3ae48bc25480c5b03148acbe91896c298b76bb6e3441b8d48302dbc`.

The old files remain available under timestamped `*.scelibc-crash-*` rollback
names. The corrected deployment record is
`plugin-harness/deployment/crash-fix-deployment-20261009T090755Z.json`.

### Corrected hardware result

The corrected `VYRP00001` launch completed normally and atomically published
both reports. The retrieved JSON has `overall_pass=true`, `fatal_error=0`, and
all eight top-level tests pass with zero primary and cleanup errors. The report
embeds the expected plugin identity
`ebd68c1c25a174a731083dd5a5663886b4275fe8afaedde58bd61a0352fae930`
and harness identity
`ceda1872d0271109066ff8a0258d2133883ec70b16c43945f106ad15991c4356`.

The one-, two-, three-, and four-owner runs all pass exact cyclic fairness:

- every owner completes 64 operations;
- traces are exact `i % owners` cycles;
- live relay counts are `0 -> owners -> 0`;
- aggregate throughput remains between 9,269 and 9,440 operations per second;
- steady median latency is 92, 187, 284, and 381 microseconds respectively.

Single-thread timing shows no measurable steady hook penalty at the timer's
resolution: direct and hooked medians are both 92 microseconds, while their
means are 93 and 92 microseconds. First-call creation measured 640 microseconds
direct and 626 microseconds through the hook. `sceKernelGetTLSAddr(0)` and
`sceKernelGetThreadId()` both measured a 2-microsecond median, equal to the
clock-read baseline. Native pass-through requests of 2 and 200 microseconds
measured 373/377 and 381/378 microseconds median/mean.

The active SUPRX and installed `eboot.bin` were downloaded after execution and
match the corrected frozen artifacts byte-for-byte. The active config contains
exactly one `*VYRP00001` section and plugin path. No new core dump was created;
the newest core remains the superseded 08:47 `SceLibc` crash, while the passing
report is timestamped 10:05.

The complete source-bound run is archived under
`plugin-harness/device-runs/run-20261009T100605Z/`. Its
`hardware-verification.json` and recursive `SHA256SUMS` both pass.

### Post-verification cleanup

After the passing run, the user requested removal of the test-only deployment.
The active config was staged, downloaded, byte-verified, and promoted only after
its diff was confirmed to remove exactly the two-line `*VYRP00001` stanza. The
resulting 726-byte config matches the preserved pre-test config hash above. The
active SUPRX was deleted only after the config was verified, while the installed
test title, archived VPK, reports, and timestamped rollback files were retained
as evidence.

The cleanup record and exact before/after files are under
`plugin-harness/deployment/`:

- `removal-20261009T102810Z.json`;
- `config.before-removal-20261009T102810Z.txt`;
- `config.after-removal-20261009T102810Z.txt`;
- `tai-listing-after-removal-20261009T102810Z.txt`.

## Hardware evidence inherited from the direct relay harness

The current source-bound direct-relay VPK passed all nine device tests. The latest run measured:

- relay median: 92 microseconds;
- relay mean: 93 microseconds;
- relay p95: 97 microseconds;
- ordinary `sceKernelDelayThread(200)` median: 373 microseconds;
- ordinary delay mean: 376 microseconds.

The report embeds the exact current low-level relay and harness source identities, and the installed SELF was verified byte-for-byte after execution. The measurement includes relay bookkeeping costs. It does not isolate the TLS-address registry lookup and does not validate the SUPRX hook or one-call frontend overhead.

## Next actions

The static library, per-title user SUPRX, and multithread benchmark VPK are
implemented and verified for their stated scope. No custom SKPRX is required
for this per-title import-hook design. The unfinished native/private scheduler
publisher remains a separate kernel-runtime project.

The test-only `*VYRP00001` section and active SUPRX have been removed. The
validated source-bound artifacts remain frozen in the repository and can be
redeployed for a future title-specific test without rebuilding.

## Deployment boundary

The authorized upload/config work, crash correction, corrected hardware
verification, and requested cleanup are complete. No active taiHEN section or
current `vita-yield-thread.suprx` remains on the test Vita. Do not redeploy or
broaden the plugin to other titles without an explicit title-specific request.
The preserved installed benchmark title and the previously installed
direct-relay test are separate user-space artifacts.
