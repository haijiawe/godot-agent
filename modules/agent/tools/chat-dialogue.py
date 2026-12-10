#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把 ChatStore 的 JSON 转成可读对话 markdown。

用法：
  python tools/chat-dialogue.py docs/evidence/g291/agent-chats-g291-run1.json -o out.md
  python tools/chat-dialogue.py <chatstore.json> -o out.md --chat-id <id> --max-arg 900

设计目标：给人看，不是给机器看。
- base64 一律替换成 `<base64 12345 chars>`，否则一行能到几 MB；
- 工具参数压成单行紧凑 JSON，超过 --max-arg 截断并标注总长；
- 工具回包保留头部 --max-result 字符，末尾补 `… (共 N 字符)`；
- 助手正文全文保留（这是模型说的话，删了就失真）。
"""
from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

B64_RE = re.compile(r"(data:image/[a-z]+;base64,)?[A-Za-z0-9+/]{400,}={0,2}")


def strip_b64(text: str) -> str:
    """把长 base64 段替换成长度标记，其他内容原样保留。"""
    def repl(m: re.Match) -> str:
        return f"<base64 {len(m.group(0))} chars>"

    return B64_RE.sub(repl, text)


def compact(obj: object, limit: int) -> str:
    try:
        raw = json.dumps(obj, ensure_ascii=False, separators=(",", ":"))
    except (TypeError, ValueError):
        raw = str(obj)
    raw = strip_b64(raw)
    if len(raw) > limit:
        return raw[:limit] + f" … (共 {len(raw)} 字符)"
    return raw


def fence(text: str, lang: str = "") -> str:
    return f"```{lang}\n{text}\n```"


def render(messages: list[dict], args: argparse.Namespace) -> str:
    out: list[str] = []
    call_names: dict[str, str] = {}
    idx = 0

    for msg in messages:
        role = msg.get("role", "?")
        content = msg.get("content") or ""
        if not isinstance(content, str):
            content = compact(content, args.max_arg)
        content = strip_b64(content)

        if role == "system":
            head = content.splitlines()[0] if content else ""
            out.append(f"### [system] {len(content)} 字符，首行：{head[:120]}")
            out.append("")
            continue

        if role == "user":
            idx += 1
            out.append(f"### {idx}. user")
            out.append("")
            out.append(content if len(content) <= args.max_user else content[: args.max_user] + f" … (共 {len(content)} 字符)")
            out.append("")

            images = msg.get("images")
            if images:
                out.append(f"- 附带图片 {len(images)} 张：{compact(images, 200)}")
                out.append("")
            continue

        if role == "assistant":
            idx += 1
            out.append(f"### {idx}. assistant")
            out.append("")
            if content.strip():
                out.append(content)
            else:
                out.append("_(空正文，只有工具调用)_")
            out.append("")

            for call in msg.get("tool_calls") or []:
                fn = call.get("function") or {}
                name = fn.get("name") or "?"
                cid = call.get("id") or ""
                call_names[cid] = name
                out.append(f"→ **{name}**  `{compact(fn.get('arguments'), args.max_arg)}`")
            if msg.get("tool_calls"):
                out.append("")
            continue

        if role == "tool":
            idx += 1
            name = call_names.get(msg.get("tool_call_id") or "", "tool")
            body = content
            if len(body) > args.max_result:
                body = body[: args.max_result] + f"\n… (共 {len(body)} 字符)"
            out.append(f"### {idx}. tool ← {name}")
            out.append("")
            out.append(fence(body, "json" if body.lstrip().startswith(("{", "[")) else ""))
            out.append("")
            continue

        idx += 1
        out.append(f"### {idx}. {role}")
        out.append("")
        out.append(content)
        out.append("")

    return "\n".join(out)


def main() -> int:
    sys.stdout.reconfigure(encoding="utf-8")
    ap = argparse.ArgumentParser()
    ap.add_argument("chatstore", type=Path)
    ap.add_argument("-o", "--out", type=Path, default=None)
    ap.add_argument("--chat-id", default=None, help="默认取 active 的那个 chat")
    ap.add_argument("--max-arg", type=int, default=900)
    ap.add_argument("--max-result", type=int, default=1600)
    ap.add_argument("--max-user", type=int, default=4000)
    ap.add_argument("--header", default=None, help="写进文首的一行说明")
    args = ap.parse_args()

    data = json.loads(args.chatstore.read_text(encoding="utf-8"))
    chats = data.get("chats") or []
    if not chats:
        print("no chats in store", file=sys.stderr)
        return 1

    chat = None
    if args.chat_id:
        chat = next((c for c in chats if c.get("id") == args.chat_id), None)
    if chat is None:
        chat = next((c for c in chats if c.get("active")), chats[-1])

    messages = chat.get("messages") or []
    meta = (
        f"# 对话：{chat.get('title') or chat.get('id')}\n\n"
        f"- 模型：`{chat.get('model')}`　角色：{chat.get('roles') or chat.get('role')}\n"
        f"- 消息 {len(messages)} 条　工具调用 {sum(len(m.get('tool_calls') or []) for m in messages)} 次"
        f"　审批 {chat.get('approval_count') or 0} 次\n"
        f"- 来源：`{args.chatstore.name}`（ChatStore 原样存档，本文件只做可读化）\n"
    )
    if args.header:
        meta += f"- {args.header}\n"

    text = meta + "\n---\n\n" + render(messages, args)

    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(text, encoding="utf-8")
        print(f"WROTE {args.out} ({len(text)} chars)")
    else:
        print(text)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
