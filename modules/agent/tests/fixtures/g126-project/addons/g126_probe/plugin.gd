@tool
extends EditorPlugin

var failures: Array = []


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G126_PASS=", name)
	else:
		failures.append(name)
		print("G126_FAIL=", name, " ", JSON.stringify(detail))


func _retry_check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G127_PASS=", name)
	else:
		failures.append(name)
		print("G127_FAIL=", name, " ", JSON.stringify(detail))


func _settings_check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G128_PASS=", name)
	else:
		failures.append(name)
		print("G128_FAIL=", name, " ", JSON.stringify(detail))


func _context_check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G129_PASS=", name)
	else:
		failures.append(name)
		print("G129_FAIL=", name, " ", JSON.stringify(detail))


func _image_check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G130_PASS=", name)
	else:
		failures.append(name)
		print("G130_FAIL=", name, " ", JSON.stringify(detail))


func _visual_check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G273_PASS=", name)
	else:
		failures.append(name)
		print("G273_FAIL=", name, " ", JSON.stringify(detail))


func _budget_check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G131_PASS=", name)
	else:
		failures.append(name)
		print("G131_FAIL=", name, " ", JSON.stringify(detail))


func _tool_retry_check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G132_PASS=", name)
	else:
		failures.append(name)
		print("G132_FAIL=", name, " ", JSON.stringify(detail))


func _resource_check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G133_PASS=", name)
	else:
		failures.append(name)
		print("G133_FAIL=", name, " ", JSON.stringify(detail))


func _review_diff_check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G200_PASS=", name)
	else:
		failures.append(name)
		print("G200_FAIL=", name, " ", JSON.stringify(detail))


func _tool_group_check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G201_PASS=", name)
	else:
		failures.append(name)
		print("G201_FAIL=", name, " ", JSON.stringify(detail))


