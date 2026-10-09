# Vita Yield Relay Device Harness

This directory builds a standalone diagnostic VPK for the public user-space relay in the parent directory. It does not contain or activate the unfinished private kernel-switch implementation.

**Deployment status:** title `VYRL00001` was installed and launched manually by the user. The current source-bound `ux0:/app/VYRL00001/eboot.bin` was downloaded after execution and matched the verified local SELF byte-for-byte: 59,649 bytes, SHA-256 `724e428a81973e10fe0f3a5864e6d86d59eaa9f616b196b4a2d2672a7f86d95c`. The latest report has `overall_pass=true`, `fatal_error=0`, all 9 tests passing, relay source identity `7f791865c1cae9a45013b5b17f9d4457382e0f4f895c17c6219f4bad5f05a3df`, and harness identity `5f1c1fbcc7537b084f41732e3aa8e83316bd408d3c825f75769d5f2d75bb3454`.

The current frozen VPK is `dist/vita-yield-relay-device-test.vpk` with SHA-256 `3f427e15ed90b391ad350860625deafc34f384d4f9a2ecdf746cf20313a39845`. The same directory contains the hard-float ELF/SELF, a soft-float link-check ELF, the source/package manifest, `SHA256SUMS`, analyzer output, sanitizer logs, scheduler-model output, binary-header inspections, and preserved evidence for all three device runs.

Future VPK uploads use `ux0:/0VPK/`. The VPK currently stored there is the earlier first-run build; iterative testing uses direct replacement of the already installed `eboot.bin` unless a full package reinstall is required.

## Test application

- Title ID: `VYRL00001`
- Name: `Vita Yield Relay Test`
- Version: `01.00`
- Fixed test priority: 160
- Fixed test affinity: `SCE_KERNEL_CPU_MASK_USER_0`

Each launch writes:

- `ux0:/data/vita-yield-relay-results.json`
- `ux0:/data/vita-yield-relay-summary.txt`

The JSON report contains the exact relay and harness source identities embedded at build time, per-test results, equal-priority and three-owner traces, and aggregate timing for relay handoffs, `sceKernelDelayThread(200)`, and the clock-read baseline. The latest files are `dist/verification/device-run-3-results.json`, `device-run-3-summary.txt`, and `device-run-3-verification.json`.

## Behavioral coverage

The VPK exercises:

- no-peer relay creation, handoff and destruction;
- three pre-existing equal-priority peers in FIFO order;
- exclusion of a ready lower-priority peer until the owner blocks;
- wrong-owner rejection without poisoning the relay;
- temporary affinity and priority drift with successful recovery;
- 256 relay lifecycle cycles;
- 64 rounds across three independent owners, each with its own helper;
- descriptive wall-clock latency measurements.

The delay benchmark links the ordinary `sceKernelDelayThread` stub from `SceKernelThreadMgr_stub`. That archive member carries function NID `0x4B675D05`; it is not the separate `sceKernelDelayThread200` compatibility entry. The report key is therefore `delay_request_200us`: it records a 200-microsecond request to the ordinary entry rather than assuming the measured elapsed time or a compatibility rewrite.

A 120-second outer coordinator timeout prevents the launch thread from waiting indefinitely. If that timeout fires, the application writes a minimal fatal report rather than reading a report structure that the coordinator may still be modifying.

### Barrier ordering evidence

The three-owner test uses an attribute-zero start semaphore. This is not an assumed wake order. On 3.60, semaphore creation stores the attr word at object `+0x20` (`0xBB2030`). The common wait path tests attr bit `0x2000` at `0xBB0236`: when that bit is clear, `0xBB023A..0xBB0244` appends the waiter immediately before the list sentinel; when it is set, `0xBB0402` uses priority-ordered insertion instead. Semaphore signal begins from the first waiter at `0xBB258C` and advances through next links. Firmware 3.65 has the same contract at `0x810120BC`, `0x810102C2`, `0x810102C6..0x810102D0`, `0x8101048E`, and `0x81012618`. Therefore attr `0` plus sequential waiter publication produces FIFO release order on both inspected firmwares.

The equal-peer test also relies on sequential `sceKernelStartThread` calls preserving initial ready order. The local same-CPU start/wake path appends with the native ready-tail helper at 3.60 `0xBA1C2C` and 3.65 `0x81001C2C`; the following comparison requests preemption only when the new thread has a strictly higher priority. Equal-priority peers therefore remain behind the running coordinator and retain their start order until the coordinator blocks in the relay.

