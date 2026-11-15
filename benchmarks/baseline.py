"""baseline.py — 把 bench_*.py 的 JSON 汇总成基线，并做回归比对。

为什么需要单独一层：
`bench_rtt.py` / `bench_tree.py` 各自只管"量出来"，不管"跟上次比"。把它们的结果
拼成一张扁平表再比，才能做到 docs/08 那句门槛：**任一指标退化 > 20% 则失败**。
如果每个脚本自己判自己的，谁来保证"任一"？只有汇总层能。

扁平化规则（键名就是给人读的）：
    rtt.p50_ms / rtt.p95_ms / rtt.p99_ms / rtt.max_ms
    tree.d2.l500.trip_p50_ms / tree.d2.l500.trip_p95_ms / ...
    tree.d2.l500.engine_ms        （整数毫秒，分辨率 1 ms，仅作参考）

回归判定：**只比两边都有的键**。只在一边出现的键单独列出来（"新增/消失"），
不算退化——新加一个基准不是退化，旧基准消失往往意味着脚本改名了，得人看一眼。

用法：
    python baseline.py                                   # 汇总 .work/*.json → baseline.json
    python baseline.py --compare baseline.json           # 与基线比，退化 > 20% 则 exit 1
    python baseline.py --compare baseline.json --threshold 10
    python baseline.py --label "M1 首测"                  # 给基线打标签
"""

from __future__ import annotations

import argparse
import os
import sys
from pathlib import Path

import common

DEFAULT_RTT = common.RESULT_DIR / "rtt.json"
DEFAULT_TREE = common.RESULT_DIR / "tree.json"
DEFAULT_OUT = common.HERE / "baseline.json"
DEFAULT_THRESHOLD = 20.0  # docs/08：退化 > 20% 则 CI 失败


# ---------------------------------------------------------------------------
# 扁平化
# ---------------------------------------------------------------------------


def flatten(rtt: dict | None, tree: dict | None) -> dict[str, float]:
    """把两份结果压成 {指标名: 毫秒数}。缺失的部分跳过，不补 0（补 0 会造假基线）。"""
    flat: dict[str, float] = {}

    if rtt:
        stats = rtt.get("stats") or {}
        for key in ("p50_us", "p95_us", "p99_us", "max_us", "mean_us"):
            if key in stats and stats[key] is not None:
                flat[f"rtt.{key[:-3]}_ms"] = round(float(stats[key]) / 1000.0, 4)
        if stats.get("count") is not None:
            flat["rtt.count"] = int(stats["count"])

    if tree:
        for cell in tree.get("cells") or []:
            if not isinstance(cell, dict) or cell.get("error"):
                continue
            depth = cell.get("depth")
            limit = cell.get("limit")
            stats = cell.get("stats") or {}
            prefix = f"tree.d{depth}.l{limit}"
            for key in ("p50_us", "p95_us", "p99_us"):
                if stats.get(key) is not None:
                    flat[f"{prefix}.trip_{key[:-3]}_ms"] = round(float(stats[key]) / 1000.0, 4)
            shape = cell.get("shape") or {}
            if shape.get("nodes") is not None:
                flat[f"{prefix}.nodes"] = int(shape["nodes"])
            if stats.get("engine_ms") is not None:
                flat[f"{prefix}.engine_ms"] = float(stats["engine_ms"])

    return flat


# ---------------------------------------------------------------------------
# 组装
# ---------------------------------------------------------------------------


def build(args) -> dict:
    rtt = common.read_json(args.rtt) if Path(args.rtt).is_file() else None
    tree = common.read_json(args.tree) if Path(args.tree).is_file() else None

    if rtt is None and tree is None:
        common.die([
            f"既没有 {args.rtt} 也没有 {args.tree}，没东西可汇总。",
            "  先跑 benchmarks/run.py --suite quick（它会自动生成），",
            "  或单独跑 bench_rtt.py / bench_tree.py。",
        ])

    metric = flatten(rtt, tree)
    engine_version = "unknown"
    for src in (rtt, tree):
        if src and src.get("engine_version") not in (None, "unknown"):
            engine_version = src["engine_version"]
            break

    return {
        "kind": "baseline",
        "label": args.label,
        "generated_at": common.now_iso(),
        "machine": common.machine_info(),
        "build_params": common.build_params(),
        "git_commit": common.git_commit(),
        "engine_version": engine_version,
        "threshold_pct": args.threshold,
        "suite": args.suite or (rtt or {}).get("suite") or (tree or {}).get("suite"),
        "sources": {
            "rtt": common.rel_to_root(args.rtt) if rtt else None,
            "tree": common.rel_to_root(args.tree) if tree else None,
        },
        "metrics": metric,
    }


