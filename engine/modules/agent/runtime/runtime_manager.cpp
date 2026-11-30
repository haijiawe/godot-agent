#include "runtime/runtime_manager.h"

#include "agent_host.h"
#include "runtime/runtime_server.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "core/io/tcp_server.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/variant/array.h"
#include "servers/display/display_server.h"

namespace agent {

namespace {

String _cmdline_join() {
	String joined;
	const List<String> args = OS::get_singleton()->get_cmdline_args();
	for (const String &arg : args) {
		joined += arg + " ";
	}
	return joined;
}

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

} // namespace

RuntimeManager::RuntimeManager(AgentHost *p_host) :
		host(p_host) {
}

RuntimeManager::~RuntimeManager() {
	shutdown();
}

void RuntimeManager::initialize() {
	_parse_endpoint_args();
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
		return;
	}
	p_run.peer.instantiate();
	if (p_run.peer.is_null()) {
		return;
	}
	p_run.peer->connect_to_host(IPAddress("127.0.0.1"), p_run.port);
	p_run.peer->poll();
}

bool RuntimeManager::_request(Run &p_run, const String &p_method, const Dictionary &p_params, Dictionary &r_response, int p_timeout_ms) {
	const uint64_t request_started = Time::get_singleton()->get_ticks_usec();
	_connect_endpoint(p_run);
	if (p_run.peer.is_null()) {
		return false;
	}
	Dictionary request;
	request["token"] = p_run.token;
	request["method"] = p_method;
	request["params"] = p_params;
	const String line = JSON::stringify(request) + "\n";
	const CharString utf8 = line.utf8();
	p_run.peer->poll();
	if (p_run.peer->get_status() == StreamPeerSocket::STATUS_ERROR) {
		return false;
	}
	p_run.peer->put_data(reinterpret_cast<const uint8_t *>(utf8.get_data()), utf8.length());

	const uint64_t deadline = Time::get_singleton()->get_ticks_msec() + uint64_t(p_timeout_ms);
	while (Time::get_singleton()->get_ticks_msec() < deadline) {
		p_run.peer->poll();
		const StreamPeerSocket::Status status = p_run.peer->get_status();
		if (status == StreamPeerSocket::STATUS_ERROR) {
			return false;
		}
		const int available = p_run.peer->get_available_bytes();
		if (available > 0) {
			Vector<uint8_t> bytes;
			bytes.resize(available);
			int received = 0;
			const Error err = p_run.peer->get_partial_data(bytes.ptrw(), available, received);
			if (err == OK && received > 0) {
				p_run.incoming += String::utf8(reinterpret_cast<const char *>(bytes.ptr()), received);
			}
			const int newline = p_run.incoming.find("\n");
			if (newline >= 0) {
				const String response_text = p_run.incoming.substr(0, newline).strip_edges();
				p_run.incoming = p_run.incoming.substr(newline + 1);
				const Variant parsed = JSON::parse_string(response_text);
				if (parsed.get_type() == Variant::DICTIONARY) {
					r_response = parsed;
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
			}
		}
		OS::get_singleton()->delay_usec(1000);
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

Array RuntimeManager::_read_log_tail(Run &p_run, String &r_source, bool &r_truncated) {
	Array lines;
	r_truncated = false;
	r_source = "log_file";
	const String path = p_run.log_path;
	if (path.is_empty() || !FileAccess::exists(path)) {
		r_source = "log_file_missing";
		return lines;
	}
	Error err = OK;
	String text = FileAccess::get_file_as_string(path, &err);
	for (int attempt = 0; err != OK && attempt < 3; attempt++) {
		OS::get_singleton()->delay_usec(20000);
		err = OK;
		text = FileAccess::get_file_as_string(path, &err);
	}
	if (err != OK) {
		r_source = "log_file_error";
		return lines;
	}
	const Vector<String> all = text.split("\n");
	const int start = all.size() > 200 ? all.size() - 200 : 0;
	for (int i = start; i < all.size(); i++) {
		lines.push_back(all[i]);
	}
	r_truncated = all.size() > 200;
	return lines;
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

	String logs_source;
	bool logs_truncated = false;
	Array logs = _read_log_tail(*run, logs_source, logs_truncated);

	if (run->status != "exited" && run->status != "stopped" && run->status != "timeout") {
		if (_log_contains(logs, run->ready_marker)) {
			run->status = "ready";
		}
	}

	if (run->status == "starting" && OS::get_singleton()->is_process_running(run->pid)) {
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

	if (OS::get_singleton()->is_process_running(run->pid)) {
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

	if (p_capture && run->screenshot.is_empty()) {
		if (run->status == "ready") {
			Dictionary capture_response;
			if (_request(*run, "runtime.capture", Dictionary(), capture_response, 1500)) {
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
		} else {
			result.warnings.push_back("capture_deferred=not_ready");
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
		return _start(scene, timeout_ms, marker, extra, p_session_id);
	}
	if (action == "query") {
		const String run_id = p_args.has("run_id") ? String(p_args["run_id"]) : String();
		if (run_id.is_empty()) {
			return ToolResult::failure("precondition_failed", "query needs run_id");
		}
		const bool capture = p_args.has("capture") ? bool(p_args["capture"]) : false;
		const bool stop = p_args.has("stop") ? bool(p_args["stop"]) : false;
		return _query(run_id, capture, stop);
	}
	return ToolResult::failure("unsupported_action", "action must be start or query");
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
