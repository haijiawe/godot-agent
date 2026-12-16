#include "material/material_tools.h"

#include "agent_host.h"
#include "core/errors.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/object/class_db.h"
#include "core/path_sandbox.h"
#include "resource/resource_value.h"
#include "scene/resources/material.h"
#include "scene/resources/shader.h"
#include "scene/resources/texture.h"

#ifdef TOOLS_ENABLED
#include "editor/inspector/editor_resource_preview.h"
#endif

namespace agent {

namespace {

constexpr int MATERIAL_MAX_PROPERTIES = 256;
constexpr int MATERIAL_MAX_OPERATIONS = 64;

struct MaterialTarget {
	Ref<Material> material;
	int handle = 0;
	String path;
};

struct JournalEntry {
	Resource *target = nullptr;
	String property;
	Variant old_value;
	bool is_shader = false;
	ShaderMaterial *shader_material = nullptr;
	Ref<Shader> old_shader;
};

ToolResult material_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

void set_op_error(ToolResult &r_failure, const String &p_code, const String &p_message, int p_index,
		const String &p_op, const String &p_property = String()) {
	Dictionary data;
	data["operation_index"] = p_index;
	data["op"] = p_op;
	if (!p_property.is_empty()) {
		data["property"] = p_property;
	}
	r_failure = material_failure(p_code, p_message, data);
}

bool load_material_path(ToolContext &p_ctx, const String &p_path, MaterialTarget &r_target, ToolResult &r_failure) {
	PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(p_path);
	if (!resolved.ok) {
		Dictionary data;
		data["path"] = p_path;
		data["reason"] = resolved.error_message;
		r_failure = material_failure(resolved.error_code, "material path is not allowed", data);
		return false;
	}
	if (!ResourceLoader::exists(resolved.logical)) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["fix"] = "check the path and wait for the editor filesystem scan to finish";
		r_failure = material_failure("not_found", "material does not exist", data);
		return false;
	}
	Error load_error = OK;
	Ref<Resource> resource = ResourceLoader::load(resolved.logical, String(), ResourceLoader::CACHE_MODE_REUSE, &load_error);
	if (resource.is_null()) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["error"] = int(load_error);
		data["fix"] = "the file exists but is not a loadable resource";
		r_failure = material_failure("not_found", "material could not be loaded", data);
		return false;
	}
	Material *material = Object::cast_to<Material>(resource.ptr());
	if (material == nullptr) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["expected"] = "Material";
		data["got"] = resource->get_class();
		r_failure = material_failure("invalid_params", "resource is not a Material", data);
		return false;
	}
	ResourceStore &store = p_ctx.host->get_resource_store();
	String code;
	String message;
	const int handle = store.acquire(resource, resolved.logical, p_ctx.session_id, code, message);
	if (handle == 0) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["reason"] = message;
		r_failure = material_failure(code.is_empty() ? "internal" : code, message, data);
		return false;
	}
	// acquire() reuses the handle already leased for this path. Re-resolve so a
	// path-targeted write mutates the same instance the handle points at instead
	// of a second loaded copy that would immediately diverge.
	ResourceHandleStatus status = ResourceHandleStatus::UNKNOWN;
	Resource *stored = store.resolve(handle, p_ctx.session_id, status);
	Material *stored_material = status == ResourceHandleStatus::OK && stored != nullptr ? Object::cast_to<Material>(stored) : nullptr;
	if (stored != nullptr && stored_material == nullptr) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["expected"] = "Material";
		data["got"] = stored->get_class();
		r_failure = material_failure("invalid_params", "leased resource at this path is not a Material", data);
		return false;
	}
	if (stored_material != nullptr) {
		material = stored_material;
	}
	r_target.material = Ref<Material>(material);
	r_target.handle = handle;
	r_target.path = store.path_of(handle);
	return true;
}

bool resolve_material_target(ToolContext &p_ctx, const Dictionary &p_args, MaterialTarget &r_target, ToolResult &r_failure) {
	const bool has_path = p_args.has("path") && p_args["path"].get_type() == Variant::STRING &&
			!String(p_args["path"]).strip_edges().is_empty();
	const bool has_handle = p_args.has("handle") && p_args["handle"].get_type() == Variant::INT;
	if (has_path && has_handle) {
		Dictionary data;
		data["expected"] = "exactly one of path or handle";
		r_failure = material_failure("invalid_params", "pass exactly one of path or handle", data);
		return false;
	}
	if (!has_path && !has_handle) {
		Dictionary data;
		data["expected"] = "path or handle";
		r_failure = material_failure("invalid_params", "material target needs path or handle", data);
		return false;
	}
	if (p_args.has("path") && p_args["path"].get_type() != Variant::STRING) {
		Dictionary data;
		data["param"] = "path";
		data["expected"] = "string";
		data["got"] = Variant::get_type_name(p_args["path"].get_type());
		r_failure = material_failure("invalid_params", "path must be a string", data);
		return false;
	}
	if (p_args.has("handle") && p_args["handle"].get_type() != Variant::INT) {
		Dictionary data;
		data["param"] = "handle";
		data["expected"] = "int";
		data["got"] = Variant::get_type_name(p_args["handle"].get_type());
		r_failure = material_failure("invalid_params", "handle must be an int", data);
		return false;
	}
	if (has_path) {
		return load_material_path(p_ctx, String(p_args["path"]).strip_edges(), r_target, r_failure);
	}

	const int handle = int(int64_t(p_args["handle"]));
	ResourceStore &store = p_ctx.host->get_resource_store();
	ResourceHandleStatus status = ResourceHandleStatus::UNKNOWN;
	Resource *resource = store.resolve(handle, p_ctx.session_id, status);
	if (status == ResourceHandleStatus::STALE) {
		Dictionary data;
		data["handle"] = handle;
		data["reason"] = "stale_handle";
		data["fix"] = "the handle was released; load the material by path again";
		r_failure = material_failure(err::STALE_HANDLE, "material handle is stale", data);
		return false;
	}
	if (status != ResourceHandleStatus::OK || resource == nullptr) {
		Dictionary data;
		data["handle"] = handle;
		data["reason"] = "unknown_handle";
		data["fix"] = "use a handle returned by material.query or resource.query in this session";
		r_failure = material_failure("not_found", "material handle does not exist in this session", data);
		return false;
	}
	Material *material = Object::cast_to<Material>(resource);
	if (material == nullptr) {
		Dictionary data;
		data["handle"] = handle;
		data["expected"] = "Material";
		data["got"] = resource->get_class();
		r_failure = material_failure("invalid_params", "handled resource is not a Material", data);
		return false;
	}
	r_target.material = Ref<Material>(material);
	r_target.handle = handle;
	r_target.path = store.path_of(handle);
	return true;
}

