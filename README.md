# Vita Yield Thread

This repository investigates and implements timer-free voluntary yielding on
PS Vita. It contains three distinct layers:

1. a statically linkable user-mode relay and one-call per-thread frontend;
2. a taiHEN user SUPRX that substitutes main-module
   `sceKernelDelayThread(1)` calls for selected titles;
3. source-bound device harnesses and preserved hardware evidence.

The working implementation is user mode. The separate private kernel-switch
prototype remains research code and is not a deployable SKPRX.

## How to use

### Link it into an application

Add `yield-audit/public-relay/` to the application build and link the
`vita-yield-relay` CMake target:

```cmake
add_subdirectory(path/to/vita-yield-thread/yield-audit/public-relay)
target_link_libraries(your-app PRIVATE vita-yield-relay)
```

Call the one-shot frontend from a thread with a stable priority and exactly one
user CPU in its affinity mask, then clean up before that thread exits:

```c
#include <vita_yield_thread.h>

int result = vitaYieldThread();
/* ...later, on the same thread... */
vitaYieldThreadCleanup();
```

### Redirect `sceKernelDelayThread(1)` in an existing title

Copy `yield-audit/public-relay/plugin/dist/vita-yield-thread.suprx` to
`ur0:tai/`, add a title-specific taiHEN section, and reboot or reload the
configuration:

```text
*TITLEID
ur0:tai/vita-yield-thread.suprx
```

The SUPRX replaces only the main module's `sceKernelDelayThread(1)` calls;
other delay values pass through to the original function. Use the hard-float or
soft-float build matching the target application.

## Delivered components

| Component | Path | Status |
|---|---|---|
| Low-level relay and static library | `yield-audit/public-relay/` | Host, ABI, and hardware validated for its documented contract |
| One-call per-thread API | `yield-audit/public-relay/vita_yield_thread.c` | Host and hardware validated |
| Per-title delay-hook SUPRX | `yield-audit/public-relay/plugin/` | Hard-float and soft-float builds; hardware validated |
| Direct-relay device harness | `yield-audit/public-relay/device-harness/` | 9/9 hardware tests passed |
| Plugin integration and multithread harness | `yield-audit/public-relay/plugin-harness/` | 8/8 hardware tests passed |
| Private scheduler prototype and reverse-engineering audit | `yield-audit/runtime/` and top-level audit files | Not deployable; retained for research |

The durable implementation handoff is
[`yield-audit/public-relay/PLUGIN_PROGRESS.md`](yield-audit/public-relay/PLUGIN_PROGRESS.md).

## Hardware result

The corrected SUPRX and `VYRP00001` integration harness passed:

- plugin source-identity and hook-activation checks;
- non-`1` delay pass-through and unsupported-affinity fallback;
- cleanup/recreation and 128 lifecycle cycles;
- exact cyclic fairness for one through four equal-priority owners;
- zero live-relay leakage after each owner-count run;
- source-bound artifact and installed-file verification.

Measured steady-state medians were 92 microseconds for both direct and hooked
yield calls. Native delay requests of 2 and 200 microseconds measured medians of
373 and 381 microseconds in the same run. These are descriptive results for one
device and load state, not latency guarantees.

The full passing run is archived under:

```text
yield-audit/public-relay/plugin-harness/device-runs/run-20261009T100605Z/
```

The first SUPRX build's `SceLibc` load failure, PSP2-core analysis, red
regressions, corrected static-pool implementation, and final passing run are all
preserved.

## Build and verification

The verification scripts expect a POSIX host with Clang, Python 3, Docker, the
normal `vitasdk/vitasdk` image, and a local `vitasdk/vitasdk-softfp` image.

```sh
# Low-level relay, one-call frontend, user SUPRX, and activation/lifetime tests
sh yield-audit/public-relay/plugin/verify_local.sh

# Direct-relay VPK
sh yield-audit/public-relay/device-harness/verify_local.sh

# SUPRX integration and multithread VPK
sh yield-audit/public-relay/plugin-harness/verify_local.sh
```

Each verifier creates temporary outputs under `.reverse-tmp/`. Frozen release
artifacts and evidence are retained under the corresponding `dist/` and
`device-runs/` directories.

## Deployment state

The hardware-validation SUPRX and temporary `*VYRP00001` taiHEN section were
removed after the passing run. The active config was verified to match the
preserved pre-test content. The installed benchmark title, archived VPK,
reports, and timestamped rollback files remain on the test device as evidence.

Cleanup evidence is recorded at:

```text
yield-audit/public-relay/plugin-harness/deployment/removal-20261009T102810Z.json
```

## Scope and limits

The user-mode relay requires a stable effective priority, explicit single-CPU
affinity, and one persistent helper thread per owner. It is not IRQ-safe,
kernel-callable, or equivalent to a native global scheduler primitive. The
private scheduler implementation remains incomplete because executable-code
publication, module lifetime, context transfer, and real SMP validation are
separate unresolved obligations.
