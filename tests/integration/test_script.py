# -*- coding: utf-8 -*-
"""脚本测试执行（``script.test_run``）：让引擎自己跑一段脚本，并带回证据。

前面所有套件证明的是"改得动"：文件写进去了、场景树改了、撤销能回退。
这一套补的是最后一环——agent 写了一段 GDScript，**引擎能不能当场跑它**、
拿回 `run()` 的返回值，以及脚本 `print()` / `push_error()` 打出来的行。

被测工具（specs/tools/script.toml）：

  script.test_run(path, timeout_ms) -> {path, ok, result, logs, truncated, ms}

  * 脚本契约：能被 ``new()`` 实例化，且实现 ``func run() -> Variant``
  * ``result`` 是 `run()` 的返回值，原样返回
  * ``ok`` 只代表"脚本跑完了"；脚本自己的成败写在 ``result`` 里
  * ``logs`` 上限 200 行、单行 500 字符，超出则 ``truncated = true``
  * 失败：路径层面 -32007；读得到但跑不起来 -32011（带 ``data.phase``）

**超时不会打断已开始的脚本**：``timeout_ms`` 只在开始前校验预算（主线程不能抢占
GDScript 的执行）。本套因此只断言"越界报 -32602"，不断言"到点会停"——后者是
做不到的事，不该写成测试。

用法：
    python test_script.py --host 127.0.0.1 --port 4153   # 连 run_engine 起的引擎
    python test_script.py --self-test                    # 不需要引擎
    python run_engine.py --tests script                  # 起引擎并跑

真引擎分两段：

  N 段 连 ``--host/--port`` 那台引擎，只断言**不需要写文件**的部分（工具面、路径类
       错误、参数越界）。这一段不碰项目目录，所以对 fixtures 只读。

  R 段 **自起一台一次性引擎**、项目目录是临时新建的（含 project.godot + main.tscn），
       然后用 ``fs.write`` 把 ``.gd`` 写进那个临时工程再跑。为什么不写进
       ``tests/fixtures``：那个目录被编辑器侧断言绑死，多一个文件就可能改变
       ``resource.list`` 之类的结果。没有 ``fs.delete``，临时目录在收尾时用
       Python 整个删掉。
"""

import argparse
import os
import re
import shutil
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

sys.path.insert(0, str(Path(__file__).resolve().parent))  # noqa: E402

from m3_helpers import (  # noqa: E402
    E_INVALID_PARAMS,
    E_NOT_FOUND,
    E_PRECONDITION,
    Checker,
    call_tool,
)
from ws_client import PROTOCOL_VERSION, JsonRpcClient, WSClient  # noqa: E402

# ---------------------------------------------------------------------------
# 契约常量
# ---------------------------------------------------------------------------

TOOL = "script.test_run"
SPEC = Path(__file__).resolve().parent.parent.parent / "specs" / "tools" / "script.toml"
README = (Path(__file__).resolve().parent.parent.parent / "engine" / "modules"
          / "agenthost" / "tools" / "builtin" / "script" / "README.md")

# 与 engine/modules/agenthost/tools/builtin/script/script_tools.cpp 里的 constexpr 一致
MAX_LOG_LINES = 200
MAX_LOG_LINE_CHARS = 500
DEFAULT_TIMEOUT_MS = 5000
TIMEOUT_MIN = 1
TIMEOUT_MAX = 60000

RETURN_FIELDS = ("path", "ok", "result", "logs", "truncated", "ms")

# ---------------------------------------------------------------------------
# 脚本夹具（写成 Python 字符串，真引擎段用 fs.write 落盘）
# ---------------------------------------------------------------------------

# ① 返回字典：验 result 原样、字段值对
GD_BASIC = """extends RefCounted

func run() -> Variant:
\tprint("hello from script")
\treturn {"sum": 1 + 1, "name": "dsh", "list": [1, 2, 3]}
"""

# ②③ print 与 push_error/push_warning：验 logs 收行、且 push_error 不影响 ok
GD_PUSH = """extends RefCounted

func run() -> Variant:
\tprint("before push")
\tpush_error("boom_from_script")
\tpush_warning("warn_from_script")
\treturn 7
"""

