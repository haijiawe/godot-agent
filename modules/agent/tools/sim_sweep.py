#!/usr/bin/env python3
"""Run a batch of headless game simulations and aggregate their metrics.

This is deliberately a sidecar: it never starts the editor, never touches the
engine module, and never pretends a simulation is a human playtest.  A config
names the command, an optional result JSON path, a seed list and the metrics to
compare.

Example (G101):
  {
    "seeds": [1, 2, 3],
    "cmd": [".../NullSignal.exe", "--", "--g101-autoplay", "--seed", "{seed}"],
    "result": "%APPDATA%/Godot/app_userdata/Null Signal G101/g101_autoplay.json",
    "metrics": ["run_time", "hp", "victory", "wave"],
    "out": "reports/g101-sim"
  }

Usage:
  python tools/sim_sweep.py --config sim.json
  python tools/sim_sweep.py --config sim.json --out reports/sim
"""

from __future__ import annotations

import argparse
import csv
import json
import os
import subprocess
import sys
import time
from pathlib import Path

DEFAULT_TIMEOUT = 120.0


def _expand(value, values: dict):
    if isinstance(value, str):
        try:
            return value.format(**values)
        except (KeyError, IndexError, ValueError):
            return value
    if isinstance(value, list):
        return [_expand(item, values) for item in value]
    if isinstance(value, dict):
        return {key: _expand(item, values) for key, item in value.items()}
    return value


def _resolve_path(value: str, base: Path) -> Path:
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


