#include "agent_host.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/error/error_macros.h"
#include "core/io/json.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/message_queue.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/variant/array.h"
#include "register_tools.h"
#include "runtime/runtime_manager.h"
#include "scene/scene_query.h"
#include "scene/main/scene_tree.h"

#ifdef TOOLS_ENABLED
#include "editor/docks/editor_dock_manager.h"
#include "ui/agent_dock.h"
#endif

namespace agent {

AgentHost *AgentHost::singleton = nullptr;

AgentHost *AgentHost::get_singleton() {
	return singleton;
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
		}
	}
	capabilities = CapabilitySet::read_only();
	if (write_requested) {
		capabilities = CapabilitySet::write();
	}
	if (danger_requested) {
		capabilities = CapabilitySet::danger();
	}
}

void AgentHost::initialize() {
	if (initialized) {
		return;
	}
	initialized = true;
	editor_mode = Engine::get_singleton()->is_editor_hint();
	_read_cmdline();
	path_sandbox.init();
	project_root = path_sandbox.project_root_path();
	runtime = memnew(RuntimeManager(this));
	if (runtime != nullptr) {
		runtime->initialize();
	}
	register_g0_tools(registry);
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
	registry = ToolRegistry();
	call_times_us.clear();
	clear_scene_cache();
	if (runtime != nullptr) {
		runtime->shutdown();
		memdelete(runtime);
		runtime = nullptr;
	}
}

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

void AgentHost::_on_process_frame() {
	const uint64_t frame_started = Time::get_singleton()->get_ticks_usec();
	if (runtime != nullptr) {
		runtime->on_frame();
	}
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
	ClassDB::bind_method(D_METHOD("get_snapshot"), &AgentHost::get_snapshot);
	ClassDB::bind_method(D_METHOD("list_tools"), &AgentHost::list_tools);
}

static Dictionary tool_to_dict(const ToolDef &p_def) {
	Dictionary d;
	d["name"] = String(p_def.name);
	d["summary"] = p_def.summary;
	d["capability"] = p_def.capability;
	d["tier"] = p_def.tier;
	d["undo"] = p_def.undo;
	d["dry_run"] = p_def.dry_run;
	d["async"] = p_def.async;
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
	Array out;
	LocalVector<const ToolDef *> defs;
	registry.list_sorted(defs);
	for (int i = 0; i < int(defs.size()); i++) {
		const ToolDef *def = defs[i];
		if (!capabilities.has_name(def->capability)) {
			continue;
		}
		out.push_back(tool_to_dict(*def));
	}
	return out;
}

Dictionary AgentHost::get_snapshot() const {
	Dictionary d;
	d["mode"] = editor_mode ? "editor" : "game";
	d["project_root"] = project_root;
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

ToolResult AgentHost::call_tool(const StringName &p_name, const Dictionary &p_args, bool p_dry_run, bool p_confirm) {
	const uint64_t started = Time::get_singleton()->get_ticks_usec();
	const ToolDef *def = registry.find(p_name);
	if (def == nullptr || !capabilities.has_name(def->capability)) {
		Dictionary data;
		data["tool"] = String(p_name);
		data["capability"] = def != nullptr ? def->capability : String();
		return ToolResult::failure("not_visible", "tool is unknown or not visible in this capability set", data);
	}

	Dictionary validated;
	String param;
	String reason;
	if (!registry.validate_args(*def, p_args, validated, param, reason)) {
		Dictionary data;
		data["param"] = param;
		data["reason"] = reason;
		return ToolResult::failure("invalid_params", reason, data);
	}

	bool effective_dry_run = p_dry_run;
	if (validated.has("dry_run")) {
		effective_dry_run = bool(validated["dry_run"]);
	}
	if (p_name == StringName("workspace.apply_patch") && !effective_dry_run && !p_confirm) {
		Dictionary data;
		data["fix"] = "run with args.dry_run=false and confirm=true";
		return ToolResult::failure("confirmation_required", "apply_patch changes files; explicit confirmation is required", data);
	}

	ToolContext ctx;
	ctx.host = this;
	ctx.args = validated;
	ctx.dry_run = effective_dry_run;
	ctx.confirmed = p_confirm;
	ctx.deadline_ms = 0;
	const int64_t dispatch_us = int64_t(Time::get_singleton()->get_ticks_usec() - started);
	ToolResult result = def->fn(ctx);

	const int64_t elapsed_us = int64_t(Time::get_singleton()->get_ticks_usec() - started);
	const int64_t elapsed_ms = elapsed_us / 1000;
	result.elapsed_ms = elapsed_ms;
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

	Dictionary call;
	call["name"] = String(p_name);
	call["args"] = validated;
	call["ok"] = result.ok;
	call["code"] = result.code;
	call["message"] = result.message;
	call["elapsed_ms"] = elapsed_ms;
	call["elapsed_us"] = elapsed_us;
	call["dispatch_us"] = dispatch_us;
	last_call = call;
	return result;
}

Dictionary AgentHost::call_tool_bind(const StringName &p_name, const Dictionary &p_args, bool p_dry_run, bool p_confirm) {
	return call_tool(p_name, p_args, p_dry_run, p_confirm).to_dictionary();
}

} // namespace agent
