#!/usr/bin/env python3
"""Package v2 into a copyable source tree (optionally with the editor binary).

The package is a zip with a single ``godot-agent-v2/`` root, a manifest and a
short README-PACKAGE.md. ``--check`` builds the same package into a temporary
directory and validates its entries without touching ``dist/``. Python standard
library only; CI runs ``--check``.
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import tempfile
import time
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
PREFIX = "godot-agent-v2"
REQUIRED = [
    "README.md",
    "HANDOFF.md",
    "docs/00-plan.md",
    "docs/12-g8-editor-task.md",
    "docs/13-g9-task-loop.md",
    "docs/14-v1-v2-compare.md",
    "docs/15-g10-task-verify.md",
    "docs/16-g11-native-bench.md",
    "docs/17-g12-performance.md",
    "docs/18-g13-external-robustness.md",
    "docs/19-g14-animation.md",
    "docs/20-g15-tilemap.md",
    "docs/21-g16-audio.md",
    "docs/22-g17-material.md",
    "docs/23-g18-logs.md",
    "engine/modules/agent/animation/animation_tools.cpp",
    "engine/modules/agent/animation/animation_tools.h",
    "engine/modules/agent/audio/audio_tools.cpp",
    "engine/modules/agent/audio/audio_tools.h",
    "engine/modules/agent/material/material_tools.cpp",
    "engine/modules/agent/material/material_tools.h",
    "engine/modules/agent/logs/agent_log.cpp",
    "engine/modules/agent/logs/agent_log.h",
    "engine/modules/agent/logs/log_tools.cpp",
    "engine/modules/agent/logs/log_tools.h",
    "engine/modules/agent/tilemap/tilemap_tools.cpp",
    "engine/modules/agent/tilemap/tilemap_tools.h",
    "engine/modules/agent/register_types.cpp",
    "engine/modules/agent/SCsub",
    "engine/modules/agent/editor/editor_tools.cpp",
    "engine/modules/agent/task/task_tools.cpp",
    "specs/tools/animation.toml",
    "specs/tools/tilemap.toml",
    "specs/tools/audio.toml",
    "specs/tools/material.toml",
    "specs/tools/logs.toml",
    "specs/tools/runtime.toml",
    "specs/tools/editor.toml",
    "specs/tools/task.toml",
    "tools/check.py",
    "tools/gen-tool-specs.py",
    "tests/g7_external.py",
    "tests/g8_editor_task.py",
    "tests/g9_task_loop.py",
    "tests/g10_task_verify.py",
    "tests/g11_workflow.py",
    "tests/g12_compact.py",
    "tests/g13_external_robust.py",
    "tests/g14_animation.py",
    "tests/g15_tilemap.py",
    "tests/g16_audio.py",
    "tests/g17_material.py",
    "tests/g18_logs.py",
    "tests/fixtures/g14-project/project.godot",
    "tests/fixtures/g14-project/g14_scene.tscn",
    "tests/fixtures/g14-project/g14_empty.tscn",
    "tests/fixtures/g15-project/project.godot",
    "tests/fixtures/g15-project/g15_scene.tscn",
    "tests/fixtures/g15-project/g15_legacy.tscn",
    "tests/fixtures/g16-project/project.godot",
    "tests/fixtures/g17-project/project.godot",
    "tests/fixtures/g17-project/g17_test.gdshader",
    "tests/fixtures/g17-project/g17_albedo.tres",
    "tests/fixtures/g17-project/g17_albedo2.tres",
    "tests/fixtures/g18-project/project.godot",
    "tests/fixtures/g18-project/addons/g18_probe/plugin.cfg",
    "tests/fixtures/g18-project/addons/g18_probe/plugin.gd",
    "benchmarks/b1_external.py",
    "benchmarks/g11_native.py",
    "benchmarks/g11_v2.py",
    "benchmarks/g12_results.json",
    "benchmarks/g12_objects_results.json",
    "benchmarks/fixtures/g11-project/project.godot",
    "benchmarks/fixtures/g11-project/main.tscn",
    ".github/workflows/ci.yml",
]
EXCLUDE_DIRS = {".git", ".godot", "__pycache__", "dist", ".pytest_cache", ".mypy_cache"}


def _git_head() -> str:
    try:
        out = subprocess.run(
            ["git", "rev-parse", "HEAD"],
            cwd=ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
        return out.stdout.strip() if out.returncode == 0 else "unknown"
    except OSError:
        return "unknown"


def _tool_count() -> int:
    count = 0
    for path in sorted((ROOT / "specs" / "tools").glob("*.toml")):
        text = path.read_text(encoding="utf-8")
        count += text.count("[[tool]]")
    return count


def _files() -> list[Path]:
    files: list[Path] = []
    for path in sorted(ROOT.rglob("*")):
        if not path.is_file():
            continue
        rel = path.relative_to(ROOT)
        if any(part in EXCLUDE_DIRS for part in rel.parts):
            continue
        if path.suffix in {".log", ".pyc"}:
            continue
        if rel.parts and rel.parts[0] == "dist":
            continue
        files.append(path)
    return files


def _package_readme(tool_count: int, commit: str, with_exe: bool) -> str:
    engine = (
        "bin/godot.windows.editor.x86_64.console.exe\n"
        "bin/godot.windows.editor.x86_64.exe\n"
        if with_exe
        else "未包含引擎二进制。用 --with-exe 重新打包，或按 HANDOFF.md §3.2 自建。\n"
    )
    return f"""# godot-agent v2 包

