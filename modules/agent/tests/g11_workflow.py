"""G11: 50-node native workflow acceptance.

The workflow is deliberately the kind of task v1 cannot express as a plan:

  plan -> 50 MeshInstance3D -> material -> save material -> attach to all 50
       -> save scene -> undo both actions -> redo both -> evidence-backed verify

Every acceptance item must cite the call_id of a successful tool call recorded
in the task's own steps. The test also reads the saved .tscn/.tres from disk, so
"saved" is not accepted from the tool's self-report alone.
"""

from __future__ import annotations

import argparse
import json
import shutil
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

FIXTURE = ROOT / "benchmarks" / "fixtures" / "g11-project"
NODES = 50
PREFIX = "G11Node_"


class Checker:
    def __init__(self) -> None:
        self.passed = 0
        self.failed = 0

    def check(self, name: str, condition: bool, detail: object = "") -> None:
        if condition:
            self.passed += 1
            print(f"PASS {name}")
        else:
            self.failed += 1
            print(f"FAIL {name}: {detail}")

    def summary(self) -> int:
        print(f"G11_RESULT={'PASS' if self.failed == 0 else 'FAIL'} PASS={self.passed} FAIL={self.failed}")
        return 0 if self.failed == 0 else 1


def _step(task: dict, step_id: str) -> dict:
    for step in task.get("steps", []):
        if step.get("id") == step_id:
            return step
    raise AssertionError(f"missing step {step_id}")


def _evidence(step: dict) -> list[str]:
    return [str(e.get("call_id")) for e in step.get("evidence", []) if e.get("ok")]


