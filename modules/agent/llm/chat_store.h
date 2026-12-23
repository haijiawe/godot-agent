/**************************************************************************/
/*  chat_store.h                                                          */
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

// Durable, project-scoped chat history for the native Workbench.
//
// The store owns JSON persistence and message hygiene only. It has no LLM or UI
// dependencies, so AgentHost can load a conversation before the dock exists and
// the UI can render history without replaying a model request.

#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

namespace agent {

class ChatStore {
	struct Chat {
		String id;
		String title;
		// G173: per-conversation model override. Empty means "use the global
		// agent/llm/model default", which is also what new conversations start
		// with until the user picks a model in the composer.
		String model;
		// G-DSH2: the route (provider profile) that supplies this conversation's
		// model. Empty means "the editor's active route". Model and provider are
		// chosen together, the way dsh selects {provider, model} per session.
		String provider;
		// G-DSH: reasoning effort belongs to the conversation, exactly like the
		// model. Empty means "inherit agent/llm/reasoning_effort".
		String reasoning_effort;
		Array roles;
		uint64_t created_ms = 0;
		uint64_t updated_ms = 0;
		Array messages;
		Array approvals;
		Dictionary tool_preferences;
		// DSH plan mode: the conversation plans without executing. The stored
		// preferences are the ones to restore when the mode is turned off, so a
		// deny-all sweep never becomes the user's permanent preference set.
		bool plan_mode = false;
		Dictionary plan_mode_preferences;
		// G164: durable team memory for this conversation. It stores a bounded
		// task history; live subagent objects are never serialized.
		Dictionary team;
	};

	Vector<Chat> chats;
	String active_chat_id;
	String path;
	String project_root;
	String project_identity;
	uint64_t counter = 0;
	Dictionary project_prefs;
	// Saves are coalesced: one turn appends several messages in a row and each
	// append used to rewrite the whole database (up to kMaxChats full
	// transcripts) through a temp file and a backup rename. Mutations call
	// save(), which marks the store dirty and writes at most once per
	// kSaveIntervalMs; flush() writes now, and tick() (called by the host every
	// frame) performs the deferred write.
	mutable bool dirty = false;
	mutable uint64_t last_save_ms = 0;
	// E1: 250 ms coalescing window (plan F-A4). One assistant step appends
	// several messages within a frame; without this each append rewrote and
	// backed up the whole database.
	static constexpr uint64_t kSaveIntervalMs = 250;

	bool _load_from(const String &p_path);
	void _ensure_active();
	Chat *_find_active();
	const Chat *_find_active() const;
	Chat *_find(const String &p_id);
	const Chat *_find(const String &p_id) const;
	String _next_id();
	void _touch(Chat &p_chat);
	void _prune();
	static String _project_identity_for(const String &p_project_root);
	static String _new_project_id();
	static String _legacy_path_for(const String &p_project_root);
	static bool _write_json_atomic(const String &p_path, const Dictionary &p_root);
	static void _quarantine(const String &p_path);
	static bool _archive_chats(const Array &p_chats);
	static String _title_from_messages(const Array &p_messages);
	static Array _sanitize_roles(const Array &p_roles);
	static String _sanitize_effort(const String &p_effort);
	static Array _sanitize_messages(const Array &p_messages);
	static Array _sanitize_approvals(const Array &p_approvals);
	static Dictionary _sanitize_tool_preferences(const Dictionary &p_preferences);
	static Dictionary _sanitize_team(const Dictionary &p_team);
	static Dictionary _sanitize_project_preferences(const Dictionary &p_preferences);
	static Variant _compact_value(const Variant &p_value, int p_depth);
	static void _trim_incomplete_tail(Array &r_messages);
	static bool _has_tool_result(const Array &p_messages, int p_assistant_index, const String &p_call_id);
	Dictionary _chat_meta(const Chat &p_chat) const;
	Dictionary _chat_public(const Chat &p_chat) const;

public:
	void initialize(const String &p_project_root);
	Array list_chats() const;
	Dictionary active_chat() const;
	String active_id() const { return active_chat_id; }
	String active_title() const;
	String title_of(const String &p_id) const;
	String model_of(const String &p_id) const;
	String provider_of(const String &p_id) const;
	String reasoning_effort_of(const String &p_id) const;
	bool plan_mode_of(const String &p_id) const;
	void set_plan_mode(const String &p_id, bool p_enabled);
	String role_of(const String &p_id) const;
	Array roles_of(const String &p_id) const;
	String active_role() const;
	Array active_roles() const;
	Array active_messages() const;
	Array active_approvals() const;
	Dictionary active_tool_preferences() const;
	Array messages_of(const String &p_id) const;
	Array approvals_of(const String &p_id) const;
	Dictionary tool_preferences_of(const String &p_id) const;
	Dictionary team_state_of(const String &p_id) const;
	Dictionary project_preferences() const;
	String create_chat(const String &p_title = String(), const Array &p_roles = Array());
	bool select_chat(const String &p_id);
	bool rename_chat(const String &p_id, const String &p_title);
	bool set_model(const String &p_id, const String &p_model);
	bool set_provider(const String &p_id, const String &p_provider);
	bool set_selection(const String &p_id, const String &p_provider, const String &p_model, const String &p_effort);
	bool set_reasoning_effort(const String &p_id, const String &p_effort);
	bool set_role(const String &p_id, const String &p_role);
	bool set_roles(const String &p_id, const Array &p_roles);
	bool delete_chat(const String &p_id);
	void set_active_messages(const Array &p_messages);
	void set_active_approvals(const Array &p_approvals);
	void set_active_tool_preferences(const Dictionary &p_preferences);
	void set_messages(const String &p_id, const Array &p_messages);
	// Keeps the session header in step with the first user message without
	// materializing the whole transcript into the store cache: only acts while
	// the chat still carries the placeholder title.
	bool auto_title_from_text(const String &p_id, const String &p_text);
	void set_approvals(const String &p_id, const Array &p_approvals);
	void set_tool_preferences(const String &p_id, const Dictionary &p_preferences);
	void set_team_state(const String &p_id, const Dictionary &p_team);
	void set_project_preferences(const Dictionary &p_preferences);
	void clear_active_messages();
	void clear_messages(const String &p_id);
	// Marks the store dirty and writes immediately only when the last write is
	// at least kSaveIntervalMs old; otherwise the next tick() writes it.
	void save() const;
	// Writes the store now, regardless of the coalescing window.
	void flush() const;
	// Per-frame hook: performs the deferred write once the window passed.
	void tick() const;
	String storage_path() const { return path; }
	// E1: process-wide counters behind _write_json_atomic. The coalescing probe
	// reads them to prove how many full-store writes a burst actually costs.
	static Dictionary write_stats();
	static void reset_write_stats();
};

} // namespace agent
