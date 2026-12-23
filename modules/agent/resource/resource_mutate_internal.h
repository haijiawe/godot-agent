/**************************************************************************/
/*  resource_mutate_internal.h                                            */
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

#pragma once

#include "agent_host.h"
#include "resource/image_value_util.h"
#include "resource/resource_mutate_tools.h"
#include "resource/resource_store.h"
#include "workspace/workspace_util.h"

#include "core/core_bind.h"
#include "core/errors.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/object/object.h"
#include "core/path_sandbox.h"
#include "scene/resources/3d/concave_polygon_shape_3d.h"
#include "scene/resources/curve.h"
#include "scene/resources/image_texture.h"
#include "scene/resources/mesh.h"
#include "scene/resources/multimesh.h"
#include "scene/resources/texture.h"

namespace agent {

namespace {

constexpr int ASSET_MAX_IMAGE_DIMENSION = 4096;
constexpr int64_t ASSET_MAX_IMAGE_PIXELS = 16 * 1024 * 1024;
constexpr int ASSET_MAX_PIXEL_EDITS = 4096;
constexpr int ASSET_MAX_PIXELS_READ = 4096;
constexpr int ASSET_MAX_STROKE_POINTS = 256;
constexpr int ASSET_MAX_CANVAS_HISTORY = 12;
constexpr int ASSET_MAX_MESH_VERTICES = 65536;
constexpr int ASSET_MAX_MESH_INDICES = 262144;
constexpr int ASSET_MAX_ARRAY_OUTPUT = 4096;
constexpr int64_t ASSET_MAX_RAW_BYTES = 4 * 1024 * 1024;

struct AssetTarget {
	Resource *resource = nullptr;
	int handle = 0;
	String path;
};

ToolResult asset_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

bool parse_image_format(const String &p_name, Image::Format &r_format) {
	const String name = p_name.strip_edges().to_lower();
	struct FormatEntry {
		const char *name;
		Image::Format format;
	};
	static const FormatEntry formats[] = {
		{ "l8", Image::FORMAT_L8 },
		{ "la8", Image::FORMAT_LA8 },
		{ "r8", Image::FORMAT_R8 },
		{ "rg8", Image::FORMAT_RG8 },
		{ "rgb8", Image::FORMAT_RGB8 },
		{ "rgba8", Image::FORMAT_RGBA8 },
		{ "rgba4444", Image::FORMAT_RGBA4444 },
		{ "rgb565", Image::FORMAT_RGB565 },
		{ "rf", Image::FORMAT_RF },
		{ "rgf", Image::FORMAT_RGF },
		{ "rgbf", Image::FORMAT_RGBF },
		{ "rgbaf", Image::FORMAT_RGBAF },
		{ "rh", Image::FORMAT_RH },
		{ "rgh", Image::FORMAT_RGH },
		{ "rgbh", Image::FORMAT_RGBH },
		{ "rgbah", Image::FORMAT_RGBAH },
		{ "rgbe9995", Image::FORMAT_RGBE9995 },
	};
	for (const FormatEntry &entry : formats) {
		if (name == entry.name) {
			r_format = entry.format;
			return true;
		}
	}
	return false;
}

String image_format_name(Image::Format p_format) {
	return Image::get_format_name(p_format).to_lower();
}

bool parse_interpolation(const String &p_name, Image::Interpolation &r_interpolation) {
	const String name = p_name.strip_edges().to_lower();
	if (name == "nearest") {
		r_interpolation = Image::INTERPOLATE_NEAREST;
	} else if (name == "bilinear") {
		r_interpolation = Image::INTERPOLATE_BILINEAR;
	} else if (name == "cubic") {
		r_interpolation = Image::INTERPOLATE_CUBIC;
	} else if (name == "trilinear") {
		r_interpolation = Image::INTERPOLATE_TRILINEAR;
	} else if (name == "lanczos") {
		r_interpolation = Image::INTERPOLATE_LANCZOS;
	} else {
		return false;
	}
	return true;
}

bool read_vec3_array(const Variant &p_value, Vector<Vector3> &r_out, String &r_reason) {
	r_out.clear();
	if (p_value.get_type() != Variant::ARRAY) {
		r_reason = "array must be an array";
		return false;
	}
	const Array values = p_value;
	if (values.is_empty()) {
		return true;
	}
	const bool nested = values[0].get_type() == Variant::ARRAY || values[0].get_type() == Variant::DICTIONARY;
	if (nested) {
		for (int i = 0; i < values.size(); i++) {
			Vector3 point;
			if (!parse_vec3(values[i], point, r_reason)) {
				r_reason = vformat("index %d: %s", i, r_reason);
				return false;
			}
			r_out.push_back(point);
		}
		return true;
	}
	if (values.size() % 3 != 0) {
		r_reason = "flat vector arrays must contain groups of 3 numbers";
		return false;
	}
	for (int i = 0; i < values.size(); i += 3) {
		double x = 0;
		double y = 0;
		double z = 0;
		if (!read_number(values[i], x) || !read_number(values[i + 1], y) || !read_number(values[i + 2], z)) {
			r_reason = "flat vector arrays must contain numbers";
			return false;
		}
		r_out.push_back(Vector3(x, y, z));
	}
	return true;
}

bool read_vec2_array(const Variant &p_value, Vector<Vector2> &r_out, String &r_reason) {
	r_out.clear();
	if (p_value.get_type() != Variant::ARRAY) {
		r_reason = "array must be an array";
		return false;
	}
	const Array values = p_value;
	if (values.is_empty()) {
		return true;
	}
	const bool nested = values[0].get_type() == Variant::ARRAY || values[0].get_type() == Variant::DICTIONARY;
	if (nested) {
		for (int i = 0; i < values.size(); i++) {
			Vector2 point;
			if (!parse_vec2(values[i], point, r_reason)) {
				r_reason = vformat("index %d: %s", i, r_reason);
				return false;
			}
			r_out.push_back(point);
		}
		return true;
	}
	if (values.size() % 2 != 0) {
		r_reason = "flat vector arrays must contain groups of 2 numbers";
		return false;
	}
	for (int i = 0; i < values.size(); i += 2) {
		double x = 0;
		double y = 0;
		if (!read_number(values[i], x) || !read_number(values[i + 1], y)) {
			r_reason = "flat vector arrays must contain numbers";
			return false;
		}
		r_out.push_back(Vector2(x, y));
	}
	return true;
}

bool read_float_components(const Variant &p_value, int p_components, Vector<float> &r_out, String &r_reason) {
	r_out.clear();
	if (p_value.get_type() != Variant::ARRAY) {
		r_reason = "array must be an array";
		return false;
	}
	const Array values = p_value;
	if (values.is_empty()) {
		return true;
	}
	const bool nested = values[0].get_type() == Variant::ARRAY || values[0].get_type() == Variant::DICTIONARY;
	if (nested) {
		for (int i = 0; i < values.size(); i++) {
			const Variant &item = values[i];
			if (p_components == 4 && item.get_type() == Variant::DICTIONARY) {
				const Dictionary object = item;
				double components[4] = { 0, 0, 0, 0 };
				const char *keys[4] = { "x", "y", "z", "w" };
				for (int j = 0; j < 4; j++) {
					if (!object.has(keys[j]) || !read_number(object[keys[j]], components[j])) {
						r_reason = "four-component objects need numeric x/y/z/w";
						return false;
					}
				}
				for (int j = 0; j < 4; j++) {
					r_out.push_back(float(components[j]));
				}
				continue;
			}
			if (item.get_type() != Variant::ARRAY) {
				r_reason = "nested float arrays need arrays";
				return false;
			}
			const Array row = item;
			if (row.size() != p_components) {
				r_reason = vformat("nested float arrays need %d components", p_components);
				return false;
			}
			for (int j = 0; j < p_components; j++) {
				double number = 0;
				if (!read_number(row[j], number)) {
					r_reason = "float components must be numbers";
					return false;
				}
				r_out.push_back(float(number));
			}
		}
		return true;
	}
	if (values.size() % p_components != 0) {
		r_reason = vformat("flat float arrays must contain groups of %d numbers", p_components);
		return false;
	}
	for (int i = 0; i < values.size(); i++) {
		double number = 0;
		if (!read_number(values[i], number)) {
			r_reason = "float components must be numbers";
			return false;
		}
		r_out.push_back(float(number));
	}
	return true;
}

bool read_int_components(const Variant &p_value, int p_components, Vector<int> &r_out, String &r_reason) {
	r_out.clear();
	if (p_value.get_type() != Variant::ARRAY) {
		r_reason = "array must be an array";
		return false;
	}
	const Array values = p_value;
	if (values.is_empty()) {
		return true;
	}
	const bool nested = values[0].get_type() == Variant::ARRAY;
	if (nested) {
		for (int i = 0; i < values.size(); i++) {
			const Variant &item = values[i];
			if (item.get_type() != Variant::ARRAY) {
				r_reason = "nested int arrays need arrays";
				return false;
			}
			const Array row = item;
			if (row.size() != p_components) {
				r_reason = vformat("nested int arrays need %d components", p_components);
				return false;
			}
			for (int j = 0; j < p_components; j++) {
				if (row[j].get_type() != Variant::INT && row[j].get_type() != Variant::FLOAT) {
					r_reason = "int components must be numbers";
					return false;
				}
				r_out.push_back(int(double(row[j])));
			}
		}
		return true;
	}
	if (values.size() % p_components != 0) {
		r_reason = vformat("flat int arrays must contain groups of %d numbers", p_components);
		return false;
	}
	for (int i = 0; i < values.size(); i++) {
		if (values[i].get_type() != Variant::INT && values[i].get_type() != Variant::FLOAT) {
			r_reason = "int components must be numbers";
			return false;
		}
		r_out.push_back(int(double(values[i])));
	}
	return true;
}

bool read_indices(const Variant &p_value, Vector<int> &r_out, String &r_reason) {
	r_out.clear();
	if (p_value.get_type() != Variant::ARRAY) {
		r_reason = "indices must be an array";
		return false;
	}
	const Array values = p_value;
	for (int i = 0; i < values.size(); i++) {
		if (values[i].get_type() != Variant::INT && values[i].get_type() != Variant::FLOAT) {
			r_reason = "indices must be numbers";
			return false;
		}
		r_out.push_back(int(double(values[i])));
	}
	return true;
}

bool read_colors(const Variant &p_value, Vector<Color> &r_out, String &r_reason) {
	r_out.clear();
	if (p_value.get_type() != Variant::ARRAY) {
		r_reason = "colors must be an array";
		return false;
	}
	const Array values = p_value;
	for (int i = 0; i < values.size(); i++) {
		Color color;
		if (!parse_color(values[i], color, r_reason)) {
			r_reason = vformat("index %d: %s", i, r_reason);
			return false;
		}
		r_out.push_back(color);
	}
	return true;
}

bool read_string_arg(const Dictionary &p_args, const char *p_name, String &r_out, ToolResult &r_failure) {
	if (!p_args.has(p_name)) {
		return false;
	}
	if (p_args[p_name].get_type() != Variant::STRING) {
		Dictionary data;
		data["param"] = p_name;
		data["expected"] = "string";
		data["got"] = Variant::get_type_name(p_args[p_name].get_type());
		r_failure = asset_failure("invalid_params", "argument must be a string", data);
		return false;
	}
	r_out = String(p_args[p_name]).strip_edges();
	return true;
}

bool require_string_arg(const Dictionary &p_args, const char *p_name, String &r_out, ToolResult &r_failure) {
	if (!p_args.has(p_name)) {
		Dictionary data;
		data["param"] = p_name;
		data["expected"] = "string";
		data["got"] = "missing";
		r_failure = asset_failure("invalid_params", "required string argument is missing", data);
		return false;
	}
	return read_string_arg(p_args, p_name, r_out, r_failure);
}

bool read_int_arg(const Dictionary &p_args, const char *p_name, int &r_out, ToolResult &r_failure) {
	if (!p_args.has(p_name)) {
		return false;
	}
	if (p_args[p_name].get_type() != Variant::INT && p_args[p_name].get_type() != Variant::FLOAT) {
		Dictionary data;
		data["param"] = p_name;
		data["expected"] = "int";
		data["got"] = Variant::get_type_name(p_args[p_name].get_type());
		r_failure = asset_failure("invalid_params", "argument must be an integer", data);
		return false;
	}
	r_out = int(double(p_args[p_name]));
	return true;
}

bool require_int_arg(const Dictionary &p_args, const char *p_name, int &r_out, ToolResult &r_failure) {
	if (!p_args.has(p_name)) {
		Dictionary data;
		data["param"] = p_name;
		data["expected"] = "int";
		data["got"] = "missing";
		r_failure = asset_failure("invalid_params", "required integer argument is missing", data);
		return false;
	}
	return read_int_arg(p_args, p_name, r_out, r_failure);
}

int lease_resource(ToolContext &p_ctx, const Ref<Resource> &p_resource, const String &p_path, ToolResult &r_failure) {
	ResourceStore &store = p_ctx.host->get_resource_store();
	String code;
	String message;
	const int handle = store.acquire(p_resource, p_path, p_ctx.session_id, code, message);
	if (handle == 0) {
		Dictionary data;
		data["path"] = p_path;
		data["reason"] = message;
		r_failure = asset_failure(code.is_empty() ? "internal" : code, message, data);
		return 0;
	}
	return handle;
}

bool resolve_handle(ToolContext &p_ctx, int p_handle, const String &p_expected, AssetTarget &r_target, ToolResult &r_failure) {
	ResourceStore &store = p_ctx.host->get_resource_store();
	ResourceHandleStatus status = ResourceHandleStatus::UNKNOWN;
	Resource *resource = store.resolve(p_handle, p_ctx.session_id, status);
	if (status == ResourceHandleStatus::STALE) {
		Dictionary data;
		data["handle"] = p_handle;
		data["reason"] = "stale_handle";
		data["fix"] = "the handle was released; load the resource again";
		r_failure = asset_failure(err::STALE_HANDLE, "resource handle is stale", data);
		return false;
	}
	if (status != ResourceHandleStatus::OK || resource == nullptr) {
		Dictionary data;
		data["handle"] = p_handle;
		data["reason"] = "unknown_handle";
		data["fix"] = "use a handle returned by resource.query, image.mutate or mesh.mutate";
		r_failure = asset_failure("not_found", "resource handle does not exist in this session", data);
		return false;
	}
	if (!p_expected.is_empty() && !resource->is_class(p_expected)) {
		Dictionary data;
		data["handle"] = p_handle;
		data["expected"] = p_expected;
		data["got"] = resource->get_class();
		r_failure = asset_failure("invalid_params", "resource handle has the wrong type", data);
		return false;
	}
	r_target.resource = resource;
	r_target.handle = p_handle;
	r_target.path = store.path_of(p_handle);
	return true;
}

bool resolve_image_target(ToolContext &p_ctx, const Dictionary &p_args, AssetTarget &r_target, ToolResult &r_failure) {
	const bool has_handle = p_args.has("handle") && p_args["handle"].get_type() == Variant::INT;
	const bool has_path = p_args.has("path") && p_args["path"].get_type() == Variant::STRING &&
			!String(p_args["path"]).strip_edges().is_empty();
	if (has_handle == has_path) {
		Dictionary data;
		data["expected"] = "exactly one of handle or path";
		r_failure = asset_failure("invalid_params", "image target needs exactly one of handle or path", data);
		return false;
	}
	if (has_handle) {
		return resolve_handle(p_ctx, int(int64_t(p_args["handle"])), "Image", r_target, r_failure);
	}
	const String path = String(p_args["path"]).strip_edges();
	PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
	if (!resolved.ok) {
		Dictionary data;
		data["path"] = path;
		data["reason"] = resolved.error_message;
		r_failure = asset_failure(resolved.error_code, "image path is not allowed", data);
		return false;
	}
	if (!FileAccess::exists(resolved.absolute)) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["fix"] = "pass an existing image file or a handle from image.mutate";
		r_failure = asset_failure("not_found", "image file does not exist", data);
		return false;
	}
	Ref<Image> image = Ref<Image>(memnew(Image));
	const Error load_error = image->load(resolved.absolute);
	if (load_error != OK || image.is_null()) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["error"] = int(load_error);
		data["fix"] = "use a PNG/JPG/WebP/TGA/BMP/SVG file readable by Image.load";
		r_failure = asset_failure("invalid_params", "image could not be loaded", data);
		return false;
	}
	const int handle = lease_resource(p_ctx, image, String(), r_failure);
	if (handle == 0) {
		return false;
	}
	if (!resolve_handle(p_ctx, handle, "Image", r_target, r_failure)) {
		return false;
	}
	r_target.path = resolved.logical;
	return true;
}

