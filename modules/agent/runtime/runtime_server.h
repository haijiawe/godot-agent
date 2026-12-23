/**************************************************************************/
/*  runtime_server.h                                                      */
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

#include "runtime/game_object_service.h"

#include "core/input/input_event.h"
#include "core/io/logger.h"
#include "core/io/stream_peer_tcp.h"
#include "core/io/tcp_server.h"
#include "core/object/object_id.h"
#include "core/object/ref_counted.h"
#include "core/os/mutex.h"
#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/variant/dictionary.h"

class SubViewportContainer;
class Viewport;
class Node;

namespace agent {

class AgentHost;
struct SignalWatch;

// A UPNP sweep that runs off the game thread. UPNP::discover walks every local
// interface and ignores the requested budget, so it must never run inside a
// request/response call: a 200 ms request blocked a caller past a 15 s timeout
// on a machine with VPN/WSL adapters. The task owns its own UPNP instance,
// runs the sweep to completion, then hands the populated instance to the game
// thread. It self-references while queued so tearing the run down cannot free
// it mid-sweep.
class UpnpDiscovery : public RefCounted {
public:
	Mutex mutex;
	int state = 0; // 1 running, 2 done
	bool started = false;
	int discover_result = -1;
	int device_count = 0;
	Ref<RefCounted> upnp;
	void run();
};

// The game process owns stdout; this logger keeps a bounded in-memory tail for
// runtime.logs without making the editor open the child's log file while it is
// still being written.
class GameLog : public Logger {
	static GameLog *singleton;
	mutable Mutex mutex;
	Vector<String> lines;
	bool truncated = false;

public:
	static GameLog *ensure_installed();
	static GameLog *get_singleton() { return singleton; }

	virtual void logv(const char *p_format, va_list p_list, bool p_err) override;
	Array tail() const;
};

// The game-side endpoint exposes a narrow set of runtime control methods. It
// is not a remote tool dispatcher and never touches project files.
class GameEndpoint {
	AgentHost *host = nullptr;
	Ref<TCPServer> server;
	Ref<StreamPeerTCP> peer;
	String token;
	String run_id;
	Vector<uint8_t> incoming;
	Vector<uint8_t> outgoing;
	int outgoing_offset = 0;
	uint64_t started_ms = 0;
	uint64_t last_poll_usec = 0;
	double game_elapsed_ms = 0.0;
	bool quit_requested = false;
	bool connected_once = false;
	int64_t step_target_frame = 0;
	bool step_pending = false;
	HashSet<StringName> pressed_actions;
	GameObjectService objects;
	Ref<RefCounted> upnp_instance;
	Ref<UpnpDiscovery> upnp_discovery;
	int64_t upnp_task_id = -1;

	struct PointerState {
		Vector2 last_position;
		BitField<MouseButtonMask> mask = MouseButtonMask::NONE;
		bool headless_entered = false;
	};
	HashMap<String, PointerState> pointer_states;

	struct InputTarget {
		Viewport *viewport = nullptr;
		SubViewportContainer *container = nullptr;
		Size2 coordinate_size;
	};

	struct TimedRelease {
		uint64_t due_ms = 0;
		bool joypad = false;
		Vector<int> keys;
		int joy_button = -1;
		ObjectID viewport_id;
	};
	Vector<TimedRelease> timed_releases;
	Vector<Dictionary> profile_history;
	bool script_profile_active = false;
	int64_t script_profile_started_ms = 0;
	SignalWatch *signal_watch = nullptr;

