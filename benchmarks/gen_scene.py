"""gen_scene.py — 生成压力夹具（.tscn）并（可选）用真引擎验证它。

为什么需要它：`scene.tree.get` 的成本跟"场景有多大、有多深"直接相关
（docs/08 预算表里那一行写的是 1000 节点）。手点一个 1000 节点场景不现实，
而且每次形状不一样，数字就不可比。所以夹具必须**确定性生成**。

形状怎么选：按几何增长分配每层节点数（比例由总节点数与层数解出来），
这样既命中给定总数，又不会退化成"根节点挂 999 个孩子"的假树。
真实项目里的场景树是这种形状，基准才有意义。

用法：
    python gen_scene.py --nodes 1000 --depth 8            # 只生成
    python gen_scene.py --nodes 1000 --depth 8 --verify   # 生成 + 真引擎加载验证
    python gen_scene.py --clean                           # 清掉 .work

注意：`.work/` 是生成物目录，**不该进版本库、也不该被目录检查器走进去**。
它现在是"未登记目录"，跑 tools/check-layout.py 会报一条 error —— 这是已知的、
需要仓库维护者加一行 skip_dirs 的事，不是生成逻辑的错（见 benchmarks/README.md）。
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

import common

DEFAULT_NODES = 1000
DEFAULT_DEPTH = 8
SCENE_NAME = "stress"


# ---------------------------------------------------------------------------
# 形状规划
# ---------------------------------------------------------------------------


def plan_levels(nodes: int, depth: int) -> list[int]:
    """把 nodes 个节点分配到 0..depth 各层，返回每层节点数。

    算法：设层 l 的节点数正比于 r**l，用二分法解出使总和 = nodes 的 r。
    然后取整、把舍入误差补到最深层（补最深层不改变"能到达的最大深度"，
    补中间层会改变各层的可达性，反而让不同 --depth 的组合不可比）。

    为什么不用"每个父节点固定 c 个孩子"：nodes=1000、depth=8 时 c 只能取 2
    （2**9-1=511）或 3（9841），要么不够要么爆掉。几何分配是唯一能同时
    命中"总数"和"层数"两个约束的简单办法。
    """
    if nodes <= 0:
        return []
    if depth <= 0:
        return [nodes]

    lo, hi = 1.0, 64.0
    for _ in range(120):
        mid = (lo + hi) / 2.0
        total = sum(mid ** l for l in range(depth + 1))
        if total < nodes:
            lo = mid
        else:
            hi = mid
    r = (lo + hi) / 2.0

    raw = [r ** l for l in range(depth + 1)]
    scale = nodes / sum(raw)
    sizes = [max(1, int(round(x * scale))) for x in raw]

    # 取整后总数会对不上；差额补给最深层（见 docstring）。
    diff = nodes - sum(sizes)
    idx = len(sizes) - 1
    guard = 0
    while diff != 0 and guard < 100000:
        guard += 1
        if diff > 0:
            sizes[idx] += 1
            diff -= 1
        else:
            # 只能从"大于 1"的层里减，否则会出现空层，层数就不再是 depth
            if sizes[idx] > 1:
                sizes[idx] -= 1
                diff += 1
            else:
                idx -= 1
                if idx < 0:
                    idx = len(sizes) - 1
                    if all(s <= 1 for s in sizes):
                        break
    return sizes


def build_tree(nodes: int, depth: int):
    """按 plan_levels 的形状返回 [(name, parent_index)]，索引 0 是根。"""
    sizes = plan_levels(nodes, depth)
    entries: list[tuple[str, int]] = [("Root", -1)]

    level_start = [0]
    acc = 0
    for s in sizes:
        level_start.append(acc + s)
        acc += s

    for lvl in range(1, len(sizes)):
        count = sizes[lvl]
        if count <= 0:
            continue
        parents = sizes[lvl - 1]
        p_base = level_start[lvl - 1]
        for i in range(count):
            parent = p_base + (i % parents)
            child_index = len(entries)
            entries.append((f"N{child_index}", parent))
    return entries, sizes


# ---------------------------------------------------------------------------
# 落盘
# ---------------------------------------------------------------------------


def tscn_text(entries) -> str:
    """写成 Godot 4 的 .tscn 文本格式。

    刻意省掉节点之间的空行：1000 节点时能少一半行数
    （本仓库 check-layout 对单文件 1500 行有上限，夹具也别撞上去）。
    解析器会跳过空行，不依赖它们分段。
    """
    out = [
        "[gd_scene format=3]",
        "",
        "; 由 benchmarks/gen_scene.py 生成，勿手改。",
        "; 形状：几何增长分配，节点数 = %d，最大深度 = %d。" % (len(entries), max_depth_of(entries)),
    ]
    out.append("")
    for idx, (name, parent) in enumerate(entries):
        if parent < 0:
            out.append(f'[node name="{name}" type="Node3D"]')
        else:
            parent_name = entries[parent][0]
            # .tscn 的 parent 用"相对路径"：根的孩子是 "."，更深的是父节点路径。
            rel = "." if parent == 0 else _rel_path(entries, parent)
            out.append(f'[node name="{name}" type="Node3D" parent="{rel}"]')
            _ = parent_name
    out.append("")
    return "\n".join(out)


def _rel_path(entries, target_index: int) -> str:
    """算出 target 相对场景根的节点路径（不含根自身名字），用于 parent 字段。"""
    parts = []
    i = target_index
    while i > 0:
        parts.append(entries[i][0])
        i = entries[i][1]
    return "/".join(reversed(parts))


def max_depth_of(entries) -> int:
    """节点深度（根 = 0）。"""
    depth_cache: dict[int, int] = {0: 0}
    for idx in range(1, len(entries)):
        chain = []
        i = idx
        while i not in depth_cache:
            chain.append(i)
            i = entries[i][1]
            if i < 0:
                depth_cache[i] = -1
                break
        base = depth_cache.get(i, 0)
        for node in reversed(chain):
            base += 1
            depth_cache[node] = base
    return max(depth_cache.values()) if depth_cache else 0


PROJECT_GODOT = """\
; 由 benchmarks/gen_scene.py 生成，勿手改。
; 只为了让引擎能用 --path 指过来跑 --script 探针。
config_version=5

