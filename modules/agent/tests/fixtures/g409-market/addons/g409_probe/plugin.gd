@tool
extends EditorPlugin

# G409 acceptance probe: the market index, the verified install, and uninstall.
#
# The archives are served by the runner, so everything asserted here came over a
# socket and through a real sha256 check — including the two archives that must
# be refused.

var failures: Array = []
var session_id := ""
var chat_id := ""
var host: Object = null
var base := ""


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G409_PASS=", name)
	else:
		failures.append(name)
		print("G409_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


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


func _install(id: String, extra: Dictionary = {}) -> Dictionary:
	var args := {"id": id, "index": base + "/index.json"}
	for key in extra:
		args[key] = extra[key]
	return _call("market.install", args)


func _finish(code: int) -> void:
	print("G409_FAILURES=", failures.size())
	print("G409_RESULT=", "PASS" if failures.is_empty() else "FAIL")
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
	base = _cmdline_value("--g409-base=")
	_check(not base.is_empty(), "runner_base", base)

	_search()
	_refusals()
	_install_and_verify()
	_uninstall()
	_finish(0)


func _search() -> void:
	var all := _call("market.search", {"index": base + "/index.json"})
	var data := _data(all)
	_check(_ok(all), "search_ok", data)
	# One row per id, even though gd_extras ships two versions.
	_check(int(data.get("count", -1)) == 4, "search_one_row_per_id", data)
	var ids := []
	for row in data.get("packages", []):
		ids.append(String(row.get("id", "")))
	_check(ids.has("gd_extras") and ids.has("broken_hash") and ids.has("evil") and ids.has("mixed"), "search_ids", ids)

	var narrow := _data(_call("market.search", {"index": base + "/index.json", "query": "extras"}))
	_check(int(narrow.get("count", -1)) == 1, "search_query_filters", narrow)
	var narrow_rows: Array = narrow.get("packages", [])
	var narrow_version := String(narrow_rows[0].get("version", "")) if narrow_rows.size() > 0 else ""
	_check(narrow_version == "1.2.0", "search_reports_newest", narrow)

	var limited := _data(_call("market.search", {"index": base + "/index.json", "limit": 2}))
	_check(int(limited.get("count", -1)) == 2, "search_limit", limited)

	var missing := _call("market.search", {"index": base + "/nope.json"})
	_check(not _ok(missing) and _code(missing) == "market_index_failed", "search_missing_index_refused", missing)

	var bad := _call("market.search", {"index": base + "/bad_index.json"})
	_check(not _ok(bad) and _code(bad) == "market_index_failed", "search_bad_index_refused", bad)
	_check(String(bad.get("message", "")).contains("sha256"), "bad_index_names_the_problem", bad)


func _refusals() -> void:
	var unknown := _install("not_in_index")
	_check(not _ok(unknown) and _code(unknown) == "market_not_found", "unknown_package_refused", unknown)

	var outside := _install("gd_extras", {"target": "res://elsewhere/gd_extras"})
	_check(not _ok(outside) and _code(outside) == "bad_target", "target_outside_addons_refused", outside)
	_check(not FileAccess.file_exists("res://elsewhere/gd_extras/plugin.cfg"), "refused_target_wrote_nothing")

	var mismatch := _install("broken_hash")
	_check(not _ok(mismatch) and _code(mismatch) == "sha256_mismatch", "sha256_mismatch_refused", mismatch)
	_check(not DirAccess.dir_exists_absolute("res://addons/broken_hash"), "mismatch_left_no_directory", mismatch)

	# `../escape.txt` must be refused, and nothing may appear above the target.
	var unsafe := _install("evil")
	_check(not _ok(unsafe) and _code(unsafe) == "unsafe_entry", "traversal_refused", unsafe)
	_check(not FileAccess.file_exists("res://escape.txt"), "traversal_wrote_nothing")

	# Two top-level folders share nothing, so there is no shared root to strip: both
	# land under the target rather than being guessed into one of them.
	var mixed := _install("mixed")
	_check(_ok(mixed), "mixed_roots_install", _data(mixed))
	_check(int(_data(mixed).get("files", -1)) == 2, "mixed_file_count", _data(mixed))
	_check(FileAccess.file_exists("res://addons/mixed/one/a.txt"), "mixed_keeps_first_root")
	_check(FileAccess.file_exists("res://addons/mixed/two/b.txt"), "mixed_keeps_second_root")
	var cleanup := _call("market.uninstall", {"id": "mixed"})
	_check(_ok(cleanup), "mixed_cleanup_ok", _data(cleanup))
	_check(not DirAccess.dir_exists_absolute("res://addons/mixed"), "mixed_cleanup_removed_directory")


func _install_and_verify() -> void:
	var installed := _install("gd_extras")
	var data := _data(installed)
	_check(_ok(installed), "install_ok", data)
	_check(String(data.get("version", "")) == "1.2.0", "install_takes_newest", data)
	_check(String(data.get("target", "")) == "res://addons/gd_extras", "install_default_target", data)
	_check(int(data.get("files", -1)) == 3, "install_file_count", data)
	_check(String(data.get("sha256", "")).length() == 64, "install_reports_hash", data)

	# The shared top-level folder was stripped, so the plugin sits where the engine
	# looks for one instead of one level down.
	_check(FileAccess.file_exists("res://addons/gd_extras/plugin.cfg"), "stripped_to_plugin_cfg")
	_check(not DirAccess.dir_exists_absolute("res://addons/gd_extras/gd_extras"), "shared_root_folder_gone")
	_check(FileAccess.get_file_as_string("res://addons/gd_extras/plugin.gd").contains("G409_ADDON_BODY"), "content_landed_intact")

	var listed := _data(_call("market.list", {}))
	_check(int(listed.get("count", -1)) == 1, "list_has_one", listed)
	var rows: Array = listed.get("packages", [])
	var row: Dictionary = rows[0] if rows.size() > 0 else {}
	_check(String(row.get("id", "")) == "gd_extras", "list_reports_id", row)
	_check(String(row.get("version", "")) == "1.2.0", "list_reports_version", row)
	_check(String(row.get("target", "")) == "res://addons/gd_extras", "list_reports_target", row)
	_check(int(row.get("files", -1)) == 3, "list_reports_file_count", row)
	_check(int(row.get("installedAt", 0)) > 0, "list_reports_time", row)

	# Reinstalling an older version is a replacement, not a second row.
	var older := _install("gd_extras", {"version": "1.0.0"})
	_check(_ok(older), "older_version_installs", _data(older))
	_check(String(_data(older).get("version", "")) == "1.0.0", "older_version_recorded", _data(older))
	var after := _data(_call("market.list", {}))
	_check(int(after.get("count", -1)) == 1, "reinstall_replaces_row", after)
	var after_rows: Array = after.get("packages", [])
	var after_version := String(after_rows[0].get("version", "")) if after_rows.size() > 0 else ""
	_check(after_version == "1.0.0", "row_has_older_version", after)


func _uninstall() -> void:
	var removed := _call("market.uninstall", {"id": "gd_extras"})
	_check(_ok(removed), "uninstall_ok", removed)
	_check(int(_data(removed).get("removed", -1)) == 3, "uninstall_deleted_files", removed)
	_check(not FileAccess.file_exists("res://addons/gd_extras/plugin.cfg"), "uninstall_removed_files")
	_check(not DirAccess.dir_exists_absolute("res://addons/gd_extras"), "uninstall_removed_directory")
	# The probe's own addon is not ours to touch.
	_check(FileAccess.file_exists("res://addons/g409_probe/plugin.cfg"), "uninstall_left_other_addons")

	var empty := _data(_call("market.list", {}))
	_check(int(empty.get("count", -1)) == 0, "list_empty_after_uninstall", empty)
	var again := _call("market.uninstall", {"id": "gd_extras"})
	_check(not _ok(again) and _code(again) == "market_not_found", "uninstall_missing_refused", again)