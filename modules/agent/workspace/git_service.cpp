#include "workspace/git_service.h"

#include "core/errors.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/variant/array.h"
#include "workspace/workspace_util.h"

namespace agent {

namespace {

constexpr int64_t CHECKPOINT_MAX_FILE_BYTES = 16 * 1024 * 1024;
constexpr int CHECKPOINT_MAX_PATHS = 256;
constexpr int CHECKPOINT_MESSAGE_MAX = 200;

struct GitOutput {
	Error err = OK;
	int exit_code = -1;
	String text;
};

GitOutput run_git(const Vector<String> &p_args, bool p_prefix_root, const String &p_root) {
	GitOutput out;
	List<String> args;
	if (p_prefix_root) {
		args.push_back("-C");
		args.push_back(p_root);
	}
	for (int i = 0; i < p_args.size(); i++) {
		args.push_back(p_args[i]);
	}
	const String configured = OS::get_singleton()->get_environment("GIT_EXECUTABLE");
	const String executable = configured.is_empty() ? "git" : configured;
	out.err = OS::get_singleton()->execute(executable, args, &out.text, &out.exit_code, true);
	return out;
}

String normalize_path(const String &p_path) {
	return p_path.replace("\\", "/").simplify_path().to_lower();
}

String trim_hash(const String &p_text) {
	const String text = p_text.strip_edges();
	const int split = text.rfind("\n");
	return split >= 0 ? text.substr(split + 1).strip_edges() : text;
}

String logical_to_relative(const String &p_logical) {
	String relative = p_logical.begins_with("res://") ? p_logical.substr(6) : p_logical;
	while (relative.begins_with("/")) {
		relative = relative.substr(1);
	}
	return relative;
}

Vector<uint8_t> string_to_bytes(const String &p_text) {
	const CharString utf8 = p_text.utf8();
	Vector<uint8_t> bytes;
	bytes.resize(utf8.length());
	if (utf8.length() > 0) {
		memcpy(bytes.ptrw(), utf8.get_data(), utf8.length());
	}
	return bytes;
}

bool remove_tree(const String &p_path) {
	Ref<DirAccess> dir = DirAccess::open(p_path);
	if (dir.is_valid()) {
		const PackedStringArray dirs = dir->get_directories();
		for (int i = 0; i < dirs.size(); i++) {
			const String child = p_path.path_join(dirs[i]);
			if (!dir->is_link(child)) {
				remove_tree(child);
			}
		}
		const PackedStringArray files = dir->get_files();
		for (int i = 0; i < files.size(); i++) {
			dir->remove(files[i]);
		}
	}
	return DirAccess::remove_absolute(p_path) == OK;
}

String failure_text(const GitOutput &p_output) {
	String text = p_output.text.strip_edges();
	if (text.length() > 500) {
		text = text.substr(text.length() - 500);
	}
	return text.is_empty() ? vformat("git exited with code %d", p_output.exit_code) : text;
}

bool repo_ready(const String &p_root, String &r_git_dir, String &r_head, String &r_code, String &r_message) {
	const GitOutput inside = run_git({ "rev-parse", "--is-inside-work-tree" }, true, p_root);
	if (inside.err != OK) {
		r_code = "unsupported";
		r_message = "git executable is not available";
		return false;
	}
	if (inside.exit_code != 0 || inside.text.strip_edges() != "true") {
		r_code = "unsupported";
		r_message = "the project is not inside a git working tree";
		return false;
	}

	const GitOutput top = run_git({ "rev-parse", "--show-toplevel" }, true, p_root);
	if (top.exit_code != 0) {
		r_code = "unsupported";
		r_message = "cannot resolve the git repository root";
		return false;
	}
	if (normalize_path(top.text.strip_edges()) != normalize_path(p_root)) {
		r_code = "unsupported";
		r_message = "the project root is not the git repository root";
		return false;
	}

	const GitOutput git_dir = run_git({ "rev-parse", "--absolute-git-dir" }, true, p_root);
	if (git_dir.exit_code != 0 || git_dir.text.strip_edges().is_empty()) {
		r_code = "unsupported";
		r_message = "cannot resolve the git directory";
		return false;
	}
	r_git_dir = git_dir.text.strip_edges();

	const GitOutput head = run_git({ "rev-parse", "--verify", "HEAD" }, true, p_root);
	if (head.exit_code != 0 || head.text.strip_edges().is_empty()) {
		r_code = "unsupported";
		r_message = "the git repository has no commit to use as a checkpoint base";
		return false;
	}
	r_head = head.text.strip_edges();
	return true;
}

bool is_safe_checkpoint_id(const String &p_id) {
	if (!p_id.begins_with("cp-") || p_id.length() > 96) {
		return false;
	}
	for (int i = 0; i < p_id.length(); i++) {
		const char32_t c = p_id[i];
		const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
				(c >= '0' && c <= '9') || c == '-' || c == '_';
		if (!ok) {
			return false;
		}
	}
	return true;
}

Dictionary conflict_entry(const String &p_path, const String &p_reason, bool p_forced = false) {
	Dictionary d;
	d["path"] = p_path;
	d["reason"] = p_reason;
	if (p_forced) {
		d["forced"] = true;
	}
	return d;
}

} // namespace

void GitService::initialize(const String &p_project_root) {
	root = p_project_root.replace("\\", "/").simplify_path();
	while (root.length() > 1 && root.ends_with("/")) {
		root = root.substr(0, root.length() - 1);
	}
	changed.clear();
	changed_set.clear();
}

void GitService::record_change(const String &p_logical_path) {
	String logical = p_logical_path;
	if (!logical.begins_with("res://")) {
		logical = "res://" + logical.trim_prefix("/");
	}
	if (changed_set.has(logical)) {
		return;
	}
	changed_set.insert(logical);
	changed.push_back(logical);
}

void GitService::_clear_changes(const Vector<String> &p_paths) {
	for (int i = 0; i < p_paths.size(); i++) {
		const String &logical = p_paths[i];
		changed_set.erase(logical);
		for (int j = changed.size() - 1; j >= 0; j--) {
			if (changed[j] == logical) {
				changed.remove_at(j);
				break;
			}
		}
	}
}

ToolResult GitService::checkpoint(const String &p_message, const Vector<String> &p_paths, bool p_dry_run) {
	const String message = p_message.strip_edges();
	if (message.is_empty()) {
		return ToolResult::failure("invalid_params", "message must not be empty");
	}
	if (message.length() > CHECKPOINT_MESSAGE_MAX) {
		Dictionary data;
		data["param"] = "message";
		data["max"] = CHECKPOINT_MESSAGE_MAX;
		return ToolResult::failure("invalid_params", "message is too long", data);
	}

	Vector<String> selected;
	if (p_paths.is_empty()) {
		selected = changed;
	} else {
		HashSet<String> seen;
		for (int i = 0; i < p_paths.size(); i++) {
			const String &logical = p_paths[i];
			if (!changed_set.has(logical)) {
				Dictionary data;
				data["path"] = logical;
				data["reason"] = "path was not changed by this agent session";
				return ToolResult::failure("precondition_failed", "checkpoint only covers agent-changed paths", data);
			}
			if (!seen.has(logical)) {
				seen.insert(logical);
				selected.push_back(logical);
			}
		}
	}
	if (selected.is_empty()) {
		return ToolResult::failure("precondition_failed", "there are no agent changes to checkpoint");
	}
	if (selected.size() > CHECKPOINT_MAX_PATHS) {
		Dictionary data;
		data["count"] = selected.size();
		data["max"] = CHECKPOINT_MAX_PATHS;
		return ToolResult::failure("too_large", "too many paths in one checkpoint", data);
	}

	String git_dir;
	String head;
	String code;
	String message_text;
	if (!repo_ready(root, git_dir, head, code, message_text)) {
		return ToolResult::failure(code, message_text);
	}

	const String raw_id = workspace_util::txn_id();
	String safe_suffix;
	for (int i = 0; i < raw_id.length(); i++) {
		const char32_t c = raw_id[i];
		const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
				(c >= '0' && c <= '9') || c == '-' || c == '_';
		safe_suffix += ok ? String::chr(c) : String("_");
	}
	const String id = "cp-" + safe_suffix + "-" + String::num_uint64(Time::get_singleton()->get_ticks_msec());
	const String ref = "refs/agent/checkpoints/" + id;

	Array files;
	Array entries;
	for (int i = 0; i < selected.size(); i++) {
		const String &logical = selected[i];
		const String relative = logical_to_relative(logical);
		const String absolute = root.path_join(relative);
		const bool exists = FileAccess::exists(absolute);
		Dictionary entry;
		entry["path"] = logical;
		entry["exists"] = exists;
		if (exists) {
			Vector<uint8_t> bytes;
			String read_code;
			String read_message;
			if (!workspace_util::read_file_bytes(absolute, CHECKPOINT_MAX_FILE_BYTES, bytes, read_code, read_message)) {
				Dictionary data;
				data["path"] = logical;
				data["reason"] = read_message;
				return ToolResult::failure(read_code, "cannot snapshot " + logical, data);
			}
			entry["sha256"] = workspace_util::sha256_hex(bytes);
			entry["size"] = int64_t(bytes.size());
		}
		files.push_back(logical);
		entries.push_back(entry);
	}

	Dictionary data;
	data["files"] = files;
	data["message"] = message;
	if (p_dry_run) {
		data["checkpoint_id"] = "";
		data["commit"] = "";
		data["created_at"] = 0;
		data["created"] = false;
		return ToolResult::success(data);
	}

	const String temp_root = root.path_join(".godot/agent/git-tmp").path_join(id);
	if (!workspace_util::make_dir_recursive(temp_root, code, message_text)) {
		return ToolResult::failure(code, message_text);
	}
	const String temp_git = temp_root.path_join(".git");
	Array warnings;
	bool ok = false;
	bool ref_created = false;
	String commit;

	do {
		GitOutput out = run_git({ "init", "--quiet", temp_root }, false, root);
		if (out.exit_code != 0) {
			code = "write_failed";
			message_text = "cannot create the temporary git directory: " + failure_text(out);
			break;
		}

		const String alternates_dir = temp_git.path_join("objects/info");
		if (!workspace_util::make_dir_recursive(alternates_dir, code, message_text)) {
			break;
		}
		const String alternates = git_dir.path_join("objects");
		Vector<uint8_t> alternates_bytes = string_to_bytes(alternates + "\n");
		if (!workspace_util::write_file_bytes(alternates_dir.path_join("alternates"), alternates_bytes, code, message_text)) {
			break;
		}

		const String git_dir_arg = "--git-dir=" + temp_git;
		const String work_tree_arg = "--work-tree=" + root;

		out = run_git({ git_dir_arg, work_tree_arg, "read-tree", head }, false, root);
		if (out.exit_code != 0) {
			code = "write_failed";
			message_text = "cannot seed the temporary index: " + failure_text(out);
			break;
		}

		bool index_ok = true;
		for (int i = 0; i < selected.size(); i++) {
			const String relative = logical_to_relative(selected[i]);
			const String absolute = root.path_join(relative);
			if (FileAccess::exists(absolute)) {
				out = run_git({ git_dir_arg, "hash-object", "-w", "--no-filters", "--", absolute }, false, root);
				if (out.exit_code != 0) {
					code = "write_failed";
					message_text = "cannot hash " + selected[i] + ": " + failure_text(out);
					index_ok = false;
					break;
				}
				const String blob = trim_hash(out.text);
				out = run_git({ git_dir_arg, "update-index", "--add", "--replace", "--cacheinfo", "100644," + blob + "," + relative }, false, root);
				if (out.exit_code != 0) {
					code = "write_failed";
					message_text = "cannot stage " + selected[i] + ": " + failure_text(out);
					index_ok = false;
					break;
				}
			} else {
				out = run_git({ git_dir_arg, "update-index", "--force-remove", "--", relative }, false, root);
				if (out.exit_code != 0) {
					code = "write_failed";
					message_text = "cannot stage deletion of " + selected[i] + ": " + failure_text(out);
					index_ok = false;
					break;
				}
			}
		}
		if (!index_ok) {
			break;
		}

		out = run_git({ git_dir_arg, "write-tree" }, false, root);
		if (out.exit_code != 0) {
			code = "write_failed";
			message_text = "cannot write the checkpoint tree: " + failure_text(out);
			break;
		}
		const String tree = trim_hash(out.text);

		out = run_git({ git_dir_arg, "-c", "user.name=godot-agent", "-c", "user.email=agent@localhost",
							   "commit-tree", tree, "-p", head,
							   "-m", (message.begins_with("[agent]") ? message : "[agent] " + message) },
				false, root);
		if (out.exit_code != 0) {
			code = "write_failed";
			message_text = "cannot create the checkpoint commit: " + failure_text(out);
			break;
		}
		commit = trim_hash(out.text);

		out = run_git({ git_dir_arg, "update-ref", "refs/heads/checkpoint", commit }, false, root);
		if (out.exit_code != 0) {
			code = "write_failed";
			message_text = "cannot create the temporary checkpoint ref: " + failure_text(out);
			break;
		}

		out = run_git({ "fetch", temp_git, "refs/heads/checkpoint:" + ref }, true, root);
		if (out.exit_code != 0) {
			code = "write_failed";
			message_text = "cannot store the checkpoint ref: " + failure_text(out);
			break;
		}

		out = run_git({ "rev-parse", "--verify", ref }, true, root);
		if (out.exit_code != 0 || trim_hash(out.text) != commit) {
			code = "write_failed";
			message_text = "checkpoint ref verification failed";
			break;
		}
		ref_created = true;

		Dictionary meta;
		meta["schema"] = 1;
		meta["id"] = id;
		meta["commit"] = commit;
		meta["message"] = message;
		meta["created_at"] = int64_t(Time::get_singleton()->get_unix_time_from_system() * 1000.0);
		meta["head"] = head;
		meta["paths"] = entries;
		const String meta_dir = root.path_join(".godot/agent/checkpoints");
		if (!workspace_util::make_dir_recursive(meta_dir, code, message_text)) {
			break;
		}
		const String meta_path = meta_dir.path_join(id + ".json");
		Vector<uint8_t> meta_bytes = string_to_bytes(JSON::stringify(meta, "\t", true));
		if (!workspace_util::write_file_bytes(meta_path, meta_bytes, code, message_text)) {
			run_git({ "update-ref", "-d", ref }, true, root);
			break;
		}

		data["checkpoint_id"] = id;
		data["commit"] = commit;
		data["created_at"] = int64_t(meta["created_at"]);
		data["created"] = true;
		ok = true;
	} while (false);

	if (!remove_tree(temp_root)) {
		warnings.push_back("temporary git index could not be removed");
	}
	if (!ok) {
		if (ref_created) {
			run_git({ "update-ref", "-d", ref }, true, root);
		}
		return ToolResult::failure(code.is_empty() ? "write_failed" : code, message_text, data);
	}

	_clear_changes(selected);
	return ToolResult::success(data, warnings);
}

ToolResult GitService::restore(const String &p_checkpoint_id, const Vector<String> &p_paths, bool p_dry_run, bool p_force) {
	if (!is_safe_checkpoint_id(p_checkpoint_id)) {
		Dictionary data;
		data["param"] = "checkpoint_id";
		return ToolResult::failure("invalid_params", "checkpoint_id is not a valid checkpoint id", data);
	}
	if (!p_paths.is_empty() && p_paths.size() > CHECKPOINT_MAX_PATHS) {
		Dictionary data;
		data["count"] = p_paths.size();
		data["max"] = CHECKPOINT_MAX_PATHS;
		return ToolResult::failure("too_large", "too many paths in one restore", data);
	}

	String git_dir;
	String head;
	String code;
	String message_text;
	if (!repo_ready(root, git_dir, head, code, message_text)) {
		return ToolResult::failure(code, message_text);
	}

	const String meta_path = root.path_join(".godot/agent/checkpoints").path_join(p_checkpoint_id + ".json");
	Error meta_error = OK;
	const String meta_text = FileAccess::get_file_as_string(meta_path, &meta_error);
	if (meta_error != OK) {
		Dictionary data;
		data["checkpoint_id"] = p_checkpoint_id;
		return ToolResult::failure("not_found", "checkpoint metadata was not found", data);
	}
	const Variant parsed = JSON::parse_string(meta_text);
	if (parsed.get_type() != Variant::DICTIONARY) {
		return ToolResult::failure("internal", "checkpoint metadata is not a JSON object");
	}
	const Dictionary meta = parsed;
	const String commit = meta.get("commit", "");
	if (commit.is_empty()) {
		return ToolResult::failure("internal", "checkpoint metadata has no commit");
	}

	const String ref = "refs/agent/checkpoints/" + p_checkpoint_id;
	const GitOutput ref_check = run_git({ "rev-parse", "--verify", ref }, true, root);
	if (ref_check.exit_code != 0 || trim_hash(ref_check.text) != commit) {
		Dictionary data;
		data["checkpoint_id"] = p_checkpoint_id;
		return ToolResult::failure("not_found", "checkpoint ref is missing or does not match its metadata", data);
	}

	const Array meta_paths = meta.get("paths", Array());
	Vector<String> order;
	HashMap<String, Dictionary> entries;
	for (int i = 0; i < meta_paths.size(); i++) {
		const Dictionary entry = meta_paths[i];
		const String logical = entry.get("path", "");
		if (logical.is_empty() || entries.has(logical)) {
			continue;
		}
		entries[logical] = entry;
		order.push_back(logical);
	}
	if (entries.is_empty()) {
		return ToolResult::failure("internal", "checkpoint metadata has no paths");
	}

	Vector<String> selected;
	if (p_paths.is_empty()) {
		selected = order;
	} else {
		HashSet<String> seen;
		for (int i = 0; i < p_paths.size(); i++) {
			const String &logical = p_paths[i];
			if (!entries.has(logical)) {
				Dictionary data;
				data["path"] = logical;
				data["checkpoint_id"] = p_checkpoint_id;
				return ToolResult::failure("invalid_params", "path is not part of this checkpoint", data);
			}
			if (!seen.has(logical)) {
				seen.insert(logical);
				selected.push_back(logical);
			}
		}
	}

	struct Plan {
		String logical;
		String relative;
		String absolute;
		bool checkpoint_has_file = false;
		bool current_exists = false;
		Vector<uint8_t> blob;
		Vector<uint8_t> current;
		bool conflict = false;
		String reason;
		String action;
	};
	Vector<Plan> plans;

	for (int i = 0; i < selected.size(); i++) {
		Plan plan;
		plan.logical = selected[i];
		plan.relative = logical_to_relative(plan.logical);
		plan.absolute = root.path_join(plan.relative);

		const GitOutput exists_check = run_git({ "cat-file", "-e", ref + ":" + plan.relative }, true, root);
		plan.checkpoint_has_file = exists_check.exit_code == 0;
		if (plan.checkpoint_has_file) {
			const GitOutput size_out = run_git({ "cat-file", "-s", ref + ":" + plan.relative }, true, root);
			const int64_t size = size_out.exit_code == 0 ? size_out.text.strip_edges().to_int() : -1;
			if (size < 0 || size > CHECKPOINT_MAX_FILE_BYTES) {
				Dictionary data;
				data["path"] = plan.logical;
				data["size"] = size;
				return ToolResult::failure("too_large", "checkpoint file exceeds the restore limit", data);
			}
			const GitOutput blob_out = run_git({ "cat-file", "blob", ref + ":" + plan.relative }, true, root);
			if (blob_out.exit_code != 0) {
				Dictionary data;
				data["path"] = plan.logical;
				return ToolResult::failure("internal", "cannot read checkpoint blob", data);
			}
			plan.blob = string_to_bytes(blob_out.text);
		}

		plan.current_exists = FileAccess::exists(plan.absolute);
		if (plan.current_exists) {
			String read_code;
			String read_message;
			if (!workspace_util::read_file_bytes(plan.absolute, CHECKPOINT_MAX_FILE_BYTES, plan.current, read_code, read_message)) {
				Dictionary data;
				data["path"] = plan.logical;
				data["reason"] = read_message;
				return ToolResult::failure(read_code, "cannot read the current file", data);
			}
		}

		if (plan.checkpoint_has_file) {
			const String blob_sha = workspace_util::sha256_hex(plan.blob);
			const String current_sha = plan.current_exists ? workspace_util::sha256_hex(plan.current) : String();
			if (!plan.current_exists) {
				plan.conflict = true;
				plan.reason = "the file was deleted after the checkpoint";
				plan.action = "restore";
			} else if (blob_sha != current_sha) {
				plan.conflict = true;
				plan.reason = "the file changed after the checkpoint";
				plan.action = "restore";
			} else {
				plan.action = "unchanged";
			}
		} else {
			if (plan.current_exists) {
				plan.conflict = true;
				plan.reason = "the file was created after the checkpoint";
				plan.action = "delete";
			} else {
				plan.action = "unchanged";
			}
		}
		plans.push_back(plan);
	}

	Array conflicts;
	Array restored;
	for (int i = 0; i < plans.size(); i++) {
		if (plans[i].conflict) {
			conflicts.push_back(conflict_entry(plans[i].logical, plans[i].reason, p_force));
		}
		if (plans[i].action != "unchanged") {
			restored.push_back(plans[i].logical);
		}
	}

	Dictionary data;
	data["restored"] = restored;
	data["conflicts"] = conflicts;
	data["applied"] = false;
	data["checkpoint_id"] = p_checkpoint_id;
	if (p_dry_run) {
		return ToolResult::success(data);
	}
	if (!conflicts.is_empty() && !p_force) {
		data["restored"] = Array();
		return ToolResult::failure("conflict", "restore would overwrite files that changed after the checkpoint", data);
	}

	// Keep the pre-restore bytes for a best-effort rollback if a write fails halfway.
	struct UndoEntry {
		String absolute;
		bool existed = false;
		Vector<uint8_t> bytes;
	};
	Vector<UndoEntry> undo;

	for (int i = 0; i < plans.size(); i++) {
		const Plan &plan = plans[i];
		if (plan.action == "unchanged") {
			continue;
		}
		UndoEntry undo_entry;
		undo_entry.absolute = plan.absolute;
		undo_entry.existed = plan.current_exists;
		undo_entry.bytes = plan.current;
		undo.push_back(undo_entry);

		String write_code;
		String write_message;
		bool write_ok = false;
		if (plan.action == "restore") {
			if (!workspace_util::make_dir_recursive(plan.absolute.get_base_dir(), write_code, write_message)) {
				// Fall through to rollback with the error below.
			} else {
				write_ok = workspace_util::write_file_bytes(plan.absolute, plan.blob, write_code, write_message);
			}
		} else {
			write_ok = workspace_util::remove_file(plan.absolute, write_code, write_message);
		}
		if (!write_ok) {
			for (int j = undo.size() - 1; j >= 0; j--) {
				String ignored_code;
				String ignored_message;
				if (undo[j].existed) {
					workspace_util::write_file_bytes(undo[j].absolute, undo[j].bytes, ignored_code, ignored_message);
				} else {
					workspace_util::remove_file(undo[j].absolute, ignored_code, ignored_message);
				}
			}
			Dictionary fail_data;
			fail_data["path"] = plan.logical;
			fail_data["applied"] = false;
			return ToolResult::failure(write_code.is_empty() ? "write_failed" : write_code, write_message, fail_data);
		}
	}

	data["applied"] = true;
	data["forced"] = p_force && !conflicts.is_empty();
	return ToolResult::success(data);
}

ToolResult GitService::status() {
	String git_dir;
	String head;
	String code;
	String message;
	if (!repo_ready(root, git_dir, head, code, message)) {
		return ToolResult::failure(code, message);
	}
	const GitOutput output = run_git({ "status", "--porcelain=v1", "-b" }, true, root);
	if (output.exit_code != 0) {
		return ToolResult::failure("git_failed", failure_text(output));
	}
	Dictionary data;
	String branch;
	int ahead = 0;
	int behind = 0;
	Array entries;
	const PackedStringArray lines = output.text.split("\n");
	for (int i = 0; i < lines.size(); i++) {
		const String line = lines[i].strip_edges(false, true);
		if (line.is_empty()) {
			continue;
		}
		if (line.begins_with("## ")) {
			const String header = line.substr(3);
			if (header.begins_with("No commits yet on ")) {
				branch = header.trim_prefix("No commits yet on ");
			} else {
				const int dots = header.find("...");
				branch = dots >= 0 ? header.substr(0, dots) : header;
				const int ahead_pos = header.find("ahead ");
				if (ahead_pos >= 0) {
					ahead = header.substr(ahead_pos + 6).get_slice(",", 0).to_int();
				}
				const int behind_pos = header.find("behind ");
				if (behind_pos >= 0) {
					behind = header.substr(behind_pos + 7).get_slice(",", 0).to_int();
				}
			}
			continue;
		}
		if (line.length() < 3) {
			continue;
		}
		Dictionary entry;
		entry["index"] = line.substr(0, 1);
		entry["worktree"] = line.substr(1, 1);
		String path = line.substr(3);
		if (path.contains(" -> ")) {
			const PackedStringArray parts = path.split(" -> ");
			entry["original_path"] = parts[0];
			entry["path"] = parts[parts.size() - 1];
		} else {
			entry["path"] = path;
		}
		entries.push_back(entry);
	}
	data["branch"] = branch;
	data["ahead"] = ahead;
	data["behind"] = behind;
	data["entries"] = entries;
	data["clean"] = entries.is_empty();
	data["head"] = head;
	return ToolResult::success(data);
}

ToolResult GitService::diff(const Vector<String> &p_paths, bool p_stat) {
	String git_dir;
	String head;
	String code;
	String message;
	if (!repo_ready(root, git_dir, head, code, message)) {
		return ToolResult::failure(code, message);
	}
	Vector<String> args;
	args.push_back("diff");
	args.push_back("--no-color");
	if (p_stat) {
		args.push_back("--stat");
	}
	if (!p_paths.is_empty()) {
		args.push_back("--");
		for (int i = 0; i < p_paths.size(); i++) {
			args.push_back(logical_to_relative(p_paths[i]));
		}
	}
	const GitOutput output = run_git(args, true, root);
	if (output.exit_code != 0) {
		return ToolResult::failure("git_failed", failure_text(output));
	}
	Dictionary data;
	const int limit = 262144;
	data["diff"] = output.text.length() > limit ? output.text.substr(0, limit) : output.text;
	data["truncated"] = output.text.length() > limit;
	data["bytes"] = output.text.utf8().length();
	data["paths"] = p_paths;
	return ToolResult::success(data);
}

ToolResult GitService::log(int p_limit) {
	String git_dir;
	String head;
	String code;
	String message;
	if (!repo_ready(root, git_dir, head, code, message)) {
		return ToolResult::failure(code, message);
	}
	const int limit = CLAMP(p_limit, 1, 200);
	const GitOutput output = run_git({ "log", "--oneline", "--no-decorate", "-n", itos(limit) }, true, root);
	if (output.exit_code != 0) {
		return ToolResult::failure("git_failed", failure_text(output));
	}
	Array commits;
	const PackedStringArray lines = output.text.split("\n");
	for (int i = 0; i < lines.size(); i++) {
		const String line = lines[i].strip_edges();
		if (line.is_empty()) {
			continue;
		}
		Dictionary item;
		const int space = line.find(" ");
		item["hash"] = space >= 0 ? line.substr(0, space) : line;
		item["subject"] = space >= 0 ? line.substr(space + 1) : String();
		commits.push_back(item);
	}
	Dictionary data;
	data["commits"] = commits;
	data["count"] = commits.size();
	data["head"] = head;
	return ToolResult::success(data);
}

ToolResult GitService::commit(const String &p_message, const Vector<String> &p_paths, bool p_dry_run, bool p_confirmed) {
	const String message = p_message.strip_edges();
	if (message.is_empty()) {
		return ToolResult::failure("invalid_params", "commit message is required");
	}
	if (p_paths.is_empty()) {
		return ToolResult::failure("invalid_params", "commit needs at least one path");
	}
	String git_dir;
	String head;
	String code;
	String repo_message;
	if (!repo_ready(root, git_dir, head, code, repo_message)) {
		return ToolResult::failure(code, repo_message);
	}
	Vector<String> relative;
	for (int i = 0; i < p_paths.size(); i++) {
		relative.push_back(logical_to_relative(p_paths[i]));
	}
	Dictionary data;
	data["paths"] = p_paths;
	data["message"] = message;
	data["head"] = head;
	if (p_dry_run) {
		data["dry_run"] = true;
		data["would_commit"] = true;
		return ToolResult::success(data);
	}
	if (!p_confirmed) {
		data["action"] = "git.commit";
		return ToolResult::failure("confirmation_required", "committing changes requires confirmation", data);
	}
	Vector<String> add_args;
	add_args.push_back("add");
	add_args.push_back("--");
	for (int i = 0; i < relative.size(); i++) {
		add_args.push_back(relative[i]);
	}
	const GitOutput add = run_git(add_args, true, root);
	if (add.exit_code != 0) {
		return ToolResult::failure("git_failed", failure_text(add), data);
	}
	Vector<String> commit_args;
	commit_args.push_back("commit");
	commit_args.push_back("-m");
	commit_args.push_back(message);
	const GitOutput committed = run_git(commit_args, true, root);
	if (committed.exit_code != 0) {
		data["git_output"] = failure_text(committed);
		return ToolResult::failure("git_failed", failure_text(committed), data);
	}
	const GitOutput after = run_git({ "rev-parse", "HEAD" }, true, root);
	data["commit"] = after.text.strip_edges();
	data["committed"] = true;
	data["git_output"] = committed.text.strip_edges();
	return ToolResult::success(data);
}

} // namespace agent
