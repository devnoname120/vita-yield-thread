#!/usr/bin/env python3
"""Check an experimental scheduler prefix, not a complete kernel plugin."""
from __future__ import annotations

import argparse
import hashlib
import json
import struct
from pathlib import Path

from unicorn.arm_const import (
    UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
    UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7,
    UC_ARM_REG_R8, UC_ARM_REG_R9, UC_ARM_REG_R10, UC_ARM_REG_R11,
    UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC,
)
from selector_emulation import (
    Firmware, Candidate, SelectorMachine, GLOBAL, TCBS, PROXY, STACK, STOP, validate,
)

CODE = 0x20000000
SAVED = [UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7,
         UC_ARM_REG_R8, UC_ARM_REG_R9, UC_ARM_REG_R10, UC_ARM_REG_R11]
LAYOUT = {
    "3.60": (0xBAB32C, 0xBA16E4, 0xBAB358, 0xBAB360, 0xBAB5B0),
    "3.65": (0x8100B3B8, 0x810016E4, 0x8100B3E4, 0x8100B3EC, 0x8100B63C),
}


def read_object(path: Path) -> tuple[bytes, dict[str, int]]:
    raw = path.read_bytes()
    h = struct.unpack_from('<16sHHIIIIIHHHHHH', raw)
    if h[0][:7] != b'\x7fELF\x01\x01\x01' or h[2] != 40:
        raise ValueError('An ARM little-endian ELF32 object is required')
    sections = [struct.unpack_from('<10I', raw, h[6] + i*h[11]) for i in range(h[12])]
    names = sections[h[13]]
    strings = raw[names[4]:names[4]+names[5]]
    text_index = next(i for i, s in enumerate(sections)
                      if strings[s[0]:].split(b'\0', 1)[0] == b'.text')
    text = sections[text_index]
    for s in sections:
        if s[1] in (4, 9) and s[7] == text_index and s[5]:
            raise ValueError('Unresolved relocations in the executable test section')
    symbols = {}
    for s in sections:
        if s[1] != 2:
            continue
        string_section = sections[s[6]]
        table = raw[string_section[4]:string_section[4]+string_section[5]]
        for offset in range(s[4], s[4]+s[5], s[9]):
            name, value, _, _, _, index = struct.unpack_from('<IIIBBH', raw, offset)
            if index == text_index:
                symbols[table[name:].split(b'\0', 1)[0].decode()] = value
    return raw[text[4]:text[4]+text[5]], symbols


