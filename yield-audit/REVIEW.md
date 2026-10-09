# Vita yield correctness audit: earlier selector-only proposal superseded

Latest implementation: [ENTRY_IMPLEMENTATION.md](ENTRY_IMPLEMENTATION.md) documents the compiled checked Thumb entry and its modeled-resumption tests, including the verification commands that were blocked. [NATIVE_EDGES.md](NATIVE_EDGES.md) covers native draining and migration. This file retains the history of the rejected selector-hook proposal; its statements about missing entry code describe that earlier stage.

> **Correction, 2026-10-07:** The selector-only proposal below is NOT a correct FIFO yield. The native ordinary switch reinserts the outgoing thread at the ready-queue **head**, not the tail. Native-instruction tests reproduce `ABABABABA` while a third eligible thread C remains ready. Selector-only tests did not cover that outgoing path. Read [ACTIVATION_AND_FIFO.md](ACTIVATION_AND_FIFO.md) for the counterexample and corrected private-switch prototype, which also substitutes the native tail-insertion helper. Neither version is a deployed or hardware-validated kernel plugin.

## Verdict

The earlier one-shot selector design in CHAT.md passed 14,192 executions of native selector/queue-removal instructions across firmware 3.60 and 3.65. These results establish local selection/removal properties only. The subsequent full-switch audit disproved its FIFO/fairness behavior; do not interpret the earlier test pass as validation of the complete yield algorithm.

However, the previous statement that this was an implementation ready to ship was not justified. The workspace contains pseudocode, not a compiled kernel plugin. In particular, the proposed ordinary taiHEN installation sequence has a concrete hook-reference publication race in the upstream version inspected here. The patch backend also lacks a Vita implementation of its program-counter repair callback. These are separate from the selector algorithm.

No plugin was installed, no Vita was modified, and no real-device SMP stress or latency test was performed in this pass.

## 1. Critical: a live selector hook can execute before its continuation reference exists

Inspected taiHEN source commit: `309b3800bcb8ebbd5e4f5e5e920af3da3590b829`.

Source evidence:

