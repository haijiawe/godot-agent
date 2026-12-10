#pragma once

#include "core/tool.h"

#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

namespace agent {

// Session-scoped task state for the native agent. The store owns plans, steps,
// acceptance criteria and the last tool result summary; it never owns UI.
class TaskStore {
	HashMap<String, Dictionary> tasks;
	HashMap<String, String> current_task;
	uint64_t counter = 0;

	String _next_id();
	void _load();
	void _save() const;
	Dictionary _public_task(const Dictionary &p_task, bool p_include_steps = true) const;
	Array _available_ids(const String &p_session_id) const;
	Dictionary *_find_task(const String &p_task_id);
	const Dictionary *_find_task(const String &p_task_id) const;

public:
	TaskStore();
	ToolResult plan(const String &p_session_id, const Dictionary &p_args, bool p_dry_run);
	ToolResult status(const String &p_session_id, const Dictionary &p_args) const;
	ToolResult verify(const String &p_session_id, const Dictionary &p_args, bool p_dry_run);
	ToolResult cleanup(const Dictionary &p_args, bool p_dry_run);
	void record_tool_result(const String &p_session_id, const String &p_tool, const Dictionary &p_args, const ToolResult &p_result);
	void release_session(const String &p_session_id);
	Dictionary snapshot(const String &p_session_id) const;
};

} // namespace agent
