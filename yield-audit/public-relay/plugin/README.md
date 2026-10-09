# Vita Yield Thread SUPRX

This user plugin hooks the main executable's `sceKernelDelayThread` import. Requests other than `1` microsecond continue unchanged. A request of exactly `1` uses the process-local user-mode relay and one persistent helper per calling thread.

The plugin does not contain or load a custom SKPRX. taiHEN supplies the import-hook service; the replacement and relay execute in the target process.

**Status:** the corrected source-bound hard-float and soft-float builds pass the local host, analyzer, ABI and binary-inspection verifier twice. The plugin source identity is `ebd68c1c25a174a731083dd5a5663886b4275fe8afaedde58bd61a0352fae930`; the hard-float SUPRX SHA-256 is `f85e7d5b79fc24eceb73f8a00562f81cdd85841e1ef1b89ad2a188e33fc6a64a`. The first hardware build failed to register because it imported unavailable `SceLibc`; the harness then called a null weak import and generated a PSP2 core. The corrected SUPRX uses a plugin-only static relay pool and has no `SceLibc`, `calloc`, `free`, or `memset` dependency. The corrected source-bound hardware run passed all eight top-level tests, exact one-to-four-owner fairness, live-relay cleanup accounting, pass-through/fallback policy, and timing checks. Direct and hooked steady medians were both 92 microseconds. See [ACTIVATION_AUDIT.md](ACTIVATION_AUDIT.md), the matching bundle under `../plugin-harness/dist/`, and `../plugin-harness/device-runs/run-20261009T100605Z/hardware-verification.json`.

## config.txt

Add the SUPRX under each title that should use the broad substitution:

```text
*TITLEID
ur0:tai/vita-yield-thread.suprx
```

Only the main module import is hooked. Independent imports in secondary PRXs are not intercepted by this release.

Load it through the title's taiHEN config section before the process main thread starts. Manual late loading into an already-running title is unsupported: no live import-stub patch quiescence protocol has been demonstrated.

## Hook publication

taiHEN can make a hook callable before copying the continuation reference into the user module. Until each reference is published, the replacement calls this SUPRX's own independent ThreadMgr import. A release/acquire ready flag enables `TAI_CONTINUE` only after a successful hook result and nonzero reference, preserving the normal hook chain after publication.

The explicit exit hooks use the same rule. A negative result from the mandatory delay-hook request is ambiguous because taiHEN creates the kernel hook before it creates the user UID. The module therefore remains loaded and returns start-success even when that call reports failure. A genuine pre-activation failure leaves an inert resident module; a post-activation failure leaves a valid resident hook that uses the independent import path.

## Lifetime

Each thread lazily keeps one relay until it calls an intercepted explicit thread-exit API or the process terminates. Threads that return directly from their entry point can retain their helper until process exit. The live-relay cap is 64 by default; once reached, new callers fall back to the original delay. The SUPRX uses a matching 64-entry static relay pool so it does not require the optional `SceLibc` allocator. The standalone library retains its ordinary heap-backed allocator unless built with `VYR_RELAY_POOL_CAPACITY`.

The plugin refuses every live-unload request, including when no relay exists. Hook release and an empty relay count do not prove that no CPU is entering, executing, or returning through module text. User-space hooks and process objects are reclaimed at process termination.

## Build

```sh
cmake -S yield-audit/public-relay/plugin -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --verbose
```

The deployable artifact is `vita-yield-thread.suprx` from the normal hard-float VitaSDK toolchain. The repository verifier also performs a soft-float compile/link check.

Run the complete non-deploying verifier with:

```sh
sh yield-audit/public-relay/plugin/verify_local.sh
```

The current frozen artifacts and their logs are under `plugin/dist/`. The verifier itself performs no upload, config edit, installation or launch operation; deployment is recorded separately under `../plugin-harness/deployment/`, and the corrected source-bound device run is under `../plugin-harness/device-runs/run-20261009T100605Z/`.
