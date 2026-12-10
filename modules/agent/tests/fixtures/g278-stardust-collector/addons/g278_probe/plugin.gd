@tool
extends EditorPlugin

# G278 probe: starts the real game process through playtest.run, captures the
# start / one-coin / win frames and checks the Chinese HUD, coin count and win
# state. The probe never trusts the game's console output beyond the ready
# marker; all judgements come from playtest.run's structured step values.

const SCENE := "res://main.tscn"
const READY := "STARDUST_READY"
const SHOT_START := "user://agent/shots/g278-stardust-start.png"
const SHOT_ONE := "user://agent/shots/g278-stardust-one.png"
const SHOT_WIN := "user://agent/shots/g278-stardust-win.png"

var failures: Array = []
var checks := 0


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	checks += 1
	if condition:
		print("G278_CHECK=", name, " PASS")
	else:
		failures.append(name)
		print("G278_FAIL=", name, " ", JSON.stringify(detail))


func _tool(name: String, args: Dictionary, confirm: bool = false) -> Dictionary:
	var host: Object = Engine.get_singleton("AgentHost")
	var reply: Dictionary = host.call_tool(name, args, false, confirm)
	print("G278_TOOL=", name, " ", JSON.stringify(reply).substr(0, 500))
	return reply


func _enter_tree() -> void:
	call_deferred("_run")


func _run() -> void:
	# Keep the project safe to open by hand: the probe only auto-runs when the
	# test driver sets G278_PROBE=1. Without it, the plugin stays dormant so the
	# editor does not quit while the user is inspecting the scene or agent dock.
	if OS.get_environment("G278_PROBE") != "1":
		return
	var fs := EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for _i in range(20):
		await get_tree().process_frame

	var host: Object = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish()
		return

	EditorInterface.open_scene_from_path(SCENE)
	for _i in range(20):
		await get_tree().process_frame

	var steps := [
		{"type": "wait", "mode": "frames", "frames": 8},
		{"type": "capture", "save_to": SHOT_START, "max_width": 960},
		{"type": "command", "command": "stardust_collect"},
		{"type": "command", "command": "stardust_state",
			"expect": {"collected": 1, "total": 5, "hud": "星币 1 / 5", "won": false}},
		{"type": "wait", "mode": "frames", "frames": 24},
		{"type": "capture", "save_to": SHOT_ONE, "max_width": 960},
		{"type": "command", "command": "stardust_collect"},
		{"type": "command", "command": "stardust_collect"},
		{"type": "command", "command": "stardust_collect"},
		{"type": "command", "command": "stardust_collect"},
		{"type": "wait", "mode": "frames", "frames": 30},
		{"type": "capture", "save_to": SHOT_WIN, "max_width": 960},
		{"type": "command", "command": "stardust_state",
			"expect": {"collected": 5, "total": 5, "hud": "星币 5 / 5", "won": true}},
	]
	var reply := _tool("playtest.run", {
		"scene": SCENE,
		"ready_marker": READY,
		"timeout_ms": 30000,
		"steps": steps,
		"stop": true,
	}, true)
	var data: Dictionary = reply.get("data", {})
	_check(bool(reply.get("ok", false)), "playtest_ok", reply)
	_check(int(data.get("completed_steps", 0)) == steps.size(), "playtest_steps", data)
	_check(int(data.get("failed_step", -1)) == -1, "playtest_no_failed_step", data)
	_check(FileAccess.file_exists(SHOT_START), "shot_start", {"path": SHOT_START})
	_check(FileAccess.file_exists(SHOT_ONE), "shot_one", {"path": SHOT_ONE})
	_check(FileAccess.file_exists(SHOT_WIN), "shot_win", {"path": SHOT_WIN})

	var report_steps: Array = data.get("steps", [])
	var final_value: Dictionary = {}
	var one_value: Dictionary = {}
	if report_steps.size() >= 13:
		var one_data: Dictionary = report_steps[3].get("data", {})
		one_value = one_data.get("value", {})
		var final_data: Dictionary = report_steps[12].get("data", {})
		final_value = final_data.get("value", {})
	_check(int(one_value.get("collected", -1)) == 1, "one_coin", one_value)
	_check(String(one_value.get("hud", "")) == "星币 1 / 5", "one_hud", one_value)
	_check(int(final_value.get("collected", -1)) == 5, "all_coins", final_value)
	_check(String(final_value.get("hud", "")) == "星币 5 / 5", "win_hud", final_value)
	_check(final_value.get("won") == true, "won", final_value)
	_finish()


func _finish() -> void:
	print("G278_CHECKS=", checks)
	print("G278_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(0 if failures.is_empty() else 2)
