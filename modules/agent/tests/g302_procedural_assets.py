#!/usr/bin/env python3
"""G302: procedural textures and sounds.

Pins what a prototype actually needs to stop looking unfinished:
image.generate produces a decodable PNG, audio.generate produces a stream the
engine can load, both refuse to clobber silently, and dry-run stays off disk.
"""

from __future__ import annotations

import argparse
import base64
import shutil
import struct
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PASSED = 0
FAILED = 0


def check(name: str, condition: bool, detail: object = "") -> None:
    global PASSED, FAILED
    if condition:
        PASSED += 1
        print(f"PASS {name}")
    else:
        FAILED += 1
        print(f"FAIL {name} {detail}")


def call(engine: V2Engine, name: str, args: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
    params = {"name": name, "arguments": args, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"ok": False, "code": "rpc_error", "message": str(reply["error"]), "data": {}}
    return reply["result"]["structuredContent"]


def png_size(path: Path) -> tuple[int, int]:
    raw = path.read_bytes()[:24]
    if not raw.startswith(b"\x89PNG\r\n\x1a\n") or len(raw) < 24:
        return 0, 0
    return struct.unpack(">II", raw[16:24])


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--headful", action="store_true", help="use a windowed editor so the import actually runs")
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g302-proc-"))
    project = root / "project"
    project.mkdir(parents=True)
    (project / "project.godot").write_text(
        'config_version=5\n\n[application]\n\nconfig/name="G302"\n', encoding="utf-8"
    )

    bricks = project / "art" / "bricks.png"

    try:
        with V2Engine(exe=args.exe, project=project, token="g302", headless=not args.headful) as engine:
            first = call(engine, "image.generate", {"kind": "bricks", "width": 512, "height": 512, "cell": 32})
            check("image_saved", first["ok"] is True and first["data"].get("saved") is True, first)
            check("image_path_default", first["data"].get("path") == "res://art/bricks.png", first["data"].get("path"))
            preview = first["data"].get("preview", {})
            encoded = str(preview.get("base64", ""))
            check("preview_is_png_base64", encoded.startswith("iVBOR"), encoded[:16])
            check("preview_scaled", preview.get("width", 0) <= 384 and preview.get("height", 0) <= 384, preview)
            check("file_on_disk", bricks.exists())
            check("png_dimensions", png_size(bricks) == (512, 512), png_size(bricks))
            check("png_nonempty", bricks.stat().st_size > 1_000, bricks.stat().st_size)
            check("png_import_queued", first["data"].get("import_queued") is True, first["data"])
            if args.headful:
                # Only a windowed editor actually runs the import pass; in
                # headless mode the queue is reported but never drained.
                deadline = time.time() + 10
                while time.time() < deadline and not (project / "art" / "bricks.png.import").exists():
                    time.sleep(0.2)
                check("png_imported", (project / "art" / "bricks.png.import").exists(),
                      (project / "art" / "bricks.png.import").exists())

            loaded = call(engine, "image.mutate", {"action": "load", "path": "res://art/bricks.png"})
            check("engine_decodes_png", loaded["ok"] is True and "handle" in loaded["data"], loaded)

            for kind in ("gradient", "stars", "checker", "tiles"):
                out = call(engine, "image.generate", {"kind": kind, "width": 256, "height": 256})
                check(f"image_kind_{kind}", out["ok"] is True and out["data"].get("saved") is True, out)

            stars = project / "art" / "stars.png"
            check("kinds_differ", stars.exists() and stars.stat().st_size != bricks.stat().st_size,
                  (bricks.stat().st_size, stars.stat().st_size))

            dup = call(engine, "image.generate", {"kind": "bricks"})
            check("refuse_without_overwrite", dup["ok"] is False and dup["code"] == "precondition_failed", dup)

            dry = call(engine, "image.generate", {"kind": "bricks", "overwrite": True}, dry_run=True)
            check("dry_run_would_save", dry["data"].get("would_save") is True, dry["data"])

            bad = call(engine, "image.generate", {"kind": "nope"})
            check("reject_unknown_kind", bad["ok"] is False and bad["code"] == "invalid_params", bad)

            coin = call(engine, "audio.generate", {"kind": "coin", "duration_ms": 300})
            check("sound_tres_saved", coin["ok"] is True and coin["data"].get("saved") is True, coin)
            tres = project / "audio" / "coin.tres"
            check("sound_file_exists", tres.exists())
            body = tres.read_text(encoding="utf-8")
            check("sound_is_audiostreamwav", "AudioStreamWAV" in body, body[:120])
            check("sound_has_data", "data = PackedByteArray(" in body, body[:120])
            check("sound_size_sane", tres.stat().st_size > 20_000, tres.stat().st_size)
            check("sound_frames_reported", coin["data"].get("frames") == 13230, coin["data"].get("frames"))

            wav = call(engine, "audio.generate", {"kind": "wave", "format": "wav", "duration_ms": 200})
            wav_path = project / "audio" / "wave.wav"
            check("wav_saved", wav["ok"] is True and wav_path.exists(), wav)
            header = wav_path.read_bytes()[:12]
            check("wav_riff_header", header[:4] == b"RIFF" and header[8:12] == b"WAVE", header)

            loop = call(engine, "audio.generate", {"kind": "wave", "loop": True})
            check("wave_loop_allowed", loop["ok"] is True and loop["data"].get("loop") is True, loop)
            bad_loop = call(engine, "audio.generate", {"kind": "click", "loop": True})
            check("oneshot_loop_rejected", bad_loop["ok"] is False and bad_loop["code"] == "invalid_params", bad_loop)

            mismatch = call(engine, "audio.generate", {"kind": "hit", "format": "wav"})
            check("format_extension_mismatch_rejected_default_path_ok", mismatch["ok"] is True, mismatch)
            explicit = call(engine, "audio.generate", {"kind": "hit", "format": "wav", "path": "res://audio/hit.tres"})
            check("explicit_mismatch_rejected", explicit["ok"] is False and explicit["code"] == "invalid_params", explicit)
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print(f"G302_CHECKS={PASSED + FAILED}")
    print(f"G302_PASSED={PASSED}")
    print(f"G302_FAILED={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
