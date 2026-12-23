/**************************************************************************/
/*  automation_service.h                                                  */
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

// AutomationService (S2-C3): hooks/events, scheduler ticks, goals, skills/playbooks reload, team policy and work mode.
// AgentHost keeps one-line forwards so ClassDB bindings and C++ callers stay unchanged.
class AutomationService {
public:
	explicit AutomationService(AgentHost *p_host) : host(p_host) {}

	bool register_hook(const String &p_name, const String &p_phase, const Callable &p_handler);
	bool unregister_hook(const String &p_name);
	Array list_hooks() const;
	bool has_hooks(const String &p_phase) const;
	Dictionary run_hook_phase(const String &p_phase, const Dictionary &p_context);
	void emit_event(const String &p_type, const Dictionary &p_data);
	void emit_kernel_event(const Dictionary &p_event);
	Array get_persisted_events(uint64_t p_since_seq, int p_limit) const;
	uint64_t get_oldest_event_seq() const;
	Array get_events(uint64_t p_since_seq, int p_limit) const;
	Dictionary schedule_tick(int64_t p_now_ms = 0);
	Dictionary goal_state(const String &p_chat_id);
	Dictionary goal_start(const String &p_chat_id, const String &p_text, int p_max_rounds);
	Dictionary goal_end(const String &p_chat_id, const String &p_reason, const String &p_note);
	Array skill_roots() const;
	void _refresh_skill_tool_summary();
	Dictionary skills_reload();
	Dictionary skills_status();
	void _refresh_playbook_tool_summary();
	Dictionary playbooks_reload();
	Array playbook_roots() const;
	void _load_team_policy();
	Dictionary team_policy_reload();
	bool team_policy_allows(const String &p_role, const String &p_tool) const;
	bool team_policy_allows_roles(const Array &p_roles, const String &p_tool) const;
	String work_mode_prompt() const;
	Dictionary set_work_mode(const String &p_mode);
	void _on_process_frame();
	void _deferred_attach();
	void _poll_visual_preview();
	Array _visual_history_snapshot(const String &p_chat_id) const;
	void _load_visual_history(const String &p_chat_id);
	void _save_visual_history() const;
	String visual_chat_dir(const String &p_chat_id = String()) const;

private:
	AgentHost *host = nullptr;
};

} // namespace agent
