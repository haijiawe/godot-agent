/**************************************************************************/
/*  chat_service.cpp                                                      */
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

#include "chat_service.h"

#include "agent_host.h"
#include "llm/llm_agent.h"

#include "core/errors.h"
#include "core/tool.h"

namespace agent {

bool ChatService::chat_plan_mode(const String &p_chat_id) const {
	return host->chat_store.plan_mode_of(p_chat_id);
}

Dictionary ChatService::llm_plan_state(const String &p_chat_id) const {
	const AgentHost *h = host;
	Dictionary out;
	out["ok"] = true;
	out["code"] = "ok";
	const String chat = p_chat_id.is_empty() ? h->chat_store.active_id() : p_chat_id;
	out["chat_id"] = chat;
	out["active"] = h->chat_store.plan_mode_of(chat);
	// Folded host value, not client optimism: the toggle is committed before
	// this runs, so a request never sees a half-applied plan mode.
	out["pending"] = false;
	return out;
}

Dictionary ChatService::llm_set_chat_plan_mode(const String &p_chat_id, bool p_enabled) {
#ifdef TOOLS_ENABLED
	AgentHost *h = host;
	if (!h->_chat_exists(p_chat_id)) {
		Dictionary data;
		data["chat_id"] = p_chat_id;
		return ToolResult::failure(err::NOT_FOUND, "chat id was not found", data).to_dictionary();
	}
	LlmAgent *agent = h->_llm_for_chat(p_chat_id, false);
	if (agent != nullptr) {
		const String phase = String(agent->state().get("phase", "idle"));
		if (phase == "streaming" || phase == "waiting_approval") {
			return ToolResult::failure("precondition_failed", "chat is busy; cancel or wait before toggling plan mode").to_dictionary();
		}
	}
	h->chat_store.set_plan_mode(p_chat_id, p_enabled);
	h->_refresh_dock();
	return llm_plan_state(p_chat_id);
#else
	(void)p_chat_id;
	(void)p_enabled;
	return ToolResult::failure("unsupported", "plan mode needs the editor build").to_dictionary();
#endif
}

Dictionary ChatService::llm_forget_preference(const String &p_tool, const String &p_chat_id) {
	const String chat = p_chat_id.is_empty() ? host->chat_store.active_id() : p_chat_id;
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

Dictionary ChatService::llm_clear_preferences(const String &p_chat_id) {
	const String chat = p_chat_id.is_empty() ? host->chat_store.active_id() : p_chat_id;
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

Array ChatService::chat_active_messages() const {
	const AgentHost *h = host;
	// The live agent projects from the event journal; ChatStore is only the
	// cross-restart UI cache and can lag a turn that is still running.
	if (h->llm != nullptr && !h->llm->get_chat_id().is_empty() && h->llm->get_chat_id() == h->chat_store.active_id()) {
		return h->llm->history();
	}
	return h->chat_store.active_messages();
}

Array ChatService::chat_active_approvals() const {
	return host->chat_store.active_approvals();
}

Array ChatService::chat_messages(const String &p_chat_id) const {
	const AgentHost *h = host;
	const String target = p_chat_id.is_empty() ? h->chat_store.active_id() : p_chat_id;
	if (h->llm != nullptr && !h->llm->get_chat_id().is_empty() && h->llm->get_chat_id() == target) {
		return h->llm->history();
	}
	return p_chat_id.is_empty() ? h->chat_store.active_messages() : h->chat_store.messages_of(p_chat_id);
}

Array ChatService::chat_approvals(const String &p_chat_id) const {
	return p_chat_id.is_empty() ? host->chat_store.active_approvals() : host->chat_store.approvals_of(p_chat_id);
}

Dictionary ChatService::chat_tool_preferences(const String &p_chat_id) const {
	return p_chat_id.is_empty() ? host->chat_store.active_tool_preferences() : host->chat_store.tool_preferences_of(p_chat_id);
}

void ChatService::chat_store_messages(const Array &p_messages) {
	host->chat_store.set_active_messages(p_messages);
}

void ChatService::chat_store_approvals(const Array &p_approvals) {
	host->chat_store.set_active_approvals(p_approvals);
}

void ChatService::chat_store_messages(const String &p_chat_id, const Array &p_messages) {
	if (p_chat_id.is_empty()) {
		host->chat_store.set_active_messages(p_messages);
	} else {
		host->chat_store.set_messages(p_chat_id, p_messages);
	}
}

void ChatService::chat_store_auto_title(const String &p_chat_id, const String &p_text) {
	if (host->chat_store.auto_title_from_text(p_chat_id, p_text)) {
		host->chat_preferences_revision++;
	}
}

void ChatService::chat_store_approvals(const String &p_chat_id, const Array &p_approvals) {
	if (p_chat_id.is_empty()) {
		host->chat_store.set_active_approvals(p_approvals);
	} else {
		host->chat_store.set_approvals(p_chat_id, p_approvals);
	}
}

void ChatService::chat_store_tool_preferences(const String &p_chat_id, const Dictionary &p_preferences) {
	if (p_chat_id.is_empty()) {
		host->chat_store.set_active_tool_preferences(p_preferences);
	} else {
		host->chat_store.set_tool_preferences(p_chat_id, p_preferences);
	}
	host->chat_preferences_revision++;
}

void ChatService::chat_clear_messages() {
	host->chat_store.clear_active_messages();
}

void ChatService::chat_clear_messages(const String &p_chat_id) {
	if (p_chat_id.is_empty()) {
		host->chat_store.clear_active_messages();
	} else {
		host->chat_store.clear_messages(p_chat_id);
	}
}

Dictionary ChatService::llm_new_chat(const String &p_title) {
	AgentHost *h = host;
	h->_ensure_active_llm();
	if (h->llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	// The old chat's event journal is authoritative; materialize its projection
	// into the ChatStore cache before the active pointer moves.
	h->llm->persist_cache();
	Array default_roles;
	if (!h->team_policy.get_default_role().is_empty()) {
		default_roles.push_back(h->team_policy.get_default_role());
	}
	const String chat_id = h->chat_store.create_chat(p_title, default_roles);
	h->llm = h->_llm_for_chat(chat_id, true);
	h->_load_visual_history(chat_id);
	Dictionary out = h->llm->state();
	out["ok"] = true;
	out["code"] = "ok";
	out["chat_id"] = chat_id;
	out["messages"] = 0;
#ifdef TOOLS_ENABLED
	h->_refresh_dock();
#endif
	return out;
}

Dictionary ChatService::llm_select_chat(const String &p_chat_id) {
	AgentHost *h = host;
	h->_ensure_active_llm();
	if (h->llm != nullptr && !h->llm->is_busy()) {
		h->llm->persist_cache();
	}
	if (!h->chat_store.select_chat(p_chat_id)) {
		Dictionary data;
		data["chat_id"] = p_chat_id;
		return ToolResult::failure(err::NOT_FOUND, "chat id was not found", data).to_dictionary();
	}
	h->llm = h->_llm_for_chat(p_chat_id, true);
	h->_load_visual_history(p_chat_id);
	Dictionary out = h->llm->state();
	out["ok"] = true;
	out["code"] = "ok";
	out["chat_id"] = h->chat_store.active_id();
#ifdef TOOLS_ENABLED
	h->_refresh_dock();
#endif
	return out;
}

Dictionary ChatService::llm_rename_chat(const String &p_chat_id, const String &p_title) {
	AgentHost *h = host;
	if (!h->chat_store.rename_chat(p_chat_id, p_title)) {
		Dictionary data;
		data["chat_id"] = p_chat_id;
		return ToolResult::failure(err::NOT_FOUND, "chat id was not found", data).to_dictionary();
	}
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["chat_id"] = p_chat_id;
	out["title"] = h->chat_store.title_of(p_chat_id);
	out["chats"] = h->llm_chats().get("chats", Array());
	return out;
}

Dictionary ChatService::llm_delete_chat(const String &p_chat_id) {
	AgentHost *h = host;
	h->_ensure_active_llm();
	if (h->llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	LlmAgent *target = h->_llm_for_chat(p_chat_id);
	if (target != nullptr && target->is_busy()) {
		return ToolResult::failure(err::BUSY, "finish or cancel this chat before deleting it").to_dictionary();
	}
	h->_cancel_subagents_for_chat(p_chat_id, "parent chat was deleted");
	Vector<String> child_ids;
	for (const KeyValue<String, AgentHost::Subagent *> &E : h->subagents) {
		if (E.value != nullptr && E.value->parent_chat_id == p_chat_id) {
			child_ids.push_back(E.key);
		}
	}
	for (int i = 0; i < child_ids.size(); i++) {
		h->_destroy_subagent(child_ids[i]);
	}
	const Array chats = h->chat_store.list_chats();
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
	const bool was_active = p_chat_id == h->chat_store.active_id();
	if (!h->chat_store.delete_chat(p_chat_id)) {
		return ToolResult::failure(err::INTERNAL, "chat deletion failed").to_dictionary();
	}
	h->_destroy_llm_agent(p_chat_id);
	h->llm_usage_archive.erase(p_chat_id);
	h->llm_agent_seen_revision.erase(p_chat_id);
	h->llm_agent_last_active_ms.erase(p_chat_id);
	if (was_active || h->llm == nullptr) {
		h->_ensure_active_llm();
	}
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["deleted_id"] = p_chat_id;
	out["active_id"] = h->chat_store.active_id();
	out["active_title"] = h->chat_store.active_title();
	out["chats"] = h->llm_chats().get("chats", Array());
	return out;
}

Dictionary ChatService::llm_set_chat_model(const String &p_chat_id, const String &p_model) {
	AgentHost *h = host;
	const String model = p_model.strip_edges();
	if (model.is_empty()) {
		return ToolResult::failure("precondition_failed", "model id cannot be empty").to_dictionary();
	}
	LlmAgent *agent = nullptr;
	Dictionary failure;
	if (!h->_acquire_idle_chat_agent(p_chat_id, "switching models", agent, failure)) {
		return failure;
	}
	if (!h->chat_store.set_model(p_chat_id, model)) {
		return ToolResult::failure(err::NOT_FOUND, "chat id was not found").to_dictionary();
	}
	Dictionary option;
	option["model"] = model;
	agent->configure(option);
	// The last explicit pick becomes the default for new conversations, but it
	// never reconfigures agents that are already attached to other chats.
	h->llm_config_cache["model"] = model;
	if (h->chat_store.active_id() == p_chat_id) {
		h->llm = agent;
	}
	Dictionary out = agent->state();
	out["ok"] = true;
	out["code"] = err::OK;
	out["chat_id"] = p_chat_id;
	out["model"] = model;
#ifdef TOOLS_ENABLED
	h->_refresh_dock();
#endif
	return out;
}

Dictionary ChatService::llm_set_chat_effort(const String &p_chat_id, const String &p_effort) {
	AgentHost *h = host;
	LlmAgent *agent = nullptr;
	Dictionary failure;
	if (!h->_acquire_idle_chat_agent(p_chat_id, "changing reasoning effort", agent, failure)) {
		return failure;
	}
	if (!h->chat_store.set_reasoning_effort(p_chat_id, p_effort)) {
		return ToolResult::failure(err::NOT_FOUND, "chat id was not found").to_dictionary();
	}
	Dictionary option;
	option["reasoning_effort"] = p_effort;
	agent->configure(option);
	// Mirrors the model path: the last explicit pick seeds new conversations but
	// never rewrites agents bound to conversations that chose differently.
	h->llm_config_cache["reasoning_effort"] = p_effort;
	if (h->chat_store.active_id() == p_chat_id) {
		h->llm = agent;
	}
	Dictionary out = agent->state();
	out["ok"] = true;
	out["code"] = err::OK;
	out["chat_id"] = p_chat_id;
	out["reasoning_effort"] = h->chat_store.reasoning_effort_of(p_chat_id);
#ifdef TOOLS_ENABLED
	h->_refresh_dock();
#endif
	return out;
}

Dictionary ChatService::llm_retry_chat(const String &p_chat_id) {
	AgentHost *h = host;
	if (!h->_chat_exists(p_chat_id)) {
		return ToolResult::failure("precondition_failed", "unknown chat").to_dictionary();
	}
	LlmAgent *agent = h->_llm_for_chat(p_chat_id, true);
	if (agent == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	Dictionary out = agent->retry();
	out["chat_id"] = p_chat_id;
	return out;
}

Dictionary ChatService::llm_retry_tool_chat(const String &p_chat_id, const String &p_call_id, const Dictionary &p_args, bool p_override_args) {
	AgentHost *h = host;
	if (!h->_chat_exists(p_chat_id)) {
		return ToolResult::failure("precondition_failed", "unknown chat").to_dictionary();
	}
	LlmAgent *agent = h->_llm_for_chat(p_chat_id, true);
	if (agent == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	Dictionary out = agent->retry_tool(p_call_id, p_args, p_override_args);
	out["chat_id"] = p_chat_id;
	return out;
}

Dictionary ChatService::llm_approve_chat(const String &p_chat_id, bool p_approve, const String &p_reason, bool p_remember, const String &p_preference) {
	LlmAgent *agent = host->_llm_for_chat(p_chat_id, false);
	if (agent == nullptr) {
		return ToolResult::failure("precondition_failed", "unknown chat").to_dictionary();
	}
	return agent->approve(p_approve, p_reason, p_remember, p_preference);
}

Dictionary ChatService::llm_cancel_chat(const String &p_chat_id) {
	AgentHost *h = host;
	LlmAgent *agent = h->_llm_for_chat(p_chat_id, false);
	if (agent == nullptr) {
		return ToolResult::failure("precondition_failed", "unknown chat").to_dictionary();
	}
	h->_cancel_subagents_for_chat(p_chat_id, "parent chat was cancelled");
	return agent->cancel();
}

} // namespace agent
