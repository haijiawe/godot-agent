/**************************************************************************/
/*  agent_host.cpp                                                        */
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

AgentHost *AgentHost::singleton = nullptr;

#include "services/host_helpers.inc"

String team_name_for_preset(const String &p_preset) {
	return _team_name_for_preset(p_preset);
}

AgentHost *AgentHost::get_singleton() {
	return singleton;
}

void AgentHost::_on_scene_version_changed(uint64_t p_history_object_id) {
	uint64_t version = 2;
	HashMap<uint64_t, uint64_t>::Iterator it = scene_versions.find(p_history_object_id);
	if (it) {
		it->value++;
		version = it->value;
	} else {
		scene_versions.insert(p_history_object_id, 2);
	}
	Dictionary data;
	data["history_object_id"] = int64_t(p_history_object_id);
	data["scene_version"] = int64_t(version);
	emit_event("scene", data);
}

void AgentHost::emit_event(const String &p_type, const Dictionary &p_data) {
	automation_service.emit_event(p_type, p_data);
}

void AgentHost::emit_kernel_event(const Dictionary &p_event) {
	automation_service.emit_kernel_event(p_event);
}

bool AgentHost::register_hook(const String &p_name, const String &p_phase, const Callable &p_handler) {
	return automation_service.register_hook(p_name, p_phase, p_handler);
}

bool AgentHost::unregister_hook(const String &p_name) {
	return automation_service.unregister_hook(p_name);
}

Array AgentHost::list_hooks() const {
	return automation_service.list_hooks();
}

bool AgentHost::has_hooks(const String &p_phase) const {
	return automation_service.has_hooks(p_phase);
}

Dictionary AgentHost::run_hook_phase(const String &p_phase, const Dictionary &p_context) {
	return automation_service.run_hook_phase(p_phase, p_context);
}

Array AgentHost::get_persisted_events(uint64_t p_since_seq, int p_limit) const {
	return automation_service.get_persisted_events(p_since_seq, p_limit);
}

uint64_t AgentHost::get_oldest_event_seq() const {
	return automation_service.get_oldest_event_seq();
}

Array AgentHost::get_events(uint64_t p_since_seq, int p_limit) const {
	return automation_service.get_events(p_since_seq, p_limit);
}

uint64_t AgentHost::_ensure_scene_version_connected(Node *p_scene_root) {
#ifdef TOOLS_ENABLED
	if (p_scene_root == nullptr) {
		return 0;
	}
	EditorUndoRedoManager *manager = EditorUndoRedoManager::get_singleton();
	if (manager == nullptr) {
		return 0;
	}
	const int history_id = manager->get_history_id_for_object(p_scene_root);
	UndoRedo *undo_redo = manager->get_history_undo_redo(history_id);
	if (undo_redo == nullptr) {
		return 0;
	}
	const uint64_t history_object_id = uint64_t(undo_redo->get_instance_id());
	if (scene_versions.has(history_object_id)) {
		return history_object_id;
	}
	if (undo_redo->connect("version_changed", callable_mp(this, &AgentHost::_on_scene_version_changed).bind(history_object_id)) == OK) {
		scene_versions.insert(history_object_id, 1);
		return history_object_id;
	}
#endif
	return 0;
}

uint64_t AgentHost::get_scene_version(Node *p_scene_root) {
	const uint64_t history_object_id = _ensure_scene_version_connected(p_scene_root);
	HashMap<uint64_t, uint64_t>::Iterator it = scene_versions.find(history_object_id);
	if (it) {
		return it->value;
	}
	return 1;
}

AgentHost *AgentHost::create_singleton() {
	if (singleton == nullptr) {
		singleton = memnew(AgentHost);
	}
	return singleton;
}

void AgentHost::destroy_singleton() {
	if (singleton != nullptr) {
		singleton->deinitialize();
		memdelete(singleton);
		singleton = nullptr;
	}
}

void AgentHost::_read_cmdline() {
	const List<String> args = OS::get_singleton()->get_cmdline_args();
	bool read_only_requested = false;
	for (const String &arg : args) {
		if (arg == "--agent-read-only") {
			read_only_requested = true;
		} else if (arg == "--agent-write") {
			write_requested = true;
		} else if (arg == "--agent-full") {
			write_requested = true;
			danger_requested = true;
			full_requested = true;
		} else if (arg == "--agent-allow-danger") {
			write_requested = true;
			danger_requested = true;
		} else if (arg == "--agent-frame-smoke") {
			frame_smoke = true;
		} else if (arg == "--agent-contract-probe") {
			contract_probe = true;
		} else if (arg.begins_with("--agent-external-port=")) {
			external_port = arg.substr(String("--agent-external-port=").length()).to_int();
		} else if (arg.begins_with("--agent-external-bind=")) {
			external_bind = arg.substr(String("--agent-external-bind=").length()).strip_edges();
		} else if (arg.begins_with("--agent-external-token=")) {
			external_token = arg.substr(String("--agent-external-token=").length());
		} else if (arg.begins_with("--agent-external-clients-file=")) {
			external_clients_file = arg.substr(String("--agent-external-clients-file=").length()).strip_edges();
		} else if (arg.begins_with("--agent-external-tls-cert=")) {
			external_tls_cert = arg.substr(String("--agent-external-tls-cert=").length());
		} else if (arg.begins_with("--agent-external-tls-key=")) {
			external_tls_key = arg.substr(String("--agent-external-tls-key=").length());
		} else if (arg.begins_with("--agent-external-tls-client-ca=")) {
			external_tls_client_ca = arg.substr(String("--agent-external-tls-client-ca=").length());
		} else if (arg.begins_with("--agent-external-quota-file=")) {
			external_quota_file = arg.substr(String("--agent-external-quota-file=").length());
		} else if (arg.begins_with("--agent-external-quota-per-minute=")) {
			external_quota_limit = arg.substr(String("--agent-external-quota-per-minute=").length()).to_int();
		} else if (arg.begins_with("--agent-external-quota-window-seconds=")) {
			external_quota_window_seconds = arg.substr(String("--agent-external-quota-window-seconds=").length()).to_int();
		} else if (arg.begins_with("--agent-team-policy=")) {
			team_policy_path = arg.substr(String("--agent-team-policy=").length()).strip_edges();
		} else if (arg.begins_with("--agent-bundled-skills=")) {
			bundled_skills_enabled = arg.substr(String("--agent-bundled-skills=").length()).strip_edges() != "0";
		}
	}
	// An interactive editor is a working tool, not a spectator: start writable
	// and keep every state-changing call behind the confirmation gate. Headless
	// automation and exported games still start read-only unless a flag raises
	// the tier. --agent-read-only is the explicit escape hatch for tests/CI.
	host_tier = (editor_mode && !headless_mode) ? "write" : "read-only";
	if (write_requested) {
		host_tier = "write";
	}
	if (danger_requested) {
		host_tier = "danger";
	}
	if (full_requested) {
		host_tier = "full";
	}
	if (read_only_requested) {
		host_tier = "read-only";
	}
	capabilities = CapabilitySet::from_tier(host_tier);
	if (full_requested) {
		// F5: an explicit startup warning. --agent-full disables the tool tier
		// gates for this whole process, so it must never be silent.
		print_line("AGENT_FULL_WARNING --agent-full enabled: every tool, including unrestricted writes and danger operations, is exposed to the model for this process");
	}
}

#ifdef TOOLS_ENABLED
// Forward declarations for the provider-profile helpers defined further down.
#endif

