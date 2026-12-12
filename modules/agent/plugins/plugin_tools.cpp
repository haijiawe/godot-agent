#include "plugins/plugin_tools.h"

#include "sandbox/sandbox.h"

#include "core/capability.h"
#include "core/config/project_settings.h"
#include "core/error/error_macros.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/string/print_string.h"

namespace agent {

namespace {

struct PluginTool {
	String plugin_id;
	String plugin_name;
	String plugin_dir;
	String name;
	String summary;
	String capability;
	String tier;
	Array params;
	Vector<String> command;
};

struct PluginInfo {
	String id;
	String name;
	String version;
	String description;
	String dir;
	Vector<PluginTool> tools;
};

static String _safe_id(const String &p_value) {
	String out;
	for (int i = 0; i < p_value.length(); i++) {
		const char32_t c = p_value[i];
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.') {
			out += c;
		}
	}
	return out;
}

static bool _is_safe_tool_name(const String &p_name) {
	if (p_name.is_empty() || p_name.length() > 96) {
		return false;
	}
	for (int i = 0; i < p_name.length(); i++) {
		const char32_t c = p_name[i];
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.') {
			continue;
		}
		return false;
	}
	return true;
}

static String _resolve_in_dir(const String &p_dir, const String &p_relative) {
	const String normalized = p_relative.replace("\\", "/").simplify_path();
	if (normalized.is_empty() || normalized.is_absolute_path() || normalized.begins_with("../") || normalized == "..") {
		return String();
	}
	return p_dir.path_join(normalized).simplify_path();
}

static void _parse_command(const Dictionary &p_data, const String &p_dir, Vector<String> &r_command) {
	r_command.clear();
	if (p_data.has("command")) {
		const Variant raw = p_data["command"];
		if (raw.get_type() == Variant::ARRAY || raw.get_type() == Variant::PACKED_STRING_ARRAY) {
			const Array items = raw;
			for (int i = 0; i < items.size(); i++) {
				if (items[i].get_type() == Variant::STRING) {
					r_command.push_back(String(items[i]));
				}
			}
		} else if (raw.get_type() == Variant::STRING) {
			r_command.push_back(String(raw));
		}
	}
	if (r_command.is_empty()) {
		const String runtime = String(p_data.get("runtime", "python")).to_lower();
		const String entry = String(p_data.get("entry", "main.py"));
		const String entry_path = _resolve_in_dir(p_dir, entry);
		if (!entry_path.is_empty()) {
			if (runtime == "python") {
				const String env_python = OS::get_singleton()->get_environment("AGENT_PLUGIN_PYTHON");
				r_command.push_back(env_python.is_empty() ? String("python") : env_python);
			} else if (runtime == "node") {
				r_command.push_back("node");
			} else {
				r_command.push_back(entry_path);
			}
			if (runtime == "python" || runtime == "node") {
				r_command.push_back(entry_path);
			}
		}
	}
}

static bool _load_plugin(const String &p_dir, PluginInfo &r_info, String &r_error) {
	const String manifest_path = p_dir.path_join("plugin.json");
	if (!FileAccess::exists(manifest_path)) {
		r_error = "plugin.json is missing";
		return false;
	}
	const String text = FileAccess::get_file_as_string(manifest_path);
	JSON json;
	const Error parse_error = json.parse(text);
	if (parse_error != OK || json.get_data().get_type() != Variant::DICTIONARY) {
		r_error = vformat("plugin.json is not a JSON object (error %d)", int(parse_error));
		return false;
	}
	const Dictionary data = json.get_data();
	r_info.id = _safe_id(String(data.get("id", p_dir.get_file())));
	if (r_info.id.is_empty()) {
		r_error = "plugin id is empty after sanitizing";
		return false;
	}
	r_info.name = String(data.get("name", r_info.id));
	r_info.version = String(data.get("version", "0.0.0"));
	r_info.description = String(data.get("description", ""));
	r_info.dir = p_dir;
	r_info.tools.clear();

	if (!data.has("tools") || data["tools"].get_type() != Variant::ARRAY) {
		r_error = "plugin.json must contain a tools array";
		return false;
	}
	const Array tools = data["tools"];
	for (int i = 0; i < tools.size(); i++) {
		if (tools[i].get_type() != Variant::DICTIONARY) {
			r_error = vformat("tools[%d] is not an object", i);
			return false;
		}
		const Dictionary tool_data = tools[i];
		PluginTool tool;
		tool.plugin_id = r_info.id;
		tool.plugin_name = r_info.name;
		tool.plugin_dir = p_dir;
		tool.name = String(tool_data.get("name", String()));
		if (!_is_safe_tool_name(tool.name)) {
			r_error = vformat("tools[%d].name is not a safe tool name", i);
			return false;
		}
		tool.summary = String(tool_data.get("summary", tool_data.get("description", String())));
		tool.capability = String(tool_data.get("capability", "workspace.write"));
		if (!CapabilitySet::valid_name(tool.capability)) {
			r_error = vformat("tool '%s' declares unknown capability '%s'", tool.name, tool.capability);
			return false;
		}
		tool.tier = String(tool_data.get("tier", "T2"));
		if (CapabilitySet::tier_rank(tool.tier) == 0) {
			r_error = vformat("tool '%s' declares unknown tier '%s'", tool.name, tool.tier);
			return false;
		}
		tool.params = tool_data.get("params", Array());
		_parse_command(tool_data.has("command") ? tool_data : data, p_dir, tool.command);
		if (tool.command.is_empty()) {
			r_error = vformat("tool '%s' has no runnable command", tool.name);
			return false;
		}
		r_info.tools.push_back(tool);
	}
	if (r_info.tools.is_empty()) {
		r_error = "plugin.json declares no tools";
		return false;
	}
	return true;
}

