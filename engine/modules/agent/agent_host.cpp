#include "agent_host.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/error/error_macros.h"
#include "core/io/json.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/message_queue.h"
#include "core/object/undo_redo.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/variant/array.h"
#include "core/errors.h"
#include "register_tools.h"
#include "runtime/runtime_manager.h"
#include "scene/scene_query.h"
#include "scene/main/scene_tree.h"
#include "servers/display/display_server.h"

#ifdef TOOLS_ENABLED
#include "editor/docks/editor_dock_manager.h"
#include "editor/editor_undo_redo_manager.h"
#include "ui/agent_dock.h"
#endif

namespace agent {

AgentHost *AgentHost::singleton = nullptr;

AgentHost *AgentHost::get_singleton() {
	return singleton;
}

void AgentHost::_on_scene_version_changed(uint64_t p_history_object_id) {
	HashMap<uint64_t, uint64_t>::Iterator it = scene_versions.find(p_history_object_id);
	if (it) {
		it->value++;
	} else {
		scene_versions.insert(p_history_object_id, 2);
	}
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
	for (const String &arg : args) {
		if (arg == "--agent-write") {
			write_requested = true;
		} else if (arg == "--agent-allow-danger") {
			write_requested = true;
			danger_requested = true;
		} else if (arg == "--agent-frame-smoke") {
			frame_smoke = true;
		} else if (arg == "--agent-contract-probe") {
			contract_probe = true;
		}
	}
	host_tier = "read-only";
	if (write_requested) {
		host_tier = "write";
	}
	if (danger_requested) {
		host_tier = "danger";
	}
	capabilities = CapabilitySet::from_tier(host_tier);
}

void AgentHost::initialize() {
	if (initialized) {
		return;
	}
	initialized = true;
	editor_mode = Engine::get_singleton()->is_editor_hint();
	const DisplayServer *display_server = DisplayServer::get_singleton();
	headless_mode = display_server != nullptr && display_server->get_name() == "headless";
	_read_cmdline();
	path_sandbox.init();
	project_root = path_sandbox.project_root_path();
	code_service.initialize(project_root);
	git_service.initialize(project_root);
	runtime = memnew(RuntimeManager(this));
	if (runtime != nullptr) {
		runtime->initialize();
	}
	register_g0_tools(registry);
	if (contract_probe) {
		register_probe_tools(registry);
	}
	default_session_id = String();
	AgentSession *default_session = _create_session(host_tier, true);
	if (default_session != nullptr) {
		default_session_id = default_session->id;
	}
	if (MessageQueue::get_singleton() != nullptr) {
		MessageQueue::get_singleton()->push_callable(callable_mp(this, &AgentHost::_deferred_attach));
	} else {
		_deferred_attach();
	}
}

void AgentHost::deinitialize() {
	if (!initialized) {
		return;
	}
	initialized = false;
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

	// Resource refs must be dropped while the ResourceLoader / ObjectDB are
	// still alive; doing it after engine teardown turns a clean quit into a
	// shutdown crash.
	import_queue.clear();
	resource_store.clear();
	scene_node_store.clear();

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
	if (runtime != nullptr) {
		runtime->shutdown();
		memdelete(runtime);
		runtime = nullptr;
	}
}

AgentSession *AgentHost::_create_session(const String &p_tier, bool p_default) {
	const CapabilitySet requested = CapabilitySet::from_tier(p_tier);
	if (requested.is_empty()) {
		return nullptr;
	}
	AgentSession *session = memnew(AgentSession);
	session->id = "s" + itos(int64_t(++session_counter));
	session->tier = p_tier;
	session->mode = _mode_name();
	session->capabilities = requested.intersect(capabilities);
	session->max_tier = CapabilitySet::effective_tier_rank(p_tier, host_tier);
	session->created_ms = OS::get_singleton()->get_ticks_msec();
	sessions[session->id] = session;
	if (p_default) {
		default_session_id = session->id;
	}
	return session;
}

AgentSession *AgentHost::_find_session(const String &p_id) const {
	HashMap<String, AgentSession *>::ConstIterator it = sessions.find(p_id);
	if (!it) {
		return nullptr;
	}
	return it->value;
}

void AgentHost::_destroy_session(AgentSession *p_session) {
	if (p_session == nullptr) {
		return;
	}
	if (p_session->write_active) {
		p_session->write_active = false;
		p_session->write_tool = String();
	}
	if (runtime != nullptr) {
		runtime->stop_session_runs(p_session->id);
	}
	import_queue.release_session(p_session->id);
	resource_store.release_session(p_session->id);
	scene_node_store.release_session(p_session->id);
	sessions.erase(p_session->id);
	if (default_session_id == p_session->id) {
		default_session_id = String();
	}
	memdelete(p_session);
}

bool AgentHost::_tool_visible(const AgentSession &p_session, const ToolDef &p_def) const {
	return agent::tool_visible(p_session.capabilities, p_session.max_tier, p_def, editor_mode);
}

bool AgentHost::_is_write_tool(const ToolDef &p_def) const {
	return p_def.capability == "workspace.write" || p_def.capability == "scene.write" ||
			p_def.capability == "resource.write" || p_def.capability == "git.write" ||
			p_def.capability == "editor.control";
}

String AgentHost::_mode_name() const {
	if (!editor_mode) {
		return "game";
	}
	return headless_mode ? "headless" : "editor";
}

String AgentHost::_next_call_id() {
	return "call-" + itos(int64_t(++call_counter));
}

void AgentHost::_prune_confirmations() {
	const uint64_t now = OS::get_singleton()->get_ticks_msec();
	Vector<String> expired;
	for (const KeyValue<String, Confirmation *> &E : confirmations) {
		if (E.value->expires_ms <= now) {
			expired.push_back(E.key);
		}
	}
	for (int i = 0; i < expired.size(); i++) {
		Confirmation *item = nullptr;
		HashMap<String, Confirmation *>::Iterator it = confirmations.find(expired[i]);
		if (it) {
			item = it->value;
			confirmations.erase(expired[i]);
		}
		if (item != nullptr) {
			memdelete(item);
		}
	}
}

void AgentHost::_record_audit(const Dictionary &p_entry) {
	const String call_id = p_entry.get("call_id", "");
	if (call_id.is_empty()) {
		return;
	}
	audit[call_id] = p_entry;
	audit_order.push_back(call_id);
	while (audit_order.size() > 512) {
		const String oldest = audit_order[0];
		audit_order.remove_at(0);
		audit.erase(oldest);
	}
}

Dictionary AgentHost::_session_to_dict(const AgentSession &p_session) const {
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
	d["default"] = p_session.id == default_session_id;
	return d;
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
		dock->refresh(get_snapshot());
		dock_call_count = call_count;
	}
}
#endif

