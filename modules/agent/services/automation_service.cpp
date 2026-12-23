/**************************************************************************/
/*  automation_service.cpp                                                */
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

#include "services/automation_service.h"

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

bool AutomationService::register_hook(const String &p_name, const String &p_phase, const Callable &p_handler) {
	const String name = p_name.strip_edges();
	const String phase = p_phase.strip_edges();
	if (name.is_empty() || !p_handler.is_valid()) {
		return false;
	}
	if (phase != "pre-step" && phase != "request" && phase != "request-error" && phase != "pre-tool" && phase != "post-tool") {
		return false;
	}
	for (int i = 0; i < host->hook_entries.size(); i++) {
		if (host->hook_entries[i].name == name && host->hook_entries[i].phase == phase) {
			host->hook_entries.write[i].handler = p_handler;
			return true;
		}
	}
	if (host->hook_entries.size() >= 64) {
		return false;
	}
	AgentHost::HookEntry entry;
	entry.name = name;
	entry.phase = phase;
	entry.handler = p_handler;
	host->hook_entries.push_back(entry);
	return true;
}

bool AutomationService::unregister_hook(const String &p_name) {
	const String name = p_name.strip_edges();
	bool removed = false;
	for (int i = host->hook_entries.size() - 1; i >= 0; i--) {
		if (host->hook_entries[i].name == name) {
			host->hook_entries.remove_at(i);
			removed = true;
		}
	}
	return removed;
}

Array AutomationService::list_hooks() const {
	Array out;
	for (int i = 0; i < host->hook_entries.size(); i++) {
		Dictionary entry;
		entry["name"] = host->hook_entries[i].name;
		entry["phase"] = host->hook_entries[i].phase;
		out.push_back(entry);
	}
	return out;
}

bool AutomationService::has_hooks(const String &p_phase) const {
	for (int i = 0; i < host->hook_entries.size(); i++) {
		if (host->hook_entries[i].phase == p_phase) {
			return true;
		}
	}
	return false;
}

