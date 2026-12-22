#!/usr/bin/env python3
"""G173 acceptance: composer model picker and per-conversation model choice.

Runs the real editor with a local OpenAI-compatible model catalog. Asserts that
settings keeps access-only controls, the model catalog lives in a manager dialog,
the composer picker searches and switches models, and two conversations keep
independent model selections. Standard library only.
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
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EVIDENCE_ROOT = Path(os.environ.get("AGENT_EVIDENCE_DIR", str(ROOT.parents[2] / "agent-evidence")))
FIXTURE = ROOT / "tests" / "fixtures" / "g173-composer"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

MARKERS = (
    "host_present",
    "configured_custom",
    "chat_model_button_present",
    "chat_model_button_initial",
    "settings_present",
    "settings_default_model",
    "manage_models_button_present",
    "models_dialog_present",
    "model_list_present",
    "model_list_hidden_in_settings",
    "settings_access_only",
    "models_dialog_opened",
    "models_provider_list_present",
    "model_list_visible_in_dialog",
    "model_row_height_44",
    "models_fetched",
    "fetched_model_b",
    "fetched_model_c",
    "manager_shot_saved",
    "manager_selection_updates_summary",
    "saved_default_model",
    "fresh_chat_created",
    "fresh_chat_uses_saved_default",
    "reopened_default_model",
    "settings_shot_saved",
    "composer_shows_active_model",
    "chat_popup_visible",
    "chat_popup_controls",
    "chat_popup_catalog",
    "chat_shot_saved",
    "chat_search_filters",
    "chat_picker_closes_after_pick",
    "chat_model_switched",
    "composer_shows_switched_model",
    "new_chat_created",
    "new_chat_inherits_last_model",
    "first_chat_keeps_model",
    "second_chat_switched",
    "first_chat_isolated",
    "chat_metadata_first",
    "chat_metadata_second",
    "effort_set_first",
    "effort_first_high",
    "effort_set_second",
    "effort_first_isolated",
    "effort_second_low",
    "composer_chip_shows_chat_effort",
    "chat_switch_back",
    "composer_chip_follows_chat",
    "effort_metadata_first",
)


class ModelHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"
    models_capture_path: Path | None = None

    def log_message(self, fmt: str, *args) -> None:  # noqa: A003 - base API
        pass

    def do_GET(self) -> None:  # noqa: N802 - base API
        if self.path != "/v1/models":
            self.send_response(404)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if self.models_capture_path is not None:
            self.models_capture_path.write_text(
                json.dumps(
                    {
                        "path": self.path,
                        "headers": {key.lower(): value for key, value in self.headers.items()},
                    },
                    ensure_ascii=False,
                    indent=2,
                ),
                encoding="utf-8",
            )
        payload = json.dumps(
            {
                "data": [
                    {"id": "g173-model-a", "reasoningEfforts": ["low", "high"]},
                    {"id": "g173-model-b", "reasoningEfforts": ["low", "high"]},
                    {"id": "g173-model-c", "reasoningEfforts": ["low", "high"]},
                ]
            }
        ).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(payload)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(payload)

    def do_POST(self) -> None:  # noqa: N802 - base API
        length = int(self.headers.get("Content-Length", "0"))
        self.rfile.read(length)
        self.send_response(404)
        self.send_header("Content-Length", "0")
        self.end_headers()


def copy_project() -> tuple[Path, Path]:
    tmp = Path(tempfile.mkdtemp(prefix="g173-composer-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    return tmp, project


def run(exe: Path, timeout: float, evidence_dir: Path, keep: bool) -> int:
    tmp, project = copy_project()
    log_path = tmp / "g173.log"
    capture_path = tmp / "models-capture.json"
    ModelHandler.models_capture_path = capture_path
    server = ThreadingHTTPServer(("127.0.0.1", 0), ModelHandler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    evidence_dir = evidence_dir.resolve()
    evidence_dir.mkdir(parents=True, exist_ok=True)
    settings_shot = evidence_dir / "settings-model-access.png"
    manager_shot = evidence_dir / "models-manager.png"
    chat_shot = evidence_dir / "chat-model-picker.png"
    # Keep the editor away from the user's real EditorSettings. Without this,
    # the test reads whatever provider/model/key the developer last used and
    # fails (or worse, overwrites it) even though the fixture is self-contained.
    isolated_appdata = tmp / "appdata"
    isolated_localappdata = tmp / "localappdata"
    isolated_appdata.mkdir(parents=True, exist_ok=True)
    isolated_localappdata.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env["APPDATA"] = str(isolated_appdata)
    env["LOCALAPPDATA"] = str(isolated_localappdata)
    try:
        cmd = [
            str(exe),
            "--editor",
            "--path",
            str(project),
            f"--g173-endpoint=http://127.0.0.1:{port}/v1",
            f"--g173-settings-shot={settings_shot.as_posix()}",
            f"--g173-manager-shot={manager_shot.as_posix()}",
            f"--g173-chat-shot={chat_shot.as_posix()}",
        ]
        try:
            completed = subprocess.run(
                cmd,
                cwd=project,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                timeout=timeout,
                env=env,
            )
        except subprocess.TimeoutExpired as exc:
            output = (exc.stdout or "") + (exc.stderr or "")
            log_path.write_text(output, encoding="utf-8")
            print(f"G173_TIMEOUT after {timeout}s")
            print(output[-5000:])
            return 2
        output = (completed.stdout or "") + (completed.stderr or "")
        log_path.write_text(output, encoding="utf-8")
        (evidence_dir / "chat-model-picker.log").write_text(output, encoding="utf-8")
        print(f"G173_LOG={log_path}")
        for line in output.splitlines():
            if line.startswith("G173_"):
                print(line)
        if completed.returncode != 0:
            print(output[-5000:])
            return 1
        if "G173_RESULT=PASS" not in output or "G173_FAILURES=0" not in output:
            print(output[-5000:])
            return 1
        missing = [name for name in MARKERS if f"G173_PASS={name}" not in output]
        if missing:
            print("G173_MISSING=" + ",".join(missing))
            print(output[-5000:])
            return 1
        if not capture_path.exists():
            print("G173_FAIL=models_capture_missing")
            return 1
        capture = json.loads(capture_path.read_text(encoding="utf-8"))
        checks = {
            "models_capture_path": capture.get("path") == "/v1/models",
            "models_capture_auth": capture.get("headers", {}).get("authorization") == "Bearer g173-key",
        }
        ok = True
        for name, passed in checks.items():
            print(f"G173_{'PASS' if passed else 'FAIL'}={name}")
            ok = ok and passed
        return 0 if ok else 1
    finally:
        server.shutdown()
        server.server_close()
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--timeout", type=float, default=240.0)
    parser.add_argument("--evidence-dir", type=Path, default=EVIDENCE_ROOT / "g173")
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G173_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    return run(args.exe, args.timeout, args.evidence_dir, args.keep)


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    raise SystemExit(main())