void AgentHost::_deferred_attach() {
	if (frame_hooked) {
		return;
	}
	SceneTree *tree = SceneTree::get_singleton();
	if (tree == nullptr) {
		return;
	}
	tree->connect("process_frame", callable_mp(this, &AgentHost::_on_process_frame));
	frame_hooked = true;
#ifdef TOOLS_ENABLED
	_ensure_dock();
#endif
}

void AgentHost::_on_process_frame() {
	const uint64_t frame_started = Time::get_singleton()->get_ticks_usec();
	if (runtime != nullptr) {
		runtime->on_frame();
	}
	import_queue.tick();
#ifdef TOOLS_ENABLED
	_ensure_dock();
	if (dock != nullptr && (++dock_tick % 30) == 0 && call_count != dock_call_count) {
		_refresh_dock();
	}
#endif
	frame_times_us.push_back(int64_t(Time::get_singleton()->get_ticks_usec() - frame_started));
	if (frame_times_us.size() > 512) {
		frame_times_us.remove_at(0);
	}
	if (frame_smoke && frame_times_us.size() == 120) {
		print_line("AGENT_FRAME_SMOKE=" + JSON::stringify(get_snapshot()));
		if (SceneTree::get_singleton() != nullptr) {
			SceneTree::get_singleton()->quit(0);
		}
	}
}