LlmAgent *AgentHost::_llm_for_chat(const String &p_chat_id, bool p_create) {
	for (const KeyValue<String, LlmAgent *> &E : llm_agents) {
		if (E.key == p_chat_id && E.value != nullptr) {
			return E.value;
		}
	}
	if (!p_create || p_chat_id.is_empty()) {
		return nullptr;
	}
	if (llm_config_cache.is_empty()) {
		// The host can be constructed before EditorSettings is ready. Retry here
		// so a chat created later still inherits the saved endpoint/key instead
		// of silently starting from provider defaults.
		_load_llm_settings();
	}
	LlmAgent *agent = memnew(LlmAgent(this, &llm_cache));
	llm_agents[p_chat_id] = agent;
	if (!llm_config_cache.is_empty()) {
		agent->configure(llm_config_cache);
	}
	// G-DSH2: a conversation may pin its own provider route. Re-applying the
	// route profile here is what lets two chats talk to two different endpoints
	// in the same editor session.
#ifdef TOOLS_ENABLED
	const String chat_provider = chat_store.provider_of(p_chat_id);
	if (!chat_provider.is_empty()) {
		EditorSettings *settings = EditorSettings::get_singleton();
		if (settings != nullptr) {
			const Dictionary storage = _providers_storage_dup(settings);
			if (storage.has(chat_provider) && storage[chat_provider].get_type() == Variant::DICTIONARY) {
				Dictionary route_options = _profile_options(Dictionary(storage[chat_provider]), chat_provider);
				if (!route_options.is_empty()) {
					agent->configure(route_options);
				}
			}
		}
	}
#endif
	// G173: the conversation owns its model choice. New chats start empty and
	// inherit the global default (which is updated to the last explicit pick),
	// while an existing chat restores its own model across editor restarts.
	const String chat_model = chat_store.model_of(p_chat_id);
	if (!chat_model.is_empty()) {
		Dictionary model_option;
		model_option["model"] = chat_model;
		agent->configure(model_option);
	}
	const String chat_effort = chat_store.reasoning_effort_of(p_chat_id);
	if (!chat_effort.is_empty()) {
		Dictionary effort_option;
		effort_option["reasoning_effort"] = chat_effort;
		agent->configure(effort_option);
	}
	agent->load_messages(chat_store.messages_of(p_chat_id), chat_store.approvals_of(p_chat_id), p_chat_id);
	// An evicted chat comes back with its usage ledger intact (see _evict_idle_llm_agents).
	Dictionary *archived_usage = llm_usage_archive.getptr(p_chat_id);
	if (archived_usage != nullptr && !archived_usage->is_empty()) {
		agent->restore_usage(*archived_usage);
	}
	return agent;
}

LlmAgent *AgentHost::_llm_for_chat(const String &p_chat_id) const {
	for (const KeyValue<String, LlmAgent *> &E : llm_agents) {
		if (E.key == p_chat_id && E.value != nullptr) {
			return E.value;
		}
	}
	return nullptr;
}

bool AgentHost::_chat_exists(const String &p_chat_id) const {
	return llm_runtime._chat_exists(p_chat_id);
}

void AgentHost::_ensure_active_llm() {
	llm_runtime._ensure_active_llm();
}

void AgentHost::_destroy_llm_agent(const String &p_chat_id) {
	llm_runtime._destroy_llm_agent(p_chat_id);
}

void AgentHost::_evict_idle_llm_agents() {
	llm_runtime._evict_idle_llm_agents();
}

uint64_t AgentHost::_llm_revision_sum() const {
	return llm_runtime._llm_revision_sum();
}

void AgentHost::initialize() {
	if (initialized) {
		return;
	}
	recent_calls.clear();
	initialized = true;
	next_event_seq = 1;
	const Array persisted = get_persisted_events(0, 256);
	for (int i = 0; i < persisted.size(); i++) {
		const Dictionary item = persisted[i];
		const uint64_t seq = uint64_t(int64_t(item.get("seq", 0)));
		if (seq >= next_event_seq) {
			next_event_seq = seq + 1;
		}
	}
	editor_mode = Engine::get_singleton()->is_editor_hint();
	const DisplayServer *display_server = DisplayServer::get_singleton();
	headless_mode = display_server != nullptr && display_server->get_name() == "headless";
	_read_cmdline();
	path_sandbox.init();
	project_root = path_sandbox.project_root_path();
	PreviewService::set_project_root(project_root);
	_load_team_policy();
	chat_store.initialize(project_root);
	_load_visual_history(chat_store.active_id());
	const Dictionary project_prefs = chat_store.project_preferences();
	const String saved_mode = String(project_prefs.get("work_mode", "")).strip_edges();
	if (saved_mode == "game" || saved_mode == "engine") {
		const String preset = saved_mode == "game" ? String("godot-game-team") : String("godot-engine-team");
		String preset_error;
		if (team_policy.apply_builtin_preset(preset, preset_error)) {
			work_mode = saved_mode;
		} else {
			print_line("AGENT_WORK_MODE_RESTORE_ERROR " + preset_error);
			work_mode = team_policy.get_preset() == "godot-engine-team" ? "engine" : (team_policy.get_preset() == "godot-game-team" ? "game" : "project");
		}
	} else if (saved_mode == "project") {
		work_mode = "project";
	} else if (team_policy.get_preset() == "godot-game-team") {
		work_mode = "game";
	} else if (team_policy.get_preset() == "godot-engine-team") {
		work_mode = "engine";
	} else {
		work_mode = "project";
	}
	_restore_team_history();
	code_service.initialize(project_root);
	git_service.initialize(project_root);
	runtime = memnew(RuntimeManager(this));
	if (runtime != nullptr) {
		runtime->initialize();
	}
	llm = nullptr;
	_ensure_active_llm();
	_load_llm_settings();
	MessageQueue::get_singleton()->push_callable(callable_mp(this, &AgentHost::_deferred_load_llm_settings));
	register_g0_tools(registry);
	register_plugin_tools(registry);
	// The roster is folded into the `skill.load` description during startup so the
	// first model request already advertises installed skills.
	skills_reload();
	// Same reason for playbooks: the shipped procedure index must be visible in
	// the first model request, not after a discovery round trip.
	playbooks_reload();
	if (contract_probe) {
		register_probe_tools(registry);
	}
	default_session_id = String();
	AgentSession *default_session = _create_session(host_tier, true);
	if (default_session != nullptr) {
		default_session_id = default_session->id;
	}
	if (external_port > 0) {
		// The same localhost bridge serves editor and exported games. Tool
		// visibility still follows the host tier and editor_mode, so a game
		// process only exposes runtime tools.
		Dictionary external_clients;
		bool clients_ok = true;
		if (!external_clients_file.is_empty()) {
			if (!external_token.is_empty()) {
				print_line("AGENT_EXTERNAL_CLIENTS_ERROR clients file and single token are mutually exclusive");
				clients_ok = false;
			} else {
				String clients_error;
				if (_load_external_clients_file_local(external_clients_file, external_clients, clients_error) != OK) {
					print_line("AGENT_EXTERNAL_CLIENTS_ERROR " + clients_error);
					clients_ok = false;
				}
			}
		}
		if (clients_ok) {
			external = memnew(ExternalServer(this));
			if (external->start(external_port, external_token, external_tls_cert, external_tls_key,
						external_tls_client_ca, external_quota_file, external_quota_limit, external_quota_window_seconds,
						external_bind, external_clients)) {
				print_line("AGENT_EXTERNAL_LISTENING port=" + itos(external_port) +
						" bind=" + external_bind +
						" tls=" + (external_tls_cert.is_empty() ? "0" : "1") +
						" mtls=" + (external_tls_client_ca.is_empty() ? "0" : "1") +
						" quota=" + (external_quota_file.is_empty() ? "connection" : "persistent") +
						" clients=" + itos(external_clients.size()) +
						" limit=" + itos(external_quota_limit));
				if (!external->requires_auth()) {
					// F5: no token configured. The dock shows this as a permanent
					// "local, no auth" badge; the startup log says the same.
					print_line("AGENT_EXTERNAL_NO_AUTH port=" + itos(external_port) + " bind=" + external_bind +
							" hint=any local process can call tools; pass --agent-external-token= or --agent-external-clients-file= to require auth");
				}
			} else {
				print_line("AGENT_EXTERNAL_LISTEN_FAILED port=" + itos(external_port));
				memdelete(external);
				external = nullptr;
			}
		}
	}
	if (MessageQueue::get_singleton() != nullptr) {
		MessageQueue::get_singleton()->push_callable(callable_mp(this, &AgentHost::_deferred_attach));
	} else {
		_deferred_attach();
	}
}

