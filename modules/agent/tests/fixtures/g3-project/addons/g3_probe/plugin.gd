@tool
extends EditorPlugin

var host
var root: Node
var failures: Array = []

func _enter_tree() -> void:
	if OS.get_cmdline_args().has("--agent-frame-smoke"):
		return
	call_deferred("_run")

func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G3_PASS=", name)
	else:
		failures.append(name)
		print("G3_FAIL=", name, " ", JSON.stringify(detail))

func _set_file_readonly(path: String, read_only: bool) -> int:
	if OS.get_name() == "Windows":
		return FileAccess.set_read_only_attribute(path, read_only)
	var output: Array = []
	var code := OS.execute("chmod", ["444" if read_only else "644", ProjectSettings.globalize_path(path)], output)
	return OK if code == 0 else FAILED

func _call(tool: String, args: Dictionary = {}, options: Dictionary = {}) -> Dictionary:
	return host.call_tool_ex(root_session, tool, args, options)

func _undo_redo() -> UndoRedo:
	var manager = EditorInterface.get_editor_undo_redo()
	var history_id := manager.get_object_history_id(root)
	return manager.get_history_undo_redo(history_id)

func _undo() -> void:
	_undo_redo().undo()

func _redo() -> void:
	_undo_redo().redo()

func _has_tool(tools: Array, name: String) -> bool:
	for item in tools:
		if String(Dictionary(item).get("name", "")) == name:
			return true
	return false

func _unique_tool_names(tools: Array) -> bool:
	var seen := {}
	for item in tools:
		var key := String(Dictionary(item).get("name", ""))
		if key.is_empty() or seen.has(key):
			return false
		seen[key] = true
	return true

func _is_subset(subset: Array, superset: Array) -> bool:
	for item in subset:
		if not _has_tool(superset, String(Dictionary(item).get("name", ""))):
			return false
	return true

func _node(path: String) -> Node:
	if root == null:
		return null
	return root.get_node_or_null(path)

func _count_prefix(prefix: String) -> int:
	if root == null:
		return -1
	var count := 0
	for i in range(root.get_child_count()):
		if String(root.get_child(i).name).begins_with(prefix):
			count += 1
	return count

func _mutate(operations: Array, dry_run: bool = true, scene_path: String = "", base_version: int = 0) -> Dictionary:
	var args := {"operations": operations}
	if not scene_path.is_empty():
		args["scene_path"] = scene_path
	if base_version > 0:
		args["base_version"] = base_version
	return _call("scene.mutate", args, {"dry_run": dry_run})

func _mutate_token(operations: Array, token: String, dry_run: bool = false) -> Dictionary:
	return _call("scene.mutate", {"operations": operations}, {"dry_run": dry_run, "confirm_token": token})

func _data(result: Dictionary) -> Dictionary:
	var value = result.get("data", {})
	return value if value is Dictionary else {}

func _await_frames(count: int = 4) -> void:
	for i in range(count):
		await get_tree().process_frame

func _call_confirmed(tool: String, args: Dictionary) -> Dictionary:
	var request: Dictionary = host.request_confirmation(root_session, tool, args, false)
	if not bool(request.get("ok", false)):
		return request
	var token := String(_data(request).get("token", ""))
	return _call(tool, args, {"dry_run": false, "confirm_token": token})

func _wait_scene_path(path: String, limit: int = 300) -> Dictionary:
	var data := {}
	for i in range(limit):
		await get_tree().process_frame
		data = _data(_call("scene.query", {"depth": 1}))
		if String(data.get("scene_path", "")) == path:
			return data
	return data

func _query_has_node(data: Dictionary, path: String) -> bool:
	for item in Array(data.get("nodes", [])):
		if String(Dictionary(item).get("path", "")) == path:
			return true
	return false

func _handle_for(data: Dictionary, path: String) -> int:
	for item in Array(data.get("nodes", [])):
		var node := Dictionary(item)
		if String(node.get("path", "")) == path:
			return int(node.get("handle", 0))
	return 0

func _node_entry(data: Dictionary, path: String) -> Dictionary:
	for item in Array(data.get("nodes", [])):
		var node := Dictionary(item)
		if String(node.get("path", "")) == path:
			return node
	return {}

func _step(data: Dictionary, index: int) -> Dictionary:
	var steps := Array(data.get("steps", []))
	if index < 0 or index >= steps.size():
		return {}
	return Dictionary(steps[index])

func _saved_node_groups(path: String, node_name: String) -> Array:
	var packed = ResourceLoader.load(path, "", ResourceLoader.CACHE_MODE_IGNORE)
	var groups: Array = []
	if packed == null:
		return groups
	var state = packed.get_state()
	for i in range(state.get_node_count()):
		if String(state.get_node_name(i)) == node_name:
			var names = state.get_node_groups(i)
			for name in names:
				groups.append(String(name))
			break
	return groups

func _saved_instance_path(path: String, node_name: String) -> String:
	var packed = ResourceLoader.load(path, "", ResourceLoader.CACHE_MODE_IGNORE)
	if packed == null:
		return ""
	var state = packed.get_state()
	for i in range(state.get_node_count()):
		if String(state.get_node_name(i)) == node_name:
			var instance = state.get_node_instance(i)
			if instance != null:
				return instance.get_path()
			break
	return ""

func _saved_connection_signals(path: String) -> Array:
	var packed = ResourceLoader.load(path, "", ResourceLoader.CACHE_MODE_IGNORE)
	var signals: Array = []
	if packed == null:
		return signals
	var state = packed.get_state()
	for i in range(state.get_connection_count()):
		signals.append(String(state.get_connection_signal(i)))
	return signals

