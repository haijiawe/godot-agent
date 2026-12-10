#!/usr/bin/env python3
"""Turn gameplay telemetry into comparable playtest metrics.

The contract is deliberately small and engine-agnostic: a JSON object with
``events`` (or JSONL, one event per line). Games can write this from GDScript,
a C# harness, or the external bridge. The analyzer computes the numbers a
designer actually argues about: clear time, damage taken, deaths by wave,
pickup rate, accuracy, TTK and DPS.

Examples:
  python tools/playtest.py analyze --events user://g101_telemetry.jsonl
  python tools/playtest.py compare --a normal.json --b hard.json
  python tools/playtest.py from-autoplay --result g101_autoplay.json
"""
from __future__ import annotations

import argparse
import json
import math
import statistics
import sys
from collections import Counter
from pathlib import Path

SCHEMA = 1
REQUIRED_EVENTS = {"run_start"}
END_EVENTS = {"run_end", "victory", "defeat", "game_over"}


def _number(value, default=0.0) -> float:
    try:
        return float(value)
    except (TypeError, ValueError):
        return default


def _event_type(event: dict) -> str:
    return str(event.get("type", event.get("event", ""))).strip().lower()


def load_events(path: Path) -> list[dict]:
    text = path.read_text(encoding="utf-8").strip()
    if not text:
        return []
    if text.startswith("{") or text.startswith("["):
        data = json.loads(text)
        if isinstance(data, dict):
            events = data.get("events", data.get("telemetry", []))
        else:
            events = data
        if not isinstance(events, list):
            raise ValueError("events must be a JSON array or an object with an events array")
        return [event for event in events if isinstance(event, dict)]
    events = []
    for line_no, line in enumerate(text.splitlines(), 1):
        line = line.strip()
        if not line:
            continue
        try:
            event = json.loads(line)
        except json.JSONDecodeError as exc:
            raise ValueError(f"invalid JSONL at line {line_no}: {exc}") from exc
        if isinstance(event, dict):
            events.append(event)
    return events