def _read_result(path: Path, stdout: str) -> dict | None:
    if path.is_file():
        try:
            return json.loads(path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            pass
    # Fallback: last JSON object printed on stdout.
    for line in reversed(stdout.splitlines()):
        line = line.strip()
        if not line.startswith("{"):
            continue
        try:
            value = json.loads(line)
        except json.JSONDecodeError:
            continue
        if isinstance(value, dict):
            return value
    return None


def _aggregate(records: list[dict], metrics: list[str]) -> dict:
    summary: dict = {"runs": len(records), "ok": 0, "failed": 0, "metrics": {}}
    for record in records:
        if record["status"] == "ok":
            summary["ok"] += 1
        else:
            summary["failed"] += 1
    for metric in metrics:
        values = []
        for record in records:
            value = record.get("metrics", {}).get(metric)
            if isinstance(value, (int, float)) and not isinstance(value, bool):
                values.append(float(value))
        if not values:
            summary["metrics"][metric] = {"count": 0, "min": None, "max": None, "mean": None}
            continue
        summary["metrics"][metric] = {
            "count": len(values),
            "min": min(values),
            "max": max(values),
            "mean": sum(values) / len(values),
        }
    return summary


def run_config(config_path: Path | str, out_override: str | None = None) -> dict:
    config_path = Path(config_path).resolve()
    config = json.loads(config_path.read_text(encoding="utf-8"))
    root = config_path.parent
    defaults = dict(config.get("defaults", {}))
    for key, value in config.items():
        if key not in {"runs", "seeds", "metrics", "out", "timeout", "defaults"}:
            defaults.setdefault(key, value)
    metrics = list(config.get("metrics", []))
    runs = config.get("runs")
    if not runs:
        runs = []
        for seed in config.get("seeds", []):
            spec = dict(defaults)
            spec["seed"] = seed
            runs.append(spec)
        for entry in config.get("grid", []):
            if not isinstance(entry, dict):
                raise ValueError("grid entries must be objects")
            spec = dict(defaults)
            spec.update(entry)
            runs.append(spec)
    if not runs:
        raise ValueError("config needs `runs`, `seeds` or `grid`")
    out_dir = _resolve_path(out_override or config.get("out", "reports/sim"), root)
    out_dir.mkdir(parents=True, exist_ok=True)
    log_dir = out_dir / "logs"
    log_dir.mkdir(exist_ok=True)

    records: list[dict] = []
    seen_ids: set[str] = set()
    for index, raw in enumerate(runs):
        spec = dict(defaults)
        spec.update(raw)
        seed = spec.get("seed", index + 1)
        params = dict(spec.get("params", {}))
        values = dict(params)
        values["seed"] = seed
        run_id = str(spec.get("id") or f"seed-{seed}")
        if run_id in seen_ids:
            raise ValueError(f"duplicate run id: {run_id}")
        seen_ids.add(run_id)
        cmd = _expand(spec.get("cmd"), values)
        if not isinstance(cmd, list) or not cmd:
            raise ValueError(f"run {run_id}: cmd must be a non-empty JSON array")
        cwd = _resolve_path(str(spec.get("cwd", ".")), root)
        timeout = float(spec.get("timeout", config.get("timeout", DEFAULT_TIMEOUT)))
        result_path = spec.get("result")
        result_file = _resolve_path(str(_expand(result_path, values)), cwd) if result_path else None
        env = os.environ.copy()
        env["PYTHONIOENCODING"] = "utf-8"
        started = time.perf_counter()
        stdout = ""
        stderr = ""
        exit_code = None
        status = "ok"
        error = ""
        try:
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
            stdout, stderr = proc.stdout, proc.stderr
            exit_code = proc.returncode
            if proc.returncode != 0:
                status = "failed"
                error = f"exit {proc.returncode}"
        except subprocess.TimeoutExpired as exc:
            stdout = (exc.stdout or "") if isinstance(exc.stdout, str) else ""
            stderr = (exc.stderr or "") if isinstance(exc.stderr, str) else ""
            status = "timeout"
            error = f"timeout after {timeout:.1f}s"
        except OSError as exc:
            status = "failed"
            error = str(exc)
        elapsed_ms = (time.perf_counter() - started) * 1000.0
        result = _read_result(result_file, stdout) if result_file else _read_result(Path("/nonexistent"), stdout)
        if result is None and status == "ok":
            status = "no_result"
            error = "no result JSON"
        values = {}
        if isinstance(result, dict):
            for metric in metrics:
                value = _nested(result, metric)
                if value is None:
                    status = "missing_metric"
                    error = f"missing metric {metric}"
                else:
                    values[metric] = value
        (log_dir / f"{run_id}.stdout.log").write_text(stdout, encoding="utf-8")
        (log_dir / f"{run_id}.stderr.log").write_text(stderr, encoding="utf-8")
        records.append(
            {
                "id": run_id,
                "seed": seed,
                "params": params,
                "cmd": cmd,
                "cwd": str(cwd),
                "status": status,
                "error": error,
                "exit_code": exit_code,
                "elapsed_ms": round(elapsed_ms, 3),
                "metrics": values,
                "result_path": str(result_file) if result_file else "",
            }
        )
        print(f"[{run_id}] {status:13s} {elapsed_ms:8.0f} ms  {values}")

    summary = _aggregate(records, metrics)
    summary["config"] = str(config_path)
    summary["generated_at"] = time.strftime("%Y-%m-%dT%H:%M:%S%z")
    (out_dir / "runs.json").write_text(json.dumps(records, ensure_ascii=False, indent=2), encoding="utf-8")
    (out_dir / "summary.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")
    with (out_dir / "summary.csv").open("w", encoding="utf-8", newline="") as handle:
        writer = csv.writer(handle)
        writer.writerow(["id", "status", "exit_code", "elapsed_ms"] + metrics)
        for record in records:
            writer.writerow(
                [record["id"], record["status"], record["exit_code"], record["elapsed_ms"]]
                + [record["metrics"].get(metric, "") for metric in metrics]
            )
    print(f"\n{summary['ok']}/{summary['runs']} runs ok -> {out_dir}")
    for metric, stats in summary["metrics"].items():
        print(f"  {metric:14s} min={stats['min']} max={stats['max']} mean={stats['mean']}")
    return summary


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", required=True)
    parser.add_argument("--out", default="")
    args = parser.parse_args(argv)
    try:
        summary = run_config(args.config, args.out or None)
    except (OSError, ValueError, json.JSONDecodeError) as exc:
        print(f"sim_sweep: {exc}", file=sys.stderr)
        return 2
    return 0 if summary["failed"] == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