void AgentHost::_bind_methods() {
	ClassDB::bind_method(D_METHOD("call_tool", "name", "args", "dry_run", "confirm"), &AgentHost::call_tool_bind, DEFVAL(Dictionary()), DEFVAL(true), DEFVAL(false));
	ClassDB::bind_method(D_METHOD("call_tool_ex", "session_id", "name", "args", "options"), &AgentHost::call_tool_ex, DEFVAL(Dictionary()));
	ClassDB::bind_method(D_METHOD("create_session", "tier"), &AgentHost::create_session);
	ClassDB::bind_method(D_METHOD("close_session", "session_id"), &AgentHost::close_session);
	ClassDB::bind_method(D_METHOD("cancel_session", "session_id", "reason"), &AgentHost::cancel_session, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("get_session", "session_id"), &AgentHost::get_session);
	ClassDB::bind_method(D_METHOD("list_sessions"), &AgentHost::list_sessions);
	ClassDB::bind_method(D_METHOD("request_confirmation", "session_id", "name", "args", "dry_run"), &AgentHost::request_confirmation, DEFVAL(Dictionary()), DEFVAL(false));
	ClassDB::bind_method(D_METHOD("get_call", "call_id"), &AgentHost::get_call);
	ClassDB::bind_method(D_METHOD("get_snapshot"), &AgentHost::get_snapshot);
	ClassDB::bind_method(D_METHOD("list_tools"), &AgentHost::list_tools);
	ClassDB::bind_method(D_METHOD("list_tools_for_session", "session_id"), &AgentHost::list_tools_for_session);
}

static Dictionary tool_to_dict(const ToolDef &p_def) {
	Dictionary d;
	d["name"] = String(p_def.name);
	d["summary"] = p_def.summary;
	d["capability"] = p_def.capability;
	Array requires;
	for (int i = 0; i < p_def.requires.size(); i++) {
		requires.push_back(p_def.requires[i]);
	}
	d["requires"] = requires;
	d["tier"] = p_def.tier;
	d["undo"] = p_def.undo;
	d["dry_run"] = p_def.dry_run;
	d["requires_confirmation"] = p_def.requires_confirmation;
	d["async"] = p_def.async;
	d["editor_only"] = p_def.editor_only;
	d["thread"] = p_def.thread;
	Array params;
	for (int i = 0; i < p_def.params.size(); i++) {
		const ParamSpec &p = p_def.params[i];
		Dictionary pd;
		pd["name"] = String(p.name);
		pd["type"] = param_type_name(p.type);
		pd["required"] = p.required;
		if (p.has_default) {
			pd["default"] = p.default_value;
		}
		if (p.type == ParamType::INT) {
			pd["min"] = p.min_value;
			pd["max"] = p.max_value;
		}
		params.push_back(pd);
	}
	d["params"] = params;
	return d;
}

Array AgentHost::list_tools() const {
	return list_tools_for_session(default_session_id);
}

Array AgentHost::list_tools_for_session(const String &p_session_id) const {
	Array out;
	const AgentSession *session = _find_session(p_session_id);
	if (session == nullptr) {
		return out;
	}
	LocalVector<const ToolDef *> defs;
	registry.list_sorted(defs);
	for (int i = 0; i < int(defs.size()); i++) {
		const ToolDef *def = defs[i];
		if (!_tool_visible(*session, *def)) {
			continue;
		}
		out.push_back(tool_to_dict(*def));
	}
	return out;
}

