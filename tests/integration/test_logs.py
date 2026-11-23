# -*- coding: utf-8 -*-
"""日志读取（``logs.*``）：agent 能不能**自己看见现场**。

前面几套证明的是"改得动、跑得对"。这一套补的是另一种能力：出错之后
**自己读现场**——进程自己的 `godot.log` 里写了什么、agenthost 模块有没有
留下 `agenthost.log`、最近的 ERROR/WARNING 是哪几条。

    logs.list → 有哪几份日志、在哪、多大、在不在
    logs.read → 某一份的尾部 N 行，可按级别过滤

三条被断言的行为约定（与 ``specs/tools/logs.toml`` 逐条对应）：

  1. 文件不存在是**正常结果**，不是错误：``exists=false`` + 空 ``lines``，
     而且绝不替调用方创建文件（造一个空文件会让下一次的 exists 变成假话）。
  2. ``total_lines`` 是**文件总行数**，不是返回的行数——agent 靠它与
     ``lines`` 长度的差判断自己是不是只看到了一截。
  3. ``level`` 是**按行文本匹配** ``ERROR`` / ``WARNING``，不是结构化解析。
     断言只敢写"返回的每一行都含 ERROR"，不写"所有 ERROR 行都被返回了"——
     后者是分类器的承诺，文本匹配给不了。

被测项目任意（日志在 ``user://logs/`` 下，跟项目走）。前提是引擎开着文件
日志：Godot PC 版默认开（``debug/file_logging/enable_file_logging.pc``），
所以每次启动都会把版本横幅写进 ``user://logs/godot.log``；关掉这项设置
的项目会让 R1/R2 变红，那不是工具坏了，是夹具没开日志。

用法：
    python test_logs.py --host 127.0.0.1 --port 4153   # 连已起的引擎
    python test_logs.py --self-test                   # 不需要引擎
    python run_engine.py --tests logs                 # 起引擎并跑
"""

import argparse
import re
import sys
from pathlib import Path

for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass

sys.path.insert(0, str(Path(__file__).resolve().parent))  # noqa: E402

from m3_helpers import (  # noqa: E402
    E_INVALID_PARAMS,
    Checker,
    call_tool,
)
from ws_client import PROTOCOL_VERSION, JsonRpcClient, WSClient  # noqa: E402

# ---------------------------------------------------------------------------
# 契约常量
# ---------------------------------------------------------------------------

# specs/tools/logs.toml 里的全部工具。写死名单而不是数个数：名单能指出多了谁、
# 少了谁；只数个数只能告诉你"不对"。
LOGS_TOOLS = ("logs.list", "logs.read")

# 来源写死在实现里（engine/modules/agenthost/tools/builtin/logs/logs_tools.cpp
# 的 kLogSources），这里照抄一份用于交叉校验。
SOURCES = ("editor", "agent")
LEVELS = ("all", "error", "warning")

ROOT = Path(__file__).resolve().parent.parent.parent
SPEC = ROOT / "specs" / "tools" / "logs.toml"
LOGS_CPP = ROOT / "engine" / "modules" / "agenthost" / "tools" / "builtin" / "logs" / "logs_tools.cpp"


# ---------------------------------------------------------------------------
# 起手
# ---------------------------------------------------------------------------


def open_session(host, port, timeout=20.0):
    """握手，拿启动档全集。

    logs.* 只要 engine.read（T1 只读），不需要危险档；不主动申请子集，
    这样"启动档到底给了什么"才可验证。
    """
    ws = WSClient(host, port, timeout=timeout)
    ws.connect()
    rpc = JsonRpcClient(ws, default_timeout_ms=30000)
    hello = rpc.call("agent.hello", {
        "protocol_version": str(PROTOCOL_VERSION),
        "client": {"name": "dsh-logs", "version": "0.1.0"},
        "token": "dev",
    })
    return ws, rpc, hello


def _names(rpc):
    return list(rpc.call("tools.list", {"detail": "names"}).get("tools") or [])


def _body(res):
    return (res or {}).get("result") or {}


# ---------------------------------------------------------------------------
# 组
# ---------------------------------------------------------------------------


def _group_surface(c, hello, rpc):
    c.eq(hello.get("mode"), "editor",
         "S1 hello.mode 是 editor（logs.* 是引擎侧只读工具，编辑器进程里就该可见）",
         "specs/protocol.toml agent.hello → mode")
    names = _names(rpc)
    missing = [n for n in LOGS_TOOLS if n not in names]
    c.ok(not missing, "S2 两个 logs 工具全部可见", "0 缺失", missing,
         "specs/tools/logs.toml")
    extra = [n for n in names if n.startswith("logs.") and n not in LOGS_TOOLS]
    c.ok(not extra, "S3 没有名单外的 logs.* 工具（清单与规格同步）", [], extra)