Dictionary AutomationService::run_hook_phase(const String &p_phase, const Dictionary &p_context) {
	Dictionary out;
	out["ok"] = true;
	out["changed"] = false;
	out["hooks"] = Array();
	Dictionary ctx = p_context.duplicate(true);
	ctx["phase"] = p_phase;
	if (host->hook_dispatching) {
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
	host->hook_dispatching = true;
	for (int i = 0; i < host->hook_entries.size(); i++) {
		if (host->hook_entries[i].phase != p_phase) {
			continue;
		}
		Dictionary call_ctx = ctx.duplicate(true);
		Variant answer_value = host->hook_entries[i].handler.call(call_ctx);
		if (answer_value.get_type() == Variant::NIL) {
			continue;
		}
		if (answer_value.get_type() != Variant::DICTIONARY) {
			host->hook_dispatching = false;
			out["ok"] = false;
			out["code"] = "hook_failed";
			out["message"] = vformat("hook \"%s\" returned a non-object answer", host->hook_entries[i].name);
			out["hook"] = host->hook_entries[i].name;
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
				host->hook_dispatching = false;
				out["ok"] = false;
				out["code"] = "hook_failed";
				out["message"] = vformat("hook \"%s\" returned \"%s\" outside the %s phase", host->hook_entries[i].name, key, p_phase);
				out["hook"] = host->hook_entries[i].name;
				out["context"] = ctx;
				return out;
			}
		}

		if (p_phase == "pre-step") {
			if (answer.has("messages")) {
				if (answer["messages"].get_type() != Variant::ARRAY) {
					host->hook_dispatching = false;
					out["ok"] = false;
					out["code"] = "hook_failed";
					out["message"] = "pre-step messages must be an array";
					out["hook"] = host->hook_entries[i].name;
					return out;
				}
				if (answer["messages"] != ctx.get("messages", Array())) {
					ctx["messages"] = answer["messages"];
					changed_hooks.push_back(host->hook_entries[i].name);
				}
			}
		} else if (p_phase == "request") {
			if (answer.has("messages")) {
				if (answer["messages"].get_type() != Variant::ARRAY) {
					host->hook_dispatching = false;
					out["ok"] = false;
					out["code"] = "hook_failed";
					out["message"] = "request messages must be an array";
					out["hook"] = host->hook_entries[i].name;
					return out;
				}
				if (answer["messages"] != ctx.get("messages", Array())) {
					ctx["messages"] = answer["messages"];
					changed_hooks.push_back(host->hook_entries[i].name);
				}
			}
			if (answer.has("tools")) {
				if (answer["tools"].get_type() != Variant::ARRAY) {
					host->hook_dispatching = false;
					out["ok"] = false;
					out["code"] = "hook_failed";
					out["message"] = "request tools must be an array";
					out["hook"] = host->hook_entries[i].name;
					return out;
				}
				if (answer["tools"] != ctx.get("tools", Array())) {
					ctx["tools"] = answer["tools"];
					changed_hooks.push_back(host->hook_entries[i].name);
				}
			}
		} else if (p_phase == "request-error") {
			if (bool(answer.get("retry", false)) && !bool(ctx.get("retry", false))) {
				ctx["retry"] = true;
				changed_hooks.push_back(host->hook_entries[i].name);
			}
		} else if (p_phase == "pre-tool") {
			if (bool(answer.get("deny", false))) {
				ctx["deny"] = true;
				ctx["code"] = String(answer.get("code", "hook_denied"));
				ctx["message"] = String(answer.get("message", "the hook denied this call"));
				changed_hooks.push_back(host->hook_entries[i].name);
				break;
			}
		} else if (p_phase == "post-tool") {
			if (answer.has("result")) {
				if (answer["result"].get_type() != Variant::DICTIONARY) {
					host->hook_dispatching = false;
					out["ok"] = false;
					out["code"] = "hook_failed";
					out["message"] = "post-tool result must be an object";
					out["hook"] = host->hook_entries[i].name;
					return out;
				}
				if (answer["result"] != ctx.get("result", Dictionary())) {
					ctx["result"] = answer["result"];
					changed_hooks.push_back(host->hook_entries[i].name);
				}
			}
		}
	}
	host->hook_dispatching = false;
	out["changed"] = changed_hooks.size() > 0;
	out["hooks"] = changed_hooks;
	out["context"] = ctx;
	return out;
}

void AutomationService::emit_event(const String &p_type, const Dictionary &p_data) {
	constexpr int kMaxEventLog = 1024;
	AgentHost::EventRecord record;
	record.seq = host->next_event_seq++;
	record.type = p_type;
	record.data = p_data;
	record.at_ms = OS::get_singleton() != nullptr ? uint64_t(OS::get_singleton()->get_ticks_msec()) : 0;
	host->event_log.push_back(record);
	if (host->event_log.size() > kMaxEventLog) {
		host->event_log.remove_at(0);
	}

	if (host->event_file.is_null()) {
		host->event_file = FileAccess::open(host->event_file_path, FileAccess::WRITE_READ);
		if (host->event_file.is_valid()) {
			host->event_file->seek_end();
		}
	}
	if (host->event_file.is_null()) {
		return;
	}
	if (host->event_file->get_length() > 8 * 1024 * 1024) {
		host->event_file->close();
		host->event_file = Ref<FileAccess>();
		DirAccess::rename_absolute(host->event_file_path, host->event_file_path + ".1");
		host->event_file = FileAccess::open(host->event_file_path, FileAccess::WRITE_READ);
		if (host->event_file.is_null()) {
			return;
		}
		host->event_file->seek_end();
	}
	Dictionary item;
	item["seq"] = int64_t(record.seq);
	item["type"] = record.type;
	item["at_ms"] = int64_t(record.at_ms);
	item["data"] = record.data;
	host->event_file->store_line(JSON::stringify(item));
	host->event_file->flush();
}

void AutomationService::emit_kernel_event(const Dictionary &p_event) {
	// The event is already durable in the session journal; this surface only
	// carries an immutable copy to observers.
	host->emit_signal("kernel_event", p_event);
}