bool split_property_path(const String &p_path, PackedStringArray &r_parts) {
	const String path = p_path.strip_edges();
	if (path.is_empty()) {
		return false;
	}
	r_parts = path.split(".", false);
	if (r_parts.is_empty()) {
		return false;
	}
	for (int i = 0; i < r_parts.size(); i++) {
		if (String(r_parts[i]).strip_edges().is_empty()) {
			return false;
		}
	}
	return true;
}

bool find_property_path(Resource *p_root, const String &p_path, Resource *&r_target, PropertyInfo &r_info, String &r_error) {
	PackedStringArray parts;
	if (!split_property_path(p_path, parts)) {
		r_error = "property path is empty or malformed";
		return false;
	}
	Resource *current = p_root;
	for (int i = 0; i < parts.size(); i++) {
		const String part = String(parts[i]).strip_edges();
		PropertyInfo info;
		if (!resource_value::find_property(current, part, info)) {
			r_error = vformat("property '%s' does not exist on %s", part, current->get_class());
			return false;
		}
		if (i == parts.size() - 1) {
			r_target = current;
			r_info = info;
			return true;
		}
		if (info.type != Variant::OBJECT) {
			r_error = vformat("property '%s' is not an object and cannot be traversed", part);
			return false;
		}
		Variant value = current->get(part);
		Object *object = value;
		Resource *resource = Object::cast_to<Resource>(object);
		if (resource == nullptr) {
			r_error = vformat("property '%s' is null or not a Resource", part);
			return false;
		}
		current = resource;
	}
	r_error = "property path has no leaf";
	return false;
}

bool shader_has_uniform(const Ref<Shader> &p_shader, const String &p_name) {
	if (p_shader.is_null()) {
		return false;
	}
	List<PropertyInfo> uniforms;
	p_shader->get_shader_uniform_list(&uniforms);
	for (const PropertyInfo &info : uniforms) {
		if (!(info.usage & PROPERTY_USAGE_GROUP) && String(info.name) == p_name) {
			return true;
		}
	}
	return false;
}

// ShaderMaterial exposes uniforms as "shader_parameter/<name>". Accept the short
// name for ergonomics, but never rewrite an explicit dotted path or prefix.
String normalize_property_path(Material *p_material, const String &p_property) {
	String path = p_property.strip_edges();
	ShaderMaterial *shader_material = Object::cast_to<ShaderMaterial>(p_material);
	if (shader_material != nullptr && !path.contains(".") && !path.begins_with("shader_parameter/") &&
			shader_has_uniform(shader_material->get_shader(), path)) {
		return "shader_parameter/" + path;
	}
	return path;
}

// Path and scene-unique id are identity, not material appearance. Letting a
// batch rewrite them would desynchronise ResourceStore's path index.
bool is_identity_property(const String &p_property) {
	return p_property == "resource_path" || p_property == "resource_scene_unique_id";
}

bool read_property_array(const Dictionary &p_args, Array &r_properties, ToolResult &r_failure) {
	r_properties = Array();
	if (!p_args.has("properties")) {
		return true;
	}
	if (p_args["properties"].get_type() != Variant::ARRAY) {
		Dictionary data;
		data["param"] = "properties";
		data["expected"] = "array of strings";
		data["got"] = Variant::get_type_name(p_args["properties"].get_type());
		r_failure = material_failure("invalid_params", "properties must be an array", data);
		return false;
	}
	const Array values = p_args["properties"];
	if (values.size() > MATERIAL_MAX_PROPERTIES) {
		Dictionary data;
		data["limit"] = MATERIAL_MAX_PROPERTIES;
		data["count"] = values.size();
		r_failure = material_failure("too_large", "too many requested properties", data);
		return false;
	}
	for (int i = 0; i < values.size(); i++) {
		if (values[i].get_type() != Variant::STRING) {
			Dictionary data;
			data["index"] = i;
			data["expected"] = "string";
			data["got"] = Variant::get_type_name(values[i].get_type());
			r_failure = material_failure("invalid_params", "properties entries must be strings", data);
			return false;
		}
		r_properties.push_back(values[i]);
	}
	return true;
}

bool collect_properties(Material *p_material, const Array &p_requested, bool p_include, ResourceStore &p_store,
		const String &p_session, Dictionary &r_properties, Array &r_warnings, ToolResult &r_failure) {
	r_properties = Dictionary();
	if (!p_include) {
		return true;
	}
	if (!p_requested.is_empty()) {
		for (int i = 0; i < p_requested.size(); i++) {
			const String requested = p_requested[i];
			const String normalized = normalize_property_path(p_material, requested);
			Resource *target = nullptr;
			PropertyInfo info;
			String error;
			if (!find_property_path(p_material, normalized, target, info, error)) {
				Dictionary data;
				data["property"] = requested;
				data["type"] = p_material->get_class();
				data["reason"] = error;
				data["fix"] = "call material.query without properties to inspect available names";
				r_failure = material_failure("invalid_params", "material has no such property", data);
				return false;
			}
			r_properties[requested] = resource_value::sanitize(target->get(info.name), p_store, p_session, r_warnings);
		}
		return true;
	}
	List<PropertyInfo> properties;
	p_material->get_property_list(&properties);
	int written = 0;
	for (const PropertyInfo &info : properties) {
		if ((info.usage & PROPERTY_USAGE_CATEGORY) || (info.usage & PROPERTY_USAGE_GROUP)) {
			continue;
		}
		if (written >= MATERIAL_MAX_PROPERTIES) {
			r_warnings.push_back("properties truncated at 256 entries");
			break;
		}
		r_properties[String(info.name)] = resource_value::sanitize(p_material->get(info.name), p_store, p_session, r_warnings);
		written++;
	}
	return true;
}