Dictionary AgentHost::external_status() const {
	Dictionary out;
	out["listening"] = false;
	out["requires_auth"] = false;
	out["port"] = 0;
	out["bind"] = external_bind;
	if (external != nullptr) {
		out["listening"] = external->is_listening();
		out["requires_auth"] = external->requires_auth();
		out["port"] = external_port;
	}
	return out;
}

void AgentHost::deinitialize() {
	if (!initialized) {
		return;
	}
	initialized = false;
	mcp_manager.stop();
	mcp_loaded = false;
	_save_visual_history();
	// Event journals are authoritative; flush every live projection into the
	// ChatStore cache once, right before the editor goes away.
	for (const KeyValue<String, LlmAgent *> &E : llm_agents) {
		if (E.value != nullptr && !E.value->is_busy()) {
			E.value->persist_cache();
		}
	}
	chat_store.flush();
	if (event_file.is_valid()) {
		event_file->flush();
		event_file->close();
		event_file = Ref<FileAccess>();
	}
	if (frame_hooked && SceneTree::get_singleton() != nullptr) {
		SceneTree::get_singleton()->disconnect("process_frame", callable_mp(this, &AgentHost::_on_process_frame));
		frame_hooked = false;
	}
#ifdef TOOLS_ENABLED
	for (const KeyValue<uint64_t, uint64_t> &E : scene_versions) {
		Object *object = ObjectDB::get_instance(ObjectID(E.key));
		UndoRedo *undo_redo = Object::cast_to<UndoRedo>(object);
		if (undo_redo != nullptr) {
			undo_redo->disconnect("version_changed", callable_mp(this, &AgentHost::_on_scene_version_changed).bind(E.key));
		}
	}
	scene_versions.clear();
#endif

	if (external != nullptr) {
		memdelete(external);
		external = nullptr;
	}

	Vector<String> session_ids;
	for (const KeyValue<String, AgentSession *> &E : sessions) {
		session_ids.push_back(E.key);
	}
	for (int i = 0; i < session_ids.size(); i++) {
		AgentSession *session = _find_session(session_ids[i]);
		if (session != nullptr) {
			_destroy_session(session);
		}
	}
	sessions.clear();
	default_session_id = String();
	game_commands.clear();

	// Resource refs must be dropped while the ResourceLoader / ObjectDB are
	// still alive; doing it after engine teardown turns a clean quit into a
	// shutdown crash.
	import_queue.clear();
	resource_store.clear();
	scene_node_store.clear();
	engine_object_store.clear();

	for (const KeyValue<String, Confirmation *> &E : confirmations) {
		memdelete(E.value);
	}
	confirmations.clear();
	audit.clear();
	audit_order.clear();

	registry = ToolRegistry();
	call_times_us.clear();
	frame_times_us.clear();
	clear_scene_cache();
	Vector<String> subagent_ids;
	for (const KeyValue<String, Subagent *> &E : subagents) {
		subagent_ids.push_back(E.key);
	}
	for (int i = 0; i < subagent_ids.size(); i++) {
		_destroy_subagent(subagent_ids[i]);
	}
	subagents.clear();
	subagent_roles.clear();
	team_dispatch_pending.clear();
	for (const KeyValue<String, LlmAgent *> &E : llm_agents) {
		if (E.value != nullptr) {
			memdelete(E.value);
		}
	}
	llm_agents.clear();
	llm_agent_seen_revision.clear();
	llm_agent_last_active_ms.clear();
	llm_usage_archive.clear();
	llm = nullptr;
	llm_config_cache.clear();
	recent_calls.clear();
	if (runtime != nullptr) {
		runtime->shutdown();
		memdelete(runtime);
		runtime = nullptr;
	}
	// AGENT_PERF_TRACE: one machine-readable metrics line on clean shutdown.
	AgentMetrics::singleton().trace_snapshot("exit");
}

AgentSession *AgentHost::_create_session(const String &p_tier, bool p_default) {
	return session_service._create_session(p_tier, p_default);
}

AgentSession *AgentHost::_find_session(const String &p_id) const {
	return session_service._find_session(p_id);
}

void AgentHost::_destroy_session(AgentSession *p_session) {
	session_service._destroy_session(p_session);
}

String AgentHost::_canonical_stage_path(const String &p_path) const {
	return session_service._canonical_stage_path(p_path);
}

String AgentHost::_staged_key(const String &p_session_id, const String &p_logical) const {
	return session_service._staged_key(p_session_id, p_logical);
}

bool AgentHost::stage_text_file(const String &p_session_id, const String &p_logical, const String &p_absolute, const String &p_before_text, bool p_before_exists, bool p_before_bom, const String &p_after_text, bool p_after_exists, bool p_bom, String &r_error) {
	return session_service.stage_text_file(p_session_id, p_logical, p_absolute, p_before_text, p_before_exists, p_before_bom, p_after_text, p_after_exists, p_bom, r_error);
}

bool AgentHost::get_staged_text(const String &p_session_id, const String &p_path, String &r_text, bool &r_exists, bool *r_bom) const {
	return session_service.get_staged_text(p_session_id, p_path, r_text, r_exists, r_bom);
}

bool AgentHost::has_staged_file(const String &p_session_id, const String &p_path) const {
	return session_service.has_staged_file(p_session_id, p_path);
}

void AgentHost::stage_resource_save(const String &p_session_id, const String &p_logical, int p_handle, const String &p_path) {
	session_service.stage_resource_save(p_session_id, p_logical, p_handle, p_path);
}

void AgentHost::discard_staged_resource_saves(const String &p_session_id, const String &p_path) {
	session_service.discard_staged_resource_saves(p_session_id, p_path);
}

void AgentHost::stage_scene_save(const String &p_session_id, const String &p_logical, int p_scene_index, int p_history_id, uint64_t p_version, const String &p_previous_path) {
	session_service.stage_scene_save(p_session_id, p_logical, p_scene_index, p_history_id, p_version, p_previous_path);
}

void AgentHost::discard_staged_scene_saves(const String &p_session_id, const String &p_path) {
	session_service.discard_staged_scene_saves(p_session_id, p_path);
}

Array AgentHost::list_staged_files(const String &p_session_id) const {
	return session_service.list_staged_files(p_session_id);
}

void AgentHost::_record_touched_path(const String &p_session_id, const String &p_path) {
	session_service._record_touched_path(p_session_id, p_path);
}

void AgentHost::_record_touched_from_args(const String &p_session_id, const Dictionary &p_args) {
	session_service._record_touched_from_args(p_session_id, p_args);
}

Array AgentHost::session_touched_paths(const String &p_session_id, int p_limit) const {
	return session_service.session_touched_paths(p_session_id, p_limit);
}

Dictionary AgentHost::session_handoff(const String &p_session_id) const {
	return session_service.session_handoff(p_session_id);
}

Dictionary AgentHost::discard_staged_files(const String &p_session_id, const String &p_path) {
	return session_service.discard_staged_files(p_session_id, p_path);
}

Dictionary AgentHost::apply_staged_files(const String &p_session_id) {
	return staging_service.apply_staged_files(p_session_id);
}

bool AgentHost::_tool_visible(const AgentSession &p_session, const ToolDef &p_def) const {
	return tool_policy_service._tool_visible(p_session, p_def);
}

bool AgentHost::_is_write_tool(const ToolDef &p_def) const {
	return tool_policy_service._is_write_tool(p_def);
}

bool AgentHost::_captures_visual_preview(const ToolDef &p_def) const {
	return tool_policy_service._captures_visual_preview(p_def);
}

Array AgentHost::_visual_history_snapshot(const String &p_chat_id) const {
	return automation_service._visual_history_snapshot(p_chat_id);
}

void AgentHost::_load_visual_history(const String &p_chat_id) {
	automation_service._load_visual_history(p_chat_id);
}

void AgentHost::_save_visual_history() const {
	automation_service._save_visual_history();
}

Dictionary AgentHost::_execution_snapshot() const {
	return projection_service._execution_snapshot();
}

void AgentHost::_poll_visual_preview() {
	automation_service._poll_visual_preview();
}

