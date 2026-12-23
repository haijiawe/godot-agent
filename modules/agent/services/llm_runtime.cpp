/**************************************************************************/
/*  llm_runtime.cpp                                                       */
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

#include "services/llm_runtime.h"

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

bool LlmRuntime::_chat_exists(const String &p_chat_id) const {
	if (p_chat_id.is_empty()) {
		return false;
	}
	const Array chats = host->chat_store.list_chats();
	for (int i = 0; i < chats.size(); i++) {
		if (chats[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		if (String(Dictionary(chats[i]).get("id", "")) == p_chat_id) {
			return true;
		}
	}
	return false;
}

void LlmRuntime::_ensure_active_llm() {
	const String chat_id = host->chat_store.active_id();
	host->llm = host->_llm_for_chat(chat_id, true);
	if (host->llm != nullptr && host->llm_config_cache.is_empty()) {
		// EditorSettings may not have existed when the agent was first created.
		// Retry before the first turn so a saved endpoint/key is not lost.
		host->_load_llm_settings();
		if (!host->llm_config_cache.is_empty()) {
			host->llm->configure(host->llm_config_cache);
		}
	}
}

void LlmRuntime::_destroy_llm_agent(const String &p_chat_id) {
	LlmAgent *agent = host->_llm_for_chat(p_chat_id);
	if (agent == nullptr) {
		return;
	}
	if (host->llm == agent) {
		host->llm = nullptr;
	}
	host->llm_agents.erase(p_chat_id);
	memdelete(agent);
}

void LlmRuntime::_evict_idle_llm_agents() {
	// Every chat with an agent in `llm_agents` holds its message mirror, HTTP
	// client and tool-search cache in memory for the whole editor session. The
	// store on disk is the source of truth, so an inactive chat that has not
	// changed for 15 minutes gives its agent up and the next lookup rebuilds it
	// from ChatStore + the turn journal. Never touch the active chat, an agent
	// that is streaming / awaiting approval / paused, one mid-goal (the goal
	// driver lives on the agent), or a chat with live subagents (they read the
	// parent's budget and fold their usage into it).
	const uint64_t LLM_AGENT_IDLE_EVICT_MS = 15 * 60 * 1000;
	if (host->llm_agents.size() <= 1) {
		return;
	}
	const uint64_t now_ms = Time::get_singleton() != nullptr ? Time::get_singleton()->get_ticks_msec() : 0;
	const String active_chat = host->chat_store.active_id();
	Vector<String> victims;
	for (const KeyValue<String, LlmAgent *> &E : host->llm_agents) {
		LlmAgent *agent = E.value;
		if (agent == nullptr || E.key == active_chat || agent == host->llm) {
			continue;
		}
		const uint64_t rev = agent->get_revision();
		uint64_t *seen = host->llm_agent_seen_revision.getptr(E.key);
		if (seen == nullptr || *seen != rev) {
			host->llm_agent_seen_revision[E.key] = rev;
			host->llm_agent_last_active_ms[E.key] = now_ms;
			continue;
		}
		if (agent->is_busy() || agent->is_paused() || agent->is_pause_requested()) {
			host->llm_agent_last_active_ms[E.key] = now_ms;
			continue;
		}
		const Dictionary goal = agent->goal_state();
		if (bool(goal.get("present", false)) && goal.has("next_round")) {
			host->llm_agent_last_active_ms[E.key] = now_ms;
			continue;
		}
		bool subagent_alive = false;
		for (const KeyValue<String, AgentHost::Subagent *> &S : host->subagents) {
			if (S.value != nullptr && S.value->root_chat_id == E.key &&
					(S.value->status == "running" || S.value->status == "pausing" || S.value->status == "paused")) {
				subagent_alive = true;
				break;
			}
		}
		if (subagent_alive) {
			host->llm_agent_last_active_ms[E.key] = now_ms;
			continue;
		}
		uint64_t *last = host->llm_agent_last_active_ms.getptr(E.key);
		if (last == nullptr) {
			host->llm_agent_last_active_ms[E.key] = now_ms;
			continue;
		}
		if (now_ms >= *last + LLM_AGENT_IDLE_EVICT_MS) {
			victims.push_back(E.key);
		}
	}
	for (int i = 0; i < victims.size(); i++) {
		const String chat_id = victims[i];
		LlmAgent **slot = host->llm_agents.getptr(chat_id);
		LlmAgent *agent = slot != nullptr ? *slot : nullptr;
		if (agent == nullptr || agent == host->llm) {
			continue;
		}
		host->llm_usage_archive[chat_id] = agent->usage_snapshot();
		host->_destroy_llm_agent(chat_id);
		host->llm_agent_seen_revision.erase(chat_id);
		host->llm_agent_last_active_ms.erase(chat_id);
	}
}

uint64_t LlmRuntime::_llm_revision_sum() const {
	uint64_t sum = host->chat_preferences_revision + host->subagent_revision;
	for (const KeyValue<String, LlmAgent *> &E : host->llm_agents) {
		if (E.value != nullptr) {
			sum += E.value->get_revision();
		}
	}
	return sum;
}

LlmAgent *LlmRuntime::llm_agent_for_chat(const String &p_chat_id) {
	host->_ensure_active_llm();
	if (p_chat_id.is_empty()) {
		return host->llm;
	}
	LlmAgent *agent = host->_llm_for_chat(p_chat_id);
	return agent != nullptr ? agent : host->llm;
}

void LlmRuntime::_load_llm_settings() {
#ifdef TOOLS_ENABLED
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings == nullptr) {
		return;
	}
	Dictionary options;
	Dictionary storage = _providers_storage_dup(settings);
	String active = _active_route_of(settings);
	if (storage.is_empty()) {
		// First run of the multi-provider model (G-DSH2): fold the legacy flat
		// keys into one route so an existing key/endpoint keeps working.
		Dictionary legacy;
		const char *keys[] = { "endpoint", "model", "fallback_model", "api_key", "provider", "api_style", "api_key_env", "reasoning_effort" };
		const char *prefixes[] = { "agent/llm/", "agenthost/llm/" };
		for (int i = 0; i < 8; i++) {
			for (int p = 0; p < 2; p++) {
				const String key = String(prefixes[p]) + keys[i];
				if (!settings->has_setting(key)) {
					continue;
				}
				const Variant value = settings->get_setting(key);
				if (value.get_type() == Variant::STRING && !String(value).is_empty()) {
					legacy[keys[i]] = value;
					break;
				}
			}
		}
		String route = String(legacy.get("provider", "")).strip_edges().to_lower();
		if (!_route_id_valid(route)) {
			route = "custom";
		}
		Dictionary profile;
		profile["display_name"] = route == "custom" ? TTR("Custom endpoint") : route;
		profile["endpoint"] = legacy.get("endpoint", String());
		profile["api_style"] = legacy.get("api_style", String("openai"));
		profile["api_key"] = legacy.get("api_key", String());
		profile["api_key_env"] = legacy.get("api_key_env", String());
		profile["model"] = legacy.get("model", String());
		profile["fallback_model"] = legacy.get("fallback_model", String());
		if (legacy.has("reasoning_effort")) {
			profile["reasoning_effort"] = legacy["reasoning_effort"];
		}
		if (settings->has_setting("agent/llm/api_key_required")) {
			profile["api_key_required"] = settings->get_setting("agent/llm/api_key_required");
		}
		Array models;
		if (settings->has_setting("agent/llm/provider_models")) {
			const Variant saved = settings->get_setting("agent/llm/provider_models");
			if (saved.get_type() == Variant::DICTIONARY) {
				const Dictionary lists = saved;
				const Variant list = lists.get(String(legacy.get("provider", route)), Variant());
				if (list.get_type() == Variant::ARRAY) {
					models = list;
				}
			}
		}
		profile["models"] = models;
		storage[route] = profile;
		settings->set_setting("agent/llm/providers", storage);
		settings->set_setting("agent/llm/active_route", route);
		active = route;
	}
	if (active.is_empty() || !storage.has(active)) {
		active = storage.is_empty() ? String() : String(storage.keys()[0]);
	}
	if (!active.is_empty() && storage.has(active) && storage[active].get_type() == Variant::DICTIONARY) {
		options = _profile_options(storage[active], active);
		if (!options.has("api_key_required")) {
			const LlmProviderInfo *provider = find_llm_provider(active);
			if (provider != nullptr) {
				options["api_key_required"] = provider->requires_key;
			}
		}
	}
	if (settings->has_setting("agent/llm/max_steps")) {
		options["max_steps"] = settings->get_setting("agent/llm/max_steps");
	}
	if (settings->has_setting("agent/llm/context_tokens")) {
		options["context_tokens"] = settings->get_setting("agent/llm/context_tokens");
	}
	if (settings->has_setting("agent/llm/vision_mode")) {
		options["vision_mode"] = settings->get_setting("agent/llm/vision_mode");
	}
	if (settings->has_setting("agent/llm/max_images_per_step")) {
		options["max_images_per_step"] = settings->get_setting("agent/llm/max_images_per_step");
	}
	if (settings->has_setting("agent/llm/max_images_per_turn")) {
		options["max_images_per_turn"] = settings->get_setting("agent/llm/max_images_per_turn");
	}
	if (settings->has_setting("agent/llm/max_requests_per_minute")) {
		options["max_requests_per_minute"] = settings->get_setting("agent/llm/max_requests_per_minute");
	}
	if (settings->has_setting("agent/llm/max_session_cost_usd")) {
		options["max_session_cost_usd"] = settings->get_setting("agent/llm/max_session_cost_usd");
	}
	if (settings->has_setting("agent/llm/cache_enabled")) {
		options["cache_enabled"] = settings->get_setting("agent/llm/cache_enabled");
	}
	if (settings->has_setting("agent/llm/cache_ttl_sec")) {
		options["cache_ttl_sec"] = settings->get_setting("agent/llm/cache_ttl_sec");
	}
	if (settings->has_setting("agent/llm/cache_max_entries")) {
		options["cache_max_entries"] = settings->get_setting("agent/llm/cache_max_entries");
	}
	if (!options.is_empty()) {
		host->llm_config_cache = options;
		if (host->llm != nullptr) {
			host->llm->configure(options);
		}
	}
#endif
}

void LlmRuntime::_deferred_load_llm_settings() {
	if (!host->llm_config_cache.is_empty()) {
		return;
	}
	host->_load_llm_settings();
	if (host->llm_config_cache.is_empty()) {
		return;
	}
	if (host->llm == nullptr) {
		host->llm = host->_llm_for_chat(host->chat_store.active_id(), true);
	}
	if (host->llm != nullptr) {
		host->llm->configure(host->llm_config_cache);
	}
}

bool LlmRuntime::_acquire_idle_chat_agent(const String &p_chat_id, const String &p_busy_action, LlmAgent *&r_agent, Dictionary &r_failure) {
	if (!host->_chat_exists(p_chat_id)) {
		Dictionary data;
		data["chat_id"] = p_chat_id;
		r_failure = ToolResult::failure(err::NOT_FOUND, "chat id was not found", data).to_dictionary();
		return false;
	}
	LlmAgent *agent = host->_llm_for_chat(p_chat_id, true);
	if (agent == nullptr) {
		r_failure = ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
		return false;
	}
	const String phase = String(agent->state().get("phase", "idle"));
	if (phase == "streaming" || phase == "waiting_approval") {
		r_failure = ToolResult::failure("precondition_failed", vformat("chat is busy; cancel or wait before %s", p_busy_action)).to_dictionary();
		return false;
	}
	r_agent = agent;
	return true;
}

Dictionary LlmRuntime::llm_configure(const Dictionary &p_options) {
	host->_ensure_active_llm();
	if (host->llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	_merge_llm_config_cache(host->llm_config_cache, p_options);
	const Dictionary merged = host->llm_config_cache;
#ifdef TOOLS_ENABLED
	// G-DSH2: the profile store is the source of truth. Settings-style calls
	// (tests, CLI, the settings page before it writes a profile) must not drift
	// away from it, or the picker would list a route whose endpoint is empty.
	{
		EditorSettings *settings = EditorSettings::get_singleton();
		if (settings != nullptr) {
			Dictionary storage = _providers_storage_dup(settings);
			String route = String(merged.get("provider", String())).strip_edges().to_lower();
			if (route.is_empty()) {
				route = _active_route_of(settings).to_lower();
			}
			if (!_route_id_valid(route)) {
				route = "custom";
			}
			Dictionary profile;
			if (storage.has(route) && storage[route].get_type() == Variant::DICTIONARY) {
				profile = Dictionary(storage[route]).duplicate(true);
			}
			bool touched = false;
			const char *fields[] = { "endpoint", "api_style", "api_key", "api_key_env", "model", "fallback_model" };
			for (int i = 0; i < 6; i++) {
				if (!p_options.has(fields[i])) {
					continue;
				}
				profile[fields[i]] = String(p_options[fields[i]]).strip_edges();
				touched = true;
			}
			if (p_options.has("api_key_required")) {
				profile["api_key_required"] = p_options["api_key_required"];
				touched = true;
			}
			if (touched) {
				if (String(profile.get("display_name", "")).strip_edges().is_empty()) {
					profile["display_name"] = route;
				}
				if (!profile.has("models")) {
					profile["models"] = Array();
				}
				storage[route] = profile;
				settings->set_setting("agent/llm/providers", storage);
				settings->set_setting("agent/llm/active_route", route);
			}
		}
	}
#endif
	for (const KeyValue<String, LlmAgent *> &E : host->llm_agents) {
		if (E.value != nullptr) {
			E.value->configure(merged);
			const String chat_model = host->chat_store.model_of(E.key);
			if (!chat_model.is_empty()) {
				Dictionary model_option;
				model_option["model"] = chat_model;
				E.value->configure(model_option);
			}
			// G-DSH: a conversation that picked its own reasoning effort keeps it;
			// the global setting only seeds conversations that never picked.
			const String chat_effort = host->chat_store.reasoning_effort_of(E.key);
			if (!chat_effort.is_empty()) {
				Dictionary effort_option;
				effort_option["reasoning_effort"] = chat_effort;
				E.value->configure(effort_option);
			}
		}
	}
	// A child keeps its own copy of the LLM config, so a route change would leave
	// a running team member on a dead endpoint until its timeout expires (g165:
	// both resumed members burned their whole 20 s budget on a provider that had
	// moved to a new port and never sent a single request). Push the same options
	// into live children: the in-flight request keeps its own connection, and the
	// next step or retry uses the new route. max_steps belongs to the dispatch,
	// not to the route, so restore it after the merge.
	for (const KeyValue<String, AgentHost::Subagent *> &E : host->subagents) {
		if (E.value == nullptr || E.value->agent == nullptr) {
			continue;
		}
		Dictionary child_options = merged;
		child_options["max_steps"] = E.value->max_steps;
		E.value->agent->configure(child_options);
	}
#ifdef TOOLS_ENABLED
	host->_refresh_dock();
#endif
	return host->llm->describe();
}

Dictionary LlmRuntime::llm_providers() const {
#ifdef TOOLS_ENABLED
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings == nullptr) {
		return ToolResult::failure("unsupported", "EditorSettings is not ready").to_dictionary();
	}
	const Dictionary storage = _providers_storage_dup(settings);
	const String active = String(settings->get_setting("agent/llm/active_route")).strip_edges();
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["active"] = active;
	Array routes;
	Array groups;
	for (const KeyValue<Variant, Variant> &E : storage) {
		if (E.value.get_type() != Variant::DICTIONARY) {
			continue;
		}
		const String route = String(E.key);
		const Dictionary profile = E.value;
		const Dictionary status = _profile_status(profile, route);
		routes.push_back(status);
		Dictionary group;
		group["route"] = route;
		group["display_name"] = status.get("display_name", route);
		group["routable"] = status.get("routable", false);
		group["reason"] = status.get("reason", String());
		group["models"] = status.get("models", Array());
		group["active"] = route == active;
		groups.push_back(group);
	}
	out["routes"] = routes;
	out["groups"] = groups;
	out["count"] = routes.size();
	return out;
#else
	return ToolResult::failure("unsupported", "provider profiles need the editor build").to_dictionary();
#endif
}

Dictionary LlmRuntime::llm_route_status(const String &p_route) const {
#ifdef TOOLS_ENABLED
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings == nullptr) {
		return ToolResult::failure("unsupported", "EditorSettings is not ready").to_dictionary();
	}
	const Dictionary storage = _providers_storage_dup(settings);
	const String route = p_route.strip_edges().is_empty()
			? _active_route_of(settings)
			: p_route.strip_edges();
	if (!storage.has(route) || storage[route].get_type() != Variant::DICTIONARY) {
		Dictionary data;
		data["route"] = route;
		return ToolResult::failure(err::NOT_FOUND, "provider route was not found", data).to_dictionary();
	}
	Dictionary out = _profile_status(Dictionary(storage[route]), route);
	out["ok"] = true;
	out["code"] = err::OK;
	return out;
#else
	return ToolResult::failure("unsupported", "provider profiles need the editor build").to_dictionary();
#endif
}