static void _scan_root(const String &p_root, Vector<PluginInfo> &r_plugins, Array &r_errors) {
	if (!DirAccess::dir_exists_absolute(p_root)) {
		return;
	}
	Ref<DirAccess> dir = DirAccess::open(p_root);
	if (dir.is_null()) {
		return;
	}
	dir->list_dir_begin();
	String name = dir->get_next();
	while (!name.is_empty()) {
		if (!dir->current_is_dir() || name.begins_with(".")) {
			name = dir->get_next();
			continue;
		}
		const String plugin_dir = p_root.path_join(name);
		PluginInfo info;
		String error;
		if (_load_plugin(plugin_dir, info, error)) {
			bool duplicate = false;
			for (int i = 0; i < r_plugins.size(); i++) {
				if (r_plugins[i].id == info.id) {
					Dictionary item;
					item["plugin"] = info.id;
					item["error"] = "duplicate plugin id; ignored";
					r_errors.push_back(item);
					duplicate = true;
					break;
				}
			}
			if (!duplicate) {
				r_plugins.push_back(info);
			}
		} else {
			Dictionary item;
			item["plugin"] = name;
			item["path"] = plugin_dir;
			item["error"] = error;
			r_errors.push_back(item);
		}
		name = dir->get_next();
	}
	dir->list_dir_end();
}

static void _scan_plugins(Vector<PluginInfo> &r_plugins, Array &r_errors) {
	r_plugins.clear();
	r_errors.clear();
	Vector<String> roots;
	const String project_plugins = ProjectSettings::get_singleton()->globalize_path("res://.agent/plugins");
	const String user_plugins = ProjectSettings::get_singleton()->globalize_path("user://agent/plugins");
	roots.push_back(project_plugins);
	if (user_plugins != project_plugins) {
		roots.push_back(user_plugins);
	}
	for (int i = 0; i < roots.size(); i++) {
		_scan_root(roots[i], r_plugins, r_errors);
	}
}

static const PluginTool *_find_tool(const Vector<PluginInfo> &p_plugins, const String &p_name) {
	for (int i = 0; i < p_plugins.size(); i++) {
		for (int j = 0; j < p_plugins[i].tools.size(); j++) {
			if (p_plugins[i].tools[j].name == p_name) {
				return &p_plugins[i].tools[j];
			}
		}
	}
	return nullptr;
}

