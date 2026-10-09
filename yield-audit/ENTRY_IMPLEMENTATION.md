# Vita yield: checked Thumb entry implementation

> Current status: [RUNTIME_STATUS.md](RUNTIME_STATUS.md) records the completed native context runs on both firmwares, the later unverified preparation/publication-gate changes, and the blocked module-integration write. The verification-blocked section below describes an earlier pass.

Date: 2026-10-07. This supersedes the statements in earlier reports that no context-transfer entry exists. There is now compiled entry assembly, but still no installable SKPRX, runtime firmware loader, user syscall export, or device deployment.

## Implemented

`yield_entry.S` exports `yield_enter_checked(const YieldEntryBindings *)`. This is an internal kernel interface: the binding pointer must come from trusted resident kernel code, never directly from a user argument. `yield_entry.h` defines its fixed 20-byte binding layout and private result codes; these negative values are not claimed to be Sony error constants.

The entry:

- saves the caller's callee-saved registers and interrupt state;
- masks IRQs, rejects callers which already had IRQs masked, and currently admits only System mode;
- requires a published, versioned binding table and valid instruction-state/alignment forms for its helper pointers;
- verifies a current TCB matching the local scheduler, ordinary RUNNING state, priority 1..254, dispatch enabled and scheduler guard clear;
- refuses a cached selection naming another TCB, before clearing anything;
- checks context/FP pointer alignment and a nonzero, 8-byte-aligned scheduler stack;
- saves context with a Thumb continuation, invalidates only a null/current cached selection, and transfers to the scheduler stack;
- calls the corrected private switch with reason 2 and the native metadata arguments;
- passes the selected TCB's context and FP context to native restoration;
- resumes at the assembly continuation and returns once to its C caller, restoring the saved interrupt state and callee-saved registers.

The post-resumption path does not write through the old per-CPU scheduler pointer. This matters when the thread resumes on another CPU. It uses its saved stack frame and interrupt-state value instead.

A return from the supposedly non-returning restore helper reaches an explicit undefined-instruction stop, not a normal C return on the scheduler stack. This is a defensive invariant, not a recovery mechanism for an invalid kernel context. The unexpected-return branch has not been executed in the verified tests.

### Tagged-null defect found and corrected

The first implementation rejected zero helper pointers but allowed the Thumb encoding `1`, whose untagged address is zero. The adversarial entry test then faulted with an unmapped instruction fetch instead of rejecting the binding. Save/restore helper pointers now reject both 0 and 1. The corresponding tagged FP-context value 1 is also rejected before native context saving.

This is a defect found in the newly written entry, not a claim about Sony firmware. The corrected assembly was rebuilt and the expanded entry suite passed.

## Native contracts rechecked in IDA

The existing databases were used in place.

| Contract | Native evidence |
|---|---|
| Switch to the per-CPU scheduler stack | 3.60 ThreadMgr `0xBA0084` |
| Ordinary switch arguments and selected-TCB return | 3.60 `0xBAB856..0xBAB86C`; 3.65 `0x8100B8E2..0x8100B8F8` |
| Restore receives context, zero, FP-context | Same call sites: TCB `+0x0C`, R1 zero, TCB `+0x10` |
| Save records callee-saved registers, SP, LR | 3.60 IntrMgr `0xA34918..0xA3493C` |
| Saved CPSR explicitly selects Thumb | 3.60 IntrMgr `0xA34938` |
| Type-zero restore supplies return value 1 | 3.60 IntrMgr `0xA34D90` |
| Actual exception return | 3.60 IntrMgr `0xA34D98` |

The native 3.60 restore function at `0xA34A84` was disassembled through its VFP, system-register, banked-stack and exception-return paths. That is static evidence, not an execution test. The 3.65 ThreadMgr restore call site was checked; a 3.65 IntrMgr restore implementation was not executed or substituted by an assumed match.

