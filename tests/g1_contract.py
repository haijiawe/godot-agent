#!/usr/bin/env python3
"""G1 L2 contract harness: a no-engine fake dispatcher.

This is a reference implementation of the G1 contract in docs/02 §3–§4. It is
not product code and does not share implementation with the C++ module: the
real engine is checked by tests/g1_smoke.py (L3). The fake dispatcher exists so
capability, confirmation, busy, cancel and audit semantics can be exercised on
machines without a display or an engine binary (quality gates L2).
"""

from __future__ import annotations

import hashlib
import json
import sys
import time

CAP_READ_ONLY = {
    "workspace.read",
    "scene.read",
    "resource.read",
    "editor.read",
    "runtime.read",
    "task.write",
}
CAP_WRITE = CAP_READ_ONLY | {
    "workspace.write",
    "scene.write",
    "resource.write",
    "editor.control",
}
CAP_DANGER = CAP_WRITE | {"runtime.control", "git.write"}
CAP_FULL = CAP_DANGER

TIER_CAPS = {
    "read-only": CAP_READ_ONLY,
    "write": CAP_WRITE,
    "danger": CAP_DANGER,
    "full": CAP_FULL,
}
TIER_RANK = {"read-only": 1, "write": 2, "danger": 3, "full": 4}

TOOLS = {
    "workspace.read": {"capability": "workspace.read", "requires": [], "tier": "T1"},
    "workspace.apply_patch": {
        "capability": "workspace.write",
        "requires": ["workspace.read"],
        "tier": "T2",
        "confirmation": True,
    },
    "workspace.diagnostics": {"capability": "workspace.read", "requires": [], "tier": "T1"},
    "scene.query": {"capability": "scene.read", "requires": [], "tier": "T1"},
    "runtime.run": {
        "capability": "runtime.control",
        "requires": ["runtime.read"],
        "tier": "T3",
    },
    # Contract-only tools, registered by the real engine with --agent-contract-probe.
    "probe.requires_git": {
        "capability": "workspace.read",
        "requires": ["git.write"],
        "tier": "T1",
    },
    "probe.reenter_write": {
        "capability": "workspace.write",
        "requires": ["workspace.read"],
        "tier": "T2",
    },
}

PRODUCT_TOOLS = {k for k in TOOLS if not k.startswith("probe.")}


class Failure(RuntimeError):
    pass


CHECKS: list[str] = []


def check(condition: bool, name: str) -> None:
    if not condition:
        raise Failure(name)
    CHECKS.append(name)


class Session:
    def __init__(self, sid: str, tier: str, caps: set[str], max_tier: int) -> None:
        self.id = sid
        self.tier = tier
        self.caps = caps
        self.max_tier = max_tier
        self.cancelled = False
        self.cancel_reason = ""
        self.write_active = False
        self.write_tool = ""


