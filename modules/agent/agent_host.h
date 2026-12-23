/**************************************************************************/
/*  agent_host.h                                                          */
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

#include "engine/engine_object_store.h"
#include "llm/chat_store.h"
#include "llm/llm_agent.h"
#include "llm/llm_cache.h"
#include "mcp/mcp_client.h"
#include "playbook/playbook_scan.h"
#include "resource/resource_import.h"
#include "resource/resource_store.h"
#include "services/automation_service.h"
#include "services/bridge_service.h"
#include "services/chat_service.h"
#include "services/llm_runtime.h"
#include "services/projection_service.h"
#include "services/session_service.h"
#include "services/staging_service.h"
#include "services/team_service.h"
#include "services/tool_dispatch_service.h"
#include "services/tool_policy_service.h"
#include "skill/skill_scan.h"
#include "workspace/code_service.h"
#include "workspace/git_service.h"

#include "core/capability.h"
#include "core/io/file_access.h"
#include "core/object/object.h"
#include "core/path_sandbox.h"
#include "core/session.h"
#include "core/task_store.h"
#include "core/team_policy.h"
#include "core/templates/hash_set.h"
#include "core/tool.h"
#include "core/variant/callable.h"
#include "scene/scene_node_store.h"

#include <atomic>

class Node;

namespace agent {

class RuntimeManager;
class AgentDock;
class ExternalServer;

String team_name_for_preset(const String &p_preset);

// S2-C1: Subagent lives at namespace scope so TeamService can declare
// methods that take it; AgentHost keeps a private alias so existing
// `Subagent` / `AgentHost::Subagent` references keep compiling.
struct Subagent {
	String id;
	String parent_chat_id;
	// Empty for children of a real chat. Grandchildren point at the child
	// that spawned them, while root_chat_id always names the real chat so
	// cancellation, cleanup and usage accounting can walk the whole tree.
	String parent_child_id;
	String root_chat_id;
	int depth = 1;
	String session_id;
	String prompt;
	// Raw task shown in the team report. The prompt prepends role and
	// work-mode instructions and must not leak into user-facing summaries.
	String display_task;
	Array roles;
	LlmAgent *agent = nullptr;
	String status = "running";
	String error;
	uint64_t started_ms = 0;
	uint64_t ended_ms = 0;
	uint64_t paused_at_ms = 0;
	uint64_t timeout_ms = 60000;
	int max_steps = 4;
	int last_steps = 0;
	int last_tool_calls = 0;
	// G152: cumulative usage already folded into the parent session ledger.
	int reported_prompt_tokens = 0;
	int reported_completion_tokens = 0;
	double reported_cost_usd = 0.0;
	bool cancel_requested = false;
	// G159: a team lead may grant a child a bounded write scope. Every
	// non-read call still pauses for an explicit `agent.team action=approve`
	// decision from the parent; these fields only decide what may be asked
	// for, not what is automatically allowed.
	bool write_enabled = false;
	Array write_tools;
	Array write_paths;
	int writes_approved = 0;
	int writes_rejected = 0;
	String last_approval_actor;
	// G331: a child ends through the same `done` phase whether it finished its
	// task or merely burned the step budget and produced a wrap-up paragraph.
	// The lead cannot read that difference, so a real team run treated "ran out
	// of steps" as "the probe task succeeded". Record it and say it out loud.
	bool budget_exhausted = false;
};

class AgentHost : public Object {
	GDCLASS(AgentHost, Object);
	friend class ProjectionService;
	friend class ChatService;
	friend class TeamService;
	friend class ToolDispatchService;
	friend class StagingService;
	friend class SessionService;
	friend class LlmRuntime;
	friend class BridgeService;
	friend class AutomationService;
	friend class ToolPolicyService;

	struct Confirmation {
		String session_id;
		String tool;
		String args_sha256;
		uint64_t expires_ms = 0;
		bool used = false;
	};

	struct GameCommand {
		Dictionary schema;
		Callable handler;
	};

	struct EventRecord {
		uint64_t seq = 0;
		String type;
		Dictionary data;
		uint64_t at_ms = 0;
	};

	struct HookEntry {
		String name;
		String phase;
		Callable handler;
	};

	using Subagent = agent::Subagent;

	struct StagedFile {
		String logical;
		String absolute;
		String before_text;
		bool before_exists = false;
		bool before_bom = false;
		String after_text;
		bool after_exists = false;
		bool bom = false;
	};

	// G230: a text resource is serialized to a temporary file at stage time,
	// then the handle's path/revision are committed only after the overlay is
	// applied. Binary or compressed resources stay on the direct path.
	struct StagedResourceSave {
		int handle = 0;
		String path;
	};

