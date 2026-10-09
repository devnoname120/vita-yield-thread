# Vita yield: native drain, migration and entry-contract audit

Date: 2026-10-07. This continues [ACTIVATION_AND_FIFO.md](ACTIVATION_AND_FIFO.md). The implementation under review is a host-built private copy of the ordinary scheduler switch, not an installed SKPRX. No Vita was modified.

Implementation update: [ENTRY_IMPLEMENTATION.md](ENTRY_IMPLEMENTATION.md) now documents compiled checked entry assembly and modeled resumption/migration tests. The descriptions below of a missing entry refer to this audit's earlier stage. Native exception-return execution and runtime loading remain outstanding; the attempted native-context test was blocked by the tool.

## Verdict

No new queue-corruption defect was reproduced in the corrected private-switch paths exercised here. The new tests execute the real pending-list insertion and draining routines, rather than replacing the drain with a stub. They also execute outgoing migration and incoming selection on another modeled CPU.

That is not proof of a complete kernel yield implementation. The follow-up checked entry implements admission and scheduler-stack transfer, with modeled context restoration. Firmware binding, executable publication and module integration remain unimplemented. Calling the copied switch directly as an ordinary function from a thread's current kernel stack is still not a valid integration.

The alternative framing is to separate three obligations: ready-queue semantics, the context-switch ABI, and safe executable publication/lifetime. Passing the first does not discharge the other two.

## 1. Critical historical defect: preselection orphaning now reproduced with native instructions

The old sequence selected an equal-priority peer before entering the ordinary switch. The previous protocol model found that a subsequent drain could discard the only scheduler reference to that peer. The new tests reproduce that failure with the native selector, pending-list producer, drain and ordinary switch:

1. A runs at priority p; B waits in its ready queue at the same priority.
2. The equal-threshold selector removes B, marks it RUNNING and stores it in `cpu->next`.
3. Another producer appends H, at priority p-1, to the CPU's pending list.
4. The ordinary switch drains H and clears `cpu->next`, then selects H.
5. B is not running on any CPU, is not a cached selection, and is not linked in any ready or pending queue.

The counterexample runs on four modeled CPUs, four priority bands, and both firmwares: 32 reproductions. A PASS for this group means that the rejected design's corruption was reproduced, not that it is safe.

Native evidence: pending-list insertion `0xBA157C` / `0x8100157C`; drain `0xBA16E4` / `0x810016E4`; the destructive cached-next clear is at `0xBA174C` / `0x8100174C`. The corrected private copy performs its equal-priority selection only after the initial native drain.

## 2. Required entry invariant: invalidate cached-current, never discard another selected TCB

The ordinary switch uses a non-null `cpu->next` without calling the selector. Thus the raw private copy does not yield when entered with `cpu->next == cpu->current`, even if an equal-priority peer is ready. This is expected native cache behavior, but the eventual public wrapper must account for it.

The new tests execute both cases: preserving cached-current returns the same thread without incrementing its switch counter; clearing that cached-current decision lets the corrected selector rotate to the ready peer. There are 48 cases of each behavior across both firmwares.

Required public-entry rule, inside the admitted IRQ-disabled transaction:

- `next == NULL`: proceed to the native drain and selector.
- `next == current`: invalidate it, then proceed.
- `next` names another TCB: fail closed without clearing it; a previously selected TCB may already have left its queue.

`NativeSwitchMachine.switch()` enforced that rule in this audit's test harness. The follow-up `yield_entry.S` now implements it in the checked kernel entry. The private copied function and `yield_select_equal` still assume their caller has satisfied the admission contract, including ordinary priority 1..254, thread context, dispatch enabled and the scheduler guard clear.

## 3. Real draining and migration preserve the tested invariants

The native pending-list drain locks `cpu+0x28`, then only tries the candidate's `TCB+0x3C` lock. On contention it drops the pending-list lock before retrying. On success it unlinks the pending node, drops the pending-list lock, changes the thread to READY and calls the tail-insertion helper while retaining the TCB lock. The new harness executes these instructions and injects try-lock failures; it no longer synthesizes the drain's list transition.

Cross-CPU tests cover direct affinity and process-inherited affinity. For an outgoing local-band thread, the native switch can put it on another CPU's pending list; for a global-band thread, it remains on the global ready queue and a remote CPU is signalled. The destination executes the unmodified ordinary switch and selects the original yielding thread. These tests validate scheduler bookkeeping for migration, not resumption of the thread's saved machine context.

For each completed checked switch, the harness verifies that each fixture TCB is represented exactly once among running CPUs and the ready/pending lists; linked-list backlinks, bitmaps, state and queue ownership agree; locks are balanced; the emulated scheduler stack is restored; the wait-release counter at `+0x18C` and GUID at `+0x110` are unchanged. It also checks that the original native switch bytes were not modified.