func _preview_check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G140_PASS=", name)
	else:
		failures.append(name)
		print("G140_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _wait_done(host: Object, limit: int = 2400) -> Dictionary:
	var state: Dictionary = {}
	for i in range(limit):
		await get_tree().process_frame
		state = host.llm_state()
		var phase := String(state.get("phase", ""))
		if phase == "done" or phase == "failed":
			return state
	return state


func _enter_tree() -> void:
	call_deferred("_run")


func _finish(code: int) -> void:
	print("G126_FAILURES=", failures.size())
	print("G126_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	print("G127_FAILURES=", failures.size())
	print("G127_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	print("G128_FAILURES=", failures.size())
	print("G128_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	print("G129_FAILURES=", failures.size())
	print("G129_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	print("G130_FAILURES=", failures.size())
	print("G130_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	print("G131_FAILURES=", failures.size())
	print("G131_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	print("G132_FAILURES=", failures.size())
	print("G132_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	print("G133_FAILURES=", failures.size())
	print("G133_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	print("G140_FAILURES=", failures.size())
	print("G140_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	print("G200_FAILURES=", failures.size())
	print("G200_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	print("G201_FAILURES=", failures.size())
	print("G201_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	print("G273_FAILURES=", failures.size())
	print("G273_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code)


func _run_review_diff(host: Object, endpoint: String) -> void:
	host.chat_store_tool_preferences("", {"workspace.apply_patch": "allow"})
	var original_main := FileAccess.get_file_as_string("res://main.gd")
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g200-mock",
		"api_key": "test-key",
		"max_steps": 6,
		"context_tokens": 4096,
	})
	_review_diff_check(bool(configured.get("configured", false)), "configured", configured)
	var asked: Dictionary = host.llm_ask("g200-review-diff run", "")
	_review_diff_check(bool(asked.get("ok", false)), "asked", asked)
	var state: Dictionary = await _wait_done(host)
	_review_diff_check(String(state.get("phase", "")) == "done", "done", state)
	var disk_after_stage := FileAccess.get_file_as_string("res://main.gd")
	_review_diff_check(disk_after_stage == original_main, "review_staged_disk_unchanged", disk_after_stage)
	_review_diff_check(not disk_after_stage.contains("G200 review diff line"),
			"review_staged_disk_has_no_patch", disk_after_stage)
	var read_result: Dictionary = host.call_tool_ex(String(state.get("session_id", "")),
			"workspace.read", {"path": "res://main.gd"}, {"dry_run": false})
	var read_data: Dictionary = read_result.get("data", {})
	var read_text := String(read_data.get("text", ""))
	_review_diff_check(read_text.contains("G200 review diff line"), "review_read_sees_staged", read_result)
	var bytes_result: Dictionary = host.call_tool_ex(String(state.get("session_id", "")),
			"workspace.read", {"path": "res://main.gd", "mode": "bytes"}, {"dry_run": false})
	var bytes_data: Dictionary = bytes_result.get("data", {})
	var bytes_text := Marshalls.base64_to_raw(String(bytes_data.get("base64", ""))).get_string_from_utf8()
	_review_diff_check(bytes_text.contains("G200 review diff line"), "review_bytes_sees_staged", bytes_result)
	var search_result: Dictionary = host.call_tool_ex(String(state.get("session_id", "")),
			"workspace.search", {"query": "G200 review diff line"}, {"dry_run": false})
	var search_sees_staged := false
	for match_value in Dictionary(search_result.get("data", {})).get("matches", []):
		if typeof(match_value) == TYPE_DICTIONARY:
			var match_item: Dictionary = match_value
			if String(match_item.get("path", "")).ends_with("main.gd") and bool(match_item.get("staged", false)):
				search_sees_staged = true
				break
	_review_diff_check(search_sees_staged, "review_search_sees_staged", search_result)
	var diagnostics_result: Dictionary = host.call_tool_ex(String(state.get("session_id", "")),
			"workspace.diagnostics", {"paths": ["res://main.gd"]}, {"dry_run": false})
	var diagnostics_data: Dictionary = diagnostics_result.get("data", {})
	var diagnostics_sees_staged := false
	for staged_path in diagnostics_data.get("staged_paths", []):
		if String(staged_path).ends_with("main.gd"):
			diagnostics_sees_staged = true
			break
	_review_diff_check(diagnostics_sees_staged, "review_diagnostics_sees_staged", diagnostics_result)
	var symbols_result: Dictionary = host.call_tool_ex(String(state.get("session_id", "")),
			"workspace.symbols", {"paths": ["res://main.gd"], "query": "_ready"}, {"dry_run": false})
	var symbols_data: Dictionary = symbols_result.get("data", {})
	var symbols_sees_staged := false
	for staged_path in symbols_data.get("staged_paths", []):
		if String(staged_path).ends_with("main.gd"):
			symbols_sees_staged = true
			break
	var ready_line := -1
	for value in symbols_data.get("symbols", []):
		if typeof(value) == TYPE_DICTIONARY and String(Dictionary(value).get("name", "")) == "_ready":
			ready_line = int(Dictionary(value).get("line", -1))
			break
	var expected_ready_line := original_main.substr(0, original_main.find("func _ready")).split("\n").size()
	_review_diff_check(symbols_sees_staged and ready_line == expected_ready_line + 1,
			"review_symbols_sees_staged", symbols_result)
	var tree_result: Dictionary = host.call_tool_ex(String(state.get("session_id", "")),
			"workspace.read", {"path": "res://", "mode": "tree", "depth": 3, "max_entries": 4096},
			{"dry_run": false})
	var tree_data: Dictionary = tree_result.get("data", {})
	var tree_main_size := -1
	var tree_main_staged := false
	for value in tree_data.get("entries", []):
		if typeof(value) != TYPE_DICTIONARY:
			continue
		var tree_entry: Dictionary = value
		if String(tree_entry.get("path", "")).ends_with("main.gd"):
			tree_main_size = int(tree_entry.get("size", -1))
			tree_main_staged = bool(tree_entry.get("staged", false))
			break
	var disk_main := FileAccess.open("res://main.gd", FileAccess.READ)
	var disk_main_size := disk_main.get_length() if disk_main != null else -1
	if disk_main != null:
		disk_main.close()
	_review_diff_check(tree_main_staged and tree_main_size > disk_main_size,
			"review_tree_sees_staged", tree_result)

	var resources: Array = host.llm_resources()
	print("G200_RESOURCES=", JSON.stringify(resources))
	var entry: Dictionary = {}
	for value in resources:
		if typeof(value) != TYPE_DICTIONARY:
			continue
		var item: Dictionary = value
		if String(item.get("path", "")).ends_with("main.gd") and String(item.get("action", "")) == "write":
			entry = item
			break
	_review_diff_check(not entry.is_empty(), "resource_write_entry", resources)
	if entry.is_empty():
		return
	_review_diff_check(bool(entry.get("diff_available", false)), "diff_available", entry)
	_review_diff_check(bool(entry.get("diff_supported", false)), "diff_supported", entry)
	_review_diff_check(bool(entry.get("staged", false)), "review_staged_flag", entry)
	_review_diff_check(int(entry.get("added", -1)) == 1, "diff_added", entry)
	_review_diff_check(int(entry.get("removed", -1)) == 0, "diff_removed", entry)
	var found_line := false
	var ops: Array = entry.get("diff", [])
	for value in ops:
		if typeof(value) == TYPE_DICTIONARY and String(Dictionary(value).get("text", "")).find("G200 review diff line") >= 0:
			found_line = true
			break
	_review_diff_check(found_line, "diff_line", ops)

	var root := EditorInterface.get_base_control()
	var review_files := root.find_child("ReviewFiles", true, false) as ItemList
	var diff_log := root.find_child("DiffLog", true, false) as RichTextLabel
	var selected := root.find_child("ReviewSelected", true, false) as Label
	_review_diff_check(review_files != null and diff_log != null and selected != null, "ui_nodes")
	if review_files == null or diff_log == null or selected == null:
		return
	for i in range(120):
		await get_tree().process_frame
		if review_files.get_item_count() > 0:
			break
	var review_index := -1
	var review_staged := false
	for i in range(review_files.get_item_count()):
		var metadata: Variant = review_files.get_item_metadata(i)
		if typeof(metadata) == TYPE_DICTIONARY and String(Dictionary(metadata).get("path", "")).ends_with("main.gd"):
			review_index = i
			review_staged = bool(Dictionary(metadata).get("staged", false))
			break
	_review_diff_check(review_index >= 0, "ui_file_present", review_files.get_item_count())
	_review_diff_check(review_staged, "review_ui_staged_meta")
	if review_index < 0:
		return
	review_files.select(review_index)
	review_files.item_selected.emit(review_index)
	await get_tree().process_frame
	var parsed := diff_log.get_parsed_text()
	_review_diff_check(parsed.find("G200 review diff line") >= 0, "ui_diff_text", parsed)
	_review_diff_check(selected.get_text().find("+1") >= 0, "ui_selected_counts", selected.get_text())

	var tabs := root.find_child("WorkbenchTabs", true, false) as TabContainer
	if tabs != null:
		tabs.current_tab = 0
	for i in range(8):
		await get_tree().process_frame
	var changes_bar := root.find_child("ChatChangesBar", true, false) as Control
	var changes_label := root.find_child("ChatChangesLabel", true, false) as Label
	var changes_detail := root.find_child("ChatChangesDetail", true, false) as Label
	var changes_keep := root.find_child("ChatChangesKeepAll", true, false) as Button
	_review_diff_check(changes_bar != null and changes_bar.is_visible_in_tree(), "changes_bar_visible",
			changes_bar.visible if changes_bar != null else "missing")
	_review_diff_check(changes_label != null and changes_label.get_text().find("1 个文件待审") >= 0,
			"changes_bar_label", changes_label.get_text() if changes_label != null else "missing")
	_review_diff_check(changes_detail != null and changes_detail.get_text().find("main.gd") >= 0
			and changes_detail.get_text().find("+1") >= 0 and changes_detail.get_text().find("−0") >= 0,
			"changes_bar_detail", changes_detail.get_text() if changes_detail != null else "missing")
	_review_diff_check(changes_keep != null, "changes_bar_keep_present")

	var staged_shot := _cmdline_value("--g222-shot=")
	if not staged_shot.is_empty():
		if tabs != null:
			tabs.current_tab = 7
		for i in range(12):
			await get_tree().process_frame
		var staged_image := get_viewport().get_texture().get_image()
		var staged_error := staged_image.save_png(staged_shot)
		_review_diff_check(staged_error == OK, "staged_shot_saved", staged_error)
		print("G222_SHOT=", staged_shot)
		if tabs != null:
			tabs.current_tab = 0
		for i in range(4):
			await get_tree().process_frame

	var chat_shot := _cmdline_value("--g204-shot=")
	if not chat_shot.is_empty():
		var image_chat := get_viewport().get_texture().get_image()
		var error_chat := image_chat.save_png(chat_shot)
		_review_diff_check(error_chat == OK, "chat_shot_saved", error_chat)
		print("G204_SHOT=", chat_shot)

	if changes_keep != null:
		changes_keep.pressed.emit()
		for i in range(4):
			await get_tree().process_frame
		_review_diff_check(changes_bar != null and not changes_bar.is_visible_in_tree(),
				"changes_bar_keep_hides", changes_bar.visible if changes_bar != null else "missing")

	var shot := _cmdline_value("--g200-shot=")
	if not shot.is_empty():
		if tabs != null:
			tabs.current_tab = 7
		for i in range(12):
			await get_tree().process_frame
		var image := get_viewport().get_texture().get_image()
		var error := image.save_png(shot)
		_review_diff_check(error == OK, "shot_saved", error)
		print("G200_SHOT=", shot)

	var revert_flag := _cmdline_value("--g207-revert=")
	var ask_button := root.find_child("ReviewAsk", true, false) as Button
	_review_diff_check(ask_button != null and ask_button.text.find("对差异提问") >= 0
			and not ask_button.disabled,
			"review_ask_label", ask_button.text if ask_button != null else "missing")
	if ask_button != null:
		ask_button.pressed.emit()
		for i in range(4):
			await get_tree().process_frame
		var ask_input := root.find_child("ChatInput", true, false) as TextEdit
		var ask_tabs := root.find_child("WorkbenchTabs", true, false) as TabContainer
		_review_diff_check(ask_input != null and ask_input.text.find("main.gd") >= 0
				and ask_tabs != null and ask_tabs.current_tab == 0,
				"review_ask_prefills_prompt", ask_input.text if ask_input != null else "missing")

	if revert_flag.is_empty():
		var apply_button := root.find_child("ReviewKeep", true, false) as Button
		_review_diff_check(apply_button != null and apply_button.text.find("应用 1 个文件") >= 0,
				"review_apply_label", apply_button.text if apply_button != null else "missing")
		if apply_button != null:
			apply_button.pressed.emit()
			for i in range(8):
				await get_tree().process_frame
			var review_after := root.find_child("ReviewFiles", true, false) as ItemList
			_review_diff_check(review_after != null and review_after.get_item_count() == 0,
					"review_apply_clears_files", review_after.get_item_count() if review_after != null else "missing")
			var applied_flag := false
			for value in host.llm_resources():
				if typeof(value) == TYPE_DICTIONARY and String(Dictionary(value).get("path", "")).ends_with("main.gd"):
					applied_flag = bool(Dictionary(value).get("applied", false))
					break
			_review_diff_check(applied_flag, "review_apply_resource_flag")
			var disk_after_apply := FileAccess.get_file_as_string("res://main.gd")
			_review_diff_check(disk_after_apply.contains("G200 review diff line"),
					"review_apply_writes_disk", disk_after_apply)
			_review_diff_check(changes_bar != null and not changes_bar.is_visible_in_tree(),
					"review_apply_hides_bar", changes_bar.visible if changes_bar != null else "missing")

	if not revert_flag.is_empty():
		var revert_result: Dictionary = host.llm_revert_writes()
		var main_after := FileAccess.get_file_as_string("res://main.gd")
		_review_diff_check(int(revert_result.get("reverted", 0)) == 1, "revert_count", revert_result)
		_review_diff_check(not main_after.contains("G200 review diff line"), "revert_content", main_after)
		_review_diff_check(main_after == original_main, "revert_exact", main_after)
		var reverted_flag := false
		for value in host.llm_resources():
			if typeof(value) == TYPE_DICTIONARY and String(Dictionary(value).get("path", "")).ends_with("main.gd"):
				reverted_flag = bool(Dictionary(value).get("reverted", false))
				break
		_review_diff_check(reverted_flag, "revert_resource_flag")
		var revert_button := root.find_child("ChatChangesRevertAll", true, false) as Button
		_review_diff_check(revert_button != null, "revert_button_present")
		if revert_button != null:
			# Exercise the actual toolbar action; it refreshes the resources list
			# and disables both actions once nothing is pending.
			revert_button.pressed.emit()
			for i in range(8):
				await get_tree().process_frame
			_review_diff_check(revert_button.disabled, "revert_button_disabled",
					revert_button.disabled)
		_review_diff_check(changes_bar != null and not changes_bar.is_visible_in_tree(), "revert_bar_hidden",
				changes_bar.visible if changes_bar != null else "missing")

		# A file created by the agent stays staged until the user applies it.
		var created_ask: Dictionary = host.llm_ask("g207-create-delete", "")
		_review_diff_check(bool(created_ask.get("ok", false)), "create_asked", created_ask)
		for i in range(240):
			await get_tree().process_frame
			if String(host.llm_state().get("phase", "")) == "done":
				break
		var created_staged := false
		for value in host.llm_resources():
			if typeof(value) == TYPE_DICTIONARY and String(Dictionary(value).get("path", "")).ends_with("g207_created.txt"):
				created_staged = true
				break
		_review_diff_check(created_staged, "create_file_staged")
		_review_diff_check(not FileAccess.file_exists("res://g207_created.txt"),
				"create_staged_not_on_disk")
		var created_revert: Dictionary = host.llm_revert_writes()
		_review_diff_check(int(created_revert.get("reverted", 0)) == 1, "create_revert_count",
				created_revert)
		_review_diff_check(int(created_revert.get("skipped", 0)) == 0, "create_revert_skipped",
				created_revert)
		_review_diff_check(not FileAccess.file_exists("res://g207_created.txt"), "create_file_removed")

		# A file the user creates after staging must survive dropping the overlay.
		var skip_ask: Dictionary = host.llm_ask("g207-skip-changed", "")
		_review_diff_check(bool(skip_ask.get("ok", false)), "skip_asked", skip_ask)
		for i in range(240):
			await get_tree().process_frame
			if String(host.llm_state().get("phase", "")) == "done":
				break
		var skip_staged := false
		for value in host.llm_resources():
			if typeof(value) == TYPE_DICTIONARY and String(Dictionary(value).get("path", "")).ends_with("g207_skip.txt"):
				skip_staged = true
				break
		_review_diff_check(skip_staged, "skip_file_staged")
		_review_diff_check(not FileAccess.file_exists("res://g207_skip.txt"), "skip_staged_not_on_disk")
		var skip_write := FileAccess.open("res://g207_skip.txt", FileAccess.WRITE)
		if skip_write != null:
			skip_write.store_string("user edit after agent\n")
			skip_write.close()
		var skip_revert: Dictionary = host.llm_revert_writes()
		_review_diff_check(int(skip_revert.get("reverted", -1)) == 1, "skip_revert_count",
				skip_revert)
		_review_diff_check(int(skip_revert.get("skipped", 0)) == 0, "skip_revert_skipped",
				skip_revert)
		_review_diff_check(FileAccess.get_file_as_string("res://g207_skip.txt") == "user edit after agent\n",
				"skip_file_kept")
		DirAccess.remove_absolute("res://g207_skip.txt")
		print("G207_REVERT=OK")

	# G225: a staged new GDScript must be visible to both project-wide and
	# directory-scoped symbol scans before it exists on disk.
	var g225_patch := "--- /dev/null\n+++ b/addons/g225_symbol.gd\n@@ -0,0 +1,5 @@\n+extends Node\n+\n+\n+func g225_staged_symbol() -> void:\n+\tpass\n"
	var g225_args := {"patch": g225_patch, "dry_run": false}
	var g225_conf: Dictionary = host.request_confirmation(String(state.get("session_id", "")),
			"workspace.apply_patch", g225_args, false)
	var g225_token := String(Dictionary(g225_conf.get("data", {})).get("token", ""))
	var g225_stage: Dictionary = host.call_tool_ex(String(state.get("session_id", "")),
			"workspace.apply_patch", g225_args,
			{"dry_run": false, "stage_writes": true, "confirm_token": g225_token})
	_review_diff_check(bool(g225_stage.get("ok", false)) and bool(Dictionary(g225_stage.get("data", {})).get("staged", false)),
			"review_symbols_new_staged", g225_stage)
	_review_diff_check(not FileAccess.file_exists("res://addons/g225_symbol.gd"), "review_symbols_new_disk_absent")
	for g225_paths in [[], ["res://addons"]]:
		var g225_result: Dictionary = host.call_tool_ex(String(state.get("session_id", "")),
				"workspace.symbols", {"paths": g225_paths, "query": "g225_staged_symbol"}, {"dry_run": false})
		var g225_data: Dictionary = g225_result.get("data", {})
		var g225_found := false
		for value in g225_data.get("symbols", []):
			if typeof(value) != TYPE_DICTIONARY:
				continue
			var g225_symbol: Dictionary = value
			if (String(g225_symbol.get("path", "")).ends_with("g225_symbol.gd")
					and bool(g225_symbol.get("staged", false))):
				g225_found = true
				break
		var g225_staged_path := false
		for staged_path in g225_data.get("staged_paths", []):
			if String(staged_path).ends_with("g225_symbol.gd"):
				g225_staged_path = true
				break
		_review_diff_check(g225_found and g225_staged_path, "review_symbols_new_scan", g225_result)
	var g225_tree: Dictionary = host.call_tool_ex(String(state.get("session_id", "")),
			"workspace.read", {"path": "res://addons", "mode": "tree", "depth": 1, "max_entries": 1024},
			{"dry_run": false})
	var g225_tree_data: Dictionary = g225_tree.get("data", {})
	var g225_tree_found := false
	for value in g225_tree_data.get("entries", []):
		if typeof(value) == TYPE_DICTIONARY:
			var tree_entry: Dictionary = value
			if String(tree_entry.get("path", "")).ends_with("g225_symbol.gd") and bool(tree_entry.get("staged", false)):
				g225_tree_found = true
				break
	var g225_tree_path := false
	for staged_path in g225_tree_data.get("staged_paths", []):
		if String(staged_path).ends_with("g225_symbol.gd"):
			g225_tree_path = true
			break
	_review_diff_check(g225_tree_found and g225_tree_path, "review_tree_sees_new_staged", g225_tree)
	var g227_args := {
		"operations": [{
			"action": "write",
			"to": "res://g227_batch.txt",
			"data_base64": Marshalls.raw_to_base64("G227 batch staged\n".to_utf8_buffer()),
			"overwrite": false,
			"create_dirs": false,
		}],
	}
	var g227_conf: Dictionary = host.request_confirmation(String(state.get("session_id", "")),
			"workspace.batch", g227_args, false)
	var g227_token := String(Dictionary(g227_conf.get("data", {})).get("token", ""))
	var g227_stage: Dictionary = host.call_tool_ex(String(state.get("session_id", "")),
			"workspace.batch", g227_args,
			{"dry_run": false, "stage_writes": true, "confirm_token": g227_token})
	var g227_planned: Array = Dictionary(g227_stage.get("data", {})).get("planned", [])
	var g227_staged := g227_planned.size() == 1 and bool(Dictionary(g227_planned[0]).get("staged", false))
	_review_diff_check(g227_staged, "review_batch_staged", g227_stage)
	_review_diff_check(not FileAccess.file_exists("res://g227_batch.txt"), "review_batch_disk_absent")
	var g227_read: Dictionary = host.call_tool_ex(String(state.get("session_id", "")),
			"workspace.read", {"path": "res://g227_batch.txt"}, {"dry_run": false})
	_review_diff_check(String(Dictionary(g227_read.get("data", {})).get("text", "")).find("G227 batch staged") >= 0,
			"review_batch_reads_staged", g227_read)
	var g227_delete_args := {"operations": [{"action": "delete", "from": "res://g227_batch.txt"}]}
	var g227_delete_conf: Dictionary = host.request_confirmation(String(state.get("session_id", "")),
			"workspace.batch", g227_delete_args, false)
	var g227_delete_token := String(Dictionary(g227_delete_conf.get("data", {})).get("token", ""))
	var g227_delete: Dictionary = host.call_tool_ex(String(state.get("session_id", "")),
			"workspace.batch", g227_delete_args,
			{"dry_run": false, "stage_writes": true, "confirm_token": g227_delete_token})
	_review_diff_check(not bool(g227_delete.get("ok", true)) and
			String(g227_delete.get("code", "")) == "staged_conflict",
			"review_batch_staged_conflict", g227_delete)


func _run_batch(host: Object, endpoint: String) -> void:
	host.chat_store_tool_preferences("", {"workspace.batch": "allow", "project.setting": "allow"})
	var move_source := FileAccess.open("res://g229_move_src.txt", FileAccess.WRITE)
	_check(move_source != null, "batch_move_source_created")
	if move_source != null:
		move_source.store_string("G229 move source\n")
		move_source.close()
	var delete_source := FileAccess.open("res://g229_delete.txt", FileAccess.WRITE)
	_check(delete_source != null, "batch_delete_source_created")
	if delete_source != null:
		delete_source.store_string("G229 delete source\n")
		delete_source.close()
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g126-mock",
		"api_key": "test-key",
		"max_steps": 8,
		"context_tokens": 4096,
	})
	_check(bool(configured.get("configured", false)), "batch_configured", configured)
	var asked: Dictionary = host.llm_ask("g126-batch run", "")
	_check(bool(asked.get("ok", false)), "batch_ask_started", asked)
	if not bool(asked.get("ok", false)):
		_finish(3)
		return
	var state: Dictionary = await _wait_done(host)
	_check(String(state.get("phase", "")) == "done", "batch_llm_done", state)
	_check(not FileAccess.file_exists("res://g227_llm_batch.txt"), "batch_staged_disk_absent")
	var entry: Dictionary = {}
	for value in host.llm_resources():
		if typeof(value) != TYPE_DICTIONARY:
			continue
		var item: Dictionary = value
		if String(item.get("path", "")).ends_with("g227_llm_batch.txt"):
			entry = item
			break
	_check(not entry.is_empty(), "batch_review_entry")
	_check(String(entry.get("action", "")) == "write", "batch_review_action", entry)
	_check(bool(entry.get("diff_available", false)), "batch_review_diff", entry)
	_check(bool(entry.get("staged", false)), "batch_review_staged", entry)
	var direct_entry: Dictionary = {}
	for value in host.llm_resources():
		if typeof(value) != TYPE_DICTIONARY:
			continue
		var item: Dictionary = value
		if String(item.get("path", "")).ends_with("g228_direct.png"):
			direct_entry = item
			break
	_check(not direct_entry.is_empty(), "batch_direct_entry")
	_check(not bool(direct_entry.get("staged", true)), "batch_direct_not_staged", direct_entry)
	var project_entry: Dictionary = {}
	for value in host.llm_resources():
		if typeof(value) != TYPE_DICTIONARY:
			continue
		var item: Dictionary = value
		if String(item.get("path", "")).ends_with("g230_llm_project/project.godot"):
			project_entry = item
			break
	_check(not project_entry.is_empty(), "batch_project_review_staged", project_entry)
	_check(bool(project_entry.get("staged", false)), "batch_project_review_staged", project_entry)
	_check(bool(project_entry.get("diff_available", false)), "batch_project_review_staged", project_entry)
	_check(not DirAccess.dir_exists_absolute(ProjectSettings.globalize_path("res://g230_llm_project")), "batch_project_disk_absent")
	_check(not FileAccess.file_exists("res://g229_copy.txt"), "batch_copy_disk_absent")
	_check(not FileAccess.file_exists("res://g229_move_dst.txt"), "batch_move_target_absent")
	_check(FileAccess.file_exists("res://g229_move_src.txt"), "batch_move_source_kept")
	_check(FileAccess.file_exists("res://g229_delete.txt"), "batch_delete_disk_kept")
	_check(FileAccess.file_exists("res://g228_direct.png"), "batch_binary_direct_exists")
	var applied: Dictionary = host.llm_keep_writes()
	print("G126_BATCH_APPLY=", JSON.stringify(applied), " session=", String(state.get("session_id", "")))
	_check(bool(applied.get("ok", false)), "batch_apply_ok", applied)
	_check(FileAccess.file_exists("res://g227_llm_batch.txt"), "batch_apply_file_exists")
	if FileAccess.file_exists("res://g227_llm_batch.txt"):
		var text := FileAccess.get_file_as_string("res://g227_llm_batch.txt")
		_check(text.find("G227 LLM batch") >= 0, "batch_apply_content", text)
	_check(FileAccess.file_exists("res://g229_copy.txt"), "batch_copy_applied")
	_check(not FileAccess.file_exists("res://g229_move_src.txt"), "batch_move_source_removed")
	_check(FileAccess.file_exists("res://g229_move_dst.txt"), "batch_move_target_written")
	_check(not FileAccess.file_exists("res://g229_delete.txt"), "batch_delete_applied")
	_check(FileAccess.file_exists("res://g230_llm_project/project.godot"), "batch_project_applied")
	await _run_g230_staging(host, state, endpoint)


func _run_g230_staging(host: Object, state: Dictionary, endpoint: String) -> void:
	var session := String(state.get("session_id", ""))
	var project_path := "res://g230_created_project"
	var project_args := {
		"action": "create",
		"path": project_path,
		"name": "G230 Created",
		"renderer": "gl_compatibility",
		"main_scene": "main.tscn",
	}
	var project_conf: Dictionary = host.request_confirmation(session, "project.setting", project_args, false)
	var project_token := String(Dictionary(project_conf.get("data", {})).get("token", ""))
	var staged_project: Dictionary = host.call_tool_ex(session, "project.setting", project_args,
			{"dry_run": false, "stage_writes": true, "confirm_token": project_token})
	var project_data: Dictionary = staged_project.get("data", {})
	_check(bool(staged_project.get("ok", false)) and bool(project_data.get("staged", false)),
			"staged_project_result", staged_project)
	_check(not bool(project_data.get("created", true)), "staged_project_not_created", project_data)
	_check(not FileAccess.file_exists("res://g230_created_project/project.godot"),
			"staged_project_disk_absent")
	_check(not FileAccess.file_exists("res://g230_created_project/main.tscn"),
			"staged_project_scene_disk_absent")

	var created: Dictionary = host.call_tool_ex(session, "resource.mutate",
			{"action": "create", "type": "StandardMaterial3D"}, {"dry_run": false})
	var handle := int(Dictionary(created.get("data", {})).get("handle", 0))
	_check(bool(created.get("ok", false)) and handle > 0, "staged_resource_handle", created)
	var resource_args := {"handle": handle, "path": "res://g230_staged_resource.tres"}
	var resource_conf: Dictionary = host.request_confirmation(session, "resource.save", resource_args, false)
	var resource_token := String(Dictionary(resource_conf.get("data", {})).get("token", ""))
	var staged_resource: Dictionary = host.call_tool_ex(session, "resource.save", resource_args,
			{"dry_run": false, "stage_writes": true, "confirm_token": resource_token})
	var resource_data: Dictionary = staged_resource.get("data", {})
	_check(bool(staged_resource.get("ok", false)) and bool(resource_data.get("staged", false)),
			"staged_resource_result", staged_resource)
	_check(not bool(resource_data.get("applied", true)), "staged_resource_not_applied", resource_data)
	_check(not FileAccess.file_exists("res://g230_staged_resource.tres"),
			"staged_resource_disk_absent")

	var applied: Dictionary = host.llm_keep_writes()
	print("G230_APPLY=", JSON.stringify(applied))
	_check(bool(applied.get("ok", false)), "staged_apply_ok", applied)
	_check(FileAccess.file_exists("res://g230_created_project/project.godot"),
			"staged_project_applied")
	_check(FileAccess.file_exists("res://g230_created_project/main.tscn"),
			"staged_project_scene_applied")
	_check(FileAccess.file_exists("res://g230_staged_resource.tres"),
			"staged_resource_applied")
	await _run_g231_scene_staging(host, session, endpoint)


func _run_g231_scene_staging(host: Object, session: String, endpoint: String) -> void:
	if EditorInterface.get_edited_scene_root() == null:
		EditorInterface.open_scene_from_path("res://main.tscn")
	var root := EditorInterface.get_edited_scene_root()
	_check(root != null, "scene_stage_root_open")
	if root == null:
		return
	_check(root.scene_file_path == "res://main.tscn", "scene_stage_current_path", root.scene_file_path)
	var before_text := FileAccess.get_file_as_string("res://main.tscn")
	_check(before_text.find("G231StagedNode") < 0, "scene_stage_disk_before")
	var mutated: Dictionary = host.call_tool_ex(session, "scene.mutate",
			{"operations": [{"op": "create", "parent": "/root/Main", "type": "Node", "name": "G231StagedNode"}]},
			{"dry_run": false})
	_check(bool(mutated.get("ok", false)), "scene_stage_mutate", mutated)
	host.chat_store_tool_preferences("", {"scene.save": "allow"})
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g231-mock",
		"api_key": "test-key",
		"max_steps": 4,
		"context_tokens": 4096,
	})
	_check(bool(configured.get("configured", false)), "scene_stage_configured", configured)
	var asked: Dictionary = host.llm_ask("g231-scene run", "")
	_check(bool(asked.get("ok", false)), "scene_stage_ask", asked)
	var state: Dictionary = await _wait_done(host)
	_check(String(state.get("phase", "")) == "done", "scene_stage_llm_done", state)
	_check(FileAccess.get_file_as_string("res://main.tscn").find("G231StagedNode") < 0,
			"scene_stage_disk_absent")
	var entry: Dictionary = {}
	for value in host.llm_resources():
		if typeof(value) != TYPE_DICTIONARY:
			continue
		var item: Dictionary = value
		if String(item.get("path", "")) == "res://main.tscn":
			entry = item
			break
	_check(not entry.is_empty(), "scene_stage_review_entry")
	_check(bool(entry.get("staged", false)), "scene_stage_review_staged", entry)
	_check(bool(entry.get("diff_available", false)), "scene_stage_review_diff", entry)
	_check(JSON.stringify(entry).find("G231StagedNode") >= 0, "scene_stage_review_marker", entry)
	var applied: Dictionary = host.llm_keep_writes()
	print("G231_APPLY=", JSON.stringify(applied))
	_check(bool(applied.get("ok", false)), "scene_stage_apply_ok", applied)
	var after_text := FileAccess.get_file_as_string("res://main.tscn")
	_check(after_text.find("G231StagedNode") >= 0, "scene_stage_applied", after_text)
	_check(not EditorInterface.get_unsaved_scenes().has("res://main.tscn"),
			"scene_stage_editor_clean", EditorInterface.get_unsaved_scenes())


func _run_tool_group(host: Object, endpoint: String) -> void:
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g201-mock",
		"api_key": "test-key",
		"max_steps": 6,
		"context_tokens": 4096,
	})
	_tool_group_check(bool(configured.get("configured", false)), "configured", configured)
	var asked: Dictionary = host.llm_ask("g201-tool-group run", "")
	_tool_group_check(bool(asked.get("ok", false)), "asked", asked)
	var state: Dictionary = await _wait_done(host)
	_tool_group_check(String(state.get("phase", "")) == "done", "done", state)

	var cards: Array = host.llm_cards()
	var tool_cards := 0
	var grouped_cards := 0
	var call_ids: Array = []
	for value in cards:
		if typeof(value) != TYPE_DICTIONARY:
			continue
		var card: Dictionary = value
		if String(card.get("kind", "")) != "tool":
			continue
		tool_cards += 1
		if not String(card.get("group_id", "")).is_empty():
			grouped_cards += 1
		call_ids.append(String(card.get("call_id", "")))
	_tool_group_check(tool_cards == 3, "api_tool_cards", tool_cards)
	_tool_group_check(grouped_cards == 3, "api_group_ids", grouped_cards)
	_tool_group_check(call_ids.has("call_group_script") and call_ids.has("call_group_scene") and call_ids.has("call_group_project"), "api_call_ids", call_ids)

	var root := EditorInterface.get_base_control()
	for i in range(120):
		await get_tree().process_frame
		if not root.find_children("ToolGroup*", "PanelContainer", true, false).is_empty():
			break
	var groups := root.find_children("ToolGroup*", "PanelContainer", true, false)
	_tool_group_check(groups.size() == 1, "ui_group_present", groups.size())
	var titles := root.find_children("ToolGroupTitle", "Label", true, false)
	_tool_group_check(titles.size() == 1 and titles[0].get_text().find("运行 3 个工具") >= 0,
			"ui_group_title", titles[0].get_text() if titles.size() == 1 else "")
	var summaries := root.find_children("ToolGroupSummary", "Label", true, false)
	_tool_group_check(summaries.size() == 1 and summaries[0].get_text().find("全部完成") >= 0,
			"ui_group_summary", summaries[0].get_text() if summaries.size() == 1 else "")
	var rows := root.find_children("CardDetails*", "Button", true, false)
	var group_rows := 0
	var row_text := ""
	for value in rows:
		var row: Button = value
		if String(row.get_meta("call_id", "")).begins_with("call_group_"):
			group_rows += 1
			row_text += row.get_text() + "\n"
	_tool_group_check(group_rows == 3, "ui_group_rows", group_rows)
	_tool_group_check(row_text.find("main.gd") >= 0 and row_text.find("main.tscn") >= 0, "ui_group_paths", row_text)

	var toggle := root.find_child("ToolGroupToggle", true, false) as Button
	_tool_group_check(toggle != null, "ui_toggle_present")
	if toggle != null:
		_tool_group_check(toggle.get_text() == "展开", "ui_starts_collapsed", toggle.get_text())
		toggle.pressed.emit()
		for i in range(8):
			await get_tree().process_frame
		var details := root.find_children("ToolGroupDetail*", "Label", true, false)
		_tool_group_check(details.size() == 3, "ui_expanded_details", details.size())

	var row_button: Button = null
	for value in root.find_children("CardDetails*", "Button", true, false):
		var candidate: Button = value
		if String(candidate.get_meta("call_id", "")) == "call_group_script":
			row_button = candidate
			break
	_tool_group_check(row_button != null, "ui_row_details")
	if row_button != null:
		row_button.pressed.emit()
		await get_tree().process_frame
		var dialog := root.find_child("CardDetailsDialog", true, false) as Control
		_tool_group_check(dialog != null and dialog.visible, "ui_row_dialog")
		if dialog != null:
			dialog.hide()

	var shot := _cmdline_value("--g201-shot=")
	if not shot.is_empty():
		if EditorInterface.get_edited_scene_root() == null:
			EditorInterface.open_scene_from_path("res://main.tscn")
			for i in range(30):
				await get_tree().process_frame
		var edited_root := EditorInterface.get_edited_scene_root()
		if edited_root != null:
			var selection := EditorInterface.get_selection()
			selection.clear()
			selection.add_node(edited_root)
		var refresh := root.find_child("GameContextRefresh", true, false) as Button
		if refresh != null:
			refresh.pressed.emit()
		var tabs := root.find_child("WorkbenchTabs", true, false) as TabContainer
		if tabs != null:
			tabs.current_tab = 0
		var toggle_again := root.find_child("ToolGroupToggle", true, false) as Button
		if toggle_again != null and toggle_again.get_text() == "收起":
			toggle_again.pressed.emit()
		for i in range(12):
			await get_tree().process_frame
		var image := get_viewport().get_texture().get_image()
		var error := image.save_png(shot)
		_tool_group_check(error == OK, "shot_saved", error)
		print("G201_SHOT=", shot)


func _run_settings(host: Object, endpoint: String) -> void:
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g128-mock",
		"api_key": "test-key",
		"max_steps": 8,
		"context_tokens": 4096,
		"vision_mode": "auto",
	})
	_settings_check(bool(configured.get("configured", false)), "initial_configured", configured)
	_settings_check(String(host.llm_describe().get("vision_mode", "")) == "auto", "initial_vision_mode", host.llm_describe())

	var root_control := EditorInterface.get_base_control()
	var settings_dialog := root_control.find_child("LLMSettings", true, false) as AcceptDialog
	var open_button := root_control.find_child("ChatSettings", true, false) as Button
	_settings_check(settings_dialog != null, "settings_dialog_present")
	_settings_check(open_button != null, "settings_button_present")
	if settings_dialog == null or open_button == null:
		return

	open_button.pressed.emit()
	await get_tree().process_frame
	var vision := settings_dialog.find_child("LLMVision", true, false) as OptionButton
	_settings_check(vision != null, "vision_control_present")
	if vision == null:
		return
	_settings_check(vision.get_selected() == 0, "vision_initial_auto", vision.get_selected())

	var modes := [[1, "always"], [2, "never"], [0, "auto"]]
	for pair in modes:
		var index: int = pair[0]
		var mode_name: String = pair[1]
		vision.select(index)
		var ok_button := settings_dialog.get_ok_button()
		ok_button.pressed.emit()
		await get_tree().process_frame
		var described: Dictionary = host.llm_describe()
		_settings_check(String(described.get("vision_mode", "")) == mode_name, "saved_" + mode_name, described)
		var persisted := String(EditorInterface.get_editor_settings().get_setting("agent/llm/vision_mode"))
		_settings_check(persisted == mode_name, "persisted_" + mode_name, persisted)
		open_button.pressed.emit()
		await get_tree().process_frame
		var reopened := settings_dialog.find_child("LLMVision", true, false) as OptionButton
		_settings_check(reopened != null and reopened.get_selected() == index, "reopened_" + mode_name, reopened.get_selected() if reopened != null else -1)


func _run_image_budget(host: Object, endpoint: String) -> void:
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g131-mock",
		"fallback_model": "g131-fallback",
		"api_key": "test-key",
		"max_steps": 8,
		"context_tokens": 4096,
		"vision_mode": "auto",
		"max_images_per_step": 4,
		"max_images_per_turn": 6,
		"max_requests_per_minute": 3,
	})
	_budget_check(bool(configured.get("configured", false)), "configured", configured)
	_budget_check(int(host.llm_describe().get("max_images_per_step", -1)) == 4, "initial_budget", host.llm_describe())
	_budget_check(int(host.llm_describe().get("max_images_per_turn", -1)) == 6, "initial_turn_budget", host.llm_describe())

	var root_control := EditorInterface.get_base_control()
	var settings_dialog := root_control.find_child("LLMSettings", true, false) as AcceptDialog
	var open_button := root_control.find_child("ChatSettings", true, false) as Button
	_budget_check(settings_dialog != null and open_button != null, "settings_controls")
	if settings_dialog == null or open_button == null:
		return

	open_button.pressed.emit()
	await get_tree().process_frame
	var images := settings_dialog.find_child("LLMMaxImages", true, false) as SpinBox
	_budget_check(images != null, "images_control")
	if images == null:
		return
	_budget_check(int(images.get_value()) == 4, "images_initial", images.get_value())

	var turn_images := settings_dialog.find_child("LLMImagesPerTurn", true, false) as SpinBox
	_budget_check(turn_images != null, "turn_images_control")
	if turn_images == null:
		return
	_budget_check(int(turn_images.get_value()) == 6, "turn_images_initial", turn_images.get_value())
	turn_images.set_value(2)
	settings_dialog.get_ok_button().pressed.emit()
	await get_tree().process_frame
	var turn_described: Dictionary = host.llm_describe()
	_budget_check(int(turn_described.get("max_images_per_turn", -1)) == 2, "turn_images_saved", turn_described)
	var turn_persisted := int(EditorInterface.get_editor_settings().get_setting("agent/llm/max_images_per_turn"))
	_budget_check(turn_persisted == 2, "turn_images_persisted", turn_persisted)
	open_button.pressed.emit()
	await get_tree().process_frame
	var turn_reopened := settings_dialog.find_child("LLMImagesPerTurn", true, false) as SpinBox
	_budget_check(turn_reopened != null and int(turn_reopened.get_value()) == 2, "turn_images_reopened", int(turn_reopened.get_value()) if turn_reopened != null else -1)

	var fallback := settings_dialog.find_child("LLMFallbackModel", true, false) as LineEdit
	_budget_check(fallback != null, "fallback_control")
	if fallback == null:
		return
	_budget_check(fallback.get_text() == "g131-fallback", "fallback_initial", fallback.get_text())
	fallback.set_text("g131-fallback-2")
	settings_dialog.get_ok_button().pressed.emit()
	await get_tree().process_frame
	var fallback_described: Dictionary = host.llm_describe()
	_budget_check(String(fallback_described.get("fallback_model", "")) == "g131-fallback-2", "fallback_saved", fallback_described)
	var fallback_persisted := String(EditorInterface.get_editor_settings().get_setting("agent/llm/fallback_model"))
	_budget_check(fallback_persisted == "g131-fallback-2", "fallback_persisted", fallback_persisted)
	open_button.pressed.emit()
	await get_tree().process_frame
	var fallback_reopened := settings_dialog.find_child("LLMFallbackModel", true, false) as LineEdit
	_budget_check(fallback_reopened != null and fallback_reopened.get_text() == "g131-fallback-2", "fallback_reopened", fallback_reopened.get_text() if fallback_reopened != null else "")

	var rate := settings_dialog.find_child("LLMMaxRequests", true, false) as SpinBox
	_budget_check(rate != null, "rate_control")
	if rate == null:
		return
	_budget_check(int(rate.get_value()) == 3, "rate_initial", rate.get_value())
	rate.set_value(5)
	settings_dialog.get_ok_button().pressed.emit()
	await get_tree().process_frame
	var rate_described: Dictionary = host.llm_describe()
	_budget_check(int(rate_described.get("max_requests_per_minute", -1)) == 5, "rate_saved", rate_described)
	var rate_persisted := int(EditorInterface.get_editor_settings().get_setting("agent/llm/max_requests_per_minute"))
	_budget_check(rate_persisted == 5, "rate_persisted", rate_persisted)
	open_button.pressed.emit()
	await get_tree().process_frame
	var rate_reopened := settings_dialog.find_child("LLMMaxRequests", true, false) as SpinBox
	_budget_check(rate_reopened != null and int(rate_reopened.get_value()) == 5, "rate_reopened", int(rate_reopened.get_value()) if rate_reopened != null else -1)

	var session_budget := settings_dialog.find_child("LLMSessionBudget", true, false) as SpinBox
	_budget_check(session_budget != null, "session_budget_control")
	if session_budget == null:
		return
	_budget_check(is_equal_approx(session_budget.get_value(), 0.0), "session_budget_initial", session_budget.get_value())
	session_budget.set_value(0.25)
	settings_dialog.get_ok_button().pressed.emit()
	await get_tree().process_frame
	var session_budget_described: Dictionary = host.llm_describe()
	_budget_check(is_equal_approx(float(session_budget_described.get("max_session_cost_usd", -1.0)), 0.25), "session_budget_saved", session_budget_described)
	var session_budget_persisted := float(EditorInterface.get_editor_settings().get_setting("agent/llm/max_session_cost_usd"))
	_budget_check(is_equal_approx(session_budget_persisted, 0.25), "session_budget_persisted", session_budget_persisted)
	open_button.pressed.emit()
	await get_tree().process_frame
	var session_budget_reopened := settings_dialog.find_child("LLMSessionBudget", true, false) as SpinBox
	_budget_check(session_budget_reopened != null and is_equal_approx(session_budget_reopened.get_value(), 0.25), "session_budget_reopened", session_budget_reopened.get_value() if session_budget_reopened != null else -1.0)

	for value in [2, 0, 4]:
		images.set_value(value)
		var ok_button := settings_dialog.get_ok_button()
		ok_button.pressed.emit()
		await get_tree().process_frame
		var described: Dictionary = host.llm_describe()
		_budget_check(int(described.get("max_images_per_step", -1)) == value, "saved_" + str(value), described)
		var persisted := int(EditorInterface.get_editor_settings().get_setting("agent/llm/max_images_per_step"))
		_budget_check(persisted == value, "persisted_" + str(value), persisted)
		open_button.pressed.emit()
		await get_tree().process_frame
		var reopened := settings_dialog.find_child("LLMMaxImages", true, false) as SpinBox
		_budget_check(reopened != null and int(reopened.get_value()) == value, "reopened_" + str(value), int(reopened.get_value()) if reopened != null else -1)


func _run_context(host: Object, endpoint: String) -> void:
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g129-mock",
		"api_key": "test-key",
		"max_steps": 8,
		"context_tokens": 4096,
	})
	_context_check(bool(configured.get("configured", false)), "configured", configured)

	EditorInterface.open_scene_from_path("res://main.tscn")
	var scene_root: Node = null
	for i in range(90):
		await get_tree().process_frame
		scene_root = EditorInterface.get_edited_scene_root()
		if scene_root != null and String(scene_root.scene_file_path).ends_with("main.tscn"):
			break
	_context_check(scene_root != null, "scene_open", scene_root)
	if scene_root == null:
		return

	var target := scene_root.get_node_or_null("Target")
	_context_check(target != null, "target_present", scene_root)
	if target != null:
		EditorInterface.get_selection().add_node(target)
	var script := load("res://main.gd") as Script
	EditorInterface.edit_script(script, 0, 0, false)
	EditorInterface.get_editor_settings().set_project_metadata("recent_files", "scenes", ["res://main.tscn"])
	for i in range(4):
		await get_tree().process_frame

	var context: Dictionary = host.llm_context()
	var ambient: Dictionary = context.get("ambient", {})
	print("G129_AMBIENT=", JSON.stringify(ambient))
	_context_check(String(ambient.get("edited_scene", "")).ends_with("main.tscn"), "edited_scene", ambient)
	_context_check(int(ambient.get("selected_count", 0)) >= 1, "selected_count", ambient)
	var selected: Array = ambient.get("selected_nodes", [])
	var target_item: Dictionary = {}
	for item in selected:
		if typeof(item) == TYPE_DICTIONARY and String(item.get("path", "")) == "Target":
			target_item = item
			break
	_context_check(not target_item.is_empty(), "selected_target", selected)
	_context_check(String(target_item.get("type", "")) == "Node", "selected_type", target_item)
	_context_check(String(ambient.get("open_script", "")).ends_with("main.gd"), "open_script", ambient)
	var open_scripts: Array = ambient.get("open_scripts", [])
	var has_open_script := false
	for path in open_scripts:
		if String(path).ends_with("main.gd"):
			has_open_script = true
			break
	_context_check(has_open_script, "open_scripts", open_scripts)
	var recent: Array = ambient.get("recent_scenes", [])
	_context_check(recent.has("res://main.tscn"), "recent_scenes", recent)

	var root_control := EditorInterface.get_base_control()
	var toggle := root_control.find_child("ContextToggle", true, false) as Button
	var panel := root_control.find_child("ContextPanel", true, false) as VBoxContainer
	var log_view := root_control.find_child("ContextLog", true, false) as RichTextLabel
	_context_check(toggle != null and panel != null and log_view != null, "context_controls")
	if toggle != null and panel != null and log_view != null:
		toggle.pressed.emit()
		for i in range(5):
			await get_tree().process_frame
		var panel_text := log_view.get_parsed_text()
		_context_check(panel.is_visible(), "context_panel_visible", panel.is_visible())
		_context_check(panel_text.find("Target") >= 0 and panel_text.find("main.gd") >= 0, "context_panel_text", panel_text)


