#!/usr/bin/env python3
"""Generate relocation-aware fingerprints; output contains metadata, not firmware code."""
from __future__ import annotations

import argparse
import hashlib
import json
import struct
from pathlib import Path

from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB
from capstone.arm import ARM_OP_IMM
from shadow_switch import build_shadow, SIZE

ROOT = Path(__file__).resolve().parent
SOURCES = (
    {'name': 'thread360', 'id': 0x360, 'kind': 'switch', 'firmware': '3.60',
     'path': '/Volumes/data/Downloads/vitadump 3.60 KERNEL/SceKernelThreadMgr.enriched.elf',
     'switch': 0xB32C, 'selector': 0xA694, 'cpu_id': 0x2F0C4,
     'regions': [('pending',0x157C,0x28),('tail',0x15A4,0x140),('drain',0x16E4,0xA8),
                 ('head',0x178C,0x140),('global_remove',0x18CC,0x96),('remove',0x1964,0xC2),
                 ('signal',0xA148,0x74),('trace',0xA4F8,0x4C),('selector',0xA694,0x30A),
                 ('account',0xB29C,0x8E),('switch',0xB32C,0x46C),('user_stack_check',0x57C0,0x7E)],
     'guard': 0xAEA004},
    {'name': 'thread365', 'id': 0x365, 'kind': 'switch', 'firmware': '3.65',
     'path': '.reverse-tmp/threadmgr-3.65-etype4.elf',
     'switch': 0xB3B8, 'selector': 0xA720, 'cpu_id': 0x2F150,
     'regions': [('pending',0x157C,0x28),('tail',0x15A4,0x140),('drain',0x16E4,0xA8),
                 ('head',0x178C,0x140),('global_remove',0x18CC,0x96),('remove',0x1964,0xC2),
                 ('signal',0xA1D4,0x74),('trace',0xA584,0x4C),('selector',0xA720,0x30A),
                 ('account',0xB328,0x8E),('switch',0xB3B8,0x46C),('user_stack_check',0x5828,0x7E)],
     'guard': 0},
    {'name': 'intr360', 'id': 0x360, 'kind': 'context',
     'path': '/Volumes/data/Downloads/vitadump 3.60 KERNEL/SceKernelIntrMgr.enriched.elf',
     'save': 0x918, 'restore': 0xA84,
     'regions': [('save',0x918,0x16C),('restore',0xA84,0x358)], 'guard': 0},
    {'name': 'intr365', 'id': 0x365, 'kind': 'context',
     'path': '.reverse-tmp/intrmgr-3.65-etype4.elf',
     'save': 0x918, 'restore': 0xA84,
     'regions': [('save',0x918,0x16C),('restore',0xA84,0x358)], 'guard': 0},
)


def read_image(path: Path) -> dict:
    raw = path.read_bytes()
    header = struct.unpack_from('<16sHHIIIIIHHHHHH', raw)
    if header[0][:7] != b'\x7fELF\x01\x01\x01' or header[2] != 40:
        raise ValueError('Expected an ARM little-endian ELF32 fixture')
    segments = []
    for index in range(header[10]):
        kind, offset, address, _, file_size, memory_size, flags, _ = struct.unpack_from(
            '<8I', raw, header[5] + index * header[9])
        if kind == 1 and memory_size:
            if file_size > memory_size or offset + file_size > len(raw):
                raise ValueError('Invalid ELF segment bounds')
            segments.append({'address': address, 'size': memory_size, 'flags': flags,
                             'bytes': raw[offset:offset+file_size] + bytes(memory_size-file_size)})
    text = [s for s in segments if s['flags'] & 1]
    data = [s for s in segments if s['flags'] & 2 and not s['flags'] & 1]
    if len(text) != 1 or len(data) != 1:
        raise ValueError('The audited profile requires exactly one text and one data segment')
    return {'text': text[0], 'data': data[0], 'sha256': hashlib.sha256(raw).hexdigest()}


def set_immediate(buffer: bytearray, offset: int, value: int, encoding: int) -> None:
    if encoding == 2:
        word = struct.unpack_from('<I', buffer, offset)[0]
        struct.pack_into('<I', buffer, offset, (word & ~0x000F0FFF) | (value & 0xFFF) | ((value & 0xF000) << 4))
    else:
        first, second = struct.unpack_from('<HH', buffer, offset)
        first = (first & ~0x040F) | ((value >> 12) & 15) | (((value >> 11) & 1) << 10)
        second = (second & ~0x70FF) | (((value >> 8) & 7) << 12) | (value & 255)
        struct.pack_into('<HH', buffer, offset, first, second)


