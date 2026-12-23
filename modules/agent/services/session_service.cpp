/**************************************************************************/
/*  session_service.cpp                                                   */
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

#include "services/session_service.h"

#include "agent_host.h"
#include "exec/exec_tools.h"
#include "external/external_server.h"
#include "llm/llm_providers.h"
#include "llm/message_content_util.h"
#include "logs/log_tail.h"
#include "plugins/plugin_tools.h"
#include "project/acceptance.h"
#include "register_tools.h"
#include "runtime/runtime_manager.h"
#include "sandbox/sandbox.h"
#include "schedule/schedule_rule.h"
#include "schedule/schedule_store.h"
#include "services/host_internal.h"
#include "skill/bundled_skills.h"
#include "skill/skill_bundled.h"
#include "skill/skill_tools.h"
#include "visual/editor_presentation.h"
#include "visual/execution_presentation.h"
#include "visual/preview_service.h"
#include "workspace/editor_file_sync.h"
#include "workspace/text.h"
#include "workspace/workspace_util.h"

#include "core/agent_metrics.h"
#include "core/agent_prompt.h"
#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/core_bind.h"
#include "core/error/error_macros.h"
#include "core/errors.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/io/json.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/message_queue.h"
#include "core/object/undo_redo.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/variant/array.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/scene_query.h"
#include "servers/display/display_server.h"

#include <cstring>

#ifdef TOOLS_ENABLED
#include "ui/dock/agent_dock.h"

#include "editor/docks/editor_dock_manager.h"
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/scene/editor_scene_tabs.h"
#include "editor/script/script_editor_plugin.h"
#include "editor/settings/editor_settings.h"
#endif

