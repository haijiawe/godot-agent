#include "exec/exec_tools.h"

#include "agent_host.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/tool.h"
#include "sandbox/sandbox.h"

namespace agent {

namespace {

constexpr int MAX_STDOUT_CHARS = 20000;
constexpr int MAX_STDERR_CHARS = 8000;

bool _is_windows() {
	return OS::get_singleton()->get_name().to_lower().contains("windows");
}

// The child's output is captured through files rather than pipes: the sandbox
// already grants its temp directory to the child's capability SID, and a file
// cannot deadlock the way an unread pipe does when a command writes more output
// than the pipe buffer holds.
// The command runs in a nested interpreter (`cmd /c "…"`, `sh -c '…'`) whose
// stdout/stderr the outer shell redirects into two files. Nesting matters twice:
// a `.cmd`/`.sh` script cannot be executed at all under the restricted token
// ("Access is denied"), and appending `> out 2> err` to a compound command line
// would only be applied to its last segment, so `echo a & echo b 1>&2` would
// collapse into one stream. A nested shell re-parses the whole command, and its
// exit status becomes the outer shell's status, so no status file is needed.
String _build_launch(const String &p_command, const String &p_temp, bool p_windows) {
	if (p_windows) {
		const String dir = p_temp.replace("/", "\\");
		return "/c cmd /c \"" + p_command + "\" > \"" + dir + "\\stdout.txt\" 2> \"" + dir + "\\stderr.txt\"";
	}
	const String quoted = "'" + p_command.replace("'", "'\\''") + "'";
	return "-c sh -c " + quoted + " > \"" + p_temp + "/stdout.txt\" 2> \"" + p_temp + "/stderr.txt\"";
}

String _read_text(const String &p_path, int64_t p_limit, bool &r_exists) {
	r_exists = FileAccess::exists(p_path);
	if (!r_exists) {
		return String();
	}
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::READ);
	if (file.is_null()) {
		return String();
	}
	const int64_t length = file->get_length();
	const int64_t take = MIN<int64_t>(length, p_limit);
	const PackedByteArray bytes = file->get_buffer(take);
	String text = String::utf8(reinterpret_cast<const char *>(bytes.ptr()), bytes.size());
	text = text.replace("\r\n", "\n");
	return text.strip_edges();
}

String _truncate(String &r_text, int p_limit) {
	if (r_text.length() <= p_limit) {
		return String();
	}
	r_text = r_text.substr(0, p_limit) + "\n… [truncated]";
	return vformat("output truncated to %d characters", p_limit);
}

} // namespace

