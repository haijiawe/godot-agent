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
	_check("write_tier", String(snapshot.get("tier", "")) == "write", snapshot)
	var tools: Array = host.list_tools_for_session(sid)
	_check("product_tool_count", tools.size() == 4, tools)

	_check("fixture_update", _text("g2_update.txt") == "alpha\nbeta\ngamma\n")
	_check("fixture_delete", _text("g2_delete.txt") == "obsolete line\n")
	_check("fixture_multi", _text("g2_multi_a.txt") == "left one\nleft two\n" and _text("g2_multi_b.txt") == "right one\nright two\n")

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
