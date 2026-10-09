#!/usr/bin/env python3
"""Idealized fixed-priority/FIFO model for one through four plugin owners."""
from __future__ import annotations

import argparse
import json
from collections import defaultdict, deque
from pathlib import Path


def schedule(owners: int, rounds: int, helper_delta: int = 0) -> dict[str, object]:
    priority = 160
    ready: defaultdict[int, deque[tuple[str, int]]] = defaultdict(deque)
    state: dict[tuple[str, int], str] = {}
    ranks: dict[tuple[str, int], int] = {}
    for owner in range(owners):
        ranks[("owner", owner)] = priority
        ranks[("helper", owner)] = priority + helper_delta
        state[("owner", owner)] = "ready"
        state[("helper", owner)] = "absent"
        ready[priority].append(("owner", owner))
    ranks[("lower", 0)] = priority + 1
    state[("lower", 0)] = "ready"
    ready[priority + 1].append(("lower", 0))
    trace: list[int] = []
    live_helpers = 0
    peak_helpers = 0

    def make_ready(thread: tuple[str, int]) -> None:
        assert state[thread] in ("waiting", "absent")
        state[thread] = "ready"
        ready[ranks[thread]].append(thread)

    for _ in range(owners * rounds * 4 + owners * 4):
        populated = [rank for rank, queue in ready.items() if queue]
        assert populated, "lost every runnable thread"
        thread = ready[min(populated)].popleft()
        assert state[thread] == "ready"
        state[thread] = "running"
        kind, index = thread
        if kind == "lower":
            return {
                "trace": trace,
                "lower_ran": True,
                "live_helpers": live_helpers,
                "peak_helpers": peak_helpers,
            }
        if kind == "owner":
            trace.append(index)
            helper = ("helper", index)
            if state[helper] == "absent":
                live_helpers += 1
                peak_helpers = max(peak_helpers, live_helpers)
            make_ready(helper)
            state[thread] = "waiting"
        else:
            owner = ("owner", index)
            make_ready(owner)
            state[thread] = "waiting"
        queued = [node for queue in ready.values() for node in queue]
        assert len(queued) == len(set(queued))
        assert set(queued) == {node for node, value in state.items() if value == "ready"}
        if len(trace) == owners * rounds:
            return {
                "trace": trace,
                "lower_ran": False,
                "live_helpers": live_helpers,
                "peak_helpers": peak_helpers,
            }
    raise AssertionError("model failed to progress")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    results = []
    for owners in range(1, 5):
        result = schedule(owners, 64)
        assert not result["lower_ran"]
        assert result["trace"] == list(range(owners)) * 64
        assert result["live_helpers"] == owners
        assert result["peak_helpers"] == owners
        results.append({
            "owners": owners,
            "rounds": 64,
            "trace_entries": owners * 64,
            "peak_helpers": owners,
            "status": "PASS",
        })
    rejected = schedule(1, 16, helper_delta=2)
    assert rejected["lower_ran"], "lower-priority helper counterexample did not reproduce"
    report = {
        "scope": __doc__,
        "results": results,
        "lower_priority_helper_counterexample": rejected,
    }
    text = json.dumps(report, indent=2)
    print(text)
    if args.output:
        args.output.write_text(text + "\n")


if __name__ == "__main__":
    main()
