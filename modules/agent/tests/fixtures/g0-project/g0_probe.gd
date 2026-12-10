extends SceneTree

func _emit(name: String, value: Variant) -> void:
	print("PROBE_", name, "=", JSON.stringify(value))

func _initialize() -> void:
	_emit("HAS_SINGLETON", Engine.has_singleton("AgentHost"))
	var host = Engine.get_singleton("AgentHost")
	if host == null:
		print("PROBE_NO_HOST")
		quit(2)
		return

	_emit("READ_PROJECT", host.call_tool("workspace.read", {"path": "project.godot"}, false, false))

	var patch := FileAccess.get_file_as_string("res://g0_create.patch")
	var dry = host.call_tool("workspace.apply_patch", {"patch": patch, "dry_run": true}, true, false)
	_emit("PATCH_DRY", dry)
	_emit("DRY_RUN_NO_FILE", {"player_tscn": not FileAccess.file_exists("res://player.tscn"), "player_gd": not FileAccess.file_exists("res://player.gd")})

	var applied = host.call_tool("workspace.apply_patch", {"patch": patch, "dry_run": false}, false, true)
	_emit("PATCH_APPLY", applied)
	var hash_after_first := FileAccess.get_sha256("res://player.tscn")
	var again = host.call_tool("workspace.apply_patch", {"patch": patch, "dry_run": false}, false, true)
	var hash_after_second := FileAccess.get_sha256("res://player.tscn")
	_emit("PATCH_AGAIN", again)
	_emit("REPEAT_HASH_UNCHANGED", {"same": hash_after_first == hash_after_second, "sha256": hash_after_first})

	var original_player := FileAccess.get_file_as_string("res://player.tscn")
	var third_party := FileAccess.open("res://player.tscn", FileAccess.WRITE)
	third_party.store_string(original_player + "\n# third party edit\n")
	third_party.close()
	var conflict_hash_before := FileAccess.get_sha256("res://player.tscn")
	var conflict = host.call_tool("workspace.apply_patch", {"patch": patch, "dry_run": false}, false, true)
	var conflict_hash_after := FileAccess.get_sha256("res://player.tscn")
	_emit("PATCH_CONFLICT", conflict)
	_emit("CONFLICT_NO_OVERWRITE", {"same": conflict_hash_before == conflict_hash_after, "sha256": conflict_hash_after})
	var restored := FileAccess.open("res://player.tscn", FileAccess.WRITE)
	restored.store_string(original_player)
	restored.close()

	var big_lines := 20000
	var big_patch := "diff --git a/bench_big.txt b/bench_big.txt\nnew file mode 100644\n--- /dev/null\n+++ b/bench_big.txt\n@@ -0,0 +1,%d @@\n" % big_lines
	for i in range(big_lines):
		big_patch += "+" + "x".repeat(50) + "\n"
	var big_started := Time.get_ticks_usec()
	var big_result = host.call_tool("workspace.apply_patch", {"patch": big_patch, "dry_run": false}, false, true)
	var big_ms := (Time.get_ticks_usec() - big_started) / 1000
	_emit("PATCH_1MB", {"ok": big_result.get("ok", false), "code": big_result.get("code", ""), "bytes": big_patch.length(), "elapsed_ms": big_ms})
	var fixture_dir := DirAccess.open("res://")
	if fixture_dir != null:
		fixture_dir.remove("bench_big.txt")

	_emit("DIAG", host.call_tool("workspace.diagnostics", {"paths": ["player.gd"]}, false, false))

	var edited_before: Node = null
	if Engine.is_editor_hint():
		edited_before = EditorInterface.get_edited_scene_root()
		if edited_before == null:
			EditorInterface.open_scene_from_path("res://main.tscn")
			edited_before = EditorInterface.get_edited_scene_root()
	_emit("EDITED_BEFORE", {"path": "" if edited_before == null else str(edited_before.get_path()), "name": "" if edited_before == null else str(edited_before.name)})
	_emit("SCENE_CURRENT", host.call_tool("scene.query", {}, false, false))
	_emit("SCENE", host.call_tool("scene.query", {"scene_path": "res://player.tscn", "include_properties": true}, false, false))
	var edited_after: Node = null
	if Engine.is_editor_hint():
		edited_after = EditorInterface.get_edited_scene_root()
	_emit("EDITED_UNCHANGED", {"same": edited_before == edited_after, "after": "" if edited_after == null else str(edited_after.get_path())})

	var start = host.call_tool("runtime.run", {"action": "start", "scene": "res://player.tscn", "ready_marker": "player_ready", "timeout_ms": 15000}, false, false)
	_emit("RUN_START", start)
	var run_id := ""
	if start.get("ok", false):
		run_id = start["data"].get("run_id", "")
	var ready_seen := false
	for i in range(20):
		if run_id == "":
			break
		OS.delay_msec(200)
		var q = host.call_tool("runtime.run", {"action": "query", "run_id": run_id, "capture": true}, false, false)
		_emit("RUN_QUERY_%d" % i, q)
		var status: String = q.get("data", {}).get("status", "")
		if status == "ready":
			ready_seen = true
			break
		if status == "exited" or status == "timeout":
			break
	_emit("RUN_READY", {"run_id": run_id, "ready": ready_seen})
	if run_id != "":
		_emit("RUN_STOP", host.call_tool("runtime.run", {"action": "query", "run_id": run_id, "capture": true, "stop": true}, false, false))
	_emit("SNAPSHOT", host.get_snapshot())
	quit(0)