Dictionary LlmRuntime::llm_upsert_provider(const Dictionary &p_profile) {
#ifdef TOOLS_ENABLED
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings == nullptr) {
		return ToolResult::failure("unsupported", "EditorSettings is not ready").to_dictionary();
	}
	const String route = String(p_profile.get("route", "")).strip_edges().to_lower();
	if (!_route_id_valid(route)) {
		Dictionary data;
		data["route"] = route;
		return ToolResult::failure("precondition_failed", "route must match ^[a-z][a-z0-9]*(-[a-z0-9]+)*$", data).to_dictionary();
	}
	Dictionary storage = _providers_storage_dup(settings);
	Dictionary profile;
	if (storage.has(route) && storage[route].get_type() == Variant::DICTIONARY) {
		profile = Dictionary(storage[route]).duplicate(true);
	}
	const char *fields[] = { "display_name", "endpoint", "api_style", "api_key", "api_key_env", "model", "fallback_model", "reasoning_effort" };
	for (int i = 0; i < 8; i++) {
		if (!p_profile.has(fields[i])) {
			continue;
		}
		const Variant value = p_profile[fields[i]];
		if (value.get_type() == Variant::STRING) {
			profile[fields[i]] = String(value).strip_edges();
		} else {
			profile[fields[i]] = value;
		}
	}
	if (p_profile.has("api_key_required")) {
		profile["api_key_required"] = p_profile["api_key_required"];
	}
	if (p_profile.has("models")) {
		const Variant raw_models = p_profile["models"];
		Array models;
		if (raw_models.get_type() == Variant::ARRAY) {
			const Array list = raw_models;
			for (int i = 0; i < list.size(); i++) {
				if (list[i].get_type() != Variant::STRING) {
					continue;
				}
				const String model = String(list[i]).strip_edges();
				if (!model.is_empty() && !models.has(model)) {
					models.push_back(model);
				}
			}
		}
		profile["models"] = models;
	}
	if (!profile.has("display_name") || String(profile.get("display_name", "")).strip_edges().is_empty()) {
		profile["display_name"] = route;
	}
	if (!profile.has("api_style")) {
		profile["api_style"] = "openai";
	}
	storage[route] = profile;
	settings->set_setting("agent/llm/providers", storage);
	Dictionary status = _profile_status(profile, route);
	const bool requested_active = !p_profile.has("activate") || bool(p_profile.get("activate", false));
	// Saving a profile that cannot route must not steal the global route: the
	// next send would be blocked and the user would have to pick the old
	// provider back by hand.
	const bool activate = requested_active && bool(status.get("routable", false));
	if (activate) {
		settings->set_setting("agent/llm/active_route", route);
		Dictionary options = _profile_options(profile, route);
		_merge_llm_config_cache(host->llm_config_cache, options);
		host->_configure_llm_agents_for_route(route, options);
	}
	status["ok"] = true;
	status["code"] = err::OK;
	status["activated"] = activate;
	status["activate_requested"] = requested_active;
