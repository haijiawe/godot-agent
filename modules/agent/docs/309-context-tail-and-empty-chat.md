# 309 Context tail survival and cleared conversations

Two defects found while finishing the probe sweep after the editor write-sync fix
(`308`). Both are user-visible, both have a probe that fails before the fix and
passes after it.

## 1. The system prompt lost its last paragraphs when it did not fit

`ContextBuilder::build()` shortens the system prompt when it is larger than the
context budget (`llm/context_builder.cpp`, the `system_truncated` branch). It used
`_shorten()`, which keeps the head and drops everything after the budget. The
system prompt is assembled head to tail: stable role rules first, then the notes
that only matter for the current request — the step-budget warning
(`llm_agent.cpp`, "步数预算只剩 %d 步"), the read-only streak warning, the wrap-up
turn note, and the builder's own context policy paragraph.

So on every request whose prompt did not fit, the model received the rules and
lost the instructions that told it to stop, save its work, and answer. Nothing
logged a failure: the request was still valid, just without the ending.

Measured on `g293_step_budget` with `context_tokens=8192` and 26 tool schemas:
`wind_down` never appeared in any of the four requests, while the wrap-up request
(no tools sent, so the prompt fit) did contain the wrap-up note. The probe had
been asserting the wind-down text and failing on it since the budget was lowered.

Fix: `_shorten_keeping_tail()` keeps three quarters of the budget at the head and
elides the middle, so the request-scoped tail survives. The probe now also checks
that the context policy paragraph survives (`second_request_keeps_context_policy`),
which fails on the old head-only cut.

## 2. A cleared conversation came back from the turn journal

`LlmAgent::load_messages()` prefers the event journal projection over the
ChatStore cache whenever the journal has any user message. That is correct for
crash recovery, but an empty cache is an explicit state: the user cleared the
conversation, or a reset handed back the same chat id with nothing in it. The
projection then restored the deleted turns, and the store saved them again, so
"clear conversation" silently undid itself.

Fix: when the cache arrives empty and the journal still holds turns, the stale
journal is dropped (`journal.clear()` + re-init) instead of being projected. A
store that fails to load is unaffected: ChatStore mints a fresh chat id in that
case, which never matches an old journal, so crash recovery still works — the
existing `legacy_migration`, `project_move` and `corrupt_backup` scenarios of
`g279_chat_recovery` keep passing.

## Probe fixes that came out of the same sweep

- `g293_step_budget`: the summarizer shares the probe's endpoint, so its
  compaction request landed in the same recording and shifted the request count
  (`staged_request_count` 5 instead of 4). `run_mode()` now filters requests by
  the `[MODE:<name>]` tag that stays in the transcript, and the failure detail
  prints message/tool shapes.
- `g126_plan_repair`: the mock keyed its decisions off the number of tool rows in
  the transcript. The plan repair loop rewinds the failed attempt and replaces it
  with a nudge, so that count resets and the mock re-sent the same step forever.
  It now reads the transcript (nudge present, target file applied) instead.

## Still open

- `g126_plan_repair` no longer spins, but the plan store still shows
  `steps[0].attempts == 0` / `state == pending` / `last_tool == {}` after a patch
  call, so `PlanRunner::observe()` never sees `repairing` and the repair round
  stays at 0. The lead is `TaskStore::record_tool_result()` not matching the
  step: it compares `step.tool` with the canonical name passed by
  `AgentHost::_finalize_tool_call()`, which is `workspace.apply_patch` — matching
  what `task.plan` stored — so the miss is elsewhere in the session/id or
  argument-match path and needs its own pass.
- `g291_agent_game` (240 s timeout) and `g296_team_game` (`G296_VERIFY=FAIL`) both
  drive the real local model relay, so neither is a deterministic probe. `g296`
  now skips when the relay is unreachable; on a machine where it answers the run
  is real, and the last measured one had `CONFIGURE_OK=True`, three `godot`
  children that stopped after 4–5 steps with 2–3 tools, none of the breakout
  files written, and `verify` at 1/8. That is a team-output finding to
  investigate, not a probe defect, so it stays red.
- `g81_export_agent` now exports for real up to launching the game, but the
  `bin/godot.windows.template_debug.x86_64.exe` on this machine predates the
  external bridge (the binary contains no `AGENT_EXTERNAL_LISTENING` string), so
  the exported game starts and never listens. The probe detects that and reports
  `PROBE_SKIP`; it also seeds `export_templates/<version>/` from the custom
  template, because the console wrapper is resolved from that directory no matter
  what. Rebuild with `scons target=template_debug` to make it a real test again.
- `g73_chat` fails with "editor phase one exited 2" on this machine. Verified
  pre-existing: the same failure reproduces with these changes stashed.