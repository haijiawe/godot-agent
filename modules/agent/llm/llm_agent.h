/**************************************************************************/
/*  llm_agent.h                                                           */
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

// Engine-side LLM loop: one streamed request at a time, tools executed on the
// main thread through AgentHost, then the result is fed back to the model.
// Non-blocking: AgentHost calls poll() once per process frame.

#include "llm/chat_presentation.h"
#include "llm/context_builder.h"
#include "llm/llm_protocol.h"
#include "llm/llm_stream.h"
#include "llm/plan_runner.h"
#include "llm/repeat_guard.h"
#include "llm/tool_search_index.h"
#include "llm/turn_journal.h"

#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

#include <mutex>

namespace agent {

class AgentHost;
class LlmResponseCache;

class LlmAgent {
public:
	enum Phase {
		PHASE_IDLE,
		PHASE_STREAMING,
		PHASE_WAITING_APPROVAL,
		PHASE_DONE,
		PHASE_FAILED,
	};

	explicit LlmAgent(AgentHost *p_host, LlmResponseCache *p_cache = nullptr);
	~LlmAgent();

	void poll();

	Dictionary configure(const Dictionary &p_options);
	Dictionary describe() const;
	Dictionary capabilities() const;
	Dictionary ask(const String &p_prompt, const String &p_session_id, bool p_allow_non_active = false, const Array &p_images = Array());
	// A subagent owns a synthetic chat id and never touches ChatStore. Its
	// tool list is restricted to capabilities ending in `.read`; role
	// resolution still goes through AgentHost so the child cannot widen the
	// parent's team policy.
	void prepare_subagent(const String &p_chat_id, bool p_write_enabled = false, const Array &p_write_tools = Array(), const Array &p_write_paths = Array(), int p_depth = 1, bool p_can_spawn = false);
	bool is_ephemeral() const { return ephemeral; }
	bool is_read_only() const { return read_only_tools; }
	bool can_spawn_children() const { return subagent_can_spawn_flag; }
	Dictionary retry(const String &p_session_id = String());
	Dictionary fork(int p_message_index, const String &p_prompt, const String &p_session_id = String(), const Array &p_images = Array());
	Dictionary retry_tool(const String &p_call_id, const Dictionary &p_args = Dictionary(), bool p_override_args = false);
	Dictionary retry_failed_tools(const String &p_session_id = String());
	// Next-step steering (dsh `steer`): the message joins the transcript after
	// the current tool round finishes, before the next model request. The agent
	// still reports "busy" to llm_ask; this queue is a separate channel.
	void steer(const String &p_prompt, const Array &p_images = Array());
	int pending_steer_count() const;
	Array pending_steer_items() const;
	Dictionary steer_remove(int p_index);
	Dictionary approve(bool p_approve, const String &p_reason = String(), bool p_remember = false, const String &p_preference = String(), const String &p_actor = String("user"));
	// G218: pause at the next safe boundary (after the current streamed step and
	// its tool round), then resume from the same transcript. A pause never
	// pretends to stop an in-flight HTTP request; it only prevents the next
	// request from starting, which is what a team lead needs.
	Dictionary pause();
	Dictionary resume();
	bool is_paused() const { return paused; }
	bool is_pause_requested() const { return pause_requested; }
	// Idle reclamation: the host may drop an idle chat's agent and rebuild it on
	// demand from ChatStore + the turn journal (see AgentHost::_evict_idle_llm_agents).
	// Usage totals are the one piece of chat state that is not persisted there,
	// so the host snapshots them before the drop and restores them after.
	Dictionary usage_snapshot() const;
	void restore_usage(const Dictionary &p_usage);
	// G159: a team-lead approval is recorded inside the agent.team call, but the
	// child write itself must run after that call releases the session's write
	// transaction. AgentHost drains this on the next process frame.
	void resume_team_write();
	Dictionary cancel();
	Dictionary state() const;
	Dictionary context_state() const;
	// G152: parent/child agents share one session budget ledger. The parent
	// absorbs a child's cumulative usage as it grows; remaining_budget() is
	// used when spawning to cap the child to what the parent has left.
	void absorb_external_usage(int p_prompt_tokens, int p_completion_tokens, double p_cost_usd);
	Dictionary remaining_budget() const;
	Array history() const;
	Array resources() const;
	// Restore every text file this chat wrote, newest write included, back to
	// the state captured immediately before the chat's first write. Files that
	// changed on disk after the write are skipped rather than clobbered.
	Dictionary revert_writes();
	Dictionary keep_writes();
	Array cards() const;
	void reset();
	void load_messages(const Array &p_messages, const Array &p_approvals = Array(), const String &p_chat_id = String());
	// ChatStore is a UI cache, not the source of truth. The host flushes the
	// projected transcript here when the chat is switched away or the editor
	// closes; the LLM loop itself only appends to the event journal.
	void persist_cache();
	String get_chat_id() const { return chat_id; }
	Array trace() const { return turn_trace.duplicate(true); }
	// B2: ranked catalog search without loading anything. Used by the external
	// bridge (`agent/tools/search`) so probes and tooling can check ranking
	// without starting a model turn.
	Dictionary preview_tool_search(const Dictionary &p_args) const { return _search_tools(p_args, false); }
	Array journal_events(int p_limit = 200, int p_offset = 0) const { return journal.events(p_limit, p_offset); }
	Dictionary journal_state() const { return journal.summary(); }
	Dictionary journal_projection() const { return journal.project_state(); }
	// Record parent provenance in the child journal without writing a snapshot
	// into the parent. Used by the host's real fork path (new chat, new log).
	void note_fork(const String &p_parent_chat, int p_message_index);