	// G231: a scene.save snapshot. The file content is stored in the generic
	// staged_files map; this record guards the editor scene identity and undo
	// version until apply, so a save cannot land on top of newer edits.
	struct StagedSceneSave {
		int scene_index = -1;
		int history_id = 0;
		uint64_t version = 0;
		String previous_path;
		String path;
	};

	static AgentHost *singleton;

	ToolRegistry registry;
	McpManager mcp_manager;
	bool mcp_loaded = false;
	CapabilitySet capabilities = CapabilitySet::read_only();
	PathSandbox path_sandbox;
	CodeService code_service;
	GitService git_service;
	TaskStore task_store;
	ChatStore chat_store;
	TeamPolicy team_policy;
	String team_policy_path;
	String work_mode = "project";
	ResourceStore resource_store;
	SceneNodeStore scene_node_store;
	EngineObjectStore engine_object_store;
	ResourceImportQueue import_queue;
	bool editor_mode = false;
	bool headless_mode = false;
	bool write_requested = false;
	bool danger_requested = false;
	bool full_requested = false;
	bool frame_smoke = false;
	bool contract_probe = false;
	int external_port = 0;
	String external_bind = "127.0.0.1";
	String external_token;
	String external_clients_file;
	String external_tls_cert;
	String external_tls_key;
	String external_tls_client_ca;
	String external_quota_file;
	int external_quota_limit = 600;
	int external_quota_window_seconds = 60;
	bool frame_hooked = false;
	bool initialized = false;
	HashMap<uint64_t, uint64_t> scene_versions;
	String project_root;
	// G222: text patches are staged per session and only hit the project at
	// "应用". Keys are "<session>|<logical>".
	HashMap<String, StagedFile> staged_files;
	HashMap<String, StagedResourceSave> staged_resource_saves;
	HashMap<String, StagedSceneSave> staged_scene_saves;
	// G412 handoff: paths a session named in successful path-shaped tool args,
	// oldest first, capped at 24 per session.
	HashMap<String, Vector<String>> session_touched;
	String host_tier = "read-only";

	HashMap<String, AgentSession *> sessions;
	String default_session_id;
	uint64_t session_counter = 0;

	// Tool dictionaries are immutable after registration. Cache them per session
	// so tools/list and agent/snapshot do not rebuild 105 dictionaries per call.
	mutable HashMap<String, Array> tool_cache;
	mutable String cached_tools_json;
	// Read by the external bridge IO thread for the tools/list fast path, so it
	// must be atomic. Only the main thread mutates the cache itself.
	mutable std::atomic<uint64_t> tool_cache_generation{ 0 };
	void _invalidate_tool_cache() {
		tool_cache.clear();
		cached_tools_json = String();
		tool_cache_generation.fetch_add(1, std::memory_order_release);
	}

	HashMap<String, Confirmation *> confirmations;
	uint64_t confirmation_counter = 0;

	// Last successful skill scan, kept only to build the tool description.
	SkillScan skill_scan_cache;
	bool skill_scan_valid = false;
	void _refresh_skill_tool_summary();

	// Last successful playbook scan. The index is folded into the `playbook.load`
	// description so the model sees which expert procedures exist before spending
	// a call; the bodies stay on disk (or in the compiled table) until loaded.
	PlaybookScan playbook_scan_cache;
	void _refresh_playbook_tool_summary();

	HashMap<String, Dictionary> audit;
	Vector<String> audit_order;
	std::atomic<uint64_t> call_counter{ 0 };

	HashMap<StringName, GameCommand> game_commands;

