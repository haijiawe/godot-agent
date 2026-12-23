#!/usr/bin/env python3
"""Aggregate runner for the Agent probe suite.

Each probe under ``tests/`` is a standalone acceptance script that drives a real
engine binary. They grew one at a time, so their command lines differ: most take
``--exe``, a few are plain ``unittest`` entry points that reject it. The runner
asks each probe for its own ``--help`` and only passes the flags it declares,
so adding a probe needs no registration.

Isolation: by default every probe gets its own temporary ``APPDATA`` /
``LOCALAPPDATA``, so the engine's ``user://`` store is created fresh and thrown
away. Without this, probes read and write the same real user directory, and the
suite turns red on a machine just because that directory filled up.

Standard library only.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parent
DEFAULT_EXE = Path(os.environ.get("AGENT_TEST_EXE", r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe"))

SKIP_FILES = {"harness.py", "__init__.py", "run_all.py"}

TIMINGS = ROOT / "timings.json"
FAST_SECONDS = 60.0

# Probes that only mean something against a live model relay and run for tens of
# minutes on purpose (g291 20-30 min, g296 40+ min). Running them inside the
# default sweep only produces a timeout that hides every real result, so they are
# excluded here and reported as skipped with this reason; --manual runs them.
MANUAL_PROBES = {
    "g291_agent_game": "real-model long run (~20-30 min): python tests/g291_agent_game.py --endpoint <relay>",
    "g296_team_game": "real-model long run (~40 min): python tests/g296_team_game.py --endpoint <relay>",
    "g310_shot_context": "one-off screenshot driver; needs a prepared project and a desktop",
    "g311_stepwise": "one-off screenshot driver; needs a prepared project and a desktop",
    "g400_ui_input": "one-off UI probe against the g314 scratch project; not an isolated acceptance test",
}

# Probes that legitimately outlive the 180 s default: g267 compiles a real C++
# GDExtension with scons (600 s budget in its own loop), g298 is a 200-round soak
# of a long-lived editor process. Keep the default for everything else.
PROBE_TIMEOUTS = {
    "g267_gdextension_build.py": 600.0,
    "g298_soak.py": 300.0,
}

# A probe that launches the engine is the slow layer; one that only parses text
# or exercises a pure module stays in the fast tier.
ENGINE_MARKERS = (
    "DEFAULT_EXE",
    "godot.windows",
    "godot.exe",
    "--headless",
    "Popen(",
    "subprocess.run",
    "harness.",
)

ERROR_HINTS = (
    "RuntimeError:",
    "AssertionError",
    "Traceback (most recent call last)",
    "error:",
    "Error:",
    "FAIL",
    "does not pass",
    "missing ",
)


@dataclass
class Result:
    name: str
    code: int
    seconds: float
    error: str = ""
    log: Path | None = None
    output: str = field(default="", repr=False)
    skip: str = ""


SKIP_PREFIX = "PROBE_SKIP="


def skip_reason(output: str) -> str:
    """A probe that cannot run here says so with PROBE_SKIP=<why>, not with a pass.

    The distinction matters: a skipped probe proves nothing, so the summary has to
    count it apart from both green and red instead of quietly inflating the pass
    count.
    """
    for line in output.splitlines():
        if line.startswith(SKIP_PREFIX):
            return line[len(SKIP_PREFIX):].strip() or "unspecified"
    return ""


def discover(pattern: str | None) -> list[Path]:
    probes = [
        path
        for path in sorted(ROOT.glob("*.py"))
        if path.name not in SKIP_FILES and not path.name.startswith("_")
    ]
    if pattern:
        regex = re.compile(pattern)
        probes = [path for path in probes if regex.search(path.stem)]
    return probes


def uses_engine(path: Path) -> bool:
    text = path.read_text(encoding="utf-8", errors="replace")
    return any(marker in text for marker in ENGINE_MARKERS)


def load_timings() -> dict[str, float]:
    """Durations recorded by an earlier run, keyed by probe stem."""
    if not TIMINGS.exists():
        return {}
    try:
        raw = json.loads(TIMINGS.read_text(encoding="utf-8"))
    except Exception:
        return {}
    return {str(name): float(value) for name, value in raw.items()}


def fast_subset(probes: list[Path]) -> list[Path]:
    """Probes cheap enough for every commit.

    Once a full run has recorded durations, "fast" means measured fast; before
    that it falls back to "does not launch the engine", which is honest but
    almost empty because nearly every probe here drives a real binary.
    """
    timings = load_timings()
    if timings:
        return [path for path in probes if timings.get(path.stem, 1e9) <= FAST_SECONDS]
    return [path for path in probes if not uses_engine(path)]


def declared_flags(path: Path) -> set[str]:
    """Ask the probe what it accepts instead of assuming a shared contract."""
    try:
        done = subprocess.run(
            [sys.executable, str(path), "--help"],
            capture_output=True,
            text=True,
            timeout=60,
            cwd=str(ROOT),
        )
    except Exception:
        return set()
    text = (done.stdout or "") + (done.stderr or "")
    return set(re.findall(r"--[a-z][a-z0-9-]+", text))


def probe_argv(path: Path, exe: Path, flags: set[str]) -> list[str]:
    argv = [sys.executable, str(path)]
    if "--exe" in flags:
        argv += ["--exe", str(exe)]
    return argv


def isolated_env(root: Path, exe: Path | None = None) -> dict[str, str]:
    env = os.environ.copy()
    # The acceptance fixtures assert the Chinese UI. On Windows the OS locale
    # supplies zh_CN; on POSIX Godot reads LANG directly, so pin it here once
    # instead of threading --language through every probe (g402 overrides it
    # explicitly with --language en).
    if os.name != "nt":
        env["LANG"] = "zh_CN.UTF-8"
        env["LANGUAGE"] = "zh_CN"
    env.setdefault("USER", env.get("USERNAME", "runner"))
    env.setdefault("USERNAME", env.get("USER", "runner"))
    tmp_dir = root / "tmp"
    tmp_dir.mkdir(parents=True, exist_ok=True)
    env["TEMP"] = str(tmp_dir)
    env["TMP"] = str(tmp_dir)
    if exe is not None:
        env["AGENT_TEST_EXE"] = str(exe)
    real_appdata = os.environ.get("APPDATA", "")
    # Godot derives user:// from these on Windows and XDG paths elsewhere.
    env["APPDATA"] = str(root / "appdata")
    env["LOCALAPPDATA"] = str(root / "localappdata")
    env["XDG_DATA_HOME"] = str(root / "xdg_data")
    env["XDG_CONFIG_HOME"] = str(root / "xdg_config")
    env["XDG_CACHE_HOME"] = str(root / "xdg_cache")
    for key in ("APPDATA", "LOCALAPPDATA", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME"):
        Path(env[key]).mkdir(parents=True, exist_ok=True)
    # Export templates are installed machine-wide and read-only for a probe;
    # hiding them behind the isolated APPDATA turned g101_export/g81 into skips.
    if real_appdata:
        real_templates = Path(real_appdata) / "Godot" / "export_templates"
        link = Path(env["APPDATA"]) / "Godot" / "export_templates"
        if real_templates.is_dir() and not link.exists():
            link.parent.mkdir(parents=True, exist_ok=True)
            try:
                os.symlink(real_templates, link, target_is_directory=True)
            except OSError:
                subprocess.run(
                    ["cmd", "/c", "mklink", "/J", str(link), str(real_templates)],
                    capture_output=True,
                )
    # A live model relay can be handed to the isolated appdata explicitly:
    # AGENT_PROBE_LLM_SETTINGS=<editor_settings-*.tres> seeds Godot's settings file
    # so the headful dock probes (g316-g328) and real-model probes see an endpoint.
    seed = os.environ.get("AGENT_PROBE_LLM_SETTINGS", "")
    if seed and Path(seed).is_file():
        godot_dir = Path(env["APPDATA"]) / "Godot"
        godot_dir.mkdir(parents=True, exist_ok=True)
        target = godot_dir / "editor_settings-4.8.tres"
        if not target.exists():
            shutil.copyfile(seed, target)
    return env


def first_error(output: str) -> str:
    lines = [line.strip() for line in output.splitlines() if line.strip()]
    for line in reversed(lines):
        if any(hint in line for hint in ERROR_HINTS):
            return line[:300]
    return lines[-1][:300] if lines else ""


def kill_tree(pid: int) -> None:
    """A probe starts an engine child; killing the python probe alone orphans it."""
    if os.name == "nt":
        subprocess.run(["taskkill", "/F", "/T", "/PID", str(pid)], capture_output=True)
        return
    try:
        os.killpg(os.getpgid(pid), 9)
    except Exception:
        pass


def run_one(path: Path, exe: Path, timeout: float, isolate: bool, log_dir: Path) -> Result:
    timeout = max(timeout, PROBE_TIMEOUTS.get(path.name, 0.0))
    flags = declared_flags(path)
    argv = probe_argv(path, exe, flags)
    env = os.environ.copy()
    tmp_root: Path | None = None
    if isolate:
        tmp_root = Path(tempfile.mkdtemp(prefix=f"probe-{path.stem[:24]}-"))
        env = isolated_env(tmp_root, exe)
    started = time.monotonic()
    output = ""
    code = -3
    try:
        popen_kwargs = {}
        if os.name == "nt":
            popen_kwargs["creationflags"] = 0x00000200  # CREATE_NEW_PROCESS_GROUP
        else:
            popen_kwargs["start_new_session"] = True
        proc = subprocess.Popen(
            argv,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            cwd=str(ROOT),
            env=env,
            **popen_kwargs,
        )
        try:
            output, _ = proc.communicate(timeout=timeout)
            code = proc.returncode
        except subprocess.TimeoutExpired:
            kill_tree(proc.pid)
            try:
                output, _ = proc.communicate(timeout=30)
            except Exception:
                output = ""
            code = -1
            output = (output or "") + f"\nTIMEOUT after {timeout}s\n"
    except Exception as exc:  # noqa: BLE001 - one probe must not stop the run
        output = f"launcher error: {exc}\n"
        code = -2
    output = output or ""
    seconds = time.monotonic() - started
    log_path = log_dir / f"{path.stem}.log"
    log_path.write_text(output, encoding="utf-8", errors="replace")
    if tmp_root is not None:
        import shutil

        shutil.rmtree(tmp_root, ignore_errors=True)
    return Result(
        name=path.stem,
        code=code,
        seconds=seconds,
        error="" if code == 0 else first_error(output),
        log=log_path,
        output=output,
        skip=skip_reason(output) if code == 0 else "",
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Run the Agent probe suite and report one red list.")
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--filter", default=None, help="regular expression on probe file stem")
    parser.add_argument("-j", "--jobs", type=int, default=1, help="parallel probes; each one is a full engine process")
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--fast", action="store_true", help="only the cheap tier (see fast_subset)")
    parser.add_argument("--shard", default=None, help="run one slice, e.g. 1/4")
    parser.add_argument("--record-timings", action="store_true", help="write tests/timings.json from this run")
    parser.add_argument("--no-isolate", action="store_true", help="let probes use the real user data directory")
    parser.add_argument("--list", action="store_true")
    parser.add_argument("--manual", action="store_true", help="also run the long real-model probes (see MANUAL_PROBES)")
    parser.add_argument("--log-dir", type=Path, default=None)
    parser.add_argument("--report", type=Path, default=None, help="write the JSON summary here")
    parser.add_argument("--fail-fast", action="store_true")
    args = parser.parse_args()
    # Probes run in their own project directories and with a rewritten environment,
    # so a relative --exe would resolve against the wrong cwd and surface as a
    # bare FileNotFoundError. Pin it to an absolute path once, here.
    args.exe = args.exe.expanduser().resolve()

    probes = discover(args.filter)
    manual = [path for path in probes if path.stem in MANUAL_PROBES]
    if args.manual:
        manual = []
    else:
        probes = [path for path in probes if path.stem not in MANUAL_PROBES]
    if args.fast:
        probes = fast_subset(probes)
    if args.shard:
        try:
            index, count = (int(part) for part in args.shard.split("/"))
        except ValueError:
            print("RUN_ERROR=--shard wants INDEX/COUNT such as 1/4", file=sys.stderr)
            return 2
        if not 1 <= index <= count:
            print("RUN_ERROR=--shard index out of range", file=sys.stderr)
            return 2
        probes = [path for position, path in enumerate(probes) if position % count == index - 1]
    if not probes and not manual:
        print("RUN_ERROR=no probes matched", file=sys.stderr)
        return 2
    if args.list:
        for path in probes + manual:
            print(path.stem)
        print(f"RUN_LIST={len(probes) + len(manual)}")
        return 0

    exe_missing = not args.exe.exists()
    if exe_missing:
        probes = [path for path in probes if "--exe" not in declared_flags(path)]
        print(f"RUN_WARNING=missing executable, running the {len(probes)} engine-free probes", file=sys.stderr)
        if not probes:
            return 2

    log_dir = args.log_dir or Path(tempfile.mkdtemp(prefix="probe-logs-"))
    log_dir.mkdir(parents=True, exist_ok=True)
    if args.jobs > 1:
        print(
            f"RUN_NOTE=jobs={args.jobs}: every probe starts its own engine process; "
            "more than 2-3 will starve the machine you are working on",
            file=sys.stderr,
        )
    print(f"RUN_START probes={len(probes)} jobs={args.jobs} isolate={not args.no_isolate} logs={log_dir}")

    results: list[Result] = [
        Result(name=path.stem, code=0, seconds=0.0, skip=MANUAL_PROBES[path.stem])
        for path in manual
    ]
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
        futures = {
            pool.submit(run_one, path, args.exe, args.timeout, not args.no_isolate, log_dir): path
            for path in probes
        }
        for future in concurrent.futures.as_completed(futures):
            result = future.result()
            results.append(result)
            if result.skip:
                print(f"RUN_SKIP={result.name} {result.seconds:.1f}s :: {result.skip}", flush=True)
            elif result.code == 0:
                print(f"RUN_PASS={result.name} {result.seconds:.1f}s", flush=True)
            else:
                print(f"RUN_FAIL={result.name} code={result.code} {result.seconds:.1f}s :: {result.error}", flush=True)
                if args.fail_fast:
                    for pending in futures:
                        pending.cancel()
                    break

    results.sort(key=lambda item: item.name)
    skipped = [item for item in results if item.skip]
    failed = [item for item in results if item.code != 0]
    passed = len(results) - len(failed) - len(skipped)
    print("")
    if skipped:
        print("SKIPPED (not evidence of anything, listed apart on purpose)")
        for item in skipped:
            print(f"  {item.name}: {item.skip}")
    if failed:
        print("RED LIST")
        for item in failed:
            print(f"  {item.name}: code={item.code} {item.seconds:.1f}s")
            print(f"    {item.error}")
            print(f"    log: {item.log}")
    print(f"RUN_SUMMARY={passed}/{len(results)} failed={len(failed)} skipped={len(skipped)} logs={log_dir}")

    if args.report:
        payload = {
            "passed": passed,
            "total": len(results),
            "failed": len(failed),
            "skipped": len(skipped),
            "isolated": not args.no_isolate,
            "probes": [
                {
                    "name": item.name,
                    "code": item.code,
                    "seconds": round(item.seconds, 1),
                    "skip": item.skip,
                    "error": item.error,
                }
                for item in results
            ],
        }
        args.report.write_text(json.dumps(payload, indent=2), encoding="utf-8")
        print(f"RUN_REPORT={args.report}")
    if args.record_timings:
        merged = load_timings()
        merged.update({item.name: round(item.seconds, 1) for item in results})
        TIMINGS.write_text(json.dumps(dict(sorted(merged.items())), indent=1), encoding="utf-8")
        print(f"RUN_TIMINGS={TIMINGS}")
    return 0 if not failed else 1


if __name__ == "__main__":
    sys.exit(main())