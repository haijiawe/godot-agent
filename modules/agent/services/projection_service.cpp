/**************************************************************************/
/*  projection_service.cpp                                                */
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

#include "projection_service.h"

#include "agent_host.h"
#include "llm/llm_agent.h"
#include "runtime/runtime_manager.h"

#include "core/agent_metrics.h"
#include "core/session.h"
#include "core/tool.h"

#ifdef TOOLS_ENABLED
#include "ui/dock/agent_dock.h"
#endif

namespace agent {

Dictionary ProjectionService::_execution_snapshot() const {
	const String chat = host->chat_store.active_id();
	if (host->visual_chat_id != chat || host->visual_state.is_empty()) {
		return Dictionary();
	}
	Dictionary out = host->visual_state.duplicate(true);
	out["history"] = host->_visual_history_snapshot(chat);
	// The editor actions live on the last tool call, not on the visual snapshot:
	// the snapshot only tracks frames. Copy them through so the stage can show
	// "opened script / selected node" for the call that just finished.
	if (!host->last_call.is_empty()) {
		const Array last_actions = host->last_call.get("editor_actions", Array());
		if (!last_actions.is_empty()) {
			out["editor_actions"] = last_actions;
		}
	}
	return out;
}

Dictionary ProjectionService::get_snapshot() const {
	const AgentHost *h = host;
	Dictionary d;
	AgentSession *session = h->_find_session(h->default_session_id);
	d["mode"] = h->_mode_name();
	d["tier"] = h->host_tier;
	d["work_mode"] = work_mode_state();
	d["project_root"] = h->project_root;
	d["session_id"] = h->default_session_id;
	d["sessions"] = int64_t(h->sessions.size());
	d["capability_names"] = session != nullptr ? session->capabilities.names() : Array();
	const Array tools = h->list_tools();
	d["capabilities"] = tools;
	d["tools"] = tools;
	d["call_count"] = int64_t(h->call_count);
	d["last_call"] = h->last_call;
	d["execution"] = _execution_snapshot();
	d["task"] = h->task_store.snapshot(h->default_session_id);
	d["runtime"] = h->runtime != nullptr ? h->runtime->snapshot() : Dictionary();
#ifdef TOOLS_ENABLED
	d["dock"] = h->dock != nullptr;
	d["dock_visible"] = h->dock != nullptr && h->dock->is_visible();
#endif
	Vector<int64_t> sorted = h->call_times_us;
	sorted.sort();
	if (!sorted.is_empty()) {
		const int p50 = CLAMP(int(sorted.size() * 0.50), 0, int(sorted.size()) - 1);
		const int p99 = CLAMP(int(sorted.size() * 0.99), 0, int(sorted.size()) - 1);
		d["dispatch_p50_us"] = sorted[p50];
		d["dispatch_p99_us"] = sorted[p99];
	}
	d["dispatch_samples"] = int64_t(sorted.size());
	Vector<int64_t> sorted_frames = h->frame_times_us;
	sorted_frames.sort();
	if (!sorted_frames.is_empty()) {
		const int p50_frame = CLAMP(int(sorted_frames.size() * 0.50), 0, int(sorted_frames.size()) - 1);
		d["frame_overhead_p50_us"] = sorted_frames[p50_frame];
		d["frame_overhead_max_us"] = sorted_frames[sorted_frames.size() - 1];
		d["frame_samples"] = int64_t(sorted_frames.size());
	}
	return d;
}

Dictionary ProjectionService::llm_state() const {
	const AgentHost *h = host;
	ScopedMetricTimer metric_timer("llm_state_ms");
	if (h->llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	return h->llm->state();
}

Dictionary ProjectionService::llm_state_chat(const String &p_chat_id) const {
	const AgentHost *h = host;
	LlmAgent *agent = h->_llm_for_chat(p_chat_id);
	if (agent == nullptr) {
		return ToolResult::failure("precondition_failed", "unknown chat").to_dictionary();
	}
	return agent->state();
}

Array ProjectionService::llm_cards() const {
	const AgentHost *h = host;
	ScopedMetricTimer metric_timer("llm_cards_ms");
	if (h->llm == nullptr) {
		return Array();
	}
	return h->llm->cards();
}

Dictionary ProjectionService::llm_chats() const {
	const AgentHost *h = host;
	Dictionary out;
	out["ok"] = true;
	out["active_id"] = h->chat_store.active_id();
	out["active_title"] = h->chat_store.active_title();
	Array chats = h->chat_store.list_chats();
	for (int i = 0; i < chats.size(); i++) {
		if (chats[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		Dictionary chat = chats[i];
		LlmAgent *agent = h->_llm_for_chat(String(chat.get("id", "")));
		const bool busy = agent != nullptr && agent->is_busy();
		chat["busy"] = busy;
		chat["phase"] = agent != nullptr ? agent->phase_name() : String("idle");
		chats[i] = chat;
	}
	out["chats"] = chats;
	out["path"] = h->chat_store.storage_path();
	return out;
}

Array ProjectionService::llm_journal(int p_limit, const String &p_chat_id) const {
	const AgentHost *h = host;
	const String chat = p_chat_id.is_empty() ? h->chat_store.active_id() : p_chat_id;
	LlmAgent *agent = h->_llm_for_chat(chat);
	if (agent == nullptr) {
		return Array();
	}
	return agent->journal_events(p_limit);
}

Dictionary ProjectionService::llm_journal_state(const String &p_chat_id) const {
	const AgentHost *h = host;
	const String chat = p_chat_id.is_empty() ? h->chat_store.active_id() : p_chat_id;
	LlmAgent *agent = h->_llm_for_chat(chat);
	if (agent == nullptr) {
		return ToolResult::failure("precondition_failed", "unknown chat").to_dictionary();
	}
	Dictionary out = agent->journal_state();
	out["ok"] = true;
	out["chat_id"] = chat;
	return out;
}

Dictionary ProjectionService::llm_journal_projection(const String &p_chat_id) const {
	const AgentHost *h = host;
	const String chat = p_chat_id.is_empty() ? h->chat_store.active_id() : p_chat_id;
	LlmAgent *agent = h->_llm_for_chat(chat);
	if (agent == nullptr) {
		return ToolResult::failure("precondition_failed", "unknown chat").to_dictionary();
	}
	Dictionary out = agent->journal_projection();
	out["ok"] = true;
	out["chat_id"] = chat;
	return out;
}

Dictionary ProjectionService::ui_state() const {
	const AgentHost *h = host;
	ScopedMetricTimer metric_timer("ui_state_ms");
	Dictionary out;
	out["ok"] = true;
	out["version"] = 1;
	out["session_id"] = h->default_session_id;
	out["mode"] = h->_mode_name();
	out["tier"] = h->host_tier;
	out["project_root"] = h->project_root;
	out["call_count"] = int64_t(h->call_count);
	out["active_chat_id"] = h->chat_store.active_id();
	out["active_chat_title"] = h->chat_store.active_title();
	Dictionary chats = llm_chats();
	chats.erase("path");
	out["chats"] = chats;
	out["llm"] = llm_state();
	out["cards"] = llm_cards();
	out["subagents"] = h->llm_subagents(h->chat_store.active_id());
	out["task"] = h->task_store.snapshot(h->default_session_id);
	out["execution"] = _execution_snapshot();
	out["last_call"] = h->last_call;
	out["runtime"] = h->runtime != nullptr ? h->runtime->snapshot() : Dictionary();
	return out;
}

Dictionary ProjectionService::team_policy_state() const {
	Dictionary out = host->team_policy.describe();
	out["ok"] = true;
	out["code"] = "ok";
	return out;
}

Dictionary ProjectionService::work_mode_state() const {
	const AgentHost *h = host;
	Dictionary out;
	out["mode"] = h->work_mode;
	out["label"] = h->work_mode == "game"
			? TTR("Game Development")
			: (h->work_mode == "engine" ? TTR("Engine Development") : TTR("Project Policy"));
	out["description"] = h->work_mode == "game"
			? TTR("Game Development: project lead + 22 roles, organized across project lead, lead designer, art lead, and lead programmer; covers gameplay, content, art, programming, and verification.")
			: (h->work_mode == "engine"
							  ? TTR("Engine Development: orchestrator + engine core, rendering, physics, build, modules, and patch docs; covers engine changes, performance, builds, and regression.")
							  : TTR("Project Policy: follows .agent/team_policy.json; role allowlists are disabled when no policy file exists."));
	out["preset"] = h->team_policy.get_preset();
	out["default_role"] = h->team_policy.get_default_role();
	out["role_count"] = h->team_policy.get_roles().size();
	out["policy_loaded"] = h->team_policy.is_loaded();
	out["policy_valid"] = h->team_policy.is_valid();
	out["policy_path"] = h->team_policy.get_path();
	return out;
}

} // namespace agent
