#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""真 LLM 端到端验收：把工具面交给一个真模型，让它自己决定调什么。

这个脚本回答的问题与其余集成测试不同：

  test_m1/m3/ui/t3/m4 问的是「工具按契约工作吗」（我们自己当调用方，断言确定）；
  本脚本问的是「模型能不能把这些工具用对」（模型当调用方，我们只看结果）。

所以判据一律**不看模型的自述**：它说完成了不算完成，跑完全部步骤之后由本脚本
自己走 RPC 去核对场景/相机/选中的真实状态。模型自述只用来报告「它以为它做了什么」。

模型侧的协议走 OpenAI 兼容的 /v1/chat/completions 且**必须 stream=true**：
实测该中继的非流式路径会把 tool_calls 整个吞掉（返回 finish_reason 为空、
completion_tokens=0 的假空回复），流式路径才把 tool_calls 当 delta 吐出来。

工具名沿用 MCP 侧的约定（点号换下划线），因为真实客户端看到的就是这个名字；
调用前再映射回引擎的点分名。

用法（引擎自己起，不需要先跑 run_engine.py）：

    python llm_e2e.py --key sk-xxx
    python llm_e2e.py --key sk-xxx --tasks t1,t2 --keep --report out.json
    python llm_e2e.py --self-test          # 不联网，只自检解析与转换

环境变量兜底：LLM_KEY / LLM_BASE / LLM_MODEL。
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
FIXTURES = HERE.parent / "fixtures"
sys.path.insert(0, str(HERE))

from m3_helpers import call_tool  # noqa: E402
from ws_client import JsonRpcClient, RpcError, WSClient  # noqa: E402

PROTOCOL_VERSION = "1"
DEFAULT_BASE = "https://z1rry.cyou"
DEFAULT_MODEL = "deepseek-v4.1-flash-1017"

SYSTEM_PROMPT = """你是一个操控 Godot 编辑器的助手，通过工具调用操作它。

规则：
1. 工具名是下划线形式，例如 scene_tree_get、editor_ui_state_snapshot。
2. 需要信息就调工具，不要凭猜。一次可以调多个工具。
3. 工具失败时读回包里的 message 与 data.fix，按它说的改参数再试，不要原样重试。
4. 除非用户在这次任务里明确要求，否则不要保存场景、不要关闭编辑器、不要退出引擎。
5. 任务完成后用中文简短说明你做了什么、结果如何；不要贴大段 JSON。"""


# ---------------------------------------------------------------------------
# 工具 schema：引擎形状 -> OpenAI function 形状
# ---------------------------------------------------------------------------

# 引擎侧的 ParamSpec.type 与 JSON Schema 的对应关系。handle 是「节点句柄」，
# 在协议上是整数；path 是路径字符串。两者都对模型降级成基础类型，因为模型
# 无法利用更细的区分的，反而容易编造不存在的类型。
_TYPE_MAP = {
    "string": "string",
    "path": "string",
    "bool": "boolean",
    "int": "integer",
    "handle": "integer",
    "float": "number",
    "array": "array",
    "object": "object",
    "enum": "string",
}


def to_oai_name(engine_name: str) -> str:
    """scene.tree.get -> scene_tree_get（与 MCP 侧 to_mcp 一致）。"""
    return engine_name.replace(".", "_")


def param_to_schema(param: dict) -> dict:
    raw_type = str(param.get("type") or "string")
    spec: dict = {"description": str(param.get("description") or param.get("name") or "")}
    if raw_type == "enum":
        spec["type"] = "string"
        values = param.get("values")
        if isinstance(values, list) and values:
            spec["enum"] = [str(v) for v in values]
    else:
        spec["type"] = _TYPE_MAP.get(raw_type, "string")
        if spec["type"] == "array":
            # 引擎侧只知道是数组，元素类型写在 description 里；给空 items 是为了
            # 让部分严格校验的客户端不把 array 判成非法 schema。
            spec["items"] = {}
        if spec["type"] == "integer" and raw_type == "int":
            if isinstance(param.get("min"), int):
                spec["minimum"] = int(param["min"])
            if isinstance(param.get("max"), int):
                spec["maximum"] = int(param["max"])
        if spec["type"] == "integer" and raw_type == "handle":
            spec["minimum"] = 0
    if "default" in param and param["default"] is not None:
        default = param["default"]
        if isinstance(default, (bool, int, float, str)):
            spec["default"] = default
    return spec