func _run_preview_cache(host: Object, endpoint: String) -> void:
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g140-mock",
		"api_key": "test-key",
		"max_steps": 4,
		"context_tokens": 4096,
	})
	_preview_check(bool(configured.get("configured", false)), "preview_configured", configured)
	var asked: Dictionary = host.llm_ask("g140-preview-cache run", "")
	_preview_check(bool(asked.get("ok", false)), "preview_asked", asked)
	if not bool(asked.get("ok", false)):
		return
	var state: Dictionary = await _wait_done(host)
	_preview_check(String(state.get("phase", "")) == "done", "preview_done", state)

	var card: Dictionary = _find_tool_card(host, "call_preview_large")
	_preview_check(not card.is_empty(), "preview_card", host.llm_cards())
	_preview_check(String(card.get("image_path", "")).ends_with("g140_large.png"), "preview_card_path", card)

	var base := EditorInterface.get_base_control()
	var preview: TextureButton = null
	for i in range(120):
		await get_tree().process_frame
		var previews := base.find_children("CardImage*", "TextureButton", true, false)
		if not previews.is_empty():
			preview = previews[0] as TextureButton
			break
	_preview_check(preview != null, "preview_button")
	if preview != null:
		var texture := preview.texture_normal
		_preview_check(texture != null, "preview_texture")
		if texture != null:
			_preview_check(texture.get_width() == 1024 and texture.get_height() == 576, "preview_resized_size", [texture.get_width(), texture.get_height()])

	var first: Dictionary = host.preview_cache_stats()
	print("G140_CACHE_FIRST=", JSON.stringify(first))
	_preview_check(int(first.get("max_dimension", 0)) == 1024, "preview_max_dimension", first)
	_preview_check(int(first.get("entries", 0)) >= 1, "preview_cache_entries", first)
	_preview_check(int(first.get("misses", 0)) >= 1, "preview_cache_miss", first)
	_preview_check(int(first.get("resized", 0)) >= 1, "preview_cache_resized", first)
	_preview_check(int(first.get("last_width", 0)) <= 1024 and int(first.get("last_height", 0)) <= 1024, "preview_last_size", first)

	for button in base.find_children("CardDetails*", "Button", true, false):
		if String(button.get_meta("call_id", "")) == "call_preview_large":
			button.pressed.emit()
			break
	for i in range(5):
		await get_tree().process_frame
	var second: Dictionary = host.preview_cache_stats()
	print("G140_CACHE_SECOND=", JSON.stringify(second))
	_preview_check(int(second.get("hits", 0)) >= 1, "preview_cache_hit", second)
	_preview_check(int(second.get("entries", 0)) == int(first.get("entries", 0)), "preview_cache_stable", second)