class FakeDispatcher:
    def __init__(self, host_tier: str = "danger", contract_probe: bool = True) -> None:
        self.host_tier = host_tier
        self.host_caps = set(TIER_CAPS[host_tier])
        self.contract_probe = contract_probe
        self.sessions: dict[str, Session] = {}
        self.counter = 0
        self.default_id = ""
        self.tokens: dict[str, dict] = {}
        self.audit: dict[str, dict] = {}
        self.mutations = 0
        self.call_count = 0
        session = self.create_session(host_tier)
        self.default_id = session.id

    def create_session(self, tier: str) -> Session:
        if tier not in TIER_CAPS:
            raise ValueError("unknown tier")
        self.counter += 1
        sid = f"s{self.counter}"
        caps = set(TIER_CAPS[tier]) & self.host_caps
        max_tier = min(TIER_RANK[tier], TIER_RANK[self.host_tier])
        session = Session(sid, tier, caps, max_tier)
        self.sessions[sid] = session
        return session

    def visible(self, session: Session, name: str) -> bool:
        spec = TOOLS.get(name)
        if spec is None:
            return False
        if session.max_tier < TIER_RANK_INV[spec["tier"]]:
            return False
        if spec["capability"] not in session.caps:
            return False
        return all(cap in session.caps for cap in spec["requires"])

    def list_tools(self, sid: str) -> list[str]:
        session = self.sessions[sid]
        names = []
        for name in sorted(TOOLS):
            if name.startswith("probe.") and not self.contract_probe:
                continue
            if self.visible(session, name):
                names.append(name)
        return names

    def request_confirmation(self, sid: str, name: str, args: dict, dry_run: bool) -> str:
        session = self.sessions[sid]
        if not self.visible(session, name):
            raise FakeError("not_visible")
        spec = TOOLS[name]
        if not spec.get("confirmation") or dry_run:
            raise FakeError("precondition_failed")
        token = f"cfm-{len(self.tokens) + 1}"
        self.tokens[token] = {
            "session": sid,
            "tool": name,
            "digest": digest(args),
            "used": False,
            "expires": time.monotonic() + 60.0,
        }
        return token

    def call(
        self,
        sid: str,
        name: str,
        args: dict | None = None,
        *,
        dry_run: bool = True,
        token: str = "",
        timeout_ms: int = 0,
        delay_ms: int = 0,
        nested: bool = False,
    ) -> dict:
        args = dict(args or {})
        session = self.sessions.get(sid)
        if session is None:
            return {"ok": False, "code": "not_found"}
        if session.cancelled:
            return {"ok": False, "code": "cancelled", "data": {"started": False}}
        if not self.visible(session, name):
            return {"ok": False, "code": "not_visible", "data": {"tool": name}}

        started = time.monotonic()
        if name == "workspace.read":
            bad = next((k for k in args if k not in {"path", "offset", "limit"}), None)
            if bad is not None:
                return {
                    "ok": False,
                    "code": "invalid_params",
                    "data": {"param": bad, "expected": "known argument", "got": bad},
                }
            if not isinstance(args.get("path"), str):
                return {
                    "ok": False,
                    "code": "invalid_params",
                    "data": {"param": "path", "expected": "string", "got": type_name(args.get("path"))},
                }
            result = {"ok": True, "code": "ok", "data": {"text": "fake"}}
        elif name == "workspace.apply_patch":
            spec = TOOLS[name]
            if not dry_run and spec.get("confirmation"):
                if not token:
                    return {"ok": False, "code": "confirmation_required"}
                record = self.tokens.get(token)
                if (
                    record is None
                    or record["used"]
                    or record["session"] != sid
                    or record["tool"] != name
                    or record["digest"] != digest(args)
                    or record["expires"] <= time.monotonic()
                ):
                    return {"ok": False, "code": "unknown_token"}
            if not dry_run:
                if session.write_active:
                    return {"ok": False, "code": "busy", "data": {"active_tool": session.write_tool}}
                session.write_active = True
                session.write_tool = name
                try:
                    if token:
                        self.tokens[token]["used"] = True
                    self.mutations += 1
                    result = {"ok": True, "code": "ok", "data": {"applied": True}}
                finally:
                    session.write_active = False
                    session.write_tool = ""
            else:
                result = {"ok": True, "code": "ok", "data": {"applied": False}}
        elif name == "probe.requires_git":
            result = {"ok": True, "code": "ok", "data": {"session_id": sid}}
        elif name == "probe.reenter_write":
            if session.write_active:
                result = {"ok": False, "code": "busy", "data": {"nested": nested}}
            elif nested:
                result = {"ok": True, "code": "ok", "data": {"nested": True}}
            else:
                session.write_active = True
                session.write_tool = name
                try:
                    inner = self.call(sid, name, {}, dry_run=False, nested=True)
                    result = {
                        "ok": False,
                        "code": "busy" if inner["code"] == "busy" else inner["code"],
                        "data": {"inner_code": inner["code"]},
                    }
                finally:
                    session.write_active = False
                    session.write_tool = ""
        elif name == "runtime.run":
            result = {"ok": True, "code": "ok", "data": {"run_id": "run-fake"}}
        else:
            result = {"ok": True, "code": "ok", "data": {}}

        if delay_ms:
            time.sleep(delay_ms / 1000.0)
        elapsed_ms = int((time.monotonic() - started) * 1000)
        call_id = f"call-{self.call_count + 1}"
        self.call_count += 1
        if timeout_ms and elapsed_ms >= timeout_ms and result["ok"]:
            result = {
                "ok": False,
                "code": "timeout",
                "data": {"completed": True, "result": result, "timeout_ms": timeout_ms},
            }
        result["call_id"] = call_id
        result["elapsed_ms"] = elapsed_ms
        self.audit[call_id] = {
            "call_id": call_id,
            "session_id": sid,
            "tool": name,
            "args_sha256": digest(args),
            "ok": result["ok"],
            "code": result["code"],
            "elapsed_ms": elapsed_ms,
            "undo_seq": 0,
            "at_ms": int(time.time() * 1000),
        }
        return result

    def cancel(self, sid: str, reason: str = "cancelled") -> None:
        session = self.sessions[sid]
        session.cancelled = True
        session.cancel_reason = reason

    def close(self, sid: str) -> dict:
        if sid == self.default_id:
            return {"ok": False, "code": "precondition_failed"}
        if sid not in self.sessions:
            return {"ok": False, "code": "not_found"}
        del self.sessions[sid]
        return {"ok": True, "code": "ok"}


class FakeError(RuntimeError):
    def __init__(self, code: str) -> None:
        super().__init__(code)
        self.code = code


TIER_RANK_INV = {"T1": 1, "T2": 2, "T3": 3}