	// Goal state for this chat. The three `goal/*` rows in the journal are the
	// state, so every entry point below re-folds the log instead of trusting a
	// member: a restart resumes from the same file the driver reads.
	Dictionary goal_state() const;
	Dictionary goal_start(const String &p_text, int p_max_rounds);
	Dictionary goal_end(const String &p_reason, const String &p_note);

	bool is_busy() const { return phase == PHASE_STREAMING || phase == PHASE_WAITING_APPROVAL; }
	String phase_name() const;
	uint64_t get_revision() const { return revision; }
	// Cheap progress getters for per-frame pollers (subagents, dock). Never build
	// the full state() dictionary just to read one counter.
	int steps_used() const { return step_count; }
	int tool_calls_used() const { return tool_call_count; }
	const String &run_status() const { return status; }
	const String &error_text() const { return last_error; }

private:
	void _clear_state();
	void _reset_turn_tool_state();
	void _journal(const String &p_type, const Dictionary &p_data = Dictionary());
	// The goal driver: after a turn closes, append the next round and start it,
	// or record why the goal stopped. Returns true when a round was opened.
	bool _goal_after_turn(bool p_served_from_cache);
	void _journal_repair_notice();
	void _initialize_journal();
	void _restore_inbox_from_journal();
	void _sync_runtime_context(const Dictionary &p_ambient);
	void _append_message(const Dictionary &p_message);
	Array _persist_attachments(const Array &p_images);
	Array _snapshot_messages();
	void _journal_snapshot(const String &p_reason);
	Array _build_request_messages();
	void _start_summarizer(const Array &p_history);
	void _poll_summarizer();
	void _stop_summarizer();
	bool _summarizer_enabled() const;
	Dictionary _build_vision_message(const Array &p_images);
	Dictionary _build_user_attachment_message(const Array &p_attachments);
	bool _vision_enabled() const;
	String _route_model(bool p_vision) const;
	String _route_label() const;
	Array _fallback_chain() const;
	Dictionary _retry_decision(int p_http_status, const String &p_error, bool p_hook_retry) const;
	double _turn_cost_usd() const;
	bool _budget_exceeded() const;
	Dictionary _start_request();
	void _finish_stream();
	void _execute_tool_calls(const Array &p_calls);
	Dictionary _classify_tool_call(const Dictionary &p_call) const;
	void _run_pending_tool_calls();
	bool _claim_next_step_input();
	bool _can_run_parallel_batch();
	bool _run_parallel_tool_batch();
	void _observe_plan(const Dictionary &p_call, const Dictionary &p_result);
	Dictionary _call_tool(const Dictionary &p_call, const String &p_confirm_token);
	Dictionary _call_tool_unguarded(const Dictionary &p_call, const String &p_confirm_token);
	void _capture_write_baselines(const String &p_tool_name, const Dictionary &p_args);
	void _capture_staged_result(const String &p_tool_name, const Dictionary &p_result);
	void _capture_written_state(const String &p_tool_name, const Dictionary &p_args,
			const Dictionary &p_result);
	void _append_tool_result(const Dictionary &p_call, const Dictionary &p_result);
	void _finish_tool_round();
	bool _expire_pending_approval();
	bool _approval_expired() const;
	String _tool_preference(const String &p_tool) const;
	bool _team_allows(const String &p_tool) const;
	bool _auto_approve(const Dictionary &p_call, String &r_token);
	void _trace_begin();
	void _trace_finish(const String &p_status);
	Dictionary _cost_summary() const;
	Array _build_tools() const;
	// G293: the step budget is also a reply budget. `_finish_wrap_up` turns the
	// single text-only request made after the budget runs out into a readable
	// answer, and `_strip_pseudo_tool_markup` removes the tool-call markup a
	// model emits as plain text when no tools are offered.
	void _finish_wrap_up(const Array &p_calls);
	String _strip_pseudo_tool_markup(const String &p_text, Vector<String> &r_requested) const;
	String _stop_summary_text() const;
	// G294: one truncated turn deserves a retry with a shorter instruction, not
	// an empty assistant message. This is the nudge used between retries.
	String _truncation_nudge(bool p_empty) const;
	// G295: the turn gate. When the project ships an acceptance contract, a
	// final answer is checked before the turn is allowed to end; violations are
	// fed back in Chinese and the loop continues (bounded).
	String _acceptance_nudge(const Dictionary &p_report) const;
	String _resolve_tool_name(const String &p_function_name) const;
	static String _function_name(const String &p_tool_name);
	bool _file_exists_for_diff(const String &p_path) const;
	String _read_text_for_diff(const String &p_path, bool &r_exists) const;
	// Long-tail tool loading. Only core tools and names returned by a previous
	// tool_search are sent to the provider; the full registry stays callable
	// through the external bridge and the editor UI.
	bool _is_core_tool_name(const String &p_name) const;
	Dictionary _tool_search(const Dictionary &p_args);
	Dictionary _search_tools(const Dictionary &p_args, bool p_load) const;
	bool _absorb_tool_search_result(const Dictionary &p_result);
	// A1: resources() walks every message (JSON-parsing tool results up to 2 MB)
	// and stats written files for diffs. `_resources_signature()` is a cheap
	// O(messages) scalar fingerprint over that input, so an unchanged projection
	// is returned from `resources_cache` instead of being rebuilt on each
	// llm_state()/cards() pair.
	uint64_t _resources_signature(uint64_t &r_host_generation) const;
	// Canonical tool name for a provider function name, from a prebuilt map of
	// the session's tool list (avoids one O(tools) scan per tool call).
	String _resolve_tool_name_cached(const String &p_function_name, const HashMap<String, String> &p_map) const;