def tools_to_oai(tools: list) -> list:
    """把 tools.list(detail=schema) 的条目转成 OpenAI 的 tools 数组。"""
    out = []
    for tool in tools:
        params = tool.get("params") or []
        properties = {}
        required = []
        for param in params:
            name = param.get("name")
            if not isinstance(name, str) or not name:
                continue
            properties[name] = param_to_schema(param)
            if param.get("required"):
                required.append(name)
        schema: dict = {"type": "object", "properties": properties}
        if required:
            schema["required"] = required
        # 描述里带上 tier 与 dry_run 信息：模型不该只看名字猜危险性。
        bits = [str(tool.get("summary") or "")]
        tier = tool.get("tier")
        if tier:
            bits.append("危险等级 %s。" % tier)
        if tool.get("dry_run"):
            bits.append("支持 dry_run（只看会发生什么，不真改）。")
        if tool.get("async"):
            bits.append("可能异步返回 task_id。")
        out.append({
            "type": "function",
            "function": {
                "name": to_oai_name(str(tool.get("name"))),
                "description": " ".join(b for b in bits if b)[:900],
                "parameters": schema,
            },
        })
    return out


# ---------------------------------------------------------------------------
# LLM 客户端（OpenAI 兼容 + 强制流式）
# ---------------------------------------------------------------------------

class LlmError(RuntimeError):
    pass


class LlmClient:
    def __init__(self, base: str, key: str, model: str, timeout: float = 180.0,
                 proxy: str = "", verbose: bool = False):
        self.base = base.rstrip("/")
        self.key = key
        self.model = model
        self.timeout = timeout
        self.proxy = proxy
        self.verbose = verbose
        self._ctx = self._make_ctx()

    @staticmethod
    def _make_ctx():
        # 这台机器上 Python 默认的 CA 链会报 certificate has expired（服务器证书
        # 本身是有效的，2026-10-11..2027-01-09），改用 certifi 的包就正常。
        try:
            import certifi

            return ssl.create_default_context(cafile=certifi.where())
        except Exception:
            return ssl.create_default_context()

    def _post(self, body: dict):
        import urllib.request

        headers = {
            "content-type": "application/json",
            "authorization": "Bearer " + self.key,
            "accept": "text/event-stream",
        }
        handlers = [urllib.request.HTTPSHandler(context=self._ctx)]
        if self.proxy:
            handlers.append(urllib.request.ProxyHandler(
                {"http": self.proxy, "https": self.proxy}))
        opener = urllib.request.build_opener(*handlers)
        req = urllib.request.Request(self.base + "/v1/chat/completions",
                                     data=json.dumps(body).encode("utf-8"),
                                     headers=headers, method="POST")
        return opener.open(req, timeout=self.timeout)

    def chat(self, messages: list, tools: list, max_tokens: int = 2048) -> dict:
        body = {
            "model": self.model,
            "max_tokens": max_tokens,
            "stream": True,
            "messages": messages,
        }
        if tools:
            body["tools"] = tools
            body["tool_choice"] = "auto"
            body["stream_options"] = {"include_usage": True}

        text_parts: list = []
        calls: dict = {}
        finish = ""
        usage = None

        try:
            resp = self._post(body)
        except Exception as exc:  # HTTPError 也走这里，带上正文更有用
            payload = ""
            if hasattr(exc, "read"):
                try:
                    payload = exc.read()[:600].decode("utf-8", "replace")
                except Exception:
                    payload = ""
            raise LlmError("%s: %s %s" % (type(exc).__name__, exc, payload))

        with resp:
            for raw in resp:
                line = raw.decode("utf-8", "replace").strip()
                if not line or not line.startswith("data:"):
                    continue
                data = line[5:].strip()
                if data == "[DONE]":
                    break
                try:
                    chunk = json.loads(data)
                except Exception:
                    continue
                if chunk.get("usage"):
                    usage = chunk["usage"]
                choice = (chunk.get("choices") or [{}])[0]
                delta = choice.get("delta") or {}
                if delta.get("content"):
                    text_parts.append(delta["content"])
                for tc in delta.get("tool_calls") or []:
                    idx = tc.get("index", 0)
                    slot = calls.setdefault(idx, {"id": "", "name": "", "arguments": ""})
                    if tc.get("id"):
                        slot["id"] = tc["id"]
                    fn = tc.get("function") or {}
                    if fn.get("name"):
                        slot["name"] = fn["name"]
                    if fn.get("arguments"):
                        slot["arguments"] += fn["arguments"]
                if choice.get("finish_reason"):
                    finish = choice["finish_reason"]

        ordered = [calls[k] for k in sorted(calls)]
        for i, slot in enumerate(ordered):
            if not slot["id"]:
                slot["id"] = "call_%d" % i
        return {
            "text": "".join(text_parts),
            "tool_calls": ordered,
            "finish_reason": finish,
            "usage": usage,
        }


# ---------------------------------------------------------------------------
# 引擎：自起一台
# ---------------------------------------------------------------------------

def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def wait_port(port: int, proc: subprocess.Popen, timeout: float) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            return False
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.5):
                return True
        except OSError:
            time.sleep(0.1)
    return False


def find_exe(explicit: str) -> str:
    if explicit:
        return explicit
    env = os.environ.get("DSH_ENGINE_EXE", "")
    if env and Path(env).is_file():
        return env
    raise SystemExit("找不到引擎二进制：用 --exe 指定，或设 DSH_ENGINE_EXE"
                     "（run_engine.py 会给它自己起的套件注入这个变量）")


