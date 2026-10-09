#!/usr/bin/env python3
"""Execute ordinary native switch paths after the experimental prefix checkpoint.

CPU identification, lock operations, time and remote-ready draining are synthetic.
Tracing, debug controls and user-event paths are disabled. Context restore is not run.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path

from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_R5, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC
from prefix_checks import PrefixMachine, CODE
from shadow_switch import build_shadow, SHADOW, SIZE
from selector_emulation import Candidate, Firmware, GLOBAL, TCBS, STACK, STOP


class SwitchMachine(PrefixMachine):
    def __init__(self, firmware: Firmware, object_path: Path, corrected: bool = True):
        super().__init__(firmware, object_path, delayed=True)
        self.corrected = corrected
        self.shadow_report = None
        self.native_bytes = bytes(self.uc.mem_read(self.native_entry, SIZE))
        if corrected:
            clone, self.shadow_report = build_shadow(self.native_bytes, self.native_entry,
                                                     CODE+self.symbols['yield_select_equal'], firmware.name)
            self.uc.mem_map(SHADOW, 0x2000)
            self.uc.mem_write(SHADOW, clone)
            self.execution_entry = SHADOW
            self.resume = SHADOW+self.resume-self.native_entry
            self.checkpoint = SHADOW+self.checkpoint-self.native_entry
            self.epilogue = SHADOW+self.epilogue-self.native_entry
        self.time_call = 0xBCEFE4 if firmware.name == '3.60' else 0x8102F070
        self.switch_snapshot = None
        self.body_active = False
        self.body_cases = 0
        self.ticks = 0

    def _on_code(self, uc, address: int, size: int, context) -> None:
        if self.prefix_active and address == self.checkpoint and not self.in_epilogue:
            self.switch_snapshot = uc.context_save()
        entry = getattr(self, 'execution_entry', (CODE+self.symbols['yield_switch_prefix']) & ~1)
        if self.body_active and address == entry+0x10:
            uc.reg_write(UC_ARM_REG_R5, 0x80000000 | self.cpu)
            uc.reg_write(UC_ARM_REG_PC, (address+size) | 1)
            return
        if self.body_active and address == self.drain:
            self._return(0)
            return
        if self.body_active and address == self.time_call:
            self.ticks += 100
            uc.reg_write(UC_ARM_REG_R1, 0)
            self._return(self.ticks)
            return
        super()._on_code(uc, address, size, context)

    def run(self, priority: int, candidates: list[Candidate], **kwargs) -> None:
        super().run(priority, candidates, **kwargs)
        scheduler = GLOBAL + self.cpu*2176
        selected = self.read(scheduler+4)
        owner_process = TCBS+0x200
        self.write(TCBS+24, owner_process)
        self.write(owner_process+84, 1 << self.cpu)
        self.write(TCBS+0xC0, 1 << self.cpu)
        self.write(TCBS+0xC4, self.cpu)
        self.write(TCBS+0xC8, self.cpu)
        self.write(TCBS+0x18C, 0xA5A5)
        self.write(TCBS+0x110, 0x13579BDF)
        for index in range(len(candidates)+1):
            address = TCBS+index*0x400
            self.write(address+0x68, address+0x68)
            self.write(address+0x6C, address+0x68)
        assert self.switch_snapshot is not None
        self.uc.context_restore(self.switch_snapshot)
        self.hit_stop = False
        self.callback_error = None
        self.body_active = True
        self.uc.emu_start(self.checkpoint | 1, STOP+2, count=100000)
        self.body_active = False
        if self.callback_error:
            raise self.callback_error
        assert self.hit_stop, 'Native switch did not return within its instruction budget'
        assert self.uc.reg_read(UC_ARM_REG_R0) == selected
        assert self.read(scheduler) == selected
        assert self.read(scheduler+4) == selected
        assert self.read(selected+0x9C) & 0xFFFF == 1
        assert self.read(TCBS+0x188) == int(selected != TCBS)
        assert self.read(TCBS+0x18C) == 0xA5A5
        assert self.read(TCBS+0x110) == 0x13579BDF
        assert not self.locked
        assert self.uc.reg_read(UC_ARM_REG_SP) == STACK+0xF000
        expected = {}
        for index, candidate in enumerate(candidates):
            node = TCBS+(index+1)*0x400
            if node != selected:
                expected.setdefault(candidate.priority, []).append(node)
        if selected != TCBS:
            if self.corrected:
                expected.setdefault(priority, []).append(TCBS)
            else:
                expected.setdefault(priority, []).insert(0, TCBS)
        for p in set(expected) | {priority} | {c.priority for c in candidates}:
            head = self.queue_head(p, self.cpu)
            actual = []
            node, previous = self.read(head), head
            while node != head:
                assert node not in actual and len(actual) <= len(candidates)+1
                assert self.read(node+4) == previous
                assert self.read(node+0x9C) & 0xFFFF == 2
                actual.append(node)
                previous, node = node, self.read(node)
            assert self.read(head+4) == previous
            assert actual == expected.get(p, []), (p, actual, expected)
            bitmap, bit = self.bitmap(p, self.cpu)
            assert bool(self.read(bitmap) & bit) == bool(actual)
        assert bytes(self.uc.mem_read(self.native_entry, SIZE)) == self.native_bytes
        self.body_cases += 1


    def next_yield(self) -> int:
        scheduler = GLOBAL+self.cpu*2176
        current = self.read(scheduler)
        assert self.read(scheduler+4) == current
        self.write(scheduler+4, 0)
        self.uc.reg_write(UC_ARM_REG_R0, current)
        self.uc.reg_write(UC_ARM_REG_R1, 2)
        self.uc.reg_write(UC_ARM_REG_R2, 0)
        self.uc.reg_write(UC_ARM_REG_R3, 0)
        self.uc.reg_write(UC_ARM_REG_SP, STACK+0xF000)
        self.uc.reg_write(UC_ARM_REG_LR, STOP | 1)
        self.hit_stop = False
        self.callback_error = None
        self.body_active = True
        entry = getattr(self, 'execution_entry', CODE+self.symbols['yield_switch_prefix'])
        self.uc.emu_start(entry | 1, STOP+2, count=100000)
        self.body_active = False
        if self.callback_error:
            raise self.callback_error
        assert self.hit_stop and not self.locked
        assert self.uc.reg_read(UC_ARM_REG_R0) == self.read(scheduler)
        return self.read(scheduler)


def fairness(firmware: Firmware, object_path: Path, corrected: bool) -> list[dict]:
    results = []
    for priority in (64, 128, 251, 252):
        for cpu in range(4):
            machine = SwitchMachine(firmware, object_path, corrected)
            machine.run(priority, [Candidate(priority), Candidate(priority)], cpu=cpu)
            for index in range(3):
                tcb = TCBS+index*0x400
                process = tcb+0x200
                machine.write(tcb+24, process)
                machine.write(tcb+0xC0, 1 << cpu)
                machine.write(process+84, 1 << cpu)
            sequence = [TCBS, machine.read(GLOBAL+cpu*2176)]
            sequence.extend(machine.next_yield() for _ in range(7))
            expected = [TCBS+((i % (3 if corrected else 2))*0x400) for i in range(9)]
            assert sequence == expected, (firmware.name, priority, cpu, corrected, sequence)
            results.append({'priority': priority, 'cpu': cpu,
                            'schedule': ''.join(chr(ord('A')+(t-TCBS)//0x400) for t in sequence)})
    return results


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--object', type=Path, required=True)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    firmware = [
        Firmware('3.60', Path('/Volumes/data/Downloads/vitadump 3.60 KERNEL/SceKernelThreadMgr.enriched.elf'), 0xBAA694, 0xA82000, 0xBCF0C4, 0xBCF124, 0xBCF154, 0xBCF0B4, 0xBAA148),
        Firmware('3.65', Path('.reverse-tmp/threadmgr-3.65-etype4.elf'), 0x8100A720, 0x81039000, 0x8102F150, 0x8102F1C0, 0x8102F1F0, 0x8102F140, 0x8100A1D4),
    ]
    results = []
    for fw in firmware:
        machine = SwitchMachine(fw, args.object)
        for cpu in range(4):
            for priority in [1, 2, 127, 128, 223, 224, 251, 252, 254]:
                machine.run(priority, [], cpu=cpu)
                machine.run(priority, [Candidate(priority), Candidate(priority)], cpu=cpu)
                if priority > 1:
                    machine.run(priority, [Candidate(priority), Candidate(priority-1)], cpu=cpu)
                if priority < 254:
                    machine.run(priority, [Candidate(priority+1)], cpu=cpu)
        results.append({'firmware': fw.name, 'native_switch_cases': machine.body_cases,
                        'executed_instructions': machine.instructions, 'status': 'PASS', 'shadow': machine.shadow_report,
                        'corrected_round_robin': fairness(fw, args.object, True),
                        'rejected_prefix_starvation': fairness(fw, args.object, False)})
    text = json.dumps({'scope': __doc__, 'results': results}, indent=2)
    print(text)
    if args.output:
        args.output.write_text(text+'\n')


if __name__ == '__main__':
    main()