func _run_image(host: Object, endpoint: String) -> void:
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g130-mock",
		"api_key": "test-key",
		"max_steps": 4,
		"context_tokens": 4096,
	})
	_image_check(bool(configured.get("configured", false)), "image_configured", configured)

	var asked: Dictionary = host.llm_ask("g130-image run", "")
	_image_check(bool(asked.get("ok", false)), "image_asked", asked)
	if not bool(asked.get("ok", false)):
		return
	var state: Dictionary = await _wait_done(host)
	_image_check(String(state.get("phase", "")) == "done", "image_done", state)

	var image_card: Dictionary = {}
	for card_value in host.llm_cards():
		if typeof(card_value) != TYPE_DICTIONARY:
			continue
		var card: Dictionary = card_value
		if String(card.get("kind", "")) == "tool" and not String(card.get("image_path", "")).is_empty():
			image_card = card
			break
	_image_check(not image_card.is_empty(), "image_card", host.llm_cards())
	_image_check(String(image_card.get("image_path", "")).ends_with("g130_shot.png"), "image_card_path", image_card)
	if image_card.is_empty():
		return

	var base := EditorInterface.get_base_control()
	var preview: TextureButton = null
	for i in range(120):
		await get_tree().process_frame
		var previews := base.find_children("CardImage*", "TextureButton", true, false)
		if not previews.is_empty():
			preview = previews[0] as TextureButton
			break
	if preview == null:
		var cards_root := base.find_child("ChatCards", true, false) as VBoxContainer
		var names: Array = []
		if cards_root != null:
			for child in cards_root.get_children():
				names.append("%s:%s" % [child.name, child.get_class()])
				for grandchild in child.get_children():
					names.append("  %s:%s" % [grandchild.name, grandchild.get_class()])
					for great in grandchild.get_children():
						names.append("    %s:%s" % [great.name, great.get_class()])
		print("G130_TREE=", JSON.stringify(names))
	_image_check(preview != null, "image_preview")
	if preview != null:
		var texture := preview.texture_normal
		_image_check(texture != null, "image_preview_texture", preview)
		if texture != null:
			_image_check(texture.get_width() == 64 and texture.get_height() == 40, "image_preview_size", [texture.get_width(), texture.get_height()])

	var details: Button = null
	for button in base.find_children("CardDetails*", "Button", true, false):
		if String(button.get_meta("call_id", "")) == String(image_card.get("call_id", "")):
			details = button
			break
	if details != null:
		details.pressed.emit()
		await get_tree().process_frame
		var dialog := base.find_child("CardDetailsDialog", true, false) as Control
		_image_check(dialog != null and dialog.visible, "image_details", image_card.get("call_id", ""))