ToolResult tool_exec_run(ToolContext &p_ctx) {
	const String command = String(p_ctx.args.get("command", "")).strip_edges();
	const String cwd_arg = String(p_ctx.args.get("cwd", "")).strip_edges();
	const int timeout_sec = CLAMP(int(p_ctx.args.get("timeout_sec", 60)), 1, 600);

	if (command.is_empty()) {
		return ToolResult::failure("bad_args", "command is required");
	}

	const SandboxPolicy policy = sandbox_policy_from_settings();
	const String root = policy.workspace_root;
	if (root.is_empty()) {
		return ToolResult::failure("no_project", "no project root is open, so there is nowhere to run a command");
	}

	// cwd is confined to the project: an absolute path outside it, or `..`
	// climbing out, would hand the command a working directory the sandbox did
	// not intend to expose.
	String work_dir = root;
	if (!cwd_arg.is_empty()) {
		String candidate = cwd_arg;
		if (!candidate.is_absolute_path() && !candidate.contains(":")) {
			candidate = root.path_join(candidate);
		}
		candidate = candidate.simplify_path();
		if (!sandbox_path_is_within(candidate, root)) {
			Dictionary data;
			data["cwd"] = cwd_arg;
			data["workspace_root"] = root;
			return ToolResult::failure("exec_outside_workspace", vformat("\"%s\" is outside the project sandbox", cwd_arg), data);
		}
		if (!DirAccess::dir_exists_absolute(candidate)) {
			Dictionary data;
			data["cwd"] = candidate;
			return ToolResult::failure("exec_bad_cwd", vformat("working directory \"%s\" does not exist", candidate), data);
		}
		work_dir = candidate;
	}

	SandboxTemp temp;
	String temp_error;
	if (!sandbox_create_temp(policy, temp, temp_error)) {
		Dictionary data;
		data["sandbox_mode"] = sandbox_mode_name(policy.mode);
		return ToolResult::failure("sandbox_preparation_failed", temp_error, data);
	}

	const bool windows = _is_windows();
	const String comspec = OS::get_singleton()->get_environment("COMSPEC");
	const String executable = windows ? (comspec.is_empty() ? String("C:/Windows/System32/cmd.exe") : comspec) : String("/bin/sh");
	// One raw argument: cmd/sh parse their own quotes, pipes and redirections.
	List<String> args;
	const String launch = _build_launch(command, temp.path, windows);
	args.push_back(launch);

	const uint64_t started = Time::get_singleton()->get_ticks_msec();
	SandboxProcess process;
	String spawn_code;
	String spawn_message;
	const Error start_error = sandbox_spawn(policy, temp, executable, args, work_dir, process, spawn_code, spawn_message, true);
	if (start_error != OK) {
		sandbox_release_temp(temp);
		Dictionary data;
		data["command"] = command;
		data["executable"] = executable;
		data["sandbox_mode"] = sandbox_mode_name(policy.mode);
		data["enforcement"] = sandbox_enforcement_name(sandbox_caps().enforcement);
		return ToolResult::failure(spawn_code.is_empty() ? "exec_failed" : spawn_code, spawn_message, data);
	}

	const SandboxEnforcement enforcement = process.enforcement;
	const uint64_t deadline = started + uint64_t(timeout_sec) * 1000u;
	bool timed_out = false;
	bool cancelled = false;
	uint64_t last_pump = started;
	bool logged_slow = false;
	while (process.is_running()) {
		if (p_ctx.is_cancelled()) {
			cancelled = true;
			process.kill();
			break;
		}
		const uint64_t now_ms = Time::get_singleton()->get_ticks_msec();
		if (now_ms >= deadline) {
			timed_out = true;
			process.kill();
			break;
		}
		OS::get_singleton()->delay_usec(5000);
		// The main thread is stuck here for as long as the command runs. Keep the
		// external bridge answering its liveness probes, otherwise a client cannot
		// tell a busy editor from a dead one and gives up on the whole turn.
		if (p_ctx.host != nullptr && now_ms - last_pump >= 20) {
			last_pump = now_ms;
			p_ctx.host->poll_external_bridge_readonly();
		}
		if (!logged_slow && now_ms - started >= 8000) {
			logged_slow = true;
			print_line("AGENT_EXEC_SLOW elapsed_ms=" + itos(int64_t(now_ms - started)) +
					" timeout_sec=" + itos(timeout_sec) + " command=" + command.substr(0, 120));
		}
	}
	// A killed child needs a moment to be reaped before its exit code means
	// anything; the job object guarantees the whole tree is gone afterwards.
	for (int i = 0; i < 200 && process.is_running(); i++) {
		OS::get_singleton()->delay_usec(5000);
	}
	const int exit_code = process.exit_code();
	process.close();

	bool stdout_exists = false;
	bool stderr_exists = false;
	String stdout_text = _read_text(temp.path.path_join("stdout.txt"), 1 << 20, stdout_exists);
	String stderr_text = _read_text(temp.path.path_join("stderr.txt"), 1 << 20, stderr_exists);
	Array warnings;
	const String stdout_truncation = _truncate(stdout_text, MAX_STDOUT_CHARS);
	if (!stdout_truncation.is_empty()) {
		warnings.push_back(stdout_truncation);
	}
	const String stderr_truncation = _truncate(stderr_text, MAX_STDERR_CHARS);
	if (!stderr_truncation.is_empty()) {
		warnings.push_back(stderr_truncation);
	}
	sandbox_release_temp(temp);

	int reported_code = exit_code;

	String text;
	if (!stdout_text.is_empty()) {
		text += stdout_text;
	}
	if (!stderr_text.is_empty()) {
		if (!text.is_empty()) {
			text += "\n";
		}
		text += "[stderr]\n" + stderr_text;
	}
	if (text.is_empty()) {
		text = "(no output)";
	}

	Dictionary data;
	data["command"] = command;
	data["cwd"] = work_dir;
	data["exit_code"] = reported_code;
	data["stdout"] = stdout_text;
	data["stderr"] = stderr_text;
	data["text"] = text;
	data["timed_out"] = timed_out;
	data["cancelled"] = cancelled;
	data["duration_ms"] = int64_t(Time::get_singleton()->get_ticks_msec() - started);
	data["sandbox_mode"] = sandbox_mode_name(policy.mode);
	data["enforcement"] = sandbox_enforcement_name(enforcement);
	data["launch"] = executable + " " + launch;

	if (cancelled) {
		return ToolResult::failure("cancelled", "the command was cancelled", data);
	}
	if (timed_out) {
		return ToolResult::failure("timeout", vformat("command exceeded its %d s timeout and was killed", timeout_sec), data);
	}
	// A non-zero status is a real result, not a broken tool call: the model needs
	// the captured output to decide what to fix.
	return ToolResult::success(data, warnings);
}

} // namespace agent