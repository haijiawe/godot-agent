#!/usr/bin/env python3
"""G78R release performance budget.

Measures the same localhost NDJSON path an external agent uses, then enforces
the docs/17 20 ms p95 budget on tools/list, workspace.read and agent/snapshot.
Writes a JSON report for the release gate.

Usage:
  python benchmarks/g78r_release_perf.py --exe <engine>
"""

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

FIXTURE = REPO / "tests" / "fixtures" / "g7-project"
BUDGET_US = 20_000.0


def _summary(samples: list[float]) -> dict:
    ordered = sorted(samples)
    return {
        "count": len(ordered),
        "p50_us": round(statistics.median(ordered), 1),
        "p95_us": round(ordered[max(0, int(len(ordered) * 0.95) - 1)], 1),
        "max_us": round(ordered[-1], 1),
    }


def _sample(engine: V2Engine, call, count: int, warmup: int = 5) -> dict:
    for _ in range(warmup):
        call()
    samples: list[float] = []
    for _ in range(count):
        started = time.perf_counter_ns()
        reply = call()
        samples.append((time.perf_counter_ns() - started) / 1000.0)
        if "error" in reply:
            raise RuntimeError(f"call failed: {reply}")
    return _summary(samples)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--out", type=Path, default=REPO / "benchmarks" / "g78r-perf.json")
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G78R_PERF=SKIP missing {args.exe}", file=sys.stderr)
        return 2

    result: dict = {
        "engine": str(args.exe),
        "fixture": str(FIXTURE),
        "budget_p95_us": BUDGET_US,
        "at": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
    }
    with V2Engine(exe=args.exe, project=FIXTURE, token="g78r-perf", headless=True) as engine:
        result["tools_list"] = _sample(engine, lambda: engine.call("tools/list", {}), 60)
        result["workspace_read"] = _sample(
            engine, lambda: engine.tool("workspace.read", {"path": "project.godot"}), 40
        )
        result["agent_snapshot"] = _sample(engine, lambda: engine.call("agent/snapshot", {}), 30)
        stats = engine.call("external/stats", {})["result"]
        result["tool_count"] = len(engine.call("tools/list", {})["result"]["tools"])
        result["requests"] = stats.get("requests")
        result["dispatch_us_total"] = stats.get("dispatch_us_total")
        result["serialize_us_total"] = stats.get("serialize_us_total")

    failures = []
    for name in ("tools_list", "workspace_read", "agent_snapshot"):
        p95 = float(result[name]["p95_us"])
        if p95 > BUDGET_US:
            failures.append(f"{name} p95 {p95:.1f}us > {BUDGET_US:.0f}us")
    result["ok"] = not failures
    result["failures"] = failures
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(result, indent=2))
    if failures:
        for failure in failures:
            print(f"G78R_PERF_FAIL={failure}", file=sys.stderr)
        print("G78R_PERF=FAIL", file=sys.stderr)
        return 1
    print("G78R_PERF=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
