#include "material/shader_tools.h"

#include "agent_host.h"
#include "core/errors.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/path_sandbox.h"
#include "scene/resources/shader.h"
#include "scene/resources/shader_include.h"
#include "servers/rendering/rendering_server.h"
#include "servers/rendering/rendering_server_enums.h"
#include "servers/rendering/shader_language.h"
#include "servers/rendering/shader_preprocessor.h"
#include "servers/rendering/shader_types.h"

namespace agent {

namespace {

constexpr int SHADER_MAX_CODE_BYTES = 256 * 1024;

ToolResult shader_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

bool shader_extension(const String &p_path, bool &r_include) {
	const String extension = p_path.get_extension().to_lower();
	if (extension == "gdshader") {
		r_include = false;
		return true;
	}
	if (extension == "gdshaderinc") {
		r_include = true;
		return true;
	}
	return false;
}

String shader_type_from_code(const String &p_code) {
	const PackedStringArray lines = p_code.split("\n");
	for (int i = 0; i < lines.size(); i++) {
		const String line = lines[i].strip_edges();
		if (line.is_empty() || line.begins_with("//")) {
			continue;
		}
		if (!line.begins_with("shader_type")) {
			continue;
		}
		String value = line.trim_prefix("shader_type").strip_edges();
		const int semicolon = value.find(";");
		if (semicolon >= 0) {
			value = value.substr(0, semicolon);
		}
		return value.strip_edges();
	}
	return String();
}

bool shader_mode_from_type(const String &p_type, RSE::ShaderMode &r_mode, Shader::Mode &r_shader_mode) {
	if (p_type == "spatial") {
		r_mode = RSE::SHADER_SPATIAL;
		r_shader_mode = Shader::MODE_SPATIAL;
		return true;
	}
	if (p_type == "canvas_item") {
		r_mode = RSE::SHADER_CANVAS_ITEM;
		r_shader_mode = Shader::MODE_CANVAS_ITEM;
		return true;
	}
	if (p_type == "particles") {
		r_mode = RSE::SHADER_PARTICLES;
		r_shader_mode = Shader::MODE_PARTICLES;
		return true;
	}
	if (p_type == "sky") {
		r_mode = RSE::SHADER_SKY;
		r_shader_mode = Shader::MODE_SKY;
		return true;
	}
	if (p_type == "fog") {
		r_mode = RSE::SHADER_FOG;
		r_shader_mode = Shader::MODE_FOG;
		return true;
	}
	if (p_type == "texture_blit") {
		r_mode = RSE::SHADER_TEXTURE_BLIT;
		r_shader_mode = Shader::MODE_TEXTURE_BLIT;
		return true;
	}
	return false;
}

String shader_mode_name(Shader::Mode p_mode) {
	switch (p_mode) {
		case Shader::MODE_SPATIAL:
			return "spatial";
		case Shader::MODE_CANVAS_ITEM:
			return "canvas_item";
		case Shader::MODE_PARTICLES:
			return "particles";
		case Shader::MODE_SKY:
			return "sky";
		case Shader::MODE_FOG:
			return "fog";
		case Shader::MODE_TEXTURE_BLIT:
			return "texture_blit";
		default:
			return "unknown";
	}
}

ShaderLanguage::DataType global_shader_uniform_type(const StringName &p_name) {
	RenderingServer *rs = RenderingServer::get_singleton();
	if (rs == nullptr) {
		return ShaderLanguage::TYPE_VOID;
	}
	const RSE::GlobalShaderParameterType type = rs->global_shader_parameter_get_type(p_name);
	return (ShaderLanguage::DataType)RenderingServer::global_shader_uniform_type_get_shader_datatype(type);
}

struct ShaderValidation {
	bool ok = false;
	Error error = OK;
	String error_text;
	int error_line = 0;
	String shader_type;
	String mode;
	int preprocessed_bytes = 0;
	Array includes;
};

bool validate_shader_code(const String &p_code, const String &p_filename, bool p_is_include,
		ShaderValidation &r_validation) {
	r_validation = ShaderValidation();
	r_validation.shader_type = p_is_include ? "include" : shader_type_from_code(p_code);
	if (p_code.is_empty()) {
		r_validation.error = ERR_INVALID_DATA;
		r_validation.error_text = "shader code is empty";
		return false;
	}

	ShaderLanguage::ShaderCompileInfo info;
	ShaderTypes *shader_types = ShaderTypes::get_singleton();
	if (shader_types == nullptr) {
		r_validation.error = ERR_UNAVAILABLE;
		r_validation.error_text = "ShaderTypes singleton is unavailable";
		return false;
	}
	RSE::ShaderMode mode = RSE::SHADER_SPATIAL;
	Shader::Mode shader_mode = Shader::MODE_SPATIAL;
	if (!p_is_include && !shader_mode_from_type(r_validation.shader_type, mode, shader_mode)) {
		r_validation.error = ERR_INVALID_DATA;
		r_validation.error_text = "unsupported or missing shader_type; expected spatial, canvas_item, particles, sky, fog or texture_blit";
		return false;
	}
	r_validation.mode = p_is_include ? "include" : r_validation.shader_type;
	info.functions = shader_types->get_functions(mode);
	info.render_modes = shader_types->get_modes(mode);
	info.stencil_modes = shader_types->get_stencil_modes(mode);
	info.shader_types = shader_types->get_types();
	info.global_shader_uniform_type_func = global_shader_uniform_type;
	info.is_include = p_is_include;

	ShaderPreprocessor preprocessor;
	String preprocessed;
	HashSet<Ref<ShaderInclude>> include_resources;
	const String filename = p_filename.is_empty()
			? (p_is_include ? "res://__agent_shader_validate.gdshaderinc" : "res://__agent_shader_validate.gdshader")
			: p_filename;
		const Error preprocess_error = preprocessor.preprocess(p_code, filename, preprocessed, &include_resources);
	r_validation.preprocessed_bytes = preprocessed.utf8().length();
	if (preprocess_error != OK) {
		r_validation.error = preprocess_error;
		r_validation.error_text = "shader preprocessing failed; check #include paths and conditional directives";
		for (const Ref<ShaderInclude> &include : include_resources) {
			if (include.is_valid()) {
				r_validation.includes.push_back(include->get_path());
			}
		}
		return false;
	}

	ShaderLanguage language;
	const Error compile_error = language.compile(preprocessed, info);
	r_validation.error = compile_error;
	if (compile_error != OK) {
		r_validation.error_text = language.get_error_text();
		r_validation.error_line = language.get_error_line();
		const Vector<ShaderLanguage::FilePosition> positions = language.get_include_positions();
		for (int i = 0; i < positions.size(); i++) {
			Dictionary item;
			item["file"] = positions[i].file;
			item["line"] = positions[i].line;
			r_validation.includes.push_back(item);
		}
		return false;
	}
	r_validation.ok = true;
	return true;
}

Dictionary shader_uniform_to_dictionary(const PropertyInfo &p_info) {
	Dictionary out;
	out["name"] = String(p_info.name);
	out["type"] = Variant::get_type_name(p_info.type);
	out["type_id"] = int(p_info.type);
	out["class_name"] = p_info.class_name;
	out["hint"] = int(p_info.hint);
	out["hint_string"] = p_info.hint_string;
	out["usage"] = int(p_info.usage);
	return out;
}

bool resolve_shader_path(ToolContext &p_ctx, const String &p_path, PathResolution &r_resolved, bool &r_include,
		ToolResult &r_failure) {
	r_resolved = p_ctx.host->get_path_sandbox().resolve(p_path);
	if (!r_resolved.ok) {
		Dictionary data;
		data["path"] = p_path;
		data["reason"] = r_resolved.error_message;
		r_failure = shader_failure(r_resolved.error_code, "shader path is not allowed", data);
		return false;
	}
	if (!shader_extension(r_resolved.logical, r_include)) {
		Dictionary data;
		data["path"] = r_resolved.logical;
		data["fix"] = "use a .gdshader or .gdshaderinc file";
		r_failure = shader_failure("invalid_params", "unsupported shader extension", data);
		return false;
	}
	return true;
}

} // namespace

ToolResult tool_shader_query(ToolContext &p_ctx) {
	const String path = String(p_ctx.args.get("path", "")).strip_edges();
	if (path.is_empty()) {
		return shader_failure("invalid_params", "path is required");
	}
	PathResolution resolved;
	bool is_include = false;
	ToolResult failure;
	if (!resolve_shader_path(p_ctx, path, resolved, is_include, failure)) {
		return failure;
	}
	if (!FileAccess::exists(resolved.absolute)) {
		Dictionary data;
		data["path"] = resolved.logical;
		return shader_failure("not_found", "shader file does not exist", data);
	}
	Error read_error = OK;
	const String code = FileAccess::get_file_as_string(resolved.absolute, &read_error);
	if (read_error != OK) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["error"] = int(read_error);
		return shader_failure("read_failed", "shader file could not be read", data);
	}

