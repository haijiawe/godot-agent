#!/usr/bin/env python3
"""Build and validate a portable Windows release for the single-repo agent.

The package is a zip with one ``godot-agent-v2/`` root containing the editor
binary, the agent docs, the G78R release driver, its fixtures and a PowerShell
installer.  It intentionally does not include the module source tree: the
binary already contains the module, and the source lives in the engine repo.
``install.ps1`` copies to ``%LOCALAPPDATA%\\GodotAgentV2`` and creates a desktop
shortcut. ``uninstall.ps1`` reverses it.

Usage:
  python modules/agent/tools/installer.py --check --exe <engine>
  python modules/agent/tools/installer.py --out dist/godot-agent-v2-setup.zip --exe <engine>
"""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
import tempfile
import time
import tomllib
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]  # modules/agent
ENGINE_ROOT = ROOT.parents[1]  # repository root
DEFAULT_EXE = ENGINE_ROOT / "bin" / "godot.windows.editor.x86_64.console.exe"
PREFIX = "godot-agent-v2"
EXCLUDE_NAMES = {".git", ".godot", "__pycache__", "dist", ".pytest_cache", ".mypy_cache"}
EXCLUDE_SUFFIXES = {".log", ".pyc", ".uid"}

INSTALL_PS1 = r"""param(
    [string]$Destination = (Join-Path $env:LOCALAPPDATA 'GodotAgentV2'),
    [switch]$DryRun,
    [switch]$NoShortcut
)
$ErrorActionPreference = 'Stop'
$source = (Resolve-Path $PSScriptRoot).Path
$dest = [IO.Path]::GetFullPath($Destination)
if ($dest.StartsWith($source + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
    throw "Destination must be outside the extracted package: $dest"
}
if ($DryRun) {
    Write-Output "INSTALL_DRYRUN=$dest"
    exit 0
}
New-Item -ItemType Directory -Force -Path $dest | Out-Null
Copy-Item -Path (Join-Path $source '*') -Destination $dest -Recurse -Force
$manifest = Get-Content -LiteralPath (Join-Path $dest 'manifest.json') -Raw | ConvertFrom-Json
$record = [ordered]@{
    installed_at = (Get-Date).ToString('o')
    source_commit = $manifest.commit
    package = $manifest.name
}
$record | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $dest 'install.json') -Encoding UTF8
if (-not $NoShortcut) {
    $exe = Join-Path $dest 'bin\godot.windows.editor.x86_64.exe'
    $shortcutPath = Join-Path ([Environment]::GetFolderPath('Desktop')) 'Godot Agent v2.lnk'
    $shell = New-Object -ComObject WScript.Shell
    $shortcut = $shell.CreateShortcut($shortcutPath)
    $shortcut.TargetPath = $exe
    $shortcut.WorkingDirectory = $dest
    $shortcut.IconLocation = $exe
    $shortcut.Save()
    Write-Output "SHORTCUT=$shortcutPath"
}
Write-Output "INSTALLED=$dest"
"""

UNINSTALL_PS1 = r"""param(
    [string]$Destination = (Join-Path $env:LOCALAPPDATA 'GodotAgentV2')
)
$ErrorActionPreference = 'Stop'
$dest = [IO.Path]::GetFullPath($Destination)
$shortcutPath = Join-Path ([Environment]::GetFolderPath('Desktop')) 'Godot Agent v2.lnk'
if (Test-Path -LiteralPath $shortcutPath) {
    Remove-Item -LiteralPath $shortcutPath -Force
    Write-Output "REMOVED_SHORTCUT=$shortcutPath"
}
if (Test-Path -LiteralPath $dest) {
    Remove-Item -LiteralPath $dest -Recurse -Force
    Write-Output "UNINSTALLED=$dest"
} else {
    Write-Output "NOT_INSTALLED=$dest"
}
"""

