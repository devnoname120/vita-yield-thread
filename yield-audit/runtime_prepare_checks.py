#!/usr/bin/env python3
"""Exercise compiled runtime preparation without publishing any executable entry."""
from __future__ import annotations

import argparse
import ctypes as C
import json
from pathlib import Path

from builder_checks import Builder, Image, Workspace, rebased


class Prepared(C.Structure):
    _fields_ = [('entry', C.c_uint32 * 5), ('selector', C.c_uint32 * 5),
                ('profile', C.c_uint32), ('code_size', C.c_uint32)]


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--library', type=Path, required=True)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    builder = Builder(args.library)
    prepare = builder.library.yield_prepare_runtime
    prepare.argtypes = [C.POINTER(Image), C.POINTER(Image), C.c_uint32, C.c_uint32,
                        C.c_uint32, C.POINTER(Workspace), C.POINTER(Prepared)]
    prepare.restype = C.c_int
    metadata = json.loads((Path(__file__).parent / 'runtime/profiles.json').read_text())
    results = []
    for version in (0x360, 0x365):
        tm = next(p for p in metadata if p['id'] == version and p['kind'] == 'switch')
        intr = next(p for p in metadata if p['id'] == version and p['kind'] == 'context')
        thread_image = rebased(tm, 0x50000000, 0x60000000)
        intr_image = rebased(intr, 0x52000000, 0x62000000)
        prepared = Prepared()
        count = 0

        def invoke(destination=0x20010000, helper=0x20000001, proxies=0x30000000,
                   thread=thread_image, context=intr_image, valid=True):
            nonlocal count
            C.memset(C.byref(prepared), 0xA5, C.sizeof(prepared))
            before = bytes(builder.workspace.code)
            rc = prepare(C.byref(thread) if thread is not None else None,
                         C.byref(context) if context is not None else None,
                         destination, helper, proxies, C.byref(builder.workspace), C.byref(prepared))
            assert (rc == 0) == valid, (hex(version), destination, helper, proxies, rc, valid)
            assert prepared.entry[0] == 0, 'Preparation must not publish readiness'
            if valid:
                assert prepared.profile == version
                assert prepared.entry[1:] == [1, context.text_address + intr['save'],
                                               destination | 1, context.text_address + intr['restore']]
                assert prepared.selector[:] == [0, thread.text_address + tm['selector'] | 1,
                                                0, proxies, thread.text_address + tm['cpu_id']]
                assert prepared.code_size == 0x46C + 26 * 8
            else:
                assert bytes(prepared) == bytes(C.sizeof(prepared)), 'Failure retained stale bindings'
                assert bytes(builder.workspace.code) == before, 'Failure changed code staging'
            count += 1

        invoke()
        for proxies in (0, 1, 2, 0x30000004, 0xFFFFFFC0, 0x50000000, 0x60000000,
                        0x52000000, 0x62000000, 0x20010000, 0x20000000):
            invoke(proxies=proxies, valid=False)
        for destination in (0, 2, 0x20010004, 0xFFFFFFC0, 0x50000000, 0x60000000,
                            0x52000000, 0x62000000, 0x30000000, 0x20000000):
            invoke(destination=destination, valid=False)
        for helper in (0, 1, 0x20000000, 0x20010001, 0x30000001):
            invoke(helper=helper, valid=False)
        invoke(thread=None, valid=False)
        invoke(context=None, valid=False)
        for image, profile in ((thread_image, tm), (intr_image, intr)):
            for region in profile['regions']:
                offset = region['offset']
                image.backing_buffer[offset] ^= 1
                invoke(valid=False)
                image.backing_buffer[offset] ^= 1
        overlapping_intr = rebased(intr, thread_image.text_address, thread_image.data_address)
        invoke(context=overlapping_intr, valid=False)
        invoke()
        results.append({'profile': hex(version), 'cases': count, 'status': 'PASS'})
    result = {'scope': __doc__, 'results': results}
    text = json.dumps(result, indent=2)
    print(text)
    if args.output:
        args.output.write_text(text + '\n')


if __name__ == '__main__':
    main()