	Dictionary data;
	data["path"] = resolved.logical;
	data["include"] = is_include;
	data["byte_count"] = code.utf8().length();
	data["line_count"] = code.split("\n").size();
	data["shader_type"] = is_include ? "include" : shader_type_from_code(code);
	data["mode"] = data["shader_type"];
	if (p_ctx.args.has("include_code") && bool(p_ctx.args["include_code"])) {
		data["code"] = code;
	}

	const bool include_uniforms = !p_ctx.args.has("include_uniforms") || bool(p_ctx.args["include_uniforms"]);
	if (include_uniforms && !is_include) {
		Error load_error = OK;
		Ref<Resource> resource = ResourceLoader::load(resolved.logical, String(), ResourceLoader::CACHE_MODE_IGNORE, &load_error);
		Ref<Shader> shader = resource;
		if (shader.is_valid()) {
			data["mode"] = shader_mode_name(shader->get_mode());
			List<PropertyInfo> uniforms;
			shader->get_shader_uniform_list(&uniforms);
			Array out;
			for (const PropertyInfo &info : uniforms) {
				out.push_back(shader_uniform_to_dictionary(info));
			}
			data["uniforms"] = out;
			data["uniform_count"] = out.size();
			data["valid"] = true;
		} else {
			data["uniforms"] = Array();
			data["uniform_count"] = 0;
			data["valid"] = false;
			data["load_error"] = int(load_error);
		}
	} else {
		data["uniforms"] = Array();
		data["uniform_count"] = 0;
	}
	return ToolResult::success(data);
}

