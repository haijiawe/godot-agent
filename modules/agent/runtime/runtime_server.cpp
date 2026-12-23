/**************************************************************************/
/*  runtime_server.cpp                                                    */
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

#include "runtime/runtime_server_internal.h"

// Core of the game-side runtime endpoint: logging tail, UPnP sweep, socket framing and
// the per-method dispatch table. Method handlers live in the sibling runtime_server_*.cpp
// files and register themselves through _register_methods().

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
		host(p_host),
		objects(p_host) {
	_register_methods();
}

void UpnpDiscovery::run() {
	{
		MutexLock<Mutex> lock(mutex);
		started = true;
	}
	int result = -1;
	int count = 0;
	Ref<RefCounted> discovered;
	Object *raw = ClassDB::instantiate("UPNP");
	RefCounted *ref_counted = Object::cast_to<RefCounted>(raw);
	if (ref_counted != nullptr) {
		discovered = Ref<RefCounted>(ref_counted);
		result = int(discovered->call("discover", 1000));
		count = int(discovered->call("get_device_count"));
	} else if (raw != nullptr) {
		memdelete(raw);
	}
	{
		MutexLock<Mutex> lock(mutex);
		upnp = discovered;
		discover_result = result;
		device_count = count;
		state = 2;
	}
	unreference();
}

void GameEndpoint::_adopt_upnp_result() {
	if (upnp_discovery.is_null()) {
		return;
	}
	Ref<RefCounted> discovered;
	{
		MutexLock<Mutex> lock(upnp_discovery->mutex);
		if (upnp_discovery->state != 2) {
			return;
		}
		discovered = upnp_discovery->upnp;
	}
	if (discovered.is_valid() && upnp_instance != discovered) {
		upnp_instance = discovered;
	}
}

GameEndpoint::~GameEndpoint() {
	_clear_signal_watch();
	objects.clear();
	_release_actions();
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
	incoming.clear();
	outgoing.clear();
	outgoing_offset = 0;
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
	const int pending = outgoing.size() - outgoing_offset;
	if (int64_t(pending) + int64_t(utf8.length()) > MAX_RUNTIME_OUTGOING_BYTES) {
		// A client that never drains must not grow the game's memory without
		// bound. Drop the connection; the editor will reconnect on next request.
		outgoing.clear();
		outgoing_offset = 0;
		peer.unref();
		return;
	}
	const int start = outgoing.size();
	outgoing.resize(start + utf8.length());
	memcpy(outgoing.ptrw() + start, utf8.get_data(), utf8.length());
	_flush_outgoing(false);
}

void GameEndpoint::_flush_outgoing(bool p_block) {
	if (peer.is_null()) {
		outgoing.clear();
		outgoing_offset = 0;
		return;
	}
	const uint64_t deadline = Time::get_singleton()->get_ticks_msec() + 1000;
	PollBackoff poll_wait(2);
	while (outgoing_offset < outgoing.size()) {
		int sent = 0;
		const Error err = peer->put_partial_data(
				outgoing.ptr() + outgoing_offset,
				outgoing.size() - outgoing_offset, sent);
		if (sent > 0) {
			outgoing_offset += sent;
			poll_wait.reset();
		}
		if (err == ERR_BUSY || (err == OK && sent == 0)) {
			if (!p_block || Time::get_singleton()->get_ticks_msec() >= deadline) {
				break;
			}
			peer->poll();
			poll_wait.wait();
			continue;
		}
		if (err != OK) {
			outgoing.clear();
			outgoing_offset = 0;
			peer.unref();
			return;
		}
	}
	if (outgoing_offset >= outgoing.size()) {
		outgoing.clear();
		outgoing_offset = 0;
	} else if (outgoing_offset > OUTGOING_COMPACT_THRESHOLD) {
		outgoing = outgoing.slice(outgoing_offset);
		outgoing_offset = 0;
	}
}

