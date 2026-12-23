/**************************************************************************/
/*  tool_dispatch_service.cpp                                             */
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

#include "tool_dispatch_service.h"

#include "agent_host.h"
#include "external/external_server.h"
#include "llm/llm_agent.h"
#include "llm/message_content_util.h"
#include "sandbox/sandbox.h"
#include "services/host_internal.h"
#include "visual/editor_presentation.h"
#include "visual/preview_service.h"

#include "core/agent_metrics.h"
#include "core/errors.h"
#include "core/io/json.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/tool.h"
#include "scene/scene_query.h"

namespace agent {

Dictionary ToolDispatchService::ui_command(const Dictionary &p_params) {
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
		return host->llm_new_chat(title_value.get_type() == Variant::STRING ? String(title_value) : String());
	}
	if (action == "select_chat" || action == "rename_chat" || action == "delete_chat") {
		String chat_id;
		Dictionary error = require_string("chat_id", false, chat_id);
		if (!error.is_empty()) {
			return error;
		}
		if (action == "select_chat") {
			return host->llm_select_chat(chat_id);
		}
		if (action == "delete_chat") {
			return host->llm_delete_chat(chat_id);
		}
		const Variant title_value = p_params.get("title", Variant());
		if (title_value.get_type() != Variant::STRING) {
			return invalid_param("title", "string", title_value);
		}
		return host->llm_rename_chat(chat_id, String(title_value));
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
		return host->llm_ask(prompt, session_value.get_type() == Variant::STRING ? String(session_value) : String(), images);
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
		return host->llm_fork(chat_id, message_index, prompt, images);
	}
	if (action == "cancel") {
		const Variant chat_value = p_params.get("chat_id", String());
		if (chat_value.get_type() != Variant::NIL && chat_value.get_type() != Variant::STRING) {
			return invalid_param("chat_id", "string", chat_value);
		}
		const String chat_id = chat_value.get_type() == Variant::STRING ? String(chat_value).strip_edges() : String();
		return chat_id.is_empty() ? host->llm_cancel() : host->llm_cancel_chat(chat_id);
	}
	if (action == "retry_plan") {
		const Variant chat_value = p_params.get("chat_id", String());
		if (chat_value.get_type() != Variant::NIL && chat_value.get_type() != Variant::STRING) {
			return invalid_param("chat_id", "string", chat_value);
		}
		const String chat_id = chat_value.get_type() == Variant::STRING ? String(chat_value).strip_edges() : String();
		return host->llm_retry_failed_tools(chat_id);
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
			return call_id.is_empty() ? host->llm_retry_chat(chat_id) : host->llm_retry_tool_chat(chat_id, call_id, retry_args, override_args);
		}
		return call_id.is_empty() ? host->llm_retry() : host->llm_retry_tool(call_id, retry_args, override_args);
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
			return host->llm_approve_all(approve, reason, remember, preference);
		}
		const String chat_id = chat_value.get_type() == Variant::STRING ? String(chat_value).strip_edges() : String();
		if (!chat_id.is_empty()) {
			return host->llm_approve_chat(chat_id, approve, reason, remember, preference);
		}
		return host->llm_approve(approve, reason, remember, preference);
	}
	if (action == "forget_preference" || action == "clear_preferences") {
		const Variant chat_value = p_params.get("chat_id", String());
		if (chat_value.get_type() != Variant::NIL && chat_value.get_type() != Variant::STRING) {
			return invalid_param("chat_id", "string", chat_value);
		}
		const String chat_id = chat_value.get_type() == Variant::STRING ? String(chat_value).strip_edges() : String();
		if (action == "clear_preferences") {
			return host->llm_clear_preferences(chat_id);
		}
		String tool;
		Dictionary error = require_string("tool", false, tool);
		if (!error.is_empty()) {
			return error;
		}
		return host->llm_forget_preference(tool, chat_id);
	}
	if (action == "set_tier") {
		String tier;
		Dictionary error = require_string("tier", false, tier);
		if (!error.is_empty()) {
			return error;
		}
		return host->set_host_tier(tier);
	}
	if (action == "configure") {
		const Variant options_value = p_params.get("options", Variant());
		if (options_value.get_type() != Variant::DICTIONARY) {
			return invalid_param("options", "dictionary", options_value);
		}
		Dictionary result = host->llm_configure(Dictionary(options_value));
		// llm_configure returns describe(), which is a state dictionary rather
		// than a ToolResult. ui_command promises a uniform ok/code envelope.
		if (!result.has("ok")) {
			result["ok"] = true;
			result["code"] = "ok";
		}
		return result;
	}

	if (action == "clear_llm_cache") {
		return host->llm_cache_clear();
	}
	if (action == "llm_cache_stats") {
		return host->llm_cache_stats();
	}

	if (action == "reload_team_policy") {
		return host->team_policy_reload();
	}

	if (action == "reload_external_clients") {
		Dictionary result;
		if (host->external == nullptr || !host->external->is_listening()) {
			result["ok"] = false;
			result["code"] = "external_not_listening";
			return result;
		}
		if (host->external_clients_file.is_empty()) {
			result["ok"] = false;
			result["code"] = "not_configured";
			result["message"] = "start the bridge with --agent-external-clients-file to use per-client tokens";
			return result;
		}
		Dictionary clients;
		String clients_error;
		if (_load_external_clients_file(host->external_clients_file, clients, clients_error) != OK) {
			result["ok"] = false;
			result["code"] = "invalid_params";
			result["message"] = clients_error;
			return result;
		}
		result = host->external->reload_clients(clients);
		result["file"] = host->external_clients_file;
		return result;
	}

	if (action == "reload_external_tls") {
		Dictionary result;
		if (host->external == nullptr || !host->external->is_listening()) {
			result["ok"] = false;
			result["code"] = "external_not_listening";
			return result;
		}
		const bool reloaded = host->external->reload_tls();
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

ToolResult ToolDispatchService::_call_tool_in_session(const String &p_session_id, const StringName &p_name, const Dictionary &p_args, bool p_dry_run, bool p_legacy_confirmed, const String &p_confirm_token, int64_t p_timeout_ms, const String &p_call_id, const String &p_external_call_id, const String &p_chat_id, bool p_stage_writes) {
	const uint64_t started = Time::get_singleton()->get_ticks_usec();
	const String call_id = p_call_id.is_empty() ? host->_next_call_id() : p_call_id;

	AgentSession *session = host->_find_session(p_session_id);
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

	const ToolDef *def = host->registry.find(p_name);
	if (def == nullptr || !host->_tool_visible(*session, *def)) {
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

	const bool full_access = host->is_full_access();
	bool subagent_write = false;
	const bool child_orchestration = !full_access && !p_chat_id.is_empty() &&
			host->_is_subagent_chat(p_chat_id) && host->is_subagent_orchestration_tool(p_chat_id, String(p_name));
	if (!full_access && !p_chat_id.is_empty() && host->_is_subagent_chat(p_chat_id) &&
			!def->capability.ends_with(".read") && !child_orchestration) {
		Subagent *child = host->_find_subagent(p_chat_id);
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
	if (!full_access && host->team_policy.is_loaded() && !p_chat_id.is_empty()) {
		const Array roles = host->chat_team_roles(p_chat_id);
		if (!host->team_policy.allows(roles, String(p_name))) {
			Dictionary data;
			data["tool"] = String(p_name);
			data["roles"] = roles;
			data["role"] = roles.is_empty() ? String() : String(roles[0]);
			data["policy_path"] = host->team_policy.get_path();
			data["valid"] = host->team_policy.is_valid();
			data["fix"] = host->team_policy.is_valid()
					? "pick a role set that allows this tool, or update .agent/team_policy.json and call ui_command reload_team_policy"
					: "fix .agent/team_policy.json; an invalid policy denies every tool";
			return ToolResult::failure(err::POLICY_DENIED, "tool is not allowed by the project team policy", data);
		}
		String bad_path;
		if (!host->team_policy.allows_args(roles, String(p_name), p_args, bad_path)) {
			Dictionary data;
			data["tool"] = String(p_name);
			data["roles"] = roles;
			data["path"] = bad_path;
			data["policy_path"] = host->team_policy.get_path();
			data["fix"] = "stay inside the role's allow_paths/deny_paths for this tool argument, or update .agent/team_policy.json";
			return ToolResult::failure(err::POLICY_DENIED, "tool argument path is outside the project team policy", data);
		}
	}

	Dictionary validated;
	ToolResult validation_failure;
	if (!_validate_tool_args_or_failure(host->registry, *def, p_args, "correct argument '%s' and retry", validated, validation_failure)) {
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
		host->_prune_confirmations();
		HashMap<String, AgentHost::Confirmation *>::Iterator it = host->confirmations.find(p_confirm_token);
		AgentHost::Confirmation *confirmation = it ? it->value : nullptr;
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
		const String token = host->_issue_confirmation(session->id, String(p_name), args_digest(validated));
		Dictionary data;
		data["tool"] = String(p_name);
		data["session_id"] = session->id;
		data["child_id"] = p_chat_id;
		data["action"] = "team_write";
		data["confirm_token"] = token;
		data["expires_in_ms"] = 60000;
		data["scope_tools"] = host->subagent_write_tools(p_chat_id);
		data["scope_paths"] = host->subagent_write_paths(p_chat_id);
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

	const bool write_tool = host->_is_write_tool(*def) && !effective_dry_run;
	const String visual_chat = p_chat_id.is_empty() ? host->chat_store.active_id() : p_chat_id;
	const bool visual_capture = write_tool && host->editor_mode && !host->headless_mode && host->_captures_visual_preview(*def);
	if (visual_capture) {
		// A fast model can dispatch the next write before the deferred after-frame
		// timer fires. Capture the previous call now instead of dropping its
		// only "after" evidence, then start the new call with a clean slot.
		if (!host->visual_pending.is_empty()) {
			const String previous_chat = String(host->visual_pending.get("chat_id", visual_chat));
			const String previous_call = String(host->visual_pending.get("call_id", ""));
			const Dictionary late_after = PreviewService::capture_editor(previous_chat, previous_call, "after");
			const bool late_ok = String(late_after.get("status", "")) == "ok";
			for (int i = host->visual_history.size() - 1; i >= 0; i--) {
				if (String(host->visual_history[i].get("call_id", "")) != previous_call) {
					continue;
				}
				host->visual_history.write[i]["after"] = late_after;
				host->visual_history.write[i]["status"] = late_ok ? "ok" : "missing";
				break;
			}
			host->_save_visual_history();
			if (late_ok) {
				// The next write's "before" must be the previous write's result,
				// not the scene-open baseline.
				host->visual_baseline = late_after;
				host->visual_baseline_chat = previous_chat;
			}
			host->visual_pending = Dictionary();
			host->visual_after_frame = 0;
		}
		if (host->visual_chat_id != visual_chat || host->visual_history_chat != visual_chat) {
			host->_load_visual_history(visual_chat);
		}
		host->visual_chat_id = visual_chat;
		host->visual_pending = Dictionary();
		host->visual_after_frame = 0;
		Dictionary before;
		if (host->visual_baseline_chat == visual_chat && String(host->visual_baseline.get("status", "")) == "ok") {
			before = host->visual_baseline.duplicate(true);
		} else {
			before = PreviewService::capture_editor(visual_chat, call_id, "before");
		}
		host->visual_state["chat_id"] = visual_chat;
		host->visual_state["call_id"] = call_id;
		host->visual_state["tool"] = String(p_name);
		host->visual_state["undo_seq"] = 0;
		host->visual_state["before"] = before;
		host->visual_state["after"] = Dictionary();
		Dictionary history_entry;
		history_entry["chat_id"] = visual_chat;
		history_entry["call_id"] = call_id;
		history_entry["tool"] = String(p_name);
		history_entry["before"] = before;
		history_entry["after"] = Dictionary();
		history_entry["status"] = "pending";
		history_entry["undo_seq"] = 0;
		history_entry["at"] = int64_t(Time::get_singleton()->get_unix_time_from_system());
		host->visual_history.push_back(history_entry);
		while (host->visual_history.size() > 12) {
			host->visual_history.remove_at(0);
		}
		host->_save_visual_history();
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
	ctx.host = host;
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
		host->_record_touched_from_args(session->id, validated);
	}

	if (visual_capture && result.code == err::OK) {
		host->visual_pending["chat_id"] = visual_chat;
		host->visual_pending["call_id"] = call_id;
		host->visual_pending["undo_seq"] = int64_t(result.undo_seq);
		host->visual_state["undo_seq"] = int64_t(result.undo_seq);
		for (int i = host->visual_history.size() - 1; i >= 0; i--) {
			if (String(host->visual_history[i].get("call_id", "")) == call_id) {
				host->visual_history.write[i]["undo_seq"] = int64_t(result.undo_seq);
				break;
			}
		}
		const Engine *engine = Engine::get_singleton();
		host->visual_after_frame = (engine != nullptr ? engine->get_process_frames() : 0) + 2;
	} else if (visual_capture && result.code != err::OK) {
		for (int i = host->visual_history.size() - 1; i >= 0; i--) {
			if (String(host->visual_history[i].get("call_id", "")) == call_id) {
				host->visual_history.write[i]["status"] = "failed";
				host->visual_history.write[i]["error"] = String(result.code);
				break;
			}
		}
	}
	if (visual_capture) {
		host->_save_visual_history();
	}
	if (host->editor_mode && !host->headless_mode && result.code == err::OK && String(p_name) == "scene.open") {
		// The scene switch invalidates the previous baseline. Capture immediately
		// (the viewport usually already holds the old scene) and refresh once the
		// new scene has drawn.
		Dictionary baseline = PreviewService::capture_editor(visual_chat, "baseline", "before");
		if (String(baseline.get("status", "")) == "ok") {
			host->visual_baseline = baseline;
			host->visual_baseline_chat = visual_chat;
		}
		host->visual_baseline_pending = true;
		host->visual_baseline_chat = visual_chat;
		const Engine *engine = Engine::get_singleton();
		host->visual_baseline_frame = (engine != nullptr ? engine->get_process_frames() : 0) + 1;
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
		const String token = host->_issue_confirmation(session->id, String(p_name), args_digest(validated));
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
	host->_finalize_tool_call(*session, p_name, validated, result, dispatch_us, elapsed_us, now_ms, effective_dry_run, p_external_call_id, p_chat_id);
	return result;
}

void ToolDispatchService::_finalize_tool_call(AgentSession &p_session, const StringName &p_name, const Dictionary &p_args, ToolResult &r_result, int64_t p_dispatch_us, int64_t p_elapsed_us, uint64_t p_started_ms, bool p_dry_run, const String &p_external_call_id, const String &p_chat_id) {
	r_result.elapsed_ms = p_elapsed_us / 1000;
	host->task_store.record_tool_result(p_session.id, String(p_name), p_args, r_result);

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

	host->call_count++;
#ifdef TOOLS_ENABLED
	// A finished tool changes what the workbench shows: the task step it matched,
	// the recent call row, the audit trail. Waiting for the coarse tick made the
	// panel trail the result by up to half a second, which read as a UI that
	// never caught up during fast tool bursts. Ask for a refresh on the next frame.
	host->dock_last_refresh_ms = 0;
#endif
	host->call_times_us.push_back(p_dispatch_us);
	if (host->call_times_us.size() > 512) {
		host->call_times_us.remove_at(0);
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
	host->_record_audit(audit_entry);

	Dictionary event_data;
	event_data["call_id"] = r_result.call_id;
	event_data["session_id"] = p_session.id;
	event_data["tool"] = String(p_name);
	event_data["ok"] = r_result.ok;
	event_data["code"] = r_result.code;
	event_data["elapsed_ms"] = int64_t(p_elapsed_us / 1000);
	event_data["undo_seq"] = int64_t(r_result.undo_seq);
	event_data["dry_run"] = p_dry_run;
	host->emit_event("tool", event_data);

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
	host->last_call = call;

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
	host->recent_calls.push_back(recent);
	if (host->recent_calls.size() > 64) {
		host->recent_calls.remove_at(0);
	}
}

} // namespace agent
