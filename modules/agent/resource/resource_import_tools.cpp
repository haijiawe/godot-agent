#include "resource/resource_tools.h"

#include "agent_host.h"
#include "core/errors.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "resource/resource_import.h"

#ifdef TOOLS_ENABLED
#include "core/io/config_file.h"
#include "core/io/resource_importer.h"
#include "editor/file_system/editor_file_system.h"
#endif

namespace agent {

namespace {

constexpr int RESOURCE_BULK_IMPORT_PATH_THRESHOLD = 8;
constexpr int RESOURCE_IMPORT_ALL_MAX = 20000;
constexpr int RESOURCE_IMPORT_ALL_DEFAULT = 2000;

ToolResult import_failure(const String &p_code, const String &p_message, const Dictionary &p_data) {
	return ToolResult::failure(p_code, p_message, p_data);
}

#ifdef TOOLS_ENABLED
// G293: a model that just wrote res://breakout/art/*.png passes the directory
// ("import everything in here"), not ten file paths. Walking DirAccess instead
// of EditorFileSystemDirectory matters: the editor scan has not seen files that
// were written one step ago (AGENTS 7.49), and the very next call is the import.
bool expand_importable_dir(const String &p_absolute, const String &p_logical, int p_limit,
		Vector<String> &r_paths, bool &r_truncated) {
	ResourceFormatImporter *importer = ResourceFormatImporter::get_singleton();
	if (importer == nullptr) {
		return false;
	}
	Ref<DirAccess> dir = DirAccess::open(p_absolute);
	if (dir.is_null()) {
		return false;
	}
	dir->list_dir_begin();
	String entry = dir->get_next();
	while (!entry.is_empty()) {
		if (entry != "." && entry != "..") {
			const String absolute = p_absolute.path_join(entry);
			const String logical = p_logical.path_join(entry);
			if (dir->current_is_dir()) {
				if (expand_importable_dir(absolute, logical, p_limit, r_paths, r_truncated)) {
					// nested expansion handled below
				}
				if (r_truncated) {
					dir->list_dir_end();
					return true;
				}
			} else if (importer->get_importer_by_file(logical).is_valid()) {
				if (int(r_paths.size()) >= p_limit) {
					r_truncated = true;
					dir->list_dir_end();
					return true;
				}
				r_paths.push_back(logical);
			}
		}
		entry = dir->get_next();
	}
	dir->list_dir_end();
	return true;
}
#endif

bool read_import_paths(ToolContext &p_ctx, Vector<String> &r_paths, ToolResult &r_failure) {
	bool expanded_truncated = false;
	const Dictionary &args = p_ctx.args;
	if (!args.has("paths") || args["paths"].get_type() != Variant::ARRAY) {
		Dictionary data;
		data["param"] = "paths";
		data["expected"] = "array of strings";
		r_failure = import_failure(err::INVALID_PARAMS, "paths must be an array", data);
		return false;
	}
	const Array raw = args["paths"];
	if (raw.is_empty()) {
		Dictionary data;
		data["param"] = "paths";
		r_failure = import_failure(err::INVALID_PARAMS, "paths must not be empty", data);
		return false;
	}
	if (raw.size() > ResourceImportQueue::kMaxPathsPerTask) {
		Dictionary data;
		data["count"] = raw.size();
		data["max"] = ResourceImportQueue::kMaxPathsPerTask;
		r_failure = import_failure(err::TOO_LARGE, "too many paths in one import task", data);
		return false;
	}

	for (int i = 0; i < raw.size(); i++) {
		if (raw[i].get_type() != Variant::STRING) {
			Dictionary data;
			data["param"] = "paths";
			data["index"] = i;
			data["expected"] = "string";
			data["got"] = Variant::get_type_name(raw[i].get_type());
			r_failure = import_failure(err::INVALID_PARAMS, "paths entries must be strings", data);
			return false;
		}
		const String path = raw[i];
		const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
		if (!resolved.ok) {
			Dictionary data;
			data["path"] = path;
			data["index"] = i;
			data["reason"] = resolved.error_message;
			r_failure = import_failure(resolved.error_code, "import path is not allowed", data);
			return false;
		}
		if (!resolved.logical.begins_with("res://")) {
			Dictionary data;
			data["path"] = resolved.logical;
			data["index"] = i;
			data["fix"] = "resource.import only accepts source files under res://";
			r_failure = import_failure(err::PATH_DENIED, "import path must be inside the project", data);
			return false;
		}
		if (!FileAccess::exists(resolved.absolute)) {
			if (DirAccess::dir_exists_absolute(resolved.absolute)) {
#ifdef TOOLS_ENABLED
				const int before = int(r_paths.size());
				bool truncated = false;
				expand_importable_dir(resolved.absolute, resolved.logical,
						ResourceImportQueue::kMaxPathsPerTask, r_paths, truncated);
				if (int(r_paths.size()) == before) {
					Dictionary data;
					data["path"] = resolved.logical;
					data["index"] = i;
					data["fix"] = TTR("This directory has no importable source files (png/svg/wav/ogg/ttf, etc.); write files first and retry");
					r_failure = import_failure(err::NOT_FOUND, "import directory holds no importable source", data);
					return false;
				}
				if (truncated) {
					expanded_truncated = true;
				}
				continue;
#else
				r_failure = import_failure(err::UNSUPPORTED, "resource import requires an editor build", Dictionary());
				return false;
#endif
			}
			Dictionary data;
			data["path"] = resolved.logical;
			data["index"] = i;
			data["fix"] = TTR("This path is neither a file nor a directory; write it with workspace.write first, then import");
			r_failure = import_failure(err::NOT_FOUND, "import source path does not exist", data);
			return false;
		}
#ifdef TOOLS_ENABLED
		ResourceFormatImporter *importer = ResourceFormatImporter::get_singleton();
		if (importer == nullptr) {
			r_failure = import_failure(err::UNSUPPORTED, "resource import requires an editor build", Dictionary());
			return false;
		}
		if (importer->get_importer_by_file(resolved.logical).is_null()) {
			Dictionary data;
			data["path"] = resolved.logical;
			data["index"] = i;
			data["fix"] = "only source files with a registered ResourceImporter can be imported";
			r_failure = import_failure(err::UNSUPPORTED, "no importer recognizes this file", data);
			return false;
		}
#else
		r_failure = import_failure(err::UNSUPPORTED, "resource import requires an editor build", Dictionary());
		return false;
#endif
		r_paths.push_back(resolved.logical);
	}
	if (expanded_truncated) {
		Dictionary data;
		data["max"] = ResourceImportQueue::kMaxPathsPerTask;
		data["fix"] = TTR("The directory has more importable files than a single task allows: pass subdirectories in batches, or use all=true to scan the whole project");
		r_failure = import_failure(err::TOO_LARGE, "directory holds more importable files than one task allows", data);
		return false;
	}
	return true;
}

Array paths_to_array(const Vector<String> &p_paths) {
	Array out;
	for (const String &path : p_paths) {
		out.push_back(path);
	}
	return out;
}

Array paths_preview(const Vector<String> &p_paths, int p_limit = 20) {
	Array out;
	const int count = MIN(p_limit, int(p_paths.size()));
	for (int i = 0; i < count; i++) {
		out.push_back(p_paths[i]);
	}
	return out;
}

#ifdef TOOLS_ENABLED
// Collect source files that have a real ResourceImporter. Do not gate on
// EditorFileSystemDirectory::get_file_import_is_valid(): it is also true for
// scenes and logs, and it can be false for a source file while the editor is
// rescanning. ResourceFormatImporter is the authoritative filter (AGENTS 7.48).
void collect_importable_files(EditorFileSystemDirectory *p_dir, int p_limit, Vector<String> &r_paths, bool &r_truncated) {
	if (p_dir == nullptr || r_truncated) {
		return;
	}
	ResourceFormatImporter *importer = ResourceFormatImporter::get_singleton();
	if (importer == nullptr) {
		return;
	}
	for (int i = 0; i < p_dir->get_file_count(); i++) {
		const String path = p_dir->get_file_path(i);
		if (importer->get_importer_by_file(path).is_null()) {
			continue;
		}
		if (int(r_paths.size()) >= p_limit) {
			r_truncated = true;
			return;
		}
		r_paths.push_back(path);
	}
	for (int i = 0; i < p_dir->get_subdir_count(); i++) {
		collect_importable_files(p_dir->get_subdir(i), p_limit, r_paths, r_truncated);
		if (r_truncated) {
			return;
		}
	}
}
#endif

} // namespace

static ToolResult _resource_import(ToolContext &p_ctx) {
	const Dictionary &args = p_ctx.args;
	bool all = false;
	if (args.has("all")) {
		if (args["all"].get_type() != Variant::BOOL) {
			Dictionary data;
			data["param"] = "all";
			data["expected"] = "bool";
			return import_failure(err::INVALID_PARAMS, "all must be a bool", data);
		}
		all = bool(args["all"]);
	}
	if (all) {
		if (args.has("paths")) {
			Dictionary data;
			data["param"] = "paths";
			data["conflict"] = "all";
			data["fix"] = "omit paths when all=true; or set all=false to import explicit paths";
			return import_failure(err::INVALID_PARAMS, "all and paths cannot be used together", data);
		}
		if (args.has("async") && (args["async"].get_type() != Variant::BOOL || !bool(args["async"]))) {
			Dictionary data;
			data["param"] = "async";
			data["fix"] = "all=true always runs as an async task; omit async or set it to true";
			return import_failure(err::INVALID_PARAMS, "all=true cannot run synchronously", data);
		}
		int limit = RESOURCE_IMPORT_ALL_DEFAULT;
		if (args.has("limit")) {
			if (args["limit"].get_type() != Variant::INT) {
				Dictionary data;
				data["param"] = "limit";
				data["expected"] = "int";
				return import_failure(err::INVALID_PARAMS, "limit must be an int", data);
			}
			limit = int(args["limit"]);
			if (limit < 1 || limit > RESOURCE_IMPORT_ALL_MAX) {
				Dictionary data;
				data["param"] = "limit";
				data["min"] = 1;
				data["max"] = RESOURCE_IMPORT_ALL_MAX;
				data["got"] = limit;
				return import_failure(err::INVALID_PARAMS, "limit is out of range", data);
			}
		}

		Vector<String> paths;
		bool truncated = false;
#ifdef TOOLS_ENABLED
		EditorFileSystem *file_system = EditorFileSystem::get_singleton();
		if (file_system == nullptr || file_system->get_filesystem() == nullptr) {
			Dictionary data;
			data["fix"] = "wait for the editor filesystem scan to finish, then retry";
			return import_failure(err::PRECONDITION_FAILED, "editor filesystem is not ready", data);
		}
		if (file_system->is_scanning()) {
			Dictionary data;
			data["scanning"] = true;
			data["progress"] = file_system->get_scanning_progress();
			data["fix"] = "wait for the editor filesystem scan to finish, then retry";
			return import_failure(err::PRECONDITION_FAILED, "editor filesystem is still scanning", data);
		}
		collect_importable_files(file_system->get_filesystem(), limit, paths, truncated);
#else
		{
			Dictionary data;
			data["fix"] = "run the editor build; resource import is unavailable in template builds";
			return import_failure(err::UNSUPPORTED, "project-wide import requires an editor build", data);
		}
#endif

		if (p_ctx.dry_run) {
			Dictionary data;
			data["count"] = int(paths.size());
			data["limit"] = limit;
			data["limit_reached"] = truncated;
			data["would_reimport"] = paths_preview(paths);
			data["truncated_preview"] = paths.size() > 20;
			data["applied"] = false;
			data["dry_run"] = true;
			data["async"] = true;
			return ToolResult::success(data);
		}
		if (paths.is_empty()) {
			Dictionary data;
			data["count"] = 0;
			data["queued"] = false;
			data["note"] = "no importable source files found in the project";
			return ToolResult::success(data);
		}
		if (int(paths.size()) >= RESOURCE_BULK_IMPORT_PATH_THRESHOLD && !p_ctx.confirmed) {
			Dictionary data;
			data["reason"] = "bulk_import";
			data["count"] = int(paths.size());
			data["path_threshold"] = RESOURCE_BULK_IMPORT_PATH_THRESHOLD;
			data["confirm_request"] = vformat("reimport %d file(s) in the project", paths.size());
			data["fix"] = "retry with the confirm_token returned by this response";
			return import_failure(err::CONFIRMATION_REQUIRED, "project-wide import requires confirmation", data);
		}
		ResourceImportQueue &queue = p_ctx.host->get_import_queue();
		String error;
		const String task_id = queue.submit(p_ctx.session_id, paths, error, RESOURCE_IMPORT_ALL_MAX, true);
		if (task_id.is_empty()) {
			Dictionary data;
			data["active"] = queue.active_count();
			data["max"] = ResourceImportQueue::kMaxActiveTasks;
			data["count"] = int(paths.size());
			data["fix"] = "wait for existing import tasks, then retry";
			return import_failure(err::BUSY, error, data);
		}
		Dictionary data;
		data["task_id"] = task_id;
		data["status"] = "queued";
		data["queued"] = true;
		data["count"] = int(paths.size());
		data["limit"] = limit;
		data["limit_reached"] = truncated;
		data["preview"] = paths_preview(paths);
		data["truncated_preview"] = paths.size() > 20;
		data["async"] = true;
		return ToolResult::success(data);
	}

	Vector<String> paths;
	ToolResult failure;
	if (!read_import_paths(p_ctx, paths, failure)) {
		return failure;
	}

	const bool async = !p_ctx.args.has("async") || bool(p_ctx.args["async"]);
	if (p_ctx.dry_run) {
		Dictionary data;
		data["would_import"] = paths_to_array(paths);
		data["count"] = int(paths.size());
		data["applied"] = false;
		data["dry_run"] = true;
		data["async"] = async;
		return ToolResult::success(data);
	}

	if (int(paths.size()) >= RESOURCE_BULK_IMPORT_PATH_THRESHOLD && !p_ctx.confirmed) {
		Dictionary data;
		data["reason"] = "bulk_import";
		data["path_count"] = int(paths.size());
		data["path_threshold"] = RESOURCE_BULK_IMPORT_PATH_THRESHOLD;
		data["confirm_request"] = vformat("import %d file(s) in one task", paths.size());
		data["fix"] = "retry with the confirm_token returned by this response";
		return import_failure(err::CONFIRMATION_REQUIRED, "bulk import requires confirmation", data);
	}

	ResourceImportQueue &queue = p_ctx.host->get_import_queue();
	if (async) {
		String error;
		const String task_id = queue.submit(p_ctx.session_id, paths, error);
		if (task_id.is_empty()) {
			Dictionary data;
			data["active"] = queue.active_count();
			data["max"] = ResourceImportQueue::kMaxActiveTasks;
			data["count"] = int(paths.size());
			data["fix"] = "wait for existing import tasks or use async=false";
			return import_failure(err::BUSY, error, data);
		}
		Dictionary data;
		data["task_id"] = task_id;
		data["status"] = "queued";
		data["queued"] = true;
		data["count"] = int(paths.size());
		data["paths"] = paths_to_array(paths);
		data["async"] = true;
		return ToolResult::success(data);
	}

	const uint64_t started = OS::get_singleton()->get_ticks_usec();
	Array results;
	String error;
	const bool ok = queue.import_now(paths, results, error);
	const uint64_t elapsed = OS::get_singleton()->get_ticks_usec() - started;

	int failed = 0;
	for (int i = 0; i < results.size(); i++) {
		if (!bool(Dictionary(results[i]).get("ok", false))) {
			failed++;
		}
	}
	Dictionary data;
	data["applied"] = true;
	data["imported"] = int(paths.size()) - failed;
	data["failed"] = failed;
	data["count"] = int(paths.size());
	data["blocked_ms"] = double(elapsed) / 1000.0;
	data["results"] = results;
	data["async"] = false;
	if (!ok) {
		data["fix"] = "inspect results[].error; the original source file was left unchanged";
		return import_failure(err::PROCESS_FAILED, error, data);
	}
	return ToolResult::success(data);
}

#ifdef TOOLS_ENABLED
bool import_param_type_ok(const Variant &p_value, int p_type) {
	switch (p_type) {
		case Variant::BOOL:
			return p_value.get_type() == Variant::BOOL;
		case Variant::INT:
			return p_value.get_type() == Variant::INT;
		case Variant::FLOAT:
			return p_value.get_type() == Variant::FLOAT || p_value.get_type() == Variant::INT;
		case Variant::STRING:
			return p_value.get_type() == Variant::STRING || p_value.get_type() == Variant::STRING_NAME;
		case Variant::ARRAY:
			return p_value.get_type() == Variant::ARRAY;
		case Variant::DICTIONARY:
			return p_value.get_type() == Variant::DICTIONARY;
		case Variant::COLOR:
			return p_value.get_type() == Variant::COLOR || p_value.get_type() == Variant::STRING;
		default:
			return p_value.get_type() != Variant::NIL && p_value.get_type() != Variant::OBJECT;
	}
}
#endif

ToolResult tool_resource_import_settings(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	const Dictionary &args = p_ctx.args;
	const String action = args.has("action") ? String(args["action"]) : "get";
	if (action == "import") {
		return _resource_import(p_ctx);
	}
	if (action != "get" && action != "set") {
		Dictionary data;
		data["param"] = "action";
		data["got"] = action;
		Array allowed;
		allowed.push_back("get");
		allowed.push_back("set");
		allowed.push_back("import");
		data["allowed"] = allowed;
		return import_failure(err::INVALID_PARAMS, "action must be get, set or import", data);
	}
	if (!args.has("path") || args["path"].get_type() != Variant::STRING) {
		Dictionary data;
		data["param"] = "path";
		data["expected"] = "string";
		return import_failure(err::INVALID_PARAMS, "path must be a string", data);
	}
	const String path = args["path"];
	const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
	if (!resolved.ok) {
		Dictionary data;
		data["path"] = path;
		data["reason"] = resolved.error_message;
		return import_failure(resolved.error_code, "import settings path is not allowed", data);
	}
	const String import_path = resolved.logical + ".import";
	if (!FileAccess::exists(import_path)) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["import_file"] = import_path;
		data["fix"] = "import the source file first with resource.import_settings action=import";
		return import_failure(err::NOT_FOUND, "source file has no .import settings", data);
	}