void collect_shader_parameters(ShaderMaterial *p_material, ResourceStore &p_store, const String &p_session,
		Array &r_parameters, Array &r_warnings) {
	Ref<Shader> shader = p_material->get_shader();
	if (shader.is_null()) {
		return;
	}
	List<PropertyInfo> uniforms;
	shader->get_shader_uniform_list(&uniforms);
	int written = 0;
	for (const PropertyInfo &info : uniforms) {
		if (info.usage & PROPERTY_USAGE_GROUP) {
			continue;
		}
		if (written >= MATERIAL_MAX_PROPERTIES) {
			r_warnings.push_back("shader parameters truncated at 256 entries");
			break;
		}
		Dictionary parameter;
		parameter["name"] = String(info.name);
		parameter["type"] = Variant::get_type_name(info.type);
		parameter["hint"] = int(info.hint);
		parameter["hint_string"] = info.hint_string;
		parameter["value"] = resource_value::sanitize(p_material->get_shader_parameter(info.name), p_store, p_session, r_warnings);
		r_parameters.push_back(parameter);
		written++;
	}
}

bool resolve_save_path(ToolContext &p_ctx, const String &p_path, String &r_logical, String &r_absolute, ToolResult &r_failure) {
	PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(p_path);
	if (!resolved.ok) {
		Dictionary data;
		data["path"] = p_path;
		data["reason"] = resolved.error_message;
		r_failure = material_failure(resolved.error_code, "material save path is not allowed", data);
		return false;
	}
	const String extension = resolved.logical.get_extension().to_lower();
	if (extension != "tres" && extension != "res") {
		Dictionary data;
		data["path"] = resolved.logical;
		data["expected"] = ".tres or .res";
		data["got"] = extension;
		r_failure = material_failure("invalid_params", "material save path must end with .tres or .res", data);
		return false;
	}
	r_logical = resolved.logical;
	r_absolute = resolved.absolute;
	return true;
}

bool check_save_destination(const String &p_logical, const String &p_absolute, bool p_overwrite,
		const String &p_current_logical, ToolResult &r_failure) {
	const bool exists = FileAccess::exists(p_absolute);
	const bool same_resource = !p_current_logical.is_empty() && p_logical == p_current_logical;
	if (exists && !p_overwrite && !same_resource) {
		Dictionary data;
		data["path"] = p_logical;
		data["exists"] = true;
		data["fix"] = "pass overwrite=true after confirming the replacement";
		r_failure = material_failure("precondition_failed", "material file already exists", data);
		return false;
	}
	return true;
}

bool load_shader_path(ToolContext &p_ctx, const String &p_path, Ref<Shader> &r_shader, ToolResult &r_failure) {
	PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(p_path);
	if (!resolved.ok) {
		Dictionary data;
		data["path"] = p_path;
		data["reason"] = resolved.error_message;
		r_failure = material_failure(resolved.error_code, "shader path is not allowed", data);
		return false;
	}
	if (!ResourceLoader::exists(resolved.logical)) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["fix"] = "pass a .gdshader or .shader resource path";
		r_failure = material_failure("not_found", "shader does not exist", data);
		return false;
	}
	Ref<Resource> resource = ResourceLoader::load(resolved.logical, "Shader");
	if (resource.is_null()) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["expected"] = "Shader";
		r_failure = material_failure("invalid_params", "resource is not a Shader", data);
		return false;
	}
	Shader *shader = Object::cast_to<Shader>(resource.ptr());
	if (shader == nullptr) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["expected"] = "Shader";
		data["got"] = resource->get_class();
		r_failure = material_failure("invalid_params", "resource is not a Shader", data);
		return false;
	}
	r_shader = Ref<Shader>(shader);
	return true;
}

bool load_texture_path(ToolContext &p_ctx, const String &p_path, Ref<Texture2D> &r_texture, ToolResult &r_failure) {
	if (p_path.is_empty()) {
		r_texture = Ref<Texture2D>();
		return true;
	}
	PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(p_path);
	if (!resolved.ok) {
		Dictionary data;
		data["path"] = p_path;
		data["reason"] = resolved.error_message;
		r_failure = material_failure(resolved.error_code, "texture path is not allowed", data);
		return false;
	}
	if (!ResourceLoader::exists(resolved.logical)) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["fix"] = "pass an imported Texture2D path";
		r_failure = material_failure("not_found", "texture does not exist", data);
		return false;
	}
	Ref<Resource> resource = ResourceLoader::load(resolved.logical, "Texture2D");
	Texture2D *texture = resource.is_valid() ? Object::cast_to<Texture2D>(resource.ptr()) : nullptr;
	if (texture == nullptr) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["expected"] = "Texture2D";
		data["got"] = resource.is_valid() ? resource->get_class() : "null";
		r_failure = material_failure("invalid_params", "resource is not a Texture2D", data);
		return false;
	}
	r_texture = Ref<Texture2D>(texture);
	return true;
}

