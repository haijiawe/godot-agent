/**************************************************************************/
/*  engine_tools_jobs.cpp                                                 */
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

bool _parse_setting_value(const String &p_text, const String &p_type, Variant &r_value, Dictionary &r_error) {
	const String type = p_type.strip_edges().to_lower();
	if (type == "string") {
		r_value = p_text;
		return true;
	}
	if (type == "int") {
		r_value = p_text.to_int();
		return true;
	}
	if (type == "float") {
		r_value = p_text.to_float();
		return true;
	}
	if (type == "bool") {
		const String lowered = p_text.strip_edges().to_lower();
		if (lowered != "true" && lowered != "false") {
			r_error["value_type"] = type;
			r_error["value"] = p_text;
			r_error["fix"] = "bool values must be true or false";
			return false;
		}
		r_value = lowered == "true";
		return true;
	}
	if (type == "json") {
		JSON json;
		const Error err = json.parse(p_text);
		if (err != OK) {
			r_error["value_type"] = type;
			r_error["value"] = p_text;
			r_error["error_line"] = json.get_error_line();
			r_error["error_message"] = json.get_error_message();
			return false;
		}
		r_value = json.get_data();
		return true;
	}
	r_error["value_type"] = p_type;
	r_error["fix"] = "value_type must be string, int, float, bool or json";
	return false;
}

