@tool
extends EditorPlugin

# G172 probe: model settings are a single provider/base-URL form. The UI must
# show the resolved chat/models routes, fetch the server catalog, test a real
# chat request, and persist the full endpoint while displaying the base URL.

var failures: Array = []
var base: Control


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G171_PASS=", name)
	else:
		failures.append(name)
		print("G171_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _finish(code: int) -> void:
	print("G171_FAILURES=", failures.size())
	print("G171_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)


func _provider_index(option: OptionButton, provider_id: String) -> int:
	if option == null:
		return -1
	for i in range(option.get_item_count()):
		if String(option.get_item_metadata(i)) == provider_id:
			return i
	return -1


func _model_index(list: ItemList, model: String) -> int:
	if list == null:
		return -1
	for i in range(list.get_item_count()):
		if list.get_item_text(i) == model:
			return i
	return -1


func _select_provider(option: OptionButton, provider_id: String) -> void:
	var index := _provider_index(option, provider_id)
	if index < 0:
		return
	option.select(index)
	option.item_selected.emit(index)


func _select_model(list: ItemList, model: String) -> void:
	var index := _model_index(list, model)
	if index < 0:
		return
	list.select(index)
	list.item_selected.emit(index)


func _save_shot(window: Window, path: String) -> void:
	if path.is_empty() or window == null:
		return
	await get_tree().process_frame
	await get_tree().process_frame
	var image := window.get_texture().get_image()
	_check(image != null and image.save_png(path) == OK, "settings_shot_saved", path)


func _wait_done(host: Object, limit: int = 600) -> Dictionary:
	var state: Dictionary = {}
	for i in range(limit):
		await get_tree().process_frame
		state = host.llm_state()
		var phase := String(state.get("phase", ""))
		if phase == "done" or phase == "failed":
			return state
	return state


func _wait_model_status(status: Label, limit: int = 300) -> String:
	for i in range(limit):
		await get_tree().process_frame
		var text := status.get_text()
		if text.find("正在") < 0:
			return text
	return status.get_text()


func _run_anthropic_roundtrip(host: Object, endpoint: String) -> void:
	var configured: Dictionary = host.llm_configure({
		"provider": "anthropic",
		"api_style": "anthropic",
		"endpoint": endpoint,
		"model": "claude-sonnet-4-5",
		"api_key": "g171-anthropic-key",
		"api_key_required": true,
		"max_steps": 2,
		"plan_auto": false,
	})
	_check(bool(configured.get("configured", false)), "anthropic_roundtrip_configured", configured)
	var created: Dictionary = host.llm_new_chat("G171 Anthropic")
	_check(bool(created.get("ok", false)), "anthropic_roundtrip_new_chat", created)
	var asked: Dictionary = host.llm_ask("ping", "")
	_check(bool(asked.get("ok", false)), "anthropic_roundtrip_asked", asked)
	if not bool(asked.get("ok", false)):
		return
	var state: Dictionary = await _wait_done(host)
	_check(String(state.get("phase", "")) == "done", "anthropic_roundtrip_done", state)
	var assistant_text := ""
	for message in host.llm_history():
		if message is Dictionary and String(message.get("role", "")) == "assistant":
			assistant_text += String(message.get("content", ""))
	_check(assistant_text.find("pong from anthropic") >= 0, "anthropic_roundtrip_text", assistant_text)


func _enter_tree() -> void:
	call_deferred("_run")


func _run() -> void:
	base = EditorInterface.get_base_control()
	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return

	var configured: Dictionary = host.llm_configure({
		"provider": "anthropic",
		"endpoint": "https://api.anthropic.com/v1/messages",
		"model": "claude-sonnet-4-5",
		"max_steps": 8,
	})
	_check(String(host.llm_describe().get("provider", "")) == "anthropic", "configured_anthropic", host.llm_describe())
	_check(not bool(configured.get("configured", true)), "anthropic_needs_key", configured)

	var settings_dialog := base.find_child("LLMSettings", true, false) as AcceptDialog
	var open_button := base.find_child("ChatSettings", true, false) as Button
	var models_dialog := base.find_child("LLMModelsDialog", true, false) as AcceptDialog
	var manage_models: Button = null
	if settings_dialog != null:
		manage_models = settings_dialog.find_child("LLMManageModels", true, false) as Button
	_check(settings_dialog != null, "settings_dialog_present")
	_check(open_button != null, "settings_button_present")
	_check(models_dialog != null, "models_dialog_present")
	_check(manage_models != null, "manage_models_button_present")
	if settings_dialog == null or open_button == null or models_dialog == null or manage_models == null:
		_finish(2)
		return

	open_button.pressed.emit()
	for i in range(4):
		await get_tree().process_frame
	manage_models.pressed.emit()
	for i in range(4):
		await get_tree().process_frame
	_check(models_dialog.visible, "models_dialog_opened")

	var provider_select := settings_dialog.find_child("LLMProvider", true, false) as OptionButton
	var style_select := settings_dialog.find_child("LLMProviderApiStyle", true, false) as OptionButton
	var key_edit := settings_dialog.find_child("LLMProviderKey", true, false) as LineEdit
	var key_status := settings_dialog.find_child("LLMProviderKeyStatus", true, false) as Label
	var key_required := settings_dialog.find_child("LLMKeyRequired", true, false) as CheckButton
	var advanced_toggle := settings_dialog.find_child("LLMProviderAdvancedToggle", true, false) as CheckButton
	var advanced_box := settings_dialog.find_child("LLMProviderAdvanced", true, false) as Control
	var endpoint_edit := settings_dialog.find_child("LLMProviderEndpoint", true, false) as LineEdit
	var endpoint_hint := settings_dialog.find_child("LLMEndpointHint", true, false) as Label
	var env_hint := settings_dialog.find_child("LLMProviderEnvHint", true, false) as Label
	var retry_select := settings_dialog.find_child("LLMRetryPolicy", true, false) as OptionButton
	var model_list := models_dialog.find_child("LLMModelList", true, false) as ItemList
	var model_status := models_dialog.find_child("LLMModelStatus", true, false) as Label
	var model_id := models_dialog.find_child("LLMNewModel", true, false) as LineEdit
	var add_model_confirm := models_dialog.find_child("LLMAddModelConfirm", true, false) as Button
	var fetch_models := models_dialog.find_child("LLMFetchModels", true, false) as Button
	var test_chat := models_dialog.find_child("LLMTestChat", true, false) as Button

	_check(provider_select != null, "provider_select_present")
	_check(style_select != null, "style_select_present")
	_check(key_edit != null, "provider_key_present")
	_check(key_status != null, "provider_key_status_present")
	_check(key_required != null, "key_required_present")
	_check(advanced_toggle != null and advanced_box != null, "provider_advanced_present")
	_check(endpoint_edit != null, "provider_endpoint_present")
	_check(endpoint_hint != null, "endpoint_hint_present")
	_check(env_hint != null, "provider_env_hint_present")
	_check(retry_select != null and retry_select.get_item_count() == 3, "retry_policy_present")
	_check(model_list != null, "model_list_present")
	_check(model_id != null and add_model_confirm != null, "add_model_present")
	_check(fetch_models != null, "fetch_models_present")
	_check(test_chat != null, "test_chat_present")
	if provider_select == null or model_list == null or endpoint_edit == null:
		_finish(2)
		return

	_check(models_dialog.find_child("LLMModelPanel", true, false) != null, "model_panel_present")
	_check(provider_select.is_visible_in_tree(), "settings_layout_present")
	_check(style_select.disabled, "builtin_style_disabled")
	_check(style_select.selected == 1, "anthropic_style_selected", style_select.selected)
	_check(provider_select.get_selected() >= 0 and String(provider_select.get_item_metadata(provider_select.get_selected())) == "anthropic", "anthropic_selected", provider_select.get_selected())
	_check(endpoint_edit.get_text() == "https://api.anthropic.com/v1", "anthropic_base_url", endpoint_edit.get_text())
	_check(endpoint_hint.get_text().find("/v1/messages") >= 0, "anthropic_chat_hint", endpoint_hint.get_text())
	_check(endpoint_hint.get_text().find("/v1/models") >= 0, "anthropic_models_hint", endpoint_hint.get_text())
	_check(key_status.get_text().find("ANTHROPIC_API_KEY") >= 0, "anthropic_env_hint", key_status.get_text())
	_check(env_hint.get_text().find("ANTHROPIC_API_KEY") >= 0, "anthropic_env_label", env_hint.get_text())
	_check(_model_index(model_list, "claude-sonnet-4-5") >= 0, "anthropic_model_catalog", model_list.get_item_count())
	_check(model_status.get_text().find("当前模型：claude-sonnet-4-5") >= 0, "anthropic_model_status", model_status.get_text())
	_check(not key_required.visible, "builtin_key_required_hidden")

	advanced_toggle.button_pressed = true
	await get_tree().process_frame
	_check(advanced_box.visible, "advanced_visible")

	var mock_endpoint := _cmdline_value("--g171-anthropic-endpoint=")
	if not mock_endpoint.is_empty():
		endpoint_edit.text = mock_endpoint
		endpoint_edit.text_changed.emit(endpoint_edit.text)
		await get_tree().process_frame
		_check(endpoint_hint.get_text().find(mock_endpoint) >= 0, "endpoint_hint_refreshed", endpoint_hint.get_text())
		key_edit.text = "g171-anthropic-key"
		key_edit.text_changed.emit(key_edit.text)
		fetch_models.pressed.emit()
		var fetch_status := await _wait_model_status(model_status)
		_check(fetch_status.find("已从服务端获取 3 个模型") >= 0, "models_fetched_status", fetch_status)
		_check(_model_index(model_list, "claude-g171-fetched") >= 0, "models_fetched_list", model_list.get_item_count())
		_select_model(model_list, "claude-sonnet-4-5")
		test_chat.pressed.emit()
		var chat_status := await _wait_model_status(model_status)
		_check(chat_status.find("连接成功") >= 0, "anthropic_test_chat", chat_status)
		advanced_toggle.button_pressed = false
		await get_tree().process_frame
	await _save_shot(settings_dialog, _cmdline_value("--g171-shot="))

	var openai_endpoint := _cmdline_value("--g171-openai-endpoint=")
	if not openai_endpoint.is_empty():
		_select_provider(provider_select, "openai")
		await get_tree().process_frame
		await get_tree().process_frame
		_check(endpoint_edit.get_text() == "https://api.openai.com/v1", "openai_base_url", endpoint_edit.get_text())
		endpoint_edit.text = openai_endpoint
		key_edit.text = "g171-openai-key"
		fetch_models.pressed.emit()
		var openai_status := await _wait_model_status(model_status)
		_check(openai_status.find("已从服务端获取 2 个模型") >= 0, "openai_models_fetched_status", openai_status)
		_check(_model_index(model_list, "gpt-4o") >= 0, "openai_models_fetched_list", model_list.get_item_count())
		_select_model(model_list, "gpt-4o-mini")
		test_chat.pressed.emit()
		var openai_chat := await _wait_model_status(model_status)
		_check(openai_chat.find("连接成功") >= 0 and openai_chat.find("pong from openai") >= 0, "openai_test_chat", openai_chat)
		_select_provider(provider_select, "anthropic")
		await get_tree().process_frame
		await get_tree().process_frame

	model_id.text = "claude-g172-custom"
	add_model_confirm.pressed.emit()
	await get_tree().process_frame
	var custom_index := _model_index(model_list, "claude-g172-custom")
	_check(custom_index >= 0, "custom_model_added", model_list.get_item_count())
	_check(custom_index >= 0 and model_list.is_selected(custom_index), "custom_model_selected", custom_index)

	_select_provider(provider_select, "deepseek")
	await get_tree().process_frame
	await get_tree().process_frame
	_check(endpoint_edit.get_text() == "https://api.deepseek.com", "deepseek_base_url", endpoint_edit.get_text())
	_check(endpoint_hint.get_text().find("https://api.deepseek.com/chat/completions") >= 0, "deepseek_chat_hint", endpoint_hint.get_text())
	_check(key_status.get_text().find("DEEPSEEK_API_KEY") >= 0, "deepseek_env_hint", key_status.get_text())
	_check(_model_index(model_list, "deepseek-chat") >= 0, "deepseek_model_catalog", model_list.get_item_count())

	key_edit.text = "g171-test-key"
	key_edit.text_changed.emit(key_edit.text)
	await get_tree().process_frame
	_check(key_status.get_text().find("将使用") >= 0, "typed_key_status", key_status.get_text())
	_select_model(model_list, "deepseek-chat")
	await get_tree().process_frame

	settings_dialog.get_ok_button().pressed.emit()
	await get_tree().process_frame
	var described: Dictionary = host.llm_describe()
	_check(String(described.get("provider", "")) == "deepseek", "saved_provider", described)
	_check(String(described.get("api_style", "")) == "openai", "saved_api_style", described)
	_check(String(described.get("endpoint", "")) == "https://api.deepseek.com/chat/completions", "saved_endpoint", described)
	_check(String(described.get("model", "")) == "deepseek-chat", "saved_model", described)
	_check(bool(described.get("configured", false)), "saved_configured", described)

	var settings := EditorInterface.get_editor_settings()
	_check(String(settings.get_setting("agent/llm/provider")) == "deepseek", "persisted_provider", settings.get_setting("agent/llm/provider"))
	_check(String(settings.get_setting("agent/llm/api_style")) == "openai", "persisted_style", settings.get_setting("agent/llm/api_style"))
	_check(String(settings.get_setting("agent/llm/api_key_env")) == "DEEPSEEK_API_KEY", "persisted_env", settings.get_setting("agent/llm/api_key_env"))
	_check(String(settings.get_setting("agent/llm/retry_policy")) == "default", "persisted_retry", settings.get_setting("agent/llm/retry_policy"))
	_check(bool(settings.get_setting("agent/llm/api_key_required")), "persisted_key_required", settings.get_setting("agent/llm/api_key_required"))
	_check(String(settings.get_setting("agent/llm/api_key")) == "g171-test-key", "persisted_key", settings.get_setting("agent/llm/api_key"))

	open_button.pressed.emit()
	for i in range(4):
		await get_tree().process_frame
	var reopened_manage := settings_dialog.find_child("LLMManageModels", true, false) as Button
	if reopened_manage != null:
		reopened_manage.pressed.emit()
		for i in range(4):
			await get_tree().process_frame
	var reopened_select := settings_dialog.find_child("LLMProvider", true, false) as OptionButton
	var reopened_key := settings_dialog.find_child("LLMProviderKey", true, false) as LineEdit
	var reopened_status := settings_dialog.find_child("LLMProviderKeyStatus", true, false) as Label
	var reopened_models := models_dialog.find_child("LLMModelList", true, false) as ItemList
	var reopened_endpoint := settings_dialog.find_child("LLMProviderEndpoint", true, false) as LineEdit
	var reopened_style := settings_dialog.find_child("LLMProviderApiStyle", true, false) as OptionButton
	_check(String(reopened_select.get_item_metadata(reopened_select.get_selected())) == "deepseek", "reopened_provider", reopened_select.get_selected())
	_check(reopened_endpoint.get_text() == "https://api.deepseek.com", "reopened_base_url", reopened_endpoint.get_text())
	_check(reopened_key.get_text().is_empty(), "reopened_key_blank")
	_check(reopened_status.get_text().find("已保存密钥") >= 0, "reopened_key_status", reopened_status.get_text())
	var reopened_model_index := _model_index(reopened_models, "deepseek-chat")
	_check(reopened_model_index >= 0 and reopened_models.is_selected(reopened_model_index), "reopened_model", reopened_model_index)
	_check(reopened_style.disabled, "reopened_style_disabled")

	_select_provider(reopened_select, "custom")
	await get_tree().process_frame
	await get_tree().process_frame
	var custom_style := settings_dialog.find_child("LLMProviderApiStyle", true, false) as OptionButton
	var custom_key_required := settings_dialog.find_child("LLMKeyRequired", true, false) as CheckButton
	var custom_endpoint := settings_dialog.find_child("LLMProviderEndpoint", true, false) as LineEdit
	var custom_endpoint_hint := settings_dialog.find_child("LLMEndpointHint", true, false) as Label
	var custom_models := models_dialog.find_child("LLMModelList", true, false) as ItemList
	var custom_model_id := models_dialog.find_child("LLMNewModel", true, false) as LineEdit
	_check(not custom_style.disabled, "custom_style_enabled")
	_check(custom_key_required.visible, "custom_key_required_visible")
	custom_endpoint.text = "http://127.0.0.1:3425/v1"
	custom_style.select(0)
	custom_style.item_selected.emit(0)
	custom_key_required.button_pressed = true
	await get_tree().process_frame
	_check(custom_endpoint_hint.get_text().find("/v1/chat/completions") >= 0, "custom_chat_hint", custom_endpoint_hint.get_text())
	custom_model_id.text = "g172-custom-model"
	models_dialog.find_child("LLMAddModelConfirm", true, false).pressed.emit()
	await get_tree().process_frame
	_check(_model_index(custom_models, "g172-custom-model") >= 0, "custom_endpoint_model_added")
	settings_dialog.get_ok_button().pressed.emit()
	await get_tree().process_frame
	var custom_described: Dictionary = host.llm_describe()
	_check(String(custom_described.get("provider", "")) == "custom", "custom_saved_provider", custom_described)
	_check(String(custom_described.get("endpoint", "")) == "http://127.0.0.1:3425/v1/chat/completions", "custom_saved_endpoint", custom_described)
	_check(not bool(custom_described.get("api_key_required", true)), "custom_key_not_required", custom_described)
	_check(bool(custom_described.get("configured", false)), "custom_saved_configured", custom_described)

	open_button.pressed.emit()
	for i in range(4):
		await get_tree().process_frame
	var local_select := settings_dialog.find_child("LLMProvider", true, false) as OptionButton
	_select_provider(local_select, "ollama")
	await get_tree().process_frame
	await get_tree().process_frame
	var local_endpoint := settings_dialog.find_child("LLMProviderEndpoint", true, false) as LineEdit
	var local_status := settings_dialog.find_child("LLMProviderKeyStatus", true, false) as Label
	var local_models := models_dialog.find_child("LLMModelList", true, false) as ItemList
	_check(local_endpoint.get_text() == "http://127.0.0.1:11434/v1", "ollama_base_url", local_endpoint.get_text())
	_check(local_status.get_text().find("本机服务") >= 0, "ollama_no_key_status", local_status.get_text())
	_check(_model_index(local_models, "llama3.2") >= 0, "ollama_model_catalog", local_models.get_item_count())
	settings_dialog.get_ok_button().pressed.emit()
	await get_tree().process_frame
	var local_described: Dictionary = host.llm_describe()
	_check(String(local_described.get("provider", "")) == "ollama", "ollama_saved_provider", local_described)
	_check(bool(local_described.get("configured", false)), "ollama_saved_configured", local_described)
	_check(not bool(local_described.get("api_key_required", true)), "ollama_key_not_required", local_described)
	_check(String(settings.get_setting("agent/llm/api_key")).is_empty(), "ollama_cleared_key", settings.get_setting("agent/llm/api_key"))

	var anthropic_endpoint := _cmdline_value("--g171-anthropic-endpoint=")
	_check(not anthropic_endpoint.is_empty(), "anthropic_roundtrip_endpoint")
	if not anthropic_endpoint.is_empty():
		await _run_anthropic_roundtrip(host, anthropic_endpoint)

	_finish(0 if failures.is_empty() else 1)