class PrefixMachine(SelectorMachine):
    def __init__(self, firmware: Firmware, object_path: Path | None, delayed: bool = False):
        super().__init__(firmware)
        self.native_entry, self.drain, self.resume, self.checkpoint, self.epilogue = LAYOUT[firmware.name]
        self.symbols: dict[str, int] = {}
        self.native_baseline = object_path is None
        if object_path:
            code, self.symbols = read_object(object_path)
            assert code[:0x28] == bytes(self.uc.mem_read(self.native_entry, 0x28)), 'Native prefix signature mismatch'
            self.uc.mem_map(CODE, 0x1000)
            self.uc.mem_write(CODE, code)
            bindings = CODE + self.symbols['yield_bindings']
            for i, value in enumerate([self.drain | 1, firmware.selector | 1, self.resume | 1, PROXY, firmware.cpu_id]):
                self.write(bindings + 4*i, value)
        self.delayed = delayed
        self.pending: tuple[int, int] | None = None
        self.events: list[str] = []
        self.prefix_active = False
        self.in_epilogue = False
        self.prefix_cases = 0
        self.delayed_arrivals = 0
        self.initial_saved: list[int] = []
        self.initial_priority = 0
        self.candidates: list[Candidate] = []

    def run(self, priority: int, candidates: list[Candidate], **kwargs) -> None:
        self.candidates = candidates
        self.initial_priority = priority
        super().run(priority, candidates, **kwargs)

    def _on_code(self, uc, address: int, size: int, context) -> None:
        if self.prefix_active:
            try:
                entry = getattr(self, 'execution_entry', self.native_entry if self.native_baseline else (CODE+self.symbols['yield_switch_prefix']) & ~1)
                if address == entry+0x10:
                    uc.reg_write(UC_ARM_REG_R5, 0x80000000 | self.cpu)
                    uc.reg_write(UC_ARM_REG_PC, (address+size) | 1)
                    return
                if address == self.drain:
                    self.events.append('drain')
                    if self.pending:
                        node, p = self.pending
                        head = self.queue_head(p, self.cpu)
                        tail = self.read(head+4)
                        self.write(node, head)
                        self.write(node+4, tail)
                        self.write(tail, node)
                        self.write(head+4, node)
                        bitmap, bit = self.bitmap(p, self.cpu)
                        self.write(bitmap, self.read(bitmap) | bit)
                        self.write(node+0x9C, 0x40000002)
                        self.pending = None
                        self.delayed_arrivals += 1
                    self._return(0)
                    return
                if address == self.firmware.selector:
                    assert self.events == ['drain'], self.events
                    self.events.append('select')
                if address == self.checkpoint and not self.in_epilogue:
                    assert self.events == ['drain', 'select'], self.events
                    sp = uc.reg_read(UC_ARM_REG_SP)
                    assert sp == STACK + 0xF000 - 0x58, hex(sp)
                    assert sp % 8 == 0
                    assert self.read(sp+0x1C) == STOP | 1
                    assert self.read(sp+0x20) == 0x12345678
                    assert self.read(sp+0x24) == 0x87654321
                    assert [self.read(sp+0x34+4*i) for i in range(8)] == self.initial_saved
                    assert self.read(sp+0x54) == STOP | 1
                    assert uc.reg_read(UC_ARM_REG_R5) & 3 == self.cpu
                    assert uc.reg_read(UC_ARM_REG_R6) == GLOBAL+self.cpu*2176
                    assert uc.reg_read(UC_ARM_REG_R9) == 2
                    assert uc.reg_read(UC_ARM_REG_R11) == self.initial_priority
                    next_tcb = self.read(GLOBAL+self.cpu*2176+4)
                    assert not PROXY <= next_tcb < PROXY+4*0xC0, hex(next_tcb)
                    assert uc.reg_read(UC_ARM_REG_R3) == next_tcb
                    assert not self.locked
                    self.hit_stop = True
                    uc.emu_stop()
                    return
            except Exception as error:
                self.callback_error = error
                uc.emu_stop()
                return
        super()._on_code(uc, address, size, context)

    def execute_selection(self, argument: int, yielding: bool) -> None:
        if not yielding:
            super().execute_selection(argument, yielding)
            return
        self.events.clear()
        self.pending = None
        if self.delayed and self.candidates:
            index = len(self.candidates)-1
            p = self.candidates[index].priority
            node = TCBS + (index+1)*0x400
            previous, following = self.read(node+4), self.read(node)
            self.write(previous, following)
            self.write(following+4, previous)
            head = self.queue_head(p, self.cpu)
            if self.read(head) == head:
                bitmap, bit = self.bitmap(p, self.cpu)
                self.write(bitmap, self.read(bitmap) & ~bit)
            self.write(node+0x9C, 0x40000004)
            self.pending = node, p
        self.initial_saved = [0x51510000+i for i in range(8)]
        for register, value in zip(SAVED, self.initial_saved):
            self.uc.reg_write(register, value)
        self.uc.reg_write(UC_ARM_REG_R0, TCBS)
        self.uc.reg_write(UC_ARM_REG_R1, 2)
        self.uc.reg_write(UC_ARM_REG_R2, 0x12345678)
        self.uc.reg_write(UC_ARM_REG_R3, 0x87654321)
        self.prefix_active = True
        self.in_epilogue = False
        entry = getattr(self, 'execution_entry', self.native_entry if self.native_baseline else CODE+self.symbols['yield_switch_prefix'])
        self.uc.emu_start(entry | 1, STOP+2, count=100000)
        if self.callback_error:
            raise self.callback_error
        assert self.hit_stop, 'Native continuation was not reached'
        self.in_epilogue = True
        self.hit_stop = False
        self.uc.emu_start(self.epilogue | 1, STOP+2, count=100)
        assert self.hit_stop, 'Native epilogue did not return'
        assert self.uc.reg_read(UC_ARM_REG_SP) == STACK+0xF000
        assert [self.uc.reg_read(r) for r in SAVED] == self.initial_saved
        self.prefix_active = False
        self.prefix_cases += 1


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--object', type=Path)
    parser.add_argument('--native-baseline', action='store_true')
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    if not args.native_baseline and not args.object:
        parser.error('--object is required unless checking the rejected native baseline')
    firmware = [
        Firmware('3.60', Path('/Volumes/data/Downloads/vitadump 3.60 KERNEL/SceKernelThreadMgr.enriched.elf'), 0xBAA694, 0xA82000, 0xBCF0C4, 0xBCF124, 0xBCF154, 0xBCF0B4, 0xBAA148),
        Firmware('3.65', Path('.reverse-tmp/threadmgr-3.65-etype4.elf'), 0x8100A720, 0x81039000, 0x8102F150, 0x8102F1C0, 0x8102F1F0, 0x8102F140, 0x8100A1D4),
    ]
    results = []
    for fw in firmware:
        for delayed in (False, True):
            machine = PrefixMachine(fw, None if args.native_baseline else args.object, delayed)
            result = validate(fw, machine)
            result.update(prefix_cases=machine.prefix_cases, delayed_drain=delayed,
                          injected_arrivals=machine.delayed_arrivals)
            results.append(result)
    data = {'interpretation': 'Selector/frame checks only. Prefix-only yield is REJECTED: native head requeue starves a third peer; see switch-body-results.json.', 'scope': 'Compiled prefix, native selector/removal and epilogue; CPU ID and drain stubbed, native switch body not executed',
            'object_sha256': hashlib.sha256(args.object.read_bytes()).hexdigest() if args.object else None,
            'results': results}
    text = json.dumps(data, indent=2)
    print(text)
    if args.output:
        args.output.write_text(text+'\n')


if __name__ == '__main__':
    main()
