#!/usr/bin/env python3
"""G266 acceptance: engine.build detects and builds C# / GDExtension projects."""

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
    if os.name != "nt":
        print("PROBE_SKIP=fixture validates the Windows dotnet/GDExtension build chain")
        return 0
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g266-build-"))
    project = root / "project"
    try:
        shutil.copytree(
            REPO / "tests" / "fixtures" / "g266-build-project",
            project,
            ignore=shutil.ignore_patterns(".godot", "obj", "bin/Debug"),
        )
        with V2Engine(exe=args.exe, project=project, token="g266build") as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            detected = engine.tool("engine.build", {"action": "detect"})["data"]
            csharp = detected.get("csharp", [])
            gdextension = detected.get("gdextension", [])
            check("detect finds the csproj", len(csharp) == 1, detected)
            check(
                "detect reads the target framework", csharp and csharp[0].get("target_framework") == "net11.0", csharp
            )
            check(
                "detect does not mistake a plain SDK project for Godot.NET.Sdk",
                csharp and csharp[0].get("godot_sdk") is False,
                csharp,
            )
            check("detect finds the gdextension", len(gdextension) == 1, detected)
            check(
                "detect reads entry_symbol",
                gdextension and gdextension[0].get("entry_symbol") == "g266_probe_init",
                gdextension,
            )
            libraries = gdextension[0].get("libraries", []) if gdextension else []
            check("detect finds both platform libraries", len(libraries) == 2, libraries)
            check(
                "detect verifies the debug library exists",
                any(item.get("key") == "windows.debug.x86_64" and item.get("exists") is True for item in libraries),
                libraries,
            )
            check(
                "detect verifies the release library is absent",
                any(item.get("key") == "windows.release.x86_64" and item.get("exists") is False for item in libraries),
                libraries,
            )
            toolchains = detected.get("toolchains", {})
            check("detect finds dotnet", toolchains.get("dotnet", {}).get("found") is True, toolchains)
            check(
                "detect reports a dotnet version",
                bool(toolchains.get("dotnet", {}).get("version")),
                toolchains.get("dotnet"),
            )
            check("detect finds scons", toolchains.get("scons", {}).get("found") is True, toolchains)
            profiles = detected.get("profiles", {})
            check("detect resolves the dotnet profile", profiles.get("dotnet", {}).get("ok") is True, profiles)
            check(
                "detect resolves the gdextension profile", profiles.get("gdextension", {}).get("ok") is True, profiles
            )

            dry = engine.tool(
                "engine.build",
                {
                    "action": "start",
                    "pipeline": "dotnet",
                },
                dry_run=True,
            )["data"]
            check("dotnet dry-run does not start a job", dry.get("would_start") is True, dry)
            check(
                "dotnet dry-run previews dotnet build",
                "dotnet" in str(dry.get("command", "")) and "G266Build.csproj" in str(dry.get("command", "")),
                dry,
            )
            check(
                "dotnet dry-run uses an automatic config marker",
                str(dry.get("config_path", "")) == "<auto:dotnet>",
                dry,
            )

            started = engine.tool(
                "engine.build",
                {
                    "action": "start",
                    "pipeline": "dotnet",
                },
            )["data"]
            job_id = int(started.get("job_id", 0))
            check("dotnet start returns a job id", job_id > 0, started)
            status = ""
            last = {}
            deadline = time.monotonic() + 120
            while time.monotonic() < deadline:
                last = engine.tool("engine.build", {"action": "status", "job_id": job_id})["data"]
                status = str(last.get("status", ""))
                if status in {"ok", "failed", "cancelled"}:
                    break
                time.sleep(0.25)
            check("dotnet build exits successfully", status == "ok", last)
            check(
                "dotnet build reports its output DLL",
                last.get("artifacts_ok") is True
                and any(str(item.get("path", "")).endswith("G266Build.dll") for item in last.get("artifacts", [])),
                last,
            )
            check(
                "dotnet build log names the project", "G266Build" in str(last.get("log_tail", "")), last.get("log_tail")
            )
            check(
                "dotnet build log has a completion marker",
                any(
                    marker in str(last.get("log_tail", "")) for marker in ("Build succeeded", "已成功生成", "生成成功")
                ),
                last.get("log_tail"),
            )

            gdry = engine.tool(
                "engine.build",
                {
                    "action": "start",
                    "pipeline": "gdextension",
                },
                dry_run=True,
            )["data"]
            check("gdextension dry-run previews scons", "scons" in str(gdry.get("command", "")), gdry)
            check(
                "gdextension dry-run uses the project directory",
                Path(str(gdry.get("cwd", ""))).resolve() == project.resolve(),
                gdry,
            )

            configured = engine.tool("engine.build", {"action": "config"})["data"]
            pipelines = configured.get("pipelines", {})
            check("config lists the auto dotnet pipeline", pipelines.get("dotnet", {}).get("ok") is True, pipelines)
            check(
                "config lists the auto gdextension pipeline",
                pipelines.get("gdextension", {}).get("ok") is True,
                pipelines,
            )

            print(f"RESULT passed={PASSED} failed={FAILED}")
            return 0 if FAILED == 0 else 1
    finally:
        shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