bool resolve_mesh_target(ToolContext &p_ctx, const Dictionary &p_args, AssetTarget &r_target, ToolResult &r_failure) {
	const bool has_handle = p_args.has("handle") && p_args["handle"].get_type() == Variant::INT;
	const bool has_path = p_args.has("path") && p_args["path"].get_type() == Variant::STRING &&
			!String(p_args["path"]).strip_edges().is_empty();
	if (has_handle == has_path) {
		Dictionary data;
		data["expected"] = "exactly one of handle or path";
		r_failure = asset_failure("invalid_params", "mesh target needs exactly one of handle or path", data);
		return false;
	}
	if (has_handle) {
		return resolve_handle(p_ctx, int(int64_t(p_args["handle"])), "ArrayMesh", r_target, r_failure);
	}
	const String path = String(p_args["path"]).strip_edges();
	PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
	if (!resolved.ok) {
		Dictionary data;
		data["path"] = path;
		data["reason"] = resolved.error_message;
		r_failure = asset_failure(resolved.error_code, "mesh path is not allowed", data);
		return false;
	}
	if (!ResourceLoader::exists(resolved.logical)) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["fix"] = "pass an ArrayMesh .res/.tres resource";
		r_failure = asset_failure("not_found", "mesh resource does not exist", data);
		return false;
	}
	Error load_error = OK;
	Ref<Resource> resource = ResourceLoader::load(resolved.logical, String(), ResourceLoader::CACHE_MODE_REUSE, &load_error);
	ArrayMesh *mesh = resource.is_valid() ? Object::cast_to<ArrayMesh>(resource.ptr()) : nullptr;
	if (mesh == nullptr) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["expected"] = "ArrayMesh";
		data["got"] = resource.is_valid() ? resource->get_class() : "null";
		r_failure = asset_failure("invalid_params", "resource is not an ArrayMesh", data);
		return false;
	}
	const int handle = lease_resource(p_ctx, resource, resolved.logical, r_failure);
	if (handle == 0) {
		return false;
	}
	AssetTarget stored_target;
	if (!resolve_handle(p_ctx, handle, "ArrayMesh", stored_target, r_failure)) {
		return false;
	}
	r_target = stored_target;
	return true;
}