def analyze_events(events: list[dict], name: str = "") -> dict:
    if not events:
        raise ValueError("no telemetry events")
    times = [_number(event.get("t", event.get("time", 0.0))) for event in events]
    duration = max(times) if times else 0.0
    counts = Counter(_event_type(event) for event in events)
    difficulty = ""
    seed = None
    victory = None
    score = 0
    kills = 0
    damage_taken = 0.0
    damage_dealt = 0.0
    pickups = 0
    shots = 0
    hits = 0
    ttk_values = []
    death_waves = []
    wave_starts: dict[int, float] = {}
    wave_durations: list[float] = []
    wave_cleared = 0
    idle_seconds = 0.0
    idle_start = None
    current_wave = 0

    for event, t in zip(events, times):
        kind = _event_type(event)
        wave = int(_number(event.get("wave", current_wave), current_wave))
        if wave:
            current_wave = wave
        if kind == "run_start":
            difficulty = str(event.get("difficulty", difficulty))
            seed = event.get("seed", seed)
            score = int(_number(event.get("score", score)))
        elif kind == "wave_start":
            wave_starts[wave] = t
        elif kind == "wave_clear":
            wave_cleared += 1
            if wave in wave_starts:
                wave_durations.append(max(0.0, t - wave_starts[wave]))
        elif kind in {"player_damage", "damage_taken", "hurt"}:
            damage_taken += _number(event.get("amount", event.get("damage", 0.0)))
        elif kind in {"enemy_damage", "damage_dealt", "hit_enemy"}:
            damage_dealt += _number(event.get("amount", event.get("damage", 0.0)))
        elif kind in {"enemy_killed", "kill"}:
            kills += 1
            if "ttk" in event:
                ttk_values.append(_number(event["ttk"]))
        elif kind in {"pickup", "pickup_collected", "collect"}:
            pickups += 1
        elif kind in {"shot", "projectile_fired"}:
            shots += 1
        elif kind in {"projectile_hit", "shot_hit"}:
            hits += 1
        elif kind in {"idle_start", "idle_begin"}:
            idle_start = t
        elif kind in {"idle_end", "idle_stop"} and idle_start is not None:
            idle_seconds += max(0.0, t - idle_start)
            idle_start = None
        elif kind in END_EVENTS:
            if "victory" in event:
                victory = bool(event["victory"])
            elif kind == "victory":
                victory = True
            elif kind in {"defeat", "game_over"}:
                victory = False
            score = int(_number(event.get("score", score)))
            if event.get("wave") is not None:
                current_wave = int(_number(event.get("wave"), current_wave))
            if kind in {"defeat", "game_over"}:
                death_waves.append(current_wave)

    if idle_start is not None:
        idle_seconds += max(0.0, duration - idle_start)

    minutes = duration / 60.0 if duration > 0 else 0.0
    metrics = {
        "duration_s": round(duration, 3),
        "duration_min": round(minutes, 3),
        "event_count": len(events),
        "difficulty": difficulty,
        "seed": seed,
        "victory": victory,
        "score": score,
        "kills": kills,
        "damage_taken": round(damage_taken, 3),
        "damage_dealt": round(damage_dealt, 3),
        "dps": round(damage_dealt / duration, 3) if duration else 0.0,
        "dtps": round(damage_taken / duration, 3) if duration else 0.0,
        "kills_per_min": round(kills / minutes, 3) if minutes else 0.0,
        "pickups": pickups,
        "pickup_rate_per_min": round(pickups / minutes, 3) if minutes else 0.0,
        "shots": shots,
        "hits": hits,
        "accuracy": round(hits / shots, 4) if shots else None,
        "waves_cleared": wave_cleared,
        "wave_durations_s": [round(value, 3) for value in wave_durations],
        "mean_wave_s": round(statistics.fmean(wave_durations), 3) if wave_durations else 0.0,
        "deaths": len(death_waves),
        "deaths_by_wave": dict(sorted(Counter(death_waves).items())),
        "idle_s": round(idle_seconds, 3),
        "ttk_mean_s": round(statistics.fmean(ttk_values), 3) if ttk_values else None,
        "ttk_p95_s": round(_percentile(ttk_values, 95), 3) if ttk_values else None,
        "event_types": dict(sorted(counts.items())),
    }
    warnings = []
    if "run_start" not in counts:
        warnings.append("missing run_start")
    if victory is None:
        warnings.append("missing terminal event (run_end/victory/defeat)")
    if duration <= 0:
        warnings.append("duration is zero; events need a t/time field")
    return {
        "schema": SCHEMA,
        "name": name or "playtest",
        "metrics": metrics,
        "warnings": warnings,
    }


def _percentile(values: list[float], percent: float) -> float:
    if not values:
        return 0.0
    ordered = sorted(values)
    index = min(len(ordered) - 1, max(0, int(math.ceil(percent / 100.0 * len(ordered))) - 1))
    return ordered[index]


def compare_reports(a: dict, b: dict) -> dict:
    ma = a.get("metrics", {})
    mb = b.get("metrics", {})
    keys = sorted(set(ma) & set(mb))
    deltas = {}
    for key in keys:
        va, vb = ma[key], mb[key]
        if isinstance(va, (int, float)) and isinstance(vb, (int, float)):
            deltas[key] = {
                "a": va,
                "b": vb,
                "delta": round(vb - va, 4),
                "pct": round((vb - va) / va * 100.0, 2) if va else None,
            }
    return {"schema": SCHEMA, "a": a.get("name"), "b": b.get("name"), "deltas": deltas}