	AgentHost *host = nullptr;
	LlmResponseCache *cache = nullptr;
	LlmConfig config;
	Dictionary capability_override;
	TurnJournal journal;
	RepeatGuard repeat_guard;
	// Mutable: the const preview path shares the ranking code with `_tool_search`,
	// which may load names; only p_load=true writes here.
	mutable HashMap<String, bool> loaded_tool_names;
	// A4: `_build_tools()` emits a JSON schema for every resident tool (core +
	// loaded + planned families). Nothing in it changes between steps unless one
	// of the inputs fingerprinted by `_tools_signature()` moves, so the emitted
	// array is memoized. `loaded_tools_revision` is bumped whenever
	// `loaded_tool_names` is written (tool_search load or reset).
	String _tools_signature(const Array &p_team_roles) const;
	mutable Array tools_cache;
	mutable String tools_cache_signature;
	mutable bool tools_cache_valid = false;
	mutable uint64_t loaded_tools_revision = 0;
	int turn_sequence = 0;
	String last_runtime_context_hash;
	String last_runtime_context_text;
	String last_compaction_signature;
	// Number of message rows folded into the latest compaction. Snapshots use it
	// to keep a compacted baseline instead of resurrecting the full transcript.
	int compaction_message_offset = 0;
	Phase phase = PHASE_IDLE;
	String session_id;
	String chat_id;
	// Subagents use a synthetic chat id, skip ChatStore persistence and only
	// expose read-only tools. The normal Workbench loop leaves these false.
	bool ephemeral = false;
	bool read_only_tools = false;
	int subagent_depth = 1;
	bool subagent_can_spawn_flag = false;
	String system_prompt;
	String status;
	String last_error;
	String assistant_text;
	// Reasoning channel of the current stream (reasoning_content / thinking_delta).
	// Stored on the finished assistant message so the transcript can show "Think".
	String assistant_reasoning;
	String finish_reason;
	Array messages;
	Array approvals;
	Dictionary context_info;
	// Content captured immediately before a write tool runs. Chat presentations
	// use it to show a real before/after diff instead of a fabricated one.
	HashMap<String, Dictionary> resource_baselines;
	HashMap<String, Dictionary> resource_after;
	HashMap<String, bool> resource_reverted;
	HashMap<String, bool> resource_applied;
	Array pending_tool_calls;
	int pending_tool_index = 0;
	// A completed SSE stream may still be observed as DONE by poll() after a
	// confirmation pause. Mark the finish handled once and clear it when the
	// next request starts, so a tool-call batch cannot be appended twice.
	bool stream_done_handled = false;
	HashMap<String, int> retry_result_slots;
	Dictionary pending_approval;
	String pending_confirm_token;
	bool team_write_ready = false;
	uint64_t approval_deadline_ms = 0;
	int approval_timeout_window_ms = 0;
	int approval_expired_count = 0;
	bool pause_requested = false;
	bool paused = false;
	uint64_t paused_at_ms = 0;
	Array pending_images;
	Array pending_user_attachments;
	Array next_step_queue;
	mutable std::mutex next_step_mutex;
	// Node paths from the latest successful scene write. A screenshot requested
	// later in the same turn overlays these boxes on the image the model sees.
	Array last_visual_node_paths;
	bool user_attachments_sent = false;
	int attachments_sent = 0;
	int attachments_sent_last = 0;
	int images_sent = 0;
	int images_sent_last = 0;
	int images_sent_turn = 0;
	int images_dropped = 0;
	int images_dropped_budget = 0;
	PlanRunner plan_runner;
	LlmToolCallAccumulator accumulator;
	LlmStream stream;
	int step_count = 0;
	// G296: waiting for a child is not progress. A lead that blocks on
	// `agent.wait` until a member finishes used to spend one step per snapshot,
	// and the real team run burned 10 of its 64 tool rounds doing nothing else.
	// A round whose only outcome is "still running" is free, bounded by
	// `wait_rounds` so a child that never finishes cannot hang the turn.
	bool round_progressed = false;
	int wait_rounds = 0;
	// G293: set for the single text-only wrap-up request issued after the step
	// budget is exhausted. While it is true `_build_tools()` returns an empty
	// array (the provider then omits `tools` entirely), so the model cannot
	// start another tool round; any tool call it still emits is dropped.
	bool summary_only = false;
	// A model-generated compaction summary runs in a detached, ephemeral child
	// agent. It never touches ChatStore or the main journal; when it finishes,
	// replace_compaction() upgrades the digest for the already-folded range.
	LlmAgent *summary_agent = nullptr;
	bool summary_inflight = false;
	bool summary_started = false;
	uint64_t summary_start_at_ms = 0;
	uint64_t summary_deadline_ms = 0;
	int64_t summary_target_seq = 0;
	String summary_digest;
	bool summary_turn_used = false;
	int dropped_summary_tool_calls = 0;
	// DSH plan mode: while the chat is planning, the request carries no tools at
	// all (stronger than a deny preference, and it leaves the user's saved
	// preferences untouched). Prompt text still asks for a plan, not execution.
	bool plan_only = false;
	// Consecutive turns that died on max_tokens without a usable answer. Reset by
	// every completed tool round, because that is real progress.
	int truncation_streak = 0;
	// G295: how many times this turn has been sent back because the project's
	// acceptance contract still failed, and the last verdict for `state()`:
	// -1 = not checked / no contract, 0 = failed, 1 = passed.
	int acceptance_retries = 0;
	int acceptance_ok = -1;
	bool acceptance_unmet = false;
	// Tools the model tried to call during the text-only wrap-up. Reported in
	// the budget line so the user learns what it was about to do.
	Vector<String> summary_requested_tools;
	int retry_count = 0;
	// A retry waits until this deadline instead of restarting inside the failed
	// frame, so the transcript can show the attempt, the delay and the reason.
	bool retry_pending = false;
	uint64_t retry_at_ms = 0;
	int retry_max = 0;
	String retry_reason;
	String request_model;
	String routed_model;
	bool fallback_used = false;
	uint64_t rate_window_start_ms = 0;
	int rate_window_count = 0;
	String active_cache_key;
	bool request_has_tool_result = false;
	bool cache_hit_pending = false;
	bool cache_hit_last = false;
	int cache_saved_prompt_tokens = 0;
	int cache_saved_completion_tokens = 0;
	uint64_t revision = 0;
	int prompt_tokens = 0;
	int completion_tokens = 0;
	// A7: payload breakdown (ASCII chars, non-ASCII chars, fixed overhead) of the
	// in-flight request, and whether its provider prompt_tokens has already been
	// folded into the calibration. One report per request: a retried request
	// rebuilds and re-arms both.
	int request_ascii_chars = 0;
	int request_non_ascii_chars = 0;
	int request_overhead_tokens = 0;
	bool prompt_usage_pending = false;
	// G77: completed turns are folded here when a new ask() starts. The
	// current turn stays in prompt_tokens/completion_tokens and turn_trace.
	int session_prompt_tokens = 0;
	int session_completion_tokens = 0;
	double session_cost_usd = 0.0;
	// G152: usage absorbed from child agents, included in the session totals
	// above. Kept separately so the Workbench can explain where the spend came
	// from instead of reporting it as the parent's own requests.
	int subagent_prompt_tokens = 0;
	int subagent_completion_tokens = 0;
	double subagent_cost_usd = 0.0;
	int tool_call_count = 0;
	// A turn that only reads is a failed turn for edit tasks. These counters are
	// deterministic: they drive a system reminder after repeated reads and the
	// "read-only, not written" summary in the dock. They never fabricate a tool
	// call or a write.
	int read_tool_calls = 0;
	int write_tool_calls = 0;
	int write_ok_calls = 0;
	int read_only_streak = 0;
	HashMap<String, int> read_target_counts;
	// G296: how many shell calls in a row only read files. exec.run answers those
	// with a step and an approval each, and workspace.read/list already do it.
	int shell_read_streak = 0;
	String last_tool_name;
	String last_tool_target;
	bool last_tool_ok = false;
	int tool_schema_count = 0;
	// Last few tool calls in this turn, exposed to the inline subagent panel.
	// Each entry: {name, ok, code, message, ms}.
	Array recent_tool_calls;
	Array turn_trace;
	uint64_t request_started_ms = 0;

	// B2: cached search index over the session tool list, rebuilt when the
	// tool-surface signature changes. Mutable so the const preview path shares
	// the same cache as the model-driven `_tool_search`.
	mutable ToolSearchIndex tool_search_index;
	mutable uint64_t tool_search_index_signature = 0;
	mutable bool tool_search_index_built = false;

	// A1: projection cache for resources() (main thread only).
	mutable Array resources_cache;
	mutable uint64_t resources_cache_signature = 0;
	mutable uint64_t resources_cache_host_generation = 0;
	mutable bool resources_cache_valid = false;
};

} // namespace agent