- commit: `{commit}`
- tools: {tool_count}
- built: {time.strftime('%Y-%m-%dT%H:%M:%S%z')}

## 快速检查

```bash
python tools/check.py
python tools/gen-tool-specs.py --check
```

## 引擎

{engine}
## 从外部连接

```bash
godot.windows.editor.x86_64.console.exe --editor --headless --path <project> \\
  --agent-allow-danger --agent-external-port=7788 --agent-external-token=change-me
```

客户端用 NDJSON JSON-RPC：`initialize` → `tools/list` → `tools/call`。
测试：`python tests/g7_external.py --exe <engine>`；`python tests/g8_editor_task.py --exe <engine>`；
`python tests/g9_task_loop.py --exe <engine>`；`python tests/g10_task_verify.py --exe <engine>`；
`python tests/g11_workflow.py --exe <engine>`；`python tests/g12_compact.py --exe <engine>`；
`python tests/g13_external_robust.py --exe <engine>`；`python tests/g14_animation.py --exe <engine>`；
`python tests/g15_tilemap.py --exe <engine>`；`python tests/g16_audio.py --exe <engine>`；
`python tests/g17_material.py --exe <engine>`；
基准：`python benchmarks/g11_native.py --v1-root <v1 repo> --nodes 100 --rounds 30 --v2-create-mode compact`。

## 文档

先读 `HANDOFF.md`，再读 `docs/INDEX.md`。G0–G18 的验收记录在 `docs/04`–`docs/23`。
"""


def build(out: Path, with_exe: bool, exe: Path | None) -> Path:
    missing = [rel for rel in REQUIRED if not (ROOT / rel).exists()]
    if missing:
        raise RuntimeError("missing required files: " + ", ".join(missing))
    commit = _git_head()
    tool_count = _tool_count()
    files = _files()
    exe_files: list[Path] = []
    if with_exe:
        if exe is None or not exe.exists():
            raise RuntimeError(f"engine binary not found: {exe}")
        exe_files = [exe]
        console = exe.with_name(exe.name.replace(".console.exe", ".exe"))
        if console.exists() and console != exe:
            exe_files.append(console)

    out.parent.mkdir(parents=True, exist_ok=True)
    manifest = {
        "name": PREFIX,
        "commit": commit,
        "tools": tool_count,
        "source_files": len(files),
        "with_engine": with_exe,
        "created": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
    }
    with zipfile.ZipFile(out, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for path in files:
            rel = path.relative_to(ROOT)
            zf.write(path, f"{PREFIX}/{rel.as_posix()}")
        for path in exe_files:
            zf.write(path, f"{PREFIX}/bin/{path.name}")
        zf.writestr(f"{PREFIX}/manifest.json", json.dumps(manifest, indent=2) + "\n")
        zf.writestr(f"{PREFIX}/README-PACKAGE.md", _package_readme(tool_count, commit, with_exe))
    return out


def check(with_exe: bool, exe: Path | None) -> int:
    checks: list[tuple[str, bool, str]] = []
    missing = [rel for rel in REQUIRED if not (ROOT / rel).exists()]
    checks.append(("required files", not missing, ", ".join(missing) or "all present"))
    commit = _git_head()
    checks.append(("git commit", commit != "unknown", commit[:12]))
    tool_count = _tool_count()
    checks.append(("tool count", tool_count >= 40, str(tool_count)))
    with tempfile.TemporaryDirectory(prefix="agent-package-") as tmp:
        out = Path(tmp) / "package.zip"
        build(out, with_exe, exe)
        with zipfile.ZipFile(out) as zf:
            names = zf.namelist()
            checks.append(("zip readable", zf.testzip() is None, f"{len(names)} entries"))
            checks.append(("single root", all(n.startswith(PREFIX + "/") for n in names), PREFIX))
            checks.append(("manifest", f"{PREFIX}/manifest.json" in names, "manifest.json"))
            checks.append(("package readme", f"{PREFIX}/README-PACKAGE.md" in names, "README-PACKAGE.md"))
            checks.append(("no absolute paths", not any(":" in n or n.startswith("/") for n in names), "relative"))
            checks.append(("no repo state", not any("/.git/" in n or n.endswith(".log") for n in names), "clean"))
            checks.append(("size", out.stat().st_size > 10_000, f"{out.stat().st_size} bytes"))
            if with_exe:
                checks.append(("engine binary", any(n.endswith(".exe") for n in names), "exe"))
    ok = True
    for name, passed, detail in checks:
        print(f"[{'OK' if passed else 'FAIL'}] {name}: {detail}")
        ok = ok and passed
    print(f"PACKAGE_CHECK={'PASS' if ok else 'FAIL'} ({len(checks)} checks)")
    return 0 if ok else 1


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", type=Path, help="output zip path")
    parser.add_argument("--with-exe", action="store_true")
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    if args.check:
        return check(args.with_exe, args.exe)
    out = args.out or (ROOT / "dist" / f"{PREFIX}-{_git_head()[:12]}.zip")
    try:
        path = build(out, args.with_exe, args.exe)
    except Exception as exc:  # noqa: BLE001 - CLI reports the failure
        print(f"PACKAGE=FAIL: {exc}", file=sys.stderr)
        return 1
    print(f"PACKAGE={path}")
    print(f"PACKAGE_BYTES={path.stat().st_size}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