def from_autoplay(result: dict) -> dict:
    """Convert G101's autoplay result into the common metrics shape."""
    duration = _number(result.get("run_time", result.get("time", 0.0)))
    kills = int(_number(result.get("kills", 0)))
    damage = _number(result.get("damage_taken", 0.0))
    wave = int(_number(result.get("wave", 0)))
    victory = bool(result.get("victory", result.get("phase") == "victory"))
    metrics = {
        "duration_s": round(duration, 3),
        "duration_min": round(duration / 60.0, 3),
        "event_count": 0,
        "difficulty": result.get("difficulty", ""),
        "seed": result.get("seed"),
        "victory": victory,
        "score": int(_number(result.get("score", 0))),
        "kills": kills,
        "damage_taken": round(damage, 3),
        "damage_dealt": None,
        "dps": None,
        "dtps": round(damage / duration, 3) if duration else None,
        "kills_per_min": round(kills / (duration / 60.0), 3) if duration else None,
        "pickups": int(_number(result.get("pickups", 0))),
        "pickup_rate_per_min": None,
        "shots": None,
        "hits": None,
        "accuracy": None,
        "waves_cleared": wave,
        "wave_durations_s": [],
        "mean_wave_s": None,
        "deaths": 0 if victory else 1,
        "deaths_by_wave": {} if victory else {wave: 1},
        "idle_s": None,
        "ttk_mean_s": None,
        "ttk_p95_s": None,
        "event_types": {},
    }
    return {
        "schema": SCHEMA,
        "name": "g101-autoplay",
        "metrics": metrics,
        "warnings": [] if victory else ["run did not reach victory"],
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="playtest telemetry analyzer")
    sub = parser.add_subparsers(dest="command", required=True)

    analyze = sub.add_parser("analyze")
    analyze.add_argument("--events", type=Path, required=True)
    analyze.add_argument("--name", default="")
    analyze.add_argument("--out", type=Path)

    compare = sub.add_parser("compare")
    compare.add_argument("--a", type=Path, required=True)
    compare.add_argument("--b", type=Path, required=True)
    compare.add_argument("--out", type=Path)

    autoplay = sub.add_parser("from-autoplay")
    autoplay.add_argument("--result", type=Path, required=True)
    autoplay.add_argument("--out", type=Path)

    validate = sub.add_parser("validate")
    validate.add_argument("--events", type=Path, required=True)

    args = parser.parse_args(argv)
    try:
        if args.command == "analyze":
            report = analyze_events(load_events(args.events), args.name or args.events.stem)
            text = json.dumps(report, ensure_ascii=False, indent=2)
            if args.out:
                args.out.parent.mkdir(parents=True, exist_ok=True)
                args.out.write_text(text + "\n", encoding="utf-8")
            print(text)
            return 1 if report["warnings"] else 0
        if args.command == "compare":
            report = compare_reports(
                json.loads(args.a.read_text(encoding="utf-8")),
                json.loads(args.b.read_text(encoding="utf-8")),
            )
            text = json.dumps(report, ensure_ascii=False, indent=2)
            if args.out:
                args.out.parent.mkdir(parents=True, exist_ok=True)
                args.out.write_text(text + "\n", encoding="utf-8")
            print(text)
            return 0
        if args.command == "from-autoplay":
            report = from_autoplay(json.loads(args.result.read_text(encoding="utf-8")))
            text = json.dumps(report, ensure_ascii=False, indent=2)
            if args.out:
                args.out.parent.mkdir(parents=True, exist_ok=True)
                args.out.write_text(text + "\n", encoding="utf-8")
            print(text)
            return 0
        if args.command == "validate":
            events = load_events(args.events)
            kinds = {_event_type(event) for event in events}
            missing = sorted(REQUIRED_EVENTS - kinds)
            print(json.dumps({"schema": SCHEMA, "events": len(events), "missing": missing}, ensure_ascii=False))
            return 1 if missing else 0
        return 1
    except (OSError, ValueError, KeyError, json.JSONDecodeError) as exc:
        print(f"playtest: FAIL: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
