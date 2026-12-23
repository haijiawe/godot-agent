/**************************************************************************/
/*  external_server.h                                                     */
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

#include "core/crypto/crypto.h"
#include "core/io/tcp_server.h"
#include "core/os/thread.h"
#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/templates/vector.h"
#include "core/variant/dictionary.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace agent {

class AgentHost;

// Localhost-only NDJSON JSON-RPC bridge. Socket I/O and JSON parsing run on a
// dedicated IO thread; parsed requests are queued to the main thread, which is
// the only thread allowed to touch scene/resource/editor state. Responses are
// serialized on the main thread and written back by the IO thread.
class ExternalServer {
public:
	// Wire contract of the NDJSON JSON-RPC bridge (B4). Bumped only when a
	// response shape changes incompatibly; reported by `ping` and `initialize`
	// so clients can negotiate before calling anything else.
	static constexpr int PROTOCOL_VERSION = 1;
	// Identifies the payload shape returned by `agent/ui_state` and `agent/snapshot`.
	static constexpr const char *STATE_SCHEMA = "agent-state/1";

	explicit ExternalServer(AgentHost *p_host);
	~ExternalServer();

	bool start(int p_port, const String &p_token, const String &p_tls_cert = String(), const String &p_tls_key = String(), const String &p_tls_client_ca = String(), const String &p_quota_file = String(), int p_quota_limit = 600, int p_quota_window_seconds = 60, const String &p_bind_address = "127.0.0.1", const Dictionary &p_clients = Dictionary());
	void stop();
	// p_readonly is used while the main thread sits inside a blocking tool call
	// (exec.run waiting on a child process). It answers only the liveness probes a
	// client uses to tell "busy" from "dead", then returns to the wait loop.
	void poll(bool p_readonly = false);
	bool is_listening() const { return listening_flag.load(); }
	// F5: true when a token (legacy or client table) is required. False means any
	// local process can drive the bridge; the dock shows a permanent badge.
	bool requires_auth() const { return _requires_auth(); }
	// Re-reads the configured cert/key/client-CA files and swaps the options
	// used by new accepts. Existing TLS connections keep their handshake.
	bool reload_tls();
	// Replaces the configured client token table. Existing connections whose
	// token is no longer present are deauthorized immediately. Main thread only.
	Dictionary reload_clients(const Dictionary &p_clients);
	Dictionary stats() const;

private:
	struct QueuedRequest {
		Dictionary request;
		uint64_t connection_id = 0;
		uint64_t enqueued_us = 0;
		bool internal = false;
	};

	struct QueuedResponse {
		String text;
		uint64_t connection_id = 0;
	};

	struct Client {
		Ref<StreamPeerTCP> tcp;
		Ref<StreamPeer> peer;
		bool tls = false;
		Vector<uint8_t> incoming;
		Vector<uint8_t> outgoing;
		// Responses held back while this client is not reading. They stay in
		// order and are moved to outgoing as the socket drains, so one stalled
		// client cannot grow its buffer or hold up other clients.
		Vector<String> deferred;
		int64_t deferred_bytes = 0;
		int outgoing_offset = 0;
		uint64_t id = 0;
		uint64_t connected_us = 0;
		uint64_t request_window_us = 0;
		int request_window_count = 0;
	};

	struct ConnectionState {
		bool subscribed = false;
		HashSet<String> subscription_events;
		uint64_t event_cursor = 0;
		uint64_t log_cursor = 0;
		String session_id;
	};

	// Per-client policy. The token is only used while parsing/publishing the
	// configured table; connection_policies keeps a copy without exposing it.
	struct ClientPolicy {
		String token;
		bool all_tools = true;
		Vector<String> allow_tools;
		int quota_limit = 0; // 0 = use the server-level quota_limit.
		int64_t expires_at = 0; // Unix seconds; 0 = never expires.
	};

	struct QuotaBucket {
		uint64_t window_start_us = 0;
		int count = 0;
	};