	uint64_t call_count = 0;
	Vector<int64_t> call_times_us;
	Vector<EventRecord> event_log;
	Vector<HookEntry> hook_entries;
	bool hook_dispatching = false;
	Ref<FileAccess> event_file;
	String event_file_path = "user://agent_events.jsonl";
	uint64_t next_event_seq = 1;
	Vector<int64_t> frame_times_us;
	Dictionary last_call;
	// G296: last playtest.run verdict in this process, for the team turn gate.
	// Not persisted: a fresh editor must run the game again before claiming done.
	Dictionary playtest_record;
	// Execution-stage evidence. `visual_state` is for the chat currently being
	// captured; it contains {before, after, call_id, tool, undo_seq}. The after
	// frame is taken two process frames after a visual write so we never call
	// Main::iteration() from inside tool dispatch.
	Dictionary visual_state;
	String visual_chat_id;
	Dictionary visual_pending;
	uint64_t visual_after_frame = 0;
	Dictionary visual_baseline;
	String visual_baseline_chat;
	bool visual_baseline_pending = false;
	uint64_t visual_baseline_frame = 0;
	// Bounded, read-only replay log for the stage. Each entry keeps the
	// before/after frames of one visual write so the dock can switch history
	// without scanning the filesystem or re-running a tool. The PNG files are
	// already on disk; this only carries their paths and metadata.
	Vector<Dictionary> visual_history;
	String visual_history_chat;
	Vector<Dictionary> recent_calls;
	RuntimeManager *runtime = nullptr;
	LlmAgent *llm = nullptr;
	// S2-C1: read-only projection surface split out of agent_host.cpp.
	ProjectionService projection_service{ this };
	ChatService chat_service{ this };
	TeamService team_service{ this };
	ToolDispatchService tool_dispatch_service{ this };
	StagingService staging_service{ this };
	SessionService session_service{ this };
	LlmRuntime llm_runtime{ this };
	BridgeService bridge_service{ this };
	AutomationService automation_service{ this };
	ToolPolicyService tool_policy_service{ this };
	HashMap<String, LlmAgent *> llm_agents;
	// Idle reclamation: every chat used to keep its LlmAgent (message mirror,
	// HTTP client, tool index) resident for the whole editor session. Chats
	// persist to ChatStore and the turn journal on every append, so an agent
	// that has been idle for a while is dropped and rebuilt on the next lookup;
	// these maps hold the activity timestamps and the usage totals that the
	// store does not carry.
	HashMap<String, uint64_t> llm_agent_seen_revision;
	HashMap<String, uint64_t> llm_agent_last_active_ms;
	HashMap<String, Dictionary> llm_usage_archive;
	uint64_t llm_evict_next_ms = 0;
	// Parent/child orchestration is deliberately separate from `llm_agents`:
	// child chats are synthetic, never appear in ChatStore and must not make the
	// Workbench believe a new user conversation exists.
	HashMap<String, Subagent *> subagents;
	HashMap<String, Array> subagent_roles;
	Vector<String> deferred_team_writes;
	uint64_t subagent_counter = 0;
	uint64_t subagent_revision = 0;
	// G165: queued team work survives restarts. The set only holds chats whose
	// queue should be checked next frame; queued tasks themselves live in
	// ChatStore so a restart can resume them without a live child object.
	HashSet<String> team_dispatch_pending;
	uint64_t team_task_counter = 0;
	LlmResponseCache llm_cache;
	Dictionary llm_config_cache;
	ExternalServer *external = nullptr;
	AgentDock *dock = nullptr;
	uint64_t dock_tick = 0;
	uint64_t dock_call_count = 0;
	uint64_t dock_llm_revision = 0;
	// Monotonic counter handed to AgentDock::refresh(): bumped once per requested
	// refresh so the dock can skip hashing the whole snapshot and compare a number.
	uint64_t ui_revision = 0;
	uint64_t dock_last_refresh_ms = 0;
	uint64_t chat_preferences_revision = 0;

	void _read_cmdline();
	void _deferred_attach();
	void _on_process_frame();
	// Monotonic milliseconds of the last schedule tick; the tick reads a JSON file
	// and can open a turn, so it must not run every frame.
	uint64_t last_schedule_tick_ms = 0;
	void _load_llm_settings();
	void _deferred_load_llm_settings();
	void _configure_llm_agents_for_route(const String &p_route, const Dictionary &p_options);
	void _load_team_policy();
	void _poll_subagents();
	void _poll_one_subagent(Subagent *p_sub);
	void _restore_team_history();
	void _schedule_team_dispatch(const String &p_chat_id);
	Array _dispatch_team_queue(const String &p_chat_id);
	void _dispatch_team_queues();
	bool _team_auto_resume_for_chat(const String &p_chat_id) const;
	Array _team_queue_for_chat(const String &p_chat_id) const;
	Dictionary _start_queued_team_task(const String &p_chat_id, const String &p_task_id);
	String _team_task_prompt(const String &p_role, const String &p_task, bool p_write, const Array &p_write_tools, const Array &p_write_paths) const;
	String _new_team_task_id();
	int _cancel_queued_team_tasks(const String &p_chat_id, const String &p_reason, const String &p_task_id = String());
	Dictionary _team_state_for_chat(const String &p_chat_id) const;
	bool _validate_team_lead_request(const String &p_parent_chat, const Dictionary &p_roster, const String &p_action, Array &r_parent_roles, Dictionary &r_failure);
	void _record_team_task_started(const String &p_chat_id, const Dictionary &p_child);
	void _record_team_task_finished(const Subagent *p_sub);
	Array _team_history_for_chat(const String &p_chat_id) const;
	void _resume_deferred_team_writes();
	void _absorb_subagent_usage(Subagent *p_sub);
	void _finish_cancelled_subagent(Subagent *p_sub, const String &p_reason);
	void _cancel_subagents_for_chat(const String &p_chat_id, const String &p_reason);
	void _destroy_subagent(const String &p_child_id);
	Subagent *_find_subagent(const String &p_child_id) const;
	bool _subagent_owned_by_chat(const String &p_chat_id, const Subagent *p_sub) const;
	bool _is_subagent_chat(const String &p_chat_id) const;
	void _on_scene_version_changed(uint64_t p_history_object_id);
	uint64_t _ensure_scene_version_connected(Node *p_scene_root);
#ifdef TOOLS_ENABLED
	void _ensure_dock();
	void _refresh_dock();
#else
	void _ensure_dock();
	void _refresh_dock();
#endif

