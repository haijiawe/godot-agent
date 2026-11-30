#include "runtime/runtime_server.h"

#include "agent_host.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/image.h"
#include "core/io/json.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "scene/main/scene_tree.h"
#include "scene/main/viewport.h"
#include "scene/main/window.h"
#include "servers/display/display_server.h"

#include <cstdio>

namespace agent {

GameLog *GameLog::singleton = nullptr;

GameLog *GameLog::ensure_installed() {
	if (singleton == nullptr) {
		singleton = memnew(GameLog);
		OS::get_singleton()->add_logger(singleton);
	}
	return singleton;
}

void GameLog::logv(const char *p_format, va_list p_list, bool p_err) {
	char buffer[4096];
	va_list copy;
	va_copy(copy, p_list);
	const int written = vsnprintf(buffer, sizeof(buffer), p_format, copy);
	va_end(copy);
	if (written <= 0) {
		return;
	}
	String text = String::utf8(buffer, MIN(written, int(sizeof(buffer)) - 1)).strip_edges(false, true);
	MutexLock<Mutex> locker(mutex);
	lines.push_back(text);
	if (lines.size() > 500) {
		lines.remove_at(0);
		truncated = true;
	}
}

Array GameLog::tail() const {
	MutexLock<Mutex> locker(mutex);
	Array out;
	for (int i = 0; i < lines.size(); i++) {
		out.push_back(lines[i]);
	}
	return out;
}

GameEndpoint::GameEndpoint(AgentHost *p_host) :
		host(p_host) {
}

GameEndpoint::~GameEndpoint() {
	if (peer.is_valid()) {
		peer->disconnect_from_host();
		peer.unref();
	}
	if (server.is_valid()) {
		server->stop();
		server.unref();
	}
}

bool GameEndpoint::start(int p_port, const String &p_token, const String &p_run_id) {
	token = p_token;
	run_id = p_run_id;
	started_ms = Time::get_singleton()->get_ticks_msec();
	GameLog::ensure_installed();
	server.instantiate();
	if (server.is_null()) {
		return false;
	}
	const Error err = server->listen(uint16_t(p_port), IPAddress("127.0.0.1"));
	return err == OK;
}

void GameEndpoint::_send(const Dictionary &p_message) {
	if (peer.is_null()) {
		return;
	}
	const String text = JSON::stringify(p_message) + "\n";
	const CharString utf8 = text.utf8();
	peer->put_data(reinterpret_cast<const uint8_t *>(utf8.get_data()), utf8.length());
}

Dictionary GameEndpoint::_capture() {
	Dictionary data;
	if (DisplayServer::get_singleton() == nullptr || DisplayServer::get_singleton()->get_name() == "headless") {
		data["code"] = "unsupported";
		data["reason"] = "no_renderer";
		return data;
	}
	SceneTree *tree = SceneTree::get_singleton();
	if (tree == nullptr || tree->get_root() == nullptr) {
		data["code"] = "unsupported";
		data["reason"] = "no_viewport";
		return data;
	}
	Viewport *viewport = tree->get_root();
	const Ref<ViewportTexture> texture = viewport->get_texture();
	if (texture.is_null()) {
		data["code"] = "unsupported";
		data["reason"] = "no_renderer";
		return data;
	}
	const Ref<Image> image = texture->get_image();
	if (image.is_null() || image->is_empty()) {
		data["code"] = "unsupported";
		data["reason"] = "no_renderer";
		return data;
	}
	const String logical = "user://agent_runs/" + run_id + "/capture.png";
	const String absolute = ProjectSettings::get_singleton()->globalize_path(logical);
	Ref<DirAccess> da = DirAccess::create(DirAccess::ACCESS_FILESYSTEM);
	if (da.is_valid()) {
		da->make_dir_recursive(absolute.get_base_dir());
	}
	const Error err = image->save_png(absolute);
	if (err != OK) {
		data["code"] = "write_failed";
		data["message"] = "cannot write capture PNG";
		return data;
	}
	data["path"] = logical;
	data["absolute_path"] = absolute;
	data["mime"] = "image/png";
	data["width"] = image->get_width();
	data["height"] = image->get_height();
	return data;
}

void GameEndpoint::_handle_request(const Dictionary &p_request) {
	Dictionary response;
	const String request_token = p_request.has("token") ? String(p_request["token"]) : String();
	if (request_token != token) {
		response["ok"] = false;
		response["code"] = "unauthorized";
		response["message"] = "runtime token mismatch";
		_send(response);
		return;
	}
	const String method = p_request.has("method") ? String(p_request["method"]) : String();
	if (method == "runtime.ready") {
		Dictionary data;
		data["ready"] = Engine::get_singleton()->get_process_frames() > 0;
		data["frame"] = int64_t(Engine::get_singleton()->get_process_frames());
		data["elapsed_ms"] = int64_t(Time::get_singleton()->get_ticks_msec() - started_ms);
		response["ok"] = true;
		response["data"] = data;
	} else if (method == "runtime.logs") {
		Dictionary data;
		GameLog *log = GameLog::get_singleton();
		data["lines"] = log != nullptr ? log->tail() : Array();
		data["truncated"] = false;
		data["source"] = "endpoint";
		response["ok"] = true;
		response["data"] = data;
	} else if (method == "runtime.capture") {
		const Dictionary capture = _capture();
		if (capture.has("code")) {
			response["ok"] = false;
			response["code"] = capture["code"];
			response["message"] = capture.has("message") ? String(capture["message"]) : String();
			response["data"] = capture;
		} else {
			response["ok"] = true;
			response["data"] = capture;
		}
	} else if (method == "runtime.quit") {
		response["ok"] = true;
		response["data"] = Dictionary();
		_send(response);
		quit_requested = true;
		SceneTree *tree = SceneTree::get_singleton();
		if (tree != nullptr) {
			tree->quit(0);
		}
		return;
	} else {
		response["ok"] = false;
		response["code"] = "unsupported";
		response["message"] = "unknown runtime method";
	}
	_send(response);
}

void GameEndpoint::_poll_peer() {
	if (peer.is_null()) {
		return;
	}
	peer->poll();
	const StreamPeerSocket::Status status = peer->get_status();
	if (status == StreamPeerSocket::STATUS_NONE || status == StreamPeerSocket::STATUS_ERROR) {
		peer.unref();
		return;
	}
	const int available = peer->get_available_bytes();
	if (available <= 0) {
		return;
	}
	Vector<uint8_t> chunk;
	chunk.resize(available);
	int received = 0;
	const Error err = peer->get_partial_data(chunk.ptrw(), available, received);
	if (err != OK || received <= 0) {
		return;
	}
	incoming += String::utf8(reinterpret_cast<const char *>(chunk.ptr()), received);
	while (true) {
		const int newline = incoming.find("\n");
		if (newline < 0) {
			break;
		}
		const String line = incoming.substr(0, newline).strip_edges();
		incoming = incoming.substr(newline + 1);
		if (line.is_empty()) {
			continue;
		}
		const Variant parsed = JSON::parse_string(line);
		if (parsed.get_type() != Variant::DICTIONARY) {
			Dictionary error;
			error["ok"] = false;
			error["code"] = "invalid_request";
			error["message"] = "request must be a JSON object";
			_send(error);
			continue;
		}
		_handle_request(parsed);
	}
}

void GameEndpoint::poll() {
	if (server.is_valid() && server->is_listening() && peer.is_null() && server->is_connection_available()) {
		peer = server->take_connection();
		if (peer.is_valid()) {
			peer->poll();
			connected_once = true;
		}
	}
	_poll_peer();
}

} // namespace agent
