# 326 — Tool-group assertions, silent parse failures, and G0 latency budgets

Two probes were red at the end of the previous batch. Neither failure was a product
bug: one was an assertion written against a retired node shape, the other a set of
wall-clock budgets that had never been validated on real hardware.

## g201_tool_group: the panel became a VBox

`_render_tool_group()` (`ui/agent_dock.cpp`, from the run-header rework) stopped
building a `PanelContainer`: the header is now a `VBoxContainer` named
`ToolGroup<index>` with `meta("kind") == "tool_group"`, a `ToolGroupTitle` label
(`"✓ Read files"`, i.e. mark + category phrase, plus `" · <file>"` when the run
touched exactly one target) and a `ToolGroupSummary` label (`Read-only` /
`Running` / `%d writes` / `%d failed`).

The probe still looked for `ToolGroup*` of class `PanelContainer` and asserted the
old Chinese copy (`运行 3 个工具` / `全部完成`), so `ui_group_present=0` and both text
checks failed while the row count, paths, toggle and expansion all passed. The
assertions now match the numbered name plus the `kind` meta, accept the mark and
either language of category/summary text, and — the actual flake — wait for all
three rows before counting them instead of asserting at the first frame a group
appears (`ui_group_rows` alternated between 2 and 3).

### The real lesson: a GDScript parse error looks exactly like a hung editor

Two 200 s runs of g201 produced a **completely empty log** — no engine banner, no
`G201_*` line, nothing. That is also what a stuck editor looks like, so the first
two attempts chased the wrong layer. The cause was in the probe itself: a
`String::utf8("✓ ")` call (a C++ idiom that does not exist in GDScript),
`:=` inference on `Variant` values taken from `find_children()`, and one line that
lost its indentation inside an `if` block. The plugin failed to parse, never
registered, and the driver waited out its timeout in silence.

`tools/check.py` only parses Python, so no static step catches this. Reproduce a
parse error in isolation instead of reading tea leaves:

```
godot.windows.editor.x86_64.console.exe --headless --path <fixture-copy> \
    --check-only --script res://addons/g126_probe/plugin.gd
```

It prints `SCRIPT ERROR: Parse Error: …` with the file and line. Rule of thumb for
the future: **empty probe log after a plugin edit means parse error, not a hang —
run `--check-only` first.**

Also removed from the fixture: the shared `_final()` still printed
`G273_FAILURES` / `G273_RESULT`, so every g126-driven probe reported a verdict for
the retired g273 execution-stage probe alongside its own.

## g0_smoke: budgets that were never measured

`g0_smoke` gates four wall-clock numbers. Three of them sat at or below the noise
floor of this host, so the probe flipped red on load alone. Measured on the same
binary, six runs:

| signal | measured | old cap | new cap |
| --- | --- | --- | --- |
| dispatch p50 | 24–52 µs | 30 µs | 250 µs |
| dispatch p99 | 90–133 µs (52 samples) | 150 µs | 2000 µs, only gated at ≥200 samples |
| runtime RTT p99 | 13.7–28.5 ms | 20 ms | 100 ms |
| frame overhead max | 93–133 µs | 100 µs | 1000 µs |
| frame overhead p50 | 2 µs | 20 µs | 20 µs (unchanged) |
| 1 MB patch p50 | 17–31 ms | 30 ms | 60 ms |

Reasoning per signal:

- **dispatch** is the window between entering `_call_tool_in_session` and the
  handler running: session/registry lookup, `sandbox_policy_from_settings()`
  (four `get_setting` calls plus path globalize/simplify), argument validation.
  Tens of microseconds is correct behaviour; the gate exists to catch work that
  must not be there (a blocking read, a journal fsync, a scene walk). A p99 over
  52 samples is just the worst call, so it is reported every run and gated only
  once a run has 200+ samples.
- **RTT** is one editor↔game round trip and is bounded by the game's frame
  cadence (~16.7 ms at 60 fps); a 20 ms cap was under one and a half frames.
- **frame max** is the worst of 120 frames — pure tail noise at 100 µs; 1 ms keeps
  the hitch class.
- **patch p50** applies a 1 MB patch, which is I/O bound, not CPU bound.

All four caps are now env-overridable (`G0_DISPATCH_P50_CAP_US`,
`G0_DISPATCH_P99_CAP_US`, `G0_RTT_P99_CAP_US`, `G0_FRAME_P50_CAP_US`,
`G0_FRAME_MAX_CAP_US`, plus the existing `G0_PATCH_P50_CAP_MS`), and every failure
message states the measured value, the cap and how to override it — a red line that
only says "exceeds" costs another full run to diagnose.

Nothing in the product changed for this: the numbers were fine, the budgets were
guesses. The trade accepted here is explicit — these gates now catch
order-of-magnitude regressions, not 30 % ones.

## Verification

- `g201_tool_group`: 4.9 s / 5.0 s / 5.0 s, PASS three consecutive runs.
- `g0_smoke`: 51.8 s and 37.5 s, PASS (third pass earlier at 43.5 s).