#!/usr/bin/env python3
"""G404M: a real model must discover and use `skill.load` on its own.

G404 proves the tool contract with a deterministic driver. This probe proves the
part a deterministic driver cannot: that an actual model, handed the exact
`tools` payload the kernel advertises, picks `skill.load` from 150+ tools, calls
it with the right arguments, reads the returned roster, and answers from that
real content.

Flow per turn:
  1. start a headless editor on a project with `.agent/skills/godot-scene-authoring`
  2. read `tools/list` over the external bridge (the kernel's own schema)
  3. ask the real gateway with those tools attached
  4. execute any `skill.load` call through the bridge (real kernel code path)
  5. feed the real result back and require the final answer to quote the skill

Skipped with G404M_REAL=SKIPPED when the gateway is not reachable.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g404m-skills-token"
PROJECT_NAME = "g404m-skills"
SKILL_NAME = "godot-scene-authoring"
SKILL_MARK = "SCENE_SKILL_MARK_7f3"

PROJECT_GODOT = """config_version=5

[application]

config/name="g404m-skills"
config/features=PackedStringArray("4.8")
"""

SKILL_MD = f"""---
name: {SKILL_NAME}
description: Author and verify Godot scenes through scene.query and scene.batch
---

# 场景编排约定

{SKILL_MARK}