static ToolResult _run_plugin(const PluginTool &p_tool, const Dictionary &p_arguments, ToolContext &p_ctx) {
	const SandboxPolicy policy = sandbox_policy_from_settings();
	SandboxTemp temp;
	String temp_error;
	if (!sandbox_create_temp(policy, temp, temp_error)) {
		Dictionary data;
		data["plugin"] = p_tool.plugin_id;
		data["tool"] = p_tool.name;
		data["sandbox_mode"] = sandbox_mode_name(policy.mode);
		return ToolResult::failure("sandbox_preparation_failed", temp_error, data);
	}
	const String run_dir = temp.path.path_join("run");
	if (DirAccess::make_dir_recursive_absolute(run_dir) != OK) {
		sandbox_release_temp(temp);
		return ToolResult::failure("process_failed", "could not create the plugin run directory");
	}
	const String request_path = run_dir.path_join("request.json");
	const String response_path = run_dir.path_join("response.json");

	Dictionary request;
	request["schema"] = 1;
	request["plugin"] = p_tool.plugin_id;
	request["tool"] = p_tool.name;
	request["arguments"] = p_arguments;
	request["project_path"] = policy.workspace_root;
	request["session_id"] = p_ctx.session_id;
	request["call_id"] = p_ctx.call_id;
	Ref<FileAccess> request_file = FileAccess::open(request_path, FileAccess::WRITE);
	if (request_file.is_null()) {
		sandbox_release_temp(temp);
		return ToolResult::failure("process_failed", "could not write the plugin request");
	}
	request_file->store_string(JSON::stringify(request));
	request_file->close();

	Vector<String> command = p_tool.command;
	if (command.is_empty()) {
		sandbox_release_temp(temp);
		return ToolResult::failure("process_failed", "the plugin declares no command");
	}
	const String executable = command[0];
	List<String> args;
	for (int i = 1; i < command.size(); i++) {
		args.push_back(command[i]);
	}
	args.push_back("--request");
	args.push_back(request_path);
	args.push_back("--response");
	args.push_back(response_path);

	SandboxProcess process;
	String spawn_code;
	String spawn_message;
	const Error start_error = sandbox_spawn(policy, temp, executable, args, run_dir, process, spawn_code, spawn_message);
	if (start_error != OK) {
		sandbox_release_temp(temp);
		Dictionary data;
		data["executable"] = executable;
		data["error"] = int(start_error);
		data["sandbox_mode"] = sandbox_mode_name(policy.mode);
		return ToolResult::failure(spawn_code.is_empty() ? "process_failed" : spawn_code, spawn_message, data);
	}

	const int timeout_ms = 30000;
	const uint64_t deadline = Time::get_singleton()->get_ticks_msec() + timeout_ms;
	while (process.is_running()) {
		if (Time::get_singleton()->get_ticks_msec() >= deadline) {
			process.kill();
			while (process.is_running() && Time::get_singleton()->get_ticks_msec() < deadline + 1000) {
				OS::get_singleton()->delay_usec(10000);
			}
			const SandboxEnforcement timeout_enforcement = process.enforcement;
			process.close();
			sandbox_release_temp(temp);
			Dictionary data;
			data["plugin"] = p_tool.plugin_id;
			data["tool"] = p_tool.name;
			data["timeout_ms"] = timeout_ms;
			data["sandbox_mode"] = sandbox_mode_name(policy.mode);
			data["enforcement"] = sandbox_enforcement_name(timeout_enforcement);
			return ToolResult::failure("timeout", "plugin process exceeded its timeout", data);
		}
		OS::get_singleton()->delay_usec(10000);
	}
	const int exit_code = process.exit_code();
	const SandboxEnforcement enforcement = process.enforcement;
	process.close();

	String response_text;
	if (FileAccess::exists(response_path)) {
		response_text = FileAccess::get_file_as_string(response_path);
	}
	if (response_text.strip_edges().is_empty()) {
		sandbox_release_temp(temp);
		Dictionary data;
		data["plugin"] = p_tool.plugin_id;
		data["tool"] = p_tool.name;
		data["exit_code"] = exit_code;
		data["run_dir"] = run_dir;
		return ToolResult::failure("process_failed", "plugin produced no response file", data);
	}

	JSON json;
	const Error parse_error = json.parse(response_text);
	if (parse_error != OK || json.get_data().get_type() != Variant::DICTIONARY) {
		sandbox_release_temp(temp);
		Dictionary data;
		data["plugin"] = p_tool.plugin_id;
		data["tool"] = p_tool.name;
		data["exit_code"] = exit_code;
		data["parse_error"] = int(parse_error);
		data["response_tail"] = response_text.right(2000);
		return ToolResult::failure("decode_failed", "plugin response is not a JSON object", data);
	}

	const Dictionary response = json.get_data();
	sandbox_release_temp(temp);
	const bool ok = bool(response.get("ok", false));
	Dictionary data;
	const Variant raw_data = response.get("data", Dictionary());
	if (raw_data.get_type() == Variant::DICTIONARY) {
		data = raw_data;
	} else if (raw_data.get_type() != Variant::NIL) {
		data["value"] = raw_data;
	}
	data["plugin"] = p_tool.plugin_id;
	data["tool"] = p_tool.name;
	data["exit_code"] = exit_code;
	data["sandbox_mode"] = sandbox_mode_name(policy.mode);
	data["enforcement"] = sandbox_enforcement_name(enforcement);
	if (!ok) {
		const String code = String(response.get("code", "process_failed"));
		const String message = String(response.get("message", "plugin reported a failure"));
		return ToolResult::failure(code.is_empty() ? "process_failed" : code, message, data);
	}
	return ToolResult::success(data);
}

} // namespace