	Ref<ConfigFile> cf;
	cf.instantiate();
	Error err = cf->load(import_path);
	if (err != OK) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["import_file"] = import_path;
		data["godot_error"] = int(err);
		return import_failure(err::PROCESS_FAILED, "cannot read .import settings", data);
	}

	const String importer_name = cf->get_value("remap", "importer", "");
	if (importer_name.is_empty() || importer_name == "keep" || importer_name == "skip") {
		Dictionary data;
		data["path"] = resolved.logical;
		data["importer"] = importer_name;
		return import_failure(err::UNSUPPORTED, "file is not imported by a configurable importer", data);
	}
	Ref<ResourceImporter> importer = ResourceFormatImporter::get_singleton()->get_importer_by_name(importer_name);
	if (importer.is_null()) {
		importer = ResourceFormatImporter::get_singleton()->get_importer_by_file(resolved.logical);
	}
	if (importer.is_null()) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["importer"] = importer_name;
		return import_failure(err::NOT_FOUND, "importer is not registered", data);
	}

	List<ResourceImporter::ImportOption> options;
	importer->get_import_options(resolved.logical, &options);
	HashMap<String, bool> known;
	Array available;
	for (const ResourceImporter::ImportOption &option : options) {
		const String key = option.option.name;
		known[key] = true;
		if (available.size() < 64) {
			available.push_back(key);
		}
	}

	Dictionary params;
	for (const String &key : cf->get_section_keys("params")) {
		params[key] = cf->get_value("params", key);
	}

	Dictionary data;
	data["path"] = resolved.logical;
	data["import_file"] = import_path;
	data["importer"] = importer_name;
	data["params"] = params;
	data["param_count"] = params.size();
	data["available"] = available;
	data["dry_run"] = p_ctx.dry_run;

	if (action == "get") {
		data["applied"] = false;
		return ToolResult::success(data);
	}

	if (!args.has("params") || args["params"].get_type() != Variant::DICTIONARY) {
		Dictionary failure_data;
		failure_data["param"] = "params";
		failure_data["expected"] = "object";
		return import_failure(err::INVALID_PARAMS, "set needs a params object", failure_data);
	}
	const Dictionary requested = args["params"];
	if (requested.is_empty()) {
		Dictionary failure_data;
		failure_data["param"] = "params";
		failure_data["fix"] = "pass at least one importer option";
		return import_failure(err::INVALID_PARAMS, "params must not be empty", failure_data);
	}

	Dictionary merged = params.duplicate(true);
	Array changed;
	for (const KeyValue<Variant, Variant> &kv : requested) {
		const String key = kv.key;
		if (!known.has(key)) {
			Dictionary failure_data;
			failure_data["param"] = "params";
			failure_data["key"] = key;
			failure_data["available"] = available;
			return import_failure(err::INVALID_PARAMS, "unknown importer option", failure_data);
		}
		int expected_type = Variant::NIL;
		for (const ResourceImporter::ImportOption &option : options) {
			if (String(option.option.name) == key) {
				expected_type = option.option.type;
				break;
			}
		}
		if (!import_param_type_ok(kv.value, expected_type)) {
			Dictionary failure_data;
			failure_data["param"] = "params";
			failure_data["key"] = key;
			failure_data["expected"] = Variant::get_type_name(Variant::Type(expected_type));
			failure_data["got"] = Variant::get_type_name(kv.value.get_type());
			return import_failure(err::INVALID_PARAMS, "importer option has the wrong type", failure_data);
		}
		merged[key] = kv.value;
		if (!params.has(key) || params[key] != kv.value) {
			changed.push_back(key);
		}
	}
	data["requested"] = requested;
	data["changed"] = changed;

	const bool reimport = !args.has("reimport") || bool(args["reimport"]);
	data["reimport"] = reimport;
	if (p_ctx.dry_run) {
		data["applied"] = false;
		data["would_set"] = changed;
		data["would_reimport"] = reimport;
		data["params_after"] = merged;
		return ToolResult::success(data);
	}

	if (reimport) {
		HashMap<StringName, Variant> import_params;
		for (const KeyValue<Variant, Variant> &kv : merged) {
			import_params[StringName(String(kv.key))] = kv.value;
		}
		EditorFileSystem::get_singleton()->reimport_file_with_custom_parameters(resolved.logical, importer_name, import_params);
	} else {
		for (const KeyValue<Variant, Variant> &kv : requested) {
			cf->set_value("params", String(kv.key), kv.value);
		}
		err = cf->save(import_path);
		if (err != OK) {
			Dictionary failure_data;
			failure_data["path"] = import_path;
			failure_data["godot_error"] = int(err);
			return import_failure(err::PROCESS_FAILED, "cannot write .import settings", failure_data);
		}
	}

	Ref<ConfigFile> readback_file;
	readback_file.instantiate();
	err = readback_file->load(import_path);
	Dictionary readback;
	if (err == OK) {
		for (const String &key : readback_file->get_section_keys("params")) {
			readback[key] = readback_file->get_value("params", key);
		}
	}
	Array not_applied;
	for (const KeyValue<Variant, Variant> &kv : requested) {
		const String key = kv.key;
		if (!readback.has(key) || readback[key] != kv.value) {
			not_applied.push_back(key);
		}
	}
	data["applied"] = not_applied.is_empty();
	data["params_after"] = readback;
	data["not_applied"] = not_applied;
	if (!not_applied.is_empty()) {
		data["fix"] = "the importer rejected or rewrote these options; inspect params_after";
		return import_failure(err::PROCESS_FAILED, "import settings did not round-trip", data);
	}
	return ToolResult::success(data);
#else
	Dictionary data;
	data["fix"] = "project settings are only available in an editor build";
	return import_failure(err::UNSUPPORTED, "import settings require TOOLS_ENABLED", data);
#endif
}

ToolResult tool_resource_import_status(ToolContext &p_ctx) {
	const Dictionary &args = p_ctx.args;
	if (!args.has("task_id") || args["task_id"].get_type() != Variant::STRING) {
		Dictionary data;
		data["param"] = "task_id";
		data["expected"] = "string";
		return import_failure(err::INVALID_PARAMS, "task_id must be a string", data);
	}
	const String task_id = args["task_id"];
	Dictionary status;
	if (!p_ctx.host->get_import_queue().status(task_id, p_ctx.session_id, status)) {
		Dictionary data;
		data["task_id"] = task_id;
		data["fix"] = "use a task_id returned by resource.import in this session";
		return import_failure(err::NOT_FOUND, "import task does not exist in this session", data);
	}
	return ToolResult::success(status);
}

} // namespace agent
