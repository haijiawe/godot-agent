"""b1_idle.py — 空闲时 agent 每帧占主线程多少（docs/08 的 `idle_frame_us`）。

为什么用 `engine.stats.agent.metrics.frame_budget`：
`Dispatcher` 每帧都会给"本帧工具预算用量"采一次样，**空转帧也采**
（`dispatcher.cpp` 的 `frame_budget_used_us_.observe(used)`）。这正是
docs/08 要的"空闲时每帧额外开销"的引擎内自报值，不需要再改引擎打点。

口径与限制（必须一起读）：

1. `frame_budget` 在引擎里是累计直方图。本脚本热身之后先调一次
   `engine.stats(reset=true)` 把它清零；dispatcher 会同时丢掉 **reset 调用
   自己那一帧**（那一帧的 used 含测量工具的执行耗时，实测约 159 µs），
   然后空闲一段时间、只读终值。这样 p50/p95/p99/max **只覆盖空闲窗口**，
   不会混进引擎启动/首次扫描的残余帧，也不会把测量工具自己算成最坏帧。
   老构建没有 reset 参数时直接判环境没准备好（exit 2），不拿累计值冒充
   窗口值。
2. 它包含 dispatcher 每帧的排空与超时扫描，不只"一个原子标志检查"；
   这是**上界**，不是最小实现成本。
3. 不启动引擎时连已在跑的那个；`--start` 才会自己起（用 examples/demo-project）。

用法：
    python benchmarks/b1_idle.py --port 4141 --seconds 3
    python benchmarks/b1_idle.py --start --exe <console.exe> --seconds 3 --check
    python benchmarks/b1_idle.py --port 4141 --json .work/b1_idle.json

退出码：0 报告 / 1 超预算（仅 --check） / 2 环境没准备好。
"""

from __future__ import annotations

import argparse
import json
import sys
import time
from pathlib import Path

for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass

import common

BUDGET_P50_US = 20.0
BUDGET_P95_US = 50.0
BUDGET_MAX_US = 100.0


def _stats_agent(rpc, timeout_ms: int, reset: bool = False) -> dict:
    """调 engine.stats，只取 agent 段。失败返回 {}。"""
    args = {"include": ["agent"]}
    if reset:
        args["reset"] = True
    try:
        env = rpc.call("tools.call", {
            "name": "engine.stats",
            "args": args,
            "timeout_ms": timeout_ms,
        }, timeout_ms)
    except Exception as e:  # noqa: BLE001
        print(f"  engine.stats 失败：{type(e).__name__}: {e}", file=sys.stderr)
        return {}
    if not isinstance(env, dict) or not env.get("ok"):
        print(f"  engine.stats 回包不是 ok：{env!r}"[:400], file=sys.stderr)
        return {}
    result = env.get("result") or {}
    if reset and not result.get("reset"):
        common.die(["这个构建的 engine.stats 不支持 reset=true（或没有 AgentHost）。",
                    "  延迟直方图无法清零，累计 max 会把启动帧算进来；不拿它冒充空闲窗口。"])
    agent = result.get("agent") or {}
    return agent if isinstance(agent, dict) else {}


