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

func _mutate(operations: Array, dry_run: bool = true, scene_path: String = "") -> Dictionary:
	var args := {"operations": operations}
	if not scene_path.is_empty():
		args["scene_path"] = scene_path
	return _call("scene.mutate", args, {"dry_run": dry_run})

func _data(result: Dictionary) -> Dictionary:
	var value = result.get("data", {})
	return value if value is Dictionary else {}

func _await_frames(count: int = 4) -> void:
	for i in range(count):
		await get_tree().process_frame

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
	_check(default_tools.size() == 11, "editor_write_tool_count", default_tools)
	_check(_has_tool(default_tools, "scene.mutate"), "scene_mutate_visible")
	_check(_has_tool(default_tools, "scene.query"), "scene_query_preserved")

	var read_session: Dictionary = host.create_session("read-only")
	var read_sid := String(read_session.get("id", ""))
	var read_tools: Array = host.list_tools_for_session(read_sid)
	_check(read_tools.size() == 7, "editor_read_tool_count", read_tools)
	_check(not _has_tool(read_tools, "scene.mutate"), "scene_mutate_hidden_in_read_only")

	var danger_session: Dictionary = host.create_session("danger")
	var danger_sid := String(danger_session.get("id", ""))
	var danger_tools: Array = host.list_tools_for_session(danger_sid)
	_check(danger_tools.size() == 11, "editor_danger_tool_count", danger_tools)
	_check(bool(danger_session.get("capped", false)), "danger_session_capped_at_write", danger_session)
	_check(_has_tool(danger_tools, "scene.mutate"), "scene_mutate_visible_in_danger")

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

	var delete_result: Dictionary = _mutate([{"op": "delete", "node": "Parent"}], false)
	_check(String(delete_result.get("code", "")) == "ok", "delete_parent_ok", delete_result)
	var removed_count = _data(delete_result).get("removed_subtree", -1)
	_check(float(removed_count) == 2.0, "delete_removed_subtree", delete_result)
	_check(_node("Parent") == null, "delete_parent_applied")
	_check(_node("Parent/Child") == null, "delete_child_applied")

	_undo()
	await _await_frames()
	_check(_node("Parent") != null, "delete_parent_undone")
	_check(_node("Parent/Child") != null, "delete_child_undone")

	var reparent_result: Dictionary = _mutate([{"op": "reparent", "node": "Batch0", "parent": "Marker"}], false)
	_check(String(reparent_result.get("code", "")) == "ok", "reparent_ok", reparent_result)
	var moved := _node("Marker/Batch0")
	_check(moved != null, "reparent_applied")
	_check(moved != null and moved.get_parent().name == "Marker", "reparent_parent_name")

	_undo()
	await _await_frames()
	moved = _node("Batch0")
	_check(moved != null and moved.get_parent() == root, "reparent_undone")

	var duplicate: Dictionary = _mutate([{"op": "create", "parent": "/root/G3Root", "type": "Node2D", "name": "Marker"}], false)
	_check(String(duplicate.get("code", "")) == "ok", "duplicate_create_ok", duplicate)
	_check(_node("Marker2") != null, "duplicate_name_renamed")
	_check(Array(_data(duplicate).get("warnings", [])).size() == 1, "duplicate_name_warning", duplicate)

	var invalid_node: Dictionary = _mutate([{"op": "delete", "node": "MissingNode"}], false)
	_check(String(invalid_node.get("code", "")) == "invalid_params", "missing_node_rejected", invalid_node)

	print("G3_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	print("G3_FAILURES=", failures.size())
	get_tree().quit(0 if failures.is_empty() else 2)