String AgentHost::_mode_name() const {
	if (!editor_mode) {
		return "game";
	}
	return headless_mode ? "headless" : "editor";
}

String AgentHost::_next_call_id() {
	return allocate_call_id();
}

String AgentHost::allocate_call_id() {
	return "call-" + itos(int64_t(call_counter.fetch_add(1, std::memory_order_relaxed) + 1));
}

bool AgentHost::validate_tool_args_for_fast_path(const StringName &p_name, const Dictionary &p_args, Dictionary &r_validated) const {
	const ToolDef *def = registry.find(p_name);
	if (def == nullptr) {
		return false;
	}
	String param;
	String expected;
	String got;
	String reason;
	return registry.validate_args(*def, p_args, r_validated, param, expected, got, reason);
}

bool AgentHost::is_tool_visible_default(const StringName &p_name) const {
	const AgentSession *session = _find_session(default_session_id);
	const ToolDef *def = registry.find(p_name);
	return session != nullptr && def != nullptr && _tool_visible(*session, *def) &&
			(is_full_access() || !team_policy.is_loaded() || team_policy.allows(team_policy.get_default_role(), String(p_name)));
}

void AgentHost::_prune_confirmations() {
	session_service._prune_confirmations();
}

void AgentHost::_record_audit(const Dictionary &p_entry) {
	session_service._record_audit(p_entry);
}

Dictionary AgentHost::_session_to_dict(const AgentSession &p_session) const {
	return session_service._session_to_dict(p_session);
}

#ifdef TOOLS_ENABLED
void AgentHost::_ensure_dock() {
	if (dock != nullptr || !editor_mode) {
		return;
	}
	EditorDockManager *manager = EditorDockManager::get_singleton();
	if (manager == nullptr) {
		return;
	}
	dock = memnew(AgentDock);
	manager->add_dock(dock);
	dock->make_visible();
	_refresh_dock();
	print_line("AGENT_DOCK_READY");
}

void AgentHost::_refresh_dock() {
	if (dock != nullptr) {
		ui_revision++;
		Dictionary snapshot = get_snapshot();
		snapshot["ui_revision"] = int64_t(ui_revision);
		dock->refresh(snapshot);
		dock_call_count = call_count;
		dock_llm_revision = _llm_revision_sum();
	}
}
#else
void AgentHost::_ensure_dock() {}
void AgentHost::_refresh_dock() {}
#endif

void AgentHost::_load_team_policy() {
	automation_service._load_team_policy();
}

#ifdef TOOLS_ENABLED
#endif

void AgentHost::_load_llm_settings() {
	llm_runtime._load_llm_settings();
}

void AgentHost::_deferred_load_llm_settings() {
	llm_runtime._deferred_load_llm_settings();
}

void AgentHost::_deferred_attach() {
	automation_service._deferred_attach();
}

void AgentHost::_on_process_frame() {
	automation_service._on_process_frame();
}

Array AgentHost::list_tools() const {
	return list_tools_for_session(default_session_id);
}

Dictionary AgentHost::mcp_status() const {
	return bridge_service.mcp_status();
}

Dictionary AgentHost::mcp_reload() {
	return bridge_service.mcp_reload();
}

Dictionary AgentHost::mcp_config_text() const {
	return bridge_service.mcp_config_text();
}

Dictionary AgentHost::mcp_save_config(const String &p_text) {
	return bridge_service.mcp_save_config(p_text);
}

Array AgentHost::skill_roots() const {
	return automation_service.skill_roots();
}

LlmAgent *AgentHost::llm_agent_for_chat(const String &p_chat_id) {
	return llm_runtime.llm_agent_for_chat(p_chat_id);
}

Dictionary AgentHost::schedule_tick(int64_t p_now_ms) {
	return automation_service.schedule_tick(p_now_ms);
}

Dictionary AgentHost::goal_state(const String &p_chat_id) {
	return automation_service.goal_state(p_chat_id);
}

Dictionary AgentHost::goal_start(const String &p_chat_id, const String &p_text, int p_max_rounds) {
	return automation_service.goal_start(p_chat_id, p_text, p_max_rounds);
}

Dictionary AgentHost::goal_end(const String &p_chat_id, const String &p_reason, const String &p_note) {
	return automation_service.goal_end(p_chat_id, p_reason, p_note);
}

void AgentHost::_refresh_skill_tool_summary() {
	automation_service._refresh_skill_tool_summary();
}

Dictionary AgentHost::skills_reload() {
	return automation_service.skills_reload();
}

Dictionary AgentHost::skills_status() {
	return automation_service.skills_status();
}

void AgentHost::_refresh_playbook_tool_summary() {
	automation_service._refresh_playbook_tool_summary();
}

Dictionary AgentHost::playbooks_reload() {
	return automation_service.playbooks_reload();
}

Array AgentHost::playbook_roots() const {
	return automation_service.playbook_roots();
}

Dictionary AgentHost::tool_capabilities() const {
	return tool_policy_service.tool_capabilities();
}

Array AgentHost::list_tools_for_session(const String &p_session_id) const {
	return tool_policy_service.list_tools_for_session(p_session_id);
}

Array AgentHost::list_tools_for_role(const String &p_session_id, const String &p_role) const {
	return tool_policy_service.list_tools_for_role(p_session_id, p_role);
}

Array AgentHost::list_tools_for_roles(const String &p_session_id, const Array &p_roles, bool p_read_only) const {
	return tool_policy_service.list_tools_for_roles(p_session_id, p_roles, p_read_only);
}

bool AgentHost::is_tool_read_only(const String &p_tool) const {
	return tool_policy_service.is_tool_read_only(p_tool);
}

Dictionary AgentHost::tool_policy(const String &p_session_id, const String &p_tool) const {
	return tool_policy_service.tool_policy(p_session_id, p_tool);
}

Dictionary AgentHost::execute_parallel_tool_body(const String &p_session_id, const String &p_tool, const Dictionary &p_args, const String &p_chat_id, const String &p_call_id) {
	return tool_policy_service.execute_parallel_tool_body(p_session_id, p_tool, p_args, p_chat_id, p_call_id);
}

Dictionary AgentHost::finalize_parallel_tool_body(const String &p_session_id, const String &p_tool, const Dictionary &p_args, const Dictionary &p_outcome, const String &p_chat_id) {
	return tool_policy_service.finalize_parallel_tool_body(p_session_id, p_tool, p_args, p_outcome, p_chat_id);
}

bool AgentHost::subagent_can_spawn(const String &p_chat_id) const {
	return tool_policy_service.subagent_can_spawn(p_chat_id);
}

bool AgentHost::is_subagent_orchestration_tool(const String &p_chat_id, const String &p_tool) const {
	return tool_policy_service.is_subagent_orchestration_tool(p_chat_id, p_tool);
}

Array AgentHost::list_subagent_orchestration_tools(const String &p_session_id, const String &p_chat_id) const {
	return tool_policy_service.list_subagent_orchestration_tools(p_session_id, p_chat_id);
}

String AgentHost::get_tools_json() const {
	return bridge_service.get_tools_json();
}

Dictionary AgentHost::get_snapshot() const {
	return projection_service.get_snapshot();
}

Dictionary AgentHost::agent_metrics() const {
	return AgentMetrics::singleton().snapshot();
}

Dictionary AgentHost::tool_search_preview(const Dictionary &p_args) const {
	if (llm == nullptr) {
		return ToolResult::failure("unsupported", "LLM loop is not initialized").to_dictionary();
	}
	return llm->preview_tool_search(p_args);
}

String AgentHost::visual_chat_dir(const String &p_chat_id) const {
	return automation_service.visual_chat_dir(p_chat_id);
}

Dictionary AgentHost::export_execution_evidence(const String &p_chat_id) {
	return bridge_service.export_execution_evidence(p_chat_id);
}

Array AgentHost::get_recent_calls(int p_limit, const String &p_chat_id) const {
	Array out;
	if (p_limit <= 0) {
		return out;
	}
	// Walk backwards so the limit applies to the selected chat, then restore
	// chronological order for the Activity view.
	for (int i = recent_calls.size() - 1; i >= 0 && out.size() < p_limit; i--) {
		const Dictionary call = recent_calls[i];
		if (!p_chat_id.is_empty()) {
			const String call_chat = String(call.get("chat_id", ""));
			if (!call_chat.is_empty() && call_chat != p_chat_id) {
				continue;
			}
		}
		out.push_back(call);
	}
	out.reverse();
	return out;
}

