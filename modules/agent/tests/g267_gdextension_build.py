#!/usr/bin/env python3
"""G267 acceptance: engine.build compiles a real godot-cpp GDExtension and loads it."""

from __future__ import annotations

import argparse
import os
import shutil
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PASSED = 0
FAILED = 0


def check(name: str, condition: bool, detail: object = "") -> None:
    global PASSED, FAILED
    if condition:
        PASSED += 1
        print(f"PASS {name}")
    else:
        FAILED += 1
        print(f"FAIL {name} {detail}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--godot-cpp", type=Path, default=Path(os.environ.get("GODOT_CPP_PATH", r"D:\Dev\godot-cpp")))
    args = parser.parse_args()

    if not (args.godot_cpp / "SConstruct").is_file():
        print(f"SKIP godot-cpp checkout not found: {args.godot_cpp}")
        return 0

    os.environ["GODOT_CPP_PATH"] = str(args.godot_cpp)
    root = Path(tempfile.mkdtemp(prefix="g267-gdextension-"))
    project = root / "project"
    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g267-gdextension", project,
                        ignore=shutil.ignore_patterns(".godot", "bin"))
        with V2Engine(exe=args.exe, project=project, token="g267build") as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            detected = engine.tool("engine.build", {"action": "detect"})["data"]
            entries = detected.get("gdextension", [])
            check("detect finds the extension manifest", len(entries) == 1, detected)
            check("detect reads the entry symbol",
                  entries and entries[0].get("entry_symbol") == "g267_probe_init", entries)
            check("detect resolves the GDExtension profile",
                  detected.get("profiles", {}).get("gdextension", {}).get("ok") is True, detected)
            libraries = entries[0].get("libraries", []) if entries else []
            check("detect reports the library before build",
                  libraries and libraries[0].get("exists") is False, libraries)

            started = engine.tool("engine.build", {
                "action": "start", "pipeline": "gdextension",
            })["data"]
            job_id = int(started.get("job_id", 0))
            check("gdextension start returns a job id", job_id > 0, started)
            status = ""
            last = {}
            deadline = time.monotonic() + 600
            while time.monotonic() < deadline:
                last = engine.tool("engine.build", {"action": "status", "job_id": job_id})["data"]
                status = str(last.get("status", ""))
                if status in {"ok", "failed", "cancelled"}:
                    break
                time.sleep(0.5)
            check("gdextension build exits successfully", status == "ok", last)
            artifacts = last.get("artifacts", [])
            check("gdextension build reports a fresh artifact",
                  last.get("artifacts_ok") is True
                  and any(item.get("fresh") is True for item in artifacts), last)
            check("gdextension build names the platform DLL",
                  any(str(item.get("path", "")).endswith("g267_probe.windows.editor.x86_64.dll")
                      for item in artifacts), artifacts)
            check("gdextension build log has a completion marker",
                  "done building targets" in str(last.get("log_tail", "")), last.get("log_tail"))

        with V2Engine(exe=args.exe, project=project, token="g267load") as engine:
            loaded = engine.tool("engine.classdb", {
                "action": "list", "query": "G267Probe",
            })["data"]
            classes = loaded.get("classes", [])
            check("the built extension registers G267Probe", loaded.get("matched") == 1, loaded)
            check("G267Probe inherits RefCounted",
                  classes and classes[0].get("inherits") == "RefCounted", classes)

        print(f"RESULT passed={PASSED} failed={FAILED}")
        return 0 if FAILED == 0 else 1
    finally:
        shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