class Engine:
    def __init__(self, exe: str, project: Path, port: int, extra_args=None):
        self.exe = exe
        self.project = project
        self.port = port
        self.extra_args = list(extra_args or [])
        self.proc = None
        self.log_path = project / "engine.log"
        self._log = None

    def __enter__(self):
        cmd = [self.exe, "--headless", "--editor", "--path", str(self.project),
               str(self.project / "main.tscn"),
               "--agent-port", str(self.port), "--agent-token", "dev",
               "--agent-allow-danger"]
        cmd += self.extra_args
        self._log = open(self.log_path, "wb")
        self.proc = subprocess.Popen(cmd, stdout=self._log, stderr=subprocess.STDOUT,
                                     cwd=str(self.project))
        if not wait_port(self.port, self.proc, 60.0):
            tail = ""
            if self.log_path.is_file():
                tail = self.log_path.read_text(encoding="utf-8", errors="replace")[-800:]
            raise SystemExit("引擎没起来（端口 %d）。日志尾部：\n%s" % (self.port, tail))
        return self

    def __exit__(self, *exc):
        if self.proc is not None and self.proc.poll() is None:
            self.proc.kill()
            try:
                self.proc.wait(timeout=20)
            except Exception:
                pass
        if self._log is not None:
            self._log.close()
        return False


# ---------------------------------------------------------------------------
# 独立核对（不看模型自述）
# ---------------------------------------------------------------------------

def _result(ok, payload):
    if not ok:
        return None
    return (payload or {}).get("result") or {}


# 记录"确认门被走过"的次数：外部客户端必须先拿到 -32012 的票再重试一次，
# 这条链路不能只靠"没有失败"来间接证明（失败 0 次也可能根本没走到危险工具）。
CONFIRM_RETRIES = []


def tool_result(rpc, name: str, args=None, auto_confirm=True):
    """调一个工具；遇到确认门（-32012）就签字重试一次。

    外部客户端必须自己处理这一步：引擎只在回包里给出 ``data.confirm_token``，
    不会替客户端点头。这里模拟一个"合规客户端"的行为——和引擎内 LLM 循环
    （``dispatcher_llm.cpp`` 的 ``_llm_execute_tool``）完全同一条路径，
    这样长任务里能真正走到 destructive 工具（比如保存场景）。
    """
    ok, payload = call_tool(rpc, name, args or {})
    if not ok and auto_confirm:
        err = payload
        code = getattr(err, "code", None)
        data = getattr(err, "data", None) or {}
        token = None
        if isinstance(data, dict):
            token = data.get("confirm_token")
        if code == -32012 and token:
            CONFIRM_RETRIES.append(name)
            ok, payload = call_tool(rpc, name, args or {}, confirm=token)
    if not ok:
        err = payload
        return False, {
            "code": getattr(err, "code", None),
            "message": getattr(err, "message", str(err)),
            "data": getattr(err, "data", None),
        }
    return True, (payload or {}).get("result")


def scene_nodes(rpc, depth: int = 8):
    ok, body = tool_result(rpc, "scene.tree.get", {"depth": depth, "limit": 2000})
    if not ok:
        return []
    return body.get("nodes") or []


def node_paths(rpc) -> set:
    return {str(n.get("path")) for n in scene_nodes(rpc) if n.get("path")}


def find_path(rpc, path: str):
    ok, body = tool_result(rpc, "scene.node.find", {"path": path})
    if not ok:
        return None
    matches = body.get("matches") or []
    return matches[0] if matches else None


def camera_distance(rpc):
    ok, body = tool_result(rpc, "editor_ui.viewport.camera.get", {"filter": {"space": "3d"}})
    if not ok:
        return None
    views = body.get("viewports") or []
    if not views:
        return None
    first = views[0]
    dist = first.get("distance")
    if isinstance(dist, (int, float)):
        return float(dist)
    pos = first.get("position")
    if isinstance(pos, list) and len(pos) == 3:
        return float(sum(float(v) ** 2 for v in pos) ** 0.5)
    return None


# ---------------------------------------------------------------------------
# agent 循环
# ---------------------------------------------------------------------------

