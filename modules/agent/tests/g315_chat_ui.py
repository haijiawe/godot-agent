"""g315: capture the agent dock chrome after the square-bubble restyle."""

import shutil
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "benchmarks"))

from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

BLACK_FRAME_BYTES = 20000


def main() -> int:
    fixture = HERE.parent / "benchmarks" / "fixtures" / "g11-project"
    # Own unique copy of the project: borrowing a fixed directory made this probe
    # depend on whatever an earlier run (or g314) left behind, and a stale locked
    # directory failed copytree with FileExistsError.
    project = Path(tempfile.mkdtemp(prefix="g315_chat_ui_")) / "project"
    shutil.copytree(fixture, project, ignore=shutil.ignore_patterns(".godot"))
    project = str(project)
    shot_dir = Path(r"D:\godot-master\dsh2-shots")
    shot_dir.mkdir(parents=True, exist_ok=True)
    ok = True

    with V2Engine(exe=DEFAULT_EXE, project=project, token="g315ui", headless=False, timeout=120.0) as engine:
        # The window has not drawn its first frame right after the bridge is up; a
        # capture taken then is an all-black image and proves nothing about the dock.
        payload: dict = {}
        for attempt in range(12):
            reply = engine.call(
                "tools/call",
                {
                    "name": "editor.view",
                    "arguments": {"action": "screenshot", "space": "window", "save_to": "user://agent/chat-ui.png"},
                    "confirm": True,
                },
            )
            payload = reply["result"]["structuredContent"]
            data = payload.get("data", {}) if isinstance(payload.get("data"), dict) else {}
            size = int(data.get("bytes") or 0)
            print(f"  capture {attempt}: ok={payload.get('ok')} bytes={size}", flush=True)
            if payload.get("ok") and size >= BLACK_FRAME_BYTES:
                break
            time.sleep(1.0)
        print(
            "screenshot ok:",
            payload.get("ok"),
            "code:",
            payload.get("code"),
            "data:",
            str(payload.get("data", {}))[:200],
        )
        if not payload.get("ok"):
            ok = False
        shot_bytes = int((payload.get("data") or {}).get("bytes") or 0)
        # A 1280x660 all-black frame compresses to a couple of KB; anything above this
        # floor means the editor chrome, and the agent dock with it, actually drew.
        if shot_bytes < BLACK_FRAME_BYTES:
            print(f"FAIL window_never_drew bytes={shot_bytes}")
            ok = False
        # The reply already says where the file landed, so do not guess the project's
        # user:// folder from its display name.
        saved = str(payload.get("data", {}).get("absolute_path") or "")
        source = Path(saved) if saved else Path()
        if source.exists():
            target = shot_dir / "chat-ui-square.png"
            shutil.copy2(source, target)
            print("copied:", target, target.stat().st_size, "bytes")
        else:
            print("missing:", source)
            ok = False

    print("RESULT:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
