@tool
extends EditorPlugin

var failures: Array = []


func _emit(name: String, value: Variant) -> void:
	print("G4_PROBE_", name, "=", JSON.stringify(value))


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G4_PROBE_PASS=", name)
	else:
		failures.append(name)
		print("G4_PROBE_FAIL=", name, " ", JSON.stringify(detail))


func _enter_tree() -> void:
	call_deferred("_run")


func _run() -> void:
	var fs = EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for i in range(30):
		await get_tree().process_frame

	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return

	var started: Dictionary = host.call_tool("runtime.run", {"action": "start", "scene": "res://g4_game.tscn"}, false, false)
	_emit("START", started)
	var data: Dictionary = started.get("data", {})
	var run_id := String(data.get("run_id", ""))
	_check(started.get("code", "") == "ok" and run_id != "", "run_started", started)
	if run_id == "":
		_finish(2)
		return

	var status := ""
	for i in range(120):
		await get_tree().process_frame
		var queried: Dictionary = host.call_tool("runtime.run", {"action": "query", "run_id": run_id}, false, false)
		status = String(queried.get("data", {}).get("status", ""))
		if status == "ready":
			break
	_check(status == "ready", "run_ready", status)
	if status != "ready":
		_finish(2)
		return

	var bad: Dictionary = host.call_tool("runtime.input", {"run_id": run_id, "action": "not_an_action"}, false, false)
	_check(bad.get("code") == "not_found", "unknown_action", bad)

	var pressed: Dictionary = host.call_tool("runtime.input", {"run_id": run_id, "action": "jump", "pressed": true}, false, false)
	_check(pressed.get("code", "") == "ok", "input_pressed", pressed)

	var stepped: Dictionary = host.call_tool("runtime.step", {"run_id": run_id, "frames": 10}, false, false)
	_check(stepped.get("code", "") == "ok" and int(stepped.get("data", {}).get("advanced_frames", 0)) >= 10, "step_advanced", stepped)

	var observed: Dictionary = host.call_tool("runtime.command", {"run_id": run_id, "command": "get_state", "args": {}}, false, false)
	var value: Dictionary = observed.get("data", {}).get("value", {})
	_check(observed.get("code", "") == "ok" and int(value.get("jump_frames", 0)) > 0, "input_reached_game", observed)

	var released: Dictionary = host.call_tool("runtime.input", {"run_id": run_id, "action": "jump", "pressed": false}, false, false)
	_check(released.get("code", "") == "ok", "input_released", released)

	var frozen: Dictionary = host.call_tool("runtime.time", {"run_id": run_id, "freeze": true, "scale_percent": 100}, false, false)
	_check(frozen.get("code", "") == "ok" and bool(frozen.get("data", {}).get("frozen", false)), "time_frozen", frozen)
	var elapsed_before := float(frozen.get("data", {}).get("elapsed_ms", 0.0))
	OS.delay_msec(300)
	var frozen_again: Dictionary = host.call_tool("runtime.time", {"run_id": run_id, "freeze": true, "scale_percent": 100}, false, false)
	var elapsed_after := float(frozen_again.get("data", {}).get("elapsed_ms", 0.0))
	_check(elapsed_after - elapsed_before < 1.0, "game_time_frozen", {"before": elapsed_before, "after": elapsed_after})

	var unfrozen: Dictionary = host.call_tool("runtime.time", {"run_id": run_id, "freeze": false, "scale_percent": 100}, false, false)
	_check(unfrozen.get("code", "") == "ok" and not bool(unfrozen.get("data", {}).get("frozen", true)), "time_unfrozen", unfrozen)

	var set_score: Dictionary = host.call_tool("runtime.command", {"run_id": run_id, "command": "set_score", "args": {"value": 7}}, false, false)
	var set_data: Dictionary = set_score.get("data", {})
	var set_value: Dictionary = set_data.get("value", {})
	_check(set_score.get("code", "") == "ok" and int(set_value.get("score", 0)) == 7, "command_set_score", set_score)

	var missing: Dictionary = host.call_tool("runtime.command", {"run_id": run_id, "command": "not_registered", "args": {}}, false, false)
	_check(missing.get("code") == "not_found", "command_not_found", missing)

	var wrong: Dictionary = host.call_tool("runtime.command", {"run_id": run_id, "command": "set_score", "args": {"value": "seven"}}, false, false)
	_check(wrong.get("code") == "invalid_params", "command_type_checked", wrong)

	var stopped: Dictionary = host.call_tool("runtime.run", {"action": "query", "run_id": run_id, "stop": true}, false, false)
	_emit("STOP", stopped)
	_check(stopped.get("code", "") == "ok", "run_stopped", stopped)

	_finish(0)


func _finish(code: int) -> void:
	print("G4_PROBE_FAILURES=", failures.size())
	print("G4_PROBE_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)
