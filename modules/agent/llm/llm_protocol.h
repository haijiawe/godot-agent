#pragma once

// LLM protocol helpers: pure functions that turn the engine-side conversation
// into OpenAI chat/completions requests and assemble streamed tool-call deltas.
// No network, no AgentHost, no EditorSettings here.

#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

namespace agent {

struct LlmConfig {
	String endpoint;
	String api_key;
	String model;
	String fallback_model;
	// Provider metadata is persisted so the settings dialog can show the same
	// catalog entry after a restart, and so the request builder knows whether
	// this endpoint speaks OpenAI chat/completions or Anthropic Messages.
	String provider = "custom";
	String api_style = "openai";
	// UI-facing thinking budget: auto keeps the provider default; low/medium/
	// high map to reasoning_effort for OpenAI-compatible APIs and to an
	// extended-thinking budget for Anthropic Messages.
	String reasoning_effort = "auto";
	String api_key_env;
	String retry_policy = "default";
	bool api_key_required = true;
	// G77: optional per-purpose model names. Keys: plan, execute, vision.
	// Missing or empty entries fall back to model. The table is intentionally
	// data, not UI: model names do not belong in the editor binary.
	Dictionary model_routes;
	// G77: ordered fallback chain. The legacy fallback_model is appended by
	// LlmAgent when present, so old projects keep working.
	Vector<String> fallback_models;
	// A real game build is not a one-shot edit. The G291 breakout run needed 71
	// tool calls to reach "playable": settings, writes, a run, object probes,
	// commands, playtests. 12 steps ended most turns before the first playtest.
	int max_steps = 64;
	int max_tokens = 4096;
	int context_tokens = 12000;
	// Read-only tools that explicitly declare parallel_safe may run as one
	// WorkerThreadPool batch. 1 keeps the legacy serial execution.
	int max_parallel_tool_calls = 4;
	int max_requests_per_minute = 0;
	double timeout_sec = 120.0;
	String vision_mode = "auto";
	int max_images_per_step = 4;
	int max_images_per_turn = 0;
	// G145: opt-in exact-request cache for completed answers without tool calls
	// or vision images. ttl_sec == 0 means entries never expire.
	bool cache_enabled = false;
	int cache_ttl_sec = 300;
	int cache_max_entries = 32;
	bool auto_continue = true;
	bool plan_auto = true;
	// G293: the step budget is also a writing budget. `wind_down_steps` starts
	// telling the model "stop exploring, write the answer" that many steps
	// before max_steps, and `summary_turn` spends one extra text-only request
	// (tools omitted) so a real session never ends mid-debug with no reply.
	int wind_down_steps = 2;
	bool summary_turn = true;
	// Use a detached model request to upgrade the deterministic compaction
	// digest. It runs only after the main turn is idle, and can be disabled for
	// offline or cost-sensitive setups.
	bool model_summarizer = true;
	// G294: hitting max_tokens is not an answer. A reasoning model can spend the
	// whole output budget on hidden thinking and return neither text nor calls;
	// the loop retries that turn with an explicit "stop thinking, call a tool"
	// nudge at most this many times in a row before giving up with a notice.
	int max_truncation_retries = 2;
	// G295: a project may ship a machine-checkable contract at
	// res://.agent/acceptance.json. When the model tries to end its turn, the
	// static checks run; violations are sent back as a user message and the loop
	// continues, at most this many times, before the turn is allowed to finish
	// with an explicit "contract unmet" status.
	bool acceptance_gate = true;
	int max_acceptance_retries = 2;
	int max_repair_rounds = 3;
	double input_usd_per_mtok = 0.0;
	double output_usd_per_mtok = 0.0;
	// G77: budgets are checked before each outgoing model request. A limit of
	// zero disables that dimension. Reaching a limit stops the next request;
	// it never discards an answer that has already been received.
	double max_turn_cost_usd = 0.0;
	double max_session_cost_usd = 0.0;
	int max_turn_tokens = 0;
	int max_session_tokens = 0;
	// G147: how long a write/danger approval may stay pending before the
	// agent rejects it automatically. Zero keeps the tool's own expiry hint.
	int approval_timeout_ms = 60000;

	bool is_configured() const { return !endpoint.is_empty() && !model.is_empty() && (!api_key_required || !api_key.is_empty()); }
	Dictionary describe() const;
};

class LlmToolCallAccumulator {
public:
	void clear();
	void ingest(const Vector<Dictionary> &p_deltas);
	Array finish() const;
	bool is_empty() const { return pending.is_empty(); }

private:
	struct Pending {
		String id;
		String name;
		String arguments;
	};
	Vector<Pending> pending;
};

String build_chat_request(const LlmConfig &p_config, const Array &p_messages, const Array &p_tools);

// Pull one image out of a successful tool result without changing the result.
// Recognizes data.base64 + mime/path hints and material previews
// (data.preview.base64 + data.preview_mime). Returns ok=false when the result
// carries no image or the payload is too large for a vision request.
Dictionary extract_tool_image(const Dictionary &p_tool_result);

// Compact, bounded text for a role=tool message. Never includes image base64:
// a screenshot payload would eat the whole context window. The base64 is
// replaced by a short note; the image itself travels in a separate user message.
String tool_result_text(const Dictionary &p_tool_result, int p_max_chars = 6000);

} // namespace agent
