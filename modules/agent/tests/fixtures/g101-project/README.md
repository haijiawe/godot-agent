# Null Signal — G101 professional-floor fixture

A top-down arena game used as the **professional-floor** gate for this project.
It is not a tool demo: it boots into a title screen, ships real PNG/WAV/font
assets, can be exported as a single Windows `.exe`, and records an auditable run
trail. G100 remains frozen at three waves; this folder is the eight-wave branch.

## Run

```powershell
godot.windows.editor.x86_64.exe --path . res://main.tscn
```

Controls: `WASD` / arrows move, `Space` / `Shift` dash with i-frames, auto-fire
locks the nearest hostile, `Esc` / `P` pauses. Gamepad: D-pad or left stick,
A / right shoulder dash, Start pause.

## What is in the slice

- eight waves, two bosses (Sentinel mini-boss on wave 4, Warden on wave 8)
- NORMAL / HARD difficulty (HP, damage, and speed multipliers)
- external assets: ten sprites, two backgrounds, 9-patch UI, three music loops,
  ten SFX, Orbitron + Rajdhani under the SIL Open Font License. Music assets are
  rebuilt by the generator, but runtime music is disabled in this build because
  the 4.8.beta custom engine crashes on long WAV loop/switch paths; the shipped
  build plays SFX only.
- staggered wave spawning (six initial, two per 2.0 s, cap seven active)
- title / continue / settings / pause / victory / defeat / retry screens
- checkpoint save with `.tmp` → `.bak` rotation and `.corrupt` quarantine
- telemetry JSONL for run start/resume, waves, hits, boss phases, focus pause
- auto-pause on focus loss, window resize hook, clean shutdown path
- runtime commands used by the acceptance gates; they are test hooks, not
  gameplay cheats used by the no-cheat playthrough driver

## Project memory and QA

`.agent/` is the project's read-only design memory. The engine's
`AgentHost::design_memory()` reads it and injects a compact form into the LLM
ambient context; `python tools/agent_memory.py check --root .` validates it.

`content/g101-flow.json` is the high-level wave/boss flow. Validate it with
`python tools/gameplay_graph.py validate --graph content/g101-flow.json`.

`qa/g101-light.json` is the seconds-level gate:

```powershell
python tools/qa_gate.py --config tests/fixtures/g101-project/qa/g101-light.json
```

## Acceptance

From the repository root:

```powershell
python tests/g101_professional_floor.py --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.exe
python tests/g101_professional_floor.py --exe ... --headful
python tests/g101_playthrough.py --exe ... --policy kiter --seconds 540
python tests/g101_export.py --exe ...
python tests/g101_autoplay.py
D:\Dev\Python315\python.exe tools\generate_assets.py
```

`g101_autoplay.py` defaults to the exported single-file build at
`build/windows/NullSignal.exe`; pass `--editor` to run the editor binary on a
copied project instead. It parses the real `user://g101_autoplay.json`, requires
victory / wave 8 / HP > 0 / 300–480 s / exit 0 / no script-or-engine errors, and
copies the victory screenshot.

The headless floor covers title UI clicks, movement, auto-fire, dash, i-frames,
pause, difficulty, eight waves, both bosses, victory/defeat/retry, save backup
and corruption recovery, telemetry, focus pause, window resize, metrics, clean
exit, and no `SCRIPT ERROR`. The headful run additionally captures real-window
title and gameplay PNGs. The playthrough driver never calls a cheat command; it
only sends `runtime.input` and requires a real victory for the kiter policy.