	AgentSession *_create_session(const String &p_tier, bool p_default);
	AgentSession *_find_session(const String &p_id) const;
	void _destroy_session(AgentSession *p_session);
	LlmAgent *_llm_for_chat(const String &p_chat_id, bool p_create = true);
	LlmAgent *_llm_for_chat(const String &p_chat_id) const;
	bool _acquire_idle_chat_agent(const String &p_chat_id, const String &p_busy_action, LlmAgent *&r_agent, Dictionary &r_failure);
	bool _chat_exists(const String &p_chat_id) const;
	void _ensure_active_llm();
	void _destroy_llm_agent(const String &p_chat_id);
	void _evict_idle_llm_agents();
	uint64_t _llm_revision_sum() const;
	bool _tool_visible(const AgentSession &p_session, const ToolDef &p_def) const;
	bool _is_write_tool(const ToolDef &p_def) const;
	bool _captures_visual_preview(const ToolDef &p_def) const;
	void _poll_visual_preview();
	Array _visual_history_snapshot(const String &p_chat_id) const;
	void _load_visual_history(const String &p_chat_id);
	void _save_visual_history() const;
	Dictionary _execution_snapshot() const;
	String _mode_name() const;
	String _next_call_id();
	void _prune_confirmations();
	String _issue_confirmation(const String &p_session_id, const String &p_tool, const String &p_args_sha256);
	void _record_audit(const Dictionary &p_entry);
	Dictionary _session_to_dict(const AgentSession &p_session) const;
	String _staged_key(const String &p_session_id, const String &p_logical) const;
	String _canonical_stage_path(const String &p_path) const;
	ToolResult _call_tool_in_session(const String &p_session_id, const StringName &p_name, const Dictionary &p_args, bool p_dry_run, bool p_legacy_confirmed, const String &p_confirm_token, int64_t p_timeout_ms, const String &p_call_id, const String &p_external_call_id = String(), const String &p_chat_id = String(), bool p_stage_writes = false);
	void _finalize_tool_call(AgentSession &p_session, const StringName &p_name, const Dictionary &p_args, ToolResult &r_result, int64_t p_dispatch_us, int64_t p_elapsed_us, uint64_t p_started_ms, bool p_dry_run, const String &p_external_call_id = String(), const String &p_chat_id = String());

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
	// External bridge sessions inherit the host tier and are destroyed when the
	// owning connection closes. They isolate cancel/write state without granting
	// capabilities the editor did not already expose.
	String create_bridge_session();
	Dictionary close_session(const String &p_session_id);
	Dictionary cancel_session(const String &p_session_id, const String &p_reason);
	Dictionary get_session(const String &p_session_id) const;
	Array list_sessions() const;
	Dictionary set_host_tier(const String &p_tier);
	bool is_full_access() const { return host_tier == "full"; }
	Dictionary request_confirmation(const String &p_session_id, const StringName &p_name, const Dictionary &p_args, bool p_dry_run);
	Dictionary get_call(const String &p_call_id) const;
	Dictionary get_snapshot() const;
	// S0 observability: process-wide timings/counters (see core/agent_metrics.h).
	Dictionary agent_metrics() const;
	// B2: ranked tool-catalog search preview (no loading); backs `agent/tools/search`.
	Dictionary tool_search_preview(const Dictionary &p_args) const;
	Array get_recent_calls(int p_limit = 64, const String &p_chat_id = String()) const;
	// G218: EditorUndoRedoManager calls back through this stable Object method
	// for agent file writes. Keeping the callback on AgentHost avoids a
	// transient helper object whose lifetime the undo stack cannot guarantee.
	void apply_file_state_for_undo(const String &p_path, bool p_exists, const String &p_text);

