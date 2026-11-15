"""bench_rtt.py — 量一次"空调用"的端到端往返时延（docs/08 的 `trip_us`）。

为什么量 `agent.stats` 而不是某个业务工具：
往返时延要单独看，就必须把"引擎里干了多少活"压到接近零。`agent.stats` 只读几个
计数器、不碰场景树、不分发工具，是目前最省的方法。它是**测量用的探针**，
不是"用户会调的工具"。

这个数字包含三段（这三段合起来是客户端唯一能看见的一个数）：
    客户端序列化 → socket 往返 → 服务端排队 → 引擎内执行（≈µs）→ 反序列化
所以它**不能**告诉你"引擎内花了多少"；那一段由 bench_tree 的 `ms` 字段给
（`tools.call` 的响应里带引擎自报的执行毫秒数）。两者的差就是网络+排队。

用法：
    python bench_rtt.py                      # 默认 200 样本，20 热身
    python bench_rtt.py --samples 500 --host 127.0.0.1 --port 4141
    python bench_rtt.py --strict              # 超预算就 exit 1

引擎没起来时 exit 2（不是 1）：没量到东西 ≠ 量到了坏结果。
"""

from __future__ import annotations

import argparse
import statistics
import sys
import time

import common

#: docs/08 预算表里 `trip_us` 那一行：p50 ≤ 3 ms，p99 ≤ 10 ms，上限 30 ms。
BUDGET_P50_MS = 3.0
BUDGET_P99_MS = 10.0
BUDGET_MAX_MS = 30.0


def measure(rpc, method: str, samples: int, warmup: int, timeout_ms: int):
    """返回 (有效样本µs列表, 异常列表)。热身样本不计入有效样本。"""
    us = []
    errors = []

    for i in range(warmup):
        try:
            rpc.call(method, None, timeout_ms)
        except Exception as e:  # noqa: BLE001  热身失败不算致命，但记下来
            errors.append(f"warmup[{i}] {type(e).__name__}: {e}")

    started = time.monotonic()
    for i in range(samples):
        t0 = time.perf_counter_ns()
        try:
            rpc.call(method, None, timeout_ms)
        except Exception as e:  # noqa: BLE001  单次失败记一笔，不中断整轮
            errors.append(f"sample[{i}] {type(e).__name__}: {e}")
            continue
        us.append((time.perf_counter_ns() - t0) / 1000.0)
    wall = time.monotonic() - started

    if samples:
        print(f"  采集完成：{len(us)} 有效 / {len(errors)} 异常，用时 {wall:.2f} s")
    return us, errors


# ---------------------------------------------------------------------------
# 帧地板探针：解释"为什么 p50 是这个数"
#
# agenthost 的收发挂在 `SceneTree::process_frame` 上（agent_runtime.cpp:178-179
# 连接、:191 每帧排空队列），所以**一次往返最少要等一个主循环帧**：
#     trip_us 下限 = 1 / fps
# 这个下限不是实现慢，是"轮询式传输"的结构性代价。不把它测出来，
# 6.9 ms 的 p50 会被误读成"序列化太慢"。
# ---------------------------------------------------------------------------


def probe_frame(rpc, timeout_ms: int, samples: int = 7, gap_s: float = 0.12) -> dict:
    """读引擎自报的 fps，换算出往返的帧地板（ms）。拿不到返回 {}。

    为什么要连采多次取最快的一帧：
    刚连上时编辑器往往还在做首次扫描/布局，那几秒 fps 会掉到几十（实测 28 fps，
    单帧 process_time 上百毫秒）。拿这个瞬态值当"帧地板"，会算出
    "往返比一帧还快"的自相矛盾结论。地板是**稳态**属性，所以取观测期内
    最小帧间隔（= 最大 fps）作为地板，同时把波动范围记下来备查。
    """
    readings = []
    process_ms = []
    for i in range(max(1, samples)):
        try:
            r = rpc.call("tools.call", {"name": "engine.stats", "args": {"include": ["frame"]}}, timeout_ms)
            inner = (r or {}).get("result") or {}
            frame = inner.get("frame") or {}
            fps = frame.get("fps")
            pt = frame.get("process_time_s")
            if fps and float(fps) > 0:
                readings.append(float(fps))
            if pt is not None:
                process_ms.append(float(pt) * 1000.0)
        except Exception as e:  # noqa: BLE001  探针失败不该让基准失败
            print(f"  [WARN] 帧率探针第 {i} 次失败：{type(e).__name__}: {e}")
        if i + 1 < samples:
            time.sleep(gap_s)

    if not readings:
        return {}
    best = max(readings)   # 最小帧间隔 → 帧地板
    worst = min(readings)
    return {
        "fps": round(best, 3),
        "frame_interval_ms": round(1000.0 / best, 3),
        "fps_min": round(worst, 3),
        "frame_interval_ms_worst": round(1000.0 / worst, 3),
        "fps_samples": [round(x, 1) for x in readings],
        "process_time_ms": round(sum(process_ms) / len(process_ms), 3) if process_ms else None,
    }


