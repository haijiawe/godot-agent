/**************************************************************************/
/*  engine_tools.cpp                                                      */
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

#include "engine/engine_tools_internal.h"

namespace agent {

void engine_build_cleanup() {
	if (g_engine_build_jobs != nullptr) {
		memdelete(g_engine_build_jobs);
		g_engine_build_jobs = nullptr;
	}
	g_engine_build_next_id = 1;
}

static String _engine_monitor_type_name(Performance::MonitorType p_type) {
	switch (p_type) {
		case Performance::MONITOR_TYPE_MEMORY:
			return "memory";
		case Performance::MONITOR_TYPE_TIME:
			return "time";
		case Performance::MONITOR_TYPE_PERCENTAGE:
			return "percentage";
		case Performance::MONITOR_TYPE_QUANTITY:
		default:
			return "quantity";
	}
}

ToolResult tool_engine_info(ToolContext &p_ctx) {
	const String section = String(p_ctx.args.get("section", "all")).strip_edges().to_lower();
	static const char *allowed_sections[] = { "all", "engine", "system", "display", "audio", "render", "time" };
	bool section_ok = false;
	for (const char *allowed : allowed_sections) {
		if (section == allowed) {
			section_ok = true;
			break;
		}
	}
	if (!section_ok) {
		Dictionary data;
		data["param"] = "section";
		data["got"] = section;
		Array allowed;
		for (const char *item : allowed_sections) {
			allowed.push_back(item);
		}
		data["allowed"] = allowed;
		return _classdb_failure("invalid_params", "engine.info section is unknown", data);
	}

	Dictionary engine_info;
	Engine *engine = Engine::get_singleton();
	if (engine != nullptr) {
		engine_info["available"] = true;
		engine_info["version"] = engine->get_version_info();
		engine_info["editor_hint"] = engine->is_editor_hint();
		engine_info["frames_drawn"] = int64_t(engine->get_frames_drawn());
		engine_info["fps"] = engine->get_frames_per_second();
		engine_info["time_scale"] = engine->get_time_scale();
		engine_info["physics_ticks_per_second"] = engine->get_physics_ticks_per_second();
		engine_info["max_fps"] = engine->get_max_fps();
	} else {
		engine_info["available"] = false;
	}

	Dictionary system_info;
	OS *os = OS::get_singleton();
	if (os != nullptr) {
		system_info["available"] = true;
		system_info["name"] = os->get_name();
		system_info["version"] = os->get_version();
		system_info["processor_count"] = os->get_processor_count();
		system_info["processor_name"] = os->get_processor_name();
		system_info["locale"] = os->get_locale();
		system_info["locale_language"] = os->get_locale_language();
		system_info["memory"] = os->get_memory_info();
		system_info["static_memory"] = int64_t(os->get_static_memory_usage());
		system_info["static_memory_peak"] = int64_t(os->get_static_memory_peak_usage());
	} else {
		system_info["available"] = false;
	}

	Dictionary display_info;
	DisplayServer *display = DisplayServer::get_singleton();
	if (display != nullptr) {
		display_info["available"] = true;
		display_info["name"] = display->get_name();
		display_info["screen_count"] = display->get_screen_count();
		display_info["primary_screen"] = display->get_primary_screen();
		const int primary_screen = display->get_primary_screen();
		const Size2i screen_size = display->screen_get_size(primary_screen);
		display_info["screen_width"] = screen_size.width;
		display_info["screen_height"] = screen_size.height;
		const Size2i window_size = display->window_get_size();
		display_info["window_width"] = window_size.width;
		display_info["window_height"] = window_size.height;
	} else {
		display_info["available"] = false;
	}

	Dictionary audio_info;
	AudioServer *audio = AudioServer::get_singleton();
	if (audio != nullptr) {
		audio_info["available"] = true;
		audio_info["driver"] = audio->get_driver_name();
		audio_info["mix_rate"] = audio->get_mix_rate();
		audio_info["input_mix_rate"] = audio->get_input_mix_rate();
		audio_info["output_latency"] = audio->get_output_latency();
		audio_info["bus_count"] = audio->get_bus_count();
		audio_info["speaker_mode"] = int64_t(audio->get_speaker_mode());
	} else {
		audio_info["available"] = false;
	}

	Dictionary render_info;
	RenderingServer *rendering = RenderingServer::get_singleton();
	if (rendering != nullptr) {
		render_info["available"] = true;
		render_info["adapter_name"] = rendering->get_video_adapter_name();
		render_info["adapter_vendor"] = rendering->get_video_adapter_vendor();
		render_info["adapter_api_version"] = rendering->get_video_adapter_api_version();
		render_info["adapter_type"] = int64_t(rendering->get_video_adapter_type());
		render_info["driver"] = rendering->get_current_rendering_driver_name();
		render_info["method"] = rendering->get_current_rendering_method();
	} else {
		render_info["available"] = false;
	}

	Dictionary time_info;
	Time *time = Time::get_singleton();
	if (time != nullptr) {
		time_info["available"] = true;
		time_info["unix_time"] = time->get_unix_time_from_system();
		time_info["datetime"] = time->get_datetime_dict_from_system();
		time_info["datetime_utc"] = time->get_datetime_dict_from_system(true);
		time_info["timezone"] = time->get_time_zone_from_system();
		time_info["ticks_msec"] = int64_t(time->get_ticks_msec());
		time_info["ticks_usec"] = int64_t(time->get_ticks_usec());
	} else {
		time_info["available"] = false;
	}

	Dictionary data;
	data["section"] = section;
	if (section == "all" || section == "engine") {
		data["engine"] = engine_info;
	}
	if (section == "all" || section == "system") {
		data["system"] = system_info;
	}
	if (section == "all" || section == "display") {
		data["display"] = display_info;
	}
	if (section == "all" || section == "audio") {
		data["audio"] = audio_info;
	}
	if (section == "all" || section == "render") {
		data["render"] = render_info;
	}
	if (section == "all" || section == "time") {
		data["time"] = time_info;
	}
	return ToolResult::success(data);
}

ToolResult tool_engine_monitor(ToolContext &p_ctx) {
	const String action = String(p_ctx.args.get("action", "get")).strip_edges().to_lower();
	Performance *performance = Performance::get_singleton();
	if (performance == nullptr) {
		return _classdb_failure("unavailable", "Performance singleton is not available", Dictionary());
	}

	if (action == "list") {
		Array monitors;
		for (int i = 0; i < Performance::MONITOR_MAX; i++) {
			const Performance::Monitor monitor = Performance::Monitor(i);
			const String name = performance->get_monitor_name(monitor);
			if (name.is_empty()) {
				continue;
			}
			Dictionary item;
			item["name"] = name;
			item["type"] = _engine_monitor_type_name(performance->get_monitor_type(monitor));
			monitors.push_back(item);
		}
		Dictionary data;
		data["action"] = "list";
		data["monitors"] = monitors;
		data["count"] = monitors.size();
		return ToolResult::success(data);
	}

	if (action != "get") {
		Dictionary data;
		data["param"] = "action";
		data["got"] = action;
		Array allowed;
		allowed.push_back("list");
		allowed.push_back("get");
		data["allowed"] = allowed;
		return _classdb_failure("invalid_params", "engine.monitor action must be list or get", data);
	}

	const int limit = int(p_ctx.args.get("limit", 64));
	if (limit < 1 || limit > 128) {
		Dictionary data;
		data["param"] = "limit";
		data["expected"] = "1..128";
		data["got"] = limit;
		return _classdb_failure("invalid_params", "engine.monitor limit must be between 1 and 128", data);
	}

	Array requested = p_ctx.args.get("names", Array());
	if (requested.is_empty()) {
		for (int i = 0; i < Performance::MONITOR_MAX; i++) {
			const String name = performance->get_monitor_name(Performance::Monitor(i));
			if (!name.is_empty()) {
				requested.push_back(name);
			}
		}
	}

	Array values;
	const int count = MIN(requested.size(), limit);
	for (int i = 0; i < count; i++) {
		if (requested[i].get_type() != Variant::STRING) {
			Dictionary data;
			data["param"] = "names";
			data["index"] = i;
			return _classdb_failure("invalid_params", "engine.monitor names must be strings", data);
		}
		const String requested_name = String(requested[i]).strip_edges().to_lower();
		int found = -1;
		for (int monitor_index = 0; monitor_index < Performance::MONITOR_MAX; monitor_index++) {
			const Performance::Monitor monitor = Performance::Monitor(monitor_index);
			const String monitor_name = performance->get_monitor_name(monitor);
			if (monitor_name.to_lower() == requested_name) {
				found = monitor_index;
				break;
			}
		}
		if (found < 0) {
			Dictionary data;
			data["param"] = "names";
			data["name"] = requested_name;
			data["fix"] = "call action=list to read the exact monitor names";
			return _classdb_failure("not_found", "unknown performance monitor", data);
		}
		const Performance::Monitor monitor = Performance::Monitor(found);
		Dictionary item;
		item["name"] = performance->get_monitor_name(monitor);
		item["type"] = _engine_monitor_type_name(performance->get_monitor_type(monitor));
		item["value"] = performance->get_monitor(monitor);
		values.push_back(item);
	}

	Dictionary data;
	data["action"] = "get";
	data["monitors"] = values;
	data["requested"] = requested.size();
	data["returned"] = values.size();
	data["truncated"] = requested.size() > values.size();
	return ToolResult::success(data);
}

ToolResult tool_engine_classdb(ToolContext &p_ctx) {
	const String action = String(p_ctx.args.get("action", "list")).strip_edges().to_lower();
	const int limit = int(p_ctx.args.get("limit", 200));
	if (limit < 1 || limit > MAX_CLASSES) {
		Dictionary data;
		data["param"] = "limit";
		data["expected"] = "1..1000";
		data["got"] = limit;
		return _classdb_failure("invalid_params", "engine.classdb limit must be between 1 and 1000", data);
	}

	if (action == "list") {
		const String query = String(p_ctx.args.get("query", "")).strip_edges().to_lower();
		const bool instantiable_only = bool(p_ctx.args.get("instantiable_only", false));

		LocalVector<StringName> class_list;
		ClassDB::get_class_list(class_list);
		Vector<String> names;
		for (const StringName &name : class_list) {
			const String text = String(name);
			if (!query.is_empty() && !text.to_lower().contains(query)) {
				continue;
			}
			if (instantiable_only && !ClassDB::can_instantiate(name)) {
				continue;
			}
			names.push_back(text);
		}
		names.sort();

		const int matched = names.size();
		const int count = MIN(matched, limit);
		Array classes;
		for (int i = 0; i < count; i++) {
			const StringName name(names[i]);
			Dictionary item;
			item["name"] = names[i];
			item["inherits"] = String(ClassDB::get_parent_class(name));
			item["instantiable"] = ClassDB::can_instantiate(name);
			classes.push_back(item);
		}

		Dictionary data;
		data["action"] = "list";
		data["classes"] = classes;
		data["matched"] = matched;
		data["returned"] = classes.size();
		data["truncated"] = matched > classes.size();
		data["total_classes"] = class_list.size();
		return ToolResult::success(data);
	}

	if (action != "describe") {
		Array allowed;
		allowed.push_back("list");
		allowed.push_back("describe");
		Dictionary data;
		data["param"] = "action";
		data["allowed"] = allowed;
		data["got"] = action;
		return _classdb_failure("invalid_params", "engine.classdb action must be list or describe", data);
	}

	const String class_name = String(p_ctx.args.get("class", "")).strip_edges();
	if (class_name.is_empty()) {
		Dictionary data;
		data["param"] = "class";
		return _classdb_failure("invalid_params", "engine.classdb describe needs a class", data);
	}
	const StringName cls(class_name);
	if (!ClassDB::class_exists(cls)) {
		Dictionary data;
		data["class"] = class_name;
		data["fix"] = "use action=list with a substring to find the exact class name";
		return _classdb_failure("not_found", "class does not exist", data);
	}

	const bool include_inherited = bool(p_ctx.args.get("include_inherited", true));
	const bool include_methods = bool(p_ctx.args.get("include_methods", true));
	const bool include_properties = bool(p_ctx.args.get("include_properties", true));
	const bool include_signals = bool(p_ctx.args.get("include_signals", true));
	const bool include_constants = bool(p_ctx.args.get("include_constants", true));
	const String parent = String(ClassDB::get_parent_class(cls));

	Array methods;
	if (include_methods) {
		List<MethodInfo> list;
		ClassDB::get_method_list(cls, &list, !include_inherited);
		for (const MethodInfo &mi : list) {
			if (mi.flags & METHOD_FLAG_VIRTUAL) {
				continue;
			}
			if (methods.size() >= MAX_METHODS) {
				break;
			}
			methods.push_back(method_info_dict(mi));
		}
	}

	Array properties;
	if (include_properties) {
		List<PropertyInfo> list;
		ClassDB::get_property_list(cls, &list, !include_inherited);
		for (const PropertyInfo &pi : list) {
			if (pi.usage & (PROPERTY_USAGE_INTERNAL | PROPERTY_USAGE_GROUP | PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_SUBGROUP)) {
				continue;
			}
			if (properties.size() >= MAX_PROPERTIES) {
				break;
			}
			Dictionary item;
			item["name"] = String(pi.name);
			item["type"] = Variant::get_type_name(pi.type);
			item["usage"] = int64_t(pi.usage);
			item["hint"] = int64_t(pi.hint);
			item["hint_string"] = pi.hint_string;
			properties.push_back(item);
		}
	}

	Array signals;
	if (include_signals) {
		List<MethodInfo> list;
		ClassDB::get_signal_list(cls, &list, !include_inherited);
		for (const MethodInfo &mi : list) {
			if (signals.size() >= MAX_SIGNALS) {
				break;
			}
			Dictionary item;
			item["name"] = String(mi.name);
			item["args"] = property_args_array(mi.arguments);
			signals.push_back(item);
		}
	}

	Array constants;
	if (include_constants) {
		List<String> list;
		ClassDB::get_integer_constant_list(cls, &list, !include_inherited);
		for (const String &name : list) {
			if (constants.size() >= MAX_CONSTANTS) {
				break;
			}
			bool valid = false;
			const int64_t value = ClassDB::get_integer_constant(cls, StringName(name), &valid);
			if (!valid) {
				continue;
			}
			Dictionary item;
			item["name"] = name;
			item["value"] = value;
			constants.push_back(item);
		}
	}

	Dictionary data;
	data["action"] = "describe";
	data["class"] = class_name;
	data["inherits"] = parent;
	data["instantiable"] = ClassDB::can_instantiate(cls);
	data["methods"] = methods;
	data["properties"] = properties;
	data["signals"] = signals;
	data["constants"] = constants;
	data["truncated"] = methods.size() >= MAX_METHODS || properties.size() >= MAX_PROPERTIES ||
			signals.size() >= MAX_SIGNALS || constants.size() >= MAX_CONSTANTS;
	return ToolResult::success(data);
}

static bool _expression_identifier_char(char32_t p_char) {
	return (p_char >= 'a' && p_char <= 'z') || (p_char >= 'A' && p_char <= 'Z') ||
			(p_char >= '0' && p_char <= '9') || p_char == '_';
}

static bool _expression_has_identifier(const String &p_expression, const String &p_identifier) {
	int from = 0;
	while (true) {
		const int at = p_expression.find(p_identifier, from);
		if (at < 0) {
			return false;
		}
		const bool left_ok = at == 0 || !_expression_identifier_char(p_expression[at - 1]);
		const int end = at + p_identifier.length();
		const bool right_ok = end >= p_expression.length() || !_expression_identifier_char(p_expression[end]);
		if (left_ok && right_ok) {
			return true;
		}
		from = at + 1;
	}
}

// Expression is a general escape hatch, so it must not become a second,
// ungated filesystem or process API. These identifiers stay blocked even in
// full access; the dedicated workspace/resource tools carry the fence instead.
static bool _expression_is_blocked(const String &p_expression, String &r_reason) {
	static const char *blocked[] = {
		"FileAccess", "DirAccess", "ConfigFile", "Image", "AudioStreamWAV", "VideoStream",
		"PCKPacker", "ZIPReader", "ZIPPacker", "ResourceSaver", "ResourceLoader",
		"OS", "ProjectSettings", "ResourceFormatLoader", "ResourceFormatSaver",
		"ClassDB", "EditorInterface", "DisplayServer", "RenderingServer", "AudioServer",
		"PhysicsServer2D", "PhysicsServer3D", "NavigationServer2D", "NavigationServer3D",
		"WorkerThreadPool", "Thread", "Mutex", "Semaphore", "SceneTree", "MainLoop", "Engine",
		"load", "preload", "instance_from_id", "free", "queue_free"
	};
	for (const char *name : blocked) {
		if (_expression_has_identifier(p_expression, String(name))) {
			r_reason = String(name);
			return true;
		}
	}
	return false;
}

static bool _materialize_expression_input(ToolContext &p_ctx, const Variant &p_value, Variant &r_out,
		Dictionary &r_error, int p_depth = 0) {
	if (p_depth > MAX_SAFE_DEPTH) {
		r_error["code"] = "invalid_params";
		r_error["message"] = "input nesting is too deep";
		return false;
	}
	if (p_value.get_type() == Variant::ARRAY) {
		const Array source = p_value;
		Array out;
		for (int i = 0; i < source.size(); i++) {
			Variant item;
			if (!_materialize_expression_input(p_ctx, source[i], item, r_error, p_depth + 1)) {
				r_error["index"] = i;
				return false;
			}
			out.push_back(item);
		}
		r_out = out;
		return true;
	}
	if (p_value.get_type() == Variant::DICTIONARY) {
		const Dictionary source = p_value;
		if (source.has("object")) {
			if (source["object"].get_type() != Variant::INT) {
				r_error["code"] = "invalid_params";
				r_error["message"] = "input object handle must be an integer";
				return false;
			}
			const int handle = int(int64_t(source["object"]));
			EngineObjectHandleStatus status = EngineObjectHandleStatus::UNKNOWN;
			Object *object = p_ctx.host->get_engine_object_store().resolve(handle, p_ctx.session_id, status);
			if (status != EngineObjectHandleStatus::OK || object == nullptr) {
				r_error["code"] = status == EngineObjectHandleStatus::STALE ? "stale_handle" : "not_found";
				r_error["message"] = "input object handle is not live";
				r_error["handle"] = handle;
				return false;
			}
			r_out = Variant(object);
			return true;
		}
		Dictionary out;
		for (const KeyValue<Variant, Variant> &kv : source) {
			Variant item;
			if (!_materialize_expression_input(p_ctx, kv.value, item, r_error, p_depth + 1)) {
				r_error["key"] = String(kv.key);
				return false;
			}
			out[kv.key] = item;
		}
		r_out = out;
		return true;
	}
	r_out = p_value;
	return true;
}

ToolResult tool_engine_expression(ToolContext &p_ctx) {
	const String source = String(p_ctx.args.get("expression", "")).strip_edges();
	Dictionary inputs = p_ctx.args.get("inputs", Dictionary());
	const int base_handle = int(p_ctx.args.get("base_handle", 0));
	const String base_name = String(p_ctx.args.get("base_name", "")).strip_edges();
	const bool full_access = p_ctx.host != nullptr && p_ctx.host->is_full_access();
	const bool unbounded_writes = sandbox_policy_from_settings().mode == SANDBOX_MODE_DANGER_FULL_ACCESS;

	if (source.is_empty()) {
		Dictionary data;
		data["param"] = "expression";
		return _classdb_failure("invalid_params", "engine.expression needs an expression", data);
	}
	if (source.length() > 4096) {
		Dictionary data;
		data["length"] = source.length();
		return _classdb_failure("invalid_params", "expression is too long", data);
	}
	String blocked;
	if (_expression_is_blocked(source, blocked)) {
		Dictionary data;
		data["blocked"] = blocked;
		data["fix"] = "use workspace.*, resource.* or script.run for this capability";
		return _classdb_failure("precondition_failed", "expression reaches a gated capability", data);
	}
	if (inputs.size() > 32) {
		Dictionary data;
		data["count"] = inputs.size();
		return _classdb_failure("invalid_params", "too many expression inputs", data);
	}

	Vector<String> input_names;
	Array input_values;
	for (const KeyValue<Variant, Variant> &kv : inputs) {
		const String name = String(kv.key).strip_edges();
		if (name.is_empty() || !name.is_valid_identifier()) {
			Dictionary data;
			data["input"] = name;
			return _classdb_failure("invalid_params", "input names must be identifiers", data);
		}
		Variant value;
		Dictionary input_error;
		if (!_materialize_expression_input(p_ctx, kv.value, value, input_error)) {
			input_error["input"] = name;
			return _classdb_failure(String(input_error.get("code", "invalid_params")),
					String(input_error.get("message", "expression input could not be resolved")), input_error);
		}
		input_names.push_back(name);
		input_values.push_back(value);
	}

	Object *base = nullptr;
	int resolved_base_handle = 0;
	if (!base_name.is_empty()) {
		if (_class_is_blocked(StringName(base_name), full_access, unbounded_writes)) {
			Dictionary data;
			data["base_name"] = base_name;
			data["reason"] = "singleton reaches the filesystem or global process state";
			data["fix"] = "use workspace.*, resource.* or script.run for this capability";
			return _classdb_failure("precondition_failed", "base singleton is not allowed", data);
		}
		Engine *engine = Engine::get_singleton();
		if (engine == nullptr || !engine->has_singleton(StringName(base_name))) {
			Dictionary data;
			data["base_name"] = base_name;
			return _classdb_failure("not_found", "engine singleton does not exist", data);
		}
		base = engine->get_singleton_object(StringName(base_name));
		if (base == nullptr) {
			Dictionary data;
			data["base_name"] = base_name;
			return _classdb_failure("precondition_failed", "engine singleton is not available", data);
		}
	} else if (base_handle > 0) {
		ToolResult failure;
		base = _resolve_engine_object(p_ctx, base_handle, failure);
		if (base == nullptr) {
			return failure;
		}
		resolved_base_handle = base_handle;
	}

	Expression expression;
	const Error parse_error = expression.parse(source, input_names);
	if (parse_error != OK) {
		Dictionary data;
		data["expression"] = source;
		data["parse_error"] = expression.get_error_text();
		return _classdb_failure("invalid_params", "expression could not be parsed", data);
	}

	if (p_ctx.dry_run) {
		Dictionary data;
		data["expression"] = source;
		data["inputs"] = input_names;
		data["base"] = base != nullptr ? base->get_class() : String();
		data["base_handle"] = resolved_base_handle;
		data["dry_run"] = true;
		return ToolResult::success(data);
	}
	if (base != nullptr && !p_ctx.confirmed) {
		Dictionary data;
		data["expression"] = source;
		data["base"] = base->get_class();
		data["base_name"] = base_name;
		data["base_handle"] = resolved_base_handle;
		data["confirm_request"] = vformat("evaluate an expression against %s", base->get_class());
		return _classdb_failure("confirmation_required", "evaluating against an attached object needs confirmation", data);
	}

	const Variant result = expression.execute(input_values, base, false);
	if (expression.has_execute_failed()) {
		Dictionary data;
		data["expression"] = source;
		data["error"] = expression.get_error_text();
		data["base"] = base != nullptr ? base->get_class() : String();
		return _classdb_failure("invalid_params", "expression failed", data);
	}

	Dictionary data;
	data["expression"] = source;
	data["inputs"] = input_names;
	data["base"] = base != nullptr ? base->get_class() : String();
	data["base_handle"] = resolved_base_handle;
	data["return_type"] = Variant::get_type_name(result.get_type());
	const bool handle_objects = bool(p_ctx.args.get("handle_objects", true));
	int handles_created = 0;
	bool result_truncated = false;
	data["result"] = _safe_value_with_handles(p_ctx, result, 0, handle_objects, handles_created, result_truncated);
	data["handles_created"] = handles_created;
	if (result_truncated) {
		data["result_truncated"] = true;
	}
	return ToolResult::success(data);
}

ToolResult tool_engine_static(ToolContext &p_ctx) {
	const String class_name = String(p_ctx.args.get("class", "")).strip_edges();
	const String method = String(p_ctx.args.get("method", "")).strip_edges();
	const Array input = p_ctx.args.get("args", Array());
	const bool full_access = p_ctx.host != nullptr && p_ctx.host->is_full_access();
	const bool unbounded_writes = sandbox_policy_from_settings().mode == SANDBOX_MODE_DANGER_FULL_ACCESS;

	if (class_name.is_empty()) {
		Dictionary data;
		data["param"] = "class";
		return _classdb_failure("invalid_params", "engine.static needs a class", data);
	}
	if (method.is_empty()) {
		Dictionary data;
		data["param"] = "method";
		return _classdb_failure("invalid_params", "engine.static needs a method", data);
	}
	const StringName cls(class_name);
	if (!ClassDB::class_exists(cls)) {
		Dictionary data;
		data["class"] = class_name;
		return _classdb_failure("not_found", "class does not exist", data);
	}
	if (_class_is_blocked(cls, full_access, unbounded_writes)) {
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		data["reason"] = "class reaches the filesystem or global process state";
		data["fix"] = "use the workspace.* or resource.* tools, which carry the mode fence";
		return _classdb_failure("precondition_failed", "class is not allowed for engine.static", data);
	}
	if (method_name_is_blocked(method, full_access)) {
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		data["reason"] = "destructive or scene-tree lifecycle methods are not allowed";
		return _classdb_failure("invalid_params", "method is not allowed", data);
	}

	const MethodBind *bind = ClassDB::get_method(cls, StringName(method));
	if (bind == nullptr) {
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		return _classdb_failure("not_found", "static method does not exist", data);
	}
	if (!bind->is_static()) {
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		data["fix"] = "use engine.call for a new instance or engine.object for an attached object";
		return _classdb_failure("invalid_params", "method is not static", data);
	}
	if (bind->is_vararg()) {
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		return _classdb_failure("invalid_params", "vararg static methods are not supported", data);
	}

	const int expected = bind->get_argument_count();
	const int min_args = expected - bind->get_default_argument_count();
	if (input.size() < min_args || input.size() > expected) {
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		data["min_args"] = min_args;
		data["max_args"] = expected;
		data["got"] = input.size();
		return _classdb_failure("invalid_params", "wrong argument count", data);
	}

	Vector<Variant> values;
	for (int i = 0; i < input.size(); i++) {
		const PropertyInfo info = bind->get_argument_info(i);
		Variant converted = input[i];
		String code;
		String message;
		Dictionary detail;
		if (!_coerce_property(p_ctx, info, input[i], converted, detail, code, message)) {
			detail["class"] = class_name;
			detail["method"] = method;
			detail["argument"] = i;
			return _classdb_failure(code, message, detail);
		}
		values.push_back(converted);
	}

	if (p_ctx.dry_run) {
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		data["argc"] = values.size();
		data["would_call"] = true;
		data["dry_run"] = true;
		return ToolResult::success(data);
	}
	if (!bind->is_const() && !method_is_read_only(method) && !p_ctx.confirmed) {
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		data["argc"] = values.size();
		data["confirm_request"] = vformat("call static %s.%s", class_name, method);
		return _classdb_failure("confirmation_required", "calling a mutating static method needs confirmation", data);
	}

	Vector<const Variant *> pointers;
	for (int i = 0; i < values.size(); i++) {
		pointers.push_back(&values[i]);
	}
	Callable::CallError call_error;
	const Variant result = bind->call(nullptr, pointers.is_empty() ? nullptr : const_cast<const Variant **>(pointers.ptr()),
			pointers.size(), call_error);
	if (call_error.error != Callable::CallError::CALL_OK) {
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		data["call_error"] = int(call_error.error);
		data["argument"] = call_error.argument;
		return _classdb_failure("invalid_params", "static call failed", data);
	}

	Dictionary data;
	data["class"] = class_name;
	data["method"] = method;
	data["argc"] = values.size();
	data["return_type"] = Variant::get_type_name(result.get_type());
	const bool handle_objects = bool(p_ctx.args.get("handle_objects", true));
	int handles_created = 0;
	bool result_truncated = false;
	data["result"] = _safe_value_with_handles(p_ctx, result, 0, handle_objects, handles_created, result_truncated);
	data["handles_created"] = handles_created;
	if (result_truncated) {
		data["result_truncated"] = true;
	}
	return ToolResult::success(data);
}

ToolResult tool_engine_call(ToolContext &p_ctx) {
	const String class_name = String(p_ctx.args.get("class", "")).strip_edges();
	const String method = String(p_ctx.args.get("method", "")).strip_edges();
	const Array input_args = p_ctx.args.get("args", Array());
	const Dictionary properties = p_ctx.args.get("properties", Dictionary());
	const bool full_access = p_ctx.host != nullptr && p_ctx.host->is_full_access();

	if (class_name.is_empty()) {
		Dictionary data;
		data["param"] = "class";
		return _classdb_failure("invalid_params", "engine.call needs a class", data);
	}
	if (method.is_empty()) {
		Dictionary data;
		data["param"] = "method";
		return _classdb_failure("invalid_params", "engine.call needs a method", data);
	}
	const String method_lower = method.to_lower();
	if (!full_access && (method_lower == "free" || method_lower == "queue_free")) {
		Dictionary data;
		data["method"] = method;
		data["reason"] = "destructive lifecycle methods are not allowed";
		return _classdb_failure("invalid_params", "engine.call refuses free/queue_free", data);
	}

	const StringName cls(class_name);
	if (!ClassDB::class_exists(cls)) {
		Dictionary data;
		data["class"] = class_name;
		return _classdb_failure("not_found", "class does not exist", data);
	}
	if (!ClassDB::can_instantiate(cls)) {
		Dictionary data;
		data["class"] = class_name;
		data["fix"] = "engine.classdb describe reports instantiable=false; use a concrete subclass";
		return _classdb_failure("precondition_failed", "class cannot be instantiated", data);
	}
	// engine.call instantiates a class and calls one method on it. Without this
	// gate a single call could open a FileAccess on any path and write around
	// the mode fence that workspace.write respects.
	if (_class_is_blocked(cls, full_access, sandbox_policy_from_settings().mode == SANDBOX_MODE_DANGER_FULL_ACCESS)) {
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		data["reason"] = "class reaches the filesystem or global process state";
		data["fix"] = "use the workspace.* or resource.* tools, which carry the mode fence";
		return _classdb_failure("precondition_failed", "class is not allowed for engine.call", data);
	}

	if (p_ctx.dry_run) {
		Array property_names;
		for (const KeyValue<Variant, Variant> &kv : properties) {
			property_names.push_back(String(kv.key));
		}
		Dictionary data;
		data["class"] = class_name;
		data["method"] = method;
		data["dry_run"] = true;
		data["would_set"] = property_names;
		return ToolResult::success(data);
	}

	const int64_t start_ms = int64_t(OS::get_singleton()->get_ticks_usec() / 1000);
	Object *object = ClassDB::instantiate(cls);
	if (object == nullptr) {
		Dictionary data;
		data["class"] = class_name;
		data["phase"] = "instantiate";
		return _classdb_failure("precondition_failed", "ClassDB::instantiate returned null", data);
	}
	Ref<RefCounted> ref_counted(Object::cast_to<RefCounted>(object));

	for (const KeyValue<Variant, Variant> &kv : properties) {
		const String property = String(kv.key);
		if (!ClassDB::has_property(cls, StringName(property))) {
			const int64_t ms = int64_t(OS::get_singleton()->get_ticks_usec() / 1000) - start_ms;
			Dictionary data;
			data["class"] = class_name;
			data["phase"] = "set";
			data["property"] = property;
			data["ms"] = ms;
			if (ref_counted.is_null()) {
				memdelete(object);
			}
			return _classdb_failure("precondition_failed", "property does not exist", data);
		}
		object->set(property, kv.value);
	}

	if (!object->has_method(StringName(method))) {
		const int64_t ms = int64_t(OS::get_singleton()->get_ticks_usec() / 1000) - start_ms;
		Dictionary data;
		data["class"] = class_name;
		data["phase"] = "call";
		data["method"] = method;
		data["ms"] = ms;
		if (ref_counted.is_null()) {
			memdelete(object);
		}
		return _classdb_failure("precondition_failed", "class does not implement the requested method", data);
	}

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
	const Variant result = object->callp(StringName(method), arg_ptrs, argv_ptrs.size(), call_error);

	Dictionary readback;
	for (const KeyValue<Variant, Variant> &kv : properties) {
		const String property = String(kv.key);
		readback[property] = _safe_value(object->get(property), 0);
	}

	const int64_t ms = int64_t(OS::get_singleton()->get_ticks_usec() / 1000) - start_ms;
	const Variant safe_result = _safe_value(result, 0);

	if (ref_counted.is_null()) {
		memdelete(object);
	}

	if (call_error.error != Callable::CallError::CALL_OK) {
		Dictionary data;
		data["class"] = class_name;
		data["phase"] = "call";
		data["method"] = method;
		data["error"] = int(call_error.error);
		data["ms"] = ms;
		return _classdb_failure("precondition_failed", "method call failed", data);
	}

	Dictionary data;
	data["class"] = class_name;
	data["method"] = method;
	data["ok"] = true;
	data["result"] = safe_result;
	data["properties"] = readback;
	data["ms"] = ms;
	return ToolResult::success(data);
}

ToolResult tool_engine_object(ToolContext &p_ctx) {
	const String action = String(p_ctx.args.get("action", "call")).strip_edges().to_lower();
	if (action == "create") {
		return _engine_object_create(p_ctx);
	}
	if (action == "attach") {
		return _engine_object_attach(p_ctx);
	}
	if (action == "list") {
		return _engine_object_list(p_ctx);
	}
	if (action != "get" && action != "set" && action != "call" && action != "release" && action != "inspect") {
		Dictionary data;
		data["action"] = action;
		Array allowed;
		allowed.push_back("create");
		allowed.push_back("attach");
		allowed.push_back("inspect");
		allowed.push_back("get");
		allowed.push_back("set");
		allowed.push_back("call");
		allowed.push_back("release");
		allowed.push_back("list");
		data["allowed"] = allowed;
		return _classdb_failure("invalid_params", "unknown engine.object action", data);
	}

	int handle = int(p_ctx.args.get("handle", 0));
	if (handle <= 0) {
		// The schema advertises kind/name/path, so a model that reads it will
		// send `{action:"inspect", kind:"singleton", name:"RenderingServer"}`
		// and never learn that only a handle worked. Resolve the selector by
		// running the same attach path first, then continue with its handle.
		const String selector_name = String(p_ctx.args.get("name", "")).strip_edges();
		const String selector_path = String(p_ctx.args.get("path", "")).strip_edges();
		if (selector_name.is_empty() && selector_path.is_empty()) {
			Dictionary data;
			data["param"] = "handle";
			data["action"] = action;
			data["accepted"] = Array{ "handle", "name (engine singleton)", "path (scene node or res:// resource)" };
			data["fix"] = TTR("Call engine.object action=attach to get a handle first, or pass name/path and let the tool resolve it");
			return _classdb_failure("invalid_params",
					"this action needs a handle, a singleton name or a node/resource path", data);
		}
		ToolResult attached = _engine_object_attach(p_ctx);
		if (!attached.ok) {
			return attached;
		}
		if (p_ctx.dry_run) {
			return attached;
		}
		handle = int(attached.data.get("handle", 0));
		if (handle <= 0) {
			Dictionary data = attached.data;
			data["action"] = action;
			data["fix"] = TTR("This resolution returned no handle; call action=attach explicitly and retry");
			return _classdb_failure("precondition_failed", "the selector did not resolve to an engine object handle", data);
		}
	}
	ToolResult failure;
	Object *object = _resolve_engine_object(p_ctx, handle, failure);
	if (object == nullptr) {
		return failure;
	}

	if (action == "inspect") {
		return _engine_object_inspect(p_ctx, object, handle);
	}
	if (action == "get") {
		return _engine_object_get(p_ctx, object, handle);
	}
	if (action == "set") {
		return _engine_object_set(p_ctx, object, handle);
	}
	if (action == "call") {
		return _engine_object_call(p_ctx, object, handle);
	}
	return _engine_object_release(p_ctx, object, handle);
}

ToolResult tool_engine_quit(ToolContext &p_ctx) {
	const int exit_code = int(p_ctx.args.get("exit_code", 0));
	if (exit_code < 0 || exit_code > 255) {
		Dictionary data;
		data["param"] = "exit_code";
		data["expected"] = "int in [0, 255]";
		data["got"] = exit_code;
		return _classdb_failure("invalid_params", "exit_code is out of range", data);
	}

	Dictionary data;
	data["exit_code"] = exit_code;
	data["pid"] = OS::get_singleton() != nullptr ? OS::get_singleton()->get_process_id() : 0;
	if (p_ctx.dry_run) {
		data["would_quit"] = true;
		return ToolResult::success(data);
	}

	SceneTree *tree = SceneTree::get_singleton();
	if (tree == nullptr) {
		return _classdb_failure("precondition_failed", "SceneTree is not available; cannot quit", data);
	}

	// quit() only schedules the exit; this reply is normally written in the same
	// main-loop iteration, but clients must not depend on receiving it.
	tree->quit(exit_code);
	data["quitting"] = true;
	return ToolResult::success(data);
}

} // namespace agent
