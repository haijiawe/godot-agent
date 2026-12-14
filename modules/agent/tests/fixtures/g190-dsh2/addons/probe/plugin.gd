@tool
extends EditorPlugin

# G-DSH2 probe: provider profiles are the dsh providers.<route> model. Two
# routes coexist, each keeping its own endpoint/key/model, the picker lists
# models across routes, and one click commits {provider, model} atomically.

var failures: Array = []


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("DSH2_PASS=", name)
	else:
		failures.append(name)
		print("DSH2_FAIL=", name, " ", JSON.stringify(detail))


func _enter_tree() -> void:
	call_deferred("_run")


func _run() -> void:
	var host := Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return
	await get_tree().process_frame

	var a: Dictionary = host.llm_upsert_provider({
		"route": "local-gateway",
		"display_name": "本地网关",
		"endpoint": "http://127.0.0.1:3425/v1",
		"api_style": "openai",
		"api_key": "probe-a",
		"model": "auto/hy4flash-free",
		"models": ["auto/hy4flash-free", "auto/hy4pro-free"],
		"activate": true,
	})
	_check(bool(a.get("ok", false)), "upsert_first", a)
	_check(String(a.get("route", "")) == "local-gateway", "first_route_saved")
	_check(bool(a.get("routable", false)), "first_routable", a)

	var b: Dictionary = host.llm_upsert_provider({
		"route": "backup-route",
		"display_name": "备用线路",
		"endpoint": "https://api.example.com/v1",
		"api_style": "openai",
		"api_key": "",
		"api_key_required": true,
		"model": "backup-model",
		"models": ["backup-model", "backup-model-mini"],
		"activate": false,
	})
	_check(bool(b.get("ok", false)), "upsert_second", b)
	_check(not bool(b.get("routable", true)), "missing_key_not_routable", b)
	_check(String(b.get("reason", "")).length() > 0, "missing_key_reason", b)

	var bad_route: Dictionary = host.llm_upsert_provider({
		"route": "Bad Route!",
		"endpoint": "http://127.0.0.1:1/v1",
		"model": "x",
	})
	_check(not bool(bad_route.get("ok", true)), "invalid_route_rejected", bad_route)

	var providers: Dictionary = host.llm_providers()
	# A first run migrates the legacy flat keys into one default route, so the
	# count is at least the two saved here.
	_check(int(providers.get("count", 0)) >= 2, "two_profiles_stored", providers.get("count", -1))
	_check(String(providers.get("active", "")) == "local-gateway", "active_is_first", providers.get("active", ""))
	var groups: Array = providers.get("groups", [])
	var seen_routes := []
	for group in groups:
		seen_routes.append(String(group.get("route", "")))
	_check(seen_routes.has("local-gateway") and seen_routes.has("backup-route"), "groups_cross_provider", seen_routes)

	var first_chat := String(host.llm_new_chat("会话一").get("chat_id", host.llm_chats().get("active_id", "")))
	_check(String(host.llm_state_chat(first_chat).get("provider", "")) == "local-gateway", "chat_uses_active_route")
	var second_chat := String(host.llm_new_chat("会话二").get("chat_id", host.llm_chats().get("active_id", "")))

	# Atomic selection: one call moves the second chat to the backup route/model.
	var picked: Dictionary = host.llm_select_chat_selection(second_chat, {
		"provider": "backup-route",
		"model": "backup-model-mini",
		"reasoning_effort": "high",
	})
	_check(bool(picked.get("ok", false)), "atomic_select_ok", picked)
	_check(String(picked.get("provider", "")) == "backup-route", "atomic_provider", picked)
	_check(String(picked.get("model", "")) == "backup-model-mini", "atomic_model", picked)
	_check(String(host.llm_state_chat(second_chat).get("reasoning_effort", "")) == "high", "atomic_effort")
	_check(bool(picked.get("routable", true)) == false, "selected_but_not_routable", picked)
	_check(String(host.llm_state_chat(first_chat).get("model", "")) == "auto/hy4flash-free", "first_chat_kept_model")
	_check(String(host.llm_state_chat(first_chat).get("provider", "")) == "local-gateway", "first_chat_kept_provider")

	# The conversation remembers its route across a reload of the agent.
	host.llm_select_chat(first_chat)
	await get_tree().process_frame
	var first_state: Dictionary = host.llm_state_chat(first_chat)
	_check(String(first_state.get("provider", "")) == "local-gateway", "reload_first_route", first_state)

	var unknown: Dictionary = host.llm_select_chat_selection(first_chat, {"provider": "no-such-route", "model": "x"})
	_check(not bool(unknown.get("ok", true)), "unknown_route_rejected", unknown)

	var count_before := int(host.llm_providers().get("count", 0))
	var deleted: Dictionary = host.llm_delete_provider("backup-route")
	_check(bool(deleted.get("ok", false)), "delete_profile", deleted)
	_check(int(host.llm_providers().get("count", 0)) == count_before - 1, "one_profile_left")

	_finish(0 if failures.is_empty() else 1)


func _finish(code: int) -> void:
	print("DSH2_FAILURES=", failures.size())
	print("DSH2_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(0 if failures.is_empty() else 2)