ToolResult tool_engine_settings(ToolContext &p_ctx) {
	const String scope = String(p_ctx.args.get("scope", "project")).strip_edges().to_lower();
	if (scope != "project" && scope != "editor") {
		Dictionary data;
		data["scope"] = scope;
		Array supported;
		supported.push_back("project");
		supported.push_back("editor");
		data["supported"] = supported;
		return _classdb_failure("invalid_params", "engine.settings scope must be project or editor", data);
	}
	const bool editor_scope = scope == "editor";
	ProjectSettings *settings = nullptr;
#ifdef TOOLS_ENABLED
	EditorSettings *editor_settings = nullptr;
#endif
	if (editor_scope) {
#ifdef TOOLS_ENABLED
		if (!p_ctx.host->is_editor()) {
			return _classdb_failure("unsupported", "engine.settings scope=editor is only available in the editor process", Dictionary());
		}
		editor_settings = EditorSettings::get_singleton();
		if (editor_settings == nullptr) {
			return _classdb_failure("precondition_failed", "EditorSettings is not available", Dictionary());
		}
#else
		return _classdb_failure("unsupported", "engine.settings scope=editor needs an editor build", Dictionary());
#endif
	} else {
		settings = ProjectSettings::get_singleton();
		if (settings == nullptr) {
			return _classdb_failure("precondition_failed", "ProjectSettings is not available", Dictionary());
		}
	}

	const String action = String(p_ctx.args.get("action", "get")).strip_edges().to_lower();
	if (action == "list") {
		const String prefix = String(p_ctx.args.get("prefix", ""));
		const int limit = int(p_ctx.args.get("limit", 100));
		const bool include_values = bool(p_ctx.args.get("include_values", true));
		Array keys;
		Array items;
		int matched = 0;
		List<PropertyInfo> properties;
#ifdef TOOLS_ENABLED
		if (editor_scope) {
			editor_settings->get_property_list(&properties);
		} else
#endif
		{
			settings->get_property_list(&properties);
		}
		for (const PropertyInfo &pi : properties) {
			const String key = String(pi.name);
			if (key.is_empty() || !key.begins_with(prefix)) {
				continue;
			}
			if (pi.usage & (PROPERTY_USAGE_GROUP | PROPERTY_USAGE_SUBGROUP | PROPERTY_USAGE_CATEGORY)) {
				continue;
			}
			if (!(pi.usage & (PROPERTY_USAGE_EDITOR | PROPERTY_USAGE_STORAGE))) {
				continue;
			}
			matched++;
			if (int(keys.size()) >= limit) {
				continue;
			}
			keys.push_back(key);
			if (include_values) {
				Dictionary item;
				item["key"] = key;
				item["type"] = Variant::get_type_name(pi.type);
#ifdef TOOLS_ENABLED
				item["value"] = _safe_value(editor_scope ? editor_settings->get_setting(key) : settings->get_setting(key), 0);
#else
				item["value"] = _safe_value(settings->get_setting(key), 0);
#endif
				items.push_back(item);
			}
		}
		Dictionary data;
		data["scope"] = scope;
		data["prefix"] = prefix;
		data["keys"] = keys;
		data["total"] = matched;
		data["returned"] = keys.size();
		data["truncated"] = matched > keys.size();
		if (include_values) {
			data["settings"] = items;
		}
		return ToolResult::success(data);
	}

	const String key = String(p_ctx.args.get("key", "")).strip_edges();
	if (key.is_empty()) {
		Dictionary data;
		data["param"] = "key";
		data["expected"] = "a non-empty settings key";
		return _classdb_failure("invalid_params", "engine.settings needs a key", data);
	}

	if (action == "get") {
		bool exists = false;
		Variant value;
#ifdef TOOLS_ENABLED
		if (editor_scope) {
			exists = editor_settings->has_setting(key);
			if (exists) {
				value = editor_settings->get_setting(key);
			}
		} else
#endif
		{
			exists = settings->has_setting(key);
			if (exists) {
				value = settings->get_setting(key);
			}
		}
		Dictionary data;
		data["scope"] = scope;
		data["key"] = key;
		data["exists"] = exists;
		if (exists) {
			data["type"] = Variant::get_type_name(value.get_type());
			data["value"] = _safe_value(value, 0);
		}
		return ToolResult::success(data);
	}

	if (action != "set") {
		Dictionary data;
		data["action"] = action;
		Array supported;
		supported.push_back("get");
		supported.push_back("list");
		supported.push_back("set");
		data["supported"] = supported;
		return _classdb_failure("invalid_params", "unknown engine.settings action", data);
	}

	Variant value;
	Dictionary parse_error;
	const String value_type = String(p_ctx.args.get("value_type", "json"));
	if (!_parse_setting_value(String(p_ctx.args.get("value", "")), value_type, value, parse_error)) {
		parse_error["param"] = "value";
		return _classdb_failure("invalid_params", "value does not match value_type", parse_error);
	}
	const bool save = bool(p_ctx.args.get("save", true));
	bool had_value = false;
	Variant old_value;
#ifdef TOOLS_ENABLED
	if (editor_scope) {
		had_value = editor_settings->has_setting(key);
		if (had_value) {
			old_value = editor_settings->get_setting(key);
		}
	} else
#endif
	{
		had_value = settings->has_setting(key);
		if (had_value) {
			old_value = settings->get_setting(key);
		}
	}

	Dictionary data;
	data["scope"] = scope;
	data["key"] = key;
	data["had_value"] = had_value;
	data["old_value"] = _safe_value(old_value, 0);
	data["new_value"] = _safe_value(value, 0);
	data["save"] = save;
	data["requires_restart"] = !editor_scope;

	if (p_ctx.dry_run) {
		data["would_set"] = true;
		data["would_save"] = save;
		return ToolResult::success(data);
	}
	if (!p_ctx.confirmed) {
		data["confirm_request"] = vformat("engine.settings set %s %s", scope, key);
		return _classdb_failure("confirmation_required", vformat("changing %s settings needs confirmation", scope), data);
	}

#ifdef TOOLS_ENABLED
	if (editor_scope) {
		editor_settings->set_setting(key, value);
		data["set"] = true;
		data["readback"] = _safe_value(editor_settings->get_setting(key), 0);
		if (save) {
			EditorSettings::save();
			data["saved"] = true;
		} else {
			data["saved"] = false;
		}
		return ToolResult::success(data);
	}
#endif
	settings->set_setting(key, value);
	data["set"] = true;
	data["readback"] = _safe_value(settings->get_setting(key), 0);
	if (save) {
		const Error save_error = settings->save();
		data["saved"] = save_error == OK;
		data["save_error"] = int(save_error);
	} else {
		data["saved"] = false;
	}
	return ToolResult::success(data);
}