README = """# godot-agent-v2 portable release

- commit: `{commit}`
- tools: {tools}
- built: {built}
- layout: single-repo (`modules/agent` is linked into the editor binary)
- installer: portable PowerShell (no registry, no service)

## Install

Extract the zip, then in PowerShell:

```powershell
powershell -ExecutionPolicy Bypass -File .\\install.ps1
```

The default destination is `%LOCALAPPDATA%\\GodotAgentV2`; a desktop shortcut is
created unless `-NoShortcut` is passed. `install.ps1 -DryRun` only prints the
target. Uninstall with `uninstall.ps1`.

## Run

```powershell
.\\bin\\godot.windows.editor.x86_64.console.exe --editor --path <project> \\
  --agent-allow-danger --agent-external-port=7788 --agent-external-token=change-me
```

The engine binary is `bin/godot.windows.editor.x86_64.exe` (windowed) and
`bin/godot.windows.editor.x86_64.console.exe` (console wrapper). The package
does not include export templates; `export.run` reports `export_unavailable`
until the matching template is installed.

## Verify

```powershell
python tests/g78r_release.py --exe bin/godot.windows.editor.x86_64.console.exe
```

The package intentionally does not ship `modules/agent` source or the module
test suite. Use the engine repository for source-level checks and G1/G6/G7.
"""


def _tool_count() -> int:
    count = 0
    for path in sorted((ROOT / "specs" / "tools").glob("*.toml")):
        with path.open("rb") as stream:
            data = tomllib.load(stream)
        count += len(data.get("tool", []))
    return count


def _commit() -> str:
    try:
        out = subprocess.run(
            ["git", "rev-parse", "HEAD"], cwd=ENGINE_ROOT, capture_output=True, text=True, check=False
        )
        return out.stdout.strip() if out.returncode == 0 else "unknown"
    except OSError:
        return "unknown"


def _copy_file(src: Path, stage: Path, rel: Path) -> None:
    if not src.is_file():
        raise RuntimeError(f"missing required file: {src}")
    target = stage / rel
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, target)


def _copy_tree(src: Path, stage: Path, rel: Path, suffixes: set[str] | None = None) -> None:
    if not src.is_dir():
        raise RuntimeError(f"missing required directory: {src}")
    for path in sorted(src.rglob("*")):
        if not path.is_file():
            continue
        if any(part in EXCLUDE_NAMES for part in path.relative_to(src).parts):
            continue
        if path.suffix.lower() in EXCLUDE_SUFFIXES:
            continue
        if suffixes is not None and path.suffix.lower() not in suffixes:
            continue
        _copy_file(path, stage, rel / path.relative_to(src))