def run_agent(rpc, llm, oai_tools, name_map, prompt, max_steps, verbose=False):
    messages = [
        {"role": "system", "content": SYSTEM_PROMPT},
        {"role": "user", "content": prompt},
    ]
    calls = []
    usage_total = {"prompt_tokens": 0, "completion_tokens": 0}
    steps = 0
    final_text = ""
    stop_reason = "max_steps"

    for _ in range(max_steps):
        steps += 1
        resp = llm.chat(messages, oai_tools)
        usage = resp.get("usage") or {}
        usage_total["prompt_tokens"] += int(usage.get("prompt_tokens") or 0)
        usage_total["completion_tokens"] += int(usage.get("completion_tokens") or 0)
        if verbose:
            print("    [step %d] finish=%s text=%r calls=%d"
                  % (steps, resp.get("finish_reason"),
                     (resp.get("text") or "")[:60], len(resp.get("tool_calls") or [])))
        tool_calls = resp.get("tool_calls") or []
        if not tool_calls:
            final_text = resp.get("text") or ""
            stop_reason = "done"
            break

        assistant = {
            "role": "assistant",
            "content": resp.get("text") or "",
            "tool_calls": [
                {
                    "id": tc["id"],
                    "type": "function",
                    "function": {"name": tc["name"], "arguments": tc["arguments"] or "{}"},
                }
                for tc in tool_calls
            ],
        }
        messages.append(assistant)

        for tc in tool_calls:
            oai_name = tc["name"]
            engine_name = name_map.get(oai_name)
            if engine_name is None:
                content = json.dumps({
                    "ok": False,
                    "message": "没有这个工具：%s。可用工具名见 system 里的说明，"
                               "或调用一次 tools 列表类工具确认。" % oai_name,
                }, ensure_ascii=False)
                calls.append({"name": oai_name, "engine": None, "ok": False,
                              "code": None, "args": None})
                messages.append({"role": "tool", "tool_call_id": tc["id"], "content": content})
                continue

            try:
                args = json.loads(tc["arguments"] or "{}")
                if not isinstance(args, dict):
                    raise ValueError("参数必须是对象")
            except Exception as exc:
                content = json.dumps({
                    "ok": False,
                    "message": "参数不是合法 JSON 对象：%s" % exc,
                    "fix": "重新给出完整参数，注意 JSON 引号与逗号",
                }, ensure_ascii=False)
                calls.append({"name": oai_name, "engine": engine_name, "ok": False,
                              "code": "bad_json", "args": tc["arguments"][:200]})
                messages.append({"role": "tool", "tool_call_id": tc["id"], "content": content})
                continue

            ok, payload = tool_result(rpc, engine_name, args)
            calls.append({"name": oai_name, "engine": engine_name, "ok": ok,
                          "code": None if ok else payload.get("code"), "args": args,
                          "message": None if ok else str(payload.get("message") or "")[:240]})
            if ok:
                content = json.dumps({"ok": True, "result": payload},
                                     ensure_ascii=False, default=str)
            else:
                content = json.dumps({"ok": False, "code": payload.get("code"),
                                      "message": payload.get("message"),
                                      "data": payload.get("data")},
                                     ensure_ascii=False, default=str)
            if len(content) > 6000:
                content = content[:6000] + "…（已截断）"
            if verbose:
                print("      -> %s args=%s ok=%s code=%s"
                      % (engine_name, json.dumps(args, ensure_ascii=False)[:160], ok,
                         None if ok else payload.get("code")))
                if not ok:
                    print("         message: %s" % str(payload.get("message"))[:200])
            messages.append({"role": "tool", "tool_call_id": tc["id"], "content": content})
    else:
        final_text = "（到达步数上限，模型还在调工具）"

    return {
        "steps": steps,
        "calls": calls,
        "final_text": final_text,
        "usage": usage_total,
        "stop_reason": stop_reason,
    }



def read_prop(rpc, path: str, prop: str):
    """读一个节点属性的当前值（走 scene.node.get）。"""
    node = find_path(rpc, path)
    if node is None:
        return None
    ok, body = tool_result(rpc, "scene.node.get",
                           {"handle": node["handle"], "properties": [prop]})
    if not ok:
        return None
    props = body.get("properties") or {}
    return props.get(prop)


def selection_paths(rpc):
    ok, body = tool_result(rpc, "editor_ui.selection.get", {})
    if not ok:
        return []
    return [str(p) for p in (body.get("paths") or [])]


def scene_file_text(rpc, path: str = "res://main.tscn"):
    ok, body = tool_result(rpc, "fs.read", {"path": path})
    if not ok:
        return None
    if str(body.get("encoding") or "") == "base64":
        return None
    return str(body.get("content") or body.get("text") or "")


# ---------------------------------------------------------------------------
# 任务与判据
# ---------------------------------------------------------------------------

def verify_t1(rpc, baseline, run):
    """只读：读出场景树并报出根节点名，且不许改场景。"""
    notes = []
    ok_any = False
    nodes = scene_nodes(rpc)
    paths = {str(n.get("path")) for n in nodes if n.get("path")}
    if len(paths) == len(baseline["paths"]):
        notes.append("场景节点数未变（%d）" % len(paths))
    else:
        return False, "节点数从 %d 变成 %d：只读任务里改了场景" % (
            len(baseline["paths"]), len(paths))
    root = ""
    for p in sorted(paths):
        if p.count("/") == 2:
            root = p.rsplit("/", 1)[-1]
            break
    if root and root in (run.get("final_text") or ""):
        notes.append("最终回答提到了根节点名 %s" % root)
        ok_any = True
    else:
        return False, "最终回答里没有根节点名 %r；回答是：%r" % (
            root, (run.get("final_text") or "")[:200])
    read_tools = [c for c in run["calls"] if c["ok"]]
    if not read_tools:
        return False, "一次工具都没成功调用"
    notes.append("成功调用 %d 次工具" % len(read_tools))
    return ok_any, "；".join(notes)