void AgentHost::apply_file_state_for_undo(const String &p_path, bool p_exists, const String &p_text) {
	session_service.apply_file_state_for_undo(p_path, p_exists, p_text);
}

Dictionary AgentHost::create_session(const String &p_tier) {
	return session_service.create_session(p_tier);
}

String AgentHost::create_bridge_session() {
	AgentSession *session = _create_session(host_tier, false);
	return session == nullptr ? String() : session->id;
}

Dictionary AgentHost::set_host_tier(const String &p_tier) {
	if (!editor_mode) {
		return ToolResult::failure(err::UNSUPPORTED, "runtime tier changes are editor-only").to_dictionary();
	}
	const CapabilitySet requested = CapabilitySet::from_tier(p_tier);
	if (requested.is_empty()) {
		Dictionary data;
		data["param"] = "tier";
		data["expected"] = "read-only|write|danger|full";
		data["got"] = p_tier;
		return ToolResult::failure(err::INVALID_PARAMS, "unknown session tier", data).to_dictionary();
	}
	if (llm != nullptr && llm->is_busy()) {
		return ToolResult::failure(err::BUSY, "cancel the current LLM run before changing the tier").to_dictionary();
	}

	const int new_rank = CapabilitySet::tier_rank(p_tier);
	host_tier = p_tier;
	capabilities = requested;
	for (HashMap<String, AgentSession *>::Iterator it = sessions.begin(); it; ++it) {
		AgentSession *session = it->value;
		if (p_tier == "full") {
			// Full access is an explicit, process-wide developer mode. Existing
			// chats must see the same unrestricted surface immediately; otherwise
			// switching the tier would leave every earlier chat locked down.
			session->capabilities = requested;
			session->max_tier = new_rank;
			session->tier = p_tier;
			continue;
		}
		// Other tier changes never grant capabilities to existing sessions; they
		// are only clamped when the host moves down.
		session->capabilities = session->capabilities.intersect(requested);
		session->max_tier = MIN(session->max_tier, new_rank);
	}
	AgentSession *default_session = _find_session(default_session_id);
	if (default_session != nullptr) {
		default_session->capabilities = requested;
		default_session->tier = p_tier;
		default_session->max_tier = new_rank;
	}
	_invalidate_tool_cache();

	Dictionary data;
	data["tier"] = host_tier;
	data["capabilities"] = capabilities.names();
	data["session_id"] = default_session_id;
	emit_event("agent.tier_changed", data);
	return ToolResult::success(data).to_dictionary();
}

Dictionary AgentHost::close_session(const String &p_session_id) {
	return session_service.close_session(p_session_id);
}

Dictionary AgentHost::cancel_session(const String &p_session_id, const String &p_reason) {
	return session_service.cancel_session(p_session_id, p_reason);
}

Dictionary AgentHost::get_session(const String &p_session_id) const {
	return session_service.get_session(p_session_id);
}

Array AgentHost::list_sessions() const {
	return session_service.list_sessions();
}

Dictionary AgentHost::request_confirmation(const String &p_session_id, const StringName &p_name, const Dictionary &p_args, bool p_dry_run) {
	return session_service.request_confirmation(p_session_id, p_name, p_args, p_dry_run);
}

String AgentHost::_issue_confirmation(const String &p_session_id, const String &p_tool, const String &p_args_sha256) {
	return session_service._issue_confirmation(p_session_id, p_tool, p_args_sha256);
}

bool AgentHost::register_game_command(const StringName &p_name, const Dictionary &p_schema, const Callable &p_handler) {
	return bridge_service.register_game_command(p_name, p_schema, p_handler);
}

bool AgentHost::unregister_game_command(const StringName &p_name) {
	return bridge_service.unregister_game_command(p_name);
}

Array AgentHost::list_game_commands() const {
	return bridge_service.list_game_commands();
}

Dictionary AgentHost::acceptance_report() const {
	return bridge_service.acceptance_report();
}

void AgentHost::record_playtest(const Dictionary &p_record) {
	bridge_service.record_playtest(p_record);
}

Dictionary AgentHost::last_playtest() const {
	return bridge_service.last_playtest();
}

Dictionary AgentHost::acceptance_report_for_chat(const String &p_chat_id) const {
	return bridge_service.acceptance_report_for_chat(p_chat_id);
}

Array AgentHost::describe_game_commands(const String &p_name) const {
	return bridge_service.describe_game_commands(p_name);
}

Dictionary AgentHost::call_game_command(const StringName &p_name, const Dictionary &p_args, String &r_code, String &r_message, Array &r_available) {
	return bridge_service.call_game_command(p_name, p_args, r_code, r_message, r_available);
}

bool AgentHost::_acquire_idle_chat_agent(const String &p_chat_id, const String &p_busy_action, LlmAgent *&r_agent, Dictionary &r_failure) {
	return llm_runtime._acquire_idle_chat_agent(p_chat_id, p_busy_action, r_agent, r_failure);
}

Dictionary AgentHost::llm_configure(const Dictionary &p_options) {
	return llm_runtime.llm_configure(p_options);
}

Dictionary AgentHost::llm_set_chat_model(const String &p_chat_id, const String &p_model) {
	return llm_runtime.llm_set_chat_model(p_chat_id, p_model);
}

Dictionary AgentHost::llm_set_chat_effort(const String &p_chat_id, const String &p_effort) {
	return llm_runtime.llm_set_chat_effort(p_chat_id, p_effort);
}

Dictionary AgentHost::llm_providers() const {
	return llm_runtime.llm_providers();
}

Dictionary AgentHost::llm_route_status(const String &p_route) const {
	return llm_runtime.llm_route_status(p_route);
}

Dictionary AgentHost::llm_upsert_provider(const Dictionary &p_profile) {
	return llm_runtime.llm_upsert_provider(p_profile);
}

Dictionary AgentHost::llm_delete_provider(const String &p_route) {
	return llm_runtime.llm_delete_provider(p_route);
}

Dictionary AgentHost::llm_set_active_route(const String &p_route) {
	return llm_runtime.llm_set_active_route(p_route);
}

Dictionary AgentHost::llm_select_chat_selection(const String &p_chat_id, const Dictionary &p_selection) {
	return llm_runtime.llm_select_chat_selection(p_chat_id, p_selection);
}

Dictionary AgentHost::llm_plan_state(const String &p_chat_id) const {
	return chat_service.llm_plan_state(p_chat_id);
}

bool AgentHost::chat_plan_mode(const String &p_chat_id) const {
	return chat_service.chat_plan_mode(p_chat_id);
}

Dictionary AgentHost::llm_set_chat_plan_mode(const String &p_chat_id, bool p_enabled) {
	return chat_service.llm_set_chat_plan_mode(p_chat_id, p_enabled);
}

Dictionary AgentHost::llm_describe() const {
	return llm_runtime.llm_describe();
}

void AgentHost::llm_reload_settings() {
	llm_runtime.llm_reload_settings();
}

Dictionary AgentHost::llm_cache_stats() const {
	return llm_runtime.llm_cache_stats();
}

Dictionary AgentHost::llm_cache_clear() {
	return llm_runtime.llm_cache_clear();
}

Dictionary AgentHost::llm_ask(const String &p_prompt, const String &p_session_id, const Array &p_images) {
	return llm_runtime.llm_ask(p_prompt, p_session_id, p_images);
}

Dictionary AgentHost::llm_steer(const String &p_prompt, const String &p_session_id, const Array &p_images, const String &p_chat_id) {
	return llm_runtime.llm_steer(p_prompt, p_session_id, p_images, p_chat_id);
}

Dictionary AgentHost::llm_steer_remove(const String &p_chat_id, int p_index) {
	return llm_runtime.llm_steer_remove(p_chat_id, p_index);
}

