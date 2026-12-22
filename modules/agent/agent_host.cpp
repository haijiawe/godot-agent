#include "agent_host.h"
#include "llm/message_content_util.h"

#include <cstring>

#include "core/agent_metrics.h"
#include "core/agent_prompt.h"
#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/core_bind.h"
#include "core/error/error_macros.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/io/json.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/message_queue.h"
#include "core/object/undo_redo.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/variant/array.h"
#include "core/errors.h"
#include "exec/exec_tools.h"
#include "external/external_server.h"
#include "logs/log_tail.h"
#include "llm/llm_providers.h"
#include "project/acceptance.h"
#include "plugins/plugin_tools.h"
#include "register_tools.h"
#include "runtime/runtime_manager.h"
#include "scene/scene_query.h"
#include "visual/editor_presentation.h"
#include "visual/execution_presentation.h"
#include "visual/preview_service.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "servers/display/display_server.h"
#include "workspace/text.h"
#include "workspace/editor_file_sync.h"
#include "workspace/workspace_util.h"
#include "sandbox/sandbox.h"
#include "schedule/schedule_rule.h"
#include "schedule/schedule_store.h"
#include "skill/bundled_skills.h"
#include "skill/skill_bundled.h"
#include "skill/skill_tools.h"

#ifdef TOOLS_ENABLED
#include "editor/docks/editor_dock_manager.h"
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/scene/editor_scene_tabs.h"
#include "editor/script/script_editor_plugin.h"
#include "editor/settings/editor_settings.h"
#include "editor/editor_undo_redo_manager.h"
#include "ui/dock/agent_dock.h"
#endif

namespace agent {

AgentHost *AgentHost::singleton = nullptr;

namespace {

// A writing team member that is given fewer steps than this cannot finish: one
// step to orient, one call per file, one read-back. Team runs that asked for 4
// ended with the member cancelled and an empty project.
constexpr int kMinWriteChildSteps = 16;

// g296: a read-only member's tool list is short because of its own grant. The
// lead read "the write tools do not exist" as a broken tool surface and spent
// the rest of the turn re-dispatching. Say this wherever a member result lands.
String _readonly_scope_note() {
	return agent_prompt("这个成员是只读的：它的工具列表按写权限过滤过，它说“没有写工具”只说明它的授权，不说明系统能力。需要落盘就用 write=true 重新派。",
			"This member is read-only: its tool list is filtered by its grant, so \"no write tools\" describes its permissions, not the system. Dispatch again with write=true when files must land.");
}

String _user_attachment_mime(const String &p_path) {
	const String ext = p_path.get_extension().to_lower();
	if (ext == "png") {
		return "image/png";
	}
	if (ext == "jpg" || ext == "jpeg") {
		return "image/jpeg";
	}
	if (ext == "webp") {
		return "image/webp";
	}
	if (ext == "pdf") {
		return "application/pdf";
	}
	if (ext == "wav") {
		return "audio/wav";
	}
	if (ext == "mp3") {
		return "audio/mpeg";
	}
	if (ext == "mp4" || ext == "m4v") {
		return "video/mp4";
	}
	if (ext == "webm") {
		return "video/webm";
	}
	if (ext == "mov") {
		return "video/quicktime";
	}
	return String();
}

String _user_attachment_kind(const String &p_mime, const String &p_path, const String &p_hint) {
	if (p_hint == "image" || p_hint == "audio" || p_hint == "pdf" || p_hint == "video") {
		return p_hint;
	}
	if (p_mime.begins_with("image/")) {
		return "image";
	}
	if (p_mime.begins_with("audio/")) {
		return "audio";
	}
	if (p_mime == "application/pdf") {
		return "pdf";
	}
	if (p_mime.begins_with("video/")) {
		return "video";
	}
	return String();
}

String _user_audio_format(const String &p_mime, const String &p_path) {
	const String ext = p_path.get_extension().to_lower();
	if (ext == "wav" || p_mime == "audio/wav") {
		return "wav";
	}
	if (ext == "mp3" || p_mime == "audio/mpeg") {
		return "mp3";
	}
	return String();
}

Array _normalize_user_attachment_args(const Array &p_attachments) {
	Array out;
	for (int i = 0; i < p_attachments.size() && out.size() < 8; i++) {
		String path;
		String base64;
		String mime;
		String kind_hint;
		String filename;
		String format;
		int width = 0;
		int height = 0;
		if (p_attachments[i].get_type() == Variant::STRING) {
			path = String(p_attachments[i]).strip_edges();
		} else if (p_attachments[i].get_type() == Variant::DICTIONARY) {
			const Dictionary raw = p_attachments[i];
			path = String(raw.get("path", "")).strip_edges();
			base64 = String(raw.get("base64", "")).strip_edges();
			mime = String(raw.get("mime", "")).strip_edges().to_lower();
			filename = String(raw.get("filename", "")).strip_edges();
			format = String(raw.get("format", "")).strip_edges().to_lower();
			kind_hint = String(raw.get("kind", "")).strip_edges().to_lower();
			const String type_value = String(raw.get("type", "")).strip_edges().to_lower();
			if (!type_value.is_empty()) {
				if (type_value.contains("/")) {
					if (mime.is_empty()) {
						mime = type_value;
					}
				} else if (kind_hint.is_empty()) {
					kind_hint = type_value;
				}
			}
			width = int(raw.get("width", 0));
			height = int(raw.get("height", 0));
		} else {
			continue;
		}
		if (path.begins_with("res://") || path.begins_with("user://")) {
			path = path.simplify_path();
		} else if (!path.is_empty() && !path.contains(":")) {
			path = "res://" + path;
		}
		if (mime.is_empty() && !path.is_empty()) {
			mime = _user_attachment_mime(path);
		}
		String kind = _user_attachment_kind(mime, path, kind_hint);
		if (kind.is_empty()) {
			continue;
		}
		if (mime.is_empty()) {
			if (kind == "image") {
				mime = "image/png";
			} else if (kind == "audio") {
				mime = "audio/wav";
			} else if (kind == "pdf") {
				mime = "application/pdf";
			} else if (kind == "video") {
				mime = "video/mp4";
			}
		}
		if (kind == "audio") {
			if (format.is_empty()) {
				format = _user_audio_format(mime, path);
			}
			if (format != "wav" && format != "mp3") {
				continue;
			}
		}
		if (filename.is_empty() && !path.is_empty()) {
			filename = path.get_file();
		}
		const int64_t raw_limit = kind == "image" ? 8 * 1024 * 1024 : 16 * 1024 * 1024;
		const int64_t base64_limit = kind == "image" ? 12 * 1024 * 1024 : 24 * 1024 * 1024;
		if (base64.is_empty()) {
			if (path.is_empty()) {
				continue;
			}
			Error error = OK;
			const Vector<uint8_t> bytes = FileAccess::get_file_as_bytes(path, &error);
			if (error != OK || bytes.is_empty() || int64_t(bytes.size()) > raw_limit) {
				continue;
			}
			base64 = CoreBind::Marshalls::get_singleton()->raw_to_base64(bytes);
			if (kind == "image" && (width <= 0 || height <= 0)) {
				const Ref<Image> image = Image::load_from_file(path);
				if (image.is_valid()) {
					width = image->get_width();
					height = image->get_height();
				}
			}
		}
		if (base64.is_empty() || int64_t(base64.length()) > base64_limit) {
			continue;
		}
		Dictionary item;
		item["kind"] = kind;
		item["path"] = path;
		item["mime"] = mime;
		item["base64"] = base64;
		if (!filename.is_empty()) {
			item["filename"] = filename;
		}
		if (!format.is_empty()) {
			item["format"] = format;
		}
		if (kind == "image" && width > 0 && height > 0) {
			item["width"] = width;
			item["height"] = height;
		}
		out.push_back(item);
	}
	return out;
}

} // namespace

namespace {

String _team_name_for_preset(const String &p_preset) {
	if (p_preset == "godot-engine-team") {
		return TTR("Godot Engine Team");
	}
	if (p_preset == "godot-game-team") {
		return TTR("Game R&D Team");
	}
	if (p_preset == "godot-team") {
		return TTR("Game Production Team");
	}
	return p_preset.is_empty() ? TTR("Project Team") : p_preset;
}

String _team_status_label(const String &p_status) {
	if (p_status == "running") {
		return TTR("Running");
	}
	if (p_status == "done") {
		return TTR("Done");
	}
	if (p_status == "failed") {
		return TTR("Failed");
	}
	if (p_status == "timeout") {
		return TTR("Timed Out");
	}
	if (p_status == "cancelled") {
		return TTR("Canceled");
	}
	if (p_status == "interrupted") {
		return TTR("Interrupted");
	}
	return p_status.is_empty() ? TTR("Standby") : p_status;
}

String _normalize_write_prefix(const String &p_path) {
	String prefix = p_path.strip_edges().replace("\\", "/");
	if (prefix == "res://" || prefix == "user://") {
		return prefix;
	}
	if (!prefix.ends_with("/")) {
		prefix += "/";
	}
	return prefix;
}

bool _path_inside_write_scope(const String &p_path, const Array &p_scope) {
	const String normalized_path = p_path.replace("\\", "/");
	// A lexical prefix check alone would let `res://scope/../outside` pass.
	// Reject parent segments before comparing prefixes; the path resolver would
	// otherwise normalize the token to a path outside the granted scope.
	const Vector<String> segments = normalized_path.split("/");
	for (int i = 0; i < segments.size(); i++) {
		if (segments[i] == "..") {
			return false;
		}
	}
	for (int i = 0; i < p_scope.size(); i++) {
		if (p_scope[i].get_type() != Variant::STRING) {
			continue;
		}
		const String scope_path = String(p_scope[i]).strip_edges().replace("\\", "/");
		// G296: a scope entry may name exactly one file. The lead grants
		// write_paths=["res://.agent/acceptance.json"] to allow that file and
		// nothing else, but the prefix form always appended "/", so the granted
		// file itself never matched its own scope and every write was denied.
		if (normalized_path == scope_path) {
			return true;
		}
		if (normalized_path.begins_with(_normalize_write_prefix(scope_path))) {
			return true;
		}
	}
	return false;
}

// G296: write_paths describes which files a child may write. It is not a rule
// about every `res://` string an argument happens to contain. The old version
// scanned the whole argument dictionary, so
// workspace.write(path="res://.agent/acceptance.json",
//                 content="{... \"scene\": \"res://breakout/main.tscn\" ...}")
// came back as "tool arguments are outside the child write-path scope": the
// member could not write the scene, the script, or an acceptance contract that
// names any other file of the same project - it could not do the job at all.
// Only arguments that name a file are checked now; content arguments are opaque.
bool _is_write_target_arg(const String &p_key) {
	const String key = p_key.to_lower();
	if (key == "path" || key == "paths" || key == "file" || key == "files" ||
			key == "dir" || key == "directory" || key == "folder" ||
			key == "from" || key == "to" || key == "target" ||
			key == "output" || key == "save_to") {
		return true;
	}
	return key.ends_with("_path") || key.ends_with("_paths") || key.ends_with("_file") || key.ends_with("_dir");
}

void _collect_write_target_values(const Variant &p_value, Vector<String> &r_paths) {
	if (p_value.get_type() == Variant::STRING) {
		const String text = String(p_value).strip_edges();
		if (!text.is_empty()) {
			r_paths.push_back(text);
		}
		return;
	}
	if (p_value.get_type() == Variant::ARRAY) {
		const Array array = p_value;
		for (int i = 0; i < array.size(); i++) {
			_collect_write_target_values(array[i], r_paths);
		}
	}
}

void _collect_write_targets(const Variant &p_value, Vector<String> &r_paths) {
	if (p_value.get_type() != Variant::DICTIONARY) {
		return;
	}
	const Dictionary dictionary = p_value;
	for (const KeyValue<Variant, Variant> &E : dictionary) {
		if (E.key.get_type() != Variant::STRING) {
			continue;
		}
		if (_is_write_target_arg(String(E.key))) {
			_collect_write_target_values(E.value, r_paths);
			continue;
		}
		// workspace.batch / scene.mutate style payloads keep their targets in
		// nested objects, so descend by key name instead of by string content.
		if (E.value.get_type() == Variant::DICTIONARY) {
			_collect_write_targets(E.value, r_paths);
		} else if (E.value.get_type() == Variant::ARRAY) {
			const Array array = E.value;
			for (int i = 0; i < array.size(); i++) {
				_collect_write_targets(array[i], r_paths);
			}
		}
	}
}

void _collect_patch_targets(const String &p_patch, Vector<String> &r_paths) {
	// workspace.apply_patch names its files in the diff headers, not in an
	// argument, so the payload is the only place where the real targets exist.
	const Vector<String> lines = p_patch.split("\n");
	const char *prefixes[5] = { "*** Update File:", "*** Add File:", "*** Delete File:", "+++ ", "--- " };
	for (int i = 0; i < lines.size(); i++) {
		const String line = lines[i].strip_edges();
		for (int p = 0; p < 5; p++) {
			const String prefix = prefixes[p];
			if (!line.begins_with(prefix)) {
				continue;
			}
			String target = line.substr(prefix.length()).strip_edges();
			if (target.begins_with("a/") || target.begins_with("b/")) {
				target = target.substr(2);
			}
			if (target.begins_with("res://") || target.begins_with("user://")) {
				r_paths.push_back(target);
			}
		}
	}
}

bool _path_tokens_inside_write_scope(const String &p_text, const Array &p_scope, String &r_bad_path) {
	int cursor = 0;
	while (cursor < p_text.length()) {
		const int res_at = p_text.find("res://", cursor);
		const int user_at = p_text.find("user://", cursor);
		int start = -1;
		if (res_at >= 0 && user_at >= 0) {
			start = MIN(res_at, user_at);
		} else if (res_at >= 0) {
			start = res_at;
		} else if (user_at >= 0) {
			start = user_at;
		}
		if (start < 0) {
			break;
		}
		int end = start;
		while (end < p_text.length()) {
			const char32_t c = p_text[end];
			if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '"' ||
					c == '\'' || c == ')' || c == ']' || c == '}' || c == ',' || c == ';') {
				break;
			}
			end++;
		}
		const String token = p_text.substr(start, end - start);
		if (!_path_inside_write_scope(token, p_scope)) {
			r_bad_path = token;
			return false;
		}
		cursor = MAX(end, start + 1);
	}
	return true;
}

bool _targets_inside_write_scope(const Vector<String> &p_targets, const Array &p_scope, String &r_bad_path) {
	for (int i = 0; i < p_targets.size(); i++) {
		// A target without a res:// or user:// token is outside the scoped
		// namespace (an absolute OS path, or a project-relative one); the
		// workspace sandbox owns those, not write_paths.
		if (!_path_tokens_inside_write_scope(p_targets[i], p_scope, r_bad_path)) {
			return false;
		}
	}
	return true;
}

String _read_memory_text(const String &p_path, int p_max_chars, bool &r_present, bool &r_truncated) {
	r_present = FileAccess::exists(p_path);
	r_truncated = false;
	if (!r_present) {
		return String();
	}
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::READ);
	if (file.is_null()) {
		r_present = false;
		return String();
	}
	String text = file->get_as_utf8_string();
	if (text.length() > p_max_chars) {
		text = text.substr(0, p_max_chars);
		r_truncated = true;
	}
	return text;
}

Dictionary _memory_file(const String &p_path, int p_max_chars) {
	bool present = false;
	bool truncated = false;
	String text = _read_memory_text(p_path, p_max_chars, present, truncated);
	Dictionary info;
	info["present"] = present;
	info["path"] = p_path.get_file();
	info["chars"] = text.length();
	info["truncated"] = truncated;
	info["content"] = text;
	return info;
}

// Client token file: either [{"id":"alice","token":"..."}] or
// {"alice":"...","bob":"..."}. Tokens are never logged.
Error _load_external_clients_file(const String &p_path, Dictionary &r_clients, String &r_error) {
	r_clients.clear();
	r_error = String();
	if (p_path.is_empty()) {
		r_error = "empty clients file path";
		return ERR_INVALID_PARAMETER;
	}
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::READ);
	if (file.is_null()) {
		r_error = "cannot open " + p_path;
		return ERR_FILE_CANT_OPEN;
	}
	JSON json;
	const Error parse_error = json.parse(file->get_as_utf8_string());
	file->close();
	if (parse_error != OK) {
		r_error = "invalid JSON: " + json.get_error_message();
		return ERR_PARSE_ERROR;
	}
	const Variant data = json.get_data();
	Array entries;
	if (data.get_type() == Variant::ARRAY) {
		entries = data;
	} else if (data.get_type() == Variant::DICTIONARY) {
		const Dictionary mapped = data;
		const Array ids = mapped.keys();
		for (int i = 0; i < ids.size(); i++) {
			Dictionary entry;
			entry["id"] = ids[i];
			const Variant mapped_value = mapped[ids[i]];
			if (mapped_value.get_type() == Variant::DICTIONARY) {
				entry = mapped_value;
				entry["id"] = ids[i];
			} else {
				entry["token"] = mapped_value;
			}
			entries.push_back(entry);
		}
	} else {
		r_error = "clients file must be a JSON array or object";
		return ERR_INVALID_DATA;
	}
	HashSet<String> seen_ids;
	HashSet<String> seen_tokens;
	for (int i = 0; i < entries.size(); i++) {
		if (entries[i].get_type() != Variant::DICTIONARY) {
			r_error = "client entry " + itos(i) + " is not an object";
			return ERR_INVALID_DATA;
		}
		const Dictionary entry = entries[i];
		const String client_id = String(entry.get("id", "")).strip_edges();
		const String client_token = String(entry.get("token", ""));
		if (client_id.is_empty() || client_token.is_empty()) {
			r_error = "client entry " + itos(i) + " needs non-empty id and token";
			return ERR_INVALID_DATA;
		}
		if (seen_tokens.has(client_token)) {
			r_error = "duplicate token for client " + client_id;
			return ERR_INVALID_DATA;
		}
		if (seen_ids.has(client_id)) {
			r_error = "duplicate client id " + client_id;
			return ERR_INVALID_DATA;
		}
		seen_ids.insert(client_id);
		seen_tokens.insert(client_token);
		// Keep optional policy fields (allow_tools/quota_limit/expires_at) for
		// ExternalServer; tokens are still never logged.
		Dictionary policy = entry;
		policy["token"] = client_token;
		r_clients[client_id] = policy;
	}
	if (r_clients.is_empty()) {
		r_error = "clients file contains no clients";
		return ERR_INVALID_DATA;
	}
	return OK;
}

} // namespace

String team_name_for_preset(const String &p_preset) {
	return _team_name_for_preset(p_preset);
}

AgentHost *AgentHost::get_singleton() {
	return singleton;
}

void AgentHost::_on_scene_version_changed(uint64_t p_history_object_id) {
	uint64_t version = 2;
	HashMap<uint64_t, uint64_t>::Iterator it = scene_versions.find(p_history_object_id);
	if (it) {
		it->value++;
		version = it->value;
	} else {
		scene_versions.insert(p_history_object_id, 2);
	}
	Dictionary data;
	data["history_object_id"] = int64_t(p_history_object_id);
	data["scene_version"] = int64_t(version);
	emit_event("scene", data);
}

void AgentHost::emit_event(const String &p_type, const Dictionary &p_data) {
	constexpr int kMaxEventLog = 1024;
	EventRecord record;
	record.seq = next_event_seq++;
	record.type = p_type;
	record.data = p_data;
	record.at_ms = OS::get_singleton() != nullptr ? uint64_t(OS::get_singleton()->get_ticks_msec()) : 0;
	event_log.push_back(record);
	if (event_log.size() > kMaxEventLog) {
		event_log.remove_at(0);
	}

	if (event_file.is_null()) {
		event_file = FileAccess::open(event_file_path, FileAccess::WRITE_READ);
		if (event_file.is_valid()) {
			event_file->seek_end();
		}
	}
	if (event_file.is_null()) {
		return;
	}
	if (event_file->get_length() > 8 * 1024 * 1024) {
		event_file->close();
		event_file = Ref<FileAccess>();
		DirAccess::rename_absolute(event_file_path, event_file_path + ".1");
		event_file = FileAccess::open(event_file_path, FileAccess::WRITE_READ);
		if (event_file.is_null()) {
			return;
		}
		event_file->seek_end();
	}
	Dictionary item;
	item["seq"] = int64_t(record.seq);
	item["type"] = record.type;
	item["at_ms"] = int64_t(record.at_ms);
	item["data"] = record.data;
	event_file->store_line(JSON::stringify(item));
	event_file->flush();
}

void AgentHost::emit_kernel_event(const Dictionary &p_event) {
	// The event is already durable in the session journal; this surface only
	// carries an immutable copy to observers.
	emit_signal("kernel_event", p_event);
}

bool AgentHost::register_hook(const String &p_name, const String &p_phase, const Callable &p_handler) {
	const String name = p_name.strip_edges();
	const String phase = p_phase.strip_edges();
	if (name.is_empty() || !p_handler.is_valid()) {
		return false;
	}
	if (phase != "pre-step" && phase != "request" && phase != "request-error" && phase != "pre-tool" && phase != "post-tool") {
		return false;
	}
	for (int i = 0; i < hook_entries.size(); i++) {
		if (hook_entries[i].name == name && hook_entries[i].phase == phase) {
			hook_entries.write[i].handler = p_handler;
			return true;
		}
	}
	if (hook_entries.size() >= 64) {
		return false;
	}
	HookEntry entry;
	entry.name = name;
	entry.phase = phase;
	entry.handler = p_handler;
	hook_entries.push_back(entry);
	return true;
}

bool AgentHost::unregister_hook(const String &p_name) {
	const String name = p_name.strip_edges();
	bool removed = false;
	for (int i = hook_entries.size() - 1; i >= 0; i--) {
		if (hook_entries[i].name == name) {
			hook_entries.remove_at(i);
			removed = true;
		}
	}
	return removed;
}

Array AgentHost::list_hooks() const {
	Array out;
	for (int i = 0; i < hook_entries.size(); i++) {
		Dictionary entry;
		entry["name"] = hook_entries[i].name;
		entry["phase"] = hook_entries[i].phase;
		out.push_back(entry);
	}
	return out;
}

bool AgentHost::has_hooks(const String &p_phase) const {
	for (int i = 0; i < hook_entries.size(); i++) {
		if (hook_entries[i].phase == p_phase) {
			return true;
		}
	}
	return false;
}

Dictionary AgentHost::run_hook_phase(const String &p_phase, const Dictionary &p_context) {
	Dictionary out;
	out["ok"] = true;
	out["changed"] = false;
	out["hooks"] = Array();
	Dictionary ctx = p_context.duplicate(true);
	ctx["phase"] = p_phase;
	if (hook_dispatching) {
		out["code"] = "hook_recursion";
		out["context"] = ctx;
		return out;
	}
	if (p_phase != "pre-step" && p_phase != "request" && p_phase != "request-error" && p_phase != "pre-tool" && p_phase != "post-tool") {
		out["ok"] = false;
		out["code"] = "hook_failed";
		out["message"] = "unknown hook phase";
		return out;
	}

	Array changed_hooks;
	hook_dispatching = true;
	for (int i = 0; i < hook_entries.size(); i++) {
		if (hook_entries[i].phase != p_phase) {
			continue;
		}
		Dictionary call_ctx = ctx.duplicate(true);
		Variant answer_value = hook_entries[i].handler.call(call_ctx);
		if (answer_value.get_type() == Variant::NIL) {
			continue;
		}
		if (answer_value.get_type() != Variant::DICTIONARY) {
			hook_dispatching = false;
			out["ok"] = false;
			out["code"] = "hook_failed";
			out["message"] = vformat("hook \"%s\" returned a non-object answer", hook_entries[i].name);
			out["hook"] = hook_entries[i].name;
			out["context"] = ctx;
			return out;
		}
		const Dictionary answer = answer_value;
		const Array answer_keys = answer.keys();
		for (int k = 0; k < answer_keys.size(); k++) {
			const String key = String(answer_keys[k]);
			const bool allowed = (p_phase == "pre-step" && key == "messages") ||
					(p_phase == "request" && (key == "messages" || key == "tools")) ||
					(p_phase == "request-error" && key == "retry") ||
					(p_phase == "pre-tool" && (key == "deny" || key == "code" || key == "message")) ||
					(p_phase == "post-tool" && key == "result");
			if (!allowed) {
				hook_dispatching = false;
				out["ok"] = false;
				out["code"] = "hook_failed";
				out["message"] = vformat("hook \"%s\" returned \"%s\" outside the %s phase", hook_entries[i].name, key, p_phase);
				out["hook"] = hook_entries[i].name;
				out["context"] = ctx;
				return out;
			}
		}

		if (p_phase == "pre-step") {
			if (answer.has("messages")) {
				if (answer["messages"].get_type() != Variant::ARRAY) {
					hook_dispatching = false;
					out["ok"] = false;
					out["code"] = "hook_failed";
					out["message"] = "pre-step messages must be an array";
					out["hook"] = hook_entries[i].name;
					return out;
				}
				if (answer["messages"] != ctx.get("messages", Array())) {
					ctx["messages"] = answer["messages"];
					changed_hooks.push_back(hook_entries[i].name);
				}
			}
		} else if (p_phase == "request") {
			if (answer.has("messages")) {
				if (answer["messages"].get_type() != Variant::ARRAY) {
					hook_dispatching = false;
					out["ok"] = false;
					out["code"] = "hook_failed";
					out["message"] = "request messages must be an array";
					out["hook"] = hook_entries[i].name;
					return out;
				}
				if (answer["messages"] != ctx.get("messages", Array())) {
					ctx["messages"] = answer["messages"];
					changed_hooks.push_back(hook_entries[i].name);
				}
			}
			if (answer.has("tools")) {
				if (answer["tools"].get_type() != Variant::ARRAY) {
					hook_dispatching = false;
					out["ok"] = false;
					out["code"] = "hook_failed";
					out["message"] = "request tools must be an array";
					out["hook"] = hook_entries[i].name;
					return out;
				}
				if (answer["tools"] != ctx.get("tools", Array())) {
					ctx["tools"] = answer["tools"];
					changed_hooks.push_back(hook_entries[i].name);
				}
			}
		} else if (p_phase == "request-error") {
			if (bool(answer.get("retry", false)) && !bool(ctx.get("retry", false))) {
				ctx["retry"] = true;
				changed_hooks.push_back(hook_entries[i].name);
			}
		} else if (p_phase == "pre-tool") {
			if (bool(answer.get("deny", false))) {
				ctx["deny"] = true;
				ctx["code"] = String(answer.get("code", "hook_denied"));
				ctx["message"] = String(answer.get("message", "the hook denied this call"));
				changed_hooks.push_back(hook_entries[i].name);
				break;
			}
		} else if (p_phase == "post-tool") {
			if (answer.has("result")) {
				if (answer["result"].get_type() != Variant::DICTIONARY) {
					hook_dispatching = false;
					out["ok"] = false;
					out["code"] = "hook_failed";
					out["message"] = "post-tool result must be an object";
					out["hook"] = hook_entries[i].name;
					return out;
				}
				if (answer["result"] != ctx.get("result", Dictionary())) {
					ctx["result"] = answer["result"];
					changed_hooks.push_back(hook_entries[i].name);
				}
			}
		}
	}
	hook_dispatching = false;
	out["changed"] = changed_hooks.size() > 0;
	out["hooks"] = changed_hooks;
	out["context"] = ctx;
	return out;
}

Array AgentHost::get_persisted_events(uint64_t p_since_seq, int p_limit) const {
	Array out;
	const int limit = CLAMP(p_limit, 1, 256);
	bool truncated = false;
	Array lines;
	if (event_file.is_valid()) {
		lines = read_last_lines(event_file, limit + 16, 8 * 1024 * 1024, truncated);
	} else {
		bool exists = false;
		lines = read_last_lines(event_file_path, limit + 16, 8 * 1024 * 1024, truncated, exists);
	}
	if (lines.is_empty()) {
		return out;
	}
	for (int i = lines.size() - 1; i >= 0 && out.size() < limit; i--) {
		const String line = String(lines[i]).strip_edges();
		if (line.is_empty()) {
			continue;
		}
		JSON json;
		const Error error = json.parse(line);
		if (error != OK || json.get_data().get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = json.get_data();
		if (uint64_t(int64_t(item.get("seq", 0))) <= p_since_seq) {
			continue;
		}
		out.push_back(item);
	}
	// The file is read backwards to keep the newest events; reverse the page
	// back into sequence order before returning it to a subscriber.
	for (int i = 0; i < out.size() / 2; i++) {
		Variant swap = out[i];
		out[i] = out[out.size() - 1 - i];
		out[out.size() - 1 - i] = swap;
	}
	return out;
}

uint64_t AgentHost::get_oldest_event_seq() const {
	return event_log.is_empty() ? next_event_seq : event_log[0].seq;
}

Array AgentHost::get_events(uint64_t p_since_seq, int p_limit) const {
	Array out;
	const int limit = CLAMP(p_limit, 1, 256);
	for (int i = 0; i < event_log.size(); i++) {
		const EventRecord &record = event_log[i];
		if (record.seq <= p_since_seq) {
			continue;
		}
		if (out.size() >= limit) {
			break;
		}
		Dictionary item;
		item["seq"] = int64_t(record.seq);
		item["type"] = record.type;
		item["at_ms"] = int64_t(record.at_ms);
		item["data"] = record.data;
		out.push_back(item);
	}
	return out;
}

uint64_t AgentHost::_ensure_scene_version_connected(Node *p_scene_root) {
#ifdef TOOLS_ENABLED
	if (p_scene_root == nullptr) {
		return 0;
	}
	EditorUndoRedoManager *manager = EditorUndoRedoManager::get_singleton();
	if (manager == nullptr) {
		return 0;
	}
	const int history_id = manager->get_history_id_for_object(p_scene_root);
	UndoRedo *undo_redo = manager->get_history_undo_redo(history_id);
	if (undo_redo == nullptr) {
		return 0;
	}
	const uint64_t history_object_id = uint64_t(undo_redo->get_instance_id());
	if (scene_versions.has(history_object_id)) {
		return history_object_id;
	}
	if (undo_redo->connect("version_changed", callable_mp(this, &AgentHost::_on_scene_version_changed).bind(history_object_id)) == OK) {
		scene_versions.insert(history_object_id, 1);
		return history_object_id;
	}
#endif
	return 0;
}

uint64_t AgentHost::get_scene_version(Node *p_scene_root) {
	const uint64_t history_object_id = _ensure_scene_version_connected(p_scene_root);
	HashMap<uint64_t, uint64_t>::Iterator it = scene_versions.find(history_object_id);
	if (it) {
		return it->value;
	}
	return 1;
}

AgentHost *AgentHost::create_singleton() {
	if (singleton == nullptr) {
		singleton = memnew(AgentHost);
	}
	return singleton;
}

void AgentHost::destroy_singleton() {
	if (singleton != nullptr) {
		singleton->deinitialize();
		memdelete(singleton);
		singleton = nullptr;
	}
}

void AgentHost::_read_cmdline() {
	const List<String> args = OS::get_singleton()->get_cmdline_args();
	bool read_only_requested = false;
	for (const String &arg : args) {
		if (arg == "--agent-read-only") {
			read_only_requested = true;
		} else if (arg == "--agent-write") {
			write_requested = true;
		} else if (arg == "--agent-full") {
			write_requested = true;
			danger_requested = true;
			full_requested = true;
		} else if (arg == "--agent-allow-danger") {
			write_requested = true;
			danger_requested = true;
		} else if (arg == "--agent-frame-smoke") {
			frame_smoke = true;
		} else if (arg == "--agent-contract-probe") {
			contract_probe = true;
		} else if (arg.begins_with("--agent-external-port=")) {
			external_port = arg.substr(String("--agent-external-port=").length()).to_int();
		} else if (arg.begins_with("--agent-external-bind=")) {
			external_bind = arg.substr(String("--agent-external-bind=").length()).strip_edges();
		} else if (arg.begins_with("--agent-external-token=")) {
			external_token = arg.substr(String("--agent-external-token=").length());
		} else if (arg.begins_with("--agent-external-clients-file=")) {
			external_clients_file = arg.substr(String("--agent-external-clients-file=").length()).strip_edges();
		} else if (arg.begins_with("--agent-external-tls-cert=")) {
			external_tls_cert = arg.substr(String("--agent-external-tls-cert=").length());
		} else if (arg.begins_with("--agent-external-tls-key=")) {
			external_tls_key = arg.substr(String("--agent-external-tls-key=").length());
		} else if (arg.begins_with("--agent-external-tls-client-ca=")) {
			external_tls_client_ca = arg.substr(String("--agent-external-tls-client-ca=").length());
		} else if (arg.begins_with("--agent-external-quota-file=")) {
			external_quota_file = arg.substr(String("--agent-external-quota-file=").length());
		} else if (arg.begins_with("--agent-external-quota-per-minute=")) {
			external_quota_limit = arg.substr(String("--agent-external-quota-per-minute=").length()).to_int();
		} else if (arg.begins_with("--agent-external-quota-window-seconds=")) {
			external_quota_window_seconds = arg.substr(String("--agent-external-quota-window-seconds=").length()).to_int();
		} else if (arg.begins_with("--agent-team-policy=")) {
			team_policy_path = arg.substr(String("--agent-team-policy=").length()).strip_edges();
		} else if (arg.begins_with("--agent-bundled-skills=")) {
			bundled_skills_enabled = arg.substr(String("--agent-bundled-skills=").length()).strip_edges() != "0";
		}
	}
	// An interactive editor is a working tool, not a spectator: start writable
	// and keep every state-changing call behind the confirmation gate. Headless
	// automation and exported games still start read-only unless a flag raises
	// the tier. --agent-read-only is the explicit escape hatch for tests/CI.
	host_tier = (editor_mode && !headless_mode) ? "write" : "read-only";
	if (write_requested) {
		host_tier = "write";
	}
	if (danger_requested) {
		host_tier = "danger";
	}
	if (full_requested) {
		host_tier = "full";
	}
	if (read_only_requested) {
		host_tier = "read-only";
	}
	capabilities = CapabilitySet::from_tier(host_tier);
}

#ifdef TOOLS_ENABLED
// Forward declarations for the provider-profile helpers defined further down.
namespace {
bool _route_id_valid(const String &p_route);
Dictionary _providers_storage_dup(EditorSettings *p_settings);
Array _profile_models(const Dictionary &p_profile);
Dictionary _profile_status(const Dictionary &p_profile, const String &p_route);
Dictionary _profile_options(const Dictionary &p_profile, const String &p_route);
} // namespace
#endif

LlmAgent *AgentHost::_llm_for_chat(const String &p_chat_id, bool p_create) {
	for (const KeyValue<String, LlmAgent *> &E : llm_agents) {
		if (E.key == p_chat_id && E.value != nullptr) {
			return E.value;
		}
	}
	if (!p_create || p_chat_id.is_empty()) {
		return nullptr;
	}
	if (llm_config_cache.is_empty()) {
		// The host can be constructed before EditorSettings is ready. Retry here
		// so a chat created later still inherits the saved endpoint/key instead
		// of silently starting from provider defaults.
		_load_llm_settings();
	}
	LlmAgent *agent = memnew(LlmAgent(this, &llm_cache));
	llm_agents[p_chat_id] = agent;
	if (!llm_config_cache.is_empty()) {
		agent->configure(llm_config_cache);
	}
	// G-DSH2: a conversation may pin its own provider route. Re-applying the
	// route profile here is what lets two chats talk to two different endpoints
	// in the same editor session.
#ifdef TOOLS_ENABLED
	const String chat_provider = chat_store.provider_of(p_chat_id);
	if (!chat_provider.is_empty()) {
		EditorSettings *settings = EditorSettings::get_singleton();
		if (settings != nullptr) {
			const Dictionary storage = _providers_storage_dup(settings);
			if (storage.has(chat_provider) && storage[chat_provider].get_type() == Variant::DICTIONARY) {
				Dictionary route_options = _profile_options(Dictionary(storage[chat_provider]), chat_provider);
				if (!route_options.is_empty()) {
					agent->configure(route_options);
				}
			}
		}
	}
#endif
	// G173: the conversation owns its model choice. New chats start empty and
	// inherit the global default (which is updated to the last explicit pick),
	// while an existing chat restores its own model across editor restarts.
	const String chat_model = chat_store.model_of(p_chat_id);
	if (!chat_model.is_empty()) {
		Dictionary model_option;
		model_option["model"] = chat_model;
		agent->configure(model_option);
	}
	const String chat_effort = chat_store.reasoning_effort_of(p_chat_id);
	if (!chat_effort.is_empty()) {
		Dictionary effort_option;
		effort_option["reasoning_effort"] = chat_effort;
		agent->configure(effort_option);
	}
	agent->load_messages(chat_store.messages_of(p_chat_id), chat_store.approvals_of(p_chat_id), p_chat_id);
	// An evicted chat comes back with its usage ledger intact (see _evict_idle_llm_agents).
	Dictionary *archived_usage = llm_usage_archive.getptr(p_chat_id);
	if (archived_usage != nullptr && !archived_usage->is_empty()) {
		agent->restore_usage(*archived_usage);
	}
	return agent;
}

LlmAgent *AgentHost::_llm_for_chat(const String &p_chat_id) const {
	for (const KeyValue<String, LlmAgent *> &E : llm_agents) {
		if (E.key == p_chat_id && E.value != nullptr) {
			return E.value;
		}
	}
	return nullptr;
}

bool AgentHost::_chat_exists(const String &p_chat_id) const {
	if (p_chat_id.is_empty()) {
		return false;
	}
	const Array chats = chat_store.list_chats();
	for (int i = 0; i < chats.size(); i++) {
		if (chats[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		if (String(Dictionary(chats[i]).get("id", "")) == p_chat_id) {
			return true;
		}
	}
	return false;
}

void AgentHost::_ensure_active_llm() {
	const String chat_id = chat_store.active_id();
	llm = _llm_for_chat(chat_id, true);
	if (llm != nullptr && llm_config_cache.is_empty()) {
		// EditorSettings may not have existed when the agent was first created.
		// Retry before the first turn so a saved endpoint/key is not lost.
		_load_llm_settings();
		if (!llm_config_cache.is_empty()) {
			llm->configure(llm_config_cache);
		}
	}
}

void AgentHost::_destroy_llm_agent(const String &p_chat_id) {
	LlmAgent *agent = _llm_for_chat(p_chat_id);
	if (agent == nullptr) {
		return;
	}
	if (llm == agent) {
		llm = nullptr;
	}
	llm_agents.erase(p_chat_id);
	memdelete(agent);
}

void AgentHost::_evict_idle_llm_agents() {
	// Every chat with an agent in `llm_agents` holds its message mirror, HTTP
	// client and tool-search cache in memory for the whole editor session. The
	// store on disk is the source of truth, so an inactive chat that has not
	// changed for 15 minutes gives its agent up and the next lookup rebuilds it
	// from ChatStore + the turn journal. Never touch the active chat, an agent
	// that is streaming / awaiting approval / paused, one mid-goal (the goal
	// driver lives on the agent), or a chat with live subagents (they read the
	// parent's budget and fold their usage into it).
	const uint64_t LLM_AGENT_IDLE_EVICT_MS = 15 * 60 * 1000;
	if (llm_agents.size() <= 1) {
		return;
	}
	const uint64_t now_ms = Time::get_singleton() != nullptr ? Time::get_singleton()->get_ticks_msec() : 0;
	const String active_chat = chat_store.active_id();
	Vector<String> victims;
	for (const KeyValue<String, LlmAgent *> &E : llm_agents) {
		LlmAgent *agent = E.value;
		if (agent == nullptr || E.key == active_chat || agent == llm) {
			continue;
		}
		const uint64_t rev = agent->get_revision();
		uint64_t *seen = llm_agent_seen_revision.getptr(E.key);
		if (seen == nullptr || *seen != rev) {
			llm_agent_seen_revision[E.key] = rev;
			llm_agent_last_active_ms[E.key] = now_ms;
			continue;
		}
		if (agent->is_busy() || agent->is_paused() || agent->is_pause_requested()) {
			llm_agent_last_active_ms[E.key] = now_ms;
			continue;
		}
		const Dictionary goal = agent->goal_state();
		if (bool(goal.get("present", false)) && goal.has("next_round")) {
			llm_agent_last_active_ms[E.key] = now_ms;
			continue;
		}
		bool subagent_alive = false;
		for (const KeyValue<String, Subagent *> &S : subagents) {
			if (S.value != nullptr && S.value->root_chat_id == E.key &&
					(S.value->status == "running" || S.value->status == "pausing" || S.value->status == "paused")) {
				subagent_alive = true;
				break;
			}
		}
		if (subagent_alive) {
			llm_agent_last_active_ms[E.key] = now_ms;
			continue;
		}
		uint64_t *last = llm_agent_last_active_ms.getptr(E.key);
		if (last == nullptr) {
			llm_agent_last_active_ms[E.key] = now_ms;
			continue;
		}
		if (now_ms >= *last + LLM_AGENT_IDLE_EVICT_MS) {
			victims.push_back(E.key);
		}
	}
	for (int i = 0; i < victims.size(); i++) {
		const String chat_id = victims[i];
		LlmAgent **slot = llm_agents.getptr(chat_id);
		LlmAgent *agent = slot != nullptr ? *slot : nullptr;
		if (agent == nullptr || agent == llm) {
			continue;
		}
		llm_usage_archive[chat_id] = agent->usage_snapshot();
		_destroy_llm_agent(chat_id);
		llm_agent_seen_revision.erase(chat_id);
		llm_agent_last_active_ms.erase(chat_id);
	}
}

uint64_t AgentHost::_llm_revision_sum() const {
	uint64_t sum = chat_preferences_revision + subagent_revision;
	for (const KeyValue<String, LlmAgent *> &E : llm_agents) {
		if (E.value != nullptr) {
			sum += E.value->get_revision();
		}
	}
	return sum;
}

void AgentHost::initialize() {
	if (initialized) {
		return;
	}
	recent_calls.clear();
	initialized = true;
	next_event_seq = 1;
	const Array persisted = get_persisted_events(0, 256);
	for (int i = 0; i < persisted.size(); i++) {
		const Dictionary item = persisted[i];
		const uint64_t seq = uint64_t(int64_t(item.get("seq", 0)));
		if (seq >= next_event_seq) {
			next_event_seq = seq + 1;
		}
	}
	editor_mode = Engine::get_singleton()->is_editor_hint();
	const DisplayServer *display_server = DisplayServer::get_singleton();
	headless_mode = display_server != nullptr && display_server->get_name() == "headless";
	_read_cmdline();
	path_sandbox.init();
	project_root = path_sandbox.project_root_path();
	PreviewService::set_project_root(project_root);
	_load_team_policy();
	chat_store.initialize(project_root);
	_load_visual_history(chat_store.active_id());
	const Dictionary project_prefs = chat_store.project_preferences();
	const String saved_mode = String(project_prefs.get("work_mode", "")).strip_edges();
	if (saved_mode == "game" || saved_mode == "engine") {
		const String preset = saved_mode == "game" ? String("godot-game-team") : String("godot-engine-team");
		String preset_error;
		if (team_policy.apply_builtin_preset(preset, preset_error)) {
			work_mode = saved_mode;
		} else {
			print_line("AGENT_WORK_MODE_RESTORE_ERROR " + preset_error);
			work_mode = team_policy.get_preset() == "godot-engine-team" ? "engine" : (team_policy.get_preset() == "godot-game-team" ? "game" : "project");
		}
	} else if (saved_mode == "project") {
		work_mode = "project";
	} else if (team_policy.get_preset() == "godot-game-team") {
		work_mode = "game";
	} else if (team_policy.get_preset() == "godot-engine-team") {
		work_mode = "engine";
	} else {
		work_mode = "project";
	}
	_restore_team_history();
	code_service.initialize(project_root);
	git_service.initialize(project_root);
	runtime = memnew(RuntimeManager(this));
	if (runtime != nullptr) {
		runtime->initialize();
	}
	llm = nullptr;
	_ensure_active_llm();
	_load_llm_settings();
	MessageQueue::get_singleton()->push_callable(callable_mp(this, &AgentHost::_deferred_load_llm_settings));
	register_g0_tools(registry);
	register_plugin_tools(registry);
	// The roster is folded into the `skill.load` description during startup so the
	// first model request already advertises installed skills.
	skills_reload();
	// Same reason for playbooks: the shipped procedure index must be visible in
	// the first model request, not after a discovery round trip.
	playbooks_reload();
	if (contract_probe) {
		register_probe_tools(registry);
	}
	default_session_id = String();
	AgentSession *default_session = _create_session(host_tier, true);
	if (default_session != nullptr) {
		default_session_id = default_session->id;
	}
	if (external_port > 0) {
		// The same localhost bridge serves editor and exported games. Tool
		// visibility still follows the host tier and editor_mode, so a game
		// process only exposes runtime tools.
		Dictionary external_clients;
		bool clients_ok = true;
		if (!external_clients_file.is_empty()) {
			if (!external_token.is_empty()) {
				print_line("AGENT_EXTERNAL_CLIENTS_ERROR clients file and single token are mutually exclusive");
				clients_ok = false;
			} else {
				String clients_error;
				if (_load_external_clients_file(external_clients_file, external_clients, clients_error) != OK) {
					print_line("AGENT_EXTERNAL_CLIENTS_ERROR " + clients_error);
					clients_ok = false;
				}
			}
		}
		if (clients_ok) {
			external = memnew(ExternalServer(this));
			if (external->start(external_port, external_token, external_tls_cert, external_tls_key,
						external_tls_client_ca, external_quota_file, external_quota_limit, external_quota_window_seconds,
						external_bind, external_clients)) {
				print_line("AGENT_EXTERNAL_LISTENING port=" + itos(external_port) +
						" bind=" + external_bind +
						" tls=" + (external_tls_cert.is_empty() ? "0" : "1") +
						" mtls=" + (external_tls_client_ca.is_empty() ? "0" : "1") +
						" quota=" + (external_quota_file.is_empty() ? "connection" : "persistent") +
						" clients=" + itos(external_clients.size()) +
						" limit=" + itos(external_quota_limit));
			} else {
				print_line("AGENT_EXTERNAL_LISTEN_FAILED port=" + itos(external_port));
				memdelete(external);
				external = nullptr;
			}
		}
	}
	if (MessageQueue::get_singleton() != nullptr) {
		MessageQueue::get_singleton()->push_callable(callable_mp(this, &AgentHost::_deferred_attach));
	} else {
		_deferred_attach();
	}
}

void AgentHost::deinitialize() {
	if (!initialized) {
		return;
	}
	initialized = false;
	mcp_manager.stop();
	mcp_loaded = false;
	_save_visual_history();
	// Event journals are authoritative; flush every live projection into the
	// ChatStore cache once, right before the editor goes away.
	for (const KeyValue<String, LlmAgent *> &E : llm_agents) {
		if (E.value != nullptr && !E.value->is_busy()) {
			E.value->persist_cache();
		}
	}
	chat_store.flush();
	if (event_file.is_valid()) {
		event_file->flush();
		event_file->close();
		event_file = Ref<FileAccess>();
	}
	if (frame_hooked && SceneTree::get_singleton() != nullptr) {
		SceneTree::get_singleton()->disconnect("process_frame", callable_mp(this, &AgentHost::_on_process_frame));
		frame_hooked = false;
	}
#ifdef TOOLS_ENABLED
	for (const KeyValue<uint64_t, uint64_t> &E : scene_versions) {
		Object *object = ObjectDB::get_instance(ObjectID(E.key));
		UndoRedo *undo_redo = Object::cast_to<UndoRedo>(object);
		if (undo_redo != nullptr) {
			undo_redo->disconnect("version_changed", callable_mp(this, &AgentHost::_on_scene_version_changed).bind(E.key));
		}
	}
	scene_versions.clear();
#endif

	if (external != nullptr) {
		memdelete(external);
		external = nullptr;
	}

	Vector<String> session_ids;
	for (const KeyValue<String, AgentSession *> &E : sessions) {
		session_ids.push_back(E.key);
	}
	for (int i = 0; i < session_ids.size(); i++) {
		AgentSession *session = _find_session(session_ids[i]);
		if (session != nullptr) {
			_destroy_session(session);
		}
	}
	sessions.clear();
	default_session_id = String();
	game_commands.clear();

	// Resource refs must be dropped while the ResourceLoader / ObjectDB are
	// still alive; doing it after engine teardown turns a clean quit into a
	// shutdown crash.
	import_queue.clear();
	resource_store.clear();
	scene_node_store.clear();
	engine_object_store.clear();

	for (const KeyValue<String, Confirmation *> &E : confirmations) {
		memdelete(E.value);
	}
	confirmations.clear();
	audit.clear();
	audit_order.clear();

	registry = ToolRegistry();
	call_times_us.clear();
	frame_times_us.clear();
	clear_scene_cache();
	Vector<String> subagent_ids;
	for (const KeyValue<String, Subagent *> &E : subagents) {
		subagent_ids.push_back(E.key);
	}
	for (int i = 0; i < subagent_ids.size(); i++) {
		_destroy_subagent(subagent_ids[i]);
	}
	subagents.clear();
	subagent_roles.clear();
	team_dispatch_pending.clear();
	for (const KeyValue<String, LlmAgent *> &E : llm_agents) {
		if (E.value != nullptr) {
			memdelete(E.value);
		}
	}
	llm_agents.clear();
	llm_agent_seen_revision.clear();
	llm_agent_last_active_ms.clear();
	llm_usage_archive.clear();
	llm = nullptr;
	llm_config_cache.clear();
	recent_calls.clear();
	if (runtime != nullptr) {
		runtime->shutdown();
		memdelete(runtime);
		runtime = nullptr;
	}
	// AGENT_PERF_TRACE: one machine-readable metrics line on clean shutdown.
	AgentMetrics::singleton().trace_snapshot("exit");
}

AgentSession *AgentHost::_create_session(const String &p_tier, bool p_default) {
	const CapabilitySet requested = CapabilitySet::from_tier(p_tier);
	if (requested.is_empty()) {
		return nullptr;
	}
	AgentSession *session = memnew(AgentSession);
	session->id = "s" + itos(int64_t(++session_counter));
	session->tier = p_tier;
	session->mode = _mode_name();
	session->capabilities = requested.intersect(capabilities);
	session->max_tier = CapabilitySet::effective_tier_rank(p_tier, host_tier);
	session->created_ms = OS::get_singleton()->get_ticks_msec();
	sessions[session->id] = session;
	if (p_default) {
		default_session_id = session->id;
	}
	return session;
}

AgentSession *AgentHost::_find_session(const String &p_id) const {
	HashMap<String, AgentSession *>::ConstIterator it = sessions.find(p_id);
	if (!it) {
		return nullptr;
	}
	return it->value;
}

void AgentHost::_destroy_session(AgentSession *p_session) {
	if (p_session == nullptr) {
		return;
	}
	if (p_session->write_active) {
		p_session->write_active = false;
		p_session->write_tool = String();
	}
	if (runtime != nullptr) {
		runtime->stop_session_runs(p_session->id);
	}
	import_queue.release_session(p_session->id);
	task_store.release_session(p_session->id);
	resource_store.release_session(p_session->id);
	scene_node_store.release_session(p_session->id);
	engine_object_store.release_session(p_session->id);
	discard_staged_files(p_session->id);
	sessions.erase(p_session->id);
	if (default_session_id == p_session->id) {
		default_session_id = String();
	}
	_invalidate_tool_cache();
	memdelete(p_session);
}

String AgentHost::_canonical_stage_path(const String &p_path) const {
	String path = p_path.replace("\\", "/").strip_edges();
	if (path.begins_with("res://") || path.begins_with("user://")) {
		return path.simplify_path();
	}
	if (path.is_absolute_path()) {
		const String root_path = path_sandbox.project_root_path();
		if (!root_path.is_empty()) {
			const String root = root_path.replace("\\", "/").trim_suffix("/");
			if (path == root) {
				return "res://";
			}
			if (path.begins_with(root + "/")) {
				return "res://" + path.substr(root.length() + 1);
			}
		}
		return path;
	}
	return ("res://" + path.trim_prefix("./")).simplify_path();
}

String AgentHost::_staged_key(const String &p_session_id, const String &p_logical) const {
	return p_session_id + "|" + _canonical_stage_path(p_logical);
}

bool AgentHost::stage_text_file(const String &p_session_id, const String &p_logical, const String &p_absolute,
		const String &p_before_text, bool p_before_exists, bool p_before_bom, const String &p_after_text,
		bool p_after_exists, bool p_bom, String &r_error) {
	if (p_session_id.is_empty()) {
		r_error = "session is required";
		return false;
	}
	const String logical = _canonical_stage_path(p_logical);
	if (logical.is_empty() || p_absolute.is_empty()) {
		r_error = "staged file needs a logical and absolute path";
		return false;
	}
	const String key = _staged_key(p_session_id, logical);
	StagedFile *existing = staged_files.getptr(key);
	if (existing != nullptr) {
		// Keep the original before-image: the review page and undo must go back
		// to the first pre-agent state, not the intermediate staged state.
		existing->absolute = p_absolute;
		existing->after_text = p_after_text;
		existing->after_exists = p_after_exists;
		existing->bom = p_bom;
		return true;
	}
	StagedFile staged;
	staged.logical = logical;
	staged.absolute = p_absolute;
	staged.before_text = p_before_text;
	staged.before_exists = p_before_exists;
	staged.before_bom = p_before_bom;
	staged.after_text = p_after_text;
	staged.after_exists = p_after_exists;
	staged.bom = p_bom;
	staged_files.insert(key, staged);
	return true;
}

bool AgentHost::get_staged_text(const String &p_session_id, const String &p_path, String &r_text,
		bool &r_exists, bool *r_bom) const {
	const String key = _staged_key(p_session_id, p_path);
	const StagedFile *staged = staged_files.getptr(key);
	if (staged == nullptr) {
		return false;
	}
	r_exists = staged->after_exists;
	r_text = staged->after_exists ? staged->after_text : String();
	if (r_bom != nullptr) {
		*r_bom = staged->bom;
	}
	return true;
}

bool AgentHost::has_staged_file(const String &p_session_id, const String &p_path) const {
	return staged_files.has(_staged_key(p_session_id, p_path));
}

void AgentHost::stage_resource_save(const String &p_session_id, const String &p_logical, int p_handle,
		const String &p_path) {
	if (p_session_id.is_empty() || p_handle <= 0 || p_path.is_empty()) {
		return;
	}
	StagedResourceSave pending;
	pending.handle = p_handle;
	pending.path = p_path;
	staged_resource_saves[_staged_key(p_session_id, p_logical)] = pending;
}

void AgentHost::discard_staged_resource_saves(const String &p_session_id, const String &p_path) {
	Vector<String> keys;
	if (p_path.is_empty()) {
		const String prefix = p_session_id + "|";
		for (const KeyValue<String, StagedResourceSave> &entry : staged_resource_saves) {
			if (entry.key.begins_with(prefix)) {
				keys.push_back(entry.key);
			}
		}
	} else {
		const String key = _staged_key(p_session_id, p_path);
		if (staged_resource_saves.has(key)) {
			keys.push_back(key);
		}
	}
	for (int i = 0; i < keys.size(); i++) {
		staged_resource_saves.erase(keys[i]);
	}
}

void AgentHost::stage_scene_save(const String &p_session_id, const String &p_logical, int p_scene_index,
		int p_history_id, uint64_t p_version, const String &p_previous_path) {
	if (p_session_id.is_empty() || p_logical.is_empty() || p_scene_index < 0) {
		return;
	}
	StagedSceneSave pending;
	pending.scene_index = p_scene_index;
	pending.history_id = p_history_id;
	pending.version = p_version;
	pending.previous_path = p_previous_path;
	pending.path = p_logical;
	staged_scene_saves[_staged_key(p_session_id, p_logical)] = pending;
}

void AgentHost::discard_staged_scene_saves(const String &p_session_id, const String &p_path) {
	Vector<String> keys;
	if (p_path.is_empty()) {
		const String prefix = p_session_id + "|";
		for (const KeyValue<String, StagedSceneSave> &entry : staged_scene_saves) {
			if (entry.key.begins_with(prefix)) {
				keys.push_back(entry.key);
			}
		}
	} else {
		const String key = _staged_key(p_session_id, p_path);
		if (staged_scene_saves.has(key)) {
			keys.push_back(key);
		}
	}
	for (int i = 0; i < keys.size(); i++) {
		staged_scene_saves.erase(keys[i]);
	}
}

Array AgentHost::list_staged_files(const String &p_session_id) const {
	Array out;
	const String prefix = p_session_id + "|";
	Vector<String> keys;
	for (const KeyValue<String, StagedFile> &entry : staged_files) {
		if (entry.key.begins_with(prefix)) {
			keys.push_back(entry.key);
		}
	}
	keys.sort();
	for (int i = 0; i < keys.size(); i++) {
		const StagedFile *staged = staged_files.getptr(keys[i]);
		if (staged != nullptr) {
			out.push_back(staged->logical);
		}
	}
	return out;
}

void AgentHost::_record_touched_path(const String &p_session_id, const String &p_path) {
	const String path = p_path.strip_edges();
	if (p_session_id.is_empty() || path.is_empty()) {
		return;
	}
	// Only project-space paths travel: an absolute temp path from exec.run or a
	// sandbox probe is noise for the next member and leaks the host layout.
	if (!path.begins_with("res://") && !path.begins_with("user://")) {
		return;
	}
	Vector<String> &list = session_touched[p_session_id];
	for (int i = list.size() - 1; i >= 0; i--) {
		if (list[i] == path) {
			list.remove_at(i);
		}
	}
	list.push_back(path);
	const int kMaxTouched = 24;
	while (list.size() > kMaxTouched) {
		list.remove_at(0);
	}
}

void AgentHost::_record_touched_from_args(const String &p_session_id, const Dictionary &p_args) {
	static const char *kPathKeys[] = { "path", "scene_path", "resource_path", "file", "output_path", "to_path", "from_path" };
	for (const char *key : kPathKeys) {
		const Variant value = p_args.get(key, Variant());
		if (value.get_type() == Variant::STRING) {
			_record_touched_path(p_session_id, String(value));
		} else if (value.get_type() == Variant::ARRAY) {
			const Array list = value;
			for (int i = 0; i < list.size(); i++) {
				if (list[i].get_type() == Variant::STRING) {
					_record_touched_path(p_session_id, String(list[i]));
				}
			}
		}
	}
}

Array AgentHost::session_touched_paths(const String &p_session_id, int p_limit) const {
	Array out;
	const Vector<String> *list = session_touched.getptr(p_session_id);
	if (list == nullptr) {
		return out;
	}
	const int start = p_limit > 0 && list->size() > p_limit ? list->size() - p_limit : 0;
	for (int i = start; i < list->size(); i++) {
		out.push_back((*list)[i]);
	}
	return out;
}

Dictionary AgentHost::session_handoff(const String &p_session_id) const {
	Dictionary handoff;
	Array changed = list_staged_files(p_session_id);
	Array touched = session_touched_paths(p_session_id, 12);
	// A staged file is also a touched file; keep one list authoritative for each
	// purpose so the reader is not told the same path twice.
	Array pending_only;
	for (int i = 0; i < touched.size(); i++) {
		if (!changed.has(touched[i])) {
			pending_only.push_back(touched[i]);
		}
	}
	handoff["changed"] = changed;
	handoff["touched"] = pending_only;
	handoff["changed_count"] = changed.size();
	handoff["touched_count"] = pending_only.size();
	return handoff;
}

Dictionary AgentHost::discard_staged_files(const String &p_session_id, const String &p_path) {
	Vector<String> keys;
	if (p_path.is_empty()) {
		const String prefix = p_session_id + "|";
		for (const KeyValue<String, StagedFile> &entry : staged_files) {
			if (entry.key.begins_with(prefix)) {
				keys.push_back(entry.key);
			}
		}
	} else {
		const String key = _staged_key(p_session_id, p_path);
		if (staged_files.has(key)) {
			keys.push_back(key);
		}
	}
	for (int i = 0; i < keys.size(); i++) {
		staged_files.erase(keys[i]);
	}
	discard_staged_resource_saves(p_session_id, p_path);
	discard_staged_scene_saves(p_session_id, p_path);
	Dictionary out;
	out["ok"] = true;
	out["discarded"] = keys.size();
	return out;
}

namespace {
bool _stage_write_disk(const String &p_absolute, const String &p_text, bool p_bom, String &r_error) {
	const String dir = p_absolute.get_base_dir();
	if (!dir.is_empty()) {
		const Error dir_error = DirAccess::make_dir_recursive_absolute(dir);
		if (dir_error != OK) {
			r_error = vformat("cannot create directory %s (error %d)", dir, int(dir_error));
			return false;
		}
	}
	const String temp = p_absolute + ".agent-stage.tmp";
	Ref<FileAccess> file = FileAccess::open(temp, FileAccess::WRITE);
	if (file.is_null()) {
		r_error = "cannot open staged temporary file " + temp;
		return false;
	}
	file->store_buffer(workspace_util::text_to_bytes(p_text, p_bom));
	file->close();
	Ref<DirAccess> da = DirAccess::create(DirAccess::ACCESS_FILESYSTEM);
	if (da.is_null() || da->rename(temp, p_absolute) != OK) {
		DirAccess::remove_absolute(temp);
		r_error = "cannot replace " + p_absolute;
		return false;
	}
	return true;
}

bool _validate_tool_args_or_failure(const ToolRegistry &p_registry, const ToolDef &p_def, const Dictionary &p_args,
		const String &p_fix, Dictionary &r_validated, ToolResult &r_failure) {
	String param;
	String expected;
	String got;
	String reason;
	if (p_registry.validate_args(p_def, p_args, r_validated, param, expected, got, reason)) {
		return true;
	}
	Dictionary data;
	data["param"] = param;
	data["expected"] = expected;
	data["got"] = got;
	data["reason"] = reason;
	if (!p_fix.is_empty()) {
		data["fix"] = p_fix.contains("%s") ? p_fix.replace("%s", param) : p_fix;
	}
	r_failure = ToolResult::failure(err::INVALID_PARAMS, reason, data);
	return false;
}

Dictionary _goal_result(LlmAgent *p_agent, const Dictionary &p_inner) {
	Dictionary out;
	out["ok"] = bool(p_inner.get("ok", false));
	out["code"] = p_inner.get("code", String("ok"));
	out["message"] = p_inner.get("message", String());
	out["chat_id"] = p_agent->get_chat_id();
	out["goal"] = p_inner;
	return out;
}

String _mcp_config_validation(const String &p_text) {
	const String text = p_text.strip_edges();
	if (text.is_empty()) {
		return "config is empty";
	}
	const Variant parsed = JSON::parse_string(text);
	if (parsed.get_type() != Variant::DICTIONARY) {
		return "config must be a JSON object";
	}
	const Dictionary root = parsed;
	if (root.is_empty()) {
		return String();
	}
	if (!root.has("servers") && !root.has("mcpServers")) {
		return "config needs a servers array or an mcpServers object";
	}
	Array servers;
	if (root.has("servers")) {
		if (root["servers"].get_type() != Variant::ARRAY) {
			return "servers must be an array";
		}
		servers = root["servers"];
	} else if (root["mcpServers"].get_type() != Variant::DICTIONARY) {
		return "mcpServers must be an object";
	} else {
		const Dictionary map = root["mcpServers"];
		const Array names = map.keys();
		for (int i = 0; i < names.size(); i++) {
			if (map[names[i]].get_type() != Variant::DICTIONARY) {
				return vformat("server \"%s\" must be an object", String(names[i]));
			}
			Dictionary server = Dictionary(map[names[i]]).duplicate(true);
			server["name"] = String(names[i]);
			servers.push_back(server);
		}
	}
	Vector<String> seen;
	for (int i = 0; i < servers.size(); i++) {
		if (servers[i].get_type() != Variant::DICTIONARY) {
			return vformat("server #%d must be an object", i + 1);
		}
		const Dictionary server = servers[i];
		const String name = String(server.get("name", "")).strip_edges();
		if (name.is_empty()) {
			return vformat("server #%d has no name", i + 1);
		}
		if (seen.has(name)) {
			return vformat("duplicate server name \"%s\"", name);
		}
		seen.push_back(name);
		const bool enabled = bool(server.get("enabled", true));
		if (!enabled) {
			continue;
		}
		const String transport = String(server.get("transport", server.has("url") ? "http" : "stdio")).to_lower();
		if (transport != "stdio" && transport != "http") {
			return vformat("server \"%s\" has unsupported transport \"%s\"", name, transport);
		}
		if (transport == "stdio" && String(server.get("command", "")).strip_edges().is_empty()) {
			return vformat("stdio server \"%s\" needs a command", name);
		}
		if (transport == "http" && String(server.get("url", "")).strip_edges().is_empty()) {
			return vformat("http server \"%s\" needs a url", name);
		}
	}
	return String();
}
} // namespace

Dictionary AgentHost::apply_staged_files(const String &p_session_id) {
	Array files;
	Array conflicts;
	Vector<String> keys;
	const String prefix = p_session_id + "|";
	for (const KeyValue<String, StagedFile> &entry : staged_files) {
		if (entry.key.begins_with(prefix)) {
			keys.push_back(entry.key);
		}
	}
	keys.sort();
	bool has_resource_saves = false;
	for (const KeyValue<String, StagedResourceSave> &entry : staged_resource_saves) {
		if (entry.key.begins_with(prefix)) {
			has_resource_saves = true;
			break;
		}
	}
	bool has_scene_saves = false;
	for (const KeyValue<String, StagedSceneSave> &entry : staged_scene_saves) {
		if (entry.key.begins_with(prefix)) {
			has_scene_saves = true;
			break;
		}
	}
	if (keys.is_empty() && !has_resource_saves && !has_scene_saves) {
		Dictionary out;
		out["ok"] = true;
		out["applied"] = 0;
		out["files"] = files;
		out["conflicts"] = conflicts;
		return out;
	}

	// A staged scene save is bound to one edited scene and one undo version.
	// Switching scenes or editing after the snapshot invalidates the whole
	// apply instead of silently marking newer editor state as saved.
#ifdef TOOLS_ENABLED
	for (const KeyValue<String, StagedSceneSave> &entry : staged_scene_saves) {
		if (!entry.key.begins_with(prefix)) {
			continue;
		}
		const StagedSceneSave &pending = entry.value;
		EditorNode *editor = EditorNode::get_singleton();
		if (editor == nullptr) {
			Dictionary conflict;
			conflict["path"] = pending.path;
			conflict["reason"] = "editor is not available";
			conflicts.push_back(conflict);
			continue;
		}
		EditorData &editor_data = EditorNode::get_editor_data();
		if (pending.scene_index < 0 || pending.scene_index >= editor_data.get_edited_scene_count()) {
			Dictionary conflict;
			conflict["path"] = pending.path;
			conflict["reason"] = "the edited scene was closed";
			conflicts.push_back(conflict);
			continue;
		}
		Node *scene_root = editor_data.get_edited_scene_root(pending.scene_index);
		if (scene_root == nullptr || scene_root->get_scene_file_path() != pending.previous_path) {
			Dictionary conflict;
			conflict["path"] = pending.path;
			conflict["reason"] = "the edited scene changed before apply";
			conflicts.push_back(conflict);
			continue;
		}
		EditorUndoRedoManager *undo_manager = EditorUndoRedoManager::get_singleton();
		UndoRedo *undo_redo = undo_manager != nullptr
				? undo_manager->get_history_undo_redo(pending.history_id)
				: nullptr;
		if (undo_redo == nullptr || uint64_t(undo_redo->get_version()) != pending.version) {
			Dictionary conflict;
			conflict["path"] = pending.path;
			conflict["reason"] = "the scene was edited after the save was staged";
			conflicts.push_back(conflict);
		}
	}
#else
	for (const KeyValue<String, StagedSceneSave> &entry : staged_scene_saves) {
		if (!entry.key.begins_with(prefix)) {
			continue;
		}
		Dictionary conflict;
		conflict["path"] = entry.value.path;
		conflict["reason"] = "scene.save staging requires an editor build";
		conflicts.push_back(conflict);
	}
#endif

	// Validate every baseline before touching any file. A staged apply is a
	// batch: one stale disk file must leave the whole set pending.
	for (int i = 0; i < keys.size(); i++) {
		const StagedFile *staged = staged_files.getptr(keys[i]);
		if (staged == nullptr) {
			continue;
		}
		bool disk_exists = false;
		bool disk_bom = false;
		String disk_text;
		String editor_text;
		bool editor_unsaved = false;
		bool editor_available = false;
		if (read_open_script_text(staged->logical, editor_text, editor_unsaved)) {
			editor_available = true;
			// The open ScriptEditor buffer is the user's live copy. Compare the
			// staged baseline against it, not against the stale disk text.
			disk_exists = true;
			disk_text = editor_text;
			if (FileAccess::exists(staged->absolute)) {
				TextFile now;
				String read_code;
				String read_message;
				if (read_text_file(staged->absolute, 4 * 1024 * 1024, now, read_code, read_message)) {
					disk_bom = now.bom;
				}
			}
		} else if (FileAccess::exists(staged->absolute)) {
			TextFile now;
			String read_code;
			String read_message;
			if (!read_text_file(staged->absolute, 4 * 1024 * 1024, now, read_code, read_message)) {
				Dictionary conflict;
				conflict["path"] = staged->logical;
				conflict["reason"] = read_message;
				conflicts.push_back(conflict);
				continue;
			}
			disk_exists = true;
			disk_bom = now.bom;
			disk_text = now.text;
		}
		if (disk_exists != staged->before_exists || disk_text != staged->before_text ||
				(disk_exists && disk_bom != staged->before_bom)) {
			Dictionary conflict;
			conflict["path"] = staged->logical;
			conflict["reason"] = editor_available
					? "the script editor buffer changed while the change was staged"
					: "file changed while the change was staged";
			conflicts.push_back(conflict);
		}
	}
	if (!conflicts.is_empty()) {
		Dictionary out;
		out["ok"] = false;
		out["code"] = "conflict";
		out["message"] = "staged changes no longer match the project files";
		out["applied"] = 0;
		out["files"] = files;
		out["conflicts"] = conflicts;
		return out;
	}

	Vector<String> written_paths;
	Vector<String> written_logicals;
	Vector<bool> written_existed;
	Vector<bool> written_boms;
	Vector<String> written_before;
	Vector<String> script_tabs_to_open;
	String failure;
	for (int i = 0; i < keys.size(); i++) {
		const StagedFile *staged = staged_files.getptr(keys[i]);
		if (staged == nullptr) {
			continue;
		}
		bool write_ok = true;
		bool wrote_via_script_editor = false;
		// The mode fence is re-checked at apply time: the mode may have been
		// tightened after the file was staged, and a staged overlay must not
		// become a way around read_only.
		const String fence_denial = sandbox_path_denial(sandbox_policy_from_settings(), staged->absolute, true);
		if (!fence_denial.is_empty()) {
			Dictionary conflict;
			conflict["path"] = staged->logical;
			conflict["reason"] = fence_denial;
			conflicts.push_back(conflict);
			continue;
		}
		// The overlay can also be filled by paths that never validated (a moved
		// or copied scene), so the last line before bytes land checks again and
		// reports a per-file conflict instead of failing the whole batch.
		if (staged->after_exists) {
			String validation_error;
			if (!workspace_util::validate_structured_resource(staged->logical, staged->after_text, validation_error)) {
				Dictionary conflict;
				conflict["path"] = staged->logical;
				conflict["reason"] = validation_error;
				conflict["code"] = "invalid_resource";
				conflicts.push_back(conflict);
				continue;
			}
		}
		if (staged->after_exists) {
			String write_code;
			String write_message;
			if (!write_script_text_file(staged->logical, staged->absolute, staged->after_text,
						staged->bom, wrote_via_script_editor, write_code, write_message)) {
				write_ok = false;
				failure = write_message;
			} else if (!wrote_via_script_editor && is_script_text_path(staged->logical)) {
				// Newly created scripts have no loadable pre-write file, so
				// open them once the bytes are on disk.
				script_tabs_to_open.push_back(staged->logical);
			}
		} else if (FileAccess::exists(staged->absolute)) {
			Ref<DirAccess> da = DirAccess::create(DirAccess::ACCESS_FILESYSTEM);
			write_ok = da.is_valid() && da->remove(staged->absolute) == OK;
			if (!write_ok) {
				failure = "cannot remove " + staged->absolute;
			}
		}
		if (!write_ok) {
			for (int j = written_paths.size() - 1; j >= 0; j--) {
				if (written_existed[j]) {
					String ignored;
					bool restored = false;
					if (!written_logicals[j].is_empty() && is_script_text_path(written_logicals[j])) {
						String restore_code;
						String restore_message;
						bool via_editor = false;
						restored = write_script_text_file(written_logicals[j], written_paths[j],
								written_before[j], written_boms[j], via_editor, restore_code, restore_message);
					}
					if (!restored) {
						_stage_write_disk(written_paths[j], written_before[j], written_boms[j], ignored);
					}
				} else {
					DirAccess::remove_absolute(written_paths[j]);
				}
			}
			Dictionary out;
			out["ok"] = false;
			out["code"] = "write_failed";
			out["message"] = failure;
			out["applied"] = 0;
			out["files"] = files;
			out["conflicts"] = conflicts;
			return out;
		}
		written_paths.push_back(staged->absolute);
		written_logicals.push_back(staged->logical);
		written_existed.push_back(staged->before_exists);
		written_boms.push_back(staged->before_bom);
		written_before.push_back(staged->before_text);
		Dictionary item;
		item["path"] = staged->logical;
		item["ok"] = true;
		if (wrote_via_script_editor) {
			item["via_editor"] = true;
		}
		files.push_back(item);
		git_service.record_change(staged->logical);
	}

	// G230: the file is on disk now; only now may the resource handle claim the
	// saved path. A released/stale handle is ignored rather than resurrected.
	Vector<String> resource_keys;
	for (const KeyValue<String, StagedResourceSave> &entry : staged_resource_saves) {
		if (entry.key.begins_with(prefix)) {
			resource_keys.push_back(entry.key);
		}
	}
	for (int i = 0; i < resource_keys.size(); i++) {
		const StagedResourceSave *pending = staged_resource_saves.getptr(resource_keys[i]);
		if (pending == nullptr) {
			continue;
		}
		ResourceHandleStatus status = ResourceHandleStatus::UNKNOWN;
		Resource *resource = resource_store.resolve(pending->handle, p_session_id, status);
		if (resource != nullptr) {
			resource_store.assign_path(pending->handle, pending->path);
			resource_store.bump_revision(pending->handle);
		}
		staged_resource_saves.erase(resource_keys[i]);
	}

	// G231: the scene file is now on disk; mark the editor tab clean and
	// refresh the editor filesystem without re-running the scene save.
#ifdef TOOLS_ENABLED
	Vector<String> scene_keys;
	for (const KeyValue<String, StagedSceneSave> &entry : staged_scene_saves) {
		if (entry.key.begins_with(prefix)) {
			scene_keys.push_back(entry.key);
		}
	}
	for (int i = 0; i < scene_keys.size(); i++) {
		const StagedSceneSave *pending = staged_scene_saves.getptr(scene_keys[i]);
		if (pending == nullptr) {
			continue;
		}
		EditorData &editor_data = EditorNode::get_editor_data();
		Node *scene_root = pending->scene_index >= 0 && pending->scene_index < editor_data.get_edited_scene_count()
				? editor_data.get_edited_scene_root(pending->scene_index)
				: nullptr;
		if (scene_root != nullptr && scene_root->get_scene_file_path() == pending->path) {
			const String absolute = ProjectSettings::get_singleton()->globalize_path(pending->path);
			editor_data.set_scene_modified_time(pending->scene_index, FileAccess::get_modified_time(absolute));
			editor_data.set_scene_as_saved(pending->scene_index);
			if (EditorFileSystem *file_system = EditorFileSystem::get_singleton()) {
				file_system->update_file(pending->path);
			}
			if (EditorSceneTabs::get_singleton() != nullptr) {
				EditorSceneTabs::get_singleton()->update_scene_tabs();
			}
			invalidate_scene_cache(pending->path);
		}
		staged_scene_saves.erase(scene_keys[i]);
	}
#endif

	// G292: applying a staged text file writes bytes the editor filesystem has
	// never seen. Without this the next resource.query answers not_found for a
	// script that is already on disk, so the model concludes its write failed
	// even though the bytes landed.
#ifdef TOOLS_ENABLED
	Vector<String> refreshed;
	{
		const int prefix_len = prefix.length();
		for (int i = 0; i < keys.size(); i++) {
			refreshed.push_back(keys[i].substr(prefix_len));
		}
	}
	workspace_util::refresh_engine_files(refreshed);
	for (int i = 0; i < script_tabs_to_open.size(); i++) {
		if (ensure_open_script_text(script_tabs_to_open[i])) {
			flash_open_script_text(script_tabs_to_open[i]);
		}
	}
#endif

	for (int i = 0; i < keys.size(); i++) {
		staged_files.erase(keys[i]);
	}
	Dictionary out;
	out["ok"] = true;
	out["applied"] = files.size();
	out["files"] = files;
	out["conflicts"] = conflicts;
	return out;
}

bool AgentHost::_tool_visible(const AgentSession &p_session, const ToolDef &p_def) const {
	return agent::tool_visible(p_session.capabilities, p_session.max_tier, p_def, editor_mode);
}

bool AgentHost::_is_write_tool(const ToolDef &p_def) const {
	return p_def.capability == "workspace.write" || p_def.capability == "scene.write" ||
			p_def.capability == "resource.write" || p_def.capability == "git.write" ||
			p_def.capability == "editor.control" || p_def.capability == "runtime.control";
}

bool AgentHost::_captures_visual_preview(const ToolDef &p_def) const {
	// Auto-capture encodes editor viewport PNGs before and after every
	// scene/resource write and rewrites the visual-history JSON twice. A batch
	// of thirty scene.node.set calls paid that cost sixty times on the main
	// thread, so it is opt-in: set EditorSettings agent/visual_preview = true.
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings == nullptr || !settings->has_setting("agent/visual_preview") ||
			!bool(settings->get_setting("agent/visual_preview"))) {
		return false;
	}
	// Text/resource-only tools have no interesting viewport frame. Keep the
	// auto-capture narrow: scene and visual resource mutations only.
	return p_def.capability == "scene.write" || p_def.capability == "resource.write";
}

Array AgentHost::_visual_history_snapshot(const String &p_chat_id) const {
	Array out;
	if (p_chat_id.is_empty() || visual_history_chat != p_chat_id) {
		return out;
	}
	for (int i = 0; i < visual_history.size(); i++) {
		out.push_back(visual_history[i].duplicate(true));
	}
	return out;
}

void AgentHost::_load_visual_history(const String &p_chat_id) {
	visual_pending = Dictionary();
	visual_after_frame = 0;
	visual_state = Dictionary();
	visual_history.clear();
	visual_chat_id = p_chat_id;
	visual_history_chat = p_chat_id;
	if (p_chat_id.is_empty()) {
		return;
	}
	const Dictionary persisted = PreviewService::load_execution_history(p_chat_id);
	const Dictionary state = persisted.get("state", Dictionary());
	if (!state.is_empty()) {
		visual_state = state.duplicate(true);
	}
	const Array history = persisted.get("history", Array());
	for (int i = 0; i < history.size(); i++) {
		if (history[i].get_type() == Variant::DICTIONARY) {
			visual_history.push_back(Dictionary(history[i]).duplicate(true));
		}
	}
}

void AgentHost::_save_visual_history() const {
	if (visual_chat_id.is_empty() || visual_history_chat != visual_chat_id) {
		return;
	}
	PreviewService::save_execution_history(visual_chat_id, visual_state, _visual_history_snapshot(visual_chat_id));
}

Dictionary AgentHost::_execution_snapshot() const {
	const String chat = chat_store.active_id();
	if (visual_chat_id != chat || visual_state.is_empty()) {
		return Dictionary();
	}
	Dictionary out = visual_state.duplicate(true);
	out["history"] = _visual_history_snapshot(chat);
	// The editor actions live on the last tool call, not on the visual snapshot:
	// the snapshot only tracks frames. Copy them through so the stage can show
	// "opened script / selected node" for the call that just finished.
	if (!last_call.is_empty()) {
		const Array last_actions = last_call.get("editor_actions", Array());
		if (!last_actions.is_empty()) {
			out["editor_actions"] = last_actions;
		}
	}
	return out;
}

void AgentHost::_poll_visual_preview() {
	Engine *engine = Engine::get_singleton();
	const uint64_t frame = engine != nullptr ? engine->get_process_frames() : 0;
	if (visual_baseline_pending) {
		if (frame < visual_baseline_frame) {
			return;
		}
		Dictionary baseline = PreviewService::capture_editor(visual_baseline_chat, "baseline", "before");
		if (String(baseline.get("status", "")) == "ok") {
			visual_baseline = baseline;
		}
		visual_baseline_pending = false;
	}
	if (visual_pending.is_empty()) {
		return;
	}
	if (frame < visual_after_frame) {
		return;
	}
	const String chat_id = String(visual_pending.get("chat_id", ""));
	const String call_id = String(visual_pending.get("call_id", ""));
	Dictionary after = PreviewService::capture_editor(chat_id, call_id, "after");
	const bool ok = String(after.get("status", "")) == "ok";
	if (!ok && frame < visual_after_frame + 30) {
		return; // let the editor redraw once more before giving up
	}
	after["undo_seq"] = visual_pending.get("undo_seq", 0);
	if (visual_chat_id == chat_id && !visual_state.is_empty()) {
		visual_state["after"] = after;
		visual_state["after_call_id"] = call_id;
		if (ok) {
			visual_baseline = after;
			visual_baseline_chat = chat_id;
		}
	}
	for (int i = visual_history.size() - 1; i >= 0; i--) {
		if (String(visual_history[i].get("call_id", "")) != call_id) {
			continue;
		}
		visual_history.write[i]["after"] = after;
		visual_history.write[i]["status"] = ok ? "ok" : "missing";
		visual_history.write[i]["undo_seq"] = visual_pending.get("undo_seq", 0);
		break;
	}
	_save_visual_history();
	visual_pending = Dictionary();
	visual_after_frame = 0;
}

String AgentHost::_mode_name() const {
	if (!editor_mode) {
		return "game";
	}
	return headless_mode ? "headless" : "editor";
}

String AgentHost::_next_call_id() {
	return allocate_call_id();
}

String AgentHost::allocate_call_id() {
	return "call-" + itos(int64_t(call_counter.fetch_add(1, std::memory_order_relaxed) + 1));
}

bool AgentHost::validate_tool_args_for_fast_path(const StringName &p_name, const Dictionary &p_args, Dictionary &r_validated) const {
	const ToolDef *def = registry.find(p_name);
	if (def == nullptr) {
		return false;
	}
	String param;
	String expected;
	String got;
	String reason;
	return registry.validate_args(*def, p_args, r_validated, param, expected, got, reason);
}

bool AgentHost::is_tool_visible_default(const StringName &p_name) const {
	const AgentSession *session = _find_session(default_session_id);
	const ToolDef *def = registry.find(p_name);
	return session != nullptr && def != nullptr && _tool_visible(*session, *def) &&
			(is_full_access() || !team_policy.is_loaded() || team_policy.allows(team_policy.get_default_role(), String(p_name)));
}

void AgentHost::_prune_confirmations() {
	const uint64_t now = OS::get_singleton()->get_ticks_msec();
	Vector<String> expired;
	for (const KeyValue<String, Confirmation *> &E : confirmations) {
		if (E.value->expires_ms <= now) {
			expired.push_back(E.key);
		}
	}
	for (int i = 0; i < expired.size(); i++) {
		Confirmation *item = nullptr;
		HashMap<String, Confirmation *>::Iterator it = confirmations.find(expired[i]);
		if (it) {
			item = it->value;
			confirmations.erase(expired[i]);
		}
		if (item != nullptr) {
			memdelete(item);
		}
	}
}

void AgentHost::_record_audit(const Dictionary &p_entry) {
	const String call_id = p_entry.get("call_id", "");
	if (call_id.is_empty()) {
		return;
	}
	audit[call_id] = p_entry;
	audit_order.push_back(call_id);
	while (audit_order.size() > 512) {
		const String oldest = audit_order[0];
		audit_order.remove_at(0);
		audit.erase(oldest);
	}
}

Dictionary AgentHost::_session_to_dict(const AgentSession &p_session) const {
	Dictionary d;
	d["ok"] = true;
	d["id"] = p_session.id;
	d["tier"] = p_session.tier;
	d["mode"] = p_session.mode;
	d["max_tier"] = p_session.max_tier;
	d["capabilities"] = p_session.capabilities.names();
	d["created_ms"] = int64_t(p_session.created_ms);
	d["cancelled"] = p_session.cancel.is_cancelled();
	d["cancel_reason"] = p_session.cancel.get_reason();
	d["write_active"] = p_session.write_active;
	d["write_tool"] = p_session.write_tool;
	d["default"] = p_session.id == default_session_id;
	return d;
}

#ifdef TOOLS_ENABLED
void AgentHost::_ensure_dock() {
	if (dock != nullptr || !editor_mode) {
		return;
	}
	EditorDockManager *manager = EditorDockManager::get_singleton();
	if (manager == nullptr) {
		return;
	}
	dock = memnew(AgentDock);
	manager->add_dock(dock);
	dock->make_visible();
	_refresh_dock();
	print_line("AGENT_DOCK_READY");
}

void AgentHost::_refresh_dock() {
	if (dock != nullptr) {
		ui_revision++;
		Dictionary snapshot = get_snapshot();
		snapshot["ui_revision"] = int64_t(ui_revision);
		dock->refresh(snapshot);
		dock_call_count = call_count;
		dock_llm_revision = _llm_revision_sum();
	}
}
#else
void AgentHost::_ensure_dock() {}
void AgentHost::_refresh_dock() {}
#endif

void AgentHost::_load_team_policy() {
	String path = team_policy_path;
	if (path.is_empty()) {
		path = ".agent/team_policy.json";
	}
	if (path.begins_with("res://") || path.begins_with("user://")) {
		ProjectSettings *settings = ProjectSettings::get_singleton();
		if (settings != nullptr) {
			path = settings->globalize_path(path);
		}
	} else if (!path.is_absolute_path()) {
		path = project_root.path_join(path);
	}
	const Error err = team_policy.load_from_file(path);
	if (!team_policy.is_loaded()) {
		print_line("AGENT_TEAM_POLICY loaded=0 path=" + path);
		return;
	}
	print_line(vformat("AGENT_TEAM_POLICY loaded=1 valid=%d roles=%d default=%s path=%s",
			team_policy.is_valid() ? 1 : 0, team_policy.get_roles().size(),
			team_policy.get_default_role(), path));
	if (err != OK) {
		print_line("AGENT_TEAM_POLICY_ERROR " + team_policy.get_error());
	}
}

#ifdef TOOLS_ENABLED
namespace {

// G-DSH2: dsh stores provider profiles under providers.<route> and validates
// the route with ^[a-z][a-z0-9]*(-[a-z0-9]+)*$. The same rule is enforced here
// so a saved profile is addressable from settings, the menu, and the CLI alike.
bool _route_id_valid(const String &p_route) {
	if (p_route.is_empty() || p_route.length() > 40) {
		return false;
	}
	if (p_route[0] < 'a' || p_route[0] > 'z') {
		return false;
	}
	bool prev_dash = false;
	for (int i = 1; i < p_route.length(); i++) {
		const char32_t c = p_route[i];
		if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
			prev_dash = false;
			continue;
		}
		if (c == '-' && !prev_dash) {
			prev_dash = true;
			continue;
		}
		return false;
	}
	return !prev_dash;
}

Dictionary _providers_storage_dup(EditorSettings *p_settings) {
	if (p_settings == nullptr || !p_settings->has_setting("agent/llm/providers")) {
		return Dictionary();
	}
	const Variant value = p_settings->get_setting("agent/llm/providers");
	if (value.get_type() != Variant::DICTIONARY) {
		return Dictionary();
	}
	return Dictionary(value).duplicate(true);
}

String _active_route_of(EditorSettings *p_settings) {
	if (p_settings == nullptr || !p_settings->has_setting("agent/llm/active_route")) {
		return String();
	}
	return String(p_settings->get_setting("agent/llm/active_route")).strip_edges();
}

Array _profile_models(const Dictionary &p_profile) {
	Array out;
	const Variant raw = p_profile.get("models", Variant());
	if (raw.get_type() == Variant::ARRAY) {
		const Array models = raw;
		for (int i = 0; i < models.size(); i++) {
			if (models[i].get_type() != Variant::STRING) {
				continue;
			}
			const String model = String(models[i]).strip_edges();
			if (!model.is_empty()) {
				out.push_back(model);
			}
		}
	}
	return out;
}

// A profile is routable when a request could actually leave the machine: a
// concrete http(s) endpoint, a model, and whatever credential the provider needs.
Dictionary _profile_status(const Dictionary &p_profile, const String &p_route) {
	Dictionary out;
	const String endpoint = String(p_profile.get("endpoint", "")).strip_edges();
	const String model = String(p_profile.get("model", "")).strip_edges();
	const String key = String(p_profile.get("api_key", "")).strip_edges();
	const String key_env = String(p_profile.get("api_key_env", "")).strip_edges();
	const bool key_required = bool(p_profile.get("api_key_required", true));
	Array models = _profile_models(p_profile);
	if (!model.is_empty() && !models.has(model)) {
		models.push_front(model);
	}
	String reason;
	if (endpoint.is_empty() || (!endpoint.begins_with("http://") && !endpoint.begins_with("https://"))) {
		reason = TTR("Set an http(s) API base URL for this provider.");
	} else if (model.is_empty()) {
		reason = TTR("Pick a model for this provider.");
	} else if (key_required && key.is_empty() && key_env.is_empty()) {
		reason = TTR("Add an API key (or a key environment variable) for this provider.");
	}
	out["route"] = p_route;
	out["display_name"] = String(p_profile.get("display_name", p_route));
	out["endpoint"] = endpoint;
	out["api_style"] = String(p_profile.get("api_style", "openai"));
	out["model"] = model;
	out["models"] = models;
	out["has_key"] = !key.is_empty() || !key_env.is_empty();
	out["key_required"] = key_required;
	out["routable"] = reason.is_empty();
	out["reason"] = reason;
	return out;
}

Dictionary _profile_options(const Dictionary &p_profile, const String &p_route) {
	Dictionary out;
	if (!p_route.is_empty()) {
		out["provider"] = p_route;
		out["route"] = p_route;
	}
	const char *keys[] = { "endpoint", "api_style", "api_key", "api_key_env", "model", "fallback_model", "reasoning_effort" };
	for (int i = 0; i < 7; i++) {
		const String value = String(p_profile.get(keys[i], "")).strip_edges();
		if (!value.is_empty()) {
			out[keys[i]] = value;
		}
	}
	if (p_profile.has("api_key_required")) {
		out["api_key_required"] = p_profile["api_key_required"];
	}
	return out;
}

} // namespace
#endif

void AgentHost::_load_llm_settings() {
#ifdef TOOLS_ENABLED
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings == nullptr) {
		return;
	}
	Dictionary options;
	Dictionary storage = _providers_storage_dup(settings);
	String active = _active_route_of(settings);
	if (storage.is_empty()) {
		// First run of the multi-provider model (G-DSH2): fold the legacy flat
		// keys into one route so an existing key/endpoint keeps working.
		Dictionary legacy;
		const char *keys[] = { "endpoint", "model", "fallback_model", "api_key", "provider", "api_style", "api_key_env", "reasoning_effort" };
		const char *prefixes[] = { "agent/llm/", "agenthost/llm/" };
		for (int i = 0; i < 8; i++) {
			for (int p = 0; p < 2; p++) {
				const String key = String(prefixes[p]) + keys[i];
				if (!settings->has_setting(key)) {
					continue;
				}
				const Variant value = settings->get_setting(key);
				if (value.get_type() == Variant::STRING && !String(value).is_empty()) {
					legacy[keys[i]] = value;
					break;
				}
			}
		}
		String route = String(legacy.get("provider", "")).strip_edges().to_lower();
		if (!_route_id_valid(route)) {
			route = "custom";
		}
		Dictionary profile;
		profile["display_name"] = route == "custom" ? TTR("Custom endpoint") : route;
		profile["endpoint"] = legacy.get("endpoint", String());
		profile["api_style"] = legacy.get("api_style", String("openai"));
		profile["api_key"] = legacy.get("api_key", String());
		profile["api_key_env"] = legacy.get("api_key_env", String());
		profile["model"] = legacy.get("model", String());
		profile["fallback_model"] = legacy.get("fallback_model", String());
		if (legacy.has("reasoning_effort")) {
			profile["reasoning_effort"] = legacy["reasoning_effort"];
		}
		if (settings->has_setting("agent/llm/api_key_required")) {
			profile["api_key_required"] = settings->get_setting("agent/llm/api_key_required");
		}
		Array models;
		if (settings->has_setting("agent/llm/provider_models")) {
			const Variant saved = settings->get_setting("agent/llm/provider_models");
			if (saved.get_type() == Variant::DICTIONARY) {
				const Dictionary lists = saved;
				const Variant list = lists.get(String(legacy.get("provider", route)), Variant());
				if (list.get_type() == Variant::ARRAY) {
					models = list;
				}
			}
		}
		profile["models"] = models;
		storage[route] = profile;
		settings->set_setting("agent/llm/providers", storage);
		settings->set_setting("agent/llm/active_route", route);
		active = route;
	}
	if (active.is_empty() || !storage.has(active)) {
		active = storage.is_empty() ? String() : String(storage.keys()[0]);
	}
	if (!active.is_empty() && storage.has(active) && storage[active].get_type() == Variant::DICTIONARY) {
		options = _profile_options(storage[active], active);
		if (!options.has("api_key_required")) {
			const LlmProviderInfo *provider = find_llm_provider(active);
			if (provider != nullptr) {
				options["api_key_required"] = provider->requires_key;
			}
		}
	}
	if (settings->has_setting("agent/llm/max_steps")) {
		options["max_steps"] = settings->get_setting("agent/llm/max_steps");
	}
	if (settings->has_setting("agent/llm/context_tokens")) {
		options["context_tokens"] = settings->get_setting("agent/llm/context_tokens");
	}
	if (settings->has_setting("agent/llm/vision_mode")) {
		options["vision_mode"] = settings->get_setting("agent/llm/vision_mode");
	}
	if (settings->has_setting("agent/llm/max_images_per_step")) {
		options["max_images_per_step"] = settings->get_setting("agent/llm/max_images_per_step");
	}
	if (settings->has_setting("agent/llm/max_images_per_turn")) {
		options["max_images_per_turn"] = settings->get_setting("agent/llm/max_images_per_turn");
	}
	if (settings->has_setting("agent/llm/max_requests_per_minute")) {
		options["max_requests_per_minute"] = settings->get_setting("agent/llm/max_requests_per_minute");
	}
	if (settings->has_setting("agent/llm/max_session_cost_usd")) {
		options["max_session_cost_usd"] = settings->get_setting("agent/llm/max_session_cost_usd");
	}
	if (settings->has_setting("agent/llm/cache_enabled")) {
		options["cache_enabled"] = settings->get_setting("agent/llm/cache_enabled");
	}
	if (settings->has_setting("agent/llm/cache_ttl_sec")) {
		options["cache_ttl_sec"] = settings->get_setting("agent/llm/cache_ttl_sec");
	}
	if (settings->has_setting("agent/llm/cache_max_entries")) {
		options["cache_max_entries"] = settings->get_setting("agent/llm/cache_max_entries");
	}
	if (!options.is_empty()) {
		llm_config_cache = options;
		if (llm != nullptr) {
			llm->configure(options);
		}
	}
#endif
}

void AgentHost::_deferred_load_llm_settings() {
	if (!llm_config_cache.is_empty()) {
		return;
	}
	_load_llm_settings();
	if (llm_config_cache.is_empty()) {
		return;
	}
	if (llm == nullptr) {
		llm = _llm_for_chat(chat_store.active_id(), true);
	}
	if (llm != nullptr) {
		llm->configure(llm_config_cache);
	}
}

void AgentHost::_deferred_attach() {
	if (frame_hooked) {
		return;
	}
	SceneTree *tree = SceneTree::get_singleton();
	if (tree == nullptr) {
		return;
	}
	tree->connect("process_frame", callable_mp(this, &AgentHost::_on_process_frame));
	frame_hooked = true;
	if (!mcp_loaded) {
		mcp_loaded = true;
		const Dictionary report = mcp_manager.load(project_root, &registry);
		_invalidate_tool_cache();
		print_line(vformat("AGENT_MCP_LOADED servers=%d tools=%d errors=%d", Array(report.get("servers", Array())).size(),
				int(report.get("tools", 0)), Array(report.get("errors", Array())).size()));
	}
#ifdef TOOLS_ENABLED
	_ensure_dock();
#endif
}

void AgentHost::_on_process_frame() {
	const uint64_t frame_started = Time::get_singleton()->get_ticks_usec();
	if (runtime != nullptr) {
		runtime->on_frame();
	}
	if (llm != nullptr) {
		llm->poll();
	}
	for (const KeyValue<String, LlmAgent *> &E : llm_agents) {
		if (E.value != nullptr && E.value != llm) {
			E.value->poll();
		}
	}
	_resume_deferred_team_writes();
	_poll_subagents();
	_poll_visual_preview();
	_dispatch_team_queues();
	// Recurring tasks are checked on a slow tick, not every frame: the check
	// reads a JSON file and a delivery opens a whole turn.
	{
		const uint64_t tick_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
		if (llm != nullptr && (last_schedule_tick_ms == 0 || tick_ms >= last_schedule_tick_ms + 10000)) {
			last_schedule_tick_ms = tick_ms;
			schedule_tick(0);
		}
	}
	if (external != nullptr) {
		external->poll();
	}
	import_queue.tick();
	exec_jobs_reap();
	chat_store.tick();
	{
		const uint64_t evict_now_ms = Time::get_singleton() != nullptr ? Time::get_singleton()->get_ticks_msec() : 0;
		if (evict_now_ms >= llm_evict_next_ms) {
			llm_evict_next_ms = evict_now_ms + 30000;
			_evict_idle_llm_agents();
		}
	}
#ifdef TOOLS_ENABLED
	_ensure_dock();
	if (dock != nullptr) {
		const uint64_t llm_revision = _llm_revision_sum();
		// A live stream changes every frame, but a full dock refresh is far too
		// expensive to run at frame rate. Between tokens nothing else moves, so
		// the transcript sat still until the turn settled. Use a short time-based
		// interval while a model is streaming and the old coarse tick otherwise.
		const bool streaming = llm != nullptr && llm->is_busy();
		const uint64_t now_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
		const uint64_t refresh_interval_ms = streaming ? 100 : 500;
		dock_tick++;
		if (now_ms >= dock_last_refresh_ms + refresh_interval_ms &&
				(call_count != dock_call_count || llm_revision != dock_llm_revision)) {
			dock_last_refresh_ms = now_ms;
			_refresh_dock();
		}
	}
#endif
	frame_times_us.push_back(int64_t(Time::get_singleton()->get_ticks_usec() - frame_started));
	if (frame_times_us.size() > 512) {
		frame_times_us.remove_at(0);
	}
	if (frame_smoke && frame_times_us.size() == 120) {
		print_line("AGENT_FRAME_SMOKE=" + JSON::stringify(get_snapshot()));
		if (SceneTree::get_singleton() != nullptr) {
			SceneTree::get_singleton()->quit(0);
		}
	}
}

void AgentHost::_bind_methods() {
	ADD_SIGNAL(MethodInfo("kernel_event", PropertyInfo(Variant::DICTIONARY, "event")));
	ClassDB::bind_method(D_METHOD("register_hook", "name", "phase", "handler"), &AgentHost::register_hook);
	ClassDB::bind_method(D_METHOD("unregister_hook", "name"), &AgentHost::unregister_hook);
	ClassDB::bind_method(D_METHOD("list_hooks"), &AgentHost::list_hooks);
	ClassDB::bind_method(D_METHOD("has_hooks", "phase"), &AgentHost::has_hooks);
	ClassDB::bind_method(D_METHOD("run_hook_phase", "phase", "context"), &AgentHost::run_hook_phase, DEFVAL(Dictionary()));
	ClassDB::bind_method(D_METHOD("call_tool", "name", "args", "dry_run", "confirm"), &AgentHost::call_tool_bind, DEFVAL(Dictionary()), DEFVAL(true), DEFVAL(false));
	ClassDB::bind_method(D_METHOD("call_tool_ex", "session_id", "name", "args", "options"), &AgentHost::call_tool_ex, DEFVAL(Dictionary()));
	ClassDB::bind_method(D_METHOD("create_session", "tier"), &AgentHost::create_session);
	ClassDB::bind_method(D_METHOD("close_session", "session_id"), &AgentHost::close_session);
	ClassDB::bind_method(D_METHOD("cancel_session", "session_id", "reason"), &AgentHost::cancel_session, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("get_session", "session_id"), &AgentHost::get_session);
	ClassDB::bind_method(D_METHOD("list_sessions"), &AgentHost::list_sessions);
	ClassDB::bind_method(D_METHOD("set_host_tier", "tier"), &AgentHost::set_host_tier);
	ClassDB::bind_method(D_METHOD("request_confirmation", "session_id", "name", "args", "dry_run"), &AgentHost::request_confirmation, DEFVAL(Dictionary()), DEFVAL(false));
	ClassDB::bind_method(D_METHOD("get_call", "call_id"), &AgentHost::get_call);
	ClassDB::bind_method(D_METHOD("get_snapshot"), &AgentHost::get_snapshot);
	ClassDB::bind_method(D_METHOD("agent_metrics"), &AgentHost::agent_metrics);
	ClassDB::bind_method(D_METHOD("export_execution_evidence", "chat_id"), &AgentHost::export_execution_evidence, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("visual_chat_dir", "chat_id"), &AgentHost::visual_chat_dir, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("list_tools"), &AgentHost::list_tools);
	ClassDB::bind_method(D_METHOD("tool_capabilities"), &AgentHost::tool_capabilities);
	ClassDB::bind_method(D_METHOD("list_tools_for_session", "session_id"), &AgentHost::list_tools_for_session);
	ClassDB::bind_method(D_METHOD("mcp_status"), &AgentHost::mcp_status);
	ClassDB::bind_method(D_METHOD("mcp_reload"), &AgentHost::mcp_reload);
	ClassDB::bind_method(D_METHOD("mcp_config_text"), &AgentHost::mcp_config_text);
	ClassDB::bind_method(D_METHOD("mcp_save_config", "text"), &AgentHost::mcp_save_config);
	ClassDB::bind_method(D_METHOD("skills_status"), &AgentHost::skills_status);
	ClassDB::bind_method(D_METHOD("skills_reload"), &AgentHost::skills_reload);
	ClassDB::bind_method(D_METHOD("skill_roots"), &AgentHost::skill_roots);
	ClassDB::bind_method(D_METHOD("register_command", "name", "schema", "handler"), &AgentHost::register_game_command);
	ClassDB::bind_method(D_METHOD("unregister_command", "name"), &AgentHost::unregister_game_command);
	ClassDB::bind_method(D_METHOD("list_commands"), &AgentHost::list_game_commands);
	ClassDB::bind_method(D_METHOD("llm_configure", "options"), &AgentHost::llm_configure);
	ClassDB::bind_method(D_METHOD("llm_describe"), &AgentHost::llm_describe);
	ClassDB::bind_method(D_METHOD("llm_reload_settings"), &AgentHost::llm_reload_settings);
	ClassDB::bind_method(D_METHOD("llm_cache_stats"), &AgentHost::llm_cache_stats);
	ClassDB::bind_method(D_METHOD("llm_cache_clear"), &AgentHost::llm_cache_clear);
	ClassDB::bind_method(D_METHOD("llm_ask", "prompt", "session_id", "images"), &AgentHost::llm_ask, DEFVAL(String()), DEFVAL(Array()));
	ClassDB::bind_method(D_METHOD("llm_steer", "prompt", "session_id", "images", "chat_id"), &AgentHost::llm_steer, DEFVAL(String()), DEFVAL(Array()), DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_steer_remove", "chat_id", "index"), &AgentHost::llm_steer_remove);
	ClassDB::bind_method(D_METHOD("llm_retry"), &AgentHost::llm_retry);
	ClassDB::bind_method(D_METHOD("llm_fork", "chat_id", "message_index", "prompt", "images"), &AgentHost::llm_fork, DEFVAL(Array()));
	ClassDB::bind_method(D_METHOD("llm_retry_failed_tools", "chat_id"), &AgentHost::llm_retry_failed_tools, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_retry_tool", "call_id", "args", "override_args"), &AgentHost::llm_retry_tool, DEFVAL(Dictionary()), DEFVAL(false));
	ClassDB::bind_method(D_METHOD("llm_retry_chat", "chat_id"), &AgentHost::llm_retry_chat);
	ClassDB::bind_method(D_METHOD("schedule_tick", "now_ms"), &AgentHost::schedule_tick, DEFVAL(int64_t(0)));
	ClassDB::bind_method(D_METHOD("llm_retry_tool_chat", "chat_id", "call_id", "args", "override_args"), &AgentHost::llm_retry_tool_chat, DEFVAL(Dictionary()), DEFVAL(false));
	ClassDB::bind_method(D_METHOD("llm_approve", "approve", "reason", "remember", "preference"), &AgentHost::llm_approve, DEFVAL(String()), DEFVAL(false), DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_approve_chat", "chat_id", "approve", "reason", "remember", "preference"), &AgentHost::llm_approve_chat, DEFVAL(String()), DEFVAL(false), DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_approve_all", "approve", "reason", "remember", "preference"), &AgentHost::llm_approve_all, DEFVAL(String()), DEFVAL(false), DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_pending_approvals"), &AgentHost::llm_pending_approvals);
	ClassDB::bind_method(D_METHOD("llm_state"), &AgentHost::llm_state);
	ClassDB::bind_method(D_METHOD("llm_state_chat", "chat_id"), &AgentHost::llm_state_chat);
	ClassDB::bind_method(D_METHOD("llm_journal", "limit", "chat_id"), &AgentHost::llm_journal, DEFVAL(200), DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_journal_state", "chat_id"), &AgentHost::llm_journal_state, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_journal_projection", "chat_id"), &AgentHost::llm_journal_projection, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_set_chat_model", "chat_id", "model"), &AgentHost::llm_set_chat_model);
	ClassDB::bind_method(D_METHOD("llm_set_chat_effort", "chat_id", "effort"), &AgentHost::llm_set_chat_effort);
	ClassDB::bind_method(D_METHOD("llm_providers"), &AgentHost::llm_providers);
	ClassDB::bind_method(D_METHOD("llm_route_status", "route"), &AgentHost::llm_route_status, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_upsert_provider", "profile"), &AgentHost::llm_upsert_provider);
	ClassDB::bind_method(D_METHOD("llm_delete_provider", "route"), &AgentHost::llm_delete_provider);
	ClassDB::bind_method(D_METHOD("llm_set_active_route", "route"), &AgentHost::llm_set_active_route);
	ClassDB::bind_method(D_METHOD("llm_select_chat_selection", "chat_id", "selection"), &AgentHost::llm_select_chat_selection);
	ClassDB::bind_method(D_METHOD("llm_plan_state", "chat_id"), &AgentHost::llm_plan_state, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_set_chat_plan_mode", "chat_id", "enabled"), &AgentHost::llm_set_chat_plan_mode);
	ClassDB::bind_method(D_METHOD("llm_forget_preference", "tool", "chat_id"), &AgentHost::llm_forget_preference, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_clear_preferences", "chat_id"), &AgentHost::llm_clear_preferences, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("chat_tool_preferences", "chat_id"), &AgentHost::chat_tool_preferences, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("chat_store_tool_preferences", "chat_id", "preferences"), &AgentHost::chat_store_tool_preferences);
	ClassDB::bind_method(D_METHOD("llm_cards"), &AgentHost::llm_cards);
	ClassDB::bind_method(D_METHOD("llm_context"), &AgentHost::llm_context);
	ClassDB::bind_method(D_METHOD("design_memory"), &AgentHost::design_memory);
	ClassDB::bind_method(D_METHOD("llm_cancel"), &AgentHost::llm_cancel);
	ClassDB::bind_method(D_METHOD("llm_cancel_chat", "chat_id"), &AgentHost::llm_cancel_chat);
	ClassDB::bind_method(D_METHOD("llm_history"), &AgentHost::llm_history);
	ClassDB::bind_method(D_METHOD("llm_resources"), &AgentHost::llm_resources);
	ClassDB::bind_method(D_METHOD("llm_revert_writes"), &AgentHost::llm_revert_writes);
	ClassDB::bind_method(D_METHOD("llm_keep_writes"), &AgentHost::llm_keep_writes);
	ClassDB::bind_method(D_METHOD("llm_reset"), &AgentHost::llm_reset);
	ClassDB::bind_method(D_METHOD("llm_chats"), &AgentHost::llm_chats);
	ClassDB::bind_method(D_METHOD("llm_new_chat", "title"), &AgentHost::llm_new_chat, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_set_role", "chat_id", "role"), &AgentHost::llm_set_role);
	ClassDB::bind_method(D_METHOD("llm_set_roles", "chat_id", "roles"), &AgentHost::llm_set_roles);
	ClassDB::bind_method(D_METHOD("team_policy"), &AgentHost::team_policy_state);
	ClassDB::bind_method(D_METHOD("team_policy_reload"), &AgentHost::team_policy_reload);
	ClassDB::bind_method(D_METHOD("work_mode_state"), &AgentHost::work_mode_state);
	ClassDB::bind_method(D_METHOD("set_work_mode", "mode"), &AgentHost::set_work_mode);
	ClassDB::bind_method(D_METHOD("work_mode_prompt"), &AgentHost::work_mode_prompt);
	ClassDB::bind_method(D_METHOD("team_policy_allows", "role", "tool"), &AgentHost::team_policy_allows);
	ClassDB::bind_method(D_METHOD("team_policy_allows_roles", "roles", "tool"), &AgentHost::team_policy_allows_roles);
	ClassDB::bind_method(D_METHOD("chat_team_role", "chat_id"), &AgentHost::chat_team_role);
	ClassDB::bind_method(D_METHOD("chat_team_roles", "chat_id"), &AgentHost::chat_team_roles);
	ClassDB::bind_method(D_METHOD("list_tools_for_role", "session_id", "role"), &AgentHost::list_tools_for_role);
	ClassDB::bind_method(D_METHOD("list_tools_for_roles", "session_id", "roles", "read_only"), &AgentHost::list_tools_for_roles, DEFVAL(false));
	ClassDB::bind_method(D_METHOD("is_tool_read_only", "tool"), &AgentHost::is_tool_read_only);
	ClassDB::bind_method(D_METHOD("tool_policy", "session_id", "tool"), &AgentHost::tool_policy);
	ClassDB::bind_method(D_METHOD("llm_subagent_spawn", "chat_id", "session_id", "task", "roles", "max_steps", "timeout_ms", "team_mode", "write_enabled", "write_tools", "write_paths", "display_task"), &AgentHost::llm_subagent_spawn, DEFVAL(Array()), DEFVAL(12), DEFVAL(300000), DEFVAL(false), DEFVAL(false), DEFVAL(Array()), DEFVAL(Array()), DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_subagent_wait", "chat_id", "child_id"), &AgentHost::llm_subagent_wait);
	ClassDB::bind_method(D_METHOD("llm_subagent_wait_for", "chat_id", "child_id", "timeout_ms"), &AgentHost::llm_subagent_wait_for, DEFVAL(0));
	ClassDB::bind_method(D_METHOD("llm_subagent_cancel", "chat_id", "child_id", "reason"), &AgentHost::llm_subagent_cancel, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_subagent_pause", "chat_id", "child_id"), &AgentHost::llm_subagent_pause);
	ClassDB::bind_method(D_METHOD("llm_subagent_resume", "chat_id", "child_id"), &AgentHost::llm_subagent_resume);
	ClassDB::bind_method(D_METHOD("llm_subagents", "chat_id"), &AgentHost::llm_subagents);
	ClassDB::bind_method(D_METHOD("llm_team_roster", "chat_id"), &AgentHost::llm_team_roster);
	ClassDB::bind_method(D_METHOD("llm_team_spawn", "chat_id", "session_id", "tasks", "max_steps", "timeout_ms"), &AgentHost::llm_team_spawn, DEFVAL(12), DEFVAL(300000));
	ClassDB::bind_method(D_METHOD("llm_team_enqueue", "chat_id", "session_id", "tasks", "max_steps", "timeout_ms"), &AgentHost::llm_team_enqueue, DEFVAL(12), DEFVAL(300000));
	ClassDB::bind_method(D_METHOD("llm_team_auto_resume", "chat_id", "enabled"), &AgentHost::llm_team_auto_resume);
	ClassDB::bind_method(D_METHOD("llm_team_status", "chat_id"), &AgentHost::llm_team_status);
	ClassDB::bind_method(D_METHOD("llm_team_report", "chat_id"), &AgentHost::llm_team_report);
	ClassDB::bind_method(D_METHOD("llm_team_approve", "chat_id", "child_id", "approve", "reason", "actor"), &AgentHost::llm_team_approve, DEFVAL(String()), DEFVAL(String("team_lead")));
	ClassDB::bind_method(D_METHOD("llm_team_cancel", "chat_id", "child_id", "task_id"), &AgentHost::llm_team_cancel, DEFVAL(String()), DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_team_queue_move", "chat_id", "task_id", "delta"), &AgentHost::llm_team_queue_move);
	ClassDB::bind_method(D_METHOD("apply_file_state_for_undo", "path", "exists", "text"), &AgentHost::apply_file_state_for_undo);
	ClassDB::bind_method(D_METHOD("is_tool_visible_default", "name"), &AgentHost::is_tool_visible_default);
	ClassDB::bind_method(D_METHOD("llm_select_chat", "chat_id"), &AgentHost::llm_select_chat);
	ClassDB::bind_method(D_METHOD("llm_rename_chat", "chat_id", "title"), &AgentHost::llm_rename_chat);
	ClassDB::bind_method(D_METHOD("llm_delete_chat", "chat_id"), &AgentHost::llm_delete_chat);
	ClassDB::bind_method(D_METHOD("ui_state"), &AgentHost::ui_state);
	ClassDB::bind_method(D_METHOD("preview_cache_stats"), &AgentHost::preview_cache_stats);
	ClassDB::bind_method(D_METHOD("ui_command", "params"), &AgentHost::ui_command);
}

static Dictionary tool_to_dict(const ToolDef &p_def) {
	Dictionary d;
	d["name"] = String(p_def.name);
	d["summary"] = p_def.summary;
	d["capability"] = p_def.capability;
	Array requires;
	for (int i = 0; i < p_def.requires.size(); i++) {
		requires.push_back(p_def.requires[i]);
	}
	d["requires"] = requires;
	d["tier"] = p_def.tier;
	d["undo"] = p_def.undo;
	d["dry_run"] = p_def.dry_run;
	d["requires_confirmation"] = p_def.requires_confirmation;
	d["async"] = p_def.async;
	d["parallel_safe"] = p_def.parallel_safe;
	d["editor_only"] = p_def.editor_only;
	d["thread"] = p_def.thread;
	Array params;
	for (int i = 0; i < p_def.params.size(); i++) {
		const ParamSpec &p = p_def.params[i];
		Dictionary pd;
		pd["name"] = String(p.name);
		pd["type"] = p.type == ParamType::FLOAT ? String("number") : param_type_name(p.type);
		pd["required"] = p.required;
		if (!p.description.is_empty()) {
			pd["description"] = p.description;
		}
		if (p.has_default) {
			pd["default"] = p.default_value;
		}
		if (p.type == ParamType::INT) {
			pd["min"] = p.min_value;
			pd["max"] = p.max_value;
		}
		if (!p.enum_values.is_empty()) {
			Array values;
			for (int j = 0; j < p.enum_values.size(); j++) {
				values.push_back(p.enum_values[j]);
			}
			pd["enum"] = values;
		}
		params.push_back(pd);
	}
	d["params"] = params;
	if (!p_def.schema.is_empty()) {
		d["schema"] = p_def.schema.duplicate(true);
	}
	if (p_def.passthrough_args) {
		d["passthrough_args"] = true;
	}
	return d;
}

Array AgentHost::list_tools() const {
	return list_tools_for_session(default_session_id);
}

Dictionary AgentHost::mcp_status() const {
	Dictionary out;
	out["loaded"] = mcp_loaded;
	out["servers"] = mcp_manager.status();
	return out;
}

Dictionary AgentHost::mcp_reload() {
	const Dictionary report = mcp_manager.load(project_root, &registry);
	mcp_loaded = true;
	_invalidate_tool_cache();
	print_line(vformat("AGENT_MCP_LOADED servers=%d tools=%d errors=%d", Array(report.get("servers", Array())).size(),
			int(report.get("tools", 0)), Array(report.get("errors", Array())).size()));
	return report;
}

Dictionary AgentHost::mcp_config_text() const {
	String path = project_root.is_empty() ? String() : project_root.path_join(".agent").path_join("mcp.json");
	bool exists = false;
	if (!path.is_empty() && FileAccess::exists(path)) {
		exists = true;
	} else if (FileAccess::exists("user://agent_mcp.json")) {
		path = "user://agent_mcp.json";
		exists = true;
	}
	// Editing a project with no config should create the project file rather
	// than silently writing to the user-wide fallback.
	if (path.is_empty()) {
		path = "user://agent_mcp.json";
	}
	Dictionary out;
	out["path"] = path;
	out["exists"] = exists;
	const String absolute = (path.begins_with("res://") || path.begins_with("user://"))
			? ProjectSettings::get_singleton()->globalize_path(path)
			: path;
	out["absolute_path"] = absolute;
	String text;
	if (exists) {
		Ref<FileAccess> file = FileAccess::open(path, FileAccess::READ);
		if (!file.is_null()) {
			text = file->get_as_text();
		}
	}
	out["text"] = text;
	return out;
}

Dictionary AgentHost::mcp_save_config(const String &p_text) {
	Dictionary out;
	const String validation = _mcp_config_validation(p_text);
	if (!validation.is_empty()) {
		out["ok"] = false;
		out["message"] = validation;
		return out;
	}
	const Dictionary current = mcp_config_text();
	const String path = String(current.get("path", ""));
	const String absolute = String(current.get("absolute_path", ""));
	String error;
	if (!absolute.is_empty() && bool(current.get("exists", false))) {
		// Keep the previous config recoverable if the new server set cannot
		// start; the save itself has already passed structural validation.
		Ref<FileAccess> previous = FileAccess::open(absolute, FileAccess::READ);
		if (!previous.is_null()) {
			const String backup = absolute + ".bak";
			String backup_error;
			_stage_write_disk(backup, previous->get_as_text(), false, backup_error);
		}
	}
	if (absolute.is_empty() || !_stage_write_disk(absolute, p_text.strip_edges() + "\n", false, error)) {
		out["ok"] = false;
		out["message"] = error.is_empty() ? "cannot resolve the MCP config path" : error;
		return out;
	}
	const Dictionary reload = mcp_reload();
	out["ok"] = true;
	out["message"] = vformat("Saved %s.", path);
	out["path"] = path;
	out["reload"] = reload;
	return out;
}


Array AgentHost::skill_roots() const {
	const Vector<String> roots = default_skill_roots(project_root);
	Array out;
	for (int i = 0; i < roots.size(); i++) {
		out.push_back(roots[i]);
	}
	return out;
}

LlmAgent *AgentHost::llm_agent_for_chat(const String &p_chat_id) {
	_ensure_active_llm();
	if (p_chat_id.is_empty()) {
		return llm;
	}
	LlmAgent *agent = _llm_for_chat(p_chat_id);
	return agent != nullptr ? agent : llm;
}

Dictionary AgentHost::schedule_tick(int64_t p_now_ms) {
	if (llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	Dictionary out;
	out["ok"] = true;
	out["delivered"] = 0;
	// A turn already in flight owns the chat: deliver on the next tick instead of
	// stacking a second request behind it.
	if (llm->is_busy()) {
		out["reason"] = "busy";
		return out;
	}
	if (llm->is_read_only()) {
		out["reason"] = "read_only";
		return out;
	}
	const int64_t now = p_now_ms > 0 ? p_now_ms : schedule_now_ms();
	out["now_iso"] = schedule_format_ms(now);

	ScheduleStore store;
	Vector<ScheduleStore::DueEntry> due;
	String error;
	if (!store.due(now, due, error)) {
		out["ok"] = false;
		out["code"] = "schedule_failed";
		out["message"] = error;
		return out;
	}
	out["pending"] = due.size();
	if (due.is_empty()) {
		return out;
	}

	// One delivery per tick, oldest first: a backlog drains in order rather than
	// collapsing into the newest prompt.
	const ScheduleStore::DueEntry entry = due[0];
	LlmAgent *agent = llm;
	if (!entry.task.target.is_empty()) {
		LlmAgent *target = _llm_for_chat(entry.task.target);
		if (target == nullptr) {
			out["reason"] = "target_chat_unknown";
			out["message"] = "no chat " + entry.task.target;
			return out;
		}
		agent = target;
	}
	if (agent->is_busy()) {
		out["reason"] = "target_busy";
		return out;
	}

	const Dictionary asked = agent->ask(entry.task.prompt, default_session_id);
	if (!bool(asked.get("ok", false))) {
		// Not recorded: a delivery that never opened a turn is still owed, and the
		// next tick tries again.
		out["reason"] = "delivery_failed";
		out["code"] = asked.get("code", String("delivery_failed"));
		out["message"] = asked.get("message", String());
		return out;
	}

	String mark_error;
	if (!store.mark_run(entry.task.id, entry.at_ms, mark_error)) {
		out["reason"] = "mark_failed";
		out["message"] = mark_error;
		return out;
	}
	Dictionary delivered;
	delivered["id"] = entry.task.id;
	delivered["at"] = entry.at_ms;
	delivered["at_iso"] = schedule_format_ms(entry.at_ms);
	delivered["rule"] = entry.task.rule;
	delivered["prompt"] = entry.task.prompt;
	delivered["manual"] = entry.task.has_run_requested;
	delivered["chat_id"] = agent->get_chat_id();
	out["delivered"] = 1;
	out["task"] = delivered;
	out["pending"] = due.size() - 1;
	emit_event("schedule_delivered", delivered);
	return out;
}

Dictionary AgentHost::goal_state(const String &p_chat_id) {
	LlmAgent *agent = llm_agent_for_chat(p_chat_id);
	if (agent == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	Dictionary out;
	out["ok"] = true;
	out["chat_id"] = agent->get_chat_id();
	out["goal"] = agent->goal_state();
	return out;
}

Dictionary AgentHost::goal_start(const String &p_chat_id, const String &p_text, int p_max_rounds) {
	LlmAgent *agent = llm_agent_for_chat(p_chat_id);
	if (agent == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	return _goal_result(agent, agent->goal_start(p_text, p_max_rounds));
}

Dictionary AgentHost::goal_end(const String &p_chat_id, const String &p_reason, const String &p_note) {
	LlmAgent *agent = llm_agent_for_chat(p_chat_id);
	if (agent == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	return _goal_result(agent, agent->goal_end(p_reason, p_note));
}

void AgentHost::_refresh_skill_tool_summary() {
	const StringName tool_name = "skill.load";
	const ToolDef *def = registry.find(tool_name);
	if (def == nullptr) {
		return;
	}
	// Keep the authored summary as the base so repeated reloads do not stack
	// rosters on top of each other.
	String base = def->summary;
	const int marker = base.find(" Available skills:");
	if (marker >= 0) {
		base = base.substr(0, marker);
	}
	const String roster = skill_roster_summary(skill_scan_cache);
	registry.set_summary(tool_name, roster.is_empty() ? base : base + " " + roster);
}

Dictionary AgentHost::skills_reload() {
	// Shipped packs first: they land in `user://agent_skills/<pack>/`, and the
	// scan below then sees them like any installed skill. A pack directory that
	// already exists is left alone - that copy may be the user's edited one.
	Vector<String> materialize_problems;
	int packs_written = 0;
	int packs_kept = 0;
	int pack_count = 0;
	String pack_names;
	if (bundled_skills_enabled) {
		Vector<String> archive_problems;
		const String blob = String::utf8(k_bundled_skill_archive, k_bundled_skill_archive_size);
		const Vector<BundledSkillFile> files = parse_bundled_archive(blob, archive_problems);
		pack_count = 0;
		{
			HashSet<String> seen;
			for (int i = 0; i < files.size(); i++) {
				if (!seen.has(files[i].pack)) {
					seen.insert(files[i].pack);
					pack_count++;
				}
			}
		}
		pack_names = bundled_pack_summary(files);
		const BundledSkillReport report = materialize_bundled_skills(files, "user://agent_skills");
		packs_written = report.packs_written.size();
		packs_kept = report.kept;
		for (int i = 0; i < archive_problems.size(); i++) {
			materialize_problems.push_back("bundled archive: " + archive_problems[i]);
		}
		for (int i = 0; i < report.problems.size(); i++) {
			materialize_problems.push_back(report.problems[i]);
		}
		print_line(vformat("AGENT_SKILL_PACKS packs=%d written=%d kept=%d problems=%d", pack_count, packs_written, packs_kept, materialize_problems.size()));
	}

	skill_scan_cache = scan_skills(default_skill_roots(project_root));
	skill_scan_valid = true;
	_refresh_skill_tool_summary();
	_invalidate_tool_cache();

	Array names;
	for (int i = 0; i < skill_scan_cache.skills.size(); i++) {
		names.push_back(skill_scan_cache.skills[i].name);
	}
	Array skipped;
	for (int i = 0; i < skill_scan_cache.skipped.size(); i++) {
		skipped.push_back(skill_scan_cache.skipped[i]);
	}
	Array warnings;
	for (int i = 0; i < skill_scan_cache.warnings.size(); i++) {
		warnings.push_back(skill_scan_cache.warnings[i]);
	}
	for (int i = 0; i < materialize_problems.size(); i++) {
		warnings.push_back(materialize_problems[i]);
	}
	print_line(vformat("AGENT_SKILLS_LOADED skills=%d skipped=%d warnings=%d", names.size(), skipped.size(), warnings.size()));
	Dictionary out;
	out["ok"] = true;
	out["count"] = names.size();
	out["names"] = names;
	out["skipped"] = skipped;
	out["warnings"] = warnings;
	out["roots"] = skill_roots();
	Array roles;
	for (int i = 0; i < skill_scan_cache.skills.size(); i++) {
		Dictionary entry;
		entry["name"] = skill_scan_cache.skills[i].name;
		Array names_for_role;
		for (int r = 0; r < skill_scan_cache.skills[i].roles.size(); r++) {
			names_for_role.push_back(skill_scan_cache.skills[i].roles[r]);
		}
		entry["roles"] = names_for_role;
		entry["files"] = skill_scan_cache.skills[i].files.size();
		roles.push_back(entry);
	}
	out["packs"] = pack_names;
	out["packs_shipped"] = pack_count;
	out["packs_written"] = packs_written;
	out["packs_kept"] = packs_kept;
	out["skills"] = roles;
	return out;
}

Dictionary AgentHost::skills_status() {
	return skills_reload();
}

namespace {

// One line per playbook, slug first so the model can copy it verbatim into
// `playbook.load`. Capped because a long index is worse than a short one: the
// full list is one `playbook.list` call away.
String _playbook_index_line(const PlaybookScan &p_scan, int p_max) {
	String text;
	int shown = 0;
	for (int i = 0; i < p_scan.books.size() && shown < p_max; i++) {
		const Playbook &book = p_scan.books[i];
		if (!text.is_empty()) {
			text += "; ";
		}
		text += book.slug + " — " + book.when;
		shown++;
	}
	if (p_scan.books.size() > shown) {
		text += vformat("; (+%d more via playbook.list)", p_scan.books.size() - shown);
	}
	return text;
}

} // namespace

void AgentHost::_refresh_playbook_tool_summary() {
	const StringName tool_name = "playbook.load";
	const ToolDef *def = registry.find(tool_name);
	if (def == nullptr) {
		return;
	}
	String base = def->summary;
	const int marker = base.find(" Available playbooks:");
	if (marker >= 0) {
		base = base.substr(0, marker);
	}
	const String index = _playbook_index_line(playbook_scan_cache, 10);
	registry.set_summary(tool_name, index.is_empty() ? base : base + " Available playbooks: " + index);
	// Asserted by the G410 driver: the index has to be in the description before
	// the first request, not only after a discovery call.
	print_line(vformat("AGENT_PLAYBOOK_INDEX_LEN=%d", (base + " Available playbooks: " + index).length()));
}

Dictionary AgentHost::playbooks_reload() {
	playbook_scan_cache = scan_playbooks(default_playbook_roots(project_root));
	_refresh_playbook_tool_summary();
	_invalidate_tool_cache();

	Array names;
	for (int i = 0; i < playbook_scan_cache.books.size(); i++) {
		names.push_back(playbook_scan_cache.books[i].slug);
	}
	Array problems;
	for (int i = 0; i < playbook_scan_cache.problems.size(); i++) {
		problems.push_back(playbook_scan_cache.problems[i]);
	}
	Array overrides;
	for (int i = 0; i < playbook_scan_cache.overrides.size(); i++) {
		overrides.push_back(playbook_scan_cache.overrides[i]);
	}
	// Printed so a headless probe can assert the shipped set without a tool call,
	// the same way AGENT_SKILLS_LOADED does for skills.
	print_line(vformat("AGENT_PLAYBOOKS_LOADED playbooks=%d problems=%d overrides=%d", names.size(), problems.size(), overrides.size()));
	Dictionary out;
	out["ok"] = true;
	out["count"] = names.size();
	out["names"] = names;
	out["problems"] = problems;
	out["overrides"] = overrides;
	out["roots"] = playbook_roots();
	return out;
}

Array AgentHost::playbook_roots() const {
	const Vector<String> roots = default_playbook_roots(project_root);
	Array out;
	for (int i = 0; i < roots.size(); i++) {
		out.push_back(roots[i]);
	}
	return out;
}

Dictionary AgentHost::tool_capabilities() const {
	Dictionary out;
	LocalVector<const ToolDef *> defs;
	registry.list_sorted(defs);
	for (int i = 0; i < int(defs.size()); i++) {
		out[String(defs[i]->name)] = defs[i]->capability;
	}
	return out;
}

Array AgentHost::list_tools_for_session(const String &p_session_id) const {
	const Array *cached = tool_cache.getptr(p_session_id);
	if (cached != nullptr) {
		return *cached;
	}
	Array out;
	const AgentSession *session = _find_session(p_session_id);
	if (session == nullptr) {
		return out;
	}
	LocalVector<const ToolDef *> defs;
	registry.list_sorted(defs);
	for (int i = 0; i < int(defs.size()); i++) {
		const ToolDef *def = defs[i];
		if (!_tool_visible(*session, *def)) {
			continue;
		}
		out.push_back(tool_to_dict(*def));
	}
	tool_cache[p_session_id] = out;
	return out;
}

Array AgentHost::list_tools_for_role(const String &p_session_id, const String &p_role) const {
	Array roles;
	if (!p_role.is_empty()) {
		roles.push_back(p_role);
	}
	return list_tools_for_roles(p_session_id, roles);
}

Array AgentHost::list_tools_for_roles(const String &p_session_id, const Array &p_roles, bool p_read_only) const {
	const Array visible = list_tools_for_session(p_session_id);
	if (is_full_access()) {
		// G162: full access ignores role policy for both parent and child. The
		// role remains a UX label and a prompt hint, not a capability boundary.
		return visible;
	}
	if (!team_policy.is_loaded()) {
		if (!p_read_only) {
			return visible;
		}
		Array filtered;
		for (int i = 0; i < visible.size(); i++) {
			if (visible[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary tool = visible[i];
			if (String(tool.get("capability", "")).ends_with(".read")) {
				filtered.push_back(visible[i]);
			}
		}
		return filtered;
	}
	Array out;
	for (int i = 0; i < visible.size(); i++) {
		if (visible[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary tool = visible[i];
		const String tool_name = String(tool.get("name", ""));
		const String capability = String(tool.get("capability", ""));
		if (p_read_only && !capability.ends_with(".read")) {
			continue;
		}
		if (team_policy.allows(p_roles, tool_name)) {
			out.push_back(visible[i]);
		}
	}
	return out;
}

bool AgentHost::is_tool_read_only(const String &p_tool) const {
	const ToolDef *def = registry.find(StringName(p_tool));
	return def != nullptr && def->capability.ends_with(".read");
}

Dictionary AgentHost::tool_policy(const String &p_session_id, const String &p_tool) const {
	Dictionary out;
	AgentSession *session = _find_session(p_session_id);
	const ToolDef *def = registry.find(StringName(p_tool));
	out["exists"] = def != nullptr;
	out["visible"] = def != nullptr && session != nullptr && _tool_visible(*session, *def);
	if (def == nullptr || session == nullptr) {
		out["parallel_safe"] = false;
		return out;
	}
	const bool read_only = def->capability.ends_with(".read") || def->parallel_safe;
	// Parallel batches run on WorkerThreadPool workers, so a tool may only join
	// one when its contract says it is safe off the main thread. Every
	// thread="main" tool touches editor/SceneTree singletons that are
	// main-thread only (workspace.read reads the open ScriptEditor buffer,
	// engine.info queries DisplayServer), so those stay on the serial path.
	bool parallel = def->parallel_safe && !def->requires_confirmation && def->thread == "worker";
	// workspace.read/search can see the session staging overlay. That overlay is
	// main-thread state, so a batch is only safe when the session has no staged
	// files. The scheduler still keeps writes and scene mutations exclusive.
	if (parallel && !list_staged_files(p_session_id).is_empty() &&
			(String(p_tool) == "workspace.read" || String(p_tool) == "workspace.search")) {
		parallel = false;
	}
	if (session->cancel.is_cancelled()) {
		parallel = false;
	}
	out["read_only"] = read_only;
	out["parallel_safe"] = parallel;
	out["requires_confirmation"] = def->requires_confirmation;
	out["thread"] = def->thread;
	return out;
}

Dictionary AgentHost::execute_parallel_tool_body(const String &p_session_id, const String &p_tool, const Dictionary &p_args, const String &p_chat_id, const String &p_call_id) {
	Dictionary out;
	AgentSession *session = _find_session(p_session_id);
	if (session == nullptr) {
		out["prepared"] = false;
		out["result"] = ToolResult::failure(err::NOT_FOUND, "session does not exist").to_dictionary();
		return out;
	}
	const ToolDef *def = registry.find(StringName(p_tool));
	if (def == nullptr || !_tool_visible(*session, *def)) {
		out["prepared"] = false;
		out["result"] = ToolResult::failure(err::NOT_VISIBLE, "tool is unknown or not visible in this session").to_dictionary();
		return out;
	}
	if (!def->parallel_safe || def->requires_confirmation) {
		out["prepared"] = false;
		out["result"] = ToolResult::failure("not_parallel_safe", "tool did not declare a safe read-only batch").to_dictionary();
		return out;
	}
	if (def->thread != "worker") {
		// This runs on a WorkerThreadPool worker. A tool whose contract keeps it
		// on the main thread must never reach a handler from here.
		out["prepared"] = false;
		out["result"] = ToolResult::failure("not_parallel_safe", "tool is declared for the main thread and cannot run in a parallel batch").to_dictionary();
		return out;
	}
	if (session->cancel.is_cancelled()) {
		out["prepared"] = false;
		out["result"] = ToolResult::failure(err::CANCELLED, "session is cancelled").to_dictionary();
		return out;
	}
	{
		const SandboxPolicy policy = sandbox_policy_from_settings();
		const String engine_denial = sandbox_engine_denial(policy, String(p_tool), p_args);
		if (!engine_denial.is_empty()) {
			out["prepared"] = false;
			out["result"] = ToolResult::failure("sandbox_denied", engine_denial).to_dictionary();
			return out;
		}
	}
	if (!is_full_access() && team_policy.is_loaded() && !p_chat_id.is_empty()) {
		const Array roles = chat_team_roles(p_chat_id);
		if (!team_policy.allows(roles, String(p_tool))) {
			out["prepared"] = false;
			out["result"] = ToolResult::failure(err::POLICY_DENIED, "tool is not allowed by the project team policy").to_dictionary();
			return out;
		}
		String bad_path;
		if (!team_policy.allows_args(roles, String(p_tool), p_args, bad_path)) {
			Dictionary data;
			data["path"] = bad_path;
			out["prepared"] = false;
			out["result"] = ToolResult::failure(err::POLICY_DENIED, "tool argument path is outside the project team policy", data).to_dictionary();
			return out;
		}
	}
	Dictionary validated;
	ToolResult validation_failure;
	if (!_validate_tool_args_or_failure(registry, *def, p_args, String(), validated, validation_failure)) {
		out["prepared"] = false;
		out["result"] = validation_failure.to_dictionary();
		return out;
	}
	if (session->cancel.is_cancelled()) {
		out["prepared"] = false;
		out["result"] = ToolResult::failure(err::CANCELLED, "session was cancelled before execution").to_dictionary();
		return out;
	}
	const uint64_t started_us = Time::get_singleton()->get_ticks_usec();
	const uint64_t started_ms = OS::get_singleton()->get_ticks_msec();
	ToolContext ctx;
	ctx.host = this;
	ctx.session = session;
	ctx.cancel = &session->cancel;
	ctx.args = validated;
	ctx.dry_run = false;
	ctx.confirmed = false;
	ctx.stage_writes = false;
	ctx.call_id = p_call_id;
	ctx.session_id = session->id;
	ctx.chat_id = p_chat_id;
	ctx.deadline_ms = 0;
	const int64_t dispatch_us = int64_t(Time::get_singleton()->get_ticks_usec() - started_us);
	ToolResult result = def->handler ? def->handler(ctx) : def->fn(ctx);
	const int64_t elapsed_us = int64_t(Time::get_singleton()->get_ticks_usec() - started_us);
	if (session->cancel.is_cancelled()) {
		Dictionary data;
		data["call_id"] = p_call_id;
		data["reason"] = session->cancel.get_reason();
		data["started"] = true;
		data["completed"] = true;
		data["result"] = result.to_dictionary();
		result = ToolResult::failure(err::CANCELLED, "session was cancelled while the tool was running", data);
	}
	result.call_id = p_call_id;
	out["prepared"] = true;
	out["result"] = result.to_dictionary();
	out["args"] = validated;
	out["started_ms"] = int64_t(started_ms);
	out["dispatch_us"] = dispatch_us;
	out["elapsed_us"] = elapsed_us;
	return out;
}

Dictionary AgentHost::finalize_parallel_tool_body(const String &p_session_id, const String &p_tool, const Dictionary &p_args, const Dictionary &p_outcome, const String &p_chat_id) {
	AgentSession *session = _find_session(p_session_id);
	const Dictionary result_dict = p_outcome.get("result", Dictionary());
	ToolResult result;
	result.ok = bool(result_dict.get("ok", false));
	result.code = String(result_dict.get("code", ""));
	result.message = String(result_dict.get("message", ""));
	result.data = result_dict.get("data", Dictionary());
	result.call_id = String(result_dict.get("call_id", ""));
	result.undo_seq = uint64_t(result_dict.get("undo_seq", 0));
	result.elapsed_ms = int64_t(result_dict.get("elapsed_ms", 0));
	if (result_dict.get("warnings", Variant()).get_type() == Variant::ARRAY) {
		result.warnings = result_dict["warnings"];
	}
	if (session == nullptr) {
		return result.to_dictionary();
	}
	const Dictionary args = p_outcome.get("args", p_args);
	_finalize_tool_call(*session, StringName(p_tool), args, result,
			int64_t(p_outcome.get("dispatch_us", 0)), int64_t(p_outcome.get("elapsed_us", 0)),
			uint64_t(p_outcome.get("started_ms", 0)), false, String(), p_chat_id);
	return result.to_dictionary();
}

bool AgentHost::subagent_can_spawn(const String &p_chat_id) const {
	Subagent *sub = _find_subagent(p_chat_id);
	if (sub == nullptr || sub->status != "running") {
		return false;
	}
	if (sub->depth >= SUBAGENT_MAX_DEPTH) {
		return false;
	}
	// Only an orchestrator child inherits the lead's orchestration duty. A
	// normal specialist cannot quietly grow its own team.
	return sub->roles.has("orchestrator");
}

bool AgentHost::is_subagent_orchestration_tool(const String &p_chat_id, const String &p_tool) const {
	if (!subagent_can_spawn(p_chat_id)) {
		return false;
	}
	return p_tool == "agent.spawn" || p_tool == "agent.wait" ||
			p_tool == "agent.cancel";
}

Array AgentHost::list_subagent_orchestration_tools(const String &p_session_id, const String &p_chat_id) const {
	Array out;
	const Array roles = chat_team_roles(p_chat_id);
	const Array visible = list_tools_for_session(p_session_id);
	for (int i = 0; i < visible.size(); i++) {
		if (visible[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary tool = visible[i];
		const String name = String(tool.get("name", ""));
		if (name != "agent.spawn" && name != "agent.wait" && name != "agent.cancel") {
			continue;
		}
		if (!team_policy.is_loaded() || team_policy.allows(roles, name)) {
			out.push_back(visible[i]);
		}
	}
	return out;
}

String AgentHost::get_tools_json() const {
	if (cached_tools_json.is_empty()) {
		cached_tools_json = JSON::stringify(list_tools());
	}
	return cached_tools_json;
}

Dictionary AgentHost::get_snapshot() const {
	Dictionary d;
	AgentSession *session = _find_session(default_session_id);
	d["mode"] = _mode_name();
	d["tier"] = host_tier;
	d["work_mode"] = work_mode_state();
	d["project_root"] = project_root;
	d["session_id"] = default_session_id;
	d["sessions"] = int64_t(sessions.size());
	d["capability_names"] = session != nullptr ? session->capabilities.names() : Array();
	const Array tools = list_tools();
	d["capabilities"] = tools;
	d["tools"] = tools;
	d["call_count"] = int64_t(call_count);
	d["last_call"] = last_call;
	d["execution"] = _execution_snapshot();
	d["task"] = task_store.snapshot(default_session_id);
	d["runtime"] = runtime != nullptr ? runtime->snapshot() : Dictionary();
#ifdef TOOLS_ENABLED
	d["dock"] = dock != nullptr;
	d["dock_visible"] = dock != nullptr && dock->is_visible();
#endif
	Vector<int64_t> sorted = call_times_us;
	sorted.sort();
	if (!sorted.is_empty()) {
		const int p50 = CLAMP(int(sorted.size() * 0.50), 0, int(sorted.size()) - 1);
		const int p99 = CLAMP(int(sorted.size() * 0.99), 0, int(sorted.size()) - 1);
		d["dispatch_p50_us"] = sorted[p50];
		d["dispatch_p99_us"] = sorted[p99];
	}
	d["dispatch_samples"] = int64_t(sorted.size());
	Vector<int64_t> sorted_frames = frame_times_us;
	sorted_frames.sort();
	if (!sorted_frames.is_empty()) {
		const int p50_frame = CLAMP(int(sorted_frames.size() * 0.50), 0, int(sorted_frames.size()) - 1);
		d["frame_overhead_p50_us"] = sorted_frames[p50_frame];
		d["frame_overhead_max_us"] = sorted_frames[sorted_frames.size() - 1];
		d["frame_samples"] = int64_t(sorted_frames.size());
	}
	return d;
}

Dictionary AgentHost::agent_metrics() const {
	return AgentMetrics::singleton().snapshot();
}

Dictionary AgentHost::tool_search_preview(const Dictionary &p_args) const {
	if (llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	return llm->preview_tool_search(p_args);
}

String AgentHost::visual_chat_dir(const String &p_chat_id) const {
	const String chat = p_chat_id.is_empty() ? chat_store.active_id() : p_chat_id;
	if (chat.is_empty() || chat.contains("..") || chat.contains("/") || chat.contains("\\") ||
			chat.contains(":")) {
		return String();
	}
	return PreviewService::visual_chat_dir(chat);
}

Dictionary AgentHost::export_execution_evidence(const String &p_chat_id) {
	const String chat = p_chat_id.is_empty() ? chat_store.active_id() : p_chat_id;
	// The method is only bound for the editor UI, but keep it from being used
	// as a path-traversal primitive if a script ever passes a crafted chat id.
	if (chat.is_empty() || chat.contains("..") || chat.contains("/") || chat.contains("\\") ||
			chat.contains(":")) {
		Dictionary data;
		data["chat_id"] = chat;
		return ToolResult::failure(err::INVALID_PARAMS, "invalid chat id for evidence export", data)
				.to_dictionary();
	}
	if (visual_state.is_empty() || visual_chat_id != chat) {
		Dictionary data;
		data["chat_id"] = chat;
		data["fix"] = "run a visual write first; the stage has no before/after evidence yet";
		return ToolResult::failure(err::PRECONDITION_FAILED, "no execution evidence to export", data).to_dictionary();
	}
	const int64_t stamp = int64_t(Time::get_singleton()->get_unix_time_from_system());
	const String dir = PreviewService::visual_chat_dir(chat).path_join("evidence-" + itos(stamp));
	const String absolute_dir = ProjectSettings::get_singleton()->globalize_path(dir);
	const Error mkdir_error = DirAccess::make_dir_recursive_absolute(absolute_dir);
	if (mkdir_error != OK && mkdir_error != ERR_ALREADY_EXISTS) {
		Dictionary data;
		data["path"] = dir;
		data["error"] = int(mkdir_error);
		return ToolResult::failure("io_error", "cannot create the evidence directory", data).to_dictionary();
	}

	Array files;
	Dictionary previews;
	auto copy_preview = [&](const Dictionary &p_frame, const String &p_name, const String &p_parent,
							   const String &p_relative) -> bool {
		const String src = String(p_frame.get("path", ""));
		if (src.is_empty() || String(p_frame.get("status", "")) != "ok") {
			return false;
		}
		const Vector<uint8_t> bytes = FileAccess::get_file_as_bytes(src);
		if (bytes.is_empty()) {
			return false;
		}
		const String dst = p_parent.path_join(p_name);
		Ref<FileAccess> out = FileAccess::open(dst, FileAccess::WRITE);
		if (out.is_null()) {
			return false;
		}
		out->store_buffer(bytes.ptr(), bytes.size());
		out->flush();
		files.push_back(p_relative);
		previews[p_name.get_basename()] = p_relative;
		return true;
	};
	copy_preview(Dictionary(visual_state.get("before", Dictionary())), "before.png", dir, "before.png");
	copy_preview(Dictionary(visual_state.get("after", Dictionary())), "after.png", dir, "after.png");

	Array history = _visual_history_snapshot(chat);
	Array history_payload;
	if (!history.is_empty()) {
		const String history_dir = dir.path_join("history");
		const String absolute_history = ProjectSettings::get_singleton()->globalize_path(history_dir);
		DirAccess::make_dir_recursive_absolute(absolute_history);
		for (int i = 0; i < history.size(); i++) {
			if (history[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			Dictionary entry = Dictionary(history[i]).duplicate(true);
			const String call = String(entry.get("call_id", "call"));
			String safe_call = call.replace("/", "_").replace("\\", "_").replace(":", "_");
			if (safe_call.is_empty()) {
				safe_call = "call";
			}
			const String before_name = safe_call + "-before.png";
			const String after_name = safe_call + "-after.png";
			if (copy_preview(Dictionary(entry.get("before", Dictionary())), before_name, history_dir,
						"history/" + before_name)) {
				entry["before_file"] = "history/" + before_name;
			}
			if (copy_preview(Dictionary(entry.get("after", Dictionary())), after_name, history_dir,
						"history/" + after_name)) {
				entry["after_file"] = "history/" + after_name;
			}
			history_payload.push_back(entry);
		}
	}

	const Array all_cards = llm_cards();
	Array cards;
	const int card_start = all_cards.size() > 64 ? all_cards.size() - 64 : 0;
	for (int i = card_start; i < all_cards.size(); i++) {
		cards.push_back(all_cards[i]);
	}
	const Array child_agents = llm_subagents(chat);
	const Array queue = _team_queue_for_chat(chat);
	const Dictionary task = task_store.snapshot(default_session_id);
	LlmAgent *agent = _llm_for_chat(chat, false);
	const Dictionary state = agent != nullptr ? agent->state() : Dictionary();

	Dictionary execution = visual_state.duplicate(true);
	execution["history"] = history;
	Dictionary payload;
	payload["version"] = 1;
	payload["exported_at"] = stamp;
	payload["chat_id"] = chat;
	payload["execution"] = execution;
	payload["history"] = history_payload;
	payload["previews"] = previews;
	payload["task"] = task;
	payload["cards"] = cards;
	payload["subagents"] = child_agents;
	payload["queue"] = queue;
	payload["stage"] = ExecutionPresentation::build(state, task, cards, child_agents, queue, execution);
	const String json_path = dir.path_join("evidence.json");
	const String absolute_json = ProjectSettings::get_singleton()->globalize_path(json_path);
	Ref<FileAccess> file = FileAccess::open(absolute_json, FileAccess::WRITE);
	if (file.is_null()) {
		Dictionary data;
		data["path"] = dir;
		return ToolResult::failure("io_error", "cannot write evidence.json", data).to_dictionary();
	}
	file->store_string(JSON::stringify(payload, "  "));
	file->flush();

	Dictionary out;
	out["ok"] = true;
	out["path"] = dir;
	out["absolute_path"] = absolute_dir;
	out["json"] = json_path;
	out["files"] = files;
	return out;
}

Array AgentHost::get_recent_calls(int p_limit, const String &p_chat_id) const {
	Array out;
	if (p_limit <= 0) {
		return out;
	}
	// Walk backwards so the limit applies to the selected chat, then restore
	// chronological order for the Activity view.
	for (int i = recent_calls.size() - 1; i >= 0 && out.size() < p_limit; i--) {
		const Dictionary call = recent_calls[i];
		if (!p_chat_id.is_empty()) {
			const String call_chat = String(call.get("chat_id", ""));
			if (!call_chat.is_empty() && call_chat != p_chat_id) {
				continue;
			}
		}
		out.push_back(call);
	}
	out.reverse();
	return out;
}

void AgentHost::apply_file_state_for_undo(const String &p_path, bool p_exists, const String &p_text) {
	if (p_path.is_empty()) {
		return;
	}
	if (!p_exists) {
		if (FileAccess::exists(p_path)) {
			const Error error = DirAccess::remove_absolute(p_path);
			if (error != OK) {
				ERR_PRINT(vformat("agent undo could not remove %s (error %d)", p_path, int(error)));
			}
		}
		return;
	}
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::WRITE);
	if (file.is_null()) {
		ERR_PRINT(vformat("agent undo could not open %s for writing", p_path));
		return;
	}
	file->store_string(p_text);
}

Dictionary AgentHost::create_session(const String &p_tier) {
	if (CapabilitySet::from_tier(p_tier).is_empty()) {
		Dictionary data;
		data["param"] = "tier";
		data["expected"] = "read-only|write|danger|full";
		data["got"] = p_tier;
		data["fix"] = "use one of the documented startup tiers";
		return ToolResult::failure(err::INVALID_PARAMS, "unknown session tier", data).to_dictionary();
	}
	AgentSession *session = _create_session(p_tier, false);
	if (session == nullptr) {
		return ToolResult::failure(err::INTERNAL, "could not create session").to_dictionary();
	}
	Dictionary out = _session_to_dict(*session);
	out["capped"] = session->max_tier < CapabilitySet::tier_rank(p_tier);
	return out;
}

String AgentHost::create_bridge_session() {
	AgentSession *session = _create_session(host_tier, false);
	return session == nullptr ? String() : session->id;
}

Dictionary AgentHost::set_host_tier(const String &p_tier) {
	if (!editor_mode) {
		return ToolResult::failure(err::UNSUPPORTED, "runtime tier changes are editor-only").to_dictionary();
	}
	const CapabilitySet requested = CapabilitySet::from_tier(p_tier);
	if (requested.is_empty()) {
		Dictionary data;
		data["param"] = "tier";
		data["expected"] = "read-only|write|danger|full";
		data["got"] = p_tier;
		return ToolResult::failure(err::INVALID_PARAMS, "unknown session tier", data).to_dictionary();
	}
	if (llm != nullptr && llm->is_busy()) {
		return ToolResult::failure(err::BUSY, "cancel the current LLM run before changing the tier").to_dictionary();
	}

	const int new_rank = CapabilitySet::tier_rank(p_tier);
	host_tier = p_tier;
	capabilities = requested;
	for (HashMap<String, AgentSession *>::Iterator it = sessions.begin(); it; ++it) {
		AgentSession *session = it->value;
		if (p_tier == "full") {
			// Full access is an explicit, process-wide developer mode. Existing
			// chats must see the same unrestricted surface immediately; otherwise
			// switching the tier would leave every earlier chat locked down.
			session->capabilities = requested;
			session->max_tier = new_rank;
			session->tier = p_tier;
			continue;
		}
		// Other tier changes never grant capabilities to existing sessions; they
		// are only clamped when the host moves down.
		session->capabilities = session->capabilities.intersect(requested);
		session->max_tier = MIN(session->max_tier, new_rank);
	}
	AgentSession *default_session = _find_session(default_session_id);
	if (default_session != nullptr) {
		default_session->capabilities = requested;
		default_session->tier = p_tier;
		default_session->max_tier = new_rank;
	}
	_invalidate_tool_cache();

	Dictionary data;
	data["tier"] = host_tier;
	data["capabilities"] = capabilities.names();
	data["session_id"] = default_session_id;
	emit_event("agent.tier_changed", data);
	return ToolResult::success(data).to_dictionary();
}

Dictionary AgentHost::close_session(const String &p_session_id) {
	AgentSession *session = _find_session(p_session_id);
	if (session == nullptr) {
		Dictionary data;
		data["session_id"] = p_session_id;
		data["fix"] = "list_sessions()";
		return ToolResult::failure(err::NOT_FOUND, "session does not exist", data).to_dictionary();
	}
	if (session->id == default_session_id) {
		Dictionary data;
		data["session_id"] = p_session_id;
		data["fix"] = "the default session lives until module shutdown";
		return ToolResult::failure(err::PRECONDITION_FAILED, "cannot close the default session", data).to_dictionary();
	}
	if (session->write_active) {
		Dictionary data;
		data["session_id"] = p_session_id;
		data["active_tool"] = session->write_tool;
		data["fix"] = "wait for the active write to finish, then close";
		return ToolResult::failure(err::BUSY, "session has an active write", data).to_dictionary();
	}
	const String id = session->id;
	_destroy_session(session);
	Dictionary data;
	data["session_id"] = id;
	data["closed"] = true;
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["data"] = data;
	return out;
}

Dictionary AgentHost::cancel_session(const String &p_session_id, const String &p_reason) {
	AgentSession *session = _find_session(p_session_id);
	if (session == nullptr) {
		Dictionary data;
		data["session_id"] = p_session_id;
		return ToolResult::failure(err::NOT_FOUND, "session does not exist", data).to_dictionary();
	}
	session->cancel.cancel(p_reason.is_empty() ? String("cancelled by caller") : p_reason);
	if (runtime != nullptr) {
		runtime->stop_session_runs(session->id);
	}
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	Dictionary data;
	data["session_id"] = session->id;
	data["cancelled"] = true;
	data["reason"] = session->cancel.get_reason();
	out["data"] = data;
	return out;
}

Dictionary AgentHost::get_session(const String &p_session_id) const {
	const AgentSession *session = _find_session(p_session_id);
	if (session == nullptr) {
		Dictionary data;
		data["session_id"] = p_session_id;
		return ToolResult::failure(err::NOT_FOUND, "session does not exist", data).to_dictionary();
	}
	return _session_to_dict(*session);
}

Array AgentHost::list_sessions() const {
	Array out;
	Vector<String> ids;
	for (const KeyValue<String, AgentSession *> &E : sessions) {
		ids.push_back(E.key);
	}
	ids.sort();
	for (int i = 0; i < ids.size(); i++) {
		const AgentSession *session = _find_session(ids[i]);
		if (session != nullptr) {
			out.push_back(_session_to_dict(*session));
		}
	}
	return out;
}

Dictionary AgentHost::request_confirmation(const String &p_session_id, const StringName &p_name, const Dictionary &p_args, bool p_dry_run) {
	AgentSession *session = _find_session(p_session_id);
	if (session == nullptr) {
		Dictionary data;
		data["session_id"] = p_session_id;
		return ToolResult::failure(err::NOT_FOUND, "session does not exist", data).to_dictionary();
	}
	const ToolDef *def = registry.find(p_name);
	if (def == nullptr || !_tool_visible(*session, *def)) {
		Dictionary data;
		data["tool"] = String(p_name);
		data["fix"] = "request a session with the required capability/tier";
		return ToolResult::failure(err::NOT_VISIBLE, "tool is unknown or not visible in this session", data).to_dictionary();
	}
	if (!def->requires_confirmation || p_dry_run) {
		Dictionary data;
		data["tool"] = String(p_name);
		data["fix"] = "confirmation is only required for a non-dry-run call";
		return ToolResult::failure(err::PRECONDITION_FAILED, "this call does not need confirmation", data).to_dictionary();
	}
	Dictionary validated;
	ToolResult validation_failure;
	if (!_validate_tool_args_or_failure(registry, *def, p_args, "correct argument '%s' and retry", validated, validation_failure)) {
		return validation_failure.to_dictionary();
	}
	_prune_confirmations();
	const String digest = args_digest(validated);
	const String token = _issue_confirmation(session->id, String(p_name), digest);

	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	Dictionary data;
	data["token"] = token;
	data["tool"] = String(p_name);
	data["session_id"] = session->id;
	data["args_sha256"] = digest;
	data["action"] = String(p_name);
	data["expires_in_ms"] = 60000;
	out["data"] = data;
	return out;
}

String AgentHost::_issue_confirmation(const String &p_session_id, const String &p_tool, const String &p_args_sha256) {
	_prune_confirmations();
	Confirmation *confirmation = memnew(Confirmation);
	confirmation->session_id = p_session_id;
	confirmation->tool = p_tool;
	confirmation->args_sha256 = p_args_sha256;
	confirmation->expires_ms = OS::get_singleton()->get_ticks_msec() + 60000;
	const String token = "cfm-" + itos(int64_t(++confirmation_counter)) + "-" + itos(int64_t(OS::get_singleton()->get_ticks_usec()));
	confirmations[token] = confirmation;
	return token;
}

static bool _command_type_matches(const String &p_type, const Variant &p_value) {
	const String type = p_type.to_lower();
	if (type == "any" || type.is_empty()) {
		return true;
	}
	if (type == "string" || type == "stringname") {
		return p_value.get_type() == Variant::STRING || p_value.get_type() == Variant::STRING_NAME;
	}
	if (type == "bool") {
		return p_value.get_type() == Variant::BOOL;
	}
	if (type == "int") {
		if (p_value.get_type() == Variant::INT) {
			return true;
		}
		// Godot's JSON parser turns every number into FLOAT; accept integral
		// floats so commands registered with an int schema stay callable.
		if (p_value.get_type() == Variant::FLOAT) {
			const double number = p_value;
			return Math::is_finite(number) && Math::floor(number) == number;
		}
		return false;
	}
	if (type == "float") {
		return p_value.get_type() == Variant::FLOAT || p_value.get_type() == Variant::INT;
	}
	if (type == "array") {
		return p_value.get_type() == Variant::ARRAY || p_value.get_type() == Variant::PACKED_STRING_ARRAY;
	}
	if (type == "dictionary" || type == "object") {
		return p_value.get_type() == Variant::DICTIONARY;
	}
	return false;
}

static String _command_arg_type(const Variant &p_spec) {
	if (p_spec.get_type() == Variant::STRING) {
		return p_spec;
	}
	if (p_spec.get_type() == Variant::DICTIONARY) {
		const Dictionary spec = p_spec;
		return spec.get("type", "any");
	}
	return "any";
}

bool AgentHost::register_game_command(const StringName &p_name, const Dictionary &p_schema, const Callable &p_handler) {
	if (p_name == StringName() || !p_handler.is_valid()) {
		return false;
	}
	GameCommand command;
	command.schema = p_schema;
	command.handler = p_handler;
	game_commands[p_name] = command;
	return true;
}

bool AgentHost::unregister_game_command(const StringName &p_name) {
	return game_commands.erase(p_name);
}

Array AgentHost::list_game_commands() const {
	Array names;
	for (const KeyValue<StringName, GameCommand> &E : game_commands) {
		names.push_back(String(E.key));
	}
	names.sort();
	return names;
}

Dictionary AgentHost::acceptance_report() const {
	const String root = project_root.is_empty()
			? ProjectSettings::get_singleton()->globalize_path("res://")
			: project_root;
	return acceptance_check(root);
}

void AgentHost::record_playtest(const Dictionary &p_record) {
	playtest_record = p_record.duplicate(true);
}

Dictionary AgentHost::last_playtest() const {
	return playtest_record.duplicate(true);
}

Dictionary AgentHost::acceptance_report_for_chat(const String &p_chat_id) const {
	Dictionary report = acceptance_report();
	if (!team_policy.is_loaded() || p_chat_id.is_empty()) {
		return report;
	}
	if (!chat_team_roles(p_chat_id).has("orchestrator")) {
		return report;
	}
	const String root = project_root.is_empty()
			? ProjectSettings::get_singleton()->globalize_path("res://")
			: project_root;
	// Contract commands own the names when a contract exists; otherwise any
	// register_command the delivered scripts expose is enough to demand proof.
	Array required = report.get("commands_required", Array());
	if (required.is_empty()) {
		required = acceptance_scan_commands(root);
	}
	if (required.is_empty()) {
		// Nothing scriptable to run: static verdict is all we can honestly say.
		return report;
	}
	report["playtest_required"] = required;
	const Dictionary record = playtest_record;
	report["last_playtest"] = record.duplicate(true);

	auto add_error = [&](const String &p_code, const String &p_message, const String &p_fix) {
		Dictionary violation;
		violation["code"] = p_code;
		violation["severity"] = "error";
		violation["message"] = p_message;
		violation["fix"] = p_fix;
		Array violations = report.get("violations", Array());
		violations.push_back(violation);
		report["violations"] = violations;
		report["errors"] = int(report.get("errors", 0)) + 1;
		report["ok"] = false;
	};

	const bool ran = bool(record.get("ok", false));
	const Array ran_commands = record.get("commands_ok", Array());
	Array missing;
	for (int i = 0; i < required.size(); i++) {
		if (!ran_commands.has(required[i])) {
			missing.push_back(required[i]);
		}
	}
	if (!ran || !missing.is_empty()) {
		const String last_error = String(record.get("message", "")).strip_edges();
		String names;
		for (int i = 0; i < required.size() && i < 8; i++) {
			if (i > 0) {
				names += ", ";
			}
			names += String(required[i]);
		}
		add_error("team_playtest_missing",
				vformat(TTR("The team has not actually run the game to verify it: the project exposes acceptance commands %s, but no successful playtest.run in this session read them%s"),
						names,
						last_error.is_empty() ? String() : vformat(TTR(" (last playtest failed: %s)"), last_error)),
				TTR("Have qa (or yourself) call playtest.run: wait at least 90 frames, then use command=these commands; when spawning qa set write=true and put playtest.run in write_tools (optionally runtime.capture), and approve when the member stops for agent.team action=approve."));
		return report;
	}
	const double newest = acceptance_newest_source_mtime(root);
	const double finished = double(record.get("finished_unix", 0.0));
	if (newest > finished + 2.0 && newest > 0.0) {
		add_error("team_playtest_stale",
				vformat(TTR("The project changed after the last successful playtest (unix %.0f; latest change unix %.0f), so the current artifact is unverified"),
						finished, newest),
				TTR("Run playtest.run again after changing code, and wait until it successfully reads the acceptance commands before finishing."));
	}
	return report;
}

Array AgentHost::describe_game_commands(const String &p_name) const {
	Array out;
	for (const KeyValue<StringName, GameCommand> &E : game_commands) {
		if (!p_name.is_empty() && String(E.key) != p_name) {
			continue;
		}
		Dictionary item;
		item["name"] = String(E.key);
		item["schema"] = E.value.schema;
		out.push_back(item);
	}
	return out;
}

Dictionary AgentHost::call_game_command(const StringName &p_name, const Dictionary &p_args, String &r_code, String &r_message, Array &r_available) {
	r_code = "ok";
	r_message = String();
	r_available = list_game_commands();
	GameCommand *command = game_commands.getptr(p_name);
	if (command == nullptr) {
		r_code = "not_found";
		r_message = "game command is not registered";
		return Dictionary();
	}

	Dictionary schema = command->schema;
	if (schema.has("args") && schema["args"].get_type() == Variant::DICTIONARY) {
		schema = schema["args"];
	}
	const Array schema_keys = schema.keys();
	for (int i = 0; i < schema_keys.size(); i++) {
		const String key = schema_keys[i];
		if (!p_args.has(key)) {
			continue;
		}
		if (!_command_type_matches(_command_arg_type(schema[key]), p_args[key])) {
			r_code = "invalid_params";
			r_message = vformat("argument '%s' has the wrong type", key);
			Dictionary data;
			data["param"] = key;
			data["expected"] = _command_arg_type(schema[key]);
			return Dictionary();
		}
	}
	const Array arg_keys = p_args.keys();
	for (int i = 0; i < arg_keys.size(); i++) {
		if (!schema.has(arg_keys[i])) {
			r_code = "invalid_params";
			r_message = vformat("unknown argument '%s'", String(arg_keys[i]));
			return Dictionary();
		}
	}
	if (command->schema.has("required") && command->schema["required"].get_type() == Variant::ARRAY) {
		const Array required = command->schema["required"];
		for (int i = 0; i < required.size(); i++) {
			if (!p_args.has(required[i])) {
				r_code = "invalid_params";
				r_message = vformat("missing required argument '%s'", String(required[i]));
				return Dictionary();
			}
		}
	}

	// Zero-argument callbacks are the documented shape for state queries. GDScript
	// rejects an extra argument and returns the typed default ({} for Dictionary),
	// which would look like a registered command returning no fields.
	const Variant result = command->handler.get_argument_count() == 0
			? command->handler.call()
			: command->handler.call(p_args);
	const Variant::Type type = result.get_type();
	if (type != Variant::NIL && type != Variant::BOOL && type != Variant::INT && type != Variant::FLOAT && type != Variant::STRING && type != Variant::ARRAY && type != Variant::DICTIONARY) {
		r_code = "unserializable";
		r_message = "game command returned a non-JSON value";
		return Dictionary();
	}
	Dictionary data;
	data["value"] = result;
	return data;
}

static void _merge_llm_config_cache(Dictionary &r_cache, const Dictionary &p_options) {
	Dictionary merged = r_cache.duplicate(true);
	for (const KeyValue<Variant, Variant> &E : p_options) {
		merged[E.key] = E.value;
	}
	r_cache = merged;
}

bool AgentHost::_acquire_idle_chat_agent(const String &p_chat_id, const String &p_busy_action, LlmAgent *&r_agent, Dictionary &r_failure) {
	if (!_chat_exists(p_chat_id)) {
		Dictionary data;
		data["chat_id"] = p_chat_id;
		r_failure = ToolResult::failure(err::NOT_FOUND, "chat id was not found", data).to_dictionary();
		return false;
	}
	LlmAgent *agent = _llm_for_chat(p_chat_id, true);
	if (agent == nullptr) {
		r_failure = ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
		return false;
	}
	const String phase = String(agent->state().get("phase", "idle"));
	if (phase == "streaming" || phase == "waiting_approval") {
		r_failure = ToolResult::failure("precondition_failed", vformat("chat is busy; cancel or wait before %s", p_busy_action)).to_dictionary();
		return false;
	}
	r_agent = agent;
	return true;
}

static bool _validate_subagent_budget(int p_max_steps, int64_t p_timeout_ms, Dictionary &r_failure) {
	if (p_max_steps < 1 || p_max_steps > 32) {
		r_failure = ToolResult::failure(err::INVALID_PARAMS, "max_steps must be between 1 and 32").to_dictionary();
		return false;
	}
	if (p_timeout_ms < 5000 || p_timeout_ms > 600000) {
		r_failure = ToolResult::failure(err::INVALID_PARAMS, "timeout_ms must be between 5000 and 600000").to_dictionary();
		return false;
	}
	return true;
}

Dictionary AgentHost::llm_configure(const Dictionary &p_options) {
	_ensure_active_llm();
	if (llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	_merge_llm_config_cache(llm_config_cache, p_options);
	const Dictionary merged = llm_config_cache;
#ifdef TOOLS_ENABLED
	// G-DSH2: the profile store is the source of truth. Settings-style calls
	// (tests, CLI, the settings page before it writes a profile) must not drift
	// away from it, or the picker would list a route whose endpoint is empty.
	{
		EditorSettings *settings = EditorSettings::get_singleton();
		if (settings != nullptr) {
			Dictionary storage = _providers_storage_dup(settings);
			String route = String(merged.get("provider", String())).strip_edges().to_lower();
			if (route.is_empty()) {
				route = _active_route_of(settings).to_lower();
			}
			if (!_route_id_valid(route)) {
				route = "custom";
			}
			Dictionary profile;
			if (storage.has(route) && storage[route].get_type() == Variant::DICTIONARY) {
				profile = Dictionary(storage[route]).duplicate(true);
			}
			bool touched = false;
			const char *fields[] = { "endpoint", "api_style", "api_key", "api_key_env", "model", "fallback_model" };
			for (int i = 0; i < 6; i++) {
				if (!p_options.has(fields[i])) {
					continue;
				}
				profile[fields[i]] = String(p_options[fields[i]]).strip_edges();
				touched = true;
			}
			if (p_options.has("api_key_required")) {
				profile["api_key_required"] = p_options["api_key_required"];
				touched = true;
			}
			if (touched) {
				if (String(profile.get("display_name", "")).strip_edges().is_empty()) {
					profile["display_name"] = route;
				}
				if (!profile.has("models")) {
					profile["models"] = Array();
				}
				storage[route] = profile;
				settings->set_setting("agent/llm/providers", storage);
				settings->set_setting("agent/llm/active_route", route);
			}
		}
	}
#endif
	for (const KeyValue<String, LlmAgent *> &E : llm_agents) {
		if (E.value != nullptr) {
			E.value->configure(merged);
			const String chat_model = chat_store.model_of(E.key);
			if (!chat_model.is_empty()) {
				Dictionary model_option;
				model_option["model"] = chat_model;
				E.value->configure(model_option);
			}
			// G-DSH: a conversation that picked its own reasoning effort keeps it;
			// the global setting only seeds conversations that never picked.
			const String chat_effort = chat_store.reasoning_effort_of(E.key);
			if (!chat_effort.is_empty()) {
				Dictionary effort_option;
				effort_option["reasoning_effort"] = chat_effort;
				E.value->configure(effort_option);
			}
		}
	}
// A child keeps its own copy of the LLM config, so a route change would leave
	// a running team member on a dead endpoint until its timeout expires (g165:
	// both resumed members burned their whole 20 s budget on a provider that had
	// moved to a new port and never sent a single request). Push the same options
	// into live children: the in-flight request keeps its own connection, and the
	// next step or retry uses the new route. max_steps belongs to the dispatch,
	// not to the route, so restore it after the merge.
	for (const KeyValue<String, Subagent *> &E : subagents) {
		if (E.value == nullptr || E.value->agent == nullptr) {
			continue;
		}
		Dictionary child_options = merged;
		child_options["max_steps"] = E.value->max_steps;
		E.value->agent->configure(child_options);
	}
#ifdef TOOLS_ENABLED
	_refresh_dock();
#endif
	return llm->describe();
}

Dictionary AgentHost::llm_set_chat_model(const String &p_chat_id, const String &p_model) {
	const String model = p_model.strip_edges();
	if (model.is_empty()) {
		return ToolResult::failure("precondition_failed", "model id cannot be empty").to_dictionary();
	}
	LlmAgent *agent = nullptr;
	Dictionary failure;
	if (!_acquire_idle_chat_agent(p_chat_id, "switching models", agent, failure)) {
		return failure;
	}
	if (!chat_store.set_model(p_chat_id, model)) {
		return ToolResult::failure(err::NOT_FOUND, "chat id was not found").to_dictionary();
	}
	Dictionary option;
	option["model"] = model;
	agent->configure(option);
	// The last explicit pick becomes the default for new conversations, but it
	// never reconfigures agents that are already attached to other chats.
	llm_config_cache["model"] = model;
	if (chat_store.active_id() == p_chat_id) {
		llm = agent;
	}
	Dictionary out = agent->state();
	out["ok"] = true;
	out["code"] = err::OK;
	out["chat_id"] = p_chat_id;
	out["model"] = model;
#ifdef TOOLS_ENABLED
	_refresh_dock();
#endif
	return out;
}

Dictionary AgentHost::llm_set_chat_effort(const String &p_chat_id, const String &p_effort) {
	LlmAgent *agent = nullptr;
	Dictionary failure;
	if (!_acquire_idle_chat_agent(p_chat_id, "changing reasoning effort", agent, failure)) {
		return failure;
	}
	if (!chat_store.set_reasoning_effort(p_chat_id, p_effort)) {
		return ToolResult::failure(err::NOT_FOUND, "chat id was not found").to_dictionary();
	}
	Dictionary option;
	option["reasoning_effort"] = p_effort;
	agent->configure(option);
	// Mirrors the model path: the last explicit pick seeds new conversations but
	// never rewrites agents bound to conversations that chose differently.
	llm_config_cache["reasoning_effort"] = p_effort;
	if (chat_store.active_id() == p_chat_id) {
		llm = agent;
	}
	Dictionary out = agent->state();
	out["ok"] = true;
	out["code"] = err::OK;
	out["chat_id"] = p_chat_id;
	out["reasoning_effort"] = chat_store.reasoning_effort_of(p_chat_id);
#ifdef TOOLS_ENABLED
	_refresh_dock();
#endif
	return out;
}

Dictionary AgentHost::llm_providers() const {
#ifdef TOOLS_ENABLED
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings == nullptr) {
		return ToolResult::failure("unsupported", "EditorSettings is not ready").to_dictionary();
	}
	const Dictionary storage = _providers_storage_dup(settings);
	const String active = String(settings->get_setting("agent/llm/active_route")).strip_edges();
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["active"] = active;
	Array routes;
	Array groups;
	for (const KeyValue<Variant, Variant> &E : storage) {
		if (E.value.get_type() != Variant::DICTIONARY) {
			continue;
		}
		const String route = String(E.key);
		const Dictionary profile = E.value;
		const Dictionary status = _profile_status(profile, route);
		routes.push_back(status);
		Dictionary group;
		group["route"] = route;
		group["display_name"] = status.get("display_name", route);
		group["routable"] = status.get("routable", false);
		group["reason"] = status.get("reason", String());
		group["models"] = status.get("models", Array());
		group["active"] = route == active;
		groups.push_back(group);
	}
	out["routes"] = routes;
	out["groups"] = groups;
	out["count"] = routes.size();
	return out;
#else
	return ToolResult::failure("unsupported", "provider profiles need the editor build").to_dictionary();
#endif
}

Dictionary AgentHost::llm_route_status(const String &p_route) const {
#ifdef TOOLS_ENABLED
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings == nullptr) {
		return ToolResult::failure("unsupported", "EditorSettings is not ready").to_dictionary();
	}
	const Dictionary storage = _providers_storage_dup(settings);
	const String route = p_route.strip_edges().is_empty()
			? _active_route_of(settings)
			: p_route.strip_edges();
	if (!storage.has(route) || storage[route].get_type() != Variant::DICTIONARY) {
		Dictionary data;
		data["route"] = route;
		return ToolResult::failure(err::NOT_FOUND, "provider route was not found", data).to_dictionary();
	}
	Dictionary out = _profile_status(Dictionary(storage[route]), route);
	out["ok"] = true;
	out["code"] = err::OK;
	return out;
#else
	return ToolResult::failure("unsupported", "provider profiles need the editor build").to_dictionary();
#endif
}

Dictionary AgentHost::llm_upsert_provider(const Dictionary &p_profile) {
#ifdef TOOLS_ENABLED
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings == nullptr) {
		return ToolResult::failure("unsupported", "EditorSettings is not ready").to_dictionary();
	}
	const String route = String(p_profile.get("route", "")).strip_edges().to_lower();
	if (!_route_id_valid(route)) {
		Dictionary data;
		data["route"] = route;
		return ToolResult::failure("precondition_failed", "route must match ^[a-z][a-z0-9]*(-[a-z0-9]+)*$", data).to_dictionary();
	}
	Dictionary storage = _providers_storage_dup(settings);
	Dictionary profile;
	if (storage.has(route) && storage[route].get_type() == Variant::DICTIONARY) {
		profile = Dictionary(storage[route]).duplicate(true);
	}
	const char *fields[] = { "display_name", "endpoint", "api_style", "api_key", "api_key_env", "model", "fallback_model", "reasoning_effort" };
	for (int i = 0; i < 8; i++) {
		if (!p_profile.has(fields[i])) {
			continue;
		}
		const Variant value = p_profile[fields[i]];
		if (value.get_type() == Variant::STRING) {
			profile[fields[i]] = String(value).strip_edges();
		} else {
			profile[fields[i]] = value;
		}
	}
	if (p_profile.has("api_key_required")) {
		profile["api_key_required"] = p_profile["api_key_required"];
	}
	if (p_profile.has("models")) {
		const Variant raw_models = p_profile["models"];
		Array models;
		if (raw_models.get_type() == Variant::ARRAY) {
			const Array list = raw_models;
			for (int i = 0; i < list.size(); i++) {
				if (list[i].get_type() != Variant::STRING) {
					continue;
				}
				const String model = String(list[i]).strip_edges();
				if (!model.is_empty() && !models.has(model)) {
					models.push_back(model);
				}
			}
		}
		profile["models"] = models;
	}
	if (!profile.has("display_name") || String(profile.get("display_name", "")).strip_edges().is_empty()) {
		profile["display_name"] = route;
	}
	if (!profile.has("api_style")) {
		profile["api_style"] = "openai";
	}
	storage[route] = profile;
	settings->set_setting("agent/llm/providers", storage);
	Dictionary status = _profile_status(profile, route);
	const bool requested_active = !p_profile.has("activate") || bool(p_profile.get("activate", false));
	// Saving a profile that cannot route must not steal the global route: the
	// next send would be blocked and the user would have to pick the old
	// provider back by hand.
	const bool activate = requested_active && bool(status.get("routable", false));
	if (activate) {
		settings->set_setting("agent/llm/active_route", route);
		Dictionary options = _profile_options(profile, route);
		_merge_llm_config_cache(llm_config_cache, options);
		_configure_llm_agents_for_route(route, options);
	}
	status["ok"] = true;
	status["code"] = err::OK;
	status["activated"] = activate;
	status["activate_requested"] = requested_active;
#ifdef TOOLS_ENABLED
	_refresh_dock();
#endif
	return status;
#else
	return ToolResult::failure("unsupported", "provider profiles need the editor build").to_dictionary();
#endif
}

Dictionary AgentHost::llm_delete_provider(const String &p_route) {
#ifdef TOOLS_ENABLED
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings == nullptr) {
		return ToolResult::failure("unsupported", "EditorSettings is not ready").to_dictionary();
	}
	const String route = p_route.strip_edges();
	Dictionary storage = _providers_storage_dup(settings);
	if (!storage.has(route)) {
		Dictionary data;
		data["route"] = route;
		return ToolResult::failure(err::NOT_FOUND, "provider route was not found", data).to_dictionary();
	}
	storage.erase(route);
	settings->set_setting("agent/llm/providers", storage);
	const String active = String(settings->get_setting("agent/llm/active_route")).strip_edges();
	if (active == route) {
		const String next = storage.is_empty() ? String() : String(storage.keys()[0]);
		settings->set_setting("agent/llm/active_route", next);
	}
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["route"] = route;
	out["count"] = storage.size();
#ifdef TOOLS_ENABLED
	_refresh_dock();
#endif
	return out;
#else
	return ToolResult::failure("unsupported", "provider profiles need the editor build").to_dictionary();
#endif
}

Dictionary AgentHost::llm_set_active_route(const String &p_route) {
#ifdef TOOLS_ENABLED
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings == nullptr) {
		return ToolResult::failure("unsupported", "EditorSettings is not ready").to_dictionary();
	}
	const String route = p_route.strip_edges();
	Dictionary storage = _providers_storage_dup(settings);
	if (!storage.has(route) || storage[route].get_type() != Variant::DICTIONARY) {
		Dictionary data;
		data["route"] = route;
		return ToolResult::failure(err::NOT_FOUND, "provider route was not found", data).to_dictionary();
	}
	Dictionary status = _profile_status(Dictionary(storage[route]), route);
	// Activating a profile that cannot route would block every unpinned chat on
	// the next send; refuse here and let the caller explain why.
	if (!bool(status.get("routable", false))) {
		status["ok"] = false;
		status["code"] = "precondition_failed";
		status["active"] = _active_route_of(settings);
		status["message"] = status.get("reason", "Provider cannot route yet");
		return status;
	}
	settings->set_setting("agent/llm/active_route", route);
	Dictionary options = _profile_options(Dictionary(storage[route]), route);
	_merge_llm_config_cache(llm_config_cache, options);
	_configure_llm_agents_for_route(route, options);
	status["ok"] = true;
	status["code"] = err::OK;
	status["active"] = route;
#ifdef TOOLS_ENABLED
	_refresh_dock();
#endif
	return status;
#else
	return ToolResult::failure("unsupported", "provider profiles need the editor build").to_dictionary();
#endif
}

Dictionary AgentHost::llm_select_chat_selection(const String &p_chat_id, const Dictionary &p_selection) {
#ifdef TOOLS_ENABLED
	LlmAgent *agent = nullptr;
	Dictionary failure;
	if (!_acquire_idle_chat_agent(p_chat_id, "switching models", agent, failure)) {
		return failure;
	}
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings == nullptr) {
		return ToolResult::failure("unsupported", "EditorSettings is not ready").to_dictionary();
	}
	Dictionary storage = _providers_storage_dup(settings);
	const String active = String(settings->get_setting("agent/llm/active_route")).strip_edges();
	String route = String(p_selection.get("provider", p_selection.get("route", String()))).strip_edges();
	if (route.is_empty()) {
		route = chat_store.provider_of(p_chat_id);
	}
	if (route.is_empty()) {
		route = active;
	}
	if (route.is_empty() || !storage.has(route) || storage[route].get_type() != Variant::DICTIONARY) {
		Dictionary data;
		data["route"] = route;
		return ToolResult::failure(err::NOT_FOUND, "provider route was not found", data).to_dictionary();
	}
	const Dictionary profile = storage[route];
	const String model = String(p_selection.get("model", profile.get("model", String()))).strip_edges();
	if (model.is_empty()) {
		return ToolResult::failure("precondition_failed", "model id cannot be empty").to_dictionary();
	}
	const String effort = p_selection.has("reasoning_effort")
			? String(p_selection["reasoning_effort"]).strip_edges()
			: chat_store.reasoning_effort_of(p_chat_id);
	if (!chat_store.set_selection(p_chat_id, route, model, effort)) {
		return ToolResult::failure(err::NOT_FOUND, "chat id was not found").to_dictionary();
	}
	Dictionary options = _profile_options(profile, route);
	options["model"] = model;
	if (!effort.is_empty()) {
		options["reasoning_effort"] = effort;
	}
	agent->configure(options);
	_merge_llm_config_cache(llm_config_cache, options);
	settings->set_setting("agent/llm/active_route", route);
	// Remember the pick inside the profile too, so reopening the editor restores
	// the same selection and a fresh conversation starts from it.
	Dictionary updated = profile.duplicate(true);
	updated["model"] = model;
	if (!effort.is_empty()) {
		updated["reasoning_effort"] = effort;
	}
	storage[route] = updated;
	settings->set_setting("agent/llm/providers", storage);
	if (chat_store.active_id() == p_chat_id) {
		llm = agent;
	}
	Dictionary status = _profile_status(updated, route);
	Dictionary out = agent->state();
	for (const KeyValue<Variant, Variant> &E : status) {
		out[E.key] = E.value;
	}
	out["ok"] = true;
	out["code"] = err::OK;
	out["chat_id"] = p_chat_id;
	out["provider"] = route;
	out["model"] = model;
#ifdef TOOLS_ENABLED
	_refresh_dock();
#endif
	return out;
#else
	return ToolResult::failure("unsupported", "provider profiles need the editor build").to_dictionary();
#endif
}

Dictionary AgentHost::llm_plan_state(const String &p_chat_id) const {
	Dictionary out;
	out["ok"] = true;
	out["code"] = "ok";
	const String chat = p_chat_id.is_empty() ? chat_store.active_id() : p_chat_id;
	out["chat_id"] = chat;
	out["active"] = chat_store.plan_mode_of(chat);
	// Folded host value, not client optimism: the toggle is committed before
	// this runs, so a request never sees a half-applied plan mode.
	out["pending"] = false;
	return out;
}

bool AgentHost::chat_plan_mode(const String &p_chat_id) const {
	return chat_store.plan_mode_of(p_chat_id);
}

Dictionary AgentHost::llm_set_chat_plan_mode(const String &p_chat_id, bool p_enabled) {
#ifdef TOOLS_ENABLED
	if (!_chat_exists(p_chat_id)) {
		Dictionary data;
		data["chat_id"] = p_chat_id;
		return ToolResult::failure(err::NOT_FOUND, "chat id was not found", data).to_dictionary();
	}
	LlmAgent *agent = _llm_for_chat(p_chat_id, false);
	if (agent != nullptr) {
		const String phase = String(agent->state().get("phase", "idle"));
		if (phase == "streaming" || phase == "waiting_approval") {
			return ToolResult::failure("precondition_failed", "chat is busy; cancel or wait before toggling plan mode").to_dictionary();
		}
	}
	chat_store.set_plan_mode(p_chat_id, p_enabled);
	_refresh_dock();
	return llm_plan_state(p_chat_id);
#else
	(void)p_chat_id;
	(void)p_enabled;
	return ToolResult::failure("unsupported", "plan mode needs the editor build").to_dictionary();
#endif
}

Dictionary AgentHost::llm_describe() const {	if (llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	return llm->describe();
}

void AgentHost::llm_reload_settings() {
	_load_llm_settings();
	if (llm == nullptr) {
		_ensure_active_llm();
	}
	if (llm != nullptr && !llm_config_cache.is_empty()) {
		llm->configure(llm_config_cache);
	}
}

Dictionary AgentHost::llm_cache_stats() const {
	Dictionary out;
	out["ok"] = true;
	out["code"] = "ok";
	out["cache"] = llm_cache.stats();
	if (llm != nullptr) {
		const Dictionary described = llm->describe();
		out["enabled"] = described.get("cache_enabled", false);
		out["ttl_sec"] = described.get("cache_ttl_sec", 300);
		out["max_entries"] = described.get("cache_max_entries", 32);
	}
	return out;
}

Dictionary AgentHost::llm_cache_clear() {
	llm_cache.clear();
	return llm_cache_stats();
}

Dictionary AgentHost::llm_ask(const String &p_prompt, const String &p_session_id, const Array &p_images) {
	_ensure_active_llm();
	if (llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	const String session = p_session_id.is_empty() ? default_session_id : p_session_id;
	return llm->ask(p_prompt, session, false, _normalize_user_attachment_args(p_images));
}

Dictionary AgentHost::llm_steer(const String &p_prompt, const String &p_session_id, const Array &p_images, const String &p_chat_id) {
	_ensure_active_llm();
	LlmAgent *agent = p_chat_id.is_empty() ? llm : _llm_for_chat(p_chat_id);
	if (agent == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	const Array images = _normalize_user_attachment_args(p_images);
	if (!agent->is_busy()) {
		const String session = p_session_id.is_empty() ? default_session_id : p_session_id;
		Dictionary out = agent->ask(p_prompt, session, false, images);
		out["queued"] = false;
		return out;
	}
	agent->steer(p_prompt, images);
	Dictionary out;
	out["ok"] = true;
	out["queued"] = true;
	out["pending"] = agent->pending_steer_count();
	out["mode"] = "next_step";
	return out;
}

Dictionary AgentHost::llm_steer_remove(const String &p_chat_id, int p_index) {
	_ensure_active_llm();
	LlmAgent *agent = p_chat_id.is_empty() ? llm : _llm_for_chat(p_chat_id);
	if (agent == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	return agent->steer_remove(p_index);
}

Dictionary AgentHost::llm_retry() {
	_ensure_active_llm();
	if (llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	return llm->retry(default_session_id);
}

Dictionary AgentHost::llm_retry_tool(const String &p_call_id, const Dictionary &p_args, bool p_override_args) {
	_ensure_active_llm();
	if (llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	return llm->retry_tool(p_call_id, p_args, p_override_args);
}

Dictionary AgentHost::llm_fork(const String &p_chat_id, int p_message_index, const String &p_prompt, const Array &p_images) {
	_ensure_active_llm();
	const String source_id = p_chat_id.is_empty() ? chat_store.active_id() : p_chat_id;
	LlmAgent *agent = source_id.is_empty() ? llm : _llm_for_chat(source_id, true);
	if (agent == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	if (agent->is_busy()) {
		return ToolResult::failure("busy", "finish or cancel this chat before forking it").to_dictionary();
	}
	// The fork is a new chat with a new append-only log. The parent log is never
	// truncated or rewritten; only the completed prefix is copied into the child.
	const Array visible = agent->history();
	if (p_message_index < 0 || p_message_index >= visible.size() ||
			visible[p_message_index].get_type() != Variant::DICTIONARY) {
		return ToolResult::failure("invalid_params", "message_index does not point to a message").to_dictionary();
	}
	const Dictionary source_message = visible[p_message_index];
	if (String(source_message.get("role", "")) != "user") {
		return ToolResult::failure("invalid_params", "message_index must point to a user message").to_dictionary();
	}
	String prompt = p_prompt;
	if (prompt.strip_edges().is_empty()) {
		prompt = message_content_text(source_message.get("content", Variant()));
	}
	if (prompt.strip_edges().is_empty()) {
		return ToolResult::failure("invalid_params", "prompt is empty").to_dictionary();
	}
	Array prefix;
	for (int i = 0; i < p_message_index; i++) {
		if (visible[i].get_type() == Variant::DICTIONARY) {
			prefix.push_back(visible[i]);
		}
	}
	const String source_title = chat_store.title_of(source_id);
	const String title = vformat(TTR("Fork of %s"), source_title.is_empty() ? TTR("New Chat") : source_title);
	const Array roles = chat_store.roles_of(source_id);
	const String child_id = chat_store.create_chat(title, roles);
	chat_store.set_selection(child_id, chat_store.provider_of(source_id), chat_store.model_of(source_id), chat_store.reasoning_effort_of(source_id));
	chat_store.set_messages(child_id, prefix);
	chat_store.set_approvals(child_id, chat_store.approvals_of(source_id));
	chat_store.set_tool_preferences(child_id, chat_store.tool_preferences_of(source_id));
	chat_store.set_plan_mode(child_id, chat_store.plan_mode_of(source_id));
	chat_store.set_team_state(child_id, chat_store.team_state_of(source_id));
	LlmAgent *child = _llm_for_chat(child_id, true);
	if (child == nullptr) {
		return ToolResult::failure("unsupported", "could not initialize the forked chat").to_dictionary();
	}
	child->note_fork(source_id, p_message_index);
	llm = child;
	_load_visual_history(child_id);
	Dictionary out = child->ask(prompt, default_session_id, false, _normalize_user_attachment_args(p_images));
	out["chat_id"] = child_id;
	out["parent_chat_id"] = source_id;
	out["forked"] = true;
#ifdef TOOLS_ENABLED
	_refresh_dock();
#endif
	return out;
}

Dictionary AgentHost::llm_retry_failed_tools(const String &p_chat_id) {
	_ensure_active_llm();
	LlmAgent *agent = p_chat_id.is_empty() ? llm : _llm_for_chat(p_chat_id, true);
	if (agent == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	Dictionary out = agent->retry_failed_tools(default_session_id);
	if (!p_chat_id.is_empty()) {
		out["chat_id"] = p_chat_id;
	}
	return out;
}

Dictionary AgentHost::llm_retry_chat(const String &p_chat_id) {
	if (!_chat_exists(p_chat_id)) {
		return ToolResult::failure("precondition_failed", "unknown chat").to_dictionary();
	}
	LlmAgent *agent = _llm_for_chat(p_chat_id, true);
	if (agent == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	Dictionary out = agent->retry();
	out["chat_id"] = p_chat_id;
	return out;
}

Dictionary AgentHost::llm_retry_tool_chat(const String &p_chat_id, const String &p_call_id, const Dictionary &p_args, bool p_override_args) {
	if (!_chat_exists(p_chat_id)) {
		return ToolResult::failure("precondition_failed", "unknown chat").to_dictionary();
	}
	LlmAgent *agent = _llm_for_chat(p_chat_id, true);
	if (agent == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	Dictionary out = agent->retry_tool(p_call_id, p_args, p_override_args);
	out["chat_id"] = p_chat_id;
	return out;
}

Dictionary AgentHost::llm_approve(bool p_approve, const String &p_reason, bool p_remember, const String &p_preference) {
	_ensure_active_llm();
	if (llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	return llm->approve(p_approve, p_reason, p_remember, p_preference);
}

Dictionary AgentHost::llm_approve_chat(const String &p_chat_id, bool p_approve, const String &p_reason, bool p_remember, const String &p_preference) {
	LlmAgent *agent = _llm_for_chat(p_chat_id, false);
	if (agent == nullptr) {
		return ToolResult::failure("precondition_failed", "unknown chat").to_dictionary();
	}
	return agent->approve(p_approve, p_reason, p_remember, p_preference);
}

Dictionary AgentHost::llm_approve_all(bool p_approve, const String &p_reason, bool p_remember, const String &p_preference) {
	Vector<String> chat_ids;
	for (const KeyValue<String, LlmAgent *> &E : llm_agents) {
		if (E.value == nullptr) {
			continue;
		}
		const Dictionary state = E.value->state();
		if (String(state.get("phase", "")) == "waiting_approval") {
			chat_ids.push_back(E.key);
		}
	}
	Array results;
	int approved_count = 0;
	int rejected_count = 0;
	for (int i = 0; i < chat_ids.size(); i++) {
		LlmAgent *agent = _llm_for_chat(chat_ids[i], false);
		if (agent == nullptr) {
			continue;
		}
		Dictionary result = agent->approve(p_approve, p_reason, p_remember, p_preference);
		Dictionary item;
		item["chat_id"] = chat_ids[i];
		item["title"] = chat_store.title_of(chat_ids[i]);
		item["ok"] = result.get("ok", false);
		item["approved"] = result.get("approved", false);
		if (!bool(result.get("ok", false))) {
			item["code"] = result.get("code", String());
			item["message"] = result.get("message", String());
		} else if (p_approve) {
			approved_count++;
		} else {
			rejected_count++;
		}
		results.push_back(item);
	}
	Dictionary out;
	out["ok"] = true;
	out["count"] = results.size();
	out["approved"] = approved_count;
	out["rejected"] = rejected_count;
	out["results"] = results;
	return out;
}

Array AgentHost::llm_pending_approvals() const {
	Array out;
	for (const KeyValue<String, LlmAgent *> &E : llm_agents) {
		if (E.value == nullptr) {
			continue;
		}
		const Dictionary state = E.value->state();
		if (String(state.get("phase", "")) != "waiting_approval") {
			continue;
		}
		const Dictionary pending = state.get("pending_approval", Dictionary());
		if (pending.is_empty()) {
			continue;
		}
		Dictionary item;
		item["chat_id"] = E.key;
		item["title"] = chat_store.title_of(E.key);
		item["tool"] = pending.get("tool", String());
		item["args"] = pending.get("args", Dictionary()).duplicate(true);
		item["call_id"] = pending.get("call_id", String());
		item["expires_in_ms"] = pending.get("expires_in_ms", 0);
		out.push_back(item);
	}
	return out;
}

Dictionary AgentHost::llm_state_chat(const String &p_chat_id) const {
	LlmAgent *agent = _llm_for_chat(p_chat_id);
	if (agent == nullptr) {
		return ToolResult::failure("precondition_failed", "unknown chat").to_dictionary();
	}
	return agent->state();
}

Array AgentHost::llm_journal(int p_limit, const String &p_chat_id) const {
	const String chat = p_chat_id.is_empty() ? chat_store.active_id() : p_chat_id;
	LlmAgent *agent = _llm_for_chat(chat);
	if (agent == nullptr) {
		return Array();
	}
	return agent->journal_events(p_limit);
}

Dictionary AgentHost::llm_journal_state(const String &p_chat_id) const {
	const String chat = p_chat_id.is_empty() ? chat_store.active_id() : p_chat_id;
	LlmAgent *agent = _llm_for_chat(chat);
	if (agent == nullptr) {
		return ToolResult::failure("precondition_failed", "unknown chat").to_dictionary();
	}
	Dictionary out = agent->journal_state();
	out["ok"] = true;
	out["chat_id"] = chat;
	return out;
}

Dictionary AgentHost::llm_journal_projection(const String &p_chat_id) const {
	const String chat = p_chat_id.is_empty() ? chat_store.active_id() : p_chat_id;
	LlmAgent *agent = _llm_for_chat(chat);
	if (agent == nullptr) {
		return ToolResult::failure("precondition_failed", "unknown chat").to_dictionary();
	}
	Dictionary out = agent->journal_projection();
	out["ok"] = true;
	out["chat_id"] = chat;
	return out;
}

Dictionary AgentHost::llm_forget_preference(const String &p_tool, const String &p_chat_id) {
	const String chat = p_chat_id.is_empty() ? chat_store.active_id() : p_chat_id;
	if (chat.is_empty()) {
		return ToolResult::failure("precondition_failed", "no active chat").to_dictionary();
	}
	Dictionary preferences = chat_tool_preferences(chat);
	const bool removed = preferences.erase(p_tool);
	chat_store_tool_preferences(chat, preferences);
	Dictionary out;
	out["ok"] = true;
	out["chat_id"] = chat;
	out["tool"] = p_tool;
	out["removed"] = removed;
	out["preferences"] = preferences;
	out["count"] = preferences.size();
	return out;
}

Dictionary AgentHost::llm_clear_preferences(const String &p_chat_id) {
	const String chat = p_chat_id.is_empty() ? chat_store.active_id() : p_chat_id;
	if (chat.is_empty()) {
		return ToolResult::failure("precondition_failed", "no active chat").to_dictionary();
	}
	const Dictionary before = chat_tool_preferences(chat);
	Dictionary empty;
	chat_store_tool_preferences(chat, empty);
	Dictionary out;
	out["ok"] = true;
	out["chat_id"] = chat;
	out["removed"] = before.size();
	out["preferences"] = empty;
	out["count"] = 0;
	return out;
}

Dictionary AgentHost::llm_state() const {
	ScopedMetricTimer metric_timer("llm_state_ms");
	if (llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	return llm->state();
}

String AgentHost::llm_phase() const {
	return llm != nullptr ? llm->phase_name() : String();
}

String AgentHost::edited_scene_path() const {
#ifdef TOOLS_ENABLED
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor != nullptr) {
		Node *root = editor->get_edited_scene_root();
		if (root != nullptr) {
			return root->get_scene_file_path();
		}
	}
#endif
	return String();
}

Array AgentHost::llm_cards() const {
	ScopedMetricTimer metric_timer("llm_cards_ms");
	if (llm == nullptr) {
		return Array();
	}
	return llm->cards();
}

Dictionary AgentHost::design_memory() const {
	Dictionary out;
	out["directory"] = ".agent";
	out["available"] = false;
	Dictionary files;
	const String names[4] = { "design.md", "style.md", "assets.toml", "decisions.log" };
	const int limits[4] = { 6000, 3000, 3000, 4000 };
	for (int i = 0; i < 4; i++) {
		const String path = project_root.path_join(".agent").path_join(names[i]);
		Dictionary info = _memory_file(path, limits[i]);
		if (bool(info["present"])) {
			out["available"] = true;
		}
		files[names[i]] = info;
	}
	out["files"] = files;
	return out;
}

Dictionary AgentHost::llm_context_ambient(const String &p_chat_id) const {
	Dictionary out;
	out["project_root"] = project_root;
	out["mode"] = _mode_name();
	out["tier"] = host_tier;
	out["visible_tools"] = list_tools().size();
	out["chat_title"] = p_chat_id.is_empty() ? chat_store.active_title() : chat_store.title_of(p_chat_id);

	const Dictionary memory = design_memory();
	if (bool(memory["available"])) {
		const Dictionary files = memory["files"];
		Dictionary brief;
		brief["directory"] = ".agent";
		const String keys[4] = { "design.md", "style.md", "assets.toml", "decisions.log" };
		const int clips[4] = { 1400, 800, 900, 800 };
		for (int i = 0; i < 4; i++) {
			const Dictionary info = files[keys[i]];
			if (!bool(info["present"])) {
				continue;
			}
			String content = info["content"];
			if (content.length() > clips[i]) {
				content = content.substr(0, clips[i]) + "\n[truncated; read .agent/" + keys[i] + "]";
			}
			brief[keys[i]] = content;
		}
		out["design_memory"] = brief;
	}

	const Dictionary task = task_store.snapshot(default_session_id);
	if (!task.is_empty()) {
		Dictionary summary;
		summary["task_id"] = task.get("task_id", "");
		summary["title"] = task.get("title", "");
		summary["state"] = task.get("state", "");
		summary["step_count"] = task.get("step_count", 0);
		summary["acceptance_count"] = task.get("acceptance_count", 0);
		summary["acceptance_passed"] = task.get("acceptance_passed", 0);
		Array failed;
		const Array steps = task.get("steps", Array());
		for (int i = 0; i < steps.size() && failed.size() < 8; i++) {
			if (steps[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary step = steps[i];
			if (String(step.get("state", "")) != "failed") {
				continue;
			}
			Dictionary item;
			item["id"] = step.get("id", "");
			item["intent"] = step.get("intent", "");
			item["tool"] = step.get("tool", "");
			item["error_code"] = step.get("error_code", "");
			item["attempts"] = step.get("attempts", 0);
			failed.push_back(item);
		}
		summary["failed_steps"] = failed;
		out["task"] = summary;
	}

#ifdef TOOLS_ENABLED
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor != nullptr) {
		Node *root = editor->get_edited_scene_root();
		out["edited_scene"] = root != nullptr ? root->get_scene_file_path() : String();
		out["edited_scene_root"] = root != nullptr ? String(root->get_name()) : String();

		EditorSelection *selection = editor->get_selection();
		Array selected_nodes;
		int selected_count = 0;
		if (root != nullptr && selection != nullptr) {
			const List<Node *> selected = selection->get_full_selected_node_list();
			selected_count = selected.size();
			for (Node *node : selected) {
				if (selected_nodes.size() >= 8) {
					break;
				}
				if (node == nullptr || (node != root && !root->is_ancestor_of(node))) {
					continue;
				}
				Dictionary item;
				item["name"] = String(node->get_name());
				item["type"] = node->get_class();
				item["path"] = node == root ? String(".") : String(root->get_path_to(node));
				selected_nodes.push_back(item);
			}
		}
		out["selected_nodes"] = selected_nodes;
		out["selected_count"] = selected_count;

		ScriptEditor *script_editor = ScriptEditor::get_singleton();
		if (script_editor != nullptr) {
			ScriptEditorBase *current_editor = script_editor->get_current_editor();
			if (current_editor != nullptr) {
				const Ref<Resource> current_resource = current_editor->get_edited_resource();
				if (current_resource.is_valid() && !current_resource->get_path().is_empty()) {
					out["open_script"] = current_resource->get_path();
				}
			}
			Array open_scripts;
			const Vector<Ref<Script>> scripts = script_editor->get_open_scripts();
			for (const Ref<Script> &script : scripts) {
				if (script.is_null() || script->get_path().is_empty()) {
					continue;
				}
				open_scripts.push_back(script->get_path());
				if (open_scripts.size() >= 8) {
					break;
				}
			}
			out["open_scripts"] = open_scripts;
		}

		EditorSettings *settings = EditorSettings::get_singleton();
		if (settings != nullptr) {
			Array recent_scenes;
			const Array stored = settings->get_project_metadata("recent_files", "scenes", Array());
			for (int i = 0; i < stored.size() && recent_scenes.size() < 8; i++) {
				if (stored[i].get_type() == Variant::STRING && !String(stored[i]).is_empty()) {
					recent_scenes.push_back(stored[i]);
				}
			}
			out["recent_scenes"] = recent_scenes;
		}
	}
#endif
	const Array team_history = _team_history_for_chat(p_chat_id.is_empty() ? chat_active_id() : p_chat_id);
	if (!team_history.is_empty()) {
		Array recent;
		for (int i = 0; i < team_history.size() && recent.size() < 6; i++) {
			if (team_history[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary task = team_history[i];
			Dictionary item;
			item["role"] = task.get("role_label", task.get("role", ""));
			item["status"] = task.get("status", "");
			const String child_id = String(task.get("child_id", ""));
			if (!child_id.is_empty()) {
				item["child_id"] = child_id;
			}
			String task_text = String(task.get("display_task", task.get("task", ""))).strip_edges();
			if (task_text.length() > 240) {
				task_text = task_text.substr(0, 240) + String::utf8("…");
			}
			item["task"] = task_text;
			String result = String(task.get("text", "")).strip_edges();
			const int result_chars = result.length();
			if (result_chars > 420) {
				result = result.substr(0, 420) + String::utf8("…");
				// This ambient snapshot carries a preview only. Say where the full
				// report lives, otherwise the model reads the ellipsis as "the
				// member produced nothing useful" and re-dispatches the same task.
				result += agent_prompt_is_chinese()
						? vformat(String::utf8("（以上为预览，完整汇报共 %d 字符：用 agent.team action=status child_id=%s 读全文）"), result_chars, child_id)
						: vformat(" (preview only; the full report is %d chars: read it with agent.team action=status child_id=%s)", result_chars, child_id);
			}
			item["result"] = result;
			recent.push_back(item);
		}
		out["team_history"] = recent;
	}
	const String ambient_chat = p_chat_id.is_empty() ? chat_active_id() : p_chat_id;
	const Array team_queue = _team_queue_for_chat(ambient_chat);
	if (!team_queue.is_empty()) {
		Array recent_queue;
		for (int i = 0; i < team_queue.size() && recent_queue.size() < 6; i++) {
			if (team_queue[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary task = team_queue[i];
			Dictionary item;
			item["role"] = task.get("role_label", task.get("role", ""));
			item["status"] = "queued";
			item["resume_count"] = int(task.get("resume_count", 0));
			String task_text = String(task.get("display_task", task.get("task", ""))).strip_edges();
			if (task_text.length() > 240) {
				task_text = task_text.substr(0, 240) + String::utf8("…");
			}
			item["task"] = task_text;
			recent_queue.push_back(item);
		}
		out["team_queue"] = recent_queue;
		out["team_auto_resume"] = _team_auto_resume_for_chat(ambient_chat);
	}
	return out;
}

Dictionary AgentHost::llm_context() const {
	if (llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	Dictionary out = llm->context_state();
	out["ok"] = true;
	out["code"] = "ok";
	out["ambient"] = llm_context_ambient();
	return out;
}

Dictionary AgentHost::llm_cancel() {
	if (llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	_cancel_subagents_for_chat(chat_store.active_id(), "parent request was cancelled");
	return llm->cancel();
}

Dictionary AgentHost::llm_cancel_chat(const String &p_chat_id) {
	LlmAgent *agent = _llm_for_chat(p_chat_id, false);
	if (agent == nullptr) {
		return ToolResult::failure("precondition_failed", "unknown chat").to_dictionary();
	}
	_cancel_subagents_for_chat(p_chat_id, "parent chat was cancelled");
	return agent->cancel();
}

Array AgentHost::llm_history() const {
	return llm != nullptr ? llm->history() : Array();
}

Array AgentHost::llm_resources() const {
	return llm != nullptr ? llm->resources() : Array();
}

Dictionary AgentHost::llm_revert_writes() {
	if (llm == nullptr) {
		return ToolResult::failure("precondition_failed", "LLM loop is not initialized").to_dictionary();
	}
	return llm->revert_writes();
}

Dictionary AgentHost::llm_keep_writes() {
	if (llm == nullptr) {
		return ToolResult::failure("precondition_failed", "LLM loop is not initialized").to_dictionary();
	}
	return llm->keep_writes();
}

void AgentHost::llm_reset() {
	_cancel_subagents_for_chat(chat_store.active_id(), "parent conversation was reset");
	if (llm != nullptr) {
		llm->reset();
	}
}

Dictionary AgentHost::llm_chats() const {
	Dictionary out;
	out["ok"] = true;
	out["active_id"] = chat_store.active_id();
	out["active_title"] = chat_store.active_title();
	Array chats = chat_store.list_chats();
	for (int i = 0; i < chats.size(); i++) {
		if (chats[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		Dictionary chat = chats[i];
		LlmAgent *agent = _llm_for_chat(String(chat.get("id", "")));
		const bool busy = agent != nullptr && agent->is_busy();
		chat["busy"] = busy;
		chat["phase"] = agent != nullptr ? agent->phase_name() : String("idle");
		chats[i] = chat;
	}
	out["chats"] = chats;
	out["path"] = chat_store.storage_path();
	return out;
}

Dictionary AgentHost::team_policy_state() const {
	Dictionary out = team_policy.describe();
	out["ok"] = true;
	out["code"] = "ok";
	return out;
}

Dictionary AgentHost::work_mode_state() const {
	Dictionary out;
	out["mode"] = work_mode;
	out["label"] = work_mode == "game"
			? TTR("Game Development")
			: (work_mode == "engine" ? TTR("Engine Development") : TTR("Project Policy"));
	out["description"] = work_mode == "game"
			? TTR("Game Development: project lead + 22 roles, organized across project lead, lead designer, art lead, and lead programmer; covers gameplay, content, art, programming, and verification.")
			: (work_mode == "engine"
							? TTR("Engine Development: orchestrator + engine core, rendering, physics, build, modules, and patch docs; covers engine changes, performance, builds, and regression.")
							: TTR("Project Policy: follows .agent/team_policy.json; role allowlists are disabled when no policy file exists."));
	out["preset"] = team_policy.get_preset();
	out["default_role"] = team_policy.get_default_role();
	out["role_count"] = team_policy.get_roles().size();
	out["policy_loaded"] = team_policy.is_loaded();
	out["policy_valid"] = team_policy.is_valid();
	out["policy_path"] = team_policy.get_path();
	return out;
}

String AgentHost::work_mode_prompt() const {
	if (work_mode == "game") {
		return agent_prompt("当前工作模式：游戏开发。主代理先和用户聊清需求；只读检查可自己做，涉及主策划、战斗、数值、关卡、文案、主美术、原画、3D、场景、UI/UX、动画、特效、技术美术、音频、程序、引擎、服务端、测试、构建发布、本地化等具体工作时，按岗位派给团队子代理；跨岗位任务拆成多个有边界和验收的子任务。不要主动修改 Godot 引擎源码。",
				"Current work mode: game development. The main agent clarifies requirements with the user first; read-only inspection can be done directly. For concrete work in design, combat, numeric, level, narrative, art, concept, 3D, environment, UI/UX, animation, VFX, technical art, audio, programming, engine, server, QA, build/release, or localization, dispatch to team subagents by role; split cross-role work into bounded subtasks with acceptance criteria. Do not modify Godot engine source unless asked.");
	}
	if (work_mode == "engine") {
		return agent_prompt("当前工作模式：引擎开发。目标是改造或优化 Godot 引擎与模块：先读源码和复现，再写补丁/wrapper，编译并跑回归；不要把时间花在无关的游戏内容制作上。",
				"Current work mode: engine development. The goal is to change or optimize the Godot engine and modules: read the source and reproduce first, then write a patch/wrapper, compile, and run regressions; do not spend time on unrelated game content.");
	}
	return agent_prompt("当前工作模式：项目策略。团队角色与工具范围跟随项目自己的 .agent/team_policy.json。",
			"Current work mode: project policy. Team roles and tool scopes follow the project's .agent/team_policy.json.");
}

Dictionary AgentHost::set_work_mode(const String &p_mode) {
	if (!editor_mode) {
		return ToolResult::failure(err::UNSUPPORTED, "work modes are editor-only").to_dictionary();
	}
	if (p_mode != "game" && p_mode != "engine" && p_mode != "project") {
		Dictionary data;
		data["param"] = "mode";
		data["expected"] = "game|engine|project";
		data["got"] = p_mode;
		return ToolResult::failure(err::INVALID_PARAMS, "unknown work mode", data).to_dictionary();
	}
	if (llm != nullptr && llm->is_busy()) {
		return ToolResult::failure(err::BUSY, "cancel the current LLM run before changing the work mode").to_dictionary();
	}
	for (const KeyValue<String, Subagent *> &E : subagents) {
		if (E.value != nullptr && E.value->status == "running") {
			return ToolResult::failure(err::BUSY, "cancel or wait for running team members before changing the work mode").to_dictionary();
		}
	}
	if (p_mode == "project") {
		_load_team_policy();
	} else {
		const String preset = p_mode == "game" ? String("godot-game-team") : String("godot-engine-team");
		String preset_error;
		if (!team_policy.apply_builtin_preset(preset, preset_error)) {
			Dictionary data;
			data["preset"] = preset;
			data["error"] = preset_error;
			return ToolResult::failure(err::INTERNAL, "could not apply the work-mode preset", data).to_dictionary();
		}
	}
	work_mode = p_mode;
	Dictionary prefs = chat_store.project_preferences();
	prefs["work_mode"] = p_mode;
	chat_store.set_project_preferences(prefs);
	if (team_policy.is_loaded() && team_policy.is_valid() && !team_policy.get_default_role().is_empty()) {
		Array roles;
		roles.push_back(team_policy.get_default_role());
		const Array chats = chat_store.list_chats();
		for (int i = 0; i < chats.size(); i++) {
			if (chats[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const String chat_id = String(Dictionary(chats[i]).get("id", ""));
			if (!chat_id.is_empty()) {
				llm_set_roles(chat_id, roles);
			}
		}
	}
	Dictionary out = work_mode_state();
	out["ok"] = true;
	out["code"] = "ok";
#ifdef TOOLS_ENABLED
	_refresh_dock();
#endif
	return out;
}

Dictionary AgentHost::team_policy_reload() {
	_load_team_policy();
	Dictionary out = team_policy_state();
	out["ok"] = team_policy.is_loaded() ? team_policy.is_valid() : true;
	out["code"] = team_policy.is_loaded() ? (team_policy.is_valid() ? "ok" : "invalid_policy") : "not_configured";
#ifdef TOOLS_ENABLED
	_refresh_dock();
#endif
	return out;
}

bool AgentHost::team_policy_allows(const String &p_role, const String &p_tool) const {
	if (!team_policy.is_loaded()) {
		return true;
	}
	return team_policy.allows(p_role, p_tool);
}

bool AgentHost::team_policy_allows_roles(const Array &p_roles, const String &p_tool) const {
	if (!team_policy.is_loaded()) {
		return true;
	}
	return team_policy.allows(p_roles, p_tool);
}

Array AgentHost::chat_team_roles(const String &p_chat_id) const {
	HashMap<String, Array>::ConstIterator sub = subagent_roles.find(p_chat_id);
	if (sub) {
		return sub->value.duplicate();
	}
	if (!team_policy.is_loaded()) {
		return Array();
	}
	return team_policy.resolve_roles(chat_store.roles_of(p_chat_id));
}

String AgentHost::chat_team_role(const String &p_chat_id) const {
	const Array roles = chat_team_roles(p_chat_id);
	return roles.is_empty() ? String() : String(roles[0]);
}

AgentHost::Subagent *AgentHost::_find_subagent(const String &p_child_id) const {
	HashMap<String, Subagent *>::ConstIterator it = subagents.find(p_child_id);
	return it ? it->value : nullptr;
}

bool AgentHost::_subagent_owned_by_chat(const String &p_chat_id, const Subagent *p_sub) const {
	if (p_sub == nullptr || p_chat_id.is_empty()) {
		return false;
	}
	// The direct parent owns its child; the real root chat owns every
	// descendant, so Workbench can show and cancel the whole tree.
	return p_sub->parent_chat_id == p_chat_id || p_sub->root_chat_id == p_chat_id;
}

bool AgentHost::_is_subagent_chat(const String &p_chat_id) const {
	return !p_chat_id.is_empty() && subagents.has(p_chat_id);
}

void AgentHost::_destroy_subagent(const String &p_child_id) {
	Subagent *sub = _find_subagent(p_child_id);
	if (sub == nullptr) {
		return;
	}
	// Destroy descendants first: their parent pointer is about to disappear.
	Vector<String> children;
	for (const KeyValue<String, Subagent *> &E : subagents) {
		if (E.value != nullptr && E.value->parent_chat_id == p_child_id) {
			children.push_back(E.key);
		}
	}
	for (int i = 0; i < children.size(); i++) {
		_destroy_subagent(children[i]);
	}
	if (sub->agent != nullptr) {
		_absorb_subagent_usage(sub);
		sub->agent->cancel();
		memdelete(sub->agent);
		sub->agent = nullptr;
	}
	subagent_roles.erase(p_child_id);
	subagents.erase(p_child_id);
	memdelete(sub);
	subagent_revision++;
}

void AgentHost::_cancel_subagents_for_chat(const String &p_chat_id, const String &p_reason) {
	Vector<String> ids;
	for (const KeyValue<String, Subagent *> &E : subagents) {
		if (E.value != nullptr && (E.value->parent_chat_id == p_chat_id || E.value->root_chat_id == p_chat_id) &&
				(E.value->status == "running" || E.value->status == "pausing" || E.value->status == "paused")) {
			ids.push_back(E.key);
		}
	}
	for (int i = 0; i < ids.size(); i++) {
		Subagent *sub = _find_subagent(ids[i]);
		if (sub == nullptr) {
			continue;
		}
		_finish_cancelled_subagent(sub, p_reason);
	}
	_cancel_queued_team_tasks(p_chat_id, p_reason);
	team_dispatch_pending.erase(p_chat_id);
}

void AgentHost::_finish_cancelled_subagent(Subagent *p_sub, const String &p_reason) {
	if (p_sub == nullptr) {
		return;
	}
	if (p_sub->agent != nullptr) {
		_absorb_subagent_usage(p_sub);
		p_sub->agent->cancel();
	}
	p_sub->status = "cancelled";
	p_sub->error = p_reason.is_empty() ? "cancelled by parent" : p_reason;
	p_sub->ended_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
	subagent_revision++;
	_record_team_task_finished(p_sub);
}

void AgentHost::_configure_llm_agents_for_route(const String &p_route, const Dictionary &p_options) {
	for (const KeyValue<String, LlmAgent *> &E : llm_agents) {
		if (E.value == nullptr) {
			continue;
		}
		const String chat_provider = chat_store.provider_of(E.key);
		if (!chat_provider.is_empty() && chat_provider != p_route) {
			continue;
		}
		E.value->configure(p_options);
		const String chat_model = chat_store.model_of(E.key);
		if (!chat_model.is_empty()) {
			Dictionary model_option;
			model_option["model"] = chat_model;
			E.value->configure(model_option);
		}
		const String chat_effort = chat_store.reasoning_effort_of(E.key);
		if (!chat_effort.is_empty()) {
			Dictionary effort_option;
			effort_option["reasoning_effort"] = chat_effort;
			E.value->configure(effort_option);
		}
	}
}

void AgentHost::_absorb_subagent_usage(Subagent *p_sub) {
	if (p_sub == nullptr || p_sub->agent == nullptr) {
		return;
	}
	Subagent *parent_sub = _find_subagent(p_sub->parent_chat_id);
	LlmAgent *parent = parent_sub != nullptr ? parent_sub->agent : nullptr;
	if (parent == nullptr) {
		LlmAgent **parent_slot = llm_agents.getptr(p_sub->parent_chat_id);
		parent = parent_slot != nullptr ? *parent_slot : nullptr;
	}
	if (parent == nullptr) {
		return;
	}
	const Dictionary state = p_sub->agent->state();
	const int prompt = int(state.get("session_prompt_tokens", 0));
	const int completion = int(state.get("session_completion_tokens", 0));
	const double cost = double(state.get("session_cost_usd", 0.0));
	const int delta_prompt = prompt - p_sub->reported_prompt_tokens;
	const int delta_completion = completion - p_sub->reported_completion_tokens;
	const double delta_cost = cost - p_sub->reported_cost_usd;
	if (delta_prompt > 0 || delta_completion > 0 || delta_cost > 0.0) {
		parent->absorb_external_usage(MAX(0, delta_prompt), MAX(0, delta_completion), MAX(0.0, delta_cost));
	}
	// A reset child starts a new ledger; sync instead of subtracting from the
	// parent, which would let a reset erase spend that already happened.
	p_sub->reported_prompt_tokens = prompt;
	p_sub->reported_completion_tokens = completion;
	p_sub->reported_cost_usd = cost;
}

void AgentHost::_resume_deferred_team_writes() {
	if (deferred_team_writes.is_empty()) {
		return;
	}
	const Vector<String> pending = deferred_team_writes;
	deferred_team_writes.clear();
	for (const String &child_id : pending) {
		Subagent *sub = _find_subagent(child_id);
		if (sub == nullptr || sub->agent == nullptr || sub->status != "running") {
			continue;
		}
		sub->agent->resume_team_write();
		subagent_revision++;
	}
}

static uint64_t _wall_ms() {
	const Time *time = Time::get_singleton();
	return time == nullptr ? 0 : uint64_t(time->get_unix_time_from_system() * 1000.0);
}

Dictionary AgentHost::_team_state_for_chat(const String &p_chat_id) const {
	return chat_store.team_state_of(p_chat_id);
}

bool AgentHost::_validate_team_lead_request(const String &p_parent_chat, const Dictionary &p_roster, const String &p_action, Array &r_parent_roles, Dictionary &r_failure) {
	r_parent_roles = chat_team_roles(p_parent_chat);
	if (r_parent_roles.has("orchestrator")) {
		return true;
	}
	Dictionary data;
	data["parent_roles"] = r_parent_roles;
	data["lead_role"] = p_roster.get("lead_role", "");
	r_failure = ToolResult::failure(err::POLICY_DENIED, vformat("only the orchestrator role can %s", p_action), data).to_dictionary();
	return false;
}

Array AgentHost::_team_history_for_chat(const String &p_chat_id) const {
	const Dictionary state = _team_state_for_chat(p_chat_id);
	const Array tasks = state.get("tasks", Array());
	Array out;
	const int start = tasks.size() > 32 ? tasks.size() - 32 : 0;
	for (int i = tasks.size() - 1; i >= start; i--) {
		if (tasks[i].get_type() == Variant::DICTIONARY) {
			const Dictionary task = tasks[i];
			if (String(task.get("status", "")) == "queued") {
				continue;
			}
			out.push_back(task.duplicate(true));
		}
	}
	return out;
}

Array AgentHost::_team_queue_for_chat(const String &p_chat_id) const {
	const Dictionary state = _team_state_for_chat(p_chat_id);
	const Array tasks = state.get("tasks", Array());
	Array out;
	for (int i = 0; i < tasks.size(); i++) {
		if (tasks[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary task = tasks[i];
		if (String(task.get("status", "")) == "queued") {
			out.push_back(task.duplicate(true));
		}
	}
	return out;
}

bool AgentHost::_team_auto_resume_for_chat(const String &p_chat_id) const {
	const Dictionary state = _team_state_for_chat(p_chat_id);
	return bool(state.get("auto_resume", true));
}

String AgentHost::_new_team_task_id() {
	team_task_counter++;
	return "task-" + itos(int64_t(_wall_ms())) + "-" + itos(int64_t(team_task_counter));
}

void AgentHost::_schedule_team_dispatch(const String &p_chat_id) {
	if (!p_chat_id.is_empty()) {
		team_dispatch_pending.insert(p_chat_id);
	}
}

String AgentHost::_team_task_prompt(const String &p_role, const String &p_task, bool p_write, const Array &p_write_tools, const Array &p_write_paths) const {
	const String team_name = team_name_for_preset(team_policy.get_preset());
	const String lead_role = team_policy.has_role("orchestrator") ? String("orchestrator") : team_policy.get_default_role();
	const String lead_label = String(team_policy.role_summary(lead_role).get("label", team_policy.role_label(lead_role)));
	const Dictionary role_info = team_policy.role_summary(p_role);
	const String label = String(role_info.get("label", team_policy.role_label(p_role)));
	String role_description = String(role_info.get("description", "")).strip_edges();
	const String role_prefix = label + agent_prompt("：", ": ");
	if (role_description.begins_with(role_prefix)) {
		role_description = role_description.substr(role_prefix.length()).strip_edges();
	} else {
		// A few descriptions lead with an older short name (for example
		// "测试：" vs label "测试（QA）"). Drop that one leading label so the
		// prompt does not repeat the role name twice.
		const int colon = role_description.find(agent_prompt("：", ": "));
		if (colon > 0 && colon <= 20) {
			role_description = role_description.substr(colon + 1).strip_edges();
		}
	}
	// The template below adds the sentence-ending full stop. Descriptions
	// already carry one, so trim it here to avoid "职责：……。。".
	role_description = role_description.trim_suffix(agent_prompt("。", ".")).strip_edges();
	const bool full_access = is_full_access();
	String mode_text;
	if (full_access) {
		mode_text = agent_prompt("这是一次全权开发任务：可以直接使用全部工具，不需要逐次确认，也没有角色工具白名单；像项目开发者一样调查、修改、构建和验证。",
				"This is a full-access development task: all tools are available without per-call confirmation, and there is no role tool allowlist; investigate, modify, build, and verify like a project developer.");
	} else if (p_write) {
		String tools_text;
		for (int t = 0; t < p_write_tools.size(); t++) {
			if (!tools_text.is_empty()) {
				tools_text += agent_prompt("、", ", ");
			}
			tools_text += String(p_write_tools[t]);
		}
		String paths_text;
		for (int p = 0; p < p_write_paths.size(); p++) {
			if (!paths_text.is_empty()) {
				paths_text += agent_prompt("、", ", ");
			}
			paths_text += String(p_write_paths[p]);
		}
		mode_text = vformat(agent_prompt("这是一次受控写任务：只允许使用白名单写工具（%s），只允许写白名单路径（%s）。每一次写调用都会暂停，必须等负责人批准；被拒绝就停止，不能换工具或路径绕开。完成后必须回读并报告真实落盘证据。",
									 "This is a controlled-write task: only the allowlisted write tools (%s) and allowlisted paths (%s) may be used. Every write call pauses for lead approval; if rejected, stop and do not switch tools or paths to bypass it. After finishing, read back and report real on-disk evidence."),
				tools_text.is_empty() ? agent_prompt("角色策略允许的写工具", "write tools allowed by the role policy") : tools_text,
				paths_text.is_empty() ? agent_prompt("项目沙箱内路径", "paths inside the project sandbox") : paths_text);
	} else {
		// g296: the lead sent a read-only member to "check whether the tools exist",
		// the member could only see read-only tools, and reported "the write tools
		// are missing". The lead read that as a broken tool surface. The member's
		// tool list is short because of its own grant, so say so in the prompt.
		mode_text = agent_prompt("这是一次只读专项任务：不要修改文件，不要执行写工具。你的工具列表是按只读权限过滤过的，看不到写工具是权限决定的，不代表系统没有写工具；如果结论需要落盘，把要改的文件和原因回报给负责人，让它用 write=true 重新派。",
				"This is a read-only inspection task: do not modify files and do not run write tools. Your tool list is filtered by that read-only grant: write tools missing from it describe your permissions, not the system. If the conclusion needs files on disk, report the files and the reason to the lead so it can dispatch again with write=true.");
	}
	String standard = team_policy.role_standard(p_role).strip_edges();
	if (standard.is_empty()) {
		standard = agent_prompt("结论能落到真实工具结果或文件/行；改动最小可回退；区分事实、推断和未验证项。",
				"Conclusions must land on real tool results or file/line evidence; keep changes minimal and reversible; separate facts, inferences, and unverified items.");
	}
	standard = standard.trim_suffix(agent_prompt("。", ".")).strip_edges();
	const String action_text = full_access
			? agent_prompt("请直接推进实现与验证，不要停在建议。", "Proceed directly with implementation and verification; do not stop at suggestions.")
			: (p_write ? agent_prompt("请按白名单完成改动并回读验证，不要越权或绕行。", "Complete the change within the whitelist and read it back to verify; do not exceed or bypass it.")
						: agent_prompt("请只读检查，结论必须有证据，不要修改文件或执行写工具。", "Perform a read-only inspection; every conclusion needs evidence; do not modify files or run write tools."));
	const String work_mode_text = work_mode_prompt();
	return work_mode_text + "\n" + vformat(agent_prompt("你是“%s”的%s。\n职责：%s。\n完成标准：%s。\n工作方法：先读现状和约束，遵循项目现有结构、命名与风格；不能把“调用了工具”当成“已经生效”。\n%s\n%s\n报告要求：结论先行，列出实际使用的工具证据、改动或发现、验证命令与结果、未验证项和风险；最后给负责人（%s）下一步建议。\n\n任务：\n%s",
												 "You are %2$s on \"%1$s\".\nRole: %3$s.\nDefinition of done: %4$s.\nMethod: read the current state and constraints first; follow the project's existing structure, naming, and style; do not treat \"I called a tool\" as \"it took effect\".\n%5$s\n%6$s\nReport: lead with the conclusion; list the tool evidence actually used, changes or findings, verification commands and results, unverified items and risks; end with next steps for the lead (%7$s).\n\nTask:\n%8$s"),
			team_name, label,
			role_description.is_empty() ? agent_prompt("按角色策略完成本职能", "Fulfill this function according to the role policy.") : role_description,
			standard, mode_text, action_text, lead_label, p_task);
}

Dictionary AgentHost::_start_queued_team_task(const String &p_chat_id, const String &p_task_id) {
	Dictionary state = _team_state_for_chat(p_chat_id);
	Array tasks = state.get("tasks", Array());
	int index = -1;
	for (int i = 0; i < tasks.size(); i++) {
		if (tasks[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary candidate = tasks[i];
		if (String(candidate.get("id", "")) == p_task_id && String(candidate.get("status", "")) == "queued") {
			index = i;
			break;
		}
	}
	if (index < 0) {
		Dictionary failure;
		failure["ok"] = false;
		failure["code"] = err::NOT_FOUND;
		failure["message"] = "queued team task was not found";
		return failure;
	}
	Dictionary task = tasks[index];
	const String role = String(task.get("role", "")).strip_edges();
	if (role.is_empty() || role == "orchestrator" || role == "admin" || (team_policy.is_loaded() && !team_policy.has_role(role))) {
		task["status"] = "failed";
		task["error"] = TTR("The role for this queued task is no longer available.");
		task["ended_ms"] = int64_t(_wall_ms());
		tasks[index] = task;
		state["tasks"] = tasks;
		chat_store.set_team_state(p_chat_id, state);
		Dictionary failure;
		failure["ok"] = false;
		failure["code"] = err::POLICY_DENIED;
		failure["message"] = "queued team task role is unavailable";
		failure["task_id"] = p_task_id;
		return failure;
	}
	const Array write_tools = task.get("write_tools", Array());
	const Array write_paths = task.get("write_paths", Array());
	const bool write = bool(task.get("write", false));
	const String display_task = String(task.get("display_task", task.get("task", "")));
	const String prompt = _team_task_prompt(role, display_task, write, write_tools, write_paths);
	String session_id = String(task.get("session_id", ""));
	if (_find_session(session_id) == nullptr) {
		session_id = default_session_id;
	}
	Array child_roles;
	child_roles.push_back(role);
	Dictionary spawned = llm_subagent_spawn(p_chat_id, session_id, prompt, child_roles,
			int(task.get("max_steps", 4)), int64_t(task.get("timeout_ms", 60000)), true,
			write, write_tools, write_paths, display_task);
	if (!bool(spawned.get("ok", false))) {
		const String code = String(spawned.get("code", err::INTERNAL));
		const String message = String(spawned.get("message", "queued team task failed to start"));
		const bool keep_queued = code == err::UNSUPPORTED || message.contains("LLM loop is disabled") || message.contains("host subagent limit");
		if (keep_queued) {
			Dictionary failure;
			failure["ok"] = false;
			failure["code"] = code;
			failure["message"] = message;
			failure["task_id"] = p_task_id;
			failure["queued"] = true;
			return failure;
		}
		task["status"] = "failed";
		task["error"] = message;
		task["ended_ms"] = int64_t(_wall_ms());
		tasks[index] = task;
		state["tasks"] = tasks;
		chat_store.set_team_state(p_chat_id, state);
		Dictionary failure;
		failure["ok"] = false;
		failure["code"] = code;
		failure["message"] = message;
		failure["task_id"] = p_task_id;
		return failure;
	}
	task["status"] = "running";
	task["child_id"] = String(spawned.get("child_id", ""));
	task["session_id"] = session_id;
	task["started_ms"] = int64_t(_wall_ms());
	task["ended_ms"] = 0;
	task["elapsed_ms"] = 0;
	task["error"] = String();
	task["attempts"] = int(task.get("attempts", 0)) + 1;
	tasks[index] = task;
	state["tasks"] = tasks;
	chat_store.set_team_state(p_chat_id, state);

	Dictionary started;
	started["ok"] = true;
	started["task_id"] = p_task_id;
	started["child_id"] = String(spawned.get("child_id", ""));
	started["role"] = role;
	started["label"] = String(task.get("role_label", team_policy.role_label(role)));
	started["task"] = String(task.get("task", ""));
	started["display_task"] = display_task;
	started["status"] = "running";
	return started;
}

Array AgentHost::_dispatch_team_queue(const String &p_chat_id) {
	Array started;
	if (p_chat_id.is_empty() || !_chat_exists(p_chat_id)) {
		team_dispatch_pending.erase(p_chat_id);
		return started;
	}
	if (!_team_auto_resume_for_chat(p_chat_id)) {
		team_dispatch_pending.erase(p_chat_id);
		return started;
	}
	if (llm == nullptr || llm_config_cache.is_empty() || !bool(Dictionary(llm_config_cache).get("enabled", true))) {
		return started;
	}
	int running = 0;
	for (const KeyValue<String, Subagent *> &E : subagents) {
		if (E.value != nullptr && E.value->parent_chat_id == p_chat_id && E.value->status == "running") {
			running++;
		}
	}
	while (running < 4) {
		const Dictionary state = _team_state_for_chat(p_chat_id);
		const Array tasks = state.get("tasks", Array());
		String next_id;
		for (int i = 0; i < tasks.size(); i++) {
			if (tasks[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary task = tasks[i];
			if (String(task.get("status", "")) == "queued") {
				next_id = String(task.get("id", ""));
				break;
			}
		}
		if (next_id.is_empty()) {
			team_dispatch_pending.erase(p_chat_id);
			break;
		}
		const Dictionary result = _start_queued_team_task(p_chat_id, next_id);
		if (bool(result.get("ok", false))) {
			started.push_back(result);
			running++;
			continue;
		}
		if (bool(result.get("queued", false))) {
			break;
		}
	}
	if (_team_queue_for_chat(p_chat_id).is_empty()) {
		team_dispatch_pending.erase(p_chat_id);
	}
	return started;
}

void AgentHost::_dispatch_team_queues() {
	if (team_dispatch_pending.is_empty()) {
		return;
	}
	Vector<String> chats;
	for (const String &chat_id : team_dispatch_pending) {
		chats.push_back(chat_id);
	}
	for (int i = 0; i < chats.size(); i++) {
		_dispatch_team_queue(chats[i]);
	}
}

int AgentHost::_cancel_queued_team_tasks(const String &p_chat_id, const String &p_reason, const String &p_task_id) {
	Dictionary state = _team_state_for_chat(p_chat_id);
	Array tasks = state.get("tasks", Array());
	int cancelled = 0;
	bool changed = false;
	for (int i = 0; i < tasks.size(); i++) {
		if (tasks[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		Dictionary task = tasks[i];
		if (String(task.get("status", "")) != "queued") {
			continue;
		}
		if (!p_task_id.is_empty() && String(task.get("id", "")) != p_task_id) {
			continue;
		}
		task["status"] = "cancelled";
		task["error"] = p_reason.is_empty() ? TTR("Queued task cancelled") : p_reason;
		task["ended_ms"] = int64_t(_wall_ms());
		tasks[i] = task;
		cancelled++;
		changed = true;
	}
	if (changed) {
		state["tasks"] = tasks;
		chat_store.set_team_state(p_chat_id, state);
	}
	if (_team_queue_for_chat(p_chat_id).is_empty()) {
		team_dispatch_pending.erase(p_chat_id);
	}
	return cancelled;
}

void AgentHost::_record_team_task_started(const String &p_chat_id, const Dictionary &p_child) {
	const String child_id = String(p_child.get("child_id", ""));
	if (child_id.is_empty()) {
		return;
	}
	Dictionary state = _team_state_for_chat(p_chat_id);
	Array tasks = state.get("tasks", Array());
	Dictionary record;
	const String record_id = child_id + "-" + itos(int64_t(_wall_ms()));
	record["id"] = record_id;
	record["child_id"] = child_id;
	record["role"] = String(p_child.get("role", ""));
	record["role_label"] = String(p_child.get("label", ""));
	record["task"] = String(p_child.get("task", ""));
	record["display_task"] = String(p_child.get("display_task", record["task"]));
	record["status"] = "running";
	record["steps"] = 0;
	record["max_steps"] = int(p_child.get("max_steps", 0));
	record["tool_calls"] = 0;
	record["recent_tools"] = Array();
	record["created_ms"] = int64_t(_wall_ms());
	record["queued_ms"] = 0;
	record["attempts"] = 1;
	record["resume_count"] = 0;
	record["timeout_ms"] = int64_t(p_child.get("timeout_ms", 60000));
	record["session_id"] = String(p_child.get("session_id", ""));
	record["write_tools"] = p_child.get("write_tools", Array());
	record["write_paths"] = p_child.get("write_paths", Array());
	record["started_ms"] = int64_t(_wall_ms());
	record["ended_ms"] = 0;
	record["elapsed_ms"] = 0;
	record["write"] = bool(p_child.get("write_enabled", false));
	tasks.push_back(record);
	state["tasks"] = tasks;
	chat_store.set_team_state(p_chat_id, state);
}

void AgentHost::_record_team_task_finished(const Subagent *p_sub) {
	if (p_sub == nullptr || p_sub->parent_chat_id.is_empty() || p_sub->status == "running") {
		return;
	}
	Dictionary state = _team_state_for_chat(p_sub->parent_chat_id);
	Array tasks = state.get("tasks", Array());
	bool changed = false;
	for (int i = tasks.size() - 1; i >= 0; i--) {
		if (tasks[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		Dictionary task = tasks[i];
		if (String(task.get("child_id", "")) != p_sub->id || String(task.get("status", "")) != "running") {
			continue;
		}
		task["status"] = p_sub->status;
		task["error"] = p_sub->error;
		task["steps"] = p_sub->last_steps;
		task["tool_calls"] = p_sub->last_tool_calls;
		task["ended_ms"] = int64_t(_wall_ms());
		task["elapsed_ms"] = int64_t(p_sub->ended_ms > p_sub->started_ms ? p_sub->ended_ms - p_sub->started_ms : 0);
		if (p_sub->agent != nullptr) {
			const Dictionary agent_state = p_sub->agent->state();
			task["text"] = String(agent_state.get("assistant_text", ""));
			task["steps"] = int(agent_state.get("step_count", task.get("steps", 0)));
			task["tool_calls"] = int(agent_state.get("tool_call_count", task.get("tool_calls", 0)));
			task["recent_tools"] = agent_state.get("recent_tool_calls", Array());
		}
		tasks[i] = task;
		changed = true;
		break;
	}
	if (!changed) {
		return;
	}
	state["tasks"] = tasks;
	chat_store.set_team_state(p_sub->parent_chat_id, state);
}

void AgentHost::_restore_team_history() {
	const Array chats = chat_store.list_chats();
	for (int i = 0; i < chats.size(); i++) {
		if (chats[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const String chat_id = String(Dictionary(chats[i]).get("id", ""));
		if (chat_id.is_empty()) {
			continue;
		}
		Dictionary state = chat_store.team_state_of(chat_id);
		const bool auto_resume = bool(state.get("auto_resume", true));
		Array tasks = state.get("tasks", Array());
		bool changed = false;
		bool has_queue = false;
		for (int t = 0; t < tasks.size(); t++) {
			if (tasks[t].get_type() != Variant::DICTIONARY) {
				continue;
			}
			Dictionary task = tasks[t];
			const String status = String(task.get("status", ""));
			if (status == "queued") {
				has_queue = true;
				continue;
			}
			if (status != "running" && status != "starting" && status != "waiting_approval") {
				continue;
			}
			const int resume_count = int(task.get("resume_count", 0));
			const bool can_resume = auto_resume && resume_count < 1 &&
					!String(task.get("role", "")).strip_edges().is_empty() &&
					!String(task.get("task", "")).strip_edges().is_empty();
			if (can_resume) {
				task["previous_child_id"] = String(task.get("child_id", ""));
				task["child_id"] = String();
				task["status"] = "queued";
				task["resume_count"] = resume_count + 1;
				task["queued_ms"] = int64_t(_wall_ms());
				task["started_ms"] = 0;
				task["ended_ms"] = 0;
				task["elapsed_ms"] = 0;
				task["error"] = TTR("The editor restarted; the task was automatically requeued (attempt 1).");
				has_queue = true;
			} else {
				task["status"] = "interrupted";
				task["error"] = auto_resume
						? TTR("The editor restarted and the task reached the auto-resume limit; the lead can dispatch it again.")
						: TTR("The editor restarted and the task was interrupted; auto-resume is off.");
				task["ended_ms"] = int64_t(_wall_ms());
			}
			tasks[t] = task;
			changed = true;
		}
		if (changed) {
			state["tasks"] = tasks;
			chat_store.set_team_state(chat_id, state);
		}
		if (has_queue && auto_resume) {
			_schedule_team_dispatch(chat_id);
		}
	}
}

void AgentHost::_poll_subagents() {
	for (const KeyValue<String, Subagent *> &E : subagents) {
		_poll_one_subagent(E.value);
	}
}

// G296: the body of one child's frame. `_poll_subagents` walks the whole map on
// a frame; `llm_subagent_wait_for` must pump exactly one child from inside a
// tool call, because iterating the map there would let a child that spawns or
// cancels during its own poll invalidate the iterator.
void AgentHost::_poll_one_subagent(Subagent *sub) {
	if (sub == nullptr || sub->agent == nullptr) {
		return;
	}
	const uint64_t now_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
	if (sub->status == "paused") {
		// A paused child keeps its transcript and usage ledger, but it does
		// not poll, start another request, or age into a timeout.
		_absorb_subagent_usage(sub);
		return;
	}
	if (sub->status != "running" && sub->status != "pausing") {
		// A cancelled child may still receive the in-flight response; keep
		// draining its ledger even after the state machine stopped.
		_absorb_subagent_usage(sub);
		return;
	}
	sub->agent->poll();
	_absorb_subagent_usage(sub);
	if (sub->agent->is_paused()) {
		if (sub->status != "paused") {
			sub->status = "paused";
			sub->paused_at_ms = now_ms;
			subagent_revision++;
		}
		return;
	}
	// Progress is read through cheap getters: this runs every frame for every
	// running child, and LlmAgent::state() builds a 100+ key dictionary.
	const int steps = sub->agent->steps_used();
	const int tool_calls = sub->agent->tool_calls_used();
	if (steps != sub->last_steps || tool_calls != sub->last_tool_calls) {
		sub->last_steps = steps;
		sub->last_tool_calls = tool_calls;
		subagent_revision++;
	}
	const String phase = sub->agent->phase_name();
	if (phase == "done") {
		sub->status = "done";
		sub->error = String();
		// G331: `done` covers two very different endings. A child that used up its
		// steps still reaches this phase with a wrap-up paragraph, which used to be
		// indistinguishable from a finished task.
		const String child_status = sub->agent->run_status();
		if (OS::get_singleton() != nullptr && OS::get_singleton()->has_environment("AGENT_DEBUG_STEPS")) {
			print_line(vformat("AGENT_CHILD_DONE child=%s status=%s steps=%d max=%d", sub->id, child_status, steps, sub->max_steps));
		}
		sub->budget_exhausted = child_status == "max_steps" || child_status == "done:summary";
		sub->ended_ms = now_ms;
		subagent_revision++;
		_record_team_task_finished(sub);
	} else if (phase == "failed") {
		sub->status = "failed";
		const String child_error = sub->agent->error_text();
		sub->error = child_error.is_empty() ? String("subagent failed") : child_error;
		sub->ended_ms = now_ms;
		subagent_revision++;
		_record_team_task_finished(sub);
	} else if (now_ms >= sub->started_ms + sub->timeout_ms) {
		sub->agent->cancel();
		sub->status = "timeout";
		sub->error = "subagent exceeded " + itos(int64_t(sub->timeout_ms)) + " ms";
		sub->ended_ms = now_ms;
		subagent_revision++;
		_record_team_task_finished(sub);
	}
}

Dictionary AgentHost::llm_subagent_spawn(const String &p_chat_id, const String &p_session_id, const String &p_task, const Array &p_roles, int p_max_steps, int64_t p_timeout_ms, bool p_team_mode, bool p_write_enabled, const Array &p_write_tools, const Array &p_write_paths, const String &p_display_task) {
	const String parent_chat = p_chat_id.is_empty() ? chat_active_id() : p_chat_id;
	Subagent *parent_sub = _find_subagent(parent_chat);
	// A child chat id is synthetic and never appears in ChatStore. Resolve the
	// real chat through the tree so a grandchild can still be accounted and
	// cancelled with the root conversation.
	const String root_chat = parent_sub != nullptr ? parent_sub->root_chat_id : parent_chat;
	const int child_depth = parent_sub != nullptr ? parent_sub->depth + 1 : 1;
	const bool full_access = is_full_access();
	if (parent_chat.is_empty() || root_chat.is_empty() || !_chat_exists(root_chat)) {
		return ToolResult::failure(err::PRECONDITION_FAILED, "parent chat was not found").to_dictionary();
	}
	if (child_depth > SUBAGENT_MAX_DEPTH) {
		Dictionary data;
		data["parent_chat_id"] = parent_chat;
		data["depth"] = child_depth;
		data["max_depth"] = SUBAGENT_MAX_DEPTH;
		data["fix"] = "let the existing child finish and ask the root conversation to spawn a sibling";
		return ToolResult::failure(err::POLICY_DENIED, "subagent depth limit reached", data).to_dictionary();
	}
	if (p_task.strip_edges().is_empty()) {
		return ToolResult::failure(err::INVALID_PARAMS, "subagent task is empty").to_dictionary();
	}
	if (p_task.length() > 8192) {
		return ToolResult::failure(err::INVALID_PARAMS, "subagent task is longer than 8192 characters").to_dictionary();
	}
	if (p_max_steps < 1 || p_max_steps > 32) {
		return ToolResult::failure(err::INVALID_PARAMS, "max_steps must be between 1 and 32").to_dictionary();
	}
	// A write grant paired with a tiny step budget cannot succeed: the member
	// spends its first step orienting, then needs one call per file plus a
	// read-back. A real team run asked for 4 steps and the member was cancelled
	// with nothing on disk, which read like a tooling failure. A writing member
	// gets a floor instead, and the reply says the value changed.
	const bool steps_raised = p_write_enabled && p_max_steps < kMinWriteChildSteps;
	const int requested_steps = p_max_steps;
	if (steps_raised) {
		p_max_steps = kMinWriteChildSteps;
	}
	if (p_timeout_ms < 5000 || p_timeout_ms > 600000) {
		return ToolResult::failure(err::INVALID_PARAMS, "timeout_ms must be between 5000 and 600000").to_dictionary();
	}
	int running = 0;
	for (const KeyValue<String, Subagent *> &E : subagents) {
		if (E.value != nullptr && E.value->parent_chat_id == parent_chat && E.value->status == "running") {
			running++;
		}
	}
	if (running >= 4) {
		return ToolResult::failure(err::BUSY, "at most 4 subagents may run for one parent chat").to_dictionary();
	}
	if (subagents.size() >= 32) {
		return ToolResult::failure(err::BUSY, "the host subagent limit is 32; cancel or wait for old children").to_dictionary();
	}

	const Array parent_roles = chat_team_roles(parent_chat);
	const bool team_lead = p_team_mode && parent_roles.has("orchestrator");
	Array child_roles;
	if (!full_access && team_policy.is_loaded()) {
		if (!team_policy.allows(parent_roles, "agent.spawn")) {
			Dictionary data;
			data["parent_chat_id"] = parent_chat;
			data["roles"] = parent_roles;
			return ToolResult::failure(err::POLICY_DENIED, "parent role set cannot spawn subagents", data).to_dictionary();
		}
		if (p_roles.is_empty()) {
			child_roles = parent_roles.duplicate();
		} else {
			for (int i = 0; i < p_roles.size(); i++) {
				if (p_roles[i].get_type() != Variant::STRING) {
					continue;
				}
				const String role = String(p_roles[i]).strip_edges();
				if (role.is_empty() || !team_policy.has_role(role)) {
					Dictionary data;
					data["role"] = role;
					data["available"] = team_policy.describe().get("roles", Array());
					return ToolResult::failure(err::INVALID_PARAMS, "unknown subagent role", data).to_dictionary();
				}
				if (!parent_roles.has(role)) {
					// A team lead may call members that are not selected as its
					// own session roles, but it can never spawn another lead or
					// the unrestricted admin role.
					if (!team_lead || role == "orchestrator" || role == "admin") {
						Dictionary data;
						data["role"] = role;
						data["parent_roles"] = parent_roles;
						data["team_lead"] = team_lead;
						return ToolResult::failure(err::POLICY_DENIED, "subagent roles must be a subset of the parent chat roles", data).to_dictionary();
					}
				}
				if (!child_roles.has(role)) {
					child_roles.push_back(role);
				}
			}
		}
		if (child_roles.is_empty()) {
			Dictionary data;
			data["parent_chat_id"] = parent_chat;
			data["parent_roles"] = parent_roles;
			return ToolResult::failure(err::POLICY_DENIED, "parent has no usable role for a subagent", data).to_dictionary();
		}
	} else if (full_access && !p_roles.is_empty()) {
		for (int i = 0; i < p_roles.size(); i++) {
			if (p_roles[i].get_type() == Variant::STRING) {
				const String role = String(p_roles[i]).strip_edges();
				if (!role.is_empty()) {
					child_roles.push_back(role);
				}
			}
		}
	} else if (!p_roles.is_empty()) {
		// No policy means no restriction, but do not pretend the requested
		// roles were validated. Keep the child unrestricted as well.
		child_roles.clear();
	}

	Array normalized_write_tools;
	Array normalized_write_paths;
	if (p_write_enabled) {
		if (!team_lead && !full_access) {
			Dictionary data;
			data["parent_roles"] = parent_roles;
			data["team_mode"] = p_team_mode;
			data["fix"] = "only an orchestrator-led team may grant child writes";
			return ToolResult::failure(err::POLICY_DENIED, "write-enabled children require an orchestrator team lead", data).to_dictionary();
		}
		for (int i = 0; i < p_write_tools.size(); i++) {
			if (p_write_tools[i].get_type() != Variant::STRING) {
				return ToolResult::failure(err::INVALID_PARAMS, "write_tools must contain tool names").to_dictionary();
			}
			const String tool_name = String(p_write_tools[i]).strip_edges();
			const ToolDef *write_def = registry.find(StringName(tool_name));
			if (tool_name.is_empty() || write_def == nullptr) {
				Dictionary data;
				data["tool"] = tool_name;
				return ToolResult::failure(err::INVALID_PARAMS, "unknown write tool in child scope", data).to_dictionary();
			}
			if (tool_name.begins_with("agent.") || !_is_write_tool(*write_def)) {
				Dictionary data;
				data["tool"] = tool_name;
				data["fix"] = "write_tools may only contain workspace/scene/resource/git/editor write tools";
				return ToolResult::failure(err::POLICY_DENIED, "child scope only accepts write tools", data).to_dictionary();
			}
			if (!full_access && team_policy.is_loaded() && !team_policy.allows(child_roles, tool_name)) {
				Dictionary data;
				data["tool"] = tool_name;
				data["roles"] = child_roles;
				return ToolResult::failure(err::POLICY_DENIED, "child role policy does not allow this write tool", data).to_dictionary();
			}
			normalized_write_tools.push_back(tool_name);
		}
		for (int i = 0; i < p_write_paths.size(); i++) {
			if (p_write_paths[i].get_type() != Variant::STRING) {
				return ToolResult::failure(err::INVALID_PARAMS, "write_paths must contain res:// or user:// prefixes").to_dictionary();
			}
			const String path = String(p_write_paths[i]).strip_edges().replace("\\", "/");
			if (!path.begins_with("res://") && !path.begins_with("user://")) {
				Dictionary data;
				data["path"] = path;
				return ToolResult::failure(err::INVALID_PARAMS, "write_paths must start with res:// or user://", data).to_dictionary();
			}
			if (path.contains("..")) {
				Dictionary data;
				data["path"] = path;
				return ToolResult::failure(err::INVALID_PARAMS, "write_paths cannot contain '..'", data).to_dictionary();
			}
			normalized_write_paths.push_back(path);
		}
	}

	AgentSession *session = _find_session(p_session_id.is_empty() ? default_session_id : p_session_id);
	if (session == nullptr) {
		return ToolResult::failure(err::NOT_FOUND, "parent session was not found").to_dictionary();
	}
	if (!llm_config_cache.is_empty() && !bool(Dictionary(llm_config_cache).get("enabled", true))) {
		return ToolResult::failure(err::UNSUPPORTED, "LLM loop is disabled").to_dictionary();
	}

	const String child_id = "sub-" + itos(int64_t(++subagent_counter));
	LlmAgent *child = memnew(LlmAgent(this, &llm_cache));
	Dictionary child_config = llm_config_cache.duplicate(true);
	child_config["max_steps"] = p_max_steps;
	LlmAgent *parent_agent = parent_sub != nullptr ? parent_sub->agent : nullptr;
	if (parent_agent == nullptr) {
		LlmAgent **parent_slot = llm_agents.getptr(parent_chat);
		parent_agent = parent_slot != nullptr ? *parent_slot : nullptr;
	}
	Dictionary parent_budget;
	if (parent_agent != nullptr) {
		parent_budget = parent_agent->remaining_budget();
		const int session_tokens_left = int(parent_budget.get("session_tokens_remaining", -1));
		const double session_cost_left = double(parent_budget.get("session_cost_remaining_usd", -1.0));
		if (session_tokens_left == 0 || session_cost_left == 0.0) {
			Dictionary data;
			data["parent_chat_id"] = parent_chat;
			data["budget"] = parent_budget;
			data["reason"] = "budget_exhausted";
			memdelete(child);
			return ToolResult::failure(err::PRECONDITION_FAILED, "parent session budget is exhausted", data).to_dictionary();
		}
		if (session_tokens_left > 0) {
			const int configured = int(child_config.get("max_session_tokens", 0));
			child_config["max_session_tokens"] = configured > 0 ? MIN(configured, session_tokens_left) : session_tokens_left;
		}
		if (session_cost_left > 0.0) {
			const double configured = double(child_config.get("max_session_cost_usd", 0.0));
			child_config["max_session_cost_usd"] = configured > 0.0
					? MIN(configured, session_cost_left)
					: session_cost_left;
		}
	}
	child->configure(child_config);
	const bool child_can_spawn = child_roles.has("orchestrator") && child_depth < SUBAGENT_MAX_DEPTH;
	child->prepare_subagent(child_id, p_write_enabled, normalized_write_tools, normalized_write_paths, child_depth, child_can_spawn);
	// Register the child role before the first request: LlmAgent::_build_tools()
	// resolves the synthetic chat id through subagent_roles, and the initial SSE
	// request must already carry the requested child role, not the default role.
	subagent_roles[child_id] = child_roles.duplicate();
	Dictionary started = child->ask(p_task, session->id, true);
	if (!bool(started.get("ok", false))) {
		const String code = String(started.get("code", "subagent_start_failed"));
		const String message = String(started.get("message", "could not start subagent"));
		subagent_roles.erase(child_id);
		child->cancel();
		memdelete(child);
		return ToolResult::failure(code, message).to_dictionary();
	}

	Subagent *sub = memnew(Subagent);
	sub->id = child_id;
	sub->parent_chat_id = parent_chat;
	sub->parent_child_id = parent_sub != nullptr ? parent_sub->id : String();
	sub->root_chat_id = root_chat;
	sub->depth = child_depth;
	sub->session_id = session->id;
	sub->prompt = p_task;
	sub->display_task = p_display_task.is_empty() ? p_task : p_display_task;
	sub->roles = child_roles.duplicate();
	sub->agent = child;
	sub->status = "running";
	sub->started_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
	sub->timeout_ms = uint64_t(p_timeout_ms);
	sub->max_steps = p_max_steps;
	sub->write_enabled = p_write_enabled;
	sub->write_tools = normalized_write_tools.duplicate();
	sub->write_paths = normalized_write_paths.duplicate();
	subagents[child_id] = sub;
	subagent_revision++;
	_refresh_dock();

	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["child_id"] = child_id;
	out["parent_chat_id"] = parent_chat;
	out["parent_child_id"] = sub->parent_child_id;
	out["root_chat_id"] = root_chat;
	out["depth"] = child_depth;
	out["session_id"] = session->id;
	out["roles"] = child_roles;
	out["read_only"] = !p_write_enabled;
	out["write_enabled"] = p_write_enabled;
	if (p_write_enabled) {
		out["write_tools"] = normalized_write_tools;
		out["write_paths"] = normalized_write_paths;
	} else {
		// g296: the lead handed an implementation task to a read-only member, the
		// member inspected the files and reported "done", and nothing was ever
		// written. Put the reminder where the lead actually reads it - the spawn
		// result - instead of trusting the brief alone.
		out["write_hint"] = agent_prompt("这个成员是只读的：如果任务的完成标准需要改文件、跑构建或跑验收命令，只读勘察不算完成，需要用 write=true 加 write_tools 重新派这个任务。",
				"This member is read-only: if the task's definition of done needs file edits, a build, or an acceptance command, inspection alone does not complete it. Dispatch the task again with write=true plus write_tools.");
	}
	out["team_member"] = team_lead;
	out["max_steps"] = p_max_steps;
	if (steps_raised) {
		out["max_steps_raised"] = true;
		out["max_steps_note"] = vformat("asked for %d steps with a write grant; raised to %d because a writing member needs one call per file plus a read-back",
				requested_steps, kMinWriteChildSteps);
	}
	out["timeout_ms"] = p_timeout_ms;
	out["can_spawn"] = child_can_spawn;
	if (!parent_budget.is_empty()) {
		out["budget"] = parent_budget.duplicate();
	}
	out["status"] = "running";
	out["display_task"] = sub->display_task;
	out["message"] = p_write_enabled
			? String("subagent started; call agent.wait with this child_id until done is true")
			: String("subagent started read-only; call agent.wait with this child_id until done is true") +
					agent_prompt("；如果这个任务的完成标准需要写文件，只读结果不算完成，要用 write=true 重派。",
							"; if the definition of done needs file edits, a read-only result is not completion - dispatch again with write=true.");
	return out;
}

Dictionary AgentHost::llm_subagent_wait(const String &p_chat_id, const String &p_child_id) const {
	const String parent_chat = p_chat_id.is_empty() ? chat_active_id() : p_chat_id;
	Subagent *sub = _find_subagent(p_child_id);
	if (!_subagent_owned_by_chat(parent_chat, sub)) {
		return ToolResult::failure(err::NOT_FOUND, "subagent was not found for this parent chat").to_dictionary();
	}
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["child_id"] = sub->id;
	out["parent_chat_id"] = sub->parent_chat_id;
	out["parent_child_id"] = sub->parent_child_id;
	out["root_chat_id"] = sub->root_chat_id;
	out["depth"] = sub->depth;
	out["status"] = sub->status;
	out["done"] = sub->status != "running" && sub->status != "pausing" && sub->status != "paused";
	out["paused"] = sub->status == "paused";
	out["read_only"] = !sub->write_enabled;
	out["write_enabled"] = sub->write_enabled;
	out["can_spawn"] = subagent_can_spawn(sub->id);
	if (sub->write_enabled) {
		out["write_tools"] = sub->write_tools;
		out["write_paths"] = sub->write_paths;
		out["writes_approved"] = sub->writes_approved;
		out["writes_rejected"] = sub->writes_rejected;
	}
	out["roles"] = sub->roles;
	out["max_steps"] = sub->max_steps;
	out["task"] = sub->prompt;
	out["display_task"] = sub->display_task;
	const uint64_t now_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
	out["elapsed_ms"] = int64_t((sub->ended_ms != 0 ? sub->ended_ms : now_ms) - sub->started_ms);
	if (!sub->error.is_empty()) {
		out["error"] = sub->error;
	}
	if (sub->budget_exhausted) {
		out["budget_exhausted"] = true;
		out["budget_note"] = vformat(TTR("This member used up its %d-step budget and only wrote a wrap-up: nothing it reports may be treated as a finished task. Give the work more steps or cut it into smaller tasks."), sub->max_steps);
	}
	if (!sub->write_enabled) {
		// g296: "the write tools do not exist" coming from a read-only member is a
		// statement about its grant, not about the tool surface. Repeat that where
		// the lead reads the result, not only when it dispatches.
		out["scope_note"] = _readonly_scope_note();
	}
	if (sub->agent != nullptr) {
		const Dictionary state = sub->agent->state();
		out["text"] = state.get("assistant_text", "");
		out["steps"] = state.get("step_count", 0);
		out["tool_call_count"] = state.get("tool_call_count", 0);
		out["phase"] = state.get("phase", "");
		const Dictionary pending = state.get("pending_approval", Dictionary());
		if (!pending.is_empty() && bool(pending.get("parent_approval", false))) {
			out["pending_write"] = pending.duplicate(true);
			out["awaiting_approval"] = true;
			out["message"] = vformat(TTR("The member is waiting at the approval gate: %s. Approve with agent.team action=approve child_id=%s (or reject with approve=false) before it continues."),
					String(pending.get("tool", "")), sub->id);
		} else if (sub->status == "running" || sub->status == "pausing") {
			out["message"] = TTR("The member is still running; wait again (pass timeout_ms to block for up to 60 seconds) instead of spinning.");
		}
		if (!sub->error.is_empty()) {
			out["error"] = sub->error;
		} else if (String(state.get("last_error", "")).length() > 0) {
			out["error"] = state.get("last_error", "");
		}
	}
	return out;
}

Dictionary AgentHost::llm_subagent_wait_for(const String &p_chat_id, const String &p_child_id, int p_timeout_ms) {
	const String parent_chat = p_chat_id.is_empty() ? chat_active_id() : p_chat_id;
	Subagent *first = _find_subagent(p_child_id);
	if (!_subagent_owned_by_chat(parent_chat, first) || first == nullptr) {
		return llm_subagent_wait(parent_chat, p_child_id);
	}
	// G296: a 10 s ceiling forced a lead to call agent.wait a dozen times to
	// cover one member's two-minute task. Waiting is free (see
	// LlmAgent::_finish_tool_round), but each call still costs a request, so the
	// window now covers a realistic member run.
	int budget = CLAMP(p_timeout_ms, 0, 60000);
	DisplayServer *ds = DisplayServer::get_singleton();
	const bool headless = ds == nullptr || ds->get_name() == "headless";
	if (!headless) {
		// A tool call runs on the main thread; a long stall would freeze the
		// editor window. Headless runs (CI, tests) may wait the full window.
		budget = MIN(budget, 5000);
	}
	const uint64_t deadline = (OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0) + uint64_t(budget);
	while (true) {
		const Dictionary snapshot = llm_subagent_wait(parent_chat, p_child_id);
		Subagent *sub = _find_subagent(p_child_id);
		if (!_subagent_owned_by_chat(parent_chat, sub) || sub == nullptr) {
			return snapshot;
		}
		const bool done = bool(snapshot.get("done", false));
		const Dictionary pending = snapshot.get("pending_write", Dictionary());
		if (done || !pending.is_empty() || budget <= 0) {
			return snapshot;
		}
		const uint64_t now = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
		if (now >= deadline) {
			return snapshot;
		}
		_poll_one_subagent(sub);
		if (OS::get_singleton() != nullptr) {
			OS::get_singleton()->delay_usec(20000);
		}
	}
}

Dictionary AgentHost::llm_subagent_cancel(const String &p_chat_id, const String &p_child_id, const String &p_reason) {
	const String parent_chat = p_chat_id.is_empty() ? chat_active_id() : p_chat_id;
	Subagent *sub = _find_subagent(p_child_id);
	if (!_subagent_owned_by_chat(parent_chat, sub)) {
		return ToolResult::failure(err::NOT_FOUND, "subagent was not found for this parent chat").to_dictionary();
	}
	if (sub->status == "running" || sub->status == "pausing" || sub->status == "paused") {
		_cancel_subagents_for_chat(sub->id, p_reason.is_empty() ? "parent subagent cancelled" : p_reason);
		_finish_cancelled_subagent(sub, p_reason);
	}
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["child_id"] = sub->id;
	out["status"] = sub->status;
	out["done"] = true;
	out["error"] = sub->error;
	return out;
}

Dictionary AgentHost::llm_subagent_pause(const String &p_chat_id, const String &p_child_id) {
	const String parent_chat = p_chat_id.is_empty() ? chat_active_id() : p_chat_id;
	Subagent *sub = _find_subagent(p_child_id);
	if (!_subagent_owned_by_chat(parent_chat, sub)) {
		return ToolResult::failure(err::NOT_FOUND, "subagent was not found for this parent chat").to_dictionary();
	}
	if (sub->status == "paused" || sub->status == "pausing") {
		Dictionary out;
		out["ok"] = true;
		out["code"] = err::OK;
		out["child_id"] = sub->id;
		out["status"] = sub->status;
		return out;
	}
	if (sub->status != "running" || sub->agent == nullptr) {
		Dictionary data;
		data["status"] = sub->status;
		return ToolResult::failure(err::PRECONDITION_FAILED, "subagent is not running", data).to_dictionary();
	}
	const Dictionary result = sub->agent->pause();
	if (!bool(result.get("ok", false))) {
		return result;
	}
	sub->status = "pausing";
	subagent_revision++;
	Dictionary out = result.duplicate(true);
	out["child_id"] = sub->id;
	out["status"] = sub->status;
	return out;
}

Dictionary AgentHost::llm_subagent_resume(const String &p_chat_id, const String &p_child_id) {
	const String parent_chat = p_chat_id.is_empty() ? chat_active_id() : p_chat_id;
	Subagent *sub = _find_subagent(p_child_id);
	if (!_subagent_owned_by_chat(parent_chat, sub)) {
		return ToolResult::failure(err::NOT_FOUND, "subagent was not found for this parent chat").to_dictionary();
	}
	if (sub->status != "paused" || sub->agent == nullptr) {
		Dictionary data;
		data["status"] = sub->status;
		return ToolResult::failure(err::PRECONDITION_FAILED, "subagent is not paused", data).to_dictionary();
	}
	const Dictionary result = sub->agent->resume();
	if (!bool(result.get("ok", false))) {
		return result;
	}
	const uint64_t now_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
	if (sub->paused_at_ms != 0 && now_ms > sub->paused_at_ms) {
		// Paused time is not a timeout failure. Shift the deadline window so a
		// team lead can hold a task for longer than its original timeout.
		sub->started_ms += now_ms - sub->paused_at_ms;
	}
	sub->paused_at_ms = 0;
	sub->status = "running";
	subagent_revision++;
	Dictionary out = result.duplicate(true);
	out["child_id"] = sub->id;
	out["status"] = sub->status;
	return out;
}

Array AgentHost::llm_subagents(const String &p_chat_id) const {
	const String parent_chat = p_chat_id.is_empty() ? chat_active_id() : p_chat_id;
	Array out;
	for (const KeyValue<String, Subagent *> &E : subagents) {
		Subagent *sub = E.value;
		if (!_subagent_owned_by_chat(parent_chat, sub)) {
			continue;
		}
		Dictionary item;
		item["child_id"] = sub->id;
		item["parent_chat_id"] = sub->parent_chat_id;
		item["parent_child_id"] = sub->parent_child_id;
		item["root_chat_id"] = sub->root_chat_id;
		item["depth"] = sub->depth;
		item["status"] = sub->status;
		item["paused"] = sub->status == "paused";
		item["roles"] = sub->roles;
		item["max_steps"] = sub->max_steps;
		item["timeout_ms"] = int64_t(sub->timeout_ms);
		item["read_only"] = !sub->write_enabled;
		item["write_enabled"] = sub->write_enabled;
		item["can_spawn"] = subagent_can_spawn(sub->id);
		if (sub->write_enabled) {
			item["write_tools"] = sub->write_tools;
			item["write_paths"] = sub->write_paths;
			item["writes_approved"] = sub->writes_approved;
			item["writes_rejected"] = sub->writes_rejected;
			item["last_approval_actor"] = sub->last_approval_actor;
		}
		item["task"] = sub->prompt;
		item["display_task"] = sub->display_task;
		const uint64_t now_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
		item["elapsed_ms"] = int64_t((sub->ended_ms != 0 ? sub->ended_ms : now_ms) - sub->started_ms);
		if (sub->agent != nullptr) {
			const Dictionary state = sub->agent->state();
			item["steps"] = state.get("step_count", 0);
			item["tool_call_count"] = state.get("tool_call_count", 0);
			item["tool_schema_count"] = state.get("tool_schema_count", 0);
			item["recent_tools"] = state.get("recent_tool_calls", Array());
			item["text"] = state.get("assistant_text", "");
			// Full presentation cards for the subagent thread view: the thread
			// should read like a normal chat (task, tool calls, replies), not
			// only a dispatch + final summary pair.
			item["cards"] = sub->agent->cards();
			item["session_prompt_tokens"] = state.get("session_prompt_tokens", 0);
			item["session_completion_tokens"] = state.get("session_completion_tokens", 0);
			item["session_cost_usd"] = state.get("session_cost_usd", 0.0);
			const Dictionary pending = state.get("pending_approval", Dictionary());
			if (!pending.is_empty() && bool(pending.get("parent_approval", false))) {
				item["pending_write"] = pending.duplicate(true);
			}
		}
		if (!sub->error.is_empty()) {
			item["error"] = sub->error;
		}
		if (sub->budget_exhausted) {
			item["budget_exhausted"] = true;
		}
		if (!sub->write_enabled) {
			item["scope_note"] = _readonly_scope_note();
		}
		out.push_back(item);
	}
	return out;
}

Array AgentHost::subagent_write_tools(const String &p_child_id) const {
	Subagent *sub = _find_subagent(p_child_id);
	return sub == nullptr ? Array() : sub->write_tools.duplicate();
}

Array AgentHost::subagent_write_paths(const String &p_child_id) const {
	Subagent *sub = _find_subagent(p_child_id);
	return sub == nullptr ? Array() : sub->write_paths.duplicate();
}

Dictionary AgentHost::llm_team_roster(const String &p_chat_id) const {
	const String parent_chat = p_chat_id.is_empty() ? chat_active_id() : p_chat_id;
	if (!team_policy.is_loaded()) {
		Dictionary data;
		data["fix"] = "create .agent/team_policy.json at the project root";
		// G294: "unsupported" with no route out made a real model retry team
		// queries and then spend a whole 16k-token budget thinking about it.
		// Say plainly that single-agent mode is fine.
		data["hint"] = TTR("This project has no team policy; single-agent mode does not need role selection. Call the concrete tools directly and do not retry agent.team.");
		return ToolResult::failure(err::UNSUPPORTED, "no team policy is configured for this project", data).to_dictionary();
	}
	if (!team_policy.is_valid()) {
		Dictionary data;
		data["error"] = team_policy.get_error();
		data["path"] = team_policy.get_path();
		return ToolResult::failure(err::PRECONDITION_FAILED, "team policy is invalid", data).to_dictionary();
	}
	if (parent_chat.is_empty() || !_chat_exists(parent_chat)) {
		return ToolResult::failure(err::PRECONDITION_FAILED, "parent chat was not found").to_dictionary();
	}

	const String lead_role = team_policy.has_role("orchestrator") ? String("orchestrator") : team_policy.get_default_role();
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["preset"] = team_policy.get_preset();
	out["team_name"] = team_name_for_preset(team_policy.get_preset());
	out["policy_path"] = team_policy.get_path();
	out["lead_role"] = lead_role;
	out["lead"] = team_policy.role_summary(lead_role);

	Array members;
	const Vector<TeamPolicy::Role> &roles = team_policy.get_roles();
	for (int i = 0; i < roles.size(); i++) {
		const String role_name = roles[i].name;
		if (role_name == lead_role || role_name == "admin") {
			continue;
		}
		members.push_back(team_policy.role_summary(role_name));
	}
	out["members"] = members;
	out["member_count"] = members.size();
	out["children"] = llm_subagents(parent_chat);
	const Array history = _team_history_for_chat(parent_chat);
	const Array queue = _team_queue_for_chat(parent_chat);
	out["history"] = history;
	out["queue"] = queue;
	out["auto_resume"] = _team_auto_resume_for_chat(parent_chat);
	out["note"] = TTR("Team members are read-only subagents by default; the lead can grant write tools and paths per task, and every subagent write must be explicitly approved by the lead. Task history and the pending queue persist with the session and survive restarts; when auto-resume is on, queued tasks keep being picked up.");

	Dictionary summary;
	int running = 0;
	int paused = 0;
	int done = 0;
	int failed = 0;
	int cancelled = 0;
	int write_children = 0;
	int writes_pending = 0;
	const Array children = out["children"];
	for (int i = 0; i < children.size(); i++) {
		if (children[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary child = children[i];
		if (bool(child.get("write_enabled", false))) {
			write_children++;
		}
		if (!Dictionary(child.get("pending_write", Dictionary())).is_empty()) {
			writes_pending++;
		}
		const String status = String(child.get("status", ""));
		if (status == "running") {
			running++;
		} else if (status == "paused" || status == "pausing") {
			paused++;
		} else if (status == "done") {
			done++;
		} else if (status == "failed" || status == "timeout") {
			failed++;
		} else if (status == "cancelled") {
			cancelled++;
		}
	}
	summary["members"] = members.size();
	summary["children"] = children.size();
	summary["running"] = running;
	summary["paused"] = paused;
	summary["done"] = done;
	summary["failed"] = failed;
	summary["cancelled"] = cancelled;
	summary["queued"] = queue.size();
	summary["auto_resume"] = _team_auto_resume_for_chat(parent_chat);
	summary["write_children"] = write_children;
	summary["writes_pending"] = writes_pending;
	summary["read_only"] = write_children == 0;
	int resumed = 0;
	for (int i = 0; i < history.size(); i++) {
		if (history[i].get_type() == Variant::DICTIONARY && int(Dictionary(history[i]).get("resume_count", 0)) > 0) {
			resumed++;
		}
	}
	for (int i = 0; i < queue.size(); i++) {
		if (queue[i].get_type() == Variant::DICTIONARY && int(Dictionary(queue[i]).get("resume_count", 0)) > 0) {
			resumed++;
		}
	}
	summary["resumed"] = resumed;
	int history_done = 0;
	int history_failed = 0;
	int history_interrupted = 0;
	String last_task_status;
	String last_task_label;
	for (int i = 0; i < history.size(); i++) {
		if (history[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary task = history[i];
		if (i == 0) {
			last_task_status = String(task.get("status", ""));
			last_task_label = String(task.get("role_label", ""));
		}
		const String status = String(task.get("status", ""));
		if (status == "done") {
			history_done++;
		} else if (status == "failed" || status == "timeout") {
			history_failed++;
		} else if (status == "interrupted" || status == "cancelled") {
			history_interrupted++;
		}
	}
	summary["history_tasks"] = history.size();
	summary["history_done"] = history_done;
	summary["history_failed"] = history_failed;
	summary["history_interrupted"] = history_interrupted;
	summary["last_task_status"] = last_task_status;
	summary["last_task_label"] = last_task_label;
	out["summary"] = summary;
	out["read_only"] = write_children == 0;
	return out;
}

Dictionary AgentHost::llm_team_status(const String &p_chat_id) const {
	return llm_team_roster(p_chat_id);
}

Dictionary AgentHost::llm_team_approve(const String &p_chat_id, const String &p_child_id, bool p_approve, const String &p_reason, const String &p_actor) {
	const String parent_chat = p_chat_id.is_empty() ? chat_active_id() : p_chat_id;
	Subagent *sub = _find_subagent(p_child_id);
	if (!_subagent_owned_by_chat(parent_chat, sub)) {
		return ToolResult::failure(err::NOT_FOUND, "subagent was not found for this parent chat").to_dictionary();
	}
	const Array parent_roles = chat_team_roles(parent_chat);
	if (!parent_roles.has("orchestrator")) {
		Dictionary data;
		data["parent_roles"] = parent_roles;
		return ToolResult::failure(err::POLICY_DENIED, "only the orchestrator can approve a child write", data).to_dictionary();
	}
	const String actor = p_actor.strip_edges().is_empty() ? String("team_lead") : p_actor.strip_edges();
	if (sub->agent == nullptr || sub->status != "running") {
		Dictionary data;
		data["status"] = sub->status;
		return ToolResult::failure(err::PRECONDITION_FAILED, "subagent is not running", data).to_dictionary();
	}
	const Dictionary state = sub->agent->state();
	const Dictionary pending = state.get("pending_approval", Dictionary());
	if (pending.is_empty() || !bool(pending.get("parent_approval", false))) {
		Dictionary data;
		data["child_id"] = sub->id;
		data["phase"] = state.get("phase", "");
		data["fix"] = "wait for agent.team action=status to show pending_write";
		return ToolResult::failure(err::PRECONDITION_FAILED, "subagent has no write waiting for team-lead approval", data).to_dictionary();
	}
	Dictionary decision = sub->agent->approve(p_approve, p_reason, false, String(), actor);
	if (bool(decision.get("ok", false))) {
		if (p_approve) {
			sub->writes_approved++;
			deferred_team_writes.push_back(sub->id);
		} else {
			sub->writes_rejected++;
		}
		sub->last_approval_actor = actor;
		subagent_revision++;
	}
	Dictionary out = decision.duplicate(true);
	out["child_id"] = sub->id;
	out["parent_chat_id"] = parent_chat;
	out["tool"] = pending.get("tool", "");
	out["args"] = pending.get("args", Dictionary()).duplicate(true);
	out["actor"] = actor;
	if (!p_approve) {
		out["approved"] = false;
		out["rejected"] = true;
	}
	return out;
}

Dictionary AgentHost::llm_team_report(const String &p_chat_id) const {
	const Dictionary roster = llm_team_roster(p_chat_id);
	if (!bool(roster.get("ok", false))) {
		return roster;
	}
	const String team_name = String(roster.get("team_name", TTR("Project Team")));
	const Dictionary lead = roster.get("lead", Dictionary());
	const String lead_label = String(lead.get("label", TTR("Organizer")));
	const Array children = roster.get("children", Array());
	const Dictionary roster_summary = roster.get("summary", Dictionary());
	const Array history = roster.get("history", Array());
	const Array queue = roster.get("queue", Array());
	const bool auto_resume = bool(roster.get("auto_resume", true));

	int running = 0;
	int done = 0;
	int failed = 0;
	int cancelled = 0;
	int writes_pending = 0;
	Array members;

	for (int i = 0; i < children.size(); i++) {
		if (children[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary child = children[i];
		const Array roles = child.get("roles", Array());
		const String role = roles.is_empty() ? String() : String(roles[0]);
		const String status = String(child.get("status", ""));
		if (status == "running") {
			running++;
		} else if (status == "done") {
			done++;
		} else if (status == "failed" || status == "timeout") {
			failed++;
		} else if (status == "cancelled") {
			cancelled++;
		}
		const Dictionary pending_write = child.get("pending_write", Dictionary());
		if (!pending_write.is_empty()) {
			writes_pending++;
		}

		String task = String(child.get("task", ""));
		if (task.length() > 600) {
			task = task.substr(0, 600) + String::utf8("…");
		}
		String display_task = String(child.get("display_task", task));
		if (display_task.length() > 240) {
			display_task = display_task.substr(0, 240) + String::utf8("…");
		}
		String text = String(child.get("text", ""));
		const int text_chars = text.length();
		if (text_chars > 4000) {
			text = text.substr(0, 4000) + String::utf8("…");
		}
		const String error = String(child.get("error", ""));
		const String label = team_policy.role_label(role);

		Dictionary item;
		item["child_id"] = child.get("child_id", "");
		item["role"] = role;
		item["role_label"] = label;
		item["status"] = status;
		item["status_label"] = _team_status_label(status);
		item["steps"] = int(child.get("steps", 0));
		item["max_steps"] = int(child.get("max_steps", 0));
		item["tool_call_count"] = int(child.get("tool_call_count", 0));
		item["recent_tools"] = child.get("recent_tools", Array());
		item["elapsed_ms"] = child.get("elapsed_ms", 0);
		item["task"] = task;
		item["display_task"] = display_task;
		item["text"] = text;
		item["text_chars"] = text_chars;
		if (text_chars > 4000) {
			// The list view truncates to keep the status call cheap. Point at the
			// call that returns the report verbatim so a long hand-off is not
			// mistaken for a member that produced nothing.
			item["text_truncated"] = true;
			item["text_full_via"] = vformat("agent.wait child_id=%s", String(child.get("child_id", "")));
		}
		item["write_enabled"] = child.get("write_enabled", false);
		if (bool(child.get("write_enabled", false))) {
			item["write_tools"] = child.get("write_tools", Array());
			item["write_paths"] = child.get("write_paths", Array());
			item["writes_approved"] = child.get("writes_approved", 0);
			item["writes_rejected"] = child.get("writes_rejected", 0);
		}
		if (!pending_write.is_empty()) {
			item["pending_write"] = pending_write.duplicate(true);
		}
		if (!error.is_empty()) {
			item["error"] = error;
		}
		if (bool(child.get("budget_exhausted", false))) {
			item["budget_exhausted"] = true;
		}
		members.push_back(item);
	}

	String report = vformat(TTR("Team summary\nTeam: %s\nLead: %s\nMembers: %d | running %d | done %d | failed %d | cancelled %d | queued %d | writes pending %d\n"),
			team_name, lead_label, members.size(), running, done, failed, cancelled, queue.size(), writes_pending);
	report += auto_resume ? TTR("Auto-resume: on (idle members pick up the queue)\n") : TTR("Auto-resume: off (the queue is kept until enabled)\n");
	if (members.is_empty()) {
		report += queue.is_empty()
				? vformat(TTR("\nThe team has no members yet. Have the lead (%s) form one with agent.team action=spawn.\n"), lead_label)
				: vformat(TTR("\nThe team has no running members and %d queued task(s); the lead picks them up when auto-resume is on.\n"), queue.size());
	} else {
		for (int i = 0; i < members.size(); i++) {
			const Dictionary item = members[i];
			const int elapsed_ms = int(item.get("elapsed_ms", 0));
			const String elapsed_text = elapsed_ms >= 100 ? vformat(TTR("%.1f s"), double(elapsed_ms) / 1000.0) : TTR("<0.1 s");
			const bool write_enabled = bool(item.get("write_enabled", false));
			report += vformat(TTR("\n[%s] %s%s | %d/%d steps | %d tool calls | %s\nTask: %s\nResult and evidence: %s\n"),
					String(item.get("role_label", "")),
					write_enabled ? TTR("write access | ") : TTR("read-only | "),
					String(item.get("status_label", "")),
					int(item.get("steps", 0)), int(item.get("max_steps", 0)),
					int(item.get("tool_call_count", 0)), elapsed_text,
					String(item.get("display_task", item.get("task", ""))),
					String(item.get("text", "")).is_empty() ? TTR("(no report yet)") : String(item.get("text", "")));
			const Dictionary pending_write = item.get("pending_write", Dictionary());
			if (!pending_write.is_empty()) {
				report += vformat(TTR("Pending write: %s (call %s); it is written only after the lead runs agent.team action=approve.\n"),
						String(pending_write.get("tool", "")), String(pending_write.get("call_id", "")));
			}
			if (!String(item.get("error", "")).is_empty()) {
				report += TTR("Error: ") + String(item.get("error", "")) + "\n";
			}
			if (bool(item.get("budget_exhausted", false))) {
				report += vformat(TTR("Step budget: used all %d steps and stopped with a wrap-up, not a finished task; give it a larger budget or a smaller task.\n"),
						int(item.get("max_steps", 0)));
			}
		}
	}
	if (!queue.is_empty()) {
		report += TTR("\nPending queue (persisted across restarts):\n");
		for (int i = 0; i < queue.size() && i < 8; i++) {
			if (queue[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary item = queue[i];
			String task = String(item.get("display_task", item.get("task", ""))).strip_edges();
			if (task.length() > 180) {
				task = task.substr(0, 180) + String::utf8("…");
			}
			const int resume_count = int(item.get("resume_count", 0));
			report += vformat(TTR("- %s | queued%s | %s\n"),
					String(item.get("role_label", item.get("role", ""))),
					resume_count > 0 ? TTR(" (resumed after restart)") : String(),
					task);
		}
	}
	if (!history.is_empty()) {
		report += TTR("\nRecent team history (persisted across restarts):\n");
		for (int i = 0; i < history.size() && i < 8; i++) {
			if (history[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary item = history[i];
			String task = String(item.get("display_task", item.get("task", ""))).strip_edges();
			if (task.length() > 180) {
				task = task.substr(0, 180) + String::utf8("…");
			}
			String text = String(item.get("text", "")).strip_edges();
			if (text.length() > 320) {
				text = text.substr(0, 320) + String::utf8("…");
			}
			report += vformat(TTR("- %s | %s | %s%s\n"),
					String(item.get("role_label", item.get("role", ""))),
					_team_status_label(String(item.get("status", ""))),
					task,
					text.is_empty() ? String() : TTR("\n  Conclusion: ") + text);
		}
	}

	Dictionary summary = roster_summary.duplicate(true);
	summary["running"] = running;
	summary["done"] = done;
	summary["failed"] = failed;
	summary["cancelled"] = cancelled;
	summary["writes_pending"] = writes_pending;

	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["team_name"] = team_name;
	out["lead_role"] = roster.get("lead_role", "");
	out["lead"] = lead;
	out["members"] = members;
	out["member_count"] = members.size();
	out["summary"] = summary;
	out["report"] = report;
	out["note"] = is_full_access()
			? TTR("Full-access development mode: members can use all tools without per-call approval.")
			: TTR("This is the team member summary report; members are read-only by default, the lead approves each authorized write, and the lead owns final acceptance.");
	return out;
}

Dictionary AgentHost::llm_team_enqueue(const String &p_chat_id, const String &p_session_id, const Array &p_tasks, int p_max_steps, int64_t p_timeout_ms) {
	const String parent_chat = p_chat_id.is_empty() ? chat_active_id() : p_chat_id;
	const bool full_access = is_full_access();
	const Dictionary roster = llm_team_roster(parent_chat);
	if (!bool(roster.get("ok", false))) {
		return roster;
	}
	if (p_tasks.is_empty() || p_tasks.size() > 16) {
		return ToolResult::failure(err::INVALID_PARAMS, "team enqueue needs 1..16 tasks").to_dictionary();
	}
	Dictionary budget_failure;
	if (!_validate_subagent_budget(p_max_steps, p_timeout_ms, budget_failure)) {
		return budget_failure;
	}
	Array parent_roles;
	Dictionary role_failure;
	if (!_validate_team_lead_request(parent_chat, roster, "enqueue team tasks", parent_roles, role_failure)) {
		return role_failure;
	}
	const int queue_count = _team_queue_for_chat(parent_chat).size();
	if (queue_count + p_tasks.size() > 32) {
		Dictionary data;
		data["queued"] = queue_count;
		data["requested"] = p_tasks.size();
		data["max_queued"] = 32;
		return ToolResult::failure(err::BUSY, "the team queue can hold at most 32 tasks", data).to_dictionary();
	}
	Dictionary state = _team_state_for_chat(parent_chat);
	Array tasks = state.get("tasks", Array());
	Array accepted;
	for (int i = 0; i < p_tasks.size(); i++) {
		if (p_tasks[i].get_type() != Variant::DICTIONARY) {
			return ToolResult::failure(err::INVALID_PARAMS, "each queued team task must be an object").to_dictionary();
		}
		const Dictionary task_dict = p_tasks[i];
		const String role = String(task_dict.get("role", "")).strip_edges();
		const String task_text = String(task_dict.get("task", "")).strip_edges();
		if (role.is_empty() || task_text.is_empty()) {
			return ToolResult::failure(err::INVALID_PARAMS, "each queued team task needs role and task").to_dictionary();
		}
		if (role == "orchestrator" || role == "admin" || !team_policy.has_role(role)) {
			Dictionary data;
			data["role"] = role;
			data["available"] = roster.get("members", Array());
			return ToolResult::failure(err::INVALID_PARAMS, "unknown or reserved team role", data).to_dictionary();
		}
		if (task_text.length() > 8192) {
			return ToolResult::failure(err::INVALID_PARAMS, "team task is longer than 8192 characters").to_dictionary();
		}
		const bool write = bool(task_dict.get("write", false)) || full_access;
		const Array write_tools = task_dict.get("write_tools", Array());
		const Array write_paths = task_dict.get("write_paths", Array());
		if (!write && (!write_tools.is_empty() || !write_paths.is_empty())) {
			return ToolResult::failure(err::INVALID_PARAMS, "write_tools/write_paths require write=true").to_dictionary();
		}
		const Dictionary role_info = team_policy.role_summary(role);
		Dictionary record;
		const String task_id = _new_team_task_id();
		record["id"] = task_id;
		record["child_id"] = String();
		record["previous_child_id"] = String();
		record["role"] = role;
		record["role_label"] = String(role_info.get("label", team_policy.role_label(role)));
		record["task"] = task_text;
		record["display_task"] = task_text;
		record["text"] = String();
		record["status"] = "queued";
		record["error"] = String();
		record["steps"] = 0;
		record["max_steps"] = p_max_steps;
		record["tool_calls"] = 0;
		record["created_ms"] = int64_t(_wall_ms());
		record["queued_ms"] = int64_t(_wall_ms());
		record["started_ms"] = 0;
		record["ended_ms"] = 0;
		record["elapsed_ms"] = 0;
		record["attempts"] = 0;
		record["resume_count"] = 0;
		record["timeout_ms"] = p_timeout_ms;
		record["session_id"] = p_session_id;
		record["write"] = write;
		record["write_tools"] = write_tools;
		record["write_paths"] = write_paths;
		tasks.push_back(record);
		accepted.push_back(task_id);
	}
	state["tasks"] = tasks;
	chat_store.set_team_state(parent_chat, state);
	_schedule_team_dispatch(parent_chat);
	Array started = _dispatch_team_queue(parent_chat);

	int running = 0;
	for (const KeyValue<String, Subagent *> &E : subagents) {
		if (E.value != nullptr && E.value->parent_chat_id == parent_chat && E.value->status == "running") {
			running++;
		}
	}
	const int remaining = _team_queue_for_chat(parent_chat).size();
	int write_count = 0;
	for (int i = 0; i < p_tasks.size(); i++) {
		if (bool(Dictionary(p_tasks[i]).get("write", false)) || full_access) {
			write_count++;
		}
	}
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["team_name"] = roster.get("team_name", "");
	out["lead_role"] = roster.get("lead_role", "");
	out["accepted"] = accepted;
	out["started"] = started;
	out["count"] = accepted.size();
	out["started_count"] = started.size();
	out["queue_count"] = remaining;
	out["running"] = running;
	out["auto_resume"] = _team_auto_resume_for_chat(parent_chat);
	out["read_only"] = write_count == 0;
	out["write_count"] = write_count;
	if (started.size() > 0 && remaining > 0) {
		out["message"] = vformat(TTR("Accepted %d task(s); started %d immediately and queued %d for idle members."), accepted.size(), started.size(), remaining);
	} else if (started.size() > 0) {
		out["message"] = vformat(TTR("Accepted and started %d task(s); use agent.team action=status to check progress."), accepted.size());
	} else if (!bool(out["auto_resume"])) {
		out["message"] = TTR("Saved to the pending queue; auto-resume is off, so nothing is picked up until it is enabled.");
	} else {
		out["message"] = TTR("Saved to the pending queue; waiting for model configuration or an idle member.");
	}
	if (write_count > 0) {
		out["message"] = String(out["message"]) + TTR(" Controlled-write members still need lead approval for every write.");
	}
#ifdef TOOLS_ENABLED
	// Enqueue starts children through a different path than agent.team spawn;
	// refresh once the whole batch has settled so the team page does not keep
	// the transient "N queued" count from the middle of dispatch.
	_refresh_dock();
#endif
	return out;
}

Dictionary AgentHost::llm_team_auto_resume(const String &p_chat_id, bool p_enabled) {
	const String parent_chat = p_chat_id.is_empty() ? chat_active_id() : p_chat_id;
	if (parent_chat.is_empty() || !_chat_exists(parent_chat)) {
		return ToolResult::failure(err::NOT_FOUND, "team chat was not found").to_dictionary();
	}
	Dictionary state = _team_state_for_chat(parent_chat);
	state["auto_resume"] = p_enabled;
	chat_store.set_team_state(parent_chat, state);
	if (p_enabled) {
		_schedule_team_dispatch(parent_chat);
	} else {
		team_dispatch_pending.erase(parent_chat);
	}
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["chat_id"] = parent_chat;
	out["auto_resume"] = p_enabled;
	out["queue_count"] = _team_queue_for_chat(parent_chat).size();
	out["message"] = p_enabled ? TTR("Auto-resume enabled; idle members will pick up the pending queue.") : TTR("Auto-resume disabled; the queue is kept but nothing is picked up automatically.");
#ifdef TOOLS_ENABLED
	_refresh_dock();
#endif
	return out;
}

Dictionary AgentHost::llm_team_spawn(const String &p_chat_id, const String &p_session_id, const Array &p_tasks, int p_max_steps, int64_t p_timeout_ms) {
	const String parent_chat = p_chat_id.is_empty() ? chat_active_id() : p_chat_id;
	const bool full_access = is_full_access();
	const Dictionary roster = llm_team_roster(parent_chat);
	if (!bool(roster.get("ok", false))) {
		return roster;
	}
	if (p_tasks.is_empty() || p_tasks.size() > 4) {
		return ToolResult::failure(err::INVALID_PARAMS, "team spawn needs 1..4 tasks").to_dictionary();
	}
	Dictionary budget_failure;
	if (!_validate_subagent_budget(p_max_steps, p_timeout_ms, budget_failure)) {
		return budget_failure;
	}
	Array parent_roles;
	Dictionary role_failure;
	if (!_validate_team_lead_request(parent_chat, roster, "assemble a team", parent_roles, role_failure)) {
		return role_failure;
	}
	int running = 0;
	for (const KeyValue<String, Subagent *> &E : subagents) {
		if (E.value != nullptr && E.value->parent_chat_id == parent_chat && E.value->status == "running") {
			running++;
		}
	}
	if (running + p_tasks.size() > 4) {
		Dictionary data;
		data["running"] = running;
		data["requested"] = p_tasks.size();
		data["max_running"] = 4;
		return ToolResult::failure(err::BUSY, "the team can run at most 4 members at a time", data).to_dictionary();
	}
	if (subagents.size() + p_tasks.size() > 32) {
		return ToolResult::failure(err::BUSY, "the host subagent limit is 32; cancel old members first").to_dictionary();
	}

	struct PendingTask {
		String role;
		String task;
		bool write = false;
		Array write_tools;
		Array write_paths;
	};
	Vector<PendingTask> pending;
	for (int i = 0; i < p_tasks.size(); i++) {
		if (p_tasks[i].get_type() != Variant::DICTIONARY) {
			return ToolResult::failure(err::INVALID_PARAMS, "each team task must be an object").to_dictionary();
		}
		const Dictionary task_dict = p_tasks[i];
		const String role = String(task_dict.get("role", "")).strip_edges();
		const String task = String(task_dict.get("task", "")).strip_edges();
		if (role.is_empty() || task.is_empty()) {
			return ToolResult::failure(err::INVALID_PARAMS, "each team task needs role and task").to_dictionary();
		}
		if (role == "orchestrator" || role == "admin") {
			Dictionary data;
			data["role"] = role;
			return ToolResult::failure(err::POLICY_DENIED, "admin and orchestrator cannot be spawned as team members", data).to_dictionary();
		}
		if (!team_policy.has_role(role)) {
			Dictionary data;
			data["role"] = role;
			data["available"] = roster.get("members", Array());
			return ToolResult::failure(err::INVALID_PARAMS, "unknown team role", data).to_dictionary();
		}
		if (task.length() > 8192) {
			return ToolResult::failure(err::INVALID_PARAMS, "team task is longer than 8192 characters").to_dictionary();
		}
		PendingTask item;
		item.role = role;
		item.task = task;
		item.write = bool(task_dict.get("write", false)) || full_access;
		if (task_dict.get("write_tools", Variant()).get_type() == Variant::ARRAY) {
			item.write_tools = task_dict.get("write_tools", Array());
		}
		if (task_dict.get("write_paths", Variant()).get_type() == Variant::ARRAY) {
			item.write_paths = task_dict.get("write_paths", Array());
		}
		if (!item.write && (!item.write_tools.is_empty() || !item.write_paths.is_empty())) {
			return ToolResult::failure(err::INVALID_PARAMS, "write_tools/write_paths require write=true").to_dictionary();
		}
		pending.push_back(item);
	}

	const String team_name = String(roster.get("team_name", TTR("Project Team")));
	Array started;
	for (int i = 0; i < pending.size(); i++) {
		const Dictionary role_info = team_policy.role_summary(pending[i].role);
		const String label = String(role_info.get("label", team_policy.role_label(pending[i].role)));
		const String team_task = _team_task_prompt(pending[i].role, pending[i].task, pending[i].write, pending[i].write_tools, pending[i].write_paths);
		Array child_role;
		child_role.push_back(pending[i].role);
		const Dictionary spawned = llm_subagent_spawn(parent_chat, p_session_id, team_task, child_role, p_max_steps, p_timeout_ms, true, pending[i].write, pending[i].write_tools, pending[i].write_paths, pending[i].task);
		if (!bool(spawned.get("ok", false))) {
			Array cancelled;
			for (int j = 0; j < started.size(); j++) {
				const String child_id = String(Dictionary(started[j]).get("child_id", ""));
				if (!child_id.is_empty()) {
					llm_subagent_cancel(parent_chat, child_id, "team spawn was rolled back");
					cancelled.push_back(child_id);
				}
			}
			Dictionary data;
			data["started"] = started;
			data["cancelled"] = cancelled;
			data["failed_index"] = i;
			data["role"] = pending[i].role;
			return ToolResult::failure(String(spawned.get("code", err::INTERNAL)), String(spawned.get("message", "team member failed to start")), data).to_dictionary();
		}
		Dictionary item = spawned.duplicate(true);
		item["role"] = pending[i].role;
		item["label"] = label;
		item["task"] = pending[i].task;
		item["display_task"] = pending[i].task;
		started.push_back(item);
		_record_team_task_started(parent_chat, item);
		subagent_revision++;
	}

	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["team_name"] = team_name;
	out["lead_role"] = roster.get("lead_role", "");
	out["started"] = started;
	out["count"] = started.size();
	int write_count = 0;
	for (int i = 0; i < pending.size(); i++) {
		if (pending[i].write) {
			write_count++;
		}
	}
	out["read_only"] = write_count == 0;
	out["write_count"] = write_count;
	out["message"] = write_count == 0
			? TTR("Team members started; use agent.team action=status to check progress and the lead summarizes when they finish.")
			: TTR("Team started with controlled-write members; writes pause and the lead must approve each one with agent.team action=approve.");
	return out;
}

Dictionary AgentHost::llm_team_cancel(const String &p_chat_id, const String &p_child_id, const String &p_task_id) {
	const String parent_chat = p_chat_id.is_empty() ? chat_active_id() : p_chat_id;
	Array cancelled;
	Array cancelled_tasks;
	if (!p_task_id.is_empty()) {
		const int count = _cancel_queued_team_tasks(parent_chat, "cancelled by team lead", p_task_id);
		if (count == 0) {
			Dictionary data;
			data["task_id"] = p_task_id;
			return ToolResult::failure(err::NOT_FOUND, "queued team task was not found", data).to_dictionary();
		}
		cancelled_tasks.push_back(p_task_id);
	} else if (!p_child_id.is_empty()) {
		const Dictionary result = llm_subagent_cancel(parent_chat, p_child_id, "cancelled by team lead");
		if (!bool(result.get("ok", false))) {
			return result;
		}
		cancelled.push_back(p_child_id);
	} else {
		Vector<String> ids;
		for (const KeyValue<String, Subagent *> &E : subagents) {
			if (E.value != nullptr && E.value->parent_chat_id == parent_chat &&
					(E.value->status == "running" || E.value->status == "pausing" || E.value->status == "paused")) {
				ids.push_back(E.key);
			}
		}
		for (int i = 0; i < ids.size(); i++) {
			const Dictionary result = llm_subagent_cancel(parent_chat, ids[i], "cancelled by team lead");
			if (bool(result.get("ok", false))) {
				cancelled.push_back(ids[i]);
			}
		}
		const Array queue = _team_queue_for_chat(parent_chat);
		for (int i = 0; i < queue.size(); i++) {
			if (queue[i].get_type() == Variant::DICTIONARY) {
				cancelled_tasks.push_back(Dictionary(queue[i]).get("id", ""));
			}
		}
		if (!queue.is_empty()) {
			_cancel_queued_team_tasks(parent_chat, "cancelled by team lead");
		}
	}
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["cancelled"] = cancelled;
	out["cancelled_tasks"] = cancelled_tasks;
	out["count"] = cancelled.size() + cancelled_tasks.size();
	return out;
}

Dictionary AgentHost::llm_team_queue_move(const String &p_chat_id, const String &p_task_id, int p_delta) {
	const String parent_chat = p_chat_id.is_empty() ? chat_active_id() : p_chat_id;
	if (p_task_id.is_empty() || p_delta == 0) {
		Dictionary data;
		data["task_id"] = p_task_id;
		data["delta"] = p_delta;
		return ToolResult::failure(err::INVALID_PARAMS, "queue move needs a task id and a non-zero delta", data).to_dictionary();
	}
	Dictionary state = _team_state_for_chat(parent_chat);
	Array tasks = state.get("tasks", Array());
	int source = -1;
	for (int i = 0; i < tasks.size(); i++) {
		if (tasks[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary task = tasks[i];
		if (String(task.get("id", "")) == p_task_id && String(task.get("status", "")) == "queued") {
			source = i;
			break;
		}
	}
	if (source < 0) {
		Dictionary data;
		data["task_id"] = p_task_id;
		return ToolResult::failure(err::NOT_FOUND, "queued team task was not found", data).to_dictionary();
	}
	// Move across the next queued sibling, not the raw array slot: running and
	// finished records may sit between two queued tasks.
	int target = -1;
	const int step = p_delta < 0 ? -1 : 1;
	for (int i = source + step; i >= 0 && i < tasks.size(); i += step) {
		if (tasks[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		if (String(Dictionary(tasks[i]).get("status", "")) == "queued") {
			target = i;
			break;
		}
	}
	if (target < 0) {
		Dictionary data;
		data["task_id"] = p_task_id;
		data["delta"] = p_delta;
		return ToolResult::failure(err::PRECONDITION_FAILED, "queued task is already at the edge", data).to_dictionary();
	}
	const Variant moved = tasks[source];
	tasks[source] = tasks[target];
	tasks[target] = moved;
	state["tasks"] = tasks;
	chat_store.set_team_state(parent_chat, state);
	subagent_revision++;
	_schedule_team_dispatch(parent_chat);
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["task_id"] = p_task_id;
	out["from"] = source;
	out["to"] = target;
	return out;
}

Dictionary AgentHost::llm_set_role(const String &p_chat_id, const String &p_role) {
	Array roles;
	if (!p_role.strip_edges().is_empty()) {
		roles.push_back(p_role.strip_edges());
	}
	return llm_set_roles(p_chat_id, roles);
}

Dictionary AgentHost::llm_set_roles(const String &p_chat_id, const Array &p_roles) {
	if (!team_policy.is_loaded()) {
		Dictionary data;
		data["fix"] = "create .agent/team_policy.json at the project root";
		data["hint"] = TTR("This project has no team policy; single-agent mode does not need role selection. Call the concrete tools directly.");
		return ToolResult::failure(err::UNSUPPORTED, "no team policy is configured for this project", data).to_dictionary();
	}
	if (!team_policy.is_valid()) {
		Dictionary data;
		data["error"] = team_policy.get_error();
		data["path"] = team_policy.get_path();
		return ToolResult::failure(err::PRECONDITION_FAILED, "team policy is invalid", data).to_dictionary();
	}
	if (p_roles.is_empty()) {
		Dictionary data;
		data["fix"] = "select at least one role";
		return ToolResult::failure(err::INVALID_PARAMS, "at least one role is required", data).to_dictionary();
	}
	const Array input = p_roles;
	if (input.size() > 8) {
		return ToolResult::failure(err::INVALID_PARAMS, "a session may select at most 8 roles").to_dictionary();
	}
	Array roles;
	for (int i = 0; i < input.size(); i++) {
		if (input[i].get_type() != Variant::STRING) {
			return ToolResult::failure(err::INVALID_PARAMS, "role entries must be strings").to_dictionary();
		}
		const String role = String(input[i]).strip_edges();
		if (role.is_empty() || role.length() > 64) {
			return ToolResult::failure(err::INVALID_PARAMS, "role names must be 1..64 characters").to_dictionary();
		}
		if (!team_policy.has_role(role)) {
			Dictionary data;
			data["role"] = role;
			data["default_role"] = team_policy.get_default_role();
			return ToolResult::failure(err::INVALID_PARAMS, "role is not defined by the project team policy", data).to_dictionary();
		}
		bool duplicate = false;
		for (int r = 0; r < roles.size(); r++) {
			if (String(roles[r]) == role) {
				duplicate = true;
				break;
			}
		}
		if (!duplicate) {
			roles.push_back(role);
		}
	}
	if (!chat_store.set_roles(p_chat_id, roles)) {
		Dictionary data;
		data["chat_id"] = p_chat_id;
		return ToolResult::failure(err::NOT_FOUND, "chat id was not found", data).to_dictionary();
	}
	Dictionary out;
	out["ok"] = true;
	out["code"] = "ok";
	out["chat_id"] = p_chat_id;
	out["team_roles"] = roles;
	out["team_role"] = roles.is_empty() ? String() : String(roles[0]);
#ifdef TOOLS_ENABLED
	_refresh_dock();
#endif
	return out;
}

Dictionary AgentHost::llm_new_chat(const String &p_title) {
	_ensure_active_llm();
	if (llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	// The old chat's event journal is authoritative; materialize its projection
	// into the ChatStore cache before the active pointer moves.
	llm->persist_cache();
	Array default_roles;
	if (!team_policy.get_default_role().is_empty()) {
		default_roles.push_back(team_policy.get_default_role());
	}
	const String chat_id = chat_store.create_chat(p_title, default_roles);
	llm = _llm_for_chat(chat_id, true);
	_load_visual_history(chat_id);
	Dictionary out = llm->state();
	out["ok"] = true;
	out["code"] = "ok";
	out["chat_id"] = chat_id;
	out["messages"] = 0;
#ifdef TOOLS_ENABLED
	_refresh_dock();
#endif
	return out;
}

Dictionary AgentHost::llm_select_chat(const String &p_chat_id) {
	_ensure_active_llm();
	if (llm != nullptr && !llm->is_busy()) {
		llm->persist_cache();
	}
	if (!chat_store.select_chat(p_chat_id)) {
		Dictionary data;
		data["chat_id"] = p_chat_id;
		return ToolResult::failure(err::NOT_FOUND, "chat id was not found", data).to_dictionary();
	}
	llm = _llm_for_chat(p_chat_id, true);
	_load_visual_history(p_chat_id);
	Dictionary out = llm->state();
	out["ok"] = true;
	out["code"] = "ok";
	out["chat_id"] = chat_store.active_id();
#ifdef TOOLS_ENABLED
	_refresh_dock();
#endif
	return out;
}

Dictionary AgentHost::llm_rename_chat(const String &p_chat_id, const String &p_title) {
	if (!chat_store.rename_chat(p_chat_id, p_title)) {
		Dictionary data;
		data["chat_id"] = p_chat_id;
		return ToolResult::failure(err::NOT_FOUND, "chat id was not found", data).to_dictionary();
	}
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["chat_id"] = p_chat_id;
	out["title"] = chat_store.title_of(p_chat_id);
	out["chats"] = llm_chats().get("chats", Array());
	return out;
}

Dictionary AgentHost::llm_delete_chat(const String &p_chat_id) {
	_ensure_active_llm();
	if (llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	LlmAgent *target = _llm_for_chat(p_chat_id);
	if (target != nullptr && target->is_busy()) {
		return ToolResult::failure(err::BUSY, "finish or cancel this chat before deleting it").to_dictionary();
	}
	_cancel_subagents_for_chat(p_chat_id, "parent chat was deleted");
	Vector<String> child_ids;
	for (const KeyValue<String, Subagent *> &E : subagents) {
		if (E.value != nullptr && E.value->parent_chat_id == p_chat_id) {
			child_ids.push_back(E.key);
		}
	}
	for (int i = 0; i < child_ids.size(); i++) {
		_destroy_subagent(child_ids[i]);
	}
	const Array chats = chat_store.list_chats();
	bool found = false;
	for (int i = 0; i < chats.size(); i++) {
		if (chats[i].get_type() == Variant::DICTIONARY && String(Dictionary(chats[i]).get("id", "")) == p_chat_id) {
			found = true;
			break;
		}
	}
	if (!found) {
		Dictionary data;
		data["chat_id"] = p_chat_id;
		return ToolResult::failure(err::NOT_FOUND, "chat id was not found", data).to_dictionary();
	}
	if (chats.size() <= 1) {
		Dictionary data;
		data["chat_id"] = p_chat_id;
		return ToolResult::failure(err::PRECONDITION_FAILED, "at least one chat must be kept", data).to_dictionary();
	}
	const bool was_active = p_chat_id == chat_store.active_id();
	if (!chat_store.delete_chat(p_chat_id)) {
		return ToolResult::failure(err::INTERNAL, "chat deletion failed").to_dictionary();
	}
	_destroy_llm_agent(p_chat_id);
	llm_usage_archive.erase(p_chat_id);
	llm_agent_seen_revision.erase(p_chat_id);
	llm_agent_last_active_ms.erase(p_chat_id);
	if (was_active || llm == nullptr) {
		_ensure_active_llm();
	}
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["deleted_id"] = p_chat_id;
	out["active_id"] = chat_store.active_id();
	out["active_title"] = chat_store.active_title();
	out["chats"] = llm_chats().get("chats", Array());
	return out;
}

Dictionary AgentHost::ui_state() const {
	ScopedMetricTimer metric_timer("ui_state_ms");
	Dictionary out;
	out["ok"] = true;
	out["version"] = 1;
	out["session_id"] = default_session_id;
	out["mode"] = _mode_name();
	out["tier"] = host_tier;
	out["project_root"] = project_root;
	out["call_count"] = int64_t(call_count);
	out["active_chat_id"] = chat_store.active_id();
	out["active_chat_title"] = chat_store.active_title();
	Dictionary chats = llm_chats();
	chats.erase("path");
	out["chats"] = chats;
	out["llm"] = llm_state();
	out["cards"] = llm_cards();
	out["subagents"] = llm_subagents(chat_store.active_id());
	out["task"] = task_store.snapshot(default_session_id);
	out["execution"] = _execution_snapshot();
	out["last_call"] = last_call;
	out["runtime"] = runtime != nullptr ? runtime->snapshot() : Dictionary();
	return out;
}

Dictionary AgentHost::preview_cache_stats() const {
#ifdef TOOLS_ENABLED
	if (dock != nullptr) {
		return dock->preview_cache_stats();
	}
#endif
	Dictionary out;
	out["entries"] = 0;
	out["hits"] = 0;
	out["misses"] = 0;
	out["evictions"] = 0;
	out["resized"] = 0;
	out["skipped"] = 0;
	out["last_width"] = 0;
	out["last_height"] = 0;
	out["max_entries"] = 24;
	out["max_dimension"] = 1024;
	return out;
}

Dictionary AgentHost::ui_command(const Dictionary &p_params) {
	Array actions;
	actions.push_back("new_chat");
	actions.push_back("select_chat");
	actions.push_back("rename_chat");
	actions.push_back("delete_chat");
	actions.push_back("ask");
	actions.push_back("fork");
	actions.push_back("cancel");
	actions.push_back("retry");
	actions.push_back("retry_plan");
	actions.push_back("approve");
	actions.push_back("reject");
	actions.push_back("approve_all");
	actions.push_back("reject_all");
	actions.push_back("forget_preference");
	actions.push_back("clear_preferences");
	actions.push_back("set_tier");
	actions.push_back("configure");
	actions.push_back("reload_external_tls");
	actions.push_back("reload_external_clients");
	actions.push_back("reload_team_policy");
	actions.push_back("clear_llm_cache");
	actions.push_back("llm_cache_stats");

	auto invalid_param = [](const String &p_param, const Variant &p_expected, const Variant &p_got) -> Dictionary {
		Dictionary data;
		data["param"] = p_param;
		data["expected"] = p_expected;
		data["got"] = p_got;
		return ToolResult::failure(err::INVALID_PARAMS, "invalid UI command parameter", data).to_dictionary();
	};
	auto require_string = [&](const String &p_param, bool p_allow_empty, String &r_value) -> Dictionary {
		const Variant value = p_params.get(p_param, Variant());
		if (value.get_type() != Variant::STRING || (!p_allow_empty && String(value).strip_edges().is_empty())) {
			return invalid_param(p_param, "non-empty string", value);
		}
		r_value = String(value).strip_edges();
		return Dictionary();
	};

	const String action = String(p_params.get("action", "")).strip_edges().to_lower();
	if (action.is_empty()) {
		Dictionary data;
		data["param"] = "action";
		data["expected"] = actions;
		return ToolResult::failure(err::INVALID_PARAMS, "action is required", data).to_dictionary();
	}
	if (action == "new_chat") {
		const Variant title_value = p_params.get("title", String());
		if (title_value.get_type() != Variant::NIL && title_value.get_type() != Variant::STRING) {
			return invalid_param("title", "string", title_value);
		}
		return llm_new_chat(title_value.get_type() == Variant::STRING ? String(title_value) : String());
	}
	if (action == "select_chat" || action == "rename_chat" || action == "delete_chat") {
		String chat_id;
		Dictionary error = require_string("chat_id", false, chat_id);
		if (!error.is_empty()) {
			return error;
		}
		if (action == "select_chat") {
			return llm_select_chat(chat_id);
		}
		if (action == "delete_chat") {
			return llm_delete_chat(chat_id);
		}
		const Variant title_value = p_params.get("title", Variant());
		if (title_value.get_type() != Variant::STRING) {
			return invalid_param("title", "string", title_value);
		}
		return llm_rename_chat(chat_id, String(title_value));
	}
	if (action == "ask") {
		String prompt;
		Dictionary error = require_string("prompt", false, prompt);
		if (!error.is_empty()) {
			return error;
		}
		const Variant session_value = p_params.get("session_id", String());
		if (session_value.get_type() != Variant::NIL && session_value.get_type() != Variant::STRING) {
			return invalid_param("session_id", "string", session_value);
		}
		const Variant images_value = p_params.has("attachments")
				? p_params.get("attachments", Array())
				: p_params.get("images", Array());
		if (images_value.get_type() != Variant::NIL && images_value.get_type() != Variant::ARRAY) {
			return invalid_param(p_params.has("attachments") ? "attachments" : "images", "array", images_value);
		}
		const Array images = images_value.get_type() == Variant::ARRAY ? Array(images_value) : Array();
		return llm_ask(prompt, session_value.get_type() == Variant::STRING ? String(session_value) : String(), images);
	}
	if (action == "fork") {
		const Variant chat_value = p_params.get("chat_id", String());
		if (chat_value.get_type() != Variant::NIL && chat_value.get_type() != Variant::STRING) {
			return invalid_param("chat_id", "string", chat_value);
		}
		const String chat_id = chat_value.get_type() == Variant::STRING ? String(chat_value).strip_edges() : String();
		const Variant index_value = p_params.get("message_index", Variant());
		int message_index = -1;
		if (index_value.get_type() == Variant::INT) {
			message_index = int(index_value);
		} else if (index_value.get_type() == Variant::FLOAT) {
			const double numeric = index_value;
			message_index = int(numeric);
			if (!Math::is_equal_approx(numeric, double(message_index))) {
				return invalid_param("message_index", "integer", index_value);
			}
		} else {
			return invalid_param("message_index", "integer", index_value);
		}
		const Variant prompt_value = p_params.get("prompt", String());
		if (prompt_value.get_type() != Variant::NIL && prompt_value.get_type() != Variant::STRING) {
			return invalid_param("prompt", "string", prompt_value);
		}
		const String prompt = prompt_value.get_type() == Variant::STRING ? String(prompt_value) : String();
		const Variant images_value = p_params.has("attachments")
				? p_params.get("attachments", Array())
				: p_params.get("images", Array());
		if (images_value.get_type() != Variant::NIL && images_value.get_type() != Variant::ARRAY) {
			return invalid_param(p_params.has("attachments") ? "attachments" : "images", "array", images_value);
		}
		const Array images = images_value.get_type() == Variant::ARRAY ? Array(images_value) : Array();
		return llm_fork(chat_id, message_index, prompt, images);
	}
	if (action == "cancel") {
		const Variant chat_value = p_params.get("chat_id", String());
		if (chat_value.get_type() != Variant::NIL && chat_value.get_type() != Variant::STRING) {
			return invalid_param("chat_id", "string", chat_value);
		}
		const String chat_id = chat_value.get_type() == Variant::STRING ? String(chat_value).strip_edges() : String();
		return chat_id.is_empty() ? llm_cancel() : llm_cancel_chat(chat_id);
	}
	if (action == "retry_plan") {
		const Variant chat_value = p_params.get("chat_id", String());
		if (chat_value.get_type() != Variant::NIL && chat_value.get_type() != Variant::STRING) {
			return invalid_param("chat_id", "string", chat_value);
		}
		const String chat_id = chat_value.get_type() == Variant::STRING ? String(chat_value).strip_edges() : String();
		return llm_retry_failed_tools(chat_id);
	}
	if (action == "retry") {
		const Variant call_value = p_params.get("call_id", String());
		if (call_value.get_type() != Variant::NIL && call_value.get_type() != Variant::STRING) {
			return invalid_param("call_id", "string", call_value);
		}
		const Variant chat_value = p_params.get("chat_id", String());
		if (chat_value.get_type() != Variant::NIL && chat_value.get_type() != Variant::STRING) {
			return invalid_param("chat_id", "string", chat_value);
		}
		const String call_id = call_value.get_type() == Variant::STRING ? String(call_value).strip_edges() : String();
		const String chat_id = chat_value.get_type() == Variant::STRING ? String(chat_value).strip_edges() : String();
		const bool has_args = p_params.has("args");
		const Variant args_value = p_params.get("args", Variant());
		if (has_args && args_value.get_type() != Variant::DICTIONARY) {
			return invalid_param("args", "object", args_value);
		}
		const Dictionary retry_args = has_args ? Dictionary(args_value) : Dictionary();
		const bool override_args = has_args;
		if (!chat_id.is_empty()) {
			return call_id.is_empty() ? llm_retry_chat(chat_id) : llm_retry_tool_chat(chat_id, call_id, retry_args, override_args);
		}
		return call_id.is_empty() ? llm_retry() : llm_retry_tool(call_id, retry_args, override_args);
	}
	if (action == "approve" || action == "reject" || action == "approve_all" || action == "reject_all") {
		const Variant reason_value = p_params.get("reason", String());
		if (reason_value.get_type() != Variant::NIL && reason_value.get_type() != Variant::STRING) {
			return invalid_param("reason", "string", reason_value);
		}
		const Variant remember_value = p_params.get("remember", false);
		if (remember_value.get_type() != Variant::NIL && remember_value.get_type() != Variant::BOOL) {
			return invalid_param("remember", "bool", remember_value);
		}
		const Variant preference_value = p_params.get("preference", String());
		if (preference_value.get_type() != Variant::NIL && preference_value.get_type() != Variant::STRING) {
			return invalid_param("preference", "string", preference_value);
		}
		const Variant chat_value = p_params.get("chat_id", String());
		if (chat_value.get_type() != Variant::NIL && chat_value.get_type() != Variant::STRING) {
			return invalid_param("chat_id", "string", chat_value);
		}
		const bool approve = action == "approve" || action == "approve_all";
		const String reason = reason_value.get_type() == Variant::STRING ? String(reason_value) : String();
		const bool remember = remember_value.get_type() == Variant::BOOL ? bool(remember_value) : false;
		const String preference = preference_value.get_type() == Variant::STRING ? String(preference_value) : String();
		if (action == "approve_all" || action == "reject_all") {
			return llm_approve_all(approve, reason, remember, preference);
		}
		const String chat_id = chat_value.get_type() == Variant::STRING ? String(chat_value).strip_edges() : String();
		if (!chat_id.is_empty()) {
			return llm_approve_chat(chat_id, approve, reason, remember, preference);
		}
		return llm_approve(approve, reason, remember, preference);
	}
	if (action == "forget_preference" || action == "clear_preferences") {
		const Variant chat_value = p_params.get("chat_id", String());
		if (chat_value.get_type() != Variant::NIL && chat_value.get_type() != Variant::STRING) {
			return invalid_param("chat_id", "string", chat_value);
		}
		const String chat_id = chat_value.get_type() == Variant::STRING ? String(chat_value).strip_edges() : String();
		if (action == "clear_preferences") {
			return llm_clear_preferences(chat_id);
		}
		String tool;
		Dictionary error = require_string("tool", false, tool);
		if (!error.is_empty()) {
			return error;
		}
		return llm_forget_preference(tool, chat_id);
	}
	if (action == "set_tier") {
		String tier;
		Dictionary error = require_string("tier", false, tier);
		if (!error.is_empty()) {
			return error;
		}
		return set_host_tier(tier);
	}
	if (action == "configure") {
		const Variant options_value = p_params.get("options", Variant());
		if (options_value.get_type() != Variant::DICTIONARY) {
			return invalid_param("options", "dictionary", options_value);
		}
		Dictionary result = llm_configure(Dictionary(options_value));
		// llm_configure returns describe(), which is a state dictionary rather
		// than a ToolResult. ui_command promises a uniform ok/code envelope.
		if (!result.has("ok")) {
			result["ok"] = true;
			result["code"] = "ok";
		}
		return result;
	}

	if (action == "clear_llm_cache") {
		return llm_cache_clear();
	}
	if (action == "llm_cache_stats") {
		return llm_cache_stats();
	}

	if (action == "reload_team_policy") {
		return team_policy_reload();
	}

	if (action == "reload_external_clients") {
		Dictionary result;
		if (external == nullptr || !external->is_listening()) {
			result["ok"] = false;
			result["code"] = "external_not_listening";
			return result;
		}
		if (external_clients_file.is_empty()) {
			result["ok"] = false;
			result["code"] = "not_configured";
			result["message"] = "start the bridge with --agent-external-clients-file to use per-client tokens";
			return result;
		}
		Dictionary clients;
		String clients_error;
		if (_load_external_clients_file(external_clients_file, clients, clients_error) != OK) {
			result["ok"] = false;
			result["code"] = "invalid_params";
			result["message"] = clients_error;
			return result;
		}
		result = external->reload_clients(clients);
		result["file"] = external_clients_file;
		return result;
	}

	if (action == "reload_external_tls") {
		Dictionary result;
		if (external == nullptr || !external->is_listening()) {
			result["ok"] = false;
			result["code"] = "external_not_listening";
			return result;
		}
		const bool reloaded = external->reload_tls();
		result["ok"] = reloaded;
		result["code"] = reloaded ? "ok" : "tls_reload_failed";
		if (!reloaded) {
			result["message"] = "could not reload certificate/key/client-CA; previous TLS options are still active";
		}
		return result;
	}

	Dictionary data;
	data["action"] = action;
	data["supported"] = actions;
	return ToolResult::failure(err::INVALID_PARAMS, "unknown UI action", data).to_dictionary();
}

Array AgentHost::chat_active_messages() const {
	// The live agent projects from the event journal; ChatStore is only the
	// cross-restart UI cache and can lag a turn that is still running.
	if (llm != nullptr && !llm->get_chat_id().is_empty() && llm->get_chat_id() == chat_store.active_id()) {
		return llm->history();
	}
	return chat_store.active_messages();
}

Array AgentHost::chat_active_approvals() const {
	return chat_store.active_approvals();
}

Array AgentHost::chat_messages(const String &p_chat_id) const {
	const String target = p_chat_id.is_empty() ? chat_store.active_id() : p_chat_id;
	if (llm != nullptr && !llm->get_chat_id().is_empty() && llm->get_chat_id() == target) {
		return llm->history();
	}
	return p_chat_id.is_empty() ? chat_store.active_messages() : chat_store.messages_of(p_chat_id);
}

Array AgentHost::chat_approvals(const String &p_chat_id) const {
	return p_chat_id.is_empty() ? chat_store.active_approvals() : chat_store.approvals_of(p_chat_id);
}

Dictionary AgentHost::chat_tool_preferences(const String &p_chat_id) const {
	return p_chat_id.is_empty() ? chat_store.active_tool_preferences() : chat_store.tool_preferences_of(p_chat_id);
}

void AgentHost::chat_store_messages(const Array &p_messages) {
	chat_store.set_active_messages(p_messages);
}

void AgentHost::chat_store_approvals(const Array &p_approvals) {
	chat_store.set_active_approvals(p_approvals);
}

void AgentHost::chat_store_messages(const String &p_chat_id, const Array &p_messages) {
	if (p_chat_id.is_empty()) {
		chat_store.set_active_messages(p_messages);
	} else {
		chat_store.set_messages(p_chat_id, p_messages);
	}
}

void AgentHost::chat_store_auto_title(const String &p_chat_id, const String &p_text) {
	if (chat_store.auto_title_from_text(p_chat_id, p_text)) {
		chat_preferences_revision++;
	}
}

void AgentHost::chat_store_approvals(const String &p_chat_id, const Array &p_approvals) {
	if (p_chat_id.is_empty()) {
		chat_store.set_active_approvals(p_approvals);
	} else {
		chat_store.set_approvals(p_chat_id, p_approvals);
	}
}

void AgentHost::chat_store_tool_preferences(const String &p_chat_id, const Dictionary &p_preferences) {
	if (p_chat_id.is_empty()) {
		chat_store.set_active_tool_preferences(p_preferences);
	} else {
		chat_store.set_tool_preferences(p_chat_id, p_preferences);
	}
	chat_preferences_revision++;
}

void AgentHost::chat_clear_messages() {
	chat_store.clear_active_messages();
}

void AgentHost::chat_clear_messages(const String &p_chat_id) {
	if (p_chat_id.is_empty()) {
		chat_store.clear_active_messages();
	} else {
		chat_store.clear_messages(p_chat_id);
	}
}

Dictionary AgentHost::get_call(const String &p_call_id) const {
	HashMap<String, Dictionary>::ConstIterator it = audit.find(p_call_id);
	if (!it) {
		Dictionary data;
		data["call_id"] = p_call_id;
		return ToolResult::failure(err::NOT_FOUND, "call id is not in the audit ring", data).to_dictionary();
	}
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["data"] = it->value;
	return out;
}

ToolResult AgentHost::_call_tool_in_session(const String &p_session_id, const StringName &p_name, const Dictionary &p_args, bool p_dry_run, bool p_legacy_confirmed, const String &p_confirm_token, int64_t p_timeout_ms, const String &p_call_id, const String &p_external_call_id, const String &p_chat_id, bool p_stage_writes) {
	const uint64_t started = Time::get_singleton()->get_ticks_usec();
	const String call_id = p_call_id.is_empty() ? _next_call_id() : p_call_id;

	AgentSession *session = _find_session(p_session_id);
	if (session == nullptr) {
		Dictionary data;
		data["session_id"] = p_session_id;
		data["call_id"] = call_id;
		return ToolResult::failure(err::NOT_FOUND, "session does not exist", data);
	}
	if (session->cancel.is_cancelled()) {
		Dictionary data;
		data["call_id"] = call_id;
		data["reason"] = session->cancel.get_reason();
		data["started"] = false;
		return ToolResult::failure(err::CANCELLED, "session is cancelled", data);
	}

	const ToolDef *def = registry.find(p_name);
	if (def == nullptr || !_tool_visible(*session, *def)) {
		Dictionary data;
		data["tool"] = String(p_name);
		data["session_id"] = session->id;
		data["capability"] = def != nullptr ? def->capability : String();
		data["fix"] = "the tool is hidden at this tier; use --agent-write/--agent-allow-danger/--agent-full or create a higher-tier session";
		return ToolResult::failure(err::NOT_VISIBLE, "tool is unknown or not visible in this session", data);
	}

	// read_only also freezes the engine surfaces that are not file writes: a
	// project setting, an autoload, an enabled plugin or an export preset
	// decides how the project boots and builds just as much as a script does.
	{
		const SandboxPolicy policy = sandbox_policy_from_settings();
		const String engine_denial = sandbox_engine_denial(policy, String(p_name), p_args);
		if (!engine_denial.is_empty()) {
			Dictionary data;
			data["tool"] = String(p_name);
			data["mode"] = sandbox_mode_name(policy.mode);
			data["fix"] = "switch agent/sandbox/mode to workspace_write or danger_full_access to change how the project boots, builds or exports";
			return ToolResult::failure("sandbox_denied", engine_denial, data);
		}
	}

	const bool full_access = is_full_access();
	bool subagent_write = false;
	const bool child_orchestration = !full_access && !p_chat_id.is_empty() &&
			_is_subagent_chat(p_chat_id) && is_subagent_orchestration_tool(p_chat_id, String(p_name));
	if (!full_access && !p_chat_id.is_empty() && _is_subagent_chat(p_chat_id) &&
			!def->capability.ends_with(".read") && !child_orchestration) {
		Subagent *child = _find_subagent(p_chat_id);
		if (child == nullptr || !child->write_enabled) {
			Dictionary data;
			data["tool"] = String(p_name);
			data["capability"] = def->capability;
			data["chat_id"] = p_chat_id;
			data["fix"] = "spawn the member with write=true from an orchestrator team, or keep it read-only";
			return ToolResult::failure(err::POLICY_DENIED, "subagent cannot call a non-read-only tool without a write grant", data);
		}
		if (String(p_name).begins_with("agent.")) {
			// A child must never spawn or approve another team; otherwise an empty
			// write_tools list (which means "the role's write tools") could reopen
			// nested orchestration even though explicit agent.* entries are rejected
			// at spawn time.
			Dictionary data;
			data["tool"] = String(p_name);
			data["fix"] = "ask the parent to spawn a sibling or widen this member's scope; child agents cannot call agent.* tools";
			return ToolResult::failure(err::POLICY_DENIED, "child agents cannot call agent.* tools", data);
		}
		if (!child->write_tools.is_empty() && !child->write_tools.has(String(p_name))) {
			Dictionary data;
			data["tool"] = String(p_name);
			data["scope_tools"] = child->write_tools;
			data["fix"] = "ask the parent to spawn a member whose write_tools include this tool";
			return ToolResult::failure(err::POLICY_DENIED, "tool is outside the child write-tool scope", data);
		}
		if (!child->write_paths.is_empty()) {
			Vector<String> targets;
			_collect_write_targets(p_args, targets);
			if (String(p_name) == "workspace.apply_patch") {
				_collect_patch_targets(String(p_args.get("patch", String())), targets);
			}
			String bad_path;
			if (!_targets_inside_write_scope(targets, child->write_paths, bad_path)) {
				Dictionary data;
				data["tool"] = String(p_name);
				data["path"] = bad_path;
				data["scope_paths"] = child->write_paths;
				data["fix"] = "stay inside the child write_paths or ask the parent to spawn a wider scope";
				return ToolResult::failure(err::POLICY_DENIED, "tool arguments are outside the child write-path scope", data);
			}
		}
		subagent_write = true;
	}

	// G296: the team policy scopes *agent chats*, not the human operator. An
	// external MCP/bridge call carries no chat id; treating it as the default
	// role made `scene.open`/`playtest.run` come back policy_denied for every
	// project that shipped a team preset, so nobody could audit the team's work
	// (the smoke run hit exactly this). Tier visibility still applies.
	if (!full_access && team_policy.is_loaded() && !p_chat_id.is_empty()) {
		const Array roles = chat_team_roles(p_chat_id);
		if (!team_policy.allows(roles, String(p_name))) {
			Dictionary data;
			data["tool"] = String(p_name);
			data["roles"] = roles;
			data["role"] = roles.is_empty() ? String() : String(roles[0]);
			data["policy_path"] = team_policy.get_path();
			data["valid"] = team_policy.is_valid();
			data["fix"] = team_policy.is_valid()
					? "pick a role set that allows this tool, or update .agent/team_policy.json and call ui_command reload_team_policy"
					: "fix .agent/team_policy.json; an invalid policy denies every tool";
			return ToolResult::failure(err::POLICY_DENIED, "tool is not allowed by the project team policy", data);
		}
		String bad_path;
		if (!team_policy.allows_args(roles, String(p_name), p_args, bad_path)) {
			Dictionary data;
			data["tool"] = String(p_name);
			data["roles"] = roles;
			data["path"] = bad_path;
			data["policy_path"] = team_policy.get_path();
			data["fix"] = "stay inside the role's allow_paths/deny_paths for this tool argument, or update .agent/team_policy.json";
			return ToolResult::failure(err::POLICY_DENIED, "tool argument path is outside the project team policy", data);
		}
	}

	Dictionary validated;
	ToolResult validation_failure;
	if (!_validate_tool_args_or_failure(registry, *def, p_args, "correct argument '%s' and retry", validated, validation_failure)) {
		return validation_failure;
	}

	// Envelope options travel at the tools.call level, never inside tool
	// arguments (AGENTS §7.8): `dry_run` in args is an ordinary argument now —
	// declared tools reject it as unknown, passthrough (MCP) tools forward it
	// to the remote schema that declared it. Reading validated["dry_run"] here
	// used to silently flip a passthrough tool into preview mode.
	const bool effective_dry_run = p_dry_run;
	bool confirmation_satisfied = false;
	if (!p_confirm_token.is_empty() && !effective_dry_run) {
		_prune_confirmations();
		HashMap<String, Confirmation *>::Iterator it = confirmations.find(p_confirm_token);
		Confirmation *confirmation = it ? it->value : nullptr;
		if (confirmation == nullptr || confirmation->used ||
				confirmation->session_id != session->id ||
				confirmation->tool != String(p_name)) {
			Dictionary data;
			data["tool"] = String(p_name);
			data["fix"] = "request_confirmation() again; tokens are single-use and bound to one session";
			return ToolResult::failure(err::UNKNOWN_TOKEN, "confirmation token is unknown, expired or already used", data);
		}
		const String digest = args_digest(validated);
		if (confirmation->args_sha256 != digest) {
			Dictionary data;
			data["tool"] = String(p_name);
			data["fix"] = "the arguments changed; request a new confirmation token";
			return ToolResult::failure(err::UNKNOWN_TOKEN, "confirmation token does not match these arguments", data);
		}
		confirmation->used = true;
		confirmation_satisfied = true;
	}
	if (!full_access && subagent_write && !effective_dry_run && !confirmation_satisfied && !p_legacy_confirmed) {
		const String token = _issue_confirmation(session->id, String(p_name), args_digest(validated));
		Dictionary data;
		data["tool"] = String(p_name);
		data["session_id"] = session->id;
		data["child_id"] = p_chat_id;
		data["action"] = "team_write";
		data["confirm_token"] = token;
		data["expires_in_ms"] = 60000;
		data["scope_tools"] = subagent_write_tools(p_chat_id);
		data["scope_paths"] = subagent_write_paths(p_chat_id);
		data["fix"] = "the team lead must call agent.team action=approve with this child_id before the write runs";
		return ToolResult::failure(err::CONFIRMATION_REQUIRED, "a child write is waiting for the team lead's approval", data);
	}
	// Polling an exec.run job that is already running only waits on a command
	// that was approved when it started; it starts nothing new, so it does not
	// ask for a second approval on every poll.
	const bool exec_poll = String(p_name) == "exec.run" &&
			validated.get("job_id", Variant()).get_type() == Variant::STRING &&
			!String(validated.get("job_id", "")).strip_edges().is_empty();
	const bool needs_confirmation = def->requires_confirmation && !effective_dry_run && !full_access && !exec_poll;
	if (needs_confirmation && !confirmation_satisfied && !p_legacy_confirmed) {
		Dictionary data;
		data["tool"] = String(p_name);
		data["session_id"] = session->id;
		data["fix"] = "call request_confirmation(), then retry with options.confirm_token";
		return ToolResult::failure(err::CONFIRMATION_REQUIRED, "this tool changes state and requires confirmation", data);
	}

	if (session->cancel.is_cancelled()) {
		Dictionary data;
		data["call_id"] = call_id;
		data["reason"] = session->cancel.get_reason();
		data["started"] = false;
		return ToolResult::failure(err::CANCELLED, "session was cancelled before execution", data);
	}
	const uint64_t now_ms = OS::get_singleton()->get_ticks_msec();
	const uint64_t deadline_ms = p_timeout_ms > 0 ? now_ms + uint64_t(p_timeout_ms) : 0;
	if (deadline_ms != 0 && now_ms >= deadline_ms) {
		Dictionary data;
		data["timeout_ms"] = p_timeout_ms;
		data["started"] = false;
		data["completed"] = false;
		return ToolResult::failure(err::TIMEOUT, "deadline expired before the tool started", data);
	}

	const bool write_tool = _is_write_tool(*def) && !effective_dry_run;
	const String visual_chat = p_chat_id.is_empty() ? chat_store.active_id() : p_chat_id;
	const bool visual_capture = write_tool && editor_mode && !headless_mode && _captures_visual_preview(*def);
	if (visual_capture) {
		// A fast model can dispatch the next write before the deferred after-frame
		// timer fires. Capture the previous call now instead of dropping its
		// only "after" evidence, then start the new call with a clean slot.
		if (!visual_pending.is_empty()) {
			const String previous_chat = String(visual_pending.get("chat_id", visual_chat));
			const String previous_call = String(visual_pending.get("call_id", ""));
			const Dictionary late_after = PreviewService::capture_editor(previous_chat, previous_call, "after");
			const bool late_ok = String(late_after.get("status", "")) == "ok";
			for (int i = visual_history.size() - 1; i >= 0; i--) {
				if (String(visual_history[i].get("call_id", "")) != previous_call) {
					continue;
				}
				visual_history.write[i]["after"] = late_after;
				visual_history.write[i]["status"] = late_ok ? "ok" : "missing";
				break;
			}
			_save_visual_history();
			if (late_ok) {
				// The next write's "before" must be the previous write's result,
				// not the scene-open baseline.
				visual_baseline = late_after;
				visual_baseline_chat = previous_chat;
			}
			visual_pending = Dictionary();
			visual_after_frame = 0;
		}
		if (visual_chat_id != visual_chat || visual_history_chat != visual_chat) {
			_load_visual_history(visual_chat);
		}
		visual_chat_id = visual_chat;
		visual_pending = Dictionary();
		visual_after_frame = 0;
		Dictionary before;
		if (visual_baseline_chat == visual_chat && String(visual_baseline.get("status", "")) == "ok") {
			before = visual_baseline.duplicate(true);
		} else {
			before = PreviewService::capture_editor(visual_chat, call_id, "before");
		}
		visual_state["chat_id"] = visual_chat;
		visual_state["call_id"] = call_id;
		visual_state["tool"] = String(p_name);
		visual_state["undo_seq"] = 0;
		visual_state["before"] = before;
		visual_state["after"] = Dictionary();
		Dictionary history_entry;
		history_entry["chat_id"] = visual_chat;
		history_entry["call_id"] = call_id;
		history_entry["tool"] = String(p_name);
		history_entry["before"] = before;
		history_entry["after"] = Dictionary();
		history_entry["status"] = "pending";
		history_entry["undo_seq"] = 0;
		history_entry["at"] = int64_t(Time::get_singleton()->get_unix_time_from_system());
		visual_history.push_back(history_entry);
		while (visual_history.size() > 12) {
			visual_history.remove_at(0);
		}
		_save_visual_history();
	}
	if (write_tool) {
		if (session->write_active) {
			Dictionary data;
			data["session_id"] = session->id;
			data["active_tool"] = session->write_tool;
			data["fix"] = "wait for the active write transaction; a session commits one write at a time";
			return ToolResult::failure(err::BUSY, "session already has an active write transaction", data);
		}
		session->write_active = true;
		session->write_tool = String(p_name);
		session->write_started_ms = now_ms;
	}

	ToolContext ctx;
	ctx.host = this;
	ctx.session = session;
	ctx.cancel = &session->cancel;
	ctx.args = validated;
	ctx.dry_run = effective_dry_run;
	ctx.confirmed = p_legacy_confirmed || confirmation_satisfied;
	ctx.stage_writes = p_stage_writes;
	ctx.call_id = call_id;
	ctx.session_id = session->id;
	ctx.chat_id = p_chat_id;
	ctx.deadline_ms = deadline_ms;

	const int64_t dispatch_us = int64_t(Time::get_singleton()->get_ticks_usec() - started);
	ToolResult result = def->handler ? def->handler(ctx) : def->fn(ctx);

	// G412 handoff: remember the project paths this successful call named, so a
	// later agent.spawn can pass them to the member instead of having it
	// rediscover upstream work.
	if (!effective_dry_run && result.code == err::OK) {
		_record_touched_from_args(session->id, validated);
	}

	if (visual_capture && result.code == err::OK) {
		visual_pending["chat_id"] = visual_chat;
		visual_pending["call_id"] = call_id;
		visual_pending["undo_seq"] = int64_t(result.undo_seq);
		visual_state["undo_seq"] = int64_t(result.undo_seq);
		for (int i = visual_history.size() - 1; i >= 0; i--) {
			if (String(visual_history[i].get("call_id", "")) == call_id) {
				visual_history.write[i]["undo_seq"] = int64_t(result.undo_seq);
				break;
			}
		}
		const Engine *engine = Engine::get_singleton();
		visual_after_frame = (engine != nullptr ? engine->get_process_frames() : 0) + 2;
	} else if (visual_capture && result.code != err::OK) {
		for (int i = visual_history.size() - 1; i >= 0; i--) {
			if (String(visual_history[i].get("call_id", "")) == call_id) {
				visual_history.write[i]["status"] = "failed";
				visual_history.write[i]["error"] = String(result.code);
				break;
			}
		}
	}
	if (visual_capture) {
		_save_visual_history();
	}
	if (editor_mode && !headless_mode && result.code == err::OK && String(p_name) == "scene.open") {
		// The scene switch invalidates the previous baseline. Capture immediately
		// (the viewport usually already holds the old scene) and refresh once the
		// new scene has drawn.
		Dictionary baseline = PreviewService::capture_editor(visual_chat, "baseline", "before");
		if (String(baseline.get("status", "")) == "ok") {
			visual_baseline = baseline;
			visual_baseline_chat = visual_chat;
		}
		visual_baseline_pending = true;
		visual_baseline_chat = visual_chat;
		const Engine *engine = Engine::get_singleton();
		visual_baseline_frame = (engine != nullptr ? engine->get_process_frames() : 0) + 1;
	}

	if (write_tool) {
		session->write_active = false;
		session->write_tool = String();
		session->write_started_ms = 0;
	}

	if (result.code == err::CONFIRMATION_REQUIRED && !effective_dry_run) {
		const String request = result.data.get("confirm_request", String());
		if (ctx.confirmed) {
			Dictionary data;
			data["tool"] = String(p_name);
			return ToolResult::failure(err::INTERNAL, "tool requested confirmation after it was already confirmed", data);
		}
		if (request.is_empty()) {
			Dictionary data;
			data["tool"] = String(p_name);
			return ToolResult::failure(err::INTERNAL, "tool returned confirmation_required without data.confirm_request", data);
		}
		const String token = _issue_confirmation(session->id, String(p_name), args_digest(validated));
		Dictionary data = result.data;
		data["tool"] = String(p_name);
		data["action"] = request;
		data["confirm_token"] = token;
		data["expires_in_ms"] = 60000;
		result = ToolResult::failure(err::CONFIRMATION_REQUIRED, result.message, data);
	}

	const int64_t elapsed_us = int64_t(Time::get_singleton()->get_ticks_usec() - started);
	const bool cancelled_after = session->cancel.is_cancelled();
	const bool timed_out_after = deadline_ms != 0 && OS::get_singleton()->get_ticks_msec() >= deadline_ms;
	if (cancelled_after) {
		Dictionary data;
		data["call_id"] = call_id;
		data["reason"] = session->cancel.get_reason();
		data["started"] = true;
		data["completed"] = true;
		data["result"] = result.to_dictionary();
		result = ToolResult::failure(err::CANCELLED, "session was cancelled while the tool was running", data);
	} else if (timed_out_after && result.ok) {
		Dictionary data;
		data["call_id"] = call_id;
		data["timeout_ms"] = p_timeout_ms;
		data["started"] = true;
		data["completed"] = true;
		data["result"] = result.to_dictionary();
		result = ToolResult::failure(err::TIMEOUT, "deadline expired while the tool was running", data);
	}

	result.call_id = call_id;
	_finalize_tool_call(*session, p_name, validated, result, dispatch_us, elapsed_us, now_ms, effective_dry_run, p_external_call_id, p_chat_id);
	return result;
}

void AgentHost::_finalize_tool_call(AgentSession &p_session, const StringName &p_name, const Dictionary &p_args, ToolResult &r_result, int64_t p_dispatch_us, int64_t p_elapsed_us, uint64_t p_started_ms, bool p_dry_run, const String &p_external_call_id, const String &p_chat_id) {
	r_result.elapsed_ms = p_elapsed_us / 1000;
	task_store.record_tool_result(p_session.id, String(p_name), p_args, r_result);

	// The editor is what the user is actually looking at. Run the visible half of
	// this call (select the node, open the script, reveal the file) and keep the
	// result on the tool result so the dock can show what appeared on screen.
	const Array editor_actions = EditorPresentation::apply(String(p_name), p_args, r_result.to_dictionary());
	if (!editor_actions.is_empty()) {
		r_result.data["editor_actions"] = editor_actions;
	}
	if (p_name == StringName("workspace.apply_patch") && r_result.ok) {
		const Variant applied = r_result.data.get("applied", false);
		if (applied.get_type() == Variant::BOOL && bool(applied)) {
			invalidate_scene_cache();
		}
	}

	call_count++;
#ifdef TOOLS_ENABLED
	// A finished tool changes what the workbench shows: the task step it matched,
	// the recent call row, the audit trail. Waiting for the coarse tick made the
	// panel trail the result by up to half a second, which read as a UI that
	// never caught up during fast tool bursts. Ask for a refresh on the next frame.
	dock_last_refresh_ms = 0;
#endif
	call_times_us.push_back(p_dispatch_us);
	if (call_times_us.size() > 512) {
		call_times_us.remove_at(0);
	}

	Dictionary audit_entry;
	audit_entry["call_id"] = r_result.call_id;
	audit_entry["session_id"] = p_session.id;
	audit_entry["tool"] = String(p_name);
	audit_entry["args_sha256"] = args_digest(p_args);
	audit_entry["ok"] = r_result.ok;
	audit_entry["code"] = r_result.code;
	audit_entry["elapsed_ms"] = p_elapsed_us / 1000;
	audit_entry["undo_seq"] = int64_t(r_result.undo_seq);
	audit_entry["at_ms"] = int64_t(p_started_ms);
	_record_audit(audit_entry);

	Dictionary event_data;
	event_data["call_id"] = r_result.call_id;
	event_data["session_id"] = p_session.id;
	event_data["tool"] = String(p_name);
	event_data["ok"] = r_result.ok;
	event_data["code"] = r_result.code;
	event_data["elapsed_ms"] = int64_t(p_elapsed_us / 1000);
	event_data["undo_seq"] = int64_t(r_result.undo_seq);
	event_data["dry_run"] = p_dry_run;
	emit_event("tool", event_data);

	Dictionary call;
	call["call_id"] = r_result.call_id;
	call["name"] = String(p_name);
	call["session_id"] = p_session.id;
	call["args"] = p_args;
	call["ok"] = r_result.ok;
	call["code"] = r_result.code;
	call["message"] = r_result.message;
	call["elapsed_ms"] = p_elapsed_us / 1000;
	call["elapsed_us"] = p_elapsed_us;
	call["dispatch_us"] = p_dispatch_us;
	if (!editor_actions.is_empty()) {
		call["editor_actions"] = editor_actions;
	}
	last_call = call;

	Dictionary recent = call;
	recent.erase("args");
	if (!editor_actions.is_empty()) {
		recent["editor_actions"] = editor_actions;
	}
	String args_preview = JSON::stringify(p_args);
	if (args_preview.length() > 600) {
		args_preview = args_preview.substr(0, 600) + String::utf8("…");
	}
	recent["args_preview"] = args_preview;
	recent["at_ms"] = int64_t(p_started_ms);
	if (!p_chat_id.is_empty()) {
		recent["chat_id"] = p_chat_id;
	}
	if (!p_external_call_id.is_empty()) {
		recent["external_call_id"] = p_external_call_id;
	}
	recent_calls.push_back(recent);
	if (recent_calls.size() > 64) {
		recent_calls.remove_at(0);
	}
}

void AgentHost::complete_external_read(const Dictionary &p_params) {
	const String requested_session = p_params.get("session_id", String());
	AgentSession *session = _find_session(requested_session.is_empty() ? default_session_id : requested_session);
	if (session == nullptr) {
		session = _find_session(default_session_id);
	}
	if (session == nullptr) {
		return;
	}
	const String call_id = p_params.get("call_id", String());
	if (call_id.is_empty()) {
		return;
	}
	const Dictionary args = p_params.get("args", Dictionary());
	const Dictionary raw = p_params.get("result", Dictionary());
	ToolResult result;
	result.ok = bool(raw.get("ok", false));
	result.code = String(raw.get("code", "internal"));
	result.message = String(raw.get("message", String()));
	result.data = raw.get("data", Dictionary());
	result.warnings = raw.get("warnings", Array());
	result.call_id = call_id;
	const int64_t dispatch_us = int64_t(p_params.get("dispatch_us", int64_t(0)));
	const int64_t elapsed_us = int64_t(p_params.get("elapsed_us", int64_t(0)));
	const uint64_t started_ms = uint64_t(p_params.get("started_ms", int64_t(0)));
	_finalize_tool_call(*session, StringName("workspace.read"), args, result, dispatch_us, elapsed_us, started_ms, false);
}

// A long exec.run keeps the main thread inside the tool, so the frame-driven
// bridge never gets to answer. Without this the caller of `agent/ui_state` sees
// silence and cannot tell a busy editor from a crashed one.
void AgentHost::poll_external_bridge_readonly() {
	if (external != nullptr) {
		external->poll(true);
	}
}

ToolResult AgentHost::call_tool(const StringName &p_name, const Dictionary &p_args, bool p_dry_run, bool p_confirm) {
	return _call_tool_in_session(default_session_id, p_name, p_args, p_dry_run, p_confirm, String(), 0, String());
}

Dictionary AgentHost::call_tool_bind(const StringName &p_name, const Dictionary &p_args, bool p_dry_run, bool p_confirm) {
	return call_tool(p_name, p_args, p_dry_run, p_confirm).to_dictionary();
}

Dictionary AgentHost::call_tool_ex(const String &p_session_id, const StringName &p_name, const Dictionary &p_args, const Dictionary &p_options) {
	const String session_id = p_session_id.is_empty() ? default_session_id : p_session_id;
	AgentSession *session = _find_session(session_id);
	if (session == nullptr) {
		Dictionary data;
		data["session_id"] = session_id;
		return ToolResult::failure(err::NOT_FOUND, "session does not exist", data).to_dictionary();
	}
	const bool dry_run = p_options.has("dry_run") ? bool(p_options["dry_run"]) : true;
	const String token = p_options.get("confirm_token", "");
	const int64_t timeout_ms = p_options.has("timeout_ms") ? int64_t(p_options["timeout_ms"]) : 0;
	const String call_id = p_options.get("call_id", "");
	const String external_call_id = p_options.get("external_call_id", "");
	const String chat_id = p_options.get("chat_id", "");
	const bool stage_writes = p_options.has("stage_writes") ? bool(p_options["stage_writes"]) : false;
	if (timeout_ms < 0 || timeout_ms > 600000) {
		Dictionary data;
		data["param"] = "timeout_ms";
		data["expected"] = "int in [0, 600000]";
		data["got"] = itos(timeout_ms);
		data["fix"] = "use 0 to disable or a value up to 600000";
		return ToolResult::failure(err::INVALID_PARAMS, "timeout_ms outside allowed range", data).to_dictionary();
	}
	return _call_tool_in_session(session_id, p_name, p_args, dry_run, false, token, timeout_ms, call_id, external_call_id, chat_id, stage_writes).to_dictionary();
}

} // namespace agent