def _stage(stage: Path, exe: Path) -> None:
    exe = exe.resolve()
    if not exe.exists():
        raise RuntimeError(f"engine binary not found: {exe}")
    stage.mkdir(parents=True, exist_ok=True)
    for name in (
        "README.md",
        "HANDOFF.md",
        "AGENTS.md",
        "INTEGRATION.md",
        "PATCHES.md",
        "I18N.md",
        "VERSION",
    ):
        _copy_file(ROOT / name, stage, Path(name))
    _copy_tree(ROOT / "docs", stage, Path("docs"), {".md"})
    _copy_tree(ROOT / "docs" / "evidence" / "g78r", stage, Path("docs/evidence/g78r"))
    _copy_tree(ROOT / "specs", stage, Path("specs"), {".toml"})
    _copy_file(ROOT / "tests" / "g78r_release.py", stage, Path("tests/g78r_release.py"))
    _copy_tree(ROOT / "tests" / "fixtures" / "g78r-project", stage, Path("tests/fixtures/g78r-project"))
    _copy_tree(ROOT / "tests" / "fixtures" / "g7-project", stage, Path("tests/fixtures/g7-project"))
    _copy_file(
        ROOT / "benchmarks" / "g78r_release_perf.py", stage, Path("benchmarks/g78r_release_perf.py")
    )
    _copy_file(ROOT / "benchmarks" / "g11_v2.py", stage, Path("benchmarks/g11_v2.py"))
    _copy_tree(
        ROOT / "benchmarks" / "fixtures" / "g11-project", stage, Path("benchmarks/fixtures/g11-project")
    )
    _copy_file(exe, stage, Path("bin") / exe.name)
    windowed = exe.with_name(exe.name.replace(".console.exe", ".exe"))
    if windowed.exists() and windowed != exe:
        _copy_file(windowed, stage, Path("bin") / windowed.name)

    (stage / "install.ps1").write_text(INSTALL_PS1, encoding="utf-8")
    (stage / "uninstall.ps1").write_text(UNINSTALL_PS1, encoding="utf-8")
    manifest = {
        "name": PREFIX,
        "commit": _commit(),
        "tools": _tool_count(),
        "with_engine": True,
        "layout": "single-repo",
        "module": "modules/agent",
        "installer": "portable-powershell",
        "created": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
    }
    (stage / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    (stage / "README-PACKAGE.md").write_text(
        README.format(commit=manifest["commit"], tools=manifest["tools"], built=manifest["created"]),
        encoding="utf-8",
    )


def build(out: Path, exe: Path) -> Path:
    with tempfile.TemporaryDirectory(prefix="g78r-installer-") as tmp:
        stage = Path(tmp) / PREFIX
        _stage(stage, exe)
        out.parent.mkdir(parents=True, exist_ok=True)
        with zipfile.ZipFile(out, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=1) as zf:
            for path in sorted(stage.rglob("*")):
                if path.is_file():
                    zf.write(path, f"{PREFIX}/{path.relative_to(stage).as_posix()}")
        return out


def _run(cmd: list[str], cwd: Path, timeout: float = 60.0) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        cmd,
        cwd=cwd,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=timeout,
        check=False,
    )


