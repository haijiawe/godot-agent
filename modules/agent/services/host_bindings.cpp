/**************************************************************************/
/*  host_bindings.cpp                                                     */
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

#include "agent_host.h"

#include "core/object/class_db.h"
#include "core/variant/variant.h"

namespace agent {

void AgentHost::_bind_methods() {
	ADD_SIGNAL(MethodInfo("kernel_event", PropertyInfo(Variant::DICTIONARY, "event")));
	ClassDB::bind_method(D_METHOD("register_hook", "name", "phase", "handler"), &AgentHost::register_hook);
	ClassDB::bind_method(D_METHOD("unregister_hook", "name"), &AgentHost::unregister_hook);
	ClassDB::bind_method(D_METHOD("list_hooks"), &AgentHost::list_hooks);
	ClassDB::bind_method(D_METHOD("has_hooks", "phase"), &AgentHost::has_hooks);
	ClassDB::bind_method(D_METHOD("run_hook_phase", "phase", "context"), &AgentHost::run_hook_phase, DEFVAL(Dictionary()));
	ClassDB::bind_method(D_METHOD("call_tool", "name", "args", "dry_run", "confirm"), &AgentHost::call_tool_bind, DEFVAL(Dictionary()), DEFVAL(true), DEFVAL(false));
	ClassDB::bind_method(D_METHOD("call_tool_ex", "session_id", "name", "args", "options"), &AgentHost::call_tool_ex, DEFVAL(Dictionary()));
	ClassDB::bind_method(D_METHOD("create_session", "tier"), &AgentHost::create_session);
	ClassDB::bind_method(D_METHOD("close_session", "session_id"), &AgentHost::close_session);
	ClassDB::bind_method(D_METHOD("cancel_session", "session_id", "reason"), &AgentHost::cancel_session, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("get_session", "session_id"), &AgentHost::get_session);
	ClassDB::bind_method(D_METHOD("list_sessions"), &AgentHost::list_sessions);
	ClassDB::bind_method(D_METHOD("set_host_tier", "tier"), &AgentHost::set_host_tier);
	ClassDB::bind_method(D_METHOD("request_confirmation", "session_id", "name", "args", "dry_run"), &AgentHost::request_confirmation, DEFVAL(Dictionary()), DEFVAL(false));
	ClassDB::bind_method(D_METHOD("get_call", "call_id"), &AgentHost::get_call);
	ClassDB::bind_method(D_METHOD("get_snapshot"), &AgentHost::get_snapshot);
	ClassDB::bind_method(D_METHOD("agent_metrics"), &AgentHost::agent_metrics);
	ClassDB::bind_method(D_METHOD("export_execution_evidence", "chat_id"), &AgentHost::export_execution_evidence, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("visual_chat_dir", "chat_id"), &AgentHost::visual_chat_dir, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("list_tools"), &AgentHost::list_tools);
	ClassDB::bind_method(D_METHOD("tool_capabilities"), &AgentHost::tool_capabilities);
	ClassDB::bind_method(D_METHOD("list_tools_for_session", "session_id"), &AgentHost::list_tools_for_session);
	ClassDB::bind_method(D_METHOD("mcp_status"), &AgentHost::mcp_status);
	ClassDB::bind_method(D_METHOD("mcp_reload"), &AgentHost::mcp_reload);
	ClassDB::bind_method(D_METHOD("mcp_config_text"), &AgentHost::mcp_config_text);
	ClassDB::bind_method(D_METHOD("mcp_save_config", "text"), &AgentHost::mcp_save_config);
	ClassDB::bind_method(D_METHOD("skills_status"), &AgentHost::skills_status);
	ClassDB::bind_method(D_METHOD("skills_reload"), &AgentHost::skills_reload);
	ClassDB::bind_method(D_METHOD("skill_roots"), &AgentHost::skill_roots);
	ClassDB::bind_method(D_METHOD("register_command", "name", "schema", "handler"), &AgentHost::register_game_command);
	ClassDB::bind_method(D_METHOD("unregister_command", "name"), &AgentHost::unregister_game_command);
	ClassDB::bind_method(D_METHOD("list_commands"), &AgentHost::list_game_commands);
	ClassDB::bind_method(D_METHOD("llm_configure", "options"), &AgentHost::llm_configure);
	ClassDB::bind_method(D_METHOD("llm_describe"), &AgentHost::llm_describe);
	ClassDB::bind_method(D_METHOD("llm_reload_settings"), &AgentHost::llm_reload_settings);
	ClassDB::bind_method(D_METHOD("llm_cache_stats"), &AgentHost::llm_cache_stats);
	ClassDB::bind_method(D_METHOD("llm_cache_clear"), &AgentHost::llm_cache_clear);
	ClassDB::bind_method(D_METHOD("llm_ask", "prompt", "session_id", "images"), &AgentHost::llm_ask, DEFVAL(String()), DEFVAL(Array()));
	ClassDB::bind_method(D_METHOD("llm_steer", "prompt", "session_id", "images", "chat_id"), &AgentHost::llm_steer, DEFVAL(String()), DEFVAL(Array()), DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_steer_remove", "chat_id", "index"), &AgentHost::llm_steer_remove);
	ClassDB::bind_method(D_METHOD("llm_retry"), &AgentHost::llm_retry);
	ClassDB::bind_method(D_METHOD("llm_fork", "chat_id", "message_index", "prompt", "images"), &AgentHost::llm_fork, DEFVAL(Array()));
	ClassDB::bind_method(D_METHOD("llm_retry_failed_tools", "chat_id"), &AgentHost::llm_retry_failed_tools, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_retry_tool", "call_id", "args", "override_args"), &AgentHost::llm_retry_tool, DEFVAL(Dictionary()), DEFVAL(false));
	ClassDB::bind_method(D_METHOD("llm_retry_chat", "chat_id"), &AgentHost::llm_retry_chat);
	ClassDB::bind_method(D_METHOD("schedule_tick", "now_ms"), &AgentHost::schedule_tick, DEFVAL(int64_t(0)));
	ClassDB::bind_method(D_METHOD("llm_retry_tool_chat", "chat_id", "call_id", "args", "override_args"), &AgentHost::llm_retry_tool_chat, DEFVAL(Dictionary()), DEFVAL(false));
	ClassDB::bind_method(D_METHOD("llm_approve", "approve", "reason", "remember", "preference"), &AgentHost::llm_approve, DEFVAL(String()), DEFVAL(false), DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_approve_chat", "chat_id", "approve", "reason", "remember", "preference"), &AgentHost::llm_approve_chat, DEFVAL(String()), DEFVAL(false), DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_approve_all", "approve", "reason", "remember", "preference"), &AgentHost::llm_approve_all, DEFVAL(String()), DEFVAL(false), DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_pending_approvals"), &AgentHost::llm_pending_approvals);
	ClassDB::bind_method(D_METHOD("llm_state"), &AgentHost::llm_state);
	ClassDB::bind_method(D_METHOD("llm_state_chat", "chat_id"), &AgentHost::llm_state_chat);
	ClassDB::bind_method(D_METHOD("llm_journal", "limit", "chat_id"), &AgentHost::llm_journal, DEFVAL(200), DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_journal_state", "chat_id"), &AgentHost::llm_journal_state, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_journal_projection", "chat_id"), &AgentHost::llm_journal_projection, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_set_chat_model", "chat_id", "model"), &AgentHost::llm_set_chat_model);
	ClassDB::bind_method(D_METHOD("llm_set_chat_effort", "chat_id", "effort"), &AgentHost::llm_set_chat_effort);
	ClassDB::bind_method(D_METHOD("llm_providers"), &AgentHost::llm_providers);
	ClassDB::bind_method(D_METHOD("llm_route_status", "route"), &AgentHost::llm_route_status, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_upsert_provider", "profile"), &AgentHost::llm_upsert_provider);
	ClassDB::bind_method(D_METHOD("llm_delete_provider", "route"), &AgentHost::llm_delete_provider);
	ClassDB::bind_method(D_METHOD("llm_set_active_route", "route"), &AgentHost::llm_set_active_route);
	ClassDB::bind_method(D_METHOD("llm_select_chat_selection", "chat_id", "selection"), &AgentHost::llm_select_chat_selection);
	ClassDB::bind_method(D_METHOD("llm_plan_state", "chat_id"), &AgentHost::llm_plan_state, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_set_chat_plan_mode", "chat_id", "enabled"), &AgentHost::llm_set_chat_plan_mode);
	ClassDB::bind_method(D_METHOD("llm_forget_preference", "tool", "chat_id"), &AgentHost::llm_forget_preference, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_clear_preferences", "chat_id"), &AgentHost::llm_clear_preferences, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("chat_tool_preferences", "chat_id"), &AgentHost::chat_tool_preferences, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("chat_store_tool_preferences", "chat_id", "preferences"), &AgentHost::chat_store_tool_preferences);
	ClassDB::bind_method(D_METHOD("chat_store_messages", "chat_id", "messages"), static_cast<void (AgentHost::*)(const String &, const Array &)>(&AgentHost::chat_store_messages));
	ClassDB::bind_method(D_METHOD("chat_store_write_stats"), &AgentHost::chat_store_write_stats);
	ClassDB::bind_method(D_METHOD("chat_store_reset_write_stats"), &AgentHost::chat_store_reset_write_stats);
	ClassDB::bind_method(D_METHOD("chat_active_id"), &AgentHost::chat_active_id);
	ClassDB::bind_method(D_METHOD("llm_cards"), &AgentHost::llm_cards);
	ClassDB::bind_method(D_METHOD("llm_context"), &AgentHost::llm_context);
	ClassDB::bind_method(D_METHOD("design_memory"), &AgentHost::design_memory);
	ClassDB::bind_method(D_METHOD("llm_cancel"), &AgentHost::llm_cancel);
	ClassDB::bind_method(D_METHOD("llm_cancel_chat", "chat_id"), &AgentHost::llm_cancel_chat);
	ClassDB::bind_method(D_METHOD("llm_history"), &AgentHost::llm_history);
	ClassDB::bind_method(D_METHOD("llm_resources"), &AgentHost::llm_resources);
	ClassDB::bind_method(D_METHOD("llm_revert_writes"), &AgentHost::llm_revert_writes);
	ClassDB::bind_method(D_METHOD("llm_keep_writes"), &AgentHost::llm_keep_writes);
	ClassDB::bind_method(D_METHOD("llm_reset"), &AgentHost::llm_reset);
	ClassDB::bind_method(D_METHOD("llm_chats"), &AgentHost::llm_chats);
	ClassDB::bind_method(D_METHOD("llm_new_chat", "title"), &AgentHost::llm_new_chat, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_set_role", "chat_id", "role"), &AgentHost::llm_set_role);
	ClassDB::bind_method(D_METHOD("llm_set_roles", "chat_id", "roles"), &AgentHost::llm_set_roles);
	ClassDB::bind_method(D_METHOD("team_policy"), &AgentHost::team_policy_state);
	ClassDB::bind_method(D_METHOD("team_policy_reload"), &AgentHost::team_policy_reload);
	ClassDB::bind_method(D_METHOD("work_mode_state"), &AgentHost::work_mode_state);
	ClassDB::bind_method(D_METHOD("set_work_mode", "mode"), &AgentHost::set_work_mode);
	ClassDB::bind_method(D_METHOD("work_mode_prompt"), &AgentHost::work_mode_prompt);
	ClassDB::bind_method(D_METHOD("team_policy_allows", "role", "tool"), &AgentHost::team_policy_allows);
	ClassDB::bind_method(D_METHOD("team_policy_allows_roles", "roles", "tool"), &AgentHost::team_policy_allows_roles);
	ClassDB::bind_method(D_METHOD("chat_team_role", "chat_id"), &AgentHost::chat_team_role);
	ClassDB::bind_method(D_METHOD("chat_team_roles", "chat_id"), &AgentHost::chat_team_roles);
	ClassDB::bind_method(D_METHOD("list_tools_for_role", "session_id", "role"), &AgentHost::list_tools_for_role);
	ClassDB::bind_method(D_METHOD("list_tools_for_roles", "session_id", "roles", "read_only"), &AgentHost::list_tools_for_roles, DEFVAL(false));
	ClassDB::bind_method(D_METHOD("is_tool_read_only", "tool"), &AgentHost::is_tool_read_only);
	ClassDB::bind_method(D_METHOD("tool_policy", "session_id", "tool"), &AgentHost::tool_policy);
	ClassDB::bind_method(D_METHOD("llm_subagent_spawn", "chat_id", "session_id", "task", "roles", "max_steps", "timeout_ms", "team_mode", "write_enabled", "write_tools", "write_paths", "display_task"), &AgentHost::llm_subagent_spawn, DEFVAL(Array()), DEFVAL(12), DEFVAL(300000), DEFVAL(false), DEFVAL(false), DEFVAL(Array()), DEFVAL(Array()), DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_subagent_wait", "chat_id", "child_id"), &AgentHost::llm_subagent_wait);
	ClassDB::bind_method(D_METHOD("llm_subagent_wait_for", "chat_id", "child_id", "timeout_ms"), &AgentHost::llm_subagent_wait_for, DEFVAL(0));
	ClassDB::bind_method(D_METHOD("llm_subagent_cancel", "chat_id", "child_id", "reason"), &AgentHost::llm_subagent_cancel, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_subagent_pause", "chat_id", "child_id"), &AgentHost::llm_subagent_pause);
	ClassDB::bind_method(D_METHOD("llm_subagent_resume", "chat_id", "child_id"), &AgentHost::llm_subagent_resume);
	ClassDB::bind_method(D_METHOD("llm_subagents", "chat_id"), &AgentHost::llm_subagents);
	ClassDB::bind_method(D_METHOD("llm_team_roster", "chat_id"), &AgentHost::llm_team_roster);
	ClassDB::bind_method(D_METHOD("llm_team_spawn", "chat_id", "session_id", "tasks", "max_steps", "timeout_ms"), &AgentHost::llm_team_spawn, DEFVAL(12), DEFVAL(300000));
	ClassDB::bind_method(D_METHOD("llm_team_enqueue", "chat_id", "session_id", "tasks", "max_steps", "timeout_ms"), &AgentHost::llm_team_enqueue, DEFVAL(12), DEFVAL(300000));
	ClassDB::bind_method(D_METHOD("llm_team_auto_resume", "chat_id", "enabled"), &AgentHost::llm_team_auto_resume);
	ClassDB::bind_method(D_METHOD("llm_team_status", "chat_id"), &AgentHost::llm_team_status);
	ClassDB::bind_method(D_METHOD("llm_team_report", "chat_id"), &AgentHost::llm_team_report);
	ClassDB::bind_method(D_METHOD("llm_team_approve", "chat_id", "child_id", "approve", "reason", "actor"), &AgentHost::llm_team_approve, DEFVAL(String()), DEFVAL(String("team_lead")));
	ClassDB::bind_method(D_METHOD("llm_team_cancel", "chat_id", "child_id", "task_id"), &AgentHost::llm_team_cancel, DEFVAL(String()), DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("llm_team_queue_move", "chat_id", "task_id", "delta"), &AgentHost::llm_team_queue_move);
	ClassDB::bind_method(D_METHOD("apply_file_state_for_undo", "path", "exists", "text"), &AgentHost::apply_file_state_for_undo);
	ClassDB::bind_method(D_METHOD("is_tool_visible_default", "name"), &AgentHost::is_tool_visible_default);
	ClassDB::bind_method(D_METHOD("llm_select_chat", "chat_id"), &AgentHost::llm_select_chat);
	ClassDB::bind_method(D_METHOD("llm_rename_chat", "chat_id", "title"), &AgentHost::llm_rename_chat);
	ClassDB::bind_method(D_METHOD("llm_delete_chat", "chat_id"), &AgentHost::llm_delete_chat);
	ClassDB::bind_method(D_METHOD("ui_state"), &AgentHost::ui_state);
	ClassDB::bind_method(D_METHOD("preview_cache_stats"), &AgentHost::preview_cache_stats);
	ClassDB::bind_method(D_METHOD("ui_command", "params"), &AgentHost::ui_command);
}

} // namespace agent