Dictionary AgentHost::get_snapshot() const {
	Dictionary d;
	AgentSession *session = _find_session(default_session_id);
	d["mode"] = _mode_name();
	d["tier"] = host_tier;
	d["project_root"] = project_root;
	d["session_id"] = default_session_id;
	d["sessions"] = int64_t(sessions.size());
	d["capability_names"] = session != nullptr ? session->capabilities.names() : Array();
	d["capabilities"] = list_tools();
	d["tools"] = list_tools();
	d["call_count"] = int64_t(call_count);
	d["last_call"] = last_call;
	d["runtime"] = runtime != nullptr ? runtime->snapshot() : Dictionary();
#ifdef TOOLS_ENABLED
	d["dock"] = dock != nullptr;
	d["dock_visible"] = dock != nullptr && dock->is_visible();
#endif
	Array latencies;
	Vector<int64_t> sorted = call_times_us;
	sorted.sort();
	if (!sorted.is_empty()) {
		latencies.push_back(int64_t(sorted[0]));
		const int p50 = CLAMP(int(sorted.size() * 0.50), 0, int(sorted.size()) - 1);
		const int p99 = CLAMP(int(sorted.size() * 0.99), 0, int(sorted.size()) - 1);
		d["dispatch_p50_us"] = sorted[p50];
		d["dispatch_p99_us"] = sorted[p99];
	}
	d["dispatch_samples"] = int64_t(sorted.size());
	Vector<int64_t> sorted_frames = frame_times_us;
	sorted_frames.sort();
	if (!sorted_frames.is_empty()) {
		const int p50_frame = CLAMP(int(sorted_frames.size() * 0.50), 0, int(sorted_frames.size()) - 1);
		d["frame_overhead_p50_us"] = sorted_frames[p50_frame];
		d["frame_overhead_max_us"] = sorted_frames[sorted_frames.size() - 1];
		d["frame_samples"] = int64_t(sorted_frames.size());
	}
	return d;
}

Dictionary AgentHost::create_session(const String &p_tier) {
	if (CapabilitySet::from_tier(p_tier).is_empty()) {
		Dictionary data;
		data["param"] = "tier";
		data["expected"] = "read-only|write|danger|full";
		data["got"] = p_tier;
		data["fix"] = "use one of the documented startup tiers";
		return ToolResult::failure(err::INVALID_PARAMS, "unknown session tier", data).to_dictionary();
	}
	AgentSession *session = _create_session(p_tier, false);
	if (session == nullptr) {
		return ToolResult::failure(err::INTERNAL, "could not create session").to_dictionary();
	}
	Dictionary out = _session_to_dict(*session);
	out["capped"] = session->max_tier < CapabilitySet::tier_rank(p_tier);
	return out;
}

