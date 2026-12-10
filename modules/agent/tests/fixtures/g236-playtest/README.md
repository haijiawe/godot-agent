# G236 playtest fixture

A deterministic 640×360 slice used by `tests/g236_playtest.py`.

- `ui_right` / `ui_left` move the blue square at 180 px/s.
- Three coins sit at x = 200, 320, 440; touching one hides it.
- The green goal is reached when the square's center reaches x = 560.
- `playtest_state` returns `{x, coins, at_goal, done, elapsed_ms}`.
- `playtest_reset` puts the square back at x = 80, restores all coins, and
  clears `done`.

The expected four-second right-hold path collects all three coins and reaches
the goal. This is deliberately small: it exercises start, input, wait, command,
assert, stop, and report without hiding failures behind model judgement.
