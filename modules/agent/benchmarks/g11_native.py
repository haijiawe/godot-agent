"""G11: same-machine v1/v2 native benchmark.

Compares the two engines on equal high-level operations:

* batch create N MeshInstance3D nodes (v1 scene.node.create count=N,
  v2 scene.mutate with N create operations)
* undo the whole batch (one action in both)
* redo the whole batch
* repeated scene reads (dispatch round-trip)

Both drivers use the same fixture, the same node count and the same Python
client process. Measured time is the client round-trip, because it is the only
clock available on both versions; each result also records the engine-reported
elapsed_ms when the engine provides one. This intentionally includes transport:
v1 uses WebSocket JSON-RPC, v2 uses NDJSON JSON-RPC, and that difference is part
of the architecture under test.

Usage:
  python benchmarks/g11_native.py --v1-root ../godot-agent-main
  python benchmarks/g11_native.py --v2-exe <engine> --v1-exe <engine> --nodes 100
"""

from __future__ import annotations

import argparse
import json
import shutil
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path

from g11_v2 import DEFAULT_EXE, ROOT, V2Engine, percentile, sha256_file

FIXTURE = ROOT / "benchmarks" / "fixtures" / "g11-project"
DEFAULT_V1_ROOT = ROOT.parent / "godot-agent-main"


def _git_head(root: Path) -> str:
    try:
        out = subprocess.run(
            ["git", "rev-parse", "--short", "HEAD"],
            cwd=root,
            capture_output=True,
            text=True,
            check=False,
        )
        return out.stdout.strip() if out.returncode == 0 else "unknown"
    except OSError:
        return "unknown"


def _summary(values: list[float]) -> dict:
    if not values:
        return {"count": 0}
    return {
        "count": len(values),
        "min_us": round(min(values), 1),
        "p50_us": round(percentile(values, 50), 1),
        "p95_us": round(percentile(values, 95), 1),
        "p99_us": round(percentile(values, 99), 1),
        "max_us": round(max(values), 1),
        "mean_us": round(statistics.fmean(values), 1),
    }


class V1Engine:
    def __init__(self, v1_root: Path, exe: Path, project: Path, token: str = "dev") -> None:
        self.v1_root = v1_root
        self.exe = exe
        self.project = project
        self.token = token
        self.port = 0
        self.ws = None
        self.rpc = None
        self.state = None
        self.common = None

    def __enter__(self) -> "V1Engine":
        from g11_v2 import free_port

        self.port = free_port()
        sys.path.insert(0, str(self.v1_root / "benchmarks"))
        sys.path.insert(0, str(self.v1_root / "tests" / "integration"))
        import common as v1_common  # noqa: PLC0415

        self.common = v1_common
        self.state = v1_common.start_engine(
            str(self.exe),
            self.project,
            scene=self.project / "main.tscn",
            port=self.port,
            write=True,
        )
        try:
            self.ws, self.rpc, _client = v1_common.connect("127.0.0.1", self.port)
            v1_common.hello(self.rpc)
            self.tool("editor.scene.open", {"path": "res://main.tscn"})
            self._wait_root()
        except Exception:
            self.__exit__(None, None, None)
            raise
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        if self.ws is not None:
            try:
                self.ws.close()
            except Exception:
                pass
            self.ws = None
            self.rpc = None
        if self.state is not None and self.common is not None:
            self.common.stop_engine(self.state, self.port)
            self.state = None

    def _raw(self, name: str, args: dict, **extra) -> dict:
        params = {"name": name, "args": args, "timeout_ms": 30000}
        params.update(extra)
        return self.rpc.call("tools.call", params, 30000)

    def tool(self, name: str, args: dict, *, confirm: bool = False) -> dict:
        try:
            return self._raw(name, args)
        except Exception as exc:  # noqa: BLE001
            data = getattr(exc, "data", None) or {}
            token = data.get("confirm_token") if isinstance(data, dict) else None
            if getattr(exc, "code", None) == -32012 and token:
                return self._raw(name, args, confirm=token)
            raise

    def measure(self, name: str, args: dict) -> tuple[dict, float]:
        import time

        started = time.perf_counter_ns()
        result = self.tool(name, args)
        return result, (time.perf_counter_ns() - started) / 1000.0

    def _wait_root(self) -> None:
        import time

        for _ in range(100):
            try:
                env = self.tool("scene.tree.get", {"depth": 0})
                if (env.get("result") or {}).get("root_path") == "/root/Main":
                    return
            except Exception:
                pass
            time.sleep(0.1)
        raise RuntimeError("v1 edited scene did not open")

    def count_nodes(self, prefix: str) -> int:
        env = self.tool("scene.tree.get", {
            "depth": 1,
            "filter": {"name_contains": prefix},
            "limit": 5000,
        })
        return int((env.get("result") or {}).get("total_matched") or 0)


