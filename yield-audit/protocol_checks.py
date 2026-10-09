#!/usr/bin/env python3
"""Bounded checks of the proposed protocol, not a full-kernel SMP proof."""
from __future__ import annotations

import itertools
import unittest
from dataclasses import dataclass

ARMED = 1
CLAIMED = 2
A = 0x1000
B = 0x2000
C = 0x3000


@dataclass
class Slot:
    word: int = 0

    def cas(self, expected: int, desired: int) -> bool:
        if self.word != expected:
            return False
        self.word = desired
        return True

    def arm(self, owner: int) -> bool:
        if not owner or owner & 3:
            raise ValueError("The token requires a non-null, four-byte-aligned owner")
        return self.cas(0, owner | ARMED)

    def claim(self, owner: int) -> bool:
        return self.cas(owner | ARMED, owner | CLAIMED)

    def cancel(self, owner: int) -> bool:
        return self.cas(owner | ARMED, 0)


class ProtocolChecks(unittest.TestCase):
    def test_alignment_is_a_checked_precondition(self) -> None:
        for owner in (0, A | 1, A | 2, A | 3):
            with self.assertRaises(ValueError):
                Slot().arm(owner)

    def test_cancel_does_not_clear_another_thread_or_claimed_request(self) -> None:
        for owner, state in itertools.product((A, B, C), (ARMED, CLAIMED)):
            slot = Slot(owner | state)
            before = slot.word
            cancelled = slot.cancel(A)
            self.assertEqual(cancelled, owner == A and state == ARMED)
            self.assertEqual(slot.word, 0 if cancelled else before)

    def test_next_thread_can_yield_before_original_returns(self) -> None:
        slot = Slot()
        self.assertTrue(slot.arm(A))
        self.assertTrue(slot.claim(A))
        slot.word = 0
        self.assertTrue(slot.arm(B))
        self.assertFalse(slot.cancel(A))
        self.assertEqual(slot.word, B | ARMED)

    def test_resumed_caller_keeps_origin_slot_across_migration(self) -> None:
        slots = [Slot() for _ in range(4)]
        origin = slots[0]
        self.assertTrue(origin.arm(A))
        self.assertTrue(origin.claim(A))
        origin.word = 0
        self.assertTrue(origin.arm(B))
        self.assertTrue(slots[2].arm(C))
        self.assertFalse(origin.cancel(A))
        self.assertEqual(origin.word, B | ARMED)
        self.assertEqual(slots[2].word, C | ARMED)

    def test_all_cancel_positions_in_next_hook(self) -> None:
        for cancellation_position in range(6):
            slot = Slot()
            events = [
                lambda: self.assertTrue(slot.arm(B)),
                lambda: self.assertTrue(slot.claim(B)),
                lambda: self.assertEqual(slot.word, B | CLAIMED),
                lambda: self.assertEqual(slot.word, B | CLAIMED),
                lambda: setattr(slot, "word", 0),
            ]
            events.insert(cancellation_position, lambda: self.assertFalse(slot.cancel(A)))
            for event in events:
                event()
            self.assertEqual(slot.word, 0)

    def test_notifier_bailout_cancels_unconsumed_request(self) -> None:
        for admission_failure in ("scheduler_guard", "dispatch_inhibited", "selector_not_reached"):
            with self.subTest(admission_failure=admission_failure):
                slot = Slot()
                self.assertTrue(slot.arm(A))
                self.assertTrue(slot.cancel(A))
                self.assertEqual(slot.word, 0)

    def test_spurious_weak_cancel_is_not_a_valid_completion_test(self) -> None:
        slot = Slot(A | ARMED)
        weak_compare_exchange_result = False
        assumed_success = not weak_compare_exchange_result
        self.assertTrue(assumed_success)
        self.assertNotEqual(slot.word, 0)
        self.assertTrue(slot.cancel(A))

    def test_preselection_can_orphan_an_already_dequeued_thread(self) -> None:
        current = A
        ready = [B]
        next_thread = ready.pop(0)
        self.assertEqual(next_thread, B)
        ready.append(C)
        next_thread = None
        reachable = {current, next_thread, *ready}
        self.assertNotIn(B, reachable)

    def test_selecting_after_remote_drain_keeps_every_thread_reachable(self) -> None:
        current = A
        ready = [B]
        ready.insert(0, C)
        next_thread = ready.pop(0)
        self.assertEqual({current, next_thread, *ready}, {A, B, C})

    def test_taihen_reference_publication_window(self) -> None:
        unsafe_positions = []
        for incoming_position in range(4):
            state = {"target_live": False, "old_valid": False, "reference_valid": False}
            operations = ("target_live", "old_valid", "reference_valid")
            for operation in operations[:incoming_position]:
                state[operation] = True
            if state["target_live"] and not (state["old_valid"] and state["reference_valid"]):
                unsafe_positions.append(incoming_position)
        self.assertEqual(unsafe_positions, [1, 2])

    def test_prepare_before_publish_has_no_reference_window(self) -> None:
        for incoming_position in range(4):
            state = {"target_live": False, "old_valid": False, "reference_valid": False}
            operations = ("old_valid", "reference_valid", "target_live")
            for operation in operations[:incoming_position]:
                state[operation] = True
            self.assertFalse(state["target_live"] and not (state["old_valid"] and state["reference_valid"]))

    def test_idle_slots_do_not_establish_module_unload_safety(self) -> None:
        slots = [Slot() for _ in range(4)]
        suspended_plugin_return_addresses = [0x90001000]
        self.assertTrue(all(slot.word == 0 for slot in slots))
        self.assertTrue(suspended_plugin_return_addresses)


if __name__ == "__main__":
    unittest.main(verbosity=2)