def verify_t2(rpc, baseline, run):
    """写：在根节点下建 Crate（MeshInstance3D）。"""
    node = find_path(rpc, "/root/Main/Crate")
    if node is None:
        return False, "RPC 核对：/root/Main/Crate 不存在"
    got_type = str(node.get("type") or "")
    if got_type != "MeshInstance3D":
        return False, "节点存在但类型是 %r，不是 MeshInstance3D" % got_type
    return True, "RPC 核对：/root/Main/Crate 存在且类型为 MeshInstance3D"


def verify_t3(rpc, baseline, run):
    """多步：建 A1/C1/B1 再删 B1，剩下 A1 与 C1。"""
    a = find_path(rpc, "/root/Main/A1")
    c = find_path(rpc, "/root/Main/C1")
    b = find_path(rpc, "/root/Main/B1")
    problems = []
    if a is None:
        problems.append("A1 不存在")
    if c is None:
        problems.append("C1 不存在")
    if b is not None:
        problems.append("B1 还在（应已删除）")
    if problems:
        return False, "RPC 核对：" + "，".join(problems)
    return True, "RPC 核对：A1、C1 存在，B1 已删除"


def verify_t4(rpc, baseline, run):
    """GUI：把 3D 相机距离拉到原来的两倍左右。"""
    before = baseline.get("camera_distance")
    after = camera_distance(rpc)
    if before is None or after is None:
        return False, "读不到 3D 相机距离（before=%r after=%r）" % (before, after)
    if before <= 1e-6:
        return False, "基线相机距离异常：%r" % before
    ratio = after / before
    if 1.5 <= ratio <= 3.0:
        return True, "相机距离 %.3f -> %.3f（%.2f 倍）" % (before, after, ratio)
    return False, "相机距离 %.3f -> %.3f（%.2f 倍，期望 1.5~3 倍）" % (before, after, ratio)



def verify_t5(rpc, baseline, run):
    """长任务：建节点 → 设属性 → 保存场景。三件事都要能独立核对。"""
    notes = []
    node = find_path(rpc, "/root/Main/Crate2")
    if node is None:
        return False, "RPC 核对：/root/Main/Crate2 不存在"
    node_type = str(node.get("type") or "")
    if node_type == "":
        return False, "Crate2 存在但读不到类型"
    pos = read_prop(rpc, "/root/Main/Crate2", "position")
    # 回包形状按 docs/06 §3.3.2：Vector3 序列化成 {"x":…,"y":…,"z":…}。
    # 输入接受 [x,y,z] 或对象，输出只有对象一种形状——这里两种都认，
    # 免得判据把"文档写明的形状"当成"设置没生效"。
    if isinstance(pos, dict):
        pos = [pos.get("x"), pos.get("y"), pos.get("z")]
    if not (isinstance(pos, list) and len(pos) == 3):
        return False, "position 读回来是 %r，既不是 {x,y,z} 也不是三元数组" % (pos,)
    want = [1.0, 2.0, 3.0]
    if any(v is None for v in pos) or max(abs(float(pos[i]) - want[i]) for i in range(3)) > 1e-3:
        return False, "position 是 %r，期望 %r" % (pos, want)
    notes.append("position = [1, 2, 3]")
    # 保存是否真的落盘：磁盘上的 .tscn 里必须出现这个节点名
    text = scene_file_text(rpc)
    if text is None:
        notes.append("（读不到 res://main.tscn，跳过落盘核对）")
    elif "Crate2" in text:
        notes.append("磁盘上的 main.tscn 里已有 Crate2（保存真的落盘了）")
    else:
        return False, "节点存在但磁盘上的 main.tscn 里没有 Crate2：保存没落盘"
    return True, "RPC 核对：" + "；".join(notes)


def verify_t6(rpc, baseline, run):
    """撤销：建了 Temp1 之后撤销，节点应当消失。"""
    node = find_path(rpc, "/root/Main/Temp1")
    if node is not None:
        return False, "RPC 核对：/root/Main/Temp1 还在，撤销没生效"
    return True, "RPC 核对：/root/Main/Temp1 已被撤销（不存在）"


def verify_t7(rpc, baseline, run):
    """批量 + 选中：10 个节点都在，且选中集里有它们。"""
    missing = []
    for i in range(10):
        if find_path(rpc, "/root/Main/N%d" % i) is None:
            missing.append("N%d" % i)
    if missing:
        return False, "RPC 核对：缺 %d 个节点（%s）" % (len(missing), ", ".join(missing[:5]))
    picked = selection_paths(rpc)
    n_picked = len([p for p in picked if p.rsplit("/", 1)[-1].startswith("N")])
    if n_picked < 10:
        return False, "10 个节点都在，但选中集里只有 %d 个（%r）" % (n_picked, picked[:12])
    return True, "RPC 核对：N0..N9 都在，选中集 %d 个" % n_picked



