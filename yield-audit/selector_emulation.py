#!/usr/bin/env python3
"""Execute the firmware selector and queue-removal code with a synthetic CPU.

Only CPU ID, spinlocks, and scheduler signalling are stubbed. This is not an
emulation of the complete kernel or evidence of hardware race freedom.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import struct
from dataclasses import dataclass
from pathlib import Path

from unicorn import Uc, UcError, UC_ARCH_ARM, UC_MODE_THUMB, UC_HOOK_CODE
from unicorn.arm_const import (
    UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_SP, UC_ARM_REG_LR,
    UC_ARM_REG_PC, UC_ARM_REG_CPSR, UC_CPU_ARM_CORTEX_A9,
)

GLOBAL = 0x10000000
VECTORS = 0x10010000
TCBS = 0x10020000
PROXY = 0x10030000
STACK = 0x10040000
STOP = 0x40000000
SIGNATURE = bytes.fromhex(
    "2d e9 f0 4f 8b b0 05 90 24 f0 12 ed 03 90 1c ee "
    "10 3f db 6a 05 9a 02 93 00 2a 00 f0 27 81 d2 f8"
)


@dataclass(frozen=True)
class Firmware:
    name: str
    path: Path
    selector: int
    global_pointer: int
    cpu_id: int
    lock: int
    unlock: int
    trylock: int
    signal: int


@dataclass(frozen=True)
class Candidate:
    priority: int
    affinity: int = 15
    process_affinity: int = 15


class SelectorMachine:
    def __init__(self, firmware: Firmware) -> None:
        self.firmware = firmware
        self.uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        self.uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_A9)
        raw = firmware.path.read_bytes()
        self.sha256 = hashlib.sha256(raw).hexdigest()
        header = struct.unpack_from("<16sHHIIIIIHHHHHH", raw)
        if header[0][:7] != b"\x7fELF\x01\x01\x01":
            raise ValueError("Expected a little-endian ELF32 file")
        for index in range(header[10]):
            p = struct.unpack_from("<IIIIIIII", raw, header[5] + index * header[9])
            kind, offset, address, _, file_size, memory_size, flags, _ = p
            if kind != 1 or not memory_size:
                continue
            base = address & ~0xFFF
            length = ((address - base + memory_size + 0xFFF) // 0x1000) * 0x1000
            self.uc.mem_map(base, length)
            if flags & 1:
                self.uc.mem_write(address, raw[offset:offset + file_size])
        actual = bytes(self.uc.mem_read(firmware.selector, len(SIGNATURE)))
        if actual != SIGNATURE:
            raise ValueError(f"{firmware.name}: selector bytes do not match IDA evidence")
        self.uc.mem_map(GLOBAL, 0x50000)
        self.uc.mem_map(STOP, 0x1000)
        self.uc.cpr_write(15, 0, 12, 0, 0, 0, False, VECTORS)
        self.uc.cpr_write(15, 0, 12, 0, 0, 1, False, VECTORS)
        self.uc.hook_add(UC_HOOK_CODE, self._on_code)
        self.calls = 0
        self.instructions = 0
        self.failures_left = 0
        self.locked: set[int] = set()
        self.signals: list[tuple[int, int]] = []
        self.cpu = 0
        self.hit_stop = False
        self.callback_error: Exception | None = None
        self.try_failures = 0

    def write(self, address: int, value: int) -> None:
        self.uc.mem_write(address, struct.pack("<I", value & 0xFFFFFFFF))

    def read(self, address: int) -> int:
        return struct.unpack("<I", self.uc.mem_read(address, 4))[0]

    def _return(self, value: int) -> None:
        self.uc.reg_write(UC_ARM_REG_R0, value & 0xFFFFFFFF)
        self.uc.reg_write(UC_ARM_REG_PC, self.uc.reg_read(UC_ARM_REG_LR))

    def _on_code(self, uc: Uc, address: int, size: int, _: object) -> None:
        try:
            self.instructions += 1
            f = self.firmware
            r0 = uc.reg_read(UC_ARM_REG_R0)
            if address == STOP:
                self.hit_stop = True
                uc.emu_stop()
            elif address == f.cpu_id:
                self._return(self.cpu)
            elif address == f.lock:
                if r0 in self.locked:
                    raise AssertionError(f"Recursive blocking lock: {r0:#x}")
                self.locked.add(r0)
                self._return(0)
            elif address == f.trylock:
                if self.failures_left:
                    self.failures_left -= 1
                    self.try_failures += 1
                    self._return(0xFFFFFFFF)
                elif r0 in self.locked:
                    self._return(0xFFFFFFFF)
                else:
                    self.locked.add(r0)
                    self._return(0)
            elif address == f.unlock:
                if r0 not in self.locked:
                    raise AssertionError(f"Unlock without acquisition: {r0:#x}")
                self.locked.remove(r0)
                self._return(0)
            elif address == f.signal:
                if r0 > 3:
                    raise AssertionError(f"Invalid target CPU: {r0}")
                self.signals.append((r0, uc.reg_read(UC_ARM_REG_R1)))
                self._return(0)
        except Exception as error:
            self.callback_error = error
            uc.emu_stop()

    def queue_head(self, priority: int, cpu: int) -> int:
        if 128 <= priority <= 251:
            return GLOBAL + 8 * (priority + 1034)
        return GLOBAL + cpu * 2176 + 128 + 8 * priority

    def bitmap(self, priority: int, cpu: int) -> tuple[int, int]:
        if 128 <= priority <= 251:
            return GLOBAL + 9280 + 4 * ((priority - 128) // 32), 0x80000000 >> (priority % 32)
        return GLOBAL + cpu * 2176 + 96 + 4 * (priority // 32), 0x80000000 >> (priority % 32)

    def execute_selection(self, argument: int, yielding: bool) -> None:
        self.uc.emu_start(self.firmware.selector | 1, STOP + 2, count=100000)

    def run(self, priority: int, candidates: list[Candidate], *, cpu: int = 0,
            yielding: bool = True, lock_failures: int = 0) -> None:
        self.cpu = cpu
        self.locked.clear()
        self.signals.clear()
        self.failures_left = lock_failures
        self.hit_stop = False
        self.callback_error = None
        self.uc.mem_write(GLOBAL, bytes(0x50000))
        self.write(self.firmware.global_pointer, GLOBAL)
        for core in range(4):
            self.write(GLOBAL + core * 2176 + 28, 256)
            for p in list(range(128)) + list(range(252, 256)):
                head = self.queue_head(p, core)
                self.write(head, head)
                self.write(head + 4, head)
        for p in range(128, 252):
            head = self.queue_head(p, cpu)
            self.write(head, head)
            self.write(head + 4, head)
        scheduler = GLOBAL + cpu * 2176
        owner = TCBS
        self.write(VECTORS + 44, scheduler)
        self.write(scheduler, owner)
        self.write(scheduler + 28, priority)
        self.write(owner + 0xB8, priority)
        self.write(owner + 0x9C, 0x40000001)
        self.write(PROXY + 0xB8, priority + 1)
        queued: dict[int, list[int]] = {}
        expected = owner
        eligible: list[tuple[int, int, int]] = []
        for index, candidate in enumerate(candidates):
            address = TCBS + (index + 1) * 0x400
            process = address + 0x200
            self.write(address + 8, index + 100)
            self.write(address + 24, process)
            self.write(address + 56, index + 200)
            self.write(address + 0x9C, 0x40000002)
            self.write(address + 0xB8, candidate.priority)
            self.write(address + 0xC0, candidate.affinity)
            self.write(address + 0xC4, 0x7FFF if 128 <= candidate.priority <= 251 else cpu)
            self.write(address + 0xC8, (cpu + 1) % 4)
            self.write(process + 84, candidate.process_affinity)
            head = self.queue_head(candidate.priority, cpu)
            tail = self.read(head + 4)
            self.write(address, head)
            self.write(address + 4, tail)
            self.write(tail, address)
            self.write(head + 4, address)
            bitmap, bit = self.bitmap(candidate.priority, cpu)
            self.write(bitmap, self.read(bitmap) | bit)
            queued.setdefault(candidate.priority, []).append(address)
            affinity = candidate.affinity or candidate.process_affinity
            eligible_here = not (128 <= candidate.priority <= 251) or bool(affinity & (1 << cpu))
            if eligible_here and candidate.priority < priority + int(yielding):
                eligible.append((candidate.priority, index, address))
        if eligible:
            expected = min(eligible)[2]
        argument = PROXY if yielding else owner
        self.uc.reg_write(UC_ARM_REG_CPSR, 0xBF)
        self.uc.reg_write(UC_ARM_REG_SP, STACK + 0xF000)
        self.uc.reg_write(UC_ARM_REG_R0, argument)
        self.uc.reg_write(UC_ARM_REG_LR, STOP | 1)
        try:
            self.execute_selection(argument, yielding)
        except UcError as error:
            pc = self.uc.reg_read(UC_ARM_REG_PC)
            raise RuntimeError(f"{self.firmware.name}: emulation failed at {pc:#x}: {error}") from error
        if self.callback_error:
            raise self.callback_error
        if not self.hit_stop:
            raise AssertionError("Selector did not return within the instruction budget")
        selected = self.read(scheduler + 4)
        if yielding and selected == PROXY:
            self.write(scheduler + 4, owner)
            selected = owner
        assert selected == expected, (self.firmware.name, priority, cpu, candidates, hex(selected), hex(expected))
        assert not self.locked, self.locked
        assert self.read(scheduler) == owner
        assert self.read(owner + 0x9C) == 0x40000001
        if selected != owner:
            assert self.read(selected + 0x9C) == 0x40000001
            assert self.read(selected + 0xC8) == cpu
            assert self.read(selected + 0x198) == 1
            assert self.read(scheduler + 28) == self.read(selected + 0xB8)
        for p, addresses in queued.items():
            remaining = [address for address in addresses if address != selected]
            head = self.queue_head(p, cpu)
            walked: list[int] = []
            node = self.read(head)
            previous = head
            while node != head:
                assert node not in walked and len(walked) <= len(addresses)
                assert self.read(node + 4) == previous
                assert self.read(node + 0x9C) == 0x40000002
                walked.append(node)
                previous, node = node, self.read(node)
            assert self.read(head + 4) == previous
            assert walked == remaining, (p, walked, remaining)
            bitmap, bit = self.bitmap(p, cpu)
            assert bool(self.read(bitmap) & bit) == bool(remaining)
        self.calls += 1


def validate(firmware: Firmware, machine: SelectorMachine | None = None) -> dict[str, object]:
    if machine is None:
        machine = SelectorMachine(firmware)
    for cpu in range(4):
        for p in range(256):
            machine.run(p, [], cpu=cpu)
            machine.run(p, [Candidate(p), Candidate(p)], cpu=cpu)
            machine.run(p, [Candidate(p), Candidate(p)], cpu=cpu, yielding=False)
            if p > 0:
                machine.run(p, [Candidate(p), Candidate(p - 1)], cpu=cpu)
            if p < 255:
                machine.run(p, [Candidate(p + 1)], cpu=cpu)
            if 128 <= p <= 251:
                other_cpu = 1 << ((cpu + 1) % 4)
                machine.run(p, [Candidate(p, other_cpu), Candidate(p, 1 << cpu)], cpu=cpu)
                machine.run(p, [Candidate(p, other_cpu)], cpu=cpu)
                machine.run(p, [Candidate(p, 0, 1 << cpu)], cpu=cpu)
                machine.run(p, [Candidate(p)], cpu=cpu, lock_failures=2)
    return {"firmware": firmware.name, "elf_sha256": machine.sha256,
            "selector_cases": machine.calls, "instructions": machine.instructions,
            "forced_trylock_failures": machine.try_failures, "status": "PASS"}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fw360", type=Path, default=Path("/Volumes/data/Downloads/vitadump 3.60 KERNEL/SceKernelThreadMgr.enriched.elf"))
    parser.add_argument("--fw365", type=Path, default=Path(".reverse-tmp/threadmgr-3.65-etype4.elf"))
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    firmware = [
        Firmware("3.60", args.fw360, 0xBAA694, 0xA82000, 0xBCF0C4, 0xBCF124, 0xBCF154, 0xBCF0B4, 0xBAA148),
        Firmware("3.65", args.fw365, 0x8100A720, 0x81039000, 0x8102F150, 0x8102F1C0, 0x8102F1F0, 0x8102F140, 0x8100A1D4),
    ]
    results = [validate(item) for item in firmware]
    text = json.dumps({"scope": "Native selector/removal instructions; synthetic CPU, queues and locks", "results": results}, indent=2)
    print(text)
    if args.output:
        args.output.write_text(text + "\n")


if __name__ == "__main__":
    main()
