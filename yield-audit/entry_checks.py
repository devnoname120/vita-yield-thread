#!/usr/bin/env python3
"""Compiled entry and native switch tests; context transfer is initially modeled.

A modeled save/restore validates the wrapper ABI, not MMU, VFP, IRQ delivery,
or the native exception-return implementation. No device is modified.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path

from unicorn.arm_const import (
    UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
    UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7,
    UC_ARM_REG_R8, UC_ARM_REG_R9, UC_ARM_REG_R10, UC_ARM_REG_R11,
    UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_CPSR,
)
from native_edge_checks import NativeSwitchMachine, FIRMWARES, tcb
from prefix_checks import read_object
from selector_emulation import GLOBAL, VECTORS, STACK, STOP
from shadow_switch import SHADOW, SIZE

ENTRY = 0x20004000
BINDINGS = 0x10038000
CONTEXTS = 0x30000000
THREAD_STACKS = 0x30010000
SAVE = STOP + 0x100
RESTORE = STOP + 0x200
PRESERVED = [UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7,
             UC_ARM_REG_R8, UC_ARM_REG_R9, UC_ARM_REG_R10, UC_ARM_REG_R11]


class EntryMachine(NativeSwitchMachine):
    def __init__(self, firmware, prefix: Path, entry_object: Path):
        super().__init__(firmware, prefix)
        code, symbols = read_object(entry_object)
        self.entry_code = code
        self.entry_symbols = symbols
        self.uc.mem_map(ENTRY, 0x2000)
        self.uc.mem_write(ENTRY, code)
        self.uc.mem_map(CONTEXTS, 0x30000)
        self.saved = {}
        self.save_calls = 0
        self.restore_calls = 0
        self.restored_thread = None
        self.entry_live = False
        self.stop_on_foreign_restore = False
        self.active_origin = None
        self.original_stack = 0
        self.original_registers = []
        self.original_control = 0
        self.entry_result = None
        self.switch_entry_checks = 0

    def _on_code(self, uc, address, size, context):
        try:
            if self.entry_live and address == SAVE:
                assert uc.reg_read(UC_ARM_REG_CPSR) & 0x80
                assert uc.reg_read(UC_ARM_REG_SP) % 8 == 0
                ptr = uc.reg_read(UC_ARM_REG_R0)
                current = self.read(GLOBAL + self.cpu * 2176)
                assert ptr == self.read(current + 12)
                assert uc.reg_read(UC_ARM_REG_R1) == self.read(current + 16)
                assert uc.reg_read(UC_ARM_REG_SP) >= THREAD_STACKS
                self.saved[ptr] = {
                    'registers': [uc.reg_read(r) for r in PRESERVED],
                    'sp': uc.reg_read(UC_ARM_REG_SP),
                    'pc': uc.reg_read(UC_ARM_REG_LR),
                    'cpsr': uc.reg_read(UC_ARM_REG_CPSR) | 0x20,
                    'syscall_state': uc.cpr_read(15, 0, 13, 0, 3, 0, False),
                }
                assert self.saved[ptr]['pc'] & 1
                self.save_calls += 1
                self._return(0)
                return
            if self.entry_live and address == SHADOW:
                scheduler = GLOBAL + self.cpu * 2176
                assert uc.reg_read(UC_ARM_REG_SP) == self.read(scheduler + 0x48)
                assert self.read(scheduler + 4) == 0
                assert uc.reg_read(UC_ARM_REG_R0) == self.read(scheduler)
                assert uc.reg_read(UC_ARM_REG_R1) == 2
                assert uc.reg_read(UC_ARM_REG_R2) == self.read(scheduler + 0x18)
                assert uc.reg_read(UC_ARM_REG_R3) == self.read(scheduler + 0x1C)
                assert uc.reg_read(UC_ARM_REG_CPSR) & 0x80
                assert not self.locked
                self.switch_entry_checks += 1
            if self.entry_live and address == RESTORE:
                scheduler = GLOBAL + self.cpu * 2176
                selected = self.read(scheduler)
                ptr = uc.reg_read(UC_ARM_REG_R0)
                assert ptr == self.read(selected + 12)
                assert uc.reg_read(UC_ARM_REG_R1) == 0
                assert uc.reg_read(UC_ARM_REG_R2) == self.read(selected + 16)
                assert uc.reg_read(UC_ARM_REG_SP) == self.read(scheduler + 0x48)
                assert uc.reg_read(UC_ARM_REG_CPSR) & 0x80
                assert not self.locked
                self.restore_calls += 1
                self.restored_thread = selected
                if self.stop_on_foreign_restore and selected != self.active_origin:
                    uc.emu_stop()
                    return
                self.restore_saved(ptr)
                return
        except Exception as error:
            self.callback_error = error
            uc.emu_stop()
            return
        super()._on_code(uc, address, size, context)

    def restore_saved(self, ptr):
        saved = self.saved[ptr]
        for register, value in zip(PRESERVED, saved['registers']):
            self.uc.reg_write(register, value)
        self.uc.reg_write(UC_ARM_REG_CPSR, saved['cpsr'])
        self.uc.reg_write(UC_ARM_REG_SP, saved['sp'])
        self.uc.cpr_write(15, 0, 13, 0, 3, 0, False, saved['syscall_state'])
        self.uc.reg_write(UC_ARM_REG_R0, 1)
        self.uc.reg_write(UC_ARM_REG_PC, saved['pc'])

    def prepare(self, priority=128, cpu=0, peers=0):
        self.reset()
        self.saved.clear()
        self.uc.mem_write(CONTEXTS, bytes(0x30000))
        self.save_calls = self.restore_calls = self.switch_entry_checks = 0
        self.restored_thread = None
        self.stop_on_foreign_restore = False
        for offset, value in ((0, 1), (4, 1), (8, SAVE), (12, SHADOW | 1), (16, RESTORE)):
            self.write(BINDINGS + offset, value)
        for core in range(4):
            self.write(GLOBAL + core * 2176 + 0x48, STACK + 0xE000 - core * 0x2000)
        self.activate(cpu)
        for index in range(peers + 1):
            node = self.make_thread(index, priority, 1 << cpu)
            self.write(node + 12, CONTEXTS + 0x400 * index)
            if index:
                self.enqueue(node, cpu)
        self.set_running(cpu, tcb(0))
        self.activate(cpu)
        self.uc.reg_write(UC_ARM_REG_CPSR, 0x3F)

    def start(self, bindings=BINDINGS):
        self.active_origin = self.read(GLOBAL + self.cpu * 2176)
        index = (self.active_origin - tcb(0)) // 0x400
        self.original_stack = THREAD_STACKS + 0x1F00 + index * 0x2000
        self.original_registers = [0x51510000 + i for i in range(8)]
        self.original_control = self.uc.reg_read(UC_ARM_REG_CPSR) & 0xFF
        for r, value in zip(PRESERVED, self.original_registers):
            self.uc.reg_write(r, value)
        self.uc.reg_write(UC_ARM_REG_SP, self.original_stack)
        self.uc.reg_write(UC_ARM_REG_LR, STOP | 1)
        self.uc.reg_write(UC_ARM_REG_R0, bindings)
        self.hit_stop = False
        self.callback_error = None
        self.entry_live = True
        self.execute(ENTRY + self.entry_symbols['yield_enter_checked'])

    def execute(self, pc):
        self.uc.emu_start(pc, STOP + 4, count=200000)
        if self.callback_error:
            raise self.callback_error
        if self.hit_stop:
            self.entry_result = self.uc.reg_read(UC_ARM_REG_R0)
            assert self.uc.reg_read(UC_ARM_REG_SP) == self.original_stack
            assert [self.uc.reg_read(r) for r in PRESERVED] == self.original_registers
            assert self.uc.reg_read(UC_ARM_REG_CPSR) & 0xFF == self.original_control
        else:
            assert self.stop_on_foreign_restore and self.restored_thread != self.active_origin

    def capture_frame(self):
        return (self.active_origin, self.original_stack, list(self.original_registers), self.original_control)

    def resume_frame(self, frame):
        self.active_origin, self.original_stack, self.original_registers, self.original_control = frame
        assert self.read(GLOBAL + self.cpu * 2176) == self.active_origin
        ptr = self.read(self.active_origin + 12)
        self.stop_on_foreign_restore = False
        self.hit_stop = False
        self.callback_error = None
        self.entry_live = True
        self.restore_saved(ptr)
        self.execute(self.saved[ptr]['pc'])
        assert self.hit_stop and self.entry_result == 0


def rejection_checks(machine):
    scenarios = [
        ('not_ready', lambda m: m.write(BINDINGS, 0), -1),
        ('bad_ready', lambda m: m.write(BINDINGS, 2), -1),
        ('bad_version', lambda m: m.write(BINDINGS + 4, 2), -5),
        ('missing_save', lambda m: m.write(BINDINGS + 8, 0), -5),
        ('null_thumb_save', lambda m: m.write(BINDINGS + 8, 1), -5),
        ('missing_switch', lambda m: m.write(BINDINGS + 12, 0), -5),
        ('arm_switch', lambda m: m.write(BINDINGS + 12, SHADOW), -5),
        ('missing_restore', lambda m: m.write(BINDINGS + 16, 0), -5),
        ('null_thumb_restore', lambda m: m.write(BINDINGS + 16, 1), -5),
        ('bad_arm_save', lambda m: m.write(BINDINGS + 8, SAVE + 2), -5),
        ('bad_arm_restore', lambda m: m.write(BINDINGS + 16, RESTORE + 2), -5),
        ('masked_irq', lambda m: m.uc.reg_write(UC_ARM_REG_CPSR, 0xBF), -2),
        ('svc_mode', lambda m: m.uc.reg_write(UC_ARM_REG_CPSR, 0x33), -2),
        ('missing_tcb', lambda m: m.uc.cpr_write(15, 0, 13, 0, 4, 0, False, 0), -2),
        ('mismatched_tcb', lambda m: m.uc.cpr_write(15, 0, 13, 0, 4, 0, False, tcb(1)), -2),
        ('dispatch_disabled', lambda m: m.write(GLOBAL + m.cpu * 2176 + 8, 1), -2),
        ('scheduler_guard', lambda m: m.write(GLOBAL + m.cpu * 2176 + 0x4C, 1), -2),
        ('not_running', lambda m: m.write(tcb(0) + 0x9C, 0x40000002), -2),
        ('zero_priority', lambda m: m.write(tcb(0) + 0xB8, 0), -3),
        ('idle_priority', lambda m: m.write(tcb(0) + 0xB8, 255), -3),
        ('negative_priority', lambda m: m.write(tcb(0) + 0xB8, 0xFFFFFFFF), -3),
        ('foreign_selection', lambda m: m.write(GLOBAL + m.cpu * 2176 + 4, tcb(1)), -4),
        ('missing_context', lambda m: m.write(tcb(0) + 12, 0), -2),
        ('unaligned_context', lambda m: m.write(tcb(0) + 12, CONTEXTS + 2), -2),
        ('null_tagged_fp_context', lambda m: m.write(tcb(0) + 16, 1), -2),
        ('missing_scheduler_stack', lambda m: m.write(GLOBAL + m.cpu * 2176 + 0x48, 0), -2),
        ('unaligned_scheduler_stack', lambda m: m.write(GLOBAL + m.cpu * 2176 + 0x48, STACK + 4), -2),
    ]
    total = 0
    for cpu in range(4):
        for name, mutate, error in scenarios:
            machine.prepare(cpu=cpu)
            mutate(machine)
            before = bytes(machine.uc.mem_read(GLOBAL, 0x40000))
            machine.start()
            assert machine.hit_stop and machine.entry_result == error & 0xFFFFFFFF, (name, machine.entry_result)
            assert machine.save_calls == machine.restore_calls == machine.switch_entry_checks == 0, name
            assert bytes(machine.uc.mem_read(GLOBAL, 0x40000)) == before, name
            total += 1
        for pointer in (0, BINDINGS + 1):
            machine.prepare(cpu=cpu)
            before = bytes(machine.uc.mem_read(GLOBAL, 0x40000))
            machine.start(pointer)
            assert machine.entry_result == (-5 & 0xFFFFFFFF)
            assert bytes(machine.uc.mem_read(GLOBAL, 0x40000)) == before
            total += 1
    return total


def success_checks(machine):
    total = 0
    for cpu in range(4):
        for priority in (1, 2, 127, 128, 223, 224, 251, 252, 254):
            for cached in (False, True):
                machine.prepare(priority, cpu)
                if not cached:
                    machine.write(GLOBAL + cpu * 2176 + 4, 0)
                machine.uc.cpr_write(15, 0, 13, 0, 3, 0, False, 0xAABBCCDD)
                machine.start()
                assert machine.hit_stop and machine.entry_result == 0, 'Checked entry did not complete a no-peer yield'
                assert machine.save_calls == machine.restore_calls == machine.switch_entry_checks == 1
                assert machine.uc.cpr_read(15, 0, 13, 0, 3, 0, False) == 0xAABBCCDD
                machine.assert_integrity()
                assert bytes(machine.uc.mem_read(machine.native_entry, SIZE)) == machine.native_bytes
                total += 1
    return total


def rotation_checks(machine):
    results = []
    for cpu in range(4):
        for priority in (64, 128, 251, 252):
            machine.prepare(priority, cpu, peers=2)
            frames = {}
            sequence = [tcb(0)]
            returns = 0
            for _ in range(8):
                current = machine.read(GLOBAL + cpu * 2176)
                if current in frames:
                    machine.resume_frame(frames.pop(current))
                    returns += 1
                else:
                    machine.uc.reg_write(UC_ARM_REG_CPSR, 0x3F)
                machine.uc.cpr_write(15, 0, 13, 0, 3, 0, False, 0xCAFE0000 + current)
                machine.stop_on_foreign_restore = True
                machine.start()
                assert not machine.hit_stop
                frames[current] = machine.capture_frame()
                sequence.append(machine.restored_thread)
                machine.assert_integrity()
            expected = [tcb(i % 3) for i in range(9)]
            assert sequence == expected, (machine.firmware.name, cpu, priority, sequence)
            assert returns == 5
            results.append({'cpu': cpu, 'priority': priority, 'schedule': 'ABCABCABC',
                            'resumed_calls': returns, 'suspended_calls': len(frames)})
    return results


def migration_checks(machine):
    total = 0
    for source in range(4):
        for destination in range(4):
            if source == destination:
                continue
            for priority in (64, 128, 251, 252):
                for inherited in (False, True):
                    machine.prepare(priority, source, peers=1)
                    mask = (1 << source) | (1 << destination)
                    machine.write(tcb(0) + 0xC0, 0 if inherited else mask)
                    machine.write(tcb(0) + 0x200 + 84, mask)
                    remote = machine.make_thread(2, 254, 1 << destination)
                    machine.write(remote + 12, CONTEXTS + 0x800)
                    machine.set_running(destination, remote)
                    machine.uc.cpr_write(15, 0, 13, 0, 3, 0, False, 0xCAB01234)
                    machine.stop_on_foreign_restore = True
                    machine.start()
                    frame = machine.capture_frame()
                    assert machine.restored_thread == tcb(1)
                    machine.entry_live = False
                    assert machine.switch(destination, yielding=False) == tcb(0)
                    before = bytes(machine.uc.mem_read(GLOBAL + source * 2176, 2176))
                    machine.uc.cpr_write(15, 0, 13, 0, 3, 0, False, 0xDEADC0DE)
                    machine.resume_frame(frame)
                    assert machine.uc.cpr_read(15, 0, 13, 0, 3, 0, False) == 0xCAB01234
                    assert bytes(machine.uc.mem_read(GLOBAL + source * 2176, 2176)) == before
                    machine.assert_integrity()
                    total += 1
    return total


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--prefix', type=Path, required=True)
    parser.add_argument('--entry', type=Path, required=True)
    parser.add_argument('--output', type=Path)
    parser.add_argument('--success-only', action='store_true')
    args = parser.parse_args()
    results = []
    for fw in FIRMWARES:
        machine = EntryMachine(fw, args.prefix, args.entry)
        successes = success_checks(machine)
        rejections = 0 if args.success_only else rejection_checks(machine)
        results.append({'firmware': fw.name, 'no_peer_cases': successes,
                        'rejection_cases': rejections,
                        'rotation_cases': [] if args.success_only else rotation_checks(machine),
                        'migration_resumptions': 0 if args.success_only else migration_checks(machine),
                        'status': 'PASS'})
    text = json.dumps({'scope': __doc__, 'results': results}, indent=2)
    print(text)
    if args.output:
        args.output.write_text(text + '\n')


if __name__ == '__main__':
    main()