Dictionary AgentHost::close_session(const String &p_session_id) {
	AgentSession *session = _find_session(p_session_id);
	if (session == nullptr) {
		Dictionary data;
		data["session_id"] = p_session_id;
		data["fix"] = "list_sessions()";
		return ToolResult::failure(err::NOT_FOUND, "session does not exist", data).to_dictionary();
	}
	if (session->id == default_session_id) {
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
	_destroy_session(session);
	Dictionary data;
	data["session_id"] = id;
	data["closed"] = true;
	Dictionary out;
	out["ok"] = true;
	out["code"] = err::OK;
	out["data"] = data;
	return out;
}

Dictionary AgentHost::cancel_session(const String &p_session_id, const String &p_reason) {
	AgentSession *session = _find_session(p_session_id);
	if (session == nullptr) {
		Dictionary data;
		data["session_id"] = p_session_id;
		return ToolResult::failure(err::NOT_FOUND, "session does not exist", data).to_dictionary();
	}
	session->cancel.cancel(p_reason.is_empty() ? String("cancelled by caller") : p_reason);
	if (runtime != nullptr) {
		runtime->stop_session_runs(session->id);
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

Dictionary AgentHost::get_session(const String &p_session_id) const {
	const AgentSession *session = _find_session(p_session_id);
	if (session == nullptr) {
		Dictionary data;
		data["session_id"] = p_session_id;
		return ToolResult::failure(err::NOT_FOUND, "session does not exist", data).to_dictionary();
	}
	return _session_to_dict(*session);
}

Array AgentHost::list_sessions() const {
	Array out;
	Vector<String> ids;
	for (const KeyValue<String, AgentSession *> &E : sessions) {
		ids.push_back(E.key);
	}
	ids.sort();
	for (int i = 0; i < ids.size(); i++) {
		const AgentSession *session = _find_session(ids[i]);
		if (session != nullptr) {
			out.push_back(_session_to_dict(*session));
		}
	}
	return out;
}

Dictionary AgentHost::request_confirmation(const String &p_session_id, const StringName &p_name, const Dictionary &p_args, bool p_dry_run) {
	AgentSession *session = _find_session(p_session_id);
	if (session == nullptr) {
		Dictionary data;
		data["session_id"] = p_session_id;
		return ToolResult::failure(err::NOT_FOUND, "session does not exist", data).to_dictionary();
	}
	const ToolDef *def = registry.find(p_name);
	if (def == nullptr || !_tool_visible(*session, *def)) {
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
	String param;
	String expected;
	String got;
	String reason;
	if (!registry.validate_args(*def, p_args, validated, param, expected, got, reason)) {
		Dictionary data;
		data["param"] = param;
		data["expected"] = expected;
		data["got"] = got;
		data["reason"] = reason;
		data["fix"] = "correct argument '" + param + "' and retry";
		return ToolResult::failure(err::INVALID_PARAMS, reason, data).to_dictionary();
	}
	_prune_confirmations();
	const String digest = args_digest(validated);
	const String token = _issue_confirmation(session->id, String(p_name), digest);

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

String AgentHost::_issue_confirmation(const String &p_session_id, const String &p_tool, const String &p_args_sha256) {
	_prune_confirmations();
	Confirmation *confirmation = memnew(Confirmation);
	confirmation->session_id = p_session_id;
	confirmation->tool = p_tool;
	confirmation->args_sha256 = p_args_sha256;
	confirmation->expires_ms = OS::get_singleton()->get_ticks_msec() + 60000;
	const String token = "cfm-" + itos(int64_t(++confirmation_counter)) + "-" + itos(int64_t(OS::get_singleton()->get_ticks_usec()));
	confirmations[token] = confirmation;
	return token;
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

ToolResult AgentHost::_call_tool_in_session(const String &p_session_id, const StringName &p_name, const Dictionary &p_args, bool p_dry_run, bool p_legacy_confirmed, const String &p_confirm_token, int64_t p_timeout_ms, const String &p_call_id) {
	const uint64_t started = Time::get_singleton()->get_ticks_usec();
	const String call_id = p_call_id.is_empty() ? _next_call_id() : p_call_id;

	AgentSession *session = _find_session(p_session_id);
	if (session == nullptr) {
		Dictionary data;
		data["session_id"] = p_session_id;
		data["call_id"] = call_id;
		return ToolResult::failure(err::NOT_FOUND, "session does not exist", data);
	}
	if (session->cancel.is_cancelled()) {
		Dictionary data;
		data["call_id"] = call_id;
		data["reason"] = session->cancel.get_reason();
		data["started"] = false;
		return ToolResult::failure(err::CANCELLED, "session is cancelled", data);
	}

	const ToolDef *def = registry.find(p_name);
	if (def == nullptr || !_tool_visible(*session, *def)) {
		Dictionary data;
		data["tool"] = String(p_name);
		data["session_id"] = session->id;
		data["capability"] = def != nullptr ? def->capability : String();
		data["fix"] = "the tool is hidden at this tier; use --agent-write/--agent-allow-danger or create a higher-tier session";
		return ToolResult::failure(err::NOT_VISIBLE, "tool is unknown or not visible in this session", data);
	}

	Dictionary validated;
	String param;
	String expected;
	String got;
	String reason;
	if (!registry.validate_args(*def, p_args, validated, param, expected, got, reason)) {
		Dictionary data;
		data["param"] = param;
		data["expected"] = expected;
		data["got"] = got;
		data["reason"] = reason;
		data["fix"] = "correct argument '" + param + "' and retry";
		return ToolResult::failure(err::INVALID_PARAMS, reason, data);
	}

	bool effective_dry_run = p_dry_run;
	if (p_args.has("dry_run")) {
		effective_dry_run = bool(validated["dry_run"]);
	}
	bool confirmation_satisfied = false;
	if (!p_confirm_token.is_empty() && !effective_dry_run) {
		_prune_confirmations();
		HashMap<String, Confirmation *>::Iterator it = confirmations.find(p_confirm_token);
		Confirmation *confirmation = it ? it->value : nullptr;
		if (confirmation == nullptr || confirmation->used ||
				confirmation->session_id != session->id ||
				confirmation->tool != String(p_name)) {
			Dictionary data;
			data["tool"] = String(p_name);
			data["fix"] = "request_confirmation() again; tokens are single-use and bound to one session";
			return ToolResult::failure(err::UNKNOWN_TOKEN, "confirmation token is unknown, expired or already used", data);
		}
		const String digest = args_digest(validated);
		if (confirmation->args_sha256 != digest) {
			Dictionary data;
			data["tool"] = String(p_name);
			data["fix"] = "the arguments changed; request a new confirmation token";
			return ToolResult::failure(err::UNKNOWN_TOKEN, "confirmation token does not match these arguments", data);
		}
		confirmation->used = true;
		confirmation_satisfied = true;
	}
	const bool needs_confirmation = def->requires_confirmation && !effective_dry_run;
	if (needs_confirmation && !confirmation_satisfied && !p_legacy_confirmed) {
		Dictionary data;
		data["tool"] = String(p_name);
		data["session_id"] = session->id;
		data["fix"] = "call request_confirmation(), then retry with options.confirm_token";
		return ToolResult::failure(err::CONFIRMATION_REQUIRED, "this tool changes state and requires confirmation", data);
	}

	if (session->cancel.is_cancelled()) {
		Dictionary data;
		data["call_id"] = call_id;
		data["reason"] = session->cancel.get_reason();
		data["started"] = false;
		return ToolResult::failure(err::CANCELLED, "session was cancelled before execution", data);
	}
	const uint64_t now_ms = OS::get_singleton()->get_ticks_msec();
	const uint64_t deadline_ms = p_timeout_ms > 0 ? now_ms + uint64_t(p_timeout_ms) : 0;
	if (deadline_ms != 0 && now_ms >= deadline_ms) {
		Dictionary data;
		data["timeout_ms"] = p_timeout_ms;
		data["started"] = false;
		data["completed"] = false;
		return ToolResult::failure(err::TIMEOUT, "deadline expired before the tool started", data);
	}

	const bool write_tool = _is_write_tool(*def) && !effective_dry_run;
	if (write_tool) {
		if (session->write_active) {
			Dictionary data;
			data["session_id"] = session->id;
			data["active_tool"] = session->write_tool;
			data["fix"] = "wait for the active write transaction; a session commits one write at a time";
			return ToolResult::failure(err::BUSY, "session already has an active write transaction", data);
		}
		session->write_active = true;
		session->write_tool = String(p_name);
		session->write_started_ms = now_ms;
	}

	ToolContext ctx;
	ctx.host = this;
	ctx.session = session;
	ctx.cancel = &session->cancel;
	ctx.args = validated;
	ctx.dry_run = effective_dry_run;
	ctx.confirmed = p_legacy_confirmed || confirmation_satisfied;
	ctx.call_id = call_id;
	ctx.session_id = session->id;
	ctx.deadline_ms = deadline_ms;

	const int64_t dispatch_us = int64_t(Time::get_singleton()->get_ticks_usec() - started);
	ToolResult result = def->fn(ctx);

	if (write_tool) {
		session->write_active = false;
		session->write_tool = String();
		session->write_started_ms = 0;
	}

	if (result.code == err::CONFIRMATION_REQUIRED && !effective_dry_run) {
		const String request = result.data.get("confirm_request", String());
		if (ctx.confirmed) {
			Dictionary data;
			data["tool"] = String(p_name);
			return ToolResult::failure(err::INTERNAL, "tool requested confirmation after it was already confirmed", data);
		}
		if (request.is_empty()) {
			Dictionary data;
			data["tool"] = String(p_name);
			return ToolResult::failure(err::INTERNAL, "tool returned confirmation_required without data.confirm_request", data);
		}
		const String token = _issue_confirmation(session->id, String(p_name), args_digest(validated));
		Dictionary data = result.data;
		data["tool"] = String(p_name);
		data["action"] = request;
		data["confirm_token"] = token;
		data["expires_in_ms"] = 60000;
		result = ToolResult::failure(err::CONFIRMATION_REQUIRED, result.message, data);
	}

	const int64_t elapsed_us = int64_t(Time::get_singleton()->get_ticks_usec() - started);
	const bool cancelled_after = session->cancel.is_cancelled();
	const bool timed_out_after = deadline_ms != 0 && OS::get_singleton()->get_ticks_msec() >= deadline_ms;
	if (cancelled_after) {
		Dictionary data;
		data["call_id"] = call_id;
		data["reason"] = session->cancel.get_reason();
		data["started"] = true;
		data["completed"] = true;
		data["result"] = result.to_dictionary();
		result = ToolResult::failure(err::CANCELLED, "session was cancelled while the tool was running", data);
	} else if (timed_out_after && result.ok) {
		Dictionary data;
		data["call_id"] = call_id;
		data["timeout_ms"] = p_timeout_ms;
		data["started"] = true;
		data["completed"] = true;
		data["result"] = result.to_dictionary();
		result = ToolResult::failure(err::TIMEOUT, "deadline expired while the tool was running", data);
	}

	result.call_id = call_id;
	result.elapsed_ms = elapsed_us / 1000;
	if (p_name == StringName("workspace.apply_patch") && result.ok) {
		const Variant applied = result.data.get("applied", false);
		if (applied.get_type() == Variant::BOOL && bool(applied)) {
			invalidate_scene_cache();
		}
	}

	call_count++;
	call_times_us.push_back(dispatch_us);
	if (call_times_us.size() > 512) {
		call_times_us.remove_at(0);
	}

	Dictionary audit_entry;
	audit_entry["call_id"] = call_id;
	audit_entry["session_id"] = session->id;
	audit_entry["tool"] = String(p_name);
	audit_entry["args_sha256"] = args_digest(validated);
	audit_entry["ok"] = result.ok;
	audit_entry["code"] = result.code;
	audit_entry["elapsed_ms"] = elapsed_us / 1000;
	audit_entry["undo_seq"] = int64_t(result.undo_seq);
	audit_entry["at_ms"] = int64_t(now_ms);
	_record_audit(audit_entry);

	Dictionary call;
	call["call_id"] = call_id;
	call["name"] = String(p_name);
	call["session_id"] = session->id;
	call["args"] = validated;
	call["ok"] = result.ok;
	call["code"] = result.code;
	call["message"] = result.message;
	call["elapsed_ms"] = elapsed_us / 1000;
	call["elapsed_us"] = elapsed_us;
	call["dispatch_us"] = dispatch_us;
	last_call = call;
	return result;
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
	if (timeout_ms < 0 || timeout_ms > 600000) {
		Dictionary data;
		data["param"] = "timeout_ms";
		data["expected"] = "int in [0, 600000]";
		data["got"] = itos(timeout_ms);
		data["fix"] = "use 0 to disable or a value up to 600000";
		return ToolResult::failure(err::INVALID_PARAMS, "timeout_ms outside allowed range", data).to_dictionary();
	}
	return _call_tool_in_session(session_id, p_name, p_args, dry_run, false, token, timeout_ms, call_id).to_dictionary();
}

} // namespace agent