	static void _thread_entry(void *p_user);
	void _io_main();
	bool _configure_tls(const String &p_cert, const String &p_key, const String &p_client_ca, Ref<TLSOptions> &r_options);
	Ref<TLSOptions> _current_tls_options() const;
	bool _load_quota();
	bool _read_quota_file(const String &p_path, HashMap<String, QuotaBucket> &r_buckets) const;
	void _save_quota();
	static bool _parse_client_policy(const Variant &p_raw, ClientPolicy &r_policy, String &r_error);
	bool _consume_persistent_quota(uint64_t p_now_us, uint64_t p_connection_id, int p_limit);
	String _quota_key_for_connection(uint64_t p_connection_id) const;
	void _handle(const Dictionary &p_request);
	void _handle_initialize(const Variant &p_id, const Dictionary &p_params);
	void _handle_tools_list(const Variant &p_id);
	void _handle_tools_call(const Variant &p_id, const Dictionary &p_params);
	void _handle_tools_batch(const Variant &p_id, const Dictionary &p_params);
	Dictionary _call_tool_mcp(const String &p_name, const Dictionary &p_params);
	bool _try_fast_tools_list(const Dictionary &p_request, uint64_t p_connection_id);
	bool _try_fast_agent_snapshot(const Dictionary &p_request, uint64_t p_connection_id);
	bool _try_fast_workspace_read(const Dictionary &p_request, uint64_t p_connection_id);
	bool _has_external_request_locked() const;
	void _enqueue_read_bookkeeping(const String &p_call_id, const String &p_session_id, const Dictionary &p_args, const Dictionary &p_result, int64_t p_dispatch_us, int64_t p_elapsed_us, uint64_t p_started_ms);
	void _publish_tools_snapshot(const String &p_json, uint64_t p_generation);
	void _publish_snapshot_result(const String &p_json, const String &p_dedup_json);
	void _invalidate_snapshot_result();
	void _handle_agent_subscribe(const Variant &p_id, const Dictionary &p_params);
	void _handle_agent_unsubscribe(const Variant &p_id);
	void _push_events();
	void _push_events_for(uint64_t p_connection_id);
	void _send(const Dictionary &p_message);
	void _send_notification(const String &p_method, const Dictionary &p_params);
	void _send_notification_to(uint64_t p_connection_id, const String &p_method, const Dictionary &p_params);
	void _send_result(const Variant &p_id, const Dictionary &p_result);
	void _send_error(const Variant &p_id, int p_code, const String &p_message);
	void _push_response(const String &p_text, uint64_t p_connection_id);
	void _push_fast_result(const Dictionary &p_request, const std::string &p_body, uint64_t p_connection_id);
	bool _authorize_connection(uint64_t p_connection_id, const String &p_client_id = String(), const String &p_token = String());
	void _deauthorize_connection(uint64_t p_connection_id);
	bool _is_authorized(uint64_t p_connection_id) const;
	bool _connection_allows_tool(uint64_t p_connection_id, const String &p_tool) const;
	int _connection_quota_limit(uint64_t p_connection_id) const;
	bool _requires_auth() const { return auth_required.load(std::memory_order_acquire); }
	String _connection_session(uint64_t p_connection_id) const;
	String _ensure_connection_session(uint64_t p_connection_id);

	AgentHost *host = nullptr;
	String token;
	String bind_address = "127.0.0.1";
	bool remote_bind = false;
	int port = 0;
	Ref<TCPServer> server;
	mutable std::mutex tls_mutex;
	Ref<TLSOptions> tls_options;
	String tls_cert_path;
	String tls_key_path;
	String tls_client_ca_path;
	String quota_file;
	int quota_limit = 600;
	int quota_window_seconds = 60;
	mutable std::mutex quota_mutex;
	HashMap<String, QuotaBucket> quota_buckets;
	bool quota_dirty = false;
	bool quota_recovered = false;
	uint64_t quota_last_save_us = 0;

	// Main-thread cache for the MCP tools/list result. The tool dictionaries are
	// immutable until a session/tier change bumps AgentHost's generation.
	Dictionary cached_tools_result;
	String cached_tools_result_json;
	uint64_t cached_tools_generation = 0;