func _run_visual(host: Object, endpoint: String) -> void:
	host.chat_store_tool_preferences("", {"scene.mutate": "allow"})
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g273-mock",
		"api_key": "test-key",
		"max_steps": 6,
		"context_tokens": 4096,
	})
	_visual_check(bool(configured.get("configured", false)), "visual_configured", configured)
	var asked: Dictionary = host.llm_ask("g273-visual run", "")
	_visual_check(bool(asked.get("ok", false)), "visual_asked", asked)
	if not bool(asked.get("ok", false)):
		return
	var state: Dictionary = await _wait_done(host)
	_visual_check(String(state.get("phase", "")) == "done", "visual_done", state)
	for i in range(60):
		await get_tree().process_frame

	var mutate_card: Dictionary = {}
	var image_card: Dictionary = {}
	for card_value in host.llm_cards():
		if typeof(card_value) != TYPE_DICTIONARY:
			continue
		var card: Dictionary = card_value
		if String(card.get("kind", "")) != "tool":
			continue
		if String(card.get("tool", "")).find("scene.mutate") >= 0:
			mutate_card = card
		if not String(card.get("image_path", "")).is_empty():
			image_card = card
	_visual_check(not mutate_card.is_empty() and String(mutate_card.get("status", "")) == "ok",
			"visual_mutate_card", mutate_card)
	_visual_check(not image_card.is_empty() and String(image_card.get("image_path", "")).ends_with("g273_scene.png"),
			"visual_image_card", image_card)

	var base := EditorInterface.get_base_control()
	var stage := base.find_child("ExecutionStage", true, false) as PanelContainer
	_visual_check(stage != null and stage.visible, "visual_stage", stage)
	if stage == null:
		return
	_visual_check(stage.get_parent() != null and String(stage.get_parent().name) == "ChatMain",
			"visual_stage_parent", stage.get_parent().name if stage.get_parent() != null else "")
	var tool_label := stage.find_child("ExecutionStageTool", true, false) as Label
	_visual_check(tool_label != null and tool_label.text.find("workspace.read") >= 0,
			"visual_stage_tool", tool_label.text if tool_label != null else "")
	var stage_columns := stage.find_child("ExecutionStageColumns", true, false) as HBoxContainer
	var stage_content := stage.find_child("ExecutionStageContent", true, false) as Control
	_visual_check(stage_columns != null and stage_content != null and not stage_columns.visible,
			"visual_stage_columns_compact",
			stage_columns.visible if stage_columns != null else "missing")
	if stage_columns != null and stage_content != null:
		stage.custom_minimum_size = Vector2(720.0, 0.0)
		for i in range(12):
			await get_tree().process_frame
		var stage_left := stage.find_child("ExecutionStageLeft", true, false) as VBoxContainer
		var stage_center := stage.find_child("ExecutionStageCenter", true, false) as VBoxContainer
		var stage_right := stage.find_child("ExecutionStageRight", true, false) as VBoxContainer
		var stage_preview := stage.find_child("ExecutionStagePreview", true, false) as Control
		_visual_check(stage_columns.visible and not stage_content.visible and
				stage_left != null and stage_center != null and stage_right != null and
				stage_columns.get_child_count() == 3 and stage_preview != null and
				stage_preview.get_parent() == stage_center,
				"visual_stage_columns_wide",
				"%s %s" % [stage.size.x, stage_preview.get_parent().name if stage_preview != null and stage_preview.get_parent() != null else ""])
		_visual_check(stage_left != null and stage_left.find_child("ExecutionStageText", true, false) != null and
				stage_right != null and stage_right.find_child("ExecutionStageHistoryRow", true, false) != null and
				stage_right.find_child("ExecutionStageTheater", true, false) != null,
				"visual_stage_columns_children", stage.size)
	var detail_label := stage.find_child("ExecutionStageDetail", true, false) as Label
	_visual_check(detail_label != null and detail_label.text.find("g273_scene.png") >= 0,
			"visual_stage_detail", detail_label.text if detail_label != null else "")
	var effects := stage.find_child("ExecutionStageEffects", true, false) as HBoxContainer
	var effect_text := ""
	if effects != null:
		for child in effects.get_children():
			for label in child.find_children("*", "Label", true, false):
				effect_text += (label as Label).text
	_visual_check(effects != null and effects.get_child_count() > 0 and effect_text.contains("+"),
			"visual_stage_effect", effect_text)
	var preview := stage.find_child("ExecutionStagePreview", true, false) as TextureButton
	_visual_check(preview != null and preview.visible, "visual_stage_preview", preview)
	var preview_size: Array = []
	if preview != null and preview.texture_normal != null:
		preview_size = [preview.texture_normal.get_width(), preview.texture_normal.get_height()]
	_visual_check(preview_size == [640, 400], "visual_stage_preview_texture", preview_size)
	var timeline := stage.find_child("ExecutionStageTimeline", true, false) as Label
	_visual_check(timeline != null and timeline.text.find("scene.mutate") >= 0,
			"visual_stage_timeline", timeline.text if timeline != null else "")
	var kind_label := stage.find_child("ExecutionStageKind", true, false) as Label
	_visual_check(kind_label != null and kind_label.text.contains("场景舞台"),
			"visual_stage_kind", kind_label.text if kind_label != null else "")
	var evidence_label := stage.find_child("ExecutionStageEvidence", true, false) as Label
	var headful := DisplayServer.get_name() != "headless"
	if headful:
		_visual_check(evidence_label != null and evidence_label.text.contains("撤销") and
				evidence_label.text.contains("改前") and evidence_label.text.contains("改后"),
				"visual_stage_evidence", evidence_label.text if evidence_label != null else "")
	else:
		_visual_check(evidence_label != null, "visual_stage_evidence", "headless")
	var compare_button := stage.find_child("ExecutionStageCompare", true, false) as Button
	if headful:
		_visual_check(evidence_label != null and evidence_label.text.contains("改前") and
				evidence_label.text.contains("改后"), "visual_stage_before_after",
				evidence_label.text if evidence_label != null else "")
		_visual_check(compare_button != null and compare_button.visible and
				compare_button.text == "看改前", "visual_stage_compare",
				compare_button.text if compare_button != null else "")
		var exported: Dictionary = host.export_execution_evidence("")
		var exported_json := String(exported.get("json", ""))
		var exported_text := FileAccess.get_file_as_string(exported_json) if FileAccess.file_exists(exported_json) else ""
		_visual_check(bool(exported.get("ok", false)) and not exported_json.is_empty() and
				FileAccess.file_exists(exported_json) and exported_text.length() > 0 and
				exported_text.find("\"history\"") >= 0 and exported_text.find("history/call-") >= 0,
				"visual_stage_export", exported)
		var exported_parsed: Variant = JSON.parse_string(exported_text)
		var exported_previews: Dictionary = {}
		if typeof(exported_parsed) == TYPE_DICTIONARY:
			exported_previews = Dictionary(exported_parsed).get("previews", {})
		_visual_check(String(exported_previews.get("call-2-before", "")) == "history/call-2-before.png",
				"visual_stage_export_history_path", exported_previews)
		if compare_button != null and compare_button.visible:
			compare_button.pressed.emit()
			for i in range(35):
				await get_tree().process_frame
			var hint := stage.find_child("ExecutionStageHint", true, false) as Label
			_visual_check(hint != null and hint.text.find("改前") >= 0 and compare_button.text == "看改后",
					"visual_stage_compare_toggle", hint.text if hint != null else "")
			compare_button.pressed.emit()
			for i in range(35):
				await get_tree().process_frame
	else:
		_visual_check(compare_button != null and not compare_button.visible, "visual_stage_compare_headless",
				compare_button.text if compare_button != null else "")

	var history := stage.find_child("ExecutionStageHistory", true, false) as OptionButton
	if headful:
		var history_data: Array = Dictionary(host.get_snapshot().get("execution", Dictionary())).get("history", [])
		_visual_check(history_data.size() >= 2, "visual_stage_history_data", history_data.size())
		if history_data.size() >= 2:
			var first_before := String(Dictionary(Dictionary(history_data[0]).get("before", Dictionary())).get("path", ""))
			var first_after := String(Dictionary(Dictionary(history_data[0]).get("after", Dictionary())).get("path", ""))
			var second_before := String(Dictionary(Dictionary(history_data[1]).get("before", Dictionary())).get("path", ""))
			_visual_check(first_before.find("baseline-before") >= 0, "visual_stage_history_baseline", first_before)
			_visual_check(not first_after.is_empty() and second_before == first_after,
					"visual_stage_history_chain", "%s -> %s" % [first_after, second_before])
		_visual_check(history != null and history.get_item_count() >= 3 and not history.disabled,
				"visual_stage_history", history.get_item_count() if history != null else -1)
		if history != null and history.get_item_count() >= 2:
			history.select(1)
			history.item_selected.emit(1)
			for i in range(35):
				await get_tree().process_frame
			var history_hint := stage.find_child("ExecutionStageHint", true, false) as Label
			_visual_check(history_hint != null and history_hint.text.find("历史") >= 0,
					"visual_stage_history_select", history_hint.text if history_hint != null else "")
			history.select(0)
			history.item_selected.emit(0)
			for i in range(35):
				await get_tree().process_frame
	else:
		_visual_check(history != null and history.disabled, "visual_stage_history",
				history.get_item_count() if history != null else -1)

	if preview != null:
		preview.pressed.emit()
		for i in range(4):
			await get_tree().process_frame
		var dialog := base.find_child("CardDetailsDialog", true, false) as Control
		_visual_check(dialog != null and dialog.visible, "visual_stage_details", image_card.get("call_id", ""))
		if dialog != null:
			dialog.hide()

	var body := stage.find_child("ExecutionStageBody", true, false) as VBoxContainer
	var toggle := stage.find_child("ExecutionStageToggle", true, false) as Button
	if toggle != null:
		toggle.pressed.emit()
		await get_tree().process_frame
		_visual_check(body != null and not body.visible, "visual_stage_collapsed", toggle.text)
		toggle.pressed.emit()
		await get_tree().process_frame
		_visual_check(body != null and body.visible, "visual_stage_expanded", toggle.text)

	var theater_button := stage.find_child("ExecutionStageTheater", true, false) as Button
	if headful:
		_visual_check(theater_button != null and theater_button.visible,
				"visual_stage_theater_button", theater_button.text if theater_button != null else "")
		if theater_button != null:
			theater_button.pressed.emit()
			for i in range(4):
				await get_tree().process_frame
			var theater := base.find_child("ExecutionTheater", true, false) as Window
			var theater_preview: TextureRect = null
			if theater != null:
				theater_preview = theater.find_child("ExecutionTheaterPreview", true, false) as TextureRect
			_visual_check(theater != null and theater.visible and theater_preview != null and
					theater_preview.visible and theater_preview.texture != null,
					"visual_stage_theater", theater_preview.texture if theater_preview != null else null)
			if theater != null:
				var theater_columns := theater.find_child("ExecutionTheaterColumns", true, false) as HBoxContainer
				var theater_left := theater.find_child("ExecutionTheaterLeft", true, false) as VBoxContainer
				var theater_center := theater.find_child("ExecutionTheaterCenter", true, false) as VBoxContainer
				var theater_right := theater.find_child("ExecutionTheaterRight", true, false) as VBoxContainer
				_visual_check(theater_columns != null and theater_columns.get_child_count() == 3 and
						theater_left != null and theater_center != null and theater_right != null,
						"visual_stage_theater_columns",
						theater_columns.get_child_count() if theater_columns != null else -1)
				_visual_check(theater_preview != null and theater_preview.get_parent() == theater_center and
						(theater_center.get_h_size_flags() & Control.SIZE_EXPAND_FILL) != 0,
						"visual_stage_theater_center",
						theater_preview.get_parent().name if theater_preview != null and theater_preview.get_parent() != null else "")
				var theater_history := theater.find_child("ExecutionTheaterHistory", true, false) as OptionButton
				var theater_hint := theater.find_child("ExecutionTheaterHint", true, false) as Label
				var theater_compare := theater.find_child("ExecutionTheaterCompare", true, false) as Button
				var live_badge := theater.find_child("ExecutionTheaterLiveBadge", true, false) as Label
				var live_toggle := theater.find_child("ExecutionTheaterLiveToggle", true, false) as Button
				_visual_check(theater_history != null and theater_history.get_item_count() >= 3 and
						live_badge != null and live_toggle != null,
						"visual_stage_history_theater_options",
						theater_history.get_item_count() if theater_history != null else -1)
				if theater_history != null and theater_history.get_item_count() >= 3:
					theater_history.select(0)
					theater_history.item_selected.emit(0)
					for i in range(40):
						await get_tree().process_frame
					_visual_check(live_badge != null and live_badge.text.find("LIVE 8fps") >= 0 and
							theater_hint != null and theater_hint.text.find("实时画面") >= 0,
							"visual_stage_theater_live", live_badge.text if live_badge != null else "")
					var theater_overlay := theater.find_child("ExecutionTheaterOverlay", true, false) as Control
					_visual_check(theater_overlay != null and theater_overlay.visible and
							theater_overlay.get_child_count() >= 1,
							"visual_stage_theater_overlay",
							theater_overlay.get_child_count() if theater_overlay != null else -1)
					if theater_overlay != null and theater_overlay.get_child_count() >= 1:
						var node_box := theater_overlay.get_child(0) as Control
						var node_label: Label = null
						if node_box != null and node_box.get_child_count() >= 1:
							node_label = node_box.get_child(0) as Label
						_visual_check(node_box != null and node_box.visible and
								node_box.size.x >= 26.0 and node_box.size.y >= 16.0 and
								node_label != null and node_label.text == "AgentStageCrate2",
								"visual_stage_theater_overlay_box",
								node_box.size if node_box != null else Vector2.ZERO)
						var crate_polygon: PackedVector2Array = PackedVector2Array()
						if node_box != null:
							crate_polygon = node_box.get_meta("polygon_points", PackedVector2Array())
						_visual_check(crate_polygon.size() >= 4,
								"visual_stage_theater_overlay_polygon", crate_polygon.size())
						var mesh_polygon_points := 0
						for child in theater_overlay.get_children():
							var candidate := child as Control
							if candidate == null or candidate.get_child_count() < 1:
								continue
							var candidate_label := candidate.get_child(0) as Label
							if candidate_label != null and candidate_label.text == "AgentMeshCrate":
								var mesh_points: PackedVector2Array = candidate.get_meta("polygon_points", PackedVector2Array())
								mesh_polygon_points = mesh_points.size()
						_visual_check(mesh_polygon_points > 10,
								"visual_stage_theater_mesh_polygon", mesh_polygon_points)
					if live_toggle != null:
						live_toggle.pressed.emit()
						for i in range(3):
							await get_tree().process_frame
						_visual_check(live_badge != null and live_badge.text == "已暂停" and
								theater_hint != null and theater_hint.text.find("只读画面") >= 0 and
								theater_preview.texture != null,
								"visual_stage_theater_live_pause",
								live_badge.text if live_badge != null else "")
						live_toggle.pressed.emit()
						for i in range(3):
							await get_tree().process_frame
						_visual_check(live_badge != null and live_badge.text.find("LIVE") >= 0 and
								theater_hint != null and theater_hint.text.find("实时画面") >= 0,
								"visual_stage_theater_live_resume",
								live_badge.text if live_badge != null else "")
					if theater_compare != null and theater_compare.visible:
						theater_compare.pressed.emit()
						for i in range(3):
							await get_tree().process_frame
						_visual_check(live_badge != null and live_badge.text == "改前" and
								theater_hint != null and theater_hint.text.find("改前") >= 0 and
								live_toggle != null and live_toggle.disabled,
								"visual_stage_theater_compare_before",
								live_badge.text if live_badge != null else "")
						theater_compare.pressed.emit()
						for i in range(3):
							await get_tree().process_frame
						_visual_check(live_badge != null and live_badge.text.find("LIVE") >= 0 and
								theater_hint != null and theater_hint.text.find("实时画面") >= 0,
								"visual_stage_theater_compare_after",
								live_badge.text if live_badge != null else "")
					else:
						_visual_check(false, "visual_stage_theater_compare_before",
								theater_compare.text if theater_compare != null else "missing")
					theater_history.select(1)
					theater_history.item_selected.emit(1)
					for i in range(35):
						await get_tree().process_frame
					_visual_check(theater_hint != null and theater_hint.text.find("历史") >= 0 and
							live_badge != null and live_badge.text == "历史" and
							live_toggle != null and live_toggle.disabled,
							"visual_stage_history_theater", theater_hint.text if theater_hint != null else "")
					theater_history.select(0)
					theater_history.item_selected.emit(0)
					for i in range(40):
						await get_tree().process_frame
					var focus_button := theater.find_child("ExecutionTheaterFocus", true, false) as Button
					_visual_check(focus_button != null and focus_button.visible,
							"visual_stage_theater_focus", focus_button)
					if focus_button != null:
						focus_button.pressed.emit()
						var selected_names: Array = []
						for selected_node in EditorInterface.get_selection().get_selected_nodes():
							selected_names.append(String(selected_node.name))
						_visual_check(selected_names.has("AgentStageCrate2") and
								theater_hint != null and theater_hint.text.find("场景树") >= 0,
								"visual_stage_theater_focus_selection", selected_names)
					else:
						_visual_check(false, "visual_stage_theater_focus_selection", "missing")
					var focus_view := theater.find_child("ExecutionTheaterFocusView", true, false) as Button
					_visual_check(focus_view != null and focus_view.visible,
							"visual_stage_theater_focus_view", focus_view)
					if focus_view != null:
						focus_view.pressed.emit()
						for i in range(4):
							await get_tree().process_frame
						var view_names: Array = []
						for selected_node in EditorInterface.get_selection().get_selected_nodes():
							view_names.append(String(selected_node.name))
						_visual_check(view_names.has("AgentStageCrate2") and
								theater_hint != null and theater_hint.text.find("定位") >= 0,
								"visual_stage_theater_focus_view_selection", view_names)
					else:
						_visual_check(false, "visual_stage_theater_focus_view_selection", "missing")
					var click_overlay := theater.find_child("ExecutionTheaterOverlay", true, false) as Control
					if click_overlay != null and click_overlay.get_child_count() >= 1:
						var click_box := click_overlay.get_child(0) as Control
						EditorInterface.get_selection().clear()
						var click := InputEventMouseButton.new()
						click.button_index = MOUSE_BUTTON_LEFT
						click.pressed = true
						click.position = click_box.size * 0.5
						click_box.gui_input.emit(click)
						for i in range(2):
							await get_tree().process_frame
						var clicked_names: Array = []
						for selected_node in EditorInterface.get_selection().get_selected_nodes():
							clicked_names.append(String(selected_node.name))
						_visual_check(clicked_names.has("AgentStageCrate2"),
								"visual_stage_theater_overlay_click", clicked_names)
						EditorInterface.get_selection().clear()
						var real_press := InputEventMouseButton.new()
						real_press.button_index = MOUSE_BUTTON_LEFT
						real_press.pressed = true
						real_press.position = click_box.get_global_rect().get_center()
						theater.push_input(real_press, true)
						var real_release := InputEventMouseButton.new()
						real_release.button_index = MOUSE_BUTTON_LEFT
						real_release.pressed = false
						real_release.position = real_press.position
						theater.push_input(real_release, true)
						for i in range(3):
							await get_tree().process_frame
						var hit_names: Array = []
						for selected_node in EditorInterface.get_selection().get_selected_nodes():
							hit_names.append(String(selected_node.name))
						_visual_check(hit_names.has("AgentStageCrate2"),
								"visual_stage_theater_real_click", hit_names)
					else:
						_visual_check(false, "visual_stage_theater_overlay_click", "missing")
				var theater_shot := _cmdline_value("--g273-theater-shot=")
				if not theater_shot.is_empty():
					for i in range(3):
						await get_tree().process_frame
					var theater_image := theater.get_texture().get_image()
					var theater_saved := (theater_image != null and not theater_image.is_empty() and
							theater_image.save_png(theater_shot) == OK)
					_visual_check(theater_saved, "visual_stage_theater_shot", theater_shot)
				theater.hide()
	else:
		_visual_check(theater_button != null, "visual_stage_theater",
				theater_button.text if theater_button != null else "")

	var shot_path := _cmdline_value("--g273-shot=")
	if not shot_path.is_empty():
		for i in range(8):
			await get_tree().process_frame
		var image := EditorInterface.get_base_control().get_viewport().get_texture().get_image()
		var saved := image != null and not image.is_empty() and image.save_png(shot_path) == OK
		_visual_check(saved, "visual_stage_shot", shot_path)
	else:
		_visual_check(true, "visual_stage_shot", "not_requested")

	if headful:
		await _run_visual_inline(host, endpoint)
		await _run_visual_2d(host, endpoint)


