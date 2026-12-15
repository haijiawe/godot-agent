@tool
extends EditorPlugin

var host
var root: Node
var root_session := ""
var failures: Array = []

func _enter_tree() -> void:
	if OS.get_cmdline_args().has("--agent-frame-smoke"):
		return
	call_deferred("_run")

func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G3B_PASS=", name)
	else:
		failures.append(name)
		print("G3B_FAIL=", name, " ", JSON.stringify(detail))

func _call(tool: String, args: Dictionary = {}, options: Dictionary = {}) -> Dictionary:
	return host.call_tool_ex(root_session, tool, args, options)

func _data(result: Dictionary) -> Dictionary:
	var value = result.get("data", {})
	return value if value is Dictionary else {}

func _has_tool(tools: Array, name: String) -> bool:
	for item in tools:
		if String(Dictionary(item).get("name", "")) == name:
			return true
	return false

func _node(path: String) -> Node:
	if root == null:
		return null
	return root.get_node_or_null(path)

func _mutate(operations: Array, dry_run: bool = true) -> Dictionary:
	return _call("scene.mutate", {"operations": operations}, {"dry_run": dry_run})

func _query(path: String, properties: Array = []) -> Dictionary:
	var args := {"path": path}
	if not properties.is_empty():
		args["properties"] = properties
	return _call("resource.query", args)

func _query_handle(handle: int, properties: Array = []) -> Dictionary:
	var args := {"handle": handle}
	if not properties.is_empty():
		args["properties"] = properties
	return _call("resource.query", args)

func _call_confirmed(tool: String, args: Dictionary) -> Dictionary:
	var request: Dictionary = host.request_confirmation(root_session, tool, args, false)
	if not bool(request.get("ok", false)):
		return request
	var token := String(_data(request).get("token", ""))
	return _call(tool, args, {"dry_run": false, "confirm_token": token})

func _call_token(tool: String, args: Dictionary, token: String) -> Dictionary:
	return _call(tool, args, {"dry_run": false, "confirm_token": token})

func _await_frames(count: int = 4) -> void:
	for i in range(count):
		await get_tree().process_frame

func _poll_import(task_id: String, limit: int = 600) -> Dictionary:
	var status := {}
	for i in range(limit):
		var response := _call("resource.import_status", {"task_id": task_id})
		status = _data(response)
		var state := String(status.get("status", ""))
		if state == "done" or state == "failed":
			return status
		await get_tree().process_frame
	return status

func _color_close(value: Variant, r: float, g: float, b: float) -> bool:
	if value is Color:
		var color: Color = value
		return abs(color.r - r) < 0.01 and abs(color.g - g) < 0.01 and abs(color.b - b) < 0.01
	if value is not Array or Array(value).size() < 3:
		return false
	var c: Array = value
	return abs(float(c[0]) - r) < 0.01 and abs(float(c[1]) - g) < 0.01 and abs(float(c[2]) - b) < 0.01

func _wait_for_scene(path: String) -> Node:
	EditorInterface.open_scene_from_path(path)
	var waited := 0
	var scene_root := EditorInterface.get_edited_scene_root()
	while scene_root == null and waited < 180:
		await get_tree().process_frame
		scene_root = EditorInterface.get_edited_scene_root()
		waited += 1
	return scene_root

func _run() -> void:
	var fs = EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for i in range(30):
		await get_tree().process_frame

	host = Engine.get_singleton("AgentHost")
	_check(host != null, "singleton_present")
	if host == null:
		print("G3B_FAILURES=1")
		get_tree().quit(2)
		return

	var snapshot: Dictionary = host.get_snapshot()
	root_session = String(snapshot.get("session_id", ""))
	var write_tools: Array = snapshot.get("tools", [])
	_check(_has_tool(write_tools, "resource.query"), "resource_query_visible")
	_check(_has_tool(write_tools, "resource.mutate"), "resource_mutate_visible")
	_check(_has_tool(write_tools, "resource.save"), "resource_save_visible")
	_check(_has_tool(write_tools, "resource.release"), "resource_release_visible")
	_check(_has_tool(write_tools, "resource.import_settings"), "resource_import_visible")
	_check(_has_tool(write_tools, "resource.import_status"), "resource_import_status_visible")

	var read_session: Dictionary = host.create_session("read-only")
	var read_sid := String(read_session.get("id", ""))
	var read_tools: Array = host.list_tools_for_session(read_sid)
	_check(_has_tool(read_tools, "resource.query"), "resource_query_visible_read_only")
	_check(not _has_tool(read_tools, "resource.mutate"), "resource_mutate_hidden_read_only")
	_check(not _has_tool(read_tools, "resource.save"), "resource_save_hidden_read_only")
	_check(not _has_tool(read_tools, "resource.import_settings"), "resource_import_hidden_read_only")
	_check(_has_tool(read_tools, "resource.import_status"), "resource_import_status_visible_read_only")

	var danger_session: Dictionary = host.create_session("danger")
	var danger_tools: Array = host.list_tools_for_session(danger_session.get("id", ""))
	_check(bool(danger_session.get("capped", false)), "danger_capped_at_write")
	_check(_has_tool(danger_tools, "resource.mutate"), "resource_mutate_visible_danger")
	_check(_has_tool(danger_tools, "resource.import_settings"), "resource_import_visible_danger")

	root = await _wait_for_scene("res://g3b_scene.tscn")
	_check(root != null, "edited_scene_open")
	if root == null:
		print("G3B_FAILURES=", failures.size())
		get_tree().quit(2)
		return
	await _await_frames(8)
	_check(String(root.name) == "G3BRoot", "edited_scene_root_name", String(root.name))
	var mesh: Node = _node("Mesh")
	_check(mesh != null, "mesh_present")

	var hash_before := FileAccess.get_sha256("res://g3b_base.tres")
	_check(not hash_before.is_empty(), "base_hash_available")

	var import_hash := FileAccess.get_sha256("res://g3b_import_ok.svg")
	_check(not import_hash.is_empty(), "import_source_hash_available")
	var import_dry := _call("resource.import_settings", {"action": "import",
		"paths": ["res://g3b_import_ok.svg"],
	}, {"dry_run": true})
	var import_dry_data := _data(import_dry)
	_check(String(import_dry.get("code", "")) == "ok", "import_dry_ok", import_dry)
	_check(bool(import_dry_data.get("applied", true)) == false, "import_dry_not_applied", import_dry)
	_check(not import_dry_data.has("task_id"), "import_dry_no_task", import_dry)

	var import_start := _call("resource.import_settings", {"action": "import",
		"paths": ["res://g3b_import_ok.svg"],
	}, {"dry_run": false})
	var import_start_data := _data(import_start)
	var import_task := String(import_start_data.get("task_id", ""))
	_check(String(import_start.get("code", "")) == "ok", "import_start_ok", import_start)
	_check(not import_task.is_empty(), "import_task_id", import_start)
	_check(String(import_start_data.get("status", "")) == "queued", "import_starts_queued", import_start)
	var import_status := await _poll_import(import_task)
	_check(String(import_status.get("status", "")) == "done", "import_task_done", import_status)
	_check(int(import_status.get("done", 0)) == 1, "import_task_done_count", import_status)
	_check(FileAccess.file_exists("res://g3b_import_ok.svg.import"), "import_sidecar_exists")
	_check(FileAccess.get_sha256("res://g3b_import_ok.svg") == import_hash, "import_does_not_change_source_hash")

	var bulk_paths: Array = []
	for i in range(8):
		bulk_paths.append("res://g3b_import_ok.svg")
	var bulk_gate := _call("resource.import_settings", {"action": "import", "paths": bulk_paths}, {"dry_run": false})
	var bulk_gate_data := _data(bulk_gate)
	var bulk_token := String(bulk_gate_data.get("confirm_token", ""))
	_check(String(bulk_gate.get("code", "")) == "confirmation_required", "bulk_import_gate_required", bulk_gate)
	_check(String(bulk_gate_data.get("reason", "")) == "bulk_import" and int(bulk_gate_data.get("path_count", 0)) == 8, "bulk_import_gate_metadata", bulk_gate)
	_check(not bulk_token.is_empty() and not bulk_gate_data.has("task_id"), "bulk_import_gate_no_task", bulk_gate)
	var bulk_start := _call_token("resource.import_settings", {"action": "import", "paths": bulk_paths}, bulk_token)
	var bulk_task := String(_data(bulk_start).get("task_id", ""))
	_check(String(bulk_start.get("code", "")) == "ok" and not bulk_task.is_empty(), "bulk_import_confirmed_starts", bulk_start)
	var bulk_status := await _poll_import(bulk_task)
	_check(String(bulk_status.get("status", "")) == "done" and int(bulk_status.get("done", 0)) == 8, "bulk_import_confirmed_done", bulk_status)

	var burst: Array = []
	var burst_ids_ok := true
	for i in range(8):
		var item := _call("resource.import_settings", {"action": "import",
			"paths": ["res://g3b_import_ok.svg"],
		}, {"dry_run": false})
		var burst_id := String(_data(item).get("task_id", ""))
		if burst_id.is_empty():
			burst_ids_ok = false
		burst.append(burst_id)
	_check(burst_ids_ok, "import_queue_accepts_eight")
	var ninth := _call("resource.import_settings", {"action": "import",
		"paths": ["res://g3b_import_ok.svg"],
	}, {"dry_run": false})
	_check(String(ninth.get("code", "")) == "busy", "import_queue_rejects_ninth", ninth)
	var burst_done := true
	for task in burst:
		var state := await _poll_import(task)
		if String(state.get("status", "")) != "done":
			burst_done = false
			break
	_check(burst_done, "import_queue_busy_then_drains")

	var bad_hash := FileAccess.get_sha256("res://g3b_import_bad.png")
	_check(not bad_hash.is_empty(), "bad_import_source_hash_available")
	var bad_start := _call("resource.import_settings", {"action": "import",
		"paths": ["res://g3b_import_bad.png"],
	}, {"dry_run": false})
	var bad_start_data := _data(bad_start)
	var bad_task := String(bad_start_data.get("task_id", ""))
	_check(String(bad_start.get("code", "")) == "ok", "bad_import_start_ok", bad_start)
	_check(not bad_task.is_empty(), "bad_import_task_id", bad_start)
	var bad_status := await _poll_import(bad_task)
	_check(String(bad_status.get("status", "")) == "failed", "bad_import_task_failed", bad_status)
	_check(not String(bad_status.get("error", "")).is_empty(), "bad_import_has_reason", bad_status)
	_check(FileAccess.get_sha256("res://g3b_import_bad.png") == bad_hash, "bad_import_does_not_change_source_hash")
	_check(FileAccess.get_file_as_string("res://g3b_import_bad.png.import").contains("valid=false"), "bad_import_sidecar_invalid")

	var bad_sync := _call("resource.import_settings", {"action": "import",
		"paths": ["res://g3b_import_bad.png"],
		"async": false,
	}, {"dry_run": false})
	var bad_sync_data := _data(bad_sync)
	_check(String(bad_sync.get("code", "")) == "process_failed", "bad_import_sync_fails", bad_sync)
	_check(int(bad_sync_data.get("failed", 0)) == 1, "bad_import_sync_failed_count", bad_sync)
	_check(FileAccess.get_sha256("res://g3b_import_bad.png") == bad_hash, "bad_import_sync_does_not_change_source_hash")

	var flaky_sidecar := FileAccess.get_file_as_string("res://g3b_import_flaky.png.import")
	_check(not flaky_sidecar.is_empty() and not flaky_sidecar.contains("valid=false"), "flaky_import_starts_valid")
	var flaky_file := FileAccess.open("res://g3b_import_flaky.png", FileAccess.WRITE)
	flaky_file.store_buffer(PackedByteArray([9, 8, 7, 6, 5]))
	flaky_file.close()
	var flaky_hash := FileAccess.get_sha256("res://g3b_import_flaky.png")
	var flaky_start := _call("resource.import_settings", {"action": "import",
		"paths": ["res://g3b_import_flaky.png"],
	}, {"dry_run": false})
	var flaky_task := String(_data(flaky_start).get("task_id", ""))
	var flaky_status := await _poll_import(flaky_task)
	_check(String(flaky_status.get("status", "")) == "failed", "flaky_import_fails", flaky_status)
	# The editor rescans a corrupt source and rewrites the sidecar with
	# valid=false, so byte equality cannot hold. What must hold: the sidecar is
	# still a parseable import record that names the same source, never truncated.
	var after_sidecar := FileAccess.get_file_as_string("res://g3b_import_flaky.png.import")
	var after_config := ConfigFile.new()
	var sidecar_parsed := after_sidecar.length() > 0 and after_config.parse(after_sidecar) == OK
	var sidecar_source := ""
	if sidecar_parsed:
		sidecar_source = String(after_config.get_value("deps", "source_file", ""))
	_check(sidecar_parsed and sidecar_source == "res://g3b_import_flaky.png", "flaky_import_sidecar_intact", after_sidecar)
	_check(FileAccess.get_sha256("res://g3b_import_flaky.png") == flaky_hash, "flaky_import_preserves_source")

	var absent_task := _call("resource.import_status", {"task_id": "imp-does-not-exist"})
	_check(String(absent_task.get("code", "")) == "not_found", "unknown_import_task_not_found", absent_task)

	var base := _query("res://g3b_base.tres", ["albedo_color", "roughness"])
	_check(String(base.get("code", "")) == "ok", "base_query_ok", base)
	var base_data := _data(base)
	var base_handle := int(base_data.get("handle", 0))
	_check(base_handle > 0, "base_handle_positive", base)
	_check(String(base_data.get("type", "")) == "StandardMaterial3D", "base_type", base)
	var base_props := Dictionary(base_data.get("properties", {}))
	_check(_color_close(base_props.get("albedo_color", []), 0.2, 0.3, 0.4), "base_albedo_color", base)
	_check(abs(float(base_props.get("roughness", 0.0)) - 0.5) < 0.01, "base_roughness", base)

	var base_again := _query("res://g3b_base.tres")
	var base_again_data := _data(base_again)
	_check(int(base_again_data.get("handle", -1)) == base_handle, "same_path_same_handle", base_again)
	_check(bool(base_again_data.get("cached", false)), "same_path_cached", base_again)

	var created := _call("resource.mutate", {
		"action": "create",
		"type": "StandardMaterial3D",
		"properties": {"albedo_color": [1.0, 0.0, 0.0, 1.0], "roughness": 0.2},
	}, {"dry_run": false})
	_check(String(created.get("code", "")) == "ok", "create_material_ok", created)
	var created_data := _data(created)
	var material_handle := int(created_data.get("handle", 0))
	_check(material_handle > 0, "create_material_handle", created)
	_check(String(created_data.get("type", "")) == "StandardMaterial3D", "create_material_type", created)

	var read_back := _query_handle(material_handle, ["albedo_color", "roughness"])
	var read_data := _data(read_back)
	var read_props := Dictionary(read_data.get("properties", {}))
	_check(_color_close(read_props.get("albedo_color", []), 1.0, 0.0, 0.0), "created_albedo_readback", read_back)
	_check(abs(float(read_props.get("roughness", 0.0)) - 0.2) < 0.01, "created_roughness_readback", read_back)

	var dry_create := _call("resource.mutate", {
		"action": "create",
		"type": "StandardMaterial3D",
		"properties": {"albedo_color": [0.0, 1.0, 0.0, 1.0]},
	}, {"dry_run": true})
	_check(String(dry_create.get("code", "")) == "ok", "dry_create_ok", dry_create)
	_check(bool(_data(dry_create).get("applied", true)) == false, "dry_create_not_applied", dry_create)
	_check(not _data(dry_create).has("handle"), "dry_create_no_handle", dry_create)

	var bad_handle := _query_handle(999999)
	_check(String(bad_handle.get("code", "")) == "not_found", "unknown_handle_rejected", bad_handle)

	var bad_type := _call("resource.mutate", {"action": "create", "type": "Node"}, {"dry_run": false})
	_check(String(bad_type.get("code", "")) == "invalid_params", "non_resource_type_rejected", bad_type)

	var bad_property := _call("resource.mutate", {
		"action": "set",
		"handle": material_handle,
		"properties": {"no_such_property": 1},
	}, {"dry_run": false})
	_check(String(bad_property.get("code", "")) == "invalid_params", "unknown_resource_property_rejected", bad_property)

	var bad_attach := _mutate([{"op": "set", "node": "Mesh", "properties": {"material_override": {"handle": 999999}}}], false)
	_check(String(bad_attach.get("code", "")) == "invalid_params", "unknown_object_handle_rejected", bad_attach)
	var mesh_material = mesh.get("material_override") if mesh != null else null
	_check(mesh != null and mesh_material == null, "bad_attach_left_mesh_unchanged")

	var attach := _mutate([{"op": "set", "node": "Mesh", "properties": {"material_override": {"handle": material_handle}}}], false)
	_check(String(attach.get("code", "")) == "ok", "attach_material_ok", attach)
	mesh_material = mesh.get("material_override") if mesh != null else null
	_check(mesh != null and mesh_material != null, "material_override_applied")
	if mesh_material != null:
		_check(_color_close(mesh_material.get("albedo_color"), 1.0, 0.0, 0.0), "material_override_is_created")

	var dry_save := _call("resource.save", {
		"handle": material_handle,
		"path": "res://g3b_generated.tres",
	}, {"dry_run": true})
	_check(String(dry_save.get("code", "")) == "ok", "dry_save_ok", dry_save)
	_check(bool(_data(dry_save).get("applied", true)) == false, "dry_save_not_applied", dry_save)
	_check(not FileAccess.file_exists("res://g3b_generated.tres"), "dry_save_no_file")

	var no_confirm := _call("resource.save", {
		"handle": material_handle,
		"path": "res://g3b_generated.tres",
	}, {"dry_run": false})
	_check(String(no_confirm.get("code", "")) == "confirmation_required", "save_requires_confirmation", no_confirm)

	var saved := _call_confirmed("resource.save", {
		"handle": material_handle,
		"path": "res://g3b_generated.tres",
	})
	_check(String(saved.get("code", "")) == "ok", "save_material_ok", saved)
	_check(bool(_data(saved).get("applied", false)), "save_material_applied", saved)
	_check(FileAccess.file_exists("res://g3b_generated.tres"), "save_material_file_exists")
	var saved_handle := int(_data(saved).get("handle", 0))
	_check(saved_handle == material_handle, "save_keeps_handle", saved)

	var saved_query := _query("res://g3b_generated.tres", ["albedo_color"])
	var saved_data := _data(saved_query)
	_check(int(saved_data.get("handle", -1)) == material_handle, "saved_path_reuses_handle", saved_query)
	_check(_color_close(Dictionary(saved_data.get("properties", {})).get("albedo_color", []), 1.0, 0.0, 0.0), "saved_color_readback", saved_query)

	var overwrite_guard := _call("resource.save", {
		"handle": material_handle,
		"path": "res://g3b_base.tres",
	}, {"dry_run": true})
	_check(String(overwrite_guard.get("code", "")) == "precondition_failed", "save_existing_requires_overwrite", overwrite_guard)

	var scene_save_error := EditorInterface.save_scene()
	_check(scene_save_error == OK, "scene_save_ok", scene_save_error)

	root = await _wait_for_scene("res://g3b_scene.tscn")
	await _await_frames(8)
	mesh = _node("Mesh")
	_check(root != null and mesh != null, "scene_reopen_root", root)
	mesh_material = mesh.get("material_override") if mesh != null else null
	_check(mesh_material != null, "reopen_material_override_present")
	if mesh_material != null:
		_check(String(mesh_material.get("resource_path")) == "res://g3b_generated.tres", "reopen_material_path", String(mesh_material.get("resource_path")))
		_check(_color_close(mesh_material.get("albedo_color"), 1.0, 0.0, 0.0), "reopen_material_color")

	var reopened := _query("res://g3b_generated.tres")
	var reopened_handle := int(_data(reopened).get("handle", 0))
	_check(reopened_handle > 0, "reopened_query_handle", reopened)

	var count_before := int(_data(reopened).get("handle_count", -1))
	var revision_before := int(_data(reopened).get("revision", 0))
	var writes_ok := true
	for i in range(100):
		var write := _call("resource.mutate", {
			"action": "set",
			"handle": reopened_handle,
			"properties": {"roughness": float(i) / 100.0},
		}, {"dry_run": false})
		if String(write.get("code", "")) != "ok":
			writes_ok = false
			break
	var after_writes := _query_handle(reopened_handle, ["roughness"])
	var after_data := _data(after_writes)
	_check(writes_ok, "hundred_property_writes_ok")
	_check(int(after_data.get("handle_count", -2)) == count_before, "hundred_property_writes_no_handle_leak", after_writes)
	_check(int(after_data.get("revision", 0)) > revision_before, "hundred_property_writes_revision", after_writes)

	var released := _call("resource.release", {"handle": reopened_handle})
	_check(String(released.get("code", "")) == "ok", "release_handle_ok", released)
	var after_release := _query_handle(reopened_handle)
	_check(String(after_release.get("code", "")) == "stale_handle" and String(_data(after_release).get("reason", "")) == "stale_handle", "released_handle_stale", after_release)
	var after_release_path := _query("res://g3b_generated.tres")
	_check(String(after_release_path.get("code", "")) == "ok", "path_query_after_release_ok", after_release_path)
	_check(int(_data(after_release_path).get("handle", -1)) != reopened_handle, "released_handle_not_reused", after_release_path)

	var missing := _query("res://missing_resource.tres")
	_check(String(missing.get("code", "")) == "not_found", "missing_resource_not_found", missing)
	_check(FileAccess.get_sha256("res://g3b_base.tres") == hash_before, "missing_query_does_not_change_base_hash")

	print("G3B_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	print("G3B_FAILURES=", failures.size())
	get_tree().quit(0 if failures.is_empty() else 2)
