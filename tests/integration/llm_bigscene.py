#!/usr/bin/env python3
"""大场景下的真模型验收：上下文压力、深树导航、句柄寿命。

为什么单独一个脚本：`llm_e2e.py` 跑的是夹具里那个 6 节点的小场景，
而"模型在几百个节点里能不能找到东西"是另一类问题——它压的是上下文窗口、
`scene.tree.get` 的 depth/limit 上限、以及句柄跨轮次是否还活着。
这些失败模式在小场景里永远看不到。

判据同样不看模型自述：跑完自己走 RPC 读回真实状态。

用法：
    python llm_bigscene.py --key sk-xxx --exe <引擎目录>\\bin\\godot.windows.editor.x86_64.console.exe
    python llm_bigscene.py --key sk-xxx --nodes 400 --tasks b1,b2 --verbose
"""

import argparse
import json
import os
import re
import shutil
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

from llm_e2e import (  # noqa: E402
    Engine,
    LlmClient,
    LlmError,
    PROTOCOL_VERSION,
    SYSTEM_PROMPT,
    find_exe,
    find_path,
    free_port,
    node_paths,
    read_prop,
    run_agent,
    to_oai_name,
    tool_result,
    tools_to_oai,
)
from ws_client import JsonRpcClient, WSClient  # noqa: E402

# 深链的层数：故意超过 scene.tree.get 的 depth 上限（8），
# 这样"一次调用看完整棵树"是做不到的，必须分次或按路径导航。
DEEP_LEVELS = 12


def write_big_scene(path: Path, n_nodes: int) -> None:
    """写 n_nodes 个 N 开头的兄弟节点 + 一个 Target_237 + 一条 12 层深链。

    直接写文本而不是用工具建：400 次工具调用会让"测上下文"变成"测吞吐"。
    """
    lines = [
        '[gd_scene load_steps=1 format=3]',
        '',
        '[node name="Main" type="Node3D"]',
        '',
        '[node name="Big" type="Node3D" parent="."]',
        '',
    ]
    for i in range(n_nodes):
        lines.append('[node name="N%03d" type="Node3D" parent="Big"]' % i)
        lines.append('')
    # 唯一一个名字不带 N 前缀的兄弟节点：用来验"在噪声里定位特定目标"
    lines.append('[node name="Target_237" type="Node3D" parent="Big"]')
    lines.append('')
    # 深链 Main/Deep/Level01/.../Level12，故意超过 scene.tree.get 的 depth 上限 8
    lines.append('[node name="Deep" type="Node3D" parent="."]')
    lines.append('')
    # 关键：parent 是相对场景根的路径（"Deep/Level01/Level02"），
    # 不是上一层的节点名。写错了 Godot 不会报错，只会把它们全都挂到根下，
    # 名字冲突时自动改名成 "Level02#Level01"——看起来像链，其实全是兄弟。
    parent_path = "Deep"
    for level in range(1, DEEP_LEVELS + 1):
        name = "Level%02d" % level
        lines.append('[node name="%s" type="Node3D" parent="%s"]' % (name, parent_path))
        lines.append('')
        parent_path = "%s/%s" % (parent_path, name)
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def count_children(rpc):
    """数 Main/Big 下面 N 开头的兄弟节点。

    起点必须显式给 Big：用默认根时 `total_matched` 会把根节点自己也算进去
    （"Main" 里有个小写 n，而 name_contains 是**大小写不敏感**的子串匹配）。
    """
    ok, body = tool_result(rpc, "scene.node.find", {"path": "/root/Main/Big"})
    if not ok or not (body.get("matches") or []):
        return None
    big = body["matches"][0]["handle"]
    ok, body = tool_result(rpc, "scene.tree.get",
                           {"root": big, "depth": 1, "limit": 5000,
                            "filter": {"name_contains": "N"}})
    if not ok:
        return None
    if body.get("truncated"):
        return -1  # 被截断就说明这个断言本身不可信，不许当成"数对了"
    return int(body.get("total_matched") or len(body.get("nodes") or []))


# ---------------------------------------------------------------------------
# 任务
# ---------------------------------------------------------------------------