	// Publishes the same immutable tools/list result to the IO thread. The IO
	// thread may only answer tools/list while authorized, with no main-thread
	// request queued or in flight, and while the snapshot generation still
	// matches AgentHost's. Everything else stays on the main-thread queue.
	std::mutex tools_snapshot_mutex;
	std::string tools_snapshot_json;
	std::atomic<uint64_t> tools_snapshot_generation{ 0 };
	std::atomic<bool> tools_snapshot_ready{ false };
	std::atomic<bool> workspace_read_fast_ready{ false };
	std::atomic<int> main_inflight{ 0 };

	// Authorization and subscription state are per connection. The IO thread
	// checks the authorized id set for fast paths; everything else stays on the
	// main thread.
	mutable std::mutex auth_mutex;
	std::unordered_set<uint64_t> authorized_connections;
	HashMap<uint64_t, String> connection_clients;
	HashMap<uint64_t, String> connection_tokens;

	// Main-thread only. id -> token and token -> id. Empty means legacy single
	// token mode, or anonymous localhost when token is also empty.
	HashMap<String, String> client_tokens;
	HashMap<String, String> client_ids_by_token;
	HashMap<String, ClientPolicy> client_policies;
	// Auth-mutex guarded copy for each authorized connection. Token is blanked
	// here so per-request checks never carry credentials around.
	HashMap<uint64_t, ClientPolicy> connection_policies;
	std::atomic<bool> auth_required{ false };

	// Serialized agent/snapshot result. Any main-thread request that may change
	// host state invalidates it, so a fast-path response is never older than the
	// last completed request. Repeated snapshots with no intervening work can
	// bypass the frame scheduler entirely.
	std::mutex snapshot_result_mutex;
	std::string snapshot_result_json;
	std::string snapshot_dedup_result_json;
	std::atomic<bool> snapshot_result_ready{ false };
	std::atomic<bool> snapshot_dedup_result_ready{ false };
	std::atomic<uint64_t> snapshot_result_generation{ 0 };

	Thread io_thread;
	mutable std::mutex queue_mutex;
	std::condition_variable response_cv;
	std::condition_variable state_cv;
	std::deque<QueuedRequest> requests;
	std::deque<QueuedResponse> responses;

	bool stop_requested = false;
	bool listening = false;
	bool thread_failed = false;

	// Main-thread only. Each client has an independent subscription cursor; a
	// reconnect gets a new connection id and starts clean.
	uint64_t current_connection_id = 0;
	HashMap<uint64_t, ConnectionState> connection_state;

	std::atomic<bool> listening_flag{ false };
	std::atomic<uint64_t> active_connection{ 0 };
	std::atomic<uint64_t> active_connection_count{ 0 };
	std::atomic<uint64_t> stat_peak_connections{ 0 };

	std::atomic<uint64_t> stat_requests{ 0 };
	std::atomic<uint64_t> stat_parse_errors{ 0 };
	std::atomic<uint64_t> stat_responses{ 0 };
	std::atomic<uint64_t> stat_bytes_in{ 0 };
	std::atomic<uint64_t> stat_bytes_out{ 0 };
	std::atomic<uint64_t> stat_parse_us{ 0 };
	std::atomic<uint64_t> stat_parse_max_us{ 0 };
	std::atomic<uint64_t> stat_queue_wait_us{ 0 };
	std::atomic<uint64_t> stat_queue_wait_max_us{ 0 };
	std::atomic<uint64_t> stat_dispatch_us{ 0 };
	std::atomic<uint64_t> stat_dispatch_max_us{ 0 };
	std::atomic<uint64_t> stat_serialize_us{ 0 };
	std::atomic<uint64_t> stat_serialize_max_us{ 0 };
	std::atomic<uint64_t> stat_write_us{ 0 };
	std::atomic<uint64_t> stat_write_max_us{ 0 };
	std::atomic<uint64_t> stat_write_busy{ 0 };
	std::atomic<uint64_t> stat_pending_output{ 0 };
	std::atomic<uint64_t> stat_deferred_output{ 0 };
	std::atomic<uint64_t> stat_input_backpressure{ 0 };
	std::atomic<uint64_t> stat_rejected_connections{ 0 };
	std::atomic<uint64_t> stat_rate_limited_requests{ 0 };
	std::atomic<uint64_t> stat_persisted_rate_limited{ 0 };
	std::atomic<uint64_t> stat_slow_client_disconnects{ 0 };
};

} // namespace agent
