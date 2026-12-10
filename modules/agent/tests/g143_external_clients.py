#!/usr/bin/env python3
"""G143 acceptance: per-client external-bridge tokens and live revocation.

The bridge reads a clients file (id -> token). Each initialize returns its
clientId, a wrong token is rejected, `external/stats` reports active clients,
and `agent/ui_command reload_external_clients` revokes removed/rotated tokens
without disturbing surviving clients. Standard library only.
"""

from __future__ import annotations

import argparse
import json
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, DEFAULT_FIXTURE, V2Engine  # noqa: E402

TOKEN_A = "g143-alice-token-0123456789"
TOKEN_B = "g143-bob-token-0123456789"
TOKEN_B2 = "g143-bob-token-rotated-9876543210"
TOKEN_BAD = "g143-wrong-token-0000000000"

passed = 0
failed = 0


def check(name: str, condition: bool, detail: str = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


class RawClient:
    def __init__(self, port: int, token: str, expect_error: bool = False) -> None:
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=10)
        self.sock.settimeout(20)
        self.buffer = b""
        self.client_id = ""
        self.session_id = ""
        reply = self.call("initialize", {"token": token}, "init")
        if expect_error:
            self.init_error = reply.get("error", {})
            return
        self.init_error = {}
        if "error" in reply:
            raise RuntimeError(f"initialize failed: {reply['error']}")
        result = reply.get("result", {})
        self.client_id = str(result.get("clientId", ""))
        self.session_id = str(result.get("sessionId", ""))

    def _read(self) -> dict:
        while b"\n" not in self.buffer:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise RuntimeError("bridge closed")
            self.buffer += chunk
        line, self.buffer = self.buffer.split(b"\n", 1)
        return json.loads(line.decode("utf-8"))

    def call(self, method: str, params: dict | None = None, request_id: str = "1") -> dict:
        request = {"jsonrpc": "2.0", "id": request_id, "method": method}
        if params is not None:
            request["params"] = params
        self.sock.sendall((json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8"))
        return self._read()

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass


def _write_clients(path: Path, clients: dict[str, str]) -> None:
    path.write_text(json.dumps(clients, ensure_ascii=False, indent=2), encoding="utf-8")


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def _wait_for(log: Path, marker: str, timeout: float = 30.0) -> str:
    deadline = time.time() + timeout
    text = ""
    while time.time() < deadline:
        text = log.read_text(encoding="utf-8", errors="replace")
        if marker in text:
            return text
        time.sleep(0.1)
    return text


def _negative(exe: Path, name: str, extra: list[str], clients_body: str | None, expected: str) -> None:
    root = Path(tempfile.mkdtemp(prefix=f"g143-{name}-"))
    project = root / "project"
    clients_file = root / "clients.json"
    log_path = root / f"g143-{name}.log"
    log = log_path.open("w", encoding="utf-8")
    try:
        shutil.copytree(DEFAULT_FIXTURE, project)
        if clients_body is not None:
            clients_file.write_text(clients_body, encoding="utf-8")
            extra = [*extra, f"--agent-external-clients-file={clients_file}"]
        args = [
            str(exe), "--editor", "--headless", "--path", str(project),
            f"--agent-external-port={_free_port()}", *extra,
        ]
        proc = subprocess.Popen(args, cwd=project, stdout=log, stderr=subprocess.STDOUT, text=True)
        try:
            text = _wait_for(log_path, "AGENT_EXTERNAL_CLIENTS_ERROR")
            check(f"{name}_reports_error", "AGENT_EXTERNAL_CLIENTS_ERROR" in text, text[-1500:])
            check(f"{name}_not_listening", "AGENT_EXTERNAL_LISTENING" not in text, text[-1500:])
            check(f"{name}_reason", expected in text, text[-1500:])
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], capture_output=True)
        time.sleep(0.2)
    finally:
        log.close()
        shutil.rmtree(root, ignore_errors=True)


def _config_cases(exe: Path) -> None:
    _negative(
        exe, "mutual-exclusion", [f"--agent-external-token={TOKEN_A}"],
        json.dumps({"alice": TOKEN_A}),
        "mutually exclusive",
    )
    _negative(
        exe, "empty-token", [],
        json.dumps({"alice": ""}),
        "needs non-empty id and token",
    )
    _negative(
        exe, "duplicate-token", [],
        json.dumps([{"id": "alice", "token": TOKEN_A}, {"id": "bob", "token": TOKEN_A}]),
        "duplicate token",
    )
    _negative(
        exe, "duplicate-id", [],
        json.dumps([{"id": "alice", "token": TOKEN_A}, {"id": "alice", "token": TOKEN_B}]),
        "duplicate client id",
    )


