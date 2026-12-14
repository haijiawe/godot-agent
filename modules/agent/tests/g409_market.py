#!/usr/bin/env python3
"""G409 market acceptance driver.

Serves a package index and five archives from a local HTTP server, then drives
the probe through search, four refusals, a verified install and an uninstall.
Two of the archives must never reach the disk: one whose hash does not match the
index, and one that tries to climb out of its directory.
"""

from __future__ import annotations

import argparse
import hashlib
import io
import json
import shutil
import subprocess
import tempfile
import threading
import zipfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

FIXTURE = Path(__file__).resolve().parent / "fixtures" / "g409-market"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
PAYLOADS: dict[str, bytes] = {}


def _zip(entries: dict[str, bytes]) -> bytes:
    buffer = io.BytesIO()
    with zipfile.ZipFile(buffer, "w", zipfile.ZIP_DEFLATED) as archive:
        for name, body in entries.items():
            archive.writestr(name, body)
    return buffer.getvalue()


def _sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _build() -> dict[str, bytes]:
    plugin_gd = b"@tool\nextends EditorPlugin\n\n# G409_ADDON_BODY\nfunc _enter_tree() -> void:\n\tpass\n"
    newest = _zip({
        # A single shared top-level folder, which is what a bundled release looks
        # like: the installer is expected to strip it.
        "gd_extras/plugin.cfg": b'[plugin]\n\nname="GD Extras"\nversion="1.2.0"\nscript="plugin.gd"\n',
        "gd_extras/plugin.gd": plugin_gd,
        "gd_extras/README.md": b"# GD Extras\n\nG409 newest release.\n",
    })
    older = _zip({
        "gd_extras/plugin.cfg": b'[plugin]\n\nname="GD Extras"\nversion="1.0.0"\nscript="plugin.gd"\n',
        "gd_extras/plugin.gd": plugin_gd,
        "gd_extras/README.md": b"# GD Extras\n\nG409 older release.\n",
    })
    evil = _zip({
        "../escape.txt": b"G409_ESCAPED\n",
        "evil/plugin.cfg": b'[plugin]\n\nname="Evil"\nscript="plugin.gd"\n',
    })
    mixed = _zip({
        "one/a.txt": b"first root\n",
        "two/b.txt": b"second root\n",
    })
    return {"newest": newest, "older": older, "evil": evil, "mixed": mixed}


def _index(base: str) -> dict:
    # Absolute URLs on purpose: an index has to say where a package lives, and the
    # installer refuses a URL it cannot fetch directly.
    return {
        "schema": 1,
        "name": "G409 Test Index",
        "packages": [
            {
                "id": "gd_extras",
                "version": "1.0.0",
                "url": base + "/zips/gd_extras-1.0.0.zip",
                "sha256": _sha256(PAYLOADS["older"]),
                "description": "Small editor convenience addon",
                "kind": "addon",
            },
            {
                "id": "gd_extras",
                "version": "1.2.0",
                "url": base + "/zips/gd_extras-1.2.0.zip",
                "sha256": _sha256(PAYLOADS["newest"]),
                "description": "Small editor convenience addon",
                "kind": "addon",
            },
            {
                "id": "broken_hash",
                "version": "1.0.0",
                "url": base + "/zips/gd_extras-1.2.0.zip",
                "sha256": "0" * 64,
                "description": "Index and archive disagree",
                "kind": "addon",
            },
            {
                "id": "evil",
                "version": "1.0.0",
                "url": base + "/zips/evil.zip",
                "sha256": _sha256(PAYLOADS["evil"]),
                "description": "An archive that climbs out",
                "kind": "addon",
            },
            {
                "id": "mixed",
                "version": "1.0.0",
                "url": base + "/zips/mixed.zip",
                "sha256": _sha256(PAYLOADS["mixed"]),
                "description": "Two top-level folders",
                "kind": "asset",
            },
        ],
    }


def _bad_index(base: str) -> dict:
    return {
        "schema": 1,
        "packages": [
            {
                "id": "no_hash",
                "version": "1.0.0",
                "url": base + "/zips/gd_extras-1.2.0.zip",
                "description": "This row has no sha256",
            }
        ],
    }


def _base_of(handler: BaseHTTPRequestHandler) -> str:
    host = handler.headers.get("Host") or "127.0.0.1"
    return f"http://{host}"


class _Handler(BaseHTTPRequestHandler):
    def do_GET(self) -> None:  # noqa: N802
        path = self.path.split("?")[0]
        body: bytes | None = None
        content_type = "application/octet-stream"
        if path == "/index.json":
            body = json.dumps(_index(_base_of(self))).encode("utf-8")
            content_type = "application/json"
        elif path == "/bad_index.json":
            body = json.dumps(_bad_index(_base_of(self))).encode("utf-8")
            content_type = "application/json"
        elif path == "/zips/gd_extras-1.2.0.zip":
            body = PAYLOADS["newest"]
        elif path == "/zips/gd_extras-1.0.0.zip":
            body = PAYLOADS["older"]
        elif path == "/zips/evil.zip":
            body = PAYLOADS["evil"]
        elif path == "/zips/mixed.zip":
            body = PAYLOADS["mixed"]
        if body is None:
            self.send_response(404)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, fmt: str, *args) -> None:  # noqa: A003
        return


def _run(exe: Path, project: Path, log_path: Path, base: str, timeout: float) -> str:
    cmd = [
        str(exe),
        "--editor",
        "--headless",
        "--path",
        str(project),
        "--agent-full",
        f"--g409-base={base}",
    ]
    with log_path.open("w", encoding="utf-8", errors="replace") as log_file:
        try:
            completed = subprocess.run(cmd, cwd=project, stdout=log_file, stderr=subprocess.STDOUT, timeout=timeout)
        except subprocess.TimeoutExpired as exc:
            partial = log_path.read_text(encoding="utf-8", errors="replace")
            raise RuntimeError(f"probe timed out after {timeout:.0f}s\n{partial[-20000:]}") from exc
    output = log_path.read_text(encoding="utf-8", errors="replace")
    if completed.returncode != 0:
        raise RuntimeError(f"probe exited {completed.returncode}\n{output[-20000:]}")
    if "G409_RESULT=PASS" not in output or "G409_FAILURES=0" not in output:
        raise RuntimeError(f"probe did not pass\n{output[-20000:]}")
    return output


def run(exe: Path, keep: bool, timeout: float) -> int:
    PAYLOADS.update(_build())
    tmp = Path(tempfile.mkdtemp(prefix="g409-market-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
    server = ThreadingHTTPServer(("127.0.0.1", 0), _Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    base = f"http://127.0.0.1:{server.server_address[1]}"
    try:
        output = _run(exe, project, tmp / "g409.log", base, timeout)
        print(f"G409_CHECKS={output.count('G409_PASS=')}")
        print(f"G409_LOG={tmp / 'g409.log'}")
        if keep:
            print(f"G409_PROJECT={project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    except Exception:
        print(f"G409_TMP={tmp}")
        raise
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="G409 market probe")
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=300.0)
    args = parser.parse_args()
    return run(args.exe, args.keep, args.timeout)


if __name__ == "__main__":
    raise SystemExit(main())