Dictionary AgentHost::llm_retry() {
	return llm_runtime.llm_retry();
}

Dictionary AgentHost::llm_retry_tool(const String &p_call_id, const Dictionary &p_args, bool p_override_args) {
	return llm_runtime.llm_retry_tool(p_call_id, p_args, p_override_args);
}

Dictionary AgentHost::llm_fork(const String &p_chat_id, int p_message_index, const String &p_prompt, const Array &p_images) {
	return llm_runtime.llm_fork(p_chat_id, p_message_index, p_prompt, p_images);
}

Dictionary AgentHost::llm_retry_failed_tools(const String &p_chat_id) {
	return llm_runtime.llm_retry_failed_tools(p_chat_id);
}

Dictionary AgentHost::llm_retry_chat(const String &p_chat_id) {
	return chat_service.llm_retry_chat(p_chat_id);
}

Dictionary AgentHost::llm_retry_tool_chat(const String &p_chat_id, const String &p_call_id, const Dictionary &p_args, bool p_override_args) {
	return chat_service.llm_retry_tool_chat(p_chat_id, p_call_id, p_args, p_override_args);
}

Dictionary AgentHost::llm_approve(bool p_approve, const String &p_reason, bool p_remember, const String &p_preference) {
	return llm_runtime.llm_approve(p_approve, p_reason, p_remember, p_preference);
}

Dictionary AgentHost::llm_approve_chat(const String &p_chat_id, bool p_approve, const String &p_reason, bool p_remember, const String &p_preference) {
	return chat_service.llm_approve_chat(p_chat_id, p_approve, p_reason, p_remember, p_preference);
}

Dictionary AgentHost::llm_approve_all(bool p_approve, const String &p_reason, bool p_remember, const String &p_preference) {
	return llm_runtime.llm_approve_all(p_approve, p_reason, p_remember, p_preference);
}

Array AgentHost::llm_pending_approvals() const {
	return llm_runtime.llm_pending_approvals();
}

Dictionary AgentHost::llm_state_chat(const String &p_chat_id) const {
	return projection_service.llm_state_chat(p_chat_id);
}

Array AgentHost::llm_journal(int p_limit, const String &p_chat_id) const {
	return projection_service.llm_journal(p_limit, p_chat_id);
}

Dictionary AgentHost::llm_journal_state(const String &p_chat_id) const {
	return projection_service.llm_journal_state(p_chat_id);
}

Dictionary AgentHost::llm_journal_projection(const String &p_chat_id) const {
	return projection_service.llm_journal_projection(p_chat_id);
}

Dictionary AgentHost::llm_forget_preference(const String &p_tool, const String &p_chat_id) {
	return chat_service.llm_forget_preference(p_tool, p_chat_id);
}

Dictionary AgentHost::llm_clear_preferences(const String &p_chat_id) {
	return chat_service.llm_clear_preferences(p_chat_id);
}

Dictionary AgentHost::llm_state() const {
	return projection_service.llm_state();
}

String AgentHost::llm_phase() const {
	return llm != nullptr ? llm->phase_name() : String();
}

String AgentHost::edited_scene_path() const {
#ifdef TOOLS_ENABLED
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor != nullptr) {
		Node *root = editor->get_edited_scene_root();
		if (root != nullptr) {
			return root->get_scene_file_path();
		}
	}
#endif
	return String();
}

Array AgentHost::llm_cards() const {
	return projection_service.llm_cards();
}

Dictionary AgentHost::design_memory() const {
	Dictionary out;
	out["directory"] = ".agent";
	out["available"] = false;
	Dictionary files;
	const String names[4] = { "design.md", "style.md", "assets.toml", "decisions.log" };
	const int limits[4] = { 6000, 3000, 3000, 4000 };
	for (int i = 0; i < 4; i++) {
		const String path = project_root.path_join(".agent").path_join(names[i]);
		Dictionary info = _memory_file(path, limits[i]);
		if (bool(info["present"])) {
			out["available"] = true;
		}
		files[names[i]] = info;
	}
	out["files"] = files;
	return out;
}

Dictionary AgentHost::llm_context_ambient(const String &p_chat_id) const {
	return llm_runtime.llm_context_ambient(p_chat_id);
}

Dictionary AgentHost::llm_context() const {
	return llm_runtime.llm_context();
}

Dictionary AgentHost::llm_cancel() {
	return llm_runtime.llm_cancel();
}

Dictionary AgentHost::llm_cancel_chat(const String &p_chat_id) {
	return chat_service.llm_cancel_chat(p_chat_id);
}

Array AgentHost::llm_history() const {
	return llm != nullptr ? llm->history() : Array();
}

Array AgentHost::llm_resources() const {
	return llm != nullptr ? llm->resources() : Array();
}

Dictionary AgentHost::llm_revert_writes() {
	if (llm == nullptr) {
		return ToolResult::failure("precondition_failed", "LLM loop is not initialized").to_dictionary();
	}
	return llm->revert_writes();
}

Dictionary AgentHost::llm_keep_writes() {
	if (llm == nullptr) {
		return ToolResult::failure("precondition_failed", "LLM loop is not initialized").to_dictionary();
	}
	return llm->keep_writes();
}

void AgentHost::llm_reset() {
	_cancel_subagents_for_chat(chat_store.active_id(), "parent conversation was reset");
	if (llm != nullptr) {
		llm->reset();
	}
}

Dictionary AgentHost::llm_chats() const {
	return projection_service.llm_chats();
}

Dictionary AgentHost::team_policy_state() const {
	return projection_service.team_policy_state();
}

Dictionary AgentHost::work_mode_state() const {
	return projection_service.work_mode_state();
}

String AgentHost::work_mode_prompt() const {
	return automation_service.work_mode_prompt();
}

Dictionary AgentHost::set_work_mode(const String &p_mode) {
	return automation_service.set_work_mode(p_mode);
}

Dictionary AgentHost::team_policy_reload() {
	return automation_service.team_policy_reload();
}

bool AgentHost::team_policy_allows(const String &p_role, const String &p_tool) const {
	return automation_service.team_policy_allows(p_role, p_tool);
}

bool AgentHost::team_policy_allows_roles(const Array &p_roles, const String &p_tool) const {
	return automation_service.team_policy_allows_roles(p_roles, p_tool);
}