The earlier FIFO correction is retained: only the private voluntary-yield copy redirects the two native HEAD insertions to TAIL. The normal native preemption path remains unchanged. Do not move the outgoing TCB after unlocking it to approximate this correction.

## 4. Remote arrival after the initial drain

The new harness pauses at the instruction immediately after the private switch's initial drain, saves the emulated CPU context, executes the actual pending-list producer on another modeled CPU, records the scheduler notification, then restores and continues the first CPU.

For the tested ordinary paths, the arriving TCB remains pending during that yield decision. A subsequent unmodified ordinary switch drains it: higher-priority work is selected, while equal/lower-priority work does not preempt the currently running thread. Existing equal-priority yield selection remains correct and no TCB disappears.

There are 384 such cases across both firmwares, including equal/higher/lower arrivals and presence/absence of an already-ready equal peer. This is deterministic sequential interleaving. It does not model simultaneous instruction execution, ARM weak-memory effects, actual interrupt delivery or interrupt latency. The signal routine is stubbed and checked; the tests do not prove hardware notification delivery or eventual progress under arbitrary scheduling.

## 5. Runtime ABI constraints, not implemented glue

The 3.60 scheduler-stack shim at `0xBA0080` saves a small frame, moves SP to the scheduler stack at `0xBA0084`, and transfers to the native release/ordinary entry. The ordinary reason-2 notifier first saves the current thread's context and only then makes this non-returning transfer. The private switch must be entered under the same ownership and stack contract, not directly on a stack that the outgoing thread may resume using on another CPU.

The 3.60 context-save export at `0xA34918` saves callee-saved registers, SP and LR. At `0xA34934` it reads CPSR; at `0xA34938` it explicitly ORs in `0x20` before storing the saved status. The saved continuation is therefore Thumb-state-specific. A future custom entry must arrange a compatible Thumb continuation; treating this export as an arbitrary ARM/Thumb-neutral context-snapshot function is unjustified. The existing helper is assembled as Thumb, but no public context-save wrapper is supplied.

Context restoration has non-local return behavior. A future implementation must make that contract explicit to the compiler, or own the save/restore boundary in assembly; simply casting the export to an ordinary C function pointer does not establish correctness. This pass rechecked the save-side instructions and ThreadMgr entry. It did not independently execute the complete restore/exception-return path, and does not claim to have verified all register, VFP, MMU or syscall-state restoration.

## 6. Reproducible results

The freshly generated `native-edge-results.json` and `native-edge-results.txt` contain:

| Scenario or executed operation | 3.60 | 3.65 |
|---|---:|---:|
| Native drain scenarios | 424 | 424 |
| Cross-CPU migration scenarios | 192 | 192 |
| Cached-current preserved | 24 | 24 |
| Explicit cache invalidation rotates | 24 | 24 |
| Arrivals after initial drain | 192 | 192 |
| Rejected preselection orphan counterexamples | 16 | 16 |
| Checked switch invocations | 1,240 | 1,240 |
| Native drain invocations, including rejected cases | 1,256 | 1,256 |
| Native tail-helper invocations | 1,528 | 1,528 |
| Native pending-producer invocations | 664 | 664 |
| Forced try-lock failures | 336 | 336 |

Scenario counts and helper-invocation counts are different measurements and should not be added together. The checked-switch count excludes the deliberately corrupting counterexample switches.

```sh
clang --target=armv7-none-eabi -mthumb -mcpu=cortex-a9 \
  -c yield-audit/yield_prefix.S -o .reverse-tmp/yield-build/yield_prefix.o
.reverse-tmp/venv/bin/python yield-audit/native_edge_checks.py \
  --object .reverse-tmp/yield-build/yield_prefix.o \
  --output yield-audit/native-edge-results.json
```

The harness models CPU identity for both the copied yield switch and the original switch executed by a destination CPU. Pending-list insertion, draining, selection, ready-list helpers and ordinary outgoing/incoming bookkeeping execute native instructions. CPU identity, time, spinlock implementations and notifications remain synthetic. Tracing/debug/user-event paths remain disabled.

## Remaining blockers

A real plugin still needs a reviewed runtime wrapper with correct admission and cached-selection handling; the scheduler-stack transfer and saved-context restore contract; runtime-validated firmware bindings and executable publication; immutable per-CPU proxy storage before API readiness; and resident-until-reboot lifetime unless a stronger unload proof is provided.

Hardware testing must then cover concurrently contended SMP locks, real notifications and memory ordering, context resumption after migration, user threads and enabled tracing/debug paths, process/thread termination, and failure during startup. No plugin binary or on-device validation is implied by these host results.