def verify_b1(rpc, baseline, run):
    """大批量筛选：N 开头的兄弟节点应当全在，Target_237 不在其中。"""
    found = count_children(rpc)
    if found is None:
        return False, "RPC 核对：scene.tree.get 失败"
    if found == -1:
        return False, "RPC 核对：结果被截断（truncated=true），这个数量断言不成立"
    if found != baseline["n_nodes"]:
        return False, "RPC 核对：筛选拿到 %r 个，期望 %d 个" % (found, baseline["n_nodes"])
    model_said = (run.get("final_text") or "")
    if str(found) not in model_said:
        return False, ("RPC 核对：真实数量是 %d，但模型的回答里没有这个数字（回答：%r）"
                       % (found, model_said[:120]))
    return True, "RPC 核对：真实 %d 个；回答里出现了这个数字" % found


def _vec3_numbers(value):
    """把 position / rotation 之类解析成三个浮点数。

    形状不止一种：可能是 [9,9,9]，也可能是 "Vector3(9, 9, 9)" 这样的字符串，
    所以这里只认数字，不认类型——判据关心的是"值对不对"。
    """
    if isinstance(value, (list, tuple)) and len(value) == 3:
        try:
            return [float(v) for v in value]
        except (TypeError, ValueError):
            pass
    nums = re.findall(r"-?\d+(?:\.\d+)?", str(value))
    if len(nums) < 3:
        return None
    return [float(v) for v in nums[:3]]


def verify_b2(rpc, baseline, run):
    """定位并修改：唯一那个 Target_237 的 position。

    必须显式 `include_defaults`：`scene.node.get` 默认只回**非默认值**的属性，
    而 position 的默认值是 (0,0,0)——不传这个参数，读回来就是个空字典。
    """
    node = find_path(rpc, "/root/Main/Big/Target_237")
    if node is None:
        return False, "RPC 核对：Target_237 不见了"
    ok, body = tool_result(rpc, "scene.node.get",
                           {"handle": node["handle"], "properties": ["position"],
                            "include_defaults": True})
    if not ok:
        return False, "RPC 核对：scene.node.get 失败"
    pos = (body.get("properties") or {}).get("position")
    nums = _vec3_numbers(pos)
    if nums is None:
        return False, "RPC 核对：读不到 position（回包 %r）" % (body.get("properties"),)
    if nums != [9.0, 9.0, 9.0]:
        return False, "RPC 核对：position = %r，不是 [9,9,9]" % (pos,)
    return True, "RPC 核对：Target_237 的 position = [9,9,9]"


def verify_b3(rpc, baseline, run):
    """深树导航：最深那个节点下必须多出一个 Leaf。"""
    deepest = "/root/Main/Deep"
    for level in range(1, DEEP_LEVELS + 1):
        deepest += "/Level%02d" % level
    leaf = deepest + "/Leaf"
    if find_path(rpc, leaf) is None:
        # 退一步：允许它挂在倒数第二层，但必须如实说明
        return False, ("RPC 核对：%s 不存在——模型没走到链底（depth 上限是 8，%d 层必须分段走）"
                       % (leaf, DEEP_LEVELS))
    return True, "RPC 核对：%s 存在" % leaf


TASKS = [
    {
        "id": "b1",
        "title": "大场景筛选：数清 N 开头的兄弟节点",
        "prompt": "当前场景里 Main 下面有一大堆节点。请数出 Main/Big 下面名字以 N 开头的 "
                  "Node3D 一共有多少个，只告诉我数字。不要逐个列举它们。",
        "verify": verify_b1,
    },
    {
        "id": "b2",
        "title": "大场景定位：改一个特定的节点",
        "prompt": "场景里有一个（且只有一个）名叫 Target_237 的节点。把它的 position 设成 "
                  "(9, 9, 9)，然后确认改完了。",
        "verify": verify_b2,
    },
    {
        "id": "b3",
        "title": "深树导航：走到 12 层链的最底下加节点",
        "prompt": "Main 下面有一条 Deep 开头的父子链，一共 12 层。请在最深那个节点的下面"
                  "新建一个名叫 Leaf 的 Node3D。完成后告诉我你建在第几层。",
        "verify": verify_b3,
    },
]


# ---------------------------------------------------------------------------
# 主流程
# ---------------------------------------------------------------------------

