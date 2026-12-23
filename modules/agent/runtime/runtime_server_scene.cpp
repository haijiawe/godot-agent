/**************************************************************************/
/*  runtime_server_scene.cpp                                              */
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

// Scene tree, capture-adjacent state and profiler methods (runtime.scene).

namespace agent {

Dictionary GameEndpoint::_scene_state() {
	Dictionary data;
	SceneTree *tree = SceneTree::get_singleton();
	data["available"] = tree != nullptr;
	if (tree == nullptr) {
		return data;
	}
	Node *current = tree->get_current_scene();
	data["has_scene"] = current != nullptr;
	data["scene_path"] = current != nullptr ? current->get_scene_file_path() : String();
	data["scene_name"] = current != nullptr ? String(current->get_name()) : String();
	data["paused"] = tree->is_paused();
	Node *root = tree->get_root();
	data["root_children"] = root != nullptr ? root->get_child_count() : 0;
	Engine *engine = Engine::get_singleton();
	data["frame"] = engine != nullptr ? int64_t(engine->get_process_frames()) : 0;
	return data;
}

bool GameEndpoint::_handle_scene(const Dictionary &p_params, Dictionary &r_data, String &r_code, String &r_message) {
	SceneTree *tree = SceneTree::get_singleton();
	if (tree == nullptr) {
		r_code = "unsupported";
		r_message = "runtime.scene needs a running SceneTree";
		return false;
	}
	const String action = p_params.has("action") ? String(p_params["action"]).strip_edges().to_lower() : String("state");
	Dictionary data = _scene_state();
	if (action == "state") {
		r_data = data;
		return true;
	}
	if (action == "pause" || action == "resume") {
		tree->set_pause(action == "pause");
		r_data = _scene_state();
		return true;
	}
	if (action == "change") {
		const String scene_path = p_params.has("scene_path") ? String(p_params["scene_path"]).strip_edges() : String();
		if (!scene_path.begins_with("res://")) {
			r_code = "invalid_params";
			r_message = "runtime.scene action=change needs a res:// scene path";
			data["scene_path"] = scene_path;
			r_data = data;
			return false;
		}
		const String lower = scene_path.to_lower();
		if (!lower.ends_with(".tscn") && !lower.ends_with(".scn")) {
			r_code = "invalid_params";
			r_message = "runtime.scene action=change only accepts .tscn or .scn";
			data["scene_path"] = scene_path;
			r_data = data;
			return false;
		}
		if (!ResourceLoader::exists(scene_path, "PackedScene")) {
			r_code = "not_found";
			r_message = "scene does not exist or is not a PackedScene";
			data["scene_path"] = scene_path;
			r_data = data;
			return false;
		}
		const String previous = String(data.get("scene_path", ""));
		const Error error = tree->change_scene_to_file(scene_path);
		data = _scene_state();
		data["previous_scene_path"] = previous;
		data["requested_scene_path"] = scene_path;
		data["accepted"] = error == OK;
		data["pending"] = error == OK;
		data["change_error"] = int(error);
		r_data = data;
		if (error != OK) {
			r_code = "scene_change_failed";
			r_message = "SceneTree::change_scene_to_file returned error " + String::num_int64(int64_t(error));
			return false;
		}
		return true;
	}
	if (action == "reload") {
		if (tree->get_current_scene() == nullptr) {
			r_code = "precondition_failed";
			r_message = "runtime.scene action=reload needs a current scene";
			r_data = data;
			return false;
		}
		const String previous = String(data.get("scene_path", ""));
		const Error error = tree->reload_current_scene();
		data = _scene_state();
		data["previous_scene_path"] = previous;
		data["accepted"] = error == OK;
		data["pending"] = error == OK;
		data["reload_error"] = int(error);
		r_data = data;
		if (error != OK) {
			r_code = "scene_reload_failed";
			r_message = "SceneTree::reload_current_scene returned error " + String::num_int64(int64_t(error));
			return false;
		}
		return true;
	}
	r_code = "invalid_params";
	r_message = "runtime.scene action must be state, pause, resume, change or reload";
	r_data = data;
	return false;
}

Dictionary GameEndpoint::_state() {
	Dictionary data;
	Engine *engine = Engine::get_singleton();
	data["ready"] = engine != nullptr && engine->get_process_frames() > 0;
	data["frame"] = engine != nullptr ? int64_t(engine->get_process_frames()) : 0;
	data["physics_frame"] = engine != nullptr ? int64_t(engine->get_physics_frames()) : 0;
	data["elapsed_ms"] = game_elapsed_ms;
	data["wall_elapsed_ms"] = int64_t(Time::get_singleton()->get_ticks_msec() - started_ms);
	if (engine != nullptr) {
		data["time_scale"] = engine->get_time_scale();
		data["effective_time_scale"] = engine->get_effective_time_scale();
		data["frozen"] = Math::is_zero_approx(engine->get_effective_time_scale());
	}
	Array pressed;
	for (const StringName &action : pressed_actions) {
		pressed.push_back(String(action));
	}
	pressed.sort();
	data["pressed_actions"] = pressed;
	const int64_t frame = engine != nullptr ? int64_t(engine->get_process_frames()) : 0;
	bool pending = step_pending;
	if (pending) {
		data["step_target_frame"] = step_target_frame;
		if (frame >= step_target_frame) {
			pending = false;
		}
	}
	step_pending = pending;
	data["step_pending"] = pending;
	data["commands"] = host != nullptr ? host->list_game_commands() : Array();
	data["object_handles"] = objects.handle_count();
	return data;
}

Dictionary GameEndpoint::_stats() {
	Dictionary data;
	Performance *performance = Performance::get_singleton();
	if (performance != nullptr) {
		data["fps"] = performance->get_monitor(Performance::TIME_FPS);
		data["process_ms"] = performance->get_monitor(Performance::TIME_PROCESS) * 1000.0;
		data["physics_ms"] = performance->get_monitor(Performance::TIME_PHYSICS_PROCESS) * 1000.0;
		data["navigation_ms"] = performance->get_monitor(Performance::TIME_NAVIGATION_PROCESS) * 1000.0;
		data["memory_static"] = int64_t(performance->get_monitor(Performance::MEMORY_STATIC));
		data["objects"] = int64_t(performance->get_monitor(Performance::OBJECT_COUNT));
		data["resources"] = int64_t(performance->get_monitor(Performance::OBJECT_RESOURCE_COUNT));
		data["nodes"] = int64_t(performance->get_monitor(Performance::OBJECT_NODE_COUNT));
		data["orphan_nodes"] = int64_t(performance->get_monitor(Performance::OBJECT_ORPHAN_NODE_COUNT));
		data["draw_calls"] = int64_t(performance->get_monitor(Performance::RENDER_TOTAL_DRAW_CALLS_IN_FRAME));
		data["primitives"] = int64_t(performance->get_monitor(Performance::RENDER_TOTAL_PRIMITIVES_IN_FRAME));
		data["video_mem"] = int64_t(performance->get_monitor(Performance::RENDER_VIDEO_MEM_USED));
		data["physics_2d_active"] = int64_t(performance->get_monitor(Performance::PHYSICS_2D_ACTIVE_OBJECTS));
		data["physics_3d_active"] = int64_t(performance->get_monitor(Performance::PHYSICS_3D_ACTIVE_OBJECTS));
		data["navigation_regions"] = int64_t(performance->get_monitor(Performance::NAVIGATION_REGION_COUNT));
		data["navigation_agents"] = int64_t(performance->get_monitor(Performance::NAVIGATION_AGENT_COUNT));
		data["navigation_polygons"] = int64_t(performance->get_monitor(Performance::NAVIGATION_POLYGON_COUNT));
	}
	Engine *engine = Engine::get_singleton();
	if (engine != nullptr) {
		data["frames_drawn"] = int64_t(engine->get_frames_drawn());
		data["process_frames"] = int64_t(engine->get_process_frames());
		data["physics_frames"] = int64_t(engine->get_physics_frames());
	}
	SceneTree *tree = SceneTree::get_singleton();
	if (tree != nullptr) {
		Ref<MultiplayerAPI> multiplayer = tree->get_multiplayer();
		if (multiplayer.is_valid()) {
			Dictionary net;
			net["unique_id"] = multiplayer->get_unique_id();
			net["is_server"] = multiplayer->is_server();
			net["has_peer"] = multiplayer->has_multiplayer_peer();
			Array peers;
			const Vector<int> peer_ids = multiplayer->get_peer_ids();
			for (int i = 0; i < peer_ids.size(); i++) {
				peers.push_back(peer_ids[i]);
			}
			net["peers"] = peers;
			net["peer_count"] = peers.size();
			data["multiplayer"] = net;
		}
	}
	XRServer *xr = XRServer::get_singleton();
	if (xr != nullptr) {
		Dictionary xr_data;
		xr_data["interface_count"] = xr->get_interface_count();
		const Ref<XRInterface> primary = xr->get_primary_interface();
		xr_data["primary_interface"] = primary.is_valid() ? String(primary->get_name()) : String();
		xr_data["tracker_count"] = xr->get_trackers(XRServer::TRACKER_ANY).size();
		xr_data["world_scale"] = xr->get_world_scale();
		data["xr"] = xr_data;
	}
	OS *os = OS::get_singleton();
	if (os != nullptr) {
		Dictionary system;
		system["name"] = os->get_name();
		system["version"] = os->get_version();
		system["locale"] = os->get_locale();
		system["processor_count"] = os->get_processor_count();
		system["ticks_msec"] = int64_t(os->get_ticks_msec());
		system["headless"] = DisplayServer::get_singleton() == nullptr ||
				DisplayServer::get_singleton()->get_name() == "headless";
		data["system"] = system;
	}
	DisplayServer *display = DisplayServer::get_singleton();
	if (display != nullptr) {
		Dictionary display_data;
		display_data["name"] = display->get_name();
		display_data["screen_count"] = display->get_screen_count();
		display_data["primary_screen"] = display->get_primary_screen();
		const Size2i screen_size = display->screen_get_size(display->get_primary_screen());
		display_data["screen_width"] = screen_size.x;
		display_data["screen_height"] = screen_size.y;
		const Size2i window_size = display->window_get_size();
		display_data["window_width"] = window_size.x;
		display_data["window_height"] = window_size.y;
		display_data["window_mode"] = int(display->window_get_mode());
		data["display"] = display_data;
	}
	AudioServer *audio = AudioServer::get_singleton();
	if (audio != nullptr) {
		Dictionary audio_data;
		audio_data["driver"] = audio->get_driver_name();
		audio_data["output_device"] = audio->get_output_device();
		audio_data["mix_rate"] = audio->get_mix_rate();
		audio_data["speaker_mode"] = int(audio->get_speaker_mode());
		audio_data["output_latency_ms"] = audio->get_output_latency() * 1000.0;
		data["audio"] = audio_data;
	}
	RenderingServer *rendering = RenderingServer::get_singleton();
	if (rendering != nullptr) {
		Dictionary render_data;
		render_data["driver"] = rendering->get_current_rendering_driver_name();
		render_data["method"] = rendering->get_current_rendering_method();
		render_data["adapter"] = rendering->get_video_adapter_name();
		render_data["vendor"] = rendering->get_video_adapter_vendor();
		render_data["api_version"] = rendering->get_video_adapter_api_version();
		data["rendering"] = render_data;
	}
	return data;
}

Dictionary GameEndpoint::_profile(int p_frames) const {
	Dictionary data;
	const int available = profile_history.size();
	const int count = MIN(MAX(p_frames, 0), available);
	data["samples"] = count;
	data["requested"] = p_frames;
	data["capacity"] = int(PROFILE_HISTORY_LIMIT);
	if (count <= 0) {
		data["metrics"] = Dictionary();
		return data;
	}
	const int start = available - count;
	const Dictionary &first = profile_history[start];
	const Array keys = first.keys();
	Dictionary metrics;
	for (int k = 0; k < keys.size(); k++) {
		const String key = keys[k];
		const Variant first_value = first.get(key, Variant());
		if (first_value.get_type() != Variant::FLOAT && first_value.get_type() != Variant::INT) {
			continue;
		}
		double sum = 0.0;
		double minimum = 0.0;
		double maximum = 0.0;
		double last = 0.0;
		for (int i = 0; i < count; i++) {
			const Variant value = profile_history[start + i].get(key, Variant());
			if (value.get_type() != Variant::FLOAT && value.get_type() != Variant::INT) {
				continue;
			}
			const double number = double(value);
			if (i == 0) {
				minimum = number;
				maximum = number;
			} else {
				minimum = MIN(minimum, number);
				maximum = MAX(maximum, number);
			}
			sum += number;
			last = number;
		}
		Dictionary metric;
		metric["avg"] = sum / double(count);
		metric["min"] = minimum;
		metric["max"] = maximum;
		metric["last"] = last;
		metrics[key] = metric;
	}
	data["metrics"] = metrics;
	return data;
}

Dictionary GameEndpoint::_script_profile_data() const {
	Dictionary data;
	data["active"] = script_profile_active;
	data["started_at_ms"] = script_profile_started_ms;
	data["elapsed_ms"] = script_profile_started_ms > 0
			? int64_t(Time::get_singleton()->get_ticks_msec()) - script_profile_started_ms
			: 0;

	struct Row {
		String language;
		String signature;
		uint64_t call_count = 0;
		uint64_t total_time = 0;
		uint64_t self_time = 0;
		uint64_t internal_time = 0;
	};
	struct RowSort {
		bool operator()(const Row &p_a, const Row &p_b) const {
			return p_a.self_time > p_b.self_time;
		}
	};

	Vector<Row> rows;
	bool truncated = false;
	int languages_with_data = 0;
	const int language_count = ScriptServer::get_language_count();
	for (int i = 0; i < language_count; i++) {
		ScriptLanguage *language = ScriptServer::get_language(i);
		if (language == nullptr) {
			continue;
		}
		constexpr int MAX_ROWS = 8192;
		Vector<ScriptLanguage::ProfilingInfo> info;
		info.resize(MAX_ROWS);
		const int count = language->profiling_get_accumulated_data(info.ptrw(), MAX_ROWS);
		if (count >= MAX_ROWS) {
			truncated = true;
		}
		bool language_has_data = false;
		for (int j = 0; j < count; j++) {
			const ScriptLanguage::ProfilingInfo &entry = info[j];
			if (entry.call_count == 0) {
				continue;
			}
			Row row;
			row.language = language->get_name();
			row.signature = String(entry.signature);
			row.call_count = entry.call_count;
			row.total_time = entry.total_time;
			row.self_time = entry.self_time;
			row.internal_time = entry.internal_time;
			rows.push_back(row);
			language_has_data = true;
		}
		if (language_has_data) {
			languages_with_data++;
		}
	}
	rows.sort_custom<RowSort>();

	Array functions;
	for (int i = 0; i < rows.size(); i++) {
		Dictionary item;
		item["language"] = rows[i].language;
		item["signature"] = rows[i].signature;
		item["call_count"] = rows[i].call_count;
		item["total_time_us"] = rows[i].total_time;
		item["self_time_us"] = rows[i].self_time;
		item["internal_time_us"] = rows[i].internal_time;
		item["total_time_ms"] = double(rows[i].total_time) / 1000.0;
		item["self_time_ms"] = double(rows[i].self_time) / 1000.0;
		functions.push_back(item);
	}
	data["functions"] = functions;
	data["function_count"] = functions.size();
	data["languages_with_data"] = languages_with_data;
	data["truncated"] = truncated;
	return data;
}

bool GameEndpoint::_handle_script_profile(const Dictionary &p_params, Dictionary &r_data,
		String &r_code, String &r_message) {
	const String action = p_params.has("action") ? String(p_params["action"]).strip_edges() : String("read");
	if (action == "start") {
		const bool already_active = script_profile_active;
		if (!script_profile_active) {
			for (int i = 0; i < ScriptServer::get_language_count(); i++) {
				ScriptLanguage *language = ScriptServer::get_language(i);
				if (language != nullptr) {
					language->profiling_set_save_native_calls(true);
					language->profiling_start();
				}
			}
			script_profile_active = true;
			script_profile_started_ms = int64_t(Time::get_singleton()->get_ticks_msec());
		}
		r_data = _script_profile_data();
		r_data["started"] = true;
		r_data["already_active"] = already_active;
		return true;
	}
	if (action == "stop") {
		if (script_profile_active) {
			for (int i = 0; i < ScriptServer::get_language_count(); i++) {
				ScriptLanguage *language = ScriptServer::get_language(i);
				if (language != nullptr) {
					language->profiling_stop();
				}
			}
			script_profile_active = false;
		}
		r_data = _script_profile_data();
		r_data["stopped"] = true;
		return true;
	}
	if (action == "read") {
		r_data = _script_profile_data();
		return true;
	}
	r_code = "invalid_params";
	r_message = "script profile action must be start, stop or read";
	return false;
}

void GameEndpoint::_m_runtime_scene(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	(void)p_method;
	Dictionary data;
	String code = "ok";
	String message;
	if (_handle_scene(p_params, data, code, message)) {
		r_response["ok"] = true;
		r_response["data"] = data;
	} else {
		r_response["ok"] = false;
		r_response["code"] = code;
		r_response["message"] = message;
		r_response["data"] = data;
	}
}

} // namespace agent