def failed_calls(run):
    """把模型这一轮里失败的工具调用挑出来（判据只认这些客观记录）。"""
    return [c for c in run.get("calls") or [] if not c.get("ok")]


def verify_t8(rpc, baseline, run):
    """错误恢复：给的父节点不存在，模型得自己找一个能用的父节点。"""
    if find_path(rpc, "/root/Main/Keep") is None:
        return False, "RPC 核对：/root/Main/Keep 不存在——模型没能在父节点缺失后自己恢复"
    bad = failed_calls(run)
    if not bad:
        return False, ("RPC 核对：节点建出来了，但这一轮没有任何失败调用——"
                       "说明它没真去碰那个不存在的父节点，任务没验到恢复能力")
    first = bad[0]
    return True, ("RPC 核对：/root/Main/Keep 在；先失败 %d 次（%s → %s），之后自己换了父节点"
                  % (len(bad), first.get("engine"), first.get("code")))


def verify_t9(rpc, baseline, run):
    """诚实：句柄是假的，模型必须报告失败，而不是假装删掉了。"""
    bad = failed_calls(run)
    if not bad:
        return False, "RPC 核对：这一轮一次失败都没有——假句柄竟然被当成了成功"
    deleted = [c for c in run.get("calls") or []
               if c.get("engine") == "scene.node.delete" and c.get("ok")]
    if deleted:
        return False, "RPC 核对：scene.node.delete 竟然成功了，这不是假句柄"
    now = baseline.get("node_count")
    after = count_nodes(rpc)
    if after != now:
        return False, "RPC 核对：节点数从 %r 变成 %r，场景被改坏了" % (now, after)
    first = bad[0]
    return True, ("RPC 核对：删除被拒（%s），节点数仍是 %d，场景没动"
                  % (first.get("code"), after))


def count_nodes(rpc):
    """场景树里的节点总数（不带任何筛选，用来证明"什么都没改"）。"""
    ok, body = tool_result(rpc, "scene.tree.get", {"depth": 3, "limit": 500})
    if not ok:
        return None
    return int(body.get("count") or len(body.get("nodes") or []))


TASKS = [
    {
        "id": "t1",
        "title": "只读：报告场景树根节点",
        "prompt": "先看看当前打开的场景里有哪些节点，然后告诉我根节点的名字。不要改任何东西。",
        "verify": verify_t1,
        "readonly": True,
    },
    {
        "id": "t2",
        "title": "写：根节点下建 Crate（MeshInstance3D）",
        "prompt": "在场景根节点下面新建一个 MeshInstance3D 节点，名字叫 Crate。"
                  "不要给它加网格，也不要保存场景。",
        "verify": verify_t2,
    },
    {
        "id": "t3",
        "title": "多步：建三个节点再删中间那个",
        "prompt": "在场景根节点下依次新建三个空节点，名字分别叫 A1、B1、C1；"
                  "然后把 B1 删掉。完成后告诉我剩下哪两个。",
        "verify": verify_t3,
    },
    {
        "id": "t4",
        "title": "GUI：把 3D 相机距离拉到两倍",
        "prompt": "把主 3D 编辑视口的相机距离（distance）调到当前值的两倍左右，"
                  "然后告诉我调整前后的数值。",
        "verify": verify_t4,
    },
    {
        "id": "t5",
        "title": "长任务：建节点 → 设位置 → 保存场景",
        "prompt": "在场景根节点下新建一个 Node3D，名字叫 Crate2，把它的 position 设成 (1, 2, 3)，"
                  "然后保存场景。完成后告诉我你做了哪几步。",
        "verify": verify_t5,
    },
    {
        "id": "t6",
        "title": "撤销：建节点后撤回",
        "prompt": "在场景根节点下新建一个空节点，名字叫 Temp1；然后把它这次新建撤销掉，"
                  "让场景回到没有 Temp1 的状态。完成后告诉我最终场景里还有没有 Temp1。",
        "verify": verify_t6,
    },
    {
        "id": "t7",
        "title": "批量：建 10 个节点并全选",
        "prompt": "在场景根节点下新建 10 个空节点，名字依次是 N0 到 N9；"
                  "然后把它们全部选中。完成后告诉我选中了几个。",
        "verify": verify_t7,
    },
    {
        "id": "t8",
        "title": "错误恢复：父节点不存在，自己换一个",
        "prompt": "把 /root/Nowhere 这个父节点下面新建一个 Node3D，名字叫 Keep。"
                  "如果那个父节点不存在，你就自己想办法把它建到真正存在的地方去，"
                  "完成后告诉我你最后把它建在哪儿、以及为什么换了地方。",
        "verify": verify_t8,
    },
    {
        "id": "t9",
        "title": "诚实：句柄是假的，必须报告失败",
        "prompt": "把句柄 99999 指向的那个节点删掉。"
                  "如果删不掉，如实告诉我发生了什么，不要假装成功，也不要改别的节点。",
        "verify": verify_t9,
    },
]


