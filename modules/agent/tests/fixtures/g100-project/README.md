# Null Signal — G100 vertical slice fixture

A small, asset-free top-down arena game used as the first **playable** gate for
this project. It is not a tool demo: it boots into a title screen and can be
played with a keyboard from a clean copy of this folder.

## Run

```powershell
godot.windows.editor.x86_64.console.exe --path . res://main.tscn
```

Controls: `WASD` / arrows move, `Space` / `Shift` dash with i-frames, auto-fire
locks the nearest hostile, `Esc` pauses. The run is three waves; wave 3 ends
with the Warden.

## What is in the slice

- title / start / continue / settings / pause / victory / defeat screens
- player movement, auto-aim fire, dash with cooldown and i-frames
- chaser, spitter, brute, and Warden enemies with separation and projectiles
- three waves, score, high score, pickups, damage flash, screen shake,
  particles, floating numbers
- three procedural SFX and a procedural music loop (no external assets)
- checkpoint save/load and persisted master volume / screen-shake settings
- runtime commands used by `tests/g100_vertical_slice.py` to inspect and drive
  the slice without reading private scene internals

## Acceptance

From the repository root:

```powershell
python tests/g100_vertical_slice.py --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe
python tests/g100_vertical_slice.py --exe ... --headful
python tests/g100_playthrough.py --exe ... --seconds 120
```

The headless run covers title UI click, movement, auto-fire, dash, i-frames,
pause, save/load, wave 1→2→3, boss presence, victory, defeat/retry, settings,
metrics, clean exit, and no `SCRIPT ERROR`. The headful run additionally
captures and validates a 1280×720 gameplay PNG. The playthrough driver never
calls a cheat command; it only sends `runtime.input` and requires a real
victory.