	// Main-thread event stream used by the external bridge for push
	// notifications. Events are retained in a bounded ring; cursors are
	// monotonic and survive ring eviction.
	void emit_event(const String &p_type, const Dictionary &p_data);
	// Read-only observer surface for the kernel log. Listeners are called after
	// the event is durable, so they can observe but never veto or rewrite it.
	void emit_kernel_event(const Dictionary &p_event);
	// Kernel hooks. Registration is explicit and per host; an empty registry
	// leaves the loop untouched. Rewrite phases consume only their own keys so
	// a wrong-phase answer is rejected rather than silently half-applied.
	bool register_hook(const String &p_name, const String &p_phase, const Callable &p_handler);
	bool unregister_hook(const String &p_name);
	Array list_hooks() const;
	bool has_hooks(const String &p_phase) const;
	Dictionary run_hook_phase(const String &p_phase, const Dictionary &p_context);
	Array get_events(uint64_t p_since_seq, int p_limit) const;
	Array get_persisted_events(uint64_t p_since_seq, int p_limit) const;
	uint64_t get_oldest_event_seq() const;
	uint64_t get_next_event_seq() const { return next_event_seq; }
	Array list_tools() const;
	Array list_tools_for_session(const String &p_session_id) const;
	// MCP servers are loaded from `.agent/mcp.json` after the editor is ready;
	// reload is explicit because it restarts child processes.
	Dictionary mcp_status() const;
	Dictionary mcp_reload();
	// Settings-page editing: returns the resolved config path and raw text,
	// validates the JSON and every server entry before an atomic write, then
	// reloads so the UI shows the state the new config actually produces.
	Dictionary mcp_config_text() const;
	Dictionary mcp_save_config(const String &p_text);
	// Installed capability packs. `skills_status()` rescans on demand; the roster
	// is folded into the `skill.load` tool description so a model discovers a
	// skill without spending a call on `list=true`.
	Dictionary skills_status();
	Dictionary skills_reload();
	Array skill_roots() const;
	// Shipped packs are written into `user://agent_skills/<pack>/` when that
	// directory is absent, so a first run has the docs it ships with and a user
	// edit is never replaced. `--agent-bundled-skills=0` turns it off for probes
	// that need an empty roster.
	bool bundled_skills_enabled = true;

	// Domain playbooks: the "how an expert does it" text for a game domain.
	// Rescanning is cheap and idempotent; the index lands in the tool description.
	Dictionary playbooks_reload();
	Array playbook_roots() const;

	// Goal state is per chat: the rows live in that chat's journal, and the turn
	// loop of that chat is what continues them.
	LlmAgent *llm_agent_for_chat(const String &p_chat_id);
	Dictionary goal_state(const String &p_chat_id);
	Dictionary goal_start(const String &p_chat_id, const String &p_text, int p_max_rounds);
	Dictionary goal_end(const String &p_chat_id, const String &p_reason, const String &p_note);
	// Schedules live apart from any chat (user://agent_schedules.json) because a
	// schedule outlives the conversation that created it. The frame tick asks what
	// is due and delivers the oldest owed prompt into its target chat, then
	// records the occurrence so it is never owed twice. `p_now_ms` exists so a
	// test can hand it an instant instead of waiting for one.
	Dictionary schedule_tick(int64_t p_now_ms = 0);
	// dsh ui-deliverables recognizes a produced file by what the call declared,
	// not by its name: a diff card, or a card whose kind is "edit". The projection
	// layer needs that declaration to decide which tool cards carry locations, so
	// expose the registry's capability table instead of letting the UI guess from
	// tool names. Keys are canonical tool names; values are capability strings.
	Dictionary tool_capabilities() const;
	// Read-only views for tools that must verify a name against the live
	// authorities: the registry (does this tool exist) and the policy (is this a
	// real role). Both are cheap and neither lets the caller mutate state.
	bool has_registered_tool(const StringName &p_name) const { return registry.find(p_name) != nullptr; }
	const TeamPolicy &get_team_policy() const { return team_policy; }
	String get_tools_json() const;
	uint64_t get_tool_cache_generation() const { return tool_cache_generation.load(std::memory_order_acquire); }

	// External bridge read fast path. allocate_call_id() is safe from the IO
	// thread; validate/complete are main-thread only. complete_external_read()
	// performs the normal task/audit/event bookkeeping after a read was already
	// served from the IO thread.
	String allocate_call_id();
	bool validate_tool_args_for_fast_path(const StringName &p_name, const Dictionary &p_args, Dictionary &r_validated) const;
	bool is_tool_visible_default(const StringName &p_name) const;
	void complete_external_read(const Dictionary &p_params);
	// Keeps the external bridge answering liveness probes while the main thread
	// waits inside a blocking tool (exec.run). Main thread only.
	void poll_external_bridge_readonly();

	// Game-side command bridge. Only commands explicitly registered by the game
	// are callable through runtime.command; there is no reflection fallback.
	bool register_game_command(const StringName &p_name, const Dictionary &p_schema, const Callable &p_handler);
	bool unregister_game_command(const StringName &p_name);
	Array list_game_commands() const;
	Array describe_game_commands(const String &p_name = String()) const;
	// G295: static verdict of res://.agent/acceptance.json, used by the LLM turn
	// gate. Cheap (a few file reads) and never mutates anything.
	Dictionary acceptance_report() const;
	// G296: the same verdict, plus the team clause for an orchestrator chat —
	// "somebody actually ran the game and read its commands, after the last
	// source write". Subagent chats and chat-less callers keep the static view.
	Dictionary acceptance_report_for_chat(const String &p_chat_id) const;
	// G296: every playtest.run records its verdict here so the team gate can
	// tell "files exist" from "the delivered build was executed".
	void record_playtest(const Dictionary &p_record);
	Dictionary last_playtest() const;
	Dictionary call_game_command(const StringName &p_name, const Dictionary &p_args, String &r_code, String &r_message, Array &r_available);

