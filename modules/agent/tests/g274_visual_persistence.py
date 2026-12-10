#!/usr/bin/env python3
"""G274 acceptance: execution history survives an editor restart.

The first editor run uses the deterministic visual probe (headful, because
preview capture is deliberately disabled in headless mode) and writes PNG
evidence plus a per-chat execution.json. A second editor process is started on
the same project with an isolated APPDATA tree; it may only select the old
chat, load the index and rebuild the read-only stage. No tool is executed in
the second process.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
from http.server import ThreadingHTTPServer
from pathlib import Path

import g126_plan_repair as base

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g126-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
USER_DIR_NAME = "G126 Plan Repair"
RELOAD_MARKERS = (
    "visual_reload_chat",
    "visual_reload_index",
    "visual_reload_shot",
    "visual_reload_select",
    "visual_reload_export",
    "visual_reload_history",
    "visual_reload_stage_history",
    "visual_reload_state",
    "visual_reload_tool",
)


def _run_engine(exe: Path, project: Path, env: dict[str, str], endpoint: str,
                mode: str, chat_id: str = "", headless: bool = False) -> str:
    cmd = [str(exe), "--editor"]
    if headless:
        cmd.append("--headless")
    cmd.extend([
        "--path",
        str(project),
        "--agent-allow-danger",
        f"--g126-endpoint={endpoint}",
        f"--g126-mode={mode}",
    ])
    if chat_id:
        cmd.append(f"--g126-chat={chat_id}")
    completed = subprocess.run(
        cmd,
        cwd=project,
        env=env,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=240,
    )
    output = (completed.stdout or "") + "\n" + (completed.stderr or "")
    if completed.returncode != 0:
        raise RuntimeError(f"{mode}: editor exited {completed.returncode}\n{output[-6000:]}")
    return output


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G274_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2

    tmp = Path(tempfile.mkdtemp(prefix="g274-persist-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    appdata = tmp / "appdata"
    localappdata = tmp / "localappdata"
    appdata.mkdir(parents=True, exist_ok=True)
    localappdata.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env["APPDATA"] = str(appdata)
    env["LOCALAPPDATA"] = str(localappdata)

    server = ThreadingHTTPServer(("127.0.0.1", 0), base.Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    endpoint = f"http://127.0.0.1:{port}/v1/chat/completions"
    try:
        first = _run_engine(args.exe, project, env, endpoint, "visual")
        if "G273_RESULT=PASS" not in first or "G273_FAIL=" in first:
            raise RuntimeError(f"visual: probe did not pass\n{first[-6000:]}")
        visual_root = appdata / "Godot" / "app_userdata" / USER_DIR_NAME / "agent" / "visual"
        indexes = sorted(
            visual_root.glob("*/*/execution.json"),
            key=lambda path: path.stat().st_mtime,
            reverse=True,
        )
        if not indexes:
            raise RuntimeError("visual: execution.json was not written")
        payload = json.loads(indexes[0].read_text(encoding="utf-8"))
        chat_id = str(payload.get("chat_id", ""))
        history = payload.get("history", [])
        if not chat_id or not isinstance(history, list) or not history:
            raise RuntimeError(f"visual: empty persisted history {payload}")
        second = _run_engine(args.exe, project, env, "http://127.0.0.1:1/v1/chat/completions",
                             "visual_reload", chat_id=chat_id, headless=True)
        if "G126_RESULT=PASS" not in second or "G126_FAIL=" in second:
            raise RuntimeError(f"reload: probe did not pass\n{second[-6000:]}")
        for marker in RELOAD_MARKERS:
            if f"G126_PASS={marker}" not in second:
                raise RuntimeError(f"reload: missing G126_PASS={marker}\n{second[-6000:]}")
        print(f"G274_CHAT={chat_id}")
        print(f"G274_HISTORY={len(history)}")
        print("G274_VISUAL_PERSISTENCE=PASS")
        print("G274_RESULT=PASS")
        return 0
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G274_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    finally:
        server.shutdown()
        server.server_close()
        if not args.keep:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