ToolResult tool_engine_render(ToolContext &p_ctx) {
	Viewport *viewport = nullptr;
	const String target = String(p_ctx.args.get("viewport", "root")).strip_edges().to_lower();
	if (target == "root") {
		SceneTree *tree = SceneTree::get_singleton();
		viewport = tree != nullptr ? tree->get_root() : nullptr;
	} else if (target == "editor_3d") {
#ifdef TOOLS_ENABLED
		EditorInterface *editor = EditorInterface::get_singleton();
		viewport = editor != nullptr ? editor->get_editor_viewport_3d(0) : nullptr;
#endif
	} else {
		Dictionary data;
		data["param"] = "viewport";
		data["got"] = target;
		Array supported;
		supported.push_back("root");
		supported.push_back("editor_3d");
		data["supported"] = supported;
		return _classdb_failure("invalid_params", "unknown render viewport", data);
	}
	if (viewport == nullptr) {
		Dictionary data;
		data["viewport"] = target;
		data["fix"] = "run in the editor for editor_3d, or wait until the root viewport exists";
		return _classdb_failure("precondition_failed", "the requested viewport is not available", data);
	}

	auto state = [&]() {
		Dictionary out;
		out["msaa_2d"] = int(viewport->get_msaa_2d());
		out["msaa_3d"] = int(viewport->get_msaa_3d());
		out["screen_space_aa"] = int(viewport->get_screen_space_aa());
		out["use_taa"] = viewport->is_using_taa();
		out["use_debanding"] = viewport->is_using_debanding();
		out["scaling_3d_mode"] = int(viewport->get_scaling_3d_mode());
		out["scaling_3d_scale"] = viewport->get_scaling_3d_scale();
		out["mesh_lod_threshold"] = viewport->get_mesh_lod_threshold();
		out["debug_draw"] = int(viewport->get_debug_draw());
		return out;
	};

	const String action = String(p_ctx.args.get("action", "get")).strip_edges().to_lower();
	if (action == "get" || action == "list") {
		Dictionary data;
		data["viewport"] = target;
		data["settings"] = state();
		return ToolResult::success(data);
	}
	if (action != "set") {
		Dictionary data;
		data["action"] = action;
		Array supported;
		supported.push_back("get");
		supported.push_back("set");
		data["supported"] = supported;
		return _classdb_failure("invalid_params", "unknown engine.render action", data);
	}

	const Dictionary before = state();
	const bool apply = !p_ctx.dry_run;
	Dictionary changes;
	if (p_ctx.args.has("msaa_2d") && int(p_ctx.args["msaa_2d"]) >= 0) {
		const int value = int(p_ctx.args["msaa_2d"]);
		if (value < 0 || value > 3) {
			Dictionary data;
			data["param"] = "msaa_2d";
			data["expected"] = "0..3";
			return _classdb_failure("invalid_params", "msaa_2d is out of range", data);
		}
		if (apply) {
			viewport->set_msaa_2d(Viewport::MSAA(value));
		}
		changes["msaa_2d"] = value;
	}
	if (p_ctx.args.has("msaa_3d") && int(p_ctx.args["msaa_3d"]) >= 0) {
		const int value = int(p_ctx.args["msaa_3d"]);
		if (value < 0 || value > 3) {
			Dictionary data;
			data["param"] = "msaa_3d";
			data["expected"] = "0..3";
			return _classdb_failure("invalid_params", "msaa_3d is out of range", data);
		}
		if (apply) {
			viewport->set_msaa_3d(Viewport::MSAA(value));
		}
		changes["msaa_3d"] = value;
	}
	if (p_ctx.args.has("screen_space_aa") && int(p_ctx.args["screen_space_aa"]) >= 0) {
		const int value = int(p_ctx.args["screen_space_aa"]);
		if (value < 0 || value > 2) {
			Dictionary data;
			data["param"] = "screen_space_aa";
			data["expected"] = "0..2";
			return _classdb_failure("invalid_params", "screen_space_aa is out of range", data);
		}
		if (apply) {
			viewport->set_screen_space_aa(Viewport::ScreenSpaceAA(value));
		}
		changes["screen_space_aa"] = value;
	}
	if (p_ctx.args.has("use_taa")) {
		const bool value = bool(p_ctx.args["use_taa"]);
		if (apply) {
			viewport->set_use_taa(value);
		}
		changes["use_taa"] = value;
	}
	if (p_ctx.args.has("use_debanding")) {
		const bool value = bool(p_ctx.args["use_debanding"]);
		if (apply) {
			viewport->set_use_debanding(value);
		}
		changes["use_debanding"] = value;
	}
	if (p_ctx.args.has("scaling_3d_mode") && int(p_ctx.args["scaling_3d_mode"]) >= 0) {
		const int value = int(p_ctx.args["scaling_3d_mode"]);
		if (value < 0 || value > 2) {
			Dictionary data;
			data["param"] = "scaling_3d_mode";
			data["expected"] = "0..2";
			return _classdb_failure("invalid_params", "scaling_3d_mode is out of range", data);
		}
		if (apply) {
			viewport->set_scaling_3d_mode(Viewport::Scaling3DMode(value));
		}
		changes["scaling_3d_mode"] = value;
	}
	if (p_ctx.args.has("scaling_3d_scale") && double(p_ctx.args["scaling_3d_scale"]) >= 0.0) {
		const double value = double(p_ctx.args["scaling_3d_scale"]);
		if (value < 0.25 || value > 2.0) {
			Dictionary data;
			data["param"] = "scaling_3d_scale";
			data["expected"] = "0.25..2.0";
			return _classdb_failure("invalid_params", "scaling_3d_scale is out of range", data);
		}
		if (apply) {
			viewport->set_scaling_3d_scale(float(value));
		}
		changes["scaling_3d_scale"] = value;
	}
	if (p_ctx.args.has("mesh_lod_threshold") && double(p_ctx.args["mesh_lod_threshold"]) >= 0.0) {
		const double value = double(p_ctx.args["mesh_lod_threshold"]);
		if (value < 0.0 || value > 1.0) {
			Dictionary data;
			data["param"] = "mesh_lod_threshold";
			data["expected"] = "0..1";
			return _classdb_failure("invalid_params", "mesh_lod_threshold is out of range", data);
		}
		if (apply) {
			viewport->set_mesh_lod_threshold(float(value));
		}
		changes["mesh_lod_threshold"] = value;
	}
	if (changes.is_empty()) {
		Dictionary data;
		data["fix"] = "pass at least one render setting to change";
		return _classdb_failure("invalid_params", "engine.render set needs a setting", data);
	}

	Dictionary data;
	data["viewport"] = target;
	data["before"] = before;
	data["changes"] = changes;
	data["settings"] = state();
	data["applied"] = !p_ctx.dry_run;
	data["dry_run"] = p_ctx.dry_run;
	return ToolResult::success(data);
}