ToolResult tool_shader_validate(ToolContext &p_ctx) {
	const String path = String(p_ctx.args.get("path", "")).strip_edges();
	const bool has_code = p_ctx.args.has("code");
	if (path.is_empty() && !has_code) {
		return shader_failure("invalid_params", "path or code is required");
	}

	String code;
	String logical_path;
	bool is_include = false;
	if (has_code) {
		if (p_ctx.args["code"].get_type() != Variant::STRING) {
			return shader_failure("invalid_params", "code must be a string");
		}
		code = String(p_ctx.args["code"]);
		if (p_ctx.args.has("is_include")) {
			is_include = bool(p_ctx.args["is_include"]);
		}
		if (!path.is_empty()) {
			PathResolution resolved;
			ToolResult failure;
			if (!resolve_shader_path(p_ctx, path, resolved, is_include, failure)) {
				return failure;
			}
			logical_path = resolved.logical;
		}
	} else {
		PathResolution resolved;
		ToolResult failure;
		if (!resolve_shader_path(p_ctx, path, resolved, is_include, failure)) {
			return failure;
		}
		if (!FileAccess::exists(resolved.absolute)) {
			Dictionary data;
			data["path"] = resolved.logical;
			return shader_failure("not_found", "shader file does not exist", data);
		}
		Error read_error = OK;
		code = FileAccess::get_file_as_string(resolved.absolute, &read_error);
		if (read_error != OK) {
			Dictionary data;
			data["path"] = resolved.logical;
			data["error"] = int(read_error);
			return shader_failure("read_failed", "shader file could not be read", data);
		}
		logical_path = resolved.logical;
	}

	if (code.utf8().length() > SHADER_MAX_CODE_BYTES) {
		Dictionary data;
		data["bytes"] = code.utf8().length();
		data["limit"] = SHADER_MAX_CODE_BYTES;
		return shader_failure("too_large", "shader code is too large", data);
	}

	ShaderValidation validation;
	const bool valid = validate_shader_code(code, logical_path, is_include, validation);
	Dictionary data;
	data["valid"] = valid;
	data["path"] = logical_path;
	data["include"] = is_include;
	data["shader_type"] = validation.shader_type;
	data["mode"] = validation.mode;
	data["byte_count"] = code.utf8().length();
	data["line_count"] = code.split("\n").size();
	data["preprocessed_bytes"] = validation.preprocessed_bytes;
	data["includes"] = validation.includes;
	if (!valid) {
		data["error"] = int(validation.error);
		data["error_text"] = validation.error_text;
		data["error_line"] = validation.error_line;
		return shader_failure("invalid_shader", "shader validation failed", data);
	}
	return ToolResult::success(data);
}

