#!/usr/bin/env python3
"""A repeatable QA gate for agent-produced games.

The gate runs named checks in order and writes one machine-readable report.
It deliberately composes existing probes (unit tests, autoplay, screenshots,
performance JSON) instead of reimplementing them.

Supported check types:
  cmd            run a JSON-array command, check exit code / output
  visual_diff    compare two PNGs with tools/visual_diff.py
  json_threshold read a dotted value from JSON and enforce min/max
  json_keys      assert required keys exist in a JSON object
  telemetry      analyze a JSON/JSONL playtest trace with tools/playtest.py
  ui_audit       check a dumped runtime.ui tree with tools/ui_audit.py
  asset_audit    audit .agent/assets.toml against the project
  project_graph  check scene/resource references and cycles

Example config:
  {
    "name": "g101",
    "checks": [
      {"name": "unit", "cmd": ["python", "tests/g101_professional_floor.py"], "stdout_contains": "PASS"},
      {"name": "visual", "type": "visual_diff", "baseline": "docs/images/g101-gameplay.png",
       "candidate": "artifacts/g101-gameplay.png", "max_changed_ratio": 0.02},
      {"name": "perf", "type": "json_threshold", "file": "artifacts/perf.json",
       "path": "p95_ms", "max": 24.0},
      {"name": "assets", "type": "asset_audit", "root": "."},
      {"name": "hud", "type": "ui_audit", "ui": "artifacts/ui.json", "min_font": 10}
    ]
  }

Usage:
  python tools/qa_gate.py --config qa.json
  python tools/qa_gate.py --config qa.json --out artifacts/qa
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import time
from pathlib import Path

try:
    from visual_diff import PngError, compare_files
except ImportError:  # imported as a module from another directory
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from visual_diff import PngError, compare_files

try:
    import asset_audit
    import playtest
    import project_graph
    import ui_audit
except ImportError:  # imported as a module from another directory
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import asset_audit
    import playtest
    import project_graph
    import ui_audit


def _resolve(value: str, base: Path) -> Path:
    expanded = os.path.expandvars(os.path.expanduser(value))
    path = Path(expanded)
    return path if path.is_absolute() else (base / path).resolve()


def _nested(data, dotted: str):
    current = data
    for part in dotted.split("."):
        if not isinstance(current, dict) or part not in current:
            return None
        current = current[part]
    return current


def _run_cmd(check: dict, root: Path) -> dict:
    cmd = check.get("cmd")
    if not isinstance(cmd, list) or not cmd:
        raise ValueError("cmd must be a non-empty JSON array")
    cwd = _resolve(str(check.get("cwd", ".")), root)
    timeout = float(check.get("timeout", 120.0))
    env = os.environ.copy()
    env["PYTHONIOENCODING"] = "utf-8"
    started = time.perf_counter()
    proc = subprocess.run(
        cmd,
        cwd=str(cwd),
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=timeout,
        env=env,
    )
    elapsed = (time.perf_counter() - started) * 1000.0
    expect_exit = check.get("expect_exit", 0)
    errors = []
    if proc.returncode != expect_exit:
        errors.append(f"exit {proc.returncode}, expected {expect_exit}")
    for needle in _as_list(check.get("stdout_contains")):
        if isinstance(needle, str) and needle not in proc.stdout:
            errors.append(f"stdout missing {needle!r}")
    for needle in _as_list(check.get("stderr_contains")):
        if isinstance(needle, str) and needle not in proc.stderr:
            errors.append(f"stderr missing {needle!r}")
    return {
        "status": "ok" if not errors else "failed",
        "errors": errors,
        "elapsed_ms": round(elapsed, 3),
        "exit_code": proc.returncode,
        "stdout_tail": proc.stdout[-4000:],
        "stderr_tail": proc.stderr[-4000:],
    }


def _as_list(value) -> list:
    if value is None:
        return []
    if isinstance(value, list):
        return value
    return [value]


def _run_visual(check: dict, root: Path) -> dict:
    baseline = _resolve(str(check["baseline"]), root)
    candidate = _resolve(str(check["candidate"]), root)
    threshold = int(check.get("threshold", 8))
    max_ratio = check.get("max_changed_ratio")
    result = compare_files(baseline, candidate, threshold)
    errors = []
    if max_ratio is not None and result["changed_ratio"] > float(max_ratio):
        errors.append(
            f"changed ratio {result['changed_ratio']:.4%} exceeds {float(max_ratio):.4%}"
        )
    return {"status": "ok" if not errors else "failed", "errors": errors, "visual": result}


def _run_json_threshold(check: dict, root: Path) -> dict:
    path = _resolve(str(check["file"]), root)
    data = json.loads(path.read_text(encoding="utf-8"))
    value = _nested(data, str(check["path"]))
    errors = []
    if not isinstance(value, (int, float)) or isinstance(value, bool):
        errors.append(f"{check['path']} is not numeric: {value!r}")
    else:
        if "min" in check and value < float(check["min"]):
            errors.append(f"{value} < min {check['min']}")
        if "max" in check and value > float(check["max"]):
            errors.append(f"{value} > max {check['max']}")
    return {"status": "ok" if not errors else "failed", "errors": errors, "value": value, "file": str(path)}


def _run_json_keys(check: dict, root: Path) -> dict:
    path = _resolve(str(check["file"]), root)
    data = json.loads(path.read_text(encoding="utf-8"))
    missing = [key for key in check.get("required", []) if not isinstance(data, dict) or key not in data]
    return {
        "status": "ok" if not missing else "failed",
        "errors": [f"missing key {key}" for key in missing],
        "file": str(path),
    }


def _run_telemetry(check: dict, root: Path) -> dict:
    path = _resolve(str(check["events"]), root)
    report = playtest.analyze_events(playtest.load_events(path), path.stem)
    metrics = report.get("metrics", {})
    errors = []
    for metric, bounds in (check.get("metrics") or {}).items():
        value = metrics.get(metric)
        if "equals" in bounds:
            if value != bounds["equals"]:
                errors.append(f"{metric}={value!r} != {bounds['equals']!r}")
            continue
        if not isinstance(value, (int, float)) or isinstance(value, bool):
            errors.append(f"metric {metric} is not numeric: {value!r}")
            continue
        if "min" in bounds and value < float(bounds["min"]):
            errors.append(f"{metric}={value} < min {bounds['min']}")
        if "max" in bounds and value > float(bounds["max"]):
            errors.append(f"{metric}={value} > max {bounds['max']}")
    if check.get("require_victory") and not metrics.get("victory"):
        errors.append("run did not reach victory")
    return {"status": "ok" if not errors else "failed", "errors": errors,
            "metrics": {key: metrics.get(key) for key in ("duration", "victory", "score", "kills",
                                                          "damage_taken", "accuracy", "waves_cleared")}}


def _run_ui_audit(check: dict, root: Path) -> dict:
    ui_path = _resolve(str(check["ui"]), root)
    controls, viewport = ui_audit._load_ui(ui_path)
    report = ui_audit.audit(
        controls,
        viewport=viewport,
        min_font=float(check.get("min_font", 12)),
        margin=float(check.get("margin", 8)),
        max_hud_ratio=float(check.get("max_hud_ratio", 0.30)),
        overlap_ratio=float(check.get("overlap_ratio", 0.30)),
        ignore_contained=bool(check.get("ignore_contained", True)),
    )
    return {"status": "ok" if report["ok"] else "failed",
            "errors": [f"{issue['kind']}: {issue.get('path', issue.get('a', ''))}"
                       for issue in report["issues"]],
            "ui": report}


def _run_asset_audit(check: dict, root: Path) -> dict:
    project = _resolve(str(check.get("root", ".")), root)
    report = asset_audit.audit(project, strict=bool(check.get("strict", False)))
    return {"status": "ok" if report["ok"] else "failed",
            "errors": [f"{item['kind']}: {item['path']}" for item in report["errors"]],
            "assets": {key: report.get(key) for key in ("actual_assets", "ledger_paths")}}


def _run_project_graph(check: dict, root: Path) -> dict:
    project = _resolve(str(check.get("root", ".")), root)
    report = project_graph.scan_project(project)
    problems = report["missing"] + report["cycles"] + check.get("required_orphans", [])
    ok = not report["missing"] and not report["cycles"]
    if check.get("forbid_orphans") and report["orphan_scenes"]:
        ok = False
        problems = problems + report["orphan_scenes"]
    return {"status": "ok" if ok else "failed",
            "errors": [str(item) for item in problems],
            "graph": {key: report.get(key) for key in ("nodes", "edges", "signals", "missing",
                                                        "cycles", "orphan_scenes")}}


def run_gate(config_path: Path | str, out_override: str | None = None) -> dict:
    config_path = Path(config_path).resolve()
    config = json.loads(config_path.read_text(encoding="utf-8"))
    root = config_path.parent
    if out_override:
        out_dir = _resolve(out_override, Path.cwd())
    else:
        out_dir = _resolve(str(config.get("out", "artifacts/qa")), root)
    out_dir.mkdir(parents=True, exist_ok=True)
    checks = config.get("checks")
    if not isinstance(checks, list) or not checks:
        raise ValueError("checks must be a non-empty array")
    results = []
    started = time.perf_counter()
    for index, check in enumerate(checks):
        if not isinstance(check, dict):
            raise ValueError(f"checks[{index}] must be an object")
        name = str(check.get("name") or f"check-{index + 1}")
        kind = check.get("type", "cmd")
        check_started = time.perf_counter()
        try:
            if kind == "cmd":
                detail = _run_cmd(check, root)
            elif kind == "visual_diff":
                detail = _run_visual(check, root)
            elif kind == "json_threshold":
                detail = _run_json_threshold(check, root)
            elif kind == "json_keys":
                detail = _run_json_keys(check, root)
            elif kind == "telemetry":
                detail = _run_telemetry(check, root)
            elif kind == "ui_audit":
                detail = _run_ui_audit(check, root)
            elif kind == "asset_audit":
                detail = _run_asset_audit(check, root)
            elif kind == "project_graph":
                detail = _run_project_graph(check, root)
            else:
                detail = {"status": "failed", "errors": [f"unknown check type {kind}"]}
        except (OSError, ValueError, KeyError, json.JSONDecodeError, subprocess.TimeoutExpired, PngError) as exc:
            detail = {"status": "error", "errors": [str(exc)]}
        detail["name"] = name
        detail["type"] = kind
        detail["duration_ms"] = round((time.perf_counter() - check_started) * 1000.0, 3)
        detail["required"] = bool(check.get("required", True))
        results.append(detail)
        marker = "PASS" if detail["status"] == "ok" else "FAIL"
        print(f"[{marker}] {name:20s} {kind:14s} {detail['duration_ms']:8.1f} ms")
        for error in detail.get("errors", []):
            print(f"       {error}")
    required_failed = [item for item in results if item["required"] and item["status"] != "ok"]
    report = {
        "name": config.get("name", config_path.stem),
        "ok": not required_failed,
        "config": str(config_path),
        "generated_at": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
        "duration_ms": round((time.perf_counter() - started) * 1000.0, 3),
        "checks": results,
        "failed": [item["name"] for item in required_failed],
    }
    report_path = out_dir / "qa-gate.json"
    report_path.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"\n{'QA gate PASS' if report['ok'] else 'QA gate FAIL'} -> {report_path}")
    return report


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", required=True)
    parser.add_argument("--out", default="")
    parser.add_argument("--list", action="store_true", help="list checks without running")
    args = parser.parse_args(argv)
    if args.list:
        config = json.loads(Path(args.config).read_text(encoding="utf-8"))
        for check in config.get("checks", []):
            print(f"{check.get('name', '?'):20s} {check.get('type', 'cmd')}")
        return 0
    try:
        report = run_gate(args.config, args.out or None)
    except (OSError, ValueError, json.JSONDecodeError) as exc:
        print(f"qa_gate: {exc}", file=sys.stderr)
        return 2
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
