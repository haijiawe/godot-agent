#include "resource/resource_tools.h"

#include "agent_host.h"
#include "core/config/project_settings.h"
#include "core/errors.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/object/class_db.h"
#include "core/object/object.h"
#include "core/os/os.h"
#include "resource/resource_value.h"
#include "workspace/text.h"
#include "workspace/workspace_util.h"

namespace agent {

namespace {

constexpr int RESOURCE_MAX_PROPERTIES = 256;

bool _is_text_resource_path(const String &p_path) {
	const String ext = p_path.get_extension().to_lower();
	return ext == "tres" || ext == "tscn";
}

String _staged_resource_temp_path(const String &p_logical) {
	const String ext = p_logical.get_extension().to_lower();
	return vformat("user://agent_resource_stage_%d_%d.%s", p_logical.hash(),
			OS::get_singleton()->get_ticks_usec(), ext);
}

void _remove_temp_file(const String &p_temp) {
	if (p_temp.begins_with("user://") || p_temp.begins_with("res://")) {
		DirAccess::remove_absolute(ProjectSettings::get_singleton()->globalize_path(p_temp));
	}
}

struct ResourceRef {
	Resource *resource = nullptr;
	int handle = 0;
};

ToolResult resource_failure(const String &p_code, const String &p_message, const Dictionary &p_data) {
	return ToolResult::failure(p_code, p_message, p_data);
}

bool resolve_resource(ToolContext &p_ctx, int p_handle, ResourceRef &r_out, ToolResult &r_failure) {
	ResourceStore &store = p_ctx.host->get_resource_store();
	ResourceHandleStatus status = ResourceHandleStatus::UNKNOWN;
	Resource *resource = store.resolve(p_handle, p_ctx.session_id, status);
	if (status == ResourceHandleStatus::STALE) {
		Dictionary data;
		data["handle"] = p_handle;
		data["reason"] = "stale_handle";
		data["fix"] = "the handle was released or its session closed; run resource.query by path again";
		r_failure = resource_failure(err::STALE_HANDLE, "resource handle is stale", data);
		return false;
	}
	if (status != ResourceHandleStatus::OK || resource == nullptr) {
		Dictionary data;
		data["handle"] = p_handle;
		data["reason"] = "unknown_handle";
		data["fix"] = "use a handle returned by resource.query/resource.mutate in this session";
		r_failure = resource_failure("not_found", "resource handle does not exist in this session", data);
		return false;
	}
	r_out.resource = resource;
	r_out.handle = p_handle;
	return true;
}

bool read_property_list(const Dictionary &p_args, Array &r_properties, ToolResult &r_failure) {
	r_properties = Array();
	if (!p_args.has("properties")) {
		return true;
	}
	if (p_args["properties"].get_type() != Variant::ARRAY) {
		Dictionary data;
		data["param"] = "properties";
		data["expected"] = "array of strings";
		data["got"] = Variant::get_type_name(p_args["properties"].get_type());
		r_failure = resource_failure("invalid_params", "properties must be an array", data);
		return false;
	}
	const Array values = p_args["properties"];
	if (values.size() > RESOURCE_MAX_PROPERTIES) {
		Dictionary data;
		data["limit"] = RESOURCE_MAX_PROPERTIES;
		data["count"] = values.size();
		r_failure = resource_failure("too_large", "too many requested properties", data);
		return false;
	}
	for (int i = 0; i < values.size(); i++) {
		if (values[i].get_type() != Variant::STRING) {
			Dictionary data;
			data["index"] = i;
			data["expected"] = "string";
			data["got"] = Variant::get_type_name(values[i].get_type());
			r_failure = resource_failure("invalid_params", "properties entries must be strings", data);
			return false;
		}
		r_properties.push_back(values[i]);
	}
	return true;
}

bool read_properties(Resource *p_resource, const Array &p_requested, bool p_include,
		ResourceStore &p_store, const String &p_session, Dictionary &r_properties, Array &r_warnings, ToolResult &r_failure) {
	r_properties = Dictionary();
	if (!p_include) {
		return true;
	}

	if (!p_requested.is_empty()) {
		for (int i = 0; i < p_requested.size(); i++) {
			const String name = p_requested[i];
			PropertyInfo info;
			if (!resource_value::find_property(p_resource, name, info)) {
				Dictionary data;
				data["property"] = name;
				data["type"] = p_resource->get_class();
				data["fix"] = "call resource.query without properties to inspect the available names";
				r_failure = resource_failure("invalid_params", "resource has no such property", data);
				return false;
			}
			r_properties[name] = resource_value::sanitize(p_resource->get(name), p_store, p_session, r_warnings);
		}
		return true;
	}

	List<PropertyInfo> properties;
	p_resource->get_property_list(&properties);
	int written = 0;
	for (const PropertyInfo &info : properties) {
		if (written >= RESOURCE_MAX_PROPERTIES) {
			r_warnings.push_back("properties truncated at 256 entries");
			break;
		}
		if ((info.usage & PROPERTY_USAGE_CATEGORY) || (info.usage & PROPERTY_USAGE_GROUP)) {
			continue;
		}
		r_properties[String(info.name)] = resource_value::sanitize(p_resource->get(info.name), p_store, p_session, r_warnings);
		written++;
	}
	return true;
}

bool validate_properties(Resource *p_resource, const Dictionary &p_properties, ResourceStore &p_store, const String &p_session,
		Dictionary &r_values, Dictionary &r_old_raw, Dictionary &r_old_display, String &r_property, String &r_expected,
		String &r_got, String &r_code, Array &r_warnings) {
	const Array keys = p_properties.keys();
	if (keys.size() > RESOURCE_MAX_PROPERTIES) {
		r_code = "too_large";
		r_property = "properties";
		r_expected = "at most 256 entries";
		r_got = itos(keys.size());
		return false;
	}
	for (int i = 0; i < keys.size(); i++) {
		const String name = keys[i];
		PropertyInfo info;
		if (!resource_value::find_property(p_resource, name, info)) {
			r_code = "invalid_params";
			r_property = name;
			r_expected = "known property";
			r_got = name;
			return false;
		}
		if (info.usage & PROPERTY_USAGE_READ_ONLY) {
			r_code = "invalid_params";
			r_property = name;
			r_expected = "writable property";
			r_got = "read-only";
			return false;
		}
		Variant value;
		String expected;
		String got;
		if (!resource_value::coerce(p_properties[name], info, p_store, p_session, value, expected, got, r_code)) {
			r_property = name;
			r_expected = expected;
			r_got = got;
			return false;
		}
		r_values[name] = value;
		r_old_raw[name] = p_resource->get(name);
		r_old_display[name] = resource_value::sanitize(r_old_raw[name], p_store, p_session, r_warnings);
	}
	return true;
}

bool apply_properties(Resource *p_resource, const Dictionary &p_values, const Dictionary &p_old_raw,
		String &r_property, String &r_got) {
	const Array keys = p_values.keys();
	Array applied;
	for (int i = 0; i < keys.size(); i++) {
		const String name = keys[i];
		bool valid = false;
		p_resource->set(name, p_values[name], &valid);
		if (!valid) {
			r_property = name;
			r_got = "set rejected the value";
			// Leave the resource as it was; a partially applied mutation is worse
			// than refusing the whole request.
			for (int j = 0; j < applied.size(); j++) {
				const String previous = applied[j];
				bool rollback_valid = false;
				p_resource->set(previous, p_old_raw[previous], &rollback_valid);
			}
			return false;
		}
		applied.push_back(name);
	}
	return true;
}

int file_size_bytes(const String &p_absolute) {
	if (!FileAccess::exists(p_absolute)) {
		return 0;
	}
	Ref<FileAccess> file = FileAccess::open(p_absolute, FileAccess::READ);
	return file.is_valid() ? int(file->get_length()) : 0;
}

} // namespace

ToolResult tool_resource_query(ToolContext &p_ctx) {
	const Dictionary &args = p_ctx.args;
	const bool has_path = args.has("path") && args["path"].get_type() == Variant::STRING && !String(args["path"]).is_empty();
	const bool has_handle = args.has("handle") && args["handle"].get_type() == Variant::INT;
	if (!has_path && !has_handle) {
		Dictionary data;
		data["expected"] = "path or handle";
		return resource_failure("invalid_params", "resource.query needs path or handle", data);
	}
	if (args.has("path") && args["path"].get_type() != Variant::STRING) {
		Dictionary data;
		data["param"] = "path";
		data["expected"] = "string";
		data["got"] = Variant::get_type_name(args["path"].get_type());
		return resource_failure("invalid_params", "path must be a string", data);
	}
	if (args.has("handle") && args["handle"].get_type() != Variant::INT) {
		Dictionary data;
		data["param"] = "handle";
		data["expected"] = "int";
		data["got"] = Variant::get_type_name(args["handle"].get_type());
		return resource_failure("invalid_params", "handle must be an int", data);
	}

	ResourceStore &store = p_ctx.host->get_resource_store();
	ResourceRef ref;
	String loaded_path;
	bool cached = false;
	if (has_handle) {
		const int handle = int(int64_t(args["handle"]));
		ToolResult failure;
		if (!resolve_resource(p_ctx, handle, ref, failure)) {
			return failure;
		}
		loaded_path = store.path_of(handle);
		cached = true;
		if (has_path && !loaded_path.is_empty() && String(args["path"]) != loaded_path) {
			Dictionary data;
			data["handle_path"] = loaded_path;
			data["requested_path"] = args["path"];
			return resource_failure("invalid_params", "handle and path point to different resources", data);
		}
	} else {
		const String path = args["path"];
		PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
		if (!resolved.ok) {
			Dictionary data;
			data["path"] = path;
			data["reason"] = resolved.error_message;
			return resource_failure(resolved.error_code, "resource path is not allowed", data);
		}
		if (!ResourceLoader::exists(resolved.logical)) {
			Dictionary data;
			data["path"] = resolved.logical;
			data["fix"] = "check the path and wait for the editor filesystem scan to finish";
			return resource_failure("not_found", "resource does not exist", data);
		}
		cached = store.has_path(resolved.logical);
		Error load_error = OK;
		Ref<Resource> resource = ResourceLoader::load(resolved.logical, String(), ResourceLoader::CACHE_MODE_REUSE, &load_error);
		if (resource.is_null()) {
			Dictionary data;
			data["path"] = resolved.logical;
			data["error"] = int(load_error);
			data["fix"] = "the file exists but is not a loadable resource";
			return resource_failure("not_found", "resource could not be loaded", data);
		}
		String code;
		String message;
		const int handle = store.acquire(resource, resolved.logical, p_ctx.session_id, code, message);
		if (handle == 0) {
			Dictionary data;
			data["path"] = resolved.logical;
			data["reason"] = message;
			return resource_failure(code.is_empty() ? "internal" : code, message, data);
		}
		ref.resource = resource.ptr();
		ref.handle = handle;
		loaded_path = store.path_of(handle);
	}

	Array requested;
	ToolResult failure;
	if (!read_property_list(args, requested, failure)) {
		return failure;
	}
	const bool include_properties = !args.has("include_properties") || bool(args["include_properties"]);
	Array warnings;
	Dictionary properties;
	if (!read_properties(ref.resource, requested, include_properties, store, p_ctx.session_id, properties, warnings, failure)) {
		return failure;
	}

	Dictionary data;
	data["handle"] = ref.handle;
	data["path"] = loaded_path;
	data["type"] = ref.resource->get_class();
	data["revision"] = int64_t(store.revision_of(ref.handle));
	data["cached"] = cached;
	data["handle_count"] = store.handle_count();
	if (include_properties) {
		data["properties"] = properties;
	}
	return ToolResult::success(data, warnings);
}

ToolResult tool_resource_mutate(ToolContext &p_ctx) {
	const Dictionary &args = p_ctx.args;
	if (!args.has("action") || args["action"].get_type() != Variant::STRING) {
		Dictionary data;
		data["param"] = "action";
		data["expected"] = "create|set";
		data["got"] = "missing";
		return resource_failure("invalid_params", "resource.mutate needs an action", data);
	}
	const String action = args["action"];
	ResourceStore &store = p_ctx.host->get_resource_store();
	Array warnings;

	if (action == "create") {
		if (!args.has("type") || args["type"].get_type() != Variant::STRING || String(args["type"]).is_empty()) {
			Dictionary data;
			data["param"] = "type";
			data["expected"] = "Resource subclass name";
			data["got"] = "missing";
			return resource_failure("invalid_params", "create needs a resource type", data);
		}
		const String type = args["type"];
		if (!ClassDB::class_exists(type) || !ClassDB::can_instantiate(type)) {
			Dictionary data;
			data["type"] = type;
			data["expected"] = "instantiable Resource subclass";
			return resource_failure("invalid_params", "resource type is unknown or cannot be instantiated", data);
		}
		Object *object = ClassDB::instantiate(type);
		Resource *resource = Object::cast_to<Resource>(object);
		if (resource == nullptr) {
			if (object != nullptr) {
				memdelete(object);
			}
			Dictionary data;
			data["type"] = type;
			data["expected"] = "Resource subclass";
			return resource_failure("invalid_params", "type is not a Resource", data);
		}
		Ref<Resource> created(resource);
		Dictionary properties;
		if (args.has("properties")) {
			if (args["properties"].get_type() != Variant::DICTIONARY) {
				Dictionary data;
				data["param"] = "properties";
				data["expected"] = "object";
				data["got"] = Variant::get_type_name(args["properties"].get_type());
				return resource_failure("invalid_params", "properties must be an object", data);
			}
			properties = args["properties"];
		}
		Dictionary values;
		Dictionary old_raw;
		Dictionary old_display;
		String property;
		String expected;
		String got;
		String code;
		if (!validate_properties(resource, properties, store, p_ctx.session_id, values, old_raw, old_display, property, expected, got, code, warnings)) {
			Dictionary data;
			data["property"] = property;
			data["expected"] = expected;
			data["got"] = got;
			return resource_failure(code, "create property is invalid", data);
		}
		String apply_property;
		String apply_got;
		if (!apply_properties(resource, values, old_raw, apply_property, apply_got)) {
			Dictionary data;
			data["property"] = apply_property;
			data["got"] = apply_got;
			return resource_failure("invalid_params", "create property was rejected", data);
		}

		Dictionary data;
		data["action"] = action;
		data["type"] = type;
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		Dictionary current;
		const Array value_names = values.keys();
		for (int i = 0; i < value_names.size(); i++) {
			const String name = value_names[i];
			current[name] = resource_value::sanitize(resource->get(name), store, p_ctx.session_id, warnings);
		}
		data["properties"] = current;
		data["old"] = old_display;
		if (p_ctx.dry_run) {
			return ToolResult::success(data, warnings);
		}
		String code_create;
		String message_create;
		const int handle = store.acquire(created, String(), p_ctx.session_id, code_create, message_create);
		if (handle == 0) {
			Dictionary fail_data;
			fail_data["type"] = type;
			fail_data["reason"] = message_create;
			return resource_failure(code_create.is_empty() ? "internal" : code_create, message_create, fail_data);
		}
		data["handle"] = handle;
		data["revision"] = int64_t(store.revision_of(handle));
		return ToolResult::success(data, warnings);
	}

	if (action == "set") {
		if (!args.has("handle") || args["handle"].get_type() != Variant::INT) {
			Dictionary data;
			data["param"] = "handle";
			data["expected"] = "int";
			data["got"] = "missing";
			return resource_failure("invalid_params", "set needs a resource handle", data);
		}
		if (!args.has("properties") || args["properties"].get_type() != Variant::DICTIONARY) {
			Dictionary data;
			data["param"] = "properties";
			data["expected"] = "object";
			data["got"] = "missing";
			return resource_failure("invalid_params", "set needs a properties object", data);
		}
		const Dictionary properties = args["properties"];
		if (properties.is_empty()) {
			Dictionary data;
			data["param"] = "properties";
			data["expected"] = "non-empty object";
			data["got"] = "empty";
			return resource_failure("invalid_params", "set needs at least one property", data);
		}
		ResourceRef ref;
		ToolResult failure;
		if (!resolve_resource(p_ctx, int(int64_t(args["handle"])), ref, failure)) {
			return failure;
		}
		Dictionary values;
		Dictionary old_raw;
		Dictionary old_display;
		String property;
		String expected;
		String got;
		String code;
		if (!validate_properties(ref.resource, properties, store, p_ctx.session_id, values, old_raw, old_display, property, expected, got, code, warnings)) {
			Dictionary data;
			data["property"] = property;
			data["expected"] = expected;
			data["got"] = got;
			return resource_failure(code, "set property is invalid", data);
		}
		if (!p_ctx.dry_run) {
			String apply_property;
			String apply_got;
			if (!apply_properties(ref.resource, values, old_raw, apply_property, apply_got)) {
				Dictionary data;
				data["property"] = apply_property;
				data["got"] = apply_got;
				return resource_failure("invalid_params", "set property was rejected", data);
			}
			store.bump_revision(ref.handle);
		}
		Dictionary current;
		for (int i = 0; i < values.size(); i++) {
			const String name = values.keys()[i];
			current[name] = resource_value::sanitize(ref.resource->get(name), store, p_ctx.session_id, warnings);
		}
		Dictionary data;
		data["action"] = action;
		data["handle"] = ref.handle;
		data["type"] = ref.resource->get_class();
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["properties"] = current;
		data["old"] = old_display;
		data["revision"] = int64_t(store.revision_of(ref.handle));
		return ToolResult::success(data, warnings);
	}

	Dictionary data;
	data["action"] = action;
	data["expected"] = "create|set";
	return resource_failure("invalid_params", "unknown resource.mutate action", data);
}

ToolResult tool_resource_save(ToolContext &p_ctx) {
	const Dictionary &args = p_ctx.args;
	if (!args.has("handle") || args["handle"].get_type() != Variant::INT) {
		Dictionary data;
		data["param"] = "handle";
		data["expected"] = "int";
		data["got"] = "missing";
		return resource_failure("invalid_params", "resource.save needs a handle", data);
	}
	ResourceRef ref;
	ToolResult failure;
	if (!resolve_resource(p_ctx, int(int64_t(args["handle"])), ref, failure)) {
		return failure;
	}
	String path = args.has("path") ? String(args["path"]) : ref.resource->get_path();
	if (path.is_empty()) {
		Dictionary data;
		data["handle"] = ref.handle;
		data["fix"] = "pass path when saving a resource created in memory";
		return resource_failure("invalid_params", "resource has no save path", data);
	}
	PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
	if (!resolved.ok) {
		Dictionary data;
		data["path"] = path;
		data["reason"] = resolved.error_message;
		return resource_failure(resolved.error_code, "resource save path is not allowed", data);
	}
	const bool overwrite = args.has("overwrite") && bool(args["overwrite"]);
	const bool compress = args.has("compress") && bool(args["compress"]);
	const bool exists = FileAccess::exists(resolved.absolute);
	if (exists && !overwrite) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["exists"] = true;
		data["fix"] = "pass overwrite=true after confirming the replacement";
		return resource_failure("precondition_failed", "resource file already exists", data);
	}

