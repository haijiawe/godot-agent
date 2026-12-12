#pragma once

#include "core/os/os.h"
#include "core/string/ustring.h"
#include "core/templates/list.h"
#include "core/templates/vector.h"
#include "core/typedefs.h"
#include "core/variant/dictionary.h"

namespace agent {

// File-effect policy for confined child processes. Mirrors the three modes the
// reference harness exposes: reads are never restricted at this layer, only
// writes and deletes.
enum SandboxMode {
	SANDBOX_MODE_READ_ONLY,
	SANDBOX_MODE_WORKSPACE_WRITE,
	SANDBOX_MODE_DANGER_FULL_ACCESS,
};

// How completely the active backend governs the effects the mode promises.
// Windows ACL confinement is PARTIAL: NTFS hard links alias the same file
// object across paths, reads stay unrestricted, and trees labeled by other
// AppContainer tools may be unreadable to the restricted token.
enum SandboxEnforcement {
	SANDBOX_ENFORCEMENT_NONE,
	SANDBOX_ENFORCEMENT_PARTIAL,
	SANDBOX_ENFORCEMENT_FULL,
};

const char *sandbox_mode_name(SandboxMode p_mode);
bool sandbox_mode_from_string(const String &p_text, SandboxMode &r_mode);
const char *sandbox_enforcement_name(SandboxEnforcement p_level);

struct SandboxPolicy {
	SandboxMode mode = SANDBOX_MODE_WORKSPACE_WRITE;
	// Absolute, canonicalized workspace root. workspace-write may write under it.
	String workspace_root;
	// Extra directories workspace-write may also write under.
	Vector<String> additional_writable_roots;

	bool is_confined() const { return mode != SANDBOX_MODE_DANGER_FULL_ACCESS; }
	// project.godot and export_presets.cfg decide how the project boots and
	// builds, so they follow the file-write gate rather than a separate one:
	// in read_only they are frozen like everything else on disk.
	bool allows_project_writes() const { return mode != SANDBOX_MODE_READ_ONLY; }
};

struct SandboxCaps {
	bool available = false;
	SandboxEnforcement enforcement = SANDBOX_ENFORCEMENT_NONE;
	String backend = "none";
	String reason;
};

// A private staging directory owned by the sandbox layer. Created before
// spawning so callers can place request files inside it, released after the
// child exits. The path is granted to the child's capability SID.
struct SandboxTemp {
	String path;
	String sid;

	bool is_valid() const { return !path.is_empty(); }
};

// Move-only owner of one confined child. close() is idempotent.
class SandboxProcess {
public:
	SandboxProcess() = default;
	~SandboxProcess();
	SandboxProcess(const SandboxProcess &) = delete;
	SandboxProcess &operator=(const SandboxProcess &) = delete;
	SandboxProcess(SandboxProcess &&p_other) noexcept;
	SandboxProcess &operator=(SandboxProcess &&p_other) noexcept;

	bool is_valid() const { return process_handle != nullptr; }
	bool is_running() const;
	int exit_code() const;
	void kill();
	void close();

	void *process_handle = nullptr;
	void *job_handle = nullptr;
	int64_t pid = 0;
	// Enforcement actually achieved for this child.
	SandboxEnforcement enforcement = SANDBOX_ENFORCEMENT_NONE;
};

SandboxCaps sandbox_caps();
SandboxPolicy sandbox_policy_from_settings();

// Creates the private staging directory and grants it to the policy's
// capability SIDs. Fails when the backend cannot prepare host state.
bool sandbox_create_temp(const SandboxPolicy &p_policy, SandboxTemp &r_temp, String &r_error);
void sandbox_release_temp(SandboxTemp &r_temp);

// Spawns p_executable with p_args under the policy. Returns ERR_UNAVAILABLE
// with code "sandbox_unavailable" when no backend can enforce a confined
// mode: the command is never run unconfined. p_temp may be invalid only for
// DANGER_FULL_ACCESS.
// Creates a confined process. Each entry of p_args is one argv element and is
// quoted with the CRT rules. p_raw_arg splices the single argument verbatim
// instead, which is what a shell entry point needs: cmd / bash commands carry
// their own quotes and redirections, and escaping them for argv breaks them.
Error sandbox_spawn(const SandboxPolicy &p_policy, const SandboxTemp &p_temp,
		const String &p_executable, const List<String> &p_args, const String &p_working_dir,
		SandboxProcess &r_process, String &r_code, String &r_message, bool p_raw_arg = false);

// Path guard for in-process tools. This is a lexically checked boundary with
// a filesystem-identity fallback; it stops accidental escapes, not hostile
// code that already runs in this process.
bool sandbox_path_is_within(const String &p_path, const String &p_root);
// Empty when the path is allowed for the requested effect; otherwise the
// denial reason to surface to the caller.
String sandbox_path_denial(const SandboxPolicy &p_policy, const String &p_path, bool p_for_write);

// How many directory entries point at the same file object. A second name is a
// path the lexical fence cannot see, so the write guard refuses those. Returns
// -1 when the backend cannot answer, 0 for a missing path.
int sandbox_file_link_count(const String &p_path);

// Engine surfaces that are not file writes but still decide how the project
// boots, builds or exports: project settings, autoloads, plugin switches,
// export presets and script or build execution. read_only freezes them, the
// same way it freezes bytes on disk.
const Vector<String> &sandbox_engine_mutations();
bool sandbox_is_engine_mutation(const String &p_tool_name);

// Denial reason when p_tool is frozen under the current policy, empty when the
// call may proceed. Argument-aware because the generic engine tools carry both
// read and write actions behind one name.
String sandbox_engine_denial(const SandboxPolicy &p_policy, const String &p_tool_name, const Dictionary &p_args);

} // namespace agent
