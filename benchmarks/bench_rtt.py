"""bench_rtt.py — 量一次"空调用"的端到端往返时延（docs/08 的 `trip_us`）。

为什么量 `agent.stats` 而不是某个业务工具：
往返时延要单独看，就必须把"引擎里干了多少活"压到接近零。`agent.stats` 只读几个
计数器、不碰场景树、不分发工具，是目前最省的方法。它是**测量用的探针**，
不是"用户会调的工具"。

这个数字包含三段（这三段合起来是客户端唯一能看见的一个数）：
    客户端序列化 → socket 往返 → 服务端排队 → 引擎内执行（≈µs）→ 反序列化
所以它**不能**告诉你"引擎内花了多少"；那一段由 bench_tree 的 `ms` 字段给
（`tools.call` 的响应里带引擎自报的执行毫秒数），以及 `agent.stats` 里
"每帧工具预算用量"的直方图。三者的差就是网络+排队。

用法（单一轮次，连已在跑的引擎）：
    python bench_rtt.py                      # 默认 300 样本，30 热身
    python bench_rtt.py --samples 500 --host 127.0.0.1 --port 4141
    python bench_rtt.py --strict             # 超预算就 exit 1

用法（自己起引擎，可以给定额外启动参数）：
    python bench_rtt.py --start --engine-args "--agent-no-io-thread"
    python bench_rtt.py --start --io-thread on --json .work/rtt_on.json

用法（A/B 对照：同一个 exe，`--agent-no-io-thread` / `--agent-io-thread` 各跑一轮。
引擎自 2026-11-16 起默认开 IO 线程，所以两档都显式传参，不靠"加不加"区分）：
    python bench_rtt.py --start --io-thread both
    python bench_rtt.py --compare .work/rtt_off.json .work/rtt_on.json

引擎没起来时 exit 2（不是 1）：没量到东西 ≠ 量到了坏结果。
"""

from __future__ import annotations

import argparse
import sys

# Windows 控制台默认代码页 936(GBK)，打印 ⊇ / «» / µ 这类字符会抛
# UnicodeEncodeError 并让脚本以 1 退出——看起来像"测试失败"，其实是编码问题。
# 强制把标准输出/错误切到 UTF-8：测试结果不该取决于控制台设置。
for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass

import time
from pathlib import Path

import common

#: docs/08 预算表里 `trip_us` 那一行：p50 ≤ 3 ms，p99 ≤ 10 ms，上限 30 ms。
#: M4 的验收线就是这里的 p50 ≤ 3 ms。
BUDGET_P50_MS = 3.0
BUDGET_P99_MS = 10.0
BUDGET_MAX_MS = 30.0

#: A/B 两轮差异小于这个比例，判定为"落在噪声内"——此时不能宣称参数有效果。
NOISE_RATIO = 0.05

#: 打开 / 关闭 IO 线程的启动参数。
#:
#: 2026-11-16 起引擎默认就开 IO 线程（A/B 实测 p50 6.977 -> 1.993 ms），
#: 所以 "off" 这一档**必须显式传 `--agent-no-io-thread`**。这里曾经用
#: "off = 不加参数"来表达关闭，翻默认值之后那样写会让两档都跑在 IO 线程上，
#: 对照表看起来仍然有差别（其实是噪声），结论就完全错了。
IO_THREAD_FLAG = "--agent-io-thread"
NO_IO_THREAD_FLAG = "--agent-no-io-thread"


def measure(rpc, method: str, samples: int, warmup: int, timeout_ms: int):
    """返回 (有效样本µs列表, 异常列表)。热身样本不计入有效样本。

    **不过滤慢样本**：一次调用慢就是慢，把它剔掉等于把长尾优化掉，
    p99 就永远好看。异常（抛错）与慢样本是两件事：前者记为异常，后者计入分位数。
    """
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


