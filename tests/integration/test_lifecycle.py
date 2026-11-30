# -*- coding: utf-8 -*-
"""生命周期工具的真机闭环：``editor.run.scene`` 真起停 + ``engine.quit`` 真退出。

之前这两条只有"未签字被拦"的负向断言：

* ``editor.run.scene`` 只验过 dry_run / stop 的确认门，从没真的把游戏跑起来；
* ``engine.quit`` 只验过 dry_run 与确认门，真退出会让同一台引擎后面的测试
  全部没机会跑，所以一直没测。

本套分两段：

  N 段 连 ``run_engine.py`` 起的编辑器（危险档），用 ``editor.run.scene``
       真跑 ``res://main.tscn``，轮询 dry_run 直到 ``currently_playing=true``；
       再走确认门 stop，轮询直到 ``currently_playing=false``。判据只看引擎
       自报状态，不看工具回包自述的 started/stopped。

  Q 段 自起一台一次性 headless 编辑器，确认 ``engine.quit(exit_code=7)``
       后进程真的以 7 退出。进程退出码是唯一判据——WebSocket 断开只能说明
       "连接没了"，区分不了正常退出与崩溃。

用法：
    python test_lifecycle.py --host 127.0.0.1 --port 4181
    python test_lifecycle.py --self-test
    python run_engine.py --tests lifecycle      # 自动带 --agent-allow-danger
"""

import argparse
import os
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass

sys.path.insert(0, str(Path(__file__).resolve().parent))

from m3_helpers import (  # noqa: E402
    E_CONFIRM,
    E_INVALID_PARAMS,
    E_NOT_FOUND,
    Checker,
    call_tool,
)
from ws_client import PROTOCOL_VERSION, JsonRpcClient, WSClient  # noqa: E402

RUN_TOOL = "editor.run.scene"
QUIT_TOOL = "engine.quit"
LIFECYCLE_TOOLS = (RUN_TOOL, QUIT_TOOL)
PLAY_SCENE = "res://main.tscn"
QUIT_CODE = 7


def _open_session(host, port):
    ws = WSClient(host, port, timeout=20.0)
    ws.connect()
    rpc = JsonRpcClient(ws, default_timeout_ms=30000)
    hello = rpc.call("agent.hello", {
        "protocol_version": PROTOCOL_VERSION,
        "client": {"name": "dsh-lifecycle", "version": "0.1.0"},
        "token": "dev",
    })
    return ws, rpc, hello


def _body(payload):
    if not isinstance(payload, dict):
        return {}
    body = payload.get("result")
    return body if isinstance(body, dict) else {}


def _err(payload):
    if isinstance(payload, dict):
        return {
            "code": payload.get("code"),
            "message": payload.get("message") or "",
            "data": payload.get("data"),
        }
    # RpcError 不是 dict（也不是 RuntimeError 子类），只能按属性读。
    return {
        "code": getattr(payload, "code", None),
        "message": getattr(payload, "message", "") or str(payload),
        "data": getattr(payload, "data", None),
    }


def _wait_state(rpc, want_playing, timeout=20.0):
    """轮询 dry_run 直到 is_playing_scene 等于 want_playing，回最后一次 body。"""
    deadline = time.time() + timeout
    last = {}
    while time.time() < deadline:
        ok, res = call_tool(rpc, RUN_TOOL, {"action": "run"}, dry_run=True)
        if ok:
            last = _body(res)
            if bool(last.get("currently_playing")) == want_playing:
                return True, last
        time.sleep(0.2)
    return False, last


def _group_surface(c, rpc):
    listing = rpc.call("tools.list", {})
    names = [t.get("name") for t in (listing.get("tools") or [])]
    missing = [n for n in LIFECYCLE_TOOLS if n not in names]
    c.eq(missing, [], "N1 两个生命周期工具在危险档可见")


def _group_run_scene(c, rpc):
    ok, res = call_tool(rpc, RUN_TOOL, {"action": "run", "scene": PLAY_SCENE}, dry_run=True)
    body = _body(res)
    c.ok(ok and body.get("would_run") is True,
         "N2 run dry_run 回 would_run=true", True, body)
    c.eq(body.get("currently_playing"), False, "N3 初始没有游戏在跑")

    ok, res = call_tool(rpc, RUN_TOOL, {"action": "run", "scene": PLAY_SCENE}, timeout_ms=30000)
    body = _body(res)
    c.ok(ok and body.get("started") is True, "N4 发起 run 回 started=true", True, body)

    reached, state = _wait_state(rpc, True)
    c.ok(reached, "N5 轮询到 currently_playing=true（游戏真的起来了）",
         True, state)
    playing = state.get("playing_scene") or ""
    c.ok(str(playing).endswith("main.tscn") or str(playing).endswith("main.scn"),
         "N6 正在跑的是请求的场景", "*main.tscn", playing)

    ok, res = call_tool(rpc, RUN_TOOL, {"action": "bogus"}, dry_run=True)
    c.eq(None if ok else res.code, E_INVALID_PARAMS, "N7 非法 action 回 -32602")
    ok, res = call_tool(rpc, RUN_TOOL,
                        {"action": "run", "scene": "res://no_such_lifecycle.tscn"}, dry_run=True)
    c.eq(None if ok else res.code, E_NOT_FOUND, "N8 不存在的场景回 -32007")

    ok, res = call_tool(rpc, RUN_TOOL, {"action": "stop"})
    c.eq(None if ok else res.code, E_CONFIRM, "N9 未签字 stop 被拦 -32012")
    token = (getattr(res, "data", None) or {}).get("confirm_token")
    c.ok(bool(token), "N10 stop 回包带 confirm_token", "非空", token)
    if token:
        ok, res = call_tool(rpc, RUN_TOOL, {"action": "stop"}, confirm=token)
        body = _body(res)
        c.ok(ok and body.get("stopped") is True, "N11 带票 stop 回 stopped=true", True, body)

    stopped, state = _wait_state(rpc, False)
    c.ok(stopped, "N12 轮询到 currently_playing=false（游戏真的停了）",
         False, state)


