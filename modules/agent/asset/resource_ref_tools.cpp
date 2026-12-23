/**************************************************************************/
/*  resource_ref_tools.cpp                                                */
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

#include "asset/resource_ref_tools.h"

#include "agent_host.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/templates/list.h"

namespace agent {

namespace {

constexpr int ASSET_MAX_FILES = 4000;
constexpr int ASSET_MAX_MATCHES = 500;
constexpr int ASSET_MAX_BACKUPS = 256;
constexpr uint64_t ASSET_MAX_BACKUP_BYTES = 16ull * 1024ull * 1024ull;
constexpr int ASSET_MAX_DEPTH = 32;

struct AssetBackup {
	String path;
	Vector<uint8_t> bytes;
};

struct ReferenceHit {
	String path;
	int line = 0;
	int column = 0;
};

struct DependencyHit {
	String path;
	String via;
	int depth = 0;
};

struct DependencyNode {
	String path;
	int depth = 0;
};

ToolResult asset_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

bool ignored_dir(const String &p_name) {
	return p_name == ".git" || p_name == ".godot" || p_name == "dist" ||
			p_name == "node_modules" || p_name == "__pycache__" || p_name == ".venv";
}

bool text_asset(const String &p_path) {
	const String extension = p_path.get_extension().to_lower();
	// .import and .uid are metadata sidecars owned by an asset: their
	// source_file=/uid= entries mention the asset itself, so counting them as
	// references marks every imported asset (and its own sidecars) as in use.
	return extension == "tscn" || extension == "tres" || extension == "gd" ||
			extension == "gdshader" || extension == "cfg" || extension == "godot" ||
			extension == "json" || extension == "txt" || extension == "md";
}

String logical_to_absolute(ToolContext &p_ctx, const String &p_path, ToolResult &r_failure) {
	const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(p_path);
	if (!resolved.ok) {
		Dictionary data;
		data["path"] = p_path;
		data["reason"] = resolved.error_code;
		r_failure = asset_failure(resolved.error_code, resolved.error_message, data);
		return String();
	}
	return resolved.absolute;
}

bool dependency_asset(const String &p_name) {
	const String extension = p_name.get_extension().to_lower();
	return extension != "import" && extension != "uid" && extension != "tmp" && extension != "log";
}

void collect_asset_files(const String &p_directory, const String &p_relative, Vector<String> &r_out, bool p_text_only, int p_depth = 0) {
	if (p_depth > ASSET_MAX_DEPTH || r_out.size() >= ASSET_MAX_FILES) {
		return;
	}
	Ref<DirAccess> dir = DirAccess::open(p_directory);
	if (dir.is_null()) {
		return;
	}
	dir->list_dir_begin();
	String name = dir->get_next();
	while (!name.is_empty() && r_out.size() < ASSET_MAX_FILES) {
		if (name.begins_with(".")) {
			name = dir->get_next();
			continue;
		}
		const String child_relative = p_relative.is_empty() ? name : p_relative.path_join(name);
		const String child_absolute = p_directory.path_join(name);
		if (dir->current_is_dir()) {
			if (!ignored_dir(name)) {
				collect_asset_files(child_absolute, child_relative, r_out, p_text_only, p_depth + 1);
			}
		} else if (p_text_only ? text_asset(name) : dependency_asset(name)) {
			r_out.push_back(child_absolute.replace("\\", "/"));
		}
		name = dir->get_next();
	}
	dir->list_dir_end();
}

void collect_text_files(const String &p_directory, const String &p_relative, Vector<String> &r_out, int p_depth = 0) {
	collect_asset_files(p_directory, p_relative, r_out, true, p_depth);
}

// Forward dependency walks include binary resources (textures, audio, meshes),
// not just the text assets used by the reverse reference scan. Import sidecars
// and UID files are metadata, not graph nodes.
void collect_dependency_files(const String &p_directory, Vector<String> &r_out, int p_depth = 0) {
	collect_asset_files(p_directory, String(), r_out, false, p_depth);
}

String reference_key(const String &p_target, bool p_directory) {
	return p_directory ? p_target.trim_suffix("/") + "/" : p_target;
}

void find_in_text(const String &p_file, const String &p_key, bool p_directory, Vector<ReferenceHit> &r_hits) {
	if (r_hits.size() >= ASSET_MAX_MATCHES) {
		return;
	}
	Error error = OK;
	const String text = FileAccess::get_file_as_string(p_file, &error);
	if (error != OK) {
		return;
	}
	int from = 0;
	while (r_hits.size() < ASSET_MAX_MATCHES) {
		const int found = text.find(p_key, from);
		if (found < 0) {
			break;
		}
		const int line_start = text.rfind("\n", found);
		const int line = text.substr(0, found).count("\n") + 1;
		const int column = found - line_start;
		ReferenceHit hit;
		hit.path = p_file;
		hit.line = line;
		hit.column = column;
		r_hits.push_back(hit);
		from = found + p_key.length();
	}
}

String relative_to_root(const String &p_root, const String &p_absolute) {
	String path = p_absolute.replace("\\", "/");
	const String root = p_root.replace("\\", "/").trim_suffix("/");
	if (path.begins_with(root)) {
		path = path.substr(root.length());
	}
	if (path.begins_with("/")) {
		path = path.substr(1);
	}
	return path;
}

bool collect_references(const String &p_target, bool p_directory,
		Vector<ReferenceHit> &r_hits, bool &r_truncated) {
	const String root = ProjectSettings::get_singleton()->globalize_path("res://");
	Vector<String> files;
	collect_text_files(root, String(), files);
	const String key = reference_key(p_target, p_directory);
	for (int i = 0; i < files.size() && r_hits.size() < ASSET_MAX_MATCHES; i++) {
		Vector<ReferenceHit> local;
		find_in_text(files[i].replace("\\", "/"), key, p_directory, local);
		for (int j = 0; j < local.size() && r_hits.size() < ASSET_MAX_MATCHES; j++) {
			local.write[j].path = "res://" + relative_to_root(root, files[i]);
			r_hits.push_back(local[j]);
		}
	}
	r_truncated = r_hits.size() >= ASSET_MAX_MATCHES;
	if (files.size() >= ASSET_MAX_FILES) {
		r_truncated = true;
	}
	return true;
}

void dependency_paths(const String &p_path, Vector<String> &r_out) {
	List<String> dependencies;
	ResourceLoader::get_dependencies(p_path, &dependencies, false);
	for (const List<String>::Element *element = dependencies.front(); element != nullptr; element = element->next()) {
		const String dependency = element->get().strip_edges();
		if (!dependency.is_empty()) {
			r_out.push_back(dependency);
		}
	}
}

bool collect_dependencies(const Vector<String> &p_roots, bool p_recursive, int p_depth,
		Vector<DependencyHit> &r_hits, bool &r_truncated) {
	const int max_depth = p_recursive ? p_depth : 1;
	Vector<DependencyNode> queue;
	HashMap<String, bool> queued;
	for (int i = 0; i < p_roots.size(); i++) {
		DependencyNode node;
		node.path = p_roots[i];
		node.depth = 0;
		queue.push_back(node);
		queued[p_roots[i]] = true;
	}
	int cursor = 0;
	while (cursor < queue.size() && r_hits.size() < ASSET_MAX_MATCHES) {
		const DependencyNode node = queue[cursor++];
		if (node.depth >= max_depth) {
			continue;
		}
		Vector<String> direct;
		dependency_paths(node.path, direct);
		for (int i = 0; i < direct.size(); i++) {
			if (r_hits.size() >= ASSET_MAX_MATCHES) {
				r_truncated = true;
				break;
			}
			DependencyHit hit;
			hit.path = direct[i];
			hit.via = node.path;
			hit.depth = node.depth + 1;
			r_hits.push_back(hit);
			if (p_recursive && hit.depth < max_depth && hit.path.begins_with("res://") && !queued.has(hit.path)) {
				DependencyNode next;
				next.path = hit.path;
				next.depth = hit.depth;
				queue.push_back(next);
				queued[hit.path] = true;
			}
		}
	}
	if (r_hits.size() >= ASSET_MAX_MATCHES) {
		r_truncated = true;
	}
	if (p_roots.size() >= ASSET_MAX_FILES) {
		r_truncated = true;
	}
	return true;
}

bool read_backup(const String &p_absolute, Vector<uint8_t> &r_bytes) {
	Error error = OK;
	r_bytes = FileAccess::get_file_as_bytes(p_absolute, &error);
	return error == OK;
}

bool write_backup(const String &p_absolute, const Vector<uint8_t> &p_bytes) {
	Ref<FileAccess> file = FileAccess::open(p_absolute, FileAccess::WRITE);
	if (file.is_null()) {
		return false;
	}
	file->store_buffer(p_bytes.ptr(), p_bytes.size());
	file->close();
	return true;
}

bool write_text(const String &p_absolute, const String &p_text) {
	Ref<FileAccess> file = FileAccess::open(p_absolute, FileAccess::WRITE);
	if (file.is_null()) {
		return false;
	}
	file->store_string(p_text);
	file->close();
	return true;
}

bool delete_path(const String &p_absolute, int p_depth = 0) {
	if (p_depth > ASSET_MAX_DEPTH) {
		return false;
	}
	if (!DirAccess::dir_exists_absolute(p_absolute)) {
		return DirAccess::remove_absolute(p_absolute) == OK;
	}
	Ref<DirAccess> dir = DirAccess::open(p_absolute);
	if (dir.is_null()) {
		return false;
	}
	dir->list_dir_begin();
	Vector<String> children;
	String name = dir->get_next();
	while (!name.is_empty()) {
		if (name != "." && name != "..") {
			children.push_back(name);
		}
		name = dir->get_next();
	}
	dir->list_dir_end();
	for (int i = 0; i < children.size(); i++) {
		if (!delete_path(p_absolute.path_join(children[i]), p_depth + 1)) {
			return false;
		}
	}
	return DirAccess::remove_absolute(p_absolute) == OK;
}

String moved_logical(const String &p_path, const String &p_from, const String &p_to, bool p_directory) {
	if (p_path == p_from) {
		return p_to;
	}
	if (p_directory && p_path.begins_with(p_from + "/")) {
		return p_to + p_path.substr(p_from.length());
	}
	return p_path;
}

void report_references(const Vector<ReferenceHit> &p_hits, Array &r_out) {
	for (int i = 0; i < p_hits.size(); i++) {
		Dictionary item;
		item["path"] = p_hits[i].path;
		item["line"] = p_hits[i].line;
		item["column"] = p_hits[i].column;
		r_out.push_back(item);
	}
}

} // namespace

// G414: "which files does nothing reference" could only be answered one asset at
// a time, so a project's dead weight was invisible. This is one pass: collect
// every res:// token in every text asset, then subtract.
bool shippable_asset(const String &p_name) {
	const String extension = p_name.get_extension().to_lower();
	return extension == "png" || extension == "jpg" || extension == "jpeg" || extension == "webp" ||
			extension == "svg" || extension == "ttf" || extension == "otf" || extension == "woff" ||
			extension == "woff2" || extension == "wav" || extension == "ogg" || extension == "mp3" ||
			extension == "tscn" || extension == "scn" || extension == "tres" || extension == "res" ||
			extension == "gdshader" || extension == "glb" || extension == "gltf" || extension == "obj" ||
			extension == "fbx" || extension == "material" || extension == "mesh" || extension == "anim";
}

void collect_all_assets(const String &p_dir, const String &p_root, Vector<String> &r_out, int p_depth = 0) {
	if (p_depth > ASSET_MAX_DEPTH || r_out.size() >= ASSET_MAX_FILES) {
		return;
	}
	Ref<DirAccess> dir = DirAccess::open(p_dir);
	if (dir.is_null()) {
		return;
	}
	dir->list_dir_begin();
	String name = dir->get_next();
	while (!name.is_empty() && r_out.size() < ASSET_MAX_FILES) {
		if (name == "." || name == ".." || name.begins_with(".")) {
			name = dir->get_next();
			continue;
		}
		const String child = p_dir.path_join(name);
		if (dir->current_is_dir()) {
			if (!ignored_dir(name)) {
				collect_all_assets(child, p_root, r_out, p_depth + 1);
			}
		} else if (shippable_asset(name)) {
			r_out.push_back("res://" + relative_to_root(p_root, child));
		}
		name = dir->get_next();
	}
	dir->list_dir_end();
}

void collect_res_tokens(const String &p_text, HashSet<String> &r_out) {
	int from = 0;
	while (true) {
		const int at = p_text.find("res://", from);
		if (at < 0) {
			break;
		}
		int cursor = at + 6;
		const int length = p_text.length();
		while (cursor < length) {
			const char32_t ch = p_text[cursor];
			const bool stop = ch == '"' || ch == '\'' || ch == '\n' || ch == ')' || ch == ']' ||
					ch == ',' || ch == ' ' || ch == '\t' || ch == ';' || ch == '}';
			if (stop) {
				break;
			}
			cursor++;
		}
		const String token = p_text.substr(at, cursor - at);
		if (token.length() > 6) {
			r_out.insert(token);
		}
		from = cursor > at ? cursor : at + 6;
	}
}

Dictionary scan_orphans(ToolContext &p_ctx) {
	const int limit = CLAMP(p_ctx.args.has("limit") ? int(p_ctx.args["limit"]) : 200, 1, 500);
	const String root = ProjectSettings::get_singleton()->globalize_path("res://");
	Vector<String> text_files;
	collect_text_files(root, String(), text_files);
	HashSet<String> referenced;
	for (int i = 0; i < text_files.size(); i++) {
		Ref<FileAccess> file = FileAccess::open(text_files[i], FileAccess::READ);
		if (file.is_null()) {
			continue;
		}
		collect_res_tokens(file->get_as_utf8_string(), referenced);
	}
	// Entry points are roots by definition: nothing has to reference them.
	if (ProjectSettings::get_singleton()->has_setting("application/run/main_scene")) {
		referenced.insert(String(ProjectSettings::get_singleton()->get_setting("application/run/main_scene")));
	}
	if (ProjectSettings::get_singleton()->has_setting("application/config/icon")) {
		referenced.insert(String(ProjectSettings::get_singleton()->get_setting("application/config/icon")));
	}
	const String autoload_prefix = "autoload/";
	List<PropertyInfo> properties;
	ProjectSettings::get_singleton()->get_property_list(&properties);
	Array autoloads;
	for (const PropertyInfo &info : properties) {
		if (!String(info.name).begins_with(autoload_prefix)) {
			continue;
		}
		const String value = String(ProjectSettings::get_singleton()->get_setting(info.name));
		const String script = value.trim_prefix("*");
		if (!script.is_empty()) {
			referenced.insert(script);
			autoloads.push_back(String(info.name).trim_prefix(autoload_prefix));
		}
	}

	Vector<String> assets;
	collect_all_assets(root, root, assets);
	Array orphans;
	int64_t orphan_bytes = 0;
	for (int i = 0; i < assets.size(); i++) {
		if (referenced.has(assets[i]) || orphans.size() >= limit) {
			continue;
		}
		Dictionary item;
		item["path"] = assets[i];
		const String absolute = root.path_join(assets[i].trim_prefix("res://"));
		Ref<FileAccess> file = FileAccess::open(absolute, FileAccess::READ);
		const int64_t bytes = file.is_valid() ? int64_t(file->get_length()) : 0;
		item["bytes"] = bytes;
		orphan_bytes += bytes;
		orphans.push_back(item);
	}
	for (int i = 0; i < orphans.size(); i++) {
		for (int j = i + 1; j < orphans.size(); j++) {
			if (int64_t(Dictionary(orphans[j]).get("bytes", 0)) > int64_t(Dictionary(orphans[i]).get("bytes", 0))) {
				const Variant swap = orphans[i];
				orphans[i] = orphans[j];
				orphans[j] = swap;
			}
		}
	}
	Dictionary data;
	data["action"] = "orphans";
	data["assets_scanned"] = assets.size();
	data["text_files_scanned"] = text_files.size();
	data["referenced_paths"] = referenced.size();
	data["orphans"] = orphans;
	data["orphan_count"] = orphans.size();
	data["orphan_bytes"] = orphan_bytes;
	data["truncated"] = orphans.size() >= limit || assets.size() >= ASSET_MAX_FILES;
	data["caveat"] = "A path built at runtime (string concatenation, a data file that is not text) is invisible to this scan: check an orphan with direction=users before deleting it.";
	if (!orphans.is_empty()) {
		data["fix"] = "Confirm with resource.references direction=users path=<orphan>, then resource.delete.";
	}
	return data;
}

ToolResult tool_resource_references(ToolContext &p_ctx) {
	const String action = String(p_ctx.args.get("action", "query")).strip_edges().to_lower();
	if (action == "orphans") {
		return ToolResult::success(scan_orphans(p_ctx));
	}
	const String path = String(p_ctx.args.get("path", "")).strip_edges();
	if (path.is_empty()) {
		return asset_failure("precondition_failed", "path is required");
	}
	const String direction = p_ctx.args.has("direction")
			? String(p_ctx.args["direction"]).strip_edges().to_lower()
			: String("users");
	if (direction != "users" && direction != "dependencies") {
		Dictionary data;
		data["direction"] = direction;
		data["allowed"] = Array{ "users", "dependencies" };
		return asset_failure("invalid_params", "direction must be users or dependencies", data);
	}
	bool recursive = p_ctx.args.has("recursive") ? bool(p_ctx.args["recursive"]) : false;
	const int depth = CLAMP(p_ctx.args.has("depth") ? int(p_ctx.args["depth"]) : 1, 1, 8);
	ToolResult failure;
	String absolute;
	const String project_root = ProjectSettings::get_singleton()->globalize_path("res://");
	const bool project_wide = direction == "dependencies" && (path == "res://" || path == "res:///" || path == ".");
	if (project_wide) {
		absolute = project_root;
	} else {
		absolute = logical_to_absolute(p_ctx, path, failure);
		if (failure.code != "ok") {
			return failure;
		}
	}
	if (!DirAccess::dir_exists_absolute(absolute) && !FileAccess::exists(absolute)) {
		return asset_failure("not_found", "asset does not exist");
	}
	const bool directory = DirAccess::dir_exists_absolute(absolute);
	if (direction == "dependencies") {
		const String root = project_root;
		Vector<String> roots;
		if (directory) {
			collect_dependency_files(absolute, roots);
			for (int i = 0; i < roots.size(); i++) {
				roots.write[i] = "res://" + relative_to_root(root, roots[i]);
			}
		} else {
			roots.push_back("res://" + relative_to_root(root, absolute));
		}
		Vector<DependencyHit> hits;
		bool truncated = false;
		collect_dependencies(roots, recursive, depth, hits, truncated);
		Array dependencies;
		for (int i = 0; i < hits.size(); i++) {
			Dictionary item;
			item["path"] = hits[i].path;
			item["via"] = hits[i].via;
			item["depth"] = hits[i].depth;
			dependencies.push_back(item);
		}
		Dictionary data;
		data["path"] = path;
		data["directory"] = directory;
		data["direction"] = direction;
		data["recursive"] = recursive;
		data["depth"] = recursive ? depth : 1;
		data["dependencies"] = dependencies;
		data["count"] = dependencies.size();
		data["truncated"] = truncated;
		return ToolResult::success(data);
	}
	Vector<ReferenceHit> hits;
	bool truncated = false;
	collect_references(path.trim_suffix("/"), directory, hits, truncated);
	Dictionary data;
	data["path"] = path;
	data["directory"] = directory;
	data["direction"] = direction;
	Array references;
	report_references(hits, references);
	data["references"] = references;
	data["count"] = references.size();
	data["truncated"] = truncated;
	return ToolResult::success(data);
}

ToolResult tool_resource_relocate(ToolContext &p_ctx) {
	const String from = String(p_ctx.args.get("from", "")).strip_edges();
	const String to = String(p_ctx.args.get("to", "")).strip_edges();
	if (from.is_empty() || to.is_empty()) {
		return asset_failure("precondition_failed", "from and to are required");
	}
	if (from == to) {
		return asset_failure("invalid_params", "from and to must differ");
	}
	ToolResult failure;
	const String from_absolute = logical_to_absolute(p_ctx, from, failure);
	if (failure.code != "ok") {
		return failure;
	}
	const String to_absolute = logical_to_absolute(p_ctx, to, failure);
	if (failure.code != "ok") {
		return failure;
	}
	const bool directory = DirAccess::dir_exists_absolute(from_absolute);
	if (!directory && !FileAccess::exists(from_absolute)) {
		return asset_failure("not_found", "source asset does not exist");
	}
	if (DirAccess::dir_exists_absolute(to_absolute) || FileAccess::exists(to_absolute)) {
		return asset_failure("already_exists", "target asset already exists");
	}
	const bool update_references = p_ctx.args.has("update_references") ? bool(p_ctx.args["update_references"]) : true;
	const bool force = p_ctx.args.has("force") ? bool(p_ctx.args["force"]) : false;
	Vector<ReferenceHit> hits;
	bool truncated = false;
	collect_references(from.trim_suffix("/"), directory, hits, truncated);
	Dictionary data;
	data["from"] = from;
	data["to"] = to;
	data["directory"] = directory;
	Array references;
	report_references(hits, references);
	data["references"] = references;
	data["reference_count"] = references.size();
	data["truncated"] = truncated;
	data["update_references"] = update_references;
	if (!hits.is_empty() && !update_references && !force) {
		data["reason"] = "references_exist";
		data["fix"] = "set update_references=true or force=true after reviewing the references";
		return asset_failure("references_exist", "asset is referenced; refusing to move without rewriting references", data);
	}
	if (p_ctx.dry_run) {
		return ToolResult::success(data);
	}
	const String from_root = from.trim_suffix("/");
	const String to_root = to.trim_suffix("/");
	Vector<AssetBackup> backups;
	uint64_t backup_bytes = 0;
	if (update_references) {
		HashMap<String, int> seen;
		for (int i = 0; i < hits.size(); i++) {
			if (seen.has(hits[i].path)) {
				continue;
			}
			if (backups.size() >= ASSET_MAX_BACKUPS) {
				return asset_failure("too_large", "too many files reference this asset");
			}
			const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(hits[i].path);
			if (!resolved.ok) {
				continue;
			}
			AssetBackup backup;
			backup.path = hits[i].path;
			if (!read_backup(resolved.absolute, backup.bytes)) {
				return asset_failure("read_failed", "cannot back up reference file " + hits[i].path);
			}
			backup_bytes += backup.bytes.size();
			if (backup_bytes > ASSET_MAX_BACKUP_BYTES) {
				return asset_failure("too_large", "reference rewrite exceeds the backup budget");
			}
			seen[hits[i].path] = 1;
			backups.push_back(backup);
		}
	}
	const Error made = DirAccess::make_dir_recursive_absolute(to_absolute.get_base_dir());
	if (made != OK && made != ERR_ALREADY_EXISTS) {
		return asset_failure("write_failed", "cannot create target directory");
	}
	const Error moved = DirAccess::rename_absolute(from_absolute, to_absolute);
	if (moved != OK) {
		return asset_failure("write_failed", "cannot move asset");
	}
	const String key = reference_key(from_root, directory);
	const String replacement = reference_key(to_root, directory);
	for (int i = 0; i < backups.size(); i++) {
		const String new_logical = moved_logical(backups[i].path, from_root, to_root, directory);
		const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(new_logical);
		if (!resolved.ok) {
			continue;
		}
		Error error = OK;
		const String text = FileAccess::get_file_as_string(resolved.absolute, &error);
		if (error != OK) {
			continue;
		}
		const String rewritten = text.replace(key, replacement);
		if (rewritten == text) {
			continue;
		}
		if (!write_text(resolved.absolute, rewritten)) {
			for (int j = 0; j <= i; j++) {
				const String old_logical = moved_logical(backups[j].path, from_root, to_root, directory);
				const PathResolution old_resolved = p_ctx.host->get_path_sandbox().resolve(old_logical);
				if (old_resolved.ok) {
					write_backup(old_resolved.absolute, backups[j].bytes);
				}
			}
			DirAccess::rename_absolute(to_absolute, from_absolute);
			return asset_failure("write_failed", "cannot rewrite references; rolled back");
		}
	}
	if (!directory) {
		const String from_uid = from_absolute + ".uid";
		if (FileAccess::exists(from_uid)) {
			DirAccess::rename_absolute(from_uid, to_absolute + ".uid");
		}
		const String from_import = from_absolute + ".import";
		if (FileAccess::exists(from_import)) {
			DirAccess::rename_absolute(from_import, to_absolute + ".import");
		}
	}
	data["moved"] = true;
	data["rewritten_files"] = backups.size();
	return ToolResult::success(data);
}

ToolResult tool_resource_delete(ToolContext &p_ctx) {
	const String path = String(p_ctx.args.get("path", "")).strip_edges();
	if (path.is_empty()) {
		return asset_failure("precondition_failed", "path is required");
	}
	ToolResult failure;
	const String absolute = logical_to_absolute(p_ctx, path, failure);
	if (failure.code != "ok") {
		return failure;
	}
	const bool directory = DirAccess::dir_exists_absolute(absolute);
	if (!directory && !FileAccess::exists(absolute)) {
		return asset_failure("not_found", "asset does not exist");
	}
	const bool force = p_ctx.args.has("force") ? bool(p_ctx.args["force"]) : false;
	Vector<ReferenceHit> hits;
	bool truncated = false;
	collect_references(path.trim_suffix("/"), directory, hits, truncated);
	Dictionary data;
	data["path"] = path;
	data["directory"] = directory;
	Array references;
	report_references(hits, references);
	data["references"] = references;
	data["reference_count"] = references.size();
	data["truncated"] = truncated;
	if (!hits.is_empty() && !force) {
		data["reason"] = "references_exist";
		data["fix"] = "remove the references first, or force=true after reviewing them";
		return asset_failure("references_exist", "asset is still referenced", data);
	}
	if (p_ctx.dry_run) {
		return ToolResult::success(data);
	}
	if (!delete_path(absolute)) {
		return asset_failure("write_failed", "cannot delete asset");
	}
	data["deleted"] = true;
	return ToolResult::success(data);
}

} // namespace agent
