"""bench_tree.py — 在 1000 节点场景上量 `scene.tree.get` 的耗时矩阵。

为什么按 depth × limit 扫矩阵而不是"只量一个数"：
`scene.tree.get` 的成本由两件事决定——**走多少节点**（depth）和**序列化多少条**
（limit）。只量一个组合，退化时你分不清是"树变大了"还是"序列化变慢了"。
矩阵能直接看出来是哪个维度坏的。

怎么把"引擎内处理"和"网络延迟"分开（这是 docs/08 三段时间模型的要求）：
  - `trip_ms`：客户端从发出到收到，包含网络 + 排队 + 引擎内执行（wall clock）。
  - `engine_ms`：**响应里引擎自报的 `ms` 字段**（tools.call 在 dispatch 结束处
    记的整数毫秒），不含网络。
  - 两者之差 ≈ 网络 + 帧间排队。
  注意 `ms` 是整数毫秒，depth=0 这类亚毫秒调用它常常是 0——**不要**用 `ms`
  的分辨率去评价小场景，评价小场景要看 `trip_ms` 的 p50。

前提：引擎里必须已经打开一个场景（`scene.tree.get` 省略 root 时用当前编辑场景根）。
headless 编辑器启动时**不会**自动打开场景，所以要么：
  a) 起引擎时把场景作为位置参数传进去（tests/integration/run_engine.py 就是这么做的，
     benchmarks/run.py 复用同一条路径）；或
  b) 用 `--open-scene res://xxx.tscn` 让本脚本先调 `editor.scene.open`
     （这需要引擎带 `--agent-write` 启动，否则该工具在 tools.list 里根本不出现）。

用法：
    python bench_tree.py                                  # 默认矩阵 0/2/4/8 × 100/500/5000
    python bench_tree.py --depths 0,1,2 --limits 100,500 --repeat 10
    python bench_tree.py --open-scene res://stress.tscn   # 自己开场景（需 --agent-write）
"""

from __future__ import annotations

import argparse
import sys

import common
from bench_rtt import probe_frame

TOOL = "scene.tree.get"

#: docs/08 预算表里那一行只针对 "1000 节点，depth=1"：
#: p50 ≤ 3 ms，p99 ≤ 8 ms，上限 20 ms。别的组合没有预算，只报数不判。
BUDGET_DEPTH_MAX = 1
BUDGET_P50_MS = 3.0
BUDGET_P99_MS = 8.0


def parse_int_list(text: str) -> list[int]:
    out = []
    for chunk in text.split(","):
        chunk = chunk.strip()
        if not chunk:
            continue
        try:
            out.append(int(chunk))
        except ValueError:
            common.die([f"参数不是整数列表：--depths/--limits 收到 {text!r}（坏在 {chunk!r}）"])
    if not out:
        common.die([f"参数是空的：{text!r}"])
    return out


def open_scene(rpc, path: str) -> None:
    """显式打开场景。只有引擎带 --agent-write 时这个工具才可见。"""
    common.banner(f"打开场景 {path}")
    try:
        rpc.call("tools.call", {"name": "editor.scene.open", "args": {"path": path}})
        print("  已打开")
    except Exception as e:  # noqa: BLE001
        common.die([
            f"editor.scene.open 失败：{type(e).__name__}: {e}",
            "  -32002 tool_not_visible 说明引擎是只读档：加 --agent-write 重启引擎；",
            "  或者不用 --open-scene，改成起引擎时把场景当位置参数传进去。",
        ])


def measure_cell(rpc, depth: int, limit: int, repeat: int, timeout_ms: int):
    """跑一个 (depth, limit) 组合，返回该格的统计。

    repeat 次都算有效样本：同一格重复是为了让 p95/p99 有意义，
    只跑一次的话 p99 就等于那一次，毫无信息量。
    """
    trips_us = []
    engine_ms = []
    shape = {}
    err = None

    for _ in range(repeat):
        args = {"depth": depth, "limit": limit}
        p = {"name": TOOL, "args": args}
        try:
            import time

            t0 = time.perf_counter_ns()
            r = rpc.call("tools.call", p, timeout_ms)
            trips_us.append((time.perf_counter_ns() - t0) / 1000.0)
        except Exception as e:  # noqa: BLE001  一格失败不该中断整个矩阵
            err = f"{type(e).__name__}: {e}"
            break

        if isinstance(r, dict):
            if isinstance(r.get("ms"), int):
                engine_ms.append(float(r["ms"]))
            payload = r.get("result")
            if isinstance(payload, dict) and not shape:
                nodes = payload.get("nodes")
                shape = {
                    "nodes": len(nodes) if isinstance(nodes, list) else None,
                    "truncated": payload.get("truncated"),
                    "total_matched": payload.get("total_matched"),
                    "root_path": payload.get("root_path"),
                }

    stats = common.summarize(trips_us)
    stats["engine_ms"] = (
        round(sum(engine_ms) / len(engine_ms), 2) if engine_ms else None
    )
    return stats, shape, err


