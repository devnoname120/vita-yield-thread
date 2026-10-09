#!/usr/bin/env python3
"""Idealized fixed-priority/FIFO relay model; not firmware or SMP execution."""
from __future__ import annotations

import argparse
import json
from collections import defaultdict, deque
from pathlib import Path


def schedule(peers: int, priority: int, rounds: int, helper_delta: int = 0) -> dict:
    ready = defaultdict(deque)
    state = {}
    ranks = {}
    for owner in range(peers):
        ranks[('owner', owner)] = priority
        ranks[('helper', owner)] = priority + helper_delta
        state[('owner', owner)] = 'ready'
        state[('helper', owner)] = 'waiting'
        ready[priority].append(('owner', owner))
    ranks[('lower', 0)] = priority + 1
    state[('lower', 0)] = 'ready'
    ready[priority + 1].append(('lower', 0))
    trace = []
    helpers = 0

    def wake(thread):
        assert state[thread] == 'waiting'
        state[thread] = 'ready'
        ready[ranks[thread]].append(thread)

    for _ in range(peers * rounds * 3):
        populated = [p for p, queue in ready.items() if queue]
        assert populated, 'Lost every runnable thread'
        thread = ready[min(populated)].popleft()
        assert state[thread] == 'ready'
        state[thread] = 'running'
        kind, index = thread
        if kind == 'lower':
            return {'trace': trace, 'lower_ran': True, 'helpers': helpers}
        if kind == 'owner':
            trace.append(index)
            wake(('helper', index))
        else:
            helpers += 1
            wake(('owner', index))
        state[thread] = 'waiting'
        queued = [node for queue in ready.values() for node in queue]
        assert len(queued) == len(set(queued))
        assert set(queued) == {node for node, value in state.items() if value == 'ready'}
        if len(trace) == peers * rounds:
            return {'trace': trace, 'lower_ran': False, 'helpers': helpers}
    raise AssertionError('Model failed to progress within its step bound')


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    results = []
    for priority in (1, 64, 127, 128, 160, 224, 251, 252, 254):
        for peers in (1, 2, 3, 8):
            result = schedule(peers, priority, 16)
            assert not result['lower_ran']
            assert result['trace'] == list(range(peers)) * 16
            results.append({'priority': priority, 'owners': peers, 'rounds': 16, 'status': 'PASS'})
    rejected = schedule(1, 160, 16, helper_delta=2)
    assert rejected['lower_ran'], 'Lower-priority helper counterexample did not reproduce'
    report = {'scope': __doc__, 'results': results,
              'lower_priority_helper_counterexample': rejected}
    text = json.dumps(report, indent=2)
    print(text)
    if args.output:
        args.output.write_text(text + '\n')


if __name__ == '__main__':
    main()
