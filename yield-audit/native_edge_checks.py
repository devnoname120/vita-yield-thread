#!/usr/bin/env python3
"""Native drain/migration checks with deterministic, sequential CPU interleavings.

CPU identity, time, locks and signalling are modeled. Native queue producers,
draining, selection and the private switch execute; hardware SMP is not emulated.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path

from unicorn.arm_const import (
    UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
    UC_ARM_REG_R5, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC,
    UC_ARM_REG_CPSR,
)
from prefix_checks import PrefixMachine, CODE
from selector_emulation import Firmware, SelectorMachine, GLOBAL, VECTORS, TCBS, PROXY, STACK, STOP
from shadow_switch import build_shadow, SHADOW, SIZE


FIRMWARES = (
    Firmware('3.60', Path('/Volumes/data/Downloads/vitadump 3.60 KERNEL/SceKernelThreadMgr.enriched.elf'),
             0xBAA694, 0xA82000, 0xBCF0C4, 0xBCF124, 0xBCF154, 0xBCF0B4, 0xBAA148),
    Firmware('3.65', Path('.reverse-tmp/threadmgr-3.65-etype4.elf'),
             0x8100A720, 0x81039000, 0x8102F150, 0x8102F1C0, 0x8102F1F0, 0x8102F140, 0x8100A1D4),
)


def tcb(index: int) -> int:
    return TCBS + index * 0x400


class NativeSwitchMachine(PrefixMachine):
    def __init__(self, firmware: Firmware, object_path: Path):
        super().__init__(firmware, object_path)
        self.native_bytes = bytes(self.uc.mem_read(self.native_entry, SIZE))
        clone, self.shadow_report = build_shadow(
            self.native_bytes, self.native_entry, CODE + self.symbols['yield_select_equal'], firmware.name)
        self.uc.mem_map(SHADOW, 0x2000)
        self.uc.mem_write(SHADOW, clone)
        self.text_base = 0xBA0000 if firmware.name == '3.60' else 0x81000000
        self.time_call = 0xBCEFE4 if firmware.name == '3.60' else 0x8102F070
        self.tail = self.text_base + 0x15A4
        self.pending_insert = self.text_base + 0x157C
        self.ticks = 0
        self.native_drains = 0
        self.native_tail_calls = 0
        self.native_pending_calls = 0
        self.after_initial_drain = None
        self.resume_action = None
        self.switches = 0
        self.fixture_nodes: list[int] = []

    def _on_code(self, uc, address: int, size: int, context) -> None:
        try:
            if address in (SHADOW + 0x10, self.native_entry + 0x10):
                uc.reg_write(UC_ARM_REG_R5, 0x80000000 | self.cpu)
                uc.reg_write(UC_ARM_REG_PC, (address + size) | 1)
                return
            if address == self.time_call:
                self.ticks += 100
                uc.reg_write(UC_ARM_REG_R1, 0)
                self._return(self.ticks)
                return
            if address == self.drain:
                self.native_drains += 1
            if address == self.tail:
                node = uc.reg_read(UC_ARM_REG_R0)
                assert node + 0x3C in self.locked, 'Tail enqueue without the TCB lock'
                self.native_tail_calls += 1
            if address == self.pending_insert:
                node = uc.reg_read(UC_ARM_REG_R1)
                assert node + 0x3C in self.locked, 'Pending enqueue without the TCB lock'
                self.native_pending_calls += 1
            if address == SHADOW + 0x2C and self.after_initial_drain:
                self.resume_action, self.after_initial_drain = self.after_initial_drain, None
                uc.emu_stop()
                return
        except Exception as error:
            self.callback_error = error
            uc.emu_stop()
            return
        SelectorMachine._on_code(self, uc, address, size, context)

    def reset(self) -> None:
        self.uc.mem_write(GLOBAL, bytes(0x50000))
        self.write(self.firmware.global_pointer, GLOBAL)
        self.locked.clear()
        self.signals.clear()
        self.failures_left = 0
        self.fixture_nodes.clear()
        self.after_initial_drain = None
        self.resume_action = None
        for cpu in range(4):
            scheduler = GLOBAL + cpu * 2176
            self.write(scheduler + 28, 1)
            self.write(scheduler + 32, scheduler + 32)
            self.write(scheduler + 36, scheduler + 32)
            for priority in tuple(range(128)) + tuple(range(252, 256)):
                head = self.queue_head(priority, cpu)
                self.write(head, head)
                self.write(head + 4, head)
        for priority in range(128, 252):
            head = self.queue_head(priority, 0)
            self.write(head, head)
            self.write(head + 4, head)
        self.activate(0)

    def activate(self, cpu: int) -> None:
        self.cpu = cpu
        scheduler = GLOBAL + cpu * 2176
        self.write(VECTORS + 44, scheduler)
        self.uc.cpr_write(15, 0, 13, 0, 4, 0, False, self.read(scheduler))
        self.uc.reg_write(UC_ARM_REG_CPSR, 0xBF)

    def invoke(self, entry: int, *arguments: int) -> int:
        saved_locks = self.locked.copy()
        for register, value in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3), arguments):
            self.uc.reg_write(register, value)
        self.uc.reg_write(UC_ARM_REG_SP, STACK + 0xE000 - self.cpu * 0x2000)
        self.uc.reg_write(UC_ARM_REG_LR, STOP | 1)
        self.hit_stop = False
        self.callback_error = None
        next_pc = entry | 1
        for _ in range(2):
            self.uc.emu_start(next_pc, STOP + 2, count=200000)
            if not self.resume_action or self.callback_error:
                break
            action, self.resume_action = self.resume_action, None
            saved_cpu, saved_context = self.cpu, self.uc.context_save()
            action(self)
            self.activate(saved_cpu)
            self.uc.context_restore(saved_context)
            self.hit_stop = False
            next_pc = self.uc.reg_read(UC_ARM_REG_PC) | 1
        if self.callback_error:
            raise self.callback_error
        assert self.hit_stop, f'Instruction budget exhausted at {self.uc.reg_read(UC_ARM_REG_PC):#x}'
        assert self.locked == saved_locks, (self.locked, saved_locks)
        assert self.uc.reg_read(UC_ARM_REG_SP) == STACK + 0xE000 - self.cpu * 0x2000
        return self.uc.reg_read(UC_ARM_REG_R0)

    def make_thread(self, index: int, priority: int, affinity: int, *, process_affinity: int = 15) -> int:
        node = tcb(index)
        process = node + 0x200
        self.fixture_nodes.append(node)
        for offset, value in ((8, index + 100), (24, process), (56, index + 200),
                              (0x68, node + 0x68), (0x6C, node + 0x68),
                              (0x9C, 0x40000002), (0xB8, priority), (0xC0, affinity),
                              (0xC4, self.cpu), (0xC8, self.cpu),
                              (0x18C, 0xA5A5), (0x110, 0x13579BDF)):
            self.write(node + offset, value)
        self.write(process + 84, process_affinity)
        return node

    def set_running(self, cpu: int, node: int) -> None:
        scheduler = GLOBAL + cpu * 2176
        self.write(scheduler, node)
        self.write(scheduler + 4, node)
        self.write(scheduler + 28, self.read(node + 0xB8))
        self.write(node + 0x9C, 0x40000001)
        self.write(node + 0xC4, cpu)
        self.write(node + 0xC8, cpu)

    def enqueue(self, node: int, cpu: int, *, pending: bool = False) -> None:
        assert node + 0x3C not in self.locked
        self.locked.add(node + 0x3C)
        if pending:
            self.write(node + 0x9C, 0x40000004)
            self.write(node + 0xC4, cpu)
            self.invoke(self.pending_insert, GLOBAL + cpu * 2176, node)
        else:
            previous_cpu = self.cpu
            self.activate(cpu)
            self.write(node + 0x9C, 0x40000002)
            self.invoke(self.tail, node)
            self.activate(previous_cpu)
        self.locked.remove(node + 0x3C)

    def switch(self, cpu: int, *, yielding: bool = True, clear_cache: bool = True) -> int:
        self.activate(cpu)
        scheduler = GLOBAL + cpu * 2176
        current = self.read(scheduler)
        if clear_cache:
            assert self.read(scheduler + 4) in (0, current), 'Cannot discard an already selected TCB'
            self.write(scheduler + 4, 0)
        selected = self.invoke(SHADOW if yielding else self.native_entry, current, 2, 0, 0)
        assert self.read(scheduler) == selected
        assert self.read(selected + 0x9C) & 0xFFFF == 1
        assert not PROXY <= self.read(scheduler + 4) < PROXY + 0x300
        assert bytes(self.uc.mem_read(self.native_entry, SIZE)) == self.native_bytes
        self.assert_integrity()
        self.switches += 1
        return selected

    def walk(self, head: int) -> list[int]:
        nodes: list[int] = []
        previous, node = head, self.read(head)
        while node != head:
            assert node in self.fixture_nodes and node not in nodes, (hex(head), hex(node), nodes)
            assert self.read(node + 4) == previous
            nodes.append(node)
            previous, node = node, self.read(node)
        assert self.read(head + 4) == previous
        return nodes

    def assert_integrity(self) -> None:
        references = {node: [] for node in self.fixture_nodes}
        for cpu in range(4):
            scheduler = GLOBAL + cpu * 2176
            current = self.read(scheduler)
            assert self.read(scheduler + 4) in (0, current), 'Foreign cached selection after completed transition'
            if current:
                assert current in references
                assert self.read(current + 0x9C) & 0xFFFF == 1
                assert self.read(current + 0xC8) == cpu
                references[current].append(('running', cpu))
            for node in self.walk(scheduler + 32):
                assert self.read(node + 0x9C) & 0xFFFF == 4
                assert self.read(node + 0xC4) == cpu
                references[node].append(('pending', cpu))
            for priority in tuple(range(128)) + tuple(range(252, 256)):
                nodes = self.walk(self.queue_head(priority, cpu))
                bitmap, bit = self.bitmap(priority, cpu)
                assert bool(self.read(bitmap) & bit) == bool(nodes)
                for node in nodes:
                    assert self.read(node + 0x9C) & 0xFFFF == 2
                    assert self.read(node + 0xC4) == cpu
                    assert self.read(node + 0xB8) == priority
                    references[node].append(('local', cpu))
        for priority in range(128, 252):
            nodes = self.walk(self.queue_head(priority, 0))
            bitmap, bit = self.bitmap(priority, 0)
            assert bool(self.read(bitmap) & bit) == bool(nodes)
            for node in nodes:
                assert self.read(node + 0x9C) & 0xFFFF == 2
                assert self.read(node + 0xC4) == 0x7FFF
                assert self.read(node + 0xB8) == priority
                references[node].append(('global', priority))
        for node, places in references.items():
            assert len(places) == 1, (hex(node), places)
            assert self.read(node + 0x18C) == 0xA5A5
            assert self.read(node + 0x110) == 0x13579BDF
        assert not self.locked


def drain_cases(machine: NativeSwitchMachine) -> int:
    count = 0
    for cpu in range(4):
        for priority in (1, 2, 64, 127, 128, 223, 224, 251, 252, 253, 254):
            for mode in ('empty', 'equal', 'higher', 'lower', 'mixed'):
                if mode == 'higher' and priority == 1 or mode == 'lower' and priority == 254:
                    continue
                for failures in (0, 2):
                    machine.reset()
                    machine.activate(cpu)
                    owner = machine.make_thread(0, priority, 1 << cpu)
                    machine.set_running(cpu, owner)
                    expected = owner
                    if mode != 'empty':
                        candidate_priority = priority + (1 if mode == 'lower' else -1 if mode == 'higher' else 0)
                        first = machine.make_thread(1, candidate_priority, 1 << cpu)
                        machine.enqueue(first, cpu, pending=True)
                        if candidate_priority <= priority:
                            expected = first
                        if mode == 'mixed':
                            existing = machine.make_thread(2, priority, 1 << cpu)
                            machine.enqueue(existing, cpu)
                            expected = existing
                    machine.failures_left = failures
                    assert machine.switch(cpu) == expected, (cpu, priority, mode, failures)
                    assert machine.walk(GLOBAL + cpu * 2176 + 32) == []
                    if mode == 'mixed':
                        assert machine.walk(machine.queue_head(priority, cpu)) == [first, owner]
                    count += 1
    return count


def migration_cases(machine: NativeSwitchMachine) -> int:
    count = 0
    for cpu in range(4):
        for other in range(4):
            if other == cpu:
                continue
            for priority in (1, 64, 127, 128, 223, 251, 252, 253):
                for inherited in (False, True):
                    machine.reset()
                    machine.activate(cpu)
                    affinity = (1 << cpu) | (1 << other)
                    owner = machine.make_thread(0, priority, 0 if inherited else affinity, process_affinity=affinity)
                    peer = machine.make_thread(1, priority, 1 << cpu)
                    remote = machine.make_thread(2, 254, 1 << other)
                    machine.set_running(cpu, owner)
                    machine.set_running(other, remote)
                    machine.enqueue(peer, cpu)
                    assert machine.switch(cpu) == peer
                    global_band = 128 <= priority <= 251
                    assert machine.read(owner + 0x9C) & 0xFFFF == (2 if global_band else 4)
                    assert (other, 2) in machine.signals
                    assert machine.switch(other, yielding=False) == owner
                    assert machine.read(owner + 0xC8) == other
                    assert machine.read(owner + 0x188) == 1
                    assert machine.read(remote + 0x188) == 1
                    count += 1
    return count


def cache_cases(machine: NativeSwitchMachine) -> dict[str, int]:
    counts = {'cached_current_preserved': 0, 'explicit_invalidation_rotates': 0}
    for cpu in range(4):
        for priority in (1, 127, 128, 251, 252, 254):
            machine.reset()
            machine.activate(cpu)
            owner = machine.make_thread(0, priority, 1 << cpu)
            peer = machine.make_thread(1, priority, 1 << cpu)
            machine.set_running(cpu, owner)
            machine.enqueue(peer, cpu)
            assert machine.switch(cpu, clear_cache=False) == owner
            assert machine.read(owner + 0x188) == 0
            counts['cached_current_preserved'] += 1
            assert machine.switch(cpu) == peer
            counts['explicit_invalidation_rotates'] += 1
    return counts


def late_arrival_cases(machine: NativeSwitchMachine) -> int:
    count = 0
    for cpu in range(4):
        for priority in (2, 64, 127, 128, 223, 251, 252, 253):
            for delta in (-1, 0, 1):
                for with_peer in (False, True):
                    machine.reset()
                    machine.activate(cpu)
                    owner = machine.make_thread(0, priority, 1 << cpu)
                    machine.set_running(cpu, owner)
                    expected = owner
                    if with_peer:
                        expected = machine.make_thread(1, priority, 1 << cpu)
                        machine.enqueue(expected, cpu)
                    late = machine.make_thread(2, priority + delta, 1 << cpu)

                    def arrive(m: NativeSwitchMachine) -> None:
                        assert m.walk(GLOBAL + cpu * 2176 + 32) == []
                        m.activate((cpu + 1) % 4)
                        m.enqueue(late, cpu, pending=True)
                        m.invoke(m.firmware.signal, cpu, 2)

                    machine.after_initial_drain = arrive
                    assert machine.switch(cpu) == expected
                    assert machine.walk(GLOBAL + cpu * 2176 + 32) == [late]
                    assert (cpu, 2) in machine.signals
                    chosen = machine.switch(cpu, yielding=False)
                    assert chosen == (late if delta < 0 else expected)
                    assert machine.walk(GLOBAL + cpu * 2176 + 32) == []
                    count += 1
    return count


def preselection_counterexamples(machine: NativeSwitchMachine) -> int:
    count = 0
    for cpu in range(4):
        for priority in (64, 128, 251, 252):
            machine.reset()
            machine.activate(cpu)
            owner = machine.make_thread(0, priority, 1 << cpu)
            peer = machine.make_thread(1, priority, 1 << cpu)
            late = machine.make_thread(2, priority - 1, 1 << cpu)
            machine.set_running(cpu, owner)
            machine.enqueue(peer, cpu)
            machine.invoke(CODE + machine.symbols['yield_select_equal'], owner)
            assert machine.read(GLOBAL + cpu * 2176 + 4) == peer
            assert machine.read(peer + 0x9C) & 0xFFFF == 1
            machine.enqueue(late, cpu, pending=True)
            assert machine.invoke(machine.native_entry, owner, 2, 0, 0) == late
            try:
                machine.assert_integrity()
            except AssertionError as error:
                assert error.args == ((hex(peer), []),), error.args
            else:
                raise AssertionError('The rejected preselection sequence did not reproduce orphaning')
            count += 1
    return count


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--object', required=True, type=Path)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    results = []
    for firmware in FIRMWARES:
        machine = NativeSwitchMachine(firmware, args.object)
        result = {'firmware': firmware.name, 'drain_cases': drain_cases(machine),
                  'migration_cases': migration_cases(machine), 'cache_cases': cache_cases(machine),
                  'late_arrival_cases': late_arrival_cases(machine),
                  'rejected_preselection_orphans': preselection_counterexamples(machine),
                  'native_drains': machine.native_drains, 'native_tail_calls': machine.native_tail_calls,
                  'native_pending_calls': machine.native_pending_calls, 'switch_invocations': machine.switches,
                  'forced_trylock_failures': machine.try_failures, 'status': 'PASS'}
        results.append(result)
    text = json.dumps({'scope': __doc__, 'results': results}, indent=2)
    print(text)
    if args.output:
        args.output.write_text(text + '\n')


if __name__ == '__main__':
    main()