def run(exe: Path, work: Path) -> int:
    project = work / "project"
    shutil.copytree(FIXTURE, project)
    check = Checker()

    with V2Engine(exe=exe, project=project) as engine:
        tools = engine.call("tools/list", {})["result"]["tools"]
        names = {tool["name"] for tool in tools}
        check.check("tools.list has task.verify", "task.verify" in names, sorted(names))
        check.check("tools.list has at least 59 tools", len(names) >= 59, len(names))

        opened = engine.tool("scene.open", {"path": "res://main.tscn"})
        check.check("scene.open applied", opened["data"].get("applied") is True, opened["data"])
        check.check("scene root is Main", opened["data"].get("root") == "/root/Main", opened["data"])

        plan = engine.tool("task.plan", {
            "title": "G11 50-node native workflow",
            "steps": [
                {"id": "s1", "intent": "create 50 MeshInstance3D nodes", "tool": "scene.mutate"},
                {"id": "s2", "intent": "create StandardMaterial3D", "tool": "resource.mutate"},
                {"id": "s3", "intent": "save material to res://g11_material.tres", "tool": "resource.save"},
                {"id": "s4", "intent": "attach material to all 50 nodes", "tool": "scene.mutate"},
                {"id": "s5", "intent": "save the edited scene", "tool": "scene.save"},
                {"id": "s6", "intent": "undo create and attach", "tool": "editor.undo"},
                {"id": "s7", "intent": "redo create and attach", "tool": "editor.undo"},
            ],
            "acceptance": [
                "50 MeshInstance3D nodes exist at /root/Main",
                "material exists with the requested colour",
                "material is saved as res://g11_material.tres",
                "all 50 nodes reference the material",
                "main.tscn is saved with 50 nodes",
                "undo removes all 50 nodes",
                "redo restores all 50 nodes",
            ],
        })["data"]
        check.check("task.plan applied", plan.get("applied") is True, plan)
        check.check("task starts planning", plan.get("state") == "planning", plan.get("state"))
        check.check("task has 7 steps", plan.get("step_count") == 7, plan.get("step_count"))
        check.check("task has 7 acceptance items", plan.get("acceptance_count") == 7, plan.get("acceptance_count"))

        create_ops = [
            {
                "op": "create",
                "parent": "/root/Main",
                "type": "MeshInstance3D",
                "name": f"{PREFIX}{index}",
                "properties": {"position": [index * 0.25, 1.0, 0.0]},
            }
            for index in range(NODES)
        ]
        created = engine.tool("scene.mutate", {"operations": create_ops})
        check.check("create applied 50 operations", created["data"].get("operations") == NODES, created["data"])
        check.check("50 nodes are in the tree", engine.count_nodes(PREFIX) == NODES, engine.count_nodes(PREFIX))
        task = engine.tool("task.status", {})["data"]
        check.check("s1 done after create", _step(task, "s1").get("state") == "done", _step(task, "s1"))
        check.check("s1 evidence is call-" + str(created["call_id"]),
                    _evidence(_step(task, "s1")) == [created["call_id"]], _evidence(_step(task, "s1")))

        material = engine.tool("resource.mutate", {
            "action": "create",
            "type": "StandardMaterial3D",
            "properties": {"albedo_color": [0.2, 0.8, 0.3, 1.0], "roughness": 0.35},
        })["data"]
        handle = int(material.get("handle") or 0)
        check.check("material handle issued", handle > 0, material)
        albedo = material.get("properties", {}).get("albedo_color", [])
        check.check("material albedo is green",
                    len(albedo) >= 3 and all(abs(float(albedo[i]) - [0.2, 0.8, 0.3][i]) < 1e-5 for i in range(3)),
                    albedo)
        task = engine.tool("task.status", {})["data"]
        check.check("s2 done after material create", _step(task, "s2").get("state") == "done", _step(task, "s2"))

        saved_material = engine.tool("resource.save", {
            "handle": handle,
            "path": "res://g11_material.tres",
        }, confirm=True)["data"]
        material_file = project / "g11_material.tres"
        check.check("material saved bytes > 0", int(saved_material.get("bytes") or 0) > 0, saved_material)
        check.check("material file exists", material_file.is_file(), material_file)
        if material_file.is_file():
            material_text = material_file.read_text(encoding="utf-8")
            check.check("material file has albedo_color", "albedo_color" in material_text, material_text[:120])
            check.check("material file has green", "0.2, 0.8, 0.3" in material_text or "0.2, 0.8, 0.3, 1" in material_text, material_text[:160])
        task = engine.tool("task.status", {})["data"]
        check.check("s3 done after material save", _step(task, "s3").get("state") == "done", _step(task, "s3"))

        attach_ops = [
            {
                "op": "set",
                "node": f"/root/Main/{PREFIX}{index}",
                "properties": {"material_override": {"handle": handle}},
            }
            for index in range(NODES)
        ]
        attached = engine.tool("scene.mutate", {"operations": attach_ops})
        check.check("attach applied 50 operations", attached["data"].get("operations") == NODES, attached["data"])
        first = engine.tool("scene.query", {
            "root": f"/root/Main/{PREFIX}0",
            "depth": 0,
            "include_properties": True,
        })["data"]["nodes"][0]
        material_value = str((first.get("properties") or {}).get("material_override", ""))
        check.check("first node references g11_material.tres", "g11_material.tres" in material_value, material_value)
        task = engine.tool("task.status", {})["data"]
        check.check("s4 done after attach", _step(task, "s4").get("state") == "done", _step(task, "s4"))

        saved_scene = engine.tool("scene.save", {}, confirm=True)["data"]
        scene_file = project / "main.tscn"
        scene_text = scene_file.read_text(encoding="utf-8") if scene_file.is_file() else ""
        check.check("scene.save reports saved", saved_scene.get("saved") is True, saved_scene)
        check.check("scene.save reports clean", saved_scene.get("dirty_after") is False, saved_scene)
        check.check("main.tscn exists", scene_file.is_file(), scene_file)
        check.check("main.tscn has 50 nodes", scene_text.count(PREFIX) == NODES, scene_text.count(PREFIX))
        check.check("main.tscn references material", "g11_material.tres" in scene_text, scene_text[:200])
        task = engine.tool("task.status", {})["data"]
        check.check("s5 done after scene save", _step(task, "s5").get("state") == "done", _step(task, "s5"))

        undo = engine.tool("editor.undo", {"mode": "undo", "steps": 2})["data"]
        check.check("undo applied 2 actions", undo.get("steps_applied") == 2, undo)
        check.check("undo removed 50 nodes", engine.count_nodes(PREFIX) == 0, engine.count_nodes(PREFIX))
        task = engine.tool("task.status", {})["data"]
        check.check("s6 done after undo", _step(task, "s6").get("state") == "done", _step(task, "s6"))

        redo = engine.tool("editor.undo", {"mode": "redo", "steps": 2})["data"]
        check.check("redo applied 2 actions", redo.get("steps_applied") == 2, redo)
        check.check("redo restored 50 nodes", engine.count_nodes(PREFIX) == NODES, engine.count_nodes(PREFIX))
        task = engine.tool("task.status", {})["data"]
        check.check("s7 done after redo", _step(task, "s7").get("state") == "done", _step(task, "s7"))

        check.check("task is verifying", task.get("state") == "verifying", task.get("state"))
        check.check("all 7 steps are done", all(s.get("state") == "done" for s in task.get("steps", [])),
                    [(s.get("id"), s.get("state")) for s in task.get("steps", [])])
        ids = {s.get("id"): _evidence(s) for s in task.get("steps", [])}
        check.check("every step has evidence", all(len(v) == 1 for v in ids.values()), ids)

        results = [
            {"index": index, "passed": True, "evidence_call_ids": _evidence(step),
             "note": f"G11 workflow check for {step.get('id')}"}
            for index, step in enumerate(task.get("steps", []))
        ]
        verified = engine.tool("task.verify", {"task_id": task.get("task_id"), "results": results})["data"]
        check.check("task.verify reaches done", verified.get("state") == "done", verified)
        check.check("all 7 acceptance items passed", verified.get("acceptance_passed") == 7, verified.get("acceptance_passed"))
        check.check("acceptance evidence is preserved",
                    all(item.get("evidence") for item in verified.get("acceptance", [])), verified.get("acceptance"))
        after = engine.tool("task.status", {})["data"]
        check.check("task.status confirms done", after.get("state") == "done", after.get("state"))

        # A second verify must be rejected: done is not silently re-openable.
        reply = engine.call("tools/call", {
            "name": "task.verify",
            "arguments": {"task_id": after.get("task_id"), "results": []},
            "dry_run": False,
        })
        structured = reply["result"]["structuredContent"]
        check.check("verify after done is rejected", structured.get("code") == "precondition_failed", structured)

        nodes = engine.tool("scene.query", {"root": "/root/Main", "depth": 1})["data"]["nodes"]
        meshes = [n for n in nodes if str(n.get("name", "")).startswith(PREFIX) and n.get("type") == "MeshInstance3D"]
        check.check("all 50 nodes are MeshInstance3D", len(meshes) == NODES, len(meshes))

    return check.summary()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"engine not found: {args.exe}", file=sys.stderr)
        return 2
    work = Path(tempfile.mkdtemp(prefix="g11-workflow-"))
    try:
        print(f"WORK={work}")
        return run(args.exe, work)
    finally:
        if args.keep:
            print(f"KEPT={work}")
        else:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