# ⑤ 没有 run()：验 -32011 且 data.phase 存在
GD_NO_RUN = """extends RefCounted

func not_run() -> Variant:
\treturn 1
"""

# 额外：语法错误 → 应该在 load 相位就失败
GD_BROKEN = """extends RefCounted

func run() -> Variant
\treturn 1
"""

# 临时工程（R 段自起引擎用）。game 模式必须有主场景，否则引擎会抱怨没有主场景。
PROJECT_GODOT = """config_version=5

[application]

config/name="DSH Script Suite"
run/main_scene="res://main.tscn"

[rendering]

renderer/rendering_method="gl_compatibility"
renderer/rendering_method.mobile="gl_compatibility"
"""

MAIN_TSCN = """[gd_scene format=3]

[node name="Main" type="Node"]
"""


# ---------------------------------------------------------------------------
# 起手
# ---------------------------------------------------------------------------


def open_session(host, port, timeout=20.0, client="dsh-script"):
    """握手时省掉 requested_capabilities，拿启动档全集。

    script.test_run 要 engine.script（危险档），run_engine.py --tests script 会给
    引擎加 --agent-allow-danger；主动申请子集只会让"启动档到底给了什么"变得不可验证。
    """
    ws = WSClient(host, port, timeout=timeout)
    ws.connect()
    rpc = JsonRpcClient(ws, default_timeout_ms=30000)
    hello = rpc.call("agent.hello", {
        "protocol_version": str(PROTOCOL_VERSION),
        "client": {"name": client, "version": "0.1.0"},
        "token": "dev",
    })
    return ws, rpc, hello


def _names(rpc):
    return list(rpc.call("tools.list", {"detail": "names"}).get("tools") or [])


def _err(res):
    """把失败回包（RpcError）当字典看，避免到处写 getattr。"""
    return {
        "code": getattr(res, "code", None),
        "message": getattr(res, "message", "") or "",
        "data": getattr(res, "data", None) or {},
    }


def _body(res):
    """成功回包 → 工具自己返回的那个字典（信封是 {ok, result, undo_seq, ms}）。"""
    return (res or {}).get("result") or {}


def _logs(body):
    return [str(line) for line in (body.get("logs") or [])]


def _find_exe():
    """找引擎可执行文件。优先 run_engine.py 传下来的 DSH_ENGINE_EXE。"""
    for cand in (os.environ.get("DSH_ENGINE_EXE"),
                 os.environ.get("GODOT_EXE"),
                 os.environ.get("GODOT_CONSOLE_EXE"),
                 shutil.which("godot"),
                 shutil.which("godot4")):
        if cand and Path(cand).is_file():
            return str(Path(cand).resolve())
    return None


# ---------------------------------------------------------------------------
# N 段：连已有的引擎（只读，不碰项目目录）
# ---------------------------------------------------------------------------


def _group_surface(c, hello, rpc):
    c.ok(hello.get("mode") in ("editor", "game"),
         "N1 hello 报出了模式（editor 或 game）", "editor|game", hello.get("mode"),
         "specs/protocol.toml agent.hello → mode")

    names = _names(rpc)
    c.ok(TOOL in names, f"N2 {TOOL} 在 tools.list 里（危险位已给）", "in tools.list",
         TOOL in names, "specs/tools/script.toml")

    # 工具面必须是"一个"：多出别的 script.* 说明 specs 与代码不一致
    siblings = sorted(n for n in names if n.startswith("script."))
    c.eq(siblings, [TOOL], "N3 script 命名空间只有这一个工具（specs 与代码一致）",
         "specs/tools/script.toml")