def main() -> int:
    ap = argparse.ArgumentParser(description="大场景真模型验收")
    ap.add_argument("--key", default=os.environ.get("LLM_KEY", ""))
    ap.add_argument("--base", default=os.environ.get("LLM_BASE", "https://z1rry.cyou"))
    ap.add_argument("--model", default=os.environ.get("LLM_MODEL", "deepseek-v4.1-flash-1017"))
    ap.add_argument("--proxy", default=os.environ.get("LLM_PROXY", ""))
    ap.add_argument("--exe", default="")
    ap.add_argument("--nodes", type=int, default=400)
    ap.add_argument("--tasks", default="")
    ap.add_argument("--max-steps", type=int, default=14)
    ap.add_argument("--keep", action="store_true")
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()

    if not args.key:
        print("缺 API key：--key 或环境变量 LLM_KEY", file=sys.stderr)
        return 2

    wanted = [t.strip() for t in args.tasks.split(",") if t.strip()]
    tasks = [t for t in TASKS if not wanted or t["id"] in wanted]
    if not tasks:
        print("--tasks 没有匹配到任何任务", file=sys.stderr)
        return 2

    exe = find_exe(args.exe)
    tmp = Path(tempfile.mkdtemp(prefix="llm-big-"))
    shutil.copy2(HERE.parent / "fixtures" / "project.godot", tmp / "project.godot")
    write_big_scene(tmp / "main.tscn", args.nodes)
    port = free_port()

    llm = LlmClient(args.base, args.key, args.model, proxy=args.proxy, verbose=args.verbose)
    results = []
    print("=== 起引擎（%d 个兄弟节点 + %d 层深链） ===" % (args.nodes, DEEP_LEVELS))
    print("  工程：%s" % tmp)
    try:
        with Engine(exe, tmp, port) as eng:
            ws = WSClient("127.0.0.1", port, timeout=30.0)
            ws.connect()
            rpc = JsonRpcClient(ws, default_timeout_ms=60000)
            rpc.call("agent.hello", {
                "protocol_version": PROTOCOL_VERSION,
                "client": {"name": "dsh-llm-bigscene", "version": "0.1.0"},
                "token": "dev",
            })
            listing = rpc.call("tools.list", {"detail": "schema"})
            tools = listing.get("tools") or []
            oai_tools = tools_to_oai(tools)
            name_map = {to_oai_name(str(t.get("name"))): str(t.get("name")) for t in tools}
            print("  工具 %d 个\n" % len(tools))

            for task in tasks:
                baseline = {
                    "paths": node_paths(rpc),
                    "n_nodes": args.nodes,
                }
                print("--- %s %s" % (task["id"].upper(), task["title"]))
                print("    prompt: %s" % task["prompt"])
                t0 = time.monotonic()
                try:
                    run = run_agent(rpc, llm, oai_tools, name_map, task["prompt"],
                                    args.max_steps, verbose=args.verbose)
                except LlmError as exc:
                    print("    [LLM 失败] %s\n" % exc)
                    results.append({"id": task["id"], "ok": False,
                                    "detail": "LLM 调用失败：%s" % exc})
                    continue
                elapsed = int((time.monotonic() - t0) * 1000)
                errs = [c for c in run["calls"] if not c["ok"]]
                print("    步数 %d，工具调用 %d 次（失败 %d 次），耗时 %.1fs，token 输入 %d"
                      % (run["steps"], len(run["calls"]), len(errs), elapsed / 1000.0,
                         run["usage"]["prompt_tokens"]))
                print("    调用序列: %s"
                      % (" -> ".join(c["name"] for c in run["calls"]) or "（没有调用工具）"))
                if errs:
                    print("    失败: %s" % ", ".join("%s(%s)" % (e["name"], e["code"])
                                                     for e in errs))
                ok, detail = task["verify"](rpc, baseline, run)
                print("    判据: %s  %s" % ("PASS" if ok else "FAIL", detail))
                text = (run["final_text"] or "").replace("\n", " ")
                print("    模型自述: %s\n" % (text[:240] or "（空）"))
                results.append({"id": task["id"], "ok": bool(ok), "detail": detail,
                                "steps": run["steps"], "calls": len(run["calls"]),
                                "failed": len(errs), "ms": elapsed,
                                "prompt_tokens": run["usage"]["prompt_tokens"]})
    finally:
        if not args.keep:
            shutil.rmtree(tmp, ignore_errors=True)

    n_ok = len([r for r in results if r.get("ok")])
    print("=== 汇总 ===")
    for r in results:
        print("  %-3s %-5s %s" % (r["id"], "PASS" if r.get("ok") else "FAIL", r.get("detail")))
    print("\n  通过 %d/%d" % (n_ok, len(results)))
    total_tokens = sum(int(r.get("prompt_tokens") or 0) for r in results)
    print("  token 输入合计 %d" % total_tokens)
    return 0 if n_ok == len(results) else 1


if __name__ == "__main__":
    sys.exit(main())