def _group_list(c, rpc):
    ok, res = call_tool(rpc, "logs.list")
    c.ok(ok, "L1 logs.list 可调", True, res, "specs/tools/logs.toml")
    if not ok:
        return
    body = _body(res)
    files = list(body.get("files") or [])
    c.eq(len(files), len(SOURCES), "L2 恰好列出两个来源（顺序 = editor、agent）")
    c.eq([f.get("source") for f in files], list(SOURCES),
         "L3 来源名与契约一致", "specs/tools/logs.toml [[tool.params]] values")

    for entry in files:
        src = entry.get("source")
        # path 必须是 user:// 形式：绝对路径是本机事实，不进协议。
        path = str(entry.get("path") or "")
        c.ok(path.startswith("user://logs/"),
             f"L4 {src} 的 path 是 user:// 形式（不回绝对路径）",
             "user://logs/...", path, "logs/README.md §来源写死")
        for key in ("size_bytes", "exists"):
            c.ok(key in entry, f"L5 {src} 的条目带 {key} 字段", True,
                 key in entry, "specs/tools/logs.toml [[tool.returns]]")

    editor = next((f for f in files if f.get("source") == "editor"), {})
    c.ok(editor.get("exists") is True, "L6 editor 日志存在（开着的引擎一定写过启动横幅）",
         True, editor.get("exists"), "logs/README.md §三条行为约定 1")
    c.ok(int(editor.get("size_bytes") or 0) > 0, "L7 editor 日志非空",
         "> 0", editor.get("size_bytes"))


def _group_read(c, rpc):
    ok, res = call_tool(rpc, "logs.read", {"source": "editor", "lines": 200})
    c.ok(ok, "R1 logs.read 可调", True, res, "specs/tools/logs.toml")
    if not ok:
        return
    body = _body(res)
    lines = list(body.get("lines") or [])
    c.ok(len(lines) >= 1, "R2 至少返回一行（引擎启动横幅）", ">= 1", len(lines),
         "logs/README.md §三条行为约定 2")
    c.eq(body.get("source"), "editor", "R3 回显 source")
    c.ok(int(body.get("total_lines") or 0) > 0, "R4 total_lines > 0（文件总行数，不是返回行数）",
         "> 0", body.get("total_lines"), "specs/tools/logs.toml [[tool.returns]] notes")
    c.ok(int(body.get("size_bytes") or 0) > 0, "R5 size_bytes > 0", "> 0",
         body.get("size_bytes"))
    c.ok(int(body.get("total_lines") or 0) >= len(lines),
         "R6 total_lines >= 返回行数（总行数不会比返回的少）",
         ">=", f"total_lines={body.get('total_lines')} lines={len(lines)}")
    c.ok(isinstance(body.get("truncated"), bool), "R7 truncated 是布尔值", bool,
         type(body.get("truncated")).__name__)

    # 全部行都是字符串（没有把行数组塞成一个大字符串）
    c.ok(all(isinstance(x, str) for x in lines), "R8 lines 的每个元素都是字符串",
         True, [type(x).__name__ for x in lines][:3])


def _group_limit(c, rpc):
    ok, res = call_tool(rpc, "logs.read", {"source": "editor", "lines": 5})
    c.ok(ok, "N1 lines=5 可调", True, res)
    if not ok:
        return
    body = _body(res)
    lines = list(body.get("lines") or [])
    c.ok(len(lines) <= 5, "N2 lines=5 时返回行数 <= 5（上限真的生效）", "<= 5",
         len(lines), "specs/tools/logs.toml [[tool.params]] lines max")


