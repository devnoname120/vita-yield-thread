#!/usr/bin/env python3
"""Run native 3.60/3.65 context-save/restore instructions through exception return.

PMU/debug coprocessor state, CPU identity, time and locks are modeled. The MMU
is disabled, and there is no hardware interrupt delivery or simultaneous SMP.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import struct
from pathlib import Path

from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM
import unicorn.arm_const as arm
from entry_checks import (EntryMachine, BINDINGS, CONTEXTS, PRESERVED, THREAD_STACKS,
                          success_checks, rotation_checks, migration_checks)
from native_edge_checks import FIRMWARES, tcb
from selector_emulation import GLOBAL, VECTORS, STACK, STOP
from generate_runtime_profiles import SOURCES, read_image, profile_metadata, set_immediate

NATIVE_SAVE = 0xA34918
NATIVE_RESTORE = 0xA34A84
INTRMGR = Path('/Volumes/data/Downloads/vitadump 3.60 KERNEL/SceKernelIntrMgr.enriched.elf')


class NativeContextMachine(EntryMachine):
    def __init__(self, prefix, entry, fp_mode='none', firmware=FIRMWARES[0]):
        super().__init__(firmware, prefix, entry)
        self.fp_mode = fp_mode
        self.expected_fp = {}
        spec = next(s for s in SOURCES if s['name'] == 'intr' + firmware.name.replace('.', ''))
        image = read_image(Path(spec['path']))
        metadata = profile_metadata(spec)
        self.intrmgr_sha256 = image['sha256']
        bases = (0x28000000, 0x28010000)
        text = bytearray(image['text']['bytes'])
        for region in metadata['regions']:
            for pair in region['pairs']:
                target = bases[pair['segment']] + pair['target']
                set_immediate(text, region['offset'] + pair['low'], target & 0xFFFF, pair['encoding'])
                set_immediate(text, region['offset'] + pair['high'], target >> 16, pair['encoding'])
        for key, address in zip(('text', 'data'), bases):
            memory_size = image[key]['size']
            for page in range(address, (address + memory_size + 0xFFF) & ~0xFFF, 0x1000):
                assert not any(start <= page <= end for start, end, _ in self.uc.mem_regions())
                self.uc.mem_map(page, 0x1000)
            self.uc.mem_write(address, bytes(text) if key == 'text' else image[key]['bytes'])
        self.native_save = bases[0] + spec['save']
        self.native_restore = bases[0] + spec['restore']
        self.restore_end = bases[0] + 0xDDC
        self.exception_return = bases[0] + 0xD98
        self.intr_global = bases[1] + 0x842D0
        self.modeled_coprocessors = {}
        self.coprocessor_values = {}
        self.native_save_instructions = 0
        self.native_restore_instructions = 0
        self.exception_returns = 0
        decoder = Cs(CS_ARCH_ARM, CS_MODE_ARM)
        for insn in decoder.disasm(bytes(self.uc.mem_read(self.native_save, self.restore_end-self.native_save)), self.native_save):
            if insn.mnemonic not in ('mrc', 'mcr'):
                continue
            parts = re.fullmatch(r'p(\d+), #(\d+), (\w+), c(\d+), c(\d+), #(\d+)', insn.op_str)
            if not parts:
                raise AssertionError(f'Unexpected coprocessor operand syntax: {insn.op_str}')
            cp, op1, reg, crn, crm, op2 = parts.groups()
            cp, op1, crn, crm, op2 = map(int, (cp, op1, crn, crm, op2))
            if cp == 14 or crn == 9 or (crn, crm, op1, op2) == (7, 4, 0, 0):
                register = getattr(arm, 'UC_ARM_REG_' + reg.upper())
                self.modeled_coprocessors[insn.address] = (insn.mnemonic, register, (cp, op1, crn, crm, op2))

    def _on_code(self, uc, address, size, context):
        try:
            if self.entry_live and address == self.native_save:
                current = self.read(GLOBAL + self.cpu * 2176)
                assert uc.reg_read(arm.UC_ARM_REG_R0) == self.read(current + 12)
                assert uc.reg_read(arm.UC_ARM_REG_R1) == self.read(current + 16)
                assert uc.reg_read(arm.UC_ARM_REG_SP) >= THREAD_STACKS
                assert uc.reg_read(arm.UC_ARM_REG_SP) % 8 == 0
                assert uc.reg_read(arm.UC_ARM_REG_CPSR) & 0x80
                self.save_calls += 1
            if self.entry_live and address == self.native_restore:
                selected = self.read(GLOBAL + self.cpu * 2176)
                assert uc.reg_read(arm.UC_ARM_REG_R0) == self.read(selected + 12)
                assert uc.reg_read(arm.UC_ARM_REG_R1) == 0
                assert uc.reg_read(arm.UC_ARM_REG_R2) == self.read(selected + 16)
                assert uc.reg_read(arm.UC_ARM_REG_SP) == self.read(GLOBAL + self.cpu * 2176 + 0x48)
                assert not self.locked
                self.restored_thread = selected
                self.restore_calls += 1
                if self.stop_on_foreign_restore and selected != self.active_origin:
                    uc.emu_stop()
                    return
            if self.native_save <= address < self.native_restore:
                self.native_save_instructions += 1
            elif self.native_restore <= address < self.restore_end:
                self.native_restore_instructions += 1
            if address == self.exception_return:
                self.exception_returns += 1
            if address in self.modeled_coprocessors:
                mnemonic, register, key = self.modeled_coprocessors[address]
                if mnemonic == 'mrc':
                    uc.reg_write(register, self.coprocessor_values.get(key, 0))
                else:
                    self.coprocessor_values[key] = uc.reg_read(register)
                uc.reg_write(arm.UC_ARM_REG_PC, address + 4)
                return
        except Exception as error:
            self.callback_error = error
            uc.emu_stop()
            return
        super()._on_code(uc, address, size, context)

    def prepare(self, priority=128, cpu=0, peers=0):
        super().prepare(priority, cpu, peers)
        self.expected_fp.clear()
        self.write(BINDINGS + 8, self.native_save)
        self.write(BINDINGS + 16, self.native_restore)
        self.write(self.intr_global, GLOBAL + 0x18000)
        self.write(VECTORS + 0x24, GLOBAL + 0x19000)
        self.uc.reg_write(arm.UC_ARM_REG_CPSR, 0x92)
        self.uc.reg_write(arm.UC_ARM_REG_SP, CONTEXTS + 0x2F000 - cpu * 0x1000)
        self.uc.reg_write(arm.UC_ARM_REG_CPSR, 0x3F)
        self.uc.cpr_write(15, 0, 1, 0, 2, 0, False, 0xF00000)
        self.uc.reg_write(arm.UC_ARM_REG_FPEXC, 0x40000000)

    def start(self, bindings=BINDINGS):
        current = self.read(GLOBAL + self.cpu * 2176)
        if self.fp_mode != 'none':
            pointer = self.read(current + 12) + 0x100
            self.write(current + 16, pointer | int(self.fp_mode == 'tagged'))
            values = [0x1234567800000000 + (current << 8) + i for i in range(8)]
            self.expected_fp[current] = values
            self.uc.cpr_write(15, 0, 1, 0, 2, 0, False, 0xF00000)
            self.uc.reg_write(arm.UC_ARM_REG_FPEXC, 0x40000000)
            self.uc.reg_write(arm.UC_ARM_REG_FPSCR, 0x00800005)
            for i, value in enumerate(values, 8):
                self.uc.reg_write(getattr(arm, f'UC_ARM_REG_D{i}'), value)
        super().start(bindings)

    def execute(self, pc):
        super().execute(pc)
        if self.hit_stop and self.entry_result == 0 and self.fp_mode != 'none':
            actual = [self.uc.reg_read(getattr(arm, f'UC_ARM_REG_D{i}')) for i in range(8, 16)]
            assert actual == self.expected_fp[self.active_origin], 'Native restore lost preserved VFP registers'
            assert self.uc.reg_read(arm.UC_ARM_REG_FPSCR) == 0x00800005
            assert self.uc.reg_read(arm.UC_ARM_REG_FPEXC) == 0x40000000

    def resume_frame(self, frame):
        self.active_origin, self.original_stack, self.original_registers, self.original_control = frame
        assert self.read(GLOBAL + self.cpu * 2176) == self.active_origin
        self.stop_on_foreign_restore = False
        self.hit_stop = False
        self.callback_error = None
        self.entry_live = True
        self.uc.reg_write(arm.UC_ARM_REG_CPSR, 0x92)
        self.uc.reg_write(arm.UC_ARM_REG_SP, CONTEXTS + 0x2F000 - self.cpu * 0x1000)
        self.uc.reg_write(arm.UC_ARM_REG_CPSR, 0x9F)
        self.uc.reg_write(arm.UC_ARM_REG_SP, self.read(GLOBAL + self.cpu * 2176 + 0x48))
        self.uc.reg_write(arm.UC_ARM_REG_R0, self.read(self.active_origin + 12))
        self.uc.reg_write(arm.UC_ARM_REG_R1, 0)
        self.uc.reg_write(arm.UC_ARM_REG_R2, self.read(self.active_origin + 16))
        self.execute(self.native_restore)
        assert self.hit_stop and self.entry_result == 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--prefix', type=Path, required=True)
    parser.add_argument('--entry', type=Path, required=True)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    results = []
    for firmware in FIRMWARES:
        for fp_mode in ('none', 'full', 'tagged'):
            machine = NativeContextMachine(args.prefix, args.entry, fp_mode, firmware)
            successes = success_checks(machine)
            rotations = rotation_checks(machine)
            migrations = migration_checks(machine)
            assert machine.exception_returns == successes + sum(x['resumed_calls'] for x in rotations) + migrations
            results.append({'firmware': firmware.name, 'intrmgr_sha256': machine.intrmgr_sha256,
                            'fp_context': fp_mode, 'no_peer_calls': successes,
                            'rotation_traces': len(rotations), 'migrated_resumptions': migrations,
                            'native_save_instructions': machine.native_save_instructions,
                            'native_restore_instructions': machine.native_restore_instructions,
                            'exception_returns': machine.exception_returns, 'status': 'PASS'})
    result = {'scope': __doc__, 'results': results}
    text = json.dumps(result, indent=2)
    print(text)
    if args.output:
        args.output.write_text(text + '\n')


if __name__ == '__main__':
    main()