bool parse_image_target_handle_only(ToolContext &p_ctx, const Dictionary &p_args, AssetTarget &r_target, ToolResult &r_failure) {
	if (!p_args.has("handle") || p_args["handle"].get_type() != Variant::INT) {
		Dictionary data;
		data["param"] = "handle";
		data["expected"] = "int returned by image.mutate create/load";
		r_failure = asset_failure("invalid_params", "this action needs an image handle", data);
		return false;
	}
	return resolve_handle(p_ctx, int(int64_t(p_args["handle"])), "Image", r_target, r_failure);
}

bool check_save_path(ToolContext &p_ctx, const String &p_path, const Vector<String> &p_extensions, String &r_logical,
		String &r_absolute, ToolResult &r_failure) {
	PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(p_path);
	if (!resolved.ok) {
		Dictionary data;
		data["path"] = p_path;
		data["reason"] = resolved.error_message;
		r_failure = asset_failure(resolved.error_code, "save path is not allowed", data);
		return false;
	}
	const String extension = resolved.logical.get_extension().to_lower();
	if (!p_extensions.has(extension)) {
		Dictionary data;
		data["path"] = resolved.logical;
		Array allowed;
		for (int i = 0; i < p_extensions.size(); i++) {
			allowed.push_back(p_extensions[i]);
		}
		data["allowed"] = allowed;
		data["got"] = extension;
		r_failure = asset_failure("invalid_params", "save path has an unsupported extension", data);
		return false;
	}
	r_logical = resolved.logical;
	r_absolute = resolved.absolute;
	return true;
}

bool check_overwrite(const String &p_logical, const String &p_absolute, bool p_overwrite, const String &p_current,
		ToolResult &r_failure) {
	const bool exists = FileAccess::exists(p_absolute);
	const bool same = !p_current.is_empty() && p_logical == p_current;
	if (exists && !p_overwrite && !same) {
		Dictionary data;
		data["path"] = p_logical;
		data["exists"] = true;
		data["fix"] = "pass overwrite=true after confirming the replacement";
		r_failure = asset_failure("precondition_failed", "file already exists", data);
		return false;
	}
	return true;
}

bool read_save_path_arg(const Dictionary &p_args, String &r_path, ToolResult &r_failure) {
	if (require_string_arg(p_args, "path", r_path, r_failure) && !r_path.is_empty()) {
		return true;
	}
	Dictionary data;
	data["param"] = "path";
	data["expected"] = "res:// .res/.tres path";
	r_failure = asset_failure("invalid_params", "save needs a path", data);
	return false;
}