void GameEndpoint::_release_actions() {
	Input *input = Input::get_singleton();
	if (input != nullptr) {
		for (const StringName &action : pressed_actions) {
			input->action_release(action);
		}
	}
	if (!pointer_states.is_empty()) {
		SceneTree *tree = SceneTree::get_singleton();
		Viewport *root = tree != nullptr ? tree->get_root() : nullptr;
		Vector<String> keys;
		for (const KeyValue<String, PointerState> &kv : pointer_states) {
			keys.push_back(kv.key);
		}
		for (const String &key : keys) {
			HashMap<String, PointerState>::Iterator it = pointer_states.find(key);
			if (!it) {
				continue;
			}
			PointerState &state = it->value;
			if (state.mask.is_empty()) {
				continue;
			}
			Viewport *viewport = nullptr;
			if (root != nullptr) {
				if (key == String(root->get_path())) {
					viewport = root;
				} else {
					viewport = Object::cast_to<Viewport>(root->get_node_or_null(NodePath(key)));
				}
			}
			const MouseButton buttons[] = { MouseButton::LEFT, MouseButton::RIGHT, MouseButton::MIDDLE };
			for (MouseButton button : buttons) {
				const MouseButtonMask bit = _mask_for_button(button);
				if (!state.mask.has_flag(bit)) {
					continue;
				}
				state.mask.clear_flag(bit);
				Ref<InputEventMouseButton> event;
				event.instantiate();
				event->set_button_index(button);
				event->set_pressed(false);
				event->set_position(state.last_position);
				event->set_global_position(state.last_position);
				event->set_button_mask(state.mask);
				if (viewport != nullptr) {
					_send_input_event(viewport, event);
				} else if (input != nullptr) {
					input->parse_input_event(event);
				}
			}
		}
	}
	pressed_actions.clear();
	pointer_states.clear();
	timed_releases.clear();
}

void GameEndpoint::_release_timed() {
	if (timed_releases.is_empty()) {
		return;
	}
	Input *input = Input::get_singleton();
	if (input == nullptr) {
		timed_releases.clear();
		return;
	}
	const uint64_t now = Time::get_singleton()->get_ticks_msec();
	for (int i = timed_releases.size() - 1; i >= 0; i--) {
		const TimedRelease &release = timed_releases[i];
		if (now < release.due_ms) {
			continue;
		}
		Viewport *viewport = Object::cast_to<Viewport>(ObjectDB::get_instance(release.viewport_id));
		if (release.joypad) {
			Ref<InputEventJoypadButton> event;
			event.instantiate();
			event->set_button_index(JoyButton(release.joy_button));
			event->set_pressed(false);
			event->set_pressure(0.0f);
			_send_input_event(viewport, event);
		} else {
			for (int key : release.keys) {
				Ref<InputEventKey> event;
				event.instantiate();
				event->set_keycode(Key(key));
				event->set_physical_keycode(Key(key));
				event->set_key_label(Key(key));
				event->set_pressed(false);
				event->set_echo(false);
				_send_input_event(viewport, event);
			}
		}
		timed_releases.remove_at(i);
	}
}

void GameEndpoint::_register_method(const char *p_name, MethodHandler p_handler) {
	method_handlers.insert(StringName(p_name), p_handler);
}

void GameEndpoint::_register_methods() {
	_register_method("runtime.ready", &GameEndpoint::_m_runtime_state);
	_register_method("runtime.state", &GameEndpoint::_m_runtime_state);
	_register_method("runtime.stats", &GameEndpoint::_m_runtime_stats);
	_register_method("runtime.multiplayer", &GameEndpoint::_m_runtime_multiplayer);
	_register_method("runtime.xr", &GameEndpoint::_m_runtime_multiplayer);
	_register_method("runtime.profile", &GameEndpoint::_m_runtime_profile);
	_register_method("runtime.profile.script", &GameEndpoint::_m_runtime_script_profile);
	_register_method("runtime.logs", &GameEndpoint::_m_runtime_logs);
	_register_method("runtime.capture", &GameEndpoint::_m_runtime_capture);
	_register_method("runtime.signal", &GameEndpoint::_m_runtime_signal);
	_register_method("runtime.pick", &GameEndpoint::_m_runtime_pick);
	_register_method("runtime.input", &GameEndpoint::_m_runtime_input);
	_register_method("runtime.time", &GameEndpoint::_m_runtime_time);
	_register_method("runtime.scene", &GameEndpoint::_m_runtime_scene);
	_register_method("runtime.audio", &GameEndpoint::_m_runtime_audio);
	_register_method("runtime.animation", &GameEndpoint::_m_runtime_animation);
	_register_method("runtime.step", &GameEndpoint::_m_runtime_step);
	_register_method("runtime.object", &GameEndpoint::_m_runtime_object);
	_register_method("runtime.ui", &GameEndpoint::_m_runtime_ui);
	_register_method("runtime.commands", &GameEndpoint::_m_runtime_commands);
	_register_method("runtime.command", &GameEndpoint::_m_runtime_command);
	_register_method("runtime.script", &GameEndpoint::_m_runtime_script);
	_register_method("runtime.release_all", &GameEndpoint::_m_runtime_release_all);
}

