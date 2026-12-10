@tool
extends EditorPlugin

# G99 probe: drives three mock turns and checks AgentHost state, not the model's
# self-report.
#
# 1. two screenshots without `include_image`: the LLM loop must opt in and send
#    both images;
# 2. `vision_mode=never`: a screenshot must not attach an image;
# 3. `max_images_per_step=1` with two screenshots: one sent, one dropped.

const SCENE_PATH := "res://vision_scene.tscn"
const SHOT_DIR := "user://agent/shots/"

var failures: Array = []
var host: Object = null


func _enter_tree() -> void:
	call_deferred("_run")


func _check(name: String, condition: bool, detail: Variant = {}) -> void:
	if condition:
		print("G99_PASS=", name)
		return
	failures.append(name)
	print("G99_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _wait_for_scene() -> void:
	for i in range(240):
		await get_tree().process_frame
		var root := EditorInterface.get_edited_scene_root()
		if root != null and String(root.name) == "Main":
			return


func _wait_done(limit_ms: int = 120000) -> Dictionary:
	var deadline := Time.get_ticks_msec() + limit_ms
	var state: Dictionary = {}
	while Time.get_ticks_msec() < deadline:
		await get_tree().process_frame
		state = host.llm_state()
		var phase := String(state.get("phase", ""))
		if phase == "done" or phase == "failed":
			return state
	return state


func _configure(overrides: Dictionary) -> Dictionary:
	var options: Dictionary = {
		"endpoint": _cmdline_value("--g99-endpoint="),
		"api_key": "g99-test-key",
		"model": "g99-mock",
		"max_steps": 4,
		"max_tokens": 512,
		"timeout_sec": 30.0,
		"auto_continue": true,
		"vision_mode": "always",
		"max_images_per_step": 2,
	}
	for key in overrides:
		options[key] = overrides[key]
	return host.llm_configure(options)


func _run() -> void:
	var fs = EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for i in range(30):
		await get_tree().process_frame

	host = Engine.get_singleton("AgentHost")
	_check("host_present", host != null)
	if host == null:
		_finish()
		return

	var configured: Dictionary = _configure({})
	_check("configured", bool(configured.get("configured", false)), configured)
	if not bool(configured.get("configured", false)):
		_finish()
		return

	host.call_tool("scene.open", {"path": SCENE_PATH}, false, false)
	await _wait_for_scene()
	host.call_tool("editor.view", {"action": "main_screen", "name": "3D"}, false, false)
	host.call_tool("editor.selection", {"paths": ["/root/Main/Box"]}, false, false)
	host.call_tool("editor.view", {"action": "focus"}, false, false)

	# Phase 1: two screenshots, include_image deliberately omitted from tool
	# arguments. The engine must enable it automatically when vision is on.
	var multi_asked: Dictionary = host.llm_ask(
		"G99_PHASE_MULTI: call editor_view twice with action=screenshot, space=3d, view=current, save_to=user://agent/shots/g99-multi-a.png and user://agent/shots/g99-multi-b.png, max_width=640. Then reply vision_ok_multi.",
		""
	)
	_check("multi_asked", bool(multi_asked.get("ok", false)), multi_asked)
	var multi_state: Dictionary = await _wait_done()
	var multi_text := String(multi_state.get("assistant_text", ""))
	_check("multi_done", String(multi_state.get("phase", "")) == "done", multi_state)
	_check("multi_tools", int(multi_state.get("tool_call_count", 0)) >= 2, multi_state)
	_check("multi_images", int(multi_state.get("images_sent", 0)) == 2, multi_state)
	_check("multi_last", int(multi_state.get("images_sent_last", 0)) == 2, multi_state)
	_check("multi_no_drop", int(multi_state.get("images_dropped", 0)) == 0, multi_state)
	_check(
		"multi_files",
		FileAccess.file_exists(SHOT_DIR + "g99-multi-a.png")
		and FileAccess.file_exists(SHOT_DIR + "g99-multi-b.png"),
		{}
	)
	_check("multi_answer", multi_text.find("vision_ok_multi") >= 0, multi_state)

	# Phase 2: vision off must not attach anything, even though the screenshot
	# itself still executes and writes a PNG.
	host.llm_reset()
	var never_config: Dictionary = _configure({"vision_mode": "never"})
	_check("never_configured", bool(never_config.get("configured", false)), never_config)
	var never_asked: Dictionary = host.llm_ask(
		"G99_PHASE_NEVER: call editor_view once with action=screenshot, space=3d, view=current, save_to=user://agent/shots/g99-never.png, max_width=640. Then reply vision_ok_never.",
		""
	)
	_check("never_asked", bool(never_asked.get("ok", false)), never_asked)
	var never_state: Dictionary = await _wait_done()
	var never_text := String(never_state.get("assistant_text", ""))
	_check("never_done", String(never_state.get("phase", "")) == "done", never_state)
	_check("never_tools", int(never_state.get("tool_call_count", 0)) >= 1, never_state)
	_check("never_disabled", not bool(never_state.get("vision_enabled", true)), never_state)
	_check("never_images", int(never_state.get("images_sent", 0)) == 0, never_state)
	_check("never_last", int(never_state.get("images_sent_last", 0)) == 0, never_state)
	_check("never_pending", int(never_state.get("images_pending", 0)) == 0, never_state)
	_check("never_file", FileAccess.file_exists(SHOT_DIR + "g99-never.png"), {})
	_check("never_answer", never_text.find("vision_ok_never") >= 0, never_state)

	# Phase 3: two screenshots with a one-image budget. The oldest is dropped
	# and the newest is sent.
	host.llm_reset()
	var budget_config: Dictionary = _configure({"max_images_per_step": 1})
	_check("budget_configured", bool(budget_config.get("configured", false)), budget_config)
	var budget_asked: Dictionary = host.llm_ask(
		"G99_PHASE_BUDGET: call editor_view twice with action=screenshot, space=3d, view=current, save_to=user://agent/shots/g99-budget-a.png and user://agent/shots/g99-budget-b.png, max_width=640. Then reply vision_ok_budget.",
		""
	)
	_check("budget_asked", bool(budget_asked.get("ok", false)), budget_asked)
	var budget_state: Dictionary = await _wait_done()
	var budget_text := String(budget_state.get("assistant_text", ""))
	_check("budget_done", String(budget_state.get("phase", "")) == "done", budget_state)
	_check("budget_tools", int(budget_state.get("tool_call_count", 0)) >= 2, budget_state)
	_check("budget_images", int(budget_state.get("images_sent", 0)) == 1, budget_state)
	_check("budget_last", int(budget_state.get("images_sent_last", 0)) == 1, budget_state)
	_check("budget_dropped", int(budget_state.get("images_dropped", 0)) == 1, budget_state)
	_check("budget_pending", int(budget_state.get("images_pending", 0)) == 0, budget_state)
	_check(
		"budget_files",
		FileAccess.file_exists(SHOT_DIR + "g99-budget-a.png")
		and FileAccess.file_exists(SHOT_DIR + "g99-budget-b.png"),
		{}
	)
	_check("budget_answer", budget_text.find("vision_ok_budget") >= 0, budget_state)

	# Phase 4: one image for the whole turn, spread over two tool rounds. The
	# first screenshot is sent; the second is dropped even though the per-step
	# budget would allow it.
	host.llm_reset()
	var turn_config: Dictionary = _configure({"max_images_per_step": 2, "max_images_per_turn": 1})
	_check("turn_configured", bool(turn_config.get("configured", false)), turn_config)
	var turn_asked: Dictionary = host.llm_ask(
		"G99_PHASE_TURN: call editor_view once with action=screenshot, space=3d, view=current, save_to=user://agent/shots/g99-turn-a.png, max_width=640. Then reply vision_ok_turn.",
		""
	)
	_check("turn_asked", bool(turn_asked.get("ok", false)), turn_asked)
	var turn_state: Dictionary = await _wait_done()
	var turn_text := String(turn_state.get("assistant_text", ""))
	_check("turn_done", String(turn_state.get("phase", "")) == "done", turn_state)
	_check("turn_tools", int(turn_state.get("tool_call_count", 0)) >= 2, turn_state)
	_check("turn_images", int(turn_state.get("images_sent", 0)) == 1, turn_state)
	_check("turn_images_turn", int(turn_state.get("images_sent_turn", 0)) == 1, turn_state)
	_check("turn_dropped", int(turn_state.get("images_dropped_budget", 0)) == 1, turn_state)
	_check("turn_remaining", int(turn_state.get("images_budget_remaining", -1)) == 0, turn_state)
	_check("turn_pending", int(turn_state.get("images_pending", 0)) == 0, turn_state)
	_check(
		"turn_files",
		FileAccess.file_exists(SHOT_DIR + "g99-turn-a.png")
		and FileAccess.file_exists(SHOT_DIR + "g99-turn-b.png"),
		{}
	)
	_check("turn_answer", turn_text.find("vision_ok_turn") >= 0, turn_state)

	_finish()


func _finish() -> void:
	print("G99_FAILURES=", failures.size())
	print("G99_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(0 if failures.is_empty() else 2)