def _bench_v1(v1_root: Path, exe: Path, project: Path, nodes: int, rounds: int) -> dict:
    batch_create: list[float] = []
    batch_undo: list[float] = []
    batch_redo: list[float] = []
    reads: list[float] = []
    engine_ms: dict[str, list[float]] = {"create": [], "undo": [], "redo": []}
    with V1Engine(v1_root, exe, project) as engine:
        import time

        time.sleep(2.0)  # let the editor finish its first project scan
        for _ in range(100):
            engine.measure("scene.tree.get", {"depth": 0})
        for _ in range(300):
            _, us = engine.measure("scene.tree.get", {"depth": 0})
            reads.append(us)
        for round_index in range(rounds):
            prefix = f"G11V1_{round_index}_"
            env, us = engine.measure("scene.node.create", {
                "type": "MeshInstance3D",
                "name": prefix,
                "count": nodes,
            })
            batch_create.append(us)
            engine_ms["create"].append(float(env.get("ms") or 0))
            got = engine.count_nodes(prefix)
            if got != nodes:
                raise RuntimeError(f"v1 create expected {nodes}, got {got}")
            env, us = engine.measure("editor.undo", {"steps": 1, "agent_only": True})
            batch_undo.append(us)
            engine_ms["undo"].append(float(env.get("ms") or 0))
            got = engine.count_nodes(prefix)
            if got != 0:
                raise RuntimeError(f"v1 undo left {got} nodes")
            env, us = engine.measure("editor.redo", {"steps": 1, "agent_only": True})
            batch_redo.append(us)
            engine_ms["redo"].append(float(env.get("ms") or 0))
            got = engine.count_nodes(prefix)
            if got != nodes:
                raise RuntimeError(f"v1 redo expected {nodes}, got {got}")
            engine.tool("editor.undo", {"steps": 1, "agent_only": True})
            if engine.count_nodes(prefix) != 0:
                raise RuntimeError("v1 cleanup undo failed")
    return {
        "batch_create": _summary(batch_create),
        "batch_undo": _summary(batch_undo),
        "batch_redo": _summary(batch_redo),
        "read_dispatch": _summary(reads),
        "engine_ms": {key: _summary([v * 1000.0 for v in values]) for key, values in engine_ms.items()},
        "calls": {"create": 1, "undo": 1, "redo": 1},
    }


def _bench_v2(exe: Path, project: Path, nodes: int, rounds: int, create_mode: str) -> dict:
    batch_create: list[float] = []
    batch_undo: list[float] = []
    batch_redo: list[float] = []
    reads: list[float] = []
    engine_ms: dict[str, list[float]] = {"create": [], "undo": [], "redo": []}
    with V2Engine(exe=exe, project=project) as engine:
        import time

        engine.tool("scene.open", {"path": "res://main.tscn"})
        time.sleep(2.0)  # same settling window as v1
        for _ in range(100):
            engine.measure("scene.query", {"root": "/root/Main", "depth": 0})
        for _ in range(300):
            _, us = engine.measure("scene.query", {"root": "/root/Main", "depth": 0})
            reads.append(us)
        for round_index in range(rounds):
            prefix = f"G11V2_{round_index}_"
            if create_mode == "compact":
                operations = [{
                    "op": "create",
                    "parent": "/root/Main",
                    "type": "MeshInstance3D",
                    "count": nodes,
                    "name_prefix": prefix,
                }]
            else:
                operations = [
                    {
                        "op": "create",
                        "parent": "/root/Main",
                        "type": "MeshInstance3D",
                        "name": f"{prefix}{index}",
                    }
                    for index in range(nodes)
                ]
            env, us = engine.measure("scene.mutate", {"operations": operations})
            batch_create.append(us)
            engine_ms["create"].append(float(env.get("elapsed_ms") or 0))
            got = engine.count_nodes(prefix)
            if got != nodes:
                raise RuntimeError(f"v2 create expected {nodes}, got {got}")
            env, us = engine.measure("editor.undo", {"mode": "undo", "steps": 1})
            batch_undo.append(us)
            engine_ms["undo"].append(float(env.get("elapsed_ms") or 0))
            got = engine.count_nodes(prefix)
            if got != 0:
                raise RuntimeError(f"v2 undo left {got} nodes")
            env, us = engine.measure("editor.undo", {"mode": "redo", "steps": 1})
            batch_redo.append(us)
            engine_ms["redo"].append(float(env.get("elapsed_ms") or 0))
            got = engine.count_nodes(prefix)
            if got != nodes:
                raise RuntimeError(f"v2 redo expected {nodes}, got {got}")
            engine.tool("editor.undo", {"mode": "undo", "steps": 1})
            if engine.count_nodes(prefix) != 0:
                raise RuntimeError("v2 cleanup undo failed")
        external_stats = engine.external_stats()
    return {
        "batch_create": _summary(batch_create),
        "batch_undo": _summary(batch_undo),
        "batch_redo": _summary(batch_redo),
        "read_dispatch": _summary(reads),
        "engine_ms": {key: _summary([v * 1000.0 for v in values]) for key, values in engine_ms.items()},
        "calls": {"create": 1, "undo": 1, "redo": 1},
        "external_stats": external_stats,
    }