# ---------------------------------------------------------------------------
# 比对
# ---------------------------------------------------------------------------


def compare(current: dict, base: dict, threshold: float, ignore_suite: bool = False) -> int:
    print(f"\n=== 回归比对（门槛 +{threshold:.0f}%）===")
    print(f"  基线：{base.get('label') or '(无标签)'}  {base.get('generated_at')}")
    print(f"  当前：{current.get('label') or '(无标签)'}  {current.get('generated_at')}")

    # suite 不同 → 两边的重复次数、矩阵范围都不一样，比出来的百分比是假的。
    # 实测过：quick(repeat 3) 的基线拿去比 full(repeat 5)，同一个格子会报 +140% 退化。
    a_suite, b_suite = base.get("suite"), current.get("suite")
    if a_suite and b_suite and a_suite != b_suite and not ignore_suite:
        print(f"\n  [FAIL] suite 不一致：基线 {a_suite!r} vs 当前 {b_suite!r}")
        print("    不同 suite 的采样次数与矩阵范围不同，同一格子的方差也不同，")
        print("    直接比会得到假的退化（实测出现过 +140% 的假警报）。")
        print(f"    二选一：用同一 suite 重录基线，或加 --ignore-suite 承担误判风险。")
        return 2
    if a_suite != b_suite and ignore_suite:
        print(f"\n  [WARN] 跨 suite 比对（{a_suite!r} vs {b_suite!r}），"
              "退化判定仅供参考，--ignore-suite 是你显式开的。")

    # 机器/构建不同就没有可比性——只警告，不阻止（--compare 是显式动作，人可能就是想跨机比）
    warnings = []
    for key, label in (("machine", "机器"), ("build_params", "构建参数"), ("engine_version", "引擎版本")):
        a = (base.get(key) or {})
        b = (current.get(key) or {})
        if key == "machine":
            for field in ("cpu", "cpu_count", "os"):
                if a.get(field) != b.get(field):
                    warnings.append(f"{label}.{field}: 基线 {a.get(field)!r} → 当前 {b.get(field)!r}")
        elif a != b:
            warnings.append(f"{label}: 基线 {a!r} → 当前 {b!r}")

    if warnings:
        print("\n  [WARN] 基线与当前的环境不一致，数字不可直接比：")
        for w in warnings:
            print(f"    - {w}")
        print("    基准换机器/换构建参数后必须重录基线（docs/08 反模式第 2 条）。")

    cur = current.get("metrics") or {}
    old = base.get("metrics") or {}
    both = [k for k in old if k in cur]

    if not both:
        print("\n  [FAIL] 没有任何同名指标可比。基线键示例："
              f"{list(old)[:5]}；当前键示例：{list(cur)[:5]}")
        return 2

    print(f"\n  {'指标':<34}{'基线':>10}{'当前':>10}{'变化':>10}  {'判定':<6}")
    print(f"  {'-' * 34}{'-' * 10}{'-' * 10}{'-' * 10}  {'-' * 6}")

    regressions = []
    improvements = []
    for key in sorted(both):
        o = float(old[key])
        c = float(cur[key])
        if o == 0:
            continue
        pct = (c - o) / o * 100.0
        # 只对"越小越好"的时延类指标判退化；count/nodes 这类规模指标变化不算退化
        is_timing = key.endswith(("_ms", "-ms")) or key.endswith(".engine_ms")
        verdict = ""
        if is_timing:
            if pct > threshold:
                verdict = "退化"
                regressions.append((key, o, c, pct))
            elif pct < -threshold:
                verdict = "变快"
                improvements.append((key, o, c, pct))
            else:
                verdict = "持平"
        else:
            verdict = "规模" if c == o else f"变化"
        arrow = f"{pct:+.1f}%"
        print(f"  {key:<34}{o:>10.3f}{c:>10.3f}{arrow:>10}  {verdict:<6}")

    only_old = sorted(set(old) - set(cur))
    only_new = sorted(set(cur) - set(old))
    if only_old:
        print(f"\n  只在基线里有（{len(only_old)} 个，通常是基准改名/删了，需人确认）：")
        for k in only_old[:10]:
            print(f"    - {k} = {old[k]}")
    if only_new:
        print(f"\n  只在当前有（{len(only_new)} 个，新增基准不算退化）：")
        for k in only_new[:10]:
            print(f"    + {k} = {cur[k]}")

    print()
    if regressions:
        print(f"  [FAIL] {len(regressions)} 个时延指标退化超过 +{threshold:.0f}%：")
        for key, o, c, pct in regressions:
            print(f"    - {key}: {o:.3f} → {c:.3f} ms（{pct:+.1f}%）")
        print("\n  排查顺序（docs/08）：")
        print("    1. 基准本身变了？（节点数、机器是否同一台、有没有别的程序在抢 CPU）")
        print("    2. 是不是多了主线程往返？看 rtt 的引擎自报 requests / tree 的 engine_ms")
        print("    3. 是不是序列化变慢？看 tree 里大 limit 的格子是否一起变慢")
        print("    4. 是不是加了锁/多了一次 Variant 拷贝？看 engine_ms 与 trip 的差是否变大")
        return 1

    print(f"  [PASS] 没有时延指标退化超过 +{threshold:.0f}%"
          + (f"；{len(improvements)} 个指标变快。" if improvements else "。"))
    return 0