func _run_visual_inline(host: Object, endpoint: String) -> void:
	var created: Dictionary = host.llm_new_chat("G273 inline")
	_visual_check(bool(created.get("ok", false)), "visual_inline_chat", created)
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g273-inline-mock",
		"api_key": "test-key",
		"max_steps": 5,
		"context_tokens": 4096,
		"vision_mode": "always",
	})
	_visual_check(bool(configured.get("configured", false)), "visual_inline_configured", configured)
	var asked: Dictionary = host.llm_ask("g273-inline run", "")
	_visual_check(bool(asked.get("ok", false)), "visual_inline_asked", asked)
	if not bool(asked.get("ok", false)):
		return
	var state: Dictionary = await _wait_done(host)
	_visual_check(String(state.get("phase", "")) == "done", "visual_inline_done", state)
	for i in range(60):
		await get_tree().process_frame

	var base := EditorInterface.get_base_control()
	var stage := base.find_child("ExecutionStage", true, false) as Control
	_visual_check(stage != null and stage.visible, "visual_inline_stage", stage)
	if stage == null:
		return
	var tool_label := stage.find_child("ExecutionStageTool", true, false) as Label
	_visual_check(tool_label != null and tool_label.text.find("editor.view") >= 0,
			"visual_inline_tool", tool_label.text if tool_label != null else "")
	var preview := stage.find_child("ExecutionStagePreview", true, false) as TextureButton
	_visual_check(preview != null and preview.visible and preview.texture_normal != null,
			"visual_inline_preview", preview.texture_normal if preview != null else null)
	var overlay := stage.find_child("ExecutionStageOverlay", true, false) as Control
	_visual_check(overlay != null and overlay.visible and overlay.get_child_count() >= 1,
			"visual_inline_overlay", overlay.get_child_count() if overlay != null else -1)
	var polygon_points: PackedVector2Array = PackedVector2Array()
	if overlay != null and overlay.get_child_count() >= 1:
		var node_box := overlay.get_child(0) as Control
		if node_box != null:
			polygon_points = node_box.get_meta("polygon_points", PackedVector2Array())
	_visual_check(polygon_points.size() >= 4, "visual_inline_polygon", polygon_points.size())
	if overlay != null and overlay.get_child_count() >= 1:
		var handle_box := overlay.get_child(0) as Control
		_visual_check(handle_box != null and int(handle_box.get_meta("handle_count", 0)) >= 4,
				"visual_inline_polygon_handles",
				handle_box.get_meta("handle_count", 0) if handle_box != null else -1)
	var tracked_visual_nodes: Array = state.get("visual_node_paths", [])
	_visual_check(tracked_visual_nodes.has("/root/Main/AgentInlineCrate"),
			"visual_inline_tracked_node", tracked_visual_nodes)
	var auto_stage_seen := false
	for message_value in host.llm_history():
		if typeof(message_value) != TYPE_DICTIONARY:
			continue
		var message: Dictionary = message_value
		if String(message.get("role", "")) != "tool":
			continue
		var content := String(message.get("content", ""))
		if content.find("\"agent_stage\":true") >= 0 and content.find("\"agent_boxes\":1") >= 0 and \
				content.find("/root/Main/AgentInlineCrate") >= 0:
			auto_stage_seen = true
			break
	_visual_check(auto_stage_seen, "visual_inline_auto_stage", host.llm_history())

	# The model-facing screenshot must carry the projected boxes, while the PNG
	# on disk stays raw. Decode the returned base64 and compare it to the file.
	var agent_stage_path := "user://agent/screenshots/g273-agent-stage.png"
	var stage_shot: Dictionary = host.call_tool_ex(String(state.get("session_id", "")),
			"editor.view", {
				"action": "screenshot",
				"space": "3d",
				"view": "current",
				"save_to": agent_stage_path,
				"max_width": 640,
				"include_image": true,
				"agent_stage": true,
				"node_paths": ["/root/Main/AgentInlineCrate"],
			}, {"dry_run": false, "timeout_ms": 60000})
	var stage_data: Dictionary = stage_shot.get("data", {})
	_visual_check(bool(stage_shot.get("ok", false)), "visual_agent_stage_tool", stage_shot)
	_visual_check(int(stage_data.get("agent_boxes", 0)) >= 1, "visual_agent_stage_boxes", stage_data)
	var stage_base64 := String(stage_data.get("base64", ""))
	_visual_check(not stage_base64.is_empty(), "visual_agent_stage_base64", stage_data)
	var decorated_image := Image.new()
	var decorated_ok := false
	if not stage_base64.is_empty():
		decorated_ok = decorated_image.load_png_from_buffer(
				Marshalls.base64_to_raw(stage_base64)) == OK
	_visual_check(decorated_ok, "visual_agent_stage_decode", stage_base64.length())
	var raw_image := Image.new()
	var raw_ok := raw_image.load(ProjectSettings.globalize_path(agent_stage_path)) == OK
	_visual_check(raw_ok, "visual_agent_stage_raw", agent_stage_path)
	var changed_pixels := 0
	if decorated_ok and raw_ok and decorated_image.get_size() == raw_image.get_size():
		for y in range(0, decorated_image.get_height(), 4):
			for x in range(0, decorated_image.get_width(), 4):
				if decorated_image.get_pixel(x, y) != raw_image.get_pixel(x, y):
					changed_pixels += 1
	_visual_check(changed_pixels > 5, "visual_agent_stage_pixels", changed_pixels)

	# A plain Node3D pivot whose drawable lives on a child must produce the union
	# box, not the tiny fallback marker. The normalized rect is returned for
	# diagnostics so the probe can distinguish the two without reading pixels.
	var pivot_path := "user://agent/screenshots/g273-agent-pivot.png"
	var pivot_shot: Dictionary = host.call_tool_ex(String(state.get("session_id", "")),
			"editor.view", {
				"action": "screenshot",
				"space": "3d",
				"view": "current",
				"save_to": pivot_path,
				"max_width": 640,
				"include_image": true,
				"agent_stage": true,
				"node_paths": ["/root/Main/AgentPivot"],
			}, {"dry_run": false, "timeout_ms": 60000})
	var pivot_data: Dictionary = pivot_shot.get("data", {})
	var pivot_rect := Rect2()
	for info_value in pivot_data.get("agent_box_rects", []):
		if typeof(info_value) == TYPE_DICTIONARY and String(info_value.get("path", "")).ends_with("AgentPivot"):
			pivot_rect = info_value.get("rect", Rect2())
	_visual_check(bool(pivot_shot.get("ok", false)) and int(pivot_data.get("agent_boxes", 0)) >= 1 and
			pivot_rect.size.x > 0.05 and pivot_rect.size.y > 0.04,
			"visual_agent_pivot_box", pivot_data)

	var agent_stage_shot := _cmdline_value("--g273-agent-stage-shot=")
	if decorated_ok and not agent_stage_shot.is_empty():
		_visual_check(decorated_image.save_png(agent_stage_shot) == OK,
				"visual_agent_stage_shot", agent_stage_shot)
	var inline_shot := _cmdline_value("--g273-inline-shot=")
	if not inline_shot.is_empty():
		for i in range(8):
			await get_tree().process_frame
		var image := base.get_viewport().get_texture().get_image()
		var saved := image != null and not image.is_empty() and image.save_png(inline_shot) == OK
		_visual_check(saved, "visual_inline_shot", inline_shot)


func _run_visual_2d(host: Object, endpoint: String) -> void:
	EditorInterface.set_main_screen_editor("2D")
	var created: Dictionary = host.llm_new_chat("G274 2D")
	_visual_check(bool(created.get("ok", false)), "visual_2d_chat", created)
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g274-mock",
		"api_key": "test-key",
		"max_steps": 4,
		"context_tokens": 4096,
	})
	_visual_check(bool(configured.get("configured", false)), "visual_2d_configured", configured)
	for i in range(4):
		await get_tree().process_frame
	var asked: Dictionary = host.llm_ask("g274-visual-2d run", "")
	_visual_check(bool(asked.get("ok", false)), "visual_2d_asked", asked)
	if not bool(asked.get("ok", false)):
		return
	var state: Dictionary = await _wait_done(host)
	_visual_check(String(state.get("phase", "")) == "done", "visual_2d_done", state)
	for i in range(60):
		await get_tree().process_frame

	var base_control := EditorInterface.get_base_control()
	var stage := base_control.find_child("ExecutionStage", true, false) as Control
	_visual_check(stage != null and stage.visible, "visual_2d_stage", stage)
	if stage == null:
		return
	var theater_button := stage.find_child("ExecutionStageTheater", true, false) as Button
	if theater_button != null:
		theater_button.pressed.emit()
	for i in range(4):
		await get_tree().process_frame

	var theater := base_control.find_child("ExecutionTheater", true, false) as Window
	var preview: TextureRect = null
	var overlay: Control = null
	if theater != null:
		preview = theater.find_child("ExecutionTheaterPreview", true, false) as TextureRect
		overlay = theater.find_child("ExecutionTheaterOverlay", true, false) as Control
	_visual_check(theater != null and theater.visible and preview != null and preview.texture != null,
			"visual_2d_theater", preview.texture if preview != null else null)

	for i in range(50):
		await get_tree().process_frame
		if overlay != null and overlay.visible and overlay.get_child_count() >= 1:
			break
	var node_box: Control = null
	var node_label: Label = null
	if overlay != null and overlay.get_child_count() >= 1:
		node_box = overlay.get_child(0) as Control
		if node_box != null and node_box.get_child_count() >= 1:
			node_label = node_box.get_child(0) as Label
	_visual_check(overlay != null and overlay.visible and overlay.get_child_count() >= 1,
			"visual_2d_overlay", overlay.get_child_count() if overlay != null else -1)
	_visual_check(node_box != null and node_box.visible and node_box.size.x >= 26.0 and
			node_box.size.y >= 16.0 and node_label != null and node_label.text == "AgentStage2D",
			"visual_2d_overlay_box",
			"%s %s" % [node_box.size if node_box != null else Vector2.ZERO,
					node_label.text if node_label != null else "<null>"])
	var polygon_points: PackedVector2Array = PackedVector2Array()
	if node_box != null:
		polygon_points = node_box.get_meta("polygon_points", PackedVector2Array())
	_visual_check(polygon_points.size() == 4, "visual_2d_polygon_points", polygon_points.size())
	_visual_check(int(node_box.get_meta("handle_count", 0)) == polygon_points.size(),
			"visual_2d_polygon_handles", node_box.get_meta("handle_count", 0))
	if polygon_points.size() == 4:
		var top_edge := polygon_points[1] - polygon_points[0]
		var left_edge := polygon_points[3] - polygon_points[0]
		_visual_check(abs(top_edge.y) > 2.0 and abs(left_edge.x) > 2.0,
				"visual_2d_polygon_rotated",
				"%s %s" % [top_edge, left_edge])
	var custom_polygon_points := 0
	if overlay != null:
		for child in overlay.get_children():
			var candidate := child as Control
			if candidate == null:
				continue
			var candidate_points: PackedVector2Array = candidate.get_meta("polygon_points", PackedVector2Array())
			if candidate_points.size() > custom_polygon_points:
				custom_polygon_points = candidate_points.size()
	_visual_check(custom_polygon_points >= 5, "visual_2d_custom_polygon", custom_polygon_points)

	var focus_button := theater.find_child("ExecutionTheaterFocus", true, false) as Button
	var theater_hint := theater.find_child("ExecutionTheaterHint", true, false) as Label
	_visual_check(focus_button != null and focus_button.visible, "visual_2d_theater_focus", focus_button)
	if focus_button != null:
		focus_button.pressed.emit()
		var selected_names: Array = []
		for selected_node in EditorInterface.get_selection().get_selected_nodes():
			selected_names.append(String(selected_node.name))
		_visual_check(selected_names.has("AgentStage2D") and
				theater_hint != null and theater_hint.text.find("场景树") >= 0,
				"visual_2d_theater_focus_selection", selected_names)
	else:
		_visual_check(false, "visual_2d_theater_focus_selection", "missing")
	var focus_view := theater.find_child("ExecutionTheaterFocusView", true, false) as Button
	_visual_check(focus_view != null and focus_view.visible, "visual_2d_theater_focus_view", focus_view)
	if focus_view != null:
		focus_view.pressed.emit()
		for i in range(4):
			await get_tree().process_frame
		var view_names: Array = []
		for selected_node in EditorInterface.get_selection().get_selected_nodes():
			view_names.append(String(selected_node.name))
		_visual_check(view_names.has("AgentStage2D") and
				theater_hint != null and theater_hint.text.find("定位") >= 0,
				"visual_2d_theater_focus_view_selection", view_names)
	else:
		_visual_check(false, "visual_2d_theater_focus_view_selection", "missing")
	if node_box != null:
		EditorInterface.get_selection().clear()
		var click := InputEventMouseButton.new()
		click.button_index = MOUSE_BUTTON_LEFT
		click.pressed = true
		click.position = node_box.size * 0.5
		node_box.gui_input.emit(click)
		for i in range(2):
			await get_tree().process_frame
		var clicked_names: Array = []
		for selected_node in EditorInterface.get_selection().get_selected_nodes():
			clicked_names.append(String(selected_node.name))
		_visual_check(clicked_names.has("AgentStage2D"), "visual_2d_theater_overlay_click", clicked_names)
		if polygon_points.size() == 4:
			EditorInterface.get_selection().clear()
			var corner_click := InputEventMouseButton.new()
			corner_click.button_index = MOUSE_BUTTON_LEFT
			corner_click.pressed = true
			corner_click.position = Vector2(2.0, 2.0)
			node_box.gui_input.emit(corner_click)
			for i in range(2):
				await get_tree().process_frame
			var corner_names: Array = []
			for selected_node in EditorInterface.get_selection().get_selected_nodes():
				corner_names.append(String(selected_node.name))
			_visual_check(not corner_names.has("AgentStage2D"),
					"visual_2d_polygon_reject_corner", corner_names)
			var polygon_center := Vector2.ZERO
			for point in polygon_points:
				polygon_center += point
			polygon_center /= float(polygon_points.size())
			var center_click := InputEventMouseButton.new()
			center_click.button_index = MOUSE_BUTTON_LEFT
			center_click.pressed = true
			center_click.position = polygon_center
			node_box.gui_input.emit(center_click)
			for i in range(2):
				await get_tree().process_frame
			var center_names: Array = []
			for selected_node in EditorInterface.get_selection().get_selected_nodes():
				center_names.append(String(selected_node.name))
			_visual_check(center_names.has("AgentStage2D"),
					"visual_2d_polygon_accept_center", center_names)
		EditorInterface.get_selection().clear()
		var real_press := InputEventMouseButton.new()
		real_press.button_index = MOUSE_BUTTON_LEFT
		real_press.pressed = true
		real_press.position = node_box.get_global_rect().get_center()
		theater.push_input(real_press, true)
		var real_release := InputEventMouseButton.new()
		real_release.button_index = MOUSE_BUTTON_LEFT
		real_release.pressed = false
		real_release.position = real_press.position
		theater.push_input(real_release, true)
		for i in range(3):
			await get_tree().process_frame
		var hit_names: Array = []
		for selected_node in EditorInterface.get_selection().get_selected_nodes():
			hit_names.append(String(selected_node.name))
		_visual_check(hit_names.has("AgentStage2D"),
				"visual_2d_theater_real_click", hit_names)
	else:
		_visual_check(false, "visual_2d_theater_overlay_click", "missing")

	var shot_path := _cmdline_value("--g274-2d-shot=")
	if not shot_path.is_empty() and theater != null:
		for i in range(3):
			await get_tree().process_frame
		var image := theater.get_texture().get_image()
		var saved := image != null and not image.is_empty() and image.save_png(shot_path) == OK
		_visual_check(saved, "visual_2d_shot", shot_path)
	else:
		_visual_check(true, "visual_2d_shot", "not_requested")
	var pivot_path := "user://agent/screenshots/g273-agent-2dpivot.png"
	var pivot_shot: Dictionary = host.call_tool_ex(String(state.get("session_id", "")),
			"editor.view", {
				"action": "screenshot",
				"space": "2d",
				"view": "current",
				"save_to": pivot_path,
				"max_width": 640,
				"include_image": true,
				"agent_stage": true,
				"node_paths": ["/root/Main2D/Agent2DPivot"],
			}, {"dry_run": false, "timeout_ms": 60000})
	var pivot_data: Dictionary = pivot_shot.get("data", {})
	var pivot_rect := Rect2()
	for info_value in pivot_data.get("agent_box_rects", []):
		if typeof(info_value) == TYPE_DICTIONARY and String(info_value.get("path", "")).ends_with("Agent2DPivot"):
			pivot_rect = info_value.get("rect", Rect2())
	_visual_check(bool(pivot_shot.get("ok", false)) and int(pivot_data.get("agent_boxes", 0)) >= 1 and
			pivot_rect.size.x > 0.08 and pivot_rect.size.y > 0.08,
			"visual_2d_pivot_box", pivot_data)

	# CollisionShape2D must project the real shape outline, not just its AABB.
	# Circle / capsule / segment / convex / concave each have distinct points.
	var edited_root := EditorInterface.get_edited_scene_root()
	var tile_layer := TileMapLayer.new()
	tile_layer.name = "AgentTiles"
	tile_layer.position = Vector2(40, 80)
	var tile_set := TileSet.new()
	tile_set.tile_size = Vector2i(64, 40)
	var atlas := TileSetAtlasSource.new()
	atlas.texture = load("res://g130_shot.png")
	atlas.texture_region_size = Vector2i(64, 40)
	atlas.create_tile(Vector2i(0, 0))
	tile_set.add_source(atlas, 0)
	tile_layer.tile_set = tile_set
	for cell in [Vector2i(0, 0), Vector2i(1, 0), Vector2i(2, 0), Vector2i(0, 1), Vector2i(1, 1)]:
		tile_layer.set_cell(cell, 0, Vector2i(0, 0))
	if edited_root != null:
		edited_root.add_child(tile_layer)
	_visual_check(tile_layer.get_used_rect() == Rect2i(0, 0, 3, 2),
			"visual_2d_tilemap_used_rect", tile_layer.get_used_rect())
	var shape_path := "user://agent/screenshots/g275-agent-shapes.png"
	var shape_shot: Dictionary = host.call_tool_ex(String(state.get("session_id", "")),
			"editor.view", {
				"action": "screenshot",
				"space": "2d",
				"view": "current",
				"save_to": shape_path,
				"max_width": 640,
				"include_image": true,
				"agent_stage": true,
				"node_paths": [
					"/root/Main2D/AgentPolygon",
					"/root/Main2D/Agent2DPivot",
					"/root/Main2D/Agent2DPivot/Agent2DPivotPolygon",
					"/root/Main2D/AgentCircle",
					"/root/Main2D/AgentCapsule",
					"/root/Main2D/AgentSegment",
					"/root/Main2D/AgentConvex",
					"/root/Main2D/AgentConcave",
					"/root/Main2D/AgentTiles",
				],
			}, {"dry_run": false, "timeout_ms": 60000})
	var shape_data: Dictionary = shape_shot.get("data", {})
	var shape_points := {}
	var tile_rect := Rect2()
	for info_value in shape_data.get("agent_box_rects", []):
		if typeof(info_value) == TYPE_DICTIONARY:
			var box_name := String(info_value.get("path", "")).get_file()
			shape_points[box_name] = int(info_value.get("points", 0))
			if box_name == "AgentTiles":
				tile_rect = info_value.get("rect", Rect2())
	_visual_check(bool(shape_shot.get("ok", false)) and int(shape_data.get("agent_boxes", 0)) == 9 and
			int(shape_points.get("AgentPolygon", 0)) >= 5 and
			int(shape_points.get("Agent2DPivot", 0)) >= 4 and
			int(shape_points.get("Agent2DPivotPolygon", 0)) >= 4 and
			int(shape_points.get("AgentCircle", 0)) >= 12 and
			int(shape_points.get("AgentCapsule", 0)) >= 12 and
			int(shape_points.get("AgentSegment", 0)) >= 4 and
			int(shape_points.get("AgentConvex", 0)) >= 4 and
			int(shape_points.get("AgentConcave", 0)) >= 4 and
			int(shape_points.get("AgentTiles", 0)) >= 4 and
			tile_rect.size.x > 0.10 and tile_rect.size.y > 0.03,
			"visual_2d_shape_outlines", shape_data)
	if theater != null:
		theater.hide()