def _group_level(c, rpc):
    ok, res = call_tool(rpc, "logs.read", {"source": "editor", "level": "error", "lines": 50})
    c.ok(ok, "F1 level=error 可调", True, res)
    if not ok:
        return
    lines = list(_body(res).get("lines") or [])
    bad = [x for x in lines if "ERROR" not in x]
    c.ok(not bad, "F2 level=error 时每一行都含 ERROR（文本匹配）", "0 条不含 ERROR",
         bad[:3], "specs/tools/logs.toml [[tool.params]] level description")
    # 空结果不是错：这份日志可能一条 ERROR 都没有。
    if not lines:
        c.warn("F3 editor 日志里没有 ERROR 行（过滤结果为空，断言空过）",
               "不是失败：文本过滤的正确行为就是空", "logs/README.md §文本匹配")

    ok, res = call_tool(rpc, "logs.read", {"source": "editor", "level": "warning", "lines": 20})
    if ok:
        wl = list(_body(res).get("lines") or [])
        bad_w = [x for x in wl if "WARNING" not in x]
        c.ok(not bad_w, "F4 level=warning 时每一行都含 WARNING", "0 条不含 WARNING",
             bad_w[:3])
    else:
        c.warn("F4 level=warning 调用失败", str(res), "specs/tools/logs.toml")


def _group_bad_params(c, rpc):
    for val in ("nope", "Editor", ""):
        ok, res = call_tool(rpc, "logs.read", {"source": val})
        code = getattr(res, "code", None)
        c.ok(not ok and code == E_INVALID_PARAMS,
             f"E1 非法 source={val!r} → -32602", E_INVALID_PARAMS,
             code if not ok else "调通了", "specs/protocol.toml invalid_params")

    for val in ("info", "ERR", ""):
        ok, res = call_tool(rpc, "logs.read", {"level": val})
        code = getattr(res, "code", None)
        c.ok(not ok and code == E_INVALID_PARAMS,
             f"E2 非法 level={val!r} → -32602", E_INVALID_PARAMS,
             code if not ok else "调通了", "specs/protocol.toml invalid_params")


def _group_missing_source(c, rpc):
    """agent 日志不在时必须 exists=false 且**不报错**，也不许被创建出来。"""
    ok, res = call_tool(rpc, "logs.list")
    if not ok:
        c.warn("M1 读不到 logs.list，跳过缺失来源断言", str(res))
        return
    files = {f.get("source"): f for f in (_body(res).get("files") or [])}
    agent = files.get("agent") or {}

    ok, res = call_tool(rpc, "logs.read", {"source": "agent"})
    if agent.get("exists"):
        c.warn("M1 agent 日志存在，跳过 exists=false 断言",
               f"path={agent.get('path')} size={agent.get('size_bytes')}",
               "logs/README.md §三条行为约定 1")
        return

    c.ok(ok, "M1 agent 日志不存在时 logs.read 仍然成功（不报 not_found）", True, res,
         "logs/README.md §三条行为约定 1")
    if not ok:
        return
    body = _body(res)
    c.ok(body.get("exists") is False, "M2 exists=false", False, body.get("exists"))
    c.eq(list(body.get("lines") or []), [], "M3 lines 为空数组")
    c.eq(int(body.get("total_lines") or 0), 0, "M4 total_lines=0")
    c.eq(int(body.get("size_bytes") or 0), 0, "M5 size_bytes=0")

    # 读完之后也不能有文件：工具只读，绝不替调用方造文件。
    ok, res = call_tool(rpc, "logs.list")
    if ok:
        again = {f.get("source"): f for f in (_body(res).get("files") or [])}
        c.ok(not (again.get("agent") or {}).get("exists"),
             "M6 读过之后 agent 日志**仍然**不存在（只读工具不创建文件）", False,
             (again.get("agent") or {}).get("exists"), "logs/README.md §三条行为约定 1")


# ---------------------------------------------------------------------------
# 自检（不需要引擎）
# ---------------------------------------------------------------------------


