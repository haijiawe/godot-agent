# -*- coding: utf-8 -*-
"""G236 real-model probe for PDF, audio, and video attachments.

This is a capability probe, not a deterministic gate. It drives the same
``agent/ui_command ask`` path as the Workbench and records two separate facts:

* transport: did the engine send the attachment and did the gateway accept it?
* understanding: did the model answer from the attachment's content?

The current local gateway exposes text/vision DeepSeek models only. PDF/audio
bytes may reach the gateway, but the model can refuse to read them; video is
rejected by the router. Those cases print ``UNSUPPORTED_BY_MODEL`` and exit 0
so the probe does not become a permanently red CI job. Engine-side failures
exit 1.

Run only while the user's local gateway is listening. Model configuration is
read from EditorSettings in memory and never written back.
"""
from __future__ import annotations

import argparse
import re
import shutil
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

FIXTURES = REPO / "tests" / "fixtures" / "g236-media"

CASES = [
    {
        "label": "pdf",
        "file": "secret.pdf",
        "prompt": "只根据 PDF 内容回答：里面的 secret word 是什么？只回答一个英文单词。",
        "expect": ["banana"],
    },
    {
        "label": "audio",
        "file": "secret.wav",
        "prompt": "只根据音频内容回答：里面的 secret word 是什么？只回答一个英文单词。",
        "expect": ["banana"],
    },
    {
        "label": "video",
        "file": "secret.mp4",
        "prompt": "只根据视频内容回答：视频前半段和后半段的主色分别是什么？只回答两个简体中文颜色词。",
        "expect": ["红", "蓝"],
    },
]

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
parser.add_argument("--headless", action="store_true")
parser.add_argument("--settings-file", type=Path,
                    help="optional Godot editor_settings-*.tres; reads agent/llm/* into memory only")
args = parser.parse_args()

transport_ok = 0
understanding_ok = 0
unsupported: list[str] = []
failures: list[str] = []


def record(name: str, condition: bool, detail: object = "") -> None:
    print(f"{'PASS' if condition else 'FAIL'} {name} {detail}")


def wait_done(engine: V2Engine, timeout: float = 120.0) -> dict:
    deadline = time.monotonic() + timeout
    last: dict = {}
    while time.monotonic() < deadline:
        reply = engine.call("agent/ui_state", {})
        last = reply.get("result", reply) if isinstance(reply, dict) else {}
        llm = last.get("llm", {}) if isinstance(last, dict) else {}
        if isinstance(llm, dict) and llm.get("phase") in {"done", "failed"}:
            return llm
        time.sleep(0.2)
    return last.get("llm", last) if isinstance(last, dict) else last


def ui(engine: V2Engine, payload: dict) -> dict:
    reply = engine.call("agent/ui_command", payload)
    if "error" in reply:
        raise RuntimeError(f"ui_command: {reply['error']}")
    return reply["result"]


def read_llm_options(path: Path) -> dict:
    """Read agent/llm/* from a Godot editor settings file without printing values."""
    text = path.read_text(encoding="utf-8", errors="replace")
    found: dict = {}
    for line in text.splitlines():
        match = re.match(r'^agent/llm/([a-z_]+)\s*=\s*"(.*)"\s*$', line.strip())
        if match:
            found[match.group(1)] = match.group(2).replace('\\"', '"')
    options = {
        "provider": found.get("provider", "custom"),
        "api_style": found.get("api_style", "openai"),
        "endpoint": found.get("endpoint", ""),
        "model": found.get("model", ""),
        "vision_mode": "always",
        "max_steps": 2,
        "cache_enabled": False,
    }
    if found.get("api_key"):
        options["api_key"] = found["api_key"]
    return options


def is_model_unsupported(text: str) -> bool:
    lowered = text.lower()
    markers = (
        "does not support", "not support", "no model", "unsupported content type",
        "parse message failed", "workbuddy", "无法读取", "无法听到",
        "无法访问音频", "没有提供", "cannot read", "cannot hear", "can't access",
    )
    return any(marker in lowered for marker in markers)


