#!/usr/bin/env python3
"""Generate docs/reference/external-methods.md from external/external_server.{h,cpp}.

The external bridge is a hand-written if-chain over JSON-RPC method names, so
the method table in the docs drifts the moment someone adds a branch. This
generator derives the table from the source itself:

  * every `method == "x"` / `method != "x"` comparison in _handle();
  * methods answered on the IO-thread fast path (the `_try_fast_*` helpers);
  * the methods still answered while the main thread is blocked (the list in
    _readonly_request());
  * internal bookkeeping methods (`note.request["method"] = "..."`), which are
    never accepted from a client;
  * the protocol constants PROTOCOL_VERSION / STATE_SCHEMA from the header.

Usage:
  python tools/gen-external-methods.py           # rewrite the doc
  python tools/gen-external-methods.py --check   # exit 1 when the doc is stale
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HEADER = ROOT / "external" / "external_server.h"
SOURCE = ROOT / "external" / "external_server.cpp"
TARGET = ROOT / "docs" / "reference" / "external-methods.md"

# One-line purpose per method. Keys are checked against the source: a method in
# the source without a description (or a description for a method that no
# longer exists) fails generation, so the table cannot silently lose a row.
DESCRIPTIONS = {
    "initialize": "鉴权并建立连接会话；返回 `protocolVersion`、`protocol_version`、`state_schema`、`sessionId`",
    "notifications/initialized": "MCP 握手完成通知（无 id，不回包）",
    "ping": "存活探针 + 协议协商：`{protocol_version, state_schema}`；主线程阻塞时仍可应答",
    "tools/list": "工具清单（IO 线程快路径，按连接缓存）",
    "tools/call": "调用单个工具",
    "tools/batch": "批量调用工具（≤ 32 条）",
    "agent/snapshot": "宿主聚合快照（IO 线程快路径，带失效缓存）",
    "external/stats": "外部桥运行统计",
    "agent/metrics": "AgentMetrics 打点快照",
    "agent/tools/search": "工具检索（BM25 索引）",
    "agent/ui_state": "UI 视图状态投影",
    "agent/ui_command": "UI 命令（经 `AgentHost::ui_command`）",
    "agent/stats": "轻量运行状态（llm/chats/external 摘要）",
    "agent/subscribe": "订阅事件推送",
    "agent/unsubscribe": "取消事件订阅",
    "external/disconnect": "内部：连接断开清理（不接受客户端调用）",
    "external/complete_read": "内部：快路径 `workspace.read` 落账（不接受客户端调用）",
}
# Methods a client may call while the main thread is blocked in a tool; the
# probe names live in _readonly_request(), which is parsed below.
READONLY_NOTE = "主线程阻塞时可应答"
FASTPATH_METHODS = ("tools/list", "agent/snapshot", "workspace.read")


def _matching_brace(text: str, open_index: int) -> int:
    depth = 0
    for i in range(open_index, len(text)):
        c = text[i]
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                return i
    raise ValueError("unbalanced braces")


def _function_body(text: str, signature: str) -> str:
    start = text.index(signature)
    brace = text.index("{", start)
    return text[brace + 1 : _matching_brace(text, brace)]


def _extract() -> dict:
    header = HEADER.read_text(encoding="utf-8")
    source = SOURCE.read_text(encoding="utf-8")

    version_match = re.search(r"PROTOCOL_VERSION\s*=\s*(\d+)", header)
    schema_match = re.search(r'STATE_SCHEMA\s*=\s*"([^"]+)"', header)
    if not version_match or not schema_match:
        raise SystemExit("external_server.h: PROTOCOL_VERSION / STATE_SCHEMA missing")
    protocol_version = int(version_match.group(1))
    state_schema = schema_match.group(1)

    handle_body = _function_body(source, "void ExternalServer::_handle(")
    handled = set(re.findall(r'\bmethod\s*(?:==|!=)\s*"([^"]+)"', handle_body))

    fast = set()
    for match in re.finditer(r"bool ExternalServer::(_try_fast_\w+)\(", source):
        body = _function_body(source, match.group(0))
        fast.update(re.findall(r'get\("method",\s*""\)\)\s*!=\s*"([^"]+)"', body))
    fast_tools = set(
        re.findall(
            r'get\("name",\s*""\)\)\s*!=\s*"([^"]+)"',
            _function_body(source, "bool ExternalServer::_try_fast_workspace_read("),
        )
    )

    readonly_body = _function_body(source, "static bool _readonly_request(")
    readonly = set(re.findall(r'method\s*==\s*"([^"]+)"', readonly_body))

    internal = set(re.findall(r'note\.request\["method"\]\s*=\s*"([^"]+)"', source))

    public = handled - internal
    missing_desc = sorted((public | internal) - set(DESCRIPTIONS))
    extra_desc = sorted(set(DESCRIPTIONS) - (public | internal))
    if missing_desc or extra_desc:
        raise SystemExit(
            f"external methods changed: add/remove DESCRIPTIONS entries. undocumented={missing_desc} stale={extra_desc}"
        )
    return {
        "protocol_version": protocol_version,
        "state_schema": state_schema,
        "public": sorted(public),
        "internal": sorted(internal),
        "fast": fast | {("workspace.read" if t == "workspace.read" else t) for t in fast_tools},
        "readonly": readonly,
    }


def render() -> str:
    data = _extract()
    lines = [
        "<!-- Generated by tools/gen-external-methods.py; do not edit by hand. -->",
        "# 外部桥协议方法表（External Bridge Methods）",
        "",
        "生成源：`external/external_server.h`、`external/external_server.cpp`。",
        "修改处理器分支或协议常量后运行 `python tools/gen-external-methods.py` 重新生成本文件；",
        "`python tools/check.py` 会校验本文件与源码一致。",
        "",
        "## 协议常量",
        "",
        "| 常量 | 值 | 说明 |",
        "|---|---|---|",
        f"| `PROTOCOL_VERSION` | `{data['protocol_version']}` | 外部桥线协议版本；`initialize` 与 `ping` 响应均携带 `protocol_version` |",
        f"| `STATE_SCHEMA` | `{data['state_schema']}` | `agent/ui_state` 与 `agent/snapshot` 载荷结构标识；响应字段 `state_schema` |",
        "",
        "## 客户端可调用方法",
        "",
        "| 方法 | 鉴权 | IO 线程快路径 | 主线程阻塞时可应答 | 说明 |",
        "|---|---|---|---|---|",
    ]

    def row(method: str) -> str:
        auth = "否（握手入口）" if method == "initialize" else "是"
        fast = "是" if method in data["fast"] else "—"
        readonly = "是" if method in data["readonly"] else "—"
        description = DESCRIPTIONS[method]
        if method == "ping":
            description = f"存活探针 + 协议协商：返回 `protocol_version={data['protocol_version']}`、`state_schema={data['state_schema']}`；{READONLY_NOTE}"
        return f"| `{method}` | {auth} | {fast} | {readonly} | {description} |"

    for method in data["public"]:
        lines.append(row(method))
    lines += [
        "",
        "## 内部簿记方法（不接受客户端调用）",
        "",
        "| 方法 | 说明 |",
        "|---|---|",
    ]
    for method in data["internal"]:
        lines.append(f"| `{method}` | {DESCRIPTIONS[method]} |")
    lines += [
        "",
        "## 说明",
        "",
        "- 传输：127.0.0.1 本机 NDJSON JSON-RPC 2.0（每行一条消息），MCP 形状但非 stdio/SSE 传输。",
        "- 鉴权：未配置 token 时所有方法放行；配置 token 后除 `initialize` 外均须先握手（`-32001`）。",
        "- `ping` 的 `protocol_version` 是线协议版本（破坏性变更时递增），与 MCP 的 `protocolVersion` 字符串并存。",
        "",
    ]
    return "\n".join(lines)


def main() -> int:
    rendered = render()
    if "--check" in sys.argv:
        if not TARGET.exists():
            print(
                f"external methods: FAIL {TARGET.relative_to(ROOT)} is missing; run python tools/gen-external-methods.py",
                file=sys.stderr,
            )
            return 1
        if TARGET.read_text(encoding="utf-8") != rendered:
            print(
                "external methods: FAIL docs/reference/external-methods.md is stale; run python tools/gen-external-methods.py",
                file=sys.stderr,
            )
            return 1
        print("external methods: OK (docs/reference/external-methods.md matches external_server)")
        return 0
    TARGET.parent.mkdir(parents=True, exist_ok=True)
    TARGET.write_text(rendered, encoding="utf-8", newline="\n")
    print(f"wrote {TARGET.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
