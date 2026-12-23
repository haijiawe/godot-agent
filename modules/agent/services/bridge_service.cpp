/**************************************************************************/
/*  bridge_service.cpp                                                    */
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

#include "services/bridge_service.h"

#include "agent_host.h"
#include "exec/exec_tools.h"
#include "external/external_server.h"
#include "llm/llm_providers.h"
#include "llm/message_content_util.h"
#include "logs/log_tail.h"
#include "plugins/plugin_tools.h"
#include "project/acceptance.h"
#include "register_tools.h"
#include "runtime/runtime_manager.h"
#include "sandbox/sandbox.h"
#include "schedule/schedule_rule.h"
#include "schedule/schedule_store.h"
#include "services/host_internal.h"
#include "skill/bundled_skills.h"
#include "skill/skill_bundled.h"
#include "skill/skill_tools.h"
#include "visual/editor_presentation.h"
#include "visual/execution_presentation.h"
#include "visual/preview_service.h"
#include "workspace/editor_file_sync.h"
#include "workspace/text.h"
#include "workspace/workspace_util.h"

#include "core/agent_metrics.h"
#include "core/agent_prompt.h"
#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/core_bind.h"
#include "core/error/error_macros.h"
#include "core/errors.h"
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
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/scene_query.h"
#include "servers/display/display_server.h"

#include <cstring>

#ifdef TOOLS_ENABLED
#include "ui/dock/agent_dock.h"

#include "editor/docks/editor_dock_manager.h"
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/scene/editor_scene_tabs.h"
#include "editor/script/script_editor_plugin.h"
#include "editor/settings/editor_settings.h"
#endif

namespace agent {

#include "services/host_helpers.inc"

bool BridgeService::register_game_command(const StringName &p_name, const Dictionary &p_schema, const Callable &p_handler) {
	if (p_name == StringName() || !p_handler.is_valid()) {
		return false;
	}
	AgentHost::GameCommand command;
	command.schema = p_schema;
	command.handler = p_handler;
	host->game_commands[p_name] = command;
	return true;
}

bool BridgeService::unregister_game_command(const StringName &p_name) {
	return host->game_commands.erase(p_name);
}

Array BridgeService::list_game_commands() const {
	Array names;
	for (const KeyValue<StringName, AgentHost::GameCommand> &E : host->game_commands) {
		names.push_back(String(E.key));
	}
	names.sort();
	return names;
}

Dictionary BridgeService::acceptance_report() const {
	const String root = host->project_root.is_empty()
			? ProjectSettings::get_singleton()->globalize_path("res://")
			: host->project_root;
	return acceptance_check(root);
}

void BridgeService::record_playtest(const Dictionary &p_record) {
	host->playtest_record = p_record.duplicate(true);
}

Dictionary BridgeService::last_playtest() const {
	return host->playtest_record.duplicate(true);
}

Dictionary BridgeService::acceptance_report_for_chat(const String &p_chat_id) const {
	Dictionary report = host->acceptance_report();
	if (!host->team_policy.is_loaded() || p_chat_id.is_empty()) {
		return report;
	}
	if (!host->chat_team_roles(p_chat_id).has("orchestrator")) {
		return report;
	}
	const String root = host->project_root.is_empty()
			? ProjectSettings::get_singleton()->globalize_path("res://")
			: host->project_root;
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
	const Dictionary record = host->playtest_record;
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
				TTR("The team has not actually run the game to verify it: the project exposes acceptance commands {names}, but no successful playtest.run in this session read them{v1}").format(Dictionary({ { "names", names }, { "v1", last_error.is_empty() ? String() : TTR(" (last playtest failed: {v})").format(Dictionary({ { "v", last_error } })) } })),
				TTR("Have qa (or yourself) call playtest.run: wait at least 90 frames, then use command=these commands; when spawning qa set write=true and put playtest.run in write_tools (optionally runtime.capture), and approve when the member stops for agent.team action=approve."));
		return report;
	}
	const double newest = acceptance_newest_source_mtime(root);
	const double finished = double(record.get("finished_unix", 0.0));
	if (newest > finished + 2.0 && newest > 0.0) {
		add_error("team_playtest_stale",
				TTR("The project changed after the last successful playtest (unix {finished}; latest change unix {newest}), so the current artifact is unverified").format(Dictionary({ { "finished", String::num(finished, 0) }, { "newest", String::num(newest, 0) } })),
				TTR("Run playtest.run again after changing code, and wait until it successfully reads the acceptance commands before finishing."));
	}
	return report;
}

