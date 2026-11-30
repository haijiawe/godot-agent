#include "core/path_sandbox.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/os/os.h"

namespace agent {

static String normalize_root(String p_path) {
	p_path = p_path.replace("\\", "/").simplify_path();
	while (p_path.length() > 1 && p_path.ends_with("/")) {
		p_path = p_path.substr(0, p_path.length() - 1);
	}
	return p_path;
}

void PathSandbox::init() {
	ProjectSettings *settings = ProjectSettings::get_singleton();
	if (settings != nullptr) {
		project_root = normalize_root(settings->globalize_path("res://"));
	}
	if (project_root.is_empty()) {
		project_root = normalize_root(OS::get_singleton()->get_executable_path().get_base_dir());
	}
	user_root = normalize_root(OS::get_singleton()->get_user_data_dir());
}

bool PathSandbox::is_inside(const String &p_path, const String &p_root) const {
	if (p_root.is_empty()) {
		return false;
	}
	const String path = normalize_root(p_path).to_lower();
	const String root = normalize_root(p_root).to_lower();
	return path == root || path.begins_with(root + "/");
}

bool PathSandbox::has_forbidden_segment(const String &p_relative, bool p_allow_internal) const {
	const PackedStringArray parts = p_relative.split("/", false);
	for (int i = 0; i < parts.size(); i++) {
		const String part = parts[i];
		if (part == "." || part == "..") {
			return true;
		}
		if (part == ".git") {
			return true;
		}
		if (part == ".godot") {
			if (!p_allow_internal) {
				return true;
			}
			if (i + 1 >= parts.size() || parts[i + 1] != "agent") {
				return true;
			}
		}
	}
	return false;
}

bool PathSandbox::check_link_components(const String &p_path) const {
	// Godot exposes is_link() but not a portable canonical-path API. Check every
	// existing component; if a link is encountered, refuse instead of guessing
	// where it points. Internal transaction paths are exempt by the caller.
	Ref<DirAccess> da = DirAccess::create(DirAccess::ACCESS_FILESYSTEM);
	if (da.is_null()) {
		return true;
	}
	const String root = normalize_root(project_root);
	String relative = normalize_root(p_path);
	if (relative.begins_with(root)) {
		relative = relative.substr(root.length());
	}
	const PackedStringArray parts = relative.split("/", false);
	String current = root;
	for (int i = 0; i < parts.size(); i++) {
		current = current.path_join(parts[i]);
		if (da->is_link(current)) {
			return false;
		}
	}
	return true;
}

PathResolution PathSandbox::resolve(const String &p_path, bool p_allow_internal) const {
	PathResolution out;
	const String raw = p_path.replace("\\", "/").strip_edges();
	if (raw.is_empty()) {
		out.error_code = "invalid_params";
		out.error_message = "path must not be empty";
		return out;
	}
	if (raw.contains("://") && !raw.begins_with("res://") && !raw.begins_with("user://")) {
		out.error_code = "path_denied";
		out.error_message = "only res:// and user://agent paths are allowed";
		return out;
	}
	if (!raw.begins_with("res://") && !raw.begins_with("user://") &&
			(raw.is_absolute_path() || raw.begins_with("/") || raw.begins_with("\\"))) {
		out.error_code = "path_denied";
		out.error_message = "absolute paths are not allowed";
		return out;
	}

	String relative;
	bool is_user = false;
	if (raw.begins_with("res://")) {
		relative = raw.substr(6);
	} else if (raw.begins_with("user://")) {
		is_user = true;
		relative = raw.substr(7);
		if (!relative.begins_with("agent/")) {
			out.error_code = "path_denied";
			out.error_message = "user:// is restricted to user://agent/";
			return out;
		}
	} else {
		relative = raw;
	}
	relative = relative.simplify_path();
	while (relative.begins_with("/")) {
		relative = relative.substr(1);
	}
	if (relative.is_empty()) {
		out.error_code = "invalid_params";
		out.error_message = "path must name a file";
		return out;
	}
	if (has_forbidden_segment(relative, p_allow_internal)) {
		out.error_code = "path_denied";
		out.error_message = "path escapes the project or touches a protected directory";
		return out;
	}

	const String root = is_user ? user_root : project_root;
	out.absolute = normalize_root(root.path_join(relative));
	if (!is_inside(out.absolute, root)) {
		out.error_code = "path_denied";
		out.error_message = "path escapes its root";
		return out;
	}
	if (!is_user && !check_link_components(out.absolute)) {
		out.error_code = "path_denied";
		out.error_message = "symbolic link/junction escape is not allowed";
		return out;
	}
	out.logical = is_user ? "user://" + relative : "res://" + relative;
	out.ok = true;
	return out;
}

String PathSandbox::to_project_relative(const String &p_absolute) const {
	const String path = normalize_root(p_absolute);
	if (is_inside(path, project_root)) {
		String relative = path.substr(project_root.length());
		while (relative.begins_with("/")) {
			relative = relative.substr(1);
		}
		return relative;
	}
	return path;
}

} // namespace agent