bool prepare_save(ToolContext &p_ctx, const String &p_path, const Vector<String> &p_extensions, const String &p_current,
		int p_handle, String &r_logical, String &r_absolute, Dictionary &r_data, ToolResult &r_result) {
	if (!check_save_path(p_ctx, p_path, p_extensions, r_logical, r_absolute, r_result)) {
		return false;
	}
	const bool overwrite = p_ctx.args.has("overwrite") && bool(p_ctx.args["overwrite"]);
	if (!check_overwrite(r_logical, r_absolute, overwrite, p_current, r_result)) {
		return false;
	}
	Dictionary data;
	data["action"] = p_ctx.args.has("action") ? String(p_ctx.args["action"]).strip_edges().to_lower() : String();
	data["handle"] = p_handle;
	data["path"] = r_logical;
	data["exists"] = FileAccess::exists(r_absolute);
	data["overwrite"] = overwrite;
	data["applied"] = false;
	data["dry_run"] = p_ctx.dry_run;
	data["undo_recorded"] = false;
	r_data = data;
	if (p_ctx.dry_run) {
		r_data["would_save"] = true;
		r_result = ToolResult::success(r_data);
		return false;
	}
	return true;
}

Dictionary image_metadata(const Ref<Image> &p_image) {
	Dictionary data;
	data["width"] = p_image->get_width();
	data["height"] = p_image->get_height();
	data["format"] = image_format_name(p_image->get_format());
	data["format_id"] = int(p_image->get_format());
	data["mipmaps"] = p_image->has_mipmaps();
	data["compressed"] = p_image->is_compressed();
	const Rect2i used = p_image->get_used_rect();
	Dictionary used_rect;
	used_rect["x"] = used.position.x;
	used_rect["y"] = used.position.y;
	used_rect["width"] = used.size.x;
	used_rect["height"] = used.size.y;
	data["used_rect"] = used_rect;
	data["data_bytes"] = int64_t(p_image->get_data_size());
	return data;
}

bool validate_image_dimensions(int p_width, int p_height, ToolResult &r_failure) {
	if (p_width < 1 || p_height < 1 || p_width > ASSET_MAX_IMAGE_DIMENSION || p_height > ASSET_MAX_IMAGE_DIMENSION) {
		Dictionary data;
		data["limit"] = ASSET_MAX_IMAGE_DIMENSION;
		data["width"] = p_width;
		data["height"] = p_height;
		r_failure = asset_failure("invalid_params", "image dimensions are out of range", data);
		return false;
	}
	if (int64_t(p_width) * int64_t(p_height) > ASSET_MAX_IMAGE_PIXELS) {
		Dictionary data;
		data["limit_pixels"] = ASSET_MAX_IMAGE_PIXELS;
		data["pixels"] = int64_t(p_width) * int64_t(p_height);
		r_failure = asset_failure("too_large", "image has too many pixels", data);
		return false;
	}
	return true;
}

bool image_mutation_allowed(const Ref<Image> &p_image, ToolResult &r_failure) {
	if (p_image->is_compressed()) {
		Dictionary data;
		data["format"] = image_format_name(p_image->get_format());
		data["fix"] = "convert the image to an uncompressed format first";
		r_failure = asset_failure("invalid_params", "compressed images cannot be edited pixel-by-pixel", data);
		return false;
	}
	return true;
}

Array canvas_history_array(const Ref<Image> &p_image, const String &p_key) {
	if (!p_image->has_meta(p_key)) {
		return Array();
	}
	const Variant value = p_image->get_meta(p_key);
	return value.get_type() == Variant::ARRAY ? Array(value) : Array();
}

Ref<Image> canvas_snapshot(const Ref<Image> &p_image) {
	Ref<Image> snapshot;
	snapshot.instantiate();
	snapshot->copy_internals_from(p_image);
	return snapshot;
}

void canvas_push_undo(const Ref<Image> &p_image) {
	Array undo = canvas_history_array(p_image, "agent_canvas_undo");
	if (undo.size() >= ASSET_MAX_CANVAS_HISTORY) {
		undo.remove_at(0);
	}
	undo.push_back(canvas_snapshot(p_image));
	p_image->set_meta("agent_canvas_undo", undo);
	p_image->set_meta("agent_canvas_redo", Array());
}

bool read_canvas_points(const Dictionary &p_args, Vector<Vector2> &r_points, ToolResult &r_failure) {
	if (!p_args.has("points") || p_args["points"].get_type() != Variant::ARRAY) {
		Dictionary data;
		data["param"] = "points";
		data["expected"] = "array of [x,y] or {x,y}";
		r_failure = asset_failure("invalid_params", "drawing needs a points array", data);
		return false;
	}
	const Array values = p_args["points"];
	if (values.size() < 2) {
		Dictionary data;
		data["param"] = "points";
		data["min"] = 2;
		data["got"] = values.size();
		r_failure = asset_failure("invalid_params", "drawing needs at least two points", data);
		return false;
	}
	if (values.size() > ASSET_MAX_STROKE_POINTS) {
		Dictionary data;
		data["param"] = "points";
		data["limit"] = ASSET_MAX_STROKE_POINTS;
		data["got"] = values.size();
		r_failure = asset_failure("too_large", "too many stroke points", data);
		return false;
	}
	r_points.clear();
	for (int i = 0; i < values.size(); i++) {
		Vector2 point;
		String reason;
		if (!parse_vec2(values[i], point, reason)) {
			Dictionary data;
			data["param"] = "points";
			data["index"] = i;
			data["reason"] = reason;
			r_failure = asset_failure("invalid_params", "stroke point is invalid", data);
			return false;
		}
		r_points.push_back(point);
	}
	return true;
}

Dictionary pixel_json(int p_x, int p_y, const Color &p_color) {
	Dictionary pixel;
	pixel["x"] = p_x;
	pixel["y"] = p_y;
	pixel["color"] = color_json(p_color);
	return pixel;
}

bool read_pixels_arg(const Dictionary &p_args, Array &r_pixels, ToolResult &r_failure) {
	if (!p_args.has("pixels") || p_args["pixels"].get_type() != Variant::ARRAY) {
		Dictionary data;
		data["param"] = "pixels";
		data["expected"] = "array of {x,y,color}";
		r_failure = asset_failure("invalid_params", "set_pixels needs a pixels array", data);
		return false;
	}
	r_pixels = p_args["pixels"];
	if (r_pixels.size() > ASSET_MAX_PIXEL_EDITS) {
		Dictionary data;
		data["limit"] = ASSET_MAX_PIXEL_EDITS;
		data["count"] = r_pixels.size();
		r_failure = asset_failure("too_large", "too many pixel edits", data);
		return false;
	}
	return true;
}

bool parse_pixel_edit(const Variant &p_value, int &r_x, int &r_y, Color &r_color, int p_index, ToolResult &r_failure) {
	if (p_value.get_type() != Variant::DICTIONARY) {
		Dictionary data;
		data["index"] = p_index;
		data["expected"] = "{x,y,color}";
		r_failure = asset_failure("invalid_params", "pixel edit must be an object", data);
		return false;
	}
	const Dictionary pixel = p_value;
	if (!pixel.has("x") || !pixel.has("y") || !pixel.has("color")) {
		Dictionary data;
		data["index"] = p_index;
		data["expected"] = "x, y and color";
		r_failure = asset_failure("invalid_params", "pixel edit is missing x, y or color", data);
		return false;
	}
	double x = 0;
	double y = 0;
	if (!read_number(pixel["x"], x) || !read_number(pixel["y"], y)) {
		Dictionary data;
		data["index"] = p_index;
		data["expected"] = "numeric x and y";
		r_failure = asset_failure("invalid_params", "pixel coordinates must be numbers", data);
		return false;
	}
	String reason;
	if (!parse_color(pixel["color"], r_color, reason)) {
		Dictionary data;
		data["index"] = p_index;
		data["reason"] = reason;
		r_failure = asset_failure("invalid_params", "pixel color is invalid", data);
		return false;
	}
	r_x = int(x);
	r_y = int(y);
	return true;
}