	// Engine-side LLM loop (G5). Configuration never echoes api_key.
	Dictionary llm_configure(const Dictionary &p_options);
	Dictionary llm_describe() const;
	void llm_reload_settings();
	Dictionary llm_cache_stats() const;
	Dictionary llm_cache_clear();
	Dictionary llm_ask(const String &p_prompt, const String &p_session_id, const Array &p_images = Array());
	Dictionary llm_steer(const String &p_prompt, const String &p_session_id, const Array &p_images, const String &p_chat_id = String());
	Dictionary llm_steer_remove(const String &p_chat_id, int p_index);
	Dictionary llm_retry();
	Dictionary llm_fork(const String &p_chat_id, int p_message_index, const String &p_prompt, const Array &p_images = Array());
	Dictionary llm_retry_chat(const String &p_chat_id);
	Dictionary llm_retry_failed_tools(const String &p_chat_id = String());
	Dictionary llm_retry_tool(const String &p_call_id, const Dictionary &p_args = Dictionary(), bool p_override_args = false);
	Dictionary llm_retry_tool_chat(const String &p_chat_id, const String &p_call_id, const Dictionary &p_args = Dictionary(), bool p_override_args = false);
	Dictionary llm_approve(bool p_approve, const String &p_reason = String(), bool p_remember = false, const String &p_preference = String());
	Dictionary llm_approve_chat(const String &p_chat_id, bool p_approve, const String &p_reason = String(), bool p_remember = false, const String &p_preference = String());
	Dictionary llm_approve_all(bool p_approve, const String &p_reason = String(), bool p_remember = false, const String &p_preference = String());
	Array llm_pending_approvals() const;
	Dictionary llm_state() const;
	Dictionary llm_state_chat(const String &p_chat_id) const;
	Array llm_journal(int p_limit = 200, const String &p_chat_id = String()) const;
	Dictionary llm_journal_state(const String &p_chat_id = String()) const;
	Dictionary llm_journal_projection(const String &p_chat_id = String()) const;
	Dictionary llm_set_chat_model(const String &p_chat_id, const String &p_model);
	Dictionary llm_set_chat_effort(const String &p_chat_id, const String &p_effort);
	// G-DSH2: provider profiles, the dsh "providers.<route>" model. One active
	// route plus any number of saved routes; a conversation may pin its own.
	Dictionary llm_providers() const;
	Dictionary llm_upsert_provider(const Dictionary &p_profile);
	Dictionary llm_delete_provider(const String &p_route);
	Dictionary llm_set_active_route(const String &p_route);
	Dictionary llm_select_chat_selection(const String &p_chat_id, const Dictionary &p_selection);
	// DSH ui-plan: the conversation's plan state is a host projection, so the
	// chip only mirrors it. `pending` stays false here because the local host
	// commits the toggle synchronously.
	Dictionary llm_plan_state(const String &p_chat_id) const;
	Dictionary llm_set_chat_plan_mode(const String &p_chat_id, bool p_enabled);
	bool chat_plan_mode(const String &p_chat_id) const;
	Dictionary llm_route_status(const String &p_route) const;
	Dictionary llm_forget_preference(const String &p_tool, const String &p_chat_id = String());
	Dictionary llm_clear_preferences(const String &p_chat_id = String());
	Array llm_cards() const;
	// Cheap header-only queries for the dock; never build a full snapshot for these.
	String llm_phase() const;
	String edited_scene_path() const;
	Dictionary llm_context() const;
	Dictionary llm_context_ambient(const String &p_chat_id = String()) const;
	Dictionary design_memory() const;
	Dictionary llm_cancel();
	Dictionary llm_cancel_chat(const String &p_chat_id);
	Array llm_history() const;
	Array llm_resources() const;
	Dictionary llm_revert_writes();
	Dictionary llm_keep_writes();
	void llm_reset();
	Dictionary llm_chats() const;
	Dictionary llm_new_chat(const String &p_title = String());
	Dictionary llm_select_chat(const String &p_chat_id);
	Dictionary llm_rename_chat(const String &p_chat_id, const String &p_title);
	Dictionary llm_delete_chat(const String &p_chat_id);
	Dictionary llm_set_role(const String &p_chat_id, const String &p_role);
	Dictionary llm_set_roles(const String &p_chat_id, const Array &p_roles);
	Dictionary team_policy_state() const;
	Dictionary team_policy_reload();
	bool team_policy_allows(const String &p_role, const String &p_tool) const;
	bool team_policy_allows_roles(const Array &p_roles, const String &p_tool) const;
	Dictionary work_mode_state() const;
	Dictionary set_work_mode(const String &p_mode);
	String work_mode_prompt() const;
	String chat_team_role(const String &p_chat_id) const;
	Array chat_team_roles(const String &p_chat_id) const;
	Array list_tools_for_role(const String &p_session_id, const String &p_role) const;
	Array list_tools_for_roles(const String &p_session_id, const Array &p_roles, bool p_read_only = false) const;
	bool is_tool_read_only(const String &p_tool) const;
	Dictionary tool_policy(const String &p_session_id, const String &p_tool) const;
	Dictionary execute_parallel_tool_body(const String &p_session_id, const String &p_tool, const Dictionary &p_args, const String &p_chat_id, const String &p_call_id);
	Dictionary finalize_parallel_tool_body(const String &p_session_id, const String &p_tool, const Dictionary &p_args, const Dictionary &p_outcome, const String &p_chat_id);
	static const int SUBAGENT_MAX_DEPTH = 2;
	// G232: an orchestrator child may orchestrate its own read-only children
	// until SUBAGENT_MAX_DEPTH. These helpers keep the tool surface and the
	// execution gate on the same rule instead of letting the model widen it.
	bool subagent_can_spawn(const String &p_chat_id) const;
	bool is_subagent_orchestration_tool(const String &p_chat_id, const String &p_tool) const;
	Array list_subagent_orchestration_tools(const String &p_session_id, const String &p_chat_id) const;
	Array subagent_write_tools(const String &p_child_id) const;
	Array subagent_write_paths(const String &p_child_id) const;