def run(exe: Path, keep: bool) -> None:
    _config_cases(exe)
    root = Path(tempfile.mkdtemp(prefix="g143-clients-"))
    project = root / "project"
    clients_file = root / "clients.json"
    clients: list[RawClient] = []
    try:
        shutil.copytree(DEFAULT_FIXTURE, project)
        _write_clients(clients_file, {"alice": TOKEN_A, "bob": TOKEN_B})
        with V2Engine(exe=exe, project=project, token=TOKEN_A, clients_file=clients_file) as engine:
            alice = RawClient(engine.port, TOKEN_A)
            bob = RawClient(engine.port, TOKEN_B)
            clients.extend([alice, bob])
            check("alice_client_id", alice.client_id == "alice", alice.client_id)
            check("bob_client_id", bob.client_id == "bob", bob.client_id)
            check("isolated_sessions", bool(alice.session_id) and alice.session_id != bob.session_id)

            wrong = RawClient(engine.port, TOKEN_BAD, expect_error=True)
            clients.append(wrong)
            check("wrong_token_rejected", wrong.init_error.get("code") == -32001, str(wrong.init_error))

            stats_reply = alice.call("external/stats", {}, "stats-1")
            stats = stats_reply.get("result", {})
            clients_map = stats.get("clients", {})
            check("stats_client_auth", bool(stats.get("client_auth", False)), str(stats))
            check("stats_configured", int(stats.get("configured_clients", 0)) == 2, str(stats))
            check("stats_alice_active", int(clients_map.get("alice", 0)) >= 1, str(clients_map))
            check("stats_bob_active", int(clients_map.get("bob", 0)) >= 1, str(clients_map))

            listing = alice.call("tools/list", {}, "list-1")
            check("alice_tools_list", "result" in listing, str(listing)[:300])

            # Remove bob and reload: bob's existing connection loses authorization.
            _write_clients(clients_file, {"alice": TOKEN_A})
            reload_reply = alice.call("agent/ui_command", {"action": "reload_external_clients"}, "reload-1")
            reload_result = reload_reply.get("result", {})
            check("reload_removed", bool(reload_result.get("ok", False)) and int(reload_result.get("removed", 0)) == 1, str(reload_result))
            check("reload_revoked", int(reload_result.get("revoked_connections", 0)) >= 1, str(reload_result))

            bob_after = bob.call("tools/list", {}, "bob-after")
            check("bob_revoked", bob_after.get("error", {}).get("code") == -32001, str(bob_after)[:300])
            alice_after = alice.call("tools/list", {}, "alice-after")
            check("alice_survives", "result" in alice_after, str(alice_after)[:300])

            # Rotate bob's token: the old token fails, the new one gets bob again.
            _write_clients(clients_file, {"alice": TOKEN_A, "bob": TOKEN_B2})
            rotate_reply = alice.call("agent/ui_command", {"action": "reload_external_clients"}, "reload-2")
            rotate_result = rotate_reply.get("result", {})
            check("reload_added", bool(rotate_result.get("ok", False)) and int(rotate_result.get("added", 0)) == 1, str(rotate_result))

            old_bob = RawClient(engine.port, TOKEN_B, expect_error=True)
            clients.append(old_bob)
            check("old_token_rejected", old_bob.init_error.get("code") == -32001, str(old_bob.init_error))
            new_bob = RawClient(engine.port, TOKEN_B2)
            clients.append(new_bob)
            check("new_token_client_id", new_bob.client_id == "bob", new_bob.client_id)
            stats2 = alice.call("external/stats", {}, "stats-2").get("result", {})
            check("stats_bob_restored", int(stats2.get("clients", {}).get("bob", 0)) >= 1, str(stats2.get("clients", {})))

            # Rename bob to robert while keeping the same token: identity changed,
            # so the old connection must be revoked and a new handshake reports robert.
            _write_clients(clients_file, {"alice": TOKEN_A, "robert": TOKEN_B2})
            rename_reply = alice.call("agent/ui_command", {"action": "reload_external_clients"}, "reload-3")
            rename_result = rename_reply.get("result", {})
            check("reload_renamed", bool(rename_result.get("ok", False)) and int(rename_result.get("revoked_connections", 0)) >= 1, str(rename_result))
            new_bob_after = new_bob.call("tools/list", {}, "bob-renamed")
            check("renamed_connection_revoked", new_bob_after.get("error", {}).get("code") == -32001, str(new_bob_after)[:300])
            robert = RawClient(engine.port, TOKEN_B2)
            clients.append(robert)
            check("renamed_client_id", robert.client_id == "robert", robert.client_id)
            stats3 = alice.call("external/stats", {}, "stats-3").get("result", {})
            check("stats_renamed", int(stats3.get("clients", {}).get("robert", 0)) >= 1 and int(stats3.get("clients", {}).get("bob", 0)) == 0, str(stats3.get("clients", {})))

        check("failures_zero", failed == 0, f"failed={failed}")
    finally:
        for client in clients:
            client.close()
        if not keep:
            shutil.rmtree(root, ignore_errors=True)
        else:
            print(f"G143_ROOT={root}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G143_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G143_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print(f"G143_PASSED={passed}")
    print("G143_RESULT=PASS" if failed == 0 else "G143_RESULT=FAIL")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
