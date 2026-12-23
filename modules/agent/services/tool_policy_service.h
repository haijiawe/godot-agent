/**************************************************************************/
/*  tool_policy_service.h                                                 */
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

// ToolPolicyService (S2-C3): tool visibility/capability/policy gating, role filtering, parallel tool bodies.
// AgentHost keeps one-line forwards so ClassDB bindings and C++ callers stay unchanged.
class ToolPolicyService {
public:
	explicit ToolPolicyService(AgentHost *p_host) : host(p_host) {}

	bool _tool_visible(const AgentSession &p_session, const ToolDef &p_def) const;
	bool _is_write_tool(const ToolDef &p_def) const;
	bool _captures_visual_preview(const ToolDef &p_def) const;
	Dictionary tool_capabilities() const;
	Array list_tools_for_session(const String &p_session_id) const;
	Array list_tools_for_role(const String &p_session_id, const String &p_role) const;
	Array list_tools_for_roles(const String &p_session_id, const Array &p_roles, bool p_read_only = false) const;
	bool is_tool_read_only(const String &p_tool) const;
	Dictionary tool_policy(const String &p_session_id, const String &p_tool) const;
	Dictionary execute_parallel_tool_body(const String &p_session_id, const String &p_tool, const Dictionary &p_args, const String &p_chat_id, const String &p_call_id);
	Dictionary finalize_parallel_tool_body(const String &p_session_id, const String &p_tool, const Dictionary &p_args, const Dictionary &p_outcome, const String &p_chat_id);
	bool subagent_can_spawn(const String &p_chat_id) const;
	bool is_subagent_orchestration_tool(const String &p_chat_id, const String &p_tool) const;
	Array list_subagent_orchestration_tools(const String &p_session_id, const String &p_chat_id) const;

private:
	AgentHost *host = nullptr;
};

} // namespace agent