bool image_region_pixels(const Ref<Image> &p_image, const Rect2i &p_region, Array &r_pixels, ToolResult &r_failure) {
	if (p_region.position.x < 0 || p_region.position.y < 0 || p_region.size.x < 1 || p_region.size.y < 1 ||
			p_region.position.x + p_region.size.x > p_image->get_width() ||
			p_region.position.y + p_region.size.y > p_image->get_height()) {
		Dictionary data;
		data["region"] = p_region.position.x;
		data["image_width"] = p_image->get_width();
		data["image_height"] = p_image->get_height();
		r_failure = asset_failure("invalid_params", "pixel region is outside the image", data);
		return false;
	}
	if (int64_t(p_region.size.x) * int64_t(p_region.size.y) > ASSET_MAX_PIXELS_READ) {
		Dictionary data;
		data["limit"] = ASSET_MAX_PIXELS_READ;
		data["count"] = int64_t(p_region.size.x) * int64_t(p_region.size.y);
		r_failure = asset_failure("too_large", "pixel region is too large", data);
		return false;
	}
	r_pixels = Array();
	for (int y = p_region.position.y; y < p_region.position.y + p_region.size.y; y++) {
		for (int x = p_region.position.x; x < p_region.position.x + p_region.size.x; x++) {
			r_pixels.push_back(pixel_json(x, y, p_image->get_pixel(x, y)));
		}
	}
	return true;
}

bool parse_primitive(const String &p_name, Mesh::PrimitiveType &r_primitive) {
	const String name = p_name.strip_edges().to_lower();
	if (name == "points") {
		r_primitive = Mesh::PRIMITIVE_POINTS;
	} else if (name == "lines") {
		r_primitive = Mesh::PRIMITIVE_LINES;
	} else if (name == "line_strip") {
		r_primitive = Mesh::PRIMITIVE_LINE_STRIP;
	} else if (name == "triangles") {
		r_primitive = Mesh::PRIMITIVE_TRIANGLES;
	} else if (name == "triangle_strip") {
		r_primitive = Mesh::PRIMITIVE_TRIANGLE_STRIP;
	} else {
		return false;
	}
	return true;
}

String primitive_name(Mesh::PrimitiveType p_primitive) {
	switch (p_primitive) {
		case Mesh::PRIMITIVE_POINTS:
			return "points";
		case Mesh::PRIMITIVE_LINES:
			return "lines";
		case Mesh::PRIMITIVE_LINE_STRIP:
			return "line_strip";
		case Mesh::PRIMITIVE_TRIANGLES:
			return "triangles";
		case Mesh::PRIMITIVE_TRIANGLE_STRIP:
			return "triangle_strip";
		default:
			return "unknown";
	}
}

bool build_mesh_arrays(const Dictionary &p_arrays, Array &r_arrays, Dictionary &r_summary, ToolResult &r_failure) {
	if (!p_arrays.has("vertices")) {
		Dictionary data;
		data["param"] = "arrays.vertices";
		data["expected"] = "non-empty array";
		r_failure = asset_failure("invalid_params", "mesh arrays need vertices", data);
		return false;
	}
	Vector<Vector3> vertices;
	String reason;
	if (!read_vec3_array(p_arrays["vertices"], vertices, reason)) {
		Dictionary data;
		data["param"] = "arrays.vertices";
		data["reason"] = reason;
		r_failure = asset_failure("invalid_params", "vertices are invalid", data);
		return false;
	}
	if (vertices.is_empty()) {
		Dictionary data;
		data["param"] = "arrays.vertices";
		r_failure = asset_failure("invalid_params", "mesh surface needs at least one vertex", data);
		return false;
	}
	if (vertices.size() > ASSET_MAX_MESH_VERTICES) {
		Dictionary data;
		data["limit"] = ASSET_MAX_MESH_VERTICES;
		data["count"] = vertices.size();
		r_failure = asset_failure("too_large", "too many mesh vertices", data);
		return false;
	}

	PackedVector3Array packed_vertices;
	for (const Vector3 &vertex : vertices) {
		packed_vertices.push_back(vertex);
	}
	Array arrays;
	arrays.resize(Mesh::ARRAY_MAX);
	arrays[Mesh::ARRAY_VERTEX] = packed_vertices;

	bool has_normals = false;
	if (p_arrays.has("normals")) {
		Vector<Vector3> normals;
		if (!read_vec3_array(p_arrays["normals"], normals, reason)) {
			Dictionary data;
			data["param"] = "arrays.normals";
			data["reason"] = reason;
			r_failure = asset_failure("invalid_params", "normals are invalid", data);
			return false;
		}
		if (normals.size() != vertices.size()) {
			Dictionary data;
			data["param"] = "arrays.normals";
			data["expected"] = vertices.size();
			data["got"] = normals.size();
			r_failure = asset_failure("invalid_params", "normals must match the vertex count", data);
			return false;
		}
		PackedVector3Array packed_normals;
		for (const Vector3 &normal : normals) {
			packed_normals.push_back(normal);
		}
		arrays[Mesh::ARRAY_NORMAL] = packed_normals;
		has_normals = true;
	}
	if (p_arrays.has("tangents")) {
		Vector<float> tangents;
		if (!read_float_components(p_arrays["tangents"], 4, tangents, reason) || tangents.size() != vertices.size() * 4) {
			Dictionary data;
			data["param"] = "arrays.tangents";
			data["reason"] = reason.is_empty() ? "tangents must have 4 floats per vertex" : reason;
			r_failure = asset_failure("invalid_params", "tangents are invalid", data);
			return false;
		}
		PackedFloat32Array packed;
		for (float value : tangents) {
			packed.push_back(value);
		}
		arrays[Mesh::ARRAY_TANGENT] = packed;
	}
	if (p_arrays.has("colors")) {
		Vector<Color> colors;
		if (!read_colors(p_arrays["colors"], colors, reason)) {
			Dictionary data;
			data["param"] = "arrays.colors";
			data["reason"] = reason;
			r_failure = asset_failure("invalid_params", "colors are invalid", data);
			return false;
		}
		if (colors.size() != vertices.size()) {
			Dictionary data;
			data["param"] = "arrays.colors";
			data["expected"] = vertices.size();
			data["got"] = colors.size();
			r_failure = asset_failure("invalid_params", "colors must match the vertex count", data);
			return false;
		}
		PackedColorArray packed;
		for (const Color &color : colors) {
			packed.push_back(color);
		}
		arrays[Mesh::ARRAY_COLOR] = packed;
	}
	const char *uv_keys[2] = { "uvs", "uv2s" };
	const Mesh::ArrayType uv_slots[2] = { Mesh::ARRAY_TEX_UV, Mesh::ARRAY_TEX_UV2 };
	for (int slot = 0; slot < 2; slot++) {
		if (!p_arrays.has(uv_keys[slot])) {
			continue;
		}
		Vector<Vector2> uvs;
		if (!read_vec2_array(p_arrays[uv_keys[slot]], uvs, reason)) {
			Dictionary data;
			data["param"] = vformat("arrays.%s", uv_keys[slot]);
			data["reason"] = reason;
			r_failure = asset_failure("invalid_params", "UVs are invalid", data);
			return false;
		}
		if (uvs.size() != vertices.size()) {
			Dictionary data;
			data["param"] = vformat("arrays.%s", uv_keys[slot]);
			data["expected"] = vertices.size();
			data["got"] = uvs.size();
			r_failure = asset_failure("invalid_params", "UVs must match the vertex count", data);
			return false;
		}
		PackedVector2Array packed;
		for (const Vector2 &uv : uvs) {
			packed.push_back(uv);
		}
		arrays[uv_slots[slot]] = packed;
	}
	if (p_arrays.has("bones")) {
		Vector<int> bones;
		if (!read_int_components(p_arrays["bones"], 4, bones, reason) || bones.size() != vertices.size() * 4) {
			Dictionary data;
			data["param"] = "arrays.bones";
			data["reason"] = reason.is_empty() ? "bones must have 4 ints per vertex" : reason;
			r_failure = asset_failure("invalid_params", "bones are invalid", data);
			return false;
		}
		PackedInt32Array packed;
		for (int value : bones) {
			packed.push_back(value);
		}
		arrays[Mesh::ARRAY_BONES] = packed;
	}
	if (p_arrays.has("weights")) {
		Vector<float> weights;
		if (!read_float_components(p_arrays["weights"], 4, weights, reason) || weights.size() != vertices.size() * 4) {
			Dictionary data;
			data["param"] = "arrays.weights";
			data["reason"] = reason.is_empty() ? "weights must have 4 floats per vertex" : reason;
			r_failure = asset_failure("invalid_params", "weights are invalid", data);
			return false;
		}
		PackedFloat32Array packed;
		for (float value : weights) {
			packed.push_back(value);
		}
		arrays[Mesh::ARRAY_WEIGHTS] = packed;
	}
	Vector<int> indices;
	if (p_arrays.has("indices")) {
		if (!read_indices(p_arrays["indices"], indices, reason)) {
			Dictionary data;
			data["param"] = "arrays.indices";
			data["reason"] = reason;
			r_failure = asset_failure("invalid_params", "indices are invalid", data);
			return false;
		}
		if (indices.size() > ASSET_MAX_MESH_INDICES) {
			Dictionary data;
			data["limit"] = ASSET_MAX_MESH_INDICES;
			data["count"] = indices.size();
			r_failure = asset_failure("too_large", "too many mesh indices", data);
			return false;
		}
		for (int i = 0; i < indices.size(); i++) {
			if (indices[i] < 0 || indices[i] >= vertices.size()) {
				Dictionary data;
				data["param"] = "arrays.indices";
				data["index"] = i;
				data["expected"] = vformat("0..%d", vertices.size() - 1);
				data["got"] = indices[i];
				r_failure = asset_failure("invalid_params", "index is outside the vertex range", data);
				return false;
			}
		}
		PackedInt32Array packed;
		for (int value : indices) {
			packed.push_back(value);
		}
		arrays[Mesh::ARRAY_INDEX] = packed;
	}
	r_arrays = arrays;
	r_summary["vertices"] = vertices.size();
	r_summary["indices"] = indices.size();
	r_summary["has_normals"] = has_normals;
	return true;
}

