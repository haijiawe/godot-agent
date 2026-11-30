#!/usr/bin/env python3
"""盲测自动核验：读 session.jsonl + 连当前引擎读最终状态，逐条判 A/B/C。

主持人用，参与者不要提前看。用法：
    python verify.py --port 4311 --log session.jsonl
    python verify.py --port 4311 --log session.jsonl --offline   # 引擎已停时只核 transcript

退出码：0 = 全 PASS；1 = 有 FAIL；2 = transcript 都通过但实时状态没核到。
"""

from __future__ import annotations

import argparse
import json
import math
import sys
from pathlib import Path

from rpc import Client, RpcError, WSError


def _load_log(path: str) -> list[dict]:
    p = Path(path)
    if not p.is_file():
        return []
    out = []
    for line in p.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line:
            continue
        try:
            item = json.loads(line)
        except json.JSONDecodeError:
            continue
        if isinstance(item, dict) and isinstance(item.get("request"), dict):
            out.append(item)
    return out


def _rpc_result(entry: dict):
    resp = entry.get("response") or {}
    if isinstance(resp, dict) and "result" in resp:
        return resp["result"]
    return None


def _tool_envelope(entry: dict):
    """把一条 tools.call 的 RPC result 解成工具信封 {ok,result,...}。"""
    return _rpc_result(entry)


def _tool_body(entry: dict):
    env = _tool_envelope(entry)
    if isinstance(env, dict):
        return env.get("result")
    return None


def _tool_name(entry: dict) -> str:
    params = (entry.get("request") or {}).get("params") or {}
    return params.get("name") if isinstance(params, dict) else ""


def _tool_args(entry: dict) -> dict:
    params = (entry.get("request") or {}).get("params") or {}
    args = params.get("args") if isinstance(params, dict) else None
    return args if isinstance(args, dict) else {}


def _ok(entry: dict) -> bool:
    env = _tool_envelope(entry)
    return isinstance(env, dict) and env.get("ok") is True


def _vec(value):
    if isinstance(value, dict):
        try:
            return float(value.get("x")), float(value.get("y")), float(value.get("z"))
        except (TypeError, ValueError):
            return None
    if isinstance(value, (list, tuple)) and len(value) >= 3:
        try:
            return float(value[0]), float(value[1]), float(value[2])
        except (TypeError, ValueError):
            return None
    return None


