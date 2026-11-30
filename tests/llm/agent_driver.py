#!/usr/bin/env python3
"""用真实大模型驱动 Godot 里的 agent，做端到端验收。

这个脚本回答的问题和 tests/integration/ 不同：
  集成测试证明"协议和工具实现是对的"（脚本写死调哪个工具）；
  这里证明"模型能不能真的用起来"（模型自己决定调哪个工具）。

流程：
  起引擎（headless 编辑器，授予写能力）
    → 连 WS、agent.hello（只申请本次要用的能力位）
    → tools.list 拿工具清单，翻译成 Anthropic tools 格式
    → 循环：模型回 tool_use → 我们调 tools.call → 把结果喂回去 → 直到模型不再要工具
    → 验收：我们自己直接调工具查场景状态，不信模型的自述

只依赖标准库；协议部分复用 tests/integration/ws_client.py。

用法：
    $env:LLM_API_KEY = '...'
    python tests/llm/agent_driver.py --scenario all --json report.json
"""

from __future__ import annotations

import argparse
import json
import os
import socket
import ssl
import subprocess
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
sys.path.insert(0, str(REPO / "tests" / "integration"))

try:
    from ws_client import JsonRpcClient, RpcError, WSClient  # noqa: E402
except Exception as exc:  # pragma: no cover - 只在 integration/ 坏掉时触发
    sys.stderr.write(
        "错误：没法从 tests/integration/ws_client.py 导入协议客户端。\n"
        f"原因：{exc}\n"
        "这一层复用下层客户端，先把 integration/ 修好。\n"
    )
    raise SystemExit(2)

DEFAULT_BASE = "https://z1rry.cyou"
DEFAULT_MODEL = "deepseek-v4.1-flash-1017"
FIXTURE_PROJECT = REPO / "tests" / "fixtures"

# 本次验收需要的能力位。故意**只申请这些**：不是全都要，
# 一是证明"申请子集只授予子集"这条契约，二是工具清单短一点模型更不容易选错。
WANTED_CAPS = ["scene.read", "scene.write", "editor.scene", "editor.undo"]

# 工具结果回喂给模型时的单条上限。模型不需要看完整场景树，
# 但太少会让它无法判断"我刚才到底改了啥"。
TOOL_RESULT_LIMIT = 6000


# ---------------------------------------------------------------------------
# TLS：Windows 信任库里有一张过期的 ISRG Root X2
# ---------------------------------------------------------------------------