Variant packed_array_summary(const Variant &p_value) {
	const Variant::Type type = p_value.get_type();
	if (type == Variant::PACKED_VECTOR3_ARRAY) {
		const PackedVector3Array array = p_value;
		Array out;
		for (int i = 0; i < array.size() && i < ASSET_MAX_ARRAY_OUTPUT; i++) {
			const Vector3 value = array[i];
			Array row;
			row.push_back(value.x);
			row.push_back(value.y);
			row.push_back(value.z);
			out.push_back(row);
		}
		return out;
	}
	if (type == Variant::PACKED_VECTOR2_ARRAY) {
		const PackedVector2Array array = p_value;
		Array out;
		for (int i = 0; i < array.size() && i < ASSET_MAX_ARRAY_OUTPUT; i++) {
			const Vector2 value = array[i];
			Array row;
			row.push_back(value.x);
			row.push_back(value.y);
			out.push_back(row);
		}
		return out;
	}
	if (type == Variant::PACKED_COLOR_ARRAY) {
		const PackedColorArray array = p_value;
		Array out;
		for (int i = 0; i < array.size() && i < ASSET_MAX_ARRAY_OUTPUT; i++) {
			out.push_back(color_json(array[i]));
		}
		return out;
	}
	if (type == Variant::PACKED_INT32_ARRAY) {
		const PackedInt32Array array = p_value;
		Array out;
		for (int i = 0; i < array.size() && i < ASSET_MAX_ARRAY_OUTPUT; i++) {
			out.push_back(array[i]);
		}
		return out;
	}
	if (type == Variant::PACKED_FLOAT32_ARRAY) {
		const PackedFloat32Array array = p_value;
		Array out;
		for (int i = 0; i < array.size() && i < ASSET_MAX_ARRAY_OUTPUT; i++) {
			out.push_back(array[i]);
		}
		return out;
	}
	return Array();
}

Dictionary mesh_surface_json(ToolContext &p_ctx, Ref<ArrayMesh> p_mesh, int p_surface, bool p_include_arrays) {
	ResourceStore &store = p_ctx.host->get_resource_store();
	Dictionary data;
	data["index"] = p_surface;
	data["primitive"] = primitive_name(p_mesh->surface_get_primitive_type(p_surface));
	data["primitive_id"] = int(p_mesh->surface_get_primitive_type(p_surface));
	data["name"] = p_mesh->surface_get_name(p_surface);
	data["vertex_count"] = p_mesh->surface_get_array_len(p_surface);
	data["index_count"] = p_mesh->surface_get_array_index_len(p_surface);
	data["format"] = int64_t(p_mesh->surface_get_format(p_surface));
	const Ref<Material> material = p_mesh->surface_get_material(p_surface);
	data["material_handle"] = material.is_valid() ? store.handle_for(material.ptr(), p_ctx.session_id) : 0;
	data["material_path"] = material.is_valid() ? material->get_path() : String();
	if (p_include_arrays) {
		const Array arrays = p_mesh->surface_get_arrays(p_surface);
		Dictionary out;
		const char *keys[9] = { "vertices", "normals", "tangents", "colors", "uvs", "uv2s", "bones", "weights", "indices" };
		const int slots[9] = { Mesh::ARRAY_VERTEX, Mesh::ARRAY_NORMAL, Mesh::ARRAY_TANGENT, Mesh::ARRAY_COLOR,
			Mesh::ARRAY_TEX_UV, Mesh::ARRAY_TEX_UV2, Mesh::ARRAY_BONES, Mesh::ARRAY_WEIGHTS, Mesh::ARRAY_INDEX };
		for (int i = 0; i < 9; i++) {
			if (slots[i] < arrays.size() && arrays[slots[i]].get_type() != Variant::NIL) {
				out[keys[i]] = packed_array_summary(arrays[slots[i]]);
			}
		}
		data["arrays"] = out;
	}
	return data;
}

Dictionary mesh_metadata(ToolContext &p_ctx, Ref<ArrayMesh> p_mesh, bool p_include_arrays) {
	Dictionary data;
	data["surface_count"] = p_mesh->get_surface_count();
	Array surfaces;
	for (int i = 0; i < p_mesh->get_surface_count(); i++) {
		surfaces.push_back(mesh_surface_json(p_ctx, p_mesh, i, p_include_arrays));
	}
	data["surfaces"] = surfaces;
	return data;
}

