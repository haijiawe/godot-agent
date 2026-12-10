@tool
extends EditorPlugin

func _emit(name: String, value: Variant) -> void:
	print("PROBE_", name, "=", JSON.stringify(value))

func _enter_tree() -> void:
	if OS.get_cmdline_args().has("--agent-frame-smoke"):
		return
	call_deferred("_run")

func _run() -> void:
	var fs = EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for i in range(60):
		await get_tree().process_frame

	var host = Engine.get_singleton("AgentHost")
	_emit("HAS_SINGLETON", host != null)
	if host == null:
		print("PROBE_NO_HOST")
		get_tree().quit(2)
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

	var big_times: Array[float] = []
	var big_bytes := 0
	var big_ok := true
	var big_lines := 20000
	for n in range(5):
		var target := "bench_big_%d.txt" % n
		var big_parts := PackedStringArray()
		big_parts.append("diff --git a/%s b/%s\nnew file mode 100644\n--- /dev/null\n+++ b/%s\n@@ -0,0 +1,%d @@" % [target, target, target, big_lines])
		for i in range(big_lines):
			big_parts.append("+" + "x".repeat(50))
		var big_patch := "\n".join(big_parts) + "\n"
		big_bytes = big_patch.length()
		var big_started := Time.get_ticks_usec()
		var big_result = host.call_tool("workspace.apply_patch", {"patch": big_patch, "dry_run": false}, false, true)
		big_times.append((Time.get_ticks_usec() - big_started) / 1000.0)
		big_ok = big_ok and bool(big_result.get("ok", false))
		var big_preview := String(big_result.get("data", {}).get("preview", ""))
		big_ok = big_ok and big_preview.ends_with("...")
		var cleanup_dir := DirAccess.open("res://")
		if cleanup_dir != null:
			cleanup_dir.remove(target)
	big_times.sort()
	_emit("PATCH_1MB", {"ok": big_ok, "bytes": big_bytes, "samples": big_times.size(), "p50_ms": big_times[big_times.size() / 2], "p99_ms": big_times[big_times.size() - 1]})

	_emit("DIAG", host.call_tool("workspace.diagnostics", {"paths": ["player.gd"]}, false, false))

	var bench_parts := PackedStringArray(["[gd_scene format=3]", "", "[node name=\"BenchRoot\" type=\"Node\"]"])
	for i in range(1000):
		bench_parts.append("[node name=\"N%d\" type=\"Node\" parent=\".\"]" % i)
	var bench_lines := "\n".join(bench_parts) + "\n"
	var bench_file := FileAccess.open("res://bench_1000.tscn", FileAccess.WRITE)
	bench_file.store_string(bench_lines)
	bench_file.close()
	for i in range(60):
		await get_tree().process_frame
	var cold_started := Time.get_ticks_usec()
	var cold_result = host.call_tool("scene.query", {"scene_path": "res://bench_1000.tscn", "depth": 2}, false, false)
	var cold_ms := (Time.get_ticks_usec() - cold_started) / 1000.0
	for i in range(3):
		host.call_tool("scene.query", {"scene_path": "res://bench_1000.tscn", "depth": 2}, false, false)
	var bench_times: Array[float] = []
	var bench_ok := bool(cold_result.get("ok", false))
	for i in range(30):
		var bench_started := Time.get_ticks_usec()
		var bench_result = host.call_tool("scene.query", {"scene_path": "res://bench_1000.tscn", "depth": 2}, false, false)
		bench_times.append((Time.get_ticks_usec() - bench_started) / 1000.0)
		bench_ok = bench_ok and bool(bench_result.get("ok", false))
	bench_times.sort()
	var bench_p99 := bench_times[mini(bench_times.size() - 1, int(round(0.99 * (bench_times.size() - 1))))]
	_emit("SCENE_1000", {"ok": bench_ok, "samples": bench_times.size(), "cold_ms": cold_ms, "p50_ms": bench_times[bench_times.size() / 2], "p99_ms": bench_p99, "nodes": 1001})
	var bench_dir := DirAccess.open("res://")
	if bench_dir != null:
		bench_dir.remove("bench_1000.tscn")

	var large_parts := PackedStringArray(["[gd_scene format=3]", "", "[node name=\"HugeRoot\" type=\"Node\"]"])
	for i in range(2001):
		large_parts.append("[node name=\"H%d\" type=\"Node\" parent=\".\"]" % i)
	var large_file := FileAccess.open("res://bench_2001.tscn", FileAccess.WRITE)
	large_file.store_string("\n".join(large_parts) + "\n")
	large_file.close()
	for i in range(10):
		await get_tree().process_frame
	var too_large = host.call_tool("scene.query", {"scene_path": "res://bench_2001.tscn", "depth": 1}, false, false)
	_emit("SCENE_TOO_LARGE", too_large)
	if bench_dir != null:
		bench_dir.remove("bench_2001.tscn")

	EditorInterface.open_scene_from_path("res://main.tscn")
	await get_tree().process_frame
	await get_tree().process_frame
	var edited_before: Node = EditorInterface.get_edited_scene_root()
	_emit("EDITED_BEFORE", {"path": "" if edited_before == null else str(edited_before.get_path()), "name": "" if edited_before == null else str(edited_before.name)})
	_emit("SCENE_CURRENT", host.call_tool("scene.query", {}, false, false))
	_emit("SCENE", host.call_tool("scene.query", {"scene_path": "res://player.tscn", "include_properties": true}, false, false))
	await get_tree().process_frame
	var edited_after: Node = EditorInterface.get_edited_scene_root()
	_emit("EDITED_UNCHANGED", {"same": edited_before == edited_after, "after": "" if edited_after == null else str(edited_after.get_path())})

	var start = host.call_tool("runtime.run", {"action": "start", "scene": "res://player.tscn", "ready_marker": "player_ready", "timeout_ms": 15000}, false, false)
	_emit("RUN_START", start)
	var run_id := ""
	if start.get("ok", false):
		run_id = start["data"].get("run_id", "")
	var ready_seen := false
	for i in range(30):
		if run_id == "":
			break
		await get_tree().process_frame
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
	await get_tree().process_frame
	get_tree().quit(0)
