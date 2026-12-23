/**************************************************************************/
/*  team_service.cpp                                                      */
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

#include "team_service.h"

#include "agent_host.h"
#include "llm/llm_agent.h"
#include "llm/message_content_util.h"

#include "core/agent_metrics.h"
#include "core/agent_prompt.h"
#include "core/errors.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/tool.h"
#include "servers/display/display_server.h"

namespace agent {

namespace {

static uint64_t _wall_ms() {
	const Time *time = Time::get_singleton();
	return time == nullptr ? 0 : uint64_t(time->get_unix_time_from_system() * 1000.0);
}

// Copied from agent_host.cpp's anonymous namespace (team code depends on both).
static String _team_status_label(const String &p_status) {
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

constexpr int kMinWriteChildSteps = 16;

String _readonly_scope_note() {
	return agent_prompt("这个成员是只读的：它的工具列表按写权限过滤过，它说“没有写工具”只说明它的授权，不说明系统能力。需要落盘就用 write=true 重新派。",
			"This member is read-only: its tool list is filtered by its grant, so \"no write tools\" describes its permissions, not the system. Dispatch again with write=true when files must land.");
}

} // namespace

Array TeamService::chat_team_roles(const String &p_chat_id) const {
	HashMap<String, Array>::ConstIterator sub = host->subagent_roles.find(p_chat_id);
	if (sub) {
		return sub->value.duplicate();
	}
	if (!host->team_policy.is_loaded()) {
		return Array();
	}
	return host->team_policy.resolve_roles(host->chat_store.roles_of(p_chat_id));
}

String TeamService::chat_team_role(const String &p_chat_id) const {
	const Array roles = host->chat_team_roles(p_chat_id);
	return roles.is_empty() ? String() : String(roles[0]);
}

AgentHost::Subagent *TeamService::_find_subagent(const String &p_child_id) const {
	HashMap<String, Subagent *>::ConstIterator it = host->subagents.find(p_child_id);
	return it ? it->value : nullptr;
}

bool TeamService::_subagent_owned_by_chat(const String &p_chat_id, const Subagent *p_sub) const {
	if (p_sub == nullptr || p_chat_id.is_empty()) {
		return false;
	}
	// The direct parent owns its child; the real root chat owns every
	// descendant, so Workbench can show and cancel the whole tree.
	return p_sub->parent_chat_id == p_chat_id || p_sub->root_chat_id == p_chat_id;
}

bool TeamService::_is_subagent_chat(const String &p_chat_id) const {
	return !p_chat_id.is_empty() && host->subagents.has(p_chat_id);
}

void TeamService::_destroy_subagent(const String &p_child_id) {
	Subagent *sub = host->_find_subagent(p_child_id);
	if (sub == nullptr) {
		return;
	}
	// Destroy descendants first: their parent pointer is about to disappear.
	Vector<String> children;
	for (const KeyValue<String, Subagent *> &E : host->subagents) {
		if (E.value != nullptr && E.value->parent_chat_id == p_child_id) {
			children.push_back(E.key);
		}
	}
	for (int i = 0; i < children.size(); i++) {
		host->_destroy_subagent(children[i]);
	}
	if (sub->agent != nullptr) {
		host->_absorb_subagent_usage(sub);
		sub->agent->cancel();
		memdelete(sub->agent);
		sub->agent = nullptr;
	}
	host->subagent_roles.erase(p_child_id);
	host->subagents.erase(p_child_id);
	memdelete(sub);
	host->subagent_revision++;
}

void TeamService::_cancel_subagents_for_chat(const String &p_chat_id, const String &p_reason) {
	Vector<String> ids;
	for (const KeyValue<String, Subagent *> &E : host->subagents) {
		if (E.value != nullptr && (E.value->parent_chat_id == p_chat_id || E.value->root_chat_id == p_chat_id) &&
				(E.value->status == "running" || E.value->status == "pausing" || E.value->status == "paused")) {
			ids.push_back(E.key);
		}
	}
	for (int i = 0; i < ids.size(); i++) {
		Subagent *sub = host->_find_subagent(ids[i]);
		if (sub == nullptr) {
			continue;
		}
		host->_finish_cancelled_subagent(sub, p_reason);
	}
	host->_cancel_queued_team_tasks(p_chat_id, p_reason);
	host->team_dispatch_pending.erase(p_chat_id);
}

void TeamService::_finish_cancelled_subagent(Subagent *p_sub, const String &p_reason) {
	if (p_sub == nullptr) {
		return;
	}
	if (p_sub->agent != nullptr) {
		host->_absorb_subagent_usage(p_sub);
		p_sub->agent->cancel();
	}
	p_sub->status = "cancelled";
	p_sub->error = p_reason.is_empty() ? "cancelled by parent" : p_reason;
	p_sub->ended_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
	host->subagent_revision++;
	host->_record_team_task_finished(p_sub);
}

void TeamService::_configure_llm_agents_for_route(const String &p_route, const Dictionary &p_options) {
	for (const KeyValue<String, LlmAgent *> &E : host->llm_agents) {
		if (E.value == nullptr) {
			continue;
		}
		const String chat_provider = host->chat_store.provider_of(E.key);
		if (!chat_provider.is_empty() && chat_provider != p_route) {
			continue;
		}
		E.value->configure(p_options);
		const String chat_model = host->chat_store.model_of(E.key);
		if (!chat_model.is_empty()) {
			Dictionary model_option;
			model_option["model"] = chat_model;
			E.value->configure(model_option);
		}
		const String chat_effort = host->chat_store.reasoning_effort_of(E.key);
		if (!chat_effort.is_empty()) {
			Dictionary effort_option;
			effort_option["reasoning_effort"] = chat_effort;
			E.value->configure(effort_option);
		}
	}
}

void TeamService::_absorb_subagent_usage(Subagent *p_sub) {
	if (p_sub == nullptr || p_sub->agent == nullptr) {
		return;
	}
	Subagent *parent_sub = host->_find_subagent(p_sub->parent_chat_id);
	LlmAgent *parent = parent_sub != nullptr ? parent_sub->agent : nullptr;
	if (parent == nullptr) {
		LlmAgent **parent_slot = host->llm_agents.getptr(p_sub->parent_chat_id);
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

void TeamService::_resume_deferred_team_writes() {
	if (host->deferred_team_writes.is_empty()) {
		return;
	}
	const Vector<String> pending = host->deferred_team_writes;
	host->deferred_team_writes.clear();
	for (const String &child_id : pending) {
		Subagent *sub = host->_find_subagent(child_id);
		if (sub == nullptr || sub->agent == nullptr || sub->status != "running") {
			continue;
		}
		sub->agent->resume_team_write();
		host->subagent_revision++;
	}
}

Dictionary TeamService::_team_state_for_chat(const String &p_chat_id) const {
	return host->chat_store.team_state_of(p_chat_id);
}

bool TeamService::_validate_team_lead_request(const String &p_parent_chat, const Dictionary &p_roster, const String &p_action, Array &r_parent_roles, Dictionary &r_failure) {
	r_parent_roles = host->chat_team_roles(p_parent_chat);
	if (r_parent_roles.has("orchestrator")) {
		return true;
	}
	Dictionary data;
	data["parent_roles"] = r_parent_roles;
	data["lead_role"] = p_roster.get("lead_role", "");
	r_failure = ToolResult::failure(err::POLICY_DENIED, vformat("only the orchestrator role can %s", p_action), data).to_dictionary();
	return false;
}

Array TeamService::_team_history_for_chat(const String &p_chat_id) const {
	const Dictionary state = host->_team_state_for_chat(p_chat_id);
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

Array TeamService::_team_queue_for_chat(const String &p_chat_id) const {
	const Dictionary state = host->_team_state_for_chat(p_chat_id);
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

bool TeamService::_team_auto_resume_for_chat(const String &p_chat_id) const {
	const Dictionary state = host->_team_state_for_chat(p_chat_id);
	return bool(state.get("auto_resume", true));
}

String TeamService::_new_team_task_id() {
	host->team_task_counter++;
	return "task-" + itos(int64_t(_wall_ms())) + "-" + itos(int64_t(host->team_task_counter));
}

void TeamService::_schedule_team_dispatch(const String &p_chat_id) {
	if (!p_chat_id.is_empty()) {
		host->team_dispatch_pending.insert(p_chat_id);
	}
}

String TeamService::_team_task_prompt(const String &p_role, const String &p_task, bool p_write, const Array &p_write_tools, const Array &p_write_paths) const {
	const String team_name = team_name_for_preset(host->team_policy.get_preset());
	const String lead_role = host->team_policy.has_role("orchestrator") ? String("orchestrator") : host->team_policy.get_default_role();
	const String lead_label = String(host->team_policy.role_summary(lead_role).get("label", host->team_policy.role_label(lead_role)));
	const Dictionary role_info = host->team_policy.role_summary(p_role);
	const String label = String(role_info.get("label", host->team_policy.role_label(p_role)));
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
	const bool full_access = host->is_full_access();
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
	String standard = host->team_policy.role_standard(p_role).strip_edges();
	if (standard.is_empty()) {
		standard = agent_prompt("结论能落到真实工具结果或文件/行；改动最小可回退；区分事实、推断和未验证项。",
				"Conclusions must land on real tool results or file/line evidence; keep changes minimal and reversible; separate facts, inferences, and unverified items.");
	}
	standard = standard.trim_suffix(agent_prompt("。", ".")).strip_edges();
	const String action_text = full_access
			? agent_prompt("请直接推进实现与验证，不要停在建议。", "Proceed directly with implementation and verification; do not stop at suggestions.")
			: (p_write ? agent_prompt("请按白名单完成改动并回读验证，不要越权或绕行。", "Complete the change within the whitelist and read it back to verify; do not exceed or bypass it.")
					   : agent_prompt("请只读检查，结论必须有证据，不要修改文件或执行写工具。", "Perform a read-only inspection; every conclusion needs evidence; do not modify files or run write tools."));
	const String work_mode_text = host->work_mode_prompt();
	return work_mode_text + "\n" + vformat(agent_prompt("你是“%s”的%s。\n职责：%s。\n完成标准：%s。\n工作方法：先读现状和约束，遵循项目现有结构、命名与风格；不能把“调用了工具”当成“已经生效”。\n%s\n%s\n报告要求：结论先行，列出实际使用的工具证据、改动或发现、验证命令与结果、未验证项和风险；最后给负责人（%s）下一步建议。\n\n任务：\n%s", "You are %2$s on \"%1$s\".\nRole: %3$s.\nDefinition of done: %4$s.\nMethod: read the current state and constraints first; follow the project's existing structure, naming, and style; do not treat \"I called a tool\" as \"it took effect\".\n%5$s\n%6$s\nReport: lead with the conclusion; list the tool evidence actually used, changes or findings, verification commands and results, unverified items and risks; end with next steps for the lead (%7$s).\n\nTask:\n%8$s"), team_name, label, role_description.is_empty() ? agent_prompt("按角色策略完成本职能", "Fulfill this function according to the role policy.") : role_description, standard, mode_text, action_text, lead_label, p_task);
}

Dictionary TeamService::_start_queued_team_task(const String &p_chat_id, const String &p_task_id) {
	Dictionary state = host->_team_state_for_chat(p_chat_id);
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
	if (role.is_empty() || role == "orchestrator" || role == "admin" || (host->team_policy.is_loaded() && !host->team_policy.has_role(role))) {
		task["status"] = "failed";
		task["error"] = TTR("The role for this queued task is no longer available.");
		task["ended_ms"] = int64_t(_wall_ms());
		tasks[index] = task;
		state["tasks"] = tasks;
		host->chat_store.set_team_state(p_chat_id, state);
		// Team task lifecycle rows are crash-recovery state: bypass the ChatStore coalescing
		// window so a process kill right after spawn/enqueue still projects as interrupted.
		host->chat_store.flush();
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
	const String prompt = host->_team_task_prompt(role, display_task, write, write_tools, write_paths);
	String session_id = String(task.get("session_id", ""));
	if (host->_find_session(session_id) == nullptr) {
		session_id = host->default_session_id;
	}
	Array child_roles;
	child_roles.push_back(role);
	Dictionary spawned = host->llm_subagent_spawn(p_chat_id, session_id, prompt, child_roles,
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
		host->chat_store.set_team_state(p_chat_id, state);
		// Team task lifecycle rows are crash-recovery state: bypass the ChatStore coalescing
		// window so a process kill right after spawn/enqueue still projects as interrupted.
		host->chat_store.flush();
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
	host->chat_store.set_team_state(p_chat_id, state);
	// Team task lifecycle rows are crash-recovery state: bypass the ChatStore coalescing
	// window so a process kill right after spawn/enqueue still projects as interrupted.
	host->chat_store.flush();

	Dictionary started;
	started["ok"] = true;
	started["task_id"] = p_task_id;
	started["child_id"] = String(spawned.get("child_id", ""));
	started["role"] = role;
	started["label"] = String(task.get("role_label", host->team_policy.role_label(role)));
	started["task"] = String(task.get("task", ""));
	started["display_task"] = display_task;
	started["status"] = "running";
	return started;
}

Array TeamService::_dispatch_team_queue(const String &p_chat_id) {
	Array started;
	if (p_chat_id.is_empty() || !host->_chat_exists(p_chat_id)) {
		host->team_dispatch_pending.erase(p_chat_id);
		return started;
	}
	if (!host->_team_auto_resume_for_chat(p_chat_id)) {
		host->team_dispatch_pending.erase(p_chat_id);
		return started;
	}
	if (host->llm == nullptr || host->llm_config_cache.is_empty() || !bool(Dictionary(host->llm_config_cache).get("enabled", true))) {
		return started;
	}
	int running = 0;
	for (const KeyValue<String, Subagent *> &E : host->subagents) {
		if (E.value != nullptr && E.value->parent_chat_id == p_chat_id && E.value->status == "running") {
			running++;
		}
	}
	while (running < 4) {
		const Dictionary state = host->_team_state_for_chat(p_chat_id);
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
			host->team_dispatch_pending.erase(p_chat_id);
			break;
		}
		const Dictionary result = host->_start_queued_team_task(p_chat_id, next_id);
		if (bool(result.get("ok", false))) {
			started.push_back(result);
			running++;
			continue;
		}
		if (bool(result.get("queued", false))) {
			break;
		}
	}
	if (host->_team_queue_for_chat(p_chat_id).is_empty()) {
		host->team_dispatch_pending.erase(p_chat_id);
	}
	return started;
}

void TeamService::_dispatch_team_queues() {
	if (host->team_dispatch_pending.is_empty()) {
		return;
	}
	Vector<String> chats;
	for (const String &chat_id : host->team_dispatch_pending) {
		chats.push_back(chat_id);
	}
	for (int i = 0; i < chats.size(); i++) {
		host->_dispatch_team_queue(chats[i]);
	}
}

int TeamService::_cancel_queued_team_tasks(const String &p_chat_id, const String &p_reason, const String &p_task_id) {
	Dictionary state = host->_team_state_for_chat(p_chat_id);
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
		host->chat_store.set_team_state(p_chat_id, state);
		// Team task lifecycle rows are crash-recovery state: bypass the ChatStore coalescing
		// window so a process kill right after spawn/enqueue still projects as interrupted.
		host->chat_store.flush();
	}
	if (host->_team_queue_for_chat(p_chat_id).is_empty()) {
		host->team_dispatch_pending.erase(p_chat_id);
	}
	return cancelled;
}

void TeamService::_record_team_task_started(const String &p_chat_id, const Dictionary &p_child) {
	const String child_id = String(p_child.get("child_id", ""));
	if (child_id.is_empty()) {
		return;
	}
	Dictionary state = host->_team_state_for_chat(p_chat_id);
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
	host->chat_store.set_team_state(p_chat_id, state);
	// Team task lifecycle rows are crash-recovery state: bypass the ChatStore coalescing
	// window so a process kill right after spawn/enqueue still projects as interrupted.
	host->chat_store.flush();
}

void TeamService::_record_team_task_finished(const Subagent *p_sub) {
	if (p_sub == nullptr || p_sub->parent_chat_id.is_empty() || p_sub->status == "running") {
		return;
	}
	Dictionary state = host->_team_state_for_chat(p_sub->parent_chat_id);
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
	host->chat_store.set_team_state(p_sub->parent_chat_id, state);
	// Team task lifecycle rows are crash-recovery state: bypass the ChatStore coalescing
	// window so a process kill right after spawn/enqueue still projects as interrupted.
	host->chat_store.flush();
}

void TeamService::_restore_team_history() {
	const Array chats = host->chat_store.list_chats();
	for (int i = 0; i < chats.size(); i++) {
		if (chats[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const String chat_id = String(Dictionary(chats[i]).get("id", ""));
		if (chat_id.is_empty()) {
			continue;
		}
		Dictionary state = host->chat_store.team_state_of(chat_id);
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
			host->chat_store.set_team_state(chat_id, state);
			// Team task lifecycle rows are crash-recovery state: bypass the ChatStore coalescing
			// window so a process kill right after spawn/enqueue still projects as interrupted.
			host->chat_store.flush();
		}
		if (has_queue && auto_resume) {
			host->_schedule_team_dispatch(chat_id);
		}
	}
}

void TeamService::_poll_subagents() {
	for (const KeyValue<String, Subagent *> &E : host->subagents) {
		host->_poll_one_subagent(E.value);
	}
}

void TeamService::_poll_one_subagent(Subagent *sub) {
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
	host->_absorb_subagent_usage(sub);
	if (sub->agent->is_paused()) {
		if (sub->status != "paused") {
			sub->status = "paused";
			sub->paused_at_ms = now_ms;
			host->subagent_revision++;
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
		host->subagent_revision++;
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
		host->subagent_revision++;
		host->_record_team_task_finished(sub);
	} else if (phase == "failed") {
		sub->status = "failed";
		const String child_error = sub->agent->error_text();
		sub->error = child_error.is_empty() ? String("subagent failed") : child_error;
		sub->ended_ms = now_ms;
		host->subagent_revision++;
		host->_record_team_task_finished(sub);
	} else if (now_ms >= sub->started_ms + sub->timeout_ms) {
		sub->agent->cancel();
		sub->status = "timeout";
		sub->error = "subagent exceeded " + itos(int64_t(sub->timeout_ms)) + " ms";
		sub->ended_ms = now_ms;
		host->subagent_revision++;
		host->_record_team_task_finished(sub);
	}
}

Dictionary TeamService::llm_subagent_spawn(const String &p_chat_id, const String &p_session_id, const String &p_task, const Array &p_roles, int p_max_steps, int64_t p_timeout_ms, bool p_team_mode, bool p_write_enabled, const Array &p_write_tools, const Array &p_write_paths, const String &p_display_task) {
	const String parent_chat = p_chat_id.is_empty() ? host->chat_active_id() : p_chat_id;
	Subagent *parent_sub = host->_find_subagent(parent_chat);
	// A child chat id is synthetic and never appears in ChatStore. Resolve the
	// real chat through the tree so a grandchild can still be accounted and
	// cancelled with the root conversation.
	const String root_chat = parent_sub != nullptr ? parent_sub->root_chat_id : parent_chat;
	const int child_depth = parent_sub != nullptr ? parent_sub->depth + 1 : 1;
	const bool full_access = host->is_full_access();
	if (parent_chat.is_empty() || root_chat.is_empty() || !host->_chat_exists(root_chat)) {
		return ToolResult::failure(err::PRECONDITION_FAILED, "parent chat was not found").to_dictionary();
	}
	if (child_depth > host->SUBAGENT_MAX_DEPTH) {
		Dictionary data;
		data["parent_chat_id"] = parent_chat;
		data["depth"] = child_depth;
		data["max_depth"] = host->SUBAGENT_MAX_DEPTH;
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
	for (const KeyValue<String, Subagent *> &E : host->subagents) {
		if (E.value != nullptr && E.value->parent_chat_id == parent_chat && E.value->status == "running") {
			running++;
		}
	}
	if (running >= 4) {
		return ToolResult::failure(err::BUSY, "at most 4 subagents may run for one parent chat").to_dictionary();
	}
	if (host->subagents.size() >= 32) {
		return ToolResult::failure(err::BUSY, "the host subagent limit is 32; cancel or wait for old children").to_dictionary();
	}

	const Array parent_roles = host->chat_team_roles(parent_chat);
	const bool team_lead = p_team_mode && parent_roles.has("orchestrator");
	Array child_roles;
	if (!full_access && host->team_policy.is_loaded()) {
		if (!host->team_policy.allows(parent_roles, "agent.spawn")) {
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
				if (role.is_empty() || !host->team_policy.has_role(role)) {
					Dictionary data;
					data["role"] = role;
					data["available"] = host->team_policy.describe().get("roles", Array());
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
			const ToolDef *write_def = host->registry.find(StringName(tool_name));
			if (tool_name.is_empty() || write_def == nullptr) {
				Dictionary data;
				data["tool"] = tool_name;
				return ToolResult::failure(err::INVALID_PARAMS, "unknown write tool in child scope", data).to_dictionary();
			}
			if (tool_name.begins_with("agent.") || !host->_is_write_tool(*write_def)) {
				Dictionary data;
				data["tool"] = tool_name;
				data["fix"] = "write_tools may only contain workspace/scene/resource/git/editor write tools";
				return ToolResult::failure(err::POLICY_DENIED, "child scope only accepts write tools", data).to_dictionary();
			}
			if (!full_access && host->team_policy.is_loaded() && !host->team_policy.allows(child_roles, tool_name)) {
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

	AgentSession *session = host->_find_session(p_session_id.is_empty() ? host->default_session_id : p_session_id);
	if (session == nullptr) {
		return ToolResult::failure(err::NOT_FOUND, "parent session was not found").to_dictionary();
	}
	if (!host->llm_config_cache.is_empty() && !bool(Dictionary(host->llm_config_cache).get("enabled", true))) {
		return ToolResult::failure(err::UNSUPPORTED, "LLM loop is disabled").to_dictionary();
	}

	const String child_id = "sub-" + itos(int64_t(++host->subagent_counter));
	LlmAgent *child = memnew(LlmAgent(host, &host->llm_cache));
	Dictionary child_config = host->llm_config_cache.duplicate(true);
	child_config["max_steps"] = p_max_steps;
	LlmAgent *parent_agent = parent_sub != nullptr ? parent_sub->agent : nullptr;
	if (parent_agent == nullptr) {
		LlmAgent **parent_slot = host->llm_agents.getptr(parent_chat);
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
	const bool child_can_spawn = child_roles.has("orchestrator") && child_depth < host->SUBAGENT_MAX_DEPTH;
	child->prepare_subagent(child_id, p_write_enabled, normalized_write_tools, normalized_write_paths, child_depth, child_can_spawn);
	// Register the child role before the first request: LlmAgent::_build_tools()
	// resolves the synthetic chat id through subagent_roles, and the initial SSE
	// request must already carry the requested child role, not the default role.
	host->subagent_roles[child_id] = child_roles.duplicate();
	Dictionary started = child->ask(p_task, session->id, true);
	if (!bool(started.get("ok", false))) {
		const String code = String(started.get("code", "subagent_start_failed"));
		const String message = String(started.get("message", "could not start subagent"));
		host->subagent_roles.erase(child_id);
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
	host->subagents[child_id] = sub;
	host->subagent_revision++;
	host->_refresh_dock();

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

Dictionary TeamService::llm_subagent_wait(const String &p_chat_id, const String &p_child_id) const {
	const String parent_chat = p_chat_id.is_empty() ? host->chat_active_id() : p_chat_id;
	Subagent *sub = host->_find_subagent(p_child_id);
	if (!host->_subagent_owned_by_chat(parent_chat, sub)) {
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
	out["can_spawn"] = host->subagent_can_spawn(sub->id);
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
		out["budget_note"] = TTR("This member used up its {v}-step budget and only wrote a wrap-up: nothing it reports may be treated as a finished task. Give the work more steps or cut it into smaller tasks.").format(Dictionary({ { "v", sub->max_steps } }));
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
			out["message"] = TTR("The member is waiting at the approval gate: {v}. Approve with agent.team action=approve child_id={v1} (or reject with approve=false) before it continues.").format(Dictionary({ { "v", String(pending.get("tool", "")) }, { "v1", sub->id } }));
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

Dictionary TeamService::llm_subagent_wait_for(const String &p_chat_id, const String &p_child_id, int p_timeout_ms) {
	const String parent_chat = p_chat_id.is_empty() ? host->chat_active_id() : p_chat_id;
	Subagent *first = host->_find_subagent(p_child_id);
	if (!host->_subagent_owned_by_chat(parent_chat, first) || first == nullptr) {
		return host->llm_subagent_wait(parent_chat, p_child_id);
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
		const Dictionary snapshot = host->llm_subagent_wait(parent_chat, p_child_id);
		Subagent *sub = host->_find_subagent(p_child_id);
		if (!host->_subagent_owned_by_chat(parent_chat, sub) || sub == nullptr) {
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
		host->_poll_one_subagent(sub);
		if (OS::get_singleton() != nullptr) {
			OS::get_singleton()->delay_usec(20000);
		}
	}
}

Dictionary TeamService::llm_subagent_cancel(const String &p_chat_id, const String &p_child_id, const String &p_reason) {
	const String parent_chat = p_chat_id.is_empty() ? host->chat_active_id() : p_chat_id;
	Subagent *sub = host->_find_subagent(p_child_id);
	if (!host->_subagent_owned_by_chat(parent_chat, sub)) {
		return ToolResult::failure(err::NOT_FOUND, "subagent was not found for this parent chat").to_dictionary();
	}
	if (sub->status == "running" || sub->status == "pausing" || sub->status == "paused") {
		host->_cancel_subagents_for_chat(sub->id, p_reason.is_empty() ? "parent subagent cancelled" : p_reason);
		host->_finish_cancelled_subagent(sub, p_reason);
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

Dictionary TeamService::llm_subagent_pause(const String &p_chat_id, const String &p_child_id) {
	const String parent_chat = p_chat_id.is_empty() ? host->chat_active_id() : p_chat_id;
	Subagent *sub = host->_find_subagent(p_child_id);
	if (!host->_subagent_owned_by_chat(parent_chat, sub)) {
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
	host->subagent_revision++;
	Dictionary out = result.duplicate(true);
	out["child_id"] = sub->id;
	out["status"] = sub->status;
	return out;
}

Dictionary TeamService::llm_subagent_resume(const String &p_chat_id, const String &p_child_id) {
	const String parent_chat = p_chat_id.is_empty() ? host->chat_active_id() : p_chat_id;
	Subagent *sub = host->_find_subagent(p_child_id);
	if (!host->_subagent_owned_by_chat(parent_chat, sub)) {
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
	host->subagent_revision++;
	Dictionary out = result.duplicate(true);
	out["child_id"] = sub->id;
	out["status"] = sub->status;
	return out;
}

Array TeamService::llm_subagents(const String &p_chat_id) const {
	const String parent_chat = p_chat_id.is_empty() ? host->chat_active_id() : p_chat_id;
	Array out;
	for (const KeyValue<String, Subagent *> &E : host->subagents) {
		Subagent *sub = E.value;
		if (!host->_subagent_owned_by_chat(parent_chat, sub)) {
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
		item["can_spawn"] = host->subagent_can_spawn(sub->id);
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

Array TeamService::subagent_write_tools(const String &p_child_id) const {
	Subagent *sub = host->_find_subagent(p_child_id);
	return sub == nullptr ? Array() : sub->write_tools.duplicate();
}

Array TeamService::subagent_write_paths(const String &p_child_id) const {
	Subagent *sub = host->_find_subagent(p_child_id);
	return sub == nullptr ? Array() : sub->write_paths.duplicate();
}

Dictionary TeamService::llm_team_roster(const String &p_chat_id) const {
	const String parent_chat = p_chat_id.is_empty() ? host->chat_active_id() : p_chat_id;
	if (!host->team_policy.is_loaded()) {
		Dictionary data;
		data["fix"] = "create .agent/team_policy.json at the project root";
		// G294: "unsupported" with no route out made a real model retry team
		// queries and then spend a whole 16k-token budget thinking about it.
		// Say plainly that single-agent mode is fine.
		data["hint"] = TTR("This project has no team policy; single-agent mode does not need role selection. Call the concrete tools directly and do not retry agent.team.");
		return ToolResult::failure(err::UNSUPPORTED, "no team policy is configured for this project", data).to_dictionary();
	}
	if (!host->team_policy.is_valid()) {
		Dictionary data;
		data["error"] = host->team_policy.get_error();
		data["path"] = host->team_policy.get_path();
		return ToolResult::failure(err::PRECONDITION_FAILED, "team policy is invalid", data).to_dictionary();
	}
	if (parent_chat.is_empty() || !host->_chat_exists(parent_chat)) {
		return ToolResult::failure(err::PRECONDITION_FAILED, "parent chat was not found").to_dictionary();
	}

	const String lead_role = host->team_policy.has_role("orchestrator") ? String("orchestrator") : host->team_policy.get_default_role();
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["preset"] = host->team_policy.get_preset();
	out["team_name"] = team_name_for_preset(host->team_policy.get_preset());
	out["policy_path"] = host->team_policy.get_path();
	out["lead_role"] = lead_role;
	out["lead"] = host->team_policy.role_summary(lead_role);

	Array members;
	const Vector<TeamPolicy::Role> &roles = host->team_policy.get_roles();
	for (int i = 0; i < roles.size(); i++) {
		const String role_name = roles[i].name;
		if (role_name == lead_role || role_name == "admin") {
			continue;
		}
		members.push_back(host->team_policy.role_summary(role_name));
	}
	out["members"] = members;
	out["member_count"] = members.size();
	out["children"] = host->llm_subagents(parent_chat);
	const Array history = host->_team_history_for_chat(parent_chat);
	const Array queue = host->_team_queue_for_chat(parent_chat);
	out["history"] = history;
	out["queue"] = queue;
	out["auto_resume"] = host->_team_auto_resume_for_chat(parent_chat);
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
	summary["auto_resume"] = host->_team_auto_resume_for_chat(parent_chat);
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

Dictionary TeamService::llm_team_status(const String &p_chat_id) const {
	return host->llm_team_roster(p_chat_id);
}

Dictionary TeamService::llm_team_approve(const String &p_chat_id, const String &p_child_id, bool p_approve, const String &p_reason, const String &p_actor) {
	const String parent_chat = p_chat_id.is_empty() ? host->chat_active_id() : p_chat_id;
	Subagent *sub = host->_find_subagent(p_child_id);
	if (!host->_subagent_owned_by_chat(parent_chat, sub)) {
		return ToolResult::failure(err::NOT_FOUND, "subagent was not found for this parent chat").to_dictionary();
	}
	const Array parent_roles = host->chat_team_roles(parent_chat);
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
			host->deferred_team_writes.push_back(sub->id);
		} else {
			sub->writes_rejected++;
		}
		sub->last_approval_actor = actor;
		host->subagent_revision++;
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

Dictionary TeamService::llm_team_report(const String &p_chat_id) const {
	const Dictionary roster = host->llm_team_roster(p_chat_id);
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
		const String label = host->team_policy.role_label(role);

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

	String report = TTR("Team summary\nTeam: {team_name}\nLead: {lead_label}\nMembers: {v2} | running {running} | done {done} | failed {failed} | cancelled {cancelled} | queued {v7} | writes pending {writes_pending}\n").format(Dictionary({ { "team_name", team_name }, { "lead_label", lead_label }, { "v2", members.size() }, { "running", running }, { "done", done }, { "failed", failed }, { "cancelled", cancelled }, { "v7", queue.size() }, { "writes_pending", writes_pending } }));
	report += auto_resume ? TTR("Auto-resume: on (idle members pick up the queue)\n") : TTR("Auto-resume: off (the queue is kept until enabled)\n");
	if (members.is_empty()) {
		report += queue.is_empty()
				? TTR("\nThe team has no members yet. Have the lead ({lead_label}) form one with agent.team action=spawn.\n").format(Dictionary({ { "lead_label", lead_label } }))
				: TTR("\nThe team has no running members and {v} queued task(s); the lead picks them up when auto-resume is on.\n").format(Dictionary({ { "v", queue.size() } }));
	} else {
		for (int i = 0; i < members.size(); i++) {
			const Dictionary item = members[i];
			const int elapsed_ms = int(item.get("elapsed_ms", 0));
			const String elapsed_text = elapsed_ms >= 100 ? TTR("{seconds} s").format(Dictionary({ { "seconds", String::num(double(elapsed_ms) / 1000.0, 1) } })) : TTR("<0.1 s");
			const bool write_enabled = bool(item.get("write_enabled", false));
			report += TTR("\n[{v}] {v1}{v2} | {v3}/{v4} steps | {v5} tool calls | {elapsed_text}\nTask: {v7}\nResult and evidence: {v8}\n").format(Dictionary({ { "v", String(item.get("role_label", "")) }, { "v1", write_enabled ? TTR("write access | ") : TTR("read-only | ") }, { "v2", String(item.get("status_label", "")) }, { "v3", int(item.get("steps", 0)) }, { "v4", int(item.get("max_steps", 0)) }, { "v5", int(item.get("tool_call_count", 0)) }, { "elapsed_text", elapsed_text }, { "v7", String(item.get("display_task", item.get("task", ""))) }, { "v8", String(item.get("text", "")).is_empty() ? TTR("(no report yet)") : String(item.get("text", "")) } }));
			const Dictionary pending_write = item.get("pending_write", Dictionary());
			if (!pending_write.is_empty()) {
				report += TTR("Pending write: {v} (call {v1}); it is written only after the lead runs agent.team action=approve.\n").format(Dictionary({ { "v", String(pending_write.get("tool", "")) }, { "v1", String(pending_write.get("call_id", "")) } }));
			}
			if (!String(item.get("error", "")).is_empty()) {
				report += TTR("Error: ") + String(item.get("error", "")) + "\n";
			}
			if (bool(item.get("budget_exhausted", false))) {
				report += TTR("Step budget: used all {v} steps and stopped with a wrap-up, not a finished task; give it a larger budget or a smaller task.\n").format(Dictionary({ { "v", int(item.get("max_steps", 0)) } }));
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
			report += TTR("- {v} | queued{v1} | {task}\n").format(Dictionary({ { "v", String(item.get("role_label", item.get("role", ""))) }, { "v1", resume_count > 0 ? TTR(" (resumed after restart)") : String() }, { "task", task } }));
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
			report += TTR("- {v} | {v1} | {task}{v3}\n").format(Dictionary({ { "v", String(item.get("role_label", item.get("role", ""))) }, { "v1", _team_status_label(String(item.get("status", ""))) }, { "task", task }, { "v3", text.is_empty() ? String() : TTR("\n  Conclusion: ") + text } }));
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
	out["note"] = host->is_full_access()
			? TTR("Full-access development mode: members can use all tools without per-call approval.")
			: TTR("This is the team member summary report; members are read-only by default, the lead approves each authorized write, and the lead owns final acceptance.");
	return out;
}

Dictionary TeamService::llm_team_enqueue(const String &p_chat_id, const String &p_session_id, const Array &p_tasks, int p_max_steps, int64_t p_timeout_ms) {
	const String parent_chat = p_chat_id.is_empty() ? host->chat_active_id() : p_chat_id;
	const bool full_access = host->is_full_access();
	const Dictionary roster = host->llm_team_roster(parent_chat);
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
	if (!host->_validate_team_lead_request(parent_chat, roster, "enqueue team tasks", parent_roles, role_failure)) {
		return role_failure;
	}
	const int queue_count = host->_team_queue_for_chat(parent_chat).size();
	if (queue_count + p_tasks.size() > 32) {
		Dictionary data;
		data["queued"] = queue_count;
		data["requested"] = p_tasks.size();
		data["max_queued"] = 32;
		return ToolResult::failure(err::BUSY, "the team queue can hold at most 32 tasks", data).to_dictionary();
	}
	Dictionary state = host->_team_state_for_chat(parent_chat);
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
		if (role == "orchestrator" || role == "admin" || !host->team_policy.has_role(role)) {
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
		const Dictionary role_info = host->team_policy.role_summary(role);
		Dictionary record;
		const String task_id = host->_new_team_task_id();
		record["id"] = task_id;
		record["child_id"] = String();
		record["previous_child_id"] = String();
		record["role"] = role;
		record["role_label"] = String(role_info.get("label", host->team_policy.role_label(role)));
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
	host->chat_store.set_team_state(parent_chat, state);
	// Team task lifecycle rows are crash-recovery state: bypass the ChatStore coalescing
	// window so a process kill right after spawn/enqueue still projects as interrupted.
	host->chat_store.flush();
	host->_schedule_team_dispatch(parent_chat);
	Array started = host->_dispatch_team_queue(parent_chat);

	int running = 0;
	for (const KeyValue<String, Subagent *> &E : host->subagents) {
		if (E.value != nullptr && E.value->parent_chat_id == parent_chat && E.value->status == "running") {
			running++;
		}
	}
	const int remaining = host->_team_queue_for_chat(parent_chat).size();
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
	out["auto_resume"] = host->_team_auto_resume_for_chat(parent_chat);
	out["read_only"] = write_count == 0;
	out["write_count"] = write_count;
	if (started.size() > 0 && remaining > 0) {
		out["message"] = TTR("Accepted {v} task(s); started {v1} immediately and queued {remaining} for idle members.").format(Dictionary({ { "v", accepted.size() }, { "v1", started.size() }, { "remaining", remaining } }));
	} else if (started.size() > 0) {
		out["message"] = TTR("Accepted and started {v} task(s); use agent.team action=status to check progress.").format(Dictionary({ { "v", accepted.size() } }));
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
	host->_refresh_dock();
#endif
	return out;
}

Dictionary TeamService::llm_team_auto_resume(const String &p_chat_id, bool p_enabled) {
	const String parent_chat = p_chat_id.is_empty() ? host->chat_active_id() : p_chat_id;
	if (parent_chat.is_empty() || !host->_chat_exists(parent_chat)) {
		return ToolResult::failure(err::NOT_FOUND, "team chat was not found").to_dictionary();
	}
	Dictionary state = host->_team_state_for_chat(parent_chat);
	state["auto_resume"] = p_enabled;
	host->chat_store.set_team_state(parent_chat, state);
	// Team task lifecycle rows are crash-recovery state: bypass the ChatStore coalescing
	// window so a process kill right after spawn/enqueue still projects as interrupted.
	host->chat_store.flush();
	if (p_enabled) {
		host->_schedule_team_dispatch(parent_chat);
	} else {
		host->team_dispatch_pending.erase(parent_chat);
	}
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["chat_id"] = parent_chat;
	out["auto_resume"] = p_enabled;
	out["queue_count"] = host->_team_queue_for_chat(parent_chat).size();
	out["message"] = p_enabled ? TTR("Auto-resume enabled; idle members will pick up the pending queue.") : TTR("Auto-resume disabled; the queue is kept but nothing is picked up automatically.");
#ifdef TOOLS_ENABLED
	host->_refresh_dock();
#endif
	return out;
}

Dictionary TeamService::llm_team_spawn(const String &p_chat_id, const String &p_session_id, const Array &p_tasks, int p_max_steps, int64_t p_timeout_ms) {
	const String parent_chat = p_chat_id.is_empty() ? host->chat_active_id() : p_chat_id;
	const bool full_access = host->is_full_access();
	const Dictionary roster = host->llm_team_roster(parent_chat);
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
	if (!host->_validate_team_lead_request(parent_chat, roster, "assemble a team", parent_roles, role_failure)) {
		return role_failure;
	}
	int running = 0;
	for (const KeyValue<String, Subagent *> &E : host->subagents) {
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
	if (host->subagents.size() + p_tasks.size() > 32) {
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
		if (!host->team_policy.has_role(role)) {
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
		const Dictionary role_info = host->team_policy.role_summary(pending[i].role);
		const String label = String(role_info.get("label", host->team_policy.role_label(pending[i].role)));
		const String team_task = host->_team_task_prompt(pending[i].role, pending[i].task, pending[i].write, pending[i].write_tools, pending[i].write_paths);
		Array child_role;
		child_role.push_back(pending[i].role);
		const Dictionary spawned = host->llm_subagent_spawn(parent_chat, p_session_id, team_task, child_role, p_max_steps, p_timeout_ms, true, pending[i].write, pending[i].write_tools, pending[i].write_paths, pending[i].task);
		if (!bool(spawned.get("ok", false))) {
			Array cancelled;
			for (int j = 0; j < started.size(); j++) {
				const String child_id = String(Dictionary(started[j]).get("child_id", ""));
				if (!child_id.is_empty()) {
					host->llm_subagent_cancel(parent_chat, child_id, "team spawn was rolled back");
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
		host->_record_team_task_started(parent_chat, item);
		host->subagent_revision++;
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

Dictionary TeamService::llm_team_cancel(const String &p_chat_id, const String &p_child_id, const String &p_task_id) {
	const String parent_chat = p_chat_id.is_empty() ? host->chat_active_id() : p_chat_id;
	Array cancelled;
	Array cancelled_tasks;
	if (!p_task_id.is_empty()) {
		const int count = host->_cancel_queued_team_tasks(parent_chat, "cancelled by team lead", p_task_id);
		if (count == 0) {
			Dictionary data;
			data["task_id"] = p_task_id;
			return ToolResult::failure(err::NOT_FOUND, "queued team task was not found", data).to_dictionary();
		}
		cancelled_tasks.push_back(p_task_id);
	} else if (!p_child_id.is_empty()) {
		const Dictionary result = host->llm_subagent_cancel(parent_chat, p_child_id, "cancelled by team lead");
		if (!bool(result.get("ok", false))) {
			return result;
		}
		cancelled.push_back(p_child_id);
	} else {
		Vector<String> ids;
		for (const KeyValue<String, Subagent *> &E : host->subagents) {
			if (E.value != nullptr && E.value->parent_chat_id == parent_chat &&
					(E.value->status == "running" || E.value->status == "pausing" || E.value->status == "paused")) {
				ids.push_back(E.key);
			}
		}
		for (int i = 0; i < ids.size(); i++) {
			const Dictionary result = host->llm_subagent_cancel(parent_chat, ids[i], "cancelled by team lead");
			if (bool(result.get("ok", false))) {
				cancelled.push_back(ids[i]);
			}
		}
		const Array queue = host->_team_queue_for_chat(parent_chat);
		for (int i = 0; i < queue.size(); i++) {
			if (queue[i].get_type() == Variant::DICTIONARY) {
				cancelled_tasks.push_back(Dictionary(queue[i]).get("id", ""));
			}
		}
		if (!queue.is_empty()) {
			host->_cancel_queued_team_tasks(parent_chat, "cancelled by team lead");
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

Dictionary TeamService::llm_team_queue_move(const String &p_chat_id, const String &p_task_id, int p_delta) {
	const String parent_chat = p_chat_id.is_empty() ? host->chat_active_id() : p_chat_id;
	if (p_task_id.is_empty() || p_delta == 0) {
		Dictionary data;
		data["task_id"] = p_task_id;
		data["delta"] = p_delta;
		return ToolResult::failure(err::INVALID_PARAMS, "queue move needs a task id and a non-zero delta", data).to_dictionary();
	}
	Dictionary state = host->_team_state_for_chat(parent_chat);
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
	host->chat_store.set_team_state(parent_chat, state);
	// Team task lifecycle rows are crash-recovery state: bypass the ChatStore coalescing
	// window so a process kill right after spawn/enqueue still projects as interrupted.
	host->chat_store.flush();
	host->subagent_revision++;
	host->_schedule_team_dispatch(parent_chat);
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["task_id"] = p_task_id;
	out["from"] = source;
	out["to"] = target;
	return out;
}

Dictionary TeamService::llm_set_role(const String &p_chat_id, const String &p_role) {
	Array roles;
	if (!p_role.strip_edges().is_empty()) {
		roles.push_back(p_role.strip_edges());
	}
	return host->llm_set_roles(p_chat_id, roles);
}

Dictionary TeamService::llm_set_roles(const String &p_chat_id, const Array &p_roles) {
	if (!host->team_policy.is_loaded()) {
		Dictionary data;
		data["fix"] = "create .agent/team_policy.json at the project root";
		data["hint"] = TTR("This project has no team policy; single-agent mode does not need role selection. Call the concrete tools directly.");
		return ToolResult::failure(err::UNSUPPORTED, "no team policy is configured for this project", data).to_dictionary();
	}
	if (!host->team_policy.is_valid()) {
		Dictionary data;
		data["error"] = host->team_policy.get_error();
		data["path"] = host->team_policy.get_path();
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
		if (!host->team_policy.has_role(role)) {
			Dictionary data;
			data["role"] = role;
			data["default_role"] = host->team_policy.get_default_role();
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
	if (!host->chat_store.set_roles(p_chat_id, roles)) {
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
	host->_refresh_dock();
#endif
	return out;
}

} // namespace agent