def digest(args: dict) -> str:
    payload = json.dumps(args, sort_keys=True, separators=(",", ":"), ensure_ascii=True)
    return hashlib.sha256(payload.encode("utf-8")).hexdigest()


def type_name(value: object) -> str:
    if isinstance(value, bool):
        return "bool"
    if isinstance(value, int):
        return "int"
    if isinstance(value, float):
        return "float"
    if isinstance(value, str):
        return "string"
    return type(value).__name__


def run() -> None:
    d = FakeDispatcher()
    check(len(d.host_caps) == 12, "host danger has 12 capabilities")
    check(len(d.list_tools(d.default_id)) == 7, "contract tools visible in danger")
    default = d.sessions[d.default_id]
    check(default.max_tier == 3, "default max tier")

    read = d.create_session("read-only")
    write = d.create_session("write")
    danger = d.create_session("danger")
    full = d.create_session("full")
    check(len(d.list_tools(read.id)) == 3, "read-only sees 3 tools")
    check(len(d.list_tools(write.id)) == 5, "write sees 5 tools")
    check(len(d.list_tools(danger.id)) == 7, "danger sees 7 tools")
    check(full.max_tier == 3, "full session capped at danger")
    check(not d.visible(read, "workspace.apply_patch"), "read-only hides patch")
    check(not d.visible(write, "runtime.run"), "write hides runtime")
    check(d.call(read.id, "workspace.apply_patch", {"patch": "x"}, dry_run=False)["code"] == "not_visible", "C1 not_visible")

    check(not d.visible(write, "probe.requires_git"), "requires-git hidden in write")
    check(d.visible(danger, "probe.requires_git"), "requires-git visible in danger")
    check(d.call(write.id, "probe.requires_git", dry_run=False)["code"] == "not_visible", "requires negative")
    check(d.call(danger.id, "probe.requires_git", dry_run=False)["code"] == "ok", "requires positive")

    busy = d.call(write.id, "probe.reenter_write", dry_run=False)
    check(busy["code"] == "busy", "C3 nested write busy")
    check(busy["data"]["inner_code"] == "busy", "C3 inner busy")
    check(not write.write_active, "C3 lock released")

    before = d.mutations
    dry = d.call(write.id, "workspace.apply_patch", {"patch": "small"}, dry_run=True)
    check(dry["code"] == "ok" and dry["data"]["applied"] is False, "T3 dry run")
    check(d.mutations == before, "T3 dry run no mutation")

    args = {"patch": "small"}
    check(d.call(write.id, "workspace.apply_patch", args, dry_run=False)["code"] == "confirmation_required", "T4 token required")
    token = d.request_confirmation(write.id, "workspace.apply_patch", args, False)
    check(d.call(write.id, "workspace.apply_patch", {**args, "patch": "other"}, dry_run=False, token=token)["code"] == "unknown_token", "T4 args mismatch")
    check(d.call(write.id, "workspace.apply_patch", args, dry_run=False, token=token)["code"] == "ok", "T4 valid token")
    check(d.call(write.id, "workspace.apply_patch", args, dry_run=False, token=token)["code"] == "unknown_token", "T4 reuse")
    check(d.call(danger.id, "workspace.apply_patch", args, dry_run=False, token=token)["code"] == "unknown_token", "T4 session bound")

    bad = d.call(read.id, "workspace.read", {"path": "a", "bogus": 1}, dry_run=False)
    check(bad["code"] == "invalid_params" and bad["data"]["param"] == "bogus", "T1 unknown arg")
    typed = d.call(read.id, "workspace.read", {"path": 1}, dry_run=False)
    check(typed["code"] == "invalid_params" and typed["data"]["got"] == "int", "T2 type error")

    timed = d.call(read.id, "workspace.read", {"path": "a"}, dry_run=False, delay_ms=5, timeout_ms=1)
    check(timed["code"] == "timeout" and timed["data"]["completed"] and timed["data"]["result"]["ok"], "soft timeout keeps result")

    dangerous = d.create_session("danger")
    d.cancel(dangerous.id)
    cancelled = d.call(dangerous.id, "workspace.read", {"path": "a"}, dry_run=False)
    check(cancelled["code"] == "cancelled" and cancelled["data"]["started"] is False, "C4 cancel before start")
    check(d.close(dangerous.id)["code"] == "ok", "close session")
    check(d.close(d.default_id)["code"] == "precondition_failed", "default cannot close")

    call_id = timed["call_id"]
    entry = d.audit[call_id]
    check(entry["tool"] == "workspace.read" and entry["session_id"] == read.id, "T6 audit identity")
    check(len(entry["args_sha256"]) == 64 and "elapsed_ms" in entry and "undo_seq" in entry, "T6 audit fields")

    print(f"G1 L2 PASS: {len(CHECKS)} checks")


def main() -> int:
    try:
        run()
        return 0
    except Failure as exc:
        print(f"G1 L2 FAIL: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
