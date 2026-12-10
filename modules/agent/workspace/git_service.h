#pragma once

#include "core/string/ustring.h"
#include "core/templates/hash_set.h"
#include "core/tool.h"

namespace agent {

// Git checkpoints for files changed by this editor session.
//
// A checkpoint is a dangling commit whose tree is the repository HEAD tree with
// only the agent-changed paths replaced. It is stored under
// refs/agent/checkpoints/<id>; HEAD, the branch and the user's index are never
// touched. Snapshots are written with `git hash-object --no-filters` so the
// restore side gets the exact bytes that were on disk.
class GitService {
public:
	void initialize(const String &p_project_root);

	void record_change(const String &p_logical_path);
	const Vector<String> &changed_paths() const { return changed; }

	ToolResult checkpoint(const String &p_message, const Vector<String> &p_paths, bool p_dry_run);
	ToolResult restore(const String &p_checkpoint_id, const Vector<String> &p_paths, bool p_dry_run, bool p_force);
	ToolResult status();
	ToolResult diff(const Vector<String> &p_paths, bool p_stat);
	ToolResult log(int p_limit);
	ToolResult commit(const String &p_message, const Vector<String> &p_paths, bool p_dry_run, bool p_confirmed);

private:
	String root;
	Vector<String> changed;
	HashSet<String> changed_set;

	void _clear_changes(const Vector<String> &p_paths);
};

} // namespace agent