def _ratio(v2: dict, v1: dict, key: str) -> float | None:
    left = (v2.get(key) or {}).get("p50_us")
    right = (v1.get(key) or {}).get("p50_us")
    if not left or not right:
        return None
    return round(float(left) / float(right), 3)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--v1-root", type=Path, default=DEFAULT_V1_ROOT)
    parser.add_argument("--v1-exe", type=Path, default=None)
    parser.add_argument("--v2-exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--nodes", type=int, default=100, help="1..100 (v1 scene.node.create count limit)")
    parser.add_argument("--rounds", type=int, default=30)
    parser.add_argument("--v2-create-mode", choices=("objects", "compact"), default="objects",
                        help="v2 scene.mutate create shape; compact uses count/name_prefix")
    parser.add_argument("--out", type=Path, default=ROOT / "benchmarks" / "g11_results.json")
    args = parser.parse_args()

    if not 1 <= args.nodes <= 100:
        print("--nodes must be 1..100 (v1 count cap)", file=sys.stderr)
        return 2
    if args.rounds < 1:
        print("--rounds must be >= 1", file=sys.stderr)
        return 2
    v1_exe = args.v1_exe or (args.v1_root / "dist" / "godot.windows.editor.x86_64.console.exe")
    for label, path in (("v1 root", args.v1_root), ("v1 exe", v1_exe), ("v2 exe", args.v2_exe)):
        if not path.exists():
            print(f"{label} not found: {path}", file=sys.stderr)
            return 2

    temp_root = Path(tempfile.mkdtemp(prefix="g11-native-"))
    try:
        result: dict = {
            "suite": "g11_native_compare",
            "nodes": args.nodes,
            "rounds": args.rounds,
            "fixture_sha256": sha256_file(FIXTURE / "main.tscn"),
            "engines": {},
            "v2_create_mode": args.v2_create_mode,
        }
        for label, engine_exe, runner in (
            ("v1", v1_exe, lambda project: _bench_v1(args.v1_root, v1_exe, project, args.nodes, args.rounds)),
            ("v2", args.v2_exe, lambda project: _bench_v2(args.v2_exe, project, args.nodes, args.rounds, args.v2_create_mode)),
        ):
            project = temp_root / label / "project"
            project.parent.mkdir(parents=True, exist_ok=True)
            shutil.copytree(FIXTURE, project)
            data = runner(project)
            data["exe"] = engine_exe.name
            data["exe_sha256"] = sha256_file(engine_exe)
            data["exe_bytes"] = engine_exe.stat().st_size
            data["commit"] = _git_head(args.v1_root if label == "v1" else ROOT)
            result["engines"][label] = data
            mode = f" mode={args.v2_create_mode}" if label == "v2" else ""
            print(f"{label}{mode}: create p50={data['batch_create']['p50_us']}us "
                  f"undo p50={data['batch_undo']['p50_us']}us "
                  f"read p50={data['read_dispatch']['p50_us']}us")
        v1 = result["engines"]["v1"]
        v2 = result["engines"]["v2"]
        result["ratios_v2_over_v1"] = {
            "batch_create_p50": _ratio(v2, v1, "batch_create"),
            "batch_undo_p50": _ratio(v2, v1, "batch_undo"),
            "batch_redo_p50": _ratio(v2, v1, "batch_redo"),
            "read_dispatch_p50": _ratio(v2, v1, "read_dispatch"),
        }
        result["machine"] = {
            "host": subprocess.run(["hostname"], capture_output=True, text=True).stdout.strip(),
            "python": sys.version.split()[0],
            "cpu_count": __import__("os").cpu_count(),
        }
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(json.dumps(result, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        print(f"WROTE {args.out}")
        print(json.dumps(result["ratios_v2_over_v1"], indent=2))
        return 0
    finally:
        shutil.rmtree(temp_root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
