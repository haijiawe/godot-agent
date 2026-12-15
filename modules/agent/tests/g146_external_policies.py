#!/usr/bin/env python3
"""G146 acceptance: external bridge per-client scope, quota and expiry.

The clients file is an array of objects. Each entry can restrict
`allow_tools` (exact name or prefix*), override `quota_limit`, and set a Unix
`expires_at`. This driver covers:

- scope allow/deny for normal tools, the workspace.read IO fast path, batches,
  and the privileged agent/ui_command method;
- per-client quota override (2 while the server default is 5) for both the
  connection window and the persistent ledger;
- real clock expiry, plus reload-time revocation of an expired client;
- external/stats policy counters.

Standard library only.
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

TOKEN_ALICE = "g146-alice-token-0123456789"
TOKEN_BOB = "g146-bob-token-0123456789"
TOKEN_CAROL = "g146-carol-token-0123456789"
TOKEN_ADMIN = "g146-admin-token-0123456789"
SERVER_LIMIT = 5
WINDOW_SECONDS = 60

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
        self.policy = result.get("clientPolicy", {})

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

    def tool(self, name: str, arguments: dict | None = None, request_id: str = "1") -> dict:
        return self.call("tools/call", {"name": name, "arguments": arguments or {}}, request_id)

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass


def _structured(reply: dict) -> dict:
    return reply.get("result", {}).get("structuredContent", {})


def _denied(reply: dict, code: str = "permission_denied") -> bool:
    result = reply.get("result", {})
    return bool(result.get("isError")) and _structured(reply).get("code") == code


def _error_code(reply: dict) -> int | None:
    error = reply.get("error")
    return int(error.get("code")) if isinstance(error, dict) and "code" in error else None


def _write_clients(path: Path, entries: list[dict]) -> None:
    path.write_text(json.dumps(entries, ensure_ascii=False, indent=2), encoding="utf-8")


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def _wait_for(log: Path, marker: str, timeout: float = 20.0) -> str:
    deadline = time.time() + timeout
    text = ""
    while time.time() < deadline:
        text = log.read_text(encoding="utf-8", errors="replace")
        if marker in text:
            return text
        time.sleep(0.1)
    return text


def _negative_policy(exe: Path, name: str, entry: dict, expected: str) -> None:
    root = Path(tempfile.mkdtemp(prefix=f"g146-{name}-"))
    project = root / "project"
    clients_file = root / "clients.json"
    log_path = root / f"g146-{name}.log"
    log = log_path.open("w", encoding="utf-8")
    try:
        shutil.copytree(DEFAULT_FIXTURE, project)
        _write_clients(clients_file, [entry])
        args = [
            str(exe), "--editor", "--headless", "--path", str(project),
            f"--agent-external-port={_free_port()}",
            f"--agent-external-clients-file={clients_file}",
        ]
        proc = subprocess.Popen(args, cwd=project, stdout=log, stderr=subprocess.STDOUT, text=True)
        try:
            text = _wait_for(log_path, "AGENT_EXTERNAL_AUTH_ERROR")
            check(f"{name}_reports_error", "AGENT_EXTERNAL_AUTH_ERROR" in text, text[-1200:])
            check(f"{name}_not_listening", "AGENT_EXTERNAL_LISTENING" not in text, text[-1200:])
            check(f"{name}_reason", expected in text, text[-1200:])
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


def run(exe: Path, keep: bool) -> None:
    _negative_policy(
        exe,
        "allow-tools-type",
        {"id": "alice", "token": "g146-bad-allow-tools", "allow_tools": "workspace.read"},
        "allow_tools must be an array",
    )
    _negative_policy(
        exe,
        "quota-range",
        {"id": "alice", "token": "g146-bad-quota", "quota_limit": 1000001},
        "quota_limit is out of range",
    )
    _negative_policy(
        exe,
        "expires-negative",
        {"id": "alice", "token": "g146-bad-expiry", "expires_at": -5},
        "expires_at must not be negative",
    )
    root = Path(tempfile.mkdtemp(prefix="g146-policies-"))
    project = root / "project"
    clients_file = root / "clients.json"
    quota_file = root / "quota.json"
    clients: list[RawClient] = []
    try:
        shutil.copytree(DEFAULT_FIXTURE, project)
        now = int(time.time())
        entries = [
            {
                "id": "alice",
                "token": TOKEN_ALICE,
                "allow_tools": ["workspace.read"],
                "quota_limit": 3,
                "expires_at": now + 3600,
            },
            {
                "id": "bob",
                "token": TOKEN_BOB,
                "allow_tools": ["scene.*"],
                "quota_limit": 5,
            },
            {
                "id": "carol",
                "token": TOKEN_CAROL,
                "expires_at": now + 3600,
            },
            {"id": "admin", "token": TOKEN_ADMIN},
        ]
        _write_clients(clients_file, entries)

        with V2Engine(
            exe=exe,
            project=project,
            token=TOKEN_ADMIN,
            clients_file=clients_file,
            quota_file=quota_file,
            quota_limit=SERVER_LIMIT,
            quota_window_seconds=WINDOW_SECONDS,
        ) as engine:
            admin = RawClient(engine.port, TOKEN_ADMIN)
            alice = RawClient(engine.port, TOKEN_ALICE)
            bob = RawClient(engine.port, TOKEN_BOB)
            carol = RawClient(engine.port, TOKEN_CAROL)
            clients.extend([admin, alice, bob, carol])

            check("admin_client_id", admin.client_id == "admin", admin.client_id)
            check("alice_client_id", alice.client_id == "alice", alice.client_id)
            check("bob_client_id", bob.client_id == "bob", bob.client_id)
            check("carol_client_id", carol.client_id == "carol", carol.client_id)
            check(
                "alice_policy_echo",
                alice.policy.get("allow_tools") == ["workspace.read"]
                and int(alice.policy.get("quota_limit", 0)) == 3
                and int(alice.policy.get("expires_at", 0)) == entries[0]["expires_at"],
                str(alice.policy),
            )
            check(
                "carol_policy_expiry_echo",
                int(carol.policy.get("expires_at", 0)) == entries[2]["expires_at"],
                str(carol.policy),
            )

            # tools/list is intentionally not filtered by allow_tools.
            alice_list = alice.call("tools/list", {}, "alice-list")
            check("scope_tools_list_shared", "result" in alice_list, str(alice_list)[:300])

            # Alice: allowed tool, denied normal tool, denied privileged method.
            alice_read = alice.tool("workspace.read", {"path": "project.godot"}, "alice-read")
            check(
                "scope_allow_workspace_read",
                alice_read.get("result", {}).get("isError") is False,
                str(alice_read)[:400],
            )
            alice_scene = alice.tool("scene.query", {"scene_path": "res://main.tscn"}, "alice-scene")
            check("scope_deny_scene_for_alice", _denied(alice_scene), str(alice_scene)[:400])
            alice_command = alice.call(
                "agent/ui_command", {"action": "llm_cache_stats"}, "alice-command"
            )
            check(
                "scope_deny_privileged_ui_command",
                _error_code(alice_command) == -32001,
                str(alice_command)[:400],
            )

            # Bob: prefix wildcard works, the workspace.read fast path is denied.
            bob_scene = bob.tool("scene.query", {"scene_path": "res://main.tscn"}, "bob-scene")
            check(
                "scope_prefix_allow_scene",
                bob_scene.get("result", {}).get("isError") is False,
                str(bob_scene)[:400],
            )
            bob_read = bob.tool("workspace.read", {"path": "project.godot"}, "bob-read")
            check("scope_deny_workspace_read_for_bob", _denied(bob_read), str(bob_read)[:400])

            # A batch is evaluated per entry; one allowed and one denied result.
            alice_batch = alice.call(
                "tools/batch",
                {
                    "calls": [
                        {
                            "name": "workspace.read",
                            "arguments": {"path": "project.godot"},
                        },
                        {"name": "scene.query", "arguments": {"scene_path": "res://main.tscn"}},
                    ]
                },
                "alice-batch",
            )
            batch_results = alice_batch.get("result", {}).get("results", [])
            check("scope_batch_two_results", len(batch_results) == 2, str(alice_batch)[:400])
            if len(batch_results) == 2:
                first = batch_results[0].get("result", {})
                second = batch_results[1].get("result", {})
                check(
                    "scope_batch_first_allowed",
                    first.get("isError") is False,
                    str(first)[:300],
                )
                check(
                    "scope_batch_second_denied",
                    bool(second.get("isError"))
                    and second.get("structuredContent", {}).get("code") == "permission_denied",
                    str(second)[:300],
                )

            # Alice quota is 3, not the server default 5: read, the denied call
            # and the batch are requests #1-#3.
            alice_third = alice.tool("workspace.read", {"path": "project.godot"}, "alice-third")
            check(
                "quota_override_same_connection",
                _error_code(alice_third) == -32000
                and "rate limit exceeded" in str(alice_third.get("error", {}).get("message", "")),
                str(alice_third)[:400],
            )
            alice_second_connection = RawClient(engine.port, TOKEN_ALICE)
            clients.append(alice_second_connection)
            alice_persistent = alice_second_connection.tool(
                "workspace.read", {"path": "project.godot"}, "alice-persistent"
            )
            check(
                "quota_override_persistent_ledger",
                _error_code(alice_persistent) == -32000
                and "persistent quota" in str(alice_persistent.get("error", {}).get("message", "")),
                str(alice_persistent)[:400],
            )

            # Bob still has his own 5-call bucket after Alice is exhausted.
            bob_still = bob.tool("scene.query", {"scene_path": "res://main.tscn"}, "bob-still")
            check(
                "quota_isolated_bob",
                bob_still.get("result", {}).get("isError") is False,
                str(bob_still)[:400],
            )

            # Real clock expiry: shorten Carol's policy through live reload, then
            # let the wall clock pass expires_at.
            entries[2]["expires_at"] = int(time.time()) + 2
            _write_clients(clients_file, entries)
            carol_reload = admin.call(
                "agent/ui_command", {"action": "reload_external_clients"}, "carol-reload"
            )
            check(
                "reload_shortens_expiry",
                bool(carol_reload.get("result", {}).get("ok", False)),
                str(carol_reload)[:400],
            )
            carol_valid = carol.call("tools/list", {}, "carol-valid")
            check("reload_keeps_valid_carol", "result" in carol_valid, str(carol_valid)[:300])
            time.sleep(2.6)
            carol_expired = carol.call("tools/list", {}, "carol-expired")
            check("expiry_after_clock", _error_code(carol_expired) == -32001, str(carol_expired)[:400])
            bob_alive = bob.call("tools/list", {}, "bob-alive")
            check("expiry_does_not_affect_others", "result" in bob_alive, str(bob_alive)[:300])

            # Reload an already-expired policy: surviving connections are revoked
            # and a fresh handshake with the same token is rejected.
            entries[0]["expires_at"] = int(time.time()) - 10
            _write_clients(clients_file, entries)
            reload_reply = admin.call(
                "agent/ui_command", {"action": "reload_external_clients"}, "reload"
            )
            reload_result = reload_reply.get("result", {})
            check("reload_ok", bool(reload_result.get("ok", False)), str(reload_reply)[:400])
            check(
                "reload_revokes_expired_connection",
                int(reload_result.get("revoked_connections", 0)) >= 1,
                str(reload_result)[:400],
            )
            alice_after = alice.call("tools/list", {}, "alice-after")
            check("expired_connection_rejected", _error_code(alice_after) == -32001, str(alice_after)[:400])
            alice_new = RawClient(engine.port, TOKEN_ALICE, expect_error=True)
            clients.append(alice_new)
            check(
                "expired_token_rejected_on_initialize",
                int(alice_new.init_error.get("code", 0)) == -32001,
                str(alice_new.init_error),
            )
            bob_after = bob.call("tools/list", {}, "bob-after")
            check("reload_keeps_bob", "result" in bob_after, str(bob_after)[:300])

            stats = admin.call("external/stats", {}, "stats").get("result", {})
            check("stats_scope_restricted", int(stats.get("client_scope_restricted", 0)) == 2, str(stats))
            check("stats_quota_overrides", int(stats.get("client_quota_overrides", 0)) == 2, str(stats))
            check("stats_expired_clients", int(stats.get("expired_clients", 0)) >= 1, str(stats))

        check("failures_zero", failed == 0, f"failed={failed}")
    finally:
        for client in clients:
            client.close()
        if not keep:
            shutil.rmtree(root, ignore_errors=True)
        else:
            print(f"G146_ROOT={root}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G146_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G146_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print(f"G146_PASSED={passed}")
    print("G146_RESULT=PASS" if failed == 0 else "G146_RESULT=FAIL")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())