bool coerce_property_value(Resource *p_target, const PropertyInfo &p_info, const Variant &p_value,
		ResourceStore &p_store, const String &p_session, Variant &r_out, ToolResult &r_failure,
		int p_index, const String &p_op, const String &p_property) {
	String expected;
	String got;
	String code;
	if (!resource_value::coerce(p_value, p_info, p_store, p_session, r_out, expected, got, code)) {
		Dictionary data;
		data["operation_index"] = p_index;
		data["op"] = p_op;
		data["property"] = p_property;
		data["expected"] = expected;
		data["got"] = got;
		data["fix"] = "pass a JSON value compatible with the property type";
		r_failure = material_failure(code.is_empty() ? "invalid_params" : code, "material property value is invalid", data);
		return false;
	}
	// JSON numbers are doubles; real_t properties store floats. Convert here so
	// an unchanged value compares equal and does not create a phantom change.
	if (p_info.type == Variant::FLOAT && r_out.get_type() == Variant::FLOAT) {
		r_out = float(r_out);
	}
	return true;
}

bool set_property_value(Resource *p_target, const String &p_property, const Variant &p_value,
		Vector<JournalEntry> *p_journal, ToolResult &r_failure, int p_index, const String &p_op) {
	if (p_journal != nullptr) {
		JournalEntry entry;
		entry.target = p_target;
		entry.property = p_property;
		entry.old_value = p_target->get(p_property);
		p_journal->push_back(entry);
	}
	bool valid = false;
	p_target->set(p_property, p_value, &valid);
	if (!valid) {
		Dictionary data;
		data["operation_index"] = p_index;
		data["op"] = p_op;
		data["property"] = p_property;
		data["got"] = "set rejected the value";
		r_failure = material_failure("invalid_params", "material property was rejected", data);
		return false;
	}
	return true;
}

void rollback_journal(const Vector<JournalEntry> &p_journal) {
	for (int i = p_journal.size() - 1; i >= 0; i--) {
		const JournalEntry &entry = p_journal[i];
		if (entry.is_shader) {
			if (entry.shader_material != nullptr) {
				entry.shader_material->set_shader(entry.old_shader);
			}
		} else if (entry.target != nullptr) {
			bool valid = false;
			entry.target->set(entry.property, entry.old_value, &valid);
		}
	}
}

String resource_display_path(Resource *p_resource) {
	return p_resource != nullptr ? p_resource->get_path() : String();
}

bool apply_property_change(Resource *p_target, const String &p_leaf, const String &p_property, const Variant &p_value,
		ResourceStore &p_store, const String &p_session, Vector<JournalEntry> *p_journal, Array &r_changes, Array &r_warnings,
		ToolResult &r_failure, int p_index, const String &p_op_name) {
	const Variant old_value = p_target->get(p_leaf);
	if (old_value == p_value) {
		return true;
	}
	if (!set_property_value(p_target, p_leaf, p_value, p_journal, r_failure, p_index, p_op_name)) {
		return false;
	}
	Dictionary change;
	change["operation_index"] = p_index;
	change["op"] = p_op_name;
	change["property"] = p_property;
	change["old"] = resource_value::sanitize(old_value, p_store, p_session, r_warnings);
	change["new"] = resource_value::sanitize(p_target->get(p_leaf), p_store, p_session, r_warnings);
	r_changes.push_back(change);
	return true;
}

