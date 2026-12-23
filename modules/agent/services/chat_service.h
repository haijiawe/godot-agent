/**************************************************************************/
/*  chat_service.h                                                        */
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

// ChatService (S2-C1): chat-level mutations (plan mode, tool preferences) and
// the ChatStore read/write accessors used by the dock and ClassDB bindings.
// AgentHost keeps one-line forwards so bindings and C++ callers are unchanged.
class ChatService {
public:
	explicit ChatService(AgentHost *p_host) : host(p_host) {}

	bool chat_plan_mode(const String &p_chat_id) const;
	Dictionary llm_plan_state(const String &p_chat_id) const;
	Dictionary llm_set_chat_plan_mode(const String &p_chat_id, bool p_enabled);
	Dictionary llm_forget_preference(const String &p_tool, const String &p_chat_id);
	Dictionary llm_clear_preferences(const String &p_chat_id);

	// Chat lifecycle and per-chat turn control.
	Dictionary llm_new_chat(const String &p_title);
	Dictionary llm_select_chat(const String &p_chat_id);
	Dictionary llm_rename_chat(const String &p_chat_id, const String &p_title);
	Dictionary llm_delete_chat(const String &p_chat_id);
	Dictionary llm_set_chat_model(const String &p_chat_id, const String &p_model);
	Dictionary llm_set_chat_effort(const String &p_chat_id, const String &p_effort);
	Dictionary llm_retry_chat(const String &p_chat_id);
	Dictionary llm_retry_tool_chat(const String &p_chat_id, const String &p_call_id, const Dictionary &p_args, bool p_override_args);
	Dictionary llm_approve_chat(const String &p_chat_id, bool p_approve, const String &p_reason, bool p_remember, const String &p_preference);
	Dictionary llm_cancel_chat(const String &p_chat_id);

	Array chat_active_messages() const;
	Array chat_active_approvals() const;
	Array chat_messages(const String &p_chat_id) const;
	Array chat_approvals(const String &p_chat_id) const;
	Dictionary chat_tool_preferences(const String &p_chat_id) const;
	void chat_store_messages(const Array &p_messages);
	void chat_store_approvals(const Array &p_approvals);
	void chat_store_messages(const String &p_chat_id, const Array &p_messages);
	void chat_store_auto_title(const String &p_chat_id, const String &p_text);
	void chat_store_approvals(const String &p_chat_id, const Array &p_approvals);
	void chat_store_tool_preferences(const String &p_chat_id, const Dictionary &p_preferences);
	void chat_clear_messages();
	void chat_clear_messages(const String &p_chat_id);

private:
	AgentHost *host = nullptr;
};

} // namespace agent