	// Parent/child agent tree. Direct children are read-only by default; an
	// orchestrator child may spawn one more read-only level. The parent must
	// poll with llm_subagent_wait() until done=true.
	Dictionary llm_subagent_spawn(const String &p_chat_id, const String &p_session_id, const String &p_task, const Array &p_roles = Array(), int p_max_steps = 12, int64_t p_timeout_ms = 300000, bool p_team_mode = false, bool p_write_enabled = false, const Array &p_write_tools = Array(), const Array &p_write_paths = Array(), const String &p_display_task = String());
	Dictionary llm_subagent_wait(const String &p_chat_id, const String &p_child_id) const;
	// G296: a poll-until-done wait. The chat loop runs one model step per tool
	// call, so a snapshot-only wait makes a lead burn its whole budget polling
	// (run2 spent 42 of 64 steps on agent.wait). This blocks the caller while
	// pumping the child, returns early as soon as the child needs an approval,
	// and caps the stall so the editor stays responsive.
	Dictionary llm_subagent_wait_for(const String &p_chat_id, const String &p_child_id, int p_timeout_ms);
	Dictionary llm_subagent_cancel(const String &p_chat_id, const String &p_child_id, const String &p_reason = String());
	Dictionary llm_subagent_pause(const String &p_chat_id, const String &p_child_id);
	Dictionary llm_subagent_resume(const String &p_chat_id, const String &p_child_id);
	Array llm_subagents(const String &p_chat_id) const;

	// Team orchestration: the lead (orchestrator role) can assemble a roster of
	// read-only specialists from the current preset. The team shares the parent's
	// workspace and returns reports; only the lead writes the final change.
	Dictionary llm_team_roster(const String &p_chat_id) const;
	Dictionary llm_team_spawn(const String &p_chat_id, const String &p_session_id, const Array &p_tasks, int p_max_steps = 12, int64_t p_timeout_ms = 300000);
	Dictionary llm_team_enqueue(const String &p_chat_id, const String &p_session_id, const Array &p_tasks, int p_max_steps = 12, int64_t p_timeout_ms = 300000);
	Dictionary llm_team_auto_resume(const String &p_chat_id, bool p_enabled);
	Dictionary llm_team_status(const String &p_chat_id) const;
	Dictionary llm_team_report(const String &p_chat_id) const;
	Dictionary llm_team_approve(const String &p_chat_id, const String &p_child_id, bool p_approve, const String &p_reason = String(), const String &p_actor = String("team_lead"));
	Dictionary llm_team_cancel(const String &p_chat_id, const String &p_child_id = String(), const String &p_task_id = String());
	Dictionary llm_team_queue_move(const String &p_chat_id, const String &p_task_id, int p_delta);
	Dictionary ui_state() const;
	// Read-only evidence bundle for the execution stage: copies the current
	// before/after PNGs next to a JSON snapshot. Never calls a tool.
	Dictionary export_execution_evidence(const String &p_chat_id = String());
	// Absolute `user://` directory for one chat's visual evidence. Bound for
	// probes and evidence tooling; never accepts path separators.
	String visual_chat_dir(const String &p_chat_id = String()) const;
	Dictionary preview_cache_stats() const;
	Dictionary ui_command(const Dictionary &p_params);
	Array chat_active_messages() const;
	Array chat_active_approvals() const;
	Array chat_messages(const String &p_chat_id) const;
	Array chat_approvals(const String &p_chat_id) const;
	Dictionary chat_tool_preferences(const String &p_chat_id) const;
	void chat_store_messages(const Array &p_messages);
	void chat_store_approvals(const Array &p_approvals);
	void chat_store_messages(const String &p_chat_id, const Array &p_messages);
	void chat_store_auto_title(const String &p_chat_id, const String &p_text);
	void chat_store_approvals(const String &p_chat_id, const Array &p_approvals);
	void chat_store_tool_preferences(const String &p_chat_id, const Dictionary &p_preferences);
	void chat_clear_messages();
	void chat_clear_messages(const String &p_chat_id);
	String chat_active_id() const { return chat_store.active_id(); }
	String chat_active_title() const { return chat_store.active_title(); }
	String chat_title(const String &p_chat_id) const { return chat_store.title_of(p_chat_id); }
	// E1: coalescing telemetry for the store (full-store writes + bytes written).
	Dictionary chat_store_write_stats() const { return ChatStore::write_stats(); }
	void chat_store_reset_write_stats() { ChatStore::reset_write_stats(); }
	// F5: external bridge state for the dock's permanent "no auth" badge.
	Dictionary external_status() const;