bool require_mesh_target_handle(const Dictionary &p_args, ToolResult &r_failure) {
	if (!p_args.has("handle") || p_args["handle"].get_type() != Variant::INT) {
		Dictionary data;
		data["param"] = "handle";
		data["expected"] = "ArrayMesh handle";
		r_failure = asset_failure("invalid_params", "this action needs a mesh handle", data);
		return false;
	}
	return true;
}

Array vec2_json(const Vector2 &p_value) {
	Array out;
	out.push_back(p_value.x);
	out.push_back(p_value.y);
	return out;
}

Array vec3_json(const Vector3 &p_value) {
	Array out;
	out.push_back(p_value.x);
	out.push_back(p_value.y);
	out.push_back(p_value.z);
	return out;
}

Array color_array_json(const Color &p_value) {
	Array out;
	out.push_back(p_value.r);
	out.push_back(p_value.g);
	out.push_back(p_value.b);
	out.push_back(p_value.a);
	return out;
}

Dictionary transform3d_json(const Transform3D &p_transform) {
	Dictionary out;
	Array basis;
	for (int row = 0; row < 3; row++) {
		for (int column = 0; column < 3; column++) {
			basis.push_back(p_transform.basis.rows[row][column]);
		}
	}
	out["basis"] = basis;
	out["origin"] = vec3_json(p_transform.origin);
	return out;
}

Dictionary transform2d_json(const Transform2D &p_transform) {
	Dictionary out;
	out["x"] = vec2_json(p_transform.columns[0]);
	out["y"] = vec2_json(p_transform.columns[1]);
	out["origin"] = vec2_json(p_transform.columns[2]);
	return out;
}

bool read_vec2(const Variant &p_value, Vector2 &r_out, String &r_reason) {
	if (p_value.get_type() != Variant::ARRAY) {
		r_reason = "vector must be an array";
		return false;
	}
	const Array values = p_value;
	if (values.size() != 2) {
		r_reason = "vector must have 2 numbers";
		return false;
	}
	double x = 0;
	double y = 0;
	if (!read_number(values[0], x) || !read_number(values[1], y)) {
		r_reason = "vector must contain numbers";
		return false;
	}
	r_out = Vector2(x, y);
	return true;
}

bool read_vec3(const Variant &p_value, Vector3 &r_out, String &r_reason) {
	if (p_value.get_type() != Variant::ARRAY) {
		r_reason = "vector must be an array";
		return false;
	}
	const Array values = p_value;
	if (values.size() != 3) {
		r_reason = "vector must have 3 numbers";
		return false;
	}
	double x = 0;
	double y = 0;
	double z = 0;
	if (!read_number(values[0], x) || !read_number(values[1], y) || !read_number(values[2], z)) {
		r_reason = "vector must contain numbers";
		return false;
	}
	r_out = Vector3(x, y, z);
	return true;
}

bool parse_transform3d(const Variant &p_value, Transform3D &r_out, String &r_reason) {
	if (p_value.get_type() == Variant::ARRAY) {
		const Array values = p_value;
		if (values.size() != 12) {
			r_reason = "Transform3D arrays must have 12 numbers (row-major basis + origin)";
			return false;
		}
		double numbers[12] = {};
		for (int i = 0; i < 12; i++) {
			if (!read_number(values[i], numbers[i])) {
				r_reason = "Transform3D arrays must contain numbers";
				return false;
			}
		}
		const Basis basis(Vector3(numbers[0], numbers[3], numbers[6]),
				Vector3(numbers[1], numbers[4], numbers[7]),
				Vector3(numbers[2], numbers[5], numbers[8]));
		r_out = Transform3D(basis, Vector3(numbers[9], numbers[10], numbers[11]));
		return true;
	}
	if (p_value.get_type() != Variant::DICTIONARY) {
		r_reason = "transform must be an object or a 12-number array";
		return false;
	}
	const Dictionary value = p_value;
	if (value.has("basis")) {
		if (value["basis"].get_type() != Variant::ARRAY) {
			r_reason = "transform basis must be an array";
			return false;
		}
		const Array basis_values = value["basis"];
		if (basis_values.size() != 9) {
			r_reason = "transform basis must have 9 numbers";
			return false;
		}
		double numbers[9] = {};
		for (int i = 0; i < 9; i++) {
			if (!read_number(basis_values[i], numbers[i])) {
				r_reason = "transform basis must contain numbers";
				return false;
			}
		}
		Vector3 origin;
		if (!value.has("origin") || !read_vec3(value["origin"], origin, r_reason)) {
			return false;
		}
		const Basis basis(Vector3(numbers[0], numbers[3], numbers[6]),
				Vector3(numbers[1], numbers[4], numbers[7]),
				Vector3(numbers[2], numbers[5], numbers[8]));
		r_out = Transform3D(basis, origin);
		return true;
	}
	Vector3 position;
	Vector3 rotation_degrees;
	Vector3 scale(1, 1, 1);
	if (value.has("position") && !read_vec3(value["position"], position, r_reason)) {
		return false;
	}
	if (value.has("rotation_degrees")) {
		if (!read_vec3(value["rotation_degrees"], rotation_degrees, r_reason)) {
			return false;
		}
	} else if (value.has("rotation")) {
		Vector3 radians;
		if (!read_vec3(value["rotation"], radians, r_reason)) {
			return false;
		}
		rotation_degrees = Vector3(Math::rad_to_deg(radians.x), Math::rad_to_deg(radians.y), Math::rad_to_deg(radians.z));
	}
	if (value.has("scale") && !read_vec3(value["scale"], scale, r_reason)) {
		return false;
	}
	Basis basis = Basis::from_euler(Vector3(Math::deg_to_rad(rotation_degrees.x),
			Math::deg_to_rad(rotation_degrees.y), Math::deg_to_rad(rotation_degrees.z)));
	basis = basis.scaled(scale);
	r_out = Transform3D(basis, position);
	return true;
}

bool parse_transform2d(const Variant &p_value, Transform2D &r_out, String &r_reason) {
	if (p_value.get_type() == Variant::ARRAY) {
		const Array values = p_value;
		if (values.size() != 6) {
			r_reason = "Transform2D arrays must have 6 numbers [x.x, x.y, y.x, y.y, origin.x, origin.y]";
			return false;
		}
		double numbers[6] = {};
		for (int i = 0; i < 6; i++) {
			if (!read_number(values[i], numbers[i])) {
				r_reason = "Transform2D arrays must contain numbers";
				return false;
			}
		}
		r_out = Transform2D(Vector2(numbers[0], numbers[1]), Vector2(numbers[2], numbers[3]), Vector2(numbers[4], numbers[5]));
		return true;
	}
	if (p_value.get_type() != Variant::DICTIONARY) {
		r_reason = "transform must be an object or a 6-number array";
		return false;
	}
	const Dictionary value = p_value;
	if (value.has("x") || value.has("y") || value.has("origin")) {
		Vector2 x_axis(1, 0);
		Vector2 y_axis(0, 1);
		Vector2 origin;
		if ((value.has("x") && !read_vec2(value["x"], x_axis, r_reason)) ||
				(value.has("y") && !read_vec2(value["y"], y_axis, r_reason)) ||
				(value.has("origin") && !read_vec2(value["origin"], origin, r_reason))) {
			return false;
		}
		r_out = Transform2D(x_axis, y_axis, origin);
		return true;
	}
	Vector2 position;
	if (value.has("position") && !read_vec2(value["position"], position, r_reason)) {
		return false;
	}
	double rotation = 0;
	if (value.has("rotation")) {
		if (!read_number(value["rotation"], rotation)) {
			r_reason = "rotation must be a number";
			return false;
		}
	}
	r_out = Transform2D(rotation, position);
	return true;
}