	Dictionary data;
	data["handle"] = ref.handle;
	data["path"] = resolved.logical;
	data["exists"] = exists;
	data["overwrite"] = overwrite;
	data["compress"] = compress;
	data["applied"] = false;
	data["dry_run"] = p_ctx.dry_run;
	if (p_ctx.dry_run) {
		data["would_write"] = true;
		data["bytes"] = exists ? file_size_bytes(resolved.absolute) : 0;
		return ToolResult::success(data);
	}

	Ref<Resource> resource = ref.resource;
	// G230: serialize a text resource into the review overlay instead of the
	// project file. Binary resources and compressed saves keep the direct path.
	if (p_ctx.stage_writes && p_ctx.host != nullptr && !p_ctx.session_id.is_empty() && !compress &&
			_is_text_resource_path(resolved.logical)) {
		const String temp = _staged_resource_temp_path(resolved.logical);
		const Error temp_error = ResourceSaver::save(resource, temp, 0);
		bool after_ok = false;
		TextFile after;
		if (temp_error == OK) {
			String read_code;
			String read_message;
			after_ok = read_text_file(ProjectSettings::get_singleton()->globalize_path(temp),
					16 * 1024 * 1024, after, read_code, read_message);
		}
		_remove_temp_file(temp);
		if (after_ok) {
			bool before_exists = FileAccess::exists(resolved.absolute);
			TextFile before;
			bool before_is_text = true;
			if (before_exists) {
				String read_code;
				String read_message;
				if (!read_text_file(resolved.absolute, 16 * 1024 * 1024, before, read_code, read_message)) {
					before_is_text = false;
				}
			}
			if (before_is_text) {
				String stage_error;
				if (!p_ctx.host->stage_text_file(p_ctx.session_id, resolved.logical, resolved.absolute,
							before.text, before_exists, before.bom, after.text, true, after.bom, stage_error)) {
					Dictionary fail_data;
					fail_data["handle"] = ref.handle;
					fail_data["path"] = resolved.logical;
					fail_data["fix"] = "discard the staged change and retry resource.save";
					return resource_failure("write_failed", stage_error, fail_data);
				}
				p_ctx.host->stage_resource_save(p_ctx.session_id, resolved.logical, ref.handle, resolved.logical);
				Array staged_files;
				Dictionary staged;
				staged["path"] = resolved.logical;
				staged["before_exists"] = before_exists;
				staged["before_text"] = before.text;
				staged["after_exists"] = true;
				staged_files.push_back(staged);
				data["staged"] = true;
				data["applied"] = false;
				data["written"] = false;
				data["bytes"] = after.text.utf8().length();
				data["staged_files"] = staged_files;
				return ToolResult::success(data);
			}
		}
	}

