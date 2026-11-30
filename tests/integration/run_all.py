"""run_all.py — 端到端测试总入口（tests/README.md 里承诺的那条命令）。

顺序刻意是"先便宜的、后贵的"：
  1. 客户端自测 M1（不需要引擎，秒级）—— 它失败就没必要起引擎了。
  2. 客户端自测 M3（假服务端跑写工具 + 撤销的全部断言，秒级）。
  3. 客户端自测 UI（假服务端跑 editor_ui 的 110 条断言 + 12 条负向对照，秒级）。
  4. 真引擎 M1（只读档：握手 / tools.list / scene.tree.get）。
  5. 真引擎 M3（写档：必须 --agent-write）。
  6. 真引擎 UI（写档：必须 --agent-write，否则 editor_ui 的写工具不可见）。

为什么 1–3 都在起引擎之前：引擎一次启动 ~5s 且要收尸，断言本身却只要 1s。
改断言时只跑自测就够了，真机只在"准备交付"时跑一次。

注意：**构建期间不要跑第 4–6 步**。引擎进程活着会锁住 bin\\*.exe，scons 链接会
`拒绝访问`，并被 SCons 掩盖成 AttributeError。构建前先跑：
    python run_engine.py --cleanup

用法：
    python run_all.py                 # 能跑就全跑，缺引擎则只跑能跑的
    python run_all.py --strict        # 任何一步没跑成都算失败（CI / 交付前用）
    python run_all.py --self-test-only
    python run_all.py --m1-only       # 只跑只读那一半（引擎不支持 --agent-write 时用）
"""

from __future__ import annotations

import argparse
import subprocess
import sys

# Windows 控制台默认代码页 936(GBK)，打印 ⊇ / «» / µ 这类字符会抛
# UnicodeEncodeError 并让脚本以 1 退出——看起来像"测试失败"，其实是编码问题。
# 强制把标准输出/错误切到 UTF-8：测试结果不该取决于控制台设置。
for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass

from pathlib import Path

HERE = Path(__file__).resolve().parent


def run_step(title: str, cmd: list[str]) -> int:
    print("=" * 70)
    print(f"### {title}")
    print("=" * 70)
    rc = subprocess.call(cmd)
    print(f"--- {title} 退出码 {rc} ---\n")
    return rc


