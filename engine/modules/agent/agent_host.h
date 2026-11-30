#pragma once

#include "core/capability.h"
#include "core/object/object.h"
#include "core/path_sandbox.h"
#include "core/tool.h"

namespace agent {

class RuntimeManager;
class AgentDock;

class AgentHost : public Object {
	GDCLASS(AgentHost, Object);

	static AgentHost *singleton;

	ToolRegistry registry;
	CapabilitySet capabilities = CapabilitySet::read_only();
	PathSandbox path_sandbox;
	bool editor_mode = false;
	bool write_requested = false;
	bool danger_requested = false;
	bool frame_smoke = false;
	bool frame_hooked = false;
	bool initialized = false;
	String project_root;

	uint64_t call_count = 0;
	Vector<int64_t> call_times_us;
	Vector<int64_t> frame_times_us;
	Dictionary last_call;
	RuntimeManager *runtime = nullptr;
	AgentDock *dock = nullptr;
	uint64_t dock_tick = 0;
	uint64_t dock_call_count = 0;

	void _read_cmdline();
	void _deferred_attach();
	void _on_process_frame();
#ifdef TOOLS_ENABLED
	void _ensure_dock();
	void _refresh_dock();
#endif

protected:
	static void _bind_methods();

public:
	static AgentHost *get_singleton();
	static AgentHost *create_singleton();
	static void destroy_singleton();

	void initialize();
	void deinitialize();

	ToolResult call_tool(const StringName &p_name, const Dictionary &p_args, bool p_dry_run, bool p_confirm);
	Dictionary call_tool_bind(const StringName &p_name, const Dictionary &p_args, bool p_dry_run, bool p_confirm);
	Dictionary get_snapshot() const;
	Array list_tools() const;

	PathSandbox &get_path_sandbox() { return path_sandbox; }
	const PathSandbox &get_path_sandbox() const { return path_sandbox; }
	const CapabilitySet &get_capabilities() const { return capabilities; }
	bool is_editor() const { return editor_mode; }
	bool is_danger_enabled() const { return danger_requested; }
	bool is_write_enabled() const { return write_requested; }
	RuntimeManager *get_runtime() const { return runtime; }
	const ToolRegistry &get_registry() const { return registry; }
	String project_root_path() const { return project_root; }

	// Used by the native dock and tests; no ownership transfer.
	const Dictionary &get_last_call() const { return last_call; }
};

} // namespace agent