def _hist(agent: dict, key: str) -> dict:
    metrics = agent.get("metrics") or {}
    h = metrics.get(key) if isinstance(metrics, dict) else None
    return h if isinstance(h, dict) else {}


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="空闲每帧 agent 开销")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=4141)
    ap.add_argument("--seconds", type=float, default=3.0, help="空闲观察时长")
    ap.add_argument("--warmup", type=float, default=2.0, help="采样前先空转多久")
    ap.add_argument("--start", action="store_true", help="自己起引擎（否则连已在跑的）")
    ap.add_argument("--exe", default=None, help="--start 时的引擎可执行文件")
    ap.add_argument("--project", default="examples/demo-project")
    ap.add_argument("--json", default=None, help="把结果写到这个路径（默认不写）")
    ap.add_argument("--check", action="store_true", help="超 docs/08 预算时 exit 1")
    args = ap.parse_args(argv)

    state = None
    if args.start:
        exe = common.require_engine_exe(args.exe, "b1_idle --start")
        project = (common.REPO / args.project).resolve()
        state = common.start_engine(exe, project, port=args.port, write=False)

    try:
        _ws, rpc, _wc = common.connect(args.host, args.port)
        info = common.hello(rpc)
        caps = info.get("capabilities") or []
        if "engine.read" not in caps:
            common.die(["本次会话没有 engine.read，读不到 engine.stats。",
                        "  用默认 hello（不传 requested_capabilities）或启动时加写档。"])
        print(f"  已握手：{len(caps)} 个能力位，{info.get('tool_count', '?')} 个工具")

        print(f"  热身 {args.warmup:.1f}s（避开编辑器首次扫描）…")
        time.sleep(max(0.0, args.warmup))

        # 清零必须在热身之后：启动帧、首次扫描、布局都在热身里跑完，
        # 清零之后采到的 max 才代表"空闲时最坏的一帧"，而不是"启动时最坏的一帧"。
        print("  清零 dispatch 延迟直方图，只保留本次空闲窗口…")
        _stats_agent(rpc, 30000, reset=True)

        # reset 调用的那一帧已被 dispatcher 主动丢弃（否则它的工具耗时会被
        # 记成 max）。这里不再先读一次基线：那一次读同样会占一帧，等于往
        # "空闲窗口"里塞一次测量开销。samples 从 0 起算即可。
        t0 = time.monotonic()
        time.sleep(max(0.1, args.seconds))
        wall = time.monotonic() - t0
        second = _stats_agent(rpc, 30000)
        if not second:
            common.die(["engine.stats 没有 agent 段。"])

        fb1 = _hist(second, "frame_budget")
        frames = int(fb1.get("samples") or fb1.get("count") or 0)
        fps = frames / wall if wall > 0 else 0.0

        p50 = float(fb1.get("p50_us") or 0)
        p95 = float(fb1.get("p95_us") or 0)
        p99 = float(fb1.get("p99_us") or 0)
        mx = float(fb1.get("max_us") or 0)

        print(f"\n=== 空闲 {wall:.2f}s：{frames} 帧（{fps:.1f} fps）===")
        print(f"  每帧 agent 占用（清零后窗口）：p50 {p50:.0f} µs / p95 {p95:.0f} µs / "
              f"p99 {p99:.0f} µs / max {mx:.0f} µs")
        print(f"  docs/08 预算：p50 ≤ {BUDGET_P50_US:.0f} / p95 ≤ {BUDGET_P95_US:.0f} / "
              f"max ≤ {BUDGET_MAX_US:.0f} µs")
        print("  口径：含 dispatcher 每帧排空与超时扫描，是上界；直方图已在热身之后清零，"
              "p50/p99/max 只覆盖本次窗口。")

        over = []
        if p50 > BUDGET_P50_US:
            over.append(f"p50 {p50:.0f} > {BUDGET_P50_US:.0f}")
        if p95 > BUDGET_P95_US:
            over.append(f"p95 {p95:.0f} > {BUDGET_P95_US:.0f}")
        if mx > BUDGET_MAX_US:
            over.append(f"max {mx:.0f} > {BUDGET_MAX_US:.0f}")
        if over:
            print("  ✗ 超预算：" + "；".join(over))
        else:
            print("  ✓ 在预算内")

        doc = {
            "suite": "idle",
            "host": args.host,
            "port": args.port,
            "seconds": round(wall, 3),
            "frames": frames,
            "fps": round(fps, 2),
            "frame_budget_us": {"p50": p50, "p95": p95, "p99": p99, "max": mx},
            "budget_us": {"p50": BUDGET_P50_US, "p95": BUDGET_P95_US, "max": BUDGET_MAX_US},
            "over_budget": over,
            "machine": common.machine_info(),
            "engine": common.recorded_engine_version(args.exe),
        }
        out = Path(args.json) if args.json else (common.RESULT_DIR / "b1_idle.json")
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(json.dumps(doc, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        print(f"  结果写入 {out}")
        return 1 if (over and args.check) else 0
    finally:
        if state is not None:
            common.stop_engine(state, args.port)


if __name__ == "__main__":
    raise SystemExit(main())
