@tool
extends EditorPlugin

# G410 acceptance probe: the playbook layer.
#
# What is asserted here is not "the tool returns ok". It is that the shipped set
# exists in the binary, that a project override really replaces a builtin body
# (marker in, builtin paragraph out), that four kinds of bad file are refused
# with a message naming the file, and that `playbook.check` catches a tool name
# that does not exist in the live registry while only warning about a role name
# the current preset does not define.

var failures: Array = []
var session_id := ""
var chat_id := ""
var host: Object = null

const BUILTIN := [
	"game-skeleton",
	"scene-authoring",
	"gdscript-authoring",
	"runtime-verification",
	"2d-art-audio",
	"ui-layout-and-theme",
	"engine-introspection",
	"ship-and-export",
	"animation-workflow",
	"tilemap-level",
	"physics-tuning",
	"save-and-persistence",
	"performance-profiling",
]


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G410_PASS=", name)
	else:
		failures.append(name)
		print("G410_FAIL=", name, " ", JSON.stringify(detail))


func _call(tool: String, args: Dictionary) -> Dictionary:
	return host.call_tool_ex(session_id, tool, args, {"chat_id": chat_id})


func _data(result: Dictionary) -> Dictionary:
	return result.get("data", {})


func _ok(result: Dictionary) -> bool:
	return bool(result.get("ok", false))


func _code(result: Dictionary) -> String:
	var code := String(result.get("code", ""))
	if code.is_empty():
		code = String(_data(result).get("code", ""))
	return code


func _slugs(rows: Array) -> Array:
	var out := []
	for row in rows:
		out.append(String(row.get("name", "")))
	return out


func _find(rows: Array, slug: String) -> Dictionary:
	for row in rows:
		if String(row.get("name", "")) == slug:
			return row
	return {}