def probe_io_thread(rpc, timeout_ms: int):
    """问引擎：IO 线程到底起没起？

    这是"变体是否真的生效"的唯一权威证据。`--agent-io-thread` 被引擎认出、
    且线程创建成功，`engine.stats` 的 `agent.io.io_thread` 才会是 True。

    不靠日志关键字判断：引擎默认不回显启动参数，日志里没有该参数既可能是
    "不认识"，也可能只是"没打印"——那是两种完全不同的结论，不能用同一个
    信号去猜。要么拿到引擎自报的真值，要么老实说 None。
    """
    try:
        res = rpc.call("tools.call", {"name": "engine.stats", "args": {}}, timeout_ms)
    except Exception:  # noqa: BLE001
        return None
    if not isinstance(res, dict):
        return None
    # tools.call 的响应有两层：{"ok":true,"result":{...},"ms":N}。
    inner = res.get("result") if isinstance(res.get("result"), dict) else res
    agent = inner.get("agent") if isinstance(inner.get("agent"), dict) else None
    if not agent:
        return None
    io = agent.get("io") if isinstance(agent.get("io"), dict) else None
    if not isinstance(io, dict):
        return None
    value = io.get("io_thread")
    return bool(value) if isinstance(value, bool) else None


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


# ---------------------------------------------------------------------------
# 一轮测量（自己起引擎 或 连已有引擎）
# ---------------------------------------------------------------------------