ToolResult tool_engine_build(ToolContext &p_ctx) {
	const String action = String(p_ctx.args.get("action", "status")).strip_edges().to_lower();
	const String pipeline = String(p_ctx.args.get("pipeline", "build")).strip_edges().to_lower();
	const int job_id = int(p_ctx.args.get("job_id", 0));
	const int max_lines = int(p_ctx.args.get("max_lines", 80));
	if (action != "start" && action != "status" && action != "log" && action != "cancel" && action != "config" && action != "detect") {
		Dictionary data;
		data["action"] = action;
		data["expected"] = "start|status|log|cancel|config|detect";
		return _classdb_failure("invalid_params", "unknown engine.build action", data);
	}
	if (pipeline != "build" && pipeline != "test" && pipeline != "dotnet" && pipeline != "gdextension") {
		Dictionary data;
		data["pipeline"] = pipeline;
		data["expected"] = "build|test|dotnet|gdextension";
		return _classdb_failure("invalid_params", "unknown engine.build pipeline", data);
	}
	if (max_lines < 1 || max_lines > 300) {
		Dictionary data;
		data["max_lines"] = max_lines;
		data["min"] = 1;
		data["max"] = 300;
		return _classdb_failure("invalid_params", "max_lines must be between 1 and 300", data);
	}

	if (action == "detect") {
		Dictionary out;
		const String root = _engine_project_root();
		out["project_root"] = root;
		const Array csharp = _engine_detect_csharp(root);
		const Array gdextension = _engine_detect_gdextension(root);
		out["csharp"] = csharp;
		out["gdextension"] = gdextension;
		Dictionary toolchains;
		const String dotnet = _engine_find_executable({ "dotnet.exe", "dotnet" });
		const String scons = _engine_find_executable({ "scons.exe", "scons.bat", "scons" });
		toolchains["dotnet"] = _engine_toolchain_info(dotnet, "--version");
		toolchains["scons"] = _engine_toolchain_info(scons, "--version");
		out["toolchains"] = toolchains;
		Dictionary profiles;
		for (const String &name : { String("dotnet"), String("gdextension") }) {
			String cwd;
			Vector<String> command;
			HashMap<String, String> env;
			String config_path;
			String error;
			const bool ok = _engine_auto_pipeline(name, cwd, command, env, config_path, error);
			Dictionary item;
			item["ok"] = ok;
			item["config_path"] = config_path;
			item["cwd"] = cwd;
			if (ok) {
				item["command"] = _engine_command_preview(command, env);
				item["executable"] = command[0];
			} else {
				item["error"] = error;
			}
			profiles[name] = item;
		}
		out["profiles"] = profiles;
		return ToolResult::success(out);
	}

	if (action == "config") {
		Dictionary out;
		Dictionary pipelines;
		for (const String &name : { String("build"), String("test"), String("dotnet"), String("gdextension") }) {
			String cwd;
			Vector<String> command;
			HashMap<String, String> env;
			String config_path;
			String error;
			const bool ok = _engine_resolve_pipeline(name, cwd, command, env, config_path, error);
			Dictionary item;
			item["ok"] = ok;
			item["config_path"] = config_path;
			if (ok) {
				Array command_array;
				for (int i = 0; i < command.size(); i++) {
					command_array.push_back(command[i]);
				}
				Array env_keys;
				for (const KeyValue<String, String> &E : env) {
					env_keys.push_back(E.key);
				}
				item["cwd"] = cwd;
				item["command"] = command_array;
				item["command_preview"] = _engine_command_preview(command, env);
				item["env_keys"] = env_keys;
				item["executable"] = command[0];
			} else {
				item["error"] = error;
			}
			pipelines[name] = item;
		}
		out["pipelines"] = pipelines;
		out["runner"] = "detached child process; output is written to user://agent_builds";
		out["example"] = String::utf8("{\"version\":1,\"build\":{\"cwd\":\"D:/godot\",\"command\":[\"python\",\"-c\",\"import sys; from SCons.Script import main; sys.exit(main())\",\"platform=windows\",\"target=editor\",\"-j6\"]}}");
		return ToolResult::success(out);
	}

	if (action == "start") {
		String cwd;
		Vector<String> command;
		HashMap<String, String> env;
		String config_path;
		String error;
		if (!_engine_resolve_pipeline(pipeline, cwd, command, env, config_path, error)) {
			Dictionary data;
			data["pipeline"] = pipeline;
			data["config_path"] = config_path;
			data["error"] = error;
			data["example"] = String::utf8("{\"version\":1,\"build\":{\"cwd\":\"D:/godot\",\"command\":[\"python\",\"-c\",\"...\"]}}");
			return _classdb_failure("precondition_failed", "engine build pipeline could not be resolved", data);
		}
		const String preview = _engine_command_preview(command, env);
		if (p_ctx.dry_run) {
			Dictionary out;
			out["would_start"] = true;
			out["pipeline"] = pipeline;
			out["cwd"] = cwd;
			out["command"] = preview;
			out["config_path"] = config_path;
			out["dry_run"] = true;
			return ToolResult::success(out);
		}
		if (p_ctx.is_cancelled()) {
			return _classdb_failure("cancelled", "engine.build was cancelled before start", Dictionary());
		}

		const int id = g_engine_build_next_id++;
		const String user_root = ProjectSettings::get_singleton()->globalize_path("user://agent_builds").simplify_path();
		const String job_dir = user_root.path_join("job-" + itos(id));
		const Error made = DirAccess::make_dir_recursive_absolute(job_dir);
		if (made != OK) {
			Dictionary data;
			data["job_dir"] = job_dir;
			data["error"] = int(made);
			return _classdb_failure("io_error", "could not create the engine build job directory", data);
		}
		const String log_path = job_dir.path_join("build.log");
		const String exit_path = job_dir.path_join("exit.txt");
		// Job ids restart at 1 in every editor process, while the user:// job
		// directory is persistent. A stale exit.txt from an earlier run would
		// otherwise make the fresh job look finished before it starts.
		if (FileAccess::exists(exit_path)) {
			DirAccess::remove_absolute(exit_path);
		}
		if (FileAccess::exists(log_path)) {
			DirAccess::remove_absolute(log_path);
		}
		const bool windows = _engine_is_windows();
		const String script_path = job_dir.path_join(windows ? "run.cmd" : "run.sh");
		String script;
		if (windows) {
			script += "@echo off\r\n";
			script += "setlocal\r\n";
			script += "cd /d " + _engine_quote_arg(cwd, true) + "\r\n";
			for (const KeyValue<String, String> &E : env) {
				script += "set \"" + E.key + "=" + E.value.replace("%", "%%") + "\"\r\n";
			}
			String line;
			for (int i = 0; i < command.size(); i++) {
				if (i > 0) {
					line += " ";
				}
				line += _engine_quote_arg(command[i], true);
			}
			script += line + " > " + _engine_quote_arg(log_path, true) + " 2>&1\r\n";
			script += "set \"AGENT_BUILD_RC=%ERRORLEVEL%\"\r\n";
			script += "> " + _engine_quote_arg(exit_path, true) + " echo %AGENT_BUILD_RC%\r\n";
			script += "exit /b %AGENT_BUILD_RC%\r\n";
		} else {
			script += "#!/bin/sh\n";
			script += "cd " + _engine_quote_arg(cwd, false) + "\n";
			for (const KeyValue<String, String> &E : env) {
				script += "export " + E.key + "=" + _engine_quote_arg(E.value, false) + "\n";
			}
			String line;
			for (int i = 0; i < command.size(); i++) {
				if (i > 0) {
					line += " ";
				}
				line += _engine_quote_arg(command[i], false);
			}
			script += line + " > " + _engine_quote_arg(log_path, false) + " 2>&1\n";
			script += "AGENT_BUILD_RC=$?\n";
			script += "printf '%s\\n' \"$AGENT_BUILD_RC\" > " + _engine_quote_arg(exit_path, false) + "\n";
			script += "exit \"$AGENT_BUILD_RC\"\n";
		}
		Ref<FileAccess> script_file = FileAccess::open(script_path, FileAccess::WRITE);
		if (script_file.is_null()) {
			Dictionary data;
			data["script_path"] = script_path;
			return _classdb_failure("io_error", "could not write the engine build runner script", data);
		}
		script_file->store_string(script);
		script_file->flush();
		script_file->close();

		List<String> launch_args;
		ProcessID pid = 0;
		Error started = ERR_CANT_CREATE;
		if (windows) {
			launch_args.push_back("/d");
			launch_args.push_back("/c");
			launch_args.push_back(script_path);
			started = OS::get_singleton()->create_process("cmd.exe", launch_args, &pid, false);
		} else {
			launch_args.push_back(script_path);
			started = OS::get_singleton()->create_process("/bin/sh", launch_args, &pid, false);
		}
		if (started != OK) {
			Dictionary data;
			data["script_path"] = script_path;
			data["error"] = int(started);
			return _classdb_failure("io_error", "could not start the engine build process", data);
		}

		EngineBuildJob job;
		job.id = id;
		job.pid = pid;
		job.pipeline = pipeline;
		job.cwd = cwd;
		job.command = preview;
		job.log_path = log_path;
		job.exit_path = exit_path;
		job.script_path = script_path;
		job.started_ms = OS::get_singleton()->get_ticks_msec();
		_engine_build_jobs()[id] = job;

		Dictionary out = _engine_job_status(_engine_build_jobs()[id]);
		out["config_path"] = config_path;
		out["script_path"] = script_path;
		out["message"] = "engine build/test started; poll action=status with this job_id";
		return ToolResult::success(out);
	}

	EngineBuildJob *job = _engine_find_job(job_id);
	if (job == nullptr) {
		Dictionary data;
		data["job_id"] = job_id;
		return _classdb_failure("not_found", "engine build job was not found; jobs live only in this editor process", data);
	}
	if (action == "cancel") {
		if (job->pid != 0 && OS::get_singleton()->is_process_running(job->pid)) {
			const bool was_windows = _engine_is_windows();
			if (was_windows) {
				List<String> kill_args;
				kill_args.push_back("/PID");
				kill_args.push_back(itos(int64_t(job->pid)));
				kill_args.push_back("/T");
				kill_args.push_back("/F");
				int exit_code = -1;
				OS::get_singleton()->execute("taskkill", kill_args, nullptr, &exit_code);
			} else {
				OS::get_singleton()->kill(job->pid);
			}
			job->cancelled = true;
		}
		Dictionary out = _engine_job_status(*job);
		out["cancelled"] = job->cancelled;
		return ToolResult::success(out);
	}
	if (action == "log") {
		int line_count = 0;
		bool truncated = false;
		const String tail = _engine_tail(job->log_path, max_lines, line_count, truncated);
		Dictionary out;
		out["job_id"] = job->id;
		out["pipeline"] = job->pipeline;
		out["log"] = tail;
		out["line_count"] = line_count;
		out["truncated"] = truncated;
		out["log_path"] = job->log_path;
		out["status"] = _engine_job_status(*job).get("status", "unknown");
		return ToolResult::success(out);
	}
	return ToolResult::success(_engine_job_status(*job));
}

