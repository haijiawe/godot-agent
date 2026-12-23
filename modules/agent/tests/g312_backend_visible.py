"""G312: backend writes must be visible in the editor, not only on disk.

Project settings are the clearest case: writing project.godot changes the game
but nothing on screen. After this change the settings dialog opens on the key
that changed, so the run reads as a backend action instead of a silent file edit.
"""

from __future__ import annotations

import json
import shutil
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "benchmarks"))

from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PROJECT_TEXT = """config_version=5

[application]

config/name="G312 Backend"
"""


def tool(engine: V2Engine, name: str, arguments: dict, *, confirm: bool = False) -> dict:
    params: dict = {"name": name, "arguments": arguments}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"ok": False, "code": "rpc_error", "message": str(reply["error"])}
    return reply["result"]["structuredContent"]


def main() -> int:
    root = Path(tempfile.mkdtemp(prefix="g312-backend-"))
    project = root / "project"
    project.mkdir(parents=True)
    (project / "project.godot").write_text(PROJECT_TEXT, encoding="utf-8")

    checks: list[tuple[str, bool, object]] = []
    try:
        with V2Engine(exe=DEFAULT_EXE, project=project, token="g312", headless=False, timeout=90.0) as engine:
            time.sleep(1.0)
            written = tool(
                engine,
                "project.setting",
                {"action": "set", "setting": "application/config/description", "value": "backend visible"},
                confirm=True,
            )
            actions = [a.get("kind") for a in written.get("data", {}).get("editor_actions", [])]
            checks.append(("setting_write_ok", written.get("code") == "ok", written.get("code")))
            checks.append(("setting_raises_settings_dialog", "project_settings" in actions, actions))

            dialogs = tool(engine, "editor.ui_query", {"action": "dialogs", "limit": 100})
            titles = [n.get("title") for n in dialogs.get("data", {}).get("nodes", [])]
            checks.append(("settings_dialog_visible", any("Project Settings" in (t or "") for t in titles), titles))

            closed = tool(
                engine,
                "editor.ui_act",
                {"action": "dialog", "target": "Project Settings", "value": "cancel"},
                confirm=True,
            )
            checks.append(("settings_dialog_closes", closed.get("code") == "ok", closed.get("code")))

            export = tool(engine, "export.preset", {"action": "list"})
            acts = [a.get("kind") for a in export.get("data", {}).get("editor_actions", [])]
            checks.append(("export_raises_dialog", "export_dialog" in acts, acts))

            dialogs2 = tool(engine, "editor.ui_query", {"action": "dialogs", "limit": 100})
            titles2 = [n.get("title") for n in dialogs2.get("data", {}).get("nodes", [])]
            checks.append(("export_dialog_visible", any("Export" in (t or "") for t in titles2), titles2))

            imported = tool(engine, "resource.import_settings", {"action": "import", "all": True}, confirm=True)
            # The editor filesystem scan runs asynchronously on startup; wait for
            # it rather than racing the precondition check on slower machines.
            for _ in range(50):
                if imported.get("code") != "precondition_failed":
                    break
                time.sleep(0.2)
                imported = tool(engine, "resource.import_settings", {"action": "import", "all": True}, confirm=True)
            acts = [a.get("kind") for a in imported.get("data", {}).get("editor_actions", [])]
            checks.append((
                "import_rescans_filesystem",
                "filesystem_rescan" in acts,
                {"code": imported.get("code"), "actions": acts},
            ))

            # The file behind it must really carry the value, otherwise the dialog
            # is just decoration.
            text = (project / "project.godot").read_text(encoding="utf-8")
            checks.append(("value_persisted", "backend visible" in text, "description" in text))
    finally:
        shutil.rmtree(root, ignore_errors=True)

    passed = 0
    for name, ok, detail in checks:
        print(f"{'PASS' if ok else 'FAIL'} {name}: {json.dumps(detail, ensure_ascii=False, default=str)[:200]}")
        passed += 1 if ok else 0
    print(f"{passed}/{len(checks)} PASS")
    return 0 if passed == len(checks) else 1


if __name__ == "__main__":
    raise SystemExit(main())