ToolResult tool_shader_mutate(ToolContext &p_ctx) {
	const String action = String(p_ctx.args.get("action", "save")).strip_edges().to_lower();
	if (action != "create" && action != "save") {
		return shader_failure("invalid_params", "action must be create or save");
	}
	const String path = String(p_ctx.args.get("path", "")).strip_edges();
	if (path.is_empty()) {
		return shader_failure("invalid_params", "path is required");
	}
	PathResolution resolved;
	bool is_include = false;
	ToolResult failure;
	if (!resolve_shader_path(p_ctx, path, resolved, is_include, failure)) {
		return failure;
	}
	if (!p_ctx.args.has("code") || p_ctx.args["code"].get_type() != Variant::STRING) {
		return shader_failure("invalid_params", "code is required and must be a string");
	}
	const String code = String(p_ctx.args["code"]);
	if (code.utf8().length() > SHADER_MAX_CODE_BYTES) {
		Dictionary data;
		data["bytes"] = code.utf8().length();
		data["limit"] = SHADER_MAX_CODE_BYTES;
		return shader_failure("too_large", "shader code is too large", data);
	}
	const bool exists = FileAccess::exists(resolved.absolute);
	const bool overwrite = p_ctx.args.has("overwrite") ? bool(p_ctx.args["overwrite"]) : false;
	if (action == "create" && exists && !overwrite) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["fix"] = "pass overwrite=true to replace an existing shader";
		return shader_failure("precondition_failed", "shader already exists", data);
	}
	if (action == "save" && !exists) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["fix"] = "use action=create for a new shader";
		return shader_failure("not_found", "shader does not exist", data);
	}

	const bool validate = !p_ctx.args.has("validate") || bool(p_ctx.args["validate"]);
	ShaderValidation validation;
	Dictionary data;
	data["action"] = action;
	data["path"] = resolved.logical;
	data["include"] = is_include;
	data["exists_before"] = exists;
	data["byte_count"] = code.utf8().length();
	data["line_count"] = code.split("\n").size();
	if (validate) {
		const bool valid = validate_shader_code(code, resolved.logical, is_include, validation);
		data["validated"] = true;
		data["valid"] = valid;
		data["shader_type"] = validation.shader_type;
		data["mode"] = validation.mode;
		data["error"] = int(validation.error);
		data["error_text"] = validation.error_text;
		data["error_line"] = validation.error_line;
		data["includes"] = validation.includes;
		if (!valid) {
			return shader_failure("invalid_shader", "shader validation failed", data);
		}
	} else {
		data["validated"] = false;
	}

	if (p_ctx.dry_run) {
		data["would_write"] = true;
		data["saved"] = false;
		return ToolResult::success(data);
	}

	const String parent = resolved.absolute.get_base_dir();
	if (!parent.is_empty() && !DirAccess::dir_exists_absolute(parent)) {
		const Error dir_error = DirAccess::make_dir_recursive_absolute(parent);
		if (dir_error != OK) {
			Dictionary failure_data = data;
			failure_data["error"] = int(dir_error);
			return shader_failure("write_failed", "shader directory could not be created", failure_data);
		}
	}

	Ref<Resource> resource;
	if (is_include) {
		Ref<ShaderInclude> include;
		include.instantiate();
		include->set_code(code);
		resource = include;
	} else {
		Ref<Shader> shader;
		shader.instantiate();
		shader->set_code(code);
		resource = shader;
	}
	const Error save_error = ResourceSaver::save(resource, resolved.logical, ResourceSaver::FLAG_CHANGE_PATH);
	data["saved"] = save_error == OK;
	data["save_error"] = int(save_error);
	if (save_error != OK) {
		return shader_failure("write_failed", "shader could not be saved", data);
	}
	Error read_error = OK;
	const String read_back = FileAccess::get_file_as_string(resolved.absolute, &read_error);
	data["read_back_matches"] = read_error == OK && read_back == code;
	data["saved_bytes"] = read_back.utf8().length();
	data["saved"] = true;
	return ToolResult::success(data);
}

} // namespace agent
