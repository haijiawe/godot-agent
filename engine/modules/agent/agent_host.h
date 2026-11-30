#pragma once

#include "core/capability.h"
#include "core/object/object.h"
#include "core/path_sandbox.h"
#include "core/session.h"
#include "core/templates/hash_set.h"
#include "core/tool.h"
#include "resource/resource_import.h"
#include "resource/resource_store.h"
#include "scene/scene_node_store.h"
#include "workspace/code_service.h"
#include "workspace/git_service.h"

class Node;

namespace agent {

class RuntimeManager;
class AgentDock;

class AgentHost : public Object {
	GDCLASS(AgentHost, Object);

	struct Confirmation {
		String session_id;
		String tool;
		String args_sha256;
		uint64_t expires_ms = 0;
		bool used = false;
	};

	static AgentHost *singleton;

	ToolRegistry registry;
	CapabilitySet capabilities = CapabilitySet::read_only();
	PathSandbox path_sandbox;
	CodeService code_service;
	GitService git_service;
	ResourceStore resource_store;
	SceneNodeStore scene_node_store;
	ResourceImportQueue import_queue;
	bool editor_mode = false;
	bool headless_mode = false;
	bool write_requested = false;
	bool danger_requested = false;
	bool frame_smoke = false;
	bool contract_probe = false;
	bool frame_hooked = false;
	bool initialized = false;
	uint64_t scene_version_epoch = 1;
	HashSet<uint64_t> scene_version_histories;
	String project_root;
	String host_tier = "read-only";

	HashMap<String, AgentSession *> sessions;
	String default_session_id;
	uint64_t session_counter = 0;

	HashMap<String, Confirmation *> confirmations;
	uint64_t confirmation_counter = 0;

	HashMap<String, Dictionary> audit;
	Vector<String> audit_order;
	uint64_t call_counter = 0;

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
	void _on_scene_version_changed();
	void _ensure_scene_version_connected(Node *p_scene_root);
#ifdef TOOLS_ENABLED
	void _ensure_dock();
	void _refresh_dock();
#endif

	AgentSession *_create_session(const String &p_tier, bool p_default);
	AgentSession *_find_session(const String &p_id) const;
	void _destroy_session(AgentSession *p_session);
	bool _tool_visible(const AgentSession &p_session, const ToolDef &p_def) const;
	bool _is_write_tool(const ToolDef &p_def) const;
	String _mode_name() const;
	String _next_call_id();
	void _prune_confirmations();
	String _issue_confirmation(const String &p_session_id, const String &p_tool, const String &p_args_sha256);
	void _record_audit(const Dictionary &p_entry);
	Dictionary _session_to_dict(const AgentSession &p_session) const;
	ToolResult _call_tool_in_session(const String &p_session_id, const StringName &p_name, const Dictionary &p_args, bool p_dry_run, bool p_legacy_confirmed, const String &p_confirm_token, int64_t p_timeout_ms, const String &p_call_id);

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
	Dictionary call_tool_ex(const String &p_session_id, const StringName &p_name, const Dictionary &p_args, const Dictionary &p_options);
	Dictionary create_session(const String &p_tier);
	Dictionary close_session(const String &p_session_id);
	Dictionary cancel_session(const String &p_session_id, const String &p_reason);
	Dictionary get_session(const String &p_session_id) const;
	Array list_sessions() const;
	Dictionary request_confirmation(const String &p_session_id, const StringName &p_name, const Dictionary &p_args, bool p_dry_run);
	Dictionary get_call(const String &p_call_id) const;
	Dictionary get_snapshot() const;
	Array list_tools() const;
	Array list_tools_for_session(const String &p_session_id) const;

	PathSandbox &get_path_sandbox() { return path_sandbox; }
	const PathSandbox &get_path_sandbox() const { return path_sandbox; }
	GitService &get_git_service() { return git_service; }
	const GitService &get_git_service() const { return git_service; }
	CodeService &get_code_service() { return code_service; }
	const CodeService &get_code_service() const { return code_service; }
	ResourceStore &get_resource_store() { return resource_store; }
	const ResourceStore &get_resource_store() const { return resource_store; }
	SceneNodeStore &get_scene_node_store() { return scene_node_store; }
	const SceneNodeStore &get_scene_node_store() const { return scene_node_store; }
	uint64_t get_scene_version(Node *p_scene_root);
	ResourceImportQueue &get_import_queue() { return import_queue; }
	const ResourceImportQueue &get_import_queue() const { return import_queue; }
	const CapabilitySet &get_capabilities() const { return capabilities; }
	bool is_editor() const { return editor_mode; }
	bool is_danger_enabled() const { return danger_requested; }
	bool is_write_enabled() const { return write_requested; }
	RuntimeManager *get_runtime() const { return runtime; }
	const ToolRegistry &get_registry() const { return registry; }
	String project_root_path() const { return project_root; }
	String get_host_tier() const { return host_tier; }
	String get_default_session_id() const { return default_session_id; }

	// Used by the native dock and tests; no ownership transfer.
	const Dictionary &get_last_call() const { return last_call; }
};

} // namespace agent