# ---------------------------------------------------------------------------
# Q 段：自起一次性引擎，验 engine.quit 真退出码
# ---------------------------------------------------------------------------


def _find_exe():
    raw = os.environ.get("DSH_ENGINE_EXE") or ""
    if not raw:
        return None
    path = Path(raw)
    if not path.exists():
        return None
    if path.name.endswith(".console.exe"):
        main = path.with_name(path.name.replace(".console.exe", ".exe"))
        if main.exists():
            return str(main)
    return str(path)


def _spawn_editor(exe, project):
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    log_fd, log_name = tempfile.mkstemp(prefix="lifecycle-suite-", suffix=".log")
    log = os.fdopen(log_fd, "wb")
    proc = subprocess.Popen(
        [exe, "--headless", "--editor", "--path", str(project),
         "--agent-port", str(port), "--agent-token", "dev", "--agent-allow-danger"],
        stdout=log, stderr=subprocess.STDOUT)
    return proc, port, log, log_name


def _wait_port(proc, port, timeout=90.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if proc.poll() is not None:
            return False
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.3):
                return True
        except OSError:
            time.sleep(0.15)
    return False


def _kill_tree(pid):
    if os.name == "nt":
        subprocess.call(["taskkill", "/PID", str(pid), "/T", "/F"],
                        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    else:
        try:
            os.kill(pid, 9)
        except OSError:
            pass


def _group_quit(c):
    exe = _find_exe()
    if not exe:
        c.ok(False, "Q0 找到引擎二进制（DSH_ENGINE_EXE）", "存在",
             os.environ.get("DSH_ENGINE_EXE"))
        return
    project = Path(__file__).resolve().parent.parent / "fixtures"
    proc, port, log, log_name = _spawn_editor(exe, project)
    ws = None
    try:
        if not _wait_port(proc, port):
            c.ok(False, "Q1 一次性引擎端口就绪", "就绪",
                 f"exit={proc.poll()}")
            return
        ws, rpc, hello = _open_session("127.0.0.1", port)
        c.eq(hello.get("mode"), "editor", "Q2 一次性引擎是编辑器模式")
        names = [t.get("name") for t in (rpc.call("tools.list", {}).get("tools") or [])]
        c.ok(QUIT_TOOL in names, "Q3 engine.quit 在危险档可见", True, names[-3:])

        ok, res = call_tool(rpc, QUIT_TOOL, {"exit_code": QUIT_CODE})
        e = _err(res)
        c.eq(None if ok else e["code"], E_CONFIRM, "Q4 未签字 quit 被拦 -32012")
        token = (e["data"] or {}).get("confirm_token")
        c.ok(bool(token), "Q5 quit 回包带 confirm_token", "非空", token)
        if not token:
            return
        sent = False
        try:
            call_tool(rpc, QUIT_TOOL, {"exit_code": QUIT_CODE}, confirm=token)
            sent = True
        except Exception:  # noqa: BLE001
            # 回包可能来不及发出进程就退了；这不算失败，判据看退出码。
            sent = True
        c.ok(sent, "Q6 带票 quit 已发出", True, sent)

        deadline = time.time() + 30.0
        while time.time() < deadline and proc.poll() is None:
            time.sleep(0.2)
        c.ok(proc.poll() is not None, "Q7 引擎进程真的退出", "已退出", proc.poll())
        c.eq(proc.poll(), QUIT_CODE, f"Q8 退出码 = {QUIT_CODE}")
    finally:
        if proc.poll() is None:
            _kill_tree(proc.pid)
            try:
                proc.wait(timeout=10)
            except Exception:  # noqa: BLE001
                pass
        if ws is not None:
            try:
                ws.close()
            except Exception:  # noqa: BLE001
                pass
        log.close()
        try:
            os.unlink(log_name)
        except OSError:
            pass


def run_against_engine(host, port):
    c = Checker("生命周期：run.scene / quit", real=True)
    try:
        ws, rpc, hello = _open_session(host, port)
    except Exception as e:  # noqa: BLE001
        c.ok(False, "连接并完成 agent.hello", "握手成功",
             f"{type(e).__name__}: {e}")
        return c.summary()
    try:
        c.eq(hello.get("mode"), "editor", "N0 连的是编辑器进程")
        _group_surface(c, rpc)
        _group_run_scene(c, rpc)
        _group_quit(c)
    finally:
        try:
            ws.close()
        except Exception:  # noqa: BLE001
            pass
    return c.summary()


def run_self_test():
    c = Checker("生命周期自检", real=False)
    c.eq(len(LIFECYCLE_TOOLS), 2, "生命周期工具名有 2 个")
    c.ok(PLAY_SCENE.startswith("res://") and PLAY_SCENE.endswith(".tscn"),
         "播放场景是 res:// 下的 .tscn", "res://*.tscn", PLAY_SCENE)
    c.ok(QUIT_CODE != 0, "退出码刻意用非 0，才能区分正常退出与默认 0", "!=0", QUIT_CODE)
    return c.summary()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=4181)
    ap.add_argument("--self-test", action="store_true")
    args = ap.parse_args()
    if args.self_test:
        return run_self_test()
    return run_against_engine(args.host, args.port)


if __name__ == "__main__":
    raise SystemExit(main())