bool apply_operations(ToolContext &p_ctx, Material *p_root, const Array &p_operations, ResourceStore &p_store, const String &p_session,
		Vector<JournalEntry> *p_journal, Array &r_changes, Array &r_warnings, ToolResult &r_failure) {
	for (int i = 0; i < p_operations.size(); i++) {
		if (p_operations[i].get_type() != Variant::DICTIONARY) {
			Dictionary data;
			data["operation_index"] = i;
			data["param"] = "operations";
			data["expected"] = "object";
			data["got"] = Variant::get_type_name(p_operations[i].get_type());
			r_failure = material_failure("invalid_params", "each material operation must be an object", data);
			return false;
		}
		const Dictionary op = p_operations[i];
		if (!op.has("op") || op["op"].get_type() != Variant::STRING) {
			Dictionary data;
			data["operation_index"] = i;
			data["param"] = "op";
			data["expected"] = "set|texture|shader";
			data["got"] = op.has("op") ? Variant::get_type_name(op["op"].get_type()) : "missing";
			r_failure = material_failure("invalid_params", "material operation needs a string op", data);
			return false;
		}
		const String op_name = String(op["op"]);

		if (op_name == "set") {
			if (!op.has("property") || op["property"].get_type() != Variant::STRING) {
				set_op_error(r_failure, "invalid_params", "set needs a property name", i, op_name, "property");
				return false;
			}
			if (!op.has("value")) {
				set_op_error(r_failure, "invalid_params", "set needs a value", i, op_name, "value");
				return false;
			}
			const String property = normalize_property_path(p_root, op["property"]);
			if (is_identity_property(property)) {
				Dictionary data;
				data["operation_index"] = i;
				data["op"] = op_name;
				data["property"] = property;
				data["expected"] = "appearance property";
				data["got"] = "identity property";
				r_failure = material_failure("invalid_params", "material identity properties cannot be changed here", data);
				return false;
			}
			Resource *target = nullptr;
			PropertyInfo info;
			String error;
			if (!find_property_path(p_root, property, target, info, error)) {
				Dictionary data;
				data["operation_index"] = i;
				data["op"] = op_name;
				data["property"] = property;
				data["reason"] = error;
				data["fix"] = "call material.query to inspect available names";
				r_failure = material_failure("invalid_params", "material property path is invalid", data);
				return false;
			}
			const String leaf = String(info.name);
			if (info.usage & PROPERTY_USAGE_READ_ONLY) {
				Dictionary data;
				data["operation_index"] = i;
				data["op"] = op_name;
				data["property"] = property;
				data["expected"] = "writable property";
				data["got"] = "read-only";
				r_failure = material_failure("invalid_params", "material property is read-only", data);
				return false;
			}
			Variant value;
			if (!coerce_property_value(target, info, op["value"], p_store, p_session, value, r_failure, i, op_name, property)) {
				return false;
			}
			if (!apply_property_change(target, leaf, property, value, p_store, p_session, p_journal, r_changes, r_warnings, r_failure, i, op_name)) {
				return false;
			}
			continue;
		}

		if (op_name == "texture") {
			if (!op.has("property") || op["property"].get_type() != Variant::STRING) {
				set_op_error(r_failure, "invalid_params", "texture needs a property name", i, op_name, "property");
				return false;
			}
			if (!op.has("texture") || op["texture"].get_type() != Variant::STRING) {
				set_op_error(r_failure, "invalid_params", "texture needs a texture path", i, op_name, "texture");
				return false;
			}
			const String property = normalize_property_path(p_root, op["property"]);
			Resource *target = nullptr;
			PropertyInfo info;
			String error;
			if (!find_property_path(p_root, property, target, info, error)) {
				Dictionary data;
				data["operation_index"] = i;
				data["op"] = op_name;
				data["property"] = property;
				data["reason"] = error;
				data["fix"] = "call material.query to inspect available names";
				r_failure = material_failure("invalid_params", "material texture property is invalid", data);
				return false;
			}
			const String leaf = String(info.name);
			if (info.usage & PROPERTY_USAGE_READ_ONLY) {
				Dictionary data;
				data["operation_index"] = i;
				data["op"] = op_name;
				data["property"] = property;
				data["expected"] = "writable texture property";
				data["got"] = "read-only";
				r_failure = material_failure("invalid_params", "material texture property is read-only", data);
				return false;
			}
			Ref<Texture2D> texture;
			if (!load_texture_path(p_ctx, String(op["texture"]), texture, r_failure)) {
				return false;
			}
			Variant value;
			if (texture.is_valid()) {
				value = Variant(texture.ptr());
			}
			if (!coerce_property_value(target, info, value, p_store, p_session, value, r_failure, i, op_name, property)) {
				return false;
			}
			if (!apply_property_change(target, leaf, property, value, p_store, p_session, p_journal, r_changes, r_warnings, r_failure, i, op_name)) {
				return false;
			}
			continue;
		}

		if (op_name == "shader") {
			ShaderMaterial *shader_material = Object::cast_to<ShaderMaterial>(p_root);
			if (shader_material == nullptr) {
				Dictionary data;
				data["operation_index"] = i;
				data["op"] = op_name;
				data["expected"] = "ShaderMaterial";
				data["got"] = p_root->get_class();
				r_failure = material_failure("invalid_params", "only ShaderMaterial has a shader", data);
				return false;
			}
			if (!op.has("shader") || op["shader"].get_type() != Variant::STRING) {
				set_op_error(r_failure, "invalid_params", "shader operation needs a shader path", i, op_name, "shader");
				return false;
			}
			Ref<Shader> shader;
			const String shader_path = String(op["shader"]).strip_edges();
			if (!shader_path.is_empty()) {
				if (!load_shader_path(p_ctx, shader_path, shader, r_failure)) {
					return false;
				}
			}
			const Ref<Shader> old_shader = shader_material->get_shader();
			if (old_shader != shader) {
				if (p_journal != nullptr) {
					JournalEntry entry;
					entry.is_shader = true;
					entry.shader_material = shader_material;
					entry.old_shader = old_shader;
					p_journal->push_back(entry);
				}
				shader_material->set_shader(shader);
				Dictionary change;
				change["operation_index"] = i;
				change["op"] = op_name;
				change["property"] = "shader";
				change["old"] = resource_display_path(old_shader.ptr());
				change["new"] = resource_display_path(shader.ptr());
				r_changes.push_back(change);
			}
			continue;
		}

		Array allowed;
		allowed.push_back("set");
		allowed.push_back("texture");
		allowed.push_back("shader");
		Dictionary data;
		data["operation_index"] = i;
		data["op"] = op_name;
		data["allowed"] = allowed;
		r_failure = material_failure("invalid_params", "unknown material operation", data);
		return false;
	}
	return true;
}

bool apply_properties_to_new_material(Material *p_material, const Dictionary &p_properties, ResourceStore &p_store,
		const String &p_session, Array &r_warnings, ToolResult &r_failure) {
	const Array keys = p_properties.keys();
	for (int i = 0; i < keys.size(); i++) {
		if (keys[i].get_type() != Variant::STRING) {
			Dictionary data;
			data["param"] = "properties";
			data["expected"] = "object with string keys";
			data["got"] = Variant::get_type_name(keys[i].get_type());
			r_failure = material_failure("invalid_params", "material properties keys must be strings", data);
			return false;
		}
		const String raw_property = keys[i];
		const String property = normalize_property_path(p_material, raw_property);
		if (is_identity_property(property)) {
			Dictionary data;
			data["property"] = property;
			data["expected"] = "appearance property";
			data["got"] = "identity property";
			r_failure = material_failure("invalid_params", "material identity properties cannot be changed here", data);
			return false;
		}
		Resource *target = nullptr;
		PropertyInfo info;
		String error;
		if (!find_property_path(p_material, property, target, info, error)) {
			Dictionary data;
			data["property"] = property;
			data["reason"] = error;
			r_failure = material_failure("invalid_params", "material property path is invalid", data);
			return false;
		}
		const String leaf = String(info.name);
		if (info.usage & PROPERTY_USAGE_READ_ONLY) {
			Dictionary data;
			data["property"] = property;
			data["expected"] = "writable property";
			data["got"] = "read-only";
			r_failure = material_failure("invalid_params", "material property is read-only", data);
			return false;
		}
		Variant value;
		if (!coerce_property_value(target, info, p_properties[keys[i]], p_store, p_session, value, r_failure, i, "create", property)) {
			return false;
		}
		ToolResult set_failure;
		if (!set_property_value(target, leaf, value, nullptr, set_failure, i, "create")) {
			r_failure = set_failure;
			return false;
		}
	}
	return true;
}

} // namespace