func _find_tool_card(host: Object, call_id: String) -> Dictionary:
	for card_value in host.llm_cards():
		if typeof(card_value) != TYPE_DICTIONARY:
			continue
		var card: Dictionary = card_value
		if String(card.get("kind", "")) == "tool" and String(card.get("call_id", "")) == call_id:
			return card
	return {}


func _wait_tool_retry(host: Object, expected_calls: int, limit: int = 1200) -> Dictionary:
	var state: Dictionary = {}
	for i in range(limit):
		await get_tree().process_frame
		state = host.llm_state()
		if int(state.get("tool_call_count", 0)) >= expected_calls and String(state.get("phase", "")) == "done":
			return state
	return state


func _run_tool_retry(host: Object, endpoint: String) -> void:
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g132-mock",
		"api_key": "test-key",
		"max_steps": 6,
		"context_tokens": 4096,
	})
	_tool_retry_check(bool(configured.get("configured", false)), "configured", configured)

	# Native Workbench button: fail once, create the missing file, retry.
	var asked: Dictionary = host.llm_ask("g132-tool-retry-button run", "")
	_tool_retry_check(bool(asked.get("ok", false)), "button_asked", asked)
	var state: Dictionary = await _wait_done(host)
	_tool_retry_check(String(state.get("phase", "")) == "done", "button_failed_done", state)
	var failed_card := _find_tool_card(host, "call_retry_button")
	_tool_retry_check(String(failed_card.get("status", "")) == "failed", "button_card_failed", failed_card)
	_tool_retry_check(bool(failed_card.get("retryable", false)), "button_card_retryable", failed_card)

	var base := EditorInterface.get_base_control()
	var retry_button: Button = null
	for i in range(120):
		await get_tree().process_frame
		for candidate in base.find_children("CardToolRetry", "Button", true, false):
			if String(candidate.get_meta("call_id", "")) == "call_retry_button":
				retry_button = candidate
				break
		if retry_button != null:
			break
	_tool_retry_check(retry_button != null, "button_present")
	if retry_button == null:
		return

	var file := FileAccess.open("res://g132-button.txt", FileAccess.WRITE)
	if file != null:
		file.store_string("retry-ok")
		file.close()
	retry_button.pressed.emit()
	state = await _wait_tool_retry(host, 2)
	_tool_retry_check(String(state.get("phase", "")) == "done", "button_retry_done", state)
	_tool_retry_check(int(state.get("tool_call_count", 0)) == 2, "button_tool_count", state)
	_tool_retry_check(String(state.get("assistant_text", "")).find("G132_RETRY_OK") >= 0, "button_retry_text", state)
	var retried_card := _find_tool_card(host, "call_retry_button")
	_tool_retry_check(String(retried_card.get("status", "")) == "ok", "button_card_ok", retried_card)
	var result_count := 0
	for message_value in host.llm_history():
		if typeof(message_value) != TYPE_DICTIONARY:
			continue
		var message: Dictionary = message_value
		if String(message.get("role", "")) == "tool" and String(message.get("tool_call_id", "")) == "call_retry_button":
			result_count += 1
	_tool_retry_check(result_count == 1, "button_single_result", result_count)

	# External ui_command retry with the same backend.
	host.llm_reset()
	asked = host.llm_ask("g132-tool-retry-ui run", "")
	_tool_retry_check(bool(asked.get("ok", false)), "ui_asked", asked)
	state = await _wait_done(host)
	_tool_retry_check(String(state.get("phase", "")) == "done", "ui_failed_done", state)
	var ui_failed := _find_tool_card(host, "call_retry_ui")
	_tool_retry_check(bool(ui_failed.get("retryable", false)), "ui_card_retryable", ui_failed)
	file = FileAccess.open("res://g132-ui.txt", FileAccess.WRITE)
	if file != null:
		file.store_string("retry-ok")
		file.close()
	var command: Dictionary = host.ui_command({"action": "retry", "call_id": "call_retry_ui"})
	_tool_retry_check(bool(command.get("ok", false)), "ui_command_ok", command)
	state = await _wait_tool_retry(host, 2)
	_tool_retry_check(String(state.get("phase", "")) == "done", "ui_retry_done", state)
	_tool_retry_check(int(state.get("tool_call_count", 0)) == 2, "ui_tool_count", state)
	_tool_retry_check(String(state.get("assistant_text", "")).find("G132_RETRY_OK") >= 0, "ui_retry_text", state)
	var ui_ok := _find_tool_card(host, "call_retry_ui")
	_tool_retry_check(String(ui_ok.get("status", "")) == "ok", "ui_card_ok", ui_ok)

	# Edit the failed call's arguments in the details dialog, then retry.
	host.llm_reset()
	asked = host.llm_ask("g132-tool-retry-edit run", "")
	_tool_retry_check(bool(asked.get("ok", false)), "edit_asked", asked)
	state = await _wait_done(host)
	_tool_retry_check(String(state.get("phase", "")) == "done", "edit_failed_done", state)
	var edit_failed := _find_tool_card(host, "call_retry_edit")
	_tool_retry_check(bool(edit_failed.get("retryable", false)), "edit_card_retryable", edit_failed)
	var edit_failed_args: Dictionary = edit_failed.get("args", Dictionary())
	_tool_retry_check(String(edit_failed_args.get("path", "")).ends_with("g132-edit-missing.txt"), "edit_card_args", edit_failed)

	var details_button: Button = null
	for i in range(120):
		await get_tree().process_frame
		for candidate in base.find_children("CardDetails*", "Button", true, false):
			if String(candidate.get_meta("call_id", "")) == "call_retry_edit":
				details_button = candidate
				break
		if details_button != null:
			break
	_tool_retry_check(details_button != null, "edit_details_present")
	if details_button == null:
		return
	details_button.pressed.emit()
	await get_tree().process_frame
	var edit_button := base.find_child("CardRetryEdit", true, false) as Button
	_tool_retry_check(edit_button != null and edit_button.visible, "edit_button_present")
	if edit_button == null:
		return
	edit_button.pressed.emit()
	await get_tree().process_frame
	var args_edit := base.find_child("ToolRetryArgs", true, false) as TextEdit
	var submit_button := base.find_child("ToolRetrySubmit", true, false) as Button
	_tool_retry_check(args_edit != null and submit_button != null, "edit_dialog_controls")
	if args_edit == null or submit_button == null:
		return
	_tool_retry_check(args_edit.get_text().find("g132-edit-missing.txt") >= 0, "edit_prefilled", args_edit.get_text())
	var retry_status_label := base.find_child("ToolRetryStatus", true, false) as Label
	args_edit.set_text("{")
	submit_button.pressed.emit()
	await get_tree().process_frame
	_tool_retry_check(retry_status_label != null and retry_status_label.get_text().find("JSON") >= 0, "edit_invalid_json", retry_status_label)
	_tool_retry_check(int(host.llm_state().get("tool_call_count", 0)) == 1, "edit_invalid_kept", host.llm_state())
	args_edit.set_text(JSON.stringify({"path": "res://main.gd"}))
	submit_button.pressed.emit()
	state = await _wait_tool_retry(host, 2)
	_tool_retry_check(String(state.get("phase", "")) == "done", "edit_retry_done", state)
	_tool_retry_check(int(state.get("tool_call_count", 0)) == 2, "edit_tool_count", state)
	_tool_retry_check(String(state.get("assistant_text", "")).find("G132_EDIT_OK") >= 0, "edit_retry_text", state)
	var edit_ok := _find_tool_card(host, "call_retry_edit")
	_tool_retry_check(String(edit_ok.get("status", "")) == "ok", "edit_card_ok", edit_ok)
	var edit_ok_args: Dictionary = edit_ok.get("args", Dictionary())
	_tool_retry_check(String(edit_ok_args.get("path", "")) == "res://main.gd", "edit_card_args_updated", edit_ok)
	var edit_assistant_args := ""
	for message_value in host.llm_history():
		if typeof(message_value) != TYPE_DICTIONARY:
			continue
		var message: Dictionary = message_value
		if String(message.get("role", "")) != "assistant":
			continue
		for call_value in message.get("tool_calls", []):
			if typeof(call_value) != TYPE_DICTIONARY:
				continue
			var call_entry: Dictionary = call_value
			if String(call_entry.get("id", "")) == "call_retry_edit":
				var call_function: Dictionary = call_entry.get("function", Dictionary())
				edit_assistant_args = String(call_function.get("arguments", ""))
	_tool_retry_check(edit_assistant_args.find("res://main.gd") >= 0, "edit_history_args", edit_assistant_args)
	var edit_result_count := 0
	for message_value in host.llm_history():
		if typeof(message_value) != TYPE_DICTIONARY:
			continue
		var message: Dictionary = message_value
		if String(message.get("role", "")) == "tool" and String(message.get("tool_call_id", "")) == "call_retry_edit":
			edit_result_count += 1
	_tool_retry_check(edit_result_count == 1, "edit_single_result", edit_result_count)

	# External ui_command retry with edited args.
	host.llm_reset()
	asked = host.llm_ask("g132-tool-retry-edit-ui run", "")
	_tool_retry_check(bool(asked.get("ok", false)), "edit_ui_asked", asked)
	state = await _wait_done(host)
	_tool_retry_check(String(state.get("phase", "")) == "done", "edit_ui_failed_done", state)
	var edit_ui_failed := _find_tool_card(host, "call_retry_edit_ui")
	_tool_retry_check(bool(edit_ui_failed.get("retryable", false)), "edit_ui_card_retryable", edit_ui_failed)
	var edit_ui_command: Dictionary = host.ui_command({
		"action": "retry",
		"call_id": "call_retry_edit_ui",
		"args": {"path": "res://project.godot"},
	})
	_tool_retry_check(bool(edit_ui_command.get("ok", false)), "edit_ui_command_ok", edit_ui_command)
	_tool_retry_check(bool(edit_ui_command.get("args_edited", false)), "edit_ui_args_edited", edit_ui_command)
	state = await _wait_tool_retry(host, 2)
	_tool_retry_check(String(state.get("phase", "")) == "done", "edit_ui_retry_done", state)
	_tool_retry_check(int(state.get("tool_call_count", 0)) == 2, "edit_ui_tool_count", state)
	_tool_retry_check(String(state.get("assistant_text", "")).find("G132_EDIT_UI_OK") >= 0, "edit_ui_retry_text", state)
	var edit_ui_ok := _find_tool_card(host, "call_retry_edit_ui")
	_tool_retry_check(String(edit_ui_ok.get("status", "")) == "ok", "edit_ui_card_ok", edit_ui_ok)
	var edit_ui_args: Dictionary = edit_ui_ok.get("args", Dictionary())
	_tool_retry_check(String(edit_ui_args.get("path", "")) == "res://project.godot", "edit_ui_card_args", edit_ui_ok)

	var missing: Dictionary = host.llm_retry_tool("call_missing")
	_tool_retry_check(not bool(missing.get("ok", true)), "missing_not_found", missing)
	_tool_retry_check(String(missing.get("code", "")) == "not_found", "missing_code", missing)

	# Background chat: retry by chat_id without switching the active chat.
	var bg_chat: Dictionary = host.llm_new_chat("G132 background")
	_tool_retry_check(bool(bg_chat.get("ok", false)), "bg_new_chat", bg_chat)
	var bg_chat_id := String(bg_chat.get("chat_id", ""))
	asked = host.llm_ask("g132-tool-retry-bg run", "")
	_tool_retry_check(bool(asked.get("ok", false)), "bg_asked", asked)
	state = await _wait_done(host)
	_tool_retry_check(String(state.get("phase", "")) == "done", "bg_failed_done", state)
	var bg_failed := _find_tool_card(host, "call_retry_bg")
	_tool_retry_check(bool(bg_failed.get("retryable", false)), "bg_card_retryable", bg_failed)
	file = FileAccess.open("res://g132-bg.txt", FileAccess.WRITE)
	if file != null:
		file.store_string("retry-ok")
		file.close()

	var active_chat: Dictionary = host.llm_new_chat("G132 active")
	_tool_retry_check(bool(active_chat.get("ok", false)), "bg_active_chat", active_chat)
	var active_id := String(active_chat.get("chat_id", ""))
	var bg_command: Dictionary = host.ui_command({
		"action": "retry",
		"chat_id": bg_chat_id,
		"call_id": "call_retry_bg",
	})
	_tool_retry_check(bool(bg_command.get("ok", false)), "bg_command_ok", bg_command)
	_tool_retry_check(String(bg_command.get("chat_id", "")) == bg_chat_id, "bg_command_chat", bg_command)
	_tool_retry_check(String(host.llm_state().get("chat_id", "")) == active_id, "bg_active_unchanged", host.llm_state())
	var bg_state: Dictionary = {}
	for i in range(1200):
		await get_tree().process_frame
		bg_state = host.llm_state_chat(bg_chat_id)
		if int(bg_state.get("tool_call_count", 0)) >= 2 and String(bg_state.get("phase", "")) == "done":
			break
	_tool_retry_check(String(bg_state.get("phase", "")) == "done", "bg_retry_done", bg_state)
	_tool_retry_check(int(bg_state.get("tool_call_count", 0)) == 2, "bg_tool_count", bg_state)
	_tool_retry_check(String(bg_state.get("assistant_text", "")).find("G132_RETRY_OK") >= 0, "bg_retry_text", bg_state)
	var bg_history_count := 0
	for message_value in host.llm_history():
		if typeof(message_value) != TYPE_DICTIONARY:
			continue
		var message: Dictionary = message_value
		if String(message.get("role", "")) == "tool" and String(message.get("tool_call_id", "")) == "call_retry_bg":
			bg_history_count += 1
	_tool_retry_check(bg_history_count == 0, "bg_active_history_clean", bg_history_count)
	var unknown_chat: Dictionary = host.llm_retry_tool_chat("chat_missing", "call_missing")
	_tool_retry_check(not bool(unknown_chat.get("ok", true)), "bg_unknown_chat", unknown_chat)
	_tool_retry_check(String(unknown_chat.get("code", "")) == "precondition_failed", "bg_unknown_code", unknown_chat)