def run_round(args, variant: str) -> dict:
    """跑一轮 rtt 并返回结果字典。variant ∈ {"off", "on", ""}。

    variant == "on" 时追加 `--agent-io-thread`（只有 --start 才有意义：
    要改启动参数就必须自己起引擎）。
    """
    extra = list(args.engine_args_list)
    # 两档都显式传参：引擎默认开，靠"加不加"区分会让 off 档也跑在 IO 线程上。
    if variant == "on":
        extra.append(IO_THREAD_FLAG)
    elif variant == "off":
        extra.append(NO_IO_THREAD_FLAG)

    engine = None
    result = {}
    ws = None
    try:
        if args.start:
            exe = common.require_engine_exe(args.exe, "起引擎")
            ver = common.engine_version(exe)
            common.banner(f"本轮配置：io-thread={variant or 'off'}"
                          + (f"，额外参数 {extra}" if extra else ""))
            print(f"  引擎：{exe}")
            print(f"  版本：{ver}")
            common.WORK.mkdir(parents=True, exist_ok=True)
            project = Path(args.project) if args.project else common.WORK
            engine = common.start_engine(
                exe, project, None, args.port,
                host=args.host, extra_args=extra, write=args.write,
                boot_timeout=args.boot_timeout,
            )
            exe_hint = exe
            os_ver = ver
        else:
            exe_hint = common.find_engine_exe(args.exe)
            os_ver = common.recorded_engine_version(exe_hint)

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

            log_mentions = None
            if engine is not None:
                log_mentions = common.log_contains(engine["log_path"], IO_THREAD_FLAG)

            # 变体是否真的生效：只信引擎自报，不信日志关键字。
            io_thread_reported = probe_io_thread(rpc, args.timeout_ms)
            if io_thread_reported is not None:
                print(f"\n  引擎自报 IO 线程：{'已启用' if io_thread_reported else '未启用'}"
                      f"（engine.stats → agent.io.io_thread）")
            if variant == "on" and io_thread_reported is False:
                print("  [WARN] 这一轮传了 --agent-io-thread，但引擎自报 IO 线程未启用 ——"
                      " 线程创建失败或参数未被识别，本轮的 B 不能当作'开了 IO 线程'。")

            result = {
                "kind": "rtt",
                "generated_at": common.now_iso(),
                "machine": common.machine_info(),
                "build_params": common.build_params(),
                "git_commit": common.git_commit(),
                "engine_version": os_ver if args.start else common.recorded_engine_version(exe_hint),
                "engine_binary": common.engine_identity(
                    (engine or {}).get("exe") or exe_hint),
                "target": {"host": args.host, "port": args.port, "method": args.method},
                "variant": variant or "off",
                "engine_args": extra,
                "engine_log_mentioned_extra_args": log_mentions,
                "engine_io_thread": io_thread_reported,
                "samples_requested": args.samples,
                "warmup": args.warmup,
                "stats": stats,
                "samples_us": [round(x, 1) for x in us],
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
        finally:
            if ws is not None:
                try:
                    ws.close()
                except Exception:  # noqa: BLE001  关不上不值得再报错
                    pass
    finally:
        if engine is not None:
            clean = common.stop_engine(engine, args.port)
            if not clean:
                print("\n[FAIL] 收尸没干净：下一轮会连到旧进程 / scons 会报『拒绝访问』。")
            try:
                engine["log_path"].unlink()
            except OSError:
                pass

    return result


# ---------------------------------------------------------------------------
# A/B 对照表
# ---------------------------------------------------------------------------


def _stat_ms(doc: dict, key: str):
    s = doc.get("stats") or {}
    v = s.get(key)
    return None if v is None else v / 1000.0


def compare_files(path_a: Path, path_b: Path) -> int:
    """把两份 rtt JSON 并排印出来。A 是基线（改动前），B 是改动后。

    为什么比值定义为 A/B：时延是"越小越好"，A/B = 3.56 读作"B 比 A 快 3.56 倍"，
    正数越大越好，不会像"A-B"那样需要看符号才知道方向。
    """
    a = common.read_json(Path(path_a))
    b = common.read_json(Path(path_b))

    common.banner("A/B 对照")
    print(f"  A（{a.get('variant') or 'off'}）：{common.rel_to_root(path_a)}  {a.get('generated_at')}")
    print(f"  B（{b.get('variant') or 'on'}） ：{common.rel_to_root(path_b)}  {b.get('generated_at')}")

    sa, sb = a.get("stats") or {}, b.get("stats") or {}
    ea = (a.get("errors") or {}).get("count", 0)
    eb = (b.get("errors") or {}).get("count", 0)
    print(f"\n  样本：A {sa.get('count', 0)} 有效 / {ea} 异常"
          f"    B {sb.get('count', 0)} 有效 / {eb} 异常")
    print("  说明：全部样本都计入分位数，**没有过滤任何慢样本**；异常单独计数，不计入分位数。")

    # 环境不一致时数字不可比，先说清楚（不猜、不静默）。
    env_a = f"{a.get('engine_version')} | {a.get('build_params')}"
    env_b = f"{b.get('engine_version')} | {b.get('build_params')}"
    if env_a != env_b:
        print(f"  [WARN] 两轮环境不完全一致，数字不可直接比：\n    A: {env_a}\n    B: {env_b}")
    same_engine = a.get("engine_version") == b.get("engine_version")
    # 二进制指纹：比版本号强得多。同一个 "4.8.beta.custom_build.xxxx" 名字下
    # 可以有好几个不同的 exe（本地重编不改版本号），只比版本号会把它们当成同一个。
    bin_a = (a.get("engine_binary") or {}).get("sha256_16")
    bin_b = (b.get("engine_binary") or {}).get("sha256_16")
    if bin_a and bin_b:
        print(f"  引擎二进制：A {bin_a}    B {bin_b}" +
              ("    （相同）" if bin_a == bin_b else "    [FAIL] 不同！两轮测的不是同一个 exe"))
        if bin_a != bin_b:
            print("  [FAIL] 两轮二进制不同，差异里混进了构建差异 —— 这张表不能用来评判参数。")
            print("    重编之后必须用同一份 exe 把 A/B 重跑一遍，或把 A 的 exe 留一份副本再测 B。")
            return common.EXIT_ENV
    else:
        print("  [WARN] 有一轮没记录二进制指纹（旧版脚本录制的），无法证明测的是同一个 exe。")
    args_a, args_b = a.get("engine_args") or [], b.get("engine_args") or []
    print(f"  启动参数：A {args_a or '(无)'}    B {args_b or '(无)'}")

    # 变体生效证据：没有这一行，整张表都可能是在比"同一份配置跑两次"。
    io_a, io_b = a.get("engine_io_thread"), b.get("engine_io_thread")
    def _io_txt(v):
        return "未启用" if v is False else ("已启用" if v is True else "未上报")
    print(f"  引擎自报 IO 线程：A {_io_txt(io_a)}    B {_io_txt(io_b)}")
    invalid = []
    if io_a is True:
        invalid.append("A 这一轮引擎自报 IO 线程已启用 —— A 应当是关掉的对照组")
    if io_b is False:
        invalid.append("B 这一轮引擎自报 IO 线程未启用 —— 参数没生效（线程创建失败或未被识别）")
    if invalid:
        print("  [FAIL] 变体没生效，这张表不能用来宣称收益：")
        for reason in invalid:
            print(f"    - {reason}")
        return common.EXIT_ENV
    if io_a is None and io_b is None:
        print("  [WARN] 两份结果都没有引擎自报的 IO 线程状态（旧版脚本录制的）——"
              " 无法证明材料里两边真的跑在不同配置上，请用当前脚本重跑后再引用这张表。")

    print()
    header = f"  {'指标':<22}{'A':>12}{'B':>12}{'差值(B-A)':>14}{'比值(A/B)':>12}"
    print(header)
    print("  " + "-" * (len(header) - 2))

    rows = [
        ("p50 (ms)", _stat_ms(a, "p50_us"), _stat_ms(b, "p50_us"), "lower"),
        ("p95 (ms)", _stat_ms(a, "p95_us"), _stat_ms(b, "p95_us"), "lower"),
        ("p99 (ms)", _stat_ms(a, "p99_us"), _stat_ms(b, "p99_us"), "lower"),
        ("max (ms)", _stat_ms(a, "max_us"), _stat_ms(b, "max_us"), "lower"),
        ("min (ms)", _stat_ms(a, "min_us"), _stat_ms(b, "min_us"), "lower"),
        ("mean (ms)", _stat_ms(a, "mean_us"), _stat_ms(b, "mean_us"), "lower"),
    ]

    latency_a = ((a.get("engine_self_reported") or {}).get("latency_us") or {})
    latency_b = ((b.get("engine_self_reported") or {}).get("latency_us") or {})
    if latency_a or latency_b:
        rows += [
            ("引擎自报每帧 p50 (µs)",
             (latency_a.get("p50_us") or 0) / 1.0 if latency_a else None,
             (latency_b.get("p50_us") or 0) / 1.0 if latency_b else None,
             "lower"),
            ("引擎自报每帧 p99 (µs)",
             (latency_a.get("p99_us") or 0) / 1.0 if latency_a else None,
             (latency_b.get("p99_us") or 0) / 1.0 if latency_b else None,
             "lower"),
        ]

    batch_a = (a.get("batch") or {}).get("per_call_ms")
    batch_b = (b.get("batch") or {}).get("per_call_ms")
    if batch_a is not None or batch_b is not None:
        rows.append(("批量摊薄 (ms/条)", batch_a, batch_b, "lower"))

    for name, va, vb, _direction in rows:
        if va is None or vb is None:
            print(f"  {name:<22}{'-':>12}{'-':>12}{'-':>14}{'-':>12}")
            continue
        delta = vb - va
        ratio = (va / vb) if vb else float("inf")
        print(f"  {name:<22}{va:>12.3f}{vb:>12.3f}{delta:>+14.3f}{ratio:>11.2f}×")

    # ---- 判定 ----
    p50a, p50b = _stat_ms(a, "p50_us"), _stat_ms(b, "p50_us")
    print(f"\n  判定（M4 验收线：p50 ≤ {BUDGET_P50_MS:.0f} ms —— docs/08 §2.1 trip_us 预算）")
    if p50a is None or p50b is None:
        print("  [WARN] 缺 p50，无法判定。")
        return common.EXIT_ENV
    # A 是"改动前"的对照，它不达标是常态（否则就不需要这次改动了）；
    # 验收线只压在 B 身上，A 的值仅作参照，不参与退出码。
    print(f"    A（改动前，仅参照）：{p50a:.3f} ms → {'达成' if p50a <= BUDGET_P50_MS else '未达成'}")
    print(f"    B（改动后，验收对象）：{p50b:.3f} ms → {'达成' if p50b <= BUDGET_P50_MS else '未达成'}")
    rc = 0
    if p50b > BUDGET_P50_MS:
        rc = 1
        print(f"  [FAIL] B 未达到 M4 验收线（{p50b:.3f} ms > {BUDGET_P50_MS:.0f} ms）。")

    signed = ((p50b - p50a) / p50a) if p50a else 0.0
    noisy = abs(signed) < NOISE_RATIO
    if noisy:
        # 噪声内就别谈"收益/退化"：那是把抖动说成因果。
        print(f"  结论：两轮 p50 {p50a:.3f} → {p50b:.3f} ms（相对变化 {signed * 100:+.1f}%），在噪声内，判不出差异。")
    elif p50b < p50a:
        print(f"  收益：p50 从 {p50a:.3f} ms 降到 {p50b:.3f} ms（快 {p50a / p50b:.2f} 倍，"
              f"相对变化 {signed * 100:+.1f}%）")
    else:
        print(f"  退化：p50 从 {p50a:.3f} ms 升到 {p50b:.3f} ms（慢 {p50b / p50a:.2f} 倍，"
              f"相对变化 {signed * 100:+.1f}%）")
        rc = 1

    # 噪声判定：差异太小就不能宣称"参数有效果"，尤其是那个参数还没被实现的时候。
    if p50a and noisy:
        print(f"  [WARN] 两轮差异 < {NOISE_RATIO * 100:.0f}%，落在噪声内 —— 不能据此宣称参数有效果。")
        print("    如果你确认该参数已实现，请依次检查：")
        print("      1. 引擎是不是最新构建（exe 时间戳 / scons 增量有没有真的重编）")
        print(f"      2. 该参数有没有被引擎解析（引擎日志里搜 {IO_THREAD_FLAG}）")
        print(f"      3. 传参数的方式：--engine-args \"{IO_THREAD_FLAG}\" 或 --io-thread on；")
        print(f"         --engine-args \"{NO_IO_THREAD_FLAG}\" 或 --io-thread off")
        for tag, doc in (("A", a), ("B", b)):
            mentioned = doc.get("engine_log_mentioned_extra_args")
            if doc.get("engine_args") and mentioned is False:
                print(f"    {tag} 的引擎日志里**没有出现** {doc['engine_args']} —— "
                      "这个二进制很可能不认识该参数（未实现 / 旧构建），参数被静默忽略。")

    same_samples = sa.get("count") == sb.get("count")
    if not same_samples:
        print(f"  [WARN] 两轮有效样本数不同（{sa.get('count')} vs {sb.get('count')}），"
              "分位数可比性下降。")
    if not same_engine:
        print("  [WARN] 两轮引擎版本不同 —— 这不是 A/B，是换了个引擎在比。")
        rc = common.EXIT_ENV
    return rc


def _variant_paths(args) -> tuple[Path, Path]:
    base = Path(args.json)
    return (base.with_name(base.stem + "_off" + base.suffix),
            base.with_name(base.stem + "_on" + base.suffix))


def main() -> int:
    p = argparse.ArgumentParser(description="量 agent.stats 的端到端往返时延")
    p.add_argument("--host", default="127.0.0.1")
    p.add_argument("--port", type=int, default=4141)
    p.add_argument("--samples", type=int, default=300, help="有效样本数（默认 300，docs/08 反模式第 3 条）")
    p.add_argument("--warmup", type=int, default=30, help="热身样本数，不计入统计（默认 30）")
    p.add_argument("--method", default="agent.stats", help="被测量的方法（默认 agent.stats）")
    p.add_argument("--batch-size", type=int, default=50, help="批量摊薄探针的批大小（0 = 关掉）")
    p.add_argument("--timeout-ms", type=int, default=30000, help="单次调用超时")
    p.add_argument("--json", default=str(common.RESULT_DIR / "rtt.json"), help="结果 JSON（默认 .work/rtt.json）")
    p.add_argument("--exe", help="引擎可执行文件")

    # ---- 自己起引擎 ----
    p.add_argument("--start", action="store_true",
                   help="自己起引擎再测（改启动参数时必须用；收尸用 taskkill /T）")
    p.add_argument("--project", help="起引擎用的工程目录（默认 .work）")
    p.add_argument("--boot-timeout", type=float, default=90.0, help="等端口就绪的最长秒数")
    p.add_argument("--write", action="store_true", help="给引擎加 --agent-write")
    p.add_argument("--engine-args", default="",
                   help='追加给引擎的原始参数（空格分隔），例：--engine-args "--agent-io-thread"')
    p.add_argument("--io-thread", choices=["off", "on", "both"], default="off",
                   help=f"off = 不加 {IO_THREAD_FLAG}；on = 加上；both = 两轮各跑一次并出对照表")
    p.add_argument("--ab-rounds", type=int, default=1,
                   help="A/B 交替轮数（默认 1）。>1 时按 off,on,off,on… 交替采集并把同配置的样本池化，"
                        "用来消掉'第一轮赶上编辑器首次扫描'这种顺序偏差")

    # ---- 纯比对 ----
    p.add_argument("--compare", nargs=2, metavar=("A.json", "B.json"),
                   help="不比不跑，只把两份已有结果并排印出来（A 基线 → B 改动后）")

    p.add_argument("--strict", action="store_true", help="超预算时 exit 1（默认只报告不失败）")
    p.add_argument("--debug", action="store_true", help="出错时打印完整栈")
    args = p.parse_args()
    args.engine_args_list = args.engine_args.split() if args.engine_args else []

    # ---- 模式 1：只比对两份已有文件（不跑、不起引擎）----
    if args.compare:
        return compare_files(Path(args.compare[0]), Path(args.compare[1]))

    if args.samples < 1:
        common.die(["--samples 必须 ≥ 1"])
    if args.warmup < 0:
        common.die(["--warmup 不能是负数"])
    if args.io_thread != "off" and not args.start:
        common.die([
            f"--io-thread {args.io_thread} 需要 --start。",
            "  理由：要改启动参数就必须自己起引擎；连别人起的引擎改不了它的参数。",
            "  若只想比对已有结果：--compare A.json B.json",
        ])

    # ---- 模式 2：A/B 交替多轮 ----
    if args.io_thread == "both":
        path_off, path_on = _variant_paths(args)
        rounds = max(1, args.ab_rounds)
        pooled: dict[str, list[float]] = {"off": [], "on": []}
        last_doc: dict[str, dict] = {}
        for r in range(rounds):
            # 交替顺序（off 先），而不是"先把 off 跑完再跑 on"：
            # 机器状态是随时间漂移的（别的进程、热节流、编辑器缓存），
            # 一前一后跑会把漂移记到被比较的那个变量头上。
            for variant in ("off", "on"):
                print(f"\n{'#' * 70}\n# 第 {r + 1}/{rounds} 轮 · 配置 {variant}"
                      f"（{'加 ' + IO_THREAD_FLAG if variant == 'on' else '加 ' + NO_IO_THREAD_FLAG}）\n{'#' * 70}")
                doc = run_round(args, variant)
                us = doc.get("samples_us") or []
                if not us:
                    common.die([f"第 {r + 1} 轮配置 {variant} 没采到有效样本，A/B 无法进行。"])
                pooled[variant].extend(us)
                last_doc[variant] = doc

        results = {}
        for variant, path in (("off", path_off), ("on", path_on)):
            doc = last_doc[variant]
            # 池化：同配置的多轮样本合成一个样本集再算分位数。
            # 不能给每轮各算一个 p50 再取平均——那是对分位数再平均，口径不对。
            doc["stats"] = common.summarize(pooled[variant])
            doc["samples_us"] = [round(x, 1) for x in pooled[variant]]
            doc["ab_rounds"] = rounds
            doc["samples_requested"] = args.samples * rounds
            doc["budget"]["violations"] = budget_verdict(doc["stats"])
            doc["budget"]["floor_bound"] = bool(doc.get("frame")) and (
                doc["frame"].get("frame_interval_ms", 0) >= BUDGET_P50_MS)
            out = common.write_json(path, doc)
            print(f"\n  结果已写入 {common.rel_to_root(out)}"
                  f"（{rounds} 轮池化，{doc['stats'].get('count')} 个有效样本）")
            results[variant] = out

        rc = compare_files(results["off"], results["on"])
        print(f"\n  两份原始结果：{common.rel_to_root(results['off'])} / {common.rel_to_root(results['on'])}")
        if rounds == 1:
            print("  提示：只跑了 1 轮。若两轮 p95/p99 差得离谱而 p50 相同，"
                  "多半是顺序偏差（第一轮赶上编辑器首次扫描），用 --ab-rounds 2 或 3 交替采集。")
        return rc

    # ---- 模式 3：单轮 ----
    doc = run_round(args, args.io_thread if args.io_thread == "on" else "")
    if not doc:
        return common.EXIT_ENV
    out = common.write_json(Path(args.json), doc)
    print(f"\n  结果已写入 {common.rel_to_root(out)}")
    bad = (doc.get("budget") or {}).get("violations") or []
    return 1 if (bad and args.strict) else 0


if __name__ == "__main__":
    sys.exit(common.run(main))