- [patches.c:390-402](https://github.com/yifanlu/taiHEN/blob/309b3800bcb8ebbd5e4f5e5e920af3da3590b829/patches.c#L390-L402): `hooks_add_hook` calls the patch installer at line 396, then initializes the hook node's continuation metadata at lines 400-401.
- [patches.c:555-573](https://github.com/yifanlu/taiHEN/blob/309b3800bcb8ebbd5e4f5e5e920af3da3590b829/patches.c#L555-L573): the caller-visible `*p_hook` is assigned only after `hooks_add_hook` returns.
- [taihen.h:345-352](https://github.com/yifanlu/taiHEN/blob/309b3800bcb8ebbd5e4f5e5e920af3da3590b829/taihen.h#L345-L352): `TAI_CONTINUE` immediately dereferences that reference and then calls its continuation.

A permitted interleaving is:

1. CPU A installs the branch into the live ThreadMgr selector.
2. CPU B enters the selector and is redirected into the plugin.
3. No yield is armed, so the plugin takes its ordinary pass-through path.
4. The pass-through path calls `TAI_CONTINUE` before CPU A has published the reference, or while its metadata is incomplete.
5. The hook dereferences an invalid reference or continuation.

The hook-management mutex serializes hook management, not all execution of the kernel scheduler. An API-ready flag or empty yield slots do not solve this: the inactive hook still needs a valid continuation.

Spinning inside the hook until initialization finishes is not a safe general repair. In a same-CPU reentry, the installer may be unable to run until the hook returns. Calling the original entry address is also not a continuation: after activation that address redirects into the hook again.

The replacement installer must prepare and make visible a callable original-code continuation and all hook metadata before the target can branch into the replacement. This requires a prepare/publish interface, or a separately prepared, firmware-validated continuation shim. Moving only the final API-ready flag is insufficient.

This is a source-confirmed issue with the inspected upstream version. The user's installed taiHEN binary and any local fork were not fingerprinted; their behavior must not be assumed identical without checking.

## 2. High: safe code activation is a separate unfulfilled requirement

The taiHEN checkout pins substitute commit `4713452731dd489c13c9415c3c31637845f108f3`.

- [Vita execmem.c:110-140](https://github.com/yifanlu/substitute/blob/4713452731dd489c13c9415c3c31637845f108f3/lib/vita/execmem.c#L110-L140) explicitly ignores the PC-patching callback and its context. For a kernel patch it calls `ksceKernelCpuUnrestrictedMemcpy` and then cache flushing.
- [hook-functions.c:288-315](https://github.com/yifanlu/substitute/blob/4713452731dd489c13c9415c3c31637845f108f3/lib/hook-functions.c#L288-L315) passes the PC-repair callback to that backend, but the Vita implementation does not use it.
- [arm/jump-patch.h](https://github.com/yifanlu/substitute/blob/4713452731dd489c13c9415c3c31637845f108f3/lib/arm/jump-patch.h) constructs an 8-byte jump for a word-aligned entry, or 12 bytes for the other Thumb alignment. Both audited selector entries are word-aligned.

These sources do not establish a safe transaction for an actively executing scheduler entry. Continuation-reference ordering, multiword instruction replacement, CPUs already inside the overwritten region, and instruction-cache visibility are distinct obligations.

The audit does not claim an observed hardware crash from a partially copied instruction. It also does not assume that an 8-byte write is atomic to instruction fetch. The old API name `ksceKernelCpuUnrestrictedMemcpy` was not conclusively matched to an export in the enriched Sysmem database in this pass; the separately inspected `ksceKernelDomainTextMemcpy` must not be silently substituted as proof of that identity.

`SUBSTITUTE_RELAXED` is not itself the evidence of absent thread safety: its documented purpose is relaxing the disassembly engine. The load-bearing evidence is the actual Vita backend ignoring PC repair and the publication order in taiHEN.

A production solution needs a justified activation protocol: either a proven quiescent boot phase, or a kernel-specific SMP rendezvous/patch protocol that also handles old program counters and cache synchronization. Suspending ordinary user threads or merely disabling local IRQs is not a proof that the other CPUs cannot execute ThreadMgr.

## 3. Conditional implementation defect: cancellation must not use a one-shot weak CAS

CHAT.md expresses the return check as: cancel the caller's still-armed token; if cancellation succeeds, the intended hook did not consume it, otherwise report success.

That interpretation requires a strong compare-and-exchange, or a retry/reload protocol that distinguishes a genuine ownership change from spurious failure. A single weak CAS may fail while the caller's armed token remains present. Treating that failure as successful consumption can return success and leave a stale request that affects a later scheduler invocation.

This is an ambiguity in pseudocode, not a bug found in compiled source: no compiled source exists here. The required semantics are made explicit by the bounded protocol test.

[GCC's atomic built-in specification](https://gcc.gnu.org/onlinedocs/gcc/_005f_005fatomic-Builtins.html) distinguishes weak/spurious from strong/non-spurious CAS. The final ARM build must also be inspected to ensure these operations are inline, lock-free operations rather than hidden runtime calls. Verify alignment instead of merely assuming that the pointer's low bits can carry state.

The caller must retain its original slot pointer over migration and compare the entire owner/state word. It must never clear a slot merely because a yield on that CPU has finished.

## 4. Installation failure and unloading must respect executable reachability

The previous requirement to reject normal module stop after activation remains necessary. Idle request slots do not prove that no suspended thread has a return address into the plugin.

The same reasoning applies to partial module-start failure: once the selector can branch into plugin text, returning a start failure that permits that text or its trampoline to disappear is not safe without a proven rollback/quiescence procedure.

Preflight firmware validation, allocation, continuation construction, and all other fallible setup should precede activation. Once reachable, the conservative failure state is a resident, valid pass-through path, not freed code. This does not excuse leaving a partially installed or semantically invalid patch active; the activation transaction itself must already be safe.

Checking the selector's pristine signature once also does not enforce exclusive ownership against a later independent patcher. Compatibility must be limited to a controlled hook environment unless a coordination mechanism is implemented.

## 5. Kernel contracts independently rechecked in IDA

### Addresses and database identity

The 3.60 ThreadMgr text segment starts at `0xBA0000`; its data segment is lower, at `0xA82000`. Use the text segment base for the reported RVAs, not IDA's minimum image base.

| Role | 3.60 address | 3.65 address |
|---|---:|---:|
| Remote-ready drain | `0xBA16E4` | `0x810016E4` |
| Global ready removal | `0xBA18CC` | `0x810018CC` |
| Ready removal | `0xBA1964` | `0x81001964` |
| Next-thread selector | `0xBAA694` | `0x8100A720` |
| Scheduler notifier | `0xBAA9E8` | `0x8100AA74` |
| Ordinary switch | `0xBAB32C` | `0x8100B3B8` |

The databases are the enriched 3.60 ThreadMgr and IntrMgr databases under `/Volumes/data/Downloads/vitadump 3.60 KERNEL`, plus `.reverse-tmp/threadmgr-3.65-etype4.elf.i64` in this workspace. Existing annotations were treated as hypotheses and checked against code.

### Selector and switching

Both selectors read their supplied object only for the threshold at `+0xB8`; otherwise the object is the fallback pointer. A proxy containing `current_priority + 1` admits equal priority without admitting lower priority. The fallback must be repaired to the actual current TCB before the selector hook returns.

The ordinary switch drains remote-ready work before making a new selection. Keep the override inside that selector invocation. Preselecting before notifier entry retains the previously identified orphan race and remains rejected.

The native global selector takes the global queue lock and try-locks candidate TCBs. On failed try-lock it drops the global lock before retrying. The proxy implementation must not add a blocking current-TCB lock around this path.

The reason-2 switch owns outgoing state transitions, requeueing, migration, accounting and the relevant native user-thread handling. Do not manually enqueue the current TCB or copy the wait-specific reason-4 preamble.

### IRQ admission

The 3.60 IntrMgr dispatcher saves the current-TCB register at `0xA34184`, sets a zero value at `0xA341A8`, and clears CP15 `c13,c0,4` at `0xA341D4` before dispatching an ordinary interrupt handler. Consequently, the proposed null-current-TCB check rejects those handlers even if their later execution allows IRQs.

This is not a blanket proof about every FIQ, debug, fault, third-party instrumentation or exception path.

### Remote priority updates

`sub_BA3834` takes the TCB lock, checks runnable state and queue/CPU ownership, and sends a remote priority action through `sub_BAA200` when the runnable target belongs to another CPU. Its local running-thread branch updates the effective priority and local scheduler priority. This verifies that specific remote reprioritization path; it is not a claim that every priority-inheritance mechanism was exhaustively modeled.

### Accounting and semantics

An actual reason-2 switch updates the ordinary switch counter at `TCB+0x188`; the reason-4 wait/release counter at `+0x18C` should not be incremented by the yield itself. No timer is created. If only lower-priority work exists, the operation is a no-op, not a request to let lower-priority work run.

For migratable threads, a yield is not a promise of execution on the same CPU after return. Likewise, a ready peer must be eligible for the selecting CPU; global FIFO ordering does not override affinity.

## 6. Executable validation

`selector_emulation.py` loads each ELF and runs its actual selector and queue-removal instructions in Unicorn with a synthetic Cortex-A9 CPU, scheduler structures and queues. The program verifies the selector entry signature before execution.

Only CPU identification, lock primitives and scheduler signalling are stubbed. Tracing callbacks are disabled. The queue-removal code is not replaced with a Python implementation.

| Firmware | Cases passed | Native instructions executed | Injected try-lock failures |
|---|---:|---:|---:|
| 3.60 | 7,096 | 1,119,820 | 992 |
| 3.65 | 7,096 | 1,119,820 | 992 |

Cases cover every priority from 0 through 255 and all four CPU IDs: no candidate, equal-priority FIFO, the unchanged strict-priority baseline, higher-priority selection, lower-priority exclusion, global affinity skips, process-default affinity and global-lock retry. Assertions also check selected and remaining TCB state, bidirectional queue links, bitmaps, migration metadata, fallback repair and balanced locking.

`protocol_checks.py` passes 12 bounded tests. Some are negative demonstrations: they intentionally reproduce the rejected preselection orphan, the unsafe publication ordering, the danger of a weak-CAS completion check and the insufficiency of idle slots for unloading. Passing these tests does not mean those rejected designs are safe.

These are not full-kernel SMP tests. They do not simulate instruction-cache coherence, actual IPI delivery, true concurrent lock ownership, real context restoration, compiled plugin ABI behavior, tracing callbacks, kernel-stack limits or hardware timing. They establish useful local properties and counterexamples, not a proof of deployment safety.

### Reproduction

From the active workspace:

```sh
uv venv .reverse-tmp/venv
uv pip install --python .reverse-tmp/venv/bin/python -r yield-audit/requirements.txt
.reverse-tmp/venv/bin/python yield-audit/selector_emulation.py --output yield-audit/selector-results.json
python3 yield-audit/protocol_checks.py
```

Use `--fw360` and `--fw365` to supply alternative local ELF paths. The test distribution contains no firmware binaries. The hashes of the actual tested inputs are in `selector-results.json`.

## 7. Recommended implementation boundary

Separate the project into two obligations:

1. **Scheduling behavior:** equal-priority selection after remote-ready draining AND outgoing tail insertion while the outgoing TCB remains locked. The selector override alone is insufficient; see the follow-up counterexample.
2. **Safe activation and lifetime:** fully prepared continuation, publication ordering, validated hot patching or a genuinely quiescent boot installation, an API-ready gate, exclusive hook assumptions and permanent residency once reachable.

The original proposal did not satisfy the complete first obligation. The second is also not satisfied by the originally proposed plain taiHEN hook call. The follow-up private-switch prototype addresses both selection and FIFO requeueing without modifying live native executable text, but still needs runtime integration, executable publication and lifetime validation.

An alternative is a firmware-specific prebuilt continuation/selector shim whose state can all be initialized before activation. That avoids the particular late `tai_hook_ref_t` dependency but does not eliminate instruction-patching or SMP-quiescence requirements. A public-API helper-thread handshake avoids code patching entirely, at the cost of extra context transitions and its own affinity, priority and request-serialization constraints.

Do not revert to reason 4 or preselection to avoid the installer work. Those approaches have independent correctness problems.

Before deployment, verify the actual installed hook runtime, implement the activation protocol, compile and inspect the ARM binary, and run the existing hardware stress matrix. In particular, exercise plugin startup under scheduler load, remote-ready arrivals, repeated migration, competing peer yields, notifier bailouts and stop/start-failure paths. No claim of a completed or hardware-validated yield plugin is warranted yet.