# ---------------------------------------------------------------------------
# main
# ---------------------------------------------------------------------------


def main() -> int:
    p = argparse.ArgumentParser(description="汇总基准结果成基线，或与基线比退化")
    p.add_argument("--rtt", default=str(DEFAULT_RTT), help="bench_rtt.py 的 JSON")
    p.add_argument("--tree", default=str(DEFAULT_TREE), help="bench_tree.py 的 JSON")
    p.add_argument("--out", default=str(DEFAULT_OUT), help="写出的基线文件（默认 benchmarks/baseline.json）")
    p.add_argument("--compare", help="与这个基线文件比；不给就只写基线")
    p.add_argument("--threshold", type=float, default=DEFAULT_THRESHOLD, help="退化百分比门槛（默认 20）")
    p.add_argument("--label", default="", help="基线标签，例如 'M1 首测'")
    p.add_argument("--suite", help="这套基线来自哪个 suite（quick/full）。不给则从结果 JSON 里取")
    p.add_argument("--ignore-suite", action="store_true",
                   help="允许跨 suite 比对（默认拒绝：不同 suite 的重复次数/矩阵不同，比出来的百分比没有意义）")
    p.add_argument("--build-params", default=os.environ.get("AGENTHOST_BUILD"),
                   help="构建参数说明，写进基线（不填则记 unknown，跨构建比数字会失去意义）")
    p.add_argument("--dry-run", action="store_true", help="只打印将要写入的内容，不落盘")
    p.add_argument("--debug", action="store_true", help="出错时打印完整栈")
    args = p.parse_args()

    if args.threshold <= 0:
        common.die(["--threshold 必须 > 0"])

    if args.build_params:
        os.environ["AGENTHOST_BUILD"] = args.build_params

    current = build(args)

    common.banner("当前指标")
    print(f"  指标数：{len(current['metrics'])}")
    print(f"  机器：{current['machine'].get('cpu')} × {current['machine'].get('cpu_count')}")
    print(f"  引擎：{current['engine_version']}")
    print(f"  构建：{current['build_params']}")
    print(f"  commit：{current['git_commit']}")

    rc = 0
    if args.compare:
        base = common.read_json(Path(args.compare))
        rc = compare(current, base, args.threshold, args.ignore_suite)

    if args.dry_run:
        print("\n（--dry-run：不写文件）")
        return rc

    out = common.write_json(Path(args.out), current)
    print(f"\n基线已写入 {out}")
    return rc


if __name__ == "__main__":
    sys.exit(common.run(main))