#ifdef TOOLS_ENABLED
static String base64_encode(const Vector<uint8_t> &p_data) {
	static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	Vector<char> out;
	out.resize(((p_data.size() + 2) / 3) * 4 + 1);
	int write = 0;
	for (int i = 0; i < p_data.size(); i += 3) {
		const uint32_t b0 = p_data[i];
		const uint32_t b1 = i + 1 < p_data.size() ? p_data[i + 1] : 0;
		const uint32_t b2 = i + 2 < p_data.size() ? p_data[i + 2] : 0;
		const uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
		out.write[write++] = table[(triple >> 18) & 0x3F];
		out.write[write++] = table[(triple >> 12) & 0x3F];
		out.write[write++] = i + 1 < p_data.size() ? table[(triple >> 6) & 0x3F] : '=';
		out.write[write++] = i + 2 < p_data.size() ? table[triple & 0x3F] : '=';
	}
	return String::utf8(out.ptr(), write);
}

ToolResult material_preview_result(Material *p_material, const String &p_path, int p_size, Dictionary &r_data) {
	(void)p_material;
	if (p_path.is_empty()) {
		Dictionary data;
		data["param"] = "path";
		data["fix"] = "save the material with material.mutate save=true and query it by path for a preview";
		return material_failure("precondition_failed", "material preview needs a saved res:// material path", data);
	}
	EditorResourcePreview *previewer = EditorResourcePreview::get_singleton();
	if (previewer == nullptr) {
		return material_failure("precondition_failed", "the editor resource preview service is unavailable");
	}
	const EditorResourcePreview::PreviewItem item = previewer->get_resource_preview_if_available(p_path);
	if (item.preview.is_null()) {
		previewer->queue_resource_preview(p_path, Callable());
		r_data["preview"] = Variant();
		r_data["preview_pending"] = true;
		r_data["preview_size"] = p_size;
		ToolResult pending;
		pending.ok = true;
		return pending;
	}
	const Ref<Image> image = item.preview->get_image();
	if (image.is_null() || image->get_width() <= 0 || image->get_height() <= 0) {
		Dictionary data;
		data["reason"] = "preview texture has no image data";
		return material_failure("no_render_output", "material preview has no render output", data);
	}
	const Vector<uint8_t> png = image->save_png_to_buffer();
	if (png.is_empty()) {
		Dictionary data;
		data["reason"] = "PNG encoding produced no bytes";
		return material_failure("no_render_output", "material preview could not be encoded", data);
	}
	Dictionary preview;
	preview["width"] = image->get_width();
	preview["height"] = image->get_height();
	preview["format"] = "png";
	preview["bytes"] = png.size();
	preview["base64"] = base64_encode(png);
	r_data["preview"] = preview;
	r_data["preview_encoding"] = "base64";
	r_data["preview_mime"] = "image/png";
	r_data["preview_pending"] = false;
	ToolResult result;
	result.ok = true;
	return result;
}
#endif

ToolResult tool_material_query(ToolContext &p_ctx) {
	MaterialTarget target;
	ToolResult failure;
	if (!resolve_material_target(p_ctx, p_ctx.args, target, failure)) {
		return failure;
	}
	Array requested;
	if (!read_property_array(p_ctx.args, requested, failure)) {
		return failure;
	}
	const bool include_properties = !p_ctx.args.has("include_properties") || bool(p_ctx.args["include_properties"]);
	const bool include_shader_parameters = !p_ctx.args.has("include_shader_parameters") ||
			bool(p_ctx.args["include_shader_parameters"]);
	ResourceStore &store = p_ctx.host->get_resource_store();
	Array warnings;
	Dictionary properties;
	if (!collect_properties(target.material.ptr(), requested, include_properties, store, p_ctx.session_id, properties, warnings, failure)) {
		return failure;
	}

	Dictionary data;
	data["handle"] = target.handle;
	data["path"] = target.path;
	data["type"] = target.material->get_class();
	data["revision"] = int64_t(store.revision_of(target.handle));
	data["handle_count"] = store.handle_count();
	if (include_properties) {
		data["properties"] = properties;
	}
	ShaderMaterial *shader_material = Object::cast_to<ShaderMaterial>(target.material.ptr());
	if (shader_material != nullptr) {
		Ref<Shader> shader = shader_material->get_shader();
		if (shader.is_valid()) {
			Dictionary shader_info;
			shader_info["path"] = shader->get_path();
			shader_info["type"] = shader->get_class();
			data["shader"] = shader_info;
		} else {
			data["shader"] = Variant();
		}
		if (include_shader_parameters) {
			Array parameters;
			collect_shader_parameters(shader_material, store, p_ctx.session_id, parameters, warnings);
			data["shader_parameters"] = parameters;
		}
	}

	bool preview = false;
	if (p_ctx.args.has("preview") && p_ctx.args["preview"].get_type() != Variant::BOOL) {
		return material_failure("invalid_params", "preview must be a bool");
	}
	if (p_ctx.args.has("preview")) {
		preview = bool(p_ctx.args["preview"]);
	}
	int preview_size = 256;
	if (p_ctx.args.has("preview_size")) {
		if (p_ctx.args["preview_size"].get_type() != Variant::INT) {
			return material_failure("invalid_params", "preview_size must be an int");
		}
		const int64_t requested_size = p_ctx.args["preview_size"];
		if (requested_size < 64 || requested_size > 1024) {
			Dictionary error;
			error["param"] = "preview_size";
			error["min"] = 64;
			error["max"] = 1024;
			return material_failure("invalid_params", "preview_size must be between 64 and 1024", error);
		}
		preview_size = int(requested_size);
	}
	if (preview && (preview_size < 64 || preview_size > 1024)) {
		Dictionary error;
		error["param"] = "preview_size";
		error["min"] = 64;
		error["max"] = 1024;
		return material_failure("invalid_params", "preview_size must be between 64 and 1024", error);
	}
	if (preview) {
#ifdef TOOLS_ENABLED
		data["preview_requested"] = true;
		ToolResult preview_failure = material_preview_result(target.material.ptr(), target.path, preview_size, data);
		if (!preview_failure.ok) {
			data["preview"] = Variant();
			return preview_failure;
		}
#else
		data["preview_requested"] = true;
		data["preview"] = Variant();
		return material_failure("unsupported", "material preview is only available in an editor build");
#endif
	}
	return ToolResult::success(data, warnings);
}