func _run_resources(host: Object, endpoint: String) -> void:
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g133-mock",
		"api_key": "test-key",
		"max_steps": 6,
		"context_tokens": 4096,
	})
	_resource_check(bool(configured.get("configured", false)), "configured", configured)
	var asked: Dictionary = host.llm_ask("g133-resources run", "")
	_resource_check(bool(asked.get("ok", false)), "asked", asked)
	var state: Dictionary = await _wait_done(host)
	_resource_check(String(state.get("phase", "")) == "done", "done", state)

	var resources: Array = host.llm_resources()
	print("G133_RESOURCES=", JSON.stringify(resources))
	_resource_check(resources.size() == 6, "resource_count", resources)
	var scene_path := ""
	var script_path := ""
	var image_path := ""
	var result_path := ""
	var plugin_path := ""
	var large_path := ""
	var script_count := 0
	var plugin_count := 0
	for value in resources:
		if typeof(value) != TYPE_DICTIONARY:
			continue
		var item: Dictionary = value
		var path := String(item.get("path", ""))
		if path.ends_with("main.tscn"):
			scene_path = path
			_resource_check(String(item.get("kind", "")) == "scene", "scene_kind", item)
		if path.ends_with("main.gd"):
			script_path = path
			script_count = int(item.get("count", 0))
			_resource_check(String(item.get("kind", "")) == "script", "script_kind", item)
		if path.ends_with("g130_shot.png"):
			image_path = path
			_resource_check(String(item.get("kind", "")) == "image", "image_kind", item)
		if path.ends_with("project.godot"):
			result_path = path
			_resource_check(String(item.get("tool", "")) == "workspace.read", "resource_result_tool", item)
			_resource_check(String(item.get("kind", "")) == "file", "resource_result_kind", item)
		if path.ends_with("g126_probe/plugin.gd"):
			plugin_path = path
			plugin_count = int(item.get("count", 0))
		if path.ends_with("g140_large.png"):
			large_path = path
	_resource_check(not scene_path.is_empty() and not script_path.is_empty() and not image_path.is_empty(),
			"resource_paths", resources)
	_resource_check(not result_path.is_empty(), "resource_result_path", resources)
	_resource_check(not large_path.is_empty(), "resource_large_fixture", resources)
	_resource_check(not plugin_path.is_empty() and plugin_count == 1, "resource_dedupe", resources)
	_resource_check(script_count == 2, "resource_result_touch", resources)
	var state_resources: Array = state.get("resources", [])
	_resource_check(state_resources.size() == 6, "state_resources", state)
	var ui: Dictionary = host.ui_state()
	var ui_llm: Dictionary = ui.get("llm", Dictionary())
	var ui_resources: Array = ui_llm.get("resources", [])
	_resource_check(ui_resources.size() == 6, "ui_state_resources", ui_llm)

	var root_control := EditorInterface.get_base_control()
	var resource_list := root_control.find_child("ResourcesList", true, false) as ItemList
	var resource_status := root_control.find_child("ResourcesStatus", true, false) as Label
	_resource_check(resource_list != null and resource_status != null, "resource_controls")
	if resource_list == null or resource_status == null:
		return
	for i in range(120):
		await get_tree().process_frame
		if resource_list.get_item_count() == 6:
			break
	_resource_check(resource_list.get_item_count() == 6, "resource_list_count", resource_list.get_item_count())
	_resource_check(resource_status.get_text().find("6 个文件") >= 0, "resource_status", resource_status.get_text())

	var scene_index := -1
	for i in range(resources.size()):
		var entry: Dictionary = resources[i]
		if String(entry.get("path", "")) == scene_path:
			scene_index = i
			break
	if scene_index >= 0:
		resource_list.select(scene_index)
		resource_list.item_activated.emit(scene_index)
		await get_tree().process_frame
		_resource_check(resource_status.get_text().find(scene_path) >= 0, "resource_open", resource_status.get_text())

	var chat_id := String(state.get("chat_id", ""))
	var created: Dictionary = host.llm_new_chat("G133 empty")
	_resource_check(bool(created.get("ok", false)), "new_chat", created)
	for i in range(120):
		await get_tree().process_frame
		if host.llm_resources().is_empty() and resource_list.get_item_count() == 0:
			break
	_resource_check(host.llm_resources().is_empty(), "new_chat_empty", host.llm_resources())
	_resource_check(resource_list.get_item_count() == 0, "new_chat_list_empty", resource_list.get_item_count())

	var selected: Dictionary = host.llm_select_chat(chat_id)
	_resource_check(bool(selected.get("ok", false)), "select_back", selected)
	for i in range(120):
		await get_tree().process_frame
		if host.llm_resources().size() == 6 and resource_list.get_item_count() == 6:
			break
	_resource_check(host.llm_resources().size() == 6, "restored_resources", host.llm_resources())
	_resource_check(resource_list.get_item_count() == 6, "restored_list", resource_list.get_item_count())


func _run_visual_reload(host) -> void:
	var chat_id := _cmdline_value("--g126-chat=")
	_check(not chat_id.is_empty(), "visual_reload_chat", chat_id)
	if chat_id.is_empty():
		return
	var index_path := String(host.visual_chat_dir(chat_id)).path_join("execution.json")
	_check(FileAccess.file_exists(index_path), "visual_reload_index", index_path)
	var first_shot := String(host.visual_chat_dir("chat_1")).path_join("call-3-after.png")
	_check(FileAccess.file_exists(first_shot), "visual_reload_shot", first_shot)
	var selected: Dictionary = host.llm_select_chat(chat_id)
	_check(bool(selected.get("ok", false)), "visual_reload_select", selected)
	for i in range(40):
		await get_tree().process_frame
	var exported: Dictionary = host.export_execution_evidence(chat_id)
	_check(bool(exported.get("ok", false)), "visual_reload_export", exported)
	var json_path := String(exported.get("json", ""))
	var text := FileAccess.get_file_as_string(json_path)
	var parsed = JSON.parse_string(text)
	var payload: Dictionary = parsed if parsed is Dictionary else {}
	var execution: Dictionary = payload.get("execution", Dictionary())
	var history: Array = execution.get("history", Array())
	var stage: Dictionary = payload.get("stage", Dictionary())
	var stage_history: Array = stage.get("history", Array())
	_check(history.size() > 0, "visual_reload_history", history.size())
	_check(stage_history.size() > 0, "visual_reload_stage_history", stage_history.size())
	_check(not String(execution.get("after_call_id", "")).is_empty(),
			"visual_reload_state", execution.get("after_call_id", ""))
	_check(String(execution.get("tool", "")) == "scene.mutate",
			"visual_reload_tool", execution.get("tool", ""))


func _run() -> void:
	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return

	var mode := _cmdline_value("--g126-mode=")
	var endpoint := _cmdline_value("--g126-endpoint=")
	_check(mode == "repair" or mode == "budget" or mode == "retry" or mode == "settings" or mode == "context" or mode == "image" or mode == "image_budget" or mode == "tool_retry" or mode == "resources" or mode == "preview_cache" or mode == "review_diff" or mode == "tool_group" or mode == "batch" or mode == "visual" or mode == "visual_reload", "mode", mode)
	_check(endpoint != "", "endpoint", endpoint)

	if mode == "visual_reload":
		await _run_visual_reload(host)
		_finish(0 if failures.is_empty() else 1)
		return

	if mode == "settings":
		await _run_settings(host, endpoint)
		_finish(0 if failures.is_empty() else 1)
		return
	if mode == "review_diff":
		await _run_review_diff(host, endpoint)
		_finish(0 if failures.is_empty() else 1)
		return
	if mode == "batch":
		await _run_batch(host, endpoint)
		_finish(0 if failures.is_empty() else 1)
		return
	if mode == "tool_group":
		await _run_tool_group(host, endpoint)
		_finish(0 if failures.is_empty() else 1)
		return
	if mode == "tool_retry":
		await _run_tool_retry(host, endpoint)
		_finish(0 if failures.is_empty() else 1)
		return
	if mode == "resources":
		await _run_resources(host, endpoint)
		_finish(0 if failures.is_empty() else 1)
		return
	if mode == "image_budget":
		await _run_image_budget(host, endpoint)
		_finish(0 if failures.is_empty() else 1)
		return
	if mode == "context":
		await _run_context(host, endpoint)
		_finish(0 if failures.is_empty() else 1)
		return
	if mode == "image":
		await _run_image(host, endpoint)
		_finish(0 if failures.is_empty() else 1)
		return
	if mode == "visual":
		await _run_visual(host, endpoint)
		_finish(0 if failures.is_empty() else 1)
		return
	if mode == "preview_cache":
		await _run_preview_cache(host, endpoint)
		_finish(0 if failures.is_empty() else 1)
		return

	# The repair scenario writes a real file; the per-chat allow preference is
	# what the Workbench "always allow" button persists, so use the same path.
	host.chat_store_tool_preferences("", {"workspace.apply_patch": "allow"})
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g126-mock",
		"api_key": "test-key",
		"max_steps": 12,
		"context_tokens": 4096,
		"plan_auto": true,
		"max_repair_rounds": 2,
	})
	_check(bool(configured.get("configured", false)), "configured", configured)

	var prompt := "g126-repair run" if mode == "repair" else "g126-budget run"
	var asked: Dictionary = host.llm_ask(prompt, "")
	_check(bool(asked.get("ok", false)), "ask_started", asked)
	if not bool(asked.get("ok", false)):
		_finish(3)
		return

	var state: Dictionary = await _wait_done(host)
	var plan: Dictionary = state.get("plan", {})
	var task: Dictionary = host.get_snapshot().get("task", {})
	print("G126_STATE=", JSON.stringify(state))
	print("G126_PLAN=", JSON.stringify(plan))
	print("G126_TASK=", JSON.stringify(task))

	_check(String(state.get("phase", "")) == "done", "llm_done", state)
	_check(bool(plan.get("enabled", false)), "plan_enabled", plan)

	if mode == "repair":
		_check(String(state.get("assistant_text", "")).find("G126_REPAIR_OK") >= 0, "repair_final_text", state)
		_check(bool(plan.get("plan_done", false)), "repair_plan_done", plan)
		_check(int(plan.get("repair_round", 0)) == 1, "repair_round", plan)
		_check(int(plan.get("nudges", 0)) >= 3, "repair_nudges", plan)
		_check(int(plan.get("verify_prompts", 0)) >= 1, "repair_verify_prompt", plan)
		_check(String(task.get("state", "")) == "done", "repair_task_done", task)
		var steps: Array = task.get("steps", [])
		if steps.size() == 1:
			var step: Dictionary = steps[0]
			_check(int(step.get("attempts", 0)) == 2, "repair_step_attempts", step)
			_check(String(step.get("first_error_code", "")) == "invalid_patch", "repair_first_error", step)
			_check(String(step.get("state", "")) == "done", "repair_step_done", step)
		else:
			_check(false, "repair_step_count", task)
		var repair_apply: Dictionary = host.llm_keep_writes()
		_check(bool(repair_apply.get("ok", false)), "repair_apply_ok", repair_apply)
		var exists := FileAccess.file_exists("res://g126-repair.txt")
		_check(exists, "repair_file_exists")
		if exists:
			var text := FileAccess.get_file_as_string("res://g126-repair.txt")
			_check(text.find("hello") >= 0 and text.find("world") >= 0, "repair_file_content", text)
	else:
		_check(String(state.get("status", "")) == "repair_budget_exhausted", "budget_status", state)
		_check(String(plan.get("stop_reason", "")) == "repair_budget_exhausted", "budget_stop_reason", plan)
		_check(int(plan.get("repair_round", 0)) == 2, "budget_repair_round", plan)
		_check(int(plan.get("verify_prompts", 0)) == 1, "budget_verify_prompt", plan)
		_check(int(plan.get("nudges", 0)) == 3, "budget_nudges", plan)
		# max_repair_rounds=2 allows two repair rounds, so the budget runs out on
		# the third failed verify: plan + read + three verifies + one more read
		# between the verifies = 6 tool calls. The point of the check is that the
		# loop terminates instead of spinning forever.
		_check(int(state.get("tool_call_count", 0)) == 6, "budget_tool_calls", state)
		_check(String(task.get("state", "")) == "verifying", "budget_task_state", task)
		_check(int(task.get("acceptance_passed", 0)) == 0, "budget_acceptance", task)
		_check(not bool(plan.get("plan_done", false)), "budget_not_done", plan)

		var cards: Array = host.llm_cards()
		var error_card: Dictionary = {}
		for card_value in cards:
			if typeof(card_value) != TYPE_DICTIONARY:
				continue
			var card: Dictionary = card_value
			if String(card.get("kind", "")) == "error" and String(card.get("code", "")) == "repair_budget_exhausted":
				error_card = card
				break
		_check(not error_card.is_empty(), "budget_error_card", cards)
		_check(String(error_card.get("content", "")).find("修复轮预算") >= 0, "budget_error_card_text", error_card)

		var chat_status := EditorInterface.get_base_control().find_child("ChatStatus", true, false) as Label
		var status_text := ""
		for i in range(180):
			await get_tree().process_frame
			status_text = chat_status.text if chat_status != null else ""
			if status_text.find("修复轮预算用尽") >= 0:
				break
		_check(chat_status != null and status_text.find("修复轮预算用尽") >= 0, "budget_status_label", status_text)

		if mode == "retry":
			var retry_card: Dictionary = {}
			for card_value in host.llm_cards():
				if typeof(card_value) != TYPE_DICTIONARY:
					continue
				var card: Dictionary = card_value
				if String(card.get("kind", "")) == "error":
					retry_card = card
					break
			_retry_check(bool(retry_card.get("retryable", false)), "error_card_retryable", retry_card)
			var retry_button := EditorInterface.get_base_control().find_child("CardRetry", true, false) as Button
			_retry_check(retry_button != null, "retry_button_present", retry_card)
			if retry_button != null:
				retry_button.pressed.emit()
				var retry_state: Dictionary = host.llm_state()
				_retry_check(String(retry_state.get("phase", "")) == "streaming", "retry_streaming", retry_state)
				_retry_check(int(retry_state.get("step_count", -1)) == 0, "retry_step_reset", retry_state)
				_retry_check(int(retry_state.get("tool_call_count", -1)) == 0, "retry_tools_reset", retry_state)
				var still_error := false
				for card_value in host.llm_cards():
					if typeof(card_value) == TYPE_DICTIONARY and String(card_value.get("kind", "")) == "error":
						still_error = true
						break
				_retry_check(not still_error, "retry_error_card_gone", host.llm_cards())
				var cancelled: Dictionary = host.llm_cancel()
				_retry_check(bool(cancelled.get("ok", false)), "retry_cancelled", cancelled)
				for i in range(60):
					await get_tree().process_frame
					if String(host.llm_state().get("phase", "")) == "idle":
						break
				_retry_check(String(host.llm_state().get("phase", "")) == "idle", "retry_idle", host.llm_state())

	_finish(0 if failures.is_empty() else 1)