#ifdef TOOLS_ENABLED
	host->_refresh_dock();
#endif
	return status;
#else
	return ToolResult::failure("unsupported", "provider profiles need the editor build").to_dictionary();
#endif
}

Dictionary LlmRuntime::llm_delete_provider(const String &p_route) {
#ifdef TOOLS_ENABLED
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings == nullptr) {
		return ToolResult::failure("unsupported", "EditorSettings is not ready").to_dictionary();
	}
	const String route = p_route.strip_edges();
	Dictionary storage = _providers_storage_dup(settings);
	if (!storage.has(route)) {
		Dictionary data;
		data["route"] = route;
		return ToolResult::failure(err::NOT_FOUND, "provider route was not found", data).to_dictionary();
	}
	storage.erase(route);
	settings->set_setting("agent/llm/providers", storage);
	const String active = String(settings->get_setting("agent/llm/active_route")).strip_edges();
	if (active == route) {
		const String next = storage.is_empty() ? String() : String(storage.keys()[0]);
		settings->set_setting("agent/llm/active_route", next);
	}
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["route"] = route;
	out["count"] = storage.size();
#ifdef TOOLS_ENABLED
	host->_refresh_dock();
#endif
	return out;
#else
	return ToolResult::failure("unsupported", "provider profiles need the editor build").to_dictionary();
