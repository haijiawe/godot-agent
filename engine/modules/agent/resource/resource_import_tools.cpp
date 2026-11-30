#include "resource/resource_tools.h"

#include "agent_host.h"
#include "core/errors.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "resource/resource_import.h"

#ifdef TOOLS_ENABLED
#include "core/io/resource_importer.h"
#endif

namespace agent {

namespace {

constexpr int RESOURCE_BULK_IMPORT_PATH_THRESHOLD = 8;

ToolResult import_failure(const String &p_code, const String &p_message, const Dictionary &p_data) {
	return ToolResult::failure(p_code, p_message, p_data);
}

bool read_import_paths(ToolContext &p_ctx, Vector<String> &r_paths, ToolResult &r_failure) {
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
			Dictionary data;
			data["path"] = resolved.logical;
			data["index"] = i;
			data["fix"] = "write the source file first, then call resource.import";
			r_failure = import_failure(err::NOT_FOUND, "import source file does not exist", data);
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
	return true;
}

Array paths_to_array(const Vector<String> &p_paths) {
	Array out;
	for (const String &path : p_paths) {
		out.push_back(path);
	}
	return out;
}

} // namespace

ToolResult tool_resource_import(ToolContext &p_ctx) {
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