def region_metadata(spec: dict, image: dict, label: str, offset: int, size: int) -> dict:
    original = image['text']['bytes'][offset:offset+size]
    if len(original) != size or size > 2048:
        raise ValueError(f'Invalid region extent: {label}')
    encoding = 2 if spec['kind'] == 'context' else 1
    decoder = Cs(CS_ARCH_ARM, CS_MODE_ARM if encoding == 2 else CS_MODE_THUMB)
    decoder.detail = True
    instructions = list(decoder.disasm(original, 0))
    if sum(i.size for i in instructions) != size:
        raise ValueError(f'Incomplete region decode: {label}')
    normalized = bytearray(original)
    pending = {}
    pairs = []
    for insn in instructions:
        if insn.mnemonic.startswith('movw'):
            pending[insn.operands[0].reg] = (insn.address, insn.operands[1].imm)
            continue
        if insn.mnemonic.startswith('movt'):
            register = insn.operands[0].reg
            if register in pending:
                low, value = pending.pop(register)
                value |= insn.operands[1].imm << 16
                target = None
                if label == 'user_stack_check' and (low, insn.address) == (2, 6):
                    assert value == spec['guard'], (spec['name'], hex(value))
                    target = (2, 0)
                else:
                    for segment, key in enumerate(('text', 'data')):
                        base, length = image[key]['address'], image[key]['size']
                        if base <= value < base + length:
                            target = segment, value - base
                            break
                if target is not None:
                    pair = {'low': low, 'high': insn.address, 'segment': target[0],
                            'encoding': encoding, 'target': target[1]}
                    pairs.append(pair)
                    set_immediate(normalized, low, 0, encoding)
                    set_immediate(normalized, insn.address, 0, encoding)
            continue
        for register in insn.regs_access()[1]:
            pending.pop(register, None)
    if label == 'user_stack_check' and not any(p['segment'] == 2 for p in pairs):
        raise AssertionError((spec['name'], 'The stack-guard relocation was not captured',
                              [(i.address, i.mnemonic, i.op_str, i.id) for i in instructions[:8]]))
    return {'label': label, 'offset': offset, 'size': size,
            'sha256': hashlib.sha256(normalized).hexdigest(), 'pairs': pairs}


def profile_metadata(spec: dict) -> dict:
    image = read_image(Path(spec['path']))
    result = {k: v for k, v in spec.items() if k != 'regions'}
    result.update(elf_sha256=image['sha256'],
                  text_address=image['text']['address'], text_size=image['text']['size'],
                  data_address=image['data']['address'], data_size=image['data']['size'])
    result['regions'] = [region_metadata(spec, image, *r) for r in spec['regions']]
    if spec['kind'] == 'switch':
        source = image['text']['address'] + spec['switch']
        original = image['text']['bytes'][spec['switch']:spec['switch']+SIZE]
        build_shadow(original, source, 0x20000001, spec['firmware'])
        decoder = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
        decoder.detail = True
        calls = []
        for insn in decoder.disasm(original, source):
            if insn.mnemonic not in ('bl', 'blx') or insn.operands[0].type != ARM_OP_IMM:
                continue
            target = insn.operands[0].imm & 0xFFFFFFFF
            if source <= target < source + SIZE:
                continue
            site = insn.address - source
            replacement = 1 if site == 0x3C4 else 2 if site in (0x314, 0x434) else 0
            calls.append({'offset': site, 'thumb': int(insn.mnemonic == 'bl'),
                          'replacement': replacement, 'target': target-image['text']['address']})
        assert len(calls) == 26
        result['calls'] = calls
    return result


def emit(profiles: list[dict]) -> str:
    lines = ['#include "yield_builder.h"', '']
    for profile in profiles:
        name = profile['name']
        for region in profile['regions']:
            symbol = name + '_' + region['label']
            if region['pairs']:
                lines.append(f'static const YieldAddressPair {symbol}_pairs[] = {{')
                for p in region['pairs']:
                    lines.append('    {0x%X,0x%X,%d,%d,0,0x%X},' % (p['low'],p['high'],p['segment'],p['encoding'],p['target']))
                lines.extend(['};', ''])
        lines.append(f'static const YieldRegion {name}_regions[] = {{')
        for region in profile['regions']:
            symbol = name + '_' + region['label']
            digest = ','.join('0x' + region['sha256'][i:i+2] for i in range(0,64,2))
            pairs = symbol + '_pairs' if region['pairs'] else 'NULL'
            lines.append('    {0x%X,0x%X,{%s},%s,%d},' % (region['offset'],region['size'],digest,pairs,len(region['pairs'])))
        lines.extend(['};', ''])
        if 'calls' in profile:
            lines.append(f'static const YieldCall {name}_calls[] = {{')
            for c in profile['calls']:
                lines.append('    {0x%X,%d,%d,0x%X},' % (c['offset'],c['thumb'],c['replacement'],c['target']))
            lines.extend(['};', ''])
    lines.append('const YieldSwitchProfile yield_switch_profiles[] = {')
    for p in profiles:
        if p['kind'] == 'switch':
            lines.append('    {{0x%X,%s_regions,%d},0x%X,0x%X,0x15A4,0x%X,%s_calls,%d},' %
                         (p['id'],p['name'],len(p['regions']),p['switch'],p['selector'],p['cpu_id'],p['name'],len(p['calls'])))
    lines.extend(['};', 'const size_t yield_switch_profile_count = sizeof(yield_switch_profiles)/sizeof(yield_switch_profiles[0]);',
                  '', 'const YieldContextProfile yield_context_profiles[] = {'])
    for p in profiles:
        if p['kind'] == 'context':
            lines.append('    {{0x%X,%s_regions,%d},0x%X,0x%X},' %
                         (p['id'],p['name'],len(p['regions']),p['save'],p['restore']))
    lines.extend(['};', 'const size_t yield_context_profile_count = sizeof(yield_context_profiles)/sizeof(yield_context_profiles[0]);', ''])
    return '\n'.join(lines)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    profiles = [profile_metadata(spec) for spec in SOURCES]
    outputs = {ROOT/'runtime/yield_profiles.c': emit(profiles),
               ROOT/'runtime/profiles.json': json.dumps(profiles, indent=2) + '\n'}
    for path, content in outputs.items():
        if args.check:
            assert path.read_text() == content, f'Generated profile differs: {path}'
        else:
            path.write_text(content)
    for p in profiles:
        print(p['name'], 'regions', len(p['regions']), 'address pairs', sum(len(r['pairs']) for r in p['regions']))


if __name__ == '__main__':
    main()
