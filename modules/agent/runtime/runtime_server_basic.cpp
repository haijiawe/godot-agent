/**************************************************************************/
/*  runtime_server_basic.cpp                                              */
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

// Session / core runtime methods: state, stats, profile, logs, capture, time, step,
// game commands, debug scripts and release_all.

namespace agent {

Dictionary GameEndpoint::_capture(const Dictionary &p_params) {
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
	Dictionary viewport_data;
	String viewport_code;
	String viewport_message;
	viewport = _resolve_viewport(p_params, "runtime.capture", viewport_data, viewport_code, viewport_message);
	if (viewport == nullptr) {
		data["code"] = viewport_code;
		data["message"] = viewport_message;
		for (const String &key : { String("viewport"), String("container"), String("matches") }) {
			if (viewport_data.has(key)) {
				data[key] = viewport_data[key];
			}
		}
		return data;
	}
	if (viewport_data.has("container")) {
		data["container"] = viewport_data["container"];
	}
	const Ref<ViewportTexture> texture = viewport->get_texture();
	if (texture.is_null()) {
		data["code"] = "unsupported";
		data["reason"] = "no_renderer";
		return data;
	}
	Ref<Image> image = texture->get_image();
	if (image.is_null() || image->is_empty()) {
		data["code"] = "unsupported";
		data["reason"] = "no_renderer";
		return data;
	}
	const int max_width = CLAMP(p_params.has("max_width") ? int(p_params["max_width"]) : 0, 0, 4096);
	if (max_width > 0 && image->get_width() > max_width) {
		const int height = MAX(1, image->get_height() * max_width / image->get_width());
		image->resize(max_width, height, Image::INTERPOLATE_BILINEAR);
	}
	const bool has_sample_x = p_params.has("sample_x") && double(p_params["sample_x"]) >= 0.0;
	const bool has_sample_y = p_params.has("sample_y") && double(p_params["sample_y"]) >= 0.0;
	if (has_sample_x != has_sample_y) {
		data["code"] = "invalid_params";
		data["message"] = "sample_x and sample_y must be provided together";
		return data;
	}
	if (has_sample_x) {
		const double sample_x = double(p_params["sample_x"]);
		const double sample_y = double(p_params["sample_y"]);
		if (sample_x < 0.0 || sample_x > 1.0 || sample_y < 0.0 || sample_y > 1.0) {
			data["code"] = "invalid_params";
			data["message"] = "sample_x and sample_y must be within 0..1";
			return data;
		}
		const int pixel_x = CLAMP(int(sample_x * double(image->get_width() - 1)), 0, image->get_width() - 1);
		const int pixel_y = CLAMP(int(sample_y * double(image->get_height() - 1)), 0, image->get_height() - 1);
		const Color color = image->get_pixel(pixel_x, pixel_y);
		Array rgba;
		rgba.push_back(color.r);
		rgba.push_back(color.g);
		rgba.push_back(color.b);
		rgba.push_back(color.a);
		Dictionary sample;
		sample["x"] = sample_x;
		sample["y"] = sample_y;
		sample["pixel_x"] = pixel_x;
		sample["pixel_y"] = pixel_y;
		data["sample"] = sample;
		data["color"] = "#" + color.to_html(true);
		data["rgba"] = rgba;
	}
	if (p_params.has("stats") && bool(p_params["stats"])) {
		const int width = image->get_width();
		const int height = image->get_height();
		const int total_pixels = width * height;
		const int step = MAX(1, int(Math::ceil(Math::sqrt(double(total_pixels) / 65536.0))));
		int sampled = 0;
		int opaque = 0;
		double luminance_sum = 0.0;
		HashSet<uint32_t> colors;
		bool colors_capped = false;
		for (int y = 0; y < height; y += step) {
			for (int x = 0; x < width; x += step) {
				const Color pixel = image->get_pixel(x, y);
				sampled++;
				if (pixel.a > 0.001) {
					opaque++;
				}
				luminance_sum += pixel.get_luminance();
				const uint32_t key = pixel.to_rgba32();
				if (colors.size() < 1024) {
					colors.insert(key);
				} else if (!colors.has(key)) {
					colors_capped = true;
				}
			}
		}
		Dictionary stats;
		stats["sampled_pixels"] = sampled;
		stats["non_empty_ratio"] = sampled > 0 ? double(opaque) / double(sampled) : 0.0;
		stats["unique_colors"] = colors.size();
		stats["unique_colors_capped"] = colors_capped;
		stats["mean_luminance"] = sampled > 0 ? luminance_sum / double(sampled) : 0.0;
		stats["likely_blank"] = opaque == 0 || (colors.size() <= 1 && !colors_capped);
		data["stats"] = stats;
	}
	String logical;
	if (p_params.has("save_to")) {
		logical = String(p_params["save_to"]).strip_edges();
	}
	if (!logical.is_empty()) {
		logical = logical.simplify_path();
		if (!logical.begins_with("user://agent/") || !logical.ends_with(".png") || logical.contains("..")) {
			data["code"] = "invalid_params";
			data["message"] = "capture save_to must be a .png under user://agent/";
			return data;
		}
	} else {
		logical = "user://agent_runs/" + run_id + "/capture-" +
				String::num_int64(int64_t(Time::get_singleton()->get_ticks_msec())) + ".png";
	}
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
	data["viewport"] = String(viewport->get_path());
	data["mime"] = "image/png";
	data["width"] = image->get_width();
	data["height"] = image->get_height();
	data["captured_at_ms"] = int64_t(Time::get_singleton()->get_ticks_msec());
	data["frame"] = int64_t(Engine::get_singleton() != nullptr ? Engine::get_singleton()->get_process_frames() : 0);
	return data;
}

void _dispose_script_instance(Object *p_instance) {
	if (p_instance == nullptr || Object::cast_to<RefCounted>(p_instance) != nullptr) {
		return;
	}
	memdelete(p_instance);
}

Dictionary _script_result_json(const Variant &p_result) {
	Dictionary data;
	switch (p_result.get_type()) {
		case Variant::NIL:
		case Variant::BOOL:
		case Variant::INT:
		case Variant::FLOAT:
		case Variant::STRING:
		case Variant::ARRAY:
		case Variant::DICTIONARY:
			data["result"] = p_result;
			break;
		default:
			data["result"] = String(p_result);
			break;
	}
	data["result_type"] = Variant::get_type_name(p_result.get_type());
	return data;
}

void GameEndpoint::_m_runtime_state(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	(void)p_method;
	(void)p_params;
	r_response["ok"] = true;
	r_response["data"] = _state();
}

void GameEndpoint::_m_runtime_stats(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	(void)p_method;
	(void)p_params;
	r_response["ok"] = true;
	r_response["data"] = _stats();
}

void GameEndpoint::_m_runtime_profile(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	(void)p_method;
	const int frames = CLAMP(int(p_params.get("frames", 60)), 1, int(PROFILE_HISTORY_LIMIT));
	r_response["ok"] = true;
	r_response["data"] = _profile(frames);
}

void GameEndpoint::_m_runtime_script_profile(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	(void)p_method;
	Dictionary data;
	String code = "ok";
	String message;
	if (_handle_script_profile(p_params, data, code, message)) {
		r_response["ok"] = true;
		r_response["data"] = data;
	} else {
		r_response["ok"] = false;
		r_response["code"] = code;
		r_response["message"] = message;
		r_response["data"] = data;
	}
}

void GameEndpoint::_m_runtime_logs(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	(void)p_method;
	(void)p_params;
	Dictionary data;
	GameLog *log = GameLog::get_singleton();
	data["lines"] = log != nullptr ? log->tail() : Array();
	data["truncated"] = false;
	data["source"] = "endpoint";
	r_response["ok"] = true;
	r_response["data"] = data;
}

void GameEndpoint::_m_runtime_capture(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	(void)p_method;
	const Dictionary capture = _capture(p_params);
	if (capture.has("code")) {
		r_response["ok"] = false;
		r_response["code"] = capture["code"];
		r_response["message"] = capture.has("message") ? String(capture["message"]) : String();
		r_response["data"] = capture;
	} else {
		r_response["ok"] = true;
		r_response["data"] = capture;
	}
}

void GameEndpoint::_m_runtime_time(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	(void)p_method;
	Engine *engine = Engine::get_singleton();
	if (engine == nullptr) {
		r_response["ok"] = false;
		r_response["code"] = "unsupported";
		r_response["message"] = "Engine singleton is unavailable";
	} else {
		const int scale_percent = p_params.has("scale_percent") ? CLAMP(int(p_params["scale_percent"]), 0, 1000) : 100;
		const bool freeze = p_params.has("freeze") ? bool(p_params["freeze"]) : false;
		engine->set_time_scale(double(scale_percent) / 100.0);
		engine->set_freeze_time_scale(freeze);
		r_response["ok"] = true;
		r_response["data"] = _state();
	}
}

void GameEndpoint::_m_runtime_step(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	(void)p_method;
	Engine *engine = Engine::get_singleton();
	if (engine == nullptr || SceneTree::get_singleton() == nullptr) {
		r_response["ok"] = false;
		r_response["code"] = "unsupported";
		r_response["message"] = "step needs a running SceneTree";
	} else {
		const int frames = CLAMP(p_params.has("frames") ? int(p_params["frames"]) : 1, 1, 300);
		step_target_frame = int64_t(engine->get_process_frames()) + frames;
		step_pending = true;
		Dictionary data;
		data["start_frame"] = int64_t(engine->get_process_frames());
		data["target_frame"] = step_target_frame;
		data["frames"] = frames;
		r_response["ok"] = true;
		r_response["data"] = data;
	}
}

void GameEndpoint::_m_runtime_commands(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	(void)p_method;
	const String selector = p_params.has("command") ? String(p_params["command"]).strip_edges() : String();
	Array commands = host != nullptr ? host->describe_game_commands(selector) : Array();
	if (!selector.is_empty() && commands.is_empty()) {
		r_response["ok"] = false;
		r_response["code"] = "not_found";
		r_response["message"] = "game command is not registered";
		Dictionary data;
		data["available"] = host != nullptr ? host->list_game_commands() : Array();
		r_response["data"] = data;
	} else {
		Dictionary data;
		data["commands"] = commands;
		data["count"] = commands.size();
		r_response["ok"] = true;
		r_response["data"] = data;
	}
}

void GameEndpoint::_m_runtime_command(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	(void)p_method;
	const String command = p_params.has("command") ? String(p_params["command"]).strip_edges() : String();
	const Dictionary args = p_params.get("args", Dictionary());
	if (host == nullptr || command.is_empty()) {
		r_response["ok"] = false;
		r_response["code"] = "invalid_params";
		r_response["message"] = "runtime.command needs a command name";
	} else {
		String code;
		String message;
		Array available;
		const Dictionary data = host->call_game_command(StringName(command), args, code, message, available);
		if (code != "ok") {
			r_response["ok"] = false;
			r_response["code"] = code;
			r_response["message"] = message;
			Dictionary error_data;
			error_data["available"] = available;
			r_response["data"] = error_data;
		} else {
			Dictionary result = data;
			result["command"] = command;
			r_response["ok"] = true;
			r_response["data"] = result;
		}
	}
}

void GameEndpoint::_m_runtime_script(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	(void)p_method;
	if (CoreBind::OS::get_singleton() == nullptr || !CoreBind::OS::get_singleton()->is_debug_build()) {
		r_response["ok"] = false;
		r_response["code"] = "unsupported";
		r_response["message"] = "runtime.script is only available in debug builds";
	} else {
		const String path = p_params.has("path") ? String(p_params["path"]).strip_edges() : String();
		const String call_method = p_params.has("method") ? String(p_params["method"]).strip_edges() : String("run");
		const Array input_args = p_params.has("args") && p_params["args"].get_type() == Variant::ARRAY ? Array(p_params["args"]) : Array();
		if (path.is_empty() || !path.begins_with("res://") || path.get_extension().to_lower() != "gd") {
			r_response["ok"] = false;
			r_response["code"] = "invalid_params";
			r_response["message"] = "runtime.script only accepts res:// .gd scripts";
		} else if (call_method.is_empty()) {
			r_response["ok"] = false;
			r_response["code"] = "invalid_params";
			r_response["message"] = "runtime.script method must not be empty";
		} else if (input_args.size() > 64) {
			r_response["ok"] = false;
			r_response["code"] = "too_large";
			r_response["message"] = "runtime.script accepts at most 64 arguments";
		} else if (!FileAccess::exists(path)) {
			r_response["ok"] = false;
			r_response["code"] = "not_found";
			r_response["message"] = "script file does not exist";
		} else {
			const uint64_t start_ms = Time::get_singleton()->get_ticks_msec();
			Ref<Resource> resource = ResourceLoader::load(path, "Script", ResourceLoader::CACHE_MODE_IGNORE);
			Ref<Script> script = Ref<Script>(Object::cast_to<Script>(resource.ptr()));
			if (script.is_null() || !script->is_script_valid()) {
				r_response["ok"] = false;
				r_response["code"] = "precondition_failed";
				r_response["message"] = "script could not be loaded or parsed";
			} else if (script->is_abstract()) {
				r_response["ok"] = false;
				r_response["code"] = "precondition_failed";
				r_response["message"] = "script is abstract and cannot be instantiated";
			} else {
				Callable::CallError new_error;
				const Variant instance = script->callp(StringName("new"), nullptr, 0, new_error);
				Object *object = new_error.error == Callable::CallError::CALL_OK && instance.get_type() != Variant::NIL
						? static_cast<Object *>(instance)
						: nullptr;
				if (object == nullptr) {
					Dictionary data;
					data["phase"] = "instantiate";
					data["path"] = path;
					r_response["ok"] = false;
					r_response["code"] = "precondition_failed";
					r_response["message"] = "script new() did not return an Object";
					r_response["data"] = data;
				} else if (!object->has_method(StringName(call_method))) {
					_dispose_script_instance(object);
					Dictionary data;
					data["phase"] = "call";
					data["path"] = path;
					r_response["ok"] = false;
					r_response["code"] = "not_found";
					r_response["message"] = "script does not implement the requested method";
					r_response["data"] = data;
				} else {
					Vector<Variant> argv;
					for (int i = 0; i < input_args.size(); i++) {
						argv.push_back(input_args[i]);
					}
					Vector<const Variant *> argv_ptrs;
					for (int i = 0; i < argv.size(); i++) {
						argv_ptrs.push_back(&argv[i]);
					}
					Callable::CallError call_error;
					const Variant **arg_ptrs = argv_ptrs.is_empty() ? nullptr : const_cast<const Variant **>(argv_ptrs.ptr());
					const Variant result = object->callp(StringName(call_method), arg_ptrs, argv_ptrs.size(), call_error);
					Dictionary result_data = _script_result_json(result);
					_dispose_script_instance(object);
					if (call_error.error != Callable::CallError::CALL_OK) {
						Dictionary data;
						data["phase"] = "call";
						data["path"] = path;
						r_response["ok"] = false;
						r_response["code"] = "precondition_failed";
						r_response["message"] = "script method call failed";
						r_response["data"] = data;
					} else {
						Dictionary data = result_data;
						data["path"] = path;
						data["method"] = call_method;
						data["ms"] = int64_t(Time::get_singleton()->get_ticks_msec() - start_ms);
						r_response["ok"] = true;
						r_response["data"] = data;
					}
				}
			}
		}
	}
}

void GameEndpoint::_m_runtime_release_all(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	(void)p_method;
	(void)p_params;
	_release_actions();
	objects.clear();
	r_response["ok"] = true;
	r_response["data"] = _state();
}

void GameEndpoint::_m_runtime_object(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	(void)p_method;
	Dictionary data;
	String code = "ok";
	String message;
	if (objects.handle(p_params, data, code, message)) {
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