	PathSandbox &get_path_sandbox() { return path_sandbox; }
	const PathSandbox &get_path_sandbox() const { return path_sandbox; }

	// G222 staged text writes. `get_staged_text` returns true when the session
	// has an overlay for this logical path, including a staged delete.
	bool stage_text_file(const String &p_session_id, const String &p_logical, const String &p_absolute,
			const String &p_before_text, bool p_before_exists, bool p_before_bom, const String &p_after_text,
			bool p_after_exists, bool p_bom, String &r_error);
	bool get_staged_text(const String &p_session_id, const String &p_path, String &r_text,
			bool &r_exists, bool *r_bom = nullptr) const;
	bool has_staged_file(const String &p_session_id, const String &p_path) const;
	Array list_staged_files(const String &p_session_id) const;
	// G412 handoff: what this session has already produced or touched, so a
	// spawned member receives upstream artifacts instead of guessing them. Both
	// lists are derived, never authored: staged-but-unapplied files plus the paths
	// named in this session's successful path-shaped tool arguments (most recent
	// last, de-duplicated, capped).
	Array session_touched_paths(const String &p_session_id, int p_limit = 12) const;
	Dictionary session_handoff(const String &p_session_id) const;
	void _record_touched_path(const String &p_session_id, const String &p_path);
	void _record_touched_from_args(const String &p_session_id, const Dictionary &p_args);
	Dictionary apply_staged_files(const String &p_session_id);
	Dictionary discard_staged_files(const String &p_session_id, const String &p_path = String());
	// G230: defer a resource.save's path/revision commit until its staged file
	// is applied. The handle is validated again at apply time.
	void stage_resource_save(const String &p_session_id, const String &p_logical, int p_handle,
			const String &p_path);
	void discard_staged_resource_saves(const String &p_session_id, const String &p_path = String());
	// G231: stage the current edited scene's save. The editor scene is marked
	// saved only after apply; a changed scene invalidates the staged snapshot.
	void stage_scene_save(const String &p_session_id, const String &p_logical, int p_scene_index,
			int p_history_id, uint64_t p_version, const String &p_previous_path);
	void discard_staged_scene_saves(const String &p_session_id, const String &p_path = String());
	GitService &get_git_service() { return git_service; }
	const GitService &get_git_service() const { return git_service; }
	CodeService &get_code_service() { return code_service; }
	const CodeService &get_code_service() const { return code_service; }
	TaskStore &get_task_store() { return task_store; }
	const TaskStore &get_task_store() const { return task_store; }
	ResourceStore &get_resource_store() { return resource_store; }
	const ResourceStore &get_resource_store() const { return resource_store; }
	SceneNodeStore &get_scene_node_store() { return scene_node_store; }
	EngineObjectStore &get_engine_object_store() { return engine_object_store; }
	const SceneNodeStore &get_scene_node_store() const { return scene_node_store; }
	const EngineObjectStore &get_engine_object_store() const { return engine_object_store; }
	uint64_t get_scene_version(Node *p_scene_root);
	ResourceImportQueue &get_import_queue() { return import_queue; }
	const ResourceImportQueue &get_import_queue() const { return import_queue; }
	bool is_editor() const { return editor_mode; }
	RuntimeManager *get_runtime() const { return runtime; }
	String project_root_path() const { return project_root; }
	String get_default_session_id() const { return default_session_id; }
};

} // namespace agent
