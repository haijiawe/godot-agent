#!/usr/bin/env python3
"""Run the core Godot editor acceptance suite, optionally in parallel.

Each case is still a standalone ``tests/g*.py`` driver. The matrix only adds a
small scheduler, per-case logs, a stable evidence directory, and one JSON
summary. Keeping the drivers standalone means a failure can always be rerun by
copying the printed command.
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor, as_completed
from dataclasses import asdict, dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
from harness import DEFAULT_EXE  # noqa: E402


@dataclass(frozen=True)
class Case:
    name: str
    script: str
    timeout: float
    extra: tuple[str, ...] = ()
    evidence_name: str = ""


CASES: tuple[Case, ...] = (
    Case("g166-layout", "tests/g166_workbench_layout.py", 180.0,
         ("--headful",), "g166"),
    Case("g168-context", "tests/g168_chat_context.py", 180.0,
         ("--headful",), "g168"),
    Case("g171-provider", "tests/g171_provider_settings.py", 180.0, (), "g171"),
    Case("g173-picker", "tests/g173_chat_model_picker.py", 240.0, (), "g173"),
    Case("g179-drop", "tests/g179_artifact_drop.py", 240.0, (), "g179"),
)


@dataclass
class Result:
    name: str
    returncode: int
    duration: float
    log: str
    command: list[str]

    @property
    def passed(self) -> bool:
        return self.returncode == 0


def _tail(text: str, limit: int = 5000) -> str:
    return text[-limit:] if len(text) > limit else text


def run_case(case: Case, exe: Path, evidence_root: Path, log_root: Path) -> Result:
    evidence = evidence_root / (case.evidence_name or case.name)
    evidence.mkdir(parents=True, exist_ok=True)
    log_path = log_root / f"{case.name}.log"
    command = [
        sys.executable,
        str(ROOT / case.script),
        "--exe", str(exe),
        "--timeout", str(case.timeout),
        *case.extra,
        "--evidence-dir", str(evidence),
    ]
    started = time.monotonic()
    try:
        completed = subprocess.run(
            command,
            cwd=ROOT,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=case.timeout + 60.0,
        )
        returncode = completed.returncode
        output = (completed.stdout or "") + (completed.stderr or "")
    except subprocess.TimeoutExpired as exc:
        returncode = 124
        stdout = exc.stdout.decode("utf-8", "replace") if isinstance(exc.stdout, bytes) else (exc.stdout or "")
        stderr = exc.stderr.decode("utf-8", "replace") if isinstance(exc.stderr, bytes) else (exc.stderr or "")
        output = f"{stdout}{stderr}\nMATRIX_TIMEOUT after {case.timeout + 60.0:.0f}s"
    log_path.write_text(output, encoding="utf-8", errors="replace")
    return Result(
        name=case.name,
        returncode=returncode,
        duration=time.monotonic() - started,
        log=str(log_path),
        command=command,
    )


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--jobs", type=int, default=2,
                        help="Number of cases to run concurrently (default: 2).")
    parser.add_argument("--serial", action="store_true", help="Alias for --jobs 1.")
    parser.add_argument("--only", action="append", default=[],
                        help="Run only the named case; repeatable.")
    parser.add_argument("--list", action="store_true", help="List cases and exit.")
    parser.add_argument("--evidence-root", type=Path,
                        default=ROOT / "docs" / "evidence" / "g181" / "matrix")
    parser.add_argument("--report", type=Path,
                        default=ROOT / "docs" / "evidence" / "g181" / "matrix" / "report.json")
    args = parser.parse_args()

    if args.list:
        for case in CASES:
            print(f"{case.name:16} {case.script}  timeout={case.timeout:.0f}s")
        return 0

    selected = [case for case in CASES if not args.only or case.name in args.only]
    unknown = sorted(set(args.only) - {case.name for case in CASES})
    if unknown:
        parser.error(f"unknown case(s): {', '.join(unknown)}")
    if not selected:
        parser.error("no cases selected")
    if not args.exe.exists():
        print(f"MATRIX_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2

    jobs = 1 if args.serial else max(1, min(args.jobs, 4))
    log_root = args.report.parent / "logs"
    log_root.mkdir(parents=True, exist_ok=True)
    evidence_root = args.evidence_root
    evidence_root.mkdir(parents=True, exist_ok=True)

    started = time.monotonic()
    results: list[Result] = []
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        futures = {
            pool.submit(run_case, case, args.exe, evidence_root, log_root): case
            for case in selected
        }
        for future in as_completed(futures):
            result = future.result()
            results.append(result)
            status = "PASS" if result.passed else "FAIL"
            print(f"MATRIX_{status}={result.name} {result.duration:.1f}s {result.log}")
            if not result.passed:
                print(_tail(Path(result.log).read_text(encoding="utf-8", errors="replace")))

    wall = time.monotonic() - started
    results.sort(key=lambda item: item.name)
    failures = [result for result in results if not result.passed]
    report = {
        "exe": str(args.exe),
        "jobs": jobs,
        "wall_seconds": round(wall, 2),
        "sum_seconds": round(sum(result.duration for result in results), 2),
        "passed": len(results) - len(failures),
        "failed": len(failures),
        "results": [asdict(result) for result in results],
    }
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")

    print(f"MATRIX_SUMMARY passed={report['passed']} failed={report['failed']} "
          f"wall={wall:.1f}s sum={report['sum_seconds']:.1f}s jobs={jobs}")
    print(f"MATRIX_REPORT={args.report}")
    if failures:
        print("MATRIX_FAILED=" + ",".join(result.name for result in failures))
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
