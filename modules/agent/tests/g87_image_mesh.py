#!/usr/bin/env python3
"""G87: Image/Texture and ArrayMesh semantic editing.

The test goes through the real external bridge and checks that image pixels can
be created, edited, textured and saved, and that an ArrayMesh surface can be
built, inspected, saved and converted to a trimesh shape.
"""

from __future__ import annotations

import argparse
import base64
import json
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g7-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g87-token"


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


def run_once(exe: Path, keep: bool) -> int:
    failures: list[str] = []
    checks = 0

    def check(name: str, condition: bool, detail: object = "") -> None:
        nonlocal checks
        checks += 1
        if not condition:
            failures.append(f"{name}: {detail}")

    port = _free_port()
    tmp = Path(tempfile.mkdtemp(prefix="g87-image-mesh-"))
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
        check("image.mutate is visible", "image.mutate" in names, sorted(names)[:8])
        check("mesh.mutate is visible", "mesh.mutate" in names, sorted(names)[:8])

        image = _tool(client, "image.mutate", {
            "action": "create", "width": 4, "height": 3, "format": "rgba8",
            "color": "#112233ff",
        }, 3)
        image_data = image.get("data", {})
        image_handle = int(image_data.get("handle", 0))
        check("image create ok", bool(image.get("ok")) and image_handle > 0, image)
        check("image create metadata", image_data.get("width") == 4 and image_data.get("height") == 3 and
              image_data.get("format") == "rgba8", image_data)
        check("image create records no undo", image_data.get("undo_recorded") is False, image_data)

        image_get = _tool(client, "image.mutate", {
            "action": "get", "handle": image_handle, "region": {"x": 0, "y": 0, "width": 1, "height": 1},
        }, 4)
        image_get_data = image_get.get("data", {})
        pixels = image_get_data.get("pixels", [])
        check("image get returns pixel region", len(pixels) == 1 and pixels[0].get("color", {}).get("hex") == "#112233ff",
              image_get_data)

        pixel_set = _tool(client, "image.mutate", {
            "action": "set_pixels", "handle": image_handle,
            "pixels": [{"x": 0, "y": 0, "color": "#ff0000ff"}, {"x": 3, "y": 2, "color": [0.0, 0.0, 1.0, 1.0]}],
        }, 5)
        check("image set_pixels ok", bool(pixel_set.get("ok")) and pixel_set.get("data", {}).get("count") == 2, pixel_set)
        pixel_read = _tool(client, "image.mutate", {
            "action": "get", "handle": image_handle,
            "region": {"x": 0, "y": 0, "width": 4, "height": 3},
        }, 6)
        pixel_values = pixel_read.get("data", {}).get("pixels", [])
        check("image set_pixels lands", len(pixel_values) == 12 and
              pixel_values[0].get("color", {}).get("hex") == "#ff0000ff" and
              pixel_values[-1].get("color", {}).get("hex") == "#0000ffff", pixel_read.get("data", {}))

        filled = _tool(client, "image.mutate", {
            "action": "fill", "handle": image_handle, "color": "#ff0000ff",
        }, 7)
        filled_read = _tool(client, "image.mutate", {
            "action": "get", "handle": image_handle, "region": {"x": 0, "y": 0, "width": 4, "height": 3},
        }, 8)
        check("image fill ok", bool(filled.get("ok")) and
              filled_read.get("data", {}).get("pixels", [{}])[0].get("color", {}).get("hex") == "#ff0000ff",
              filled_read.get("data", {}))

        rect_fill = _tool(client, "image.mutate", {
            "action": "fill_rect", "handle": image_handle, "rect": {"x": 0, "y": 0, "width": 2, "height": 3}, "color": "#0000ffff",
        }, 9)
        rect_read = _tool(client, "image.mutate", {
            "action": "get", "handle": image_handle, "region": {"x": 0, "y": 0, "width": 4, "height": 1},
        }, 10)
        check("image fill_rect ok", bool(rect_fill.get("ok")) and
              rect_read.get("data", {}).get("pixels", [{}])[0].get("color", {}).get("hex") == "#0000ffff" and
              rect_read.get("data", {}).get("pixels", [{}, {}, {}, {}])[3].get("color", {}).get("hex") == "#ff0000ff",
              rect_read.get("data", {}))

        flipped = _tool(client, "image.mutate", {
            "action": "flip", "handle": image_handle, "axis": "x",
        }, 11)
        flipped_read = _tool(client, "image.mutate", {
            "action": "get", "handle": image_handle, "region": {"x": 0, "y": 0, "width": 4, "height": 1},
        }, 12)
        check("image flip x", bool(flipped.get("ok")) and
              flipped_read.get("data", {}).get("pixels", [{}])[0].get("color", {}).get("hex") == "#ff0000ff" and
              flipped_read.get("data", {}).get("pixels", [{}, {}, {}, {}])[3].get("color", {}).get("hex") == "#0000ffff",
              flipped_read.get("data", {}))

        resized = _tool(client, "image.mutate", {
            "action": "resize", "handle": image_handle, "width": 8, "height": 6, "interpolation": "nearest",
        }, 13)
        check("image resize", resized.get("data", {}).get("width") == 8 and resized.get("data", {}).get("height") == 6,
              resized.get("data", {}))
        _tool(client, "image.mutate", {
            "action": "resize", "handle": image_handle, "width": 4, "height": 3, "interpolation": "nearest",
        }, 14)

        converted = _tool(client, "image.mutate", {
            "action": "convert", "handle": image_handle, "format": "rgb8",
        }, 15)
        check("image convert format", converted.get("data", {}).get("format") == "rgb8", converted.get("data", {}))
        _tool(client, "image.mutate", {
            "action": "convert", "handle": image_handle, "format": "rgba8",
        }, 16)

        mipmapped = _tool(client, "image.mutate", {"action": "mipmaps", "handle": image_handle}, 17)
        check("image generate mipmaps", bool(mipmapped.get("ok")) and mipmapped.get("data", {}).get("mipmaps") is True,
              mipmapped.get("data", {}))

        dry = _tool(client, "image.mutate", {
            "action": "set_pixels", "handle": image_handle,
            "pixels": [{"x": 1, "y": 1, "color": "#ffffffff"}],
        }, 18, dry_run=True)
        dry_read = _tool(client, "image.mutate", {
            "action": "get", "handle": image_handle, "region": {"x": 1, "y": 1, "width": 1, "height": 1},
        }, 19)
        check("image dry run is reported", dry.get("data", {}).get("dry_run") is True and
              dry.get("data", {}).get("applied") is False, dry)
        check("image dry run does not mutate", dry_read.get("data", {}).get("pixels", [{}])[0].get("color", {}).get("hex") != "#ffffffff", dry_read.get("data", {}))

        texture = _tool(client, "image.mutate", {"action": "texture", "handle": image_handle}, 20)
        texture_handle = int(texture.get("data", {}).get("handle", 0))
        texture_query = _tool(client, "resource.query", {"handle": texture_handle}, 21)
        check("image texture creates ImageTexture", bool(texture.get("ok")) and texture_handle > 0 and
              texture_query.get("data", {}).get("type") == "ImageTexture", texture_query)

        save_denied = _tool(client, "image.mutate", {
            "action": "save", "handle": image_handle, "path": "res://g87-pixels.png",
        }, 22)
        check("image save needs confirmation", save_denied.get("code") == "confirmation_required", save_denied)
        saved = _tool(client, "image.mutate", {
            "action": "save", "handle": image_handle, "path": "res://g87-pixels.png",
        }, 23, confirm=True)
        saved_path = project / "g87-pixels.png"
        check("image save ok", bool(saved.get("ok")) and saved.get("data", {}).get("saved") is True and saved_path.exists(), saved)
        check("image save is a PNG", saved_path.read_bytes()[:8] == b"\x89PNG\r\n\x1a\n", saved_path.read_bytes()[:8])
        loaded = _tool(client, "image.mutate", {"action": "load", "path": "res://g87-pixels.png"}, 24)
        check("image load PNG", bool(loaded.get("ok")) and loaded.get("data", {}).get("width") == 4 and
              loaded.get("data", {}).get("height") == 3, loaded)

        mesh = _tool(client, "mesh.mutate", {"action": "create"}, 25)
        mesh_handle = int(mesh.get("data", {}).get("handle", 0))
        check("mesh create ok", bool(mesh.get("ok")) and mesh_handle > 0 and mesh.get("data", {}).get("surface_count") == 0, mesh)
        surface = _tool(client, "mesh.mutate", {
            "action": "add_surface", "handle": mesh_handle, "primitive": "triangles",
            "surface_name": "G87Triangle",
            "arrays": {
                "vertices": [[0, 0, 0], [1, 0, 0], [0, 1, 0]],
                "normals": [[0, 0, 1], [0, 0, 1], [0, 0, 1]],
                "uvs": [[0, 0], [1, 0], [0, 1]],
                "indices": [0, 1, 2],
            },
        }, 26)
        check("mesh add_surface ok", bool(surface.get("ok")) and surface.get("data", {}).get("surface_count") == 1, surface)
        mesh_get = _tool(client, "mesh.mutate", {"action": "get", "handle": mesh_handle, "include_arrays": True}, 27)
        mesh_data = mesh_get.get("data", {})
        surfaces = mesh_data.get("surfaces", [])
        check("mesh get surface metadata", bool(mesh_get.get("ok")) and len(surfaces) == 1 and
              surfaces[0].get("vertex_count") == 3 and surfaces[0].get("index_count") == 3, mesh_get)
        check("mesh get surface arrays", len(surfaces[0].get("arrays", {}).get("vertices", [])) == 3 and
              surfaces[0].get("name") == "G87Triangle", surfaces[0])
        bad_surface = _tool(client, "mesh.mutate", {
            "action": "add_surface", "handle": mesh_handle, "arrays": {"vertices": []},
        }, 28)
        check("mesh rejects empty vertices", bad_surface.get("code") == "invalid_params", bad_surface)

        mesh_save_denied = _tool(client, "mesh.mutate", {
            "action": "save", "handle": mesh_handle, "path": "res://g87-mesh.tres",
        }, 29)
        check("mesh save needs confirmation", mesh_save_denied.get("code") == "confirmation_required", mesh_save_denied)
        mesh_saved = _tool(client, "mesh.mutate", {
            "action": "save", "handle": mesh_handle, "path": "res://g87-mesh.tres",
        }, 30, confirm=True)
        mesh_path = project / "g87-mesh.tres"
        check("mesh save ok", bool(mesh_saved.get("ok")) and mesh_saved.get("data", {}).get("saved") is True and mesh_path.exists(), mesh_saved)
        mesh_query = _tool(client, "resource.query", {"path": "res://g87-mesh.tres"}, 31)
        mesh_query_handle = int(mesh_query.get("data", {}).get("handle", 0))
        check("saved mesh loads as ArrayMesh", mesh_query.get("data", {}).get("type") == "ArrayMesh", mesh_query)
        reloaded = _tool(client, "mesh.mutate", {"action": "get", "handle": mesh_query_handle}, 32)
        check("saved mesh keeps its surface", reloaded.get("data", {}).get("surface_count") == 1, reloaded)

        shape = _tool(client, "mesh.mutate", {"action": "trimesh_shape", "handle": mesh_handle}, 33)
        shape_handle = int(shape.get("data", {}).get("handle", 0))
        shape_query = _tool(client, "resource.query", {"handle": shape_handle}, 34)
        check("mesh trimesh shape", bool(shape.get("ok")) and shape_query.get("data", {}).get("type") == "ConcavePolygonShape3D", shape_query)

        clear_denied = _tool(client, "mesh.mutate", {"action": "clear", "handle": mesh_handle}, 35)
        check("mesh clear needs confirmation", clear_denied.get("code") == "confirmation_required", clear_denied)
        cleared = _tool(client, "mesh.mutate", {"action": "clear", "handle": mesh_handle}, 36, confirm=True)
        check("mesh clear ok", bool(cleared.get("ok")) and cleared.get("data", {}).get("surface_count") == 0, cleared)
        return 0

    except Exception as exc:  # noqa: BLE001 - test driver reports the exception
        failures.append(f"exception: {exc}")
        return 1
    finally:
        if client is not None:
            client.close()
        proc.terminate()
        try:
            proc.wait(timeout=8)
        except subprocess.TimeoutExpired:
            proc.kill()
        log.close()
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)
        if failures:
            print(f"G87_IMAGE_MESH=FAIL checks={checks} failed={len(failures)}")
            for failure in failures:
                print(f"FAIL {failure}")
        else:
            print(f"G87_IMAGE_MESH=PASS checks={checks}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    return run_once(args.exe, args.keep)


if __name__ == "__main__":
    sys.exit(main())
