#!/usr/bin/env python3
"""G80 performance probe: round-trip vs server-side dispatch cost."""

from __future__ import annotations

import argparse
import json
import statistics
import sys
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402


def summary(samples: list[float]) -> dict:
    ordered = sorted(samples)
    return {
        "count": len(ordered),
        "p50_us": round(statistics.median(ordered), 1),
        "p95_us": round(ordered[max(0, int(len(ordered) * 0.95) - 1)], 1),
        "max_us": round(ordered[-1], 1),
    }


def stats(engine: V2Engine) -> dict:
    return engine.call("external/stats", {})["result"]


def payload_bytes(value) -> int:
    return len(json.dumps(value, ensure_ascii=False).encode("utf-8"))


def batch(engine: V2Engine, call, calls: int) -> dict:
    for _ in range(10):
        call()
    before = stats(engine)
    samples = []
    last = None
    for _ in range(calls):
        started = time.perf_counter_ns()
        last = call()
        samples.append((time.perf_counter_ns() - started) / 1000.0)
    after = stats(engine)
    requests = int(after["requests"]) - int(before["requests"]) - 2
    dispatch = int(after["dispatch_us_total"]) - int(before["dispatch_us_total"])
    serialize = int(after["serialize_us_total"]) - int(before["serialize_us_total"])
    return {
        "roundtrip": summary(samples),
        "dispatch_us_per_call": round(dispatch / max(1, requests), 1),
        "serialize_us_per_call": round(serialize / max(1, requests), 1),
        "response_bytes": payload_bytes(last),
        "requests": requests,
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--out", type=Path, default=REPO / "benchmarks" / "g80-baseline.json")
    parser.add_argument("--calls", type=int, default=200)
    args = parser.parse_args()
    result = {"engine": str(args.exe), "at": time.strftime("%Y-%m-%dT%H:%M:%S%z")}
    with V2Engine(exe=args.exe, token="g80perf", headless=True) as engine:
        tools = engine.call("tools/list", {})["result"]["tools"]
        result["tool_count"] = len(tools)
        result["tools_list"] = batch(engine, lambda: engine.call("tools/list", {}), args.calls)
        result["agent_snapshot"] = batch(engine, lambda: engine.call("agent/snapshot", {}), max(1, args.calls // 2))
        result["workspace_read"] = batch(
            engine, lambda: engine.tool("workspace.read", {"path": "project.godot"}), max(1, args.calls // 2)
        )
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(result, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