	uint32_t save_flags = ResourceSaver::FLAG_CHANGE_PATH;
	if (compress) {
		save_flags |= ResourceSaver::FLAG_COMPRESS;
	}
	const Error save_error = ResourceSaver::save(resource, resolved.logical, save_flags);
	if (save_error != OK) {
		Dictionary fail_data;
		fail_data["handle"] = ref.handle;
		fail_data["path"] = resolved.logical;
		fail_data["error"] = int(save_error);
		fail_data["fix"] = "check the extension and that the target directory exists";
		return resource_failure("write_failed", "resource could not be saved", fail_data);
	}
	ResourceStore &store = p_ctx.host->get_resource_store();
	store.assign_path(ref.handle, resolved.logical);
	store.bump_revision(ref.handle);
	data["applied"] = true;
	data["bytes"] = file_size_bytes(resolved.absolute);
	data["revision"] = int64_t(store.revision_of(ref.handle));
	return ToolResult::success(data);
}

ToolResult tool_resource_release(ToolContext &p_ctx) {
	const Dictionary &args = p_ctx.args;
	if (!args.has("handle") || args["handle"].get_type() != Variant::INT) {
		Dictionary data;
		data["param"] = "handle";
		data["expected"] = "int";
		data["got"] = "missing";
		return resource_failure("invalid_params", "resource.release needs a handle", data);
	}
	const int handle = int(int64_t(args["handle"]));
	ResourceStore &store = p_ctx.host->get_resource_store();
	ResourceHandleStatus status = ResourceHandleStatus::UNKNOWN;
	Resource *resource = store.resolve(handle, p_ctx.session_id, status);
	if (status != ResourceHandleStatus::OK || resource == nullptr) {
		Dictionary data;
		data["handle"] = handle;
		const bool stale = status == ResourceHandleStatus::STALE;
		data["reason"] = stale ? "stale_handle" : "unknown_handle";
		data["fix"] = stale ? "the handle was already released; run resource.query by path again" : "use a handle returned by resource.query in this session";
		return resource_failure(stale ? err::STALE_HANDLE : "not_found",
				stale ? "resource handle is stale" : "resource handle does not exist in this session", data);
	}
	const String type = resource->get_class();
	store.release(handle, p_ctx.session_id);
	Dictionary data;
	data["handle"] = handle;
	data["type"] = type;
	data["released"] = true;
	data["remaining_leases"] = store.lease_count();
	return ToolResult::success(data);
}

} // namespace agent
