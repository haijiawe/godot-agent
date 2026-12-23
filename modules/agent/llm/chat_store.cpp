/**************************************************************************/
/*  chat_store.cpp                                                        */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "chat_store.h"

#include "llm/message_content_util.h"

#include "core/config/project_settings.h"
#include "core/crypto/crypto_core.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "core/os/os.h"
#include "core/os/time.h"

#include <atomic>

namespace agent {

// E1: full-store write counters (bytes and count), read by the coalescing probe.
static std::atomic<int64_t> g_store_write_count{ 0 };
static std::atomic<int64_t> g_store_written_bytes{ 0 };

// G279: the store is addressed by a durable project identity, not by the
// absolute project path. Moving or copying a project used to create a fresh
// agent_chats_<path-hash>.json and made the old conversation look deleted.
static const int kMaxChats = 100;
static const int kMaxLoadChats = 600;
static const int kMaxMessages = 500;
static const int kMaxArchivedChats = 500;
static const int kMaxApprovals = 50;
static const int kMaxTextChars = 160000;
static const int kMaxRoles = 8;
static const int kMaxRoleChars = 64;
static const int kMaxModelChars = 200;
static const int kMaxTeamTasks = 80;
static const int kMaxTeamQueued = 32;
static const int kMaxTeamTaskChars = 6000;

static uint64_t _now_ms() {
	const Time *time = Time::get_singleton();
	return time == nullptr ? 0 : uint64_t(time->get_unix_time_from_system() * 1000.0);
}

static String _role_of(const Dictionary &p_message) {
	return String(p_message.get("role", ""));
}

String ChatStore::_new_project_id() {
	uint8_t buffer[16];
	if (CryptoCore::generate_random(buffer, sizeof(buffer)) == OK) {
		return "prj_" + String::hex_encode_buffer(buffer, sizeof(buffer));
	}
	const OS *os = OS::get_singleton();
	const uint64_t ticks = os == nullptr ? 0 : os->get_ticks_usec();
	return "prj_" + String::num_int64(int64_t(ticks), 16) + String::num_int64(int64_t(_now_ms()), 16);
}

String ChatStore::_project_identity_for(const String &p_project_root) {
	if (p_project_root.is_empty()) {
		return "default";
	}
	// G279: `.agent/project_id` is the durable identity. It lives inside the
	// project, so moving the whole project keeps the same chat history.
	const String agent_dir = p_project_root.path_join(".agent");
	const String id_path = agent_dir.path_join("project_id");
	if (FileAccess::exists(id_path)) {
		const String stored = FileAccess::get_file_as_string(id_path).strip_edges();
		if (!stored.is_empty() && stored.length() <= 128) {
			return "id:" + stored;
		}
	}
	const String generated = _new_project_id();
	if (DirAccess::make_dir_recursive_absolute(agent_dir) == OK) {
		Ref<FileAccess> file = FileAccess::open(id_path, FileAccess::WRITE);
		if (file.is_valid()) {
			file->store_string(generated + "\n");
			file->flush();
			file->close();
			return "id:" + generated;
		}
	}
	// Read-only project: a stable project name still survives a move. Two
	// same-named projects can be separated by creating .agent/project_id.
	ProjectSettings *settings = ProjectSettings::get_singleton();
	if (settings != nullptr) {
		const String name = String(settings->get_setting("application/config/name", String())).strip_edges();
		if (!name.is_empty()) {
			return "name:" + name;
		}
	}
	return "path:" + p_project_root;
}

String ChatStore::_legacy_path_for(const String &p_project_root) {
	const String key = p_project_root.is_empty() ? String("default") : p_project_root.sha256_text().substr(0, 12);
	return "user://agent_chats_" + key + ".json";
}

void ChatStore::_quarantine(const String &p_path) {
	if (p_path.is_empty() || !FileAccess::exists(p_path)) {
		return;
	}
	const Time *time = Time::get_singleton();
	const int64_t stamp = time == nullptr ? 0 : int64_t(time->get_unix_time_from_system());
	String target = p_path + ".corrupt-" + String::num_int64(stamp);
	int suffix = 1;
	while (FileAccess::exists(target)) {
		target = p_path + ".corrupt-" + String::num_int64(stamp) + "-" + itos(suffix++);
	}
	DirAccess::rename_absolute(p_path, target);
}

void ChatStore::initialize(const String &p_project_root) {
	project_root = p_project_root;
	project_identity = _project_identity_for(p_project_root);
	const String key = project_identity.is_empty() ? String("default") : project_identity.sha256_text().substr(0, 12);
	path = "user://agent_chats_" + key + ".json";

	const bool had_path = FileAccess::exists(path);
	if (_load_from(path)) {
		const int before = chats.size();
		_prune();
		if (chats.size() != before) {
			save();
		}
		return;
	}
	// A crash during an older non-atomic save can leave a truncated main file.
	// The backup is written by the new atomic path and is preferred over
	// starting from an empty conversation.
	if (_load_from(path + ".bak")) {
		if (had_path) {
			_quarantine(path);
		}
		_prune();
		save();
		return;
	}
	// First run after the upgrade: carry the old path-hash store forward.
	const String legacy = _legacy_path_for(p_project_root);
	if (legacy != path && _load_from(legacy)) {
		if (had_path) {
			_quarantine(path);
		}
		_prune();
		save();
		return;
	}
	if (had_path) {
		_quarantine(path);
	}
	_ensure_active();
}

bool ChatStore::_load_from(const String &p_path) {
	chats.clear();
	active_chat_id = String();
	counter = 0;
	project_prefs.clear();
	if (p_path.is_empty() || !FileAccess::exists(p_path)) {
		return false;
	}
	const String text = FileAccess::get_file_as_string(p_path);
	if (text.strip_edges().is_empty()) {
		return false;
	}
	JSON json;
	if (json.parse(text) != OK || json.get_data().get_type() != Variant::DICTIONARY) {
		return false;
	}
	const Dictionary root = json.get_data();
	const Variant raw_project_preferences = root.get("project_preferences", Variant());
	if (raw_project_preferences.get_type() == Variant::DICTIONARY) {
		project_prefs = _sanitize_project_preferences(raw_project_preferences);
	}
	const Variant raw_counter = root.get("counter", Variant());
	if (raw_counter.get_type() == Variant::INT) {
		counter = uint64_t(int64_t(raw_counter));
	} else if (raw_counter.get_type() == Variant::FLOAT) {
		counter = uint64_t(int64_t(double(raw_counter)));
	}
	const Variant raw_chats = root.get("chats", Variant());
	if (raw_chats.get_type() == Variant::ARRAY) {
		const Array stored_chats = raw_chats;
		for (int i = 0; i < stored_chats.size() && chats.size() < kMaxLoadChats; i++) {
			if (stored_chats[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary item = stored_chats[i];
			Chat chat;
			chat.id = String(item.get("id", "")).strip_edges();
			if (chat.id.is_empty()) {
				continue;
			}
			bool duplicate = false;
			for (int c = 0; c < chats.size(); c++) {
				if (chats[c].id == chat.id) {
					duplicate = true;
					break;
				}
			}
			if (duplicate) {
				continue;
			}
			chat.title = String(item.get("title", TTR("New Chat"))).strip_edges();
			if (chat.title.is_empty()) {
				chat.title = TTR("New Chat");
			}
			chat.model = String(item.get("model", String())).strip_edges();
			if (chat.model.length() > kMaxModelChars) {
				chat.model = chat.model.substr(0, kMaxModelChars);
			}
			chat.reasoning_effort = _sanitize_effort(String(item.get("reasoning_effort", String())));
			chat.provider = String(item.get("provider", String())).strip_edges();
			if (chat.provider.length() > 64) {
				chat.provider = chat.provider.substr(0, 64);
			}
			const Variant raw_roles = item.get("roles", Variant());
			if (raw_roles.get_type() == Variant::ARRAY) {
				const Array stored_roles = raw_roles;
				chat.roles = _sanitize_roles(stored_roles);
			}
			if (chat.roles.is_empty()) {
				// Backward compatibility: G148 stored a single role string.
				const String legacy_role = String(item.get("role", "")).strip_edges();
				if (!legacy_role.is_empty() && legacy_role.length() <= kMaxRoleChars) {
					chat.roles.push_back(legacy_role);
				}
			}
			chat.created_ms = uint64_t(int64_t(item.get("created", 0)));
			chat.updated_ms = uint64_t(int64_t(item.get("updated", 0)));
			const Variant raw_messages = item.get("messages", Variant());
			if (raw_messages.get_type() == Variant::ARRAY) {
				const Array stored_messages = raw_messages;
				chat.messages = _sanitize_messages(stored_messages);
			}
			const Variant raw_approvals = item.get("approvals", Variant());
			if (raw_approvals.get_type() == Variant::ARRAY) {
				chat.approvals = _sanitize_approvals(raw_approvals);
			}
			const Variant raw_preferences = item.get("tool_preferences", Variant());
			if (raw_preferences.get_type() == Variant::DICTIONARY) {
				chat.tool_preferences = _sanitize_tool_preferences(raw_preferences);
			}
			const Variant raw_team = item.get("team", Variant());
			if (raw_team.get_type() == Variant::DICTIONARY) {
				chat.team = _sanitize_team(raw_team);
			}
			chat.plan_mode = bool(item.get("plan_mode", false));
			const Variant raw_plan_preferences = item.get("plan_mode_preferences", Variant());
			if (raw_plan_preferences.get_type() == Variant::DICTIONARY) {
				chat.plan_mode_preferences = _sanitize_tool_preferences(raw_plan_preferences);
			}
			chats.push_back(chat);
		}
	}
	const String stored_active = String(root.get("active_id", "")).strip_edges();
	for (int i = 0; i < chats.size(); i++) {
		if (chats[i].id == stored_active) {
			active_chat_id = stored_active;
			break;
		}
	}
	// Older files may predate the counter field; never reuse an existing id.
	for (int i = 0; i < chats.size(); i++) {
		if (!chats[i].id.begins_with("chat_")) {
			continue;
		}
		const uint64_t value = uint64_t(chats[i].id.substr(5).to_int());
		if (value > counter) {
			counter = value;
		}
	}
	_ensure_active();
	return true;
}

void ChatStore::_ensure_active() {
	if (chats.is_empty()) {
		Chat chat;
		chat.id = _next_id();
		chat.title = TTR("New Chat");
		chat.created_ms = _now_ms();
		chat.updated_ms = chat.created_ms;
		chats.push_back(chat);
		active_chat_id = chat.id;
		return;
	}
	if (!active_chat_id.is_empty() && _find(active_chat_id) != nullptr) {
		return;
	}
	active_chat_id = chats[0].id;
}

ChatStore::Chat *ChatStore::_find(const String &p_id) {
	Chat *data = chats.ptrw();
	for (int i = 0; i < chats.size(); i++) {
		if (data[i].id == p_id) {
			return &data[i];
		}
	}
	return nullptr;
}

const ChatStore::Chat *ChatStore::_find(const String &p_id) const {
	for (int i = 0; i < chats.size(); i++) {
		if (chats[i].id == p_id) {
			return &chats[i];
		}
	}
	return nullptr;
}

ChatStore::Chat *ChatStore::_find_active() {
	return _find(active_chat_id);
}

const ChatStore::Chat *ChatStore::_find_active() const {
	return _find(active_chat_id);
}

String ChatStore::_next_id() {
	counter++;
	return "chat_" + itos(counter);
}

void ChatStore::_touch(Chat &p_chat) {
	p_chat.updated_ms = _now_ms();
	for (int i = 0; i < chats.size(); i++) {
		if (chats[i].id != p_chat.id) {
			continue;
		}
		const Chat moved = chats[i];
		chats.remove_at(i);
		chats.insert(0, moved);
		return;
	}
}

void ChatStore::_prune() {
	if (chats.size() <= kMaxChats) {
		return;
	}
	Array victims;
	Vector<int> remove_indices;
	for (int i = chats.size() - 1; i >= 0 && chats.size() - remove_indices.size() > kMaxChats; i--) {
		if (chats[i].id == active_chat_id && chats.size() > 1) {
			continue;
		}
		remove_indices.push_back(i);
		victims.push_back(_chat_public(chats[i]));
	}
	if (remove_indices.is_empty()) {
		return;
	}
	// Never delete an over-cap conversation before its JSON copy is safely in
	// the archive. If the archive cannot be written, keep the extra chats and
	// try again on the next create.
	if (!_archive_chats(victims)) {
		return;
	}
	for (int i = 0; i < remove_indices.size(); i++) {
		chats.remove_at(remove_indices[i]);
	}
}

bool ChatStore::_archive_chats(const Array &p_chats) {
	if (p_chats.is_empty()) {
		return true;
	}
	const String archive_path = "user://agent_chats_archive.json";
	Array archived;
	if (FileAccess::exists(archive_path)) {
		const String text = FileAccess::get_file_as_string(archive_path);
		JSON json;
		bool valid = false;
		if (json.parse(text) == OK && json.get_data().get_type() == Variant::DICTIONARY) {
			const Variant raw = Dictionary(json.get_data()).get("archived", Variant());
			if (raw.get_type() == Variant::ARRAY) {
				archived = raw;
				valid = true;
			}
		}
		if (!valid) {
			_quarantine(archive_path);
		}
	}
	for (int i = 0; i < p_chats.size(); i++) {
		archived.push_back(p_chats[i]);
	}
	while (archived.size() > kMaxArchivedChats) {
		archived.remove_at(0);
	}
	Dictionary root;
	root["version"] = 1;
	root["archived_at_ms"] = int64_t(_now_ms());
	root["archived"] = archived;
	return _write_json_atomic(archive_path, root);
}

String ChatStore::_title_from_messages(const Array &p_messages) {
	for (int i = 0; i < p_messages.size(); i++) {
		if (p_messages[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = p_messages[i];
		if (_role_of(message) != "user") {
			continue;
		}
		String text = message_content_text(message.get("content", Variant()), String());
		text = text.strip_edges().replace("\r", " ").replace("\n", " ");
		if (text.is_empty()) {
			return TTR("New Chat");
		}
		return text.length() > 36 ? text.substr(0, 36) : text;
	}
	return TTR("New Chat");
}

bool ChatStore::_has_tool_result(const Array &p_messages, int p_assistant_index, const String &p_call_id) {
	for (int i = p_assistant_index + 1; i < p_messages.size(); i++) {
		if (p_messages[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = p_messages[i];
		if (_role_of(message) == "tool" && String(message.get("tool_call_id", "")) == p_call_id) {
			return true;
		}
	}
	return false;
}

void ChatStore::_trim_incomplete_tail(Array &r_messages) {
	while (!r_messages.is_empty()) {
		const int last = r_messages.size() - 1;
		if (r_messages[last].get_type() != Variant::DICTIONARY) {
			r_messages.remove_at(last);
			continue;
		}
		const Dictionary message = r_messages[last];
		const String role = _role_of(message);
		if (role == "tool" || role == "assistant") {
			int assistant_index = last;
			while (assistant_index >= 0 && r_messages[assistant_index].get_type() == Variant::DICTIONARY &&
					_role_of(Dictionary(r_messages[assistant_index])) == "tool") {
				assistant_index--;
			}
			if (assistant_index < 0 || r_messages[assistant_index].get_type() != Variant::DICTIONARY ||
					_role_of(Dictionary(r_messages[assistant_index])) != "assistant") {
				// An orphan tool message has no call to pair with; it cannot be
				// repaired into a valid request, so drop only that message.
				r_messages.remove_at(last);
				continue;
			}
			const Dictionary assistant = r_messages[assistant_index];
			const Variant raw_calls = assistant.get("tool_calls", Variant());
			if (raw_calls.get_type() != Variant::ARRAY || Array(raw_calls).is_empty()) {
				if (role == "tool") {
					r_messages.remove_at(last);
					continue;
				}
				break;
			}
			const Array calls = raw_calls;
			bool complete = true;
			for (int c = 0; c < calls.size(); c++) {
				if (calls[c].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const String call_id = String(Dictionary(calls[c]).get("id", ""));
				if (!call_id.is_empty() && !_has_tool_result(r_messages, assistant_index, call_id)) {
					complete = false;
					break;
				}
			}
			if (complete) {
				break;
			}
			// dsh closes every open call with an explicit outcome instead of
			// deleting the assistant turn. Deleting it hides a tool that may
			// already have mutated the project; a synthetic "outcome_unknown"
			// keeps the request valid and tells the next model to re-check.
			for (int c = 0; c < calls.size(); c++) {
				if (calls[c].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary call = calls[c];
				const String call_id = String(call.get("id", ""));
				if (call_id.is_empty() || _has_tool_result(r_messages, assistant_index, call_id)) {
					continue;
				}
				const Dictionary function = call.get("function", Dictionary());
				Dictionary repaired;
				repaired["role"] = "tool";
				repaired["tool_call_id"] = call_id;
				repaired["name"] = String(function.get("name", ""));
				Dictionary payload;
				payload["ok"] = false;
				payload["code"] = "outcome_unknown";
				payload["message"] = "The previous editor session ended before this tool returned. Re-inspect the project state before retrying; the tool may have already changed files or the scene.";
				Dictionary data;
				data["recovered"] = true;
				data["outcome_unknown"] = true;
				data["call_id"] = call_id;
				payload["data"] = data;
				repaired["content"] = JSON::stringify(payload, "", false);
				repaired["recovered"] = true;
				r_messages.push_back(repaired);
			}
			return;
		}
		if (role == "user") {
			r_messages.remove_at(last);
			continue;
		}
		break;
	}
}

Variant ChatStore::_compact_value(const Variant &p_value, int p_depth) {
	if (p_depth > 6) {
		return String("[nested value omitted]");
	}
	if (p_value.get_type() == Variant::STRING) {
		const String text = String(p_value);
		if (text.begins_with("data:") || (text.length() > 10000 && text.find("base64,") >= 0)) {
			return String("[binary data omitted]");
		}
		if (text.length() > kMaxTextChars) {
			return text.substr(0, kMaxTextChars) + String::utf8("\n…[truncated]");
		}
		return text;
	}
	if (p_value.get_type() == Variant::ARRAY) {
		const Array input = p_value;
		Array output;
		for (int i = 0; i < input.size(); i++) {
			if (input[i].get_type() == Variant::DICTIONARY) {
				const Dictionary item = input[i];
				if (String(item.get("type", "")) == "image_url") {
					continue; // inline images are useful to the live model, not to a reopened chat
				}
			}
			output.push_back(_compact_value(input[i], p_depth + 1));
		}
		if (output.is_empty() && !input.is_empty()) {
			output.push_back(String("[image omitted from saved chat]"));
		}
		return output;
	}
	if (p_value.get_type() == Variant::DICTIONARY) {
		const Dictionary input = p_value;
		Dictionary output;
		for (const KeyValue<Variant, Variant> &E : input) {
			if (E.key.get_type() == Variant::STRING && String(E.key) == "url" &&
					E.value.get_type() == Variant::STRING && String(E.value).begins_with("data:")) {
				output[E.key] = String("[binary data omitted]");
				continue;
			}
			output[E.key] = _compact_value(E.value, p_depth + 1);
		}
		return output;
	}
	if (p_value.get_type() == Variant::PACKED_BYTE_ARRAY) {
		return String("[binary data omitted]");
	}
	return p_value;
}

Array ChatStore::_sanitize_roles(const Array &p_roles) {
	Array out;
	for (int i = 0; i < p_roles.size() && out.size() < kMaxRoles; i++) {
		if (p_roles[i].get_type() != Variant::STRING) {
			continue;
		}
		const String role = String(p_roles[i]).strip_edges();
		if (role.is_empty() || role.length() > kMaxRoleChars) {
			continue;
		}
		bool duplicate = false;
		for (int r = 0; r < out.size(); r++) {
			if (String(out[r]) == role) {
				duplicate = true;
				break;
			}
		}
		if (!duplicate) {
			out.push_back(role);
		}
	}
	return out;
}

String ChatStore::_sanitize_effort(const String &p_effort) {
	const String effort = p_effort.strip_edges().to_lower();
	if (effort.is_empty()) {
		return String();
	}
	// Levels are whatever the provider advertises (auto/low/medium/high/xhigh/
	// max/minimal/none or a vendor token), so accept any short plain token and
	// only reject text that would be unsafe to put into a request body.
	for (int i = 0; i < effort.length(); i++) {
		const char32_t c = effort[i];
		const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
		if (!ok) {
			return String();
		}
	}
	if (effort.length() > 32) {
		return String();
	}
	return effort;
}

Array ChatStore::_sanitize_messages(const Array &p_messages) {
	Array out;
	bool system_seen = false;
	for (int i = 0; i < p_messages.size(); i++) {
		if (p_messages[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary input = p_messages[i];
		const String role = _role_of(input);
		if (role != "system" && role != "user" && role != "assistant" && role != "tool") {
			continue;
		}
		if (role == "system") {
			if (system_seen) {
				continue;
			}
			system_seen = true;
		}
		Dictionary message = input;
		if (message.has("content")) {
			message["content"] = _compact_value(message["content"], 0);
		}
		// G279 follow-up: older builds could save a tool result cut mid-JSON.
		// Reopening the chat then re-parsed it on every llm_configure and
		// spammed "Unterminated string". Keep the visible preview but make the
		// stored content a valid envelope again.
		if (role == "tool" && message.get("content", Variant()).get_type() == Variant::STRING) {
			const String content = message["content"];
			if (content.begins_with("{") || content.begins_with("[")) {
				JSON json;
				if (json.parse(content) != OK) {
					Dictionary recovered;
					recovered["ok"] = false;
					recovered["recovered"] = true;
					recovered["note"] = TTR("Historical tool result was truncated when saved; the beginning is kept as a preview. Re-run the tool for the full result.");
					recovered["preview"] = content.substr(0, 2000);
					message["content"] = JSON::stringify(recovered, "", false);
				}
			}
		}
		if (message.has("tool_calls") && message["tool_calls"].get_type() == Variant::ARRAY) {
			message["tool_calls"] = _compact_value(message["tool_calls"], 0);
		}
		out.push_back(message);
	}
	_trim_incomplete_tail(out);
	if (out.size() > kMaxMessages) {
		Array capped;
		int start = out.size() - kMaxMessages;
		if (!out.is_empty() && out[0].get_type() == Variant::DICTIONARY &&
				_role_of(Dictionary(out[0])) == "system") {
			capped.push_back(out[0]);
			start = out.size() - (kMaxMessages - 1);
		}
		while (start < out.size() && out[start].get_type() == Variant::DICTIONARY &&
				_role_of(Dictionary(out[start])) == "tool") {
			start++;
		}
		for (int i = start; i < out.size(); i++) {
			capped.push_back(out[i]);
		}
		_trim_incomplete_tail(capped);
		out = capped;
	}
	return out;
}

Dictionary ChatStore::_sanitize_project_preferences(const Dictionary &p_preferences) {
	Dictionary out;
	for (const KeyValue<Variant, Variant> &E : p_preferences) {
		if (out.size() >= 32 || E.key.get_type() != Variant::STRING) {
			continue;
		}
		const String key = String(E.key).strip_edges();
		if (key.is_empty() || key.length() > 64 || E.value.get_type() != Variant::STRING) {
			continue;
		}
		String value = String(E.value).strip_edges();
		if (value.length() > 256) {
			value = value.substr(0, 256);
		}
		out[key] = value;
	}
	return out;
}

Dictionary ChatStore::_sanitize_team(const Dictionary &p_team) {
	Dictionary out;
	out["auto_resume"] = bool(p_team.get("auto_resume", true));
	const Variant raw_tasks = p_team.get("tasks", Variant());
	if (raw_tasks.get_type() != Variant::ARRAY) {
		return out;
	}
	const Array tasks = raw_tasks;
	Array history;
	Array queue;
	for (int i = 0; i < tasks.size(); i++) {
		if (tasks[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary input = tasks[i];
		Dictionary task;
		task["id"] = String(input.get("id", "")).substr(0, 120);
		task["child_id"] = String(input.get("child_id", "")).substr(0, 120);
		task["previous_child_id"] = String(input.get("previous_child_id", "")).substr(0, 120);
		task["role"] = String(input.get("role", "")).substr(0, kMaxRoleChars);
		task["role_label"] = String(input.get("role_label", "")).substr(0, 120);
		String text = String(input.get("task", ""));
		if (text.length() > kMaxTeamTaskChars) {
			text = text.substr(0, kMaxTeamTaskChars) + String::utf8("\n…[truncated]");
		}
		task["task"] = text;
		String display_task = String(input.get("display_task", text));
		if (display_task.length() > kMaxTeamTaskChars) {
			display_task = display_task.substr(0, kMaxTeamTaskChars) + String::utf8("\n…[truncated]");
		}
		task["display_task"] = display_task;
		String result = String(input.get("text", ""));
		if (result.length() > kMaxTeamTaskChars) {
			result = result.substr(0, kMaxTeamTaskChars) + String::utf8("\n…[truncated]");
		}
		task["text"] = result;
		task["status"] = String(input.get("status", "")).substr(0, 40);
		task["error"] = String(input.get("error", "")).substr(0, 1000);
		task["steps"] = int(input.get("steps", 0));
		task["max_steps"] = int(input.get("max_steps", 0));
		task["tool_calls"] = int(input.get("tool_calls", 0));
		task["started_ms"] = int64_t(input.get("started_ms", 0));
		task["ended_ms"] = int64_t(input.get("ended_ms", 0));
		task["elapsed_ms"] = int64_t(input.get("elapsed_ms", 0));
		task["created_ms"] = int64_t(input.get("created_ms", 0));
		task["queued_ms"] = int64_t(input.get("queued_ms", 0));
		task["attempts"] = int(input.get("attempts", 0));
		task["resume_count"] = int(input.get("resume_count", 0));
		task["timeout_ms"] = int64_t(input.get("timeout_ms", 60000));
		task["session_id"] = String(input.get("session_id", "")).substr(0, 128);
		task["write"] = bool(input.get("write", false));
		Array tools;
		const Variant raw_tools = input.get("write_tools", Variant());
		if (raw_tools.get_type() == Variant::ARRAY) {
			const Array source = raw_tools;
			for (int t = 0; t < source.size() && tools.size() < 32; t++) {
				if (source[t].get_type() == Variant::STRING) {
					tools.push_back(String(source[t]).substr(0, 200));
				}
			}
		}
		task["write_tools"] = tools;
		Array paths;
		const Variant raw_paths = input.get("write_paths", Variant());
		if (raw_paths.get_type() == Variant::ARRAY) {
			const Array source = raw_paths;
			for (int p = 0; p < source.size() && paths.size() < 32; p++) {
				if (source[p].get_type() == Variant::STRING) {
					paths.push_back(String(source[p]).substr(0, 400));
				}
			}
		}
		task["write_paths"] = paths;
		Array recent;
		const Variant raw_recent = input.get("recent_tools", Variant());
		if (raw_recent.get_type() == Variant::ARRAY) {
			const Array source = raw_recent;
			for (int r = 0; r < source.size() && recent.size() < 24; r++) {
				if (source[r].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary call = source[r];
				Dictionary out_call;
				out_call["name"] = String(call.get("name", "")).substr(0, 120);
				out_call["ok"] = bool(call.get("ok", false));
				out_call["code"] = String(call.get("code", "")).substr(0, 80);
				out_call["message"] = String(call.get("message", "")).substr(0, 400);
				out_call["ms"] = int(call.get("ms", 0));
				recent.push_back(out_call);
			}
		}
		task["recent_tools"] = recent;
		if (String(task.get("status", "")) == "queued") {
			queue.push_back(task);
		} else {
			history.push_back(task);
		}
	}
	const int history_start = history.size() > kMaxTeamTasks ? history.size() - kMaxTeamTasks : 0;
	const int queue_start = queue.size() > kMaxTeamQueued ? queue.size() - kMaxTeamQueued : 0;
	Array kept;
	for (int i = history_start; i < history.size(); i++) {
		kept.push_back(history[i]);
	}
	for (int i = queue_start; i < queue.size(); i++) {
		kept.push_back(queue[i]);
	}
	out["tasks"] = kept;
	return out;
}

Dictionary ChatStore::_sanitize_tool_preferences(const Dictionary &p_preferences) {
	Dictionary out;
	for (const KeyValue<Variant, Variant> &E : p_preferences) {
		if (out.size() >= 64 || E.key.get_type() != Variant::STRING || E.value.get_type() != Variant::STRING) {
			continue;
		}
		const String tool = String(E.key).strip_edges();
		const String mode = String(E.value).strip_edges().to_lower();
		if (tool.is_empty() || tool.length() > 120 || (mode != "allow" && mode != "deny")) {
			continue;
		}
		out[tool] = mode;
	}
	return out;
}

Array ChatStore::_sanitize_approvals(const Array &p_approvals) {
	Array out;
	for (int i = 0; i < p_approvals.size() && out.size() < kMaxApprovals; i++) {
		if (p_approvals[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary input = p_approvals[i];
		Dictionary record;
		record["tool"] = String(input.get("tool", "")).substr(0, 120);
		record["args"] = _compact_value(input.get("args", Dictionary()), 0);
		record["call_id"] = String(input.get("call_id", "")).substr(0, 120);
		record["approved"] = bool(input.get("approved", false));
		String reason = String(input.get("reason", ""));
		if (reason.length() > 1000) {
			reason = reason.substr(0, 1000);
		}
		record["reason"] = reason;
		const String preference = String(input.get("preference", "")).strip_edges().to_lower();
		record["preference"] = (preference == "allow" || preference == "deny") ? preference : String();
		record["at_ms"] = int64_t(input.get("at_ms", 0));
		record["at_unix_ms"] = int64_t(input.get("at_unix_ms", 0));
		out.push_back(record);
	}
	return out;
}

Dictionary ChatStore::_chat_meta(const Chat &p_chat) const {
	Dictionary out;
	out["id"] = p_chat.id;
	out["title"] = p_chat.title;
	out["model"] = p_chat.model;
	out["reasoning_effort"] = p_chat.reasoning_effort;
	out["provider"] = p_chat.provider;
	out["role"] = p_chat.roles.is_empty() ? String() : String(p_chat.roles[0]);
	out["roles"] = p_chat.roles.duplicate(true);
	out["created"] = int64_t(p_chat.created_ms);
	out["updated"] = int64_t(p_chat.updated_ms);
	out["message_count"] = p_chat.messages.size();
	out["approval_count"] = p_chat.approvals.size();
	out["preference_count"] = p_chat.tool_preferences.size();
	out["plan_mode"] = p_chat.plan_mode;
	const Variant team_tasks = p_chat.team.get("tasks", Variant());
	out["team_task_count"] = team_tasks.get_type() == Variant::ARRAY ? Array(team_tasks).size() : 0;
	out["active"] = p_chat.id == active_chat_id;
	return out;
}

Dictionary ChatStore::_chat_public(const Chat &p_chat) const {
	Dictionary out = _chat_meta(p_chat);
	out["messages"] = p_chat.messages.duplicate(true);
	out["approvals"] = p_chat.approvals.duplicate(true);
	out["tool_preferences"] = p_chat.tool_preferences.duplicate(true);
	out["plan_mode"] = p_chat.plan_mode;
	out["plan_mode_preferences"] = p_chat.plan_mode_preferences.duplicate(true);
	out["team"] = p_chat.team.duplicate(true);
	return out;
}

Array ChatStore::list_chats() const {
	Array out;
	for (int i = 0; i < chats.size(); i++) {
		out.push_back(_chat_meta(chats[i]));
	}
	return out;
}

Dictionary ChatStore::active_chat() const {
	const Chat *chat = _find_active();
	return chat == nullptr ? Dictionary() : _chat_public(*chat);
}

String ChatStore::active_title() const {
	const Chat *chat = _find_active();
	return chat == nullptr ? TTR("New Chat") : chat->title;
}

String ChatStore::title_of(const String &p_id) const {
	const Chat *chat = _find(p_id);
	return chat == nullptr ? String() : chat->title;
}

String ChatStore::model_of(const String &p_id) const {
	const Chat *chat = _find(p_id);
	return chat == nullptr ? String() : chat->model;
}

String ChatStore::provider_of(const String &p_id) const {
	const Chat *chat = _find(p_id);
	return chat == nullptr ? String() : chat->provider;
}

String ChatStore::reasoning_effort_of(const String &p_id) const {
	const Chat *chat = _find(p_id);
	return chat == nullptr ? String() : chat->reasoning_effort;
}

bool ChatStore::plan_mode_of(const String &p_id) const {
	const Chat *chat = _find(p_id);
	return chat != nullptr && chat->plan_mode;
}

void ChatStore::set_plan_mode(const String &p_id, bool p_enabled) {
	Chat *chat = _find(p_id);
	if (chat == nullptr) {
		return;
	}
	if (p_enabled) {
		if (!chat->plan_mode) {
			// Remember what the user had before the sweep, once per entry.
			chat->plan_mode_preferences = chat->tool_preferences.duplicate(true);
		}
		chat->plan_mode = true;
	} else {
		if (chat->plan_mode) {
			chat->tool_preferences = chat->plan_mode_preferences.duplicate(true);
			chat->plan_mode_preferences = Dictionary();
		}
		chat->plan_mode = false;
	}
	chat->updated_ms = _now_ms();
	save();
}

String ChatStore::role_of(const String &p_id) const {
	const Chat *chat = _find(p_id);
	return chat == nullptr || chat->roles.is_empty() ? String() : String(chat->roles[0]);
}

Array ChatStore::roles_of(const String &p_id) const {
	const Chat *chat = _find(p_id);
	return chat == nullptr ? Array() : chat->roles.duplicate(true);
}

String ChatStore::active_role() const {
	const Chat *chat = _find_active();
	return chat == nullptr || chat->roles.is_empty() ? String() : String(chat->roles[0]);
}

Array ChatStore::active_roles() const {
	const Chat *chat = _find_active();
	return chat == nullptr ? Array() : chat->roles.duplicate(true);
}

Array ChatStore::active_messages() const {
	const Chat *chat = _find_active();
	return chat == nullptr ? Array() : chat->messages.duplicate(true);
}

Array ChatStore::active_approvals() const {
	const Chat *chat = _find_active();
	return chat == nullptr ? Array() : chat->approvals.duplicate(true);
}

Dictionary ChatStore::active_tool_preferences() const {
	const Chat *chat = _find_active();
	return chat == nullptr ? Dictionary() : chat->tool_preferences.duplicate(true);
}

Array ChatStore::messages_of(const String &p_id) const {
	const Chat *chat = _find(p_id);
	return chat == nullptr ? Array() : chat->messages.duplicate(true);
}

Array ChatStore::approvals_of(const String &p_id) const {
	const Chat *chat = _find(p_id);
	return chat == nullptr ? Array() : chat->approvals.duplicate(true);
}

Dictionary ChatStore::tool_preferences_of(const String &p_id) const {
	const Chat *chat = _find(p_id);
	return chat == nullptr ? Dictionary() : chat->tool_preferences.duplicate(true);
}

Dictionary ChatStore::team_state_of(const String &p_id) const {
	const Chat *chat = _find(p_id);
	return chat == nullptr ? Dictionary() : chat->team.duplicate(true);
}

Dictionary ChatStore::project_preferences() const {
	return project_prefs.duplicate(true);
}

String ChatStore::create_chat(const String &p_title, const Array &p_roles) {
	Chat chat;
	chat.id = _next_id();
	chat.title = p_title.strip_edges().is_empty() ? TTR("New Chat") : p_title.strip_edges();
	if (chat.title.length() > 48) {
		chat.title = chat.title.substr(0, 48);
	}
	chat.roles = _sanitize_roles(p_roles);
	chat.created_ms = _now_ms();
	chat.updated_ms = chat.created_ms;
	chats.insert(0, chat);
	active_chat_id = chat.id;
	_prune();
	save();
	return chat.id;
}

bool ChatStore::select_chat(const String &p_id) {
	if (_find(p_id) == nullptr) {
		return false;
	}
	active_chat_id = p_id;
	save();
	return true;
}

bool ChatStore::rename_chat(const String &p_id, const String &p_title) {
	Chat *chat = _find(p_id);
	if (chat == nullptr) {
		return false;
	}
	String title = p_title.strip_edges().replace("\r", " ").replace("\n", " ");
	if (title.is_empty()) {
		title = TTR("New Chat");
	}
	if (title.length() > 48) {
		title = title.substr(0, 48);
	}
	chat->title = title;
	_touch(*chat);
	save();
	return true;
}

bool ChatStore::set_model(const String &p_id, const String &p_model) {
	Chat *chat = _find(p_id);
	if (chat == nullptr) {
		return false;
	}
	String model = p_model.strip_edges();
	if (model.length() > kMaxModelChars) {
		model = model.substr(0, kMaxModelChars);
	}
	if (chat->model == model) {
		return true;
	}
	chat->model = model;
	_touch(*chat);
	save();
	return true;
}

bool ChatStore::set_reasoning_effort(const String &p_id, const String &p_effort) {
	Chat *chat = _find(p_id);
	if (chat == nullptr) {
		return false;
	}
	const String effort = _sanitize_effort(p_effort);
	if (chat->reasoning_effort == effort) {
		return true;
	}
	chat->reasoning_effort = effort;
	_touch(*chat);
	save();
	return true;
}

bool ChatStore::set_provider(const String &p_id, const String &p_provider) {
	Chat *chat = _find(p_id);
	if (chat == nullptr) {
		return false;
	}
	String provider = p_provider.strip_edges();
	if (provider.length() > 64) {
		provider = provider.substr(0, 64);
	}
	if (chat->provider == provider) {
		return true;
	}
	chat->provider = provider;
	_touch(*chat);
	save();
	return true;
}

bool ChatStore::set_selection(const String &p_id, const String &p_provider, const String &p_model, const String &p_effort) {
	Chat *chat = _find(p_id);
	if (chat == nullptr) {
		return false;
	}
	String provider = p_provider.strip_edges();
	if (provider.length() > 64) {
		provider = provider.substr(0, 64);
	}
	String model = p_model.strip_edges();
	if (model.length() > kMaxModelChars) {
		model = model.substr(0, kMaxModelChars);
	}
	const String effort = _sanitize_effort(p_effort);
	if (chat->provider == provider && chat->model == model && chat->reasoning_effort == effort) {
		return true;
	}
	// One write for the whole triple, the way dsh commits a selection atomically.
	chat->provider = provider;
	chat->model = model;
	chat->reasoning_effort = effort;
	_touch(*chat);
	save();
	return true;
}

bool ChatStore::set_role(const String &p_id, const String &p_role) {
	Array roles;
	if (!p_role.strip_edges().is_empty()) {
		roles.push_back(p_role.strip_edges());
	}
	return set_roles(p_id, roles);
}

bool ChatStore::set_roles(const String &p_id, const Array &p_roles) {
	Chat *chat = _find(p_id);
	if (chat == nullptr) {
		return false;
	}
	const Array roles = _sanitize_roles(p_roles);
	if (chat->roles == roles) {
		return true;
	}
	chat->roles = roles;
	_touch(*chat);
	save();
	return true;
}

bool ChatStore::delete_chat(const String &p_id) {
	// Keep at least one durable conversation so the Workbench always has a target
	// for new turns and the active pointer never becomes dangling.
	if (chats.size() <= 1) {
		return false;
	}
	for (int i = 0; i < chats.size(); i++) {
		if (chats[i].id != p_id) {
			continue;
		}
		const bool was_active = p_id == active_chat_id;
		chats.remove_at(i);
		if (was_active) {
			active_chat_id = chats.is_empty() ? String() : chats[0].id;
		}
		save();
		return true;
	}
	return false;
}

void ChatStore::set_active_messages(const Array &p_messages) {
	set_messages(active_chat_id, p_messages);
}

void ChatStore::set_active_approvals(const Array &p_approvals) {
	set_approvals(active_chat_id, p_approvals);
}

void ChatStore::set_active_tool_preferences(const Dictionary &p_preferences) {
	set_tool_preferences(active_chat_id, p_preferences);
}

void ChatStore::set_messages(const String &p_id, const Array &p_messages) {
	Chat *chat = _find(p_id);
	if (chat == nullptr) {
		return;
	}
	const String derived_title = _title_from_messages(p_messages);
	chat->messages = _sanitize_messages(p_messages);
	// The placeholder is stored in English, while TTR may return the localized
	// label. Treat both (and the legacy Chinese value) as "unnamed" so a real
	// request replaces the header/history title on every locale.
	if (chat->title.is_empty() || chat->title == "New Chat" ||
			chat->title == TTR("New Chat") || chat->title == "新会话") {
		chat->title = derived_title;
	}
	_touch(*chat);
	save();
}

bool ChatStore::auto_title_from_text(const String &p_id, const String &p_text) {
	Chat *chat = _find(p_id);
	if (chat == nullptr) {
		return false;
	}
	if (!(chat->title.is_empty() || chat->title == "New Chat" ||
				chat->title == TTR("New Chat") || chat->title == "新会话")) {
		return false;
	}
	const String text = p_text.strip_edges().replace("\r", " ").replace("\n", " ");
	if (text.is_empty()) {
		return false;
	}
	chat->title = text.length() > 36 ? text.substr(0, 36) : text;
	_touch(*chat);
	save();
	return true;
}

void ChatStore::set_approvals(const String &p_id, const Array &p_approvals) {
	Chat *chat = _find(p_id);
	if (chat == nullptr) {
		return;
	}
	chat->approvals = _sanitize_approvals(p_approvals);
	_touch(*chat);
	save();
}

void ChatStore::set_tool_preferences(const String &p_id, const Dictionary &p_preferences) {
	Chat *chat = _find(p_id);
	if (chat == nullptr) {
		return;
	}
	chat->tool_preferences = _sanitize_tool_preferences(p_preferences);
	_touch(*chat);
	save();
}

void ChatStore::set_team_state(const String &p_id, const Dictionary &p_team) {
	Chat *chat = _find(p_id);
	if (chat == nullptr) {
		return;
	}
	chat->team = _sanitize_team(p_team);
	_touch(*chat);
	save();
}

void ChatStore::set_project_preferences(const Dictionary &p_preferences) {
	project_prefs = _sanitize_project_preferences(p_preferences);
	save();
}

void ChatStore::clear_active_messages() {
	clear_messages(active_chat_id);
}

void ChatStore::clear_messages(const String &p_id) {
	Chat *chat = _find(p_id);
	if (chat == nullptr) {
		return;
	}
	chat->messages.clear();
	chat->approvals.clear();
	chat->tool_preferences.clear();
	chat->team.clear();
	chat->title = TTR("New Chat");
	_touch(*chat);
	save();
}

bool ChatStore::_write_json_atomic(const String &p_path, const Dictionary &p_root) {
	const String tmp = p_path + ".tmp";
	Ref<FileAccess> file = FileAccess::open(tmp, FileAccess::WRITE);
	if (file.is_null()) {
		return false;
	}
	// Compact JSON: the store is a machine-read cache, and pretty-printing a
	// hundred transcripts on every flush cost far more than the bytes saved.
	const String payload = JSON::stringify(p_root);
	g_store_write_count.fetch_add(1, std::memory_order_relaxed);
	g_store_written_bytes.fetch_add(payload.to_utf8_buffer().size(), std::memory_order_relaxed);
	file->store_string(payload);
	file->flush();
	file->close();

	// The backup is the previous file itself, moved aside by one atomic rename
	// rather than copied into backup.tmp: a rename can never expose a
	// half-written backup, and it does not rewrite the whole database twice.
	const String backup = p_path + ".bak";
	if (FileAccess::exists(backup)) {
		DirAccess::remove_absolute(backup);
	}
	if (FileAccess::exists(p_path)) {
		if (DirAccess::rename_absolute(p_path, backup) != OK) {
			DirAccess::remove_absolute(tmp);
			return false;
		}
	}
	if (DirAccess::rename_absolute(tmp, p_path) != OK) {
		if (FileAccess::exists(backup) && !FileAccess::exists(p_path)) {
			DirAccess::rename_absolute(backup, p_path);
		}
		DirAccess::remove_absolute(tmp);
		return false;
	}
	return true;
}

void ChatStore::save() const {
	if (path.is_empty()) {
		return;
	}
	dirty = true;
	const uint64_t now_ms = _now_ms();
	// The window is wall clock: a clock jump backwards must not stall saves
	// forever, so anything outside [last, last + interval) writes right away.
	if (last_save_ms != 0 && now_ms >= last_save_ms && now_ms - last_save_ms < kSaveIntervalMs) {
		return;
	}
	flush();
}

void ChatStore::tick() const {
	if (!dirty || path.is_empty()) {
		return;
	}
	const uint64_t now_ms = _now_ms();
	if (last_save_ms != 0 && now_ms >= last_save_ms && now_ms - last_save_ms < kSaveIntervalMs) {
		return;
	}
	flush();
}

void ChatStore::flush() const {
	if (path.is_empty()) {
		return;
	}
	dirty = false;
	last_save_ms = _now_ms();
	Dictionary root;
	root["version"] = 2;
	root["project_root"] = project_root;
	root["project_identity"] = project_identity;
	root["active_id"] = active_chat_id;
	root["counter"] = int64_t(counter);
	root["project_preferences"] = project_prefs.duplicate(true);
	Array stored_chats;
	for (int i = 0; i < chats.size(); i++) {
		stored_chats.push_back(_chat_public(chats[i]));
	}
	root["chats"] = stored_chats;
	if (!_write_json_atomic(path, root)) {
		// Keep the store dirty so the next tick retries the write.
		dirty = true;
	}
}

Dictionary ChatStore::write_stats() {
	Dictionary out;
	out["writes"] = int(g_store_write_count.load(std::memory_order_relaxed));
	out["bytes"] = int64_t(g_store_written_bytes.load(std::memory_order_relaxed));
	return out;
}

void ChatStore::reset_write_stats() {
	g_store_write_count.store(0, std::memory_order_relaxed);
	g_store_written_bytes.store(0, std::memory_order_relaxed);
}

} // namespace agent
