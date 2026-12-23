/**************************************************************************/
/*  exec_tools.cpp                                                        */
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

#include "exec/exec_tools.h"

#include "agent_host.h"
#include "sandbox/sandbox.h"

#include "core/agent_metrics.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/os/thread.h"
#include "core/os/time.h"
#include "core/templates/local_vector.h"
#include "core/tool.h"

#include <atomic>

namespace agent {

namespace {

constexpr int MAX_STDOUT_CHARS = 20000;
constexpr int MAX_STDERR_CHARS = 8000;
// How long one call may hold the main thread before it hands the job back.
// Short commands (echo, a failing script, a quick query) still finish inside
// this window and return exactly as before. A command that outlives it returns
// status="running" with a job_id and the caller polls: waiting inline for the
// whole timeout_sec froze the editor (no frames, no UI, no bridge answers) for
// up to ten minutes per command.
constexpr uint64_t EXEC_FIRST_WAIT_MS = 1500;
constexpr uint64_t EXEC_POLL_WAIT_MS = 1000;
// A finished job keeps its output this long after the last call that touched
// it, so a model that thinks for a while before polling still gets the result;
// a job nobody collects releases its staging directory once the TTL passes.
constexpr uint64_t EXEC_FINISHED_TTL_MS = 120000;
// A spawn that never returns is abandoned after this long, the same bound the
// blocking implementation enforced. The worker thread cannot be interrupted,
// so the job object is deliberately leaked instead of deleted under it.
constexpr uint64_t EXEC_SPAWN_STALL_MS = 120000;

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

// One running or recently finished command. Spawning a confined child is a
// Win32 call that occasionally blocks for tens of seconds (deriving the
// AppContainer SID and granting its staging directory an ACL is not bounded),
// so both the spawn and the wait for the child happen on a worker thread. The
// worker owns every call on the process handle: is_running(), kill(),
// exit_code() and close() are only made there or on the main thread after
// `finished` was published with release semantics, never concurrently.
struct ExecRunJob {
	String id;
	SandboxPolicy policy;
	SandboxTemp temp;
	String command;
	bool windows = false;
	String executable;
	String work_dir;
	int timeout_sec = 60;
	uint64_t started_ms = 0;
	uint64_t deadline_ms = 0;
	// Written by the worker right before `finished` is published.
	uint64_t finished_ms = 0;
	SandboxProcess process;
	SandboxEnforcement enforcement = SANDBOX_ENFORCEMENT_NONE;
	Error start_error = OK;
	// Which step the worker is in, so a stall or a failure names the real stage
	// instead of blaming the spawn for a slow ACL grant.
	String stage = "prepare_temp";
	String launch;
	String spawn_code;
	String spawn_message;
	std::atomic<bool> spawned{ false };
	std::atomic<bool> finished{ false };
	std::atomic<bool> abort{ false };
	std::atomic<bool> timed_out{ false };
	Thread worker;
	// Main thread only: last time a call returned or waited on this job, and
	// whether the slow-command line was already logged.
	uint64_t touched_ms = 0;
	bool slow_logged = false;
};

struct ExecJobRegistry {
	// Main thread only: tools execute on the main thread, and so does the
	// per-frame reap.
	HashMap<String, ExecRunJob *> jobs;
	uint64_t serial = 0;
};

ExecJobRegistry &_exec_registry() {
	static ExecJobRegistry registry;
	return registry;
}

void _exec_run_worker(void *p_user) {
	ExecRunJob *job = static_cast<ExecRunJob *>(p_user);
	// Preparing the staging directory derives an AppContainer SID and grants it an
	// ACL. Both are unbounded Win32 calls (they can block for minutes on a cold
	// profile), so they belong on this worker thread too, not on the main thread.
	String temp_error;
	if (!sandbox_create_temp(job->policy, job->temp, temp_error)) {
		job->start_error = ERR_CANT_CREATE;
		job->spawn_code = "sandbox_preparation_failed";
		job->spawn_message = temp_error;
		job->spawned.store(true, std::memory_order_release);
		job->finished_ms = OS::get_singleton()->get_ticks_msec();
		job->finished.store(true, std::memory_order_release);
		return;
	}
	job->stage = "spawn";
	List<String> args;
	job->launch = _build_launch(job->command, job->temp.path, job->windows);
	args.push_back(job->launch);
	job->start_error = sandbox_spawn(job->policy, job->temp, job->executable, args, job->work_dir,
			job->process, job->spawn_code, job->spawn_message, true);
	job->enforcement = job->process.enforcement;
	job->spawned.store(true, std::memory_order_release);
	// The deadline is enforced here, not only by callers that poll: a job the
	// model never polls again is still killed on time instead of outliving its
	// timeout until the editor closes.
	while (!job->abort.load(std::memory_order_relaxed)) {
		if (!job->process.is_running()) {
			break;
		}
		if (OS::get_singleton()->get_ticks_msec() >= job->deadline_ms) {
			job->timed_out.store(true, std::memory_order_release);
			break;
		}
		OS::get_singleton()->delay_usec(5000);
	}
	if (job->process.is_running() &&
			(job->abort.load(std::memory_order_relaxed) || job->timed_out.load(std::memory_order_relaxed))) {
		job->process.kill();
	}
	job->finished_ms = OS::get_singleton()->get_ticks_msec();
	job->finished.store(true, std::memory_order_release);
}

void _exec_erase(ExecRunJob *p_job) {
	ExecJobRegistry &registry = _exec_registry();
	if (registry.jobs.has(p_job->id)) {
		registry.jobs.erase(p_job->id);
	}
}

// Tears the job down without producing a result: used for finished jobs nobody
// collected.
void _exec_discard(ExecRunJob *p_job) {
	p_job->worker.wait_to_finish();
	_exec_erase(p_job);
	if (p_job->start_error == OK) {
		if (p_job->process.is_running()) {
			p_job->process.kill();
		}
		p_job->process.close();
	}
	sandbox_release_temp(p_job->temp);
	memdelete(p_job);
}

// Collects a finished (or cancelled) job: joins the worker, reads the captured
// streams, releases the staging directory and deletes the job.
ToolResult _exec_collect(ExecRunJob *p_job, bool p_cancelled) {
	p_job->worker.wait_to_finish();
	_exec_erase(p_job);

	const String job_id = p_job->id;
	const String command = p_job->command;
	const String work_dir = p_job->work_dir;
	const String executable = p_job->executable;
	const String launch = p_job->launch;
	const String failed_stage = p_job->stage;
	const SandboxPolicy policy = p_job->policy;
	const SandboxEnforcement enforcement = p_job->enforcement;
	const int timeout_sec = p_job->timeout_sec;
	const uint64_t started_ms = p_job->started_ms;
	const uint64_t finished_ms = p_job->finished_ms;
	const Error start_error = p_job->start_error;
	const String spawn_code = p_job->spawn_code;
	const String spawn_message = p_job->spawn_message;
	const bool timed_out = !p_cancelled && p_job->timed_out.load(std::memory_order_relaxed);

	if (start_error != OK) {
		sandbox_release_temp(p_job->temp);
		memdelete(p_job);
		Dictionary data;
		data["job_id"] = job_id;
		data["command"] = command;
		data["stage"] = failed_stage;
		data["executable"] = executable;
		data["sandbox_mode"] = sandbox_mode_name(policy.mode);
		data["enforcement"] = sandbox_enforcement_name(sandbox_caps().enforcement);
		return ToolResult::failure(spawn_code.is_empty() ? "exec_failed" : spawn_code, spawn_message, data);
	}

	// A killed child needs a moment to be reaped before its exit code means
	// anything; the job object guarantees the whole tree is gone afterwards.
	for (int i = 0; i < 200 && p_job->process.is_running(); i++) {
		OS::get_singleton()->delay_usec(5000);
	}
	const int exit_code = p_job->process.exit_code();
	p_job->process.close();
	// The staging directory and the rendered launch line live on the job; take them
	// off it before the job goes away.
	SandboxTemp temp = p_job->temp;
	memdelete(p_job);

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
	data["job_id"] = job_id;
	data["status"] = p_cancelled ? String("cancelled") : (timed_out ? String("timeout") : String("completed"));
	data["command"] = command;
	data["cwd"] = work_dir;
	data["exit_code"] = reported_code;
	data["stdout"] = stdout_text;
	data["stderr"] = stderr_text;
	data["text"] = text;
	data["timed_out"] = timed_out;
	data["cancelled"] = p_cancelled;
	data["duration_ms"] = int64_t((finished_ms >= started_ms ? finished_ms : started_ms) - started_ms);
	data["sandbox_mode"] = sandbox_mode_name(policy.mode);
	data["enforcement"] = sandbox_enforcement_name(enforcement);
	data["launch"] = executable + " " + launch;

	if (p_cancelled) {
		return ToolResult::failure("cancelled", "the command was cancelled", data);
	}
	if (timed_out) {
		return ToolResult::failure("timeout", vformat("command exceeded its %d s timeout and was killed", timeout_sec), data);
	}
	// A non-zero status is a real result, not a broken tool call: the model needs
	// the captured output to decide what to fix.
	return ToolResult::success(data, warnings);
}

// The job is still running after the inline wait: hand the caller a job id.
ToolResult _exec_running_result(ExecRunJob *p_job) {
	const uint64_t now_ms = OS::get_singleton()->get_ticks_msec();
	Dictionary data;
	data["job_id"] = p_job->id;
	data["status"] = "running";
	data["command"] = p_job->command;
	data["cwd"] = p_job->work_dir;
	data["timeout_sec"] = p_job->timeout_sec;
	data["elapsed_ms"] = int64_t(now_ms - p_job->started_ms);
	data["sandbox_mode"] = sandbox_mode_name(p_job->policy.mode);
	data["note"] = vformat("the command is still running as job %s. Call exec.run again with {\"job_id\": \"%s\"} to wait for its output and exit code; do not start the same command a second time. The job is killed automatically after %d s in total.",
			p_job->id, p_job->id, p_job->timeout_sec);
	ToolResult result = ToolResult::success(data);
	result.message = vformat("command is still running (job %s); poll exec.run with job_id to collect the result", p_job->id);
	return result;
}

// A spawn stuck past EXEC_SPAWN_STALL_MS is abandoned: the worker is still
// inside an uninterruptible Win32 call, so the job object must stay alive for
// it. The job is unlinked from the registry and never freed (same trade-off
// the previous blocking implementation made).
ToolResult _exec_abandon_stalled(ExecRunJob *p_job) {
	_exec_erase(p_job);
	p_job->abort.store(true, std::memory_order_release);
	ERR_PRINT(vformat("exec.run: the sandbox stayed in \"%s\" for %d s; abandoning the command",
			p_job->stage, int(EXEC_SPAWN_STALL_MS / 1000u)));
	Dictionary data;
	data["job_id"] = p_job->id;
	data["command"] = p_job->command;
	data["stage"] = p_job->stage;
	data["sandbox_mode"] = sandbox_mode_name(p_job->policy.mode);
	return ToolResult::failure("sandbox_stalled",
			vformat("the sandbox took too long to %s the command", p_job->stage), data);
}

// Waits up to p_wait_ms on the main thread. Returns true when the job reached
// its end, false when the caller should hand back status="running" (or when
// r_cancelled was set). The main thread only waits here; it never spawns. The
// external bridge keeps answering its liveness probes, otherwise a client
// cannot tell a busy editor from a dead one and gives up on the whole turn.
bool _exec_wait(ExecRunJob *p_job, uint64_t p_wait_ms, ToolContext &p_ctx, bool &r_cancelled) {
	r_cancelled = false;
	const uint64_t until = OS::get_singleton()->get_ticks_msec() + p_wait_ms;
	uint64_t last_pump = 0;
	while (!p_job->finished.load(std::memory_order_acquire)) {
		const uint64_t now_ms = OS::get_singleton()->get_ticks_msec();
		if (p_ctx.is_cancelled()) {
			r_cancelled = true;
			p_job->abort.store(true, std::memory_order_release);
			// _exec_collect joins the worker, which kills the child before exiting.
			return false;
		}
		if (!p_job->spawned.load(std::memory_order_acquire) && now_ms - p_job->started_ms >= EXEC_SPAWN_STALL_MS) {
			return false;
		}
		if (!p_job->slow_logged && now_ms - p_job->started_ms >= 8000) {
			p_job->slow_logged = true;
			print_line("AGENT_EXEC_SLOW elapsed_ms=" + itos(int64_t(now_ms - p_job->started_ms)) +
					" timeout_sec=" + itos(p_job->timeout_sec) +
					" spawned=" + String(p_job->spawned.load() ? "1" : "0") +
					" command=" + p_job->command.substr(0, 120));
		}
		if (p_ctx.host != nullptr && now_ms - last_pump >= 20) {
			last_pump = now_ms;
			p_ctx.host->poll_external_bridge_readonly();
		}
		if (now_ms >= until) {
			return false;
		}
		OS::get_singleton()->delay_usec(2000);
	}
	return true;
}

bool _exec_stalled(const ExecRunJob *p_job) {
	return !p_job->spawned.load(std::memory_order_acquire) &&
			OS::get_singleton()->get_ticks_msec() - p_job->started_ms >= EXEC_SPAWN_STALL_MS;
}

ToolResult _exec_poll_job(const String &p_job_id, ToolContext &p_ctx) {
	ExecJobRegistry &registry = _exec_registry();
	ExecRunJob **slot = registry.jobs.getptr(p_job_id);
	if (slot == nullptr || *slot == nullptr) {
		Dictionary data;
		data["job_id"] = p_job_id;
		data["fix"] = "the job is unknown or its result was already collected or expired; start the command again with exec.run";
		return ToolResult::failure("unknown_job", vformat("no exec job \"%s\" is running or recently finished", p_job_id), data);
	}
	ExecRunJob *job = *slot;
	job->touched_ms = OS::get_singleton()->get_ticks_msec();
	bool cancelled = false;
	const bool done = _exec_wait(job, EXEC_POLL_WAIT_MS, p_ctx, cancelled);
	if (cancelled) {
		return _exec_collect(job, true);
	}
	if (done) {
		return _exec_collect(job, false);
	}
	if (_exec_stalled(job)) {
		return _exec_abandon_stalled(job);
	}
	job->touched_ms = OS::get_singleton()->get_ticks_msec();
	return _exec_running_result(job);
}

} // namespace

ToolResult tool_exec_run(ToolContext &p_ctx) {
	ScopedMetricTimer metric_timer("exec_run_ms");
	// A poll of an already-confirmed job: the command was approved when it
	// started, and waiting on it changes nothing new.
	const String poll_job_id = String(p_ctx.args.get("job_id", "")).strip_edges();
	if (!poll_job_id.is_empty()) {
		return _exec_poll_job(poll_job_id, p_ctx);
	}

	const String command = String(p_ctx.args.get("command", "")).strip_edges();
	const String cwd_arg = String(p_ctx.args.get("cwd", "")).strip_edges();
	const int timeout_sec = CLAMP(int(p_ctx.args.get("timeout_sec", 60)), 1, 600);

	if (command.is_empty()) {
		return ToolResult::failure("bad_args", "command is required unless job_id names a running exec.run job");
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

	const bool windows = _is_windows();
	const String comspec = OS::get_singleton()->get_environment("COMSPEC");
	const String executable = windows ? (comspec.is_empty() ? String("C:/Windows/System32/cmd.exe") : comspec) : String("/bin/sh");

	const uint64_t started = OS::get_singleton()->get_ticks_msec();
	ExecRunJob *job = memnew(ExecRunJob);
	ExecJobRegistry &registry = _exec_registry();
	registry.serial++;
	job->id = vformat("exec-%d-%d", int64_t(OS::get_singleton()->get_ticks_usec()), int64_t(registry.serial));
	job->policy = policy;
	job->command = command;
	job->windows = windows;
	job->executable = executable;
	job->work_dir = work_dir;
	job->timeout_sec = timeout_sec;
	job->started_ms = started;
	job->touched_ms = started;
	job->deadline_ms = started + uint64_t(timeout_sec) * 1000u;
	registry.jobs.insert(job->id, job);
	job->worker.start(_exec_run_worker, job);

	bool cancelled = false;
	const bool done = _exec_wait(job, EXEC_FIRST_WAIT_MS, p_ctx, cancelled);
	if (cancelled) {
		return _exec_collect(job, true);
	}
	if (done) {
		return _exec_collect(job, false);
	}
	if (_exec_stalled(job)) {
		return _exec_abandon_stalled(job);
	}
	job->touched_ms = OS::get_singleton()->get_ticks_msec();
	return _exec_running_result(job);
}

void exec_jobs_reap() {
	ExecJobRegistry &registry = _exec_registry();
	if (registry.jobs.is_empty()) {
		return;
	}
	const uint64_t now_ms = OS::get_singleton()->get_ticks_msec();
	LocalVector<String> expired;
	for (const KeyValue<String, ExecRunJob *> &E : registry.jobs) {
		ExecRunJob *job = E.value;
		if (job == nullptr) {
			continue;
		}
		if (!job->finished.load(std::memory_order_acquire)) {
			continue;
		}
		if (now_ms - job->touched_ms < EXEC_FINISHED_TTL_MS) {
			continue;
		}
		expired.push_back(E.key);
	}
	for (const String &id : expired) {
		ExecRunJob **slot = registry.jobs.getptr(id);
		if (slot == nullptr || *slot == nullptr) {
			continue;
		}
		_exec_discard(*slot);
	}
}

void exec_jobs_cleanup() {
	ExecJobRegistry &registry = _exec_registry();
	LocalVector<ExecRunJob *> jobs;
	for (const KeyValue<String, ExecRunJob *> &E : registry.jobs) {
		if (E.value != nullptr) {
			jobs.push_back(E.value);
		}
	}
	registry.jobs.clear();
	for (ExecRunJob *job : jobs) {
		job->abort.store(true, std::memory_order_release);
		job->worker.wait_to_finish();
		if (job->start_error == OK) {
			if (job->process.is_running()) {
				job->process.kill();
			}
			job->process.close();
		}
		sandbox_release_temp(job->temp);
		memdelete(job);
	}
}

} // namespace agent