Array AgentHost::chat_team_roles(const String &p_chat_id) const {
	return team_service.chat_team_roles(p_chat_id);
}
String AgentHost::chat_team_role(const String &p_chat_id) const {
	return team_service.chat_team_role(p_chat_id);
}
AgentHost::Subagent *AgentHost::_find_subagent(const String &p_child_id) const {
	return team_service._find_subagent(p_child_id);
}
bool AgentHost::_subagent_owned_by_chat(const String &p_chat_id, const Subagent *p_sub) const {
	return team_service._subagent_owned_by_chat(p_chat_id, p_sub);
}
bool AgentHost::_is_subagent_chat(const String &p_chat_id) const {
	return team_service._is_subagent_chat(p_chat_id);
}
void AgentHost::_destroy_subagent(const String &p_child_id) {
	team_service._destroy_subagent(p_child_id);
}
void AgentHost::_cancel_subagents_for_chat(const String &p_chat_id, const String &p_reason) {
	team_service._cancel_subagents_for_chat(p_chat_id, p_reason);
}
void AgentHost::_finish_cancelled_subagent(Subagent *p_sub, const String &p_reason) {
	team_service._finish_cancelled_subagent(p_sub, p_reason);
}
void AgentHost::_configure_llm_agents_for_route(const String &p_route, const Dictionary &p_options) {
	team_service._configure_llm_agents_for_route(p_route, p_options);
}
void AgentHost::_absorb_subagent_usage(Subagent *p_sub) {
	team_service._absorb_subagent_usage(p_sub);
}
void AgentHost::_resume_deferred_team_writes() {
	team_service._resume_deferred_team_writes();
}
Dictionary AgentHost::_team_state_for_chat(const String &p_chat_id) const {
	return team_service._team_state_for_chat(p_chat_id);
}
bool AgentHost::_validate_team_lead_request(const String &p_parent_chat, const Dictionary &p_roster, const String &p_action, Array &r_parent_roles, Dictionary &r_failure) {
	return team_service._validate_team_lead_request(p_parent_chat, p_roster, p_action, r_parent_roles, r_failure);
}
Array AgentHost::_team_history_for_chat(const String &p_chat_id) const {
	return team_service._team_history_for_chat(p_chat_id);
}
Array AgentHost::_team_queue_for_chat(const String &p_chat_id) const {
	return team_service._team_queue_for_chat(p_chat_id);
}
bool AgentHost::_team_auto_resume_for_chat(const String &p_chat_id) const {
	return team_service._team_auto_resume_for_chat(p_chat_id);
}
String AgentHost::_new_team_task_id() {
	return team_service._new_team_task_id();
}
void AgentHost::_schedule_team_dispatch(const String &p_chat_id) {
	team_service._schedule_team_dispatch(p_chat_id);
}
String AgentHost::_team_task_prompt(const String &p_role, const String &p_task, bool p_write, const Array &p_write_tools, const Array &p_write_paths) const {
	return team_service._team_task_prompt(p_role, p_task, p_write, p_write_tools, p_write_paths);
}
Dictionary AgentHost::_start_queued_team_task(const String &p_chat_id, const String &p_task_id) {
	return team_service._start_queued_team_task(p_chat_id, p_task_id);
}
Array AgentHost::_dispatch_team_queue(const String &p_chat_id) {
	return team_service._dispatch_team_queue(p_chat_id);
}
void AgentHost::_dispatch_team_queues() {
	team_service._dispatch_team_queues();
}
int AgentHost::_cancel_queued_team_tasks(const String &p_chat_id, const String &p_reason, const String &p_task_id) {
	return team_service._cancel_queued_team_tasks(p_chat_id, p_reason, p_task_id);
}
void AgentHost::_record_team_task_started(const String &p_chat_id, const Dictionary &p_child) {
	team_service._record_team_task_started(p_chat_id, p_child);
}
void AgentHost::_record_team_task_finished(const Subagent *p_sub) {
	team_service._record_team_task_finished(p_sub);
}
void AgentHost::_restore_team_history() {
	team_service._restore_team_history();
}
void AgentHost::_poll_subagents() {
	team_service._poll_subagents();
}
void AgentHost::_poll_one_subagent(Subagent *sub) {
	team_service._poll_one_subagent(sub);
}
Dictionary AgentHost::llm_subagent_spawn(const String &p_chat_id, const String &p_session_id, const String &p_task, const Array &p_roles, int p_max_steps, int64_t p_timeout_ms, bool p_team_mode, bool p_write_enabled, const Array &p_write_tools, const Array &p_write_paths, const String &p_display_task) {
	return team_service.llm_subagent_spawn(p_chat_id, p_session_id, p_task, p_roles, p_max_steps, p_timeout_ms, p_team_mode, p_write_enabled, p_write_tools, p_write_paths, p_display_task);
}
Dictionary AgentHost::llm_subagent_wait(const String &p_chat_id, const String &p_child_id) const {
	return team_service.llm_subagent_wait(p_chat_id, p_child_id);
}
Dictionary AgentHost::llm_subagent_wait_for(const String &p_chat_id, const String &p_child_id, int p_timeout_ms) {
	return team_service.llm_subagent_wait_for(p_chat_id, p_child_id, p_timeout_ms);
}
Dictionary AgentHost::llm_subagent_cancel(const String &p_chat_id, const String &p_child_id, const String &p_reason) {
	return team_service.llm_subagent_cancel(p_chat_id, p_child_id, p_reason);
}
Dictionary AgentHost::llm_subagent_pause(const String &p_chat_id, const String &p_child_id) {
	return team_service.llm_subagent_pause(p_chat_id, p_child_id);
}
Dictionary AgentHost::llm_subagent_resume(const String &p_chat_id, const String &p_child_id) {
	return team_service.llm_subagent_resume(p_chat_id, p_child_id);
}
Array AgentHost::llm_subagents(const String &p_chat_id) const {
	return team_service.llm_subagents(p_chat_id);
}
Array AgentHost::subagent_write_tools(const String &p_child_id) const {
	return team_service.subagent_write_tools(p_child_id);
}
Array AgentHost::subagent_write_paths(const String &p_child_id) const {
	return team_service.subagent_write_paths(p_child_id);
}
Dictionary AgentHost::llm_team_roster(const String &p_chat_id) const {
	return team_service.llm_team_roster(p_chat_id);
}
Dictionary AgentHost::llm_team_status(const String &p_chat_id) const {
	return team_service.llm_team_status(p_chat_id);
}
Dictionary AgentHost::llm_team_approve(const String &p_chat_id, const String &p_child_id, bool p_approve, const String &p_reason, const String &p_actor) {
	return team_service.llm_team_approve(p_chat_id, p_child_id, p_approve, p_reason, p_actor);
}
Dictionary AgentHost::llm_team_report(const String &p_chat_id) const {
	return team_service.llm_team_report(p_chat_id);
}
Dictionary AgentHost::llm_team_enqueue(const String &p_chat_id, const String &p_session_id, const Array &p_tasks, int p_max_steps, int64_t p_timeout_ms) {
	return team_service.llm_team_enqueue(p_chat_id, p_session_id, p_tasks, p_max_steps, p_timeout_ms);
}
Dictionary AgentHost::llm_team_auto_resume(const String &p_chat_id, bool p_enabled) {
	return team_service.llm_team_auto_resume(p_chat_id, p_enabled);
}
Dictionary AgentHost::llm_team_spawn(const String &p_chat_id, const String &p_session_id, const Array &p_tasks, int p_max_steps, int64_t p_timeout_ms) {
	return team_service.llm_team_spawn(p_chat_id, p_session_id, p_tasks, p_max_steps, p_timeout_ms);
}
Dictionary AgentHost::llm_team_cancel(const String &p_chat_id, const String &p_child_id, const String &p_task_id) {
	return team_service.llm_team_cancel(p_chat_id, p_child_id, p_task_id);
}
Dictionary AgentHost::llm_team_queue_move(const String &p_chat_id, const String &p_task_id, int p_delta) {
	return team_service.llm_team_queue_move(p_chat_id, p_task_id, p_delta);
}
Dictionary AgentHost::llm_set_role(const String &p_chat_id, const String &p_role) {
	return team_service.llm_set_role(p_chat_id, p_role);
}
Dictionary AgentHost::llm_set_roles(const String &p_chat_id, const Array &p_roles) {
	return team_service.llm_set_roles(p_chat_id, p_roles);
}

Dictionary AgentHost::llm_new_chat(const String &p_title) {
	return chat_service.llm_new_chat(p_title);
}

Dictionary AgentHost::llm_select_chat(const String &p_chat_id) {
	return chat_service.llm_select_chat(p_chat_id);
}

Dictionary AgentHost::llm_rename_chat(const String &p_chat_id, const String &p_title) {
	return chat_service.llm_rename_chat(p_chat_id, p_title);
}

Dictionary AgentHost::llm_delete_chat(const String &p_chat_id) {
	return chat_service.llm_delete_chat(p_chat_id);
}

Dictionary AgentHost::ui_state() const {
	return projection_service.ui_state();
}

Dictionary AgentHost::preview_cache_stats() const {
#ifdef TOOLS_ENABLED
	if (dock != nullptr) {
		return dock->preview_cache_stats();
	}
#endif
	Dictionary out;
	out["entries"] = 0;
	out["hits"] = 0;
	out["misses"] = 0;
	out["evictions"] = 0;
	out["resized"] = 0;
	out["skipped"] = 0;
	out["last_width"] = 0;
	out["last_height"] = 0;
	out["max_entries"] = 24;
	out["max_dimension"] = 1024;
	return out;
}

Dictionary AgentHost::ui_command(const Dictionary &p_params) {
	return tool_dispatch_service.ui_command(p_params);
}

Array AgentHost::chat_active_messages() const {
	return chat_service.chat_active_messages();
}

Array AgentHost::chat_active_approvals() const {
	return chat_service.chat_active_approvals();
}

