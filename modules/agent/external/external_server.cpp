/**************************************************************************/
/*  external_server.cpp                                                   */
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

#include "external/external_server.h"

#include "agent_host.h"
#include "logs/agent_log.h"
#include "workspace/workspace_read.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/ip_address.h"
#include "core/io/json.h"
#include "core/io/stream_peer_tcp.h"
#include "core/io/stream_peer_tls.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/tool.h"
#include "core/variant/array.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

namespace agent {

namespace {

constexpr int kMaxInboundBytes = 4 * 1024 * 1024;
constexpr int kMaxQueuedRequests = 1024;
constexpr int kMaxPendingOutputBytes = 8 * 1024 * 1024;
// Responses held back for a client that is not reading are bounded separately:
// the soft cap above throttles a client, this hard cap only ends a connection
// that keeps pipelining work while never reading any of the answers.
constexpr int kMaxDeferredOutputBytes = 64 * 1024 * 1024;
constexpr int kOutputCompactThreshold = 64 * 1024;
constexpr int kMaxFastPathResponses = 32;

uint64_t _now_us() {
	return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now().time_since_epoch())
					.count());
}

int64_t _now_unix_seconds() {
	const Time *time = Time::get_singleton();
	return time == nullptr ? 0 : int64_t(time->get_unix_time_from_system());
}

void _append_utf8(Vector<uint8_t> &r_buffer, const String &p_text) {
	const CharString utf8 = p_text.utf8();
	const int old_size = r_buffer.size();
	r_buffer.resize(old_size + utf8.length());
	if (utf8.length() > 0) {
		memcpy(r_buffer.ptrw() + old_size, utf8.get_data(), size_t(utf8.length()));
	}
}

struct RejectedPeer {
	Ref<StreamPeerTCP> peer;
	uint64_t deadline_us = 0;
};

void _record(std::atomic<uint64_t> &r_total, std::atomic<uint64_t> &r_max, uint64_t p_value) {
	r_total.fetch_add(p_value, std::memory_order_relaxed);
	uint64_t old = r_max.load(std::memory_order_relaxed);
	while (p_value > old &&
			!r_max.compare_exchange_weak(old, p_value, std::memory_order_relaxed)) {
	}
}

Dictionary _mcp_tool_result(const Dictionary &p_result) {
	Dictionary content;
	content["type"] = "text";
	content["text"] = JSON::stringify(p_result);
	Array blocks;
	blocks.push_back(content);
	Dictionary result;
	result["content"] = blocks;
	result["structuredContent"] = p_result;
	result["isError"] = !bool(p_result.get("ok", false));
	return result;
}

String _error_text(const Variant &p_id, int p_code, const String &p_message) {
	Dictionary error;
	error["code"] = p_code;
	error["message"] = p_message;
	Dictionary response;
	response["jsonrpc"] = "2.0";
	response["id"] = p_id;
	response["error"] = error;
	return JSON::stringify(response) + "\n";
}

} // namespace

ExternalServer::ExternalServer(AgentHost *p_host) :
		host(p_host) {
}

ExternalServer::~ExternalServer() {
	stop();
}

bool ExternalServer::_read_quota_file(const String &p_path, HashMap<String, QuotaBucket> &r_buckets) const {
	r_buckets.clear();
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::READ);
	if (file.is_null()) {
		print_line("AGENT_EXTERNAL_QUOTA_LOAD_ERROR cannot open " + p_path);
		return false;
	}
	const Variant parsed = JSON::parse_string(file->get_as_text());
	if (parsed.get_type() != Variant::DICTIONARY) {
		print_line("AGENT_EXTERNAL_QUOTA_LOAD_ERROR invalid JSON " + p_path);
		return false;
	}
	const Dictionary root = parsed;
	const Variant version = root.get("version", Variant());
	const bool version_numeric = version.get_type() == Variant::INT || version.get_type() == Variant::FLOAT;
	if (!version_numeric || double(version) != 1.0) {
		print_line("AGENT_EXTERNAL_QUOTA_LOAD_ERROR unsupported version " + p_path);
		return false;
	}
	const Variant buckets_value = root.get("buckets", Variant());
	if (buckets_value.get_type() != Variant::DICTIONARY) {
		print_line("AGENT_EXTERNAL_QUOTA_LOAD_ERROR buckets is not an object " + p_path);
		return false;
	}
	const Dictionary buckets = buckets_value;
	const Array keys = buckets.keys();
	for (int i = 0; i < keys.size(); i++) {
		const String key = keys[i];
		const Variant entry_value = buckets.get(key, Variant());
		if (entry_value.get_type() != Variant::DICTIONARY) {
			print_line("AGENT_EXTERNAL_QUOTA_LOAD_ERROR bucket entry is not an object " + p_path);
			return false;
		}
		const Dictionary entry = entry_value;
		const Variant window_value = entry.get("window_start_us", Variant());
		const Variant count_value = entry.get("count", Variant());
		const bool window_numeric = window_value.get_type() == Variant::INT || window_value.get_type() == Variant::FLOAT;
		const bool count_numeric = count_value.get_type() == Variant::INT || count_value.get_type() == Variant::FLOAT;
		if (!window_numeric || !count_numeric) {
			print_line("AGENT_EXTERNAL_QUOTA_LOAD_ERROR bucket fields are not numeric " + p_path);
			return false;
		}
		const double window = double(window_value);
		const double count = double(count_value);
		if (!std::isfinite(window) || !std::isfinite(count) || window < 0 || count < 0 ||
				window >= 18446744073709551616.0 || count > 2147483647.0 || std::floor(count) != count) {
			print_line("AGENT_EXTERNAL_QUOTA_LOAD_ERROR bucket fields out of range " + p_path);
			return false;
		}
		QuotaBucket bucket;
		bucket.window_start_us = uint64_t(window);
		bucket.count = int(count);
		if (bucket.count > 0) {
			r_buckets.insert(key, bucket);
		}
	}
	return true;
}

bool ExternalServer::_load_quota() {
	std::lock_guard<std::mutex> lock(quota_mutex);
	quota_buckets.clear();
	quota_recovered = false;
	if (quota_file.is_empty()) {
		return true;
	}
	const String tmp_file = quota_file + ".tmp";
	const bool main_exists = FileAccess::exists(quota_file);
	const bool tmp_exists = FileAccess::exists(tmp_file);
	if (!main_exists && !tmp_exists) {
		return true;
	}

	HashMap<String, QuotaBucket> main_buckets;
	HashMap<String, QuotaBucket> tmp_buckets;
	const bool main_ok = main_exists && _read_quota_file(quota_file, main_buckets);
	if (main_exists && !main_ok) {
		// A corrupt ledger is a security boundary, not a fresh start.
		print_line("AGENT_EXTERNAL_QUOTA_LOAD_ERROR corrupt ledger; refusing to start " + quota_file);
		return false;
	}
	const bool tmp_ok = tmp_exists && _read_quota_file(tmp_file, tmp_buckets);

	if (!main_exists) {
		if (!tmp_ok) {
			print_line("AGENT_EXTERNAL_QUOTA_LOAD_ERROR no usable ledger at " + quota_file);
			return false;
		}
		quota_buckets = tmp_buckets;
		quota_recovered = true;
		print_line("AGENT_EXTERNAL_QUOTA_RECOVERED from " + tmp_file);
		DirAccess::rename_absolute(tmp_file, quota_file);
		return true;
	}

	if (main_ok && tmp_ok && FileAccess::get_modified_time(tmp_file) > FileAccess::get_modified_time(quota_file)) {
		// Save writes .tmp and then renames; a crash in between leaves the
		// newer ledger in .tmp. Prefer it and repair the main path.
		quota_buckets = tmp_buckets;
		quota_recovered = true;
		print_line("AGENT_EXTERNAL_QUOTA_RECOVERED newer ledger from " + tmp_file);
		DirAccess::rename_absolute(tmp_file, quota_file);
		return true;
	}

	quota_buckets = main_buckets;
	return true;
}

void ExternalServer::_save_quota() {
	std::lock_guard<std::mutex> lock(quota_mutex);
	if (quota_file.is_empty()) {
		return;
	}
	Dictionary buckets;
	for (const KeyValue<String, QuotaBucket> &E : quota_buckets) {
		const QuotaBucket &bucket = E.value;
		Dictionary entry;
		entry["window_start_us"] = int64_t(bucket.window_start_us);
		entry["count"] = bucket.count;
		buckets[E.key] = entry;
	}
	Dictionary root;
	root["version"] = 1;
	root["limit"] = quota_limit;
	root["window_seconds"] = quota_window_seconds;
	root["buckets"] = buckets;
	const String tmp_file = quota_file + ".tmp";
	Ref<FileAccess> file = FileAccess::open(tmp_file, FileAccess::WRITE);
	if (file.is_null()) {
		print_line("AGENT_EXTERNAL_QUOTA_SAVE_ERROR cannot open " + tmp_file);
		return;
	}
	file->store_string(JSON::stringify(root, "", false, true));
	file->flush();
	file->close();
	file = Ref<FileAccess>();
	const Error rename_error = DirAccess::rename_absolute(tmp_file, quota_file);
	if (rename_error != OK) {
		print_line("AGENT_EXTERNAL_QUOTA_SAVE_ERROR cannot replace " + quota_file + " error=" + itos(int(rename_error)));
		return;
	}
	quota_dirty = false;
	quota_last_save_us = _now_us();
}

String ExternalServer::_quota_key_for_connection(uint64_t p_connection_id) const {
	String client_id;
	String connection_token;
	{
		std::lock_guard<std::mutex> lock(auth_mutex);
		const String *found_client = connection_clients.getptr(p_connection_id);
		if (found_client != nullptr) {
			client_id = *found_client;
		}
		const String *found_token = connection_tokens.getptr(p_connection_id);
		if (found_token != nullptr) {
			connection_token = *found_token;
		}
	}
	// Client identity survives token rotation and reconnect, so quota follows
	// the client instead of a single shared bucket.
	if (!client_id.is_empty()) {
		return String("client:" + client_id).sha256_text();
	}
	if (!connection_token.is_empty()) {
		return connection_token.sha256_text();
	}
	return "anonymous";
}

bool ExternalServer::_parse_client_policy(const Variant &p_raw, ClientPolicy &r_policy, String &r_error) {
	if (p_raw.get_type() != Variant::DICTIONARY) {
		r_policy.token = String(p_raw);
		return true;
	}
	const Dictionary entry = p_raw;
	r_policy.token = String(entry.get("token", ""));
	if (entry.has("allow_tools")) {
		if (entry["allow_tools"].get_type() != Variant::ARRAY) {
			r_error = "client allow_tools must be an array";
			return false;
		}
		r_policy.all_tools = false;
		const Array allowed = entry["allow_tools"];
		for (int a = 0; a < allowed.size(); a++) {
			if (allowed[a].get_type() != Variant::STRING) {
				r_error = "client allow_tools entries must be strings";
				return false;
			}
			const String pattern = String(allowed[a]).strip_edges();
			if (pattern.is_empty()) {
				r_error = "client allow_tools entries must be non-empty";
				return false;
			}
			r_policy.allow_tools.push_back(pattern);
		}
	}
	if (entry.has("quota_limit")) {
		const Variant quota = entry["quota_limit"];
		if (quota.get_type() != Variant::INT && quota.get_type() != Variant::FLOAT) {
			r_error = "client quota_limit must be a number";
			return false;
		}
		r_policy.quota_limit = int(quota);
		if (r_policy.quota_limit < 0 || r_policy.quota_limit > 1000000) {
			r_error = "client quota_limit is out of range";
			return false;
		}
	}
	if (entry.has("expires_at")) {
		const Variant expires = entry["expires_at"];
		if (expires.get_type() != Variant::INT && expires.get_type() != Variant::FLOAT) {
			r_error = "client expires_at must be a Unix timestamp";
			return false;
		}
		r_policy.expires_at = int64_t(expires);
		if (r_policy.expires_at < 0) {
			r_error = "client expires_at must not be negative";
			return false;
		}
	}
	return true;
}