Array BridgeService::describe_game_commands(const String &p_name) const {
	Array out;
	for (const KeyValue<StringName, AgentHost::GameCommand> &E : host->game_commands) {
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

Dictionary BridgeService::call_game_command(const StringName &p_name, const Dictionary &p_args, String &r_code, String &r_message, Array &r_available) {
	r_code = "ok";
	r_message = String();
	r_available = host->list_game_commands();
	AgentHost::GameCommand *command = host->game_commands.getptr(p_name);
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

Dictionary BridgeService::export_execution_evidence(const String &p_chat_id) {
	const String chat = p_chat_id.is_empty() ? host->chat_store.active_id() : p_chat_id;
	// The method is only bound for the editor UI, but keep it from being used
	// as a path-traversal primitive if a script ever passes a crafted chat id.
	if (chat.is_empty() || chat.contains("..") || chat.contains("/") || chat.contains("\\") ||
			chat.contains(":")) {
		Dictionary data;
		data["chat_id"] = chat;
		return ToolResult::failure(err::INVALID_PARAMS, "invalid chat id for evidence export", data)
				.to_dictionary();
	}
	if (host->visual_state.is_empty() || host->visual_chat_id != chat) {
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
	copy_preview(Dictionary(host->visual_state.get("before", Dictionary())), "before.png", dir, "before.png");
	copy_preview(Dictionary(host->visual_state.get("after", Dictionary())), "after.png", dir, "after.png");

	Array history = host->_visual_history_snapshot(chat);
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

	const Array all_cards = host->llm_cards();
	Array cards;
	const int card_start = all_cards.size() > 64 ? all_cards.size() - 64 : 0;
	for (int i = card_start; i < all_cards.size(); i++) {
		cards.push_back(all_cards[i]);
	}
	const Array child_agents = host->llm_subagents(chat);
	const Array queue = host->_team_queue_for_chat(chat);
	const Dictionary task = host->task_store.snapshot(host->default_session_id);
	LlmAgent *agent = host->_llm_for_chat(chat, false);
	const Dictionary state = agent != nullptr ? agent->state() : Dictionary();

	Dictionary execution = host->visual_state.duplicate(true);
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

String BridgeService::get_tools_json() const {
	if (host->cached_tools_json.is_empty()) {
		host->cached_tools_json = JSON::stringify(host->list_tools());
	}
	return host->cached_tools_json;
}

Dictionary BridgeService::mcp_status() const {
	Dictionary out;
	out["loaded"] = host->mcp_loaded;
	out["servers"] = host->mcp_manager.status();
	return out;
}

Dictionary BridgeService::mcp_reload() {
	const Dictionary report = host->mcp_manager.load(host->project_root, &host->registry);
	host->mcp_loaded = true;
	host->_invalidate_tool_cache();
	print_line(vformat("AGENT_MCP_LOADED servers=%d tools=%d errors=%d", Array(report.get("servers", Array())).size(),
			int(report.get("tools", 0)), Array(report.get("errors", Array())).size()));
	return report;
}

Dictionary BridgeService::mcp_config_text() const {
	String path = host->project_root.is_empty() ? String() : host->project_root.path_join(".agent").path_join("mcp.json");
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

Dictionary BridgeService::mcp_save_config(const String &p_text) {
	Dictionary out;
	const String validation = _mcp_config_validation(p_text);
	if (!validation.is_empty()) {
		out["ok"] = false;
		out["message"] = validation;
		return out;
	}
	const Dictionary current = host->mcp_config_text();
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
			_stage_write_disk_local(backup, previous->get_as_text(), false, backup_error);
		}
	}
	if (absolute.is_empty() || !_stage_write_disk_local(absolute, p_text.strip_edges() + "\n", false, error)) {
		out["ok"] = false;
		out["message"] = error.is_empty() ? "cannot resolve the MCP config path" : error;
		return out;
	}
	const Dictionary reload = host->mcp_reload();
	out["ok"] = true;
	out["message"] = vformat("Saved %s.", path);
	out["path"] = path;
	out["reload"] = reload;
	return out;
}

} // namespace agent