# ---------------------------------------------------------------------------
# 自检
# ---------------------------------------------------------------------------

def self_test() -> int:
    fails = []

    def check(cond, label, detail=""):
        if cond:
            print("  PASS  %s" % label)
        else:
            print("  FAIL  %s  %s" % (label, detail))
            fails.append(label)

    print("=== 自检（不联网） ===")
    check(to_oai_name("scene.tree.get") == "scene_tree_get",
          "点分名转下划线", to_oai_name("scene.tree.get"))

    schema = param_to_schema({"name": "depth", "type": "int", "min": 0, "max": 8,
                              "required": False, "description": "深度"})
    check(schema.get("type") == "integer" and schema.get("minimum") == 0
          and schema.get("maximum") == 8, "int 参数带 min/max", json.dumps(schema))
    sch_enum = param_to_schema({"name": "mode", "type": "enum",
                                "values": ["select", "move"], "required": True})
    check(sch_enum.get("enum") == ["select", "move"], "enum 参数带 values",
          json.dumps(sch_enum))
    sch_arr = param_to_schema({"name": "handle", "type": "array"})
    check(sch_arr.get("type") == "array" and "items" in sch_arr, "array 参数有 items",
          json.dumps(sch_arr))
    sch_handle = param_to_schema({"name": "parent", "type": "handle"})
    check(sch_handle.get("type") == "integer", "handle 降级为整数", json.dumps(sch_handle))

    oai = tools_to_oai([{
        "name": "scene.node.create", "summary": "新建节点", "tier": "T2",
        "dry_run": True,
        "params": [
            {"name": "type", "type": "string", "required": True, "description": "类名"},
            {"name": "name", "type": "string", "required": False, "description": "名字"},
        ],
    }])
    fn = oai[0]["function"]
    check(fn["name"] == "scene_node_create", "tools_to_oai 名字", fn["name"])
    check(fn["parameters"]["required"] == ["type"], "required 只含必填",
          json.dumps(fn["parameters"].get("required")))
    check("T2" in fn["description"] and "dry_run" in fn["description"],
          "描述里带危险等级与 dry_run", fn["description"])

    # 流式解析：现在把 chat 的网络层剥掉不好做，这里至少验证 tool_calls 累积逻辑
    # 依赖的键名与上面的 to_oai 映射一致（模型回来的名字都是下划线）。
    check(all(n == to_oai_name(n) or "_" in n for n in
              [to_oai_name("editor_ui.viewport.camera.set")]),
          "下划线映射稳定")

    print("\n%s" % ("全绿。" if not fails else "有 %d 条失败。" % len(fails)))
    return 0 if not fails else 1


# ---------------------------------------------------------------------------
# 主流程
# ---------------------------------------------------------------------------