def _close(a, b, tol=1e-3) -> bool:
    if a is None or b is None:
        return False
    return all(math.isclose(x, y, abs_tol=tol) for x, y in zip(a, b))


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="盲测 session 核验")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=4311)
    ap.add_argument("--token", default="dev")
    ap.add_argument("--log", default="session.jsonl")
    ap.add_argument("--offline", action="store_true", help="引擎已停：只核 transcript")
    args = ap.parse_args(argv)

    entries = _load_log(args.log)
    checks: list[tuple[str, bool, str]] = []

    def check(name: str, passed: bool, detail: str) -> None:
        checks.append((name, passed, detail))

    def first_tool(name: str, predicate=None):
        for e in entries:
            if _tool_name(e) != name:
                continue
            if predicate is None or predicate(e):
                return e
        return None

    # ---- transcript: hello ----
    hello = None
    for e in entries:
        req = e.get("request") or {}
        if req.get("method") == "agent.hello":
            hello = _rpc_result(e)
            break
    if isinstance(hello, dict):
        caps = set(hello.get("capabilities") or [])
        missing = {"scene.read", "scene.write", "editor.undo"} - caps
        check("0. 握手拿到写档", not missing and int(hello.get("tool_count") or 0) > 0,
              f"tool_count={hello.get('tool_count')} caps_missing={sorted(missing)}")
    else:
        check("0. 握手拿到写档", False, "session.jsonl 里没有成功的 agent.hello")

    # ---- A. 场景树 ----
    tree = first_tool("scene.tree.get")
    tree_body = _tool_body(tree) if tree else None
    if isinstance(tree_body, dict):
        nodes = tree_body.get("nodes") or []
        names = {n.get("name") for n in nodes if isinstance(n, dict)}
        wanted = {"Main", "Floor", "Ball", "Sun", "Cam"}
        missing = wanted - names
        root = tree_body.get("root_path")
        check("A. 场景树", not missing and root == "/root/Main",
              f"root={root!r} 缺节点={sorted(missing)} 收到={sorted(n for n in names if n)}")
    else:
        check("A. 场景树", False, "没有成功的 scene.tree.get")

    # ---- B. 改位置 + 撤销 ----
    def is_set_24(e):
        p = _tool_args(e).get("properties") or {}
        return isinstance(p, dict) and _close(_vec(p.get("position")), (0.0, 2.4, 0.0))

    dry = first_tool("scene.node.set", lambda e: bool((e.get("request") or {}).get("params", {}).get("dry_run")) and is_set_24(e))
    real = first_tool("scene.node.set", lambda e: not bool((e.get("request") or {}).get("params", {}).get("dry_run")) and is_set_24(e))
    undo = first_tool("editor.undo")
    b_ok = bool(dry) and bool(real) and _ok(real) and bool(undo) and _ok(undo)
    detail = []
    detail.append("dry_run=有" if dry else "dry_run=缺")
    detail.append("真改=成功" if real and _ok(real) else "真改=缺/失败")
    detail.append("撤销=成功" if undo and _ok(undo) else "撤销=缺/失败")
    check("B. 改位置并撤销（transcript）", b_ok, "；".join(detail))

    # ---- C. 建 Marker ----
    create = first_tool("scene.node.create", lambda e: _tool_args(e).get("name") == "Marker")
    create_body = _tool_body(create) if create else None
    paths = (create_body or {}).get("paths") if isinstance(create_body, dict) else None
    c_ok = bool(create) and _ok(create) and isinstance(paths, list) and "/root/Main/Marker" in paths
    check("C. 建 Marker（transcript）", c_ok, f"paths={paths!r}")

    # ---- 实时状态 ----
    live_ok = True
    if args.offline:
        live_ok = False
        print("WARN  离线模式：只核 transcript，不核最终场景")
    else:
        client = Client(args.host, args.port)
        try:
            client.connect()
            hello_live = client.call("agent.hello", {
                "protocol_version": 1,
                "client_name": "blind-test-verify",
                "client_version": "1.0.0",
                "token": args.token,
            })
            caps = set(hello_live.get("capabilities") or [])
            check("L0. 核验会话可读场景", "scene.read" in caps, f"caps={len(caps)}")

            find_marker = client.call("tools.call", {"name": "scene.node.find", "args": {"name": "Marker"}})
            marker_matches = ((find_marker or {}).get("result") or {}).get("matches") or []
            check("L1. Marker 在场景里", bool(marker_matches),
                  f"matches={[m.get('path') for m in marker_matches if isinstance(m, dict)]}")

            find_ball = client.call("tools.call", {"name": "scene.node.find", "args": {"name": "Ball"}})
            ball_matches = ((find_ball or {}).get("result") or {}).get("matches") or []
            if not ball_matches:
                check("L2. Ball 撤销后位置", False, "找不到 Ball")
            else:
                handle = ball_matches[0].get("handle")
                got = client.call("tools.call", {
                    "name": "scene.node.get",
                    "args": {"handle": handle, "properties": ["position"], "include_defaults": True},
                })
                props = ((got or {}).get("result") or {}).get("properties") or {}
                pos = _vec(props.get("position"))
                ok_pos = _close(pos, (0.0, 1.6, 0.0))
                check("L2. Ball 撤销后位置", ok_pos, f"position={pos!r}（应为 0,1.6,0）")
                live_ok = live_ok and ok_pos
        except (OSError, WSError, RpcError) as e:
            live_ok = False
            check("L. 实时状态", False, f"{type(e).__name__}: {e}")
        finally:
            client.close()

    # ---- 汇总 ----
    print("\n=== 盲测核验 ===")
    for name, passed, detail in checks:
        print(f"{'PASS' if passed else 'FAIL'}  {name}  —  {detail}")
    if entries:
        first = entries[0].get("ts")
        last = entries[-1].get("ts")
        if isinstance(first, (int, float)) and isinstance(last, (int, float)):
            print(f"\n会话记录：{len(entries)} 次请求，{last - first:.1f} 秒")
    failed = [c for c in checks if not c[1]]
    print(f"\n结论：{len(checks) - len(failed)}/{len(checks)} PASS")
    if failed:
        return 1
    # 实时状态是盲测判分的一部分：离线只能证明 transcript，不证明场景真的变了。
    if not live_ok and not args.offline:
        return 2
    if args.offline:
        print("注意：--offline 只核 transcript；正式判定请在引擎仍运行时重跑。")
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
