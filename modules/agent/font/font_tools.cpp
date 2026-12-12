#include "font/font_tools.h"

#include "agent_host.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "core/object/class_db.h"
#include "scene/resources/font.h"
#include "core/io/resource_saver.h"

#ifdef TOOLS_ENABLED
#include "editor/file_system/editor_file_system.h"
#endif

namespace agent {

namespace {

#ifdef TOOLS_ENABLED

const char *FONT_PARAMS_HEADER = "[params]";

Variant _parse_scalar(const String &p_raw) {
	const String raw = p_raw.strip_edges();
	if (raw == "true") {
		return true;
	}
	if (raw == "false") {
		return false;
	}
	if (raw.is_valid_int()) {
		return raw.to_int();
	}
	if (raw.is_valid_float()) {
		return raw.to_float();
	}
	if (raw.length() >= 2 && raw.begins_with("\"") && raw.ends_with("\"")) {
		return raw.substr(1, raw.length() - 2);
	}
	if (raw.begins_with("{") || raw.begins_with("[")) {
		// Keep structured values (opentype feature maps) verbatim.
		return raw;
	}
	return raw;
}

bool _parse_import_params(const String &p_text, Dictionary &r_params, int &r_params_start, int &r_params_end) {
	Vector<String> lines = p_text.split("\n");
	int start = -1;
	int end = -1;
	for (int i = 0; i < lines.size(); i++) {
		const String line = lines[i].strip_edges();
		if (line == FONT_PARAMS_HEADER) {
			start = i;
			continue;
		}
		if (start >= 0 && line.begins_with("[") && line.ends_with("]")) {
			end = i;
			break;
		}
		if (start >= 0 && line.contains("=")) {
			const int split = line.find("=");
			const String key = line.substr(0, split).strip_edges();
			const String value = line.substr(split + 1);
			if (!key.is_empty()) {
				r_params[key] = _parse_scalar(value);
			}
		}
	}
	if (start < 0) {
		return false;
	}
	if (end < 0) {
		end = lines.size();
	}
	r_params_start = start;
	r_params_end = end;
	return true;
}

String _serialize_scalar(const Variant &p_value) {
	switch (p_value.get_type()) {
		case Variant::BOOL:
			return bool(p_value) ? "true" : "false";
		case Variant::INT:
			return itos(int(p_value));
		case Variant::FLOAT:
			return String::num_real(float(p_value));
		case Variant::STRING:
			return String(p_value);
		default:
			break;
	}
	// Unsupported shapes are written back verbatim through their string form.
	return String(p_value);
}

#endif

} // namespace

ToolResult tool_font_query(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	const String path = p_ctx.args.has("path") ? String(p_ctx.args["path"]).strip_edges() : String();
	Dictionary data;
	if (path.is_empty()) {
		data["param"] = "path";
		return ToolResult::failure("invalid_params", "path is required", data);
	}
	if (!path.begins_with("res://")) {
		data["param"] = "path";
		data["expected"] = "res:// path of a .ttf/.otf/.woff/.woff2 font";
		return ToolResult::failure("invalid_params", "path must be a res:// font path", data);
	}
	const String import_path = path + ".import";
	data["path"] = path;
	data["import_file"] = import_path;
	data["imported"] = FileAccess::exists(import_path);
	if (!FileAccess::exists(import_path)) {
		// Unimported fonts are copied to res:// on import, so check the source exists.
		data["source_exists"] = FileAccess::exists(path);
		data["hint"] = "run resource.import_settings action=import or let the editor scan to create the .import sidecar";
		return ToolResult::success(data);
	}
	const String text = FileAccess::get_file_as_string(import_path);
	Dictionary params;
	int start = 0;
	int end = 0;
	if (!_parse_import_params(text, params, start, end)) {
		data["reason"] = "missing_params_section";
		return ToolResult::success(data);
	}
	data["params"] = params;
	Array keys_out;
	LocalVector<Variant> params_keys = params.get_key_list();
	for (int i = 0; i < int(params_keys.size()); i++) {
		keys_out.push_back(params_keys[i]);
	}
	data["keys"] = keys_out;
	data["text"] = text;
	return ToolResult::success(data);
#else
	(void)p_ctx;
	return ToolResult::failure("unsupported", "font.query is only available in an editor build");
#endif
}

ToolResult tool_font_mutate(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	const String path = p_ctx.args.has("path") ? String(p_ctx.args["path"]).strip_edges() : String();
	Dictionary data;
	if (path.is_empty()) {
		data["param"] = "path";
		return ToolResult::failure("invalid_params", "path is required", data);
	}
	if (!p_ctx.args.has("params") || p_ctx.args["params"].get_type() != Variant::DICTIONARY) {
		data["param"] = "params";
		data["expected"] = "object of import parameters such as {antialiasing:1,hinting:1,oversampling:0.0}";
		return ToolResult::failure("invalid_params", "params must be a dictionary", data);
	}
	const String import_path = path + ".import";
	if (!FileAccess::exists(import_path)) {
		data["path"] = path;
		data["import_file"] = import_path;
		data["reason"] = "not_imported";
		data["fix"] = "import the font first (resource.import_settings action=import)";
		return ToolResult::failure("precondition_failed", "the font has no .import sidecar yet", data);
	}
	const String text = FileAccess::get_file_as_string(import_path);
	Dictionary params;
	int start = 0;
	int end = 0;
	if (!_parse_import_params(text, params, start, end)) {
		data["reason"] = "missing_params_section";
		return ToolResult::failure("precondition_failed", "the .import file has no [params] section", data);
	}
	const Dictionary incoming = p_ctx.args["params"];
	LocalVector<Variant> keys = incoming.get_key_list();
	Array changed;
	for (int i = 0; i < int(keys.size()); i++) {
		params[keys[i]] = incoming[keys[i]];
		changed.push_back(keys[i]);
	}

	Vector<String> lines = text.split("\n");
	// Rebuild the params block from the merged dictionary.
	const int insert_at = start + 1;
	for (int i = end - 1; i >= insert_at; i--) {
		lines.remove_at(i);
	}
	LocalVector<Variant> merged_keys = params.get_key_list();
	for (int i = int(merged_keys.size()) - 1; i >= 0; i--) {
		const String key = String(merged_keys[i]);
		const String line = key + "=" + _serialize_scalar(params[key]);
		lines.insert(insert_at, line);
	}
	const String rebuilt = String("\n").join(lines);

	Ref<FileAccess> file = FileAccess::open(import_path, FileAccess::WRITE);
	if (file.is_null()) {
		data["path"] = import_path;
		return ToolResult::failure("write_failed", "cannot open the .import file for writing", data);
	}
	file->store_string(rebuilt);
	file->close();

	if (EditorFileSystem::get_singleton() != nullptr) {
		EditorFileSystem::get_singleton()->scan_changes();
	}
	data["path"] = path;
	data["changed"] = changed;
	data["params"] = params;
	data["rescan"] = true;
	return ToolResult::success(data);
#else
	(void)p_ctx;
	return ToolResult::failure("unsupported", "font.mutate is only available in an editor build");
#endif
}

ToolResult tool_font_variant(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	Dictionary data;
	const String output = p_ctx.args.has("path") ? String(p_ctx.args["path"]).strip_edges() : String();
	const String base = p_ctx.args.has("base") ? String(p_ctx.args["base"]).strip_edges() : String();
	if (output.is_empty() || !output.begins_with("res://")) {
		data["param"] = "path";
		data["expected"] = "res:// path of the .tres FontVariation to create";
		return ToolResult::failure("invalid_params", "path must be a res:// .tres path", data);
	}
	if (base.is_empty()) {
		data["param"] = "base";
		return ToolResult::failure("invalid_params", "base font path is required", data);
	}
	Ref<Resource> base_resource = ResourceLoader::load(base);
	if (base_resource.is_null() || !base_resource->is_class("Font")) {
		data["base"] = base;
		data["reason"] = "not_a_font";
		return ToolResult::failure("invalid_params", "base must point at a font resource", data);
	}
	Ref<Resource> font_variation = Object::cast_to<Resource>(ClassDB::instantiate("FontVariation"));
	if (font_variation.is_null()) {
		return ToolResult::failure("unsupported", "this engine build has no FontVariation class", data);
	}
	font_variation->set("base_font", base_resource);
	if (p_ctx.args.has("embolden")) {
		font_variation->set("variation_embolden", float(p_ctx.args["embolden"]));
	}
	if (p_ctx.args.has("opentype") && p_ctx.args["opentype"].get_type() == Variant::DICTIONARY) {
		font_variation->set("variation_opentype", p_ctx.args["opentype"]);
	}
	const Error save_error = ResourceSaver::save(font_variation, output);
	if (save_error != OK) {
		data["path"] = output;
		data["error_code"] = int(save_error);
		return ToolResult::failure("write_failed", "could not save the FontVariation resource", data);
	}
	if (EditorFileSystem::get_singleton() != nullptr) {
		EditorFileSystem::get_singleton()->scan_changes();
	}
	data["path"] = output;
	data["base"] = base;
	data["created"] = true;
	return ToolResult::success(data);
#else
	(void)p_ctx;
	return ToolResult::failure("unsupported", "font.variant is only available in an editor build");
#endif
}

} // namespace agent
