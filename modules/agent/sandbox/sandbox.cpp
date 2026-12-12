#include "sandbox.h"

#include "core/config/project_settings.h"
#include "core/os/os.h"

namespace agent {

const char *sandbox_mode_name(SandboxMode p_mode) {
	switch (p_mode) {
		case SANDBOX_MODE_READ_ONLY:
			return "read_only";
		case SANDBOX_MODE_WORKSPACE_WRITE:
			return "workspace_write";
		case SANDBOX_MODE_DANGER_FULL_ACCESS:
			return "danger_full_access";
	}
	return "workspace_write";
}

bool sandbox_mode_from_string(const String &p_text, SandboxMode &r_mode) {
	const String text = p_text.strip_edges().to_lower();
	if (text == "read_only" || text == "read-only") {
		r_mode = SANDBOX_MODE_READ_ONLY;
		return true;
	}
	if (text == "workspace_write" || text == "workspace-write") {
		r_mode = SANDBOX_MODE_WORKSPACE_WRITE;
		return true;
	}
	if (text == "danger_full_access" || text == "danger-full-access") {
		r_mode = SANDBOX_MODE_DANGER_FULL_ACCESS;
		return true;
	}
	return false;
}

const char *sandbox_enforcement_name(SandboxEnforcement p_level) {
	switch (p_level) {
		case SANDBOX_ENFORCEMENT_NONE:
			return "none";
		case SANDBOX_ENFORCEMENT_PARTIAL:
			return "partial";
		case SANDBOX_ENFORCEMENT_FULL:
			return "full";
	}
	return "none";
}

SandboxProcess::~SandboxProcess() {
	close();
}

SandboxProcess::SandboxProcess(SandboxProcess &&p_other) noexcept {
	process_handle = p_other.process_handle;
	job_handle = p_other.job_handle;
	pid = p_other.pid;
	enforcement = p_other.enforcement;
	p_other.process_handle = nullptr;
	p_other.job_handle = nullptr;
	p_other.pid = 0;
	p_other.enforcement = SANDBOX_ENFORCEMENT_NONE;
}

SandboxProcess &SandboxProcess::operator=(SandboxProcess &&p_other) noexcept {
	if (this != &p_other) {
		close();
		process_handle = p_other.process_handle;
		job_handle = p_other.job_handle;
		pid = p_other.pid;
		enforcement = p_other.enforcement;
		p_other.process_handle = nullptr;
		p_other.job_handle = nullptr;
		p_other.pid = 0;
		p_other.enforcement = SANDBOX_ENFORCEMENT_NONE;
	}
	return *this;
}

SandboxPolicy sandbox_policy_from_settings() {
	SandboxPolicy policy;
	ProjectSettings *settings = ProjectSettings::get_singleton();
	if (!settings) {
		return policy;
	}
	SandboxMode mode = SANDBOX_MODE_WORKSPACE_WRITE;
	const String mode_text = settings->get_setting("agent/sandbox/mode", "workspace_write");
	if (!sandbox_mode_from_string(mode_text, mode)) {
		mode = SANDBOX_MODE_WORKSPACE_WRITE;
	}
	policy.mode = mode;

	String root = settings->get_setting("agent/sandbox/workspace_root", "");
	if (root.is_empty()) {
		root = settings->globalize_path("res://");
	} else {
		root = settings->globalize_path(root);
	}
	policy.workspace_root = root.simplify_path();

	// The editor's own data directory stays writable in workspace_write mode:
	// session overlays, caches and staging live there and are not part of the
	// project tree, so confining them would break the agent rather than fence it.
	if (policy.mode == SANDBOX_MODE_WORKSPACE_WRITE) {
		const String user_root = OS::get_singleton() ? OS::get_singleton()->get_user_data_dir() : String();
		if (!user_root.is_empty()) {
			policy.additional_writable_roots.push_back(user_root.simplify_path());
		}
	}

	const Variant extra = settings->get_setting("agent/sandbox/additional_roots", Array());
	if (extra.get_type() == Variant::ARRAY) {
		const Array roots = extra;
		for (int i = 0; i < roots.size(); i++) {
			const String entry = String(roots[i]).strip_edges();
			if (entry.is_empty()) {
				continue;
			}
			policy.additional_writable_roots.push_back(settings->globalize_path(entry).simplify_path());
		}
	}
	return policy;
}

static String _normalize_for_compare(const String &p_path) {
	if (p_path.is_empty()) {
		return String();
	}
	String path = p_path;
	if (path.is_relative_path()) {
		ProjectSettings *settings = ProjectSettings::get_singleton();
		if (settings) {
			path = settings->globalize_path(path);
		}
	}
	path = path.simplify_path();
#ifdef WINDOWS_ENABLED
	return path.to_lower();
#else
	return path;
#endif
}

bool sandbox_path_is_within(const String &p_path, const String &p_root) {
	const String root = p_root.replace("\\", "/");
	if (root.is_empty()) {
		return false;
	}
	const String path = _normalize_for_compare(p_path).replace("\\", "/");
	const String base = _normalize_for_compare(root).replace("\\", "/");
	if (path == base) {
		return true;
	}
	const String prefix = base.ends_with("/") ? base : base + "/";
	if (path.begins_with(prefix)) {
		return true;
	}
#ifdef WINDOWS_ENABLED
	extern bool sandbox_win32_path_identity_within(const String &p_path, const String &p_root);
	return sandbox_win32_path_identity_within(p_path, p_root);
#else
	return false;
#endif
}

static String _sandbox_alias_denial(const String &p_path) {
	// NTFS hard links and their POSIX equivalent give one file object several
	// paths. The fence is lexical, so a link inside the workspace could alias
	// bytes that live outside it: refuse instead of guessing which name was
	// meant. Directories report a link count too, but only files with more than
	// one name are ambiguous.
	const int links = sandbox_file_link_count(p_path);
	if (links > 1) {
		return vformat("[sandbox: write denied, %s has %d hard links so the same bytes are reachable outside the fence]",
				p_path, links);
	}
	return String();
}

String sandbox_path_denial(const SandboxPolicy &p_policy, const String &p_path, bool p_for_write) {
	if (!p_policy.is_confined()) {
		return String();
	}
	if (p_policy.mode == SANDBOX_MODE_READ_ONLY && p_for_write) {
		return vformat("[sandbox: write denied under read_only mode] %s", p_path);
	}
	if (!p_for_write) {
		return String();
	}
	if (sandbox_path_is_within(p_path, p_policy.workspace_root)) {
		return _sandbox_alias_denial(p_path);
	}
	for (int i = 0; i < p_policy.additional_writable_roots.size(); i++) {
		if (sandbox_path_is_within(p_path, p_policy.additional_writable_roots[i])) {
			return _sandbox_alias_denial(p_path);
		}
	}
	return vformat("[sandbox: write denied under %s mode] %s", sandbox_mode_name(p_policy.mode), p_path);
}

const Vector<String> &sandbox_engine_mutations() {
	// Deliberately a short, named list. Generic engine calls (engine.call,
	// engine.object) are not here because they are also the only deep read
	// channel; sandbox.status reports that gap instead of pretending to close it.
	static const Vector<String> list = []() {
		Vector<String> out;
		out.push_back("project.setting");
		out.push_back("project.input");
		out.push_back("project.autoload");
		out.push_back("project.plugin");
		out.push_back("export.preset");
		out.push_back("export.run");
		out.push_back("script.run");
		out.push_back("engine.build");
		out.push_back("engine.settings");
		return out;
	}();
	return list;
}

bool sandbox_is_engine_mutation(const String &p_tool_name) {
	const Vector<String> &list = sandbox_engine_mutations();
	for (int i = 0; i < list.size(); i++) {
		if (p_tool_name == list[i]) {
			return true;
		}
	}
	return false;
}

static String _engine_action_of(const String &p_tool, const Dictionary &p_args) {
	if (p_args.has("action")) {
		return String(p_args["action"]).strip_edges().to_lower();
	}
	// Mirror each tool's own default: guessing here would reject a call the tool
	// would have run as a read.
	if (p_tool == "project.input" || p_tool == "project.autoload" || p_tool == "project.plugin" ||
			p_tool == "export.preset") {
		return "list";
	}
	if (p_tool == "engine.settings") {
		return "get";
	}
	if (p_tool == "engine.object") {
		return "call";
	}
	if (p_tool == "project.setting") {
		return "set";
	}
	return String();
}

static bool _engine_action_is_read(const String &p_tool, const String &p_action) {
	if (p_tool == "project.input" || p_tool == "project.autoload") {
		return p_action == "list" || p_action == "get";
	}
	if (p_tool == "project.plugin" || p_tool == "export.preset") {
		return p_action == "list";
	}
	if (p_tool == "engine.settings") {
		return p_action == "get" || p_action == "list";
	}
	if (p_tool == "engine.object") {
		return p_action == "list" || p_action == "inspect" || p_action == "get";
	}
	return false;
}

String sandbox_engine_denial(const SandboxPolicy &p_policy, const String &p_tool_name, const Dictionary &p_args) {
	if (p_policy.allows_project_writes()) {
		return String();
	}
	const String action = _engine_action_of(p_tool_name, p_args);
	if (sandbox_is_engine_mutation(p_tool_name)) {
		if (_engine_action_is_read(p_tool_name, action)) {
			return String();
		}
		return vformat("[sandbox: %s action '%s' is frozen in %s mode] reading the same surface stays available through its list/get actions",
				p_tool_name, action, sandbox_mode_name(p_policy.mode));
	}
	// engine.call has no read variant: every call can change state.
	if (p_tool_name == "engine.call") {
		return vformat("[sandbox: engine.call is frozen in %s mode] an engine call carries no read-only contract; inspect state with engine.object action=inspect or action=get",
				sandbox_mode_name(p_policy.mode));
	}
	if (p_tool_name == "engine.object") {
		if (_engine_action_is_read(p_tool_name, action)) {
			return String();
		}
		return vformat("[sandbox: engine.object action '%s' is frozen in %s mode] only list, inspect and get are allowed",
				action, sandbox_mode_name(p_policy.mode));
	}
	return String();
}

#ifndef WINDOWS_ENABLED

int sandbox_file_link_count(const String &p_path) {
	(void)p_path;
	// No backend on this platform, so no identity question can be answered.
	return -1;
}

SandboxCaps sandbox_caps() {
	SandboxCaps caps;
	caps.available = false;
	caps.enforcement = SANDBOX_ENFORCEMENT_NONE;
	caps.backend = "none";
	caps.reason = "the windows-acl sandbox backend is only built on Windows";
	return caps;
}

bool sandbox_create_temp(const SandboxPolicy &p_policy, SandboxTemp &r_temp, String &r_error) {
	(void)p_policy;
	(void)r_temp;
	r_error = "no sandbox backend is available on this platform";
	return false;
}

void sandbox_release_temp(SandboxTemp &r_temp) {
	r_temp.path = String();
	r_temp.sid = String();
}

Error sandbox_spawn(const SandboxPolicy &p_policy, const SandboxTemp &p_temp,
		const String &p_executable, const List<String> &p_args, const String &p_working_dir,
		SandboxProcess &r_process, String &r_code, String &r_message, bool p_raw_arg) {
	(void)p_raw_arg;
	(void)p_policy;
	(void)p_temp;
	(void)p_executable;
	(void)p_args;
	(void)p_working_dir;
	(void)r_process;
	r_code = "sandbox_unavailable";
	r_message = "sandbox mode is requested but no sandbox backend is usable on this host; refusing to run the command unconfined";
	return ERR_UNAVAILABLE;
}

bool SandboxProcess::is_running() const {
	return false;
}

int SandboxProcess::exit_code() const {
	return -1;
}

void SandboxProcess::kill() {}

void SandboxProcess::close() {
	process_handle = nullptr;
	job_handle = nullptr;
	pid = 0;
}

#endif // !WINDOWS_ENABLED

} // namespace agent
