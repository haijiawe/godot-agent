"""test_onboarding.py — 按 examples/demo-project/README 的三条新手任务跑一遍。

它不是新的里程碑套件：存在的理由是让"文档里的步骤"变成可执行断言。
`tools/onboarding-check.py` 是它的薄包装（负责找引擎/收尸）。

判据只认回包，不认模型自述；headless 下截图失败是**预期**，记 WARN 不记 FAIL
（README 已写明 headless 没有渲染输出）。
"""

from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

from m3_helpers import Checker  # noqa: E402
from ws_client import JsonRpcClient, RpcError, WSClient  # noqa: E402

E_INVALID_PARAMS = -32602
E_PRECONDITION = -32011
CAPS = ["scene.read", "scene.write", "editor.scene", "editor.undo",
        "engine.read", "render.read"]


def _call(rpc, name: str, args: dict, **envelope):
    params = {"name": name, "args": args}
    params.update(envelope)
    try:
        return True, rpc.call("tools.call", params)
    except RpcError as e:
        return False, e


def _body(env):
    return (env or {}).get("result") or {}


def _pos(env):
    p = (_body(env).get("properties") or {}).get("position")
    if isinstance(p, dict):
        return (p.get("x"), p.get("y"), p.get("z"))
    if isinstance(p, list) and len(p) == 3:
        return tuple(p)
    return None


def _pos_ok(env, want, tol: float = 1e-3) -> bool:
    got = _pos(env)
    return (isinstance(got, tuple) and len(got) == 3
            and all(isinstance(v, (int, float)) and abs(float(v) - w) <= tol
                    for v, w in zip(got, want)))


def _find_count(rpc, name: str) -> int:
    ok, env = _call(rpc, "scene.node.find", {"name": name})
    if not ok:
        return -1
    return int(_body(env).get("count") or 0)


