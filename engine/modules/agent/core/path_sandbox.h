#pragma once

#include "core/string/ustring.h"

namespace agent {

struct PathResolution {
	bool ok = false;
	String absolute;
	String logical;
	String error_code;
	String error_message;
};

class PathSandbox {
	String project_root;
	String user_root;

	bool is_inside(const String &p_path, const String &p_root) const;
	bool check_link_components(const String &p_path) const;
	bool has_forbidden_segment(const String &p_relative, bool p_allow_internal) const;

public:
	void init();
	PathResolution resolve(const String &p_path, bool p_allow_internal = false) const;
	String project_root_path() const { return project_root; }
	String user_root_path() const { return user_root; }
	String to_project_relative(const String &p_absolute) const;
};

} // namespace agent