def _group_negative(c, rpc):
    # ④ 不存在 → -32007
    ok, res = call_tool(rpc, TOOL, {"path": "res://no_such_script_zzz.gd"})
    e = _err(res)
    c.ok((not ok) and e["code"] == E_NOT_FOUND,
         "N4 不存在的脚本回 -32007", E_NOT_FOUND, e["code"],
         "specs/tools/script.toml errors = [not_found, ...]")
    c.ok("no_such_script_zzz" in e["message"],
         "N5 报错文本带上了那个路径（人能看出错在哪）", "含路径",
         e["message"])

    # 存在但不是 .gd → 仍然 -32007（不是"跑起来才发现不对"）
    ok, res = call_tool(rpc, TOOL, {"path": "res://project.godot"})
    e = _err(res)
    c.ok((not ok) and e["code"] == E_NOT_FOUND,
         "N6 非 .gd 文件回 -32007（在路径层面就拒）", E_NOT_FOUND, e["code"])

    # 不在 res:// 下 → -32007（user:// 是用户数据区，不是项目代码）
    ok, res = call_tool(rpc, TOOL, {"path": "user://evil.gd"})
    e = _err(res)
    c.ok((not ok) and e["code"] == E_NOT_FOUND,
         "N7 user:// 下的脚本回 -32007", E_NOT_FOUND, e["code"])

    # .. 穿越 → -32007
    ok, res = call_tool(rpc, TOOL, {"path": "res://../outside.gd"})
    e = _err(res)
    c.ok((not ok) and e["code"] == E_NOT_FOUND,
         "N8 含 .. 的路径回 -32007", E_NOT_FOUND, e["code"])

    # 参数越界 → -32602（ParamSpec 的 min/max 在 validate_args 里就挡掉）
    for bad, label in ((0, "N9"), (TIMEOUT_MAX + 1, "N10")):
        ok, res = call_tool(rpc, TOOL, {"path": "res://x.gd", "timeout_ms": bad})
        e = _err(res)
        c.ok((not ok) and e["code"] == E_INVALID_PARAMS,
             f"{label} timeout_ms={bad} 回 -32602（范围 {TIMEOUT_MIN}..{TIMEOUT_MAX}）",
             E_INVALID_PARAMS, e["code"], "specs/tools/script.toml params.timeout_ms")


# ---------------------------------------------------------------------------
# R 段：自起一台临时工程引擎，用 fs.write 落盘脚本再跑
# ---------------------------------------------------------------------------


