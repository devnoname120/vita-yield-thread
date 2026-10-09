"""Restricted host prototype for two audited firmware switch functions.

This is not an in-kernel loader or a general-purpose Thumb relocator.
"""
from __future__ import annotations

import hashlib
import struct

from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB, CS_GRP_JUMP
from capstone.arm import ARM_OP_IMM, ARM_OP_MEM, ARM_OP_REG, ARM_REG_PC

SHADOW = 0x20001000
SIZE = 0x46C
SOURCE_HASHES = {
    '3.60': '5d950399c07dcdcd2a36ab241d3fffa52c7df062632e0bf56eca3e2769dae6b4',
    '3.65': 'd673b5820b49de0336ade66b17be16940e24f9f9d8ccd19da202d48785f2fb8f',
}


def encode_bl(site: int, target: int) -> bytes:
    distance = target - (site+4)
    if distance & 1 or not -(1 << 24) <= distance < (1 << 24):
        raise ValueError('Thumb BL displacement is out of range or misaligned')
    immediate = distance & 0x1FFFFFF
    sign = immediate >> 24
    i1, i2 = (immediate >> 23) & 1, (immediate >> 22) & 1
    first = 0xF000 | (sign << 10) | ((immediate >> 12) & 0x3FF)
    second = 0xD000 | (((~i1 ^ sign) & 1) << 13) | (((~i2 ^ sign) & 1) << 11) | ((immediate >> 1) & 0x7FF)
    return struct.pack('<HH', first, second)


def build_shadow(raw: bytes, source: int, selector_helper: int, firmware: str) -> tuple[bytes, dict]:
    if not 0 < selector_helper < (1 << 32) or (selector_helper & ~1) == 0:
        raise ValueError('Invalid selector-helper pointer')
    if firmware not in SOURCE_HASHES or hashlib.sha256(raw).hexdigest() != SOURCE_HASHES[firmware]:
        raise ValueError('Native switch fingerprint is not in the audited allowlist')
    if len(raw) != SIZE:
        raise ValueError('Unexpected native switch extent')
    selector_site = source+0x3C4
    head_sites = (source+0x314, source+0x434)
    tail = 0xBA15A4 if firmware == '3.60' else 0x810015A4
    head = 0xBA178C if firmware == '3.60' else 0x8100178C
    selector = 0xBAA694 if firmware == '3.60' else 0x8100A720
    overrides = {selector_site: (selector, selector_helper | 1),
                 **{site: (head, tail | 1) for site in head_sites}}
    decoder = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
    decoder.detail = True
    instructions = list(decoder.disasm(raw, source))
    if sum(i.size for i in instructions) != SIZE:
        raise ValueError('Incomplete native function decode')
    result = bytearray(raw)
    result.extend(bytes((-len(result)) % 4))
    veneers = {}
    rewritten = []
    used = set()
    for insn in instructions:
        for operand in insn.operands:
            if operand.type == ARM_OP_MEM and operand.mem.base == ARM_REG_PC:
                raise ValueError(f'Unsupported PC-relative memory operand at {insn.address:#x}')
            if operand.type == ARM_OP_REG and operand.reg == ARM_REG_PC and insn.mnemonic not in ('pop', 'pop.w'):
                raise ValueError(f'Unsupported explicit PC operand at {insn.address:#x}')
        if insn.mnemonic in ('adr', 'adr.w', 'tbb', 'tbh'):
            raise ValueError(f'Unsupported address-producing instruction: {insn.mnemonic}')
        immediates = [op.imm & 0xFFFFFFFF for op in insn.operands if op.type == ARM_OP_IMM]
        if insn.mnemonic not in ('bl', 'blx'):
            if insn.group(CS_GRP_JUMP) and immediates:
                if not source <= immediates[-1] < source+SIZE:
                    raise ValueError(f'External non-call branch at {insn.address:#x}')
            continue
        if not immediates:
            continue
        target = immediates[0]
        if source <= target < source+SIZE:
            continue
        destination = target | (insn.mnemonic == 'bl')
        if insn.address in overrides:
            old, destination = overrides[insn.address]
            if target != old:
                raise ValueError(f'Unexpected override target at {insn.address:#x}')
            used.add(insn.address)
        if destination not in veneers:
            veneers[destination] = SHADOW+len(result)
            result.extend(bytes.fromhex('df f8 00 f0')+struct.pack('<I', destination))
        site = SHADOW+insn.address-source
        replacement = encode_bl(site, veneers[destination])
        decoded = list(decoder.disasm(replacement, site))
        if len(decoded) != 1 or decoded[0].mnemonic != 'bl' or decoded[0].operands[0].imm != veneers[destination]:
            raise AssertionError('Independent BL decode disagrees with the encoder')
        offset = insn.address-source
        result[offset:offset+4] = replacement
        rewritten.append({'native_site': hex(insn.address), 'original_target': hex(target),
                          'destination': hex(destination), 'veneer': hex(veneers[destination])})
    if used != set(overrides):
        raise ValueError('Not every audited call-site override was applied')
    return bytes(result), {'source_sha256': hashlib.sha256(raw).hexdigest(),
                           'shadow_sha256': hashlib.sha256(result).hexdigest(),
                           'native_instructions': len(instructions), 'code_bytes': len(result),
                           'semantic_overrides': len(used), 'relocated_calls': rewritten}