These addresses and conclusions are saved as comments in the corresponding ThreadMgr IDBs. Both hardware runs independently completed the full 192-entry three-owner trace as `0,1,2` repeated for all 64 rounds.

## Host checks

The reproducible all-in-one local verifier runs the public relay ASan/UBSan and TSan suites, 20 unsanitized repetitions, the scheduler model, the pure harness tests, both Vita ABI builds, package verification and binary inspections:

```sh
yield-audit/public-relay/device-harness/verify_local.sh
```

The script creates a fresh directory under `.reverse-tmp`, prints its path, and ends with `Deployment: NOT PERFORMED`. It contains no upload, installation, promotion or launch operation.

The final executable has no strong undefined symbols. Its only undefined entries are the normal weak CRT hooks `_ITM_deregisterTMCloneTable`, `_ITM_registerTMCloneTable`, `__cxa_finalize`, and `__gmon_start__`; these are preserved in the frozen verification logs rather than silently treated as link failures.

The individual pure-harness commands are:

Run the pure core and report-format tests from this directory:

```sh
clang -std=c11 -O1 -g -fno-omit-frame-pointer \
  -Wall -Wextra -Werror -fsanitize=address,undefined \
  harness_core_tests.c harness_core.c -o harness-core-tests
ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
  ./harness-core-tests

clang -std=c11 -O1 -g -fno-omit-frame-pointer \
  -Wall -Wextra -Werror -fsanitize=address,undefined \
  device_report_tests.c device_report.c harness_core.c \
  -o device-report-tests
ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
  ./device-report-tests > device-report-test.json
python3 -m json.tool device-report-test.json >/dev/null

python3 -m unittest -v verify_package_tests.py
```

Expected output includes `Harness core PASS`, valid JSON from the report test, and six passing Python tests.

## Hard-float VPK build

From the project root:

```sh
build=$(mktemp -d "$PWD/.reverse-tmp/vyr-device-harness.XXXXXX")
rel=${build#"$PWD/"}
docker run --rm -v "$PWD:/src" \
  -w /src/yield-audit/public-relay/device-harness \
  vitasdk/vitasdk:latest sh -lc \
  "cmake -S . -B /src/$rel -G Ninja -DCMAKE_BUILD_TYPE=Release && \
   cmake --build /src/$rel --verbose"
```

The build produces:

- `vita-yield-relay-device-test`
- `vita-yield-relay-device-test.self`
- `vita-yield-relay-device-test.vpk`

The project compiles with `-Wall -Wextra -Werror`.

The linker option `--defsym=__sce_headroom=1` requests the VitaSDK linker script's additional metadata headroom. Without it, this harness's text segment leaves less space than `vita-elf-create` needs before the next load segment; packaging then fails even though the ELF link succeeds. The option moves the data load segment to the next reserved address range without changing application code.

## Package verification

```sh
python3 yield-audit/public-relay/device-harness/verify_package.py \
  --vpk "$build/vita-yield-relay-device-test.vpk" \
  --self "$build/vita-yield-relay-device-test.self" \
  --elf "$build/vita-yield-relay-device-test" \
  --relay-source yield-audit/public-relay/vita_yield_relay.c \
  --harness-dir yield-audit/public-relay/device-harness \
  --output "$build/device-harness-verification.json"
```

The verifier rejects unsafe or duplicate ZIP paths, unexpected entries, malformed SFO data, eboot/SELF mismatch, metadata mismatch, missing source files, and an ELF that does not embed the current harness source identity. A valid package contains exactly `eboot.bin` and `sce_sys/param.sfo`.

## Soft-float compile check

Configure with the local `vitasdk/vitasdk-softfp` image and build only the ELF target:

```sh
cmake --build /src/$rel --target vita-yield-relay-device-test --verbose
```

The deployable diagnostic VPK remains the hard-float build. The soft-float build is an ABI compile/link check only.

## Limits

A successful local build proves compilation, import resolution, package structure, and source identity. The latest hardware report additionally validates report publication, no-peer handoff, equal-priority FIFO behavior, lower-priority exclusion, wrong-owner rejection, affinity and priority drift recovery, 256 lifecycle cycles, the full 192-entry three-owner round-robin trace, and descriptive timing on the tested Vita. Relay latency was 90/92/97/117/221 microseconds for minimum/median/p95/p99/maximum, with mean 93 microseconds. The ordinary 200-microsecond delay request measured 231/373/525/654/710 microseconds with mean 376 microseconds. This does not validate the unfinished private kernel-switch publisher/plugin, the one-call frontend or delay-hook SUPRX on hardware, or timing generalization to every firmware, hardware revision, load condition, or power state.