def main() -> int:
    p = argparse.ArgumentParser(description="端到端测试总入口")
    p.add_argument("--strict", action="store_true", help="任何一步没通过都算失败")
    p.add_argument("--self-test-only", action="store_true", help="只跑不需要引擎的客户端自测")
    p.add_argument("--exe", help="传给 run_engine.py 的引擎路径")
    p.add_argument("--port", type=int, default=4141)
    p.add_argument("--m1-only", action="store_true",
                   help="跳过写档那两步（引擎还没编出 --agent-write 时用）")
    args = p.parse_args()

    results: list[tuple[str, int | None]] = []

    rc = run_step("M1 客户端自测（不需要引擎）",
                  [sys.executable, str(HERE / "test_m1.py"), "--self-test"])
    results.append(("M1 self-test", rc))
    if rc != 0:
        print("M1 客户端自测就失败了，后面的引擎测试没有意义。")
        return 1

    rc = run_step("M3 客户端自测（假服务端：写工具 + 撤销）",
                  [sys.executable, str(HERE / "test_m3.py"), "--self-test"])
    results.append(("M3 self-test", rc))
    if rc != 0:
        print("M3 客户端自测失败——先修断言/假服务端，不要去怪引擎。")
        return 1

    rc = run_step("UI 客户端自测（假服务端：editor_ui + 负向对照）",
                  [sys.executable, str(HERE / "test_ui.py"), "--self-test"])
    results.append(("UI self-test", rc))
    if rc != 0:
        print("UI 客户端自测失败——先修断言/假服务端，不要去怪引擎。")
        return 1

    # T3 的自测同样连假服务端：它只验常量/清单自洽，不需要危险档。
    rc = run_step("T3 客户端自测（危险工具清单 + 能力位比例）",
                  [sys.executable, str(HERE / "test_t3.py"), "--self-test"])
    results.append(("T3 self-test", rc))
    if rc != 0:
        print("T3 客户端自测失败——先修断言/常量，不要去怪引擎。")
        return 1

    # M4 的自测只查常量与 Pump 的抽干逻辑，同样不需要引擎。
    rc = run_step("M4 客户端自测（事件表 + 通知抽干）",
                  [sys.executable, str(HERE / "test_m4.py"), "--self-test"])
    results.append(("M4 self-test", rc))
    if rc != 0:
        print("M4 客户端自测失败——先修断言/常量，不要去怪引擎。")
        return 1

    # 游戏模式的自测只验"该看见哪些工具"的名单自洽。
    rc = run_step("游戏模式客户端自测（工具面名单）",
                  [sys.executable, str(HERE / "test_game_mode.py"), "--self-test"])
    results.append(("game self-test", rc))
    if rc != 0:
        print("游戏模式客户端自测失败——先修名单/常量，不要去怪引擎。")
        return 1

    # 运行时闭环的自测只验规格/夹具常量自洽（不需要引擎）。
    rc = run_step("运行时闭环客户端自测（runtime 规格 + 夹具）",
                  [sys.executable, str(HERE / "test_runtime.py"), "--self-test"])
    results.append(("runtime self-test", rc))
    if rc != 0:
        print("运行时闭环自测失败——先修规格/夹具，不要去怪引擎。")
        return 1

    # 批量执行的自测只验契约形状（方法名、32 上限、返回键集合）。
    rc = run_step("批量执行客户端自测（tools.batch 契约形状）",
                  [sys.executable, str(HERE / "test_batch.py"), "--self-test"])
    results.append(("batch self-test", rc))
    if rc != 0:
        print("批量执行自测失败——先修契约/常量，不要去怪引擎。")
        return 1

    # 日志读取的自测只验规格自洽与来源表（不需要引擎）。
    rc = run_step("日志读取客户端自测（logs 规格 + 来源表）",
                  [sys.executable, str(HERE / "test_logs.py"), "--self-test"])
    results.append(("logs self-test", rc))
    if rc != 0:
        print("日志读取自测失败——先修规格/来源表，不要去怪引擎。")
        return 1

    # 脚本执行的自测只验规格与夹具脚本契约（不需要引擎）。
    rc = run_step("脚本执行客户端自测（script 规格 + run() 契约）",
                  [sys.executable, str(HERE / "test_script.py"), "--self-test"])
    results.append(("script self-test", rc))
    if rc != 0:
        print("脚本执行自测失败——先修规格/夹具，不要去怪引擎。")
        return 1

    rc = run_step("P5 域宽度客户端自测（工具名/写档计数/材质夹具）",
                  [sys.executable, str(HERE / "test_p5_domains.py"), "--self-test"])
    results.append(("p5 self-test", rc))
    if rc != 0:
        print("P5 域宽度自测失败——先修常量/夹具，不要去怪引擎。")
        return 1

    if args.self_test_only:
        return _summary(results, args.strict)

    engine_cmd = [sys.executable, str(HERE / "run_engine.py"),
                  "--port", str(args.port), "--tests", "m1"]
    if args.exe:
        engine_cmd += ["--exe", args.exe]
    rc = run_step("真引擎 M1（只读档：握手 + tools.list + scene.tree.get）", engine_cmd)
    results.append(("engine M1", rc))

    # 每一步换一个端口：上一台引擎刚退，同一个端口会有一段 TIME_WAIT /
    # 后端尚未释放的时间窗，run_engine 的预检会直接判"端口已被占用"拒绝开跑
    # （这条曾经让 T3/M4 在整跑里假失败，单跑却全过）。
    if not args.m1_only:
        engine_cmd = [sys.executable, str(HERE / "run_engine.py"),
                      "--port", str(args.port + 4), "--tests", "m3", "--agent-write"]
        if args.exe:
            engine_cmd += ["--exe", args.exe]
        rc = run_step("真引擎 M3（写档：create/set/reparent/delete/signal/undo）", engine_cmd)
        results.append(("engine M3", rc))

        # UI 也吃写档：editor_ui 的写工具（snap.set / tool_mode.set / ...）在只读档不可见，
        # 不带 --agent-write 会让 A 组直接红在"19 个工具全可见"上。
        engine_cmd = [sys.executable, str(HERE / "run_engine.py"),
                      "--port", str(args.port + 5), "--tests", "ui", "--agent-write"]
        if args.exe:
            engine_cmd += ["--exe", args.exe]
        rc = run_step("真引擎 UI（写档：19 个工具 + dry_run/applied/相机/选中/主屏幕）", engine_cmd)
        results.append(("engine UI", rc))

        # T3 换一个启动档：五个危险工具要 --agent-allow-danger（run_engine 见
        # --tests t3 就自动追加），写档里根本不出现，所以不能与 UI 同进程跑。
        engine_cmd = [sys.executable, str(HERE / "run_engine.py"),
                      "--port", str(args.port + 6), "--tests", "t3"]
        if args.exe:
            engine_cmd += ["--exe", args.exe]
        rc = run_step("真引擎 T3（危险档：风险分级 + 确认门 + 输入注入 dry_run）", engine_cmd)
        results.append(("engine T3", rc))

        # M4 单独一台引擎：它会自己另起一次性引擎验 engine.shutting_down，
        # 并且订阅了 9 条事件，混在别的套件里跑会互相污染口子。
        engine_cmd = [sys.executable, str(HERE / "run_engine.py"),
                      "--port", str(args.port + 1), "--tests", "m4",
                      "--agent-write"]
        if args.exe:
            engine_cmd += ["--exe", args.exe]
        rc = run_step("真引擎 M4（事件流：ready / log / task.* / shutting_down）", engine_cmd)
        results.append(("engine M4", rc))

        # 游戏模式**唯一**一台不带 --editor 的引擎。2026-11-18 之前这条命令
        # 根本不存在，于是模块在真游戏进程里必崩（0xC0000005）却没人发现——
        # 这就是这一整套存在的理由。
        engine_cmd = [sys.executable, str(HERE / "run_engine.py"),
                      "--port", str(args.port + 2), "--tests", "game"]
        if args.exe:
            engine_cmd += ["--exe", args.exe]
        rc = run_step("真引擎 game（游戏模式：不带 --editor 也要活着）", engine_cmd)
        results.append(("engine game", rc))

        # runtime 也是游戏模式，但要多一个 --agent-allow-danger（engine.control/input
        # 都在危险档）并且跑的是 fixtures_runtime（一个真在跑、会响应输入的游戏）。
        engine_cmd = [sys.executable, str(HERE / "run_engine.py"),
                      "--port", str(args.port + 3), "--tests", "runtime"]
        if args.exe:
            engine_cmd += ["--exe", args.exe]
        rc = run_step("真引擎 runtime（运行时闭环：冻结时钟 + 注入动作 + 读实时状态）", engine_cmd)
        results.append(("engine runtime", rc))

        # batch 要写工具 + 撤销栈（回滚靠 editor.undo），所以带 --agent-write。
        engine_cmd = [sys.executable, str(HERE / "run_engine.py"),
                      "--port", str(args.port + 7), "--tests", "batch"]
        if args.exe:
            engine_cmd += ["--exe", args.exe]
        rc = run_step("真引擎 batch（原子批量：fail-fast + 撤销回滚）", engine_cmd)
        results.append(("engine batch", rc))

        # logs 纯只读，编辑器模式即可。
        engine_cmd = [sys.executable, str(HERE / "run_engine.py"),
                      "--port", str(args.port + 8), "--tests", "logs"]
        if args.exe:
            engine_cmd += ["--exe", args.exe]
        rc = run_step("真引擎 logs（日志尾部：来源/行数/级别过滤）", engine_cmd)
        results.append(("engine logs", rc))

        # script 要危险档（engine.script），run_engine 见 --tests script 会自动追加
        # --agent-allow-danger；它内部还会另起一台一次性引擎验失败路径。
        engine_cmd = [sys.executable, str(HERE / "run_engine.py"),
                      "--port", str(args.port + 9), "--tests", "script"]
        if args.exe:
            engine_cmd += ["--exe", args.exe]
        rc = run_step("真引擎 script（引擎内跑 GDScript：产物/日志/失败路径）", engine_cmd)
        results.append(("engine script", rc))

        # p5 用写档（scene.write / resource.write + 撤销栈），场景是 p5.tscn；
        # run_engine 见 --tests p5 会自动补 --agent-write 并选场景。
        engine_cmd = [sys.executable, str(HERE / "run_engine.py"),
                      "--port", str(args.port + 10), "--tests", "p5"]
        if args.exe:
            engine_cmd += ["--exe", args.exe]
        rc = run_step("真引擎 p5（域宽度：animation/tilemap/audio/material）", engine_cmd)
        results.append(("engine p5", rc))

    return _summary(results, args.strict)


def _summary(results: list[tuple[str, int | None]], strict: bool) -> int:
    print("=" * 70)
    print("### 汇总")
    print("=" * 70)
    failed = 0
    for name, code in results:
        mark = "PASS" if code == 0 else f"FAIL(exit {code})"
        if code != 0:
            failed += 1
        print(f"  {name:24s} {mark}")

    if failed == 0:
        print("\n全绿。")
        return 0

    if strict:
        print(f"\n{len(results)} 步里有 {failed} 步失败（--strict）。")
        return 1

    print(f"\n{len(results)} 步里有 {failed} 步失败。")
    print("提示：三条自测是 PASS 而引擎步失败时，先分三种情况：")
    print("  1. 缺引擎/端口占用  → run_engine.py --cleanup 后重跑；")
    print("  2. engine M3/UI 报 -32003（或 UI 报只有 15 个工具可见）→ bin 里的 exe 比源码旧"
          "（--agent-write 未生效），需重编；")
    print("  3. engine M1 也红     → 模块没编进二进制（modules_enabled.gen.h 没有 MODULE_AGENTHOST_ENABLED）。")
    return 1


if __name__ == "__main__":
    sys.exit(main())