# PS Vita zero-delay yield: full-switch correction and activation audit

Date: 2026-10-07. Scope: static IDA analysis of the supplied 3.60/3.65 ThreadMgr images, 3.60 Sysmem/IntrMgr, and host execution of native ARM instructions with synthetic kernel state. No Vita was modified. No SKPRX, kernel syscall wrapper or on-device installation is supplied.

Follow-up: [NATIVE_EDGES.md](NATIVE_EDGES.md) extends this audit with actual native pending-list draining, migration, late-arrival interleavings, cached-selection checks and a Thumb-continuation requirement. It does not supply the missing runtime wrapper.

Implementation update: [ENTRY_IMPLEMENTATION.md](ENTRY_IMPLEMENTATION.md) supplies a compiled checked Thumb entry with modeled context-resumption tests. Runtime firmware loading, executable publication and actual native context-restoration execution remain unverified or unimplemented. Statements below about missing entry glue describe this report's earlier prototype stage.

## Verdict

The previous selector-only yield design is incorrect as a FIFO voluntary yield. It selects an equal-priority peer but leaves the normal preemption path's **head insertion** unchanged. With three runnable peers, two threads can repeatedly alternate while the third starves. This is an implementation/semantic bug, not merely an installation concern.

An experimental **private copy of the ordinary switch function** fixes the tested case by changing its selector call and its two head-insertion calls. It does not change the original kernel's executable pages. This avoids the live-selector-hook installation problem rather than claiming to have solved arbitrary SMP hot patching. Checked entry glue is now implemented as described in the follow-up; runtime firmware binding and executable publication remain unimplemented.

## 1. Critical: the native outgoing enqueue is HEAD, not TAIL

The previous description of ordinary reason-2 switching as ready-tail requeueing was wrong. Both firmware implementations use separate head and tail helpers:

| Operation | 3.60 IDB address | 3.65 IDB address |
|---|---|---|
| Ordinary switch | `0xBAB32C` | `0x8100B3B8` |
| Head insertion | `0xBA178C` | `0x8100178C` |
| Tail insertion | `0xBA15A4` | `0x810015A4` |
| Global outgoing head call | `0xBAB640` | `0x8100B6CC` |
| Local outgoing head call | `0xBAB760` | `0x8100B7EC` |
| Selector call in ordinary switch | `0xBAB6F0` | `0x8100B77C` |

Evidence is the instructions, not only decompiler variable names. In the 3.60 head helper, `0xBA181C` and `0xBA18B2` load the first node from the priority's sentinel slot and insert before that node. The tail helper instead computes the address of the sentinel (`0xBA1618`, `0xBA16B2`) and inserts before the sentinel itself. The selector compares a walked node with the sentinel address, confirming the list interpretation. The 3.65 helpers have the same relevant structure.

Concrete same-priority example, all three threads eligible on the same CPU:

| Running | Ready before yield | Selected | Ready after old normal-switch enqueue |
|---|---|---|---|
| A | B, C | B | A, C |
| B | A, C | A | B, C |
| A | B, C | B | A, C |

The old selector override and the new prefix-only experiment both inherit this behavior. Repeated native-instruction execution reproduces `ABABABABA`, with C remaining runnable but not selected. That does not depend on an abstract Python-only queue simulation.

The earlier 14,192 selector/removal cases ended before outgoing enqueueing. Their PASS result was accurate for that limited scope but could not validate FIFO yield. `prefix_checks.py` likewise checks selection and frame compatibility, not complete yield fairness. The rejected prefix remains in `yield_prefix.S` as an explicit negative baseline; it is not the proposed implementation.

## 2. Correction: private ordinary-switch copy with three changed calls

The host prototype copies the complete ordinary switch function, relocates its external direct calls, and changes three call targets:

1. The selector invocation calls `yield_select_equal`, a compiled Thumb wrapper that supplies the existing native selector with a per-CPU proxy threshold of current effective priority plus one. The real current TCB's priority is not changed. If the selector falls back to the proxy, the wrapper repairs `cpu->next` to the actual current TCB before returning.
2. The global-band outgoing HEAD call targets the native TAIL helper instead.
3. The local outgoing HEAD call targets the native TAIL helper instead.

All other native switch instructions, including remote-ready draining, outgoing state/accounting, locking, incoming-thread bookkeeping and return logic, remain in the private copy. Changing HEAD to TAIL is limited to this explicit voluntary-yield entry; unsolicited kernel preemption retains its original behavior.

Both audited functions occupy `0x46C` bytes and decode to 400 instructions. The prototype relocates 26 external direct calls. The three semantic changes are at offsets `+0x314`, `+0x3C4` and `+0x434`. Including local call veneers, the private code occupies 1,244 bytes. This is code size, not a complete plugin or a measured runtime cost.