func _finish(code: int) -> void:
	print("G410_FAILURES=", failures.size())
	print("G410_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)


func _enter_tree() -> void:
	call_deferred("_run")


func _run() -> void:
	var fs = EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for i in range(20):
		await get_tree().process_frame

	host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return
	var snapshot: Dictionary = host.get_snapshot()
	session_id = String(snapshot.get("session_id", ""))
	chat_id = String(host.llm_chats().get("active_id", ""))
	_check(not session_id.is_empty(), "session_present")
	_check(not chat_id.is_empty(), "chat_present")

	_index()
	_override()
	_refusals()
	_check_tools()
	_finish(0)


func _index() -> void:
	var listed := _call("playbook.list", {})
	var data := _data(listed)
	_check(_ok(listed), "list_ok", data)
	var rows: Array = data.get("playbooks", [])
	var slugs := _slugs(rows)
	# Every builtin + project-notes + bad-tool + odd-role; scene-authoring is an
	# override so it must not add a second row.
	_check(slugs.size() == BUILTIN.size() + 3, "list_count", slugs.size())
	for slug in BUILTIN:
		_check(slugs.has(slug), "list_has_" + String(slug).replace("-", "_"), slugs)

	# The shipped set is compiled in, so a project that never created
	# .agent/playbooks still gets every procedure.
	var builtin_row := _find(rows, "runtime-verification")
	_check(String(builtin_row.get("source", "")) == "builtin", "builtin_source", builtin_row)
	_check(String(builtin_row.get("path", "")).begins_with("builtin:"), "builtin_path", builtin_row)
	_check(String(builtin_row.get("when", "")).length() > 0, "builtin_has_when", builtin_row)

	var notes := _find(rows, "project-notes")
	_check(String(notes.get("source", "")) == "project", "project_source", notes)
	_check(String(notes.get("path", "")).ends_with(".agent/playbooks/project-notes.md"), "project_path", notes)

	# Query filters over name/title/summary/when, not only the slug.
	var narrowed := _data(_call("playbook.list", {"query": "playtest"}))
	var narrowed_slugs := _slugs(narrowed.get("playbooks", []))
	_check(narrowed_slugs.has("runtime-verification"), "query_hits_summary", narrowed_slugs)
	_check(not narrowed_slugs.has("ship-and-export"), "query_excludes_others", narrowed_slugs)

	# Role filtering: a playbook that names no role applies to everyone, so it must
	# survive a role filter it was never annotated for.
	var qa := _data(_call("playbook.list", {"role": "qa"}))
	var qa_slugs := _slugs(qa.get("playbooks", []))
	_check(qa_slugs.has("runtime-verification"), "role_includes_qa", qa_slugs)
	_check(not qa_slugs.has("ui-layout-and-theme"), "role_excludes_ui", qa_slugs)

	var limited := _data(_call("playbook.list", {"limit": 4}))
	_check(int(limited.get("count", 0)) == 4, "limit_respected", limited)


func _override() -> void:
	var loaded := _call("playbook.load", {"name": "scene-authoring"})
	var data := _data(loaded)
	_check(_ok(loaded), "load_override_ok", data)
	var body := String(data.get("body", ""))
	_check(body.contains("G410_OVERRIDE_MARKER"), "override_body_wins", body.substr(0, 200))
	_check(String(data.get("source", "")) == "project", "override_reports_project", data.get("source", ""))
	# The builtin paragraph must be gone, not appended: an override replaces the
	# procedure, it does not stack a second one on top.
	_check(not body.contains("场景是给用户看的接口"), "override_replaces_builtin", body.substr(0, 200))

	var builtin := _data(_call("playbook.load", {"name": "runtime-verification"}))
	var builtin_body := String(builtin.get("body", ""))
	_check(String(builtin.get("source", "")) == "builtin", "load_builtin_source", builtin.get("source", ""))
	_check(builtin_body.contains("playtest.run"), "load_builtin_body", builtin_body.substr(0, 200))
	_check(builtin_body.contains("expect"), "load_builtin_assertions", builtin_body.substr(0, 200))

	var ship := _data(_call("playbook.load", {"name": "ship-and-export"}))
	_check(String(ship.get("body", "")).contains("export.run"), "load_ship_body", ship.get("source", ""))


func _refusals() -> void:
	var missing := _call("playbook.load", {"name": "no-such-playbook"})
	_check(not _ok(missing) and _code(missing) == "unknown_playbook", "load_unknown_refused", missing)
	var available: Array = _data(missing).get("available", [])
	_check(available.has("runtime-verification"), "load_unknown_lists_available", available)

	var empty := _call("playbook.load", {"name": ""})
	_check(not _ok(empty) and _code(empty) == "bad_args", "load_empty_refused", empty)

	var listed := _data(_call("playbook.list", {}))
	var problems: Array = listed.get("problems", [])
	_check(problems.size() == 3, "scan_problems_count", problems)
	var joined := ""
	for item in problems:
		joined += String(item) + "\n"
	_check(joined.contains("bad-unknown-key.md"), "problem_names_unknown_key_file", joined)
	_check(joined.contains("unknown frontmatter key"), "problem_explains_unknown_key", joined)
	_check(joined.contains("bad-missing-when.md"), "problem_names_missing_when_file", joined)
	_check(joined.contains("when is required"), "problem_explains_missing_when", joined)
	_check(joined.contains("bad-dangling-see.md"), "problem_names_dangling_see_file", joined)
	_check(joined.contains("unknown playbook"), "problem_explains_dangling_see", joined)

	# A refused file must not appear in the index at all: half-loading a playbook
	# would silently drop whatever else it declared.
	var slugs := _slugs(listed.get("playbooks", []))
	_check(not slugs.has("bad-unknown-key") and not slugs.has("bad-missing-when") and not slugs.has("bad-dangling-see"), "refused_not_indexed", slugs)

	var overrides: Array = listed.get("overrides", [])
	var override_text := ""
	for item in overrides:
		override_text += String(item) + "\n"
	_check(override_text.contains("scene-authoring"), "override_reported", overrides)


func _check_tools() -> void:
	var all := _call("playbook.check", {})
	var data := _data(all)
	_check(_ok(all), "check_shape_ok", data.get("message", ""))
	var problems: Array = data.get("problems", [])
	_check(problems.size() == 1, "check_one_unknown_tool", problems)
	var problem: Dictionary = problems[0] if problems.size() > 0 else {}
	_check(String(problem.get("playbook", "")) == "bad-tool", "check_names_playbook", problem)
	_check(String(problem.get("value", "")) == "scene.nonexistent_tool", "check_names_tool", problem)
	_check(int(data.get("unknown_tools", 0)) == 1, "check_unknown_tool_count", data)
	_check(bool(data.get("roles_verified", false)), "check_roles_verified", data)
	_check(int(data.get("unknown_roles", 0)) == 1, "check_unknown_role_count", data)
	var role_warnings: Array = data.get("role_warnings", [])
	_check(role_warnings.size() == 1, "check_role_warning", role_warnings)
	var role_warning: Dictionary = role_warnings[0] if role_warnings.size() > 0 else {}
	_check(String(role_warning.get("value", "")) == "no-such-role", "check_names_role", role_warning)

	var checked: Array = data.get("checked", [])
	_check(checked.has("engine-introspection") and checked.has("project-notes"), "check_covers_scanned", checked)

	# One playbook at a time, and the shipped set alone must be clean.
	var single := _data(_call("playbook.check", {"name": "game-skeleton"}))
	_check(bool(single.get("ok", false)), "check_single_clean", single.get("problems", []))
	var single_checked: Array = single.get("checked", [])
	_check(single_checked.size() == 1 and String(single_checked[0]) == "game-skeleton", "check_single_scope", single_checked)

	var unknown := _call("playbook.check", {"name": "nope"})
	_check(not _ok(unknown) and _code(unknown) == "unknown_playbook", "check_unknown_refused", unknown)