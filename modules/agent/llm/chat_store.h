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
		Array roles;
		uint64_t created_ms = 0;
		uint64_t updated_ms = 0;
		Array messages;
		Array approvals;
		Dictionary tool_preferences;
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
	bool set_role(const String &p_id, const String &p_role);
	bool set_roles(const String &p_id, const Array &p_roles);
	bool delete_chat(const String &p_id);
	void set_active_messages(const Array &p_messages);
	void set_active_approvals(const Array &p_approvals);
	void set_active_tool_preferences(const Dictionary &p_preferences);
	void set_messages(const String &p_id, const Array &p_messages);
	void set_approvals(const String &p_id, const Array &p_approvals);
	void set_tool_preferences(const String &p_id, const Dictionary &p_preferences);
	void set_team_state(const String &p_id, const Dictionary &p_team);
	void set_project_preferences(const Dictionary &p_preferences);
	void clear_active_messages();
	void clear_messages(const String &p_id);
	void save() const;
	String storage_path() const { return path; }
};

} // namespace agent