bool ExternalServer::_consume_persistent_quota(uint64_t p_now_us, uint64_t p_connection_id, int p_limit) {
	if (quota_file.is_empty()) {
		return true;
	}
	const int limit = p_limit > 0 ? p_limit : quota_limit;
	const String key = _quota_key_for_connection(p_connection_id);
	std::lock_guard<std::mutex> lock(quota_mutex);
	QuotaBucket *bucket = quota_buckets.getptr(key);
	if (bucket == nullptr) {
		quota_buckets.insert(key, QuotaBucket());
		bucket = quota_buckets.getptr(key);
	}
	if (bucket == nullptr) {
		return true;
	}
	const uint64_t window_us = uint64_t(quota_window_seconds) * 1000ULL * 1000ULL;
	if (bucket->window_start_us == 0 || p_now_us - bucket->window_start_us >= window_us) {
		bucket->window_start_us = p_now_us;
		bucket->count = 0;
	}
	bucket->count++;
	quota_dirty = true;
	return bucket->count <= limit;
}

bool ExternalServer::_configure_tls(const String &p_cert, const String &p_key, const String &p_client_ca, Ref<TLSOptions> &r_options) {
	r_options = Ref<TLSOptions>();
	if (p_cert.is_empty() && p_key.is_empty() && p_client_ca.is_empty()) {
		return true;
	}
	if (p_cert.is_empty() || p_key.is_empty()) {
		print_line("AGENT_EXTERNAL_TLS_CONFIG_ERROR cert and key must both be set");
		return false;
	}
	if (!StreamPeerTLS::is_available()) {
		print_line("AGENT_EXTERNAL_TLS_CONFIG_ERROR TLS is not available in this build");
		return false;
	}
	Ref<CryptoKey> key = Ref<CryptoKey>(CryptoKey::create());
	Ref<X509Certificate> cert = Ref<X509Certificate>(X509Certificate::create());
	if (key.is_null() || cert.is_null() || key->load(p_key) != OK || cert->load(p_cert) != OK) {
		print_line("AGENT_EXTERNAL_TLS_CONFIG_ERROR cannot load certificate or private key");
		return false;
	}
	Ref<X509Certificate> client_ca;
	if (!p_client_ca.is_empty()) {
		client_ca = Ref<X509Certificate>(X509Certificate::create());
		if (client_ca.is_null() || client_ca->load(p_client_ca) != OK) {
			print_line("AGENT_EXTERNAL_TLS_CONFIG_ERROR cannot load client CA certificate");
			return false;
		}
	}
	if (client_ca.is_valid()) {
		r_options = TLSOptions::server_mtls(key, cert, client_ca);
	} else {
		r_options = TLSOptions::server(key, cert);
	}
	if (r_options.is_null()) {
		print_line("AGENT_EXTERNAL_TLS_CONFIG_ERROR cannot create server TLS options");
		return false;
	}
	return true;
}

Ref<TLSOptions> ExternalServer::_current_tls_options() const {
	std::lock_guard<std::mutex> lock(tls_mutex);
	return tls_options;
}

bool ExternalServer::reload_tls() {
	if (tls_cert_path.is_empty() || tls_key_path.is_empty()) {
		print_line("AGENT_EXTERNAL_TLS_RELOAD_ERROR TLS is not configured");
		return false;
	}
	Ref<TLSOptions> options;
	if (!_configure_tls(tls_cert_path, tls_key_path, tls_client_ca_path, options)) {
		print_line("AGENT_EXTERNAL_TLS_RELOAD_ERROR reload failed; keeping the previous certificate");
		return false;
	}
	{
		std::lock_guard<std::mutex> lock(tls_mutex);
		tls_options = options;
	}
	print_line("AGENT_EXTERNAL_TLS_RELOADED mtls=" + String(tls_client_ca_path.is_empty() ? "0" : "1"));
	return true;
}

bool ExternalServer::start(int p_port, const String &p_token, const String &p_tls_cert, const String &p_tls_key, const String &p_tls_client_ca, const String &p_quota_file, int p_quota_limit, int p_quota_window_seconds, const String &p_bind_address, const Dictionary &p_clients) {
	if (io_thread.is_started() || p_port <= 0 || p_port > 65535) {
		return false;
	}
	if (!p_clients.is_empty() && !p_token.is_empty()) {
		print_line("AGENT_EXTERNAL_AUTH_ERROR client token table and legacy single token are mutually exclusive");
		return false;
	}
	const IPAddress bind_ip(p_bind_address);
	if (p_bind_address.is_empty() || !bind_ip.is_valid()) {
		print_line("AGENT_EXTERNAL_AUTH_ERROR invalid bind address");
		return false;
	}
	const bool loopback_bind = bind_ip == IPAddress("127.0.0.1") || bind_ip == IPAddress("::1");
	HashMap<String, String> new_client_tokens;
	HashMap<String, String> new_client_ids;
	HashMap<String, ClientPolicy> new_client_policies;
	if (!p_clients.is_empty()) {
		const Array ids = p_clients.keys();
		HashSet<String> seen_ids;
		HashSet<String> seen_tokens;
		for (int i = 0; i < ids.size(); i++) {
			const String client_id = String(ids[i]).strip_edges();
			ClientPolicy policy;
			String policy_error;
			if (!_parse_client_policy(p_clients[ids[i]], policy, policy_error)) {
				print_line("AGENT_EXTERNAL_AUTH_ERROR " + policy_error);
				return false;
			}
			if (client_id.is_empty() || policy.token.is_empty()) {
				print_line("AGENT_EXTERNAL_AUTH_ERROR client id and token must be non-empty");
				return false;
			}
			if (seen_ids.has(client_id)) {
				print_line("AGENT_EXTERNAL_AUTH_ERROR duplicate client id");
				return false;
			}
			seen_ids.insert(client_id);
			if (seen_tokens.has(policy.token)) {
				print_line("AGENT_EXTERNAL_AUTH_ERROR duplicate client token");
				return false;
			}
			seen_tokens.insert(policy.token);
			new_client_tokens.insert(client_id, policy.token);
			new_client_ids.insert(policy.token, client_id);
			new_client_policies.insert(client_id, policy);
		}
	}
	if (!loopback_bind) {
		if (p_clients.is_empty() && p_token.length() < 16) {
			print_line("AGENT_EXTERNAL_AUTH_ERROR remote bind requires a token of at least 16 characters");
			return false;
		}
		if (!p_clients.is_empty()) {
			const Array ids = p_clients.keys();
			for (int i = 0; i < ids.size(); i++) {
				const String client_id = String(ids[i]).strip_edges();
				const String *configured_token = new_client_tokens.getptr(client_id);
				if (configured_token == nullptr || configured_token->length() < 16) {
					print_line("AGENT_EXTERNAL_AUTH_ERROR remote bind requires every client token to be at least 16 characters");
					return false;
				}
			}
		}
		if (p_tls_cert.is_empty() || p_tls_key.is_empty()) {
			print_line("AGENT_EXTERNAL_AUTH_ERROR remote bind requires TLS cert and key");
			return false;
		}
	}
	if (p_quota_limit < 1 || p_quota_limit > 1000000 || p_quota_window_seconds < 1 || p_quota_window_seconds > 86400) {
		print_line("AGENT_EXTERNAL_QUOTA_CONFIG_ERROR invalid limit or window");
		return false;
	}
	bind_address = p_bind_address;
	remote_bind = !loopback_bind;
	token = p_token;
	client_tokens = new_client_tokens;
	client_ids_by_token = new_client_ids;
	client_policies = new_client_policies;
	auth_required.store(!token.is_empty() || !client_tokens.is_empty(), std::memory_order_release);
	port = p_port;
	tls_cert_path = p_tls_cert;
	tls_key_path = p_tls_key;
	tls_client_ca_path = p_tls_client_ca;
	quota_file = p_quota_file;
	quota_limit = p_quota_limit;
	quota_window_seconds = p_quota_window_seconds;
	quota_buckets.clear();
	quota_dirty = false;
	quota_recovered = false;
	quota_last_save_us = 0;
	if (!quota_file.is_empty() && !_load_quota()) {
		print_line("AGENT_EXTERNAL_QUOTA_LOAD_ERROR refusing to start with a corrupt quota ledger");
		return false;
	}
	Ref<TLSOptions> options;
	if (!_configure_tls(p_tls_cert, p_tls_key, p_tls_client_ca, options)) {
		return false;
	}
	{
		std::lock_guard<std::mutex> lock(tls_mutex);
		tls_options = options;
	}
	server.instantiate();
	if (server.is_null()) {
		return false;
	}
	{
		std::lock_guard<std::mutex> lock(queue_mutex);
		stop_requested = false;
		listening = false;
		thread_failed = false;
		requests.clear();
		responses.clear();
	}
	current_connection_id = 0;
	connection_state.clear();
	{
		std::lock_guard<std::mutex> auth_lock(auth_mutex);
		authorized_connections.clear();
		connection_clients.clear();
		connection_tokens.clear();
		connection_policies.clear();
	}
	active_connection.store(0);
	active_connection_count.store(0);
	stat_peak_connections.store(0);
	listening_flag.store(false);

	Thread::ID id = io_thread.start(_thread_entry, this);
	if (id == Thread::UNASSIGNED_ID) {
		return false;
	}
	{
		std::unique_lock<std::mutex> lock(queue_mutex);
		const bool ready = state_cv.wait_for(lock, std::chrono::seconds(3),
				[this]() { return listening || thread_failed; });
		if (!ready || !listening) {
			lock.unlock();
			stop();
			return false;
		}
	}
	return true;
}

void ExternalServer::stop() {
	{
		std::lock_guard<std::mutex> lock(queue_mutex);
		stop_requested = true;
	}
	response_cv.notify_all();
	state_cv.notify_all();
	if (io_thread.is_started()) {
		io_thread.wait_to_finish();
	}
	bool save_on_stop = false;
	{
		std::lock_guard<std::mutex> lock(quota_mutex);
		save_on_stop = quota_dirty;
	}
	if (save_on_stop) {
		_save_quota();
	}
	listening_flag.store(false);
	{
		std::lock_guard<std::mutex> lock(queue_mutex);
		listening = false;
		requests.clear();
		responses.clear();
	}
	active_connection.store(0);
	active_connection_count.store(0);
	current_connection_id = 0;
	connection_state.clear();
	{
		std::lock_guard<std::mutex> auth_lock(auth_mutex);
		authorized_connections.clear();
		connection_clients.clear();
		connection_tokens.clear();
		connection_policies.clear();
	}
}

void ExternalServer::_thread_entry(void *p_user) {
	static_cast<ExternalServer *>(p_user)->_io_main();
}