ToolResult tool_material_mutate(ToolContext &p_ctx) {
	const Dictionary &args = p_ctx.args;
	if (!args.has("action") || args["action"].get_type() != Variant::STRING) {
		Dictionary data;
		data["param"] = "action";
		data["expected"] = "create|apply";
		data["got"] = "missing";
		return material_failure("invalid_params", "material.mutate needs an action", data);
	}
	const String action = String(args["action"]).strip_edges();
	ResourceStore &store = p_ctx.host->get_resource_store();

	if (action == "create") {
		if (!args.has("type") || args["type"].get_type() != Variant::STRING || String(args["type"]).strip_edges().is_empty()) {
			Dictionary data;
			data["param"] = "type";
			data["expected"] = "instantiable Material subclass";
			data["got"] = "missing";
			return material_failure("invalid_params", "material create needs a type", data);
		}
		const String type = String(args["type"]).strip_edges();
		if (!ClassDB::class_exists(type) || !ClassDB::is_parent_class(StringName(type), StringName("Material")) ||
				!ClassDB::can_instantiate(StringName(type))) {
			Dictionary data;
			data["type"] = type;
			data["expected"] = "instantiable Material subclass";
			return material_failure("invalid_params", "material type is unknown or not instantiable", data);
		}
		Object *raw = ClassDB::instantiate(StringName(type));
		Material *raw_material = Object::cast_to<Material>(raw);
		if (raw_material == nullptr) {
			if (raw != nullptr) {
				memdelete(raw);
			}
			Dictionary data;
			data["type"] = type;
			data["expected"] = "Material";
			return material_failure("invalid_params", "type is not a Material", data);
		}
		Ref<Material> material = Ref<Material>(raw_material);
		Array warnings;

		if (args.has("shader")) {
			if (args["shader"].get_type() != Variant::STRING) {
				Dictionary data;
				data["param"] = "shader";
				data["expected"] = "shader path";
				data["got"] = Variant::get_type_name(args["shader"].get_type());
				return material_failure("invalid_params", "shader must be a path string", data);
			}
			ShaderMaterial *shader_material = Object::cast_to<ShaderMaterial>(material.ptr());
			if (shader_material == nullptr) {
				Dictionary data;
				data["type"] = type;
				data["expected"] = "ShaderMaterial when shader is set";
				return material_failure("invalid_params", "only ShaderMaterial accepts a shader", data);
			}
			Ref<Shader> shader;
			const String shader_path = String(args["shader"]).strip_edges();
			if (!shader_path.is_empty()) {
				ToolResult shader_failure;
				if (!load_shader_path(p_ctx, shader_path, shader, shader_failure)) {
					return shader_failure;
				}
			}
			shader_material->set_shader(shader);
		}

		if (args.has("properties")) {
			if (args["properties"].get_type() != Variant::DICTIONARY) {
				Dictionary data;
				data["param"] = "properties";
				data["expected"] = "object";
				data["got"] = Variant::get_type_name(args["properties"].get_type());
				return material_failure("invalid_params", "properties must be an object", data);
			}
			const Dictionary properties = args["properties"];
			ToolResult property_failure;
			if (!apply_properties_to_new_material(material.ptr(), properties, store, p_ctx.session_id, warnings, property_failure)) {
				return property_failure;
			}
		}

		const bool save = args.has("save") && bool(args["save"]);
		const bool overwrite = args.has("overwrite") && bool(args["overwrite"]);
		String save_path;
		if (args.has("save_path") && args["save_path"].get_type() == Variant::STRING) {
			save_path = String(args["save_path"]).strip_edges();
		}
		if (save_path.is_empty() && args.has("path") && args["path"].get_type() == Variant::STRING) {
			save_path = String(args["path"]).strip_edges();
		}
		String logical_path;
		String absolute_path;
		if (save) {
			if (save_path.is_empty()) {
				Dictionary data;
				data["param"] = "save_path";
				data["fix"] = "pass path or save_path when save=true";
				return material_failure("precondition_failed", "material create needs a save path", data);
			}
			ToolResult path_failure;
			if (!resolve_save_path(p_ctx, save_path, logical_path, absolute_path, path_failure)) {
				return path_failure;
			}
			ToolResult destination_failure;
			if (!check_save_destination(logical_path, absolute_path, overwrite, String(), destination_failure)) {
				return destination_failure;
			}
		}
		if (!p_ctx.dry_run && save && !p_ctx.confirmed) {
			Dictionary data;
			data["confirm_request"] = "material.mutate create save";
			data["path"] = logical_path;
			return material_failure(err::CONFIRMATION_REQUIRED, "material create needs confirmation to write a file", data);
		}

		Dictionary data;
		data["action"] = action;
		data["type"] = type;
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["save_requested"] = save;
		data["saved"] = false;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_create"] = true;
			data["would_save"] = save;
			data["save_path"] = logical_path;
			return ToolResult::success(data, warnings);
		}
		if (save) {
			const Error save_error = ResourceSaver::save(material, logical_path, ResourceSaver::FLAG_CHANGE_PATH);
			if (save_error != OK) {
				Dictionary fail_data;
				fail_data["path"] = logical_path;
				fail_data["error"] = int(save_error);
				fail_data["fix"] = "check that the target directory exists and is writable";
				return material_failure("write_failed", "material could not be saved", fail_data);
			}
			data["saved"] = true;
		}
		String code;
		String message;
		int handle = save ? store.handle_at_path(logical_path) : 0;
		if (handle > 0) {
			if (!store.replace_resource(handle, material)) {
				Dictionary fail_data;
				fail_data["type"] = type;
				fail_data["path"] = logical_path;
				return material_failure("internal", "material handle could not be replaced", fail_data);
			}
		} else {
			handle = store.acquire(material, save ? logical_path : String(), p_ctx.session_id, code, message);
		}
		if (handle == 0) {
			Dictionary fail_data;
			fail_data["type"] = type;
			fail_data["reason"] = message;
			return material_failure(code.is_empty() ? "internal" : code, message, fail_data);
		}
		data["handle"] = handle;
		data["path"] = store.path_of(handle);
		data["revision"] = int64_t(store.revision_of(handle));
		return ToolResult::success(data, warnings);
	}

	if (action != "apply") {
		Dictionary data;
		data["action"] = action;
		data["expected"] = "create|apply";
		return material_failure("invalid_params", "unknown material.mutate action", data);
	}

	MaterialTarget target;
	ToolResult target_failure;
	if (!resolve_material_target(p_ctx, args, target, target_failure)) {
		return target_failure;
	}
	if (!args.has("operations") || args["operations"].get_type() != Variant::ARRAY) {
		Dictionary data;
		data["param"] = "operations";
		data["expected"] = "array";
		data["got"] = args.has("operations") ? Variant::get_type_name(args["operations"].get_type()) : "missing";
		return material_failure("invalid_params", "material apply needs operations", data);
	}
	const Array operations = args["operations"];
	if (operations.is_empty()) {
		Dictionary data;
		data["param"] = "operations";
		data["fix"] = "pass at least one operation";
		return material_failure("invalid_params", "material operations must not be empty", data);
	}
	if (operations.size() > MATERIAL_MAX_OPERATIONS) {
		Dictionary data;
		data["limit"] = MATERIAL_MAX_OPERATIONS;
		data["count"] = operations.size();
		return material_failure("too_large", "too many material operations", data);
	}
	for (int i = 0; i < operations.size(); i++) {
		if (operations[i].get_type() != Variant::DICTIONARY) {
			Dictionary data;
			data["operation_index"] = i;
			data["param"] = "operations";
			data["expected"] = "object";
			data["got"] = Variant::get_type_name(operations[i].get_type());
			return material_failure("invalid_params", "each material operation must be an object", data);
		}
	}

	const bool save = args.has("save") && bool(args["save"]);
	const bool overwrite = args.has("overwrite") && bool(args["overwrite"]);
	String logical_path = target.path;
	if (args.has("save_path") && args["save_path"].get_type() == Variant::STRING &&
			!String(args["save_path"]).strip_edges().is_empty()) {
		logical_path = String(args["save_path"]).strip_edges();
	}
	String absolute_path;
	if (save) {
		if (logical_path.is_empty()) {
			Dictionary data;
			data["param"] = "save_path";
			data["fix"] = "pass save_path for an in-memory material";
			return material_failure("precondition_failed", "material has no save path", data);
		}
		ToolResult path_failure;
		const String requested_path = logical_path;
		if (!resolve_save_path(p_ctx, requested_path, logical_path, absolute_path, path_failure)) {
			return path_failure;
		}
		ToolResult destination_failure;
		if (!check_save_destination(logical_path, absolute_path, overwrite, target.path, destination_failure)) {
			return destination_failure;
		}
	}

	// Validate the whole batch against a duplicate first. This also makes
	// dry_run safe even when a shader operation changes which parameters exist.
	Ref<Resource> duplicate = target.material->duplicate(true);
	Material *shadow_material = duplicate.is_valid() ? Object::cast_to<Material>(duplicate.ptr()) : nullptr;
	if (shadow_material == nullptr) {
		Dictionary data;
		data["handle"] = target.handle;
		data["type"] = target.material->get_class();
		return material_failure("internal", "material could not be duplicated for validation", data);
	}
	Array shadow_changes;
	Array warnings;
	ToolResult validation_failure;
	if (!apply_operations(p_ctx, shadow_material, operations, store, p_ctx.session_id, nullptr, shadow_changes, warnings,
				validation_failure)) {
		return validation_failure;
	}

	Dictionary data;
	data["action"] = action;
	data["handle"] = target.handle;
	data["path"] = target.path;
	data["type"] = target.material->get_class();
	data["operation_count"] = operations.size();
	data["changed"] = !shadow_changes.is_empty();
	data["changes"] = shadow_changes;
	data["applied"] = false;
	data["dry_run"] = p_ctx.dry_run;
	data["undo_recorded"] = false;
	data["save_requested"] = save;
	data["saved"] = false;
	if (p_ctx.dry_run) {
		data["would_apply"] = true;
		data["save_path"] = logical_path;
		return ToolResult::success(data, warnings);
	}
	if (save && !p_ctx.confirmed) {
		Dictionary confirm_data;
		confirm_data["confirm_request"] = "material.mutate apply save";
		confirm_data["path"] = logical_path;
		confirm_data["operation_count"] = operations.size();
		return material_failure(err::CONFIRMATION_REQUIRED, "material save needs confirmation", confirm_data);
	}

	Vector<JournalEntry> journal;
	Array live_changes;
	ToolResult apply_failure;
	if (!apply_operations(p_ctx, target.material.ptr(), operations, store, p_ctx.session_id, &journal, live_changes, warnings,
				apply_failure)) {
		rollback_journal(journal);
		apply_failure.data["rolled_back"] = true;
		return apply_failure;
	}
	if (save) {
		const Error save_error = ResourceSaver::save(target.material, logical_path, ResourceSaver::FLAG_CHANGE_PATH);
		if (save_error != OK) {
			rollback_journal(journal);
			Dictionary fail_data;
			fail_data["handle"] = target.handle;
			fail_data["path"] = logical_path;
			fail_data["error"] = int(save_error);
			fail_data["rolled_back"] = true;
			fail_data["fix"] = "check that the target directory exists and is writable";
			return material_failure("write_failed", "material could not be saved", fail_data);
		}
		store.assign_path(target.handle, logical_path);
		data["path"] = logical_path;
		data["saved"] = true;
	}
	if (!live_changes.is_empty()) {
		store.bump_revision(target.handle);
	}
	data["revision"] = int64_t(store.revision_of(target.handle));
	data["applied"] = true;
	return ToolResult::success(data, warnings);
}

} // namespace agent
