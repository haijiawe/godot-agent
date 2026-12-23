/**************************************************************************/
/*  team_service.h                                                        */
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
struct Subagent;

// TeamService (S2-C1): subagent lifecycle and team orchestration lifted out of
// AgentHost (spawn / wait / poll / queue / report / roster / role policy).
// AgentHost keeps one-line forwards so ClassDB bindings and C++ callers are
// unchanged.
class TeamService {
public:
	explicit TeamService(AgentHost *p_host) : host(p_host) {}

	Array chat_team_roles(const String &p_chat_id) const;
	String chat_team_role(const String &p_chat_id) const;
	Subagent *_find_subagent(const String &p_child_id) const;
	bool _subagent_owned_by_chat(const String &p_chat_id, const Subagent *p_sub) const;
	bool _is_subagent_chat(const String &p_chat_id) const;
	void _destroy_subagent(const String &p_child_id);
	void _cancel_subagents_for_chat(const String &p_chat_id, const String &p_reason);
	void _finish_cancelled_subagent(Subagent *p_sub, const String &p_reason);
	void _configure_llm_agents_for_route(const String &p_route, const Dictionary &p_options);
	void _absorb_subagent_usage(Subagent *p_sub);
	void _resume_deferred_team_writes();
	Dictionary _team_state_for_chat(const String &p_chat_id) const;
	bool _validate_team_lead_request(const String &p_parent_chat, const Dictionary &p_roster, const String &p_action, Array &r_parent_roles, Dictionary &r_failure);
	Array _team_history_for_chat(const String &p_chat_id) const;
	Array _team_queue_for_chat(const String &p_chat_id) const;
	bool _team_auto_resume_for_chat(const String &p_chat_id) const;
	String _new_team_task_id();
	void _schedule_team_dispatch(const String &p_chat_id);
	String _team_task_prompt(const String &p_role, const String &p_task, bool p_write, const Array &p_write_tools, const Array &p_write_paths) const;
	Dictionary _start_queued_team_task(const String &p_chat_id, const String &p_task_id);
	Array _dispatch_team_queue(const String &p_chat_id);
	void _dispatch_team_queues();
	int _cancel_queued_team_tasks(const String &p_chat_id, const String &p_reason, const String &p_task_id = String());
	void _record_team_task_started(const String &p_chat_id, const Dictionary &p_child);
	void _record_team_task_finished(const Subagent *p_sub);
	void _restore_team_history();
	void _poll_subagents();
	void _poll_one_subagent(Subagent *p_sub);
	Dictionary llm_subagent_spawn(const String &p_chat_id, const String &p_session_id, const String &p_task, const Array &p_roles = Array(), int p_max_steps = 12, int64_t p_timeout_ms = 300000, bool p_team_mode = false, bool p_write_enabled = false, const Array &p_write_tools = Array(), const Array &p_write_paths = Array(), const String &p_display_task = String());
	Dictionary llm_subagent_wait(const String &p_chat_id, const String &p_child_id) const;
	Dictionary llm_subagent_wait_for(const String &p_chat_id, const String &p_child_id, int p_timeout_ms);
	Dictionary llm_subagent_cancel(const String &p_chat_id, const String &p_child_id, const String &p_reason = String());
	Dictionary llm_subagent_pause(const String &p_chat_id, const String &p_child_id);
	Dictionary llm_subagent_resume(const String &p_chat_id, const String &p_child_id);
	Array llm_subagents(const String &p_chat_id) const;
	Array subagent_write_tools(const String &p_child_id) const;
	Array subagent_write_paths(const String &p_child_id) const;
	Dictionary llm_team_roster(const String &p_chat_id) const;
	Dictionary llm_team_status(const String &p_chat_id) const;
	Dictionary llm_team_approve(const String &p_chat_id, const String &p_child_id, bool p_approve, const String &p_reason = String(), const String &p_actor = String("team_lead"));
	Dictionary llm_team_report(const String &p_chat_id) const;
	Dictionary llm_team_enqueue(const String &p_chat_id, const String &p_session_id, const Array &p_tasks, int p_max_steps = 12, int64_t p_timeout_ms = 300000);
	Dictionary llm_team_auto_resume(const String &p_chat_id, bool p_enabled);
	Dictionary llm_team_spawn(const String &p_chat_id, const String &p_session_id, const Array &p_tasks, int p_max_steps = 12, int64_t p_timeout_ms = 300000);
	Dictionary llm_team_cancel(const String &p_chat_id, const String &p_child_id = String(), const String &p_task_id = String());
	Dictionary llm_team_queue_move(const String &p_chat_id, const String &p_task_id, int p_delta);
	Dictionary llm_set_role(const String &p_chat_id, const String &p_role);
	Dictionary llm_set_roles(const String &p_chat_id, const Array &p_roles);

private:
	AgentHost *host = nullptr;
};

} // namespace agent
