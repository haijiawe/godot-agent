#!/usr/bin/env python3
"""G144 acceptance: persistent external quota is per client, not per bridge.

With a clients file, each client id gets its own persistent bucket. Three
tool calls from alice and three from bob must all pass at limit=3; a fourth
alice call from a second connection is rejected by the persistent bucket while
bob stays unaffected. The ledger must contain two buckets.

Standard library only.
"""

from __future__ import annotations

import argparse
import json
import shutil
import socket
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, DEFAULT_FIXTURE, V2Engine  # noqa: E402

TOKEN_A = "g144-alice-token-0123456789"
TOKEN_B = "g144-bob-token-0123456789"
LIMIT = 3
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
    def __init__(self, port: int, token: str) -> None:
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=10)
        self.sock.settimeout(20)
        self.file = self.sock.makefile("rwb")
        self.next_id = 1
        reply = self.call("initialize", {"token": token})
        if "error" in reply:
            raise RuntimeError(f"initialize failed: {reply['error']}")
        self.client_id = str(reply.get("result", {}).get("clientId", ""))

    def call(self, method: str, params: dict | None = None) -> dict:
        request = {"jsonrpc": "2.0", "id": self.next_id, "method": method}
        self.next_id += 1
        if params is not None:
            request["params"] = params
        self.file.write((json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8"))
        self.file.flush()
        line = self.file.readline()
        if not line:
            raise RuntimeError("bridge closed the connection")
        return json.loads(line.decode("utf-8"))

    def read_project(self) -> dict:
        return self.call("tools/call", {"name": "workspace.read", "arguments": {"path": "project.godot"}})

    def close(self) -> None:
        try:
            self.file.close()
        finally:
            self.sock.close()


def _wait_ledger(path: Path, timeout: float = 5.0) -> dict:
    deadline = time.time() + timeout
    data: dict = {}
    while time.time() < deadline:
        if path.exists():
            try:
                data = json.loads(path.read_text(encoding="utf-8"))
                if data.get("buckets"):
                    return data
            except json.JSONDecodeError:
                pass
        time.sleep(0.1)
    return data


def run(exe: Path, keep: bool) -> None:
    root = Path(tempfile.mkdtemp(prefix="g144-quota-"))
    project = root / "project"
    clients_file = root / "clients.json"
    quota_file = root / "quota.json"
    clients: list[RawClient] = []
    try:
        shutil.copytree(DEFAULT_FIXTURE, project)
        clients_file.write_text(json.dumps({"alice": TOKEN_A, "bob": TOKEN_B}), encoding="utf-8")
        with V2Engine(
            exe=exe,
            project=project,
            token=TOKEN_A,
            clients_file=clients_file,
            quota_file=quota_file,
            quota_limit=LIMIT,
            quota_window_seconds=WINDOW_SECONDS,
        ) as engine:
            for index in range(LIMIT):
                reply = engine.call(
                    "tools/call",
                    {"name": "workspace.read", "arguments": {"path": "project.godot"}},
                )
                check(f"alice_call_{index + 1}", "result" in reply, str(reply)[:300])

            bob = RawClient(engine.port, TOKEN_B)
            clients.append(bob)
            check("bob_client_id", bob.client_id == "bob", bob.client_id)
            for index in range(LIMIT):
                reply = bob.read_project()
                check(f"bob_call_{index + 1}", "result" in reply, str(reply)[:300])

            # A second alice connection must still share alice's persistent bucket.
            alice2 = RawClient(engine.port, TOKEN_A)
            clients.append(alice2)
            blocked = alice2.read_project()
            error = blocked.get("error", {})
            check("alice_fourth_blocked", error.get("code") == -32000, str(blocked)[:300])
            check("alice_bucket_message", "persistent quota" in str(error.get("message", "")), str(error))

            stats = alice2.call("external/stats", {}).get("result", {})
            check("quota_dimension_client", stats.get("quota_dimension") == "client", str(stats))
            check("quota_buckets_two", int(stats.get("quota_buckets", 0)) == 2, str(stats))
            # The bridge flushes dirty quota buckets at most once per second.
            time.sleep(1.5)

        ledger = _wait_ledger(quota_file)
        buckets = ledger.get("buckets", {})
        counts = sorted(int(entry.get("count", 0)) for entry in buckets.values())
        check("ledger_two_buckets", len(buckets) == 2, str(ledger))
        check("ledger_counts", counts == [3, 4], str(counts))
        check("failures_zero", failed == 0, f"failed={failed}")
    finally:
        for client in clients:
            client.close()
        if not keep:
            shutil.rmtree(root, ignore_errors=True)
        else:
            print(f"G144_ROOT={root}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G144_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G144_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print(f"G144_PASSED={passed}")
    print("G144_RESULT=PASS" if failed == 0 else "G144_RESULT=FAIL")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
