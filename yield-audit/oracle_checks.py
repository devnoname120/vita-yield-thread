#!/usr/bin/env python3
"""Mutation tests for completed-transition invariants, not in-flight snapshots."""
from __future__ import annotations

import argparse
import json
from pathlib import Path

from native_edge_checks import FIRMWARES, NativeSwitchMachine, tcb
from selector_emulation import GLOBAL


def fixture(machine: NativeSwitchMachine) -> None:
    machine.reset()
    machine.activate(0)
    current = machine.make_thread(0, 128, 1)
    machine.set_running(0, current)
    machine.enqueue(machine.make_thread(1, 64, 1), 0)
    machine.enqueue(machine.make_thread(2, 128, 1), 0)
    machine.assert_integrity()


def validate(machine: NativeSwitchMachine) -> dict:
    mutations = {
        'foreign_cached_next': (GLOBAL + 4, tcb(1)),
        'invalid_cached_next': (GLOBAL + 4, 0xDEADBEEF),
        'ready_current': (tcb(0) + 0x9C, 0x40000002),
        'wrong_running_cpu': (tcb(0) + 0xC8, 1),
        'wrong_local_priority_bucket': (tcb(1) + 0xB8, 65),
        'wrong_global_priority_bucket': (tcb(2) + 0xB8, 129),
    }
    detected = []
    missed = []
    for name, (address, value) in mutations.items():
        fixture(machine)
        machine.write(address, value)
        try:
            machine.assert_integrity()
        except AssertionError:
            detected.append(name)
        else:
            missed.append(name)
    assert not missed, f'{machine.firmware.name}: undetected corruptions: {missed}'
    return {'firmware': machine.firmware.name, 'mutations_detected': detected, 'status': 'PASS'}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--prefix', type=Path, required=True)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    results = [validate(NativeSwitchMachine(fw, args.prefix)) for fw in FIRMWARES]
    text = json.dumps({'scope': __doc__, 'results': results}, indent=2)
    print(text)
    if args.output:
        args.output.write_text(text + '\n')


if __name__ == '__main__':
    main()