#endif
}

Dictionary LlmRuntime::llm_set_active_route(const String &p_route) {
#ifdef TOOLS_ENABLED
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings == nullptr) {
		return ToolResult::failure("unsupported", "EditorSettings is not ready").to_dictionary();
	}
	const String route = p_route.strip_edges();
	Dictionary storage = _providers_storage_dup(settings);
	if (!storage.has(route) || storage[route].get_type() != Variant::DICTIONARY) {
		Dictionary data;
		data["route"] = route;
		return ToolResult::failure(err::NOT_FOUND, "provider route was not found", data).to_dictionary();
	}
	Dictionary status = _profile_status(Dictionary(storage[route]), route);
	// Activating a profile that cannot route would block every unpinned chat on
	// the next send; refuse here and let the caller explain why.
	if (!bool(status.get("routable", false))) {
		status["ok"] = false;
		status["code"] = "precondition_failed";
		status["active"] = _active_route_of(settings);
		status["message"] = status.get("reason", "Provider cannot route yet");
		return status;
	}
	settings->set_setting("agent/llm/active_route", route);
	Dictionary options = _profile_options(Dictionary(storage[route]), route);
	_merge_llm_config_cache(host->llm_config_cache, options);
	host->_configure_llm_agents_for_route(route, options);
	status["ok"] = true;
	status["code"] = err::OK;
	status["active"] = route;