def main() -> int:
    ap = argparse.ArgumentParser(description="demo-project 新手任务回放")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=4141)
    args = ap.parse_args()

    c = Checker("ONBOARDING", real=True)
    t0 = time.monotonic()
    ws = WSClient(host=args.host, port=args.port)
    try:
        ws.connect()
    except Exception as e:  # noqa: BLE001
        print(f"连不上 {args.host}:{args.port}：{type(e).__name__}: {e}", file=sys.stderr)
        return 2

    rpc = JsonRpcClient(ws, default_timeout_ms=30000)
    try:
        hello = rpc.call("agent.hello", {
            "protocol_version": 1,
            "client_name": "onboarding-check",
            "client_version": "0.1",
            "requested_capabilities": CAPS,
            "token": "dev",
        })
    except RpcError as e:
        print(f"agent.hello 失败：[{e.code}] {e.message}", file=sys.stderr)
        ws.close()
        return 2

    caps = set(hello.get("capabilities") or [])
    tool_count = int(hello.get("tool_count") or 0)
    print(f"握手：{len(caps)} 个能力位，{tool_count} 个工具")
    c.ok(set(CAPS) <= caps, "H1 申请的能力位全部授予", f"{len(CAPS)} 个", sorted(caps),
         "docs/07 能力位不静默裁剪")
    c.ok(tool_count > 0, "H2 工具面非空", ">0", tool_count, "docs/06")

    # A：读场景树
    ok, env = _call(rpc, "scene.tree.get", {"depth": 2, "limit": 100})
    body = _body(env)
    nodes = body.get("nodes") or []
    names = {n.get("name"): n for n in nodes if isinstance(n, dict)}
    c.ok(ok, "A1 scene.tree.get 成功", "ok=true", env if not ok else "ok",
         "README 三、任务 A")
    c.eq(body.get("root_path"), "/root/Main", "A2 root_path == /root/Main",
         "README 三、任务 A")
    c.eq(body.get("total_matched"), 5, "A3 demo 场景共 5 个节点", "README 场景结构")
    c.ok("Ball" in names, "A4 找到 Ball 节点", "Ball", sorted(names),
         "README 三、任务 A")
    ball = (names.get("Ball") or {}).get("handle")

    # B：先 dry_run 再真改，回读必须显式 include_defaults
    ok_find, env_find = _call(rpc, "scene.node.find", {"name": "Ball"})
    matches = _body(env_find).get("matches") or []
    c.ok(ok_find and len(matches) == 1, "B1 scene.node.find 命中 1 个 Ball",
         "1", len(matches) if ok_find else env_find, "README 四、任务 B")
    if matches and isinstance(matches[0], dict) and isinstance(matches[0].get("handle"), int):
        ball = matches[0]["handle"]
    c.ok(isinstance(ball, int), "B2 Ball 有整数句柄", "int", type(ball).__name__,
         "README 四、任务 B")

    ok_dry, env_dry = _call(rpc, "scene.node.set",
                            {"handle": ball, "properties": {"position": [0, 2.4, 0]}},
                            dry_run=True)
    dry_body = _body(env_dry)
    c.ok(ok_dry and (env_dry or {}).get("dry_run") is True, "B3 dry_run 成功且信封带 dry_run",
         "dry_run=true", env_dry if not ok_dry else "dry_run=true", "README 四、任务 B")
    c.ok(isinstance(dry_body.get("steps"), list) and len(dry_body["steps"]) >= 2,
         "B4 dry_run 给出 do/undo 计划", ">=2 steps",
         dry_body.get("steps") if ok_dry else env_dry, "docs/06 §3.3.3")
    ok_get, env_get = _call(rpc, "scene.node.get",
                            {"handle": ball, "properties": ["position"],
                             "include_defaults": True})
    c.ok(ok_get and _pos_ok(env_get, (0, 1.6, 0)), "B5 dry_run 没改位置（仍 1.6）",
         "(0,1.6,0)", _pos(env_get), "README 四、任务 B：预演不改状态")

    ok_set, env_set = _call(rpc, "scene.node.set",
                            {"handle": ball, "properties": {"position": [0, 2.4, 0]}})
    seq = (env_set or {}).get("undo_seq") if ok_set else None
    c.ok(ok_set and isinstance(seq, int) and seq > 0, "B6 真改成功且 undo_seq > 0",
         "int > 0", seq if ok_set else env_set, "README 四、任务 B")
    ok_get, env_get = _call(rpc, "scene.node.get",
                            {"handle": ball, "properties": ["position"],
                             "include_defaults": True})
    c.ok(ok_get and _pos_ok(env_get, (0, 2.4, 0)), "B7 回读位置 == 2.4（显式 include_defaults）",
         "(0,2.4,0)", _pos(env_get), "README 四、任务 B")

    # C：建节点 → 撤销；再撤一步回到 Ball 原位置
    ok_c, env_c = _call(rpc, "scene.node.create",
                        {"type": "Node3D", "name": "Marker",
                         "properties": {"position": [2, 0.5, -2]}})
    cbody = _body(env_c)
    handles = cbody.get("handles") or []
    c.ok(ok_c and handles == [handles[0]] if handles else False, "C1 create 返回一个句柄",
         "1 个", handles if ok_c else env_c, "README 五、任务 C")
    c.ok(ok_c and (cbody.get("paths") or [""])[0] == "/root/Main/Marker",
         "C2 新节点路径 == /root/Main/Marker", "/root/Main/Marker",
         cbody.get("paths") if ok_c else env_c, "README 五、任务 C")

    ok_u, env_u = _call(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok_u and _find_count(rpc, "Marker") == 0, "C3 撤销后 Marker 消失",
         "count=0", _find_count(rpc, "Marker"), "README 四、任务 B：撤销")
    ok_u2, env_u2 = _call(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    ok_get, env_get = _call(rpc, "scene.node.get",
                            {"handle": ball, "properties": ["position"],
                             "include_defaults": True})
    c.ok(ok_u2 and ok_get and _pos_ok(env_get, (0, 1.6, 0)),
         "C4 再撤销一步，Ball 回到 1.6", "(0,1.6,0)", _pos(env_get),
         "docs/07：撤销真的回滚状态")

    # 信封层保护：dry_run 塞进 args 必须 -32602
    ok_bad, err = _call(rpc, "scene.node.set",
                        {"handle": ball, "properties": {"position": [0, 1.6, 0]},
                         "dry_run": True})
    c.ok(not ok_bad and isinstance(err, RpcError) and err.code == E_INVALID_PARAMS,
         "D1 dry_run 塞进 args → -32602（信封参数不在 args 里）", E_INVALID_PARAMS,
         getattr(err, "code", None), "README 六、两个看起来像 bug 的回包")

    # 截图：headless 下预期失败，记 WARN
    ok_shot, shot = _call(rpc, "render.screenshot", {"max_width": 320})
    if ok_shot:
        c.ok(bool(_body(shot).get("base64")), "E1 render.screenshot 返回 base64",
             "非空", "空", "README 五、任务 C")
    else:
        code = getattr(shot, "code", None)
        if code == E_PRECONDITION:
            c.warn("E1 headless 截图预期失败（-32011），真窗口下才验", "README 五、任务 C")
        else:
            c.ok(False, "E1 截图失败但不是预期的 -32011", E_PRECONDITION, code,
                 "README 五、任务 C")

    print(f"\n回放耗时 {time.monotonic() - t0:.1f}s")
    c.summary()
    ws.close()
    return 0 if not c.failures else 1


if __name__ == "__main__":
    raise SystemExit(main())