`shadow_switch.py` only accepts the two audited source-function hashes, rejects unsupported PC-relative constructs and external non-call branches, checks all expected override sites, and independently decodes generated BL instructions. It is a restricted host prototype, **not** a general-purpose Thumb relocator or a runtime firmware loader. The recorded absolute addresses belong to the offline fixtures; runtime relocation/binding must not blindly reuse them.

The corrected repeated-yield traces are `ABCABCABC`. Original native switch bytes are compared before and after the full-switch cases and remain unchanged.

### Locking and ordering

Tail insertion replaces head insertion at the existing call site, before the native outgoing TCB unlock. The global tail helper acquires and releases the native global ready lock, as the corresponding head helper does. The local helper uses the IRQ-disabled local-CPU ownership already required by this switch path.

Do not call the normal switch and then move the outgoing thread to the tail afterward. Once the outgoing TCB is unlocked, another CPU can act on it; post-switch list surgery would introduce a new race. Do not preselect before the native initial remote-ready drain either: that retains the previously identified orphaned-next-thread failure.

The corrected copy has no global selector hook and no deferred one-shot owner token. A proxy exists only during the synchronous selector call and is not allowed to escape through `cpu->next`. This removes the old token cleanup and hook-reference publication mechanisms; it does not establish that every native concurrent path has been proven safe.

## 3. High: ordinary priority admission is 1 through 254

The old proposed admission range of 0 through 255 was too broad. The 3.60 `ksceKernelChangeThreadPriority` implementation at `0xBA3C74` treats an input priority of zero as reuse-current-priority and checks ordinary explicit priorities using `(unsigned)(p - 1) <= 0xFD` at `0xBA3D0C`. Tagged/user-priority forms have further mapping and restrictions; this is not a claim that every user process may choose every internal priority in that range.

A synthetic priority-zero current thread with single-CPU affinity made the full ordinary-switch test enter a migration path with destination CPU `-1`, faulting at `0xBA158C`. That is evidence that the synthetic fixture violated the native ordinary-thread contract, not evidence that normal applications can trigger a firmware vulnerability this way.

`yield_contract.h` provides a tested 1..254 admission predicate. The future public entry must enforce it before saving context or altering scheduler state. The prototype selector wrapper assumes an already admitted ordinary current thread; the header is **not yet wired into a real kernel wrapper**.

The old selector tests deliberately retain threshold probes for all values 0..255. These describe isolated selector behavior, not admissible public yield inputs.

## 4. Activation findings resolved in this pass

### The old memcpy symbol is not a hidden stop-all-cores primitive

Local VitaSDK history identifies the symbols precisely. Commit `768235476be7083e236e07e43c6cb87bf943c2dc` renames `ksceKernelCpuUnrestrictedMemcpy` to `ksceKernelDomainTextMemcpy` without changing NID `0x8C683DEC`. The same change renames `ksceKernelCpuIcacheAndL2WritebackInvalidateRange` to `ksceKernelIcacheInvalidateRange`, NID `0x19F17BD0`.

IDA inspection of 3.60 Sysmem `0xAE3094` shows domain-permission switching around ordinary memcpy and cache cleaning, not an SMP rendezvous. `ksceKernelIcacheInvalidateRange` at `0xAE2EE4` performs cache maintenance; the inspected code is not proof of quiescent execution of an overwritten scheduler entry. The all-core L1 instruction invalidation helper at `0xAE1628` likewise must not be interpreted as stopping remote CPUs.

Source identity can be reproduced from the local checkout with `git -C /Volumes/data/dev/vita-headers show 768235476 -- db/360/SceSysmem.yml include/psp2kern/kernel/cpu.h`. This is source-history identification, not reliance on a potentially inaccurate old function name.

### SGI rendezvous has additional obligations

3.60 IntrMgr `ksceKernelTriggerSGI` at `0xA35BE4` validates SGI IDs 0..15 and writes the distributor's software-generated-interrupt register. Registration at `0xA35530` has existing-handler checks; an actual free interrupt slot and ownership would need verification. `ksceKernelEnableIntr` at `0xA35968` rejects IDs below 16, so treating an SGI exactly like an ordinary device interrupt is wrong.

Most importantly, the dispatcher executes `CPSIE i` at `0xA344AC`, invokes the registered handler at `0xA344C0`, and only then executes `CPSID i` at `0xA344C4`. A parking handler cannot assume interrupts are already masked. It would need to mask locally before acknowledging quiescence, avoid locks held by parked CPUs, and account for pending/late SGIs and handler lifetime. No complete rendezvous or hardware validation was produced.

The private-switch proposal avoids rewriting already-reachable native code. It still requires correct publication of newly executable private code, immutable bindings before API readiness, and residency for every suspended return address. Those are different obligations from a live multiword scheduler patch.

## 5. Verification and exact limits

Fresh machine-readable results are in the adjacent `*-results.json` and `*-results.txt` files. Tests include:

| Test | Scope |
|---|---|
| `selector_emulation.py` | 14,192 isolated native selector/removal cases over both firmwares, including strict-priority baseline, equality, affinity filtering and forced try-lock failures |
| `prefix_checks.py` | 28,384 selection/frame cases across both firmwares and immediate/delayed arrival variants; includes ordinary-selector baselines and the rejected prefix experiment |
| `switch_body_checks.py` | 272 corrected ordinary full-switch cases, plus 32 corrected and 32 rejected repeated-yield traces |
| `native_edge_checks.py` | Native pending insertion/draining, migration and late-arrival scenarios; 2,480 checked switch invocations plus 32 rejected preselection-orphan counterexamples; see NATIVE_EDGES.md for scenario counts |
| `contract_checks.c` | 65,540 ordinary-priority admission checks |
| `protocol_checks.py` | 12 bounded historical protocol and negative-counterexample tests; a pass does not rehabilitate the rejected hook design |

The repeated traces each contain the initial thread followed by eight yield transitions. They exercise four selected priority bands on each of four synthetic CPU IDs and both firmwares. All three peers are pinned to the same CPU within each trace; this is not simultaneous four-core execution.

Full-switch assertions check selected/current/next identity; RUNNING/READY state; queue order, backlinks and bitmaps; balanced locks; stack restoration; increment of the ordinary preemption counter at TCB `+0x188` when a switch occurs; and preservation of the wait-release counter at `+0x18C` and the GUID field at `+0x110`.

In the original prefix/switch suites, CPU identity, time, spinlock implementations, scheduler signalling and remote-ready draining are synthetic. The delayed-arrival prefix test injects a candidate at the drain stub. The follow-up `native_edge_checks.py` instead executes the actual pending producer and drain, retaining modeled CPU identity, time, locks and notifications. The normal outgoing/incoming instructions and queue helpers execute from the supplied native image/private relocated copy, but the tests disable tracing, debug and user-event paths. They do not execute an actual kernel context restore, exception return, user syscall, hardware IPI or concurrently contended SMP locks. Neither interrupt latency nor yield performance was measured.

## 6. Remaining runtime work, not implemented by this prototype

The kernel entry must validate thread/IRQ/dispatch context, admitted priority, and firmware identity; establish the same scheduler-stack and saved-context contract as the ordinary reason-2 path; execute the private switch; and restore the selected thread using the native context machinery. The restore path has non-local return behavior, so an ordinary C function-pointer call is not sufficient evidence that compiler assumptions are correct.

IDA anchors for that obligation: 3.60 ThreadMgr `0xBA0080` transfers to the scheduler stack; `0xBAB798` implements the release/ordinary entry; IntrMgr `0xA34918` saves context and returns zero; the type-zero restore path at `0xA34D90` arranges a return value of one before exception return. The ordinary switch itself returns the selected TCB in R0 (`0xBAB5AE`) despite its current decompiler void prototype.

Additional requirements are runtime-safe firmware bindings/fingerprints, allocation and cache publication of private code, a fail-closed API-ready gate, module lifetime across suspended calls and process exit, compatibility with tracing/debug/user-event paths, and genuine multi-core stress. The conservative deployment model remains resident-until-reboot until a full quiescence/unload proof exists.

The current conclusion is narrower: **the old implementation has a reproducible FIFO bug; the corrected private-switch prototype fixes that tested bug without modifying live native text. It is not yet a production kernel yield plugin.**

## Reproduction

Run from the scratch project root after installing `yield-audit/requirements.txt` into `.reverse-tmp/venv`:

```sh
set -e
mkdir -p .reverse-tmp/yield-build
clang --target=armv7-none-eabi -mthumb -mcpu=cortex-a9 \
  -c yield-audit/yield_prefix.S -o .reverse-tmp/yield-build/yield_prefix.o
.reverse-tmp/venv/bin/python yield-audit/selector_emulation.py \
  --output yield-audit/selector-results.json
.reverse-tmp/venv/bin/python yield-audit/prefix_checks.py \
  --object .reverse-tmp/yield-build/yield_prefix.o \
  --output yield-audit/prefix-results.json
.reverse-tmp/venv/bin/python yield-audit/switch_body_checks.py \
  --object .reverse-tmp/yield-build/yield_prefix.o \
  --output yield-audit/switch-body-results.json
.reverse-tmp/venv/bin/python yield-audit/native_edge_checks.py \
  --object .reverse-tmp/yield-build/yield_prefix.o \
  --output yield-audit/native-edge-results.json
python3 yield-audit/protocol_checks.py
clang -std=c11 -Wall -Wextra -Werror yield-audit/contract_checks.c \
  -o .reverse-tmp/yield-build/contract_checks
.reverse-tmp/yield-build/contract_checks
```

The test scripts reference the locally supplied 3.60 enriched ELF and `.reverse-tmp/threadmgr-3.65-etype4.elf`. No proprietary firmware bytes are included in these source artifacts.