Array AutomationService::get_persisted_events(uint64_t p_since_seq, int p_limit) const {
	Array out;
	const int limit = CLAMP(p_limit, 1, 256);
	bool truncated = false;
	Array lines;
	if (host->event_file.is_valid()) {
		lines = read_last_lines(host->event_file, limit + 16, 8 * 1024 * 1024, truncated);
	} else {
		bool exists = false;
		lines = read_last_lines(host->event_file_path, limit + 16, 8 * 1024 * 1024, truncated, exists);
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

uint64_t AutomationService::get_oldest_event_seq() const {
	return host->event_log.is_empty() ? host->next_event_seq : host->event_log[0].seq;
}

Array AutomationService::get_events(uint64_t p_since_seq, int p_limit) const {
	Array out;
	const int limit = CLAMP(p_limit, 1, 256);
	for (int i = 0; i < host->event_log.size(); i++) {
		const AgentHost::EventRecord &record = host->event_log[i];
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

Dictionary AutomationService::schedule_tick(int64_t p_now_ms) {
	if (host->llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	Dictionary out;
	out["ok"] = true;
	out["delivered"] = 0;
	// A turn already in flight owns the chat: deliver on the next tick instead of
	// stacking a second request behind it.
	if (host->llm->is_busy()) {
		out["reason"] = "busy";
		return out;
	}
	if (host->llm->is_read_only()) {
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
	LlmAgent *agent = host->llm;
	if (!entry.task.target.is_empty()) {
		LlmAgent *target = host->_llm_for_chat(entry.task.target);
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

	const Dictionary asked = agent->ask(entry.task.prompt, host->default_session_id);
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
	host->emit_event("schedule_delivered", delivered);
	return out;
}

Dictionary AutomationService::goal_state(const String &p_chat_id) {
	LlmAgent *agent = host->llm_agent_for_chat(p_chat_id);
	if (agent == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	Dictionary out;
	out["ok"] = true;
	out["chat_id"] = agent->get_chat_id();
	out["goal"] = agent->goal_state();
	return out;
}

Dictionary AutomationService::goal_start(const String &p_chat_id, const String &p_text, int p_max_rounds) {
	LlmAgent *agent = host->llm_agent_for_chat(p_chat_id);
	if (agent == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	return _goal_result(agent, agent->goal_start(p_text, p_max_rounds));
}

Dictionary AutomationService::goal_end(const String &p_chat_id, const String &p_reason, const String &p_note) {
	LlmAgent *agent = host->llm_agent_for_chat(p_chat_id);
	if (agent == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	return _goal_result(agent, agent->goal_end(p_reason, p_note));
}

Array AutomationService::skill_roots() const {
	const Vector<String> roots = default_skill_roots(host->project_root);
	Array out;
	for (int i = 0; i < roots.size(); i++) {
		out.push_back(roots[i]);
	}
	return out;
}

void AutomationService::_refresh_skill_tool_summary() {
	const StringName tool_name = "skill.load";
	const ToolDef *def = host->registry.find(tool_name);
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
	const String roster = skill_roster_summary(host->skill_scan_cache);
	host->registry.set_summary(tool_name, roster.is_empty() ? base : base + " " + roster);
}

Dictionary AutomationService::skills_reload() {
	// Shipped packs first: they land in `user://agent_skills/<pack>/`, and the
	// scan below then sees them like any installed skill. A pack directory that
	// already exists is left alone - that copy may be the user's edited one.
	Vector<String> materialize_problems;
	int packs_written = 0;
	int packs_kept = 0;
	int pack_count = 0;
	String pack_names;
	if (host->bundled_skills_enabled) {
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

	host->skill_scan_cache = scan_skills(default_skill_roots(host->project_root));
	host->skill_scan_valid = true;
	host->_refresh_skill_tool_summary();
	host->_invalidate_tool_cache();

	Array names;
	for (int i = 0; i < host->skill_scan_cache.skills.size(); i++) {
		names.push_back(host->skill_scan_cache.skills[i].name);
	}
	Array skipped;
	for (int i = 0; i < host->skill_scan_cache.skipped.size(); i++) {
		skipped.push_back(host->skill_scan_cache.skipped[i]);
	}
	Array warnings;
	for (int i = 0; i < host->skill_scan_cache.warnings.size(); i++) {
		warnings.push_back(host->skill_scan_cache.warnings[i]);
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
	out["roots"] = host->skill_roots();
	Array roles;
	for (int i = 0; i < host->skill_scan_cache.skills.size(); i++) {
		Dictionary entry;
		entry["name"] = host->skill_scan_cache.skills[i].name;
		Array names_for_role;
		for (int r = 0; r < host->skill_scan_cache.skills[i].roles.size(); r++) {
			names_for_role.push_back(host->skill_scan_cache.skills[i].roles[r]);
		}
		entry["roles"] = names_for_role;
		entry["files"] = host->skill_scan_cache.skills[i].files.size();
		roles.push_back(entry);
	}
	out["packs"] = pack_names;
	out["packs_shipped"] = pack_count;
	out["packs_written"] = packs_written;
	out["packs_kept"] = packs_kept;
	out["skills"] = roles;
	return out;
}

Dictionary AutomationService::skills_status() {
	return host->skills_reload();
}

void AutomationService::_refresh_playbook_tool_summary() {
	const StringName tool_name = "playbook.load";
	const ToolDef *def = host->registry.find(tool_name);
	if (def == nullptr) {
		return;
	}
	String base = def->summary;
	const int marker = base.find(" Available playbooks:");
	if (marker >= 0) {
		base = base.substr(0, marker);
	}
	const String index = _playbook_index_line(host->playbook_scan_cache, 10);
	host->registry.set_summary(tool_name, index.is_empty() ? base : base + " Available playbooks: " + index);
	// Asserted by the G410 driver: the index has to be in the description before
	// the first request, not only after a discovery call.
	print_line(vformat("AGENT_PLAYBOOK_INDEX_LEN=%d", (base + " Available playbooks: " + index).length()));
}

Dictionary AutomationService::playbooks_reload() {
	host->playbook_scan_cache = scan_playbooks(default_playbook_roots(host->project_root));
	host->_refresh_playbook_tool_summary();
	host->_invalidate_tool_cache();

	Array names;
	for (int i = 0; i < host->playbook_scan_cache.books.size(); i++) {
		names.push_back(host->playbook_scan_cache.books[i].slug);
	}
	Array problems;
	for (int i = 0; i < host->playbook_scan_cache.problems.size(); i++) {
		problems.push_back(host->playbook_scan_cache.problems[i]);
	}
	Array overrides;
	for (int i = 0; i < host->playbook_scan_cache.overrides.size(); i++) {
		overrides.push_back(host->playbook_scan_cache.overrides[i]);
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
	out["roots"] = host->playbook_roots();
	return out;
}

Array AutomationService::playbook_roots() const {
	const Vector<String> roots = default_playbook_roots(host->project_root);
	Array out;
	for (int i = 0; i < roots.size(); i++) {
		out.push_back(roots[i]);
	}
	return out;
}

void AutomationService::_load_team_policy() {
	String path = host->team_policy_path;
	if (path.is_empty()) {
		path = ".agent/team_policy.json";
	}
	if (path.begins_with("res://") || path.begins_with("user://")) {
		ProjectSettings *settings = ProjectSettings::get_singleton();
		if (settings != nullptr) {
			path = settings->globalize_path(path);
		}
	} else if (!path.is_absolute_path()) {
		path = host->project_root.path_join(path);
	}
	const Error err = host->team_policy.load_from_file(path);
	if (!host->team_policy.is_loaded()) {
		print_line("AGENT_TEAM_POLICY loaded=0 path=" + path);
		return;
	}
	print_line(vformat("AGENT_TEAM_POLICY loaded=1 valid=%d roles=%d default=%s path=%s",
			host->team_policy.is_valid() ? 1 : 0, host->team_policy.get_roles().size(),
			host->team_policy.get_default_role(), path));
	if (err != OK) {
		print_line("AGENT_TEAM_POLICY_ERROR " + host->team_policy.get_error());
	}
}

Dictionary AutomationService::team_policy_reload() {
	host->_load_team_policy();
	Dictionary out = host->team_policy_state();
	out["ok"] = host->team_policy.is_loaded() ? host->team_policy.is_valid() : true;
	out["code"] = host->team_policy.is_loaded() ? (host->team_policy.is_valid() ? "ok" : "invalid_policy") : "not_configured";
#ifdef TOOLS_ENABLED
	host->_refresh_dock();
#endif
	return out;
}

bool AutomationService::team_policy_allows(const String &p_role, const String &p_tool) const {
	if (!host->team_policy.is_loaded()) {
		return true;
	}
	return host->team_policy.allows(p_role, p_tool);
}

bool AutomationService::team_policy_allows_roles(const Array &p_roles, const String &p_tool) const {
	if (!host->team_policy.is_loaded()) {
		return true;
	}
	return host->team_policy.allows(p_roles, p_tool);
}

String AutomationService::work_mode_prompt() const {
	if (host->work_mode == "game") {
		return agent_prompt("当前工作模式：游戏开发。主代理先和用户聊清需求；只读检查可自己做，涉及主策划、战斗、数值、关卡、文案、主美术、原画、3D、场景、UI/UX、动画、特效、技术美术、音频、程序、引擎、服务端、测试、构建发布、本地化等具体工作时，按岗位派给团队子代理；跨岗位任务拆成多个有边界和验收的子任务。不要主动修改 Godot 引擎源码。",
				"Current work mode: game development. The main agent clarifies requirements with the user first; read-only inspection can be done directly. For concrete work in design, combat, numeric, level, narrative, art, concept, 3D, environment, UI/UX, animation, VFX, technical art, audio, programming, engine, server, QA, build/release, or localization, dispatch to team subagents by role; split cross-role work into bounded subtasks with acceptance criteria. Do not modify Godot engine source unless asked.");
	}
	if (host->work_mode == "engine") {
		return agent_prompt("当前工作模式：引擎开发。目标是改造或优化 Godot 引擎与模块：先读源码和复现，再写补丁/wrapper，编译并跑回归；不要把时间花在无关的游戏内容制作上。",
				"Current work mode: engine development. The goal is to change or optimize the Godot engine and modules: read the source and reproduce first, then write a patch/wrapper, compile, and run regressions; do not spend time on unrelated game content.");
	}
	return agent_prompt("当前工作模式：项目策略。团队角色与工具范围跟随项目自己的 .agent/team_policy.json。",
			"Current work mode: project policy. Team roles and tool scopes follow the project's .agent/team_policy.json.");
}

Dictionary AutomationService::set_work_mode(const String &p_mode) {
	if (!host->editor_mode) {
		return ToolResult::failure(err::UNSUPPORTED, "work modes are editor-only").to_dictionary();
	}
	if (p_mode != "game" && p_mode != "engine" && p_mode != "project") {
		Dictionary data;
		data["param"] = "mode";
		data["expected"] = "game|engine|project";
		data["got"] = p_mode;
		return ToolResult::failure(err::INVALID_PARAMS, "unknown work mode", data).to_dictionary();
	}
	if (host->llm != nullptr && host->llm->is_busy()) {
		return ToolResult::failure(err::BUSY, "cancel the current LLM run before changing the work mode").to_dictionary();
	}
	for (const KeyValue<String, AgentHost::Subagent *> &E : host->subagents) {
		if (E.value != nullptr && E.value->status == "running") {
			return ToolResult::failure(err::BUSY, "cancel or wait for running team members before changing the work mode").to_dictionary();
		}
	}
	if (p_mode == "project") {
		host->_load_team_policy();
	} else {
		const String preset = p_mode == "game" ? String("godot-game-team") : String("godot-engine-team");
		String preset_error;
		if (!host->team_policy.apply_builtin_preset(preset, preset_error)) {
			Dictionary data;
			data["preset"] = preset;
			data["error"] = preset_error;
			return ToolResult::failure(err::INTERNAL, "could not apply the work-mode preset", data).to_dictionary();
		}
	}
	host->work_mode = p_mode;
	Dictionary prefs = host->chat_store.project_preferences();
	prefs["work_mode"] = p_mode;
	host->chat_store.set_project_preferences(prefs);
	if (host->team_policy.is_loaded() && host->team_policy.is_valid() && !host->team_policy.get_default_role().is_empty()) {
		Array roles;
		roles.push_back(host->team_policy.get_default_role());
		const Array chats = host->chat_store.list_chats();
		for (int i = 0; i < chats.size(); i++) {
			if (chats[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const String chat_id = String(Dictionary(chats[i]).get("id", ""));
			if (!chat_id.is_empty()) {
				host->llm_set_roles(chat_id, roles);
			}
		}
	}
	Dictionary out = host->work_mode_state();
	out["ok"] = true;
	out["code"] = "ok";
#ifdef TOOLS_ENABLED
	host->_refresh_dock();
#endif
	return out;
}

void AutomationService::_on_process_frame() {
	const uint64_t frame_started = Time::get_singleton()->get_ticks_usec();
	if (host->runtime != nullptr) {
		host->runtime->on_frame();
	}
	if (host->llm != nullptr) {
		host->llm->poll();
	}
	for (const KeyValue<String, LlmAgent *> &E : host->llm_agents) {
		if (E.value != nullptr && E.value != host->llm) {
			E.value->poll();
		}
	}
	host->_resume_deferred_team_writes();
	host->_poll_subagents();
	host->_poll_visual_preview();
	host->_dispatch_team_queues();
	// Recurring tasks are checked on a slow tick, not every frame: the check
	// reads a JSON file and a delivery opens a whole turn.
	{
		const uint64_t tick_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
		if (host->llm != nullptr && (host->last_schedule_tick_ms == 0 || tick_ms >= host->last_schedule_tick_ms + 10000)) {
			host->last_schedule_tick_ms = tick_ms;
			host->schedule_tick(0);
		}
	}
	if (host->external != nullptr) {
		host->external->poll();
	}
	host->import_queue.tick();
	exec_jobs_reap();
	host->chat_store.tick();
	{
		const uint64_t evict_now_ms = Time::get_singleton() != nullptr ? Time::get_singleton()->get_ticks_msec() : 0;
		if (evict_now_ms >= host->llm_evict_next_ms) {
			host->llm_evict_next_ms = evict_now_ms + 30000;
			host->_evict_idle_llm_agents();
		}
	}
#ifdef TOOLS_ENABLED
	host->_ensure_dock();
	if (host->dock != nullptr) {
		const uint64_t llm_revision = host->_llm_revision_sum();
		// A live stream changes every frame, but a full dock refresh is far too
		// expensive to run at frame rate. Between tokens nothing else moves, so
		// the transcript sat still until the turn settled. Use a short time-based
		// interval while a model is streaming and the old coarse tick otherwise.
		const bool streaming = host->llm != nullptr && host->llm->is_busy();
		const uint64_t now_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
		const uint64_t refresh_interval_ms = streaming ? 100 : 500;
		host->dock_tick++;
		if (now_ms >= host->dock_last_refresh_ms + refresh_interval_ms &&
				(host->call_count != host->dock_call_count || llm_revision != host->dock_llm_revision)) {
			host->dock_last_refresh_ms = now_ms;
			host->_refresh_dock();
		}
	}
#endif
	host->frame_times_us.push_back(int64_t(Time::get_singleton()->get_ticks_usec() - frame_started));
	if (host->frame_times_us.size() > 512) {
		host->frame_times_us.remove_at(0);
	}
	if (host->frame_smoke && host->frame_times_us.size() == 120) {
		print_line("AGENT_FRAME_SMOKE=" + JSON::stringify(host->get_snapshot()));
		if (SceneTree::get_singleton() != nullptr) {
			SceneTree::get_singleton()->quit(0);
		}
	}
}

void AutomationService::_deferred_attach() {
	if (host->frame_hooked) {
		return;
	}
	SceneTree *tree = SceneTree::get_singleton();
	if (tree == nullptr) {
		return;
	}
	tree->connect("process_frame", callable_mp(host, &AgentHost::_on_process_frame));
	host->frame_hooked = true;
	if (!host->mcp_loaded) {
		host->mcp_loaded = true;
		const Dictionary report = host->mcp_manager.load(host->project_root, &host->registry);
		host->_invalidate_tool_cache();
		print_line(vformat("AGENT_MCP_LOADED servers=%d tools=%d errors=%d", Array(report.get("servers", Array())).size(),
				int(report.get("tools", 0)), Array(report.get("errors", Array())).size()));
	}
#ifdef TOOLS_ENABLED
	host->_ensure_dock();
#endif
}

void AutomationService::_poll_visual_preview() {
	Engine *engine = Engine::get_singleton();
	const uint64_t frame = engine != nullptr ? engine->get_process_frames() : 0;
	if (host->visual_baseline_pending) {
		if (frame < host->visual_baseline_frame) {
			return;
		}
		Dictionary baseline = PreviewService::capture_editor(host->visual_baseline_chat, "baseline", "before");
		if (String(baseline.get("status", "")) == "ok") {
			host->visual_baseline = baseline;
		}
		host->visual_baseline_pending = false;
	}
	if (host->visual_pending.is_empty()) {
		return;
	}
	if (frame < host->visual_after_frame) {
		return;
	}
	const String chat_id = String(host->visual_pending.get("chat_id", ""));
	const String call_id = String(host->visual_pending.get("call_id", ""));
	Dictionary after = PreviewService::capture_editor(chat_id, call_id, "after");
	const bool ok = String(after.get("status", "")) == "ok";
	if (!ok && frame < host->visual_after_frame + 30) {
		return; // let the editor redraw once more before giving up
	}
	after["undo_seq"] = host->visual_pending.get("undo_seq", 0);
	if (host->visual_chat_id == chat_id && !host->visual_state.is_empty()) {
		host->visual_state["after"] = after;
		host->visual_state["after_call_id"] = call_id;
		if (ok) {
			host->visual_baseline = after;
			host->visual_baseline_chat = chat_id;
		}
	}
	for (int i = host->visual_history.size() - 1; i >= 0; i--) {
		if (String(host->visual_history[i].get("call_id", "")) != call_id) {
			continue;
		}
		host->visual_history.write[i]["after"] = after;
		host->visual_history.write[i]["status"] = ok ? "ok" : "missing";
		host->visual_history.write[i]["undo_seq"] = host->visual_pending.get("undo_seq", 0);
		break;
	}
	host->_save_visual_history();
	host->visual_pending = Dictionary();
	host->visual_after_frame = 0;
}

Array AutomationService::_visual_history_snapshot(const String &p_chat_id) const {
	Array out;
	if (p_chat_id.is_empty() || host->visual_history_chat != p_chat_id) {
		return out;
	}
	for (int i = 0; i < host->visual_history.size(); i++) {
		out.push_back(host->visual_history[i].duplicate(true));
	}
	return out;
}

void AutomationService::_load_visual_history(const String &p_chat_id) {
	host->visual_pending = Dictionary();
	host->visual_after_frame = 0;
	host->visual_state = Dictionary();
	host->visual_history.clear();
	host->visual_chat_id = p_chat_id;
	host->visual_history_chat = p_chat_id;
	if (p_chat_id.is_empty()) {
		return;
	}
	const Dictionary persisted = PreviewService::load_execution_history(p_chat_id);
	const Dictionary state = persisted.get("state", Dictionary());
	if (!state.is_empty()) {
		host->visual_state = state.duplicate(true);
	}
	const Array history = persisted.get("history", Array());
	for (int i = 0; i < history.size(); i++) {
		if (history[i].get_type() == Variant::DICTIONARY) {
			host->visual_history.push_back(Dictionary(history[i]).duplicate(true));
		}
	}
}

void AutomationService::_save_visual_history() const {
	if (host->visual_chat_id.is_empty() || host->visual_history_chat != host->visual_chat_id) {
		return;
	}
	PreviewService::save_execution_history(host->visual_chat_id, host->visual_state, host->_visual_history_snapshot(host->visual_chat_id));
}

String AutomationService::visual_chat_dir(const String &p_chat_id) const {
	const String chat = p_chat_id.is_empty() ? host->chat_store.active_id() : p_chat_id;
	if (chat.is_empty() || chat.contains("..") || chat.contains("/") || chat.contains("\\") ||
			chat.contains(":")) {
		return String();
	}
	return PreviewService::visual_chat_dir(chat);
}

} // namespace agent