void GameEndpoint::_handle_request(const Dictionary &p_request) {
	Dictionary response;
	if (p_request.has("id")) {
		response["id"] = p_request["id"];
	}
	const String request_token = p_request.has("token") ? String(p_request["token"]) : String();
	if (request_token != token) {
		response["ok"] = false;
		response["code"] = "unauthorized";
		response["message"] = "runtime token mismatch";
		_send(response);
		return;
	}
	const String method = p_request.has("method") ? String(p_request["method"]) : String();
	const Dictionary params = p_request.get("params", Dictionary());
	// runtime.quit tears the process down before the normal send path completes, so it
	// keeps its early return here instead of going through the handler table.
	if (method == "runtime.quit") {
		_release_actions();
		objects.clear();
		response["ok"] = true;
		response["data"] = Dictionary();
		_send(response);
		// SceneTree::quit() tears down the process; make sure the response is
		// on the wire before the socket disappears with it.
		_flush_outgoing(true);
		quit_requested = true;
		SceneTree *tree = SceneTree::get_singleton();
		if (tree != nullptr) {
			tree->quit(0);
		}
		return;
	}
	MethodHandler *handler = method_handlers.getptr(StringName(method));
	if (handler == nullptr) {
		response["ok"] = false;
		response["code"] = "unsupported";
		response["message"] = "unknown runtime method";
	} else {
		(this->**handler)(method, params, response);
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
		incoming.clear();
		outgoing.clear();
		outgoing_offset = 0;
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
	incoming.append_array(chunk.slice(0, received));
	if (int64_t(incoming.size()) > MAX_RUNTIME_REQUEST_BYTES) {
		peer.unref();
		incoming.clear();
		outgoing.clear();
		outgoing_offset = 0;
		return;
	}
	// Consume lines by offset and compact once: reassigning incoming inside the
	// loop copies the whole tail per line, which turns a burst of N lines into
	// O(N^2) even though the total body is capped.
	int consumed = 0;
	while (true) {
		int newline = -1;
		for (int i = consumed; i < incoming.size(); i++) {
			if (incoming[i] == '\n') {
				newline = i;
				break;
			}
		}
		if (newline < 0) {
			break;
		}
		const String line = String::utf8(
				reinterpret_cast<const char *>(incoming.ptr() + consumed), newline - consumed)
									.strip_edges();
		consumed = newline + 1;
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
	if (consumed > 0) {
		incoming = incoming.slice(consumed);
	}
}

void GameEndpoint::poll() {
	const uint64_t now_usec = Time::get_singleton()->get_ticks_usec();
	if (last_poll_usec != 0) {
		Engine *engine = Engine::get_singleton();
		const double scale = engine != nullptr ? MAX(0.0, engine->get_effective_time_scale()) : 1.0;
		game_elapsed_ms += double(now_usec - last_poll_usec) / 1000.0 * scale;
	}
	last_poll_usec = now_usec;
	if (server.is_valid() && server->is_listening() && peer.is_null() && server->is_connection_available()) {
		peer = server->take_connection();
		if (peer.is_valid()) {
			peer->poll();
			connected_once = true;
			incoming.clear();
			outgoing.clear();
			outgoing_offset = 0;
		}
	}
	_poll_peer();
	_flush_outgoing(false);
	_release_timed();
	profile_history.push_back(_stats());
	while (profile_history.size() > PROFILE_HISTORY_LIMIT) {
		profile_history.remove_at(0);
	}
}

} // namespace agent
