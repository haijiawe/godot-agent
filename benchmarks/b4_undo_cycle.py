"""b4_undo_cycle.py — 一次 create → set → delete → undo 的真实成本。

为什么不是"undo/redo 周期"：
引擎当前只暴露 `editor.undo`，没有 `editor.redo` 工具（`specs/tools/scene.toml`
里只有 undo）。所以本脚本测的是：

    create → set → delete → undo（节点回来）→ 再 delete（重做等价操作）→ undo

第二步 delete 是**新动作**，不是从 redo 栈弹出；结果里字段名用 `redo_equiv`，
不把它冒充成 redo。等以后有 `editor.redo`，这个脚本再加真 redo 分支。

用法：
    python benchmarks/b4_undo_cycle.py --start --exe <console.exe>
    python benchmarks/b4_undo_cycle.py --port 4141 --rounds 3
    python benchmarks/b4_undo_cycle.py --start --exe <console.exe> --json .work/b4_undo_cycle.json

退出码：0 报告 / 1 有断言失败 / 2 环境没准备好。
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


def _call(rpc, name: str, args: dict, timeout_ms: int = 30000, **envelope):
    params = {"name": name, "args": args, "timeout_ms": timeout_ms}
    params.update(envelope)
    t0 = time.perf_counter_ns()
    env = rpc.call("tools.call", params, timeout_ms)
    trip_ms = (time.perf_counter_ns() - t0) / 1e6
    if not isinstance(env, dict):
        raise RuntimeError(f"{name} 回包不是对象：{env!r}")
    if not env.get("ok"):
        raise RuntimeError(f"{name} 失败：{json.dumps(env, ensure_ascii=False)[:500]}")
    return env, trip_ms


def _pos(env: dict):
    props = ((env.get("result") or {}).get("properties") or {})
    pos = props.get("position")
    if isinstance(pos, dict):
        return (pos.get("x"), pos.get("y"), pos.get("z"))
    return None


def _summ(vals_ms):
    return common.summarize([v * 1000.0 for v in vals_ms])


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="create/set/delete 的 undo 周期")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=4141)
    ap.add_argument("--rounds", type=int, default=1)
    ap.add_argument("--start", action="store_true", help="自己起引擎（否则连已在跑的）")
    ap.add_argument("--exe", default=None)
    ap.add_argument("--project", default="examples/demo-project")
    ap.add_argument("--json", default=None)
    args = ap.parse_args(argv)

    if args.rounds < 1:
        print("--rounds 至少 1", file=sys.stderr)
        return 2

    state = None
    if args.start:
        exe = common.require_engine_exe(args.exe, "b4_undo_cycle --start")
        project = (common.REPO / args.project).resolve()
        # headless 编辑器不会自动打开场景。没有 edited scene 时 create 即使成功，
        # undo 也会回 precondition_failed（no_edited_scene）——位置参数必须给。
        scene = project / "main.tscn"
        state = common.start_engine(exe, project, scene=scene if scene.is_file() else None,
                                    port=args.port, write=True)

    failures: list[str] = []
    samples = {k: [] for k in ("create", "set", "delete", "undo", "redo_equiv", "undo2")}
    trips = {k: [] for k in samples}
    undo_seqs: list[int] = []

    try:
        _ws, rpc, _wc = common.connect(args.host, args.port)
        info = common.hello(rpc)
        caps = set(info.get("capabilities") or [])
        missing = {"scene.write", "editor.undo"} - caps
        if missing:
            common.die([f"本次会话缺少能力位 {sorted(missing)}，无法测写/撤销。",
                        "  起引擎时加 --agent-write，或连一个已开写的端口。"])

        # headless 下位置参数不保证把场景设成 edited scene（实测 undo 仍回
        # no_edited_scene）。显式开一次，后面的 UndoRedo 才有宿主。
        try:
            _call(rpc, "editor.scene.open", {"path": "res://main.tscn"})
            print("  已打开 res://main.tscn")
        except Exception as e:  # noqa: BLE001
            common.die([f"打开场景失败：{type(e).__name__}: {e}",
                        "  b4 必须在有 edited scene 的会话里跑。"])

        for i in range(args.rounds):
            name = f"B4Probe{i}_{int(time.time() * 1000) % 100000}"
            print(f"\n=== round {i + 1}/{args.rounds}：{name} ===")
            try:
                env, trip = _call(rpc, "scene.node.create",
                                  {"type": "Node3D", "name": name})
                samples["create"].append(float(env.get("ms") or 0))
                trips["create"].append(trip)
                handle = ((env.get("result") or {}).get("handles") or [None])[0]
                if not isinstance(handle, int):
                    raise RuntimeError(f"create 没回整数句柄：{env!r}")
                seq = env.get("undo_seq")
                if isinstance(seq, int):
                    undo_seqs.append(seq)

                env, trip = _call(rpc, "scene.node.set",
                                  {"handle": handle, "properties": {"position": [1, 2, 3]}})
                samples["set"].append(float(env.get("ms") or 0))
                trips["set"].append(trip)

                env, trip = _call(rpc, "scene.node.delete", {"handle": handle})
                samples["delete"].append(float(env.get("ms") or 0))
                trips["delete"].append(trip)
                seq = env.get("undo_seq")
                if isinstance(seq, int):
                    undo_seqs.append(seq)

                env, trip = _call(rpc, "editor.undo", {"steps": 1, "agent_only": True})
                samples["undo"].append(float(env.get("ms") or 0))
                trips["undo"].append(trip)
                if ((env.get("result") or {}).get("undone") != 1):
                    raise RuntimeError(f"undo 没有撤销 1 个动作：{env!r}")

                env, trip = _call(rpc, "scene.node.get", {
                    "handle": handle, "properties": ["position"], "include_defaults": True,
                })
                pos = _pos(env)
                if pos != (1, 2, 3):
                    raise RuntimeError(f"undo 后 position 不是 (1,2,3)：{pos!r}")

                # redo 等价：再删一次（新 action），不冒充 redo 栈
                env, trip = _call(rpc, "scene.node.delete", {"handle": handle})
                samples["redo_equiv"].append(float(env.get("ms") or 0))
                trips["redo_equiv"].append(trip)

                env, trip = _call(rpc, "editor.undo", {"steps": 1, "agent_only": True})
                samples["undo2"].append(float(env.get("ms") or 0))
                trips["undo2"].append(trip)

                # 收尾：把 node 和 create/set 两个动作都撤掉（如果 undo2 只撤 delete，
                # 还剩 set 与 create；多撤两步直到没有 agent 动作）。
                for _ in range(4):
                    try:
                        env, _trip = _call(rpc, "editor.undo", {"steps": 1, "agent_only": True})
                    except Exception:  # noqa: BLE001  nothing_to_undo 是正常终点
                        break
                    if ((env.get("result") or {}).get("undone") != 1):
                        break
                print("  ✓ create/set/delete/undo/重做等价/undo2 全部通过")
            except Exception as e:  # noqa: BLE001
                failures.append(f"round {i + 1}: {type(e).__name__}: {e}")
                print(f"  ✗ {failures[-1]}")

        print("\n=== 汇总（引擎自报 ms / 客户端 trip ms）===")
        names = ("create", "set", "delete", "undo", "redo_equiv", "undo2")
        for key in names:
            s = _summ(samples[key])
            t = _summ(trips[key])
            print(f"  {key:11s} n={s.get('count', 0):2d}  "
                  f"engine p50={s.get('p50_us', 0) / 1000:.3f}ms  "
                  f"trip p50={t.get('p50_us', 0) / 1000:.3f}ms  "
                  f"trip p95={t.get('p95_us', 0) / 1000:.3f}ms")
        print(f"  undo_seq: {undo_seqs}")

        doc = {
            "suite": "undo_cycle",
            "rounds": args.rounds,
            "failures": failures,
            "engine_ms": {k: _summ(v) for k, v in samples.items()},
            "trip_ms": {k: _summ(v) for k, v in trips.items()},
            "undo_seqs": undo_seqs,
            "machine": common.machine_info(),
            "engine": common.recorded_engine_version(args.exe),
            "note": "redo_equiv 是再次 delete 的新动作，不是 editor.redo；当前没有该工具。",
        }
        out = Path(args.json) if args.json else (common.RESULT_DIR / "b4_undo_cycle.json")
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(json.dumps(doc, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        print(f"  结果写入 {out}")
        return 1 if failures else 0
    finally:
        if state is not None:
            common.stop_engine(state, args.port)


if __name__ == "__main__":
    raise SystemExit(main())
