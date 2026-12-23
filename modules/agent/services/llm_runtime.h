/**************************************************************************/
/*  llm_runtime.h                                                         */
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

#pragma once

#include "core/string/ustring.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

namespace agent {

class AgentHost;
class LlmAgent;
struct AgentSession;
struct ToolDef;
class ToolRegistry;

// LlmRuntime (S2-C3): per-chat LlmAgent pool, provider configuration, settings load, ask/steer/retry/fork/approve and ambient context.
// AgentHost keeps one-line forwards so ClassDB bindings and C++ callers stay unchanged.
class LlmRuntime {
public:
	explicit LlmRuntime(AgentHost *p_host) : host(p_host) {}

	bool _chat_exists(const String &p_chat_id) const;
	void _ensure_active_llm();
	void _destroy_llm_agent(const String &p_chat_id);
	void _evict_idle_llm_agents();
	uint64_t _llm_revision_sum() const;
	LlmAgent *llm_agent_for_chat(const String &p_chat_id);
	void _load_llm_settings();
	void _deferred_load_llm_settings();
	bool _acquire_idle_chat_agent(const String &p_chat_id, const String &p_busy_action, LlmAgent *&r_agent, Dictionary &r_failure);
	Dictionary llm_configure(const Dictionary &p_options);
	Dictionary llm_providers() const;
	Dictionary llm_route_status(const String &p_route) const;
	Dictionary llm_upsert_provider(const Dictionary &p_profile);
	Dictionary llm_delete_provider(const String &p_route);
	Dictionary llm_set_active_route(const String &p_route);
	Dictionary llm_select_chat_selection(const String &p_chat_id, const Dictionary &p_selection);
	Dictionary llm_describe() const;
	void llm_reload_settings();
	Dictionary llm_cache_stats() const;
	Dictionary llm_cache_clear();
	Dictionary llm_ask(const String &p_prompt, const String &p_session_id, const Array &p_images = Array());
	Dictionary llm_steer(const String &p_prompt, const String &p_session_id, const Array &p_images, const String &p_chat_id = String());
	Dictionary llm_steer_remove(const String &p_chat_id, int p_index);
	Dictionary llm_retry();
	Dictionary llm_retry_tool(const String &p_call_id, const Dictionary &p_args = Dictionary(), bool p_override_args = false);
	Dictionary llm_fork(const String &p_chat_id, int p_message_index, const String &p_prompt, const Array &p_images = Array());
	Dictionary llm_retry_failed_tools(const String &p_chat_id = String());
	Dictionary llm_approve(bool p_approve, const String &p_reason = String(), bool p_remember = false, const String &p_preference = String());
	Dictionary llm_approve_all(bool p_approve, const String &p_reason = String(), bool p_remember = false, const String &p_preference = String());
	Array llm_pending_approvals() const;
	Dictionary llm_context_ambient(const String &p_chat_id = String()) const;
	Dictionary llm_context() const;
	Dictionary llm_cancel();
	Dictionary llm_set_chat_model(const String &p_chat_id, const String &p_model);
	Dictionary llm_set_chat_effort(const String &p_chat_id, const String &p_effort);

private:
	AgentHost *host = nullptr;
};

} // namespace agent
