"""run.py — 基准的唯一入口：起引擎 → 生成夹具 → 跑基准 → 汇总/比对 → 收尸。

为什么需要一个入口而不是让人按顺序敲四条命令：
一条基准的可信度，一半来自"引擎是不是刚起的那一个、场景是不是刚生成的那一个"。
把这些步骤拆给人做，漏一步得到的数字就是错的（典型：忘了打开场景，
`scene.tree.get` 全格返回 precondition_failed，人却以为"引擎很快"）。
这个脚本把顺序和收尸都固定下来。

三件事刻意做成"复用"而不是"重写"：
  - 起引擎/等端口/**收尸**：直接 import tests/integration/run_engine.py 的实现。
    `.console.exe` 会派生真正的 `.exe` 子进程，收尸必须 `taskkill /PID <pid> /T /F`
    并轮询到进程真的消失、端口真的归还、exe 真的解锁；那套逻辑已经踩过坑，不重写。
  - WS 客户端：bench_rtt.py / bench_tree.py 用 tests/integration/ws_client.py。
  - 夹具：gen_scene.py 生成，**生成物，不进版本库**。

用法：
    python run.py --suite quick                  # 日常：rtt + 小矩阵，约 20 秒
    python run.py --suite full                   # 改动前后各跑一次：rtt + 完整矩阵
    python run.py --suite quick --compare baseline.json     # 跑完顺便比退化
    python run.py --compare baseline.json        # 不重跑，只比 .work 里现有结果
    python run.py --no-start --suite quick       # 引擎已经在跑，不接管它的生命周期
    python run.py --ab                           # A/B：同一个 exe 跑两轮 rtt，出对照表
    python run.py --clean                        # 清掉 .work

`--ab` 是给"改动前 vs 改动后"用的：同一个二进制，分别以不带 / 带某个启动参数
（默认 `--agent-io-thread`）各跑一轮 300 样本的 rtt，然后把两轮的分位数并排印出来。
详见 bench_rtt.py 的 `--io-thread both`。

退出码：0 = 通过 / 1 = 有指标退化 / 2 = 环境没准备好 / 3 = 预检没过
        / 4 = exe 被锁 / 5 = 收尸不干净。
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys

import common
import gen_scene

#: 退出码约定（与 tests/integration/run_engine.py 一致）：
#: 0 通过 / 1 有指标退化 / 2 环境没准备好 / 3 预检没过 / 4 exe 被锁 / 5 收尸不干净

SUITES = {
    "quick": {
        "nodes": 1000,
        "depth": 8,
        "rtt_samples": 100,
        "rtt_warmup": 10,
        "depths": [0, 2, 4],
        "limits": [100, 500],
        "repeat": 3,
    },
    "full": {
        "nodes": 1000,
        "depth": 8,
        "rtt_samples": 300,
        "rtt_warmup": 30,
        "depths": [0, 2, 4, 8],
        "limits": [100, 500, 5000],
        "repeat": 5,
    },
}


def run_child(name: str, argv: list[str]) -> int:
    """跑 benchmarks/ 下的子脚本，把它的退出码原样带回来（不吞）。"""
    cmd = [sys.executable, str(common.HERE / name)] + argv
    print("\n" + "=" * 70)
    print(f"$ {name} {' '.join(argv)}")
    print("=" * 70)
    rc = subprocess.call(cmd)
    if rc != 0:
        print(f"[{name}] 退出码 {rc}")
    return rc


def run_ab(args) -> int:
    """A/B 模式：同一个 exe，分别以 `--agent-no-io-thread` / `--agent-io-thread`
    各跑一轮 rtt 再对照（引擎默认开 IO 线程，所以关闭那一档必须显式传参）。

    为什么交给 bench_rtt.py 而不是在这里起两次引擎：对照表、分位数差值、判定
    都属于 rtt 的职责；run.py 只负责夹具和参数透传，一次子进程调用就够。
    """
    work = common.WORK
    scene = work / f"{gen_scene.SCENE_NAME}.tscn"
    common.banner("A/B：io-thread 开/关对照")
    gen_scene.write_fixture(work, 1000, 8)
    print(f"  已生成 {scene}")

    argv = [
        "--start", "--io-thread", "both",
        "--host", args.host, "--port", str(args.port),
        "--samples", str(args.ab_samples), "--warmup", str(args.ab_warmup),
        "--ab-rounds", str(args.ab_rounds),
        "--boot-timeout", str(args.boot_timeout),
    ]
    if args.exe:
        argv += ["--exe", args.exe]
    if args.write:
        argv.append("--write")
    if args.engine_args:
        argv += ["--engine-args", args.engine_args]
    return run_child("bench_rtt.py", argv)


def main() -> int:
    p = argparse.ArgumentParser(description="基准入口：起引擎 → 跑基准 → 汇总")
    p.add_argument("--suite", choices=sorted(SUITES), default="quick", help="基准集合（默认 quick）")
    p.add_argument("--ab", action="store_true",
                   help="A/B 模式：对同一个 exe 跑两轮 rtt（--agent-no-io-thread / --agent-io-thread）并出对照表")
    p.add_argument("--ab-samples", type=int, default=300, help="A/B 每轮有效样本数（默认 300）")
    p.add_argument("--ab-warmup", type=int, default=30, help="A/B 每轮热身数（默认 30）")
    p.add_argument("--ab-rounds", type=int, default=1,
                   help="A/B 交替轮数（默认 1；建议 2~3，用来消掉顺序偏差）")
    p.add_argument("--engine-args", default="",
                   help="A/B 模式下追加给引擎的原始参数（例：'--agent-io-thread'）")
    p.add_argument("--exe", help="引擎可执行文件；不给则读 GODOT_EXE / GODOT_CONSOLE_EXE / PATH")
    p.add_argument("--host", default="127.0.0.1")
    p.add_argument("--port", type=int, default=4141)
    p.add_argument("--boot-timeout", type=float, default=90.0, help="等端口就绪的最长秒数")
    p.add_argument("--write", action="store_true", help="给引擎加 --agent-write（写工具才可见）")
    p.add_argument("--no-start", action="store_true", help="不接管引擎生命周期（连已在跑的）")
    p.add_argument("--compare", help="跑完后与这个基线文件比退化")
    p.add_argument("--ignore-suite", action="store_true",
                   help="允许跨 suite 比对（默认拒绝，见 baseline.py 的说明）")
    p.add_argument("--no-baseline", action="store_true", help="不写 benchmarks/baseline.json")
    p.add_argument("--label", default="", help="基线标签")
    p.add_argument("--keep-log", action="store_true", help="保留引擎完整日志")
    p.add_argument("--build-params", default=os.environ.get("AGENTHOST_BUILD"),
                   help="构建参数说明，写进基线（例：'target=editor dev_build=no accesskit=no d3d12=no'）。"
                        "不填则基线里标 unknown，跨构建比数字会失去意义")
    p.add_argument("--clean", action="store_true", help="清掉 .work 后退出")
    p.add_argument("--debug", action="store_true", help="出错时打印完整栈")
    args = p.parse_args()

    if args.clean:
        common.banner("清理")
        if common.WORK.exists():
            import shutil

            shutil.rmtree(common.WORK, ignore_errors=True)
            print(f"  已删除 {common.WORK}")
        else:
            print(f"  本来就没有 {common.WORK}")
        return 0

    if args.build_params:
        os.environ["AGENTHOST_BUILD"] = args.build_params

    if args.ab:
        return run_ab(args)

    profile = SUITES[args.suite]
    work = common.WORK
    scene = work / f"{gen_scene.SCENE_NAME}.tscn"

    if not args.build_params:
        print("[WARN] 没给 --build-params：基线里构建参数会记成 unknown，"
              "换构建后这些数字没有可比性。")

    # ---- 0) 只比对，不重跑 ----
    if args.compare and args.no_start and not scene.is_file():
        print("（--no-start 且没有新结果：只做比对）")

    # ---- 1) 夹具 ----
    common.banner(f"夹具（suite={args.suite}）")
    if not args.no_start or not scene.is_file():
        gen_scene.write_fixture(work, profile["nodes"], profile["depth"])
        print(f"  已生成 {scene}（{profile['nodes']} 节点，最大深度 {profile['depth']}）")
    else:
        print(f"  复用已有 {scene}")

    engine = None
    rc = 0
    clean = True

    try:
        if not args.no_start:
            exe = common.require_engine_exe(args.exe, "起引擎")
            ver = common.engine_version(exe)
            os.environ["AGENTHOST_ENGINE_VERSION"] = ver
            print(f"  引擎：{exe}")
            print(f"  版本：{ver}")

            # ---- 2)+3) 预检 → 起引擎 → 等端口（实现只有一份，在 common.py）----
            engine = common.start_engine(exe, work, scene, args.port,
                                         host=args.host, write=args.write,
                                         boot_timeout=args.boot_timeout)
        else:
            common.banner("不接管引擎（--no-start）")
            print(f"  假定 {args.host}:{args.port} 已有引擎在跑")

        # ---- 4) 跑基准 ----
        child_rc = 0
        child_rc |= run_child("bench_rtt.py", [
            "--host", args.host, "--port", str(args.port),
            "--samples", str(profile["rtt_samples"]),
            "--warmup", str(profile["rtt_warmup"]),
            "--json", str(work / "rtt.json"),
        ])
        child_rc |= run_child("bench_tree.py", [
            "--host", args.host, "--port", str(args.port),
            "--depths", ",".join(str(d) for d in profile["depths"]),
            "--limits", ",".join(str(l) for l in profile["limits"]),
            "--repeat", str(profile["repeat"]),
            "--json", str(work / "tree.json"),
        ])
        rc = child_rc
    finally:
        if engine is not None:
            clean = common.stop_engine(engine, args.port)
            if not args.keep_log:
                try:
                    engine["log_path"].unlink()
                except OSError:
                    pass
            else:
                print(f"\n完整日志：{engine['log_path']}")

    # ---- 5) 汇总 ----
    if not args.no_baseline:
        argv = ["--rtt", str(work / "rtt.json"), "--tree", str(work / "tree.json"),
                "--suite", args.suite]
        if args.label:
            argv += ["--label", args.label]
        if args.compare:
            argv += ["--compare", args.compare]
        if args.ignore_suite:
            argv += ["--ignore-suite"]
        brc = run_child("baseline.py", argv)
        if brc != 0:
            rc = brc

    if not clean:
        print("\n[FAIL] 收尸没干净：下一次跑基准会连到旧二进制 / scons 会报『拒绝访问』。")
        return 5
    return rc


if __name__ == "__main__":
    # 子进程直接写继承来的控制台句柄，父进程的 print 若走块缓冲就会"晚于子进程出现"，
    # 日志顺序一乱，人就没法判断哪行属于哪一步。行缓冲让每条 print 立刻落地。
    try:
        sys.stdout.reconfigure(line_buffering=True)
    except (AttributeError, OSError):
        pass
    sys.exit(common.run(main))