#ifdef TOOLS_ENABLED
	host->_refresh_dock();
#endif
	return status;
#else
	return ToolResult::failure("unsupported", "provider profiles need the editor build").to_dictionary();
#endif
}

Dictionary LlmRuntime::llm_select_chat_selection(const String &p_chat_id, const Dictionary &p_selection) {
#ifdef TOOLS_ENABLED
	LlmAgent *agent = nullptr;
	Dictionary failure;
	if (!host->_acquire_idle_chat_agent(p_chat_id, "switching models", agent, failure)) {
		return failure;
	}
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings == nullptr) {
		return ToolResult::failure("unsupported", "EditorSettings is not ready").to_dictionary();
	}
	Dictionary storage = _providers_storage_dup(settings);
	const String active = String(settings->get_setting("agent/llm/active_route")).strip_edges();
	String route = String(p_selection.get("provider", p_selection.get("route", String()))).strip_edges();
	if (route.is_empty()) {
		route = host->chat_store.provider_of(p_chat_id);
	}
	if (route.is_empty()) {
		route = active;
	}
	if (route.is_empty() || !storage.has(route) || storage[route].get_type() != Variant::DICTIONARY) {
		Dictionary data;
		data["route"] = route;
		return ToolResult::failure(err::NOT_FOUND, "provider route was not found", data).to_dictionary();
	}
	const Dictionary profile = storage[route];
	const String model = String(p_selection.get("model", profile.get("model", String()))).strip_edges();
	if (model.is_empty()) {
		return ToolResult::failure("precondition_failed", "model id cannot be empty").to_dictionary();
	}
	const String effort = p_selection.has("reasoning_effort")
			? String(p_selection["reasoning_effort"]).strip_edges()
			: host->chat_store.reasoning_effort_of(p_chat_id);
	if (!host->chat_store.set_selection(p_chat_id, route, model, effort)) {
		return ToolResult::failure(err::NOT_FOUND, "chat id was not found").to_dictionary();
	}
	Dictionary options = _profile_options(profile, route);
	options["model"] = model;
	if (!effort.is_empty()) {
		options["reasoning_effort"] = effort;
	}
	agent->configure(options);
	_merge_llm_config_cache(host->llm_config_cache, options);
	settings->set_setting("agent/llm/active_route", route);
	// Remember the pick inside the profile too, so reopening the editor restores
	// the same selection and a fresh conversation starts from it.
	Dictionary updated = profile.duplicate(true);
	updated["model"] = model;
	if (!effort.is_empty()) {
		updated["reasoning_effort"] = effort;
	}
	storage[route] = updated;
	settings->set_setting("agent/llm/providers", storage);
	if (host->chat_store.active_id() == p_chat_id) {
		host->llm = agent;
	}
	Dictionary status = _profile_status(updated, route);
	Dictionary out = agent->state();
	for (const KeyValue<Variant, Variant> &E : status) {
		out[E.key] = E.value;
	}
	out["ok"] = true;
	out["code"] = err::OK;
	out["chat_id"] = p_chat_id;
	out["provider"] = route;
	out["model"] = model;
#ifdef TOOLS_ENABLED
	host->_refresh_dock();
#endif
	return out;
#else
	return ToolResult::failure("unsupported", "provider profiles need the editor build").to_dictionary();
#endif
}

