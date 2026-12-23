#!/usr/bin/env python3
"""G279 — ChatStore survives repairs, moves and corrupt writes.

The driver copies the G73 editor fixture, seeds a legacy path-hash chat file and
then runs the editor with the G279 inspect scenario. It checks three real
recovery paths: legacy store migration, moving the project directory, and a
truncated main file with a valid backup. A fourth pass verifies that an empty
conversation keeps its title instead of being reset to "新会话".
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from harness import DEFAULT_EXE
from harness import user_dir as godot_user_dir

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g73-project"
TITLE = "旧会话仍在"
EMPTY_TITLE = "空会话不该重置"


def _project_root(path: Path) -> str:
    return str(path.resolve()).replace("\\", "/")


def _run_dir(path: Path) -> Path:
    # tempfile.mkdtemp returns the 8.3 short form of %TEMP% when it is set that
    # way; Godot's globalize_path keeps the form it was launched with, so pass
    # one canonical long path to both the launcher and the legacy-key seed.
    return path.resolve()


def _legacy_key(path: Path) -> str:
    return hashlib.sha256(_project_root(path).encode("utf-8")).hexdigest()[:12]


def _chat(chat_id: str, title: str, messages: list[dict], *, model: str = "") -> dict:
    return {
        "id": chat_id,
        "title": title,
        "model": model,
        "roles": [],
        "created": 1796825188742,
        "updated": 1796825188742,
        "messages": messages,
        "approvals": [],
        "tool_preferences": {},
        "team": {},
    }


def _store(chat: dict, *, active: str = "chat_1") -> dict:
    return {
        "version": 1,
        "active_id": active,
        "counter": 1,
        "project_preferences": {"work_mode": "project"},
        "chats": [chat],
    }


def _write_json(path: Path, data: dict) -> None:
    path.write_text(json.dumps(data, ensure_ascii=False, indent="\t"), encoding="utf-8")


def _run_inspect(exe: Path, project: Path, timeout: float) -> dict[str, str]:
    env = os.environ.copy()
    env["G279_SCENARIO"] = "inspect"
    completed = subprocess.run(
        [str(exe), "--editor", "--headless", "--path", str(project)],
        cwd=project,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=timeout,
        env=env,
    )
    output = (completed.stdout or "") + "\n" + (completed.stderr or "")
    if completed.returncode != 0:
        raise RuntimeError(f"editor exited {completed.returncode}\n{output[-8000:]}")
    if "G279_RESULT=PASS" not in output:
        raise RuntimeError(f"G279 inspect did not pass\n{output[-8000:]}")
    values: dict[str, str] = {}
    for line in output.splitlines():
        if line.startswith("G279_") and "=" in line:
            key, value = line.split("=", 1)
            values[key] = value
    return values


def _assert(values: dict[str, str], title: str, messages: int) -> None:
    if values.get("G279_TITLE") != title:
        raise AssertionError(
            f"title {values.get('G279_TITLE')!r} != {title!r}; path={values.get('G279_PATH')!r}; "
            f"chats={values.get('G279_CHATS')!r}"
        )
    if values.get("G279_MESSAGES") != str(messages):
        raise AssertionError(f"messages {values.get('G279_MESSAGES')!r} != {messages}")
    if not values.get("G279_PROJECT_ID"):
        raise AssertionError("project_id was not written")


def run(exe: Path, keep: bool, timeout: float) -> None:
    temp = _run_dir(Path(tempfile.mkdtemp(prefix="g279-recovery-")))
    project = temp / "project"
    moved = temp / "moved-project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", ".agent"))
    project_name = f"g279-recovery-{temp.name[-8:]}"
    project_file = project / "project.godot"
    project_file.write_text(
        re.sub(r'config/name="[^"]*"', f'config/name="{project_name}"', project_file.read_text(encoding="utf-8")),
        encoding="utf-8",
    )
    user_dir = godot_user_dir(project_name)
    shutil.rmtree(user_dir, ignore_errors=True)
    user_dir.mkdir(parents=True, exist_ok=True)
    try:
        legacy = user_dir / f"agent_chats_{_legacy_key(project)}.json"
        _write_json(
            legacy,
            _store(
                _chat(
                    "chat_1",
                    TITLE,
                    [
                        {"role": "user", "content": "这条记录不能丢"},
                        {"role": "assistant", "content": "收到"},
                    ],
                )
            ),
        )

        first = _run_inspect(exe, project, timeout)
        try:
            _assert(first, TITLE, 2)
        except AssertionError as exc:
            raise AssertionError(f"{exc}; seeded={legacy}") from None
        primary = Path(first["G279_PATH"].replace("user://", str(user_dir) + "/"))
        if not primary.exists():
            raise AssertionError(f"primary store missing: {primary}")
        if primary == legacy:
            raise AssertionError("legacy path was not migrated")
        if not legacy.exists():
            raise AssertionError("legacy store should be kept after migration")
        project_id_path = project / ".agent" / "project_id"
        if not project_id_path.exists():
            raise AssertionError("project_id was not created")

        good_text = primary.read_text(encoding="utf-8")

        shutil.move(str(project), str(moved))
        second = _run_inspect(exe, moved, timeout)
        _assert(second, TITLE, 2)
        if second.get("G279_PATH") != first.get("G279_PATH"):
            raise AssertionError("moving the project changed the store path")

        primary.write_text('{"broken":', encoding="utf-8")
        Path(str(primary) + ".bak").write_text(good_text, encoding="utf-8")
        third = _run_inspect(exe, moved, timeout)
        _assert(third, TITLE, 2)
        if not list(user_dir.glob(f"{primary.name}.corrupt-*")):
            raise AssertionError("corrupt main file was not quarantined")

        _write_json(
            primary,
            _store(_chat("chat_1", EMPTY_TITLE, [], model="auto/deepseek-v4.1-flash")),
        )
        fourth = _run_inspect(exe, moved, timeout)
        _assert(fourth, EMPTY_TITLE, 0)
        print("G279_CHECK=legacy_migration PASS")
        print("G279_CHECK=project_move PASS")
        print("G279_CHECK=corrupt_backup PASS")
        print("G279_CHECK=empty_title PASS")
    finally:
        shutil.rmtree(user_dir, ignore_errors=True)
        if not keep:
            shutil.rmtree(temp, ignore_errors=True)
        else:
            print(f"G279_TEMP={temp}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=120.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G279_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001
        print(f"G279_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G279_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
