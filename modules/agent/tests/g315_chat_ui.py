"""g315: capture the agent dock chrome after the square-bubble restyle."""
import os
import shutil
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "benchmarks"))

from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402


def main() -> int:
    project = os.path.join(os.environ.get("TEMP") or ".", "g314_ecology", "project")
    shot_dir = Path(r"D:\godot-master\dsh2-shots")
    shot_dir.mkdir(parents=True, exist_ok=True)
    ok = True

    with V2Engine(exe=DEFAULT_EXE, project=project, token="g315ui", headless=False, timeout=120.0) as engine:
        reply = engine.call("tools/call", {
            "name": "editor.view",
            "arguments": {"action": "screenshot", "space": "window", "save_to": "user://agent/chat-ui.png"},
            "confirm": True,
        })
        payload = reply["result"]["structuredContent"]
        print("screenshot ok:", payload.get("ok"), "code:", payload.get("code"), "data:", str(payload.get("data", {}))[:200])
        if not payload.get("ok"):
            ok = False
        user_dir = Path(os.environ["APPDATA"]) / "Godot" / "app_userdata" / "G314 Ecology" / "agent"
        source = user_dir / "chat-ui.png"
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