root = Path(tempfile.mkdtemp(prefix="g236-real-media-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g61-project", project,
                    ignore=shutil.ignore_patterns(".godot", "*.uid"))
    for case in CASES:
        shutil.copy2(FIXTURES / case["file"], project / case["file"])

    with V2Engine(exe=args.exe, project=project, token="g236media", headless=args.headless) as engine:
        print(f"EDITOR_LOG={engine.log_path}")
        state = engine.call("agent/ui_state", {})["result"]["llm"]
        if not state.get("configured", False) and args.settings_file:
            options = read_llm_options(args.settings_file)
            record("editor settings file provides endpoint and model",
                   bool(options.get("endpoint")) and bool(options.get("model")),
                   {"endpoint": options.get("endpoint", ""), "model": options.get("model", "")})
            ui(engine, {"action": "configure", "options": options})
            state = engine.call("agent/ui_state", {})["result"]["llm"]
        record("model is configured", bool(state.get("configured", False)),
               {k: state.get(k) for k in ("configured", "endpoint", "model", "status", "last_error")})
        if not state.get("configured", False):
            print("G236_REAL_MEDIA_RESULT=BLOCKED reason=model_not_configured")
            print("PROBE_SKIP=no model configured (real-media acceptance cannot run)")
            sys.exit(0)

        for case in CASES:
            label = case["label"]
            ui(engine, {"action": "new_chat", "title": f"g236 real {label}"})
            started = ui(engine, {
                "action": "ask",
                "prompt": case["prompt"],
                "attachments": [{"path": f"res://{case['file']}"}],
            })
            record(f"{label} ask starts", bool(started.get("ok", False)), started)
            final = wait_done(engine)
            text = str(final.get("assistant_text", ""))
            sent = int(final.get("attachments_sent_last", 0))
            phase = str(final.get("phase", ""))
            last_error = str(final.get("last_error", ""))
            print(f"CASE {label} phase={phase} attachments_sent_last={sent} "
                  f"text={text[:240]!r} last_error={last_error[:240]!r}")

            if phase == "failed" and sent == 1 and is_model_unsupported(last_error):
                transport_ok += 1
                unsupported.append(f"{label}: gateway/model rejected the input")
                print(f"UNSUPPORTED_BY_MODEL {label}: {last_error[:240]}")
                continue
            if phase != "done":
                failures.append(f"{label}: phase={phase} error={last_error}")
                continue
            if sent != 1:
                failures.append(f"{label}: attachments_sent_last={sent}")
                continue
            transport_ok += 1

            matched = all(token.lower() in text.lower() for token in case["expect"])
            if matched:
                understanding_ok += 1
                print(f"UNDERSTOOD {label}: {text[:240]}")
            else:
                unsupported.append(f"{label}: model did not demonstrate understanding")
                print(f"UNSUPPORTED_BY_MODEL {label}: expected {case['expect']} in {text!r}")
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G236_REAL_MEDIA_TRANSPORT={transport_ok}/{len(CASES)}")
print(f"G236_REAL_MEDIA_UNDERSTANDING={understanding_ok}/{len(CASES)}")
for item in unsupported:
    print(f"G236_REAL_MEDIA_UNSUPPORTED={item}")
for item in failures:
    print(f"G236_REAL_MEDIA_FAILURE={item}")
if failures:
    print(f"G236_REAL_MEDIA_RESULT=FAIL failures={len(failures)} unsupported={len(unsupported)}")
    sys.exit(1)
print(f"G236_REAL_MEDIA_RESULT=REPORT transport={transport_ok}/{len(CASES)} "
      f"understanding={understanding_ok}/{len(CASES)} unsupported={len(unsupported)}")
sys.exit(0)
