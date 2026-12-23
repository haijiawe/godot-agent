/**************************************************************************/
/*  runtime_manager.cpp                                                   */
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

#include "runtime/runtime_manager.h"

#include "agent_host.h"
#include "logs/log_tail.h"
#include "project/acceptance.h"
#include "runtime/runtime_server.h"

#include "core/agent_metrics.h"
#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "core/io/tcp_server.h"
#include "core/object_inspect_util.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/poll_wait.h"
#include "core/variant/array.h"
#include "servers/display/display_server.h"

namespace agent {

namespace {

constexpr int64_t MAX_RUNTIME_INCOMING_BYTES = 64 * 1024 * 1024;
// A2: how long one runtime.wait call may hold the main thread before it returns
// status="running" + wait_id. Short waits (a few frames, a fast property flip)
// still complete inline; a long wait no longer freezes the editor for up to 60 s.
constexpr uint64_t RUNTIME_WAIT_INLINE_MS = 800;
// An abandoned wait job releases its remote handles and is forgotten after this.
constexpr uint64_t RUNTIME_WAIT_JOB_TTL_MS = 120000;

bool _cmdline_has(const String &p_flag) {
	const List<String> args = OS::get_singleton()->get_cmdline_args();
	for (const String &arg : args) {
		if (arg == p_flag) {
			return true;
		}
	}
	return false;
}

String _cmdline_value(const String &p_prefix) {
	const List<String> args = OS::get_singleton()->get_cmdline_args();
	for (const String &arg : args) {
		if (arg.begins_with(p_prefix)) {
			return arg.substr(p_prefix.length());
		}
	}
	return String();
}

Dictionary _recording_info(const String &p_path, int p_fps) {
	Dictionary info;
	info["path"] = p_path;
	info["fps"] = p_fps;
	info["absolute_path"] = ProjectSettings::get_singleton()->globalize_path(p_path);
	const String absolute = info["absolute_path"];
	const String extension = p_path.get_extension().to_lower();
	bool exists = false;
	int64_t bytes = 0;
	int frame_count = 0;
	if (extension == "avi") {
		exists = FileAccess::exists(absolute);
		if (exists) {
			Ref<FileAccess> file = FileAccess::open(absolute, FileAccess::READ);
			if (file.is_valid()) {
				bytes = int64_t(file->get_length());
			}
		}
	} else if (extension == "png") {
		const String base = absolute.get_basename();
		for (int i = 0; i < 100000; i++) {
			const String frame_path = base + String::num_int64(i).pad_zeros(8) + ".png";
			if (!FileAccess::exists(frame_path)) {
				break;
			}
			frame_count++;
			Ref<FileAccess> file = FileAccess::open(frame_path, FileAccess::READ);
			if (file.is_valid()) {
				bytes += int64_t(file->get_length());
			}
		}
		const String wav_path = base + ".wav";
		if (FileAccess::exists(wav_path)) {
			Ref<FileAccess> file = FileAccess::open(wav_path, FileAccess::READ);
			if (file.is_valid()) {
				bytes += int64_t(file->get_length());
			}
		}
		exists = frame_count > 0;
	}
	info["exists"] = exists;
	info["bytes"] = bytes;
	if (extension == "png") {
		info["frame_count"] = frame_count;
	}
	return info;
}

bool _json_value_matches(const Variant &p_actual, const Variant &p_expected) {
	if (p_expected.get_type() == Variant::DICTIONARY) {
		if (p_actual.get_type() != Variant::DICTIONARY) {
			return false;
		}
		const Dictionary expected = p_expected;
		const Dictionary actual = p_actual;
		for (const KeyValue<Variant, Variant> &E : expected) {
			if (!actual.has(E.key) || !_json_value_matches(actual[E.key], E.value)) {
				return false;
			}
		}
		return true;
	}
	if (p_expected.get_type() == Variant::ARRAY) {
		if (p_actual.get_type() != Variant::ARRAY) {
			return false;
		}
		const Array expected = p_expected;
		const Array actual = p_actual;
		if (expected.size() != actual.size()) {
			return false;
		}
		for (int i = 0; i < expected.size(); i++) {
			if (!_json_value_matches(actual[i], expected[i])) {
				return false;
			}
		}
		return true;
	}
	const bool expected_number = p_expected.get_type() == Variant::INT || p_expected.get_type() == Variant::FLOAT;
	const bool actual_number = p_actual.get_type() == Variant::INT || p_actual.get_type() == Variant::FLOAT;
	if (expected_number && actual_number) {
		const double actual_value = double(p_actual);
		const double expected_value = double(p_expected);
		const double delta = actual_value - expected_value;
		return delta <= 0.000001 && delta >= -0.000001;
	}
	const bool expected_string = p_expected.get_type() == Variant::STRING || p_expected.get_type() == Variant::STRING_NAME;
	const bool actual_string = p_actual.get_type() == Variant::STRING || p_actual.get_type() == Variant::STRING_NAME;
	if (expected_string && actual_string) {
		return String(p_actual) == String(p_expected);
	}
	return p_actual == p_expected;
}

} // namespace

RuntimeManager::RuntimeManager(AgentHost *p_host) :
		host(p_host) {
}

RuntimeManager::~RuntimeManager() {
	shutdown();
}

void RuntimeManager::initialize() {
	_parse_endpoint_args();
	// Publish the wait-job gauge even before the first runtime.wait, so the
	// metrics snapshot always reports how many resumable waits are live.
	_update_wait_job_gauge();
}

void RuntimeManager::_parse_endpoint_args() {
	const String port_text = _cmdline_value("--agent-runtime-port=");
	const String token = _cmdline_value("--agent-runtime-token=");
	const String run_id = _cmdline_value("--agent-run-id=");
	if (port_text.is_empty() || token.is_empty() || run_id.is_empty()) {
		return;
	}
	const int port = port_text.to_int();
	if (port <= 0 || port > 65535) {
		return;
	}
	endpoint = memnew(GameEndpoint(host));
	if (endpoint == nullptr) {
		return;
	}
	if (!endpoint->start(port, token, run_id)) {
		WARN_PRINT("agent: cannot start game runtime endpoint on port " + port_text);
		memdelete(endpoint);
		endpoint = nullptr;
		return;
	}
	print_line("AGENT_RUNTIME_LISTENING port=" + port_text + " run_id=" + run_id);
}

void RuntimeManager::on_frame() {
	if (endpoint != nullptr) {
		endpoint->poll();
	}
	if (!wait_jobs.is_empty()) {
		const uint64_t now = Time::get_singleton()->get_ticks_msec();
		Vector<String> expired;
		for (const KeyValue<String, WaitJob *> &E : wait_jobs) {
			if (now > E.value->touched_ms + RUNTIME_WAIT_JOB_TTL_MS) {
				expired.push_back(E.key);
			}
		}
		for (int i = 0; i < expired.size(); i++) {
			WaitJob **slot = wait_jobs.getptr(expired[i]);
			if (slot == nullptr || *slot == nullptr) {
				continue;
			}
			WaitJob *job = *slot;
			Run **run_slot = runs.getptr(job->run_id);
			Run *run = run_slot != nullptr ? *run_slot : nullptr;
			const bool alive = run != nullptr && !run->has_exit_code && run->pid > 0 &&
					run->peer.is_valid() && OS::get_singleton()->is_process_running(run->pid);
			_wait_job_finish(job, alive ? run : nullptr, alive);
		}
	}
}

int RuntimeManager::_find_free_port() {
	Ref<TCPServer> probe;
	probe.instantiate();
	if (probe.is_valid()) {
		const Error err = probe->listen(0, IPAddress("127.0.0.1"));
		if (err == OK) {
			const int port = probe->get_local_port();
			probe->stop();
			if (port > 0) {
				return port;
			}
		}
	}
	return 42000 + int(OS::get_singleton()->get_ticks_usec() % 20000);
}

String RuntimeManager::_new_run_id() {
	run_counter++;
	return "run_" + String::num_int64(int64_t(OS::get_singleton()->get_ticks_usec())) + "_" + String::num_int64(int64_t(run_counter));
}

String RuntimeManager::_new_token() {
	const uint64_t now = OS::get_singleton()->get_ticks_usec();
	return String::num_int64(int64_t(now)) + String::num_int64(int64_t(now >> 17)) + String::num_int64(int64_t(run_counter));
}

void RuntimeManager::_connect_endpoint(Run &p_run) {
	if (p_run.peer.is_valid()) {
		const StreamPeerSocket::Status status = p_run.peer->get_status();
		if (status == StreamPeerSocket::STATUS_CONNECTED || status == StreamPeerSocket::STATUS_CONNECTING) {
			return;
		}
		// A failed or closed peer is never reusable. Drop it so the next request
		// can reconnect to a game endpoint that started after the first attempt.
		p_run.peer.unref();
		p_run.incoming.clear();
	}
	p_run.peer.instantiate();
	if (p_run.peer.is_null()) {
		return;
	}
	p_run.peer->connect_to_host(IPAddress("127.0.0.1"), p_run.port);
	p_run.peer->poll();
}

bool RuntimeManager::_request(Run &p_run, const String &p_method, const Dictionary &p_params, Dictionary &r_response, int p_timeout_ms) {
	ScopedMetricTimer metric_timer("runtime_request_ms");
	const uint64_t deadline = Time::get_singleton()->get_ticks_msec() + uint64_t(p_timeout_ms);
	_connect_endpoint(p_run);
	if (p_run.peer.is_null()) {
		return false;
	}

	// connect_to_host() is non-blocking on Godot's TCP socket. Wait for the
	// connection before writing, otherwise the first request is silently lost.
	int connect_spin = 0;
	while (p_run.peer.is_valid() && Time::get_singleton()->get_ticks_msec() < deadline) {
		const StreamPeerSocket::Status status = p_run.peer->get_status();
		if (status == StreamPeerSocket::STATUS_CONNECTED) {
			break;
		}
		if (status == StreamPeerSocket::STATUS_ERROR || status == StreamPeerSocket::STATUS_NONE) {
			p_run.peer.unref();
			p_run.incoming.clear();
			return false;
		}
		p_run.peer->poll();
		// Short spin first: a local game endpoint usually connects within a few
		// hundred microseconds; sleeping a full millisecond on every turn was pure
		// added latency. Back off to 1 ms only when the peer is really slow.
		OS::get_singleton()->delay_usec(connect_spin < 16 ? 100 : 1000);
		connect_spin++;
	}
	if (p_run.peer.is_null() || p_run.peer->get_status() != StreamPeerSocket::STATUS_CONNECTED) {
		return false;
	}

	// Measure the request/response round trip, not TCP connect time.
	const uint64_t request_started = Time::get_singleton()->get_ticks_usec();
	const uint64_t request_id = p_run.next_request_id++;
	Dictionary request;
	request["id"] = int64_t(request_id);
	request["token"] = p_run.token;
	request["method"] = p_method;
	request["params"] = p_params;
	const String line = JSON::stringify(request) + "\n";
	const CharString utf8 = line.utf8();
	const Error send_error = p_run.peer->put_data(reinterpret_cast<const uint8_t *>(utf8.get_data()), utf8.length());
	if (send_error != OK) {
		p_run.peer.unref();
		p_run.incoming.clear();
		return false;
	}

	int response_spin = 0;
	while (Time::get_singleton()->get_ticks_msec() < deadline) {
		p_run.peer->poll();
		const StreamPeerSocket::Status status = p_run.peer->get_status();
		if (status == StreamPeerSocket::STATUS_ERROR || status == StreamPeerSocket::STATUS_NONE) {
			p_run.peer.unref();
			p_run.incoming.clear();
			return false;
		}
		const int available = p_run.peer->get_available_bytes();
		if (available > 0) {
			Vector<uint8_t> bytes;
			bytes.resize(available);
			int received = 0;
			const Error err = p_run.peer->get_partial_data(bytes.ptrw(), available, received);
			if (err == OK && received > 0) {
				p_run.incoming.append_array(bytes.slice(0, received));
			}
		}
		if (int64_t(p_run.incoming.size()) > MAX_RUNTIME_INCOMING_BYTES) {
			p_run.peer.unref();
			p_run.incoming.clear();
			return false;
		}
		while (true) {
			int newline = -1;
			for (int i = 0; i < p_run.incoming.size(); i++) {
				if (p_run.incoming[i] == '\n') {
					newline = i;
					break;
				}
			}
			if (newline < 0) {
				break;
			}
			const Vector<uint8_t> line_bytes = p_run.incoming.slice(0, newline);
			p_run.incoming = p_run.incoming.slice(newline + 1);
			const String response_text = String::utf8(reinterpret_cast<const char *>(line_bytes.ptr()), line_bytes.size()).strip_edges();
			const Variant parsed = JSON::parse_string(response_text);
			if (parsed.get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary response = parsed;
			if (!response.has("id") || uint64_t(int64_t(response["id"])) != request_id) {
				// A timed-out request can leave its answer in the socket. Never
				// let that stale answer satisfy the next request.
				continue;
			}
			r_response = response;
			const int64_t elapsed = int64_t(Time::get_singleton()->get_ticks_usec() - request_started);
			if (p_method == "runtime.capture") {
				capture_us.push_back(elapsed);
				if (capture_us.size() > 256) {
					capture_us.remove_at(0);
				}
			} else {
				rtt_us.push_back(elapsed);
				if (rtt_us.size() > 256) {
					rtt_us.remove_at(0);
				}
			}
			return true;
		}
		// Adaptive backoff: 100 us for the first 2 ms (a local game answers a state
		// probe well inside that), then 500 us for another ~8 ms, then 1 ms.
		OS::get_singleton()->delay_usec(response_spin < 20 ? 100 : (response_spin < 36 ? 500 : 1000));
		response_spin++;
	}
	return false;
}

void RuntimeManager::_poll_process(Run &p_run) {
	if (p_run.pid <= 0) {
		return;
	}
	if (OS::get_singleton()->is_process_running(p_run.pid)) {
		return;
	}
	if (!p_run.has_exit_code) {
		p_run.exit_code = OS::get_singleton()->get_process_exit_code(p_run.pid);
		p_run.has_exit_code = true;
	}
	if (p_run.status != "stopped") {
		p_run.status = p_run.stop_requested ? "stopped" : "exited";
	}
	p_run.peer.unref();
}

bool RuntimeManager::_log_contains(const Array &p_logs, const String &p_marker) const {
	if (p_marker.is_empty()) {
		return false;
	}
	for (int i = 0; i < p_logs.size(); i++) {
		if (String(p_logs[i]).find(p_marker) >= 0) {
			return true;
		}
	}
	return false;
}

ToolResult RuntimeManager::_start(const String &p_scene, int64_t p_timeout_ms, const String &p_ready_marker, const Array &p_extra_args, const String &p_session_id) {
	String scene_path = p_scene.strip_edges();
	if (scene_path.is_empty()) {
		const Variant main_scene = ProjectSettings::get_singleton()->get_setting("application/run/main_scene");
		if (main_scene.get_type() == Variant::STRING) {
			scene_path = String(main_scene);
		}
	}
	if (scene_path.is_empty() && host != nullptr) {
		// The agent may have rewritten res://project.godot as text; the game
		// process reads the file, not the editor's stale ProjectSettings.
		scene_path = acceptance_project_main_scene(host->project_root_path());
	}
	if (scene_path.is_empty()) {
		return ToolResult::failure("precondition_failed", "no scene was supplied and application/run/main_scene is empty");
	}
	const PathResolution resolved = host->get_path_sandbox().resolve(scene_path);
	if (!resolved.ok) {
		return ToolResult::failure(resolved.error_code, resolved.error_message);
	}
	if (!FileAccess::exists(resolved.absolute)) {
		return ToolResult::failure("not_found", "scene file does not exist");
	}
	const String project_root = host->project_root_path();
	if (project_root.is_empty()) {
		return ToolResult::failure("project_not_found", "project root is not available");
	}

	const int port = _find_free_port();
	Run *run = memnew(Run);
	run->run_id = _new_run_id();
	run->session_id = p_session_id;
	run->port = port;
	run->token = _new_token();
	run->scene = resolved.logical;
	run->ready_marker = p_ready_marker;
	run->timeout_ms = p_timeout_ms;
	run->started_ms = Time::get_singleton()->get_ticks_msec();
	const String log_logical = "user://agent_runs/" + run->run_id + "/game.log";
	run->log_path = ProjectSettings::get_singleton()->globalize_path(log_logical);
	Ref<DirAccess> log_dir = DirAccess::create(DirAccess::ACCESS_FILESYSTEM);
	if (log_dir.is_valid()) {
		log_dir->make_dir_recursive(run->log_path.get_base_dir());
	}

	String exe = OS::get_singleton()->get_executable_path();
	if (exe.ends_with(".console.exe")) {
		exe = exe.substr(0, exe.length() - 12) + ".exe";
	}
	List<String> args;
	args.push_back("--path");
	args.push_back(project_root);
	args.push_back("--agent-runtime-port=" + String::num_int64(port));
	args.push_back("--agent-run-id=" + run->run_id);
	args.push_back("--agent-runtime-token=" + run->token);
	args.push_back("--log-file");
	args.push_back(run->log_path);
	if (_cmdline_has("--headless") || (DisplayServer::get_singleton() != nullptr && DisplayServer::get_singleton()->get_name() == "headless")) {
		args.push_back("--headless");
	}
	for (int i = 0; i < p_extra_args.size(); i++) {
		args.push_back(String(p_extra_args[i]));
	}
	args.push_back(resolved.logical);

	ProcessID pid = 0;
	const Error err = OS::get_singleton()->create_process(exe, args, &pid);
	Dictionary data;
	data["run_id"] = run->run_id;
	data["pid"] = int64_t(pid);
	data["port"] = port;
	data["scene"] = resolved.logical;
	data["started_at_ms"] = int64_t(run->started_ms);
	data["ready_marker"] = run->ready_marker;
	if (err != OK) {
		memdelete(run);
		return ToolResult::failure("process_failed", "cannot start the Godot process", data);
	}
	run->pid = pid;
	runs.insert(run->run_id, run);
	data["status"] = "starting";
	return ToolResult::success(data);
}

ToolResult RuntimeManager::_query(const String &p_run_id, bool p_capture, bool p_stop) {
	Run **run_slot = runs.getptr(p_run_id);
	Run *run = run_slot != nullptr ? *run_slot : nullptr;
	if (run == nullptr) {
		Dictionary data;
		data["run_id"] = p_run_id;
		return ToolResult::failure("run_not_found", "unknown runtime run_id", data);
	}
	ToolResult result;
	result.warnings = Array();
	_poll_process(*run);

	const uint64_t now = Time::get_singleton()->get_ticks_msec();
	const int64_t elapsed = int64_t(now - run->started_ms);
	if (run->timeout_ms > 0 && elapsed > run->timeout_ms && !run->timeout_reported && OS::get_singleton()->is_process_running(run->pid)) {
		run->timeout_reported = true;
		run->status = "timeout";
		result.warnings.push_back("timeout_reached");
	}

	String logs_source = "log_file_missing";
	bool logs_truncated = false;
	Array logs;
	const bool process_running = OS::get_singleton()->is_process_running(run->pid);

	if (process_running && run->status == "starting") {
		Dictionary ready_response;
		if (_request(*run, "runtime.ready", Dictionary(), ready_response, 250)) {
			const Variant body = ready_response.get("data", Variant());
			if (body.get_type() == Variant::DICTIONARY) {
				const Dictionary ready_data = body;
				if (bool(ready_data.get("ready", false))) {
					run->endpoint_ready = true;
					run->status = "ready";
				}
			}
		}
	}

	if (process_running) {
		Dictionary logs_response;
		if (_request(*run, "runtime.logs", Dictionary(), logs_response, 250)) {
			if (bool(logs_response.get("ok", false))) {
				const Variant body = logs_response.get("data", Variant());
				if (body.get_type() == Variant::DICTIONARY) {
					const Dictionary logs_data = body;
					const Variant endpoint_lines = logs_data.get("lines", Variant());
					if (endpoint_lines.get_type() == Variant::ARRAY) {
						logs = endpoint_lines;
						logs_source = "endpoint";
						logs_truncated = bool(logs_data.get("truncated", false));
					}
				}
			}
		}
	}

	// Only touch the log file when the endpoint could not provide the tail.
	// runtime.capture / runtime.object can otherwise turn every query into an
	// O(log file size) read that is immediately overwritten by the endpoint.
	if (logs.is_empty()) {
		bool exists = false;
		logs = read_last_lines(run->log_path, 200, 8 * 1024 * 1024, logs_truncated, exists);
		logs_source = exists ? "log_file" : "log_file_missing";
	}

	run->last_logs = logs;
	run->last_logs_source = logs_source;
	if (logs_source != "endpoint" && logs_source != "log_file") {
		result.warnings.push_back("logs_fallback=" + logs_source);
	}
	if (run->status != "exited" && run->status != "stopped" && run->status != "timeout") {
		if (_log_contains(logs, run->ready_marker)) {
			run->status = "ready";
		}
	}

	if (p_stop) {
		Dictionary release_response;
		_request(*run, "runtime.release_all", Dictionary(), release_response, 500);
		Dictionary quit_response;
		_request(*run, "runtime.quit", Dictionary(), quit_response, 800);
		const uint64_t stop_deadline = Time::get_singleton()->get_ticks_msec() + 2000;
		while (OS::get_singleton()->is_process_running(run->pid) && Time::get_singleton()->get_ticks_msec() < stop_deadline) {
			OS::get_singleton()->delay_usec(20000);
		}
		if (OS::get_singleton()->is_process_running(run->pid)) {
			OS::get_singleton()->kill(run->pid);
			result.warnings.push_back("forced_kill");
			const uint64_t kill_deadline = Time::get_singleton()->get_ticks_msec() + 1000;
			while (OS::get_singleton()->is_process_running(run->pid) && Time::get_singleton()->get_ticks_msec() < kill_deadline) {
				OS::get_singleton()->delay_usec(20000);
			}
		}
		run->stop_requested = true;
		_poll_process(*run);
		if (run->has_exit_code) {
			run->status = "stopped";
		}
	}

	if (p_capture && run->status == "ready") {
		Dictionary capture_response;
		if (_request(*run, "runtime.capture", Dictionary(), capture_response, 3000)) {
			if (bool(capture_response.get("ok", false))) {
				const Variant body = capture_response.get("data", Variant());
				if (body.get_type() == Variant::DICTIONARY) {
					run->screenshot = body;
				}
			} else {
				Dictionary shot;
				shot["code"] = capture_response.get("code", "unsupported");
				shot["message"] = capture_response.get("message", String());
				run->screenshot = shot;
			}
		} else {
			Dictionary shot;
			shot["code"] = "endpoint_timeout";
			shot["message"] = "runtime endpoint did not answer capture";
			run->screenshot = shot;
		}
	}

	Array errors;
	for (int i = 0; i < logs.size(); i++) {
		const String line = logs[i];
		if (line.find("SCRIPT ERROR") >= 0 || line.find("ERROR:") >= 0) {
			errors.push_back(line);
		}
	}

	Dictionary data;
	data["run_id"] = run->run_id;
	data["status"] = run->status;
	data["pid"] = int64_t(run->pid);
	data["started_at_ms"] = int64_t(run->started_ms);
	data["elapsed_ms"] = elapsed;
	if (run->has_exit_code) {
		data["exit_code"] = run->exit_code;
	} else {
		data["exit_code"] = Variant();
	}
	data["logs_tail"] = logs;
	data["logs_truncated"] = logs_truncated;
	data["logs_source"] = logs_source;
	data["log_path"] = run->log_path;
	data["errors"] = errors;
	data["screenshot"] = run->screenshot;
	if (!run->recording_path.is_empty()) {
		data["recording"] = _recording_info(run->recording_path, run->recording_fps);
	}
	if (run->status == "timeout") {
		result.warnings.push_back("run_timeout");
	}
	result.ok = true;
	result.code = "ok";
	result.data = data;
	return result;
}

ToolResult RuntimeManager::run(const Dictionary &p_args, const String &p_session_id) {
	const String action = p_args.has("action") ? String(p_args["action"]) : String("query");
	if (action == "start") {
		const String scene = p_args.has("scene") ? String(p_args["scene"]) : String();
		const int64_t timeout_ms = p_args.has("timeout_ms") ? int64_t(p_args["timeout_ms"]) : 30000;
		const String marker = p_args.has("ready_marker") ? String(p_args["ready_marker"]) : String();
		Array extra;
		if (p_args.has("args") && p_args["args"].get_type() == Variant::ARRAY) {
			extra = p_args["args"];
		}
		String record_path;
		int record_fps = 0;
		if (p_args.has("record_path") && !String(p_args["record_path"]).strip_edges().is_empty()) {
			record_path = String(p_args["record_path"]).strip_edges();
			if (record_path.is_empty()) {
				return ToolResult::failure("invalid_params", "record_path is empty");
			}
			if (!record_path.begins_with("res://") && !record_path.begins_with("user://") && !record_path.is_absolute_path()) {
				record_path = "res://" + record_path;
			}
			const String extension = record_path.get_extension().to_lower();
			if (extension != "avi" && extension != "png") {
				return ToolResult::failure("invalid_params", "record_path must end in .avi or .png");
			}
			if (p_args.has("record_fps")) {
				record_fps = int(p_args["record_fps"]);
				if (record_fps < 1 || record_fps > 240) {
					return ToolResult::failure("invalid_params", "record_fps must be between 1 and 240");
				}
			}
			if (_cmdline_has("--headless") || (DisplayServer::get_singleton() != nullptr && DisplayServer::get_singleton()->get_name() == "headless")) {
				return ToolResult::failure("precondition_failed", "record_path needs a rendering display; the editor is running headless");
			}
			const String absolute = ProjectSettings::get_singleton()->globalize_path(record_path);
			const String directory = absolute.get_base_dir();
			if (!directory.is_empty()) {
				const Error error = DirAccess::make_dir_recursive_absolute(directory);
				if (error != OK) {
					return ToolResult::failure("io_error", vformat("cannot create recording directory: %s", directory));
				}
			}
			extra.append("--write-movie");
			extra.append(record_path);
			if (record_fps > 0) {
				extra.append("--fixed-fps");
				extra.append(String::num_int64(record_fps));
			}
		}
		ToolResult result = _start(scene, timeout_ms, marker, extra, p_session_id);
		if (result.ok && !record_path.is_empty()) {
			const String run_id = result.data.has("run_id") ? String(result.data["run_id"]) : String();
			Run **run_slot = runs.getptr(run_id);
			if (run_slot != nullptr && *run_slot != nullptr) {
				(*run_slot)->recording_path = record_path;
				(*run_slot)->recording_fps = record_fps;
			}
			result.data["recording"] = _recording_info(record_path, record_fps);
		}
		return result;
	}
	if (action == "query" || action == "stop") {
		const String run_id = p_args.has("run_id") ? String(p_args["run_id"]) : String();
		if (run_id.is_empty()) {
			return ToolResult::failure("precondition_failed", vformat("%s needs run_id", action));
		}
		const bool capture = p_args.has("capture") ? bool(p_args["capture"]) : false;
		// action=stop is the spelling the tool summary used; treat it as
		// query with stop=true so both routes end the run.
		const bool stop = action == "stop" || (p_args.has("stop") ? bool(p_args["stop"]) : false);
		return _query(run_id, capture, stop);
	}
	Dictionary data;
	data["action"] = action;
	data["allowed"] = Array{ "start", "query", "stop" };
	data["fix"] = TTR("action=stop is equivalent to query plus stop=true; query only reads state");
	return ToolResult::failure("unsupported_action", "action must be start, query or stop", data);
}

RuntimeManager::Run *RuntimeManager::_owned_run(const String &p_run_id, const String &p_session_id, ToolResult &r_error) {
	Run **run_slot = runs.getptr(p_run_id);
	Run *run = run_slot != nullptr ? *run_slot : nullptr;
	if (run == nullptr) {
		Dictionary data;
		data["run_id"] = p_run_id;
		r_error = ToolResult::failure("run_not_found", "unknown runtime run_id", data);
		return nullptr;
	}
	if (!p_session_id.is_empty() && run->session_id != p_session_id) {
		Dictionary data;
		data["run_id"] = p_run_id;
		r_error = ToolResult::failure("run_not_found", "runtime run belongs to another session", data);
		return nullptr;
	}
	return run;
}

ToolResult RuntimeManager::_control(const String &p_run_id, const String &p_session_id, const String &p_method, const Dictionary &p_params, int p_timeout_ms, const String &p_action) {
	ToolResult error;
	Run *run = _owned_run(p_run_id, p_session_id, error);
	if (run == nullptr) {
		return error;
	}
	_poll_process(*run);
	if (run->has_exit_code || (run->pid > 0 && !OS::get_singleton()->is_process_running(run->pid))) {
		Dictionary data;
		data["run_id"] = run->run_id;
		data["status"] = run->status;
		data["exit_code"] = run->exit_code;
		return ToolResult::failure("not_running", "runtime process is not running", data);
	}
	Dictionary response;
	if (!_request(*run, p_method, p_params, response, p_timeout_ms)) {
		Dictionary data;
		data["run_id"] = run->run_id;
		data["method"] = p_method;
		return ToolResult::failure("runtime_unavailable", "game runtime endpoint did not answer " + p_method, data);
	}
	const bool ok = bool(response.get("ok", false));
	Dictionary data;
	if (response.get("data", Variant()).get_type() == Variant::DICTIONARY) {
		data = response["data"];
	}
	data["run_id"] = run->run_id;
	data["action"] = p_action;
	if (!ok) {
		return ToolResult::failure(String(response.get("code", "runtime_error")), String(response.get("message", "runtime command failed")), data);
	}
	return ToolResult::success(data);
}

ToolResult RuntimeManager::input(const Dictionary &p_args, const String &p_session_id) {
	const String run_id = p_args.has("run_id") ? String(p_args["run_id"]) : String();
	if (run_id.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.input needs run_id");
	}
	const String kind = p_args.has("kind") ? String(p_args["kind"]).strip_edges().to_lower() : String("action");
	const String action = p_args.has("action") ? String(p_args["action"]).strip_edges() : String();
	if (kind == "action" && action.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.input kind=action needs action");
	}
	if (kind == "drag") {
		const Array path_arg = p_args.has("path") && p_args["path"].get_type() == Variant::ARRAY ? Array(p_args["path"]) : Array();
		const bool has_path = path_arg.size() >= 2;
		const bool has_from_to = p_args.has("from") && p_args["from"].get_type() == Variant::ARRAY &&
				p_args.has("to") && p_args["to"].get_type() == Variant::ARRAY;
		if (!has_path && !has_from_to) {
			return ToolResult::failure("precondition_failed", "runtime.input kind=drag needs path with at least two points, or from and to normalized [x, y] arrays");
		}
	}
	if (kind == "touch_drag") {
		const Array path_arg = p_args.has("path") && p_args["path"].get_type() == Variant::ARRAY ? Array(p_args["path"]) : Array();
		const bool has_path = path_arg.size() >= 2;
		const bool has_from_to = p_args.has("from") && p_args["from"].get_type() == Variant::ARRAY &&
				p_args.has("to") && p_args["to"].get_type() == Variant::ARRAY;
		if (!has_path && !has_from_to) {
			return ToolResult::failure("precondition_failed", "runtime.input kind=touch_drag needs path with at least two points, or from and to normalized [x, y] arrays");
		}
	}
	if (kind == "touch" && (!p_args.has("position") || p_args["position"].get_type() != Variant::ARRAY)) {
		return ToolResult::failure("precondition_failed", "runtime.input kind=touch needs a normalized position [x, y]");
	}
	const bool pressed = p_args.has("pressed") ? bool(p_args["pressed"]) : true;
	const int strength_percent = p_args.has("strength_percent") ? int(p_args["strength_percent"]) : 100;
	Dictionary params;
	params["kind"] = kind;
	if (!action.is_empty()) {
		params["action"] = action;
	}
	params["pressed"] = pressed;
	params["strength_percent"] = strength_percent;
	if (p_args.has("keycode")) {
		params["keycode"] = String(p_args["keycode"]);
	}
	if (p_args.has("keys")) {
		params["keys"] = p_args["keys"];
	}
	if (p_args.has("joy_button")) {
		params["joy_button"] = String(p_args["joy_button"]);
	}
	if (p_args.has("joy_axis")) {
		params["joy_axis"] = String(p_args["joy_axis"]);
	}
	if (p_args.has("axis_value")) {
		params["axis_value"] = double(p_args["axis_value"]);
	}
	if (p_args.has("hold_ms")) {
		params["hold_ms"] = int(p_args["hold_ms"]);
	}
	if (p_args.has("button")) {
		params["button"] = String(p_args["button"]);
	}
	if (p_args.has("position")) {
		params["position"] = p_args["position"];
	}
	if (p_args.has("viewport")) {
		params["viewport"] = String(p_args["viewport"]);
	}
	if (p_args.has("relative")) {
		params["relative"] = p_args["relative"];
	}
	if (p_args.has("factor")) {
		params["factor"] = double(p_args["factor"]);
	}
	if (p_args.has("path")) {
		params["path"] = p_args["path"];
	}
	if (p_args.has("from")) {
		params["from"] = p_args["from"];
	}
	if (p_args.has("to")) {
		params["to"] = p_args["to"];
	}
	if (p_args.has("steps")) {
		params["steps"] = int(p_args["steps"]);
	}
	if (p_args.has("index")) {
		params["index"] = int(p_args["index"]);
	}
	if (p_args.has("canceled")) {
		params["canceled"] = bool(p_args["canceled"]);
	}
	if (p_args.has("double_tap")) {
		params["double_tap"] = bool(p_args["double_tap"]);
	}
	String label = kind;
	if (kind == "action") {
		label = action;
	} else if (kind == "key" || kind == "keys") {
		label = String(params.get("keycode", String()));
		if (params.has("keys") && params["keys"].get_type() == Variant::ARRAY) {
			const Array keys = params["keys"];
			if (keys.size() > 0) {
				label = String(keys[0]);
			}
		}
	} else if (kind == "joypad_button") {
		label = String(params.get("joy_button", String("a"))) + (pressed ? " press" : " release");
	} else if (kind == "joypad_motion") {
		label = String(params.get("joy_axis", String("left_x")));
	} else if (kind == "mouse_button" || kind == "mouse_wheel") {
		label = String(params.get("button", String("left"))) + (pressed ? " press" : " release");
	} else if (kind == "drag") {
		label = "drag";
	} else if (kind == "touch") {
		label = String("touch ") + (pressed ? "press" : "release");
	} else if (kind == "touch_drag") {
		label = "touch drag";
	}
	return _control(run_id, p_session_id, "runtime.input", params, 1500, label);
}

ToolResult RuntimeManager::time(const Dictionary &p_args, const String &p_session_id) {
	const String run_id = p_args.has("run_id") ? String(p_args["run_id"]) : String();
	if (run_id.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.time needs run_id");
	}
	const int scale_percent = p_args.has("scale_percent") ? int(p_args["scale_percent"]) : 100;
	const bool freeze = p_args.has("freeze") ? bool(p_args["freeze"]) : false;
	Dictionary params;
	params["scale_percent"] = scale_percent;
	params["freeze"] = freeze;
	return _control(run_id, p_session_id, "runtime.time", params, 1000, "set");
}

ToolResult RuntimeManager::scene(const Dictionary &p_args, const String &p_session_id) {
	const String run_id = p_args.has("run_id") ? String(p_args["run_id"]) : String();
	if (run_id.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.scene needs run_id");
	}
	const String action = p_args.has("action") ? String(p_args["action"]).strip_edges().to_lower() : String("state");
	if (action != "state" && action != "pause" && action != "resume" && action != "change" && action != "reload") {
		Dictionary data;
		data["action"] = action;
		Array allowed;
		allowed.push_back("state");
		allowed.push_back("pause");
		allowed.push_back("resume");
		allowed.push_back("change");
		allowed.push_back("reload");
		data["allowed"] = allowed;
		return ToolResult::failure("invalid_params", "runtime.scene action must be state, pause, resume, change or reload", data);
	}
	const String scene_path = p_args.has("scene_path") ? String(p_args["scene_path"]).strip_edges() : String();
	if (action == "change" && scene_path.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.scene action=change needs scene_path");
	}
	Dictionary params;
	params["action"] = action;
	if (!scene_path.is_empty()) {
		params["scene_path"] = scene_path;
	}
	const int timeout_ms = (action == "change" || action == "reload") ? 3000 : 1000;
	return _control(run_id, p_session_id, "runtime.scene", params, timeout_ms, action);
}

ToolResult RuntimeManager::_step(const String &p_run_id, const String &p_session_id, int p_frames, int64_t p_timeout_ms) {
	Dictionary params;
	params["frames"] = p_frames;
	ToolResult started = _control(p_run_id, p_session_id, "runtime.step", params, 1000, "step");
	if (!started.ok) {
		return started;
	}
	const int64_t start_frame = int64_t(started.data.get("start_frame", 0));
	const int64_t target_frame = int64_t(started.data.get("target_frame", start_frame));
	const uint64_t deadline = Time::get_singleton()->get_ticks_msec() + uint64_t(MAX<int64_t>(1000, p_timeout_ms));
	int64_t frame = start_frame;
	PollBackoff wait(2);
	while (frame < target_frame && Time::get_singleton()->get_ticks_msec() < deadline) {
		wait.wait();
		Dictionary response;
		ToolResult error;
		Run *run = _owned_run(p_run_id, p_session_id, error);
		if (run == nullptr) {
			return error;
		}
		if (run->has_exit_code || (run->pid > 0 && !OS::get_singleton()->is_process_running(run->pid))) {
			Dictionary data;
			data["run_id"] = p_run_id;
			data["start_frame"] = start_frame;
			data["target_frame"] = target_frame;
			data["end_frame"] = frame;
			data["exit_code"] = run->exit_code;
			return ToolResult::failure("not_running", "runtime process exited during step", data);
		}
		if (!_request(*run, "runtime.state", Dictionary(), response, 250)) {
			continue;
		}
		if (response.get("data", Variant()).get_type() == Variant::DICTIONARY) {
			const Dictionary state = response["data"];
			frame = int64_t(state.get("frame", frame));
		}
	}
	if (frame < target_frame) {
		Dictionary data;
		data["run_id"] = p_run_id;
		data["start_frame"] = start_frame;
		data["target_frame"] = target_frame;
		data["end_frame"] = frame;
		data["timeout_ms"] = p_timeout_ms;
		return ToolResult::failure("timeout", "runtime.step did not reach the target frame", data);
	}
	Dictionary data = started.data;
	data["end_frame"] = frame;
	data["advanced_frames"] = frame - start_frame;
	return ToolResult::success(data);
}

ToolResult RuntimeManager::step(const Dictionary &p_args, const String &p_session_id) {
	const String run_id = p_args.has("run_id") ? String(p_args["run_id"]) : String();
	if (run_id.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.step needs run_id");
	}
	const int frames = p_args.has("frames") ? int(p_args["frames"]) : 1;
	const int64_t timeout_ms = p_args.has("timeout_ms") ? int64_t(p_args["timeout_ms"]) : 5000;
	if (frames < 1 || frames > 300) {
		return ToolResult::failure("invalid_params", "frames must be between 1 and 300");
	}
	return _step(run_id, p_session_id, frames, timeout_ms);
}

ToolResult RuntimeManager::command(const Dictionary &p_args, const String &p_session_id) {
	const String run_id = p_args.has("run_id") ? String(p_args["run_id"]) : String();
	if (run_id.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.command needs run_id");
	}
	const String action = p_args.has("action") ? String(p_args["action"]).strip_edges().to_lower() : String("call");
	const String command = p_args.has("command") ? String(p_args["command"]).strip_edges() : String();
	if (action == "list") {
		return _control(run_id, p_session_id, "runtime.commands", Dictionary(), 1500, "list");
	}
	if (action == "describe") {
		if (command.is_empty()) {
			return ToolResult::failure("precondition_failed", "runtime.command describe needs command");
		}
		Dictionary params;
		params["command"] = command;
		return _control(run_id, p_session_id, "runtime.commands", params, 1500, "describe");
	}
	if (action != "call") {
		return ToolResult::failure("invalid_params", "action must be call, list or describe");
	}
	if (command.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.command needs command");
	}
	Dictionary command_args;
	if (p_args.has("args") && p_args["args"].get_type() == Variant::DICTIONARY) {
		command_args = p_args["args"];
	}
	Dictionary params;
	params["command"] = command;
	params["args"] = command_args;
	return _control(run_id, p_session_id, "runtime.command", params, 1500, "call");
}

ToolResult RuntimeManager::script(const Dictionary &p_args, const String &p_session_id) {
	const String run_id = p_args.has("run_id") ? String(p_args["run_id"]) : String();
	if (run_id.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.script needs run_id");
	}
	const String path = p_args.has("path") ? String(p_args["path"]).strip_edges() : String();
	if (path.is_empty() || !path.begins_with("res://") || path.get_extension().to_lower() != "gd") {
		Dictionary data;
		data["path"] = path;
		data["expected"] = "res:// .gd script";
		return ToolResult::failure("invalid_params", "runtime.script only accepts res:// .gd scripts", data);
	}
	const String method = p_args.has("method") ? String(p_args["method"]).strip_edges() : String("run");
	if (method.is_empty()) {
		Dictionary data;
		data["param"] = "method";
		return ToolResult::failure("invalid_params", "runtime.script method must not be empty", data);
	}
	const Array args = p_args.has("args") && p_args["args"].get_type() == Variant::ARRAY ? Array(p_args["args"]) : Array();
	if (args.size() > 64) {
		Dictionary data;
		data["args_count"] = args.size();
		data["limit"] = 64;
		return ToolResult::failure("too_large", "runtime.script accepts at most 64 arguments", data);
	}
	Dictionary params;
	params["path"] = path;
	params["method"] = method;
	params["args"] = args;
	const int timeout_ms = p_args.has("timeout_ms") ? int(p_args["timeout_ms"]) : 3000;
	return _control(run_id, p_session_id, "runtime.script", params, timeout_ms, "script");
}

ToolResult RuntimeManager::audio(const Dictionary &p_args, const String &p_session_id, bool p_dry_run) {
	const String run_id = p_args.has("run_id") ? String(p_args["run_id"]) : String();
	if (run_id.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.audio needs run_id");
	}
	const String action = p_args.has("action") ? String(p_args["action"]).strip_edges().to_lower() : String("state");
	if (action != "state" && action != "bus" && action != "effect" && action != "play" && action != "stop") {
		Dictionary data;
		data["action"] = action;
		data["allowed"] = Array{ "state", "bus", "effect", "play", "stop" };
		return ToolResult::failure("invalid_params", "runtime.audio has an unknown action", data);
	}
	const String bus_op = p_args.has("bus_op") ? String(p_args["bus_op"]).strip_edges().to_lower() : String("set");
	if (action == "bus" && bus_op != "set" && bus_op != "create" && bus_op != "remove" && bus_op != "move") {
		Dictionary data;
		data["bus_op"] = bus_op;
		data["allowed"] = Array{ "set", "create", "remove", "move" };
		return ToolResult::failure("invalid_params", "runtime.audio bus_op must be set, create, remove or move", data);
	}
	const String effect_op = p_args.has("effect_op") ? String(p_args["effect_op"]).strip_edges().to_lower() : String("set");
	if (action == "effect" && effect_op != "set" && effect_op != "add" && effect_op != "remove" && effect_op != "move") {
		Dictionary data;
		data["effect_op"] = effect_op;
		data["allowed"] = Array{ "set", "add", "remove", "move" };
		return ToolResult::failure("invalid_params", "runtime.audio effect_op must be set, add, remove or move", data);
	}
	if ((action == "bus" || action == "effect") && (!p_args.has("bus") || String(p_args["bus"]).strip_edges().is_empty())) {
		return ToolResult::failure("precondition_failed", "runtime.audio action=" + action + " needs bus");
	}
	if (action == "effect" && effect_op != "add" && (!p_args.has("effect") || int(p_args["effect"]) < 0)) {
		return ToolResult::failure("precondition_failed", "runtime.audio action=effect needs effect index");
	}
	if (action == "effect" && effect_op == "add" && (!p_args.has("effect_class") || String(p_args["effect_class"]).strip_edges().is_empty())) {
		return ToolResult::failure("precondition_failed", "runtime.audio effect_op=add needs effect_class");
	}
	if (action == "effect" && p_args.has("parameters") && p_args["parameters"].get_type() != Variant::DICTIONARY) {
		return ToolResult::failure("invalid_params", "runtime.audio parameters must be an object");
	}
	if (action == "bus" && p_args.has("send") && String(p_args["send"]).strip_edges().is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.audio send must not be empty");
	}
	if ((action == "play" || action == "stop") && (!p_args.has("player") || String(p_args["player"]).strip_edges().is_empty())) {
		return ToolResult::failure("precondition_failed", "runtime.audio action=" + action + " needs player");
	}
	Dictionary params;
	params["action"] = action;
	params["dry_run"] = p_dry_run;
	if (p_args.has("bus_op")) {
		params["bus_op"] = String(p_args["bus_op"]).strip_edges().to_lower();
	}
	if (p_args.has("effect_op")) {
		params["effect_op"] = String(p_args["effect_op"]).strip_edges().to_lower();
	}
	if (p_args.has("bus")) {
		params["bus"] = String(p_args["bus"]).strip_edges();
	}
	if (p_args.has("volume_db")) {
		params["volume_db"] = double(p_args["volume_db"]);
	}
	if (p_args.has("mute")) {
		params["mute"] = bool(p_args["mute"]);
	}
	if (p_args.has("solo")) {
		params["solo"] = bool(p_args["solo"]);
	}
	if (p_args.has("bypass")) {
		params["bypass"] = bool(p_args["bypass"]);
	}
	if (p_args.has("send")) {
		params["send"] = String(p_args["send"]).strip_edges();
	}
	if (p_args.has("effect")) {
		params["effect"] = int(p_args["effect"]);
	}
	if (p_args.has("effect_class")) {
		params["effect_class"] = String(p_args["effect_class"]).strip_edges();
	}
	if (p_args.has("at_position")) {
		params["at_position"] = int(p_args["at_position"]);
	}
	if (p_args.has("to")) {
		params["to"] = int(p_args["to"]);
	}
	if (p_args.has("parameters")) {
		params["parameters"] = p_args["parameters"];
	}
	if (p_args.has("parameter")) {
		params["parameter"] = String(p_args["parameter"]).strip_edges();
	}
	if (p_args.has("value")) {
		params["value"] = String(p_args["value"]);
	}
	if (p_args.has("enabled")) {
		params["enabled"] = bool(p_args["enabled"]);
	}
	if (p_args.has("player")) {
		params["player"] = String(p_args["player"]).strip_edges();
	}
	if (p_args.has("stream")) {
		params["stream"] = String(p_args["stream"]).strip_edges();
	}
	if (p_args.has("from_position")) {
		params["from_position"] = double(p_args["from_position"]);
	}
	if (p_args.has("player_bus")) {
		params["player_bus"] = String(p_args["player_bus"]).strip_edges();
	}
	const int timeout_ms = p_args.has("timeout_ms") ? CLAMP(int(p_args["timeout_ms"]), 200, 10000) : 1500;
	return _control(run_id, p_session_id, "runtime.audio", params, timeout_ms, action);
}

ToolResult RuntimeManager::animation(const Dictionary &p_args, const String &p_session_id, bool p_dry_run) {
	const String run_id = p_args.has("run_id") ? String(p_args["run_id"]) : String();
	if (run_id.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.animation needs run_id");
	}
	const String action = p_args.has("action") ? String(p_args["action"]).strip_edges().to_lower() : String("state");
	static const char *kActions[] = { "state", "play", "seek", "stop", "queue", "tree_state", "tree_set", "tree_start", "tree_travel", "tree_next", "tree_stop" };
	bool known_action = false;
	for (const char *candidate : kActions) {
		if (action == candidate) {
			known_action = true;
			break;
		}
	}
	if (!known_action) {
		Dictionary data;
		data["action"] = action;
		Array allowed;
		for (const char *candidate : kActions) {
			allowed.push_back(candidate);
		}
		data["allowed"] = allowed;
		return ToolResult::failure("invalid_params", "runtime.animation has an unknown action", data);
	}
	const bool tree_action = action.begins_with("tree_");
	if (tree_action) {
		if (action != "tree_state" && (!p_args.has("tree") || String(p_args["tree"]).strip_edges().is_empty())) {
			return ToolResult::failure("precondition_failed", "runtime.animation action=" + action + " needs tree");
		}
		if (action == "tree_set") {
			const bool has_active = p_args.has("active");
			const bool has_parameters = p_args.has("parameters");
			if (!has_active && !has_parameters) {
				return ToolResult::failure("precondition_failed", "tree_set needs active or parameters");
			}
			if (has_parameters && (p_args["parameters"].get_type() != Variant::DICTIONARY || Dictionary(p_args["parameters"]).is_empty())) {
				return ToolResult::failure("invalid_params", "parameters must be a non-empty object");
			}
		}
		if ((action == "tree_start" || action == "tree_travel") &&
				(!p_args.has("state") || String(p_args["state"]).strip_edges().is_empty())) {
			return ToolResult::failure("precondition_failed", "runtime.animation action=" + action + " needs state");
		}
	} else {
		if (action != "state" && (!p_args.has("player") || String(p_args["player"]).strip_edges().is_empty())) {
			return ToolResult::failure("precondition_failed", "runtime.animation action=" + action + " needs player");
		}
		if ((action == "play" || action == "queue") && (!p_args.has("animation") || String(p_args["animation"]).strip_edges().is_empty())) {
			return ToolResult::failure("precondition_failed", "runtime.animation action=" + action + " needs animation");
		}
	}
	Dictionary params;
	params["action"] = action;
	params["dry_run"] = p_dry_run;
	if (p_args.has("player")) {
		params["player"] = String(p_args["player"]).strip_edges();
	}
	if (p_args.has("tree")) {
		params["tree"] = String(p_args["tree"]).strip_edges();
	}
	if (p_args.has("parameters")) {
		params["parameters"] = Dictionary(p_args["parameters"]);
	}
	if (p_args.has("active")) {
		params["active"] = bool(p_args["active"]);
	}
	if (p_args.has("state")) {
		params["state"] = String(p_args["state"]).strip_edges();
	}
	if (p_args.has("reset")) {
		params["reset"] = bool(p_args["reset"]);
	}
	if (p_args.has("reset_on_teleport")) {
		params["reset_on_teleport"] = bool(p_args["reset_on_teleport"]);
	}
	if (p_args.has("animation")) {
		params["animation"] = String(p_args["animation"]).strip_edges();
	}
	if (p_args.has("position")) {
		params["position"] = double(p_args["position"]);
	}
	if (p_args.has("speed")) {
		params["speed"] = double(p_args["speed"]);
	}
	if (p_args.has("blend")) {
		params["blend"] = double(p_args["blend"]);
	}
	if (p_args.has("from_end")) {
		params["from_end"] = bool(p_args["from_end"]);
	}
	if (p_args.has("keep_state")) {
		params["keep_state"] = bool(p_args["keep_state"]);
	}
	const int timeout_ms = p_args.has("timeout_ms") ? CLAMP(int(p_args["timeout_ms"]), 200, 10000) : 1500;
	return _control(run_id, p_session_id, "runtime.animation", params, timeout_ms, "animation");
}

ToolResult RuntimeManager::object(const Dictionary &p_args, const String &p_session_id, bool p_confirmed, bool p_dry_run) {
	const String run_id = p_args.has("run_id") ? String(p_args["run_id"]) : String();
	if (run_id.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.object needs run_id");
	}
	const String action = p_args.has("action") ? String(p_args["action"]).strip_edges().to_lower() : String();
	if (action.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.object needs action");
	}
	Dictionary params;
	params["action"] = action;
	for (const char *key : { "kind", "path", "parent", "type", "name", "keep_global_transform", "names", "properties", "method", "args", "handle_objects", "depth", "limit" }) {
		if (p_args.has(key)) {
			params[key] = p_args[key];
		}
	}
	if (p_args.has("handle")) {
		params["handle"] = int(p_args["handle"]);
	}
	const int handle = p_args.has("handle") ? int(p_args["handle"]) : 0;
	const String path_label = p_args.has("path") ? String(p_args["path"]).strip_edges() : String();
	const String target_label = path_label.is_empty() ? vformat("#%d", handle) : path_label;
	const String method = p_args.has("method") ? String(p_args["method"]).strip_edges() : String();
	if (!p_dry_run && !p_confirmed) {
		if (action == "set") {
			Dictionary data;
			data["handle"] = handle;
			data["path"] = path_label;
			data["raw"] = true;
			data["undo_recorded"] = false;
			data["confirm_request"] = vformat("raw set on game object %s", target_label);
			return ToolResult::failure("confirmation_required", "changing a live game object needs confirmation", data);
		}
		if (action == "call" && !method_is_read_only(method)) {
			Dictionary data;
			data["handle"] = handle;
			data["path"] = path_label;
			data["method"] = method;
			data["raw"] = true;
			data["undo_recorded"] = false;
			data["confirm_request"] = vformat("raw call %s on game object %s", method, target_label);
			return ToolResult::failure("confirmation_required", "calling a mutating method on a live game object needs confirmation", data);
		}
		if (action == "remove" || action == "reparent") {
			Dictionary data;
			String node_label = p_args.has("path") ? String(p_args["path"]) : String();
			if (node_label.is_empty()) {
				node_label = vformat("#%d", handle);
			}
			data["handle"] = handle;
			data["path"] = node_label;
			data["raw"] = true;
			data["undo_recorded"] = false;
			data["confirm_request"] = vformat("%s live game node %s", action, node_label);
			return ToolResult::failure("confirmation_required", vformat("runtime.object %s needs confirmation", action), data);
		}
	}
	params["dry_run"] = p_dry_run;
	return _control(run_id, p_session_id, "runtime.object", params, 2500, action);
}

ToolResult RuntimeManager::ui(const Dictionary &p_args, const String &p_session_id, bool p_dry_run) {
	const String run_id = p_args.has("run_id") ? String(p_args["run_id"]) : String();
	if (run_id.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.ui needs run_id");
	}
	const String action = p_args.has("action") ? String(p_args["action"]).strip_edges().to_lower() : String();
	if (action != "query" && action != "click" && action != "focus" && action != "type" && action != "scroll") {
		return ToolResult::failure("invalid_params", "runtime.ui action must be query, click, focus, type or scroll");
	}
	Dictionary params;
	params["action"] = action;
	for (const char *key : { "path", "name", "text", "type", "visible_only", "depth", "limit", "button",
				 "clear", "submit", "child", "delta_x", "delta_y", "absolute_x", "absolute_y" }) {
		if (p_args.has(key)) {
			params[key] = p_args[key];
		}
	}
	params["dry_run"] = p_dry_run;
	return _control(run_id, p_session_id, "runtime.ui", params, 1500, action);
}

ToolResult RuntimeManager::capture(const Dictionary &p_args, const String &p_session_id) {
	const String run_id = p_args.has("run_id") ? String(p_args["run_id"]) : String();
	if (run_id.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.capture needs run_id");
	}
	Dictionary params;
	if (p_args.has("save_to")) {
		params["save_to"] = String(p_args["save_to"]);
	}
	if (p_args.has("viewport")) {
		params["viewport"] = String(p_args["viewport"]);
	}
	if (p_args.has("max_width")) {
		params["max_width"] = int(p_args["max_width"]);
	}
	if (p_args.has("sample_x")) {
		params["sample_x"] = double(p_args["sample_x"]);
	}
	if (p_args.has("sample_y")) {
		params["sample_y"] = double(p_args["sample_y"]);
	}
	if (p_args.has("stats")) {
		params["stats"] = bool(p_args["stats"]);
	}
	return _control(run_id, p_session_id, "runtime.capture", params, 3000, "capture");
}

ToolResult RuntimeManager::pick(const Dictionary &p_args, const String &p_session_id) {
	const String run_id = p_args.has("run_id") ? String(p_args["run_id"]) : String();
	if (run_id.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.pick needs run_id");
	}
	Dictionary params;
	for (const char *key : { "position", "collision_mask", "collide_with_areas", "collide_with_bodies", "exclude", "max_distance", "viewport" }) {
		if (p_args.has(key)) {
			params[key] = p_args[key];
		}
	}
	return _control(run_id, p_session_id, "runtime.pick", params, 2000, "pick");
}

ToolResult RuntimeManager::wait(const Dictionary &p_args, const String &p_session_id) {
	ScopedMetricTimer metric_timer("runtime_wait_ms");
	// A2: wait is resumable. A call that cannot meet its condition within
	// RUNTIME_WAIT_INLINE_MS hands back status="running" + wait_id instead of
	// holding the main thread for up to 60 s; the next call with that wait_id
	// continues the same state machine (same deadline, same remote handles).
	const String wait_id = p_args.has("wait_id") ? String(p_args["wait_id"]).strip_edges() : String();
	if (!wait_id.is_empty()) {
		WaitJob **slot = wait_jobs.getptr(wait_id);
		if (slot == nullptr || *slot == nullptr) {
			Dictionary data;
			data["wait_id"] = wait_id;
			return ToolResult::failure("not_found", "runtime.wait wait_id is unknown or expired", data);
		}
		WaitJob *job = *slot;
		if (!job->session_id.is_empty() && job->session_id != p_session_id) {
			Dictionary data;
			data["wait_id"] = wait_id;
			return ToolResult::failure("forbidden", "runtime.wait wait_id belongs to another session", data);
		}
		ToolResult error;
		Run *run = _owned_run(job->run_id, p_session_id, error);
		if (run == nullptr) {
			_wait_job_finish(job, nullptr, false);
			return error;
		}
		return _wait_tick(job, *run, RUNTIME_WAIT_INLINE_MS);
	}
	const String run_id = p_args.has("run_id") ? String(p_args["run_id"]) : String();
	if (run_id.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.wait needs run_id");
	}
	const String mode = p_args.has("mode") ? String(p_args["mode"]).strip_edges().to_lower() : String("frames");
	if (mode != "frames" && mode != "milliseconds" && mode != "command" && mode != "property" && mode != "signal") {
		return ToolResult::failure("invalid_params", "runtime.wait mode must be frames, milliseconds, command, property or signal");
	}
	const int64_t timeout_ms = CLAMP(p_args.has("timeout_ms") ? int64_t(p_args["timeout_ms"]) : 10000, 100, 60000);
	const int poll_ms = CLAMP(p_args.has("poll_ms") ? int(p_args["poll_ms"]) : 16, 1, 1000);
	const int frames = CLAMP(p_args.has("frames") ? int(p_args["frames"]) : 1, 1, 100000);
	const int milliseconds = CLAMP(p_args.has("milliseconds") ? int(p_args["milliseconds"]) : 0, 0, 60000);
	const String command = p_args.has("command") ? String(p_args["command"]).strip_edges() : String();
	const Dictionary command_args = p_args.has("args") && p_args["args"].get_type() == Variant::DICTIONARY ? Dictionary(p_args["args"]) : Dictionary();
	const Dictionary expected = p_args.has("expected") && p_args["expected"].get_type() == Variant::DICTIONARY ? Dictionary(p_args["expected"]) : Dictionary();
	const String path = p_args.has("path") ? String(p_args["path"]).strip_edges() : String();
	const String property = p_args.has("property") ? String(p_args["property"]).strip_edges() : String();
	const String signal_name = p_args.has("signal") ? String(p_args["signal"]).strip_edges() : String();
	if (mode == "command" && command.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.wait mode=command needs command");
	}
	if (mode == "property" && (path.is_empty() || property.is_empty())) {
		return ToolResult::failure("precondition_failed", "runtime.wait mode=property needs path and property");
	}
	if (mode == "signal" && (path.is_empty() || signal_name.is_empty())) {
		return ToolResult::failure("precondition_failed", "runtime.wait mode=signal needs path and signal");
	}

	ToolResult error;
	Run *run = _owned_run(run_id, p_session_id, error);
	if (run == nullptr) {
		return error;
	}
	_poll_process(*run);
	if (run->has_exit_code || (run->pid > 0 && !OS::get_singleton()->is_process_running(run->pid))) {
		Dictionary data;
		data["run_id"] = run->run_id;
		data["status"] = run->status;
		data["exit_code"] = run->exit_code;
		return ToolResult::failure("not_running", "runtime process is not running", data);
	}
	Dictionary state_response;
	if (!_request(*run, "runtime.state", Dictionary(), state_response, 500) || !bool(state_response.get("ok", false))) {
		Dictionary data;
		data["run_id"] = run->run_id;
		return ToolResult::failure("runtime_unavailable", "runtime endpoint did not answer runtime.state", data);
	}
	const Dictionary initial = state_response.get("data", Dictionary());
	const int64_t start_ticks = int64_t(Time::get_singleton()->get_ticks_msec());

	WaitJob *job = memnew(WaitJob);
	wait_job_counter++;
	job->id = "wait_" + String::num_int64(int64_t(OS::get_singleton()->get_ticks_usec())) + "_" + String::num_int64(int64_t(wait_job_counter));
	job->run_id = run->run_id;
	job->session_id = p_session_id;
	job->mode = mode;
	job->timeout_ms = timeout_ms;
	job->poll_ms = poll_ms;
	job->frames = frames;
	job->milliseconds = milliseconds;
	job->command = command;
	job->command_args = command_args;
	job->expected = expected;
	job->path = path;
	job->property = property;
	job->signal_name = signal_name;
	job->start_frame = int64_t(initial.get("frame", 0));
	job->start_wall_ms = double(initial.get("wall_elapsed_ms", 0.0));
	job->deadline_ms = start_ticks + timeout_ms;
	job->touched_ms = uint64_t(start_ticks);

	if (mode == "property") {
		Dictionary attach_params;
		attach_params["action"] = "attach";
		attach_params["kind"] = "node";
		attach_params["path"] = path;
		Dictionary attach_response;
		if (!_request(*run, "runtime.object", attach_params, attach_response, 500) || !bool(attach_response.get("ok", false))) {
			Dictionary data;
			data["run_id"] = run->run_id;
			data["path"] = path;
			data["code"] = attach_response.get("code", "runtime_unavailable");
			data["message"] = attach_response.get("message", String());
			memdelete(job);
			return ToolResult::failure("not_found", "runtime.wait cannot attach the object path", data);
		}
		const Dictionary attached = attach_response.get("data", Dictionary());
		job->property_handle = int(attached.get("handle", 0));
		if (job->property_handle == 0) {
			Dictionary data;
			data["run_id"] = run->run_id;
			data["path"] = path;
			memdelete(job);
			return ToolResult::failure("not_found", "runtime.wait attach returned no handle", data);
		}
	}

	if (mode == "signal") {
		Dictionary watch_params;
		watch_params["action"] = "watch";
		watch_params["path"] = path;
		watch_params["signal"] = signal_name;
		Dictionary watch_response;
		job->signal_watching = true;
		if (!_request(*run, "runtime.signal", watch_params, watch_response, 500) || !bool(watch_response.get("ok", false))) {
			Dictionary data;
			data["run_id"] = run->run_id;
			data["mode"] = mode;
			data["path"] = path;
			data["signal"] = signal_name;
			data["code"] = watch_response.get("code", "runtime_unavailable");
			data["message"] = watch_response.get("message", String());
			_wait_release_remote(job, run);
			memdelete(job);
			return ToolResult::failure("not_found", "runtime.wait cannot watch the signal", data);
		}
	}

	wait_jobs.insert(job->id, job);
	_update_wait_job_gauge();
	return _wait_tick(job, *run, RUNTIME_WAIT_INLINE_MS);
}

void RuntimeManager::_wait_release_remote(WaitJob *p_job, Run *p_run) {
	if (p_job == nullptr || p_run == nullptr) {
		return;
	}
	if (p_job->property_handle != 0) {
		Dictionary release_params;
		release_params["action"] = "release";
		release_params["handle"] = p_job->property_handle;
		Dictionary ignored;
		_request(*p_run, "runtime.object", release_params, ignored, 500);
		p_job->property_handle = 0;
	}
	if (p_job->signal_watching) {
		Dictionary release_params;
		release_params["action"] = "unwatch";
		Dictionary ignored;
		_request(*p_run, "runtime.signal", release_params, ignored, 500);
		p_job->signal_watching = false;
	}
}

void RuntimeManager::_wait_job_finish(WaitJob *p_job, Run *p_run, bool p_release_remote) {
	if (p_job == nullptr) {
		return;
	}
	if (p_release_remote) {
		_wait_release_remote(p_job, p_run);
	}
	wait_jobs.erase(p_job->id);
	memdelete(p_job);
	_update_wait_job_gauge();
}

void RuntimeManager::_update_wait_job_gauge() {
	AgentMetrics::singleton().set_gauge("runtime_wait_jobs", double(wait_jobs.size()));
}

ToolResult RuntimeManager::_wait_tick(WaitJob *p_job, Run &p_run, uint64_t p_inline_ms) {
	const uint64_t started = Time::get_singleton()->get_ticks_msec();
	const uint64_t inline_deadline = started + p_inline_ms;
	p_job->touched_ms = started;
	while (true) {
		const uint64_t now = Time::get_singleton()->get_ticks_msec();
		if (now >= uint64_t(p_job->deadline_ms)) {
			Dictionary data;
			data["run_id"] = p_run.run_id;
			data["mode"] = p_job->mode;
			data["timeout_ms"] = p_job->timeout_ms;
			data["attempts"] = p_job->attempts;
			data["timed_out"] = true;
			data["last"] = p_job->last;
			data["path"] = p_job->path;
			data["signal"] = p_job->signal_name;
			_wait_job_finish(p_job, &p_run, true);
			return ToolResult::failure("timeout", "runtime.wait condition was not met before timeout", data);
		}
		_poll_process(p_run);
		if (p_run.has_exit_code || (p_run.pid > 0 && !OS::get_singleton()->is_process_running(p_run.pid))) {
			Dictionary data;
			data["run_id"] = p_run.run_id;
			data["mode"] = p_job->mode;
			data["status"] = p_run.status;
			data["exit_code"] = p_run.exit_code;
			data["last"] = p_job->last;
			_wait_job_finish(p_job, &p_run, false);
			return ToolResult::failure("not_running", "runtime process exited while waiting", data);
		}
		p_job->attempts++;
		Dictionary response;
		if (p_job->mode == "frames" || p_job->mode == "milliseconds") {
			if (_request(p_run, "runtime.state", Dictionary(), response, 250) && bool(response.get("ok", false))) {
				const Dictionary state = response.get("data", Dictionary());
				p_job->last = state;
				if (p_job->mode == "frames") {
					const int64_t frame = int64_t(state.get("frame", p_job->start_frame));
					if (frame >= p_job->start_frame + p_job->frames) {
						Dictionary data = state;
						data["run_id"] = p_run.run_id;
						data["mode"] = p_job->mode;
						data["start_frame"] = p_job->start_frame;
						data["end_frame"] = frame;
						data["frames"] = p_job->frames;
						data["attempts"] = p_job->attempts;
						_wait_job_finish(p_job, &p_run, true);
						return ToolResult::success(data);
					}
				} else {
					const double wall_ms = double(state.get("wall_elapsed_ms", p_job->start_wall_ms));
					if (wall_ms >= p_job->start_wall_ms + double(p_job->milliseconds)) {
						Dictionary data = state;
						data["run_id"] = p_run.run_id;
						data["mode"] = p_job->mode;
						data["start_wall_ms"] = p_job->start_wall_ms;
						data["end_wall_ms"] = wall_ms;
						data["milliseconds"] = p_job->milliseconds;
						data["attempts"] = p_job->attempts;
						_wait_job_finish(p_job, &p_run, true);
						return ToolResult::success(data);
					}
				}
			}
		} else if (p_job->mode == "command") {
			Dictionary params;
			params["action"] = "call";
			params["command"] = p_job->command;
			params["args"] = p_job->command_args;
			if (_request(p_run, "runtime.command", params, response, 500) && bool(response.get("ok", false))) {
				const Dictionary body = response.get("data", Dictionary());
				p_job->last = body;
				const Variant value = body.get("value", Variant());
				if (p_job->expected.is_empty() || _json_value_matches(value, p_job->expected)) {
					Dictionary data = body;
					data["run_id"] = p_run.run_id;
					data["mode"] = p_job->mode;
					data["command"] = p_job->command;
					data["value"] = value;
					data["matched"] = true;
					data["attempts"] = p_job->attempts;
					_wait_job_finish(p_job, &p_run, true);
					return ToolResult::success(data);
				}
			}
		} else if (p_job->mode == "signal") {
			Dictionary params;
			params["action"] = "poll";
			if (_request(p_run, "runtime.signal", params, response, 500) && bool(response.get("ok", false))) {
				const Dictionary body = response.get("data", Dictionary());
				p_job->last = body;
				if (bool(body.get("fired", false))) {
					Dictionary data = body;
					data["run_id"] = p_run.run_id;
					data["mode"] = p_job->mode;
					data["path"] = p_job->path;
					data["signal"] = p_job->signal_name;
					data["matched"] = true;
					data["attempts"] = p_job->attempts;
					_wait_job_finish(p_job, &p_run, true);
					return ToolResult::success(data);
				}
			}
		} else {
			Dictionary params;
			params["action"] = "get";
			params["handle"] = p_job->property_handle;
			params["names"] = Array{ p_job->property };
			if (_request(p_run, "runtime.object", params, response, 500) && bool(response.get("ok", false))) {
				const Dictionary body = response.get("data", Dictionary());
				p_job->last = body;
				const Dictionary values = body.get("properties", Dictionary());
				if (values.has(p_job->property)) {
					const Variant value = values[p_job->property];
					Variant expected_value = p_job->expected;
					if (p_job->expected.has("value") && p_job->expected.size() == 1) {
						expected_value = p_job->expected["value"];
					}
					if (p_job->expected.is_empty() || _json_value_matches(value, expected_value)) {
						Dictionary data;
						data["run_id"] = p_run.run_id;
						data["mode"] = p_job->mode;
						data["path"] = p_job->path;
						data["property"] = p_job->property;
						data["value"] = value;
						data["matched"] = true;
						data["attempts"] = p_job->attempts;
						_wait_job_finish(p_job, &p_run, true);
						return ToolResult::success(data);
					}
				}
			}
		}
		const uint64_t after = Time::get_singleton()->get_ticks_msec();
		const uint64_t limit = MIN(uint64_t(p_job->deadline_ms), inline_deadline);
		if (after >= limit) {
			break;
		}
		// poll_ms stays the minimum interval between probes; the last sleep of a
		// window is clipped so a call never overshoots its deadline by a poll period.
		const uint64_t left = limit - after;
		const uint64_t sleep_ms = MIN(uint64_t(p_job->poll_ms), MAX(uint64_t(1), left));
		OS::get_singleton()->delay_usec(int(sleep_ms * 1000));
	}

	// The job's own timeout can expire before the inline window does: report a
	// terminal timeout rather than handing back an already-expired wait_id.
	if (Time::get_singleton()->get_ticks_msec() >= uint64_t(p_job->deadline_ms)) {
		Dictionary data;
		data["run_id"] = p_run.run_id;
		data["mode"] = p_job->mode;
		data["timeout_ms"] = p_job->timeout_ms;
		data["attempts"] = p_job->attempts;
		data["timed_out"] = true;
		data["last"] = p_job->last;
		data["path"] = p_job->path;
		data["signal"] = p_job->signal_name;
		_wait_job_finish(p_job, &p_run, true);
		return ToolResult::failure("timeout", "runtime.wait condition was not met before timeout", data);
	}

	// Inline window spent with the condition still unmet: keep the job (and its
	// remote handles) alive for the next call instead of blocking the frame.
	p_job->touched_ms = Time::get_singleton()->get_ticks_msec();
	Dictionary data;
	data["wait_id"] = p_job->id;
	data["run_id"] = p_run.run_id;
	data["mode"] = p_job->mode;
	data["status"] = "running";
	data["timeout_ms"] = p_job->timeout_ms;
	data["poll_ms"] = p_job->poll_ms;
	data["attempts"] = p_job->attempts;
	data["elapsed_ms"] = int64_t(p_job->touched_ms) - (p_job->deadline_ms - p_job->timeout_ms);
	data["remaining_ms"] = int64_t(p_job->deadline_ms) - int64_t(p_job->touched_ms);
	data["last"] = p_job->last;
	data["hint"] = "call runtime.wait again with only this wait_id to keep waiting for the same condition";
	return ToolResult::success(data);
}

void RuntimeManager::stop_session_runs(const String &p_session_id) {
	if (p_session_id.is_empty()) {
		return;
	}
	Vector<String> owned;
	for (const KeyValue<String, Run *> &E : runs) {
		if (E.value->session_id == p_session_id) {
			owned.push_back(E.key);
		}
	}
	for (int i = 0; i < owned.size(); i++) {
		_query(owned[i], false, true);
	}
}

ToolResult RuntimeManager::stats(const Dictionary &p_args, const String &p_session_id) {
	const String run_id = p_args.has("run_id") ? String(p_args["run_id"]) : String();
	if (run_id.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.stats needs run_id");
	}
	const int64_t timeout_ms = CLAMP(p_args.has("timeout_ms") ? int64_t(p_args["timeout_ms"]) : 1000, 100, 10000);
	return _control(run_id, p_session_id, "runtime.stats", Dictionary(), int(timeout_ms), "stats");
}

ToolResult RuntimeManager::profile(const Dictionary &p_args, const String &p_session_id) {
	const String run_id = p_args.has("run_id") ? String(p_args["run_id"]) : String();
	if (run_id.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.stats frames>0 needs run_id");
	}
	const int64_t timeout_ms = CLAMP(p_args.has("timeout_ms") ? int64_t(p_args["timeout_ms"]) : 1000, 200, 10000);
	Dictionary params;
	params["frames"] = int(CLAMP(p_args.has("frames") ? int64_t(p_args["frames"]) : 60, 1, 240));
	return _control(run_id, p_session_id, "runtime.profile", params, int(timeout_ms), "profile");
}

ToolResult RuntimeManager::script_profile(const Dictionary &p_args, const String &p_session_id) {
	const String run_id = p_args.has("run_id") ? String(p_args["run_id"]) : String();
	if (run_id.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.stats script actions need run_id");
	}
	const String action = p_args.has("action") ? String(p_args["action"]).strip_edges() : String("read");
	if (action != "script_start" && action != "script_stop" && action != "script") {
		return ToolResult::failure("invalid_params", "runtime.stats script action must be script_start, script_stop or script");
	}
	const int64_t timeout_ms = CLAMP(p_args.has("timeout_ms") ? int64_t(p_args["timeout_ms"]) : 1000, 200, 10000);
	Dictionary params;
	params["action"] = action == "script_start" ? "start" : action == "script_stop" ? "stop"
																					: "read";
	return _control(run_id, p_session_id, "runtime.profile.script", params, int(timeout_ms), action);
}

ToolResult RuntimeManager::multiplayer(const Dictionary &p_args, const String &p_session_id) {
	const String run_id = p_args.has("run_id") ? String(p_args["run_id"]) : String();
	if (run_id.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.multiplayer needs run_id");
	}
	Dictionary params = p_args.duplicate();
	params.erase("run_id");
	params.erase("timeout_ms");
	const String action = params.has("action") ? String(params["action"]) : String("state");
	const int64_t default_timeout = action == "upnp" ? 6000 : 1500;
	const int64_t timeout_ms = CLAMP(p_args.has("timeout_ms") ? int64_t(p_args["timeout_ms"]) : default_timeout, 200, 15000);
	return _control(run_id, p_session_id, "runtime.multiplayer", params, int(timeout_ms), action);
}

ToolResult RuntimeManager::xr(const Dictionary &p_args, const String &p_session_id) {
	const String run_id = p_args.has("run_id") ? String(p_args["run_id"]) : String();
	if (run_id.is_empty()) {
		return ToolResult::failure("precondition_failed", "runtime.xr needs run_id");
	}
	const int64_t timeout_ms = CLAMP(p_args.has("timeout_ms") ? int64_t(p_args["timeout_ms"]) : 1500, 200, 10000);
	Dictionary params = p_args.duplicate();
	params.erase("run_id");
	params.erase("timeout_ms");
	const String action = params.has("action") ? String(params["action"]) : String("state");
	return _control(run_id, p_session_id, "runtime.xr", params, int(timeout_ms), action);
}

Dictionary RuntimeManager::snapshot() const {
	Dictionary out;
	Array list;
	for (const KeyValue<String, Run *> &E : runs) {
		Dictionary item;
		item["run_id"] = E.key;
		item["status"] = E.value->status;
		item["pid"] = int64_t(E.value->pid);
		item["scene"] = E.value->scene;
		list.push_back(item);
	}
	out["runs"] = list;
	Vector<int64_t> sorted = rtt_us;
	sorted.sort();
	if (!sorted.is_empty()) {
		const int p50 = CLAMP(int(sorted.size() * 0.50), 0, int(sorted.size()) - 1);
		const int p99 = CLAMP(int(sorted.size() * 0.99), 0, int(sorted.size()) - 1);
		out["rtt_p50_us"] = sorted[p50];
		out["rtt_p99_us"] = sorted[p99];
		out["rtt_samples"] = int64_t(sorted.size());
		out["rtt_scope"] = "runtime.ready|runtime.logs|runtime.quit (capture excluded)";
	}
	Vector<int64_t> sorted_capture = capture_us;
	sorted_capture.sort();
	if (!sorted_capture.is_empty()) {
		const int p50 = CLAMP(int(sorted_capture.size() * 0.50), 0, int(sorted_capture.size()) - 1);
		const int p99 = CLAMP(int(sorted_capture.size() * 0.99), 0, int(sorted_capture.size()) - 1);
		out["capture_p50_us"] = sorted_capture[p50];
		out["capture_p99_us"] = sorted_capture[p99];
		out["capture_samples"] = int64_t(sorted_capture.size());
	}
	if (endpoint != nullptr) {
		out["endpoint"] = true;
		out["run_id"] = endpoint->get_run_id();
	}
	return out;
}

void RuntimeManager::shutdown() {
	for (const KeyValue<String, WaitJob *> &E : wait_jobs) {
		memdelete(E.value);
	}
	wait_jobs.clear();
	_update_wait_job_gauge();
	if (endpoint != nullptr) {
		memdelete(endpoint);
		endpoint = nullptr;
	}
	Vector<String> ids;
	for (const KeyValue<String, Run *> &E : runs) {
		ids.push_back(E.key);
	}
	for (int i = 0; i < ids.size(); i++) {
		Run **run_slot = runs.getptr(ids[i]);
		Run *run = run_slot != nullptr ? *run_slot : nullptr;
		if (run == nullptr) {
			continue;
		}
		if (run->pid > 0 && OS::get_singleton()->is_process_running(run->pid)) {
			OS::get_singleton()->kill(run->pid);
		}
		memdelete(run);
	}
	runs.clear();
}

} // namespace agent
