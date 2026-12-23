/**************************************************************************/
/*  tool_dispatch_service.h                                               */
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

#include "core/session.h"
#include "core/string/ustring.h"
#include "core/tool.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

namespace agent {

class AgentHost;

// ToolDispatchService (S2-C1): ui_command dispatch, call_tool_in_session and _finalize_tool_call lifted out of AgentHost.
// AgentHost keeps one-line forwards so ClassDB bindings and C++ callers stay unchanged.
class ToolDispatchService {
public:
	explicit ToolDispatchService(AgentHost *p_host) : host(p_host) {}

	Dictionary ui_command(const Dictionary &p_params);
	ToolResult _call_tool_in_session(const String &p_session_id, const StringName &p_name, const Dictionary &p_args, bool p_dry_run, bool p_legacy_confirmed, const String &p_confirm_token, int64_t p_timeout_ms, const String &p_call_id, const String &p_external_call_id = String(), const String &p_chat_id = String(), bool p_stage_writes = false);
	void _finalize_tool_call(AgentSession &p_session, const StringName &p_name, const Dictionary &p_args, ToolResult &r_result, int64_t p_dispatch_us, int64_t p_elapsed_us, uint64_t p_started_ms, bool p_dry_run, const String &p_external_call_id = String(), const String &p_chat_id = String());

private:
	AgentHost *host = nullptr;
};

} // namespace agent
