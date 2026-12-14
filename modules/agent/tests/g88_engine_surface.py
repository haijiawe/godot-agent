#!/usr/bin/env python3
"""G88: Skeleton, GI baking and ArrayMesh surface operations.

The test runs against the real external bridge and a real headless editor.
"""

from __future__ import annotations

import argparse
import json
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g88-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g88-token"


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def _connect(port: int, timeout: float = 30.0) -> socket.socket:
    deadline = time.time() + timeout
    last: Exception | None = None
    while time.time() < deadline:
        try:
            sock = socket.create_connection(("127.0.0.1", port), timeout=2.0)
            sock.settimeout(15.0)
            return sock
        except OSError as exc:  # noqa: PERF203 - retry loop
            last = exc
            time.sleep(0.25)
    raise RuntimeError(f"cannot connect: {last}")


class Client:
    def __init__(self, sock: socket.socket) -> None:
        self.sock = sock
        self.file = sock.makefile("rwb")

    def call(self, method: str, params: dict | None = None, request_id: int = 1) -> dict:
        request: dict = {"jsonrpc": "2.0", "id": request_id, "method": method}
        if params is not None:
            request["params"] = params
        self.file.write((json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8"))
        self.file.flush()
        line = self.file.readline()
        if not line:
            raise RuntimeError("bridge closed the connection")
        return json.loads(line.decode("utf-8"))

    def close(self) -> None:
        try:
            self.file.close()
        finally:
            self.sock.close()


def _structured(reply: dict) -> dict:
    return reply.get("result", {}).get("structuredContent", {})


def _tool(client: Client, name: str, arguments: dict, request_id: int, *, confirm: bool = False,
          dry_run: bool = False) -> dict:
    params: dict = {"name": name, "arguments": arguments, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    return _structured(client.call("tools/call", params, request_id))


def _data(result: dict) -> dict:
    return result.get("data", {})


def run_once(exe: Path, keep: bool) -> int:
    failures: list[str] = []
    checks = 0
    request_id = 1

    def check(name: str, condition: bool, detail: object = "") -> None:
        nonlocal checks
        checks += 1
        if not condition:
            failures.append(f"{name}: {detail}")

    def call(name: str, arguments: dict, **kwargs: object) -> dict:
        nonlocal request_id
        request_id += 1
        return _tool(client, name, arguments, request_id, **kwargs)

    port = _free_port()
    tmp = Path(tempfile.mkdtemp(prefix="g88-engine-surface-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    log_path = tmp / "engine.log"
    log = log_path.open("w", encoding="utf-8")
    proc = subprocess.Popen(
        [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--agent-external-port={port}",
            f"--agent-external-token={TOKEN}",
        ],
        cwd=project,
        stdout=log,
        stderr=subprocess.STDOUT,
        text=True,
    )
    client: Client | None = None
    try:
        client = Client(_connect(port))
        init = client.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN}, 1)
        check("initialize", init.get("result", {}).get("serverInfo", {}).get("name") == "godot-agent-v2", init)
        listed = client.call("tools/list", {}, 2)
        names = {item["name"] for item in listed.get("result", {}).get("tools", [])}
        check("tool surface is shaped", len(names) > 0 and all("." in name for name in names), len(names))
        check("skeleton.mutate is visible", "skeleton.mutate" in names, sorted(names)[:8])
        check("gi.bake is visible", "gi.bake" in names, sorted(names)[:8])
        check("runtime.script is visible", "runtime.script" in names, sorted(names)[:8])

        opened = call("scene.open", {"path": "res://main.tscn"})
        check("fixture scene opens", _data(opened).get("path") == "res://main.tscn", opened)

        created = call("scene.mutate", {
            "operations": [{"op": "create", "parent": "/root/Main", "type": "Skeleton3D", "name": "Rig"}],
        })
        check("skeleton node created", _data(created).get("operations") == 1, created)

        empty = call("skeleton.mutate", {"node": "/root/Main/Rig", "action": "get"})
        check("new skeleton has no bones", _data(empty).get("bone_count") == 0, empty)

        dry_bone = call("skeleton.mutate", {
            "node": "/root/Main/Rig", "action": "add_bone", "name": "Root",
            "rest": {"position": [0, 1, 0]},
        }, dry_run=True)
        check("add_bone dry run is reported", _data(dry_bone).get("dry_run") is True and
              _data(dry_bone).get("applied") is False, dry_bone)
        check("add_bone dry run does not mutate", _data(call(
            "skeleton.mutate", {"node": "/root/Main/Rig", "action": "get"})).get("bone_count") == 0, dry_bone)

        root_bone = call("skeleton.mutate", {
            "node": "/root/Main/Rig", "action": "add_bone", "name": "Root",
            "rest": {"position": [0, 1, 0], "scale": [1, 1, 1]},
        })
        check("add root bone", _data(root_bone).get("index") == 0 and
              _data(root_bone).get("bone_count") == 1 and
              _data(root_bone).get("undo_recorded") is True, root_bone)

        tip_bone = call("skeleton.mutate", {
            "node": "/root/Main/Rig", "action": "add_bone", "name": "Tip", "parent": 0,
            "rest": {"position": [0, 2, 0]},
        })
        check("add child bone", _data(tip_bone).get("index") == 1 and
              _data(tip_bone).get("bone_count") == 2, tip_bone)

        rig = call("skeleton.mutate", {"node": "/root/Main/Rig", "action": "get"})
        bones = _data(rig).get("bones", [])
        check("skeleton reports parent", len(bones) == 2 and bones[0].get("name") == "Root" and
              bones[1].get("parent") == 0, _data(rig))
        check("skeleton reports rest", bones[1].get("rest", {}).get("position") == [0.0, 2.0, 0.0], bones)

        undone = call("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("undo removes child bone", _data(call(
            "skeleton.mutate", {"node": "/root/Main/Rig", "action": "get"})).get("bone_count") == 1, undone)
        redone = call("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        check("redo restores child bone", _data(call(
            "skeleton.mutate", {"node": "/root/Main/Rig", "action": "get"})).get("bone_count") == 2, redone)

        posed = call("skeleton.mutate", {
            "node": "/root/Main/Rig", "action": "set", "bone": 1,
            "position": [0, 3, 0], "enabled": False,
        })
        check("set pose and enabled", _data(posed).get("undo_recorded") is True, posed)
        rig = call("skeleton.mutate", {"node": "/root/Main/Rig", "action": "get"})
        posed_bones = _data(rig).get("bones", [])
        check("pose write lands", posed_bones[1].get("pose", {}).get("position") == [0.0, 3.0, 0.0], posed_bones)
        check("enabled write lands", posed_bones[1].get("enabled") is False, posed_bones)

        reset = call("skeleton.mutate", {
            "node": "/root/Main/Rig", "action": "reset", "bone": 1,
        })
        check("reset bone", _data(reset).get("undo_recorded") is True, reset)
        rig = call("skeleton.mutate", {"node": "/root/Main/Rig", "action": "get"})
        reset_bone = _data(rig).get("bones", [{}, {}])[1]
        check("reset returns to rest", reset_bone.get("pose", {}).get("position") == [0.0, 2.0, 0.0], reset_bone)

        skin = call("skeleton.mutate", {"node": "/root/Main/Rig", "action": "skin_create"})
        skin_handle = int(_data(skin).get("handle", 0))
        skin_query = call("resource.query", {"handle": skin_handle})
        check("skin_create returns Skin handle", skin_handle > 0 and
              _data(skin_query).get("type") == "Skin", skin_query)
        check("skin has two binds", _data(skin).get("bind_count") == 2, skin)

        clear_dry = call("skeleton.mutate", {
            "node": "/root/Main/Rig", "action": "clear",
        }, dry_run=True)
        check("skeleton clear dry run", _data(clear_dry).get("would_clear") is True, clear_dry)
        clear_denied = call("skeleton.mutate", {"node": "/root/Main/Rig", "action": "clear"})
        check("skeleton clear needs confirmation", clear_denied.get("code") == "confirmation_required", clear_denied)
        clear = call("skeleton.mutate", {"node": "/root/Main/Rig", "action": "clear"}, confirm=True)
        check("skeleton clear", _data(clear).get("bone_count") == 0, clear)
        call("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("undo restores cleared bones", _data(call(
            "skeleton.mutate", {"node": "/root/Main/Rig", "action": "get"})).get("bone_count") == 2, "undo clear")

        gi_dry = call("gi.bake", {"node": "/root/Main/Voxel", "kind": "voxel"}, dry_run=True)
        check("voxel bake dry run", _data(gi_dry).get("would_bake") is True, gi_dry)
        gi_denied = call("gi.bake", {"node": "/root/Main/Voxel", "kind": "voxel"})
        check("voxel bake needs confirmation", gi_denied.get("code") == "confirmation_required", gi_denied)
        voxel = call("gi.bake", {"node": "/root/Main/Voxel", "kind": "voxel", "subdiv": 64}, confirm=True)
        check("voxel bake succeeds", bool(voxel.get("ok")) and _data(voxel).get("baked") is True, voxel)
        check("voxel bake records undo", _data(voxel).get("undo_recorded") is True, voxel)

        light_dry = call("gi.bake", {
            "node": "/root/Main/Lightmap", "kind": "lightmap",
            "save_path": "res://g88-lightmap.lmbake",
        }, dry_run=True)
        check("lightmap bake dry run", _data(light_dry).get("would_bake") is True, light_dry)
        light_denied = call("gi.bake", {
            "node": "/root/Main/Lightmap", "kind": "lightmap",
            "save_path": "res://g88-lightmap.lmbake",
        })
        check("lightmap bake needs confirmation", light_denied.get("code") == "confirmation_required", light_denied)
        light = call("gi.bake", {
            "node": "/root/Main/Lightmap", "kind": "lightmap",
            "save_path": "res://g88-lightmap.lmbake",
        }, confirm=True)
        check("lightmap bake returns structured result",
              bool(light.get("ok")) or light.get("code") in {"unsupported", "precondition_failed"}, light)
        if light.get("ok"):
            check("lightmap bake reports data", _data(light).get("baked") is True, light)

        mesh = call("mesh.mutate", {"action": "create"})
        mesh_handle = int(_data(mesh).get("handle", 0))
        check("mesh create", mesh_handle > 0, mesh)
        first = call("mesh.mutate", {
            "action": "add_surface", "handle": mesh_handle,
            "arrays": {"vertices": [[0, 0, 0], [1, 0, 0], [0, 1, 0]], "indices": [0, 1, 2]},
        })
        second = call("mesh.mutate", {
            "action": "add_surface", "handle": mesh_handle,
            "arrays": {"vertices": [[0, 0, 1], [1, 0, 1], [0, 1, 1]], "indices": [0, 1, 2]},
        })
        check("mesh has two surfaces", _data(first).get("surface") == 0 and
              _data(second).get("surface") == 1, second)

        material = call("resource.mutate", {"action": "create", "type": "StandardMaterial3D"})
        material_handle = int(_data(material).get("handle", 0))
        check("material created", material_handle > 0, material)
        set_mat = call("mesh.mutate", {
            "action": "set_material", "handle": mesh_handle, "surface": 0,
            "material_handle": material_handle,
        })
        check("mesh set material", bool(set_mat.get("ok")) and _data(set_mat).get("applied") is True, set_mat)
        mesh_get = call("mesh.mutate", {"action": "get", "handle": mesh_handle})
        surfaces = _data(mesh_get).get("surfaces", [])
        check("mesh get reports material", surfaces and surfaces[0].get("material_handle") == material_handle, surfaces)

        remove_dry = call("mesh.mutate", {
            "action": "remove_surface", "handle": mesh_handle, "surface": 0,
        }, dry_run=True)
        check("remove surface dry run", _data(remove_dry).get("would_remove_surface") is True, remove_dry)
        remove_denied = call("mesh.mutate", {
            "action": "remove_surface", "handle": mesh_handle, "surface": 0,
        })
        check("remove surface needs confirmation", remove_denied.get("code") == "confirmation_required", remove_denied)
        removed = call("mesh.mutate", {
            "action": "remove_surface", "handle": mesh_handle, "surface": 0,
        }, confirm=True)
        check("remove surface", bool(removed.get("ok")) and _data(removed).get("surface_count") == 1, removed)

        saved = call("mesh.mutate", {
            "action": "save", "handle": mesh_handle, "path": "res://g88-mesh.tres",
        }, confirm=True)
        check("mesh save", bool(saved.get("ok")), saved)
        reloaded = call("mesh.mutate", {"action": "load", "path": "res://g88-mesh.tres"})
        reloaded_handle = int(_data(reloaded).get("handle", 0))
        reloaded_get = call("mesh.mutate", {"action": "get", "handle": reloaded_handle})
        check("mesh reload keeps surface", _data(reloaded_get).get("surface_count") == 1, reloaded_get)

        print(f"G88 checks={checks} failures={len(failures)}")
        for failure in failures:
            print(f"FAIL {failure}")
        return 0 if not failures else 1
    finally:
        if client is not None:
            try:
                client.call("shutdown", {}, request_id + 1)
            except Exception:
                pass
            client.close()
        try:
            proc.terminate()
            proc.wait(timeout=5)
        except Exception:
            proc.kill()
        log.close()
        if not keep:
            print(f"log: {log_path}")
            shutil.rmtree(tmp, ignore_errors=True)
        else:
            print(f"kept: {tmp}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    return run_once(args.exe, args.keep)


if __name__ == "__main__":
    raise SystemExit(main())