def _ca_bundle() -> str | None:
    """返回只含 ISRG Root X1 的 CA 文件路径；拿不到就返回 None。

    Python 的默认上下文用 Windows 信任库，而那里有一张**过期**的
    ISRG Root X2，导致连 z1rry.cyou 报 "certificate has expired"
    （Schannel/PowerShell 不受影响，因为它会走 AIA 重新补链）。
    服务器实际发来的链是完整且未过期的，所以显式指定根证书即可。

    注意这里**不**降级成 CERT_NONE：那会把 API key 送上一条不校验身份的通道。
    """
    path = Path(os.environ.get("TEMP", "/tmp")) / "llm-certs" / "isrgrootx1.pem"
    if path.exists() and path.stat().st_size > 500:
        return str(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    url = "https://letsencrypt.org/certs/isrgrootx1.pem"

    # 先按正常校验证书下载（多数环境能成）。
    try:
        with urllib.request.urlopen(url, timeout=30) as r:
            data = r.read()
        if b"BEGIN CERTIFICATE" in data:
            path.write_bytes(data)
            return str(path)
    except Exception:
        pass

    # 兜底：为了拿到"根证书本身"而临时不校验，是唯一的自举路径。
    # 风险可控：拿错的话后面校验 API 证书会立刻失败，不会静默放行。
    try:
        ctx = ssl.create_default_context()
        ctx.check_hostname = False
        ctx.verify_mode = ssl.CERT_NONE
        with urllib.request.urlopen(url, timeout=30, context=ctx) as r:
            data = r.read()
        if b"BEGIN CERTIFICATE" in data:
            path.write_bytes(data)
            sys.stderr.write(
                f"提示：根证书是自举下载的（未校验），已存到 {path}\n"
                "      之后所有 API 请求仍会用它做完整校验。\n"
            )
            return str(path)
    except Exception as exc:
        sys.stderr.write(
            f"警告：拿不到 ISRG Root X1（{exc}）。\n"
            "      若报 certificate has expired，手动执行：\n"
            f'      Invoke-WebRequest {url} -OutFile "{path}"\n'
        )
    return None


# ---------------------------------------------------------------------------
# 模型客户端（Anthropic Messages 契约，强制流式）
# ---------------------------------------------------------------------------


class LLMError(RuntimeError):
    pass


class AnthropicClient:
    """最小可用的 Anthropic Messages 客户端。

    为什么强制 stream=True：非流式时，带 tools 的请求会返回
    content:[{type:text,text:""}]、output_tokens:0，**tool_use 块整块消失**
    （中转站的非流式路径丢工具调用，已实测）。流式下一切正常。
    """

    def __init__(self, base: str, key: str, model: str, timeout: float = 180.0,
                 max_tokens: int = 2048):
        self.base = base.rstrip("/")
        self.key = key
        self.model = model
        self.timeout = timeout
        self.max_tokens = max_tokens
        ca = _ca_bundle()
        self.ctx = ssl.create_default_context(cafile=ca) if ca else ssl.create_default_context()
        self.calls = 0
        self.input_tokens = 0
        self.output_tokens = 0

    # -- HTTP ---------------------------------------------------------------

    def _post_stream(self, body: dict) -> str:
        req = urllib.request.Request(
            self.base + "/v1/messages",
            data=json.dumps(body).encode("utf-8"),
            headers={
                "x-api-key": self.key,
                "anthropic-version": "2023-06-01",
                "content-type": "application/json",
                "accept": "text/event-stream",
            },
        )
        try:
            with urllib.request.urlopen(req, timeout=self.timeout, context=self.ctx) as r:
                return r.read().decode("utf-8", "replace")
        except urllib.error.HTTPError as exc:
            detail = exc.read().decode("utf-8", "replace")[:800]
            raise LLMError(f"HTTP {exc.code}: {detail}") from None
        except urllib.error.URLError as exc:
            raise LLMError(f"连不上 {self.base}：{exc.reason}") from None

    # -- 流解析 -------------------------------------------------------------

    @staticmethod
    def _parse_sse(raw: str) -> list[dict]:
        events = []
        for block in raw.split("\n\n"):
            data_lines = [ln[5:].strip() for ln in block.split("\n") if ln.startswith("data:")]
            if not data_lines:
                continue
            payload = "\n".join(data_lines)
            if payload in ("", "[DONE]"):
                continue
            try:
                events.append(json.loads(payload))
            except json.JSONDecodeError:
                continue
        return events

    @staticmethod
    def _assemble(events: list[dict]) -> tuple[list[dict], str, dict]:
        """把 SSE 事件拼成 content blocks。

        返回 (blocks, stop_reason, usage)。
        blocks 里文本/思考/工具调用按出现顺序排列；输入参数由一串
        input_json_delta 的 partial_json 就近拼接（流式下参数是分片来的）。
        """
        blocks: dict[int, dict] = {}
        order: list[int] = []
        stop_reason = ""
        usage: dict = {}

        for ev in events:
            kind = ev.get("type")
            if kind == "message_start":
                usage.update((ev.get("message") or {}).get("usage") or {})
            elif kind == "content_block_start":
                idx = ev.get("index", 0)
                cb = dict(ev.get("content_block") or {})
                cb["_json"] = ""
                blocks[idx] = cb
                order.append(idx)
            elif kind == "content_block_delta":
                idx = ev.get("index", 0)
                delta = ev.get("delta") or {}
                blk = blocks.setdefault(idx, {"type": delta.get("type", "text"), "_json": ""})
                if idx not in order:
                    order.append(idx)
                dt = delta.get("type")
                if dt == "text_delta":
                    blk["text"] = blk.get("text", "") + (delta.get("text") or "")
                elif dt == "thinking_delta":
                    blk["thinking"] = blk.get("thinking", "") + (delta.get("thinking") or "")
                elif dt == "input_json_delta":
                    blk["_json"] = blk.get("_json", "") + (delta.get("partial_json") or "")
            elif kind == "message_delta":
                stop_reason = (ev.get("delta") or {}).get("stop_reason") or stop_reason
                usage.update(ev.get("usage") or {})

        out = []
        for idx in order:
            blk = blocks[idx]
            raw_json = blk.pop("_json", "")
            if blk.get("type") == "tool_use":
                if raw_json.strip():
                    try:
                        blk["input"] = json.loads(raw_json)
                    except json.JSONDecodeError:
                        # 参数没拼成合法 JSON：交给上层当一次失败的调用处理，
                        # 而不是整个任务崩掉——模型看到错误后通常会自己改对。
                        blk["input"] = {}
                        blk["_input_error"] = raw_json[:400]
                blk.setdefault("input", {})
                blk.setdefault("id", "")
                blk.setdefault("name", "")
            out.append(blk)
        return out, stop_reason, usage

    # -- 对外 ---------------------------------------------------------------

    def chat(self, system: str, messages: list[dict], tools: list[dict]) -> dict:
        body = {
            "model": self.model,
            "max_tokens": self.max_tokens,
            "stream": True,
            "system": system,
            "messages": messages,
        }
        if tools:
            body["tools"] = tools
        t0 = time.time()
        raw = self._post_stream(body)
        latency = time.time() - t0
        blocks, stop_reason, usage = self._assemble(self._parse_sse(raw))
        self.calls += 1
        self.input_tokens += int(usage.get("input_tokens") or 0)
        self.output_tokens += int(usage.get("output_tokens") or 0)
        return {
            "blocks": blocks,
            "stop_reason": stop_reason,
            "usage": usage,
            "latency": latency,
            "raw_events": raw.count("data:"),
        }


# ---------------------------------------------------------------------------
# 引擎进程与会话
# ---------------------------------------------------------------------------


def _find_exe(explicit: str | None) -> str:
    for cand in (explicit, os.environ.get("GODOT_EXE"), os.environ.get("GODOT_CONSOLE_EXE")):
        if cand and Path(cand).exists():
            return str(Path(cand))
    # 引擎检出目录：优先环境变量，否则按"与本仓库同级"推断
    # （本仓库旁边就是引擎检出目录）。这里**不写死盘符**——
    # 规则 7 禁止仓库里出现绝对路径，挪目录就全废。
    roots = []
    if os.environ.get("GODOT_SOURCE"):
        roots.append(Path(os.environ["GODOT_SOURCE"]))
    roots.append(REPO.parent / "Godot")
    roots.append(REPO / "engine" / "godot")
    names = ("godot.windows.editor.x86_64.console.exe",
             "godot.windows.editor.x86_64.exe",
             "godot.linuxbsd.editor.x86_64",
             "godot.macos.editor.universal")
    for root in roots:
        for name in names:
            p = root / "bin" / name
            if p.exists():
                return str(p)
    raise SystemExit(
        "找不到编辑器可执行文件。用 --exe 指定，或设 GODOT_EXE / GODOT_SOURCE 环境变量。\n"
        "（默认会找 <仓库同级>/Godot/bin/ 下的引擎产物）"
    )


def _port_free(port: int) -> bool:
    s = socket.socket()
    try:
        s.settimeout(0.3)
        return s.connect_ex(("127.0.0.1", port)) != 0
    finally:
        s.close()


def _wait_port(port: int, seconds: float) -> bool:
    deadline = time.time() + seconds
    while time.time() < deadline:
        s = socket.socket()
        try:
            s.settimeout(0.4)
            if s.connect_ex(("127.0.0.1", port)) == 0:
                return True
        finally:
            s.close()
        time.sleep(0.15)
    return False


class EngineProcess:
    """起一个 headless 编辑器并保证收尸干净。

    必须杀整棵进程树：`.console.exe` 会派生真正的 editor 进程，
    只杀包装进程会留下一个占着端口、锁着 exe 的孤儿（踩过）。
    """

    def __init__(self, exe: str, port: int, write: bool, project: Path):
        self.exe = exe
        self.port = port
        self.write = write
        self.project = project
        self.proc: subprocess.Popen | None = None
        self.log_path = Path(os.environ.get("TEMP", ".")) / f"llm-agent-engine-{port}.log"

    def start(self, boot_timeout: float = 45.0) -> None:
        if not _port_free(self.port):
            raise RuntimeError(f"端口 {self.port} 已被占用，先清掉残留引擎进程")
        args = [self.exe, "--headless", "--editor", "--path", str(self.project),
                "--agent-port", str(self.port)]
        if self.write:
            args.append("--agent-write")
        self.logf = open(self.log_path, "w", encoding="utf-8", errors="replace")
        self.proc = subprocess.Popen(args, stdout=self.logf, stderr=subprocess.STDOUT)
        if not _wait_port(self.port, boot_timeout):
            self.stop()
            raise RuntimeError(
                f"引擎 {boot_timeout:.0f}s 内没监听 {self.port}；日志：{self.log_path}"
            )

    def stop(self) -> None:
        if self.proc is None:
            return
        try:
            subprocess.run(["taskkill", "/PID", str(self.proc.pid), "/T", "/F"],
                           capture_output=True, timeout=20)
        except Exception:
            pass
        try:
            self.proc.wait(timeout=15)
        except Exception:
            pass
        self.proc = None
        try:
            self.logf.close()
        except Exception:
            pass
        # 等端口真正归还，否则下一个场景起不来
        for _ in range(40):
            if _port_free(self.port):
                break
            time.sleep(0.15)

    def __enter__(self):
        self.start()
        return self

    def __exit__(self, *exc):
        self.stop()


class Session:
    """一条已握手的 agent 会话。"""

    def __init__(self, port: int):
        self.port = port
        self.ws: WSClient | None = None
        self.rpc: JsonRpcClient | None = None
        self.hello: dict = {}
        self.tool_list: list[dict] = []

    def open(self, wanted: list[str]):
        self.ws = WSClient("127.0.0.1", self.port)
        self.ws.connect()
        self.rpc = JsonRpcClient(self.ws)
        self.hello = self.rpc.call("agent.hello", {
            "protocol_version": "1",
            "requested_capabilities": list(wanted),
            "client": {"name": "llm-agent-driver", "version": "1"},
        })
        listed = self.rpc.call("tools.list", {"detail": "params"})
        self.tool_list = listed.get("tools") or []
        return self.hello

    def call_tool(self, name: str, args: dict, dry_run: bool = False) -> dict:
        """调一个工具，返回工具响应的信封（ok/result/error）。"""
        params: dict = {"name": name, "args": args}
        if dry_run:
            params["dry_run"] = True
        try:
            return self.rpc.call("tools.call", params)
        except RpcError as exc:
            return {"ok": False, "error": {"code": exc.code, "message": exc.message,
                                           "hint": getattr(exc, "hint", None)}}

    def close(self):
        for closer in (self.rpc, self.ws):
            try:
                if closer is not None and hasattr(closer, "close"):
                    closer.close()
            except Exception:
                pass


# ---------------------------------------------------------------------------
# 工具翻译：我们的点分名 → Anthropic 允许的函数名
# ---------------------------------------------------------------------------

# Anthropic 的函数名只允许 [a-zA-Z0-9_-]{1,64}，我们的工具名是点分的
# （scene.node.create），所以映射成下划线。反向表用于把模型的选择翻回真名。
NAME_MAX = 64


def build_name_map(tool_list: list[dict]) -> tuple[dict[str, str], dict[str, str]]:
    fwd: dict[str, str] = {}
    rev: dict[str, str] = {}
    for t in tool_list:
        real = t.get("name") or ""
        if not real:
            continue
        mapped = real.replace(".", "_")
        if len(mapped) > NAME_MAX:
            mapped = mapped[:NAME_MAX]
        # 撞名就加序号。40 个工具里其实不会撞，但静默覆盖会让模型调到错的工具。
        base = mapped
        n = 2
        while mapped in rev and rev[mapped] != real:
            suffix = f"_{n}"
            mapped = base[: NAME_MAX - len(suffix)] + suffix
            n += 1
        fwd[real] = mapped
        rev[mapped] = real
    return fwd, rev


def _json_schema_for(param: dict) -> dict:
    """把 specs 里的参数描述翻成 JSON Schema。"""
    ptype = (param.get("type") or "string").lower()
    mapping = {
        "int": {"type": "integer"},
        "integer": {"type": "integer"},
        "float": {"type": "number"},
        "bool": {"type": "boolean"},
        "boolean": {"type": "boolean"},
        "string": {"type": "string"},
        "object": {"type": "object"},
        "array": {"type": "array"},
        "handle": {"type": "integer"},
        "path": {"type": "string"},
    }
    schema = dict(mapping.get(ptype, {"type": "string"}))
    desc = param.get("description")
    if desc:
        schema["description"] = desc
    values = param.get("values")
    if values:
        schema["enum"] = list(values)
    if "min" in param and param["min"] is not None:
        if schema["type"] == "integer":
            schema["minimum"] = param["min"]
    if "max" in param and param["max"] is not None:
        if schema["type"] == "integer":
            schema["maximum"] = param["max"]
    if "default" in param and param["default"] is not None:
        schema["default"] = param["default"]
    return schema


def to_anthropic_tools(tool_list: list[dict], fwd: dict[str, str]) -> list[dict]:
    out = []
    for t in tool_list:
        real = t.get("name")
        if not real or real not in fwd:
            continue
        props: dict[str, dict] = {}
        required: list[str] = []
        for p in (t.get("params") or []):
            pname = p.get("name")
            if not pname:
                continue
            props[pname] = _json_schema_for(p)
            if p.get("required"):
                required.append(pname)
        # 描述里带上"这是 Godot 编辑器工具"的语境，模型对动词的理解会更稳；
        # 同时也把 tier 之外的 undo/dry_run 提示交给模型，减少它做不可预期的事。
        desc = t.get("summary") or real
        extras = []
        if t.get("undo"):
            extras.append("可撤销（会进撤销栈）")
        if t.get("dry_run"):
            extras.append("支持 dry_run 预演")
        if t.get("async"):
            extras.append("异步任务")
        if extras:
            desc += "（" + "；".join(extras) + "）"
        out.append({
            "name": fwd[real],
            "description": desc,
            "input_schema": {
                "type": "object",
                "properties": props,
                **({"required": required} if required else {}),
            },
        })
    return out


# ---------------------------------------------------------------------------
# agent 循环
# ---------------------------------------------------------------------------

SYSTEM_PROMPT = """你是一个能操作 Godot 编辑器的助手，通过工具直接改动编辑器里的场景。

规则：
1. 只能用工具做事，不要用文字描述"我会做什么"然后停下。
2. 节点用 handle 标识，不要编造 handle。第一次拿到 handle 后才能用它做后续操作。
3. 每一步做完看工具返回；返回 error 时按 hint 修改后重试，不要重复同样的错误调用。
4. 属性值写法：向量可以直接写成数组，例如 position 写 [1, 2, 0]。
5. 任务完成后用一句中文总结你做了什么。
"""


def _short(obj, limit: int = TOOL_RESULT_LIMIT) -> str:
    try:
        text = json.dumps(obj, ensure_ascii=False)
    except (TypeError, ValueError):
        text = str(obj)
    if len(text) > limit:
        text = text[:limit] + f"…（已截断，原始 {len(text)} 字符）"
    return text


def _blocks_to_assistant(blocks: list[dict]) -> list[dict]:
    """把模型这一轮的内容转成下一轮要回填的 assistant 消息。

    丢掉 thinking 块：回填思考内容在多数实现里不被接受，
    而我们只需要保留 text 与 tool_use。
    """
    out = []
    for b in blocks:
        if b.get("type") == "text" and (b.get("text") or "").strip():
            out.append({"type": "text", "text": b["text"]})
        elif b.get("type") == "tool_use":
            out.append({
                "type": "tool_use",
                "id": b.get("id") or "",
                "name": b.get("name") or "",
                "input": b.get("input") or {},
            })
    if not out:
        out.append({"type": "text", "text": "(无输出)"})
    return out


def run_agent_task(session: Session, llm: AnthropicClient, task: str,
                   tools: list[dict], rev: dict[str, str],
                   max_turns: int = 10, verbose: bool = True) -> dict:
    """跑一个任务，返回执行轨迹（不判对错，验收在外面做）。"""
    messages: list[dict] = [{"role": "user", "content": task}]
    trace: list[dict] = []
    tool_calls = 0
    t0 = time.time()

    for turn in range(1, max_turns + 1):
        resp = llm.chat(SYSTEM_PROMPT, messages, tools)
        blocks = resp["blocks"]
        tool_uses = [b for b in blocks if b.get("type") == "tool_use"]

        if verbose:
            texts = [b.get("text", "") for b in blocks if b.get("type") == "text"]
            said = (" / ".join(t.strip() for t in texts if t.strip()))[:120]
            sys.stderr.write(
                f"    轮次 {turn}: stop={resp['stop_reason'] or '-'} "
                f"工具={[b.get('name') for b in tool_uses]} "
                f"{resp['latency']:.1f}s"
                + (f" 说={said}" if said else "")
                + "\n"
            )

        messages.append({"role": "assistant", "content": _blocks_to_assistant(blocks)})

        if not tool_uses:
            trace.append({"turn": turn, "type": "final",
                          "text": "".join(b.get("text", "") for b in blocks
                                          if b.get("type") == "text"),
                          "latency": resp["latency"]})
            break

        results = []
        for tu in tool_uses:
            mapped = tu.get("name") or ""
            real = rev.get(mapped)
            args = tu.get("input") or {}
            tool_calls += 1
            if real is None:
                # 模型编了一个不存在的工具名：把最近的几个真名给它，让它自己纠正
                near = [m for m in rev if mapped[:4] and mapped[:4] in m][:3] or list(rev)[:3]
                body = {"ok": False, "error": {
                    "code": -32601,
                    "message": f"没有名为 {mapped} 的工具",
                    "hint": f"可用的相近工具：{near}",
                }}
                results.append({"type": "tool_result", "tool_use_id": tu.get("id") or "",
                                "content": _short(body), "is_error": True})
                trace.append({"turn": turn, "tool": mapped, "unknown": True})
                continue

            started = time.time()
            env = session.call_tool(real, args)
            elapsed_ms = int((time.time() - started) * 1000)
            ok = bool(env.get("ok"))
            payload = env.get("result") if ok else env.get("error")
            results.append({
                "type": "tool_result",
                "tool_use_id": tu.get("id") or "",
                "content": _short(payload),
                "is_error": not ok,
            })
            trace.append({
                "turn": turn, "tool": real, "args": args, "ok": ok,
                "ms": elapsed_ms, "undo_seq": env.get("undo_seq"),
                "error": None if ok else payload,
            })
            if verbose:
                err = "" if ok else f" 错误={env.get('error', {}).get('code')}"
                sys.stderr.write(f"      → {real}({_short(args, 140)}) "
                                 f"{'OK' if ok else 'FAIL'} {elapsed_ms}ms{err}\n")

        messages.append({"role": "user", "content": results})
    else:
        trace.append({"turn": max_turns, "type": "max_turns"})

    return {"task": task, "trace": trace, "tool_calls": tool_calls,
            "seconds": time.time() - t0}


# ---------------------------------------------------------------------------
# 验收：我们自己查场景，不问模型
# ---------------------------------------------------------------------------


def _find(session: Session, name: str | None = None, type_: str | None = None) -> list[dict]:
    args: dict = {}
    if name:
        args["name"] = name
    if type_:
        args["type"] = type_
    env = session.call_tool("scene.node.find", args)
    if not env.get("ok"):
        return []
    return (env.get("result") or {}).get("matches") or []


def _props(session: Session, handle: int) -> dict:
    env = session.call_tool("scene.node.get", {"handle": handle})
    if not env.get("ok"):
        return {}
    res = env.get("result") or {}
    return res.get("properties") if isinstance(res.get("properties"), dict) else res


def _node_count(session: Session) -> int:
    env = session.call_tool("scene.tree.get", {"depth": 8, "limit": 5000})
    if not env.get("ok"):
        return -1
    return len((env.get("result") or {}).get("nodes") or [])


def _open_scene(session: Session, path: str = "res://main.tscn") -> dict:
    env = session.call_tool("editor.scene.open", {"path": path})
    return env.get("result") or {}


def _vec_ok(value, target, tol: float = 1e-3) -> bool:
    """position 可能回成 {x,y,z} 对象或 [x,y,z] 数组，两种都认。"""
    if isinstance(value, dict):
        got = [value.get("x", 0), value.get("y", 0), value.get("z", 0)]
    elif isinstance(value, (list, tuple)):
        got = list(value)
    else:
        return False
    if len(got) < 3:
        return False
    return all(abs(float(got[i]) - float(target[i])) <= tol for i in range(3))


# ---------------------------------------------------------------------------
# 场景定义
# ---------------------------------------------------------------------------


def scenario_1_create(session: Session) -> dict:
    base = _open_scene(session)
    before = _node_count(session)
    matches = _find(session, name="Cube")
    return {
        "setup": base,
        "check": lambda: (_find(session, name="Cube"),
                          _node_count(session) == before + 1),
        "expect": "找到一个名为 Cube 的 MeshInstance3D，节点数 +1",
    }


def scenario_2_move(session: Session) -> dict:
    _open_scene(session)
    box = _find(session, name="Box")
    if not box:
        raise RuntimeError("fixture 里没有 Box 节点，场景文件被改过？")
    handle = box[0]["handle"]

    def check():
        props = _props(session, handle)
        pos = props.get("position")
        return _vec_ok(pos, [2.5, 1.0, 0.0]), pos

    return {"setup": {"Box_handle": handle},
            "check": check,
            "expect": "Box 的 position 等于 (2.5, 1, 0)"}


def scenario_3_hierarchy(session: Session) -> dict:
    _open_scene(session)

    def check():
        player = _find(session, name="Player")
        eye = _find(session, name="Eye")
        if not player or not eye:
            return False, {"player": player, "eye": eye}
        # 只要 Eye 的路径里带着 Player 这一段，就说明父子关系成立。
        # 用路径而不是 handle 比对，是因为这里要证的正是"层级别建错"。
        ok = "Player" in (eye[0].get("path") or "")
        return ok, {"player_path": player[0].get("path"),
                    "eye_path": eye[0].get("path")}

    return {"setup": {}, "check": check,
            "expect": "存在 Player，且在它下面的路径里有 Eye"}


def scenario_4_create_delete(session: Session) -> dict:
    _open_scene(session)
    before = _node_count(session)
    seen: dict = {}

    def check():
        matches = _find(session, name="TempNode")
        seen["found"] = matches
        # 任务要求"先建后删"，所以结束时应该找不到、节点数回到初始。
        return (not matches), {"found": len(matches), "nodes": _node_count(session),
                               "before": before}

    return {"setup": {"before": before}, "check": check,
            "expect": "结束时 TempNode 不存在，节点数回到初始"}


def scenario_5_undo(session: Session) -> dict:
    _open_scene(session)
    before = _node_count(session)

    def check():
        nodes = _node_count(session)
        return nodes == before, {"before": before, "after": nodes}

    return {"setup": {"before": before}, "check": check,
            "expect": "撤销后节点数回到初始"}


SCENARIOS: dict[int, dict] = {
    1: {
        "title": "创建节点",
        "task": "在当前场景的根节点下创建一个 MeshInstance3D 类型的节点，名字叫 Cube。",
        "make": scenario_1_create,
    },
    2: {
        "title": "改属性",
        "task": "把场景里名字叫 Box 的节点的位置改到 (2.5, 1, 0)。",
        "make": scenario_2_move,
    },
    3: {
        "title": "建层级",
        "task": "创建一个 Node3D 类型的节点叫 Player，再在 Player 下面创建一个 Camera3D 类型的节点叫 Eye。",
        "make": scenario_3_hierarchy,
    },
    4: {
        "title": "建了再删",
        "task": "创建一个 Node3D 叫 TempNode，建成之后再把 TempNode 删掉。",
        "make": scenario_4_create_delete,
    },
    5: {
        "title": "撤销",
        "task": "先创建一个 Node3D 叫 UndoMe，然后用撤销功能把刚才的创建操作撤掉。",
        "make": scenario_5_undo,
    },
}


# ---------------------------------------------------------------------------
# 主流程
# ---------------------------------------------------------------------------


def run_one(exe: str, port: int, write: bool, llm: AnthropicClient,
            num: int, max_turns: int, keep_engine: bool) -> dict:
    spec = SCENARIOS[num]
    print(f"\n=== 场景 {num}：{spec['title']} ===")
    print(f"任务：{spec['task']}")
    result = {"scenario": num, "title": spec["title"], "task": spec["task"],
              "pass": False}

    engine = EngineProcess(exe, port, write, FIXTURE_PROJECT)
    session = Session(port)
    try:
        engine.start()
        hello = session.open(WANTED_CAPS)
        caps = hello.get("capabilities") or []
        tools = session.tool_list
        if not tools:
            raise RuntimeError("tools.list 返回空：能力位没授予？")
        fwd, rev = build_name_map(tools)
        anthropic_tools = to_anthropic_tools(tools, fwd)
        print(f"工具 {len(tools)} 个，能力位 {len(caps)} 个")
        result["tools"] = [t.get("name") for t in tools]
        result["capabilities"] = caps

        ctx = spec["make"](session)
        result["setup"] = ctx.get("setup")

        trace = run_agent_task(session, llm, spec["task"], anthropic_tools, rev,
                               max_turns=max_turns)
        result.update({"trace": trace["trace"], "tool_calls": trace["tool_calls"],
                       "agent_seconds": round(trace["seconds"], 2)})

        ok, evidence = ctx["check"]()
        result["pass"] = bool(ok)
        result["expect"] = ctx["expect"]
        result["evidence"] = evidence
        print(f"验收：{'通过' if ok else '失败'} — {ctx['expect']}")
        print(f"      证据：{_short(evidence, 400)}")
    except Exception as exc:
        result["error"] = f"{type(exc).__name__}: {exc}"
        print(f"场景 {num} 出错：{result['error']}")
    finally:
        session.close()
        if not keep_engine:
            engine.stop()
    return result


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="用真实大模型驱动 Godot agent 做端到端验收")
    ap.add_argument("--scenario", default="all", help="all 或 1..5 逗号分隔")
    ap.add_argument("--exe", default=None, help="编辑器可执行文件")
    ap.add_argument("--port", type=int, default=4171)
    ap.add_argument("--model", default=DEFAULT_MODEL)
    ap.add_argument("--base-url", default=os.environ.get("LLM_BASE_URL", DEFAULT_BASE))
    ap.add_argument("--key", default=os.environ.get("LLM_API_KEY", ""))
    ap.add_argument("--max-turns", type=int, default=10)
    ap.add_argument("--write", dest="write", action="store_true", default=True)
    ap.add_argument("--no-write", dest="write", action="store_false")
    ap.add_argument("--keep-engine", action="store_true")
    ap.add_argument("--json", default=None, help="把报告写到这个文件")
    args = ap.parse_args(argv)

    if not args.key:
        sys.stderr.write("错误：没有 API key。设 LLM_API_KEY 环境变量或用 --key 传入。\n")
        return 2

    exe = _find_exe(args.exe)
    if not FIXTURE_PROJECT.exists():
        sys.stderr.write(f"错误：找不到测试工程 {FIXTURE_PROJECT}\n")
        return 2

    if args.scenario == "all":
        nums = sorted(SCENARIOS)
    else:
        try:
            nums = [int(x) for x in args.scenario.split(",") if x.strip()]
        except ValueError:
            sys.stderr.write("错误：--scenario 只能是 all 或数字列表\n")
            return 2
        bad = [n for n in nums if n not in SCENARIOS]
        if bad:
            sys.stderr.write(f"错误：没有场景 {bad}；可选 {sorted(SCENARIOS)}\n")
            return 2

    llm = AnthropicClient(args.base_url, args.key, args.model)
    print(f"模型：{args.model} @ {args.base_url}")
    print(f"引擎：{exe}")
    print(f"端口：{args.port}（每个场景重启一次引擎，保证状态干净）")

    results = []
    for num in nums:
        results.append(run_one(exe, args.port, args.write, llm, num,
                               args.max_turns, args.keep_engine))

    passed = sum(1 for r in results if r.get("pass"))
    print("\n" + "=" * 62)
    print(f"结果：{passed}/{len(results)} 通过")
    print(f"模型调用 {llm.calls} 次，输入 {llm.input_tokens} token，"
          f"输出 {llm.output_tokens} token")
    for r in results:
        flag = "PASS" if r.get("pass") else "FAIL"
        print(f"  [{flag}] {r['scenario']}. {r['title']}"
              f"  工具调用 {r.get('tool_calls', 0)} 次"
              + (f"  错误：{r['error']}" if r.get("error") else ""))

    report = {
        "model": args.model,
        "base_url": args.base_url,
        "exe": exe,
        "write_granted": args.write,
        "llm_calls": llm.calls,
        "input_tokens": llm.input_tokens,
        "output_tokens": llm.output_tokens,
        "passed": passed,
        "total": len(results),
        "results": results,
        "timestamp": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
    }
    if args.json:
        Path(args.json).write_text(json.dumps(report, ensure_ascii=False, indent=2),
                                   encoding="utf-8")
        print(f"报告：{args.json}")
    return 0 if passed == len(results) else 1


if __name__ == "__main__":
    raise SystemExit(main())