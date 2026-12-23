@tool
extends EditorPlugin

var failures: Array = []


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G421_PASS=", name)
	else:
		failures.append(name)
		print("G421_FAIL=", name, " ", JSON.stringify(detail))


func _enter_tree() -> void:
	call_deferred("_run")


func _store_file() -> String:
	var dir := DirAccess.open("user://")
	if dir == null:
		return ""
	for name in dir.get_files():
		if name.begins_with("agent_chats_") and name.ends_with(".json"):
			return "user://" + name
	return ""


func _run() -> void:
	for i in range(30):
		await get_tree().process_frame
	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return

	var chat_id := String(host.chat_active_id())
	_check(not chat_id.is_empty(), "active_chat")
	if chat_id.is_empty():
		_finish(2)
		return

	# 500 messages, each with a sizable body: one full-store write is ~200 KB.
	var base: Array = []
	var pad := "x".repeat(200)
	for i in range(500):
		base.append({
			"role": "user" if i % 2 == 0 else "assistant",
			"content": "message %d %s" % [i, pad],
		})

	# Warm-up write so the first burst call falls inside the coalescing window
	# instead of being the "first write after a quiet period".
	host.chat_store_messages(chat_id, base)
	await get_tree().process_frame

	host.chat_store_reset_write_stats()
	var started := Time.get_ticks_msec()
	for i in range(50):
		var msgs := base.duplicate(true)
		msgs[msgs.size() - 1]["content"] = "burst %d %s" % [i, pad]
		host.chat_store_messages(chat_id, msgs)
	var burst_ms := Time.get_ticks_msec() - started
	var immediate: Dictionary = host.chat_store_write_stats()
	var payload_estimate := FileAccess.get_file_as_string(_store_file()).length()

	# Let the deferred write(s) land; the window is 250 ms.
	var waited := 0
	while waited < 1500:
		await get_tree().process_frame
		waited = Time.get_ticks_msec() - started
		if waited >= 600:
			break

	var total: Dictionary = host.chat_store_write_stats()
	var writes := int(total.get("writes", -1))
	var bytes := int(total.get("bytes", 0))
	var naive_bytes := 50 * payload_estimate
	print("G421_WRITES_IMMEDIATE=", int(immediate.get("writes", -1)))
	print("G421_WRITES_TOTAL=", writes)
	print("G421_BYTES_TOTAL=", bytes)
	print("G421_PAYLOAD=", payload_estimate)
	print("G421_BURST_MS=", burst_ms)
	_check(writes >= 1 and writes <= 3, "coalesced_writes", {"writes": writes})
	_check(naive_bytes > 0 and bytes * 5 <= naive_bytes, "write_volume_reduced_80pct", {"bytes": bytes, "naive": naive_bytes})

	# The final burst content must be the version on disk, stored compactly.
	var store_path := _store_file()
	_check(not store_path.is_empty(), "store_file", store_path)
	if not store_path.is_empty():
		var text := FileAccess.get_file_as_string(store_path)
		_check(text.find("\n") < 0, "compact_json", {"chars": text.length()})
		var parsed: Variant = JSON.parse_string(text)
		var found := false
		if parsed is Dictionary:
			for chat in parsed.get("chats", []):
				if String(chat.get("id", "")) == chat_id:
					var messages: Array = chat.get("messages", [])
					if messages.size() > 0:
						var last: Dictionary = messages[messages.size() - 1]
						found = String(last.get("content", "")).begins_with("burst 49 ")
		_check(found, "final_content_persisted")
		var backup := store_path + ".bak"
		_check(FileAccess.file_exists(backup), "backup_kept", backup)
		var backup_text := FileAccess.get_file_as_string(backup)
		_check(backup_text.length() > 0 and JSON.parse_string(backup_text) != null, "backup_is_valid_json")

	_finish(0)


func _finish(code: int) -> void:
	print("G421_FAILURES=", failures.size())
	print("G421_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)
