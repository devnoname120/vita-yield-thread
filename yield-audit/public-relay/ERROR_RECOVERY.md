# Relay error recovery audit

Date: 2026-10-08. Scope: the public-API user-space relay, not the private kernel publisher.

## Verification boundary

The recovered baseline exposed the helper-fault-before-owner-lock race and recursive locking after an injected unlock failure. Later tests also reproduced recursive teardown when a thread-ID query failed while the owner still held the mutex. Each negative test failed for the intended reason before its corresponding correction.

The final current tree was rebuilt and rerun independently under AddressSanitizer/UndefinedBehaviorSanitizer and ThreadSanitizer. Both runs contain the expanded `Relay protocol PASS` banner with no sanitizer diagnostic. The 36-case scheduler model also passes while retaining its lower-priority-helper counterexample. Hard-float and soft-float VitaSDK GCC 15.2.0 builds both consumer-link successfully. `verification.json` records exact source hashes, result hashes, container image IDs and artifact hashes.

No kernel-plugin activation, device execution, or latency measurement was produced in this pass.

## 1. Reproduced: helper exit between the fast fault check and mutex acquisition

The old yield entry read the atomic fault before acquiring the predicate mutex. The helper could publish a fault, signal the reply condition, and exit before the owner acquired that mutex. The owner then queued a new request and unconditionally waited for an acknowledgement from the terminated helper.

The deterministic adapter hook pauses the owner at mutex acquisition, wakes the helper's request wait with an injected error, joins the helper, and resumes the owner. It asserts if the owner subsequently attempts another reply wait. Both retained-ownership and released-ownership wait-error variants are tested.

The correction reloads the fault under the predicate mutex before publishing a request. The native error is returned without entering another wait. This correction has a successful post-edit sanitizer run.

Negative evidence: `.reverse-tmp/yield-build/relay-lock-race-before.txt`, assertion "Owner attempted to wait after the helper exited", exit 134.

## 2. Reproduced: owner unlock failure permits recursive locking on the next yield

The old normal yield exit returned an unlock error without poisoning the relay. An unlock that failed before releasing ownership therefore left the owner holding a non-recursive mutex. Its next yield tried to acquire that same mutex.

The new failure injector returns an error before the underlying pthread unlock, then calls yield again. The uncorrected implementation trips the adapter's ownership assertion. The correction retains the unlock error in the atomic fault. Subsequent yields do not acquire the mutex, and destruction uses the existing ownership-aware release path.

Negative evidence: `.reverse-tmp/yield-build/relay-api-failure-before.txt`, recursive-owner assertion, exit 134. The correction is covered by the final sanitizer regressions described above.

## 3. Source-confirmed: teardown needs an owner-side closed state before cleanup

Previously `stopping` was set only after successful mutex acquisition. A failed ownership query or acquisition could return before setting it. A failed unlock during teardown could also leave the owner holding the mutex, making a later yield recurse into the lock before observing `stopping`.

The new `closing` field is set after owner validation and before any cleanup operation. Only the owner accesses this field; helper notification still uses the separate mutex-protected `stopping` predicate. A yield on a descriptor retained after failed destruction returns `VYR_CLOSED` before using a synchronization handle. Destruction remains retryable, and the pointer is cleared only after all resources are gone.

Tests cover failed query, lock, signal, unlock and join during destruction, plus creation failures combined with cleanup failures. These tests are included in the final sanitizer regressions described above.

## 4. Source-confirmed: preserve native scheduling-query errors

The old Boolean configuration check collapsed negative priority/affinity API results into `VYR_CONFIGURATION`. The status-returning check now distinguishes native query errors from an observed mismatch. Creation also propagates a negative getter result before interpreting it as an invalid priority or mask.

Configuration checks occur before the yield transaction, so a transient query error does not poison an otherwise idle relay. The new tests require successful reuse after the injected query error is removed. A negative value returned by the affinity getter is treated as an API error, not as a valid negative mask.

These changes and tests are included in the final sanitizer regressions described above.

## 5. Source-confirmed: do not exit directly after a helper's failed final unlock

The helper's normal exit previously recorded the unlock error and returned even if it still owned the mutex. It now enters the existing ownership-aware error-notification path instead. A new test injects a single helper unlock failure during destruction and requires complete cleanup.

This is not recovery from arbitrary simultaneous primitive failures. If reacquiring the shared mutex or delivering the recovery notification also fails, a blocked owner may still lack a wakeup. Persistent failures, external object deletion, forced helper termination and violated ownership/lifetime rules remain outside the supported contract. No watchdog or timed polling was added.

This change and its test are included in the final sanitizer regressions described above.

## 6. Reproduced: thread-ID query failure hides caller mutex ownership

`release_owned` previously compared the mutex owner directly with `sceKernelGetThreadId()` without first checking for a negative API result. If a prior unlock failure left the caller owning the mutex and this query then failed, the function incorrectly reported that no release was needed. Teardown next attempted to lock the same non-recursive mutex.

The deterministic test first leaves the owner holding the mutex through an injected unlock failure, then fails the second owner-side thread-ID query during destruction. The old implementation trips the adapter's recursive-owner assertion. The correction propagates the query error before interpreting the returned value as an ID. A later destruction retry releases the residual ownership and completes cleanup. The final ASan/UBSan and TSan runs include the corrected case.

## Native evidence rechecked

The existing 3.60 ThreadMgr IDB was reopened in place. No code bytes were modified.

- `0xBAE550`, native mutex unlock: validates current-thread ownership before decrementing the lock count. Ownership/error paths do not promise that a caller-held mutex was released. The owner comparison is at `0xBAE5F0`; successful count mutation begins at `0xBAE632`.
- `0x811588CC`, user current-priority getter: reads the priority cached at user thread-control offset `-0x7E0`. ThreadMgr initializes it from the internal priority at `0xBA2080..0xBA208C` and refreshes it during priority changes at `0xBA3A18` and `0xBA3B2E`.
- `0xBA62A8..0xBA62AE`, thread creation: admits direct priorities 1..254 before the separate tagged-priority mapping path.
- `0xBCC4B4`, public affinity getter: preserves negative errors and shifts only successful masks left by 16 at `0xBCC4CC`.

These observations justify the ABI and error interpretation. The C protocol race is demonstrated by the deterministic host interleaving, not by claiming an observed on-device failure.

## Tests retained

`test_api.c` now supports independently targeted owner/helper failures in lock, unlock, signal, join, mutex-info, priority, affinity and thread-ID operations. Tests assert that the intended injected operation was reached. Existing condition-wait tests still cover errors both with and without retained mutex ownership.

`relay_tests.c` includes the new race, error persistence, cleanup-retry, native-query propagation, helper-exit cleanup and partially constructed descriptor cases. The old hard-coded success-count banner was removed because the expanded suite has a different scenario count.

The Vita ABI compile and consumer-link checks now pass for hard-float and soft-float builds. The next required verification is device execution. Host sanitizer and link success do not establish firmware scheduling behavior or latency.