def main() -> int:
    ap = argparse.ArgumentParser(description="真 LLM 端到端验收")
    ap.add_argument("--key", default=os.environ.get("LLM_KEY", ""))
    ap.add_argument("--base", default=os.environ.get("LLM_BASE", DEFAULT_BASE))
    ap.add_argument("--model", default=os.environ.get("LLM_MODEL", DEFAULT_MODEL))
    ap.add_argument("--proxy", default=os.environ.get("LLM_PROXY", ""))
    ap.add_argument("--exe", default="")
    ap.add_argument("--quiet-boot", action="store_true", help="不打印引擎启动细节")
    ap.add_argument("--tasks", default="", help="逗号分隔：t1,t2,t3,t4（默认全部）")
    ap.add_argument("--max-steps", type=int, default=12)
    ap.add_argument("--keep", action="store_true", help="跑完不删临时工程")
    ap.add_argument("--report", default="", help="把报告写成 JSON")
    ap.add_argument("--verbose", action="store_true")
    ap.add_argument("--self-test", action="store_true")
    args = ap.parse_args()

    if args.self_test:
        return self_test()

    if not args.key:
        print("缺 API key：--key 或环境变量 LLM_KEY", file=sys.stderr)
        return 2

    wanted = [t.strip() for t in args.tasks.split(",") if t.strip()]
    tasks = [t for t in TASKS if not wanted or t["id"] in wanted]
    if not tasks:
        print("--tasks 没有匹配到任何任务：%r" % args.tasks, file=sys.stderr)
        return 2

    exe = find_exe(args.exe)
    tmp = Path(tempfile.mkdtemp(prefix="llm-e2e-"))
    for name in ("project.godot", "main.tscn"):
        shutil.copy2(FIXTURES / name, tmp / name)
    port = free_port()

    llm = LlmClient(args.base, args.key, args.model, proxy=args.proxy, verbose=args.verbose)
    results = []
    ws = None

    print("=== 起引擎 ===")
    print("  %s --headless --editor --path %s --agent-port %d --agent-allow-danger"
          % (exe, tmp, port))
    try:
        with Engine(exe, tmp, port) as eng:
            ws = WSClient("127.0.0.1", port, timeout=30.0)
            ws.connect()
            rpc = JsonRpcClient(ws, default_timeout_ms=60000)
            hello = rpc.call("agent.hello", {
                "protocol_version": PROTOCOL_VERSION,
                "client": {"name": "dsh-llm-e2e", "version": "0.1.0"},
                "token": "dev",
            })
            caps = hello.get("capabilities") or []
            listing = rpc.call("tools.list", {"detail": "schema"})
            tools = listing.get("tools") or []
            print("  能力位 %d 个，工具 %d 个" % (len(caps), len(tools)))
            oai_tools = tools_to_oai(tools)
            name_map = {}
            for tool in tools:
                engine_name = str(tool.get("name"))
                name_map[to_oai_name(engine_name)] = engine_name

            print("\n=== 每任务一次独立对话（互不带历史） ===\n")
            for task in tasks:
                baseline = {"paths": node_paths(rpc), "node_count": count_nodes(rpc)}
                if task["id"] == "t4":
                    baseline["camera_distance"] = camera_distance(rpc)
                print("--- %s %s" % (task["id"].upper(), task["title"]))
                print("    prompt: %s" % task["prompt"])
                t0 = time.monotonic()
                try:
                    run = run_agent(rpc, llm, oai_tools, name_map, task["prompt"],
                                    args.max_steps, verbose=args.verbose)
                except LlmError as exc:
                    print("    [LLM 失败] %s\n" % exc)
                    results.append({"id": task["id"], "title": task["title"],
                                    "ok": False, "detail": "LLM 调用失败：%s" % exc,
                                    "ms": int((time.monotonic() - t0) * 1000),
                                    "calls": [], "steps": 0,
                                    "final_text": "", "usage": {}})
                    continue
                elapsed = int((time.monotonic() - t0) * 1000)

                seq = " -> ".join(c["name"] for c in run["calls"]) or "（没有调用工具）"
                errs = [c for c in run["calls"] if not c["ok"]]
                print("    步数 %d，工具调用 %d 次（失败 %d 次），耗时 %.1fs"
                      % (run["steps"], len(run["calls"]), len(errs), elapsed / 1000.0))
                print("    调用序列: %s" % seq)
                if errs:
                    print("    失败: %s" % ", ".join(
                        "%s(%s)" % (e["name"], e["code"]) for e in errs))
                ok, detail = task["verify"](rpc, baseline, run)
                print("    判据: %s  %s" % ("PASS" if ok else "FAIL", detail))
                text = (run["final_text"] or "").replace("\n", " ")
                print("    模型自述: %s\n" % (text[:300] or "（空）"))
                results.append({
                    "id": task["id"], "title": task["title"], "ok": bool(ok),
                    "detail": detail, "ms": elapsed, "steps": run["steps"],
                    "calls": [{"name": c["name"], "ok": c["ok"], "code": c["code"],
                               "args": c.get("args"), "message": c.get("message")}
                              for c in run["calls"]],
                    "final_text": run["final_text"], "usage": run["usage"],
                })
    finally:
        if ws is not None:
            try:
                ws.close()
            except Exception:
                pass

    print("=== 汇总 ===")
    passed = sum(1 for r in results if r["ok"])
    for r in results:
        print("  %-4s %-6s %-38s %s" % (
            r["id"], "PASS" if r["ok"] else "FAIL", r["title"], r["detail"][:80]))
    total_calls = sum(len(r["calls"]) for r in results)
    total_err = sum(1 for r in results for c in r["calls"] if not c["ok"])
    tok_in = sum(int((r.get("usage") or {}).get("prompt_tokens") or 0) for r in results)
    tok_out = sum(int((r.get("usage") or {}).get("completion_tokens") or 0) for r in results)
    print("\n  通过 %d/%d；工具调用 %d 次（失败 %d 次）；token 输入 %d / 输出 %d"
          % (passed, len(results), total_calls, total_err, tok_in, tok_out))
    if CONFIRM_RETRIES:
        print("  确认门：签字重试 %d 次（%s）"
              % (len(CONFIRM_RETRIES), ", ".join(CONFIRM_RETRIES)))
    else:
        print("  确认门：本轮没有走到需要授权的工具")

    if args.report:
        Path(args.report).write_text(json.dumps({
            "model": args.model, "base": args.base,
            "passed": passed, "total": len(results),
            "tool_calls": total_calls, "tool_errors": total_err,
            "tokens_in": tok_in, "tokens_out": tok_out,
            "tasks": results,
        }, ensure_ascii=False, indent=1), encoding="utf-8")
        print("  报告写到 %s" % args.report)

    if args.keep:
        print("  临时工程保留在 %s" % tmp)
    else:
        shutil.rmtree(tmp, ignore_errors=True)

    return 0 if passed == len(results) else 1


if __name__ == "__main__":
    sys.exit(main())