/**************************************************************************/
/*  tool_policy_service.cpp                                               */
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

#include "services/tool_policy_service.h"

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

bool ToolPolicyService::_tool_visible(const AgentSession &p_session, const ToolDef &p_def) const {
	return agent::tool_visible(p_session.capabilities, p_session.max_tier, p_def, host->editor_mode);
}

bool ToolPolicyService::_is_write_tool(const ToolDef &p_def) const {
	return p_def.capability == "workspace.write" || p_def.capability == "scene.write" ||
			p_def.capability == "resource.write" || p_def.capability == "git.write" ||
			p_def.capability == "editor.control" || p_def.capability == "runtime.control";
}

bool ToolPolicyService::_captures_visual_preview(const ToolDef &p_def) const {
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

Dictionary ToolPolicyService::tool_capabilities() const {
	Dictionary out;
	LocalVector<const ToolDef *> defs;
	host->registry.list_sorted(defs);
	for (int i = 0; i < int(defs.size()); i++) {
		out[String(defs[i]->name)] = defs[i]->capability;
	}
	return out;
}

Array ToolPolicyService::list_tools_for_session(const String &p_session_id) const {
	const Array *cached = host->tool_cache.getptr(p_session_id);
	if (cached != nullptr) {
		return *cached;
	}
	Array out;
	const AgentSession *session = host->_find_session(p_session_id);
	if (session == nullptr) {
		return out;
	}
	LocalVector<const ToolDef *> defs;
	host->registry.list_sorted(defs);
	for (int i = 0; i < int(defs.size()); i++) {
		const ToolDef *def = defs[i];
		if (!host->_tool_visible(*session, *def)) {
			continue;
		}
		out.push_back(tool_to_dict(*def));
	}
	host->tool_cache[p_session_id] = out;
	return out;
}

Array ToolPolicyService::list_tools_for_role(const String &p_session_id, const String &p_role) const {
	Array roles;
	if (!p_role.is_empty()) {
		roles.push_back(p_role);
	}
	return host->list_tools_for_roles(p_session_id, roles);
}

Array ToolPolicyService::list_tools_for_roles(const String &p_session_id, const Array &p_roles, bool p_read_only) const {
	const Array visible = host->list_tools_for_session(p_session_id);
	if (host->is_full_access()) {
		// G162: full access ignores role policy for both parent and child. The
		// role remains a UX label and a prompt hint, not a capability boundary.
		return visible;
	}
	if (!host->team_policy.is_loaded()) {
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
		if (host->team_policy.allows(p_roles, tool_name)) {
			out.push_back(visible[i]);
		}
	}
	return out;
}

bool ToolPolicyService::is_tool_read_only(const String &p_tool) const {
	const ToolDef *def = host->registry.find(StringName(p_tool));
	return def != nullptr && def->capability.ends_with(".read");
}

Dictionary ToolPolicyService::tool_policy(const String &p_session_id, const String &p_tool) const {
	Dictionary out;
	AgentSession *session = host->_find_session(p_session_id);
	const ToolDef *def = host->registry.find(StringName(p_tool));
	out["exists"] = def != nullptr;
	out["visible"] = def != nullptr && session != nullptr && host->_tool_visible(*session, *def);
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
	if (parallel && !host->list_staged_files(p_session_id).is_empty() &&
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

Dictionary ToolPolicyService::execute_parallel_tool_body(const String &p_session_id, const String &p_tool, const Dictionary &p_args, const String &p_chat_id, const String &p_call_id) {
	Dictionary out;
	AgentSession *session = host->_find_session(p_session_id);
	if (session == nullptr) {
		out["prepared"] = false;
		out["result"] = ToolResult::failure(err::NOT_FOUND, "session does not exist").to_dictionary();
		return out;
	}
	const ToolDef *def = host->registry.find(StringName(p_tool));
	if (def == nullptr || !host->_tool_visible(*session, *def)) {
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
	if (!host->is_full_access() && host->team_policy.is_loaded() && !p_chat_id.is_empty()) {
		const Array roles = host->chat_team_roles(p_chat_id);
		if (!host->team_policy.allows(roles, String(p_tool))) {
			out["prepared"] = false;
			out["result"] = ToolResult::failure(err::POLICY_DENIED, "tool is not allowed by the project team policy").to_dictionary();
			return out;
		}
		String bad_path;
		if (!host->team_policy.allows_args(roles, String(p_tool), p_args, bad_path)) {
			Dictionary data;
			data["path"] = bad_path;
			out["prepared"] = false;
			out["result"] = ToolResult::failure(err::POLICY_DENIED, "tool argument path is outside the project team policy", data).to_dictionary();
			return out;
		}
	}
	Dictionary validated;
	ToolResult validation_failure;
	if (!_validate_tool_args_or_failure_local(host->registry, *def, p_args, String(), validated, validation_failure)) {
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
	ctx.host = host;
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

Dictionary ToolPolicyService::finalize_parallel_tool_body(const String &p_session_id, const String &p_tool, const Dictionary &p_args, const Dictionary &p_outcome, const String &p_chat_id) {
	AgentSession *session = host->_find_session(p_session_id);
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
	host->_finalize_tool_call(*session, StringName(p_tool), args, result,
			int64_t(p_outcome.get("dispatch_us", 0)), int64_t(p_outcome.get("elapsed_us", 0)),
			uint64_t(p_outcome.get("started_ms", 0)), false, String(), p_chat_id);
	return result.to_dictionary();
}

bool ToolPolicyService::subagent_can_spawn(const String &p_chat_id) const {
	AgentHost::Subagent *sub = host->_find_subagent(p_chat_id);
	if (sub == nullptr || sub->status != "running") {
		return false;
	}
	if (sub->depth >= host->SUBAGENT_MAX_DEPTH) {
		return false;
	}
	// Only an orchestrator child inherits the lead's orchestration duty. A
	// normal specialist cannot quietly grow its own team.
	return sub->roles.has("orchestrator");
}

bool ToolPolicyService::is_subagent_orchestration_tool(const String &p_chat_id, const String &p_tool) const {
	if (!host->subagent_can_spawn(p_chat_id)) {
		return false;
	}
	return p_tool == "agent.spawn" || p_tool == "agent.wait" ||
			p_tool == "agent.cancel";
}

Array ToolPolicyService::list_subagent_orchestration_tools(const String &p_session_id, const String &p_chat_id) const {
	Array out;
	const Array roles = host->chat_team_roles(p_chat_id);
	const Array visible = host->list_tools_for_session(p_session_id);
	for (int i = 0; i < visible.size(); i++) {
		if (visible[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary tool = visible[i];
		const String name = String(tool.get("name", ""));
		if (name != "agent.spawn" && name != "agent.wait" && name != "agent.cancel") {
			continue;
		}
		if (!host->team_policy.is_loaded() || host->team_policy.allows(roles, name)) {
			out.push_back(visible[i]);
		}
	}
	return out;
}

} // namespace agent
