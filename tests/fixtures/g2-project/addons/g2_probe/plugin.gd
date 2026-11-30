@tool
extends EditorPlugin

var host
var sid := ""
var checks := 0
var failures: Array = []

func _enter_tree() -> void:
	if not OS.get_cmdline_args().has("--agent-g2-probe"):
		return
	call_deferred("_run")

func _emit(name: String, value: Variant) -> void:
	print("G2_", name, "=", JSON.stringify(value))

func _check(name: String, condition: bool, detail: Variant = {}) -> void:
	checks += 1
	if condition:
		print("G2_PASS=", name)
	else:
		failures.append(name)
		print("G2_FAIL=", name, " ", JSON.stringify(detail))

func _text(path: String) -> String:
	return FileAccess.get_file_as_string("res://" + path)

func _exists(path: String) -> bool:
	return FileAccess.file_exists("res://" + path)

func _write(path: String, text: String) -> void:
	var file := FileAccess.open("res://" + path, FileAccess.WRITE)
	if file != null:
		file.store_string(text)
		file.close()

func _remove(path: String) -> void:
	var dir := DirAccess.open("res://")
	if dir != null:
		dir.remove(path)

func _backup_dirs() -> Array:
	var dir := DirAccess.open("res://.godot/agent/backup")
	if dir == null:
		return []
	return dir.get_directories()

func _file_info(result: Dictionary, index: int) -> Dictionary:
	var data: Dictionary = result.get("data", {})
	var files: Array = data.get("files", [])
	if index >= 0 and index < files.size():
		return files[index]
	return {}

func _has_tool(tools: Array, name: String) -> bool:
	for item in tools:
		if String(item.get("name", "")) == name:
			return true
	return false

func _tool_names(tools: Array) -> Array:
	var names: Array = []
	for item in tools:
		names.append(String(item.get("name", "")))
	return names

func _search(args: Dictionary) -> Dictionary:
	return host.call_tool_ex(sid, "workspace.search", args, {"dry_run": true})

func _diag(paths: Array) -> Dictionary:
	return host.call_tool_ex(sid, "workspace.diagnostics", {"paths": paths}, {"dry_run": true})

func _apply(patch_text: String, base_hashes: Dictionary = {}) -> Dictionary:
	var args: Dictionary = {"patch": patch_text}
	if not base_hashes.is_empty():
		args["base_hashes"] = base_hashes
	var request: Dictionary = host.request_confirmation(sid, "workspace.apply_patch", args, false)
	if String(request.get("code", "")) != "ok":
		return {"code": "token_request_failed", "request": request}
	var request_data: Dictionary = request.get("data", {})
	var token := String(request_data.get("token", ""))
	return host.call_tool_ex(sid, "workspace.apply_patch", args, {"dry_run": false, "confirm_token": token})

func _dry(patch_text: String) -> Dictionary:
	return host.call_tool_ex(sid, "workspace.apply_patch", {"patch": patch_text}, {"dry_run": true})

func _checkpoint(message: String, paths: Array = []) -> Dictionary:
	var args: Dictionary = {"message": message}
	if not paths.is_empty():
		args["paths"] = paths
	return host.call_tool_ex(sid, "git.checkpoint", args, {"dry_run": false})

func _restore(checkpoint_id: String, paths: Array, force: bool, dry: bool) -> Dictionary:
	var args: Dictionary = {"checkpoint_id": checkpoint_id, "force": force}
	if not paths.is_empty():
		args["paths"] = paths
	if dry:
		return host.call_tool_ex(sid, "git.restore", args, {"dry_run": true})
	var request: Dictionary = host.request_confirmation(sid, "git.restore", args, false)
	if String(request.get("code", "")) != "ok":
		return {"code": "token_request_failed", "request": request}
	var request_data: Dictionary = request.get("data", {})
	var token := String(request_data.get("token", ""))
	return host.call_tool_ex(sid, "git.restore", args, {"dry_run": false, "confirm_token": token})