def main() -> int:
    p = argparse.ArgumentParser(description=f"量 {TOOL} 的 depth × limit 矩阵")
    p.add_argument("--host", default="127.0.0.1")
    p.add_argument("--port", type=int, default=4141)
    p.add_argument("--depths", default="0,2,4,8", help="depth 取值，逗号分隔（默认 0,2,4,8）")
    p.add_argument("--limits", default="100,500,5000", help="limit 取值，逗号分隔（默认 100,500,5000）")
    p.add_argument("--repeat", type=int, default=5, help="每格重复次数（默认 5）")
    p.add_argument("--timeout-ms", type=int, default=30000)
    p.add_argument("--open-scene", help="先调 editor.scene.open 打开这个 res:// 路径（需引擎 --agent-write）")
    p.add_argument("--json", default=str(common.RESULT_DIR / "tree.json"), help="结果 JSON（默认 .work/tree.json）")
    p.add_argument("--exe", help="引擎可执行文件，只用于记录版本号（连已在跑的服务器时不用给）")
    p.add_argument("--strict", action="store_true", help="depth=1 那格超预算时 exit 1")
    p.add_argument("--debug", action="store_true", help="出错时打印完整栈")
    args = p.parse_args()

    if args.repeat < 1:
        common.die(["--repeat 必须 ≥ 1"])
    depths = parse_int_list(args.depths)
    limits = parse_int_list(args.limits)

    ws, rpc, _ws_client = common.connect(args.host, args.port)
    try:
        hello_info = common.hello(rpc)
        common.banner("握手结果")
        for k in ("protocol_version", "session_id", "capabilities"):
            if k in hello_info:
                print(f"  {k} = {hello_info[k]}")

        if args.open_scene:
            open_scene(rpc, args.open_scene)

        # 先确认工具真的在（只读档下写工具不出现，读工具应该都在）
        try:
            listing = rpc.call("tools.list", {"detail": "names"}, args.timeout_ms)
        except Exception as e:  # noqa: BLE001
            common.die([f"tools.list 失败：{type(e).__name__}: {e}"])
        names = []
        if isinstance(listing, dict):
            raw = listing.get("tools")
            if isinstance(raw, list):
                names = [t.get("name") if isinstance(t, dict) else t for t in raw]
        if TOOL not in names:
            common.die([
                f"引擎的 tools.list 里没有 {TOOL}（当前 {len(names)} 个工具）。",
                "  可能原因：模块版本太旧 / 只读档下该工具不可见。",
                f"  当前工具：{names}",
            ])
        print(f"\n  工具可见：{TOOL}（tools.list 共 {len(names)} 个）")

        common.banner(f"矩阵：depth {depths} × limit {limits}，每格 {args.repeat} 次")
        cells = []
        failures = []
        for depth in depths:
            for limit in limits:
                stats, shape, err = measure_cell(rpc, depth, limit, args.repeat, args.timeout_ms)
                cell = {
                    "depth": depth,
                    "limit": limit,
                    "stats": stats,
                    "shape": shape,
                    "error": err,
                }
                cells.append(cell)
                if err:
                    failures.append(f"depth={depth} limit={limit}: {err}")

        # --- 表格 ---
        print()
        header = f"  {'depth':>5}{'limit':>7}{'nodes':>8}{'total':>8}{'trunc':>7}{'trip p50':>11}{'trip p95':>11}{'engine':>9}"
        print(header)
        print("  " + "-" * (len(header) - 2))
        for c in cells:
            s = c["stats"]
            sh = c["shape"]
            if c["error"]:
                print(f"  {c['depth']:>5}{c['limit']:>7}   [失败] {c['error'][:60]}")
                continue
            nodes = sh.get("nodes")
            total = sh.get("total_matched")
            trunc = sh.get("truncated")
            eng = s.get("engine_ms")
            print(
                f"  {c['depth']:>5}{c['limit']:>7}"
                f"{'-' if nodes is None else nodes:>8}"
                f"{'-' if total is None else total:>8}"
                f"{'-' if trunc is None else str(trunc):>7}"
                f"{common.ms(s['p50_us']):>11}"
                f"{common.ms(s['p95_us']):>11}"
                f"{'-' if eng is None else f'{eng:.0f}':>9}"
            )
        print("\n  （trip 单位 ms，含网络+排队+引擎；engine 是引擎自报的整数 ms，分辨率 1 ms）")
        print("  （engine 全是 0 不代表免费：自报值是整数毫秒，<1 ms 一律显示 0——"
              "这正是'引擎内很便宜、慢在等帧'的证据）")

        # 帧地板：同一套推理见 bench_rtt.py 的 probe_frame 注释。
        # scene.tree.get 的 trip 同样是"每帧排空一次"的下限约束，
        # 不比出帧间隔，就无法判断 p50 里哪部分是实现开销。
        frame = probe_frame(rpc, args.timeout_ms)
        if frame:
            floor = frame["frame_interval_ms"]
            print(f"\n  [帧地板] 引擎 fps = {frame['fps']}  → 帧间隔 {floor} ms"
                  f"（任何一次往返至少要等一帧）")
            ratios = [c["stats"]["p50_us"] / 1000.0 / floor
                      for c in cells if not c["error"] and c["stats"].get("count")]
            if ratios:
                print(f"           各格 trip p50 / 帧间隔 = "
                      f"{min(ratios):.2f} ~ {max(ratios):.2f} 倍")

        # --- 预算判定：只有 depth<=1 那条有预算 ---
        bad = []
        for c in cells:
            if c["error"] or c["depth"] > BUDGET_DEPTH_MAX:
                continue
            s = c["stats"]
            if not s.get("count"):
                continue
            if s["p50_us"] / 1000.0 > BUDGET_P50_MS:
                bad.append(f"depth={c['depth']} limit={c['limit']} p50 "
                           f"{common.ms(s['p50_us'])} ms > {BUDGET_P50_MS:.0f} ms")
            if s["p99_us"] / 1000.0 > BUDGET_P99_MS:
                bad.append(f"depth={c['depth']} limit={c['limit']} p99 "
                           f"{common.ms(s['p99_us'])} ms > {BUDGET_P99_MS:.0f} ms")

        print()
        floor_bound = bool(frame) and (frame["frame_interval_ms"] >= BUDGET_P50_MS)
        if bad:
            print("  [超标] docs/08 的 scene.tree.get（1000 节点，depth=1）预算未达成：")
            for b in bad:
                print(f"    - {b}")
            if floor_bound:
                print(f"  原因是结构性的：帧间隔 {frame['frame_interval_ms']} ms 已经大于 "
                      f"{BUDGET_P50_MS:.0f} ms 预算，trip 永远达不到该预算。")
                print("  这条预算的前提是'不做帧等待'（事件驱动或批量）；当前实现每帧轮询一次。")
        else:
            print(f"  [达标] depth≤{BUDGET_DEPTH_MAX} 各格均在预算内"
                  f"（p50 ≤ {BUDGET_P50_MS:.0f} ms，p99 ≤ {BUDGET_P99_MS:.0f} ms）")

        if failures:
            print(f"\n  [WARN] {len(failures)} 格失败（多为场景没打开，见下）：")
            for f in failures[:5]:
                print(f"    {f}")
            if any("precondition" in f or "-32011" in f for f in failures):
                common.die([
                    "",
                    "看起来引擎里没有打开的场景。headless 编辑器启动时不会自动打开场景，二选一：",
                    "  1) 起引擎时把场景当位置参数传（benchmarks/run.py 就是这么做的）：",
                    "     <引擎> --headless --editor --path <夹具目录> <夹具目录>\\stress.tscn",
                    "  2) 让引擎带 --agent-write 启动，然后本脚本加 --open-scene res://stress.tscn",
                ])

        result = {
            "kind": "tree",
            "generated_at": common.now_iso(),
            "machine": common.machine_info(),
            "build_params": common.build_params(),
            "git_commit": common.git_commit(),
            "engine_version": common.recorded_engine_version(
                common.find_engine_exe(args.exe) if args.exe else None),
            "target": {"host": args.host, "port": args.port, "tool": TOOL},
            "repeat": args.repeat,
            "depths": depths,
            "limits": limits,
            "frame": frame,
            "budget": {
                "depth_max": BUDGET_DEPTH_MAX,
                "p50_ms": BUDGET_P50_MS,
                "p99_ms": BUDGET_P99_MS,
                "violations": bad,
                "floor_bound": floor_bound,
            },
            "cells": cells,
            "handshake": hello_info,
            "visible_tools": names,
        }
        out = common.write_json(common.Path(args.json), result)
        print(f"\n  结果已写入 {out}")
        return 1 if (bad and args.strict) else 0
    finally:
        try:
            ws.close()
        except Exception:  # noqa: BLE001
            pass


if __name__ == "__main__":
    sys.exit(common.run(main))