def run_self_test() -> int:
    c = Checker("logs 工具面 self-test", real=False)
    if not SPEC.exists():
        c.ok(False, "自检 S0 specs/tools/logs.toml 存在", True, str(SPEC))
        print(f"\n自检：{c.passed} 通过 / {len(c.failures)} 失败")
        return 1

    raw = SPEC.read_text(encoding="utf-8")
    # TOML 里键是右对齐的（"name        = ..."），所以先归一空白再看。
    text = " ".join(raw.split())

    for name in LOGS_TOOLS:
        c.ok(f'name = "{name}"' in text, f"自检 S1 规格里有 {name}", True,
             f'name = "{name}"' in text, "specs/tools/logs.toml")
    c.eq(len(LOGS_TOOLS), 2, "自检 S2 名单是 2 个工具")
    c.eq(len(set(LOGS_TOOLS)), 2, "自检 S3 名单无重复")

    # 能力位：两个工具都复用 engine.read（不新增能力位）
    c.eq(text.count('capability = "engine.read"'), 2,
         "自检 S4 两个工具都用 engine.read")
    c.ok("scene.read" not in text and "engine.control" not in text,
         "自检 S5 不越界用别的能力位", True, True, "specs/capabilities.toml")

    # 枚举值必须与实现里的来源表、级别集合逐字一致
    c.ok('values = ["editor", "agent"]' in text, "自检 S6 source 的 values 是 editor|agent",
         True, 'values = ["editor", "agent"]' in text, "logs_tools.cpp kLogSources")
    c.ok('values = ["all", "error", "warning"]' in text,
         "自检 S7 level 的 values 是 all|error|warning", True,
         'values = ["all", "error", "warning"]' in text)

    # 数字边界：lines 默认 200、范围 1..5000
    for frag in ('default = 200', 'min = 1', 'max = 5000'):
        c.ok(frag in text, f"自检 S8 lines 的 {frag}", True, frag in text,
             "specs/tools/logs.toml [[tool.params]] lines")

    # 无参工具不写占位 params 块（specs/tools/README.md 的规矩）
    blocks = raw.split("[[tool]]")
    list_block = next((b for b in blocks if 'name       = "logs.list"' in b or 'name = "logs.list"' in b), "")
    c.ok(bool(list_block), "自检 S9 找到 logs.list 的 [[tool]] 块", True, bool(list_block))
    if list_block:
        c.ok("[[tool.params]]" not in list_block,
             "自检 S10 logs.list 没有 params 块（无参工具不写占位行）", False,
             "[[tool.params]]" in list_block, "specs/tools/README.md")

    # 实现里的来源表必须与规格的 values 一致（两份表漂移是本文件最想抓的东西）
    if LOGS_CPP.exists():
        cpp = LOGS_CPP.read_text(encoding="utf-8")
        found = re.findall(r'\{\s*"([a-z]+)",\s*"([a-z0-9_.]+)"\s*\}', cpp)
        names = tuple(n for n, _ in found)
        c.eq(names, SOURCES, "自检 S11 实现里的来源表与测试名单一致")
        files = dict(found)
        c.eq(files.get("editor"), "godot.log", "自检 S12 editor 对应 godot.log")
        c.eq(files.get("agent"), "agenthost.log", "自检 S13 agent 对应 agenthost.log")
        # 只读铁律：实现里不许出现写模式的 FileAccess
        c.ok("FileAccess::WRITE" not in cpp and "store_string" not in cpp,
             "自检 S14 实现里没有写文件的调用（只读工具）", False,
             "FileAccess::WRITE" in cpp, "logs/README.md §三条行为约定 1")
        c.ok("get_user_data_dir" in cpp,
             "自检 S15 路径来自 OS::get_singleton()->get_user_data_dir()", True,
             "get_user_data_dir" in cpp)
    else:
        c.ok(False, "自检 S11 实现文件存在", True, str(LOGS_CPP))

    c.eq(E_INVALID_PARAMS, -32602, "自检 S16 invalid_params 是 -32602",
         "specs/protocol.toml invalid_params")
    c.eq(len(LEVELS), 3, "自检 S17 级别是 3 档")

    print(f"\n自检：{c.passed} 通过 / {len(c.failures)} 失败")
    return 0 if not c.failures else 1


# ---------------------------------------------------------------------------
# main
# ---------------------------------------------------------------------------


def main() -> int:
    ap = argparse.ArgumentParser(description="logs.* 日志读取测试")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=4153)
    ap.add_argument("--self-test", action="store_true", help="不需要引擎，只校验规格与实现表")
    args = ap.parse_args()

    if args.self_test:
        return run_self_test()

    c = Checker("logs 日志读取", real=True)
    ws, rpc, hello = open_session(args.host, args.port)
    try:
        print("=== S 工具面 ===")
        _group_surface(c, hello, rpc)
        print("=== L 列举来源 ===")
        _group_list(c, rpc)
        print("=== R 读尾部 ===")
        _group_read(c, rpc)
        print("=== N 行数上限 ===")
        _group_limit(c, rpc)
        print("=== F 级别过滤 ===")
        _group_level(c, rpc)
        print("=== E 非法参数 ===")
        _group_bad_params(c, rpc)
        print("=== M 缺失来源 ===")
        _group_missing_source(c, rpc)
    finally:
        try:
            ws.close()
        except Exception:
            pass

    total = c.passed + len(c.failures)
    print(f"\n结果：通过 {c.passed} / 失败 {len(c.failures)} / 警告 {c.warned}（共 {total}）")
    if c.failures:
        for name in c.failures:
            print(f"  FAIL {name}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())