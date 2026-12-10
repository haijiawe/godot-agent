#!/usr/bin/env python3
"""G82: external workspace.read fast path and opt-in snapshot dedupe.

The bridge must keep the normal tools/call contract while serving plain file
reads from the IO thread, and agent/snapshot must be able to omit the duplicate
capabilities list without changing the default response.
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g7-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g82-token"


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def _connect(port: int, timeout: float = 30.0) -> socket.socket:
    deadline = time.time() + timeout
    last: Exception | None = None
    while time.time() < deadline:
        try:
            sock = socket.create_connection(("127.0.0.1", port), timeout=2.0)
            sock.settimeout(15.0)
            return sock
        except OSError as exc:  # noqa: PERF203 - retry loop
            last = exc
            time.sleep(0.25)
    raise RuntimeError(f"cannot connect: {last}")


class Client:
    def __init__(self, sock: socket.socket) -> None:
        self.sock = sock
        self.file = sock.makefile("rwb")

    def call(self, method: str, params: dict | None = None, request_id: int = 1) -> dict:
        request: dict = {"jsonrpc": "2.0", "id": request_id, "method": method}
        if params is not None:
            request["params"] = params
        self.file.write((json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8"))
        self.file.flush()
        line = self.file.readline()
        if not line:
            raise RuntimeError("bridge closed the connection")
        return json.loads(line.decode("utf-8"))

    def close(self) -> None:
        try:
            self.file.close()
        finally:
            self.sock.close()


def _structured(reply: dict) -> dict:
    return reply.get("result", {}).get("structuredContent", {})


def _read(client: Client, path: str, request_id: int, **args: object) -> dict:
    payload = {"path": path}
    payload.update(args)
    return client.call("tools/call", {"name": "workspace.read", "arguments": payload}, request_id)


def _batch(client: Client, operations: list[dict], request_id: int, *, confirm: bool = False) -> dict:
    params: dict = {"name": "workspace.batch", "arguments": {"operations": operations}}
    if confirm:
        params["confirm"] = True
    return client.call("tools/call", params, request_id)


def _settings(client: Client, request_id: int, *, confirm: bool = False, **args: object) -> dict:
    params: dict = {"name": "engine.settings", "arguments": args}
    if confirm:
        params["confirm"] = True
    return client.call("tools/call", params, request_id)


def run_once(exe: Path, keep: bool) -> int:
    failures: list[str] = []
    checks = 0

    def check(name: str, condition: bool, detail: object = "") -> None:
        nonlocal checks
        checks += 1
        if not condition:
            failures.append(f"{name}: {detail}")

    port = _free_port()
    tmp = Path(tempfile.mkdtemp(prefix="g82-fast-read-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    binary_payload = bytes([0, 1, 2, 127, 128, 254, 255])
    (project / "g82.bin").write_bytes(binary_payload)
    log_path = tmp / "engine.log"
    log = log_path.open("w", encoding="utf-8")
    proc = subprocess.Popen(
        [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--agent-external-port={port}",
            f"--agent-external-token={TOKEN}",
        ],
        cwd=project,
        stdout=log,
        stderr=subprocess.STDOUT,
        text=True,
    )
    client: Client | None = None
    try:
        client = Client(_connect(port))
        init = client.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN}, 1)
        check("initialize", init.get("result", {}).get("serverInfo", {}).get("name") == "godot-agent-v2", init)
        listed = client.call("tools/list", {}, 2)
        names = {item["name"] for item in listed.get("result", {}).get("tools", [])}
        check("tools/list has workspace.read", "workspace.read" in names, sorted(names)[:5])

        full = client.call("agent/snapshot", {"legacy": True}, 3).get("result", {})
        dedup = client.call("agent/snapshot", {}, 4).get("result", {})
        dedup_again = client.call("agent/snapshot", {"dedupe": True}, 5).get("result", {})
        check("legacy snapshot keeps capabilities", "capabilities" in full, sorted(full))
        check("default snapshot omits capabilities", "capabilities" not in dedup, sorted(dedup))
        check("dedupe keeps tools", dedup.get("tools") == full.get("tools"), "tools differ")
        check("dedupe marker", dedup.get("deduped") is True, dedup.get("deduped"))
        check("dedupe cache stable", dedup_again == dedup, "second dedupe differs")
        full_size = len(json.dumps(full, ensure_ascii=False).encode("utf-8"))
        dedup_size = len(json.dumps(dedup, ensure_ascii=False).encode("utf-8"))
        check("dedupe size", dedup_size < int(full_size * 0.6), (full_size, dedup_size))

        before_reads = int(dedup.get("call_count", 0))
        first = _read(client, "project.godot", 6)
        first_body = _structured(first)
        check("read ok", first.get("result", {}).get("isError") is False, first)
        check("read payload ok", first_body.get("ok") is True, first_body)
        check("read text", "G7 External" in str(first_body.get("data", {}).get("text", "")), first_body.get("data", {}))
        check("read sha256", len(str(first_body.get("data", {}).get("sha256", ""))) == 64, first_body.get("data", {}))
        check("read call id", str(first_body.get("call_id", "")).startswith("call-"), first_body)

        paged = _structured(_read(client, "project.godot", 7, offset=0, limit=10))
        paged_data = paged.get("data", {})
        check("paged length", len(str(paged_data.get("text", ""))) <= 10, paged_data)
        check("paged next offset", int(paged_data.get("next_offset", -1)) == 10, paged_data)

        missing = _read(client, "missing-g82.txt", 8)
        missing_body = _structured(missing)
        check("missing is error", missing.get("result", {}).get("isError") is True, missing)
        check("missing code", missing_body.get("code") == "not_found", missing_body)

        escaped = _read(client, "../outside.txt", 9)
        escaped_body = _structured(escaped)
        check("escape denied", escaped_body.get("code") == "path_denied", escaped_body)

        tree = _structured(_read(client, "res://", 10, mode="tree", depth=1, max_entries=32))
        tree_data = tree.get("data", {})
        check("tree mode", tree_data.get("mode") == "tree" and tree_data.get("count", 0) > 0, tree_data)
        check("tree fallback ok", tree.get("ok") is True, tree)

        binary = _structured(_read(client, "g82.bin", 12, mode="bytes"))
        binary_data = binary.get("data", {})
        check("binary read ok", binary.get("ok") is True, binary)
        check("binary read encoding", binary_data.get("encoding") == "base64", binary_data)
        check("binary read bytes", base64.b64decode(str(binary_data.get("base64", ""))) == binary_payload, binary_data)
        check("binary read sha256", binary_data.get("sha256") == hashlib.sha256(binary_payload).hexdigest(), binary_data)
        chunk = _structured(_read(client, "g82.bin", 12, mode="bytes", offset=2, max_bytes=3))
        chunk_data = chunk.get("data", {})
        chunk_bytes = base64.b64decode(str(chunk_data.get("base64", "")))
        check("binary chunk read", chunk.get("ok") is True and chunk_bytes == binary_payload[2:5], chunk)
        check("binary chunk paging", chunk_data.get("bytes") == len(binary_payload) and chunk_data.get("truncated") is True and int(chunk_data.get("next_offset", -1)) == 5, chunk_data)
        check("binary chunk sha scope", chunk_data.get("sha256_scope") == "chunk" and chunk_data.get("sha256") == hashlib.sha256(binary_payload[2:5]).hexdigest(), chunk_data)

        denied_write = _structured(_batch(client, [{
            "action": "write", "to": "g82-denied.bin",
            "data_base64": base64.b64encode(b"denied").decode("ascii"),
        }], 13))
        check("binary write without confirmation denied", denied_write.get("code") == "confirmation_required", denied_write)

        written_payload = b"written\x00\xffbinary"
        written = _structured(_batch(client, [{
            "action": "write", "to": "g82-written.bin",
            "data_base64": base64.b64encode(written_payload).decode("ascii"),
            "overwrite": True,
        }], 14, confirm=True))
        check("binary write ok", written.get("ok") is True, written)
        check("binary write lands bytes", (project / "g82-written.bin").read_bytes() == written_payload, written)
        written_read = _structured(_read(client, "g82-written.bin", 15, mode="bytes"))
        check("binary write readback", base64.b64decode(str(written_read.get("data", {}).get("base64", ""))) == written_payload, written_read)

        settings_list = _structured(_settings(client, 16, action="list", scope="editor", prefix="interface/editor", limit=20))
        settings_data = settings_list.get("data", {})
        check("editor settings list", settings_list.get("ok") is True and settings_data.get("total", 0) > 0, settings_data)
        candidates = [item for item in settings_data.get("settings", []) if item.get("type") == "String"]
        check("editor settings has string key", bool(candidates), settings_data.get("keys"))
        if candidates:
            candidate = candidates[0]
            key = str(candidate["key"])
            current = str(candidate.get("value", ""))
            read_one = _structured(_settings(client, 17, action="get", scope="editor", key=key))
            check("editor settings get", read_one.get("ok") is True and read_one.get("data", {}).get("exists") is True, read_one)
            denied_setting = _structured(_settings(client, 18, action="set", scope="editor", key=key, value=current, value_type="string", save=False))
            check("editor settings set needs confirmation", denied_setting.get("code") == "confirmation_required", denied_setting)
            set_one = _structured(_settings(client, 19, action="set", scope="editor", key=key, value=current, value_type="string", save=False, confirm=True))
            check("editor settings set", set_one.get("ok") is True and set_one.get("data", {}).get("set") is True, set_one)
            check("editor settings readback", str(set_one.get("data", {}).get("readback", "")) == current, set_one)

        _read(client, "project.godot", 20)
        after = client.call("agent/snapshot", {}, 11).get("result", {})
        check("reads update call_count", int(after.get("call_count", 0)) >= before_reads + 4, after.get("call_count"))
        check("last call is read", after.get("last_call", {}).get("name") == "workspace.read", after.get("last_call"))
    except Exception as exc:  # noqa: BLE001 - test harness
        failures.append(f"exception: {exc!r}")
    finally:
        if client is not None:
            client.close()
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
        log.close()

    if failures:
        print(f"G82_FAST_READ=FAIL failures={len(failures)} checks={checks}")
        for item in failures:
            print(f"FAIL {item}")
        print(f"G82_LOG={log_path}")
        return 1
    print(f"G82_FAST_READ=PASS checks={checks}")
    if not keep:
        shutil.rmtree(tmp, ignore_errors=True)
    else:
        print(f"G82_TMP={tmp}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"missing engine: {args.exe}", file=sys.stderr)
        return 2
    return run_once(args.exe, args.keep)


if __name__ == "__main__":
    raise SystemExit(main())