def _spawn_engine(exe, project):
    """起一台 headless 游戏模式引擎，返回 (proc, port, log, log_name)。"""
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()

    log_fd, log_name = tempfile.mkstemp(prefix="script-suite-", suffix=".log")
    log = os.fdopen(log_fd, "wb")
    proc = subprocess.Popen(
        [exe, "--headless", "--path", str(project),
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


def _write_script(c, rpc, path, source):
    """用 fs.write 落盘（新文件，不需要确认）。返回是否写成功。"""
    ok, res = call_tool(rpc, "fs.write", {"path": path, "content": source},
                        timeout_ms=20000)
    if not ok:
        e = _err(res)
        c.ok(False, f"R0 写 {path} 失败", "写入成功", f"[{e['code']}] {e['message']}")
        return False
    body = _body(res)
    return c.ok(bool(body.get("created")),
                f"R0 写 {path}（新文件，无确认门）", True, body.get("created"),
                "specs/tools/resource.toml fs.write")


def _group_run(c):
    exe = _find_exe()
    if not exe:
        c.warn("R0 跳过真跑脚本段（没有引擎可执行文件）",
               "直接跑 test_script.py 时正常；用 run_engine.py --tests script 会带上 DSH_ENGINE_EXE")
        return

    project = Path(tempfile.mkdtemp(prefix="dsh-script-project-"))
    (project / "project.godot").write_text(PROJECT_GODOT, encoding="utf-8")
    (project / "main.tscn").write_text(MAIN_TSCN, encoding="utf-8")

    proc = None
    log = None
    log_name = None
    ws = None
    try:
        proc, port, log, log_name = _spawn_engine(exe, project)
        up = _wait_port(proc, port)
        if not c.ok(up, "R1 临时工程引擎起来了（一次性）", True,
                    f"port={port} exit={proc.poll()}", "tests/integration/run_engine.py"):
            return

        ws, rpc, _hello = open_session("127.0.0.1", port, client="dsh-script-run")

        # 工具面：这台引擎也得看得见（临时工程没有改动能力位）
        names = _names(rpc)
        if not c.ok(TOOL in names, "R2 临时工程里工具可见", "in tools.list", TOOL in names):
            return
        c.ok("fs.write" in names, "R3 fs.write 可用（本段用它落盘脚本）", True,
             "fs.write" in names)

        if not _write_script(c, rpc, "res://gd_basic.gd", GD_BASIC):
            return
        if not _write_script(c, rpc, "res://gd_push.gd", GD_PUSH):
            return
        if not _write_script(c, rpc, "res://gd_norun.gd", GD_NO_RUN):
            return
        if not _write_script(c, rpc, "res://gd_broken.gd", GD_BROKEN):
            return

        # ① 返回字典：result 原样、字段对
        ok, res = call_tool(rpc, TOOL, {"path": "res://gd_basic.gd"})
        c.ok(ok, "R4 能跑通的脚本调用成功", True, _err(res)["code"])
        if ok:
            b = _body(res)
            c.eq(b.get("path"), "res://gd_basic.gd", "R5 结果里的 path 是规范化后的路径",
                 "specs/tools/script.toml returns.fields")
            c.eq(b.get("ok"), True, "R6 ok=true（脚本跑完了）")
            r = b.get("result") or {}
            c.eq(r.get("sum"), 2, "R7 result 里 sum = 1 + 1 原样返回")
            c.eq(r.get("name"), "dsh", "R8 result 里 name 原样返回")
            c.eq(r.get("list"), [1, 2, 3], "R9 result 里的数组原样返回")
            c.eq(b.get("truncated"), False, "R10 没超上限时 truncated=false")
            c.ok(isinstance(b.get("ms"), int) and b.get("ms") >= 0,
                 "R11 ms 是非负整数（加载+实例化+run 的耗时）", "int >= 0", b.get("ms"))
            # ② print 进 logs
            logs = _logs(b)
            c.ok("hello from script" in logs,
                 "R12 print() 的输出出现在 logs 里", "logs 含 hello from script", logs)

        # ③ push_error：ok 仍是 true，但 logs 里有 ERROR 行
        ok, res = call_tool(rpc, TOOL, {"path": "res://gd_push.gd"})
        c.ok(ok, "R13 push_error 不会让调用失败", True, _err(res)["code"])
        if ok:
            b = _body(res)
            c.eq(b.get("ok"), True, "R14 push_error 之后 ok 仍为 true（ok 只表示跑完了）")
            c.eq(b.get("result"), 7, "R15 push_error 之后 run() 的返回值照样带回来")
            logs = _logs(b)
            joined = "\n".join(logs)
            c.ok(any("ERROR" in line for line in logs),
                 "R16 logs 里出现 ERROR 行（push_error 走同一条日志通道）", "存在 ERROR 行",
                 logs[:6], "engine/modules/agenthost/tools/builtin/script/README.md")
            c.ok("boom_from_script" in joined,
                 "R17 ERROR 行里带着脚本的原始错误文本", "含 boom_from_script", joined[:400])
            c.ok(any("WARNING" in line for line in logs),
                 "R18 push_warning 也进了 logs", "存在 WARNING 行", logs[:6])

        # ⑤ 没有 run()：-32011 且 data.phase 存在
        ok, res = call_tool(rpc, TOOL, {"path": "res://gd_norun.gd"})
        e = _err(res)
        c.ok((not ok) and e["code"] == E_PRECONDITION,
             "R19 没有 run() 的脚本回 -32011", E_PRECONDITION, e["code"],
             "specs/tools/script.toml errors = [precondition_failed]")
        phase = (e["data"] or {}).get("phase")
        c.ok(phase is not None, "R20 失败回包带 data.phase（load|instantiate|call）",
             "phase 存在", phase)
        c.eq(phase, "instantiate", "R21 缺 run() 归在 instantiate 相位")

        # 额外：语法错误应该在 load 相位就失败
        ok, res = call_tool(rpc, TOOL, {"path": "res://gd_broken.gd"})
        e = _err(res)
        c.ok((not ok) and e["code"] == E_PRECONDITION,
             "R22 语法错误的脚本回 -32011", E_PRECONDITION, e["code"])
        c.eq((e["data"] or {}).get("phase"), "load",
             "R23 语法错误归在 load 相位")
        c.ok(bool((e["data"] or {}).get("detail")),
             "R24 失败回包带 data.detail（原始错误文本）", "detail 非空",
             (e["data"] or {}).get("detail"))

        # ④ 不存在 → -32007（临时工程里也断言一次，确认与工程内容无关）
        ok, res = call_tool(rpc, TOOL, {"path": "res://gd_missing.gd"})
        e = _err(res)
        c.ok((not ok) and e["code"] == E_NOT_FOUND,
             "R25 临时工程里不存在的脚本回 -32007", E_NOT_FOUND, e["code"])

        # 超时不打断：只记录实际耗时，不假装能停
        ok, res = call_tool(rpc, TOOL, {"path": "res://gd_basic.gd", "timeout_ms": 1})
        if ok:
            b = _body(res)
            c.ok(b.get("ok") is True,
                 "R26 timeout_ms=1 也不会掐断已开始的脚本（只是预算校验）", True, b.get("ok"),
                 "engine/modules/agenthost/tools/builtin/script/README.md")
            c.warn("R27 记录一次超预算执行的真实耗时",
                   f"ms={b.get('ms')}（tools 不中断，真实耗时只能如实回报）")
    finally:
        if ws is not None:
            try:
                ws.close()
            except Exception:
                pass
        if proc is not None:
            try:
                proc.wait(timeout=20)
            except subprocess.TimeoutExpired:
                proc.kill()
                try:
                    proc.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    pass
        if log is not None:
            log.close()
        if log_name:
            try:
                os.unlink(log_name)
            except OSError:
                pass
        # 没有 fs.delete，所以临时工程（含 fs.write 落盘的 .gd）整个用 Python 删掉
        try:
            shutil.rmtree(project, ignore_errors=True)
        except Exception:
            pass


# ---------------------------------------------------------------------------
# 自检（不需要引擎）
# ---------------------------------------------------------------------------


def run_self_test() -> int:
    c = Checker("script self-test", real=False)

    raw = SPEC.read_text(encoding="utf-8")
    # TOML 里键是右对齐的（"name       = ..."），所以先归一空白再看。
    text = " ".join(raw.split())

    c.ok(f'name = "{TOOL}"' in text, f"自检 S1 规格里有 {TOOL}", True,
         f'name = "{TOOL}"' in text, "specs/tools/script.toml")
    c.ok('capability = "engine.script"' in text,
         "自检 S2 能力位是 engine.script（危险档）", True, "engine.script",
         "specs/capabilities.toml [group.danger]")
    c.ok('tier = "T2"' in text, "自检 S3 tier = T2", True, "T2")
    c.ok("undo = false" in text, "自检 S4 undo = false（执行代码不进撤销栈）", True, False)
    c.ok("dry_run = false" in text, "自检 S5 dry_run = false（执行没有预演）", True, False)
    c.ok("async = false" in text, "自检 S6 async = false", True, False)

    # summary 一句话、≤40 字
    m = re.search(r'^summary\s*=\s*"([^"]*)"', raw, re.MULTILINE)
    c.ok(m is not None, "自检 S7 有 summary", True, bool(m))
    if m:
        c.ok(len(m.group(1)) <= 40,
             "自检 S8 summary ≤ 40 字（tools.list 里一行能看完）", "<=40",
             f"{len(m.group(1))}：{m.group(1)}", "specs/tools/README.md")

    # 参数与契约
    c.ok('name = "path"' in text and 'required = true' in text,
         "自检 S9 path 是必填参数", True, "required = true")
    c.ok('name = "timeout_ms"' in text, "自检 S10 有 timeout_ms 参数", True, True)
    c.ok(f"default = {DEFAULT_TIMEOUT_MS}" in text,
         f"自检 S11 timeout_ms 默认 {DEFAULT_TIMEOUT_MS}", DEFAULT_TIMEOUT_MS, True)
    c.ok(f"min = {TIMEOUT_MIN}" in text and f"max = {TIMEOUT_MAX}" in text,
         f"自检 S12 timeout_ms 范围 {TIMEOUT_MIN}..{TIMEOUT_MAX}", True, True)
    # 超时不可中断这件事必须写在规格里，而不是只写在代码注释里
    c.ok("无法中断" in text or "不会中断" in text,
         "自检 S13 规格明确写了「脚本开始后无法中断」", True, True,
         "engine/modules/agenthost/tools/builtin/script/README.md")

    for field in RETURN_FIELDS:
        c.ok(field in text, f"自检 S14 returns 里声明了 {field}", True, field,
             "specs/tools/script.toml returns.fields")
    c.ok(f"max = {TIMEOUT_MAX}" in text, "自检 S15 上限与代码常量一致", True, True)

    # 错误码常量与契约一致
    c.eq(E_NOT_FOUND, -32007, "自检 S16 not_found 是 -32007",
         "specs/protocol.toml not_found")
    c.eq(E_PRECONDITION, -32011, "自检 S17 precondition_failed 是 -32011",
         "specs/protocol.toml precondition_failed")
    c.eq(E_INVALID_PARAMS, -32602, "自检 S18 invalid_params 是 -32602",
         "specs/protocol.toml invalid_params")

    # logs 上限是契约的一部分，改了必须同步改测试
    c.eq(MAX_LOG_LINES, 200, "自检 S19 logs 行数上限 200")
    c.eq(MAX_LOG_LINE_CHARS, 500, "自检 S20 logs 单行字符上限 500")

    # README 头部块（check-layout.py 的 FIELD_RE 只认 "key: value"，dir 是单独一行）
    if c.ok(README.is_file(), "自检 S21 目录 README 存在", True, README.is_file()):
        head = README.read_text(encoding="utf-8")
        c.ok(re.search(r"^<!--\s*$", head, re.MULTILINE) is not None,
             "自检 S22a README 头部块开在独占一行", True, True,
             "tools/check-layout.py parse_header")
        c.ok(re.search(r"^dir\s*$", head, re.MULTILINE) is not None,
             "自检 S22b README 头部 dir 是单独一行（路径由 layout.toml 给）", True, True,
             "tools/check-layout.py parse_header")
        for key, want in (
            ("purpose", "脚本测试执行：在引擎进程内跑项目里的 GDScript 测试脚本"),
            ("owner", "engine"),
            ("layer", "3"),
            ("depends", "[protocol, handle, dispatch]"),
            ("forbidden", "[io]"),
        ):
            # 冒号式，且允许列表字段带方括号（check-layout.py 的 parse_list 吃这个形状）
            c.ok(re.search(rf"^\s*{key}\s*:\s*{re.escape(want)}\s*$", head, re.MULTILINE) is not None,
                 f"自检 S22 README 头部 {key}: {want}", want, True,
                 "tools/check-layout.py parse_header")

    print(f"\n自检：{c.passed} 通过 / {len(c.failures)} 失败")
    return 0 if not c.failures else 1


# ---------------------------------------------------------------------------
# main
# ---------------------------------------------------------------------------


def main() -> int:
    ap = argparse.ArgumentParser(description="script.test_run 脚本测试执行")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=4153)
    ap.add_argument("--self-test", action="store_true", help="不需要引擎，只校验规格与常量")
    args = ap.parse_args()

    if args.self_test:
        return run_self_test()

    c = Checker("script 脚本测试执行", real=True)

    print("=== N 工具面与路径错误（连 run_engine 起的引擎）===")
    ws = None
    try:
        ws, rpc, hello = open_session(args.host, args.port)
        _group_surface(c, hello, rpc)
        _group_negative(c, rpc)
    except Exception as exc:  # 连不上就只跑 R 段，别把整套带崩
        c.warn("N 段跳过（连不上 --port 指定的引擎）", f"{type(exc).__name__}: {exc}")
    finally:
        if ws is not None:
            try:
                ws.close()
            except Exception:
                pass

    print("=== R 临时工程里真跑脚本（自起一次性引擎）===")
    _group_run(c)

    total = c.passed + len(c.failures)
    print(f"\n结果：通过 {c.passed} / 失败 {len(c.failures)} / 警告 {c.warned}（共 {total}）")
    if c.failures:
        for name in c.failures:
            print(f"  FAIL {name}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())