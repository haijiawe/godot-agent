#!/usr/bin/env python3
"""G171/G172 regression: provider catalog and the layered model settings page.

Runs the real editor with the G171 fixture and a local mock provider. Settings
only own access (provider, base URL, key); the model catalog lives in the
sibling LLMModelsDialog opened from "管理模型". Covers base-URL normalization,
model fetch, live test chat, persistence, custom no-key providers, and the
Anthropic roundtrip. Standard library only.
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
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EVIDENCE_ROOT = Path(os.environ.get("AGENT_EVIDENCE_DIR", str(ROOT.parents[2] / "agent-evidence")))
FIXTURE = ROOT / "tests" / "fixtures" / "g171-provider"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

MARKERS = (
    "host_present",
    "configured_anthropic",
    "anthropic_needs_key",
    "settings_dialog_present",
    "settings_button_present",
    "models_dialog_present",
    "manage_models_button_present",
    "models_dialog_opened",
    "provider_select_present",
    "style_select_present",
    "provider_key_present",
    "provider_key_status_present",
    "key_required_present",
    "provider_advanced_present",
    "provider_endpoint_present",
    "endpoint_hint_present",
    "provider_env_hint_present",
    "retry_policy_present",
    "model_list_present",
    "add_model_present",
    "fetch_models_present",
    "test_chat_present",
    "model_panel_present",
    "settings_layout_present",
    "builtin_style_disabled",
    "anthropic_style_selected",
    "anthropic_selected",
    "anthropic_base_url",
    "anthropic_chat_hint",
    "anthropic_models_hint",
    "anthropic_env_hint",
    "anthropic_env_label",
    "anthropic_model_catalog",
    "anthropic_model_status",
    "builtin_key_required_hidden",
    "advanced_visible",
    "endpoint_hint_refreshed",
    "settings_shot_saved",
    "models_fetched_status",
    "models_fetched_list",
    "anthropic_test_chat",
    "openai_base_url",
    "openai_models_fetched_status",
    "openai_models_fetched_list",
    "openai_test_chat",
    "custom_model_added",
    "custom_model_selected",
    "deepseek_base_url",
    "deepseek_chat_hint",
    "deepseek_env_hint",
    "deepseek_model_catalog",
    "typed_key_status",
    "saved_provider",
    "saved_api_style",
    "saved_endpoint",
    "saved_model",
    "saved_configured",
    "persisted_provider",
    "persisted_style",
    "persisted_env",
    "persisted_retry",
    "persisted_key_required",
    "persisted_key",
    "reopened_provider",
    "reopened_base_url",
    "reopened_key_blank",
    "reopened_key_status",
    "reopened_model",
    "reopened_style_disabled",
    "custom_style_enabled",
    "custom_key_required_visible",
    "custom_chat_hint",
    "custom_endpoint_model_added",
    "custom_saved_provider",
    "custom_saved_endpoint",
    "custom_key_not_required",
    "custom_saved_configured",
    "ollama_base_url",
    "ollama_no_key_status",
    "ollama_model_catalog",
    "ollama_saved_provider",
    "ollama_saved_configured",
    "ollama_key_not_required",
    "ollama_cleared_key",
    "anthropic_roundtrip_endpoint",
    "anthropic_roundtrip_configured",
    "anthropic_roundtrip_asked",
    "anthropic_roundtrip_done",
    "anthropic_roundtrip_text",
)


def _anthropic_sse() -> bytes:
    events = [
        (
            "message_start",
            {
                "type": "message_start",
                "message": {
                    "id": "msg_g171",
                    "type": "message",
                    "role": "assistant",
                    "model": "claude-sonnet-4-5",
                    "content": [],
                    "usage": {"input_tokens": 12, "output_tokens": 0},
                },
            },
        ),
        (
            "content_block_start",
            {
                "type": "content_block_start",
                "index": 0,
                "content_block": {"type": "text", "text": ""},
            },
        ),
        (
            "content_block_delta",
            {
                "type": "content_block_delta",
                "index": 0,
                "delta": {"type": "text_delta", "text": "pong from anthropic"},
            },
        ),
        ("content_block_stop", {"type": "content_block_stop", "index": 0}),
        (
            "message_delta",
            {
                "type": "message_delta",
                "delta": {"stop_reason": "end_turn", "stop_sequence": None},
                "usage": {"output_tokens": 5},
            },
        ),
        ("message_stop", {"type": "message_stop"}),
    ]
    body = ""
    for name, payload in events:
        body += f"event: {name}\n"
        body += "data: " + json.dumps(payload, ensure_ascii=False) + "\n\n"
    return body.encode("utf-8")


class AnthropicHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"
    capture_path: Path | None = None
    models_capture_path: Path | None = None
    openai_models_capture_path: Path | None = None

    def log_message(self, fmt: str, *args) -> None:  # noqa: A003 - base API
        pass

    def do_GET(self) -> None:  # noqa: N802 - base API
        if self.path == "/openai/v1/models":
            if self.openai_models_capture_path is not None:
                self.openai_models_capture_path.write_text(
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
            payload = json.dumps({"data": [{"id": "gpt-4o-mini"}, {"id": "gpt-4o"}]}).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(payload)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(payload)
            return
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
        payload = json.dumps({
            "data": [
                {"id": "claude-sonnet-4-5", "type": "model"},
                {"id": "claude-haiku-4-5", "type": "model"},
                {"id": "claude-g171-fetched", "type": "model"},
            ],
            "has_more": False,
        }).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(payload)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(payload)

    def do_POST(self) -> None:  # noqa: N802 - base API
        length = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(length)
        if self.path == "/openai/v1/chat/completions":
            payload = json.dumps(
                {
                    "id": "chatcmpl-g171",
                    "object": "chat.completion",
                    "model": "gpt-4o-mini",
                    "choices": [{"index": 0, "message": {"role": "assistant", "content": "pong from openai"}}],
                },
                ensure_ascii=False,
            ).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(payload)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(payload)
            return
        if self.capture_path is not None:
            self.capture_path.write_text(
                json.dumps(
                    {
                        "path": self.path,
                        "headers": {key.lower(): value for key, value in self.headers.items()},
                        "body": body.decode("utf-8", "replace"),
                    },
                    ensure_ascii=False,
                    indent=2,
                ),
                encoding="utf-8",
            )
        payload = _anthropic_sse()
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(payload)))
        self.send_header("Connection", "close")
        self.end_headers()
        for line in payload.splitlines(keepends=True):
            self.wfile.write(line)
            self.wfile.flush()
            time.sleep(0.01)


def copy_project() -> tuple[Path, Path]:
    tmp = Path(tempfile.mkdtemp(prefix="g171-provider-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    project_file = project / "project.godot"
    text = project_file.read_text(encoding="utf-8")
    text = text.replace(
        'config/custom_user_dir_name="g171_provider_probe"',
        f'config/custom_user_dir_name="g171_provider_probe_{tmp.name}"',
    )
    project_file.write_text(text, encoding="utf-8")
    return tmp, project


def _check_anthropic_models_capture(path: Path) -> bool:
    if not path.exists():
        print("G171_FAIL=anthropic_models_capture_missing")
        return False
    capture = json.loads(path.read_text(encoding="utf-8"))
    headers = capture.get("headers", {})
    checks = {
        "models_capture_path": capture.get("path") == "/v1/models",
        "models_header_key": headers.get("x-api-key") == "g171-anthropic-key",
        "models_header_version": headers.get("anthropic-version") == "2023-06-01",
    }
    ok = True
    for name, passed in checks.items():
        print(f"G171_{'PASS' if passed else 'FAIL'}={name}")
        ok = ok and passed
    return ok


def _check_openai_models_capture(path: Path) -> bool:
    if not path.exists():
        print("G171_FAIL=openai_models_capture_missing")
        return False
    capture = json.loads(path.read_text(encoding="utf-8"))
    checks = {
        "openai_models_capture_path": capture.get("path") == "/openai/v1/models",
        "openai_models_header_auth": capture.get("headers", {}).get("authorization") == "Bearer g171-openai-key",
    }
    ok = True
    for name, passed in checks.items():
        print(f"G171_{'PASS' if passed else 'FAIL'}={name}")
        ok = ok and passed
    return ok


def _check_anthropic_capture(path: Path) -> bool:
    if not path.exists():
        print("G171_FAIL=anthropic_capture_missing")
        return False
    capture = json.loads(path.read_text(encoding="utf-8"))
    headers = capture.get("headers", {})
    body_text = capture.get("body", "")
    checks = {
        "anthropic_capture_path": capture.get("path") == "/v1/messages",
        "anthropic_header_key": headers.get("x-api-key") == "g171-anthropic-key",
        "anthropic_header_version": headers.get("anthropic-version") == "2023-06-01",
        "anthropic_body_model": '"model": "claude-sonnet-4-5"' in body_text
        or '"model":"claude-sonnet-4-5"' in body_text,
        "anthropic_body_messages": '"messages"' in body_text and "ping" in body_text,
    }
    ok = True
    for name, passed in checks.items():
        print(f"G171_{'PASS' if passed else 'FAIL'}={name}")
        ok = ok and passed
    return ok


def run(exe: Path, timeout: float, evidence_dir: Path, keep: bool) -> int:
    tmp, project = copy_project()
    log_path = tmp / "g171.log"
    capture_path = tmp / "anthropic-capture.json"
    models_capture_path = tmp / "anthropic-models-capture.json"
    openai_models_capture_path = tmp / "openai-models-capture.json"
    AnthropicHandler.capture_path = capture_path
    AnthropicHandler.models_capture_path = models_capture_path
    AnthropicHandler.openai_models_capture_path = openai_models_capture_path
    server = ThreadingHTTPServer(("127.0.0.1", 0), AnthropicHandler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    evidence_dir = evidence_dir.resolve()
    evidence_dir.mkdir(parents=True, exist_ok=True)
    shot = evidence_dir / "g171-provider-regression.png"
    try:
        cmd = [
            str(exe),
            "--editor",
            "--path",
            str(project),
            f"--g171-shot={shot.as_posix()}",
            f"--g171-anthropic-endpoint=http://127.0.0.1:{port}/v1/messages",
            f"--g171-openai-endpoint=http://127.0.0.1:{port}/openai/v1/chat/completions",
        ]
        try:
            isolated_appdata = tmp / "appdata"
            isolated_localappdata = tmp / "localappdata"
            isolated_appdata.mkdir(parents=True, exist_ok=True)
            isolated_localappdata.mkdir(parents=True, exist_ok=True)
            env = os.environ.copy()
            env["APPDATA"] = str(isolated_appdata)
            env["LOCALAPPDATA"] = str(isolated_localappdata)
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
            print(f"G171_TIMEOUT after {timeout}s")
            print(output[-5000:])
            return 2
        output = (completed.stdout or "") + (completed.stderr or "")
        log_path.write_text(output, encoding="utf-8")
        (evidence_dir / "provider-settings.log").write_text(output, encoding="utf-8")
        print(f"G171_LOG={log_path}")
        for line in output.splitlines():
            if line.startswith("G171_"):
                print(line)
        if completed.returncode != 0:
            print(output[-5000:])
            return 1
        if "G171_RESULT=PASS" not in output or "G171_FAILURES=0" not in output:
            print(output[-5000:])
            return 1
        missing = [name for name in MARKERS if f"G171_PASS={name}" not in output]
        if missing:
            print("G171_MISSING=" + ",".join(missing))
            print(output[-5000:])
            return 1
        if not _check_anthropic_capture(capture_path):
            print(output[-5000:])
            return 1
        if not _check_anthropic_models_capture(models_capture_path):
            print(output[-5000:])
            return 1
        if not _check_openai_models_capture(openai_models_capture_path):
            print(output[-5000:])
            return 1
        return 0
    finally:
        server.shutdown()
        server.server_close()
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--evidence-dir", type=Path, default=EVIDENCE_ROOT / "g173")
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G171_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    return run(args.exe, args.timeout, args.evidence_dir, args.keep)


if __name__ == "__main__":
    sys.exit(main())