ToolResult tool_engine_relaunch(ToolContext &p_ctx) {
	Vector<String> args;
	if (p_ctx.args.has("args")) {
		if (p_ctx.args["args"].get_type() != Variant::ARRAY) {
			Dictionary data;
			data["param"] = "args";
			data["expected"] = "array of strings";
			return _classdb_failure("invalid_params", "relaunch args must be an array", data);
		}
		const Array raw = p_ctx.args["args"];
		if (raw.size() > 64) {
			Dictionary data;
			data["param"] = "args";
			data["max"] = 64;
			data["got"] = raw.size();
			return _classdb_failure("invalid_params", "too many relaunch args", data);
		}
		for (int i = 0; i < raw.size(); i++) {
			if (raw[i].get_type() != Variant::STRING) {
				Dictionary data;
				data["param"] = "args";
				data["index"] = i;
				data["expected"] = "string";
				return _classdb_failure("invalid_params", "relaunch args entries must be strings", data);
			}
			const String value = String(raw[i]);
			if (value.length() > 512) {
				Dictionary data;
				data["param"] = "args";
				data["index"] = i;
				data["max"] = 512;
				return _classdb_failure("invalid_params", "a relaunch arg is too long", data);
			}
			args.push_back(value);
		}
	}
	const String project_path = String(p_ctx.args.get("project_path", String())).strip_edges();
	const bool quit_current = bool(p_ctx.args.get("quit_current", false));
	const bool open_console = bool(p_ctx.args.get("open_console", false));

	List<String> launch_args;
	launch_args.push_back("--editor");
	if (!project_path.is_empty()) {
		launch_args.push_back("--path");
		launch_args.push_back(project_path);
	}
	for (int i = 0; i < args.size(); i++) {
		launch_args.push_back(args[i]);
	}

	Dictionary data;
	data["executable"] = OS::get_singleton()->get_executable_path();
	data["args"] = args;
	data["project_path"] = project_path;
	data["quit_current"] = quit_current;
	data["open_console"] = open_console;
	data["startup_settings_note"] = "Godot startup arguments are immutable; this starts a new process with the requested arguments";
	if (p_ctx.dry_run) {
		Array preview;
		for (const String &arg : launch_args) {
			preview.push_back(arg);
		}
		data["would_launch"] = preview;
		data["dry_run"] = true;
		return ToolResult::success(data);
	}
	if (!p_ctx.confirmed) {
		data["confirm_request"] = quit_current
				? "relaunch Godot with new arguments and quit this process"
				: "launch a second Godot editor process with new arguments";
		return _classdb_failure("confirmation_required", "starting a new Godot process needs confirmation", data);
	}

	ProcessID pid = 0;
	const Error error = OS::get_singleton()->create_process(
			OS::get_singleton()->get_executable_path(), launch_args, &pid, open_console);
	if (error != OK) {
		data["error"] = int(error);
		data["fix"] = "check the executable path and project_path";
		return _classdb_failure("io_error", "could not start the new Godot process", data);
	}
	data["launched"] = true;
	data["pid"] = int64_t(pid);
	data["startup_settings_note"] = "Godot startup arguments are immutable; this starts a new process with the requested arguments";
	if (quit_current) {
		data["quitting"] = true;
		SceneTree::get_singleton()->quit(0);
	}
	return ToolResult::success(data);
}

} // namespace agent