写场景前先用 scene.query 读结构，再用 scene.batch 一次写入，最后回读验证。
"""


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def _connect(port: int, timeout: float = 60.0) -> socket.socket:
    deadline = time.time() + timeout
    last: Exception | None = None
    while time.time() < deadline:
        try:
            sock = socket.create_connection(("127.0.0.1", port), timeout=2.0)
            sock.settimeout(60.0)
            return sock
        except OSError as exc:  # noqa: PERF203
            last = exc
            time.sleep(0.25)
    raise RuntimeError(f"cannot connect to external bridge: {last}")


class Client:
    def __init__(self, sock: socket.socket) -> None:
        self.file = sock.makefile("rwb")
        self.next_id = 1

    def call(self, method: str, params: dict | None = None) -> dict:
        request: dict = {"jsonrpc": "2.0", "method": method, "id": self.next_id}
        self.next_id += 1
        if params is not None:
            request["params"] = params
        self.file.write((json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8"))
        self.file.flush()
        line = self.file.readline()
        if not line:
            raise RuntimeError("bridge closed the connection")
        return json.loads(line.decode("utf-8"))


def _wait_listen(log_path: Path, proc: subprocess.Popen, timeout: float = 90.0) -> None:
    deadline = time.time() + timeout
    while time.time() < deadline:
        if proc.poll() is not None:
            raise RuntimeError(log_path.read_text(encoding="utf-8", errors="replace")[-4000:])
        if "AGENT_EXTERNAL_LISTENING" in log_path.read_text(encoding="utf-8", errors="replace"):
            return
        time.sleep(0.1)
    raise RuntimeError("external bridge did not start")


def _gateway_alive(endpoint: str, timeout: float = 3.0) -> bool:
    host_port = endpoint.split("//", 1)[-1].split("/", 1)[0]
    host, _, port = host_port.partition(":")
    try:
        with socket.create_connection((host, int(port or 80)), timeout=timeout):
            return True
    except OSError:
        return False


def _post_model(endpoint: str, api_key: str, model: str, messages: list, tools: list) -> dict:
    url = endpoint.rstrip("/")
    if not url.endswith("/chat/completions"):
        url = url + "/chat/completions"
    payload = {
        "model": model,
        "messages": messages,
        "tools": tools,
        "tool_choice": "auto",
        "max_tokens": 2048,
        "stream": False,
    }
    request = urllib.request.Request(
        url,
        data=json.dumps(payload, ensure_ascii=False).encode("utf-8"),
        headers={"Content-Type": "application/json", "Authorization": f"Bearer {api_key}"},
        method="POST",
    )
    with urllib.request.urlopen(request, timeout=180) as response:
        return json.loads(response.read().decode("utf-8"))


def run(exe: Path, endpoint: str, api_key: str, model: str, keep: bool, timeout: float) -> int:
    if not _gateway_alive(endpoint):
        print(f"G404M_REAL=SKIPPED gateway {endpoint} unreachable")
        return 0

    port = _free_port()
    tmp = Path(tempfile.mkdtemp(prefix="g404m-skills-"))
    project = tmp / "project"
    project.mkdir(parents=True)
    (project / "project.godot").write_text(PROJECT_GODOT, encoding="utf-8")
    skill_dir = project / ".agent" / "skills" / SKILL_NAME
    skill_dir.mkdir(parents=True)
    (skill_dir / "SKILL.md").write_text(SKILL_MD, encoding="utf-8")
    appdata = os.environ.get("APPDATA")
    user_dir = Path(appdata) / "Godot" / "app_userdata" / PROJECT_NAME if appdata else None
    if user_dir is not None:
        shutil.rmtree(user_dir, ignore_errors=True)

    log_path = tmp / "g404m.log"
    checks: list[tuple[str, bool, str]] = []

    def check(name: str, condition: bool, detail: object = "") -> None:
        checks.append((name, bool(condition), str(detail)))

    log = log_path.open("w", encoding="utf-8")
    proc = subprocess.Popen(
        [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            f"--agent-external-port={port}",
            f"--agent-external-token={TOKEN}",
            "--agent-full",
        ],
        cwd=project,
        stdout=log,
        stderr=subprocess.STDOUT,
        text=True,
    )
    client: Client | None = None
    try:
        _wait_listen(log_path, proc, timeout)
        client = Client(_connect(port))
        client.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN})
        tools = client.call("tools/list", {}).get("result", {}).get("tools", [])
        advertised = {str(tool.get("name", "")) for tool in tools}
        check("schema advertises skill.load", "skill.load" in advertised, len(advertised))

        messages = [
            {"role": "system", "content": "You are a Godot editor agent. Use the provided tools; do not answer from memory."},
            {
                "role": "user",
                "content": "这个项目装了哪些技能？用工具查一次真实清单，然后告诉我唯一那个技能的名字和它的描述。",
            },
        ]
        first = _post_model(endpoint, api_key, model, messages, tools)
        choice = (first.get("choices") or [{}])[0].get("message", {})
        calls = choice.get("tool_calls") or []
        names = [str(call.get("function", {}).get("name", "")) for call in calls]
        check("model called a tool", bool(calls), names)
        check("model chose skill.load", "skill.load" in names, names)

        skill_calls = [call for call in calls if str(call.get("function", {}).get("name", "")) == "skill.load"]
        args = {}
        if skill_calls:
            raw = skill_calls[0].get("function", {}).get("arguments", "{}")
            try:
                args = json.loads(raw) if isinstance(raw, str) else raw
            except json.JSONDecodeError:
                args = {}
        check("model asked for the roster", bool(args.get("list")) or args.get("name") == SKILL_NAME or not args, args)

        messages.append({"role": "assistant", "content": choice.get("content") or "", "tool_calls": calls})
        executed = []
        for call in calls:
            fn = call.get("function", {})
            reply = client.call(
                "tools/call",
                {
                    "name": str(fn.get("name", "")),
                    "arguments": json.loads(fn.get("arguments") or "{}") if isinstance(fn.get("arguments"), str) else (fn.get("arguments") or {}),
                },
            )
            structured = reply.get("result", {}).get("structuredContent", {})
            executed.append(structured)
            messages.append(
                {
                    "role": "tool",
                    "tool_call_id": str(call.get("id", "")),
                    "content": json.dumps(structured, ensure_ascii=False)[:12000],
                }
            )
        check("tool executed ok", bool(executed) and all(item.get("ok") is True for item in executed), [item.get("code") for item in executed])
        check(
            "kernel returned the real skill",
            any(SKILL_NAME in json.dumps(item, ensure_ascii=False) for item in executed),
            [list(item.get("data", {}).keys()) for item in executed],
        )

        # Real models often spend a round confirming the roster before answering.
        # Keep feeding tool results back while it keeps calling tools; the probe
        # only grades the answer once the model actually stops calling them.
        answer = ""
        for _round in range(4):
            follow_up = _post_model(endpoint, api_key, model, messages, tools)
            follow_choice = (follow_up.get("choices") or [{}])[0].get("message", {})
            follow_calls = follow_choice.get("tool_calls") or []
            if not follow_calls:
                answer = str(follow_choice.get("content") or "")
                break
            messages.append(
                {
                    "role": "assistant",
                    "content": follow_choice.get("content") or "",
                    "tool_calls": follow_calls,
                }
            )
            for call in follow_calls:
                fn = call.get("function", {})
                raw_args = fn.get("arguments") or "{}"
                try:
                    call_args = json.loads(raw_args) if isinstance(raw_args, str) else (raw_args or {})
                except json.JSONDecodeError:
                    call_args = {}
                reply = client.call(
                    "tools/call",
                    {"name": str(fn.get("name", "")), "arguments": call_args},
                )
                messages.append(
                    {
                        "role": "tool",
                        "tool_call_id": str(call.get("id", "")),
                        "content": json.dumps(reply.get("result", {}).get("structuredContent", {}), ensure_ascii=False)[:12000],
                    }
                )
        check("final answer names the skill", SKILL_NAME in answer, answer[:200])
        check("final answer quotes the description", "scene.query" in answer or "场景" in answer, answer[:200])
        print("G404M_ANSWER=", answer.replace("\n", " ")[:600])
    finally:
        if client is not None:
            client.file.close()
        if proc.poll() is None:
            if os.name == "nt":
                subprocess.run(["taskkill", "/T", "/F", "/PID", str(proc.pid)], capture_output=True, text=True)
            else:
                proc.kill()
        try:
            proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            proc.kill()
        log.close()

    failed = 0
    for name, ok, detail in checks:
        if ok:
            print("G404M_PASS=", name)
        else:
            failed += 1
            print("G404M_FAIL=", name, " ", str(detail)[:400])
    print(f"G404M_TOTAL={len(checks)} G404M_FAILED={failed}")
    print(f"G404M_LOG={log_path}")
    if failed == 0 and not keep:
        shutil.rmtree(tmp, ignore_errors=True)
        if user_dir is not None:
            shutil.rmtree(user_dir, ignore_errors=True)
    return 1 if failed else 0


def main() -> int:
    parser = argparse.ArgumentParser(description="G404M real-model skill discovery probe")
    parser.add_argument("--exe", default=str(DEFAULT_EXE))
    parser.add_argument("--endpoint", default=os.environ.get("G404M_ENDPOINT", "http://127.0.0.1:3425/v1"))
    parser.add_argument("--api-key", default=os.environ.get("G404M_API_KEY", "magpie"))
    parser.add_argument("--model", default=os.environ.get("G404M_MODEL", "workbuddy-ai/hy4flash-free"))
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    args = parser.parse_args()
    return run(Path(args.exe), args.endpoint, args.api_key, args.model, args.keep, args.timeout)


if __name__ == "__main__":
    sys.exit(main())