def probe_batch(rpc, method: str, size: int, timeout_ms: int) -> dict:
    """把 size 条调用打成一个 batch，一次往返。用来量"摊薄到每条"的真实分发成本。

    顺序调用每条等一帧；批量调用整批只等一帧。所以
        per_call_ms ≈ 引擎内分发 + 序列化
    这个数才是"实现本身有多快"，与帧地板无关。
    """
    if size < 2:
        return {}
    try:
        calls = [(method, None) for _ in range(size)]
        t0 = time.perf_counter_ns()
        rpc.batch(calls, timeout_ms)
        total_us = (time.perf_counter_ns() - t0) / 1000.0
        return {
            "size": size,
            "total_ms": round(total_us / 1000.0, 3),
            "per_call_ms": round(total_us / 1000.0 / size, 4),
        }
    except Exception as e:  # noqa: BLE001
        print(f"  [WARN] 批量摊薄探针失败：{type(e).__name__}: {e}")
        return {}


def print_table(stats: dict) -> None:
    if not stats.get("count"):
        print("  （没有有效样本）")
        return
    print()
    print(f"  {'指标':<10}{'ms':>10}{'预算':>12}")
    print(f"  {'-' * 10}{'-' * 10}{'-' * 12}")
    rows = [
        ("p50", stats["p50_us"], f"≤ {BUDGET_P50_MS:.0f}"),
        ("p95", stats["p95_us"], "（门槛用）"),
        ("p99", stats["p99_us"], f"≤ {BUDGET_P99_MS:.0f}"),
        ("max", stats["max_us"], f"≤ {BUDGET_MAX_MS:.0f}"),
        ("mean", stats["mean_us"], ""),
        ("min", stats["min_us"], ""),
    ]
    for name, value, budget in rows:
        print(f"  {name:<10}{common.ms(value):>10}{budget:>12}")


def budget_verdict(stats: dict) -> list[str]:
    """返回违反预算的条目（空列表 = 全过）。"""
    bad = []
    if not stats.get("count"):
        return ["没有有效样本，无法判定"]
    if stats["p50_us"] / 1000.0 > BUDGET_P50_MS:
        bad.append(f"p50 {common.ms(stats['p50_us'])} ms > {BUDGET_P50_MS:.0f} ms")
    if stats["p99_us"] / 1000.0 > BUDGET_P99_MS:
        bad.append(f"p99 {common.ms(stats['p99_us'])} ms > {BUDGET_P99_MS:.0f} ms")
    if stats["max_us"] / 1000.0 > BUDGET_MAX_MS:
        bad.append(f"max {common.ms(stats['max_us'])} ms > {BUDGET_MAX_MS:.0f} ms")
    return bad


def main() -> int:
    p = argparse.ArgumentParser(description="量 agent.stats 的端到端往返时延")
    p.add_argument("--host", default="127.0.0.1")
    p.add_argument("--port", type=int, default=4141)
    p.add_argument("--samples", type=int, default=200, help="有效样本数（默认 200，docs/08 反模式第 3 条）")
    p.add_argument("--warmup", type=int, default=20, help="热身样本数，不计入统计（默认 20）")
    p.add_argument("--method", default="agent.stats", help="被测量的方法（默认 agent.stats）")
    p.add_argument("--batch-size", type=int, default=50, help="批量摊薄探针的批大小（0 = 关掉）")
    p.add_argument("--timeout-ms", type=int, default=30000, help="单次调用超时")
    p.add_argument("--json", default=str(common.RESULT_DIR / "rtt.json"), help="结果 JSON（默认 .work/rtt.json）")
    p.add_argument("--exe", help="引擎可执行文件，只用于记录版本号（连已在跑的服务器时不用给）")
    p.add_argument("--strict", action="store_true", help="超预算时 exit 1（默认只报告不失败）")
    p.add_argument("--debug", action="store_true", help="出错时打印完整栈")
    args = p.parse_args()

    if args.samples < 1:
        common.die(["--samples 必须 ≥ 1"])
    if args.warmup < 0:
        common.die(["--warmup 不能是负数"])

    ws, rpc, _ws_client = common.connect(args.host, args.port)

    hello_info = {}
    try:
        hello_info = common.hello(rpc)
        common.banner("握手结果")
        for k in ("protocol_version", "session_id", "capabilities", "engine"):
            if k in hello_info:
                print(f"  {k} = {hello_info[k]}")
        if not hello_info:
            print(f"  {hello_info!r}")

        common.banner(f"预热 {args.warmup} 次（不计入统计）")
        us, errors = measure(rpc, args.method, args.samples, args.warmup, args.timeout_ms)

        stats = common.summarize(us)
        common.banner("往返时延")
        print(f"  方法：{args.method}    样本：{stats.get('count', 0)}    异常：{len(errors)}")
        print_table(stats)

        # 这个 p50 是"帧地板 + 实现开销"的合成值。把地板测出来，才知道离地板还有多少余量。
        frame = probe_frame(rpc, args.timeout_ms)
        batch = probe_batch(rpc, args.method, args.batch_size, args.timeout_ms) if args.batch_size >= 2 else {}

        if frame:
            common.banner("帧地板（这份传输的结构性下限）")
            print(f"  引擎 fps = {frame['fps']}（连采 {len(frame.get('fps_samples') or [])} 次，"
                  f"最低 {frame.get('fps_min')}）→ 稳态帧间隔 {frame['frame_interval_ms']} ms")
            if frame.get("frame_interval_ms_worst"):
                print(f"  波动范围：{frame['frame_interval_ms']} ~ "
                      f"{frame['frame_interval_ms_worst']} ms（刚启动/首次扫描时会明显变慢）")
            print(f"  引擎每帧 process_time 均值 = {frame.get('process_time_ms')} ms")
            floor = frame["frame_interval_ms"]
            p50 = stats["p50_us"] / 1000.0
            print(f"  本次 trip p50 = {p50:.3f} ms = 稳态帧间隔的 {p50 / floor:.2f} 倍")
            if batch:
                print(f"  批量 {batch['size']} 条一次往返：总 {batch['total_ms']} ms，"
                      f"摊薄到每条 {batch['per_call_ms']} ms")
                print(f"    → 除帧等待外，每条调用的真实成本约 {batch['per_call_ms']} ms")
            if p50 / floor <= 1.6:
                print("  [说明] p50 已贴住帧地板：再优化序列化也快不了，"
                      "要更快只能改传输（事件驱动/批量）。")
            else:
                print(f"  [说明] p50 是帧地板的 {p50 / floor:.1f} 倍，"
                      f"多出来的 {(p50 - floor):.3f} ms 才是实现开销/排队，值得查。")

        bad = budget_verdict(stats)
        print()
        floor_bound = bool(frame) and stats.get("count") and (
            frame["frame_interval_ms"] >= BUDGET_P50_MS)
        if bad:
            print("  [超标] docs/08 trip_us 预算未达成：")
            for b in bad:
                print(f"    - {b}")
            if floor_bound:
                print("  原因已定位：轮询式传输（每帧排空一次）→ 一次往返至少 1 帧，")
                print(f"  稳态帧间隔 {frame['frame_interval_ms']} ms 本身已超过 {BUDGET_P50_MS:.0f} ms 预算，"
                      "该预算在这套传输下不可达。")
                print("  这不是实现退化，是传输模型的上限；见 docs/08『减少往返』三手段。")
            else:
                print("  帧地板没超过预算，说明是真实的实现/排队开销，按 docs/08 排查。")
        else:
            print("  [达标] docs/08 trip_us 预算（p50 ≤ 3 ms，p99 ≤ 10 ms，max ≤ 30 ms）")

        # 引擎自报的"每帧工具预算用量"——不是本次调用的耗时，别混用。
        engine_self = {}
        try:
            tail = rpc.call(args.method, None, args.timeout_ms)
            if isinstance(tail, dict):
                engine_self = {
                    "requests": tail.get("requests"),
                    "errors": tail.get("errors"),
                    "latency_us": tail.get("latency"),
                }
        except Exception as e:  # noqa: BLE001
            print(f"  [WARN] 取引擎自报统计失败：{type(e).__name__}: {e}")

        if engine_self.get("latency_us"):
            lat = engine_self["latency_us"]
            print(f"\n  引擎自报（上次快照）requests={engine_self.get('requests')} "
                  f"errors={engine_self.get('errors')}")
            print(f"    每帧预算用量 p50={lat.get('p50_us')} µs  p99={lat.get('p99_us')} µs  "
                  f"max={lat.get('max_us')} µs  count={lat.get('count')}")

        if errors:
            print(f"\n  异常明细（最多 10 条，共 {len(errors)}）：")
            for e in errors[:10]:
                print(f"    {e}")

        result = {
            "kind": "rtt",
            "generated_at": common.now_iso(),
            "machine": common.machine_info(),
            "build_params": common.build_params(),
            "git_commit": common.git_commit(),
            "engine_version": common.recorded_engine_version(common.find_engine_exe(args.exe) if args.exe else None),
            "target": {"host": args.host, "port": args.port, "method": args.method},
            "samples_requested": args.samples,
            "warmup": args.warmup,
            "stats": stats,
            "frame": frame,
            "batch": batch,
            "errors": {"count": len(errors), "samples": errors[:50]},
            "budget": {
                "p50_ms": BUDGET_P50_MS,
                "p99_ms": BUDGET_P99_MS,
                "max_ms": BUDGET_MAX_MS,
                "violations": bad,
                "floor_bound": floor_bound,
            },
            "engine_self_reported": engine_self,
            "handshake": hello_info,
        }
        out = common.write_json(common.Path(args.json), result)
        print(f"\n  结果已写入 {out}")
        return 1 if (bad and args.strict) else 0
    finally:
        try:
            ws.close()
        except Exception:  # noqa: BLE001  关不上不值得再报错
            pass


if __name__ == "__main__":
    sys.exit(common.run(main))