var root_session := ""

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
		print("G3_FAILURES=1")
		get_tree().quit(2)
		return

	var snapshot: Dictionary = host.get_snapshot()
	root_session = String(snapshot.get("session_id", ""))
	var default_tools: Array = host.get_snapshot().get("tools", [])
	_check(String(snapshot.get("tier", "")) == "write", "default_session_write", snapshot)
	# The tool surface keeps growing, so the check is structural: the write tier is a
	# non-empty set of uniquely named tools, and the tiers stack below.
	_check(default_tools.size() > 0 and _unique_tool_names(default_tools), "editor_write_tool_count", default_tools)
	_check(_has_tool(default_tools, "scene.mutate"), "scene_mutate_visible")
	_check(_has_tool(default_tools, "scene.query"), "scene_query_preserved")
	_check(_has_tool(default_tools, "scene.open") and _has_tool(default_tools, "scene.save"), "scene_io_visible")
	_check(_has_tool(default_tools, "scene.create"), "scene_create_visible")

	var read_session: Dictionary = host.create_session("read-only")
	var read_sid := String(read_session.get("id", ""))
	var read_tools: Array = host.list_tools_for_session(read_sid)
	_check(read_tools.size() > 0 and read_tools.size() < default_tools.size() and _is_subset(read_tools, default_tools), "editor_read_tool_count", read_tools)
	_check(not _has_tool(read_tools, "scene.mutate"), "scene_mutate_hidden_in_read_only")
	_check(_has_tool(read_tools, "scene.open") and not _has_tool(read_tools, "scene.save"), "scene_open_read_only")

	var danger_session: Dictionary = host.create_session("danger")
	var danger_sid := String(danger_session.get("id", ""))
	var danger_tools: Array = host.list_tools_for_session(danger_sid)
	# danger is capped at the host tier, so it must expose exactly the write surface
	_check(danger_tools.size() == default_tools.size() and _is_subset(default_tools, danger_tools), "editor_danger_tool_count", danger_tools)
	_check(bool(danger_session.get("capped", false)), "danger_session_capped_at_write", danger_session)
	_check(_has_tool(danger_tools, "scene.mutate"), "scene_mutate_visible_in_danger")
	_check(_has_tool(danger_tools, "scene.save"), "scene_save_visible_in_danger")

	EditorInterface.open_scene_from_path("res://g3_scene.tscn")
	waited = 0
	root = EditorInterface.get_edited_scene_root()
	while root == null and waited < 180:
		await get_tree().process_frame
		root = EditorInterface.get_edited_scene_root()
		waited += 1
	_check(root != null, "edited_scene_open")
	if root == null:
		print("G3_FAILURES=", failures.size())
		get_tree().quit(2)
		return
	await _await_frames(8)
	_check(String(root.name) == "G3Root", "edited_scene_root_name", String(root.name))
	_check(_node("Marker") != null, "marker_present")

	var handle_query: Dictionary = _call("scene.query", {"root": "/root/G3Root", "depth": 2, "include_handles": true})
	var handle_data := _data(handle_query)
	var root_handle := _handle_for(handle_data, "/root/G3Root")
	var marker_handle := _handle_for(handle_data, "/root/G3Root/Marker")
	_check(String(handle_query.get("code", "")) == "ok" and bool(handle_data.get("handles", false)) and root_handle > 0 and marker_handle > 0, "node_handles_issued", handle_query)

	var handle_query_again: Dictionary = _call("scene.query", {"root": "/root/G3Root", "depth": 2, "include_handles": true})
	_check(_handle_for(_data(handle_query_again), "/root/G3Root") == root_handle and _handle_for(_data(handle_query_again), "/root/G3Root/Marker") == marker_handle, "node_handle_reused", handle_query_again)

	var version_query: Dictionary = _call("scene.query", {"depth": 1})
	var version_before := int(_data(version_query).get("scene_version", 0))
	_check(String(version_query.get("code", "")) == "ok" and version_before > 0, "scene_version_present", version_query)

	var zero_base: Dictionary = _call("scene.mutate", {"operations": [{"op": "set", "node": "Marker", "properties": {"position": [0, 0]}}], "base_version": 0}, {"dry_run": true})
	_check(String(zero_base.get("code", "")) == "invalid_params", "base_version_zero_rejected", zero_base)
	var negative_base: Dictionary = _call("scene.mutate", {"operations": [{"op": "set", "node": "Marker", "properties": {"position": [0, 0]}}], "base_version": -1}, {"dry_run": true})
	_check(String(negative_base.get("code", "")) == "invalid_params", "base_version_negative_rejected", negative_base)

	var version_set: Dictionary = _mutate([{"op": "set", "node": "Marker", "properties": {"position": [3, 4]}}], false, "", version_before)
	var version_after_accept := int(_data(version_set).get("scene_version", 0))
	_check(String(version_set.get("code", "")) == "ok" and version_after_accept > version_before, "base_version_current_accepted", version_set)
	_check(_node("Marker").position == Vector2(3, 4), "base_version_set_applied")

	var stale_version: Dictionary = _mutate([{"op": "set", "node": "Marker", "properties": {"position": [9, 9]}}], false, "", version_before)
	_check(String(stale_version.get("code", "")) == "conflict" and String(_data(stale_version).get("reason", "")) == "scene_version_mismatch" and int(_data(stale_version).get("current_version", 0)) == version_after_accept, "base_version_stale_rejected", stale_version)
	_check(_node("Marker").position == Vector2(3, 4), "base_version_conflict_no_write")

	_undo()
	await _await_frames()
	_check(_node("Marker").position == Vector2(1, 2), "base_version_undo_restores")
	var version_after_undo := int(_data(_call("scene.query", {"depth": 1})).get("scene_version", 0))
	_check(version_after_undo > version_after_accept, "scene_version_tracks_undo", str(version_after_undo))
	var stale_after_undo: Dictionary = _mutate([{"op": "set", "node": "Marker", "properties": {"position": [5, 5]}}], false, "", version_after_accept)
	_check(String(stale_after_undo.get("code", "")) == "conflict" and int(_data(stale_after_undo).get("current_version", 0)) == version_after_undo, "base_version_undo_conflict", stale_after_undo)

	var connect_args := {"op": "connect", "node": ".", "signal": "probe_signal", "target": ".", "method": "on_probe_signal"}
	var connect_dry: Dictionary = _mutate([connect_args], true)
	_check(String(connect_dry.get("code", "")) == "ok" and not root.is_connected("probe_signal", Callable(root, "on_probe_signal")), "connect_dry_run_ok", connect_dry)
	var bad_signal: Dictionary = _mutate([{"op": "connect", "node": ".", "signal": "missing_signal", "target": ".", "method": "on_probe_signal"}], false)
	_check(String(bad_signal.get("code", "")) == "invalid_params", "connect_invalid_signal_rejected", bad_signal)
	var bad_method: Dictionary = _mutate([{"op": "connect", "node": ".", "signal": "probe_signal", "target": ".", "method": "missing_method"}], false)
	_check(String(bad_method.get("code", "")) == "invalid_params", "connect_invalid_method_rejected", bad_method)
	var wrong_type_connect: Dictionary = _mutate([{"op": "connect", "node": ".", "signal": "probe_signal", "target": ".", "method": "on_probe_signal_wrong_type"}], false)
	_check(String(wrong_type_connect.get("code", "")) == "invalid_params" and not root.is_connected("probe_signal", Callable(root, "on_probe_signal_wrong_type")), "connect_signature_type_rejected", wrong_type_connect)
	var no_args_connect: Dictionary = _mutate([{"op": "connect", "node": ".", "signal": "probe_signal", "target": ".", "method": "on_probe_signal_no_args"}], false)
	_check(String(no_args_connect.get("code", "")) == "invalid_params", "connect_signature_arity_rejected", no_args_connect)
	var extra_required_connect: Dictionary = _mutate([{"op": "connect", "node": ".", "signal": "probe_signal", "target": ".", "method": "on_probe_signal_extra_required"}], false)
	_check(String(extra_required_connect.get("code", "")) == "invalid_params", "connect_signature_required_extra_rejected", extra_required_connect)
	var object_mismatch: Dictionary = _mutate([{"op": "connect", "node": ".", "signal": "probe_object_signal", "target": ".", "method": "on_probe_object_node2d"}], false)
	_check(String(object_mismatch.get("code", "")) == "invalid_params", "connect_signature_object_rejected", object_mismatch)
	var extra_default_connect: Dictionary = _mutate([{"op": "connect", "node": ".", "signal": "probe_signal", "target": ".", "method": "on_probe_signal_extra_default"}], false)
	_check(String(extra_default_connect.get("code", "")) == "ok" and root.is_connected("probe_signal", Callable(root, "on_probe_signal_extra_default")), "connect_signature_default_extra_ok", extra_default_connect)
	root.emit_signal("probe_signal", 21)
	_check(int(root.get("probe_value")) == 21 and int(root.get("probe_extra")) == 5, "connect_signature_default_extra_value")
	_undo()
	await _await_frames()
	_check(not root.is_connected("probe_signal", Callable(root, "on_probe_signal_extra_default")), "connect_signature_default_extra_undone")
	var object_ok: Dictionary = _mutate([{"op": "connect", "node": ".", "signal": "probe_object_signal", "target": ".", "method": "on_probe_object_node"}], false)
	_check(String(object_ok.get("code", "")) == "ok" and root.is_connected("probe_object_signal", Callable(root, "on_probe_object_node")), "connect_signature_object_ok", object_ok)
	_undo()
	await _await_frames()
	var connected: Dictionary = _mutate([connect_args], false)
	_check(String(connected.get("code", "")) == "ok" and root.is_connected("probe_signal", Callable(root, "on_probe_signal")), "signal_connect_ok", connected)
	root.emit_signal("probe_signal", 7)
	_check(int(root.get("probe_value")) == 7, "signal_connect_delivers", str(root.get("probe_value")))
	var duplicate_connect: Dictionary = _mutate([connect_args], false)
	_check(String(duplicate_connect.get("code", "")) == "conflict" and String(_data(duplicate_connect).get("reason", "")) == "already_connected", "signal_connect_duplicate_rejected", duplicate_connect)
	_undo()
	await _await_frames()
	_check(not root.is_connected("probe_signal", Callable(root, "on_probe_signal")), "signal_connect_undone")
	root.set("probe_value", 0)
	root.emit_signal("probe_signal", 11)
	_check(int(root.get("probe_value")) == 0, "signal_connect_undo_stops_delivery", str(root.get("probe_value")))
	_redo()
	await _await_frames()
	_check(root.is_connected("probe_signal", Callable(root, "on_probe_signal")), "signal_connect_redo_restores")
	root.emit_signal("probe_signal", 12)
	_check(int(root.get("probe_value")) == 12, "signal_connect_redo_delivers", str(root.get("probe_value")))
	var runtime_connect: Dictionary = _mutate([{"op": "connect", "node": ".", "signal": "runtime_signal", "target": ".", "method": "on_runtime_signal", "persistent": false}], false)
	_check(String(runtime_connect.get("code", "")) == "ok" and root.is_connected("runtime_signal", Callable(root, "on_runtime_signal")), "signal_connect_runtime_ok", runtime_connect)

	var group_create: Dictionary = _mutate([{"op": "create", "parent": "/root/G3Root", "type": "Node2D", "name": "Grouped", "groups": ["agent_group_a", "agent_group_b"]}], false)
	_check(String(group_create.get("code", "")) == "ok" and _node("Grouped") != null, "group_create_ok", group_create)
	var groups_query: Dictionary = _call("scene.query", {"root": "/root/G3Root", "depth": 1})
	var grouped_groups := Array(_node_entry(_data(groups_query), "/root/G3Root/Grouped").get("groups", []))
	_check(grouped_groups.has("agent_group_a") and grouped_groups.has("agent_group_b"), "group_create_query", grouped_groups)
	_undo()
	await _await_frames()
	_check(_node("Grouped") == null, "group_create_undone")
	_redo()
	await _await_frames()
	grouped_groups = Array(_node_entry(_data(_call("scene.query", {"root": "/root/G3Root", "depth": 1})), "/root/G3Root/Grouped").get("groups", []))
	_check(_node("Grouped") != null and grouped_groups.has("agent_group_a") and grouped_groups.has("agent_group_b"), "group_create_redo_restores", grouped_groups)

	var group_add: Dictionary = _mutate([{"op": "group", "node": "Marker", "add": ["agent_group_c"]}], false)
	_check(String(group_add.get("code", "")) == "ok" and _node("Marker").is_in_group("agent_group_c"), "group_add_ok", group_add)
	_undo()
	await _await_frames()
	_check(not _node("Marker").is_in_group("agent_group_c"), "group_add_undone")
	_redo()
	await _await_frames()
	_check(_node("Marker").is_in_group("agent_group_c"), "group_add_redo_restores")

	var duplicate_add: Dictionary = _mutate([{"op": "group", "node": "Marker", "add": ["agent_group_c"]}], false)
	_check(String(duplicate_add.get("code", "")) == "ok" and Array(_step(_data(duplicate_add), 0).get("added", [])).is_empty() and Array(_data(duplicate_add).get("warnings", [])).size() == 1, "group_add_duplicate_noop", duplicate_add)
	var group_remove: Dictionary = _mutate([{"op": "group", "node": "Marker", "remove": ["agent_group_c"]}], false)
	_check(String(group_remove.get("code", "")) == "ok" and not _node("Marker").is_in_group("agent_group_c"), "group_remove_ok", group_remove)
	_undo()
	await _await_frames()
	_check(_node("Marker").is_in_group("agent_group_c"), "group_remove_undo_restores")
	var missing_remove: Dictionary = _mutate([{"op": "group", "node": "Marker", "remove": ["agent_group_missing"]}], false)
	_check(String(missing_remove.get("code", "")) == "ok" and Array(_data(missing_remove).get("warnings", [])).size() == 1, "group_remove_missing_noop", missing_remove)
	var group_delete_conflict: Dictionary = _mutate([{"op": "group", "node": "Grouped", "add": ["agent_group_d"]}, {"op": "delete", "node": "Grouped"}], false)
	_check(String(group_delete_conflict.get("code", "")) == "invalid_params", "group_deleted_same_batch_rejected", group_delete_conflict)
	_check(_node("Grouped") != null and not _node("Grouped").is_in_group("agent_group_d"), "group_delete_conflict_no_write")

	var instance_create: Dictionary = _mutate([{"op": "create", "parent": "/root/G3Root", "name": "Inst", "scene_path": "res://g3_instance.tscn", "properties": {"position": [2, 3]}, "groups": ["instance_added"]}], false)
	_check(String(instance_create.get("code", "")) == "ok" and _node("Inst") != null, "instance_create_ok", instance_create)
	var instance_root := _node("Inst") as Node2D
	_check(instance_root != null and instance_root.position == Vector2(2, 3), "instance_property_applied")
	var instance_file_path := ""
	if instance_root != null:
		instance_file_path = instance_root.get_scene_file_path()
	_check(instance_root != null and instance_file_path == "res://g3_instance.tscn", "instance_scene_path_preserved", instance_file_path)
	_check(_node("Inst/Label") != null and String(_node("Inst/Label").text) == "instanced", "instance_children_present")
	var instance_entry := _node_entry(_data(_call("scene.query", {"root": "/root/G3Root", "depth": 2})), "/root/G3Root/Inst")
	_check(String(instance_entry.get("scene_file_path", "")) == "res://g3_instance.tscn", "instance_query_scene_path", instance_entry)
	var instance_groups := Array(instance_entry.get("groups", []))
	_check(instance_groups.has("instance_group") and instance_groups.has("instance_added"), "instance_groups_query", instance_groups)
	_undo()
	await _await_frames()
	_check(_node("Inst") == null, "instance_create_undone")
	_redo()
	await _await_frames()
	_check(_node("Inst") != null and _node("Inst/Label") != null, "instance_create_redo_restores")
	_check(_node("Inst").is_in_group("instance_group") and _node("Inst").is_in_group("instance_added"), "instance_groups_redo_restores")

	var both_create_sources: Dictionary = _mutate([{"op": "create", "parent": "/root/G3Root", "type": "Node2D", "scene_path": "res://g3_instance.tscn", "name": "BadInstance"}], false)
	_check(String(both_create_sources.get("code", "")) == "invalid_params", "instance_type_and_scene_rejected", both_create_sources)
	_check(_node("BadInstance") == null, "instance_type_and_scene_no_write")
	var missing_scene: Dictionary = _mutate([{"op": "create", "parent": "/root/G3Root", "scene_path": "res://missing_instance.tscn", "name": "BadInstance"}], false)
	_check(String(missing_scene.get("code", "")) == "invalid_params", "instance_missing_scene_rejected", missing_scene)
	_check(_node("BadInstance") == null, "instance_missing_scene_no_write")

	var handle_set: Dictionary = _mutate([{"op": "set", "handle": marker_handle, "properties": {"position": [7, 8]}}], false)
	_check(String(handle_set.get("code", "")) == "ok", "handle_set_ok", handle_set)
	_check(_node("Marker").position == Vector2(7, 8), "handle_set_applied")
	_undo()
	await _await_frames()
	_check(_node("Marker").position == Vector2(1, 2), "handle_set_undone", str(_node("Marker").position))

	var both_refs: Dictionary = _mutate([{"op": "set", "node": "Marker", "handle": marker_handle, "properties": {"position": [0, 0]}}], false)
	_check(String(both_refs.get("code", "")) == "invalid_params", "node_and_handle_rejected", both_refs)

	var unknown_handle_result: Dictionary = _mutate([{"op": "set", "handle": 999999, "properties": {"position": [0, 0]}}], false)
	_check(String(unknown_handle_result.get("code", "")) == "not_found" and String(_data(unknown_handle_result).get("reason", "")) == "unknown_handle", "unknown_node_handle_rejected", unknown_handle_result)

	var other_session: Dictionary = host.create_session("write")
	var other_sid := String(other_session.get("id", ""))
	var cross_session: Dictionary = host.call_tool_ex(other_sid, "scene.mutate", {"operations": [{"op": "set", "handle": marker_handle, "properties": {"position": [0, 0]}}]}, {"dry_run": false})
	_check(String(cross_session.get("code", "")) == "not_found" and String(_data(cross_session).get("reason", "")) == "unknown_handle", "node_handle_scoped_to_session", cross_session)
	host.close_session(other_sid)

	var dry: Dictionary = _mutate([{"op": "create", "parent": "/root/G3Root", "type": "Node2D", "name": "DryNode"}], true)
	_check(String(dry.get("code", "")) == "ok", "dry_run_ok", dry)
	_check(bool(_data(dry).get("applied", true)) == false, "dry_run_not_applied", dry)
	_check(_data(dry).get("undo_seq", -1) == -1, "dry_run_no_data_undo_seq", dry)
	_check(int(dry.get("undo_seq", -1)) == 0, "dry_run_no_envelope_undo_seq", dry)
	_check(_node("DryNode") == null, "dry_run_left_scene_unchanged")

	var bad_type: Dictionary = _mutate([{"op": "create", "parent": "/root/G3Root", "type": "NotANode", "name": "Bad"}], false)
	_check(String(bad_type.get("code", "")) == "invalid_params", "bad_type_rejected", bad_type)

	var atomic_ops: Array = [
		{"op": "create", "parent": "/root/G3Root", "type": "Node2D", "name": "Atomic"},
		{"op": "create", "parent": "/root/G3Root", "type": "NotANode", "name": "Bad2"},
	]
	var atomic: Dictionary = _mutate(atomic_ops, false)
	_check(String(atomic.get("code", "")) == "invalid_params", "atomic_failure_rejected", atomic)
	_check(_node("Atomic") == null, "atomic_failure_no_partial")

	var mismatch: Dictionary = _mutate([{"op": "create", "parent": "/root/G3Root", "type": "Node2D", "name": "WrongScene"}], false, "res://other.tscn")
	_check(String(mismatch.get("code", "")) == "precondition_failed", "scene_path_mismatch_rejected", mismatch)

	var create_ops: Array = []
	for i in range(100):
		create_ops.append({"op": "create", "parent": "/root/G3Root", "type": "Node2D", "name": "Batch" + str(i)})
	var batch: Dictionary = _mutate(create_ops, false)
	_check(String(batch.get("code", "")) == "ok", "batch_create_ok", batch)
	_check(int(_data(batch).get("undo_seq", 0)) > 0, "batch_create_undo_seq", batch)
	_check(_count_prefix("Batch") == 100, "batch_create_count", _count_prefix("Batch"))

	_undo()
	await _await_frames()
	_check(_count_prefix("Batch") == 0, "batch_undo_removes_all", _count_prefix("Batch"))

	_redo()
	await _await_frames()
	_check(_count_prefix("Batch") == 100, "batch_redo_restores_all", _count_prefix("Batch"))

	var bulk_ops: Array = []
	for i in range(11):
		bulk_ops.append({"op": "delete", "node": "Batch" + str(i)})
	var bulk_dry: Dictionary = _mutate(bulk_ops, true)
	_check(String(bulk_dry.get("code", "")) == "ok" and bool(_data(bulk_dry).get("applied", true)) == false and int(_data(bulk_dry).get("removed_subtree", 0)) == 11, "bulk_delete_dry_run_ok", bulk_dry)
	var version_before_gate := int(_data(_call("scene.query", {"depth": 1})).get("scene_version", 0))
	var bulk_gate: Dictionary = _mutate(bulk_ops, false)
	var gate_data := _data(bulk_gate)
	var gate_token := String(gate_data.get("confirm_token", ""))
	_check(String(bulk_gate.get("code", "")) == "confirmation_required" and String(gate_data.get("reason", "")) == "bulk_delete" and gate_token.begins_with("cfm-"), "bulk_delete_requires_confirmation", bulk_gate)
	_check(_count_prefix("Batch") == 100, "bulk_delete_unconfirmed_no_write")
	_check(int(_data(_call("scene.query", {"depth": 1})).get("scene_version", 0)) == version_before_gate, "bulk_delete_unconfirmed_no_version")
	var bulk_confirm: Dictionary = _mutate_token(bulk_ops, gate_token)
	_check(String(bulk_confirm.get("code", "")) == "ok" and _count_prefix("Batch") == 89, "bulk_delete_confirmed_ok", bulk_confirm)
	_undo()
	await _await_frames()
	_check(_count_prefix("Batch") == 100, "bulk_delete_undo_restores")
	var bulk_reuse: Dictionary = _mutate_token(bulk_ops, gate_token)
	_check(String(bulk_reuse.get("code", "")) == "unknown_token" and _count_prefix("Batch") == 100, "bulk_delete_token_single_use", bulk_reuse)

	var multi_ops: Array = [{"op": "delete", "node": "Batch0"}, {"op": "delete", "node": "Batch1"}]
	var multi_gate: Dictionary = _mutate(multi_ops, false)
	var multi_token := String(_data(multi_gate).get("confirm_token", ""))
	_check(String(multi_gate.get("code", "")) == "confirmation_required" and int(_data(multi_gate).get("delete_operations", 0)) == 2, "multi_delete_requires_confirmation", multi_gate)
	_check(_count_prefix("Batch") == 100, "multi_delete_unconfirmed_no_write")
	var multi_confirm: Dictionary = _mutate_token(multi_ops, multi_token)
	_check(String(multi_confirm.get("code", "")) == "ok" and _count_prefix("Batch") == 98, "multi_delete_confirmed_ok", {"result": multi_confirm, "count": _count_prefix("Batch")})
	_undo()
	await _await_frames()
	_check(_count_prefix("Batch") == 100, "multi_delete_undo_restores", {"count": _count_prefix("Batch"), "batch0": _node("Batch0") != null, "batch1": _node("Batch1") != null})

	var single_delete: Dictionary = _mutate([{"op": "delete", "node": "Batch0"}], false)
	_check(String(single_delete.get("code", "")) == "ok" and _count_prefix("Batch") == 99, "single_delete_no_confirmation", single_delete)
	_undo()
	await _await_frames()
	_check(_count_prefix("Batch") == 100, "single_delete_undo_restores")

	var batch_handles: Dictionary = _call("scene.query", {"root": "/root/G3Root", "depth": 1, "include_handles": true})
	var batch0_handle := _handle_for(_data(batch_handles), "/root/G3Root/Batch0")
	_check(batch0_handle > 0 and _handle_for(_data(batch_handles), "/root/G3Root/Marker") == marker_handle, "handles_survive_undo_redo", batch_handles)

	var bad_property: Dictionary = _mutate([{"op": "set", "node": "Batch0", "properties": {"no_such_prop": 1}}], false)
	_check(String(bad_property.get("code", "")) == "invalid_params", "unknown_property_rejected", bad_property)
	_check(_node("Batch0") != null, "invalid_property_left_scene_unchanged")

	var set_result: Dictionary = _mutate([{"op": "set", "node": "Batch0", "properties": {"visible": false, "position": [3, 4]}}], false)
	_check(String(set_result.get("code", "")) == "ok", "set_properties_ok", set_result)
	var batch0 := _node("Batch0")
	_check(batch0 != null and batch0.visible == false, "set_visible_applied")
	_check(batch0 != null and batch0.position == Vector2(3, 4), "set_position_applied", str(batch0.position) if batch0 != null else "missing")

	_undo()
	await _await_frames()
	batch0 = _node("Batch0")
	_check(batch0 != null and batch0.visible == true, "set_visible_undone")
	_check(batch0 != null and batch0.position == Vector2(0, 0), "set_position_undone", str(batch0.position) if batch0 != null else "missing")

	var dry_set: Dictionary = _mutate([{"op": "set", "node": "Batch0", "properties": {"position": [9, 9]}}], true)
	_check(String(dry_set.get("code", "")) == "ok", "dry_set_ok", dry_set)
	_check(_node("Batch0").position == Vector2(0, 0), "dry_set_left_scene_unchanged")

	var parent_result: Dictionary = _mutate([{"op": "create", "parent": "/root/G3Root", "type": "Node2D", "name": "Parent"}], false)
	_check(String(parent_result.get("code", "")) == "ok", "create_parent_ok", parent_result)
	var child_result: Dictionary = _mutate([{"op": "create", "parent": "Parent", "type": "Node2D", "name": "Child"}], false)
	_check(String(child_result.get("code", "")) == "ok", "create_child_ok", child_result)
	_check(_node("Parent/Child") != null, "child_present")

	var subtree_handles: Dictionary = _call("scene.query", {"root": "Parent", "depth": 1, "include_handles": true})
	var parent_handle := _handle_for(_data(subtree_handles), "/root/G3Root/Parent")
	var child_handle := _handle_for(_data(subtree_handles), "/root/G3Root/Parent/Child")
	_check(parent_handle > 0 and child_handle > 0, "subtree_handles_issued", subtree_handles)

	var delete_result: Dictionary = _mutate([{"op": "delete", "handle": parent_handle}], false)
	_check(String(delete_result.get("code", "")) == "ok", "delete_parent_ok", delete_result)
	var removed_count = _data(delete_result).get("removed_subtree", -1)
	_check(float(removed_count) == 2.0, "delete_removed_subtree", delete_result)
	_check(_node("Parent") == null, "delete_parent_applied")
	_check(_node("Parent/Child") == null, "delete_child_applied")

	var stale_parent_result: Dictionary = _mutate([{"op": "delete", "handle": parent_handle}], false)
	_check(String(stale_parent_result.get("code", "")) == "stale_handle" and String(_data(stale_parent_result).get("reason", "")) == "stale_handle", "deleted_parent_handle_stale", stale_parent_result)
	var stale_child_result: Dictionary = _mutate([{"op": "set", "handle": child_handle, "properties": {"visible": false}}], false)
	_check(String(stale_child_result.get("code", "")) == "stale_handle" and String(_data(stale_child_result).get("reason", "")) == "stale_handle", "deleted_child_handle_stale", stale_child_result)

	_undo()
	await _await_frames()
	_check(_node("Parent") != null, "delete_parent_undone")
	_check(_node("Parent/Child") != null, "delete_child_undone")

	var reparent_result: Dictionary = _mutate([{"op": "reparent", "handle": batch0_handle, "parent_handle": marker_handle}], false)
	_check(String(reparent_result.get("code", "")) == "ok", "reparent_ok", reparent_result)
	var moved := _node("Marker/Batch0")
	_check(moved != null, "reparent_applied")
	_check(moved != null and moved.get_parent().name == "Marker", "reparent_parent_name")

	_undo()
	await _await_frames()
	moved = _node("Batch0")
	_check(moved != null and moved.get_parent() == root, "reparent_undone")

	var handle_after_reparent: Dictionary = _mutate([{"op": "set", "handle": batch0_handle, "properties": {"position": [5, 6]}}], false)
	_check(String(handle_after_reparent.get("code", "")) == "ok", "handle_survives_reparent", handle_after_reparent)
	_check(_node("Batch0").position == Vector2(5, 6), "handle_set_after_reparent_applied")
	_undo()
	await _await_frames()

	var duplicate: Dictionary = _mutate([{"op": "create", "parent": "/root/G3Root", "type": "Node2D", "name": "Marker"}], false)
	_check(String(duplicate.get("code", "")) == "ok", "duplicate_create_ok", duplicate)
	_check(_node("Marker2") != null, "duplicate_name_renamed")
	_check(Array(_data(duplicate).get("warnings", [])).size() == 1, "duplicate_name_warning", duplicate)

	var invalid_node: Dictionary = _mutate([{"op": "delete", "node": "MissingNode"}], false)
	_check(String(invalid_node.get("code", "")) == "invalid_params", "missing_node_rejected", invalid_node)

	var scene_sha_before := FileAccess.get_sha256("res://g3_scene.tscn")
	var open_dry: Dictionary = _call("scene.open", {"path": "res://g3_scene.tscn"}, {"dry_run": true})
	var open_dry_data := _data(open_dry)
	_check(String(open_dry.get("code", "")) == "ok" and bool(open_dry_data.get("currently_open", false)) and String(open_dry_data.get("status", "")) == "dry_run", "open_dry_run_current", open_dry)
	var open_bad_ext: Dictionary = _call("scene.open", {"path": "res://g3_base.tres"}, {"dry_run": true})
	_check(String(open_bad_ext.get("code", "")) == "path_denied", "open_rejects_non_scene", open_bad_ext)
	var packed_handles: Dictionary = _call("scene.query", {"scene_path": "res://g3_scene.tscn", "include_handles": true})
	_check(String(packed_handles.get("code", "")) == "invalid_params", "packed_scene_handles_rejected", packed_handles)
	var open_missing: Dictionary = _call("scene.open", {"path": "res://missing_scene.tscn"}, {"dry_run": true})
	_check(String(open_missing.get("code", "")) == "not_found", "open_missing_not_found", open_missing)
	var reload_dirty: Dictionary = _call("scene.open", {"path": "res://g3_scene.tscn", "reload": true}, {"dry_run": false})
	_check(String(reload_dirty.get("code", "")) == "conflict", "open_reload_blocks_dirty", reload_dirty)

	var batch0_before_save := _node("Batch0")
	_check(batch0_before_save != null and batch0_before_save.get_parent() == root, "batch0_parent_before_save")
	_check(batch0_before_save != null and batch0_before_save.get_owner() == root, "batch0_owner_before_save")

	var save_dry: Dictionary = _call("scene.save", {"path": "res://g3_scene.tscn"}, {"dry_run": true})
	var save_dry_data := _data(save_dry)
	_check(String(save_dry.get("code", "")) == "ok" and bool(save_dry_data.get("would_save", false)) and not bool(save_dry_data.get("applied", true)), "save_dry_run_current", save_dry)
	_check(FileAccess.get_sha256("res://g3_scene.tscn") == scene_sha_before, "save_dry_run_no_write")
	var save_no_confirm: Dictionary = _call("scene.save", {"path": "res://g3_scene.tscn"}, {"dry_run": false})
	_check(String(save_no_confirm.get("code", "")) == "confirmation_required", "save_requires_confirmation", save_no_confirm)
	var save_bad_path: Dictionary = _call("scene.save", {"path": "user://g3_saved.tscn"}, {"dry_run": true})
	_check(String(save_bad_path.get("code", "")) == "path_denied", "save_rejects_outside_res", save_bad_path)

	var saved: Dictionary = _call_confirmed("scene.save", {"path": "res://g3_saved.tscn"})
	var saved_data := _data(saved)
	_check(String(saved.get("code", "")) == "ok" and bool(saved_data.get("saved", false)) and bool(saved_data.get("changed_path", false)), "save_as_new_path", saved)
	_check(String(saved_data.get("path", "")) == "res://g3_saved.tscn" and String(saved_data.get("current_path", "")) == "res://g3_scene.tscn", "save_as_reports_paths", saved)
	_check(FileAccess.file_exists("res://g3_saved.tscn"), "save_as_file_exists")
	var saved_text := FileAccess.get_file_as_string("res://g3_saved.tscn")
	_check(saved_text.contains("G3Root") and saved_text.contains("Batch0"), "save_as_writes_scene_content", saved_text.substr(0, 120))
	var saved_grouped_groups := _saved_node_groups("res://g3_saved.tscn", "Grouped")
	_check(saved_grouped_groups.has("agent_group_a") and saved_grouped_groups.has("agent_group_b"), "group_create_persisted", saved_grouped_groups)
	var saved_marker_groups := _saved_node_groups("res://g3_saved.tscn", "Marker")
	_check(saved_marker_groups.has("agent_group_c"), "group_add_persisted", saved_marker_groups)
	var saved_instance_path := _saved_instance_path("res://g3_saved.tscn", "Inst")
	_check(saved_instance_path == "res://g3_instance.tscn", "instance_persisted", saved_instance_path)
	var saved_instance_groups := _saved_node_groups("res://g3_saved.tscn", "Inst")
	_check(saved_instance_groups.has("instance_added") and not saved_instance_groups.has("instance_group"), "instance_groups_persisted", saved_instance_groups)

	var saved_query: Dictionary = await _wait_scene_path("res://g3_saved.tscn")
	_check(String(saved_query.get("scene_path", "")) == "res://g3_saved.tscn", "save_as_updates_edited_path", saved_query)

	var guard_sha := FileAccess.get_sha256("res://g3_scene.tscn")
	var overwrite_guard: Dictionary = _call_confirmed("scene.save", {"path": "res://g3_scene.tscn"})
	_check(String(overwrite_guard.get("code", "")) == "precondition_failed" and bool(_data(overwrite_guard).get("exists", false)), "save_existing_requires_overwrite", overwrite_guard)
	_check(FileAccess.get_sha256("res://g3_scene.tscn") == guard_sha, "save_guard_preserves_file")

	var open_saved: Dictionary = _call("scene.open", {"path": "res://g3_saved.tscn"}, {"dry_run": false})
	_check(String(open_saved.get("code", "")) == "ok" and bool(_data(open_saved).get("currently_open", false)) and not bool(_data(open_saved).get("changed", true)), "open_already_current", open_saved)

	var open_original: Dictionary = _call("scene.open", {"path": "res://g3_scene.tscn"}, {"dry_run": false})
	_check(String(open_original.get("code", "")) == "ok" and bool(_data(open_original).get("changed", false)), "open_original_submitted", open_original)
	var original_query: Dictionary = await _wait_scene_path("res://g3_scene.tscn")
	_check(String(original_query.get("scene_path", "")) == "res://g3_scene.tscn", "open_original_reaches_edited", original_query)
	root = EditorInterface.get_edited_scene_root()
	await _await_frames(8)
	_check(root != null and String(root.name) == "G3Root", "open_original_root", original_query)
	_check(not _query_has_node(original_query, "/root/G3Root/Batch0"), "open_original_is_disk_state", original_query)
	_check(not root.is_connected("probe_signal", Callable(root, "on_probe_signal")), "open_original_without_connection")

	var original_handles: Dictionary = _call("scene.query", {"depth": 1, "include_handles": true})
	var original_root_handle := _handle_for(_data(original_handles), "/root/G3Root")
	_check(original_root_handle > 0, "original_scene_handle_issued", original_handles)

	var readonly_sha := FileAccess.get_sha256("res://g3_scene.tscn")
	var readonly_set := _set_file_readonly("res://g3_scene.tscn", true)
	_check(readonly_set == OK, "readonly_fixture_set")
	var readonly_save: Dictionary = _call_confirmed("scene.save", {})
	_check(String(readonly_save.get("code", "")) == "precondition_failed", "save_read_only_rejected", readonly_save)
	_check(FileAccess.get_sha256("res://g3_scene.tscn") == readonly_sha, "save_read_only_preserves_file")
	_set_file_readonly("res://g3_scene.tscn", false)

	var open_saved_again: Dictionary = _call("scene.open", {"path": "res://g3_saved.tscn"}, {"dry_run": false})
	_check(String(open_saved_again.get("code", "")) == "ok", "open_saved_again_submitted", open_saved_again)
	var reopened: Dictionary = await _wait_scene_path("res://g3_saved.tscn")
	root = EditorInterface.get_edited_scene_root()
	await _await_frames(8)
	_check(_query_has_node(reopened, "/root/G3Root/Batch0"), "open_saved_has_batch0", reopened)
	_check(_node("Batch0") != null, "open_saved_tree_has_batch0")
	_check(_node("Grouped") != null and _node("Grouped").is_in_group("agent_group_a") and _node("Grouped").is_in_group("agent_group_b"), "open_saved_groups_restored")
	_check(_node("Inst") != null and _node("Inst/Label") != null, "open_saved_instance_restored")
	var reopened_groups := Array(_node_entry(_data(_call("scene.query", {"root": "/root/G3Root", "depth": 1})), "/root/G3Root/Inst").get("groups", []))
	_check(reopened_groups.has("instance_group") and reopened_groups.has("instance_added"), "open_saved_instance_groups", reopened_groups)
	var saved_connection_signals := _saved_connection_signals("res://g3_saved.tscn")
	_check(saved_connection_signals.has("probe_signal"), "signal_connection_persisted", saved_connection_signals)
	_check(not saved_connection_signals.has("runtime_signal"), "runtime_connection_not_persisted", saved_connection_signals)

	var stale_scene_handle: Dictionary = _mutate([{"op": "set", "handle": original_root_handle, "properties": {"position": [0, 0]}}], false)
	_check(String(stale_scene_handle.get("code", "")) == "stale_handle" and String(_data(stale_scene_handle).get("reason", "")) == "stale_handle", "scene_switch_invalidates_handle", stale_scene_handle)

	var version_a_before := int(_data(_call("scene.query", {"depth": 1})).get("scene_version", 0))
	var version_a_mutate: Dictionary = _mutate([{"op": "set", "node": "Marker", "properties": {"position": [4, 4]}}], false)
	var version_a_after := int(_data(_call("scene.query", {"depth": 1})).get("scene_version", 0))
	_check(String(version_a_mutate.get("code", "")) == "ok" and version_a_after > version_a_before, "scene_version_isolated_initial_increase", {"before": version_a_before, "after": version_a_after})

	var open_other: Dictionary = _call("scene.open", {"path": "res://g3_scene.tscn"}, {"dry_run": false})
	_check(String(open_other.get("code", "")) == "ok", "scene_version_isolation_open_other", open_other)
	await _wait_scene_path("res://g3_scene.tscn")
	root = EditorInterface.get_edited_scene_root()
	await _await_frames(8)
	var version_b_before := int(_data(_call("scene.query", {"depth": 1})).get("scene_version", 0))
	var version_b_mutate: Dictionary = _mutate([{"op": "create", "parent": "/root/G3Root", "type": "Node2D", "name": "VersionIsolationNode"}], false)
	var version_b_after := int(_data(_call("scene.query", {"depth": 1})).get("scene_version", 0))
	_check(String(version_b_mutate.get("code", "")) == "ok" and version_b_after > version_b_before, "scene_version_isolated_other_scene_increase", {"before": version_b_before, "after": version_b_after})

	var reopen_a: Dictionary = _call("scene.open", {"path": "res://g3_saved.tscn"}, {"dry_run": false})
	_check(String(reopen_a.get("code", "")) == "ok", "scene_version_isolation_reopen_a", reopen_a)
	await _wait_scene_path("res://g3_saved.tscn")
	root = EditorInterface.get_edited_scene_root()
	await _await_frames(8)
	var version_a_return := int(_data(_call("scene.query", {"depth": 1})).get("scene_version", 0))
	_check(version_a_return == version_a_after, "scene_version_isolated_across_scenes", {"a_after": version_a_after, "a_return": version_a_return, "b_after": version_b_after})

	var limit_open: Dictionary = _call("scene.open", {"path": "res://g3_handle_limit.tscn"}, {"dry_run": false})
	_check(String(limit_open.get("code", "")) == "ok", "handle_limit_scene_open", limit_open)
	await _wait_scene_path("res://g3_handle_limit.tscn")
	root = EditorInterface.get_edited_scene_root()
	await _await_frames(8)

	var limit_a: Dictionary = _call("scene.query", {"root": "/root/HandleLimitRoot/A", "depth": 1, "include_handles": true})
	var limit_b: Dictionary = _call("scene.query", {"root": "/root/HandleLimitRoot/B", "depth": 1, "include_handles": true})
	var limit_c: Dictionary = _call("scene.query", {"root": "/root/HandleLimitRoot/C", "depth": 1, "include_handles": true})
	var limit_a_count := Array(_data(limit_a).get("nodes", [])).size()
	var limit_b_count := Array(_data(limit_b).get("nodes", [])).size()
	_check(String(limit_a.get("code", "")) == "ok" and String(limit_b.get("code", "")) == "ok" and limit_a_count == 1401 and limit_b_count == 1401, "handle_limit_subtrees_a_b", {"a_count": limit_a_count, "b_count": limit_b_count, "a": limit_a if String(limit_a.get("code", "")) != "ok" else {}, "b": limit_b if String(limit_b.get("code", "")) != "ok" else {}})
	_check(String(limit_c.get("code", "")) == "too_large" and int(_data(limit_c).get("limit", 0)) == 4096, "handle_limit_too_large", limit_c)

	print("G3_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	print("G3_FAILURES=", failures.size())
	get_tree().quit(0 if failures.is_empty() else 2)
