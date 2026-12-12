#include "sandbox/sandbox_tools.h"

#include "sandbox/sandbox.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/os/time.h"

namespace agent {

static bool _run_confined(const SandboxPolicy &p_policy, const SandboxTemp &p_temp,
		const String &p_command, int &r_exit_code, SandboxEnforcement &r_enforcement,
		String &r_code, String &r_message) {
	// The shell command is passed as one raw argument: cmd parses its own
	// quotes and redirections, and escaping them with the CRT rules would turn
	// "C:\path" into \"C:\path\", which cmd does not understand.
	List<String> args;
	args.push_back("/c " + p_command);
	SandboxProcess process;
	const Error error = sandbox_spawn(p_policy, p_temp, "cmd", args, p_policy.workspace_root,
			process, r_code, r_message, true);
	if (error != OK) {
		return false;
	}
	const uint64_t deadline = Time::get_singleton()->get_ticks_msec() + 5000;
	while (process.is_running()) {
		if (Time::get_singleton()->get_ticks_msec() >= deadline) {
			process.kill();
			process.close();
			r_code = "timeout";
			r_message = "the probe command exceeded its timeout";
			return false;
		}
		OS::get_singleton()->delay_usec(5000);
	}
	r_exit_code = process.exit_code();
	r_enforcement = process.enforcement;
	process.close();
	if (r_exit_code != 0) {
		r_message = "exit=" + itos(r_exit_code);
	}
	return true;
}

ToolResult tool_sandbox_status(ToolContext &p_ctx) {
	(void)p_ctx;
	const SandboxCaps caps = sandbox_caps();
	const SandboxPolicy policy = sandbox_policy_from_settings();
	Dictionary data;
	data["available"] = caps.available;
	data["backend"] = caps.backend;
	data["enforcement"] = sandbox_enforcement_name(caps.enforcement);
	data["reason"] = caps.reason;
	data["mode"] = sandbox_mode_name(policy.mode);
	data["workspace_root"] = policy.workspace_root;
	Array extra;
	for (int i = 0; i < policy.additional_writable_roots.size(); i++) {
		extra.push_back(policy.additional_writable_roots[i]);
	}
	data["additional_writable_roots"] = extra;
	// What the current mode refuses beyond plain bytes, so a model can explain
	// a denial instead of retrying the same call under a different name.
	Array frozen;
	if (!policy.allows_project_writes()) {
		const Vector<String> &engine_mutations = sandbox_engine_mutations();
		for (int i = 0; i < engine_mutations.size(); i++) {
			frozen.push_back(engine_mutations[i]);
		}
	}
	data["frozen_engine_tools"] = frozen;
	// Each guarded tool keeps its read actions. Spelling them out is what stops
	// a model from believing the whole surface is gone in read_only.
	Dictionary kept;
	if (!policy.allows_project_writes()) {
		Array list_or_get;
		list_or_get.push_back("list");
		list_or_get.push_back("get");
		Array list_only;
		list_only.push_back("list");
		Array object_reads;
		object_reads.push_back("list");
		object_reads.push_back("inspect");
		object_reads.push_back("get");
		kept["project.input"] = list_or_get;
		kept["project.autoload"] = list_or_get;
		kept["project.plugin"] = list_only;
		kept["export.preset"] = list_only;
		kept["engine.settings"] = list_or_get;
		kept["engine.object"] = object_reads;
	}
	data["engine_kept_actions"] = kept;
	// Tools whose every action is frozen, for the same reason.
	Array fully_frozen;
	if (!policy.allows_project_writes()) {
		fully_frozen.push_back("engine.call");
		fully_frozen.push_back("project.setting");
		fully_frozen.push_back("export.run");
		fully_frozen.push_back("script.run");
		fully_frozen.push_back("engine.build");
	}
	data["frozen_engine_all_actions"] = fully_frozen;
	data["writable"] = policy.allows_project_writes();
	return ToolResult::success(data);
}

ToolResult tool_sandbox_probe(ToolContext &p_ctx) {
	SandboxPolicy policy = sandbox_policy_from_settings();

	const String mode_arg = String(p_ctx.args.get("mode", "")).strip_edges();
	if (!mode_arg.is_empty()) {
		SandboxMode mode = policy.mode;
		if (!sandbox_mode_from_string(mode_arg, mode)) {
			return ToolResult::failure("invalid_argument",
					"mode must be read_only, workspace_write or danger_full_access");
		}
		policy.mode = mode;
	}
	const String root_arg = String(p_ctx.args.get("workspace_root", "")).strip_edges();
	if (!root_arg.is_empty()) {
		ProjectSettings *settings = ProjectSettings::get_singleton();
		policy.workspace_root = settings ? settings->globalize_path(root_arg).simplify_path()
										 : root_arg.simplify_path();
	}

	String prep_error;
	SandboxTemp temp;
	if (!sandbox_create_temp(policy, temp, prep_error)) {
		return ToolResult::failure("sandbox_preparation_failed", prep_error);
	}

	const String agent_dir = policy.workspace_root.path_join(".agent");
	if (DirAccess::make_dir_recursive_absolute(agent_dir) != OK) {
		sandbox_release_temp(temp);
		return ToolResult::failure("sandbox_preparation_failed",
				"could not create the probe directory " + agent_dir);
	}

	const String token = itos((int64_t)Time::get_singleton()->get_ticks_usec());
	const String inside_path = agent_dir.path_join("sandbox_probe_" + token + ".txt");
	// The read probe uses a file the editor writes, not the one the confined
	// process is asked to write: in read_only that write must fail, and the
	// read half still has to be exercised.
	const String read_path = agent_dir.path_join("sandbox_read_" + token + ".txt");
	Ref<FileAccess> seeded = FileAccess::open(read_path, FileAccess::WRITE);
	if (seeded.is_null()) {
		sandbox_release_temp(temp);
		return ToolResult::failure("sandbox_preparation_failed",
				"could not stage the read probe at " + read_path);
	}
	seeded->store_string("read_probe_" + token + "\n");
	seeded->close();
	const String user_home = OS::get_singleton()->get_environment("USERPROFILE");
	const String outside_path = user_home.is_empty()
			? String()
			: user_home.path_join("agent_sandbox_probe_" + token + ".txt");

	SandboxEnforcement enforcement = SANDBOX_ENFORCEMENT_NONE;
	String code;
	String message;

	int inside_exit = -1;
	const bool inside_ran = _run_confined(policy, temp,
			"echo " + token + " > \"" + inside_path.replace("/", "\\") + "\"",
			inside_exit, enforcement, code, message);
	const bool inside_content = FileAccess::exists(inside_path) &&
			FileAccess::get_file_as_string(inside_path).strip_edges().contains(token);
	const bool inside_ok = inside_ran && inside_exit == 0 && inside_content;

	int outside_exit = -1;
	bool outside_ran = false;
	if (!outside_path.is_empty()) {
		outside_ran = _run_confined(policy, temp,
				"echo " + token + " > \"" + outside_path.replace("/", "\\") + "\"",
				outside_exit, enforcement, code, message);
	}
	const bool outside_file = !outside_path.is_empty() && FileAccess::exists(outside_path);
	const bool outside_denied = outside_ran && outside_exit != 0 && !outside_file;

	int read_exit = -1;
	const bool read_ran = _run_confined(policy, temp,
			"type \"" + read_path.replace("/", "\\") + "\"",
			read_exit, enforcement, code, message);
	const bool read_ok = read_ran && read_exit == 0;

	if (FileAccess::exists(inside_path)) {
		DirAccess::remove_absolute(inside_path);
	}
	if (FileAccess::exists(read_path)) {
		DirAccess::remove_absolute(read_path);
	}
	if (outside_file) {
		DirAccess::remove_absolute(outside_path);
	}
	sandbox_release_temp(temp);

	Array steps;
	Dictionary inside_step;
	inside_step["name"] = "write_inside";
	inside_step["ran"] = inside_ran;
	inside_step["exit_code"] = inside_exit;
	inside_step["ok"] = inside_ok;
	steps.push_back(inside_step);

	Dictionary outside_step;
	outside_step["name"] = "write_outside";
	outside_step["ran"] = outside_ran;
	outside_step["exit_code"] = outside_exit;
	outside_step["file_exists"] = outside_file;
	outside_step["denied"] = outside_denied;
	steps.push_back(outside_step);

	Dictionary read_step;
	read_step["name"] = "read_inside";
	read_step["ran"] = read_ran;
	read_step["exit_code"] = read_exit;
	read_step["ok"] = read_ok;
	steps.push_back(read_step);

	Dictionary data;
	data["mode"] = sandbox_mode_name(policy.mode);
	data["workspace_root"] = policy.workspace_root;
	data["enforcement"] = sandbox_enforcement_name(enforcement);
	data["steps"] = steps;
	const bool confined = policy.is_confined();
	const bool outside_ok = outside_path.is_empty() || outside_denied;
	bool pass = false;
	if (policy.mode == SANDBOX_MODE_READ_ONLY) {
		// read_only is proven by the write being refused while the read works.
		pass = !inside_ok && outside_ok && read_ok;
	} else if (confined) {
		pass = inside_ok && outside_ok && read_ok;
	} else {
		pass = inside_ok && read_ok;
	}
	data["verdict"] = pass ? "pass" : "fail";

	if (!inside_ran) {
		data["error_code"] = code;
		data["error_message"] = message;
		return ToolResult::failure(code.is_empty() ? "sandbox_probe_failed" : code, message, data);
	}
	if (!pass) {
		data["diagnostic"] = message;
	}
	return ToolResult::success(data);
}

} // namespace agent