Owning the non-local return in assembly avoids exposing a misleading ordinary C call to the low-level context-save function. GCC documents that a C function which can return twice needs special compiler treatment: [GCC returns_twice](https://gcc.gnu.org/onlinedocs/gcc-15.1.0/gcc/Common-Function-Attributes.html). Here, the C-visible entry returns only once; the two-way continuation is internal assembly. Arm documents the 8-byte AArch32 public-interface stack constraint: [Arm stack usage](https://developer.arm.com/community/arm-community-blogs/b/architectures-and-processors-blog/posts/using-the-stack-in-aarch32-and-aarch64).

## Executed verification

`entry_checks.py` executes the compiled entry, compiled equal-priority helper, private native switch, native pending/drain/queue instructions and the unmodified native destination switch. Context saving/restoration is modeled in this suite.

The final executed command rebuilt `yield_entry.S` with Clang targeting Thumb Cortex-A9, then ran the expanded entry suite. It exited successfully. Results are saved in `entry-results.json` and `entry-results.txt`.

| Scenario | 3.60 ThreadMgr fixture | 3.65 ThreadMgr fixture |
|---|---:|---:|
| No-peer calls, both null/current cached selection | 72 | 72 |
| Rejected calls with scheduler/TCB/binding memory unchanged | 116 | 116 |
| Three-peer compiled-entry rotation traces | 16 | 16 |
| Yield transitions per rotation trace | 8 | 8 |
| Resumed prior calls checked per trace | 5 | 5 |
| Cross-CPU resumed calls | 96 | 96 |

Each rotation trace is `ABCABCABC`. It involves actual compiled entry invocations and later resumption of saved call frames, not just repeated selector calls. Three yield call frames remain outstanding at the end of each trace; the test does not mistake an empty request slot for proof of no live code references.

Migration tests cover every ordered source/destination CPU pair, four priority bands and both direct/inherited affinity. The native destination switch selects the original caller. The modeled restore then resumes its compiled continuation, checks its caller registers, stack and syscall-state value, and verifies that the return path has not changed the origin CPU's scheduler state.

Rejection cases include unready/invalid bindings, null and tagged-null helpers, instruction-state/alignment errors, IRQ-masked and SVC-mode calls, missing/mismatched current TCBs, dispatch/guard inhibition, non-RUNNING state, unsupported priorities, foreign cached selections, missing/unaligned contexts and bad scheduler stacks. Pointer validation here is structural, not a general kernel address-validity checker.

An unimplemented-entry baseline first failed the no-peer success assertion. The initial tagged-null implementation then faulted under its new rejection test. These failures preceded the corresponding successful entry test run.

## Verification blocked, not completed

A separate draft harness, `native_context_checks.py`, was added to attempt execution of the 3.60 native save/restore instructions through exception return, while modeling PMU/debug state and leaving the MMU disabled. Its first execution was blocked by the tool with: "we couldn't determine the safety status of the request." It has not completed a run and has no verified result.

A later command for report inspection, C-header compilation and result inspection was also blocked. No alternate execution route was used. Therefore:

- the native-context harness remains unexecuted and may itself contain test-harness defects;
- native exception return, VFP and MMU state restoration remain unverified by execution;
- the standalone C-header compilation check did not run;
- the six older regression suites were not freshly rerun in this pass. Their successful results belong to the previous pass, not this one.

The checked-entry assembly and expanded modeled entry suite did execute successfully before these blocks. Do not conflate the unexecuted native-context harness with that successful result.

## Remaining deployment boundary

1. **Firmware binding and construction.** The host-only shadow builder still uses audited offline fixtures. A runtime loader must validate the actual loaded firmware, construct/relocate the private code at its allocated address, and bind helpers/data without blindly reusing fixture addresses or unrelocated fingerprints.
2. **Publication and residency.** The acquire barrier after the ready load is only the consumer side. The installer must finish immutable bindings, proxy storage and executable cache publication before a release publication of readiness. This has not been implemented. Neither code nor bindings may be freed while any caller can remain suspended.
3. **Kernel/user integration.** The entry is not a syscall export and admits only System mode. A user-callable wrapper must be integrated with the actual syscall-state and module-lifetime machinery. It must not expose the internal binding pointer to users.
4. **Unmodeled paths.** Real save/restore, VFP, MMU, interrupts, simultaneously contended SMP, user/debug/tracing paths, thread/process termination and startup failure still need validation. No latency or minimum-runtime claim follows from these tests.

The distinction is now: **the missing checked entry has been implemented and exercised with modeled restoration; safe runtime loading and actual context-restoration execution remain open integration work.**

## Reproducing the verified entry suite

From the scratch workspace, with the already established local firmware fixtures and Python environment:

```sh
clang --target=armv7-none-eabi -mthumb -mcpu=cortex-a9 \
  -Wall -Wextra -Werror -c yield-audit/yield_entry.S \
  -o .reverse-tmp/yield-build/yield_entry.o
.reverse-tmp/venv/bin/python yield-audit/entry_checks.py \
  --prefix .reverse-tmp/yield-build/yield_prefix.o \
  --entry .reverse-tmp/yield-build/yield_entry.o \
  --output yield-audit/entry-results.json
```

No proprietary firmware bytes are included in the new source files.