void ExternalServer::_io_main() {
	if (server.is_null()) {
		{
			std::lock_guard<std::mutex> lock(queue_mutex);
			thread_failed = true;
		}
		state_cv.notify_all();
		return;
	}
	const Error listen_error = server->listen(uint16_t(port), IPAddress(bind_address));
	if (listen_error != OK) {
		{
			std::lock_guard<std::mutex> lock(queue_mutex);
			thread_failed = true;
		}
		state_cv.notify_all();
		return;
	}
	{
		std::lock_guard<std::mutex> lock(queue_mutex);
		listening = true;
	}
	listening_flag.store(true);
	state_cv.notify_all();

	constexpr int kMaxClients = 8;
	std::vector<Client> clients;
	std::vector<RejectedPeer> rejected_peers;
	uint64_t connection_id = 0;

	auto enqueue_disconnect = [&](uint64_t p_connection_id) {
		QueuedRequest note;
		note.internal = true;
		note.connection_id = p_connection_id;
		note.enqueued_us = _now_us();
		note.request["method"] = "external/disconnect";
		std::lock_guard<std::mutex> lock(queue_mutex);
		if (requests.size() < kMaxQueuedRequests) {
			requests.push_back(note);
		}
	};

	auto reject_extra = [&](const Ref<StreamPeerTCP> &p_peer) {
		if (p_peer.is_null()) {
			return;
		}
		if (_current_tls_options().is_valid()) {
			// A plaintext error frame on a TLS listener would be unreadable.
			p_peer->disconnect_from_host();
			stat_rejected_connections.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		p_peer->set_no_delay(true);
		p_peer->poll();
		const int pending = p_peer->get_available_bytes();
		if (pending > 0) {
			Vector<uint8_t> sink;
			sink.resize(pending);
			int received = 0;
			p_peer->get_partial_data(sink.ptrw(), pending, received);
		}
		// Do not close immediately: closing with unread data turns the TCP close
		// into a reset on Windows and the client never sees the error.
		const CharString error = _error_text(Variant(), -32000,
				"bridge busy: client limit reached")
										 .utf8();
		const Error write_error = p_peer->put_data(
				reinterpret_cast<const uint8_t *>(error.get_data()), error.length());
		if (write_error == OK) {
			if (rejected_peers.size() >= 4) {
				rejected_peers.front().peer->disconnect_from_host();
				rejected_peers.erase(rejected_peers.begin());
			}
			rejected_peers.push_back({ p_peer, _now_us() + 2 * 1000 * 1000 });
		} else {
			p_peer->disconnect_from_host();
		}
		stat_rejected_connections.fetch_add(1, std::memory_order_relaxed);
	};

	auto drop_client = [&](size_t p_index) {
		Client &client = clients[p_index];
		const uint64_t id = client.id;
		ERR_PRINT(vformat("External bridge dropping client %d: %d bytes of output were never read, %d bytes of input unparsed.",
				(int64_t)id, (int64_t)(client.outgoing.size() - client.outgoing_offset), (int64_t)client.incoming.size()));
		if (client.tls) {
			StreamPeerTLS *tls = Object::cast_to<StreamPeerTLS>(client.peer.ptr());
			if (tls != nullptr) {
				tls->disconnect_from_stream();
			}
		}
		if (client.tcp.is_valid()) {
			client.tcp->disconnect_from_host();
		}
		clients.erase(clients.begin() + p_index);
		_deauthorize_connection(id);
		active_connection_count.store(clients.size(), std::memory_order_release);
		enqueue_disconnect(id);
	};

	while (true) {
		{
			std::lock_guard<std::mutex> lock(queue_mutex);
			if (stop_requested) {
				break;
			}
		}

		for (auto it = rejected_peers.begin(); it != rejected_peers.end();) {
			it->peer->poll();
			const int pending = it->peer->get_available_bytes();
			if (pending > 0) {
				Vector<uint8_t> sink;
				sink.resize(pending);
				int received = 0;
				it->peer->get_partial_data(sink.ptrw(), pending, received);
			}
			if (it->peer->get_status() != StreamPeerSocket::STATUS_CONNECTED ||
					_now_us() >= it->deadline_us) {
				it->peer->disconnect_from_host();
				it = rejected_peers.erase(it);
			} else {
				++it;
			}
		}

		while (clients.size() < kMaxClients && server->is_connection_available()) {
			Ref<StreamPeerTCP> accepted = server->take_connection();
			if (accepted.is_null()) {
				break;
			}
			accepted->set_no_delay(true);
			connection_id++;
			Client client;
			client.tcp = accepted;
			client.peer = accepted;
			client.id = connection_id;
			client.connected_us = _now_us();
			Ref<TLSOptions> options = _current_tls_options();
			if (options.is_valid()) {
				Ref<StreamPeerTLS> tls = Ref<StreamPeerTLS>(StreamPeerTLS::create());
				if (tls.is_null()) {
					accepted->disconnect_from_host();
					continue;
				}
				const Error tls_error = tls->accept_stream(accepted, options);
				if (tls_error != OK) {
					print_line("AGENT_EXTERNAL_TLS_HANDSHAKE_ERROR " + itos(int(tls_error)));
					accepted->disconnect_from_host();
					continue;
				}
				client.peer = tls;
				client.tls = true;
			}
			clients.push_back(client);
			if (!_requires_auth()) {
				_authorize_connection(connection_id);
			}
			active_connection.store(connection_id, std::memory_order_release);
			uint64_t count = clients.size();
			active_connection_count.store(count, std::memory_order_release);
			uint64_t peak = stat_peak_connections.load(std::memory_order_relaxed);
			while (count > peak &&
					!stat_peak_connections.compare_exchange_weak(peak, count, std::memory_order_relaxed)) {
			}
		}
		if (server->is_connection_available()) {
			reject_extra(server->take_connection());
		}

		for (size_t i = 0; i < clients.size();) {
			Client &client = clients[i];
			bool ready = false;
			if (client.tls) {
				StreamPeerTLS *tls = Object::cast_to<StreamPeerTLS>(client.peer.ptr());
				if (tls == nullptr) {
					drop_client(i);
					continue;
				}
				tls->poll();
				const StreamPeerTLS::Status status = tls->get_status();
				if (status == StreamPeerTLS::STATUS_HANDSHAKING) {
					i++;
					continue;
				}
				if (status != StreamPeerTLS::STATUS_CONNECTED) {
					drop_client(i);
					continue;
				}
				ready = true;
			} else {
				client.tcp->poll();
				const StreamPeerSocket::Status status = client.tcp->get_status();
				if (status == StreamPeerSocket::STATUS_NONE || status == StreamPeerSocket::STATUS_ERROR) {
					drop_client(i);
					continue;
				}
				ready = status == StreamPeerSocket::STATUS_CONNECTED;
			}
			if (!ready) {
				drop_client(i);
				continue;
			}
			// A client that stops reading for a while must not be disconnected for
			// it: pause reading its input instead, so the pending output stays
			// bounded and the requests it already pipelined wait in the socket
			// until it drains. Dropping it threw away its in-flight work with no
			// message it could act on (g13 sent 240 pipelined tools/list and was
			// killed by the 8 MiB output cap).
			const bool output_backlogged = client.outgoing.size() - client.outgoing_offset > kMaxPendingOutputBytes / 2;
			if (output_backlogged) {
				stat_input_backpressure.fetch_add(1, std::memory_order_relaxed);
			}
			const int available = output_backlogged ? 0 : client.peer->get_available_bytes();
			if (available > 0) {
				Vector<uint8_t> chunk;
				chunk.resize(available);
				int received = 0;
				const Error err = client.peer->get_partial_data(chunk.ptrw(), available, received);
				if (err == OK && received > 0) {
					if (received < chunk.size()) {
						chunk.resize(received);
					}
					stat_bytes_in.fetch_add(uint64_t(received), std::memory_order_relaxed);
					client.incoming.append_array(chunk);
					if (client.incoming.size() > kMaxInboundBytes) {
						client.incoming.clear();
						stat_parse_errors.fetch_add(1, std::memory_order_relaxed);
						_push_response(_error_text(Variant(), -32700, "request exceeds 4 MiB"), client.id);
					}
					// Same offset-consumption as the runtime endpoint: re-slicing the
					// tail per line makes a burst of N requests quadratic.
					int consumed = 0;
					while (true) {
						// Stop consuming this client's pipelined requests while its
						// unsent output is large: the rest stays in client.incoming
						// and is parsed once the client has read. Without this a
						// single read can turn 240 pipelined tools/list calls into
						// 11 MB of backlog and the 8 MiB cap then drops the client.
						if (client.outgoing.size() - client.outgoing_offset > kMaxPendingOutputBytes / 2) {
							stat_input_backpressure.fetch_add(1, std::memory_order_relaxed);
							break;
						}
						const int newline = client.incoming.find(uint8_t('\n'), consumed);
						if (newline < 0) {
							break;
						}
						const int line_length = newline - consumed;
						if (line_length == 0) {
							consumed = newline + 1;
							continue;
						}
						const String line = String::utf8(
								reinterpret_cast<const char *>(client.incoming.ptr() + consumed), line_length)
													.strip_edges();
						consumed = newline + 1;
						const uint64_t parse_started = _now_us();
						const Variant parsed = JSON::parse_string(line);
						_record(stat_parse_us, stat_parse_max_us, _now_us() - parse_started);
						if (parsed.get_type() != Variant::DICTIONARY) {
							stat_parse_errors.fetch_add(1, std::memory_order_relaxed);
							_push_response(_error_text(Variant(), -32700, "request must be a JSON object"), client.id);
							continue;
						}
						const Dictionary request_dict = parsed;
						const String request_method = String(request_dict.get("method", ""));
						// Quota protects real tool execution, not cheap discovery
						// pings. Listing tools must stay responsive for MCP clients
						// that poll it while a tool call is running.
						if (request_method == "tools/call" || request_method == "tools/batch" ||
								request_method == "tools/call_batch") {
							const uint64_t now_us = _now_us();
							if (client.request_window_us == 0 || now_us - client.request_window_us >= 60ULL * 1000ULL * 1000ULL) {
								client.request_window_us = now_us;
								client.request_window_count = 0;
							}
							const int client_quota_limit = _connection_quota_limit(client.id);
							const int effective_quota_limit = client_quota_limit > 0 ? client_quota_limit : quota_limit;
							client.request_window_count++;
							if (client.request_window_count > effective_quota_limit) {
								stat_rate_limited_requests.fetch_add(1, std::memory_order_relaxed);
								_push_response(_error_text(request_dict.get("id", Variant()), -32000,
													   "rate limit exceeded; retry after the current window"),
										client.id);
								continue;
							}
							if (!_consume_persistent_quota(now_us, client.id, effective_quota_limit)) {
								stat_persisted_rate_limited.fetch_add(1, std::memory_order_relaxed);
								_push_response(_error_text(request_dict.get("id", Variant()), -32000,
													   "persistent quota exceeded; retry after the current window"),
										client.id);
								continue;
							}
						}
						if (_try_fast_tools_list(request_dict, client.id) ||
								_try_fast_agent_snapshot(request_dict, client.id) ||
								_try_fast_workspace_read(request_dict, client.id)) {
							stat_requests.fetch_add(1, std::memory_order_relaxed);
							continue;
						}
						QueuedRequest request;
						request.request = request_dict;
						request.connection_id = client.id;
						request.enqueued_us = _now_us();
						bool queue_full = false;
						{
							std::lock_guard<std::mutex> lock(queue_mutex);
							if (requests.size() >= kMaxQueuedRequests) {
								queue_full = true;
							} else {
								requests.push_back(request);
							}
						}
						if (queue_full) {
							stat_input_backpressure.fetch_add(1, std::memory_order_relaxed);
							_push_response(_error_text(request_dict.get("id", Variant()), -32000,
												   "request queue full; retry later"),
									client.id);
						} else {
							stat_requests.fetch_add(1, std::memory_order_relaxed);
						}
					}
					if (consumed > 0) {
						client.incoming = client.incoming.slice(consumed);
					}
				}
			}
			i++;
		}

		// Drain completed main-thread responses into each owning client. A response
		// whose connection went away is dropped; it must never leak to another
		// connection.
		// Responses for a client that is not reading stay in that client's
		// deferred list and keep their order; other clients keep being served.
		for (Client &client : clients) {
			while (!client.deferred.is_empty() &&
					client.outgoing.size() - client.outgoing_offset <= kMaxPendingOutputBytes / 2) {
				_append_utf8(client.outgoing, client.deferred[0]);
				client.deferred_bytes -= int64_t(client.deferred[0].size());
				client.deferred.remove_at(0);
			}
		}
		for (int drained = 0; drained < 64; drained++) {
			QueuedResponse response;
			bool has_response = false;
			{
				std::lock_guard<std::mutex> lock(queue_mutex);
				if (!responses.empty()) {
					response = responses.front();
					responses.pop_front();
					has_response = true;
				}
			}
			if (!has_response) {
				break;
			}
			for (Client &client : clients) {
				if (client.id != response.connection_id) {
					continue;
				}
				if (client.outgoing.size() - client.outgoing_offset > kMaxPendingOutputBytes / 2) {
					// Backpressure, not a disconnect: the response waits in this
					// client's deferred list until it has read what it already
					// has. Without the limit a client that pipelines hundreds of
					// calls, or pauses reading for a moment, accumulated >8 MiB of
					// unsent output and was dropped with all its work in flight.
					client.deferred.push_back(response.text);
					client.deferred_bytes += int64_t(response.text.size());
				} else {
					_append_utf8(client.outgoing, response.text);
				}
				break;
			}
		}

		uint64_t pending_total = 0;
		uint64_t deferred_total = 0;
		for (size_t i = 0; i < clients.size();) {
			Client &client = clients[i];
			bool wrote_progress = false;
			if (client.outgoing_offset < client.outgoing.size()) {
				int sent = 0;
				const uint64_t write_started = _now_us();
				const Error write_error = client.peer->put_partial_data(
						client.outgoing.ptr() + client.outgoing_offset,
						client.outgoing.size() - client.outgoing_offset, sent);
				_record(stat_write_us, stat_write_max_us, _now_us() - write_started);
				if (sent > 0) {
					client.outgoing_offset += sent;
					wrote_progress = true;
					stat_bytes_out.fetch_add(uint64_t(sent), std::memory_order_relaxed);
				}
				if (write_error == ERR_BUSY || (write_error == OK && sent == 0)) {
					stat_write_busy.fetch_add(1, std::memory_order_relaxed);
				} else if (write_error != OK) {
					stat_slow_client_disconnects.fetch_add(1, std::memory_order_relaxed);
					drop_client(i);
					continue;
				}
				if (client.outgoing_offset >= client.outgoing.size()) {
					client.outgoing.clear();
					client.outgoing_offset = 0;
				} else if (client.outgoing_offset > kOutputCompactThreshold) {
					client.outgoing = client.outgoing.slice(client.outgoing_offset);
					client.outgoing_offset = 0;
				}
				if (client.outgoing.size() - client.outgoing_offset > kMaxPendingOutputBytes) {
					stat_slow_client_disconnects.fetch_add(1, std::memory_order_relaxed);
					drop_client(i);
					continue;
				}
			}
			if (client.deferred_bytes > kMaxDeferredOutputBytes) {
				// The client keeps sending requests but never reads the answers:
				// stop growing its queue rather than the whole process.
				stat_slow_client_disconnects.fetch_add(1, std::memory_order_relaxed);
				drop_client(i);
				continue;
			}
			pending_total += uint64_t(client.outgoing.size() - client.outgoing_offset);
			deferred_total += uint64_t(client.deferred_bytes);
			(void)wrote_progress;
			i++;
		}
		stat_pending_output.store(pending_total, std::memory_order_relaxed);
		stat_deferred_output.store(deferred_total, std::memory_order_relaxed);
		bool should_save_quota = false;
		{
			std::lock_guard<std::mutex> lock(quota_mutex);
			should_save_quota = quota_dirty && _now_us() - quota_last_save_us >= 1ULL * 1000ULL * 1000ULL;
		}
		if (should_save_quota) {
			_save_quota();
		}

		std::unique_lock<std::mutex> lock(queue_mutex);
		// A6: the socket layer is serviced in-process from this thread, so it can
		// never sleep longer than the poll granularity while a client is around.
		// With no client (and no rejected peer draining) there is nothing to
		// read, write or fast-path: wait on the condition variable instead of
		// spinning at 1 ms, which cuts idle wakeups by ~20x. A new response or a
		// stop request wakes it immediately.
		const int wait_ms = (clients.empty() && rejected_peers.empty()) ? 20 : 1;
		response_cv.wait_for(lock, std::chrono::milliseconds(wait_ms),
				[this]() { return stop_requested || !responses.empty(); });
	}

	for (Client &client : clients) {
		if (client.tls) {
			StreamPeerTLS *tls = Object::cast_to<StreamPeerTLS>(client.peer.ptr());
			if (tls != nullptr) {
				tls->disconnect_from_stream();
			}
		}
		if (client.tcp.is_valid()) {
			client.tcp->disconnect_from_host();
		}
		_deauthorize_connection(client.id);
	}
	clients.clear();
	active_connection_count.store(0, std::memory_order_release);
	for (RejectedPeer &rejected : rejected_peers) {
		rejected.peer->disconnect_from_host();
	}
	rejected_peers.clear();
	server->stop();
	listening_flag.store(false);
	{
		std::lock_guard<std::mutex> lock(queue_mutex);
		listening = false;
	}
	state_cv.notify_all();
}

void ExternalServer::_push_response(const String &p_text, uint64_t p_connection_id) {
	stat_responses.fetch_add(1, std::memory_order_relaxed);
	{
		std::lock_guard<std::mutex> lock(queue_mutex);
		QueuedResponse response;
		response.text = p_text;
		response.connection_id = p_connection_id;
		responses.push_back(response);
	}
	response_cv.notify_one();
}

bool ExternalServer::_authorize_connection(uint64_t p_connection_id, const String &p_client_id, const String &p_token) {
	ClientPolicy policy;
	if (!p_client_id.is_empty()) {
		const ClientPolicy *configured = client_policies.getptr(p_client_id);
		if (configured == nullptr) {
			return false;
		}
		policy = *configured;
		if (policy.expires_at > 0 && _now_unix_seconds() >= policy.expires_at) {
			return false;
		}
	}
	policy.token = String();
	std::lock_guard<std::mutex> lock(auth_mutex);
	authorized_connections.insert(p_connection_id);
	if (!p_client_id.is_empty()) {
		connection_clients[p_connection_id] = p_client_id;
		connection_policies[p_connection_id] = policy;
	} else {
		connection_clients.erase(p_connection_id);
		connection_policies.erase(p_connection_id);
	}
	if (!p_token.is_empty()) {
		connection_tokens[p_connection_id] = p_token;
	} else {
		connection_tokens.erase(p_connection_id);
	}
	return true;
}

void ExternalServer::_deauthorize_connection(uint64_t p_connection_id) {
	std::lock_guard<std::mutex> lock(auth_mutex);
	authorized_connections.erase(p_connection_id);
	connection_clients.erase(p_connection_id);
	connection_tokens.erase(p_connection_id);
	connection_policies.erase(p_connection_id);
}

bool ExternalServer::_is_authorized(uint64_t p_connection_id) const {
	std::lock_guard<std::mutex> lock(auth_mutex);
	if (authorized_connections.find(p_connection_id) == authorized_connections.end()) {
		return false;
	}
	const ClientPolicy *policy = connection_policies.getptr(p_connection_id);
	if (policy != nullptr && policy->expires_at > 0 && _now_unix_seconds() >= policy->expires_at) {
		return false;
	}
	return true;
}

bool ExternalServer::_connection_allows_tool(uint64_t p_connection_id, const String &p_tool) const {
	std::lock_guard<std::mutex> lock(auth_mutex);
	const ClientPolicy *policy = connection_policies.getptr(p_connection_id);
	if (policy == nullptr || policy->all_tools) {
		return true;
	}
	for (int i = 0; i < policy->allow_tools.size(); i++) {
		const String &pattern = policy->allow_tools[i];
		if (pattern == "*" || pattern == p_tool) {
			return true;
		}
		if (pattern.ends_with("*") &&
				p_tool.begins_with(pattern.substr(0, pattern.length() - 1))) {
			return true;
		}
	}
	return false;
}

int ExternalServer::_connection_quota_limit(uint64_t p_connection_id) const {
	std::lock_guard<std::mutex> lock(auth_mutex);
	const ClientPolicy *policy = connection_policies.getptr(p_connection_id);
	return policy == nullptr ? 0 : policy->quota_limit;
}

String ExternalServer::_connection_session(uint64_t p_connection_id) const {
	const ConnectionState *state = connection_state.getptr(p_connection_id);
	return state == nullptr ? String() : state->session_id;
}

String ExternalServer::_ensure_connection_session(uint64_t p_connection_id) {
	if (!connection_state.has(p_connection_id)) {
		return String();
	}
	ConnectionState &state = connection_state[p_connection_id];
	if (state.session_id.is_empty()) {
		state.session_id = host->create_bridge_session();
	}
	return state.session_id;
}

void ExternalServer::_send(const Dictionary &p_message) {
	const uint64_t started = _now_us();
	const String text = JSON::stringify(p_message) + "\n";
	_record(stat_serialize_us, stat_serialize_max_us, _now_us() - started);
	_push_response(text, current_connection_id);
}

void ExternalServer::_send_result(const Variant &p_id, const Dictionary &p_result) {
	Dictionary response;
	response["jsonrpc"] = "2.0";
	response["id"] = p_id;
	response["result"] = p_result;
	_send(response);
}

void ExternalServer::_send_error(const Variant &p_id, int p_code, const String &p_message) {
	_push_response(_error_text(p_id, p_code, p_message), current_connection_id);
}

void ExternalServer::_send_notification(const String &p_method, const Dictionary &p_params) {
	_send_notification_to(current_connection_id, p_method, p_params);
}

void ExternalServer::_send_notification_to(uint64_t p_connection_id, const String &p_method, const Dictionary &p_params) {
	if (p_connection_id == 0) {
		return;
	}
	Dictionary message;
	message["jsonrpc"] = "2.0";
	message["method"] = p_method;
	message["params"] = p_params;
	const uint64_t started = _now_us();
	const String text = JSON::stringify(message) + "\n";
	_record(stat_serialize_us, stat_serialize_max_us, _now_us() - started);
	_push_response(text, p_connection_id);
}

void ExternalServer::_handle_agent_subscribe(const Variant &p_id, const Dictionary &p_params) {
	Array requested;
	if (p_params.has("events")) {
		if (p_params["events"].get_type() != Variant::ARRAY) {
			_send_error(p_id, -32602, "events must be an array of strings");
			return;
		}
		requested = p_params["events"];
	}
	if (requested.is_empty()) {
		requested.push_back("tool");
		requested.push_back("scene");
		requested.push_back("log");
	}
	HashSet<String> filters;
	for (int i = 0; i < requested.size(); i++) {
		if (requested[i].get_type() != Variant::STRING) {
			_send_error(p_id, -32602, "events must contain only strings");
			return;
		}
		const String event = String(requested[i]).strip_edges();
		if (event != "all" && event != "tool" && event != "scene" && event != "log" && event != "task") {
			_send_error(p_id, -32602, "unknown event type: " + event);
			return;
		}
		filters.insert(event);
	}
	uint64_t since = host->get_next_event_seq();
	if (p_params.has("since_seq")) {
		const Variant raw = p_params["since_seq"];
		if (raw.get_type() != Variant::INT && raw.get_type() != Variant::FLOAT) {
			_send_error(p_id, -32602, "since_seq must be a non-negative integer");
			return;
		}
		const int64_t value = int64_t(raw);
		if (value < 0) {
			_send_error(p_id, -32602, "since_seq must be a non-negative integer");
			return;
		}
		since = uint64_t(value);
	}
	Array backlog;
	const uint64_t next_event = host->get_next_event_seq();
	if (since < next_event) {
		const Array buffered = since < host->get_oldest_event_seq()
				? host->get_persisted_events(since, 256)
				: host->get_events(since, 256);
		for (int i = 0; i < buffered.size(); i++) {
			const Dictionary item = buffered[i];
			const String type = item.get("type", String());
			if (filters.has("all") || filters.has(type) ||
					(filters.has("task") && type.begins_with("task."))) {
				backlog.push_back(item);
			}
		}
	}
	ConnectionState &state = connection_state[current_connection_id];
	state.subscribed = true;
	state.subscription_events = filters;
	// get_next_event_seq() returns the sequence the next event will receive;
	// the cursor is the last sequence already delivered, so subtract one.
	state.event_cursor = next_event > 0 ? next_event - 1 : 0;
	if (p_params.has("log_since_seq")) {
		const Variant raw = p_params["log_since_seq"];
		if (raw.get_type() != Variant::INT && raw.get_type() != Variant::FLOAT) {
			_send_error(p_id, -32602, "log_since_seq must be a non-negative integer");
			return;
		}
		const int64_t value = int64_t(raw);
		if (value < 0) {
			_send_error(p_id, -32602, "log_since_seq must be a non-negative integer");
			return;
		}
		state.log_cursor = uint64_t(value);
	} else {
		state.log_cursor = 0;
		if (AgentLog *log = AgentLog::get_singleton()) {
			const Dictionary current = log->query(1, "all", 0);
			state.log_cursor = uint64_t(int64_t(current.get("next_seq", 1)) - 1);
		}
	}
	Dictionary result;
	result["subscribed"] = true;
	result["events"] = backlog;
	result["event_next_seq"] = int64_t(next_event);
	result["log_next_seq"] = int64_t(state.log_cursor + 1);
	Array filter_list;
	for (const String &filter : filters) {
		filter_list.push_back(filter);
	}
	result["filters"] = filter_list;
	_send_result(p_id, result);
}

void ExternalServer::_handle_agent_unsubscribe(const Variant &p_id) {
	if (connection_state.has(current_connection_id)) {
		ConnectionState &state = connection_state[current_connection_id];
		state.subscribed = false;
		state.subscription_events.clear();
	}
	Dictionary result;
	result["subscribed"] = false;
	_send_result(p_id, result);
}

void ExternalServer::_push_events() {
	Array ids;
	for (const KeyValue<uint64_t, ConnectionState> &E : connection_state) {
		if (E.value.subscribed) {
			ids.push_back(int64_t(E.key));
		}
	}
	for (int i = 0; i < ids.size(); i++) {
		_push_events_for(uint64_t(int64_t(ids[i])));
	}
}

void ExternalServer::_push_events_for(uint64_t p_connection_id) {
	if (!connection_state.has(p_connection_id)) {
		return;
	}
	ConnectionState &state = connection_state[p_connection_id];
	if (!state.subscribed) {
		return;
	}
	if (!_is_authorized(p_connection_id)) {
		state.subscribed = false;
		state.subscription_events.clear();
		return;
	}
	const bool all = state.subscription_events.has("all");
	const Array events = host->get_events(state.event_cursor, 100);
	for (int i = 0; i < events.size(); i++) {
		const Dictionary item = events[i];
		const uint64_t seq = uint64_t(int64_t(item.get("seq", 0)));
		if (seq > state.event_cursor) {
			state.event_cursor = seq;
		}
		const String type = item.get("type", String());
		if (all || state.subscription_events.has(type)) {
			_send_notification_to(p_connection_id, "agent/event", item);
		}
	}
	if (!all && !state.subscription_events.has("log")) {
		return;
	}
	AgentLog *log = AgentLog::get_singleton();
	if (log == nullptr) {
		return;
	}
	const Dictionary batch = log->query(200, "all", state.log_cursor);
	const Array lines = batch.get("lines", Array());
	for (int i = 0; i < lines.size(); i++) {
		const Dictionary line = lines[i];
		const uint64_t seq = uint64_t(int64_t(line.get("seq", 0)));
		if (seq > state.log_cursor) {
			state.log_cursor = seq;
		}
		_send_notification_to(p_connection_id, "agent/log", line);
	}
}

void ExternalServer::_handle_initialize(const Variant &p_id, const Dictionary &p_params) {
	const String supplied = p_params.has("token") ? String(p_params["token"]) : String();
	String client_id;
	if (!client_tokens.is_empty()) {
		const String *found = client_ids_by_token.getptr(supplied);
		if (found == nullptr) {
			_send_error(p_id, -32001, "token mismatch; pass a configured client token in params.token");
			return;
		}
		client_id = *found;
	} else if (!token.is_empty() && supplied != token) {
		_send_error(p_id, -32001, "token mismatch; pass params.token in initialize");
		return;
	}
	if (!_authorize_connection(current_connection_id, client_id, supplied)) {
		_send_error(p_id, -32001, client_id.is_empty() ? "client token expired" : "client token expired or unknown");
		return;
	}
	ConnectionState &state = connection_state[current_connection_id];
	state.subscribed = false;
	state.subscription_events.clear();
	state.event_cursor = 0;
	state.log_cursor = 0;
	const String connection_session = _ensure_connection_session(current_connection_id);
	Dictionary result;
	result["protocolVersion"] = p_params.has("protocolVersion") ? String(p_params["protocolVersion"]) : String("2025-06-18");
	result["protocol_version"] = PROTOCOL_VERSION;
	result["state_schema"] = STATE_SCHEMA;
	Dictionary info;
	info["name"] = "godot-agent-v2";
	info["version"] = "2.1.0";
	result["serverInfo"] = info;
	if (!connection_session.is_empty()) {
		result["sessionId"] = connection_session;
	}
	if (!client_id.is_empty()) {
		result["clientId"] = client_id;
		const ClientPolicy *policy = client_policies.getptr(client_id);
		if (policy != nullptr) {
			Dictionary policy_info;
			policy_info["quota_limit"] = policy->quota_limit;
			policy_info["expires_at"] = int64_t(policy->expires_at);
			if (!policy->all_tools) {
				Array allowed;
				for (int i = 0; i < policy->allow_tools.size(); i++) {
					allowed.push_back(policy->allow_tools[i]);
				}
				policy_info["allow_tools"] = allowed;
			}
			result["clientPolicy"] = policy_info;
		}
	}
	Dictionary capabilities;
	Dictionary tools;
	tools["listChanged"] = false;
	capabilities["tools"] = tools;
	result["capabilities"] = capabilities;
	result["instructions"] = String::utf8("Godot editor agent. Call tools/list, then tools/call with dotted tool names. Writes need confirm=true or will return confirmation_required.");
	_send_result(p_id, result);
}

static Dictionary _input_schema(const Dictionary &p_tool) {
	Dictionary schema;
	schema["type"] = "object";
	Dictionary properties;
	Array required;
	append_param_json_schema(p_tool.get("params", Array()), properties, required);
	schema["properties"] = properties;
	if (!required.is_empty()) {
		schema["required"] = required;
	}
	return schema;
}

void ExternalServer::_publish_tools_snapshot(const String &p_json, uint64_t p_generation) {
	if (p_json.is_empty()) {
		return;
	}
	workspace_read_fast_ready.store(host->is_tool_visible_default(StringName("workspace.read")), std::memory_order_release);
	if (tools_snapshot_ready.load(std::memory_order_acquire) &&
			tools_snapshot_generation.load(std::memory_order_acquire) == p_generation) {
		return;
	}
	const CharString utf8 = p_json.utf8();
	std::lock_guard<std::mutex> lock(tools_snapshot_mutex);
	tools_snapshot_json.assign(utf8.get_data(), size_t(utf8.length()));
	tools_snapshot_generation.store(p_generation, std::memory_order_release);
	tools_snapshot_ready.store(true, std::memory_order_release);
}

bool ExternalServer::_has_external_request_locked() const {
	for (const QueuedRequest &request : requests) {
		if (!request.internal) {
			return true;
		}
	}
	return false;
}

void ExternalServer::_push_fast_result(const Dictionary &p_request, const std::string &p_body, uint64_t p_connection_id) {
	const uint64_t started = _now_us();
	String text;
	text += "{\"jsonrpc\":\"2.0\",\"id\":";
	text += JSON::stringify(p_request.get("id", Variant()));
	text += ",\"result\":";
	text += String::utf8(p_body.data(), int(p_body.size()));
	text += "}\n";
	_record(stat_dispatch_us, stat_dispatch_max_us, _now_us() - started);
	_push_response(text, p_connection_id);
}

bool ExternalServer::_try_fast_tools_list(const Dictionary &p_request, uint64_t p_connection_id) {
	if (String(p_request.get("method", "")) != "tools/list") {
		return false;
	}
	// A new connection cannot inherit authorization, and tools/list must not
	// overtake an initialize/tools/call that is still queued or executing.
	if (!_is_authorized(p_connection_id)) {
		return false;
	}
	{
		std::lock_guard<std::mutex> lock(queue_mutex);
		if (_has_external_request_locked() || main_inflight.load(std::memory_order_acquire) != 0 ||
				responses.size() >= kMaxFastPathResponses) {
			return false;
		}
	}
	if (!tools_snapshot_ready.load(std::memory_order_acquire)) {
		return false;
	}
	const uint64_t generation = host->get_tool_cache_generation();
	if (generation != tools_snapshot_generation.load(std::memory_order_acquire)) {
		return false;
	}
	std::string body;
	{
		std::lock_guard<std::mutex> lock(tools_snapshot_mutex);
		body = tools_snapshot_json;
	}
	// Re-check after copying: a tier/session change may have invalidated the
	// snapshot while we were reading it. Calling a now-invisible tool is still
	// rejected by tools/call, but discovery should not serve a stale list.
	if (host->get_tool_cache_generation() != tools_snapshot_generation.load(std::memory_order_acquire)) {
		return false;
	}
	_push_fast_result(p_request, body, p_connection_id);
	return true;
}

bool ExternalServer::_try_fast_agent_snapshot(const Dictionary &p_request, uint64_t p_connection_id) {
	if (String(p_request.get("method", "")) != "agent/snapshot") {
		return false;
	}
	if (!_is_authorized(p_connection_id)) {
		return false;
	}
	bool compact = true;
	const Variant params_value = p_request.get("params", Variant());
	if (params_value.get_type() == Variant::DICTIONARY) {
		const Dictionary params = params_value;
		if (params.has("legacy")) {
			if (params["legacy"].get_type() != Variant::BOOL) {
				return false;
			}
			if (bool(params["legacy"])) {
				compact = false;
			}
		}
		if (params.has("dedupe")) {
			if (params["dedupe"].get_type() != Variant::BOOL) {
				return false;
			}
			if (!bool(params["dedupe"])) {
				compact = false;
			}
		}
	}
	{
		std::lock_guard<std::mutex> lock(queue_mutex);
		if (!requests.empty() || main_inflight.load(std::memory_order_acquire) != 0 ||
				responses.size() >= kMaxFastPathResponses) {
			return false;
		}
	}
	if (compact ? !snapshot_dedup_result_ready.load(std::memory_order_acquire)
				: !snapshot_result_ready.load(std::memory_order_acquire)) {
		return false;
	}
	const uint64_t generation = snapshot_result_generation.load(std::memory_order_acquire);
	std::string body;
	{
		std::lock_guard<std::mutex> lock(snapshot_result_mutex);
		body = compact ? snapshot_dedup_result_json : snapshot_result_json;
	}
	// A main-thread request may have invalidated (or replaced) the result while
	// we copied it. Only serve the exact generation we observed.
	if ((compact ? !snapshot_dedup_result_ready.load(std::memory_order_acquire)
				 : !snapshot_result_ready.load(std::memory_order_acquire)) ||
			snapshot_result_generation.load(std::memory_order_acquire) != generation) {
		return false;
	}
	_push_fast_result(p_request, body, p_connection_id);
	return true;
}

bool ExternalServer::_try_fast_workspace_read(const Dictionary &p_request, uint64_t p_connection_id) {
	if (String(p_request.get("method", "")) != "tools/call") {
		return false;
	}
	if (!_is_authorized(p_connection_id) ||
			!workspace_read_fast_ready.load(std::memory_order_acquire)) {
		return false;
	}
	const Variant params_value = p_request.get("params", Variant());
	if (params_value.get_type() != Variant::DICTIONARY) {
		return false;
	}
	const Dictionary params = params_value;
	if (String(params.get("name", "")) != "workspace.read") {
		return false;
	}
	// A tool-scoped client must not slip through the IO fast path: fall back to
	// the main thread, where _call_tool_mcp applies the policy and rejects it.
	if (!_connection_allows_tool(p_connection_id, "workspace.read")) {
		return false;
	}
	// The fast path only serves the default session and never bypasses a
	// confirmation/dry-run wrapper. Anything unusual falls back to the same
	// main-thread dispatcher as every other tool call.
	if (params.has("session_id") && !String(params["session_id"]).is_empty() &&
			String(params["session_id"]) != host->get_default_session_id()) {
		return false;
	}
	if (params.has("confirm") || params.has("dry_run")) {
		return false;
	}
	const Variant args_value = params.get("arguments", Variant());
	if (args_value.get_type() != Variant::DICTIONARY) {
		return false;
	}
	const Dictionary args = normalize_json_value(args_value);
	Dictionary validated;
	if (!host->validate_tool_args_for_fast_path(StringName("workspace.read"), args, validated)) {
		return false;
	}
	const String mode = String(validated.get("mode", "file")).strip_edges().to_lower();
	if (mode != "file") {
		// Directory walks can touch thousands of files; keep them on the main
		// thread where the rest of the workspace tools already live.
		return false;
	}
	{
		std::lock_guard<std::mutex> lock(queue_mutex);
		if (_has_external_request_locked() || main_inflight.load(std::memory_order_acquire) != 0 ||
				responses.size() >= kMaxFastPathResponses || requests.size() >= kMaxQueuedRequests) {
			return false;
		}
	}
	if (!tools_snapshot_ready.load(std::memory_order_acquire)) {
		return false;
	}
	const uint64_t generation = host->get_tool_cache_generation();
	if (generation != tools_snapshot_generation.load(std::memory_order_acquire)) {
		return false;
	}

	const uint64_t started_us = _now_us();
	const uint64_t started_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
	ToolResult read = workspace_read_resolved(host->get_path_sandbox(), validated);
	const uint64_t elapsed_us = _now_us() - started_us;
	read.call_id = host->allocate_call_id();
	read.elapsed_ms = int64_t(elapsed_us / 1000);
	const Dictionary first = read.to_dictionary();
	const Dictionary mcp = _mcp_tool_result(first);

	String text;
	text += "{\"jsonrpc\":\"2.0\",\"id\":";
	text += JSON::stringify(p_request.get("id", Variant()));
	text += ",\"result\":";
	text += JSON::stringify(mcp);
	text += "}\n";

	// The response is already durable in the socket; task/audit/event
	// bookkeeping is replayed in order on the main thread. A following snapshot
	// sees the internal request in the queue and rebuilds instead of serving the
	// old call_count.
	_enqueue_read_bookkeeping(read.call_id, _connection_session(p_connection_id), validated, first, int64_t(elapsed_us), int64_t(elapsed_us), started_ms);
	_record(stat_dispatch_us, stat_dispatch_max_us, elapsed_us);
	_push_response(text, p_connection_id);
	return true;
}

void ExternalServer::_enqueue_read_bookkeeping(const String &p_call_id, const String &p_session_id, const Dictionary &p_args, const Dictionary &p_result, int64_t p_dispatch_us, int64_t p_elapsed_us, uint64_t p_started_ms) {
	QueuedRequest note;
	note.internal = true;
	note.enqueued_us = _now_us();
	note.request["method"] = "external/complete_read";
	Dictionary params;
	params["call_id"] = p_call_id;
	// The connection's own session travels with the note: the IO thread cannot
	// resolve it, and booking a fast read against the default session instead
	// left task steps, call_count and the audit trail of a bridge client on a
	// session that never planned that task.
	params["session_id"] = p_session_id;
	params["args"] = p_args;
	params["result"] = p_result;
	params["dispatch_us"] = p_dispatch_us;
	params["elapsed_us"] = p_elapsed_us;
	params["started_ms"] = int64_t(p_started_ms);
	note.request["params"] = params;
	{
		std::lock_guard<std::mutex> lock(queue_mutex);
		if (requests.size() >= kMaxQueuedRequests) {
			return;
		}
		requests.push_back(note);
	}
}

void ExternalServer::_publish_snapshot_result(const String &p_json, const String &p_dedup_json) {
	if (p_json.is_empty()) {
		return;
	}
	const CharString utf8 = p_json.utf8();
	const CharString dedup_utf8 = p_dedup_json.utf8();
	{
		std::lock_guard<std::mutex> lock(snapshot_result_mutex);
		snapshot_result_json.assign(utf8.get_data(), size_t(utf8.length()));
		if (p_dedup_json.is_empty()) {
			snapshot_dedup_result_json.clear();
		} else {
			snapshot_dedup_result_json.assign(dedup_utf8.get_data(), size_t(dedup_utf8.length()));
		}
	}
	snapshot_result_generation.fetch_add(1, std::memory_order_release);
	snapshot_result_ready.store(true, std::memory_order_release);
	snapshot_dedup_result_ready.store(!p_dedup_json.is_empty(), std::memory_order_release);
}

void ExternalServer::_invalidate_snapshot_result() {
	snapshot_result_ready.store(false, std::memory_order_release);
	snapshot_dedup_result_ready.store(false, std::memory_order_release);
	snapshot_result_generation.fetch_add(1, std::memory_order_release);
}

void ExternalServer::_handle_tools_list(const Variant &p_id) {
	const uint64_t generation = host->get_tool_cache_generation();
	if (cached_tools_result.is_empty() || generation != cached_tools_generation) {
		Array out;
		const Array defs = host->list_tools();
		for (int i = 0; i < defs.size(); i++) {
			if (defs[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary def = defs[i];
			Dictionary item;
			item["name"] = def.get("name", "");
			item["description"] = def.get("summary", "");
			item["inputSchema"] = _input_schema(def);
			out.push_back(item);
		}
		cached_tools_result = Dictionary();
		cached_tools_result["tools"] = out;
		cached_tools_result_json = JSON::stringify(cached_tools_result);
		cached_tools_generation = generation;
	}
	_publish_tools_snapshot(cached_tools_result_json, generation);
	const uint64_t started = _now_us();
	String text;
	text += "{\"jsonrpc\":\"2.0\",\"id\":";
	text += JSON::stringify(p_id);
	text += ",\"result\":";
	text += cached_tools_result_json;
	text += "}\n";
	_record(stat_serialize_us, stat_serialize_max_us, _now_us() - started);
	_push_response(text, current_connection_id);
}

void ExternalServer::_handle_tools_call(const Variant &p_id, const Dictionary &p_params) {
	const String name = String(p_params.get("name", "")).strip_edges();
	if (name.is_empty()) {
		_send_error(p_id, -32602, "params.name is required");
		return;
	}
	_send_result(p_id, _call_tool_mcp(name, p_params));
}

Dictionary ExternalServer::_call_tool_mcp(const String &p_name, const Dictionary &p_params) {
	if (!_connection_allows_tool(current_connection_id, p_name)) {
		Dictionary rejected;
		rejected["ok"] = false;
		rejected["code"] = "permission_denied";
		rejected["message"] = "tool is not allowed for this client: " + p_name;
		return _mcp_tool_result(rejected);
	}
	Dictionary args;
	if (p_params.get("arguments", Variant()).get_type() == Variant::DICTIONARY) {
		// JSON numbers arrive as FLOAT (AGENTS §7.1). Normalize the whole
		// argument tree here so nested handles ({"handle": 7}) keep the INT
		// type that scene/resource property setters require.
		args = normalize_json_value(p_params["arguments"]);
	}
	String session = p_params.has("session_id") ? String(p_params["session_id"]) : String();
	const String bound_session = _connection_session(current_connection_id);
	if (!session.is_empty() && !bound_session.is_empty() && session != bound_session) {
		Dictionary rejected;
		rejected["ok"] = false;
		rejected["code"] = "precondition_failed";
		rejected["message"] = "session_id belongs to another client connection";
		return _mcp_tool_result(rejected);
	}
	if (session.is_empty()) {
		session = bound_session.is_empty() ? host->get_default_session_id() : bound_session;
	}
	Dictionary options;
	options["dry_run"] = p_params.has("dry_run") ? bool(p_params["dry_run"]) : false;
	// G292: the review overlay is how the in-editor chat gates writes, so an
	// external client (and the G292 regression) needs a way to ask for the same
	// staging behavior instead of writing straight to disk.
	if (p_params.has("stage_writes")) {
		options["stage_writes"] = bool(p_params["stage_writes"]);
	}
	Dictionary first = host->call_tool_ex(session, p_name, args, options);
	if (String(first.get("code", "")) == "confirmation_required" && bool(p_params.get("confirm", false))) {
		// Dynamic confirmation tools issue their token from inside the call.
		// Reuse it instead of request_confirmation(), which is reserved for
		// tools that declare requires_confirmation in their spec.
		const Dictionary first_data = first.get("data", Dictionary());
		const String issued = String(first_data.get("confirm_token", ""));
		if (!issued.is_empty()) {
			options["confirm_token"] = issued;
			first = host->call_tool_ex(session, p_name, args, options);
		} else {
			const Dictionary request = host->request_confirmation(session, p_name, args, false);
			if (bool(request.get("ok", false))) {
				const Dictionary data = request.get("data", Dictionary());
				options["confirm_token"] = String(data.get("token", ""));
				first = host->call_tool_ex(session, p_name, args, options);
			}
		}
	}

	return _mcp_tool_result(first);
}

void ExternalServer::_handle_tools_batch(const Variant &p_id, const Dictionary &p_params) {
	const Variant calls_value = p_params.get("calls", Variant());
	if (calls_value.get_type() != Variant::ARRAY) {
		_send_error(p_id, -32602, "params.calls must be an array");
		return;
	}
	const Array calls = calls_value;
	constexpr int kMaxBatchCalls = 32;
	if (calls.size() > kMaxBatchCalls) {
		_send_error(p_id, -32602, "params.calls exceeds 32 entries");
		return;
	}
	Array results;
	for (int i = 0; i < calls.size(); i++) {
		Dictionary entry;
		if (calls[i].get_type() != Variant::DICTIONARY) {
			entry["index"] = i;
			Dictionary error;
			error["code"] = -32602;
			error["message"] = "call entry must be an object";
			entry["error"] = error;
			results.push_back(entry);
			continue;
		}
		const Dictionary call = calls[i];
		const String name = String(call.get("name", "")).strip_edges();
		entry["index"] = i;
		if (call.has("id")) {
			entry["id"] = call["id"];
		}
		if (name.is_empty()) {
			Dictionary error;
			error["code"] = -32602;
			error["message"] = "call.name is required";
			entry["error"] = error;
			results.push_back(entry);
			continue;
		}
		entry["result"] = _call_tool_mcp(name, call);
		results.push_back(entry);
	}
	Dictionary out;
	out["count"] = results.size();
	out["results"] = results;
	_send_result(p_id, out);
}

void ExternalServer::_handle(const Dictionary &p_request) {
	const Variant id = p_request.get("id", Variant());
	const String method = String(p_request.get("method", ""));
	if (method.is_empty()) {
		_send_error(id, -32600, "method is required");
		return;
	}
	// The cached snapshot result is only valid until the next main-thread
	// request. Invalidate before dispatch so a tool call or tier change can
	// never be observed through an older snapshot.
	if (method != "agent/snapshot") {
		_invalidate_snapshot_result();
	}
	if (method == "initialize") {
		_handle_initialize(id, p_request.get("params", Dictionary()));
		return;
	}
	if (_requires_auth() && !_is_authorized(current_connection_id)) {
		_send_error(id, -32001, "initialize with params.token first");
		return;
	}
	if (method == "notifications/initialized") {
		return;
	}
	if (method == "ping") {
		if (id.get_type() != Variant::NIL) {
			// Liveness probe doubles as protocol negotiation (B4): clients learn
			// the wire version and the state schema before issuing any call.
			Dictionary pong;
			pong["protocol_version"] = PROTOCOL_VERSION;
			pong["state_schema"] = STATE_SCHEMA;
			_send_result(id, pong);
		}
		return;
	}
	if (method == "tools/list") {
		_handle_tools_list(id);
		return;
	}
	if (method == "tools/call") {
		// F5: audit trail for every tool call that came in over the local bridge.
		// Written to stderr rather than print_line(): the editor's in-memory log ring
		// (logs.query / logs.clear) must contain only what the session itself logged,
		// otherwise every bridge call would re-populate a cleared log (g32).
		const Dictionary call_params = p_request.get("params", Dictionary());
		const String *client = connection_clients.getptr(current_connection_id);
		const CharString audit_client = (client != nullptr ? *client : String("anonymous")).utf8();
		const CharString audit_tool = String(call_params.get("name", "")).utf8();
		fprintf(stderr, "AGENT_EXTERNAL_CALL client=%s tool=%s\n", audit_client.get_data(), audit_tool.get_data());
		fflush(stderr);
		_handle_tools_call(id, call_params);
		return;
	}
	if (method == "tools/batch") {
		_handle_tools_batch(id, p_request.get("params", Dictionary()));
		return;
	}
	if (method == "agent/snapshot") {
		const Dictionary snapshot = host->get_snapshot();
		const String tools_json = host->get_tools_json();
		Dictionary rest = snapshot;
		rest.erase("capabilities");
		rest.erase("tools");
		bool compact = true;
		const Variant params_value = p_request.get("params", Variant());
		if (params_value.get_type() == Variant::DICTIONARY) {
			const Dictionary params = params_value;
			if (params.has("legacy") && params["legacy"].get_type() == Variant::BOOL && bool(params["legacy"])) {
				compact = false;
			}
			if (params.has("dedupe") && params["dedupe"].get_type() == Variant::BOOL && !bool(params["dedupe"])) {
				compact = false;
			}
		}
		const uint64_t started = _now_us();
		_publish_tools_snapshot(tools_json, host->get_tool_cache_generation());
		// Capabilities and tools are the same immutable list. Splice the cached
		// JSON twice instead of walking 105 dictionaries for each key.
		String result_json;
		result_json += "{\"capabilities\":";
		result_json += tools_json;
		result_json += ",\"tools\":";
		result_json += tools_json;
		const String tail = JSON::stringify(rest);
		if (tail.length() > 2) {
			result_json += ",";
			result_json += tail.substr(1, tail.length() - 2);
		}
		result_json += "}";

		String dedup_json;
		// Default shape since G83: one copy of the immutable tool list. The
		// duplicate capabilities field is still available with legacy=true or
		// dedupe=false for clients pinned to the 2.0 snapshot shape.
		dedup_json += "{\"tools\":";
		dedup_json += tools_json;
		dedup_json += ",\"deduped\":true";
		if (tail.length() > 2) {
			dedup_json += ",";
			dedup_json += tail.substr(1, tail.length() - 2);
		}
		dedup_json += "}";
		_publish_snapshot_result(result_json, dedup_json);
		const String &body = compact ? dedup_json : result_json;
		String text;
		text += "{\"jsonrpc\":\"2.0\",\"id\":";
		text += JSON::stringify(id);
		text += ",\"result\":";
		text += body;
		text += "}\n";
		_record(stat_serialize_us, stat_serialize_max_us, _now_us() - started);
		_push_response(text, current_connection_id);
		return;
	}
	if (method == "external/stats") {
		_send_result(id, stats());
		return;
	}
	if (method == "agent/metrics") {
		// S0 observability: read-only timing/counter snapshot (main-thread metrics).
		_send_result(id, host->agent_metrics());
		return;
	}
	if (method == "agent/tools/search") {
		// B2: ranked catalog search preview without loading anything into a turn.
		const Variant search_params = p_request.get("params", Dictionary());
		if (search_params.get_type() != Variant::DICTIONARY) {
			_send_error(id, -32602, "agent/tools/search params must be an object");
			return;
		}
		_send_result(id, host->tool_search_preview(Dictionary(search_params)));
		return;
	}
	if (method == "agent/ui_state") {
		_send_result(id, host->ui_state());
		return;
	}
	if (method == "agent/ui_command") {
		// ui_command can reload client tables, clear caches and drive editor
		// actions. A tool-scoped client must opt in explicitly with the
		// synthetic name "agent.ui_command"; otherwise scope would be
		// bypassable without ever calling tools/call.
		if (!_connection_allows_tool(current_connection_id, "agent.ui_command")) {
			_send_error(id, -32001, "agent/ui_command is not allowed for this client");
			return;
		}
		const Variant params_value = p_request.get("params", Dictionary());
		if (params_value.get_type() != Variant::DICTIONARY) {
			_send_error(id, -32602, "agent/ui_command params must be an object");
			return;
		}
		_send_result(id, host->ui_command(Dictionary(params_value)));
		return;
	}
	if (method == "agent/stats") {
		Dictionary out;
		out["ok"] = true;
		out["version"] = 1;
		Dictionary snapshot = host->get_snapshot();
		const Variant tools_value = snapshot.get("tools", Variant());
		out["tool_count"] = tools_value.get_type() == Variant::ARRAY ? Array(tools_value).size() : 0;
		snapshot.erase("tools");
		snapshot.erase("capabilities");
		snapshot.erase("capability_names");
		out["agent"] = snapshot;
		// Keep the operational view small: no assistant_text, cards, approval
		// arguments or chat message bodies. Those live in ui_state.
		const char *llm_keys[] = {
			"phase", "status", "busy", "step_count", "tool_call_count",
			"prompt_tokens", "completion_tokens", "last_error", "images_sent",
			"images_dropped", "context", "chat_id", "chat_title", "capabilities",
			"trace", "cost", "tool_preferences"
		};
		const Dictionary llm = host->llm_state();
		Dictionary llm_stats;
		for (const char *key : llm_keys) {
			if (llm.has(key)) {
				llm_stats[key] = llm[key];
			}
		}
		out["llm"] = llm_stats;
		const Dictionary chats = host->llm_chats();
		const Variant chat_list = chats.get("chats", Variant());
		Dictionary chat_stats;
		chat_stats["count"] = chat_list.get_type() == Variant::ARRAY ? Array(chat_list).size() : 0;
		chat_stats["active_id"] = chats.get("active_id", String());
		chat_stats["active_title"] = chats.get("active_title", String());
		out["chats"] = chat_stats;
		out["external"] = stats();
		_send_result(id, out);
		return;
	}
	if (method == "agent/subscribe") {
		_handle_agent_subscribe(id, p_request.get("params", Dictionary()));
		return;
	}
	if (method == "agent/unsubscribe") {
		_handle_agent_unsubscribe(id);
		return;
	}
	_send_error(id, -32601, "unknown method " + method);
}

// Requests a client may make while the main thread is stuck inside a blocking
// tool. All of them only read snapshots the host already holds, so answering
// them cannot interleave with the tool that is running.
static bool _readonly_request(const Dictionary &p_request) {
	const String method = String(p_request.get("method", ""));
	return method == "agent/ui_state" || method == "agent/stats" || method == "agent/metrics" || method == "agent/tools/search" ||
			method == "external/stats" || method == "ping";
}

void ExternalServer::poll(bool p_readonly) {
	if (!listening_flag.load()) {
		return;
	}
	const uint64_t frame_started = _now_us();
	// current_connection_id is how every response finds its client. A read-only
	// poll runs inside a tool that the outer poll is still executing, so this
	// function must never leave its own connection id behind: the outer response
	// would then be sent to whichever client asked for a liveness probe.
	const uint64_t outer_connection_id = current_connection_id;
	while (true) {
		QueuedRequest request;
		{
			std::lock_guard<std::mutex> lock(queue_mutex);
			if (requests.empty()) {
				break;
			}
			if (p_readonly && !_readonly_request(requests.front().request)) {
				// The main thread is inside a tool that blocks (a long exec.run).
				// Serving the read-only probes keeps the client able to tell "still
				// working" from "editor died"; everything else stays queued for the
				// next real frame.
				break;
			}
			// Set while holding the queue lock: the IO thread checks the queue
			// and this flag together before answering tools/list itself.
			// A read-only poll runs nested inside a tool that the outer poll is
			// executing; the flag is already set and must stay set, otherwise the
			// IO thread starts serving fast paths against a busy main thread.
			if (!p_readonly) {
				main_inflight.store(1, std::memory_order_release);
			}
			request = requests.front();
			requests.pop_front();
		}
		const uint64_t enqueued_us = request.enqueued_us;
		const uint64_t started = _now_us();
		_record(stat_queue_wait_us, stat_queue_wait_max_us, started >= enqueued_us ? started - enqueued_us : 0);
		if (request.internal) {
			if (String(request.request.get("method", "")) == "external/disconnect") {
				const String session_id = _connection_session(request.connection_id);
				connection_state.erase(request.connection_id);
				if (!session_id.is_empty()) {
					host->close_session(session_id);
				}
			} else {
				// Fast-path workspace.read bookkeeping. It must never be accepted
				// from a client, so it is dispatched here rather than in _handle().
				_invalidate_snapshot_result();
				host->complete_external_read(request.request.get("params", Dictionary()));
			}
		} else {
			// Only tool execution can fall back to the default session. A queued
			// tool request from a connection that disconnected while waiting must
			// not run against another client's session. Discovery/heartbeat methods
			// stay connection-state-free for raw clients. tools/batch is included
			// because it executes a nested tools/call for every entry.
			const String request_method = String(request.request.get("method", ""));
			if ((request_method == "tools/call" || request_method == "tools/call_batch" ||
						request_method == "tools/batch") &&
					(!connection_state.has(request.connection_id) || !_is_authorized(request.connection_id))) {
				main_inflight.store(0, std::memory_order_release);
				continue;
			}
			current_connection_id = request.connection_id;
			_handle(request.request);
			current_connection_id = outer_connection_id;
		}
		// Leave the flag owned by the outer poll: this call is nested inside it.
		if (!p_readonly) {
			main_inflight.store(0, std::memory_order_release);
		}
		_record(stat_dispatch_us, stat_dispatch_max_us, _now_us() - started);
		if (p_readonly) {
			// One probe per call: the caller is inside a blocking tool and must get
			// back to its wait loop within a few milliseconds.
			break;
		}
		if (_now_us() - frame_started >= 4000) {
			break;
		}
	}
	_push_events();
}

Dictionary ExternalServer::reload_clients(const Dictionary &p_clients) {
	Dictionary out;
	if (client_tokens.is_empty()) {
		out["ok"] = false;
		out["code"] = "not_configured";
		out["message"] = "external bridge is not using a client token table";
		return out;
	}
	if (p_clients.is_empty()) {
		out["ok"] = false;
		out["code"] = "invalid_params";
		out["message"] = "client token table must contain at least one client";
		return out;
	}

	HashMap<String, String> new_client_tokens;
	HashMap<String, String> new_client_ids;
	HashMap<String, ClientPolicy> new_client_policies;
	HashSet<String> seen_ids;
	HashSet<String> seen_tokens;
	const Array ids = p_clients.keys();
	for (int i = 0; i < ids.size(); i++) {
		const String client_id = String(ids[i]).strip_edges();
		ClientPolicy policy;
		String policy_error;
		if (!_parse_client_policy(p_clients[ids[i]], policy, policy_error)) {
			out["ok"] = false;
			out["code"] = "invalid_params";
			out["message"] = policy_error;
			return out;
		}
		if (client_id.is_empty() || policy.token.is_empty()) {
			out["ok"] = false;
			out["code"] = "invalid_params";
			out["message"] = "client id and token must be non-empty";
			return out;
		}
		if (seen_ids.has(client_id)) {
			out["ok"] = false;
			out["code"] = "invalid_params";
			out["message"] = "duplicate client id";
			return out;
		}
		seen_ids.insert(client_id);
		if (remote_bind && policy.token.length() < 16) {
			out["ok"] = false;
			out["code"] = "invalid_params";
			out["message"] = "remote bind requires every client token to be at least 16 characters";
			return out;
		}
		if (seen_tokens.has(policy.token)) {
			out["ok"] = false;
			out["code"] = "invalid_params";
			out["message"] = "duplicate client token";
			return out;
		}
		seen_tokens.insert(policy.token);
		new_client_tokens.insert(client_id, policy.token);
		new_client_ids.insert(policy.token, client_id);
		new_client_policies.insert(client_id, policy);
	}

	HashSet<String> old_ids;
	for (const KeyValue<String, String> &E : client_tokens) {
		old_ids.insert(E.key);
	}
	HashSet<String> new_ids;
	for (const KeyValue<String, String> &E : new_client_tokens) {
		new_ids.insert(E.key);
	}
	int added = 0;
	int removed = 0;
	for (const KeyValue<String, String> &E : new_client_tokens) {
		if (!old_ids.has(E.key)) {
			added++;
		}
	}
	for (const KeyValue<String, String> &E : client_tokens) {
		if (!new_ids.has(E.key)) {
			removed++;
		}
	}

	Array revoked;
	const int64_t now_seconds = _now_unix_seconds();
	{
		std::lock_guard<std::mutex> auth_lock(auth_mutex);
		Vector<uint64_t> to_revoke;
		for (const KeyValue<uint64_t, String> &E : connection_tokens) {
			const String *new_client_id = new_client_ids.getptr(E.value);
			const String *old_client_id = connection_clients.getptr(E.key);
			// Revoke when the token disappeared or when the same token now maps
			// to a different client id; otherwise the connection would keep an
			// identity that is no longer in the configured table.
			if (new_client_id == nullptr || old_client_id == nullptr || *old_client_id != *new_client_id) {
				to_revoke.push_back(E.key);
				continue;
			}
			const ClientPolicy *next_policy = new_client_policies.getptr(*new_client_id);
			if (next_policy == nullptr ||
					(next_policy->expires_at > 0 && now_seconds >= next_policy->expires_at)) {
				to_revoke.push_back(E.key);
				continue;
			}
			ClientPolicy live = *next_policy;
			live.token = String();
			connection_policies[E.key] = live;
		}
		for (uint64_t connection_id : to_revoke) {
			authorized_connections.erase(connection_id);
			connection_clients.erase(connection_id);
			connection_tokens.erase(connection_id);
			connection_policies.erase(connection_id);
			revoked.push_back(int64_t(connection_id));
		}
	}

	client_tokens = new_client_tokens;
	client_ids_by_token = new_client_ids;
	client_policies = new_client_policies;
	out["ok"] = true;
	out["configured"] = client_tokens.size();
	out["added"] = added;
	out["removed"] = removed;
	out["revoked_connections"] = revoked.size();
	out["revoked"] = revoked;
	return out;
}

Dictionary ExternalServer::stats() const {
	Dictionary out;
	out["listening"] = listening_flag.load();
	out["bind"] = bind_address;
	out["remote"] = remote_bind;
	out["remote_auth"] = remote_bind ? String("token_tls") : String("none");
	out["auth_required"] = _requires_auth();
	out["client_auth"] = !client_tokens.is_empty();
	out["configured_clients"] = client_tokens.size();
	int scoped_clients = 0;
	int quota_overrides = 0;
	int expired_clients = 0;
	const int64_t now_seconds = _now_unix_seconds();
	for (const KeyValue<String, ClientPolicy> &E : client_policies) {
		if (!E.value.all_tools) {
			scoped_clients++;
		}
		if (E.value.quota_limit > 0) {
			quota_overrides++;
		}
		if (E.value.expires_at > 0 && now_seconds >= E.value.expires_at) {
			expired_clients++;
		}
	}
	out["client_scope_restricted"] = scoped_clients;
	out["client_quota_overrides"] = quota_overrides;
	out["expired_clients"] = expired_clients;
	{
		Dictionary active_clients;
		for (const KeyValue<String, String> &E : client_tokens) {
			active_clients[E.key] = 0;
		}
		std::lock_guard<std::mutex> auth_lock(auth_mutex);
		for (const KeyValue<uint64_t, String> &E : connection_clients) {
			if (active_clients.has(E.value)) {
				active_clients[E.value] = int(active_clients[E.value]) + 1;
			}
		}
		out["clients"] = active_clients;
	}
	Ref<TLSOptions> options = _current_tls_options();
	out["tls"] = options.is_valid();
	out["mtls"] = options.is_valid() && options->requires_client_auth();
	out["persistent_quota"] = !quota_file.is_empty();
	out["quota_limit"] = quota_limit;
	out["quota_window_seconds"] = quota_window_seconds;
	out["quota_dimension"] = !client_tokens.is_empty() ? String("client") : (token.is_empty() ? String("anonymous") : String("token"));
	{
		std::lock_guard<std::mutex> lock(quota_mutex);
		out["quota_buckets"] = quota_buckets.size();
		out["quota_recovered"] = quota_recovered;
	}
	out["connection_id"] = int64_t(active_connection.load());
	out["connections"] = int64_t(active_connection_count.load());
	out["peak_connections"] = int64_t(stat_peak_connections.load());
	int subscribed_count = 0;
	int session_count = 0;
	for (const KeyValue<uint64_t, ConnectionState> &E : connection_state) {
		if (E.value.subscribed) {
			subscribed_count++;
		}
		if (!E.value.session_id.is_empty()) {
			session_count++;
		}
	}
	out["subscribed_connections"] = subscribed_count;
	out["isolated_sessions"] = session_count;
	out["requests"] = int64_t(stat_requests.load());
	out["responses"] = int64_t(stat_responses.load());
	out["parse_errors"] = int64_t(stat_parse_errors.load());
	out["bytes_in"] = int64_t(stat_bytes_in.load());
	out["bytes_out"] = int64_t(stat_bytes_out.load());
	out["parse_us_total"] = int64_t(stat_parse_us.load());
	out["parse_us_max"] = int64_t(stat_parse_max_us.load());
	out["queue_wait_us_total"] = int64_t(stat_queue_wait_us.load());
	out["queue_wait_us_max"] = int64_t(stat_queue_wait_max_us.load());
	out["dispatch_us_total"] = int64_t(stat_dispatch_us.load());
	out["dispatch_us_max"] = int64_t(stat_dispatch_max_us.load());
	out["serialize_us_total"] = int64_t(stat_serialize_us.load());
	out["serialize_us_max"] = int64_t(stat_serialize_max_us.load());
	out["write_us_total"] = int64_t(stat_write_us.load());
	out["write_us_max"] = int64_t(stat_write_max_us.load());
	out["write_busy"] = int64_t(stat_write_busy.load());
	out["pending_output_bytes"] = int64_t(stat_pending_output.load());
	out["deferred_output_bytes"] = int64_t(stat_deferred_output.load());
	out["input_backpressure"] = int64_t(stat_input_backpressure.load());
	out["rate_limited_requests"] = int64_t(stat_rate_limited_requests.load());
	out["persisted_rate_limited_requests"] = int64_t(stat_persisted_rate_limited.load());
	out["rejected_connections"] = int64_t(stat_rejected_connections.load());
	out["slow_client_disconnects"] = int64_t(stat_slow_client_disconnects.load());
	{
		std::lock_guard<std::mutex> lock(queue_mutex);
		out["queued_requests"] = int64_t(requests.size());
		out["queued_responses"] = int64_t(responses.size());
	}
	return out;
}

} // namespace agent
