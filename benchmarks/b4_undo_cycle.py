"""b4_undo_cycle.py — 一次 create → set → delete → undo → redo 的真实成本。

现在有 `editor.redo` 了，所以脚本测的是真正的撤销/重做栈：

    create → set → delete → undo（节点回来）→ redo（节点再次消失）→ undo2（又回来）

`redo` 必须是栈上前一步的重做，不是"再执行一次 delete"。为了不只看计数器，
redo 之后会调 `scene.node.get` 断言节点确实不在；undo2 之后再断言 position
回到 (1,2,3)。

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
    samples = {k: [] for k in ("create", "set", "delete", "undo", "redo", "undo2")}
    trips = {k: [] for k in samples}
    undo_seqs: list[int] = []

    try:
        _ws, rpc, _wc = common.connect(args.host, args.port)
        info = common.hello(rpc)
        caps = set(info.get("capabilities") or [])
        missing = {"scene.write", "editor.undo", "editor.redo"} - caps
        if missing:
            common.die([f"本次会话缺少能力位 {sorted(missing)}，无法测写/撤销/重做。",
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

                # 真 redo：从栈上重做刚才那一步 delete，不是再发一次 delete。
                env, trip = _call(rpc, "editor.redo", {"steps": 1, "agent_only": True})
                samples["redo"].append(float(env.get("ms") or 0))
                trips["redo"].append(trip)
                if ((env.get("result") or {}).get("redone") != 1):
                    raise RuntimeError(f"redo 没有重做 1 个动作：{env!r}")

                # 计数器说重做了不算数：节点必须真的再次消失。
                gone = False
                try:
                    _call(rpc, "scene.node.get", {
                        "handle": handle, "properties": ["position"], "include_defaults": True,
                    })
                except Exception:  # noqa: BLE001  redo 后句柄应失效
                    gone = True
                if not gone:
                    raise RuntimeError("redo 之后 scene.node.get 仍能读到节点，重做没生效")

                env, trip = _call(rpc, "editor.undo", {"steps": 1, "agent_only": True})
                samples["undo2"].append(float(env.get("ms") or 0))
                trips["undo2"].append(trip)

                env, _trip = _call(rpc, "scene.node.get", {
                    "handle": handle, "properties": ["position"], "include_defaults": True,
                })
                pos = _pos(env)
                if pos != (1, 2, 3):
                    raise RuntimeError(f"undo2 后 position 不是 (1,2,3)：{pos!r}")

                # 收尾：把 node 和 create/set 两个动作都撤掉（如果 undo2 只撤 delete，
                # 还剩 set 与 create；多撤两步直到没有 agent 动作）。
                for _ in range(4):
                    try:
                        env, _trip = _call(rpc, "editor.undo", {"steps": 1, "agent_only": True})
                    except Exception:  # noqa: BLE001  nothing_to_undo 是正常终点
                        break
                    if ((env.get("result") or {}).get("undone") != 1):
                        break
                print("  ✓ create/set/delete/undo/redo/undo2 全部通过")
            except Exception as e:  # noqa: BLE001
                failures.append(f"round {i + 1}: {type(e).__name__}: {e}")
                print(f"  ✗ {failures[-1]}")

        print("\n=== 汇总（引擎自报 ms / 客户端 trip ms）===")
        names = ("create", "set", "delete", "undo", "redo", "undo2")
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
            "note": "redo 是 editor.redo 从栈上重做；redo 后 node.get 必须失败，undo2 后 position 必须回到 (1,2,3)。",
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
