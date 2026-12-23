/**************************************************************************/
/*  host_helpers.inc                                                      */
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

// Extracted from agent_host.cpp (S2-C3): file-local helpers shared by the
// service translation units. Internal linkage: each service TU gets its own copy.
namespace {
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

void _collect_write_targets_local(const Variant &p_value, Vector<String> &r_paths) {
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
			_collect_write_targets_local(E.value, r_paths);
		} else if (E.value.get_type() == Variant::ARRAY) {
			const Array array = E.value;
			for (int i = 0; i < array.size(); i++) {
				_collect_write_targets_local(array[i], r_paths);
			}
		}
	}
}

void _collect_patch_targets_local(const String &p_patch, Vector<String> &r_paths) {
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

bool _targets_inside_write_scope_local(const Vector<String> &p_targets, const Array &p_scope, String &r_bad_path) {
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
Error _load_external_clients_file_local(const String &p_path, Dictionary &r_clients, String &r_error) {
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

namespace {
bool _route_id_valid(const String &p_route);
Dictionary _providers_storage_dup(EditorSettings *p_settings);
Array _profile_models(const Dictionary &p_profile);
Dictionary _profile_status(const Dictionary &p_profile, const String &p_route);
Dictionary _profile_options(const Dictionary &p_profile, const String &p_route);
} // namespace

namespace {
bool _stage_write_disk_local(const String &p_absolute, const String &p_text, bool p_bom, String &r_error) {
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

bool _validate_tool_args_or_failure_local(const ToolRegistry &p_registry, const ToolDef &p_def, const Dictionary &p_args,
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

static Dictionary tool_to_dict(const ToolDef &p_def) {
	Dictionary d;
	d["name"] = String(p_def.name);
	d["summary"] = p_def.summary;
	d["capability"] = p_def.capability;
	Array
		requires;
	for (int i = 0; i < p_def.requires.size(); i++) {
		requires.push_back(p_def.requires[i]);
	}
	d["requires"] =
		requires;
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

static void _merge_llm_config_cache(Dictionary &r_cache, const Dictionary &p_options) {
	Dictionary merged = r_cache.duplicate(true);
	for (const KeyValue<Variant, Variant> &E : p_options) {
		merged[E.key] = E.value;
	}
	r_cache = merged;
}

} // namespace