namespace agent {

#include "services/host_helpers.inc"

AgentSession *SessionService::_create_session(const String &p_tier, bool p_default) {
	const CapabilitySet requested = CapabilitySet::from_tier(p_tier);
	if (requested.is_empty()) {
		return nullptr;
	}
	AgentSession *session = memnew(AgentSession);
	session->id = "s" + itos(int64_t(++host->session_counter));
	session->tier = p_tier;
	session->mode = host->_mode_name();
	session->capabilities = requested.intersect(host->capabilities);
	session->max_tier = CapabilitySet::effective_tier_rank(p_tier, host->host_tier);
	session->created_ms = OS::get_singleton()->get_ticks_msec();
	host->sessions[session->id] = session;
	if (p_default) {
		host->default_session_id = session->id;
	}
	return session;
}

AgentSession *SessionService::_find_session(const String &p_id) const {
	HashMap<String, AgentSession *>::ConstIterator it = host->sessions.find(p_id);
	if (!it) {
		return nullptr;
	}
	return it->value;
}

void SessionService::_destroy_session(AgentSession *p_session) {
	if (p_session == nullptr) {
		return;
	}
	if (p_session->write_active) {
		p_session->write_active = false;
		p_session->write_tool = String();
	}
	if (host->runtime != nullptr) {
		host->runtime->stop_session_runs(p_session->id);
	}
	host->import_queue.release_session(p_session->id);
	host->task_store.release_session(p_session->id);
	host->resource_store.release_session(p_session->id);
	host->scene_node_store.release_session(p_session->id);
	host->engine_object_store.release_session(p_session->id);
	host->discard_staged_files(p_session->id);
	host->sessions.erase(p_session->id);
	if (host->default_session_id == p_session->id) {
		host->default_session_id = String();
	}
	host->_invalidate_tool_cache();
	memdelete(p_session);
}

String SessionService::_canonical_stage_path(const String &p_path) const {
	String path = p_path.replace("\\", "/").strip_edges();
	if (path.begins_with("res://") || path.begins_with("user://")) {
		return path.simplify_path();
	}
	if (path.is_absolute_path()) {
		const String root_path = host->path_sandbox.project_root_path();
		if (!root_path.is_empty()) {
			const String root = root_path.replace("\\", "/").trim_suffix("/");
			if (path == root) {
				return "res://";
			}
			if (path.begins_with(root + "/")) {
				return "res://" + path.substr(root.length() + 1);
			}
		}
		return path;
	}
	return ("res://" + path.trim_prefix("./")).simplify_path();
}

String SessionService::_staged_key(const String &p_session_id, const String &p_logical) const {
	return p_session_id + "|" + host->_canonical_stage_path(p_logical);
}

bool SessionService::stage_text_file(const String &p_session_id, const String &p_logical, const String &p_absolute,
		const String &p_before_text, bool p_before_exists, bool p_before_bom, const String &p_after_text,
		bool p_after_exists, bool p_bom, String &r_error) {
	if (p_session_id.is_empty()) {
		r_error = "session is required";
		return false;
	}
	const String logical = host->_canonical_stage_path(p_logical);
	if (logical.is_empty() || p_absolute.is_empty()) {
		r_error = "staged file needs a logical and absolute path";
		return false;
	}
	const String key = host->_staged_key(p_session_id, logical);
	AgentHost::StagedFile *existing = host->staged_files.getptr(key);
	if (existing != nullptr) {
		// Keep the original before-image: the review page and undo must go back
		// to the first pre-agent state, not the intermediate staged state.
		existing->absolute = p_absolute;
		existing->after_text = p_after_text;
		existing->after_exists = p_after_exists;
		existing->bom = p_bom;
		return true;
	}
	AgentHost::StagedFile staged;
	staged.logical = logical;
	staged.absolute = p_absolute;
	staged.before_text = p_before_text;
	staged.before_exists = p_before_exists;
	staged.before_bom = p_before_bom;
	staged.after_text = p_after_text;
	staged.after_exists = p_after_exists;
	staged.bom = p_bom;
	host->staged_files.insert(key, staged);
	return true;
}

bool SessionService::get_staged_text(const String &p_session_id, const String &p_path, String &r_text,
		bool &r_exists, bool *r_bom) const {
	const String key = host->_staged_key(p_session_id, p_path);
	const AgentHost::StagedFile *staged = host->staged_files.getptr(key);
	if (staged == nullptr) {
		return false;
	}
	r_exists = staged->after_exists;
	r_text = staged->after_exists ? staged->after_text : String();
	if (r_bom != nullptr) {
		*r_bom = staged->bom;
	}
	return true;
}

bool SessionService::has_staged_file(const String &p_session_id, const String &p_path) const {
	return host->staged_files.has(host->_staged_key(p_session_id, p_path));
}

void SessionService::stage_resource_save(const String &p_session_id, const String &p_logical, int p_handle,
		const String &p_path) {
	if (p_session_id.is_empty() || p_handle <= 0 || p_path.is_empty()) {
		return;
	}
	AgentHost::StagedResourceSave pending;
	pending.handle = p_handle;
	pending.path = p_path;
	host->staged_resource_saves[host->_staged_key(p_session_id, p_logical)] = pending;
}

void SessionService::discard_staged_resource_saves(const String &p_session_id, const String &p_path) {
	Vector<String> keys;
	if (p_path.is_empty()) {
		const String prefix = p_session_id + "|";
		for (const KeyValue<String, AgentHost::StagedResourceSave> &entry : host->staged_resource_saves) {
			if (entry.key.begins_with(prefix)) {
				keys.push_back(entry.key);
			}
		}
	} else {
		const String key = host->_staged_key(p_session_id, p_path);
		if (host->staged_resource_saves.has(key)) {
			keys.push_back(key);
		}
	}
	for (int i = 0; i < keys.size(); i++) {
		host->staged_resource_saves.erase(keys[i]);
	}
}

void SessionService::stage_scene_save(const String &p_session_id, const String &p_logical, int p_scene_index,
		int p_history_id, uint64_t p_version, const String &p_previous_path) {
	if (p_session_id.is_empty() || p_logical.is_empty() || p_scene_index < 0) {
		return;
	}
	AgentHost::StagedSceneSave pending;
	pending.scene_index = p_scene_index;
	pending.history_id = p_history_id;
	pending.version = p_version;
	pending.previous_path = p_previous_path;
	pending.path = p_logical;
	host->staged_scene_saves[host->_staged_key(p_session_id, p_logical)] = pending;
}

void SessionService::discard_staged_scene_saves(const String &p_session_id, const String &p_path) {
	Vector<String> keys;
	if (p_path.is_empty()) {
		const String prefix = p_session_id + "|";
		for (const KeyValue<String, AgentHost::StagedSceneSave> &entry : host->staged_scene_saves) {
			if (entry.key.begins_with(prefix)) {
				keys.push_back(entry.key);
			}
		}
	} else {
		const String key = host->_staged_key(p_session_id, p_path);
		if (host->staged_scene_saves.has(key)) {
			keys.push_back(key);
		}
	}
	for (int i = 0; i < keys.size(); i++) {
		host->staged_scene_saves.erase(keys[i]);
	}
}

Array SessionService::list_staged_files(const String &p_session_id) const {
	Array out;
	const String prefix = p_session_id + "|";
	Vector<String> keys;
	for (const KeyValue<String, AgentHost::StagedFile> &entry : host->staged_files) {
		if (entry.key.begins_with(prefix)) {
			keys.push_back(entry.key);
		}
	}
	keys.sort();
	for (int i = 0; i < keys.size(); i++) {
		const AgentHost::StagedFile *staged = host->staged_files.getptr(keys[i]);
		if (staged != nullptr) {
			out.push_back(staged->logical);
		}
	}
	return out;
}

void SessionService::_record_touched_path(const String &p_session_id, const String &p_path) {
	const String path = p_path.strip_edges();
	if (p_session_id.is_empty() || path.is_empty()) {
		return;
	}
	// Only project-space paths travel: an absolute temp path from exec.run or a
	// sandbox probe is noise for the next member and leaks the host layout.
	if (!path.begins_with("res://") && !path.begins_with("user://")) {
		return;
	}
	Vector<String> &list = host->session_touched[p_session_id];
	for (int i = list.size() - 1; i >= 0; i--) {
		if (list[i] == path) {
			list.remove_at(i);
		}
	}
	list.push_back(path);
	const int kMaxTouched = 24;
	while (list.size() > kMaxTouched) {
		list.remove_at(0);
	}
}

void SessionService::_record_touched_from_args(const String &p_session_id, const Dictionary &p_args) {
	static const char *kPathKeys[] = { "path", "scene_path", "resource_path", "file", "output_path", "to_path", "from_path" };
	for (const char *key : kPathKeys) {
		const Variant value = p_args.get(key, Variant());
		if (value.get_type() == Variant::STRING) {
			host->_record_touched_path(p_session_id, String(value));
		} else if (value.get_type() == Variant::ARRAY) {
			const Array list = value;
			for (int i = 0; i < list.size(); i++) {
				if (list[i].get_type() == Variant::STRING) {
					host->_record_touched_path(p_session_id, String(list[i]));
				}
			}
		}
	}
}

Array SessionService::session_touched_paths(const String &p_session_id, int p_limit) const {
	Array out;
	const Vector<String> *list = host->session_touched.getptr(p_session_id);
	if (list == nullptr) {
		return out;
	}
	const int start = p_limit > 0 && list->size() > p_limit ? list->size() - p_limit : 0;
	for (int i = start; i < list->size(); i++) {
		out.push_back((*list)[i]);
	}
	return out;
}

Dictionary SessionService::session_handoff(const String &p_session_id) const {
	Dictionary handoff;
	Array changed = host->list_staged_files(p_session_id);
	Array touched = host->session_touched_paths(p_session_id, 12);
	// A staged file is also a touched file; keep one list authoritative for each
	// purpose so the reader is not told the same path twice.
	Array pending_only;
	for (int i = 0; i < touched.size(); i++) {
		if (!changed.has(touched[i])) {
			pending_only.push_back(touched[i]);
		}
	}
	handoff["changed"] = changed;
	handoff["touched"] = pending_only;
	handoff["changed_count"] = changed.size();
	handoff["touched_count"] = pending_only.size();
	return handoff;
}

Dictionary SessionService::discard_staged_files(const String &p_session_id, const String &p_path) {
	Vector<String> keys;
	if (p_path.is_empty()) {
		const String prefix = p_session_id + "|";
		for (const KeyValue<String, AgentHost::StagedFile> &entry : host->staged_files) {
			if (entry.key.begins_with(prefix)) {
				keys.push_back(entry.key);
			}
		}
	} else {
		const String key = host->_staged_key(p_session_id, p_path);
		if (host->staged_files.has(key)) {
			keys.push_back(key);
		}
	}
	for (int i = 0; i < keys.size(); i++) {
		host->staged_files.erase(keys[i]);
	}
	host->discard_staged_resource_saves(p_session_id, p_path);
	host->discard_staged_scene_saves(p_session_id, p_path);
	Dictionary out;
	out["ok"] = true;
	out["discarded"] = keys.size();
	return out;
}

Dictionary SessionService::create_session(const String &p_tier) {
	if (CapabilitySet::from_tier(p_tier).is_empty()) {
		Dictionary data;
		data["param"] = "tier";
		data["expected"] = "read-only|write|danger|full";
		data["got"] = p_tier;
		data["fix"] = "use one of the documented startup tiers";
		return ToolResult::failure(err::INVALID_PARAMS, "unknown session tier", data).to_dictionary();
	}
	AgentSession *session = host->_create_session(p_tier, false);
	if (session == nullptr) {
		return ToolResult::failure(err::INTERNAL, "could not create session").to_dictionary();
	}
	Dictionary out = host->_session_to_dict(*session);
	out["capped"] = session->max_tier < CapabilitySet::tier_rank(p_tier);
	return out;
}

Dictionary SessionService::close_session(const String &p_session_id) {
	AgentSession *session = host->_find_session(p_session_id);
	if (session == nullptr) {
		Dictionary data;
		data["session_id"] = p_session_id;
		data["fix"] = "list_sessions()";
		return ToolResult::failure(err::NOT_FOUND, "session does not exist", data).to_dictionary();
	}
	if (session->id == host->default_session_id) {
		Dictionary data;
		data["session_id"] = p_session_id;
		data["fix"] = "the default session lives until module shutdown";
		return ToolResult::failure(err::PRECONDITION_FAILED, "cannot close the default session", data).to_dictionary();
	}
	if (session->write_active) {
		Dictionary data;
		data["session_id"] = p_session_id;
		data["active_tool"] = session->write_tool;
		data["fix"] = "wait for the active write to finish, then close";
		return ToolResult::failure(err::BUSY, "session has an active write", data).to_dictionary();
	}
	const String id = session->id;
	host->_destroy_session(session);
	Dictionary data;
	data["session_id"] = id;
	data["closed"] = true;
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["data"] = data;
	return out;
}

Dictionary SessionService::cancel_session(const String &p_session_id, const String &p_reason) {
	AgentSession *session = host->_find_session(p_session_id);
	if (session == nullptr) {
		Dictionary data;
		data["session_id"] = p_session_id;
		return ToolResult::failure(err::NOT_FOUND, "session does not exist", data).to_dictionary();
	}
	session->cancel.cancel(p_reason.is_empty() ? String("cancelled by caller") : p_reason);
	if (host->runtime != nullptr) {
		host->runtime->stop_session_runs(session->id);
	}
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	Dictionary data;
	data["session_id"] = session->id;
	data["cancelled"] = true;
	data["reason"] = session->cancel.get_reason();
	out["data"] = data;
	return out;
}

Dictionary SessionService::get_session(const String &p_session_id) const {
	const AgentSession *session = host->_find_session(p_session_id);
	if (session == nullptr) {
		Dictionary data;
		data["session_id"] = p_session_id;
		return ToolResult::failure(err::NOT_FOUND, "session does not exist", data).to_dictionary();
	}
	return host->_session_to_dict(*session);
}

Array SessionService::list_sessions() const {
	Array out;
	Vector<String> ids;
	for (const KeyValue<String, AgentSession *> &E : host->sessions) {
		ids.push_back(E.key);
	}
	ids.sort();
	for (int i = 0; i < ids.size(); i++) {
		const AgentSession *session = host->_find_session(ids[i]);
		if (session != nullptr) {
			out.push_back(host->_session_to_dict(*session));
		}
	}
	return out;
}

Dictionary SessionService::_session_to_dict(const AgentSession &p_session) const {
	Dictionary d;
	d["ok"] = true;
	d["id"] = p_session.id;
	d["tier"] = p_session.tier;
	d["mode"] = p_session.mode;
	d["max_tier"] = p_session.max_tier;
	d["capabilities"] = p_session.capabilities.names();
	d["created_ms"] = int64_t(p_session.created_ms);
	d["cancelled"] = p_session.cancel.is_cancelled();
	d["cancel_reason"] = p_session.cancel.get_reason();
	d["write_active"] = p_session.write_active;
	d["write_tool"] = p_session.write_tool;
	d["default"] = p_session.id == host->default_session_id;
	return d;
}

Dictionary SessionService::request_confirmation(const String &p_session_id, const StringName &p_name, const Dictionary &p_args, bool p_dry_run) {
	AgentSession *session = host->_find_session(p_session_id);
	if (session == nullptr) {
		Dictionary data;
		data["session_id"] = p_session_id;
		return ToolResult::failure(err::NOT_FOUND, "session does not exist", data).to_dictionary();
	}
	const ToolDef *def = host->registry.find(p_name);
	if (def == nullptr || !host->_tool_visible(*session, *def)) {
		Dictionary data;
		data["tool"] = String(p_name);
		data["fix"] = "request a session with the required capability/tier";
		return ToolResult::failure(err::NOT_VISIBLE, "tool is unknown or not visible in this session", data).to_dictionary();
	}
	if (!def->requires_confirmation || p_dry_run) {
		Dictionary data;
		data["tool"] = String(p_name);
		data["fix"] = "confirmation is only required for a non-dry-run call";
		return ToolResult::failure(err::PRECONDITION_FAILED, "this call does not need confirmation", data).to_dictionary();
	}
	Dictionary validated;
	ToolResult validation_failure;
	if (!_validate_tool_args_or_failure_local(host->registry, *def, p_args, "correct argument '%s' and retry", validated, validation_failure)) {
		return validation_failure.to_dictionary();
	}
	host->_prune_confirmations();
	const String digest = args_digest(validated);
	const String token = host->_issue_confirmation(session->id, String(p_name), digest);

	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	Dictionary data;
	data["token"] = token;
	data["tool"] = String(p_name);
	data["session_id"] = session->id;
	data["args_sha256"] = digest;
	data["action"] = String(p_name);
	data["expires_in_ms"] = 60000;
	out["data"] = data;
	return out;
}

String SessionService::_issue_confirmation(const String &p_session_id, const String &p_tool, const String &p_args_sha256) {
	host->_prune_confirmations();
	AgentHost::Confirmation *confirmation = memnew(AgentHost::Confirmation);
	confirmation->session_id = p_session_id;
	confirmation->tool = p_tool;
	confirmation->args_sha256 = p_args_sha256;
	confirmation->expires_ms = OS::get_singleton()->get_ticks_msec() + 60000;
	const String token = "cfm-" + itos(int64_t(++host->confirmation_counter)) + "-" + itos(int64_t(OS::get_singleton()->get_ticks_usec()));
	host->confirmations[token] = confirmation;
	return token;
}

void SessionService::_prune_confirmations() {
	const uint64_t now = OS::get_singleton()->get_ticks_msec();
	Vector<String> expired;
	for (const KeyValue<String, AgentHost::Confirmation *> &E : host->confirmations) {
		if (E.value->expires_ms <= now) {
			expired.push_back(E.key);
		}
	}
	for (int i = 0; i < expired.size(); i++) {
		AgentHost::Confirmation *item = nullptr;
		HashMap<String, AgentHost::Confirmation *>::Iterator it = host->confirmations.find(expired[i]);
		if (it) {
			item = it->value;
			host->confirmations.erase(expired[i]);
		}
		if (item != nullptr) {
			memdelete(item);
		}
	}
}

void SessionService::_record_audit(const Dictionary &p_entry) {
	const String call_id = p_entry.get("call_id", "");
	if (call_id.is_empty()) {
		return;
	}
	host->audit[call_id] = p_entry;
	host->audit_order.push_back(call_id);
	while (host->audit_order.size() > 512) {
		const String oldest = host->audit_order[0];
		host->audit_order.remove_at(0);
		host->audit.erase(oldest);
	}
}

void SessionService::apply_file_state_for_undo(const String &p_path, bool p_exists, const String &p_text) {
	if (p_path.is_empty()) {
		return;
	}
	if (!p_exists) {
		if (FileAccess::exists(p_path)) {
			const Error error = DirAccess::remove_absolute(p_path);
			if (error != OK) {
				ERR_PRINT(vformat("agent undo could not remove %s (error %d)", p_path, int(error)));
			}
		}
		return;
	}
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::WRITE);
	if (file.is_null()) {
		ERR_PRINT(vformat("agent undo could not open %s for writing", p_path));
		return;
	}
	file->store_string(p_text);
}

} // namespace agent