bool resolve_multimesh_mesh(ToolContext &p_ctx, const Dictionary &p_args, Ref<Mesh> &r_mesh, bool p_required, ToolResult &r_failure) {
	const bool has_handle = p_args.has("mesh_handle") && p_args["mesh_handle"].get_type() == Variant::INT;
	const bool has_path = p_args.has("mesh_path") && p_args["mesh_path"].get_type() == Variant::STRING &&
			!String(p_args["mesh_path"]).strip_edges().is_empty();
	if (has_handle && has_path) {
		r_failure = asset_failure("invalid_params", "use exactly one of mesh_handle or mesh_path");
		return false;
	}
	if (!has_handle && !has_path) {
		if (p_required) {
			r_failure = asset_failure("invalid_params", "this action needs mesh_handle or mesh_path");
			return false;
		}
		return true;
	}
	if (has_handle) {
		AssetTarget mesh_target;
		if (!resolve_handle(p_ctx, int(int64_t(p_args["mesh_handle"])), "Mesh", mesh_target, r_failure)) {
			return false;
		}
		r_mesh = Ref<Mesh>(Object::cast_to<Mesh>(mesh_target.resource));
		if (r_mesh.is_null()) {
			r_failure = asset_failure("invalid_params", "mesh_handle is not a Mesh");
			return false;
		}
		return true;
	}
	const String path = String(p_args["mesh_path"]).strip_edges();
	PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
	if (!resolved.ok) {
		Dictionary data;
		data["path"] = path;
		data["reason"] = resolved.error_message;
		r_failure = asset_failure(resolved.error_code, "mesh path is not allowed", data);
		return false;
	}
	if (!ResourceLoader::exists(resolved.logical)) {
		Dictionary data;
		data["path"] = resolved.logical;
		r_failure = asset_failure("not_found", "mesh resource does not exist", data);
		return false;
	}
	Error load_error = OK;
	Ref<Resource> resource = ResourceLoader::load(resolved.logical, String(), ResourceLoader::CACHE_MODE_REUSE, &load_error);
	Mesh *mesh = resource.is_valid() ? Object::cast_to<Mesh>(resource.ptr()) : nullptr;
	if (mesh == nullptr) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["expected"] = "Mesh";
		data["got"] = resource.is_valid() ? resource->get_class() : "null";
		r_failure = asset_failure("invalid_params", "resource is not a Mesh", data);
		return false;
	}
	r_mesh = Ref<Mesh>(mesh);
	return true;
}

bool resolve_multimesh_target(ToolContext &p_ctx, const Dictionary &p_args, AssetTarget &r_target, ToolResult &r_failure) {
	const bool has_handle = p_args.has("handle") && p_args["handle"].get_type() == Variant::INT;
	const bool has_path = p_args.has("path") && p_args["path"].get_type() == Variant::STRING &&
			!String(p_args["path"]).strip_edges().is_empty();
	if (has_handle == has_path) {
		r_failure = asset_failure("invalid_params", "multimesh target needs exactly one of handle or path");
		return false;
	}
	if (has_handle) {
		return resolve_handle(p_ctx, int(int64_t(p_args["handle"])), "MultiMesh", r_target, r_failure);
	}
	const String path = String(p_args["path"]).strip_edges();
	PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
	if (!resolved.ok) {
		Dictionary data;
		data["path"] = path;
		data["reason"] = resolved.error_message;
		r_failure = asset_failure(resolved.error_code, "multimesh path is not allowed", data);
		return false;
	}
	if (!ResourceLoader::exists(resolved.logical)) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["fix"] = "pass a MultiMesh .res/.tres resource";
		r_failure = asset_failure("not_found", "multimesh resource does not exist", data);
		return false;
	}
	Error load_error = OK;
	Ref<Resource> resource = ResourceLoader::load(resolved.logical, String(), ResourceLoader::CACHE_MODE_REUSE, &load_error);
	MultiMesh *multimesh = resource.is_valid() ? Object::cast_to<MultiMesh>(resource.ptr()) : nullptr;
	if (multimesh == nullptr) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["expected"] = "MultiMesh";
		data["got"] = resource.is_valid() ? resource->get_class() : "null";
		r_failure = asset_failure("invalid_params", "resource is not a MultiMesh", data);
		return false;
	}
	const int handle = lease_resource(p_ctx, resource, resolved.logical, r_failure);
	if (handle == 0) {
		return false;
	}
	AssetTarget stored_target;
	if (!resolve_handle(p_ctx, handle, "MultiMesh", stored_target, r_failure)) {
		return false;
	}
	r_target = stored_target;
	return true;
}

Dictionary multimesh_instance_json(const Ref<MultiMesh> &p_multimesh, int p_index) {
	Dictionary out;
	out["index"] = p_index;
	if (p_multimesh->get_transform_format() == MultiMesh::TRANSFORM_2D) {
		out["transform"] = transform2d_json(p_multimesh->get_instance_transform_2d(p_index));
	} else {
		out["transform"] = transform3d_json(p_multimesh->get_instance_transform(p_index));
	}
	if (p_multimesh->is_using_colors()) {
		out["color"] = color_array_json(p_multimesh->get_instance_color(p_index));
	}
	if (p_multimesh->is_using_custom_data()) {
		out["custom_data"] = color_array_json(p_multimesh->get_instance_custom_data(p_index));
	}
	return out;
}

Dictionary multimesh_metadata(const Ref<MultiMesh> &p_multimesh, bool p_include_instances, int p_instance_limit) {
	Dictionary out;
	out["type"] = "MultiMesh";
	out["instance_count"] = p_multimesh->get_instance_count();
	out["visible_instance_count"] = p_multimesh->get_visible_instance_count();
	out["transform_format"] = p_multimesh->get_transform_format() == MultiMesh::TRANSFORM_2D ? "2d" : "3d";
	out["use_colors"] = p_multimesh->is_using_colors();
	out["use_custom_data"] = p_multimesh->is_using_custom_data();
	const Ref<Mesh> mesh = p_multimesh->get_mesh();
	out["has_mesh"] = mesh.is_valid();
	out["mesh_class"] = mesh.is_valid() ? mesh->get_class() : String();
	out["mesh_path"] = mesh.is_valid() ? mesh->get_path() : String();
	const AABB aabb = p_multimesh->get_aabb();
	Dictionary bounds;
	bounds["position"] = vec3_json(aabb.position);
	bounds["size"] = vec3_json(aabb.size);
	out["aabb"] = bounds;
	if (p_include_instances) {
		Array instances;
		const int count = MIN(p_multimesh->get_instance_count(), p_instance_limit);
		for (int i = 0; i < count; i++) {
			instances.push_back(multimesh_instance_json(p_multimesh, i));
		}
		out["instances"] = instances;
		out["instances_truncated"] = count < p_multimesh->get_instance_count();
	}
	return out;
}

} // namespace

bool prepare_resource_save_action(ToolContext &p_ctx, const Dictionary &p_args, const String &p_stored_path, int p_handle,
		String &r_logical, String &r_absolute, Dictionary &r_data, ToolResult &r_failure);

} // namespace agent