def check(exe: Path, out: Path | None = None) -> int:
    checks: list[tuple[str, bool, str]] = []
    # The Godot console wrapper fails to resolve its sibling main executable in
    # very long temp paths on Windows; keep the extraction root short.
    short = Path.home() / ".g78r-check"
    if short.exists():
        shutil.rmtree(short)
    short.mkdir(parents=True)
    try:
        tmp_path = short
        archive = out or (tmp_path / "setup.zip")
        build(archive, exe)
        with zipfile.ZipFile(archive) as zf:
            names = zf.namelist()
            checks.append(("zip readable", zf.testzip() is None, f"{len(names)} entries"))
            checks.append(("single root", all(n.startswith(PREFIX + "/") for n in names), PREFIX))
            checks.append(("manifest", f"{PREFIX}/manifest.json" in names, "manifest.json"))
            checks.append(("installer", f"{PREFIX}/install.ps1" in names, "install.ps1"))
            checks.append(("uninstaller", f"{PREFIX}/uninstall.ps1" in names, "uninstall.ps1"))
            checks.append(("engine", f"{PREFIX}/bin/{exe.name}" in names, exe.name))
            checks.append(("release test", f"{PREFIX}/tests/g78r_release.py" in names, "g78r_release.py"))
            checks.append(("fixture", any("/tests/fixtures/g78r-project/project.godot" in n for n in names), "fixture"))
            checks.append(("perf fixture", any("/tests/fixtures/g7-project/project.godot" in n for n in names), "g7"))
            checks.append(("no module source", not any("/modules/agent/" in n for n in names), "binary-only"))
            checks.append(("no absolute", not any(":" in n or n.startswith("/") for n in names), "relative"))
            checks.append(("no cache", not any("/.godot/" in n or n.endswith(".log") for n in names), "clean"))
            checks.append(("size", archive.stat().st_size > 20_000_000, f"{archive.stat().st_size} bytes"))
            checks.append(("manifest json", _manifest_ok(zf.read(f"{PREFIX}/manifest.json")), "fields"))
            zf.extractall(tmp_path / "extract")
        extract_root = tmp_path / "extract" / PREFIX
        version = _run([str(extract_root / "bin" / exe.name), "--version"], extract_root, 30.0)
        checks.append(
            (
                "engine smoke",
                version.returncode == 0 and "4.8" in (version.stdout + version.stderr),
                (version.stdout + version.stderr).strip()[:120],
            )
        )
        dry_dest = tmp_path / "dryrun-target"
        dry = _run(
            [
                "powershell.exe",
                "-NoProfile",
                "-ExecutionPolicy",
                "Bypass",
                "-File",
                str(extract_root / "install.ps1"),
                "-Destination",
                str(dry_dest),
                "-DryRun",
            ],
            extract_root,
            30.0,
        )
        checks.append(
            (
                "install dry-run",
                dry.returncode == 0 and "INSTALL_DRYRUN=" in dry.stdout,
                (dry.stdout + dry.stderr).strip()[-200:],
            )
        )
        checks.append(("dry-run creates nothing", not dry_dest.exists(), str(dry_dest)))

        installed = tmp_path / "installed"
        install = _run(
            [
                "powershell.exe",
                "-NoProfile",
                "-ExecutionPolicy",
                "Bypass",
                "-File",
                str(extract_root / "install.ps1"),
                "-Destination",
                str(installed),
                "-NoShortcut",
            ],
            extract_root,
            120.0,
        )
        installed_exe = installed / "bin" / exe.name
        checks.append(
            (
                "install copy",
                install.returncode == 0 and installed_exe.exists() and "INSTALLED=" in install.stdout,
                (install.stdout + install.stderr).strip()[-200:],
            )
        )
        installed_version = _run([str(installed_exe), "--version"], installed, 30.0)
        checks.append(
            (
                "installed engine",
                installed_version.returncode == 0 and "4.8" in installed_version.stdout,
                installed_version.stdout.strip()[:120],
            )
        )
        uninstall = _run(
            [
                "powershell.exe",
                "-NoProfile",
                "-ExecutionPolicy",
                "Bypass",
                "-File",
                str(extract_root / "uninstall.ps1"),
                "-Destination",
                str(installed),
            ],
            tmp_path,
            120.0,
        )
        checks.append(
            (
                "uninstall",
                uninstall.returncode == 0 and not installed.exists(),
                (uninstall.stdout + uninstall.stderr).strip()[-200:],
            )
        )

        ok = True
        for name, passed, detail in checks:
            print(f"[{'OK' if passed else 'FAIL'}] {name}: {detail}")
            ok = ok and passed
        print(f"INSTALLER_CHECK={'PASS' if ok else 'FAIL'} ({len(checks)} checks)")
        return 0 if ok else 1
    finally:
        if short.exists():
            shutil.rmtree(short, ignore_errors=True)


def _manifest_ok(raw: bytes) -> bool:
    try:
        data = json.loads(raw.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError):
        return False
    return (
        data.get("name") == PREFIX
        and isinstance(data.get("commit"), str)
        and int(data.get("tools", 0)) >= 40
        and data.get("installer") == "portable-powershell"
        and data.get("layout") == "single-repo"
        and data.get("module") == "modules/agent"
    )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", type=Path, help="setup zip path")
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--keep-staging", action="store_true")
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"INSTALLER=FAIL missing executable {args.exe}", file=sys.stderr)
        return 2
    if args.check:
        try:
            return check(args.exe, args.out)
        except Exception as exc:  # noqa: BLE001 - CLI reports the failure
            print(f"INSTALLER=FAIL: {exc}", file=sys.stderr)
            return 1
    out = args.out or (ROOT / "dist" / f"{PREFIX}-{_commit()[:12]}-setup.zip")
    try:
        build(out, args.exe)
    except Exception as exc:  # noqa: BLE001 - CLI reports the failure
        print(f"INSTALLER=FAIL: {exc}", file=sys.stderr)
        return 1
    print(f"INSTALLER={out}")
    print(f"INSTALLER_BYTES={out.stat().st_size}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