func _run() -> void:
	var fs := EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for i in range(30):
		await get_tree().process_frame

	host = Engine.get_singleton("AgentHost")
	_check("singleton_present", host != null)
	if host == null:
		print("G2_FAILURES=1")
		get_tree().quit(2)
		return

	var snapshot: Dictionary = host.get_snapshot()
	sid = String(snapshot.get("session_id", ""))
	_check("default_session_exists", sid != "", snapshot)
	_check("danger_tier", String(snapshot.get("tier", "")) == "danger", snapshot)
	var tools: Array = host.list_tools_for_session(sid)
	_check("product_tool_count", tools.size() == 8, tools)
	_check("search_visible", _has_tool(tools, "workspace.search"), _tool_names(tools))
	_check("git_checkpoint_visible", _has_tool(tools, "git.checkpoint"), _tool_names(tools))
	_check("git_restore_visible", _has_tool(tools, "git.restore"), _tool_names(tools))

	var checkpoint_empty: Dictionary = _checkpoint("before changes")
	_check("git_checkpoint_no_changes", checkpoint_empty.get("code", "") == "precondition_failed", checkpoint_empty)
	var checkpoint_no_message: Dictionary = _checkpoint("")
	_check("git_checkpoint_message_empty", checkpoint_no_message.get("code", "") == "invalid_params", checkpoint_no_message)
	var checkpoint_traversal: Dictionary = _checkpoint("traversal", ["res://../outside.txt"])
	_check("git_checkpoint_path_denied", checkpoint_traversal.get("code", "") == "path_denied", checkpoint_traversal)

	_check("fixture_update", _text("g2_update.txt") == "alpha\nbeta\ngamma\n")
	_check("fixture_delete", _text("g2_delete.txt") == "obsolete line\n")
	_check("fixture_multi", _text("g2_multi_a.txt") == "left one\nleft two\n" and _text("g2_multi_b.txt") == "right one\nright two\n")

	var diag_clean := _diag(["g2_diag_clean.gd"])
	var diag_clean_data: Dictionary = diag_clean.get("data", {})
	_check("diag_clean_zero", diag_clean.get("code", "") == "ok" and int(diag_clean_data.get("error_count", -1)) == 0 and int(diag_clean_data.get("warning_count", -1)) == 0 and Array(diag_clean_data.get("diagnostics", [])).is_empty(), diag_clean)
	_check("diag_clean_no_reason", not diag_clean_data.has("reason") and bool(diag_clean_data.get("truncated", true)) == false, diag_clean)

	var diag_error := _diag(["g2_diag_error.gd"])
	var diag_error_data: Dictionary = diag_error.get("data", {})
	var diag_error_items: Array = diag_error_data.get("diagnostics", [])
	var diag_error_item: Dictionary = diag_error_items[0] if diag_error_items.size() > 0 else {}
	_check("diag_error_detected", diag_error.get("code", "") == "ok" and int(diag_error_data.get("error_count", 0)) >= 1 and String(diag_error_item.get("path", "")).ends_with("g2_diag_error.gd") and String(diag_error_item.get("severity", "")) == "error" and String(diag_error_item.get("code", "")) == "parse_error", diag_error)
	_check("diag_error_location", int(diag_error_item.get("line", 0)) >= 4 and int(diag_error_item.get("column", 0)) >= 1 and not String(diag_error_item.get("message", "")).is_empty(), diag_error_item)

	var diag_warning := _diag(["g2_diag_warning.gd"])
	var diag_warning_data: Dictionary = diag_warning.get("data", {})
	var diag_warning_items: Array = diag_warning_data.get("diagnostics", [])
	var diag_warning_item: Dictionary = diag_warning_items[0] if diag_warning_items.size() > 0 else {}
	_check("diag_warning_detected", diag_warning.get("code", "") == "ok" and int(diag_warning_data.get("warning_count", 0)) >= 1 and String(diag_warning_item.get("severity", "")) == "warning" and not String(diag_warning_item.get("code", "")).is_empty() and not String(diag_warning_item.get("message", "")).is_empty(), diag_warning)

	var diag_missing := _diag(["g2_diag_missing.gd"])
	_check("diag_missing_not_found", diag_missing.get("code", "") == "not_found", diag_missing)

	var diag_user := _diag(["user://outside.txt"])
	_check("diag_user_path_denied", diag_user.get("code", "") == "path_denied", diag_user)

	var diag_traversal := _diag(["res://../outside.gd"])
	_check("diag_traversal_denied", diag_traversal.get("code", "") == "path_denied", diag_traversal)

	var diag_binary := _diag(["g2_diag_invalid_utf8.bin"])
	_check("diag_invalid_utf8", diag_binary.get("code", "") == "decode_failed", diag_binary)

	var diag_empty := _diag([])
	var diag_empty_data: Dictionary = diag_empty.get("data", {})
	_check("diag_no_active_scene", diag_empty.get("code", "") == "ok" and String(diag_empty_data.get("reason", "")) == "no_active_scene" and Array(diag_empty_data.get("diagnostics", [])).is_empty(), diag_empty)

	var update_patch := """diff --git a/g2_update.txt b/g2_update.txt
--- a/g2_update.txt
+++ b/g2_update.txt
@@ -1,3 +1,3 @@
 alpha
-beta
+beta2
 gamma
"""
	var dry_update: Dictionary = _dry(update_patch)
	_check("dry_run_reports_update", dry_update.get("code", "") == "ok" and bool(dry_update.get("data", {}).get("applied", true)) == false and String(_file_info(dry_update, 0).get("action", "")) == "update", dry_update)
	_check("dry_run_keeps_update", _text("g2_update.txt") == "alpha\nbeta\ngamma\n")

	var update_result: Dictionary = _apply(update_patch)
	_check("update_applies", update_result.get("code", "") == "ok" and bool(update_result.get("data", {}).get("applied", false)) and String(_file_info(update_result, 0).get("action", "")) == "update", update_result)
	_check("update_content", _text("g2_update.txt") == "alpha\nbeta2\ngamma\n")

	var update_again: Dictionary = _apply(update_patch)
	_check("update_idempotent", update_again.get("code", "") == "ok" and bool(update_again.get("data", {}).get("already_applied", false)) and bool(update_again.get("data", {}).get("applied", true)) == false, update_again)
	_check("update_idempotent_content", _text("g2_update.txt") == "alpha\nbeta2\ngamma\n")

	var checkpoint_preview: Dictionary = host.call_tool_ex(sid, "git.checkpoint", {"message": "preview", "paths": ["g2_update.txt"]}, {"dry_run": true})
	var preview_data: Dictionary = checkpoint_preview.get("data", {})
	_check("git_checkpoint_dry_run", checkpoint_preview.get("code", "") == "ok" and bool(preview_data.get("created", true)) == false and String(preview_data.get("commit", "x")) == "" and String(preview_data.get("checkpoint_id", "x")) == "", checkpoint_preview)

	var checkpoint: Dictionary = _checkpoint("after update", ["g2_update.txt"])
	var checkpoint_data: Dictionary = checkpoint.get("data", {})
	var checkpoint_id := String(checkpoint_data.get("checkpoint_id", ""))
	var checkpoint_files: Array = checkpoint_data.get("files", [])
	_check("git_checkpoint_creates", checkpoint.get("code", "") == "ok" and bool(checkpoint_data.get("created", false)) and checkpoint_id.begins_with("cp-") and String(checkpoint_data.get("commit", "")).length() == 40, checkpoint)
	_check("git_checkpoint_files", checkpoint_files == ["res://g2_update.txt"], checkpoint_data)
	_emit("CHECKPOINT_ID", checkpoint_id)

	_write("g2_update.txt", "alpha\nbeta3\ngamma\n")
	var dry_conflict: Dictionary = _restore(checkpoint_id, ["g2_update.txt"], false, true)
	var dry_conflict_data: Dictionary = dry_conflict.get("data", {})
	_check("git_restore_dry_conflict", dry_conflict.get("code", "") == "ok" and bool(dry_conflict_data.get("applied", true)) == false and Array(dry_conflict_data.get("conflicts", [])).size() == 1 and _text("g2_update.txt") == "alpha\nbeta3\ngamma\n", dry_conflict)
	var blocked: Dictionary = _restore(checkpoint_id, ["g2_update.txt"], false, false)
	var blocked_data: Dictionary = blocked.get("data", {})
	_check("git_restore_requires_force", blocked.get("code", "") == "conflict" and bool(blocked_data.get("applied", true)) == false and _text("g2_update.txt") == "alpha\nbeta3\ngamma\n", blocked)
	var forced: Dictionary = _restore(checkpoint_id, ["g2_update.txt"], true, false)
	_check("git_restore_force", forced.get("code", "") == "ok" and bool(forced.get("data", {}).get("applied", false)) and bool(forced.get("data", {}).get("forced", false)), forced)
	_check("git_restore_force_content", _text("g2_update.txt") == "alpha\nbeta2\ngamma\n")

	var missing: Dictionary = _restore("cp-00000000-0", [], false, true)
	_check("git_restore_missing", missing.get("code", "") == "not_found", missing)
	var bad_id: Dictionary = _restore("../../outside", [], false, true)
	_check("git_restore_invalid_id", bad_id.get("code", "") == "invalid_params", bad_id)
	var subset: Dictionary = _restore(checkpoint_id, ["g2_delete.txt"], false, true)
	_check("git_restore_subset_rejected", subset.get("code", "") == "invalid_params", subset)
	var clean: Dictionary = _restore(checkpoint_id, ["g2_update.txt"], false, true)
	var clean_data: Dictionary = clean.get("data", {})
	_check("git_restore_no_conflict", clean.get("code", "") == "ok" and Array(clean_data.get("conflicts", [])).is_empty() and Array(clean_data.get("restored", [])).is_empty(), clean)
	var checkpoint_again: Dictionary = _checkpoint("after restore", ["g2_update.txt"])
	_check("git_checkpoint_journal_cleared", checkpoint_again.get("code", "") == "precondition_failed", checkpoint_again)

	var hash_patch := """diff --git a/g2_update.txt b/g2_update.txt
--- a/g2_update.txt
+++ b/g2_update.txt
@@ -1,3 +1,3 @@
 alpha
-beta2
+beta3
 gamma
"""
	var mismatch_result: Dictionary = _apply(hash_patch, {"g2_update.txt": "0".repeat(64)})
	_check("base_hash_mismatch_conflict", mismatch_result.get("code", "") == "conflict", mismatch_result)
	_check("base_hash_mismatch_no_write", _text("g2_update.txt") == "alpha\nbeta2\ngamma\n")

	var current_sha := FileAccess.get_sha256("res://g2_update.txt")
	var match_result: Dictionary = _apply(hash_patch, {"res://g2_update.txt": current_sha})
	_check("base_hash_match_applies", match_result.get("code", "") == "ok" and bool(match_result.get("data", {}).get("applied", false)), match_result)
	_check("base_hash_match_content", _text("g2_update.txt") == "alpha\nbeta3\ngamma\n")

	var delete_patch := """diff --git a/g2_delete.txt b/g2_delete.txt
deleted file mode 100644
--- a/g2_delete.txt
+++ /dev/null
@@ -1 +0,0 @@
-obsolete line
"""
	var dry_delete: Dictionary = _dry(delete_patch)
	_check("dry_run_delete_ok", dry_delete.get("code", "") == "ok" and bool(dry_delete.get("data", {}).get("applied", true)) == false and String(_file_info(dry_delete, 0).get("action", "")) == "delete", dry_delete)
	_check("dry_run_delete_keeps_file", _exists("g2_delete.txt"))

	var delete_result: Dictionary = _apply(delete_patch)
	_check("delete_applies", delete_result.get("code", "") == "ok" and bool(delete_result.get("data", {}).get("applied", false)) and String(_file_info(delete_result, 0).get("action", "")) == "delete", delete_result)
	_check("delete_removes_file", not _exists("g2_delete.txt"))

	var delete_again: Dictionary = _apply(delete_patch)
	_check("delete_idempotent", delete_again.get("code", "") == "ok" and bool(delete_again.get("data", {}).get("already_applied", false)) and bool(delete_again.get("data", {}).get("applied", true)) == false, delete_again)
	_check("delete_idempotent_absent", not _exists("g2_delete.txt"))

	var conflict_batch := """diff --git a/g2_multi_a.txt b/g2_multi_a.txt
--- a/g2_multi_a.txt
+++ b/g2_multi_a.txt
@@ -1,2 +1,2 @@
 left one
-left two
+left changed
diff --git a/g2_multi_b.txt b/g2_multi_b.txt
--- a/g2_multi_b.txt
+++ b/g2_multi_b.txt
@@ -1,2 +1,2 @@
 wrong right line
-right two
+right changed
"""
	var conflict_result: Dictionary = _apply(conflict_batch)
	_check("multi_conflict_rejected", conflict_result.get("code", "") == "conflict", conflict_result)
	_check("multi_conflict_atomic", _text("g2_multi_a.txt") == "left one\nleft two\n" and _text("g2_multi_b.txt") == "right one\nright two\n")

	var success_batch := """diff --git a/g2_multi_a.txt b/g2_multi_a.txt
--- a/g2_multi_a.txt
+++ b/g2_multi_a.txt
@@ -1,2 +1,2 @@
 left one
-left two
+left changed
diff --git a/g2_multi_b.txt b/g2_multi_b.txt
--- a/g2_multi_b.txt
+++ b/g2_multi_b.txt
@@ -1,2 +1,2 @@
 right one
-right two
+right changed
"""
	var success_result: Dictionary = _apply(success_batch)
	var success_data: Dictionary = success_result.get("data", {})
	var success_files: Array = success_data.get("files", [])
	_check("multi_applies", success_result.get("code", "") == "ok" and bool(success_result.get("data", {}).get("applied", false)) and success_files.size() == 2, success_result)
	_check("multi_content", _text("g2_multi_a.txt") == "left one\nleft changed\n" and _text("g2_multi_b.txt") == "right one\nright changed\n")

	var success_again: Dictionary = _apply(success_batch)
	_check("multi_idempotent", success_again.get("code", "") == "ok" and bool(success_again.get("data", {}).get("already_applied", false)) and bool(success_again.get("data", {}).get("applied", true)) == false, success_again)

	# W6: force the second replacement to fail after the first file was already
	# replaced, then prove the first file is restored from its transaction backup.
	var w6_a_before := _text("g2_multi_a.txt")
	var w6_b_before := _text("g2_multi_b.txt")
	var readonly_set := FileAccess.set_read_only_attribute("res://g2_multi_b.txt", true)
	_check("w6_readonly_set", readonly_set == OK and FileAccess.get_read_only_attribute("res://g2_multi_b.txt"), readonly_set)
	var w6_patch := """diff --git a/g2_multi_a.txt b/g2_multi_a.txt
--- a/g2_multi_a.txt
+++ b/g2_multi_a.txt
@@ -1,2 +1,2 @@
 left one
-left changed
+left rolled back probe
diff --git a/g2_multi_b.txt b/g2_multi_b.txt
--- a/g2_multi_b.txt
+++ b/g2_multi_b.txt
@@ -1,2 +1,2 @@
 right one
-right changed
+right should not land
"""
	var w6_result: Dictionary = _apply(w6_patch)
	var w6_data: Dictionary = w6_result.get("data", {})
	_check("w6_replace_failed", w6_result.get("code", "") == "write_failed", w6_result)
	_check("w6_rolled_back", bool(w6_data.get("rolled_back", false)), w6_data)
	_check("w6_first_restored", _text("g2_multi_a.txt") == w6_a_before, {"before": w6_a_before, "after": _text("g2_multi_a.txt")})
	_check("w6_second_untouched", _text("g2_multi_b.txt") == w6_b_before, {"before": w6_b_before, "after": _text("g2_multi_b.txt")})
	var readonly_clear := FileAccess.set_read_only_attribute("res://g2_multi_b.txt", false)
	_check("w6_readonly_cleared", readonly_clear == OK and not FileAccess.get_read_only_attribute("res://g2_multi_b.txt"), readonly_clear)

	var text_search := _search({"query": "beta3", "include": ["g2_update.txt"]})
	var text_matches: Array = text_search.get("data", {}).get("matches", [])
	_check("search_text_finds", text_search.get("code", "") == "ok" and text_matches.size() == 1 and String(text_matches[0].get("path", "")).ends_with("g2_update.txt") and int(text_matches[0].get("line", 0)) == 2, text_search)

	var insensitive := _search({"query": "BETA3", "include": ["g2_update.txt"]})
	var insensitive_matches: Array = insensitive.get("data", {}).get("matches", [])
	_check("search_case_insensitive", insensitive.get("code", "") == "ok" and insensitive_matches.size() == 1, insensitive)

	var sensitive := _search({"query": "BETA3", "include": ["g2_update.txt"], "case_sensitive": true})
	var sensitive_matches: Array = sensitive.get("data", {}).get("matches", [])
	_check("search_case_sensitive", sensitive.get("code", "") == "ok" and sensitive_matches.is_empty(), sensitive)

	var contextual := _search({"query": "beta3", "include": ["g2_update.txt"], "context_lines": 1})
	var contextual_matches: Array = contextual.get("data", {}).get("matches", [])
	var before: Array = contextual_matches[0].get("before", []) if contextual_matches.size() > 0 else []
	var after: Array = contextual_matches[0].get("after", []) if contextual_matches.size() > 0 else []
	_check("search_context_lines", contextual.get("code", "") == "ok" and before == ["alpha"] and after == ["gamma"], contextual)

	var included := _search({"query": "right changed", "include": ["g2_multi_b.txt"]})
	var included_matches: Array = included.get("data", {}).get("matches", [])
	var excluded_include := _search({"query": "right changed", "include": ["g2_multi_a.txt"]})
	var excluded_include_matches: Array = excluded_include.get("data", {}).get("matches", [])
	_check("search_include_filter", included.get("code", "") == "ok" and included_matches.size() == 1 and excluded_include_matches.is_empty(), {"included": included, "excluded": excluded_include})

	var excluded := _search({"query": "right changed", "include": ["g2_multi_*.txt"], "exclude": ["g2_multi_b.txt"]})
	var excluded_matches: Array = excluded.get("data", {}).get("matches", [])
	_check("search_exclude_filter", excluded.get("code", "") == "ok" and excluded_matches.is_empty(), excluded)

	var regex_search := _search({"query": "beta[0-9]", "include": ["g2_update.txt"], "mode": "regex"})
	var regex_matches: Array = regex_search.get("data", {}).get("matches", [])
	_check("search_regex", regex_search.get("code", "") == "ok" and regex_matches.size() == 1, regex_search)

	var symbol_search := _search({"query": "_run", "mode": "symbol"})
	var symbol_matches: Array = symbol_search.get("data", {}).get("matches", [])
	var symbol_ok := false
	if symbol_matches.size() > 0:
		symbol_ok = String(symbol_matches[0].get("path", "")).ends_with("addons/g2_probe/plugin.gd") and String(symbol_matches[0].get("preview", "")).contains("func _run")
	_check("search_symbol", symbol_search.get("code", "") == "ok" and symbol_ok, symbol_search)

	var page_one := _search({"query": "a", "max_results": 2})
	var page_one_data: Dictionary = page_one.get("data", {})
	var page_one_matches: Array = page_one_data.get("matches", [])
	var page_two := _search({"query": "a", "max_results": 2, "cursor": int(page_one_data.get("next_cursor", 0))})
	var page_two_matches: Array = page_two.get("data", {}).get("matches", [])
	var page_ok := page_one_matches.size() == 2 and bool(page_one_data.get("truncated", false)) and page_two_matches.size() > 0
	if page_ok:
		page_ok = String(page_one_matches[0].get("path", "")) != String(page_two_matches[0].get("path", "")) or int(page_one_matches[0].get("line", 0)) != int(page_two_matches[0].get("line", 0))
	_check("search_pagination", page_ok, {"page1": page_one, "page2": page_two})

	var bad_regex := _search({"query": "(", "mode": "regex"})
	_check("search_invalid_regex", bad_regex.get("code", "") == "invalid_params", bad_regex)

	var catastrophic := _search({"query": "(a+)+", "mode": "regex"})
	_check("search_catastrophic_rejected", catastrophic.get("code", "") == "invalid_params", catastrophic)

	var root_dir := DirAccess.open("res://")
	if root_dir != null:
		root_dir.make_dir_recursive("dist")
	var hidden_token := "needle_" + "search_only"
	_write("dist/search_hidden.txt", hidden_token + "\n")
	var hidden := _search({"query": hidden_token})
	var hidden_matches: Array = hidden.get("data", {}).get("matches", [])
	_check("search_default_excludes", hidden.get("code", "") == "ok" and hidden_matches.is_empty(), hidden)

	var create_existing := """diff --git a/g2_update.txt b/g2_update.txt
new file mode 100644
--- /dev/null
+++ b/g2_update.txt
@@ -0,0 +1,1 @@
+replacement
"""
	var create_conflict: Dictionary = _apply(create_existing)
	_check("create_existing_conflict", create_conflict.get("code", "") == "conflict", create_conflict)
	_check("create_existing_no_write", _text("g2_update.txt") == "alpha\nbeta3\ngamma\n")

	var rename_patch := """diff --git a/g2_update.txt b/g2_renamed.txt
--- a/g2_update.txt
+++ b/g2_renamed.txt
@@ -1,1 +1,1 @@
-alpha
+alpha
"""
	var rename_result: Dictionary = _apply(rename_patch)
	_check("rename_rejected", rename_result.get("code", "") == "invalid_patch" and String(rename_result.get("message", "")).contains("renames"), rename_result)
	_check("rename_no_write", _text("g2_update.txt") == "alpha\nbeta3\ngamma\n" and not _exists("g2_renamed.txt"))

	var bad_temp_batch := """diff --git a/g2_multi_a.txt b/g2_multi_a.txt
--- a/g2_multi_a.txt
+++ b/g2_multi_a.txt
@@ -1,2 +1,2 @@
 left one
-left changed
+left temp failed
diff --git a/g2_bad?.txt b/g2_bad?.txt
new file mode 100644
--- /dev/null
+++ b/g2_bad?.txt
@@ -0,0 +1,1 @@
+invalid
"""
	var bad_temp_result: Dictionary = _apply(bad_temp_batch)
	_check("batch_failure_reported", String(bad_temp_result.get("code", "")) in ["write_failed", "conflict"], bad_temp_result)
	_check("batch_failure_atomic", _text("g2_multi_a.txt") == "left one\nleft changed\n" and not _exists("g2_bad?.txt"))

	var backup_before := _backup_dirs()
	var dry_create := """diff --git a/g2_dry.txt b/g2_dry.txt
new file mode 100644
--- /dev/null
+++ b/g2_dry.txt
@@ -0,0 +1,1 @@
+dry
"""
	var dry_create_result: Dictionary = _dry(dry_create)
	_check("dry_create_ok", dry_create_result.get("code", "") == "ok" and bool(dry_create_result.get("data", {}).get("applied", true)) == false, dry_create_result)
	_check("dry_create_no_file", not _exists("g2_dry.txt"))
	_check("dry_create_no_backup", _backup_dirs() == backup_before, {"before": backup_before, "after": _backup_dirs()})

	var invalid_result: Dictionary = _dry("not a unified diff\n")
	_check("invalid_patch_rejected", invalid_result.get("code", "") == "invalid_patch", invalid_result)

	_emit("SUMMARY", {"checks": checks, "failures": failures.size()})
	print("G2_FAILURES=", failures.size())
	if failures.is_empty():
		print("G2_RESULT=PASS")
		get_tree().quit(0)
	else:
		print("G2_FAILED=", JSON.stringify(failures))
		print("G2_RESULT=FAIL")
		get_tree().quit(1)
