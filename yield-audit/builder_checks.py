#!/usr/bin/env python3
"""Test the compiled C validator/builder, including rebasing and native execution."""
from __future__ import annotations

import argparse
import ctypes as C
import hashlib
import json
import random
import struct
from pathlib import Path

from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
from generate_runtime_profiles import read_image, set_immediate
from native_edge_checks import FIRMWARES, NativeSwitchMachine, drain_cases, migration_cases
from prefix_checks import CODE
from shadow_switch import SHADOW, SIZE


class Image(C.Structure):
    _fields_ = [('text', C.POINTER(C.c_uint8)), ('text_address', C.c_uint32),
                ('text_size', C.c_uint32), ('data_address', C.c_uint32),
                ('data_size', C.c_uint32), ('stack_guard_address', C.c_uint32)]


class Pair(C.Structure):
    _fields_ = [('low_offset', C.c_uint16), ('high_offset', C.c_uint16),
                ('segment', C.c_uint8), ('encoding', C.c_uint8),
                ('reserved', C.c_uint16), ('target_offset', C.c_uint32)]


class Region(C.Structure):
    _fields_ = [('offset', C.c_uint32), ('size', C.c_uint32), ('digest', C.c_uint8*32),
                ('pairs', C.POINTER(Pair)), ('pair_count', C.c_uint32)]


class Profile(C.Structure):
    _fields_ = [('id', C.c_uint32), ('regions', C.POINTER(Region)), ('region_count', C.c_uint32)]


class Call(C.Structure):
    _fields_ = [('offset', C.c_uint16), ('thumb', C.c_uint8), ('replacement', C.c_uint8),
                ('target_offset', C.c_uint32)]


class SwitchProfile(C.Structure):
    _fields_ = [('image', Profile), ('switch_offset', C.c_uint32), ('selector_offset', C.c_uint32),
                ('tail_offset', C.c_uint32), ('cpu_id_offset', C.c_uint32),
                ('calls', C.POINTER(Call)), ('call_count', C.c_uint32)]


class ContextProfile(C.Structure):
    _fields_ = [('image', Profile), ('save_offset', C.c_uint32), ('restore_offset', C.c_uint32)]


class Workspace(C.Structure):
    _fields_ = [('normalized', C.c_uint8*2048), ('code', C.c_uint8*4096)]


class Builder:
    def __init__(self, library: Path):
        self.library = C.CDLL(str(library.resolve()))
        self.library.yield_sha256.argtypes = [C.POINTER(C.c_uint8), C.c_size_t, C.POINTER(C.c_uint8)]
        self.library.yield_sha256.restype = None
        self.library.yield_validate_image.argtypes = [C.POINTER(Image), C.POINTER(Profile), C.POINTER(Workspace)]
        self.library.yield_validate_image.restype = C.c_int
        self.library.yield_build_switch.argtypes = [C.POINTER(Image), C.POINTER(SwitchProfile), C.c_uint32,
                                                    C.c_uint32, C.POINTER(Workspace), C.POINTER(C.c_uint32)]
        self.library.yield_build_switch.restype = C.c_int
        count = C.c_size_t.in_dll(self.library, 'yield_switch_profile_count').value
        self.switch_profiles = (SwitchProfile*count).in_dll(self.library, 'yield_switch_profiles')
        count = C.c_size_t.in_dll(self.library, 'yield_context_profile_count').value
        self.context_profiles = (ContextProfile*count).in_dll(self.library, 'yield_context_profiles')
        self.workspace = Workspace()

    def profile(self, metadata):
        profiles = self.switch_profiles if metadata['kind'] == 'switch' else self.context_profiles
        return next(p for p in profiles if p.image.id == metadata['id'])

    def validate(self, image, profile):
        return self.library.yield_validate_image(C.byref(image), C.byref(profile.image), C.byref(self.workspace))

    def build(self, image, profile, destination=SHADOW, helper=0x20000001):
        size = C.c_uint32(0xDEADBEEF)
        result = self.library.yield_build_switch(C.byref(image), C.byref(profile), destination, helper,
                                                 C.byref(self.workspace), C.byref(size))
        return result, bytes(self.workspace.code[:size.value]) if result == 0 else b'', size.value


def rebased(metadata, text_address, data_address, guard=0x78000000):
    source = read_image(Path(metadata['path']))
    text = bytearray(source['text']['bytes'])
    bases = (text_address, data_address, guard)
    for region in metadata['regions']:
        for pair in region['pairs']:
            target = bases[pair['segment']] + pair['target']
            set_immediate(text, region['offset']+pair['low'], target & 0xFFFF, pair['encoding'])
            set_immediate(text, region['offset']+pair['high'], target >> 16, pair['encoding'])
    buffer = (C.c_uint8*len(text)).from_buffer_copy(text)
    image = Image(buffer, text_address, len(text), data_address, source['data']['size'], guard)
    image.backing_buffer = buffer
    return image


def verify_calls(image, metadata, code, destination, helper):
    decoder = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
    decoder.detail = True
    original = bytes(image.backing_buffer[metadata['switch']:metadata['switch']+SIZE])
    changed = set()
    for i, call in enumerate(metadata['calls']):
        offset = call['offset']
        instructions = list(decoder.disasm(code[offset:offset+4], destination+offset))
        assert len(instructions) == 1 and instructions[0].mnemonic == 'bl'
        assert instructions[0].operands[0].imm == destination+SIZE+i*8
        assert code[SIZE+i*8:SIZE+i*8+4] == bytes.fromhex('df f8 00 f0')
        target = (image.text_address+call['target']) | call['thumb']
        if call['replacement'] == 1:
            target = helper
        elif call['replacement'] == 2:
            target = (image.text_address+0x15A4) | 1
        assert struct.unpack_from('<I', code, SIZE+i*8+4)[0] == target
        changed.update(range(offset, offset+4))
    assert len(code) == SIZE+len(metadata['calls'])*8
    assert all(code[i] == original[i] for i in range(SIZE) if i not in changed)


def sha_checks(builder):
    rng = random.Random(31337)
    lengths = list(range(130)) + [255, 256, 511, 512, 1000, 4096, 65536]
    for length in lengths:
        data = rng.randbytes(length)
        source = (C.c_uint8*max(1,length))()
        source[:length] = data
        digest = (C.c_uint8*32)()
        builder.library.yield_sha256(source, length, digest)
        assert bytes(digest) == hashlib.sha256(data).digest(), length
    return len(lengths)


def validate_profile(builder, metadata):
    profile = builder.profile(metadata)
    rebases = 0
    for index in range(32):
        image = rebased(metadata, 0x50000000+index*0x100000, 0x60000000+index*0x100000,
                        0x78000000+index*0x1000)
        assert builder.validate(image, profile) == 0, (metadata['name'], index)
        if metadata['kind'] == 'switch':
            destination = 0x20010000+index*0x2000
            helper = 0x20000001
            result, code, size = builder.build(image, profile, destination, helper)
            assert result == 0 and size == len(code), (metadata['name'], index, result)
            verify_calls(image, metadata, code, destination, helper)
        rebases += 1
    image = rebased(metadata, 0x51000000, 0x61000000)
    corruptions = 0
    for region in metadata['regions']:
        for offset in range(region['offset'], region['offset']+region['size']):
            image.backing_buffer[offset] ^= 1
            assert builder.validate(image, profile) != 0, (metadata['name'], hex(offset))
            image.backing_buffer[offset] ^= 1
            corruptions += 1
    assert builder.validate(image, profile) == 0
    if metadata['kind'] == 'switch':
        old_guard = image.stack_guard_address
        image.stack_guard_address ^= 4
        assert builder.validate(image, profile) != 0
        image.stack_guard_address = old_guard
        for destination, helper in ((0,1), (SHADOW+2,0x20000001), (0xFFFFFFC0,0x20000001),
                                    (SHADOW,0), (SHADOW,1), (SHADOW,0x20000000),
                                    (image.text_address,0x20000001), (image.data_address,0x20000001)):
            before = bytes(builder.workspace.code)
            result, _, size = builder.build(image, profile, destination, helper)
            assert result != 0 and size == 0
            assert bytes(builder.workspace.code) == before
    saved_size = image.text_size
    image.text_size = 1
    assert builder.validate(image, profile) != 0
    image.text_size = saved_size
    saved_base = image.data_address
    image.data_address = image.text_address
    assert builder.validate(image, profile) != 0
    image.data_address = saved_base
    return {'profile': metadata['name'], 'rebases': rebases, 'single_byte_mutations_rejected': corruptions, 'status': 'PASS'}


def native_checks(builder, metadata, prefix):
    firmware = next(f for f in FIRMWARES if f.name == metadata['firmware'])
    machine = NativeSwitchMachine(firmware, prefix)
    image = rebased(metadata, metadata['text_address'], metadata['data_address'])
    helper = CODE + machine.symbols['yield_select_equal']
    result, code, _ = builder.build(image, builder.profile(metadata), SHADOW, helper)
    assert result == 0
    machine.uc.mem_write(SHADOW, code)
    return {'firmware': firmware.name, 'native_drain_cases': drain_cases(machine),
            'native_migration_cases': migration_cases(machine), 'status': 'PASS'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--library', type=Path, required=True)
    parser.add_argument('--prefix', type=Path, required=True)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    metadata = json.loads((Path(__file__).parent/'runtime/profiles.json').read_text())
    builder = Builder(args.library)
    results = {'scope': __doc__, 'sha256_cases': sha_checks(builder),
               'profiles': [validate_profile(builder, p) for p in metadata],
               'native_execution': [native_checks(builder,p,args.prefix) for p in metadata if p['kind'] == 'switch']}
    text = json.dumps(results, indent=2)
    print(text)
    if args.output:
        args.output.write_text(text+'\n')


if __name__ == '__main__':
    main()