	void _send(const Dictionary &p_message);
	void _flush_outgoing(bool p_block = false);
	void _handle_request(const Dictionary &p_request);
	Dictionary _capture(const Dictionary &p_params);
	Dictionary _state();
	Dictionary _stats();
	Dictionary _profile(int p_frames) const;
	Dictionary _script_profile_data() const;
	bool _handle_script_profile(const Dictionary &p_params, Dictionary &r_data, String &r_code, String &r_message);
	Dictionary _scene_state();
	bool _handle_scene(const Dictionary &p_params, Dictionary &r_data, String &r_code, String &r_message);
	bool _handle_signal(const Dictionary &p_params, Dictionary &r_data, String &r_code, String &r_message);
	void _clear_signal_watch();
	Viewport *_resolve_viewport(const Dictionary &p_params, const String &p_tool, Dictionary &r_data, String &r_code, String &r_message, SubViewportContainer **r_container = nullptr);
	bool _resolve_input_target(const Dictionary &p_params, const String &p_tool, InputTarget &r_target, Dictionary &r_data, String &r_code, String &r_message);
	bool _map_input_position(const InputTarget &p_target, const Vector2 &p_position, Vector2 &r_viewport_position, String &r_message);
	void _fill_input_target(Dictionary &r_data, const InputTarget &p_target);
	void _parse_drag_path(const Dictionary &p_params, const InputTarget &p_target, bool &r_valid, Vector2 &r_from, Vector2 &r_to,
			Vector<Vector2> &r_path_points, bool &r_use_path, Dictionary &r_response);
	PointerState &_pointer_state(Viewport *p_viewport);
	void _send_input_event(Viewport *p_viewport, const Ref<InputEvent> &p_event);
	void _send_gui_event(Viewport *p_viewport, const Ref<InputEvent> &p_event);
	bool _handle_ui(const Dictionary &p_params, bool p_dry_run, Dictionary &r_data, String &r_code, String &r_message);
	bool _handle_pick(const Dictionary &p_params, Dictionary &r_data, String &r_code, String &r_message);
	bool _handle_audio(const Dictionary &p_params, bool p_dry_run, Dictionary &r_data, String &r_code, String &r_message);
	bool _handle_animation(const Dictionary &p_params, bool p_dry_run, Dictionary &r_data, String &r_code, String &r_message);
	bool _handle_animation_tree(const Dictionary &p_params, bool p_dry_run, Dictionary &r_data, String &r_code, String &r_message);
	bool _handle_multiplayer(const Dictionary &p_params, Dictionary &r_data, String &r_code, String &r_message);
	bool _handle_xr(const Dictionary &p_params, Dictionary &r_data, String &r_code, String &r_message);
	Node *_resolve_rpc_node(const String &p_path, Dictionary &r_data, String &r_code, String &r_message);
	void _release_actions();
	void _release_timed();
	void _poll_peer();
	void _adopt_upnp_result();

	// Per-method dispatch table. The handlers live in the sibling runtime_server_*.cpp files
	// (basic / scene / input / ui / signal / audio / animation / multiplayer); runtime.quit
	// stays special-cased in _handle_request because it must flush before the tree dies.
	using MethodHandler = void (GameEndpoint::*)(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	HashMap<StringName, MethodHandler> method_handlers;
	void _register_method(const char *p_name, MethodHandler p_handler);
	void _register_methods();
	void _m_runtime_state(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	void _m_runtime_stats(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	void _m_runtime_multiplayer(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	void _m_runtime_profile(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	void _m_runtime_script_profile(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	void _m_runtime_logs(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	void _m_runtime_capture(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	void _m_runtime_signal(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	void _m_runtime_pick(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	void _m_runtime_input(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	void _m_runtime_time(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	void _m_runtime_scene(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	void _m_runtime_audio(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	void _m_runtime_animation(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	void _m_runtime_step(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	void _m_runtime_object(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	void _m_runtime_ui(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	void _m_runtime_commands(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	void _m_runtime_command(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	void _m_runtime_script(const String &p_method, const Dictionary &p_params, Dictionary &r_response);
	void _m_runtime_release_all(const String &p_method, const Dictionary &p_params, Dictionary &r_response);

public:
	GameEndpoint(AgentHost *p_host);
	~GameEndpoint();

	bool start(int p_port, const String &p_token, const String &p_run_id);
	void poll();
	bool is_quit_requested() const { return quit_requested; }
	const String &get_run_id() const { return run_id; }
};

} // namespace agent