ToolResult tool_plugin_list(ToolContext &p_ctx) {
	Vector<PluginInfo> plugins;
	Array errors;
	_scan_plugins(plugins, errors);
	Array out;
	int tool_count = 0;
	for (int i = 0; i < plugins.size(); i++) {
		Dictionary plugin;
		plugin["id"] = plugins[i].id;
		plugin["name"] = plugins[i].name;
		plugin["version"] = plugins[i].version;
		plugin["description"] = plugins[i].description;
		plugin["dir"] = plugins[i].dir;
		Array tools;
		for (int j = 0; j < plugins[i].tools.size(); j++) {
			const PluginTool &tool = plugins[i].tools[j];
			Dictionary item;
			item["name"] = tool.name;
			item["summary"] = tool.summary;
			item["capability"] = tool.capability;
			item["tier"] = tool.tier;
			item["params"] = tool.params;
			tools.push_back(item);
			tool_count++;
		}
		plugin["tools"] = tools;
		out.push_back(plugin);
	}
	Dictionary data;
	data["plugins"] = out;
	data["plugin_count"] = plugins.size();
	data["tool_count"] = tool_count;
	data["errors"] = errors;
	Array roots;
	roots.push_back(ProjectSettings::get_singleton()->globalize_path("res://.agent/plugins"));
	roots.push_back(ProjectSettings::get_singleton()->globalize_path("user://agent/plugins"));
	data["roots"] = roots;
	return ToolResult::success(data);
}

ToolResult tool_plugin_call(ToolContext &p_ctx) {
	const String name = String(p_ctx.args.get("name", String())).strip_edges();
	if (name.is_empty()) {
		return ToolResult::failure("invalid_params", "name is required");
	}
	const Variant raw_arguments = p_ctx.args.get("arguments", Dictionary());
	if (raw_arguments.get_type() != Variant::DICTIONARY) {
		return ToolResult::failure("invalid_params", "arguments must be an object");
	}
	const Dictionary arguments = raw_arguments;

	Vector<PluginInfo> plugins;
	Array errors;
	_scan_plugins(plugins, errors);
	const PluginTool *tool = _find_tool(plugins, name);
	if (tool == nullptr) {
		Dictionary data;
		data["name"] = name;
		data["errors"] = errors;
		return ToolResult::failure("not_found", "plugin tool is not installed", data);
	}
	if (p_ctx.dry_run) {
		Dictionary data;
		data["plugin"] = tool->plugin_id;
		data["tool"] = tool->name;
		data["capability"] = tool->capability;
		data["tier"] = tool->tier;
		data["command"] = tool->command[0];
		data["would_run"] = true;
		data["dry_run"] = true;
		return ToolResult::success(data);
	}
	if (!p_ctx.confirmed) {
		Dictionary data;
		data["plugin"] = tool->plugin_id;
		data["tool"] = tool->name;
		data["confirm_request"] = "run plugin tool from " + tool->plugin_id;
		return ToolResult::failure("confirmation_required", "running a plugin tool needs confirmation", data);
	}
	return _run_plugin(*tool, arguments, p_ctx);
}

void register_plugin_tools(ToolRegistry &r_registry) {
	{
		ToolDef def;
		def.name = "plugin.list";
		def.summary = "List hot-loaded Agent tool plugins found in res://.agent/plugins and user://agent/plugins, including their tools and JSON parameter schemas";
		def.capability = "workspace.read";
		def.tier = "T1";
		def.thread = "main";
		def.fn = tool_plugin_list;
		r_registry.add(def);
	}
	{
		ToolDef def;
		def.name = "plugin.call";
		def.summary = "Run a tool provided by a hot-loaded Agent plugin. The plugin receives a JSON request file and writes a JSON response; no editor rebuild is needed to add or change plugin tools";
		def.capability = "workspace.write";
		def.tier = "T2";
		def.dry_run = true;
		def.requires_confirmation = true;
		def.thread = "main";
		def.params = {
			ParamSpec("name", ParamType::STRING, true).with_description("Fully qualified plugin tool name from plugin.list"),
			ParamSpec("arguments", ParamType::OBJECT, false).with_default(Dictionary()).with_description("Tool-specific JSON object"),
		};
		def.fn = tool_plugin_call;
		r_registry.add(def);
	}
}

} // namespace agent