Array AgentHost::chat_messages(const String &p_chat_id) const {
	return chat_service.chat_messages(p_chat_id);
}

Array AgentHost::chat_approvals(const String &p_chat_id) const {
	return chat_service.chat_approvals(p_chat_id);
}

Dictionary AgentHost::chat_tool_preferences(const String &p_chat_id) const {
	return chat_service.chat_tool_preferences(p_chat_id);
}

void AgentHost::chat_store_messages(const Array &p_messages) {
	chat_service.chat_store_messages(p_messages);
}

void AgentHost::chat_store_approvals(const Array &p_approvals) {
	chat_service.chat_store_approvals(p_approvals);
}

void AgentHost::chat_store_messages(const String &p_chat_id, const Array &p_messages) {
	chat_service.chat_store_messages(p_chat_id, p_messages);
}

void AgentHost::chat_store_auto_title(const String &p_chat_id, const String &p_text) {
	chat_service.chat_store_auto_title(p_chat_id, p_text);
}

void AgentHost::chat_store_approvals(const String &p_chat_id, const Array &p_approvals) {
	chat_service.chat_store_approvals(p_chat_id, p_approvals);
}

void AgentHost::chat_store_tool_preferences(const String &p_chat_id, const Dictionary &p_preferences) {
	chat_service.chat_store_tool_preferences(p_chat_id, p_preferences);
}

void AgentHost::chat_clear_messages() {
	chat_service.chat_clear_messages();
}

void AgentHost::chat_clear_messages(const String &p_chat_id) {
	chat_service.chat_clear_messages(p_chat_id);
}

Dictionary AgentHost::get_call(const String &p_call_id) const {
	HashMap<String, Dictionary>::ConstIterator it = audit.find(p_call_id);
	if (!it) {
		Dictionary data;
		data["call_id"] = p_call_id;
		return ToolResult::failure(err::NOT_FOUND, "call id is not in the audit ring", data).to_dictionary();
	}
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["data"] = it->value;
	return out;
}

ToolResult AgentHost::_call_tool_in_session(const String &p_session_id, const StringName &p_name, const Dictionary &p_args, bool p_dry_run, bool p_legacy_confirmed, const String &p_confirm_token, int64_t p_timeout_ms, const String &p_call_id, const String &p_external_call_id, const String &p_chat_id, bool p_stage_writes) {
	return tool_dispatch_service._call_tool_in_session(p_session_id, p_name, p_args, p_dry_run, p_legacy_confirmed, p_confirm_token, p_timeout_ms, p_call_id, p_external_call_id, p_chat_id, p_stage_writes);
}

void AgentHost::_finalize_tool_call(AgentSession &p_session, const StringName &p_name, const Dictionary &p_args, ToolResult &r_result, int64_t p_dispatch_us, int64_t p_elapsed_us, uint64_t p_started_ms, bool p_dry_run, const String &p_external_call_id, const String &p_chat_id) {
	tool_dispatch_service._finalize_tool_call(p_session, p_name, p_args, r_result, p_dispatch_us, p_elapsed_us, p_started_ms, p_dry_run, p_external_call_id, p_chat_id);
}

void AgentHost::complete_external_read(const Dictionary &p_params) {
	const String requested_session = p_params.get("session_id", String());
	AgentSession *session = _find_session(requested_session.is_empty() ? default_session_id : requested_session);
	if (session == nullptr) {
		session = _find_session(default_session_id);
	}
	if (session == nullptr) {
		return;
	}
	const String call_id = p_params.get("call_id", String());
	if (call_id.is_empty()) {
		return;
	}
	const Dictionary args = p_params.get("args", Dictionary());
	const Dictionary raw = p_params.get("result", Dictionary());
	ToolResult result;
	result.ok = bool(raw.get("ok", false));
	result.code = String(raw.get("code", "internal"));
	result.message = String(raw.get("message", String()));
	result.data = raw.get("data", Dictionary());
	result.warnings = raw.get("warnings", Array());
	result.call_id = call_id;
	const int64_t dispatch_us = int64_t(p_params.get("dispatch_us", int64_t(0)));
	const int64_t elapsed_us = int64_t(p_params.get("elapsed_us", int64_t(0)));
	const uint64_t started_ms = uint64_t(p_params.get("started_ms", int64_t(0)));
	_finalize_tool_call(*session, StringName("workspace.read"), args, result, dispatch_us, elapsed_us, started_ms, false);
}

// A long exec.run keeps the main thread inside the tool, so the frame-driven
// bridge never gets to answer. Without this the caller of `agent/ui_state` sees
// silence and cannot tell a busy editor from a crashed one.
void AgentHost::poll_external_bridge_readonly() {
	if (external != nullptr) {
		external->poll(true);
	}
}

ToolResult AgentHost::call_tool(const StringName &p_name, const Dictionary &p_args, bool p_dry_run, bool p_confirm) {
	return _call_tool_in_session(default_session_id, p_name, p_args, p_dry_run, p_confirm, String(), 0, String());
}

Dictionary AgentHost::call_tool_bind(const StringName &p_name, const Dictionary &p_args, bool p_dry_run, bool p_confirm) {
	return call_tool(p_name, p_args, p_dry_run, p_confirm).to_dictionary();
}

Dictionary AgentHost::call_tool_ex(const String &p_session_id, const StringName &p_name, const Dictionary &p_args, const Dictionary &p_options) {
	const String session_id = p_session_id.is_empty() ? default_session_id : p_session_id;
	AgentSession *session = _find_session(session_id);
	if (session == nullptr) {
		Dictionary data;
		data["session_id"] = session_id;
		return ToolResult::failure(err::NOT_FOUND, "session does not exist", data).to_dictionary();
	}
	const bool dry_run = p_options.has("dry_run") ? bool(p_options["dry_run"]) : true;
	const String token = p_options.get("confirm_token", "");
	const int64_t timeout_ms = p_options.has("timeout_ms") ? int64_t(p_options["timeout_ms"]) : 0;
	const String call_id = p_options.get("call_id", "");
	const String external_call_id = p_options.get("external_call_id", "");
	const String chat_id = p_options.get("chat_id", "");
	const bool stage_writes = p_options.has("stage_writes") ? bool(p_options["stage_writes"]) : false;
	if (timeout_ms < 0 || timeout_ms > 600000) {
		Dictionary data;
		data["param"] = "timeout_ms";
		data["expected"] = "int in [0, 600000]";
		data["got"] = itos(timeout_ms);
		data["fix"] = "use 0 to disable or a value up to 600000";
		return ToolResult::failure(err::INVALID_PARAMS, "timeout_ms outside allowed range", data).to_dictionary();
	}
	return _call_tool_in_session(session_id, p_name, p_args, dry_run, false, token, timeout_ms, call_id, external_call_id, chat_id, stage_writes).to_dictionary();
}

// S2-C1: 供 services/*.cpp 复用的共享辅助函数（实体在本文匿名命名空间中）
bool _stage_write_disk(const String &p_absolute, const String &p_text, bool p_bom, String &r_error) {
	return _stage_write_disk_local(p_absolute, p_text, p_bom, r_error);
}
bool _validate_tool_args_or_failure(const ToolRegistry &p_registry, const ToolDef &p_def, const Dictionary &p_args, const String &p_fix, Dictionary &r_validated, ToolResult &r_failure) {
	return _validate_tool_args_or_failure_local(p_registry, p_def, p_args, p_fix, r_validated, r_failure);
}
void _collect_write_targets(const Variant &p_value, Vector<String> &r_paths) {
	_collect_write_targets_local(p_value, r_paths);
}
void _collect_patch_targets(const String &p_patch, Vector<String> &r_paths) {
	_collect_patch_targets_local(p_patch, r_paths);
}
bool _targets_inside_write_scope(const Vector<String> &p_targets, const Array &p_scope, String &r_bad_path) {
	return _targets_inside_write_scope_local(p_targets, p_scope, r_bad_path);
}
Error _load_external_clients_file(const String &p_path, Dictionary &r_clients, String &r_error) {
	return _load_external_clients_file_local(p_path, r_clients, r_error);
}
} // namespace agent