Dictionary LlmRuntime::llm_describe() const {
	if (host->llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	return host->llm->describe();
}

void LlmRuntime::llm_reload_settings() {
	host->_load_llm_settings();
	if (host->llm == nullptr) {
		host->_ensure_active_llm();
	}
	if (host->llm != nullptr && !host->llm_config_cache.is_empty()) {
		host->llm->configure(host->llm_config_cache);
	}
}

Dictionary LlmRuntime::llm_cache_stats() const {
	Dictionary out;
	out["ok"] = true;
	out["code"] = "ok";
	out["cache"] = host->llm_cache.stats();
	if (host->llm != nullptr) {
		const Dictionary described = host->llm->describe();
		out["enabled"] = described.get("cache_enabled", false);
		out["ttl_sec"] = described.get("cache_ttl_sec", 300);
		out["max_entries"] = described.get("cache_max_entries", 32);
	}
	return out;
}

Dictionary LlmRuntime::llm_cache_clear() {
	host->llm_cache.clear();
	return host->llm_cache_stats();
}

Dictionary LlmRuntime::llm_ask(const String &p_prompt, const String &p_session_id, const Array &p_images) {
	host->_ensure_active_llm();
	if (host->llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	const String session = p_session_id.is_empty() ? host->default_session_id : p_session_id;
	return host->llm->ask(p_prompt, session, false, _normalize_user_attachment_args(p_images));
}

Dictionary LlmRuntime::llm_steer(const String &p_prompt, const String &p_session_id, const Array &p_images, const String &p_chat_id) {
	host->_ensure_active_llm();
	LlmAgent *agent = p_chat_id.is_empty() ? host->llm : host->_llm_for_chat(p_chat_id);
	if (agent == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	const Array images = _normalize_user_attachment_args(p_images);
	if (!agent->is_busy()) {
		const String session = p_session_id.is_empty() ? host->default_session_id : p_session_id;
		Dictionary out = agent->ask(p_prompt, session, false, images);
		out["queued"] = false;
		return out;
	}
	agent->steer(p_prompt, images);
	Dictionary out;
	out["ok"] = true;
	out["queued"] = true;
	out["pending"] = agent->pending_steer_count();
	out["mode"] = "next_step";
	return out;
}

Dictionary LlmRuntime::llm_steer_remove(const String &p_chat_id, int p_index) {
	host->_ensure_active_llm();
	LlmAgent *agent = p_chat_id.is_empty() ? host->llm : host->_llm_for_chat(p_chat_id);
	if (agent == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	return agent->steer_remove(p_index);
}

Dictionary LlmRuntime::llm_retry() {
	host->_ensure_active_llm();
	if (host->llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	return host->llm->retry(host->default_session_id);
}

Dictionary LlmRuntime::llm_retry_tool(const String &p_call_id, const Dictionary &p_args, bool p_override_args) {
	host->_ensure_active_llm();
	if (host->llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	return host->llm->retry_tool(p_call_id, p_args, p_override_args);
}

Dictionary LlmRuntime::llm_fork(const String &p_chat_id, int p_message_index, const String &p_prompt, const Array &p_images) {
	host->_ensure_active_llm();
	const String source_id = p_chat_id.is_empty() ? host->chat_store.active_id() : p_chat_id;
	LlmAgent *agent = source_id.is_empty() ? host->llm : host->_llm_for_chat(source_id, true);
	if (agent == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	if (agent->is_busy()) {
		return ToolResult::failure("busy", "finish or cancel this chat before forking it").to_dictionary();
	}
	// The fork is a new chat with a new append-only log. The parent log is never
	// truncated or rewritten; only the completed prefix is copied into the child.
	const Array visible = agent->history();
	if (p_message_index < 0 || p_message_index >= visible.size() ||
			visible[p_message_index].get_type() != Variant::DICTIONARY) {
		return ToolResult::failure("invalid_params", "message_index does not point to a message").to_dictionary();
	}
	const Dictionary source_message = visible[p_message_index];
	if (String(source_message.get("role", "")) != "user") {
		return ToolResult::failure("invalid_params", "message_index must point to a user message").to_dictionary();
	}
	String prompt = p_prompt;
	if (prompt.strip_edges().is_empty()) {
		prompt = message_content_text(source_message.get("content", Variant()));
	}
	if (prompt.strip_edges().is_empty()) {
		return ToolResult::failure("invalid_params", "prompt is empty").to_dictionary();
	}
	Array prefix;
	for (int i = 0; i < p_message_index; i++) {
		if (visible[i].get_type() == Variant::DICTIONARY) {
			prefix.push_back(visible[i]);
		}
	}
	const String source_title = host->chat_store.title_of(source_id);
	const String title = TTR("Fork of {v}").format(Dictionary({ { "v", source_title.is_empty() ? TTR("New Chat") : source_title } }));
	const Array roles = host->chat_store.roles_of(source_id);
	const String child_id = host->chat_store.create_chat(title, roles);
	host->chat_store.set_selection(child_id, host->chat_store.provider_of(source_id), host->chat_store.model_of(source_id), host->chat_store.reasoning_effort_of(source_id));
	host->chat_store.set_messages(child_id, prefix);
	host->chat_store.set_approvals(child_id, host->chat_store.approvals_of(source_id));
	host->chat_store.set_tool_preferences(child_id, host->chat_store.tool_preferences_of(source_id));
	host->chat_store.set_plan_mode(child_id, host->chat_store.plan_mode_of(source_id));
	host->chat_store.set_team_state(child_id, host->chat_store.team_state_of(source_id));
	LlmAgent *child = host->_llm_for_chat(child_id, true);
	if (child == nullptr) {
		return ToolResult::failure("unsupported", "could not initialize the forked chat").to_dictionary();
	}
	child->note_fork(source_id, p_message_index);
	host->llm = child;
	host->_load_visual_history(child_id);
	Dictionary out = child->ask(prompt, host->default_session_id, false, _normalize_user_attachment_args(p_images));
	out["chat_id"] = child_id;
	out["parent_chat_id"] = source_id;
	out["forked"] = true;
#ifdef TOOLS_ENABLED
	host->_refresh_dock();
#endif
	return out;
}

Dictionary LlmRuntime::llm_retry_failed_tools(const String &p_chat_id) {
	host->_ensure_active_llm();
	LlmAgent *agent = p_chat_id.is_empty() ? host->llm : host->_llm_for_chat(p_chat_id, true);
	if (agent == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	Dictionary out = agent->retry_failed_tools(host->default_session_id);
	if (!p_chat_id.is_empty()) {
		out["chat_id"] = p_chat_id;
	}
	return out;
}

Dictionary LlmRuntime::llm_approve(bool p_approve, const String &p_reason, bool p_remember, const String &p_preference) {
	host->_ensure_active_llm();
	if (host->llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	return host->llm->approve(p_approve, p_reason, p_remember, p_preference);
}

Dictionary LlmRuntime::llm_approve_all(bool p_approve, const String &p_reason, bool p_remember, const String &p_preference) {
	Vector<String> chat_ids;
	for (const KeyValue<String, LlmAgent *> &E : host->llm_agents) {
		if (E.value == nullptr) {
			continue;
		}
		const Dictionary state = E.value->state();
		if (String(state.get("phase", "")) == "waiting_approval") {
			chat_ids.push_back(E.key);
		}
	}
	Array results;
	int approved_count = 0;
	int rejected_count = 0;
	for (int i = 0; i < chat_ids.size(); i++) {
		LlmAgent *agent = host->_llm_for_chat(chat_ids[i], false);
		if (agent == nullptr) {
			continue;
		}
		Dictionary result = agent->approve(p_approve, p_reason, p_remember, p_preference);
		Dictionary item;
		item["chat_id"] = chat_ids[i];
		item["title"] = host->chat_store.title_of(chat_ids[i]);
		item["ok"] = result.get("ok", false);
		item["approved"] = result.get("approved", false);
		if (!bool(result.get("ok", false))) {
			item["code"] = result.get("code", String());
			item["message"] = result.get("message", String());
		} else if (p_approve) {
			approved_count++;
		} else {
			rejected_count++;
		}
		results.push_back(item);
	}
	Dictionary out;
	out["ok"] = true;
	out["count"] = results.size();
	out["approved"] = approved_count;
	out["rejected"] = rejected_count;
	out["results"] = results;
	return out;
}

Array LlmRuntime::llm_pending_approvals() const {
	Array out;
	for (const KeyValue<String, LlmAgent *> &E : host->llm_agents) {
		if (E.value == nullptr) {
			continue;
		}
		const Dictionary state = E.value->state();
		if (String(state.get("phase", "")) != "waiting_approval") {
			continue;
		}
		const Dictionary pending = state.get("pending_approval", Dictionary());
		if (pending.is_empty()) {
			continue;
		}
		Dictionary item;
		item["chat_id"] = E.key;
		item["title"] = host->chat_store.title_of(E.key);
		item["tool"] = pending.get("tool", String());
		item["args"] = pending.get("args", Dictionary()).duplicate(true);
		item["call_id"] = pending.get("call_id", String());
		item["expires_in_ms"] = pending.get("expires_in_ms", 0);
		out.push_back(item);
	}
	return out;
}

Dictionary LlmRuntime::llm_context_ambient(const String &p_chat_id) const {
	Dictionary out;
	out["project_root"] = host->project_root;
	out["mode"] = host->_mode_name();
	out["tier"] = host->host_tier;
	out["visible_tools"] = host->list_tools().size();
	out["chat_title"] = p_chat_id.is_empty() ? host->chat_store.active_title() : host->chat_store.title_of(p_chat_id);

	const Dictionary memory = host->design_memory();
	if (bool(memory["available"])) {
		const Dictionary files = memory["files"];
		Dictionary brief;
		brief["directory"] = ".agent";
		const String keys[4] = { "design.md", "style.md", "assets.toml", "decisions.log" };
		const int clips[4] = { 1400, 800, 900, 800 };
		for (int i = 0; i < 4; i++) {
			const Dictionary info = files[keys[i]];
			if (!bool(info["present"])) {
				continue;
			}
			String content = info["content"];
			if (content.length() > clips[i]) {
				content = content.substr(0, clips[i]) + "\n[truncated; read .agent/" + keys[i] + "]";
			}
			brief[keys[i]] = content;
		}
		out["design_memory"] = brief;
	}

	const Dictionary task = host->task_store.snapshot(host->default_session_id);
	if (!task.is_empty()) {
		Dictionary summary;
		summary["task_id"] = task.get("task_id", "");
		summary["title"] = task.get("title", "");
		summary["state"] = task.get("state", "");
		summary["step_count"] = task.get("step_count", 0);
		summary["acceptance_count"] = task.get("acceptance_count", 0);
		summary["acceptance_passed"] = task.get("acceptance_passed", 0);
		Array failed;
		const Array steps = task.get("steps", Array());
		for (int i = 0; i < steps.size() && failed.size() < 8; i++) {
			if (steps[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary step = steps[i];
			if (String(step.get("state", "")) != "failed") {
				continue;
			}
			Dictionary item;
			item["id"] = step.get("id", "");
			item["intent"] = step.get("intent", "");
			item["tool"] = step.get("tool", "");
			item["error_code"] = step.get("error_code", "");
			item["attempts"] = step.get("attempts", 0);
			failed.push_back(item);
		}
		summary["failed_steps"] = failed;
		out["task"] = summary;
	}

#ifdef TOOLS_ENABLED
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor != nullptr) {
		Node *root = editor->get_edited_scene_root();
		out["edited_scene"] = root != nullptr ? root->get_scene_file_path() : String();
		out["edited_scene_root"] = root != nullptr ? String(root->get_name()) : String();

		EditorSelection *selection = editor->get_selection();
		Array selected_nodes;
		int selected_count = 0;
		if (root != nullptr && selection != nullptr) {
			const List<Node *> selected = selection->get_full_selected_node_list();
			selected_count = selected.size();
			for (Node *node : selected) {
				if (selected_nodes.size() >= 8) {
					break;
				}
				if (node == nullptr || (node != root && !root->is_ancestor_of(node))) {
					continue;
				}
				Dictionary item;
				item["name"] = String(node->get_name());
				item["type"] = node->get_class();
				item["path"] = node == root ? String(".") : String(root->get_path_to(node));
				selected_nodes.push_back(item);
			}
		}
		out["selected_nodes"] = selected_nodes;
		out["selected_count"] = selected_count;

		ScriptEditor *script_editor = ScriptEditor::get_singleton();
		if (script_editor != nullptr) {
			ScriptEditorBase *current_editor = script_editor->get_current_editor();
			if (current_editor != nullptr) {
				const Ref<Resource> current_resource = current_editor->get_edited_resource();
				if (current_resource.is_valid() && !current_resource->get_path().is_empty()) {
					out["open_script"] = current_resource->get_path();
				}
			}
			Array open_scripts;
			const Vector<Ref<Script>> scripts = script_editor->get_open_scripts();
			for (const Ref<Script> &script : scripts) {
				if (script.is_null() || script->get_path().is_empty()) {
					continue;
				}
				open_scripts.push_back(script->get_path());
				if (open_scripts.size() >= 8) {
					break;
				}
			}
			out["open_scripts"] = open_scripts;
		}

		EditorSettings *settings = EditorSettings::get_singleton();
		if (settings != nullptr) {
			Array recent_scenes;
			const Array stored = settings->get_project_metadata("recent_files", "scenes", Array());
			for (int i = 0; i < stored.size() && recent_scenes.size() < 8; i++) {
				if (stored[i].get_type() == Variant::STRING && !String(stored[i]).is_empty()) {
					recent_scenes.push_back(stored[i]);
				}
			}
			out["recent_scenes"] = recent_scenes;
		}
	}
#endif
	const Array team_history = host->_team_history_for_chat(p_chat_id.is_empty() ? host->chat_active_id() : p_chat_id);
	if (!team_history.is_empty()) {
		Array recent;
		for (int i = 0; i < team_history.size() && recent.size() < 6; i++) {
			if (team_history[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary task = team_history[i];
			Dictionary item;
			item["role"] = task.get("role_label", task.get("role", ""));
			item["status"] = task.get("status", "");
			const String child_id = String(task.get("child_id", ""));
			if (!child_id.is_empty()) {
				item["child_id"] = child_id;
			}
			String task_text = String(task.get("display_task", task.get("task", ""))).strip_edges();
			if (task_text.length() > 240) {
				task_text = task_text.substr(0, 240) + String::utf8("…");
			}
			item["task"] = task_text;
			String result = String(task.get("text", "")).strip_edges();
			const int result_chars = result.length();
			if (result_chars > 420) {
				result = result.substr(0, 420) + String::utf8("…");
				// This ambient snapshot carries a preview only. Say where the full
				// report lives, otherwise the model reads the ellipsis as "the
				// member produced nothing useful" and re-dispatches the same task.
				result += agent_prompt_is_chinese()
						? vformat(String::utf8("（以上为预览，完整汇报共 %d 字符：用 agent.team action=status child_id=%s 读全文）"), result_chars, child_id)
						: vformat(" (preview only; the full report is %d chars: read it with agent.team action=status child_id=%s)", result_chars, child_id);
			}
			item["result"] = result;
			recent.push_back(item);
		}
		out["team_history"] = recent;
	}
	const String ambient_chat = p_chat_id.is_empty() ? host->chat_active_id() : p_chat_id;
	const Array team_queue = host->_team_queue_for_chat(ambient_chat);
	if (!team_queue.is_empty()) {
		Array recent_queue;
		for (int i = 0; i < team_queue.size() && recent_queue.size() < 6; i++) {
			if (team_queue[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary task = team_queue[i];
			Dictionary item;
			item["role"] = task.get("role_label", task.get("role", ""));
			item["status"] = "queued";
			item["resume_count"] = int(task.get("resume_count", 0));
			String task_text = String(task.get("display_task", task.get("task", ""))).strip_edges();
			if (task_text.length() > 240) {
				task_text = task_text.substr(0, 240) + String::utf8("…");
			}
			item["task"] = task_text;
			recent_queue.push_back(item);
		}
		out["team_queue"] = recent_queue;
		out["team_auto_resume"] = host->_team_auto_resume_for_chat(ambient_chat);
	}
	return out;
}

Dictionary LlmRuntime::llm_context() const {
	if (host->llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	Dictionary out = host->llm->context_state();
	out["ok"] = true;
	out["code"] = "ok";
	out["ambient"] = host->llm_context_ambient();
	return out;
}

Dictionary LlmRuntime::llm_cancel() {
	if (host->llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	host->_cancel_subagents_for_chat(host->chat_store.active_id(), "parent request was cancelled");
	return host->llm->cancel();
}

Dictionary LlmRuntime::llm_set_chat_model(const String &p_chat_id, const String &p_model) {
	return host->chat_service.llm_set_chat_model(p_chat_id, p_model);
}

Dictionary LlmRuntime::llm_set_chat_effort(const String &p_chat_id, const String &p_effort) {
	return host->chat_service.llm_set_chat_effort(p_chat_id, p_effort);
}

} // namespace agent
