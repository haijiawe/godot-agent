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
    python run.py --clean                        # 清掉 .work

退出码：0 = 通过 / 1 = 有指标退化 / 2 = 环境没准备好 / 3 = 预检没过
        / 4 = exe 被锁 / 5 = 收尸不干净。
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
import time
from pathlib import Path

import common
import gen_scene
import baseline as baseline_mod

# 收尸/预检直接复用 tests/integration/run_engine.py（见模块 docstring）
sys.path.insert(0, str(common.REPO / "tests" / "integration"))
import run_engine as re  # noqa: E402  (故意放在 common 之后，先确认目录规则允许)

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


def engine_argv(exe: str, work: Path, scene: Path, port: int, write: bool) -> list[str]:
    """起引擎的完整命令行。

    场景作为**位置参数**传：headless 编辑器自己不会打开场景，
    而 `scene.tree.get` 省略 root 时用"当前编辑场景的根"。
    run_engine.py:564 的注释记录了这条实测结论。
    """
    argv = [exe, "--headless", "--editor", "--path", str(work), str(scene),
            "--agent-port", str(port), "--agent-token", "dev"]
    if write:
        argv.append("--agent-write")
    return argv


def main() -> int:
    p = argparse.ArgumentParser(description="基准入口：起引擎 → 跑基准 → 汇总")
    p.add_argument("--suite", choices=sorted(SUITES), default="quick", help="基准集合（默认 quick）")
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

    profile = SUITES[args.suite]
    work = common.WORK
    scene = work / f"{gen_scene.SCENE_NAME}.tscn"

    # 子脚本会把这些写进自己的 JSON；只有本进程知道"跑的是哪个二进制、什么构建参数"。
    if args.build_params:
        os.environ["AGENTHOST_BUILD"] = args.build_params
    else:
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

    exe = None
    proc = None
    log_path = None
    log_file = None
    rc = 0
    clean = True

    try:
        if not args.no_start:
            exe = common.require_engine_exe(args.exe, "起引擎")
            project = work
            if not (project / "project.godot").is_file():
                common.die([f"夹具目录缺少 project.godot：{project}"])

            ver = common.engine_version(exe)
            os.environ["AGENTHOST_ENGINE_VERSION"] = ver
            print(f"  引擎：{exe}")
            print(f"  版本：{ver}")

            # ---- 2) 预检（清残留 / 端口空闲 / exe 没被锁）----
            rc = re.preflight(project, exe, args.port)
            if rc != 0:
                return rc

            # ---- 3) 起引擎 ----
            argv = engine_argv(exe, work, scene, args.port, args.write)
            common.banner("起引擎")
            print("  " + " ".join(f'"{c}"' if " " in c else c for c in argv))
            log_fd, log_name = __import__("tempfile").mkstemp(
                prefix="agenthost-bench-", suffix=".log")
            log_path = Path(log_name)
            log_file = os.fdopen(log_fd, "w+", encoding="utf-8", errors="replace")
            proc = subprocess.Popen(argv, stdout=log_file, stderr=subprocess.STDOUT,
                                    cwd=str(work))

            t0 = time.monotonic()
            ready = re.wait_port(args.host, args.port, args.boot_timeout, proc)
            boot = time.monotonic() - t0
            if not ready:
                print(f"\n端口 {args.port} 在 {args.boot_timeout:.0f}s 内没就绪（已等 {boot:.1f}s）。")
                if proc.poll() is not None:
                    print(f"  引擎已退出，退出码 {proc.returncode}。")
                print("\n可能原因：")
                print("  1. 模块没编进二进制（modules_enabled.gen.h 无 MODULE_AGENTHOST_ENABLED）")
                print("  2. --agent-port 参数没被实现（看日志里的 Unknown argument）")
                print("  3. 监听失败（看日志里的 cannot listen 行）")
                print("\n--- 引擎日志尾部 30 行 ---")
                print(re.tail(log_path, 30))
                return 2
            print(f"  端口就绪，启动 {boot:.2f}s")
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
        if log_file is not None:
            log_file.flush()
        if proc is not None or exe is not None:
            clean = re.collect(work, exe, proc, args.port)
            if log_file is not None:
                log_file.flush()
        if log_file is not None:
            if args.keep_log:
                print(f"\n完整日志：{log_path}")
            log_file.close()
            if not args.keep_log and log_path is not None:
                try:
                    log_path.unlink()
                except OSError:
                    pass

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