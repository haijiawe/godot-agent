/**************************************************************************/
/*  projection_service.h                                                  */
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

// ProjectionService (S2-C1): the read-only projection surface of AgentHost
// (snapshot / ui_state / llm_state / journal views / cards / chats / work-mode
// state). Methods are pure reads: they must not mutate chat, session or tool
// state. AgentHost keeps one-line forwards so ClassDB bindings and C++ callers
// stay unchanged.
class ProjectionService {
public:
	explicit ProjectionService(AgentHost *p_host) : host(p_host) {}

	Dictionary get_snapshot() const;
	Dictionary llm_state() const;
	Dictionary llm_state_chat(const String &p_chat_id) const;
	Array llm_cards() const;
	Dictionary llm_chats() const;
	Array llm_journal(int p_limit, const String &p_chat_id) const;
	Dictionary llm_journal_state(const String &p_chat_id) const;
	Dictionary llm_journal_projection(const String &p_chat_id) const;
	Dictionary ui_state() const;
	Dictionary work_mode_state() const;
	Dictionary team_policy_state() const;
	Dictionary _execution_snapshot() const;

private:
	AgentHost *host = nullptr;
};

} // namespace agent
