/**************************************************************************/
/*  session_service.h                                                     */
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

// SessionService (S2-C3): session lifecycle, staging layer, touched paths, handoff, confirmations, audit and undo file state.
// AgentHost keeps one-line forwards so ClassDB bindings and C++ callers stay unchanged.
class SessionService {
public:
	explicit SessionService(AgentHost *p_host) : host(p_host) {}

	AgentSession *_create_session(const String &p_tier, bool p_default);
	AgentSession *_find_session(const String &p_id) const;
	void _destroy_session(AgentSession *p_session);
	String _canonical_stage_path(const String &p_path) const;
	String _staged_key(const String &p_session_id, const String &p_logical) const;
	bool stage_text_file(const String &p_session_id, const String &p_logical, const String &p_absolute, const String &p_before_text, bool p_before_exists, bool p_before_bom, const String &p_after_text, bool p_after_exists, bool p_bom, String &r_error);
	bool get_staged_text(const String &p_session_id, const String &p_path, String &r_text, bool &r_exists, bool *r_bom = nullptr) const;
	bool has_staged_file(const String &p_session_id, const String &p_path) const;
	void stage_resource_save(const String &p_session_id, const String &p_logical, int p_handle, const String &p_path);
	void discard_staged_resource_saves(const String &p_session_id, const String &p_path = String());
	void stage_scene_save(const String &p_session_id, const String &p_logical, int p_scene_index, int p_history_id, uint64_t p_version, const String &p_previous_path);
	void discard_staged_scene_saves(const String &p_session_id, const String &p_path = String());
	Array list_staged_files(const String &p_session_id) const;
	void _record_touched_path(const String &p_session_id, const String &p_path);
	void _record_touched_from_args(const String &p_session_id, const Dictionary &p_args);
	Array session_touched_paths(const String &p_session_id, int p_limit = 12) const;
	Dictionary session_handoff(const String &p_session_id) const;
	Dictionary discard_staged_files(const String &p_session_id, const String &p_path = String());
	Dictionary create_session(const String &p_tier);
	Dictionary close_session(const String &p_session_id);
	Dictionary cancel_session(const String &p_session_id, const String &p_reason);
	Dictionary get_session(const String &p_session_id) const;
	Array list_sessions() const;
	Dictionary _session_to_dict(const AgentSession &p_session) const;
	Dictionary request_confirmation(const String &p_session_id, const StringName &p_name, const Dictionary &p_args, bool p_dry_run);
	String _issue_confirmation(const String &p_session_id, const String &p_tool, const String &p_args_sha256);
	void _prune_confirmations();
	void _record_audit(const Dictionary &p_entry);
	void apply_file_state_for_undo(const String &p_path, bool p_exists, const String &p_text);

private:
	AgentHost *host = nullptr;
};

} // namespace agent
