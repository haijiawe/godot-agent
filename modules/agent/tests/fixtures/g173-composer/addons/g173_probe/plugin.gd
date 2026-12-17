@tool
extends EditorPlugin

# G173 probe: settings own provider access only; the composer owns model choice.
# A conversation keeps its selected model, a new conversation inherits the last
# explicit pick, and the manager dialog remains the place for catalog actions.

var failures: Array = []
var base: Control


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G173_PASS=", name)
	else:
		failures.append(name)
		print("G173_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _finish(code: int) -> void:
	print("G173_FAILURES=", failures.size())
	print("G173_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)


func _model_index(list: ItemList, model: String) -> int:
	if list == null:
		return -1
	for i in range(list.get_item_count()):
		if list.get_item_text(i) == model:
			return i
	return -1


func _select_model(list: ItemList, model: String) -> void:
	var index := _model_index(list, model)
	if index < 0:
		return
	list.select(index)
	list.item_selected.emit(index)


func _wait_fetch(label: Label, limit: int = 300) -> String:
	for i in range(limit):
		await get_tree().process_frame
		var text := label.get_text()
		if text.find("已从服务端获取") >= 0 or text.find("获取失败") >= 0 or text.find("请求失败") >= 0:
			return text
	return label.get_text()


func _save_shot(window: Window, path: String, marker: String) -> void:
	if path.is_empty() or window == null:
		return
	await get_tree().process_frame
	await get_tree().process_frame
	var image := window.get_texture().get_image()
	_check(image != null and image.save_png(path) == OK, marker, path)


func _save_view_shot(path: String, marker: String) -> void:
	if path.is_empty():
		return
	await get_tree().process_frame
	await get_tree().process_frame
	var image := base.get_viewport().get_texture().get_image()
	_check(image != null and image.save_png(path) == OK, marker, path)


func _active_chat(host: Object) -> String:
	return String(host.llm_chats().get("active_id", ""))


func _enter_tree() -> void:
	call_deferred("_run")


func _chip_model_text(base: Node) -> String:
	# The composer model seat is a chip: the model name sits in a child label
	# ("ChatModelChipName") so the button itself keeps no text of its own. Fall
	# back to the button text for layouts without the chip.
	var chip := base.find_child("ChatModelChipName", true, false) as Label
	if chip != null:
		return chip.get_text()
	var button := base.find_child("ChatModelButton", true, false) as Button
	return button.get_text() if button != null else ""


func _run() -> void:
	base = EditorInterface.get_base_control()
	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return

	var endpoint := _cmdline_value("--g173-endpoint=")
	var configured: Dictionary = host.llm_configure({
		"provider": "custom",
		"api_style": "openai",
		"endpoint": endpoint,
		"model": "g173-base",
		"api_key": "g173-key",
		"api_key_required": true,
		"max_steps": 2,
		"plan_auto": false,
	})
	_check(bool(configured.get("configured", false)), "configured_custom", configured)
	await get_tree().process_frame
	await get_tree().process_frame

	var chat_button := base.find_child("ChatModelButton", true, false) as Button
	var settings_dialog := base.find_child("LLMSettings", true, false) as AcceptDialog
	var open_button := base.find_child("ChatSettings", true, false) as Button
	_check(chat_button != null, "chat_model_button_present")
	_check(chat_button != null and _chip_model_text(base).find("g173-base") >= 0, "chat_model_button_initial", _chip_model_text(base))
	_check(settings_dialog != null and open_button != null, "settings_present")
	if chat_button == null or settings_dialog == null or open_button == null:
		_finish(2)
		return

	open_button.pressed.emit()
	for i in range(4):
		await get_tree().process_frame

	var default_label := settings_dialog.find_child("LLMDefaultModel", true, false) as Label
	var manage_button := settings_dialog.find_child("LLMManageModels", true, false) as Button
	var models_dialog := base.find_child("LLMModelsDialog", true, false) as AcceptDialog
	var model_list := models_dialog.find_child("LLMModelList", true, false) as ItemList
	var model_status := models_dialog.find_child("LLMModelStatus", true, false) as Label
	var fetch_models := models_dialog.find_child("LLMFetchModels", true, false) as Button
	var key_edit := settings_dialog.find_child("LLMProviderKey", true, false) as LineEdit
	_check(default_label != null and default_label.get_text() == "g173-base", "settings_default_model", default_label.get_text() if default_label != null else "")
	_check(manage_button != null, "manage_models_button_present")
	_check(models_dialog != null, "models_dialog_present")
	_check(model_list != null, "model_list_present")
	_check(not model_list.is_visible_in_tree(), "model_list_hidden_in_settings")
	# The dsh-style manager renders rows in a scroll panel; the legacy ItemList
	# stays in the tree as the indexable model source but is intentionally hidden.
	await get_tree().process_frame
	var model_rows := models_dialog.find_child("LLMModelRowsBox", true, false) as Control
	_check(model_rows != null and model_rows.get_child_count() > 0, "model_list_visible_in_dialog", model_rows.get_child_count() if model_rows != null else -1)
	var first_model_row := model_rows.get_child(0) as Control if model_rows != null and model_rows.get_child_count() > 0 else null
	_check(first_model_row != null and first_model_row.size.y >= 44.0, "model_row_height_44",
			first_model_row.size if first_model_row != null else "missing")
	_check(manage_button != null and manage_button.is_visible_in_tree(), "settings_access_only")

	if key_edit != null:
		key_edit.text = "g173-key"
		key_edit.text_changed.emit(key_edit.text)
		await get_tree().process_frame

	manage_button.pressed.emit()
	await get_tree().process_frame
	await get_tree().process_frame
	_check(models_dialog.visible, "models_dialog_opened")
	var provider_rows := models_dialog.find_child("LLMModelProviderRows", true, false) as Control
	_check(provider_rows != null and provider_rows.get_child_count() > 0, "models_provider_list_present",
			provider_rows.get_child_count() if provider_rows != null else "missing")

	fetch_models.pressed.emit()
	var fetched_status := await _wait_fetch(model_status)
	_check(fetched_status.find("已从服务端获取 3 个模型") >= 0, "models_fetched", fetched_status)
	_check(_model_index(model_list, "g173-model-b") >= 0, "fetched_model_b")
	_check(_model_index(model_list, "g173-model-c") >= 0, "fetched_model_c")
	await _save_shot(models_dialog, _cmdline_value("--g173-manager-shot="), "manager_shot_saved")

	_select_model(model_list, "g173-model-b")
	await get_tree().process_frame
	_check(default_label.get_text() == "g173-model-b", "manager_selection_updates_summary", default_label.get_text())
	models_dialog.get_ok_button().pressed.emit()
	await get_tree().process_frame

	settings_dialog.get_ok_button().pressed.emit()
	for i in range(4):
		await get_tree().process_frame
	var described: Dictionary = host.llm_describe()
	_check(String(described.get("model", "")) == "g173-model-b", "saved_default_model", described)

	var fresh: Dictionary = host.llm_new_chat("G173 active model")
	_check(bool(fresh.get("ok", false)), "fresh_chat_created", fresh)
	await get_tree().process_frame
	await get_tree().process_frame
	var first_chat := String(_active_chat(host))
	_check(String(host.llm_state_chat(first_chat).get("model", "")) == "g173-model-b", "fresh_chat_uses_saved_default")

	open_button.pressed.emit()
	for i in range(4):
		await get_tree().process_frame
	default_label = settings_dialog.find_child("LLMDefaultModel", true, false) as Label
	_check(default_label != null and default_label.get_text() == "g173-model-b", "reopened_default_model", default_label.get_text() if default_label != null else "")
	await _save_shot(settings_dialog, _cmdline_value("--g173-settings-shot="), "settings_shot_saved")
	settings_dialog.hide()
	await get_tree().process_frame

	_check(_chip_model_text(base).find("g173-model-b") >= 0, "composer_shows_active_model", _chip_model_text(base))
	chat_button.pressed.emit()
	for i in range(3):
		await get_tree().process_frame
	var popup := base.find_child("ChatModelPopup", true, false) as Control
	var search := base.find_child("ChatModelSearch", true, false) as LineEdit
	var chat_list := base.find_child("ChatModelList", true, false) as ItemList
	_check(popup != null and popup.visible, "chat_popup_visible")
	_check(search != null and chat_list != null, "chat_popup_controls")
	_check(chat_list.get_item_count() >= 3, "chat_popup_catalog", chat_list.get_item_count())
	await _save_view_shot(_cmdline_value("--g173-chat-shot="), "chat_shot_saved")

	search.text = "model-c"
	search.text_changed.emit(search.text)
	await get_tree().process_frame
	_check(chat_list.get_item_count() == 1 and _model_index(chat_list, "g173-model-c") >= 0, "chat_search_filters", chat_list.get_item_count())
	_select_model(chat_list, "g173-model-c")
	await get_tree().process_frame
	_check(not popup.visible, "chat_picker_closes_after_pick")
	_check(String(host.llm_state_chat(_active_chat(host)).get("model", "")) == "g173-model-c", "chat_model_switched")
	_check(_chip_model_text(base).find("g173-model-c") >= 0, "composer_shows_switched_model", _chip_model_text(base))

	var created: Dictionary = host.llm_new_chat("G173 model inheritance")
	_check(bool(created.get("ok", false)), "new_chat_created", created)
	await get_tree().process_frame
	await get_tree().process_frame
	var second_chat := String(_active_chat(host))
	_check(String(host.llm_state_chat(second_chat).get("model", "")) == "g173-model-c", "new_chat_inherits_last_model")
	_check(String(host.llm_state_chat(first_chat).get("model", "")) == "g173-model-c", "first_chat_keeps_model")

	chat_button.pressed.emit()
	for i in range(3):
		await get_tree().process_frame
	var second_list := base.find_child("ChatModelList", true, false) as ItemList
	_select_model(second_list, "g173-model-b")
	await get_tree().process_frame
	_check(String(host.llm_state_chat(second_chat).get("model", "")) == "g173-model-b", "second_chat_switched")
	_check(String(host.llm_state_chat(first_chat).get("model", "")) == "g173-model-c", "first_chat_isolated")
	var chats_state: Dictionary = host.llm_chats()
	for item in chats_state.get("chats", []):
		if String(item.get("id", "")) == first_chat:
			_check(String(item.get("model", "")) == "g173-model-c", "chat_metadata_first", item)
		if String(item.get("id", "")) == second_chat:
			_check(String(item.get("model", "")) == "g173-model-b", "chat_metadata_second", item)

	# G-DSH: reasoning effort is a per-conversation choice, the same way dsh
	# submits {provider, model, reasoningEffort} together per session. Changing
	# one conversation must never reconfigure another.
	var effort_first: Dictionary = host.llm_set_chat_effort(first_chat, "high")
	_check(bool(effort_first.get("ok", false)), "effort_set_first", effort_first)
	_check(String(host.llm_state_chat(first_chat).get("reasoning_effort", "")) == "high", "effort_first_high")
	var effort_second: Dictionary = host.llm_set_chat_effort(second_chat, "low")
	_check(bool(effort_second.get("ok", false)), "effort_set_second", effort_second)
	_check(String(host.llm_state_chat(first_chat).get("reasoning_effort", "")) == "high", "effort_first_isolated")
	_check(String(host.llm_state_chat(second_chat).get("reasoning_effort", "")) == "low", "effort_second_low")
	for i in range(3):
		await get_tree().process_frame
	var chip_effort := base.find_child("ChatModelChipEffort", true, false) as Label
	var chip_text := chip_effort.get_text() if chip_effort != null else ""
	_check([TranslationServer.translate("Low"), "Low", "低"].has(chip_text), "composer_chip_shows_chat_effort", chip_text)
	var switched: Dictionary = host.llm_select_chat(first_chat)
	_check(bool(switched.get("ok", false)), "chat_switch_back", switched)
	for i in range(3):
		await get_tree().process_frame
	chip_effort = base.find_child("ChatModelChipEffort", true, false) as Label
	chip_text = chip_effort.get_text() if chip_effort != null else ""
	_check([TranslationServer.translate("High"), "High", "高"].has(chip_text), "composer_chip_follows_chat", chip_text)
	var effort_meta := {}
	for item in host.llm_chats().get("chats", []):
		if String(item.get("id", "")) == first_chat:
			effort_meta = item
	_check(String(effort_meta.get("reasoning_effort", "")) == "high", "effort_metadata_first", effort_meta)

	_finish(0 if failures.is_empty() else 1)