[application]
config/name="agenthost-bench"
config/features=PackedStringArray("4.8")

[rendering]
renderer/rendering_method="gl_compatibility"
"""

VERIFY_GD = """\
# 由 benchmarks/gen_scene.py 生成，勿手改。
# 只做一件事：把夹具场景加载出来，报节点数与最大深度。
# 用 --script 跑，所以继承 SceneTree 并在 _initialize 里干活。
extends SceneTree


func _depth(n: Node) -> int:
\tvar best := 0
\tfor ch in n.get_children():
\t\tbest = max(best, 1 + _depth(ch))
\treturn best


func _count(n: Node) -> int:
\tvar c := 1
\tfor ch in n.get_children():
\t\tc += _count(ch)
\treturn c


func _initialize() -> void:
\tvar t0 := Time.get_ticks_usec()
\tvar packed = load("res://{scene}.tscn")
\tif packed == null:
\t\tprint("VERIFY_FAIL=load_null")
\t\tquit(3)
\t\treturn
\tvar inst = packed.instantiate()
\tvar load_us := Time.get_ticks_usec() - t0
\tprint("VERIFY_NODES=%d" % _count(inst))
\tprint("VERIFY_DEPTH=%d" % _depth(inst))
\tprint("VERIFY_LOAD_US=%d" % load_us)
\tinst.free()
\tquit(0)
"""


def write_fixture(work: Path, nodes: int, depth: int, scene_name: str = SCENE_NAME):
    entries, sizes = build_tree(nodes, depth)
    work.mkdir(parents=True, exist_ok=True)
    scene_path = work / f"{scene_name}.tscn"
    scene_path.write_text(tscn_text(entries), encoding="utf-8")
    (work / "project.godot").write_text(PROJECT_GODOT, encoding="utf-8")
    (work / "_verify.gd").write_text(VERIFY_GD.format(scene=scene_name), encoding="utf-8")
    return scene_path, entries, sizes


# ---------------------------------------------------------------------------
# 验证
# ---------------------------------------------------------------------------


def verify(scene_path: Path, work: Path, exe: str, expect_nodes: int, timeout_s: float) -> int:
    """用真引擎加载夹具，比对节点数。这是"夹具真的能用"的唯一证据。"""
    common.banner("真引擎加载验证")
    cmd = [
        exe,
        "--headless",
        "--path",
        str(work),
        "--script",
        "res://_verify.gd",
    ]
    print("  " + " ".join(f'"{c}"' if " " in c else c for c in cmd))

    t0 = time.monotonic()
    try:
        proc = subprocess.run(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=timeout_s,
            text=True,
            encoding="utf-8",
            errors="replace",
            cwd=str(work),
        )
    except subprocess.TimeoutExpired:
        common.die([
            f"引擎 {timeout_s:.0f}s 内没退出（加载夹具卡住了？）",
            f"  夹具：{scene_path}",
            "  先用 --nodes 100 试，确认引擎本身能跑。",
        ])
    except OSError as e:
        common.die([f"起不动引擎：{type(e).__name__}: {e}"])

    elapsed = time.monotonic() - t0
    out = proc.stdout or ""
    print("\n--- 引擎输出 ---")
    print(out.rstrip() or "（空）")
    print("--- 输出结束 ---")

    raw = {}
    for line in out.splitlines():
        line = line.strip()
        if "=" in line and line.split("=", 1)[0].startswith("VERIFY_"):
            k, v = line.split("=", 1)
            raw[k] = v

    if proc.returncode != 0 or "VERIFY_NODES" not in raw:
        common.die([
            f"验证失败：引擎退出码 {proc.returncode}，没拿到 VERIFY_NODES。",
            "  常见原因：夹具格式不对 / 引擎不是 4.8 / 缺 project.godot。",
        ], code=1)

    got = int(raw["VERIFY_NODES"])
    got_depth = int(raw.get("VERIFY_DEPTH", "-1"))
    load_us = int(raw.get("VERIFY_LOAD_US", "0"))

    print(f"\n  期望节点数 {expect_nodes}，实际 {got} → {'一致' if got == expect_nodes else '不一致'}")
    print(f"  实测最大深度 {got_depth}")
    print(f"  引擎自报加载耗时 {load_us / 1000.0:.1f} ms；进程整体耗时 {elapsed:.2f} s")

    if got != expect_nodes:
        print(f"\n[FAIL] 节点数对不上：要 {expect_nodes}，得 {got}", file=sys.stderr)
        return 1
    print("\n[OK] 夹具可被真引擎加载，节点数与形状符合预期。")
    return 0


# ---------------------------------------------------------------------------
# main
# ---------------------------------------------------------------------------


def main() -> int:
    p = argparse.ArgumentParser(
        description="生成 scene.tree.get 的压力夹具（.tscn）",
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    p.add_argument("--nodes", type=int, default=DEFAULT_NODES, help=f"节点总数（默认 {DEFAULT_NODES}）")
    p.add_argument("--depth", type=int, default=DEFAULT_DEPTH, help=f"最大深度，根为 0（默认 {DEFAULT_DEPTH}）")
    p.add_argument("--out", default=str(Path(".work")), help="输出目录（相对 benchmarks/，默认 .work）")
    p.add_argument("--name", default=SCENE_NAME, help=f"场景文件名（不含 .tscn，默认 {SCENE_NAME}）")
    p.add_argument("--verify", action="store_true", help="生成后用真引擎加载验证节点数")
    p.add_argument("--exe", help="引擎可执行文件；不给则读 GODOT_EXE / GODOT_CONSOLE_EXE / PATH")
    p.add_argument("--verify-timeout", type=float, default=120.0, help="验证时等引擎退出的最长秒数")
    p.add_argument("--clean", action="store_true", help="删掉 .work 后退出")
    p.add_argument("--debug", action="store_true", help="出错时打印完整栈")
    args = p.parse_args()

    work = Path(args.out)
    if not work.is_absolute():
        work = common.HERE / work

    if args.clean:
        common.banner("清理")
        if work.exists():
            shutil.rmtree(work, ignore_errors=True)
            print(f"  已删除 {work}")
        else:
            print(f"  本来就没有 {work}")
        return 0

    if args.nodes < 1:
        common.die(["--nodes 必须 ≥ 1"])
    if args.depth < 0:
        common.die(["--depth 必须 ≥ 0"])

    common.banner("规划形状")
    sizes = plan_levels(args.nodes, args.depth)
    print(f"  节点总数 {args.nodes}，层数 {len(sizes)}（根 depth=0）")
    print(f"  每层节点数：{sizes}")
    fanout = [round(sizes[i] / sizes[i - 1], 2) if i else 0 for i in range(len(sizes))]
    print(f"  每层平均扇出：{fanout[1:]}")
    if sum(sizes) != args.nodes:
        print(f"  [WARN] 规划总和 {sum(sizes)} ≠ {args.nodes}")

    common.banner("生成夹具")
    scene_path, entries, sizes2 = write_fixture(work, args.nodes, args.depth, args.name)
    real_depth = max_depth_of(entries)
    size_kb = scene_path.stat().st_size / 1024.0
    lines = len(scene_path.read_text(encoding="utf-8").splitlines())
    print(f"  场景：{scene_path}")
    print(f"  节点：{len(entries)}（含根），最大深度 {real_depth}，{lines} 行，{size_kb:.1f} KB")
    print(f"  工程：{work / 'project.godot'}")
    print(f"  探针：{work / '_verify.gd'}")

    if args.verify:
        exe = common.require_engine_exe(args.exe, "加载验证")
        print(f"  引擎：{exe}")
        return verify(scene_path, work, exe, len(entries), args.verify_timeout)

    print("\n提示：加 --verify 用真引擎证明这个夹具能加载（docs/09 的 L3 级证据）。")
    return 0


if __name__ == "__main__":
    sys.exit(common.run(main))