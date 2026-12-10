#include "resource/resource_mutate_tools.h"

#include "agent_host.h"
#include "core/core_bind.h"
#include "core/errors.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/object/object.h"
#include "core/path_sandbox.h"
#include "resource/resource_store.h"
#include "scene/resources/3d/concave_polygon_shape_3d.h"
#include "scene/resources/curve.h"
#include "scene/resources/image_texture.h"
#include "scene/resources/mesh.h"
#include "scene/resources/multimesh.h"
#include "scene/resources/texture.h"
#include "workspace/workspace_util.h"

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

bool read_number(const Variant &p_value, double &r_out) {
	if (p_value.get_type() == Variant::INT || p_value.get_type() == Variant::FLOAT) {
		r_out = double(p_value);
		return true;
	}
	return false;
}

bool parse_color(const Variant &p_value, Color &r_out, String &r_reason) {
	if (p_value.get_type() == Variant::STRING) {
		const String text = String(p_value).strip_edges();
		if (text.is_empty()) {
			r_reason = "color is empty";
			return false;
		}
		const Color parsed = Color::from_string(text, Color(-1, -1, -1, -1));
		if (parsed.r < 0.0f) {
			r_reason = "color is not a Godot color string";
			return false;
		}
		r_out = parsed.clamp();
		return true;
	}
	if (p_value.get_type() == Variant::ARRAY) {
		const Array values = p_value;
		if (values.size() != 3 && values.size() != 4) {
			r_reason = "color arrays must have 3 or 4 numbers";
			return false;
		}
		float components[4] = { 0, 0, 0, 1 };
		bool use_byte_scale = false;
		for (int i = 0; i < values.size(); i++) {
			double number = 0;
			if (!read_number(values[i], number)) {
				r_reason = "color arrays must contain numbers";
				return false;
			}
			if (number < 0.0 || number > 255.0) {
				r_reason = "color components must be in 0..1 or 0..255";
				return false;
			}
			if (number > 1.0) {
				use_byte_scale = true;
			}
			components[i] = float(number);
		}
		if (use_byte_scale) {
			for (int i = 0; i < 4; i++) {
				components[i] /= 255.0f;
			}
		}
		r_out = Color(components[0], components[1], components[2], components[3]).clamp();
		return true;
	}
	if (p_value.get_type() == Variant::DICTIONARY) {
		const Dictionary values = p_value;
		const char *keys[3] = { "r", "g", "b" };
		float components[4] = { 0, 0, 0, 1 };
		bool use_byte_scale = false;
		for (int i = 0; i < 3; i++) {
			if (!values.has(keys[i])) {
				r_reason = vformat("color object is missing '%s'", keys[i]);
				return false;
			}
			double number = 0;
			if (!read_number(values[keys[i]], number) || number < 0.0 || number > 255.0) {
				r_reason = "color components must be numbers in 0..1 or 0..255";
				return false;
			}
			if (number > 1.0) {
				use_byte_scale = true;
			}
			components[i] = float(number);
		}
		if (values.has("a")) {
			double alpha = 0;
			if (!read_number(values["a"], alpha) || alpha < 0.0 || alpha > 255.0) {
				r_reason = "alpha must be a number in 0..1 or 0..255";
				return false;
			}
			if (alpha > 1.0) {
				use_byte_scale = true;
			}
			components[3] = float(alpha);
		}
		if (use_byte_scale) {
			for (int i = 0; i < 4; i++) {
				components[i] /= 255.0f;
			}
		}
		r_out = Color(components[0], components[1], components[2], components[3]).clamp();
		return true;
	}
	r_reason = "color must be a string, array or object";
	return false;
}

String color_hex(const Color &p_color) {
	return "#" + p_color.to_html(true);
}

Dictionary color_json(const Color &p_color) {
	Dictionary out;
	out["hex"] = color_hex(p_color);
	Array rgba;
	rgba.push_back(p_color.r);
	rgba.push_back(p_color.g);
	rgba.push_back(p_color.b);
	rgba.push_back(p_color.a);
	out["rgba"] = rgba;
	return out;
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

bool parse_rect(const Variant &p_value, Rect2i &r_rect, String &r_reason) {
	if (p_value.get_type() != Variant::DICTIONARY) {
		r_reason = "rect must be an object with x/y/width/height";
		return false;
	}
	const Dictionary value = p_value;
	const char *required[4] = { "x", "y", "width", "height" };
	int numbers[4] = { 0, 0, 0, 0 };
	for (int i = 0; i < 4; i++) {
		if (!value.has(required[i])) {
			r_reason = vformat("rect is missing '%s'", required[i]);
			return false;
		}
		double number = 0;
		if (!read_number(value[required[i]], number)) {
			r_reason = vformat("rect.%s must be a number", required[i]);
			return false;
		}
		numbers[i] = int(number);
	}
	if (numbers[2] <= 0 || numbers[3] <= 0) {
		r_reason = "rect.width and rect.height must be positive";
		return false;
	}
	r_rect = Rect2i(numbers[0], numbers[1], numbers[2], numbers[3]);
	return true;
}

bool parse_vec2(const Variant &p_value, Vector2 &r_out, String &r_reason) {
	if (p_value.get_type() == Variant::ARRAY) {
		const Array values = p_value;
		if (values.size() != 2) {
			r_reason = "vectors must have 2 numbers";
			return false;
		}
		double x = 0;
		double y = 0;
		if (!read_number(values[0], x) || !read_number(values[1], y)) {
			r_reason = "vectors must contain numbers";
			return false;
		}
		r_out = Vector2(x, y);
		return true;
	}
	if (p_value.get_type() == Variant::DICTIONARY) {
		const Dictionary values = p_value;
		double x = 0;
		double y = 0;
		if (!values.has("x") || !values.has("y") || !read_number(values["x"], x) || !read_number(values["y"], y)) {
			r_reason = "vector objects need numeric x and y";
			return false;
		}
		r_out = Vector2(x, y);
		return true;
	}
	r_reason = "vector must be an array or object";
	return false;
}

bool parse_vec3(const Variant &p_value, Vector3 &r_out, String &r_reason) {
	if (p_value.get_type() == Variant::ARRAY) {
		const Array values = p_value;
		if (values.size() != 3) {
			r_reason = "vectors must have 3 numbers";
			return false;
		}
		double x = 0;
		double y = 0;
		double z = 0;
		if (!read_number(values[0], x) || !read_number(values[1], y) || !read_number(values[2], z)) {
			r_reason = "vectors must contain numbers";
			return false;
		}
		r_out = Vector3(x, y, z);
		return true;
	}
	if (p_value.get_type() == Variant::DICTIONARY) {
		const Dictionary values = p_value;
		double x = 0;
		double y = 0;
		double z = 0;
		if (!values.has("x") || !values.has("y") || !values.has("z") ||
				!read_number(values["x"], x) || !read_number(values["y"], y) || !read_number(values["z"], z)) {
			r_reason = "vector objects need numeric x, y and z";
			return false;
		}
		r_out = Vector3(x, y, z);
		return true;
	}
	r_reason = "vector must be an array or object";
	return false;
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

void canvas_blend_pixel(const Ref<Image> &p_image, int p_x, int p_y, const Color &p_color) {
	if (p_x < 0 || p_y < 0 || p_x >= p_image->get_width() || p_y >= p_image->get_height()) {
		return;
	}
	const Color dst = p_image->get_pixel(p_x, p_y);
	p_image->set_pixel(p_x, p_y, dst.blend(p_color));
}

void canvas_draw_disk(const Ref<Image> &p_image, const Vector2 &p_center, float p_radius, const Color &p_color) {
	const float radius = MAX(p_radius, 0.5f);
	const int x0 = MAX(0, int(Math::floor(p_center.x - radius - 1.0f)));
	const int y0 = MAX(0, int(Math::floor(p_center.y - radius - 1.0f)));
	const int x1 = MIN(p_image->get_width() - 1, int(Math::ceil(p_center.x + radius + 1.0f)));
	const int y1 = MIN(p_image->get_height() - 1, int(Math::ceil(p_center.y + radius + 1.0f)));
	for (int y = y0; y <= y1; y++) {
		for (int x = x0; x <= x1; x++) {
			const float distance = Vector2(float(x) + 0.5f, float(y) + 0.5f).distance_to(p_center);
			const float coverage = CLAMP(radius + 0.5f - distance, 0.0f, 1.0f);
			if (coverage <= 0.0f) {
				continue;
			}
			Color color = p_color;
			color.a *= coverage;
			canvas_blend_pixel(p_image, x, y, color);
		}
	}
}

void canvas_draw_line(const Ref<Image> &p_image, const Vector2 &p_from, const Vector2 &p_to, float p_radius, const Color &p_color) {
	const float radius = MAX(p_radius, 0.5f);
	const float length = p_from.distance_to(p_to);
	const int steps = MAX(1, int(Math::ceil(length / MAX(radius * 0.35f, 0.5f))));
	for (int i = 0; i <= steps; i++) {
		const float t = float(i) / float(steps);
		canvas_draw_disk(p_image, p_from.lerp(p_to, t), radius, p_color);
	}
}

void canvas_fill_rect(const Ref<Image> &p_image, const Rect2i &p_rect, const Color &p_color) {
	const int x0 = MAX(0, p_rect.position.x);
	const int y0 = MAX(0, p_rect.position.y);
	const int x1 = MIN(p_image->get_width(), p_rect.position.x + p_rect.size.x);
	const int y1 = MIN(p_image->get_height(), p_rect.position.y + p_rect.size.y);
	for (int y = y0; y < y1; y++) {
		for (int x = x0; x < x1; x++) {
			canvas_blend_pixel(p_image, x, y, p_color);
		}
	}
}

void canvas_draw_polyline(const Ref<Image> &p_image, const Vector<Vector2> &p_points, float p_radius,
		const Color &p_color, bool p_closed) {
	if (p_points.size() < 2) {
		return;
	}
	for (int i = 1; i < p_points.size(); i++) {
		canvas_draw_line(p_image, p_points[i - 1], p_points[i], p_radius, p_color);
	}
	if (p_closed) {
		canvas_draw_line(p_image, p_points[p_points.size() - 1], p_points[0], p_radius, p_color);
	}
}

void canvas_fill_polygon(const Ref<Image> &p_image, const Vector<Vector2> &p_points, const Color &p_color) {
	if (p_points.size() < 3) {
		return;
	}
	float min_y = p_points[0].y;
	float max_y = p_points[0].y;
	for (int i = 1; i < p_points.size(); i++) {
		min_y = MIN(min_y, p_points[i].y);
		max_y = MAX(max_y, p_points[i].y);
	}
	const int y0 = MAX(0, int(Math::floor(min_y)));
	const int y1 = MIN(p_image->get_height() - 1, int(Math::ceil(max_y)));
	for (int y = y0; y <= y1; y++) {
		const float scan_y = float(y) + 0.5f;
		Vector<float> crossings;
		for (int i = 0; i < p_points.size(); i++) {
			const Vector2 a = p_points[i];
			const Vector2 b = p_points[(i + 1) % p_points.size()];
			if ((a.y <= scan_y && b.y > scan_y) || (b.y <= scan_y && a.y > scan_y)) {
				const float t = (scan_y - a.y) / (b.y - a.y);
				crossings.push_back(a.x + t * (b.x - a.x));
			}
		}
		for (int i = 0; i < crossings.size(); i++) {
			for (int j = i + 1; j < crossings.size(); j++) {
				if (crossings[j] < crossings[i]) {
					const float tmp = crossings[i];
					crossings.write[i] = crossings[j];
					crossings.write[j] = tmp;
				}
			}
		}
		for (int i = 0; i + 1 < crossings.size(); i += 2) {
			const int x0 = MAX(0, int(Math::ceil(crossings[i] - 0.5f)));
			const int x1 = MIN(p_image->get_width() - 1, int(Math::floor(crossings[i + 1] - 0.5f)));
			for (int x = x0; x <= x1; x++) {
				canvas_blend_pixel(p_image, x, y, p_color);
			}
		}
	}
}

void canvas_fill_ellipse(const Ref<Image> &p_image, const Rect2i &p_rect, const Color &p_color) {
	const float cx = float(p_rect.position.x) + float(p_rect.size.x) * 0.5f;
	const float cy = float(p_rect.position.y) + float(p_rect.size.y) * 0.5f;
	const float rx = MAX(0.5f, float(p_rect.size.x) * 0.5f);
	const float ry = MAX(0.5f, float(p_rect.size.y) * 0.5f);
	const int x0 = MAX(0, p_rect.position.x);
	const int y0 = MAX(0, p_rect.position.y);
	const int x1 = MIN(p_image->get_width(), p_rect.position.x + p_rect.size.x);
	const int y1 = MIN(p_image->get_height(), p_rect.position.y + p_rect.size.y);
	for (int y = y0; y < y1; y++) {
		for (int x = x0; x < x1; x++) {
			const float nx = (float(x) + 0.5f - cx) / rx;
			const float ny = (float(y) + 0.5f - cy) / ry;
			if (nx * nx + ny * ny <= 1.0f) {
				canvas_blend_pixel(p_image, x, y, p_color);
			}
		}
	}
}

void canvas_draw_ellipse(const Ref<Image> &p_image, const Rect2i &p_rect, float p_radius, const Color &p_color) {
	const float cx = float(p_rect.position.x) + float(p_rect.size.x) * 0.5f;
	const float cy = float(p_rect.position.y) + float(p_rect.size.y) * 0.5f;
	const float rx = MAX(0.5f, float(p_rect.size.x) * 0.5f);
	const float ry = MAX(0.5f, float(p_rect.size.y) * 0.5f);
	const int segments = 96;
	Vector2 previous;
	for (int i = 0; i <= segments; i++) {
		const float angle = Math::TAU * float(i) / float(segments);
		const Vector2 point(cx + Math::cos(angle) * rx, cy + Math::sin(angle) * ry);
		if (i > 0) {
			canvas_draw_line(p_image, previous, point, p_radius, p_color);
		}
		previous = point;
	}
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

Dictionary canvas_preview(const Ref<Image> &p_image, int p_max_size) {
	Ref<Image> preview;
	preview.instantiate();
	preview->copy_internals_from(p_image);
	int width = preview->get_width();
	int height = preview->get_height();
	const int longest = MAX(width, height);
	if (longest > p_max_size) {
		const float scale = float(p_max_size) / float(longest);
		width = MAX(1, int(Math::round(float(width) * scale)));
		height = MAX(1, int(Math::round(float(height) * scale)));
		preview->resize(width, height, Image::INTERPOLATE_LANCZOS);
	}
	const Vector<uint8_t> png = preview->save_png_to_buffer();
	Dictionary out;
	out["base64"] = CoreBind::Marshalls::get_singleton()->raw_to_base64(png);
	out["mime"] = "image/png";
	out["format"] = "png";
	out["width"] = preview->get_width();
	out["height"] = preview->get_height();
	out["bytes"] = int64_t(png.size());
	return out;
}

void canvas_attach_preview(const Dictionary &p_args, const Ref<Image> &p_image, Dictionary &r_data) {
	bool include_preview = true;
	if (p_args.has("include_preview")) {
		include_preview = bool(p_args["include_preview"]);
	}
	if (!include_preview) {
		return;
	}
	int max_size = 384;
	if (p_args.has("max_size")) {
		const Variant value = p_args["max_size"];
		if (value.get_type() == Variant::INT || value.get_type() == Variant::FLOAT) {
			max_size = CLAMP(int(value), 64, 1024);
		}
	}
	r_data["preview"] = canvas_preview(p_image, max_size);
	r_data["preview_mime"] = "image/png";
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

ToolResult tool_image_mutate(ToolContext &p_ctx) {
	const Dictionary &args = p_ctx.args;
	if (!args.has("action") || args["action"].get_type() != Variant::STRING) {
		Dictionary data;
		data["param"] = "action";
		data["expected"] = "create|load|get|stroke|shape|preview|undo|redo|set_pixels|fill|fill_rect|resize|flip|convert|mipmaps|texture|save";
		return asset_failure("invalid_params", "image.mutate needs an action", data);
	}
	const String action = String(args["action"]).strip_edges().to_lower();
	ResourceStore &store = p_ctx.host->get_resource_store();

	if (action == "create") {
		int width = 0;
		int height = 0;
		ToolResult failure;
		if (!require_int_arg(args, "width", width, failure) || !require_int_arg(args, "height", height, failure)) {
			return failure;
		}
		if (!validate_image_dimensions(width, height, failure)) {
			return failure;
		}
		Image::Format format = Image::FORMAT_RGBA8;
		String format_text;
		if (args.has("format")) {
			if (!require_string_arg(args, "format", format_text, failure)) {
				return failure;
			}
			if (!parse_image_format(format_text, format)) {
				Dictionary data;
				data["param"] = "format";
				data["got"] = format_text;
				data["fix"] = "use l8, la8, rgb8, rgba8, rf, rgf, rgbf or rgbaf";
				return asset_failure("invalid_params", "image format is not supported for editing", data);
			}
		}
		const bool mipmaps = args.has("mipmaps") && bool(args["mipmaps"]);
		Color fill = Color(0, 0, 0, 0);
		if (args.has("color")) {
			String reason;
			if (!parse_color(args["color"], fill, reason)) {
				Dictionary data;
				data["param"] = "color";
				data["reason"] = reason;
				return asset_failure("invalid_params", "fill color is invalid", data);
			}
		}
		Ref<Image> image = Image::create_empty(width, height, mipmaps, format);
		if (image.is_null()) {
			Dictionary data;
			data["width"] = width;
			data["height"] = height;
			data["format"] = format_text;
			return asset_failure("precondition_failed", "the image could not be created", data);
		}
		image->fill(fill);
		if (args.has("data_base64") && args["data_base64"].get_type() == Variant::STRING) {
			const String encoded = args["data_base64"];
			if (!encoded.is_empty()) {
				const Vector<uint8_t> bytes = CoreBind::Marshalls::get_singleton()->base64_to_raw(encoded);
				if (int64_t(bytes.size()) != int64_t(image->get_data_size())) {
					Dictionary data;
					data["param"] = "data_base64";
					data["expected_bytes"] = int64_t(image->get_data_size());
					data["got_bytes"] = int64_t(bytes.size());
					return asset_failure("invalid_params", "raw image bytes do not match width/height/format", data);
				}
				image->set_data(width, height, mipmaps, format, bytes);
			}
		}
		Dictionary data = image_metadata(image);
		data["action"] = action;
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_create"] = true;
			return ToolResult::success(data);
		}
		const int handle = lease_resource(p_ctx, image, String(), failure);
		if (handle == 0) {
			return failure;
		}
		data["handle"] = handle;
		data["revision"] = int64_t(store.revision_of(handle));
		return ToolResult::success(data);
	}

	if (action == "load") {
		if (!args.has("path") || args["path"].get_type() != Variant::STRING || String(args["path"]).strip_edges().is_empty()) {
			Dictionary data;
			data["param"] = "path";
			data["expected"] = "res:// image file";
			return asset_failure("invalid_params", "load needs an image path", data);
		}
		const String path = String(args["path"]).strip_edges();
		PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
		if (!resolved.ok) {
			Dictionary data;
			data["path"] = path;
			data["reason"] = resolved.error_message;
			return asset_failure(resolved.error_code, "image path is not allowed", data);
		}
		if (!FileAccess::exists(resolved.absolute)) {
			Dictionary data;
			data["path"] = resolved.logical;
			return asset_failure("not_found", "image file does not exist", data);
		}
		Ref<Image> image = Ref<Image>(memnew(Image));
		const Error load_error = image->load(resolved.absolute);
		if (load_error != OK || image.is_null()) {
			Dictionary data;
			data["path"] = resolved.logical;
			data["error"] = int(load_error);
			return asset_failure("invalid_params", "image could not be loaded", data);
		}
		Dictionary data = image_metadata(image);
		data["action"] = action;
		data["path"] = resolved.logical;
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_load"] = true;
			return ToolResult::success(data);
		}
		ToolResult failure;
		const int handle = lease_resource(p_ctx, image, String(), failure);
		if (handle == 0) {
			return failure;
		}
		data["handle"] = handle;
		data["revision"] = int64_t(store.revision_of(handle));
		return ToolResult::success(data);
	}

	AssetTarget target;
	ToolResult failure;
	if (action == "save") {
		if (!parse_image_target_handle_only(p_ctx, args, target, failure)) {
			return failure;
		}
	} else if (!resolve_image_target(p_ctx, args, target, failure)) {
		return failure;
	}
	Ref<Image> image = Ref<Image>(Object::cast_to<Image>(target.resource));
	if (image.is_null()) {
		Dictionary data;
		data["handle"] = target.handle;
		data["expected"] = "Image";
		data["got"] = target.resource != nullptr ? target.resource->get_class() : "null";
		return asset_failure("invalid_params", "target is not an Image", data);
	}

	if (action == "get") {
		Dictionary data = image_metadata(image);
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		if (args.has("region")) {
			Rect2i region;
			String reason;
			if (!parse_rect(args["region"], region, reason)) {
				Dictionary fail_data;
				fail_data["param"] = "region";
				fail_data["reason"] = reason;
				return asset_failure("invalid_params", "pixel region is invalid", fail_data);
			}
			Array pixels;
			if (!image_region_pixels(image, region, pixels, failure)) {
				return failure;
			}
			data["pixels"] = pixels;
		}
		if (args.has("include_data") && bool(args["include_data"])) {
			const Vector<uint8_t> bytes = image->get_data();
			if (int64_t(bytes.size()) > ASSET_MAX_RAW_BYTES) {
				Dictionary fail_data;
				fail_data["bytes"] = int64_t(bytes.size());
				fail_data["limit"] = ASSET_MAX_RAW_BYTES;
				return asset_failure("too_large", "raw image data is too large", fail_data);
			}
			data["data_base64"] = CoreBind::Marshalls::get_singleton()->raw_to_base64(bytes);
			data["data_bytes"] = int64_t(bytes.size());
			data["sha256"] = workspace_util::sha256_hex(bytes);
		}
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "preview") {
		int max_size = 512;
		if (args.has("max_size") && !read_int_arg(args, "max_size", max_size, failure)) {
			return failure;
		}
		if (max_size < 64 || max_size > 1024) {
			Dictionary data;
			data["param"] = "max_size";
			data["range"] = "[64,1024]";
			data["got"] = max_size;
			return asset_failure("invalid_params", "preview max_size is out of range", data);
		}
		Dictionary data = image_metadata(image);
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["preview"] = canvas_preview(image, max_size);
		data["preview_mime"] = "image/png";
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (!image_mutation_allowed(image, failure)) {
		return failure;
	}

	if (action == "undo" || action == "redo") {
		const bool undo_action = action == "undo";
		Array from = canvas_history_array(image, undo_action ? "agent_canvas_undo" : "agent_canvas_redo");
		Array to = canvas_history_array(image, undo_action ? "agent_canvas_redo" : "agent_canvas_undo");
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["dry_run"] = p_ctx.dry_run;
		data["source_depth"] = from.size();
		if (from.is_empty()) {
			data["reason"] = undo_action ? "nothing to undo" : "nothing to redo";
			return asset_failure("precondition_failed", undo_action ? "canvas has no undo step" : "canvas has no redo step", data);
		}
		if (p_ctx.dry_run) {
			data["applied"] = false;
			data["would_restore"] = true;
			return ToolResult::success(data);
		}
		const Ref<Image> snapshot = from[from.size() - 1];
		from.remove_at(from.size() - 1);
		if (to.size() >= ASSET_MAX_CANVAS_HISTORY) {
			to.remove_at(0);
		}
		to.push_back(canvas_snapshot(image));
		image->copy_internals_from(snapshot);
		image->set_meta(undo_action ? "agent_canvas_undo" : "agent_canvas_redo", from);
		image->set_meta(undo_action ? "agent_canvas_redo" : "agent_canvas_undo", to);
		store.bump_revision(target.handle);
		data["applied"] = true;
		data["undo_depth"] = canvas_history_array(image, "agent_canvas_undo").size();
		data["redo_depth"] = canvas_history_array(image, "agent_canvas_redo").size();
		data["revision"] = int64_t(store.revision_of(target.handle));
		canvas_attach_preview(args, image, data);
		return ToolResult::success(data);
	}

	if (action == "stroke" || action == "shape") {
		Vector<Vector2> points;
		const bool is_stroke = action == "stroke";
		if (is_stroke || (args.has("shape") && String(args["shape"]).strip_edges().to_lower() == "line") ||
				(args.has("shape") && String(args["shape"]).strip_edges().to_lower() == "polygon")) {
			if (!read_canvas_points(args, points, failure)) {
				return failure;
			}
		}

		Color color;
		String reason;
		if (!args.has("color") || !parse_color(args["color"], color, reason)) {
			Dictionary data;
			data["param"] = "color";
			data["reason"] = reason;
			return asset_failure("invalid_params", "drawing needs a valid color", data);
		}

		int thickness = 2;
		if (args.has("thickness") && !read_int_arg(args, "thickness", thickness, failure)) {
			return failure;
		}
		if (thickness < 1 || thickness > 128) {
			Dictionary data;
			data["param"] = "thickness";
			data["range"] = "[1,128]";
			data["got"] = thickness;
			return asset_failure("invalid_params", "stroke thickness is out of range", data);
		}

		int stroke_width = 0;
		if (args.has("stroke_width") && !read_int_arg(args, "stroke_width", stroke_width, failure)) {
			return failure;
		}
		if (stroke_width < 0 || stroke_width > 128) {
			Dictionary data;
			data["param"] = "stroke_width";
			data["range"] = "[0,128]";
			data["got"] = stroke_width;
			return asset_failure("invalid_params", "shape stroke_width is out of range", data);
		}

		const bool closed = args.has("closed") && bool(args["closed"]);
		const bool fill = args.has("fill") && bool(args["fill"]);
		Color stroke_color = color;
		if (args.has("stroke_color")) {
			if (!parse_color(args["stroke_color"], stroke_color, reason)) {
				Dictionary data;
				data["param"] = "stroke_color";
				data["reason"] = reason;
				return asset_failure("invalid_params", "shape stroke_color is invalid", data);
			}
		}

		String shape = "line";
		Rect2i rect;
		if (!is_stroke) {
			if (!args.has("shape") || !read_string_arg(args, "shape", shape, failure)) {
				Dictionary data;
				data["param"] = "shape";
				data["expected"] = "line|rect|ellipse|polygon";
				return asset_failure("invalid_params", "shape action needs a shape", data);
			}
			shape = shape.strip_edges().to_lower();
			if (shape != "line" && shape != "rect" && shape != "ellipse" && shape != "polygon") {
				Dictionary data;
				data["param"] = "shape";
				data["got"] = shape;
				return asset_failure("invalid_params", "shape must be line, rect, ellipse or polygon", data);
			}
			if (shape == "rect" || shape == "ellipse") {
				if (!args.has("rect") || !parse_rect(args["rect"], rect, reason)) {
					Dictionary data;
					data["param"] = "rect";
					data["reason"] = reason;
					return asset_failure("invalid_params", "rect/ellipse needs a valid rect", data);
				}
				if (rect.position.x < 0 || rect.position.y < 0 ||
						rect.position.x + rect.size.x > image->get_width() ||
						rect.position.y + rect.size.y > image->get_height()) {
					Dictionary data;
					data["param"] = "rect";
					data["image_width"] = image->get_width();
					data["image_height"] = image->get_height();
					return asset_failure("invalid_params", "shape rect is outside the image", data);
				}
			}
			if (shape == "polygon" && points.size() < 3) {
				Dictionary data;
				data["param"] = "points";
				data["min"] = 3;
				data["got"] = points.size();
				return asset_failure("invalid_params", "polygon needs at least three points", data);
			}
		}

		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["shape"] = is_stroke ? "stroke" : shape;
		data["point_count"] = points.size();
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_draw"] = true;
			return ToolResult::success(data);
		}

		canvas_push_undo(image);
		if (is_stroke) {
			canvas_draw_polyline(image, points, float(thickness) * 0.5f, color, closed);
		} else if (shape == "line") {
			canvas_draw_polyline(image, points, float(thickness) * 0.5f, color, closed);
		} else if (shape == "rect") {
			if (fill) {
				canvas_fill_rect(image, rect, color);
			}
			const int outline = stroke_width > 0 ? stroke_width : (fill ? 0 : thickness);
			if (outline > 0) {
				const float half = float(outline) * 0.5f;
				const Vector2 a(rect.position);
				const Vector2 b(rect.position.x + rect.size.x, rect.position.y);
				const Vector2 c(rect.position.x + rect.size.x, rect.position.y + rect.size.y);
				const Vector2 d(rect.position.x, rect.position.y + rect.size.y);
				canvas_draw_line(image, a, b, half, fill ? stroke_color : color);
				canvas_draw_line(image, b, c, half, fill ? stroke_color : color);
				canvas_draw_line(image, c, d, half, fill ? stroke_color : color);
				canvas_draw_line(image, d, a, half, fill ? stroke_color : color);
			}
		} else if (shape == "ellipse") {
			if (fill) {
				canvas_fill_ellipse(image, rect, color);
			}
			const int outline = stroke_width > 0 ? stroke_width : (fill ? 0 : thickness);
			if (outline > 0) {
				canvas_draw_ellipse(image, rect, float(outline) * 0.5f, fill ? stroke_color : color);
			}
		} else if (shape == "polygon") {
			if (fill) {
				canvas_fill_polygon(image, points, color);
			}
			const int outline = stroke_width > 0 ? stroke_width : (fill ? 0 : thickness);
			if (outline > 0) {
				canvas_draw_polyline(image, points, float(outline) * 0.5f, fill ? stroke_color : color, true);
			}
		}
		store.bump_revision(target.handle);
		data["undo_recorded"] = true;
		data["undo_depth"] = canvas_history_array(image, "agent_canvas_undo").size();
		data["revision"] = int64_t(store.revision_of(target.handle));
		canvas_attach_preview(args, image, data);
		return ToolResult::success(data);
	}

	if (action == "set_pixels") {
		Array pixels;
		if (!read_pixels_arg(args, pixels, failure)) {
			return failure;
		}
		for (int i = 0; i < pixels.size(); i++) {
			int x = 0;
			int y = 0;
			Color color;
			if (!parse_pixel_edit(pixels[i], x, y, color, i, failure)) {
				return failure;
			}
			if (x < 0 || y < 0 || x >= image->get_width() || y >= image->get_height()) {
				Dictionary data;
				data["index"] = i;
				data["x"] = x;
				data["y"] = y;
				data["image_width"] = image->get_width();
				data["image_height"] = image->get_height();
				return asset_failure("invalid_params", "pixel coordinate is outside the image", data);
			}
		}
		if (!p_ctx.dry_run) {
			for (int i = 0; i < pixels.size(); i++) {
				int x = 0;
				int y = 0;
				Color color;
				parse_pixel_edit(pixels[i], x, y, color, i, failure);
				image->set_pixel(x, y, color);
			}
			store.bump_revision(target.handle);
		}
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["count"] = pixels.size();
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["revision"] = int64_t(store.revision_of(target.handle));
		data["undo_recorded"] = false;
		return ToolResult::success(data);
	}

	if (action == "fill" || action == "fill_rect") {
		Color color;
		String reason;
		if (!args.has("color") || !parse_color(args["color"], color, reason)) {
			Dictionary data;
			data["param"] = "color";
			data["reason"] = reason;
			return asset_failure("invalid_params", "fill needs a valid color", data);
		}
		Rect2i region(0, 0, image->get_width(), image->get_height());
		if (action == "fill_rect") {
			if (!args.has("rect") || !parse_rect(args["rect"], region, reason)) {
				Dictionary data;
				data["param"] = "rect";
				data["reason"] = reason;
				return asset_failure("invalid_params", "fill_rect needs a valid rect", data);
			}
			if (region.position.x < 0 || region.position.y < 0 ||
					region.position.x + region.size.x > image->get_width() ||
					region.position.y + region.size.y > image->get_height()) {
				Dictionary data;
				data["param"] = "rect";
				data["image_width"] = image->get_width();
				data["image_height"] = image->get_height();
				return asset_failure("invalid_params", "fill rect is outside the image", data);
			}
		}
		if (!p_ctx.dry_run) {
			if (action == "fill") {
				image->fill(color);
			} else {
				image->fill_rect(region, color);
			}
			store.bump_revision(target.handle);
		}
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		Dictionary rect_data;
		rect_data["x"] = region.position.x;
		rect_data["y"] = region.position.y;
		rect_data["width"] = region.size.x;
		rect_data["height"] = region.size.y;
		data["rect"] = rect_data;
		data["color"] = color_json(color);
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["revision"] = int64_t(store.revision_of(target.handle));
		data["undo_recorded"] = false;
		return ToolResult::success(data);
	}

	if (action == "resize") {
		int width = 0;
		int height = 0;
		if (!require_int_arg(args, "width", width, failure) || !require_int_arg(args, "height", height, failure)) {
			return failure;
		}
		if (!validate_image_dimensions(width, height, failure)) {
			return failure;
		}
		Image::Interpolation interpolation = Image::INTERPOLATE_BILINEAR;
		if (args.has("interpolation")) {
			String sampling;
			if (!read_string_arg(args, "interpolation", sampling, failure)) {
				return failure;
			}
			if (!parse_interpolation(sampling, interpolation)) {
				Dictionary data;
				data["param"] = "interpolation";
				data["got"] = sampling;
				return asset_failure("invalid_params", "interpolation is not supported", data);
			}
		}
		if (!p_ctx.dry_run) {
			image->resize(width, height, interpolation);
			store.bump_revision(target.handle);
		}
		Dictionary data = image_metadata(image);
		data["action"] = action;
		data["handle"] = target.handle;
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["revision"] = int64_t(store.revision_of(target.handle));
		data["undo_recorded"] = false;
		return ToolResult::success(data);
	}

	if (action == "flip") {
		String axis;
		if (!require_string_arg(args, "axis", axis, failure)) {
			Dictionary data;
			data["param"] = "axis";
			data["expected"] = "x|y|xy";
			return asset_failure("invalid_params", "flip needs an axis", data);
		}
		axis = axis.to_lower();
		if (axis != "x" && axis != "y" && axis != "xy") {
			Dictionary data;
			data["param"] = "axis";
			data["got"] = axis;
			return asset_failure("invalid_params", "flip axis must be x, y or xy", data);
		}
		if (!p_ctx.dry_run) {
			if (axis == "x" || axis == "xy") {
				image->flip_x();
			}
			if (axis == "y" || axis == "xy") {
				image->flip_y();
			}
			store.bump_revision(target.handle);
		}
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["axis"] = axis;
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["revision"] = int64_t(store.revision_of(target.handle));
		data["undo_recorded"] = false;
		return ToolResult::success(data);
	}

	if (action == "convert") {
		String format_text;
		if (!require_string_arg(args, "format", format_text, failure)) {
			Dictionary data;
			data["param"] = "format";
			data["expected"] = "image format";
			return asset_failure("invalid_params", "convert needs a format", data);
		}
		Image::Format format = Image::FORMAT_RGBA8;
		if (!parse_image_format(format_text, format)) {
			Dictionary data;
			data["param"] = "format";
			data["got"] = format_text;
			return asset_failure("invalid_params", "image format is not supported", data);
		}
		if (!p_ctx.dry_run) {
			image->convert(format);
			store.bump_revision(target.handle);
		}
		Dictionary data = image_metadata(image);
		data["action"] = action;
		data["handle"] = target.handle;
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["revision"] = int64_t(store.revision_of(target.handle));
		data["undo_recorded"] = false;
		return ToolResult::success(data);
	}

	if (action == "mipmaps") {
		if (!p_ctx.dry_run) {
			const Error error = image->generate_mipmaps();
			if (error != OK) {
				Dictionary data;
				data["error"] = int(error);
				return asset_failure("invalid_params", "mipmaps could not be generated", data);
			}
			store.bump_revision(target.handle);
		}
		Dictionary data = image_metadata(image);
		data["action"] = action;
		data["handle"] = target.handle;
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["revision"] = int64_t(store.revision_of(target.handle));
		data["undo_recorded"] = false;
		return ToolResult::success(data);
	}

	if (action == "texture") {
		Dictionary data;
		data["action"] = action;
		data["source_handle"] = target.handle;
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		if (p_ctx.dry_run) {
			data["would_create"] = true;
			return ToolResult::success(data);
		}
		Ref<ImageTexture> texture = ImageTexture::create_from_image(image);
		if (texture.is_null()) {
			return asset_failure("precondition_failed", "ImageTexture could not be created", data);
		}
		const int handle = lease_resource(p_ctx, texture, String(), failure);
		if (handle == 0) {
			return failure;
		}
		data["handle"] = handle;
		data["type"] = texture->get_class();
		data["revision"] = int64_t(store.revision_of(handle));
		data["undo_recorded"] = false;
		return ToolResult::success(data);
	}

	if (action == "save") {
		String path;
		if (!require_string_arg(args, "path", path, failure) || path.is_empty()) {
			Dictionary data;
			data["param"] = "path";
			data["expected"] = "res:// .png/.jpg/.jpeg/.webp path";
			return asset_failure("invalid_params", "save needs a path", data);
		}
		Vector<String> extensions;
		extensions.push_back("png");
		extensions.push_back("jpg");
		extensions.push_back("jpeg");
		extensions.push_back("webp");
		String logical;
		String absolute;
		if (!check_save_path(p_ctx, path, extensions, logical, absolute, failure)) {
			return failure;
		}
		const bool overwrite = args.has("overwrite") && bool(args["overwrite"]);
		if (!check_overwrite(logical, absolute, overwrite, target.path, failure)) {
			return failure;
		}
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = logical;
		data["exists"] = FileAccess::exists(absolute);
		data["overwrite"] = overwrite;
		data["applied"] = false;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_save"] = true;
			return ToolResult::success(data);
		}
		if (!p_ctx.confirmed) {
			data["confirm_request"] = vformat("write image file %s", logical);
			return asset_failure("confirmation_required", "saving an image file needs confirmation", data);
		}
		Error save_error = OK;
		const String extension = logical.get_extension().to_lower();
		if (extension == "png") {
			save_error = image->save_png(absolute);
		} else if (extension == "jpg" || extension == "jpeg") {
			save_error = image->save_jpg(absolute, 0.85f);
		} else if (extension == "webp") {
			save_error = image->save_webp(absolute, false, 0.85f);
		}
		if (save_error != OK) {
			Dictionary fail_data;
			fail_data["path"] = logical;
			fail_data["error"] = int(save_error);
			return asset_failure("write_failed", "image could not be saved", fail_data);
		}
		data["saved"] = true;
		data["applied"] = true;
		data["bytes"] = FileAccess::get_file_as_bytes(absolute).size();
		return ToolResult::success(data);
	}

	Dictionary data;
	data["action"] = action;
	return asset_failure("invalid_params", "unknown image.mutate action", data);
}

ToolResult tool_mesh_mutate(ToolContext &p_ctx) {
	const Dictionary &args = p_ctx.args;
	if (!args.has("action") || args["action"].get_type() != Variant::STRING) {
		Dictionary data;
		data["param"] = "action";
		data["expected"] = "create|load|get|add_surface|clear|trimesh_shape|save";
		return asset_failure("invalid_params", "mesh.mutate needs an action", data);
	}
	const String action = String(args["action"]).strip_edges().to_lower();
	ResourceStore &store = p_ctx.host->get_resource_store();

	if (action == "create") {
		Ref<ArrayMesh> mesh = Ref<ArrayMesh>(memnew(ArrayMesh));
		Dictionary data;
		data["action"] = action;
		data["type"] = "ArrayMesh";
		data["surface_count"] = 0;
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_create"] = true;
			return ToolResult::success(data);
		}
		ToolResult failure;
		const int handle = lease_resource(p_ctx, mesh, String(), failure);
		if (handle == 0) {
			return failure;
		}
		data["handle"] = handle;
		data["revision"] = int64_t(store.revision_of(handle));
		return ToolResult::success(data);
	}

	if (action == "load") {
		if (!args.has("path") || args["path"].get_type() != Variant::STRING || String(args["path"]).strip_edges().is_empty()) {
			Dictionary data;
			data["param"] = "path";
			data["expected"] = "res:// .res/.tres ArrayMesh";
			return asset_failure("invalid_params", "load needs a mesh path", data);
		}
		const String path = String(args["path"]).strip_edges();
		PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
		if (!resolved.ok) {
			Dictionary data;
			data["path"] = path;
			data["reason"] = resolved.error_message;
			return asset_failure(resolved.error_code, "mesh path is not allowed", data);
		}
		if (!ResourceLoader::exists(resolved.logical)) {
			Dictionary data;
			data["path"] = resolved.logical;
			return asset_failure("not_found", "mesh resource does not exist", data);
		}
		Error load_error = OK;
		Ref<Resource> resource = ResourceLoader::load(resolved.logical, String(), ResourceLoader::CACHE_MODE_REUSE, &load_error);
		ArrayMesh *mesh = resource.is_valid() ? Object::cast_to<ArrayMesh>(resource.ptr()) : nullptr;
		if (mesh == nullptr) {
			Dictionary data;
			data["path"] = resolved.logical;
			data["expected"] = "ArrayMesh";
			data["got"] = resource.is_valid() ? resource->get_class() : "null";
			return asset_failure("invalid_params", "resource is not an ArrayMesh", data);
		}
		Dictionary data;
		data["action"] = action;
		data["path"] = resolved.logical;
		data["type"] = "ArrayMesh";
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_load"] = true;
			data["surface_count"] = mesh->get_surface_count();
			return ToolResult::success(data);
		}
		ToolResult failure;
		const int handle = lease_resource(p_ctx, resource, resolved.logical, failure);
		if (handle == 0) {
			return failure;
		}
		data["handle"] = handle;
		data["surface_count"] = mesh->get_surface_count();
		data["revision"] = int64_t(store.revision_of(handle));
		return ToolResult::success(data);
	}

	AssetTarget target;
	ToolResult failure;
	if (action == "save") {
		if (!require_mesh_target_handle(args, failure) ||
				!resolve_handle(p_ctx, int(int64_t(args["handle"])), "ArrayMesh", target, failure)) {
			return failure;
		}
	} else if (!resolve_mesh_target(p_ctx, args, target, failure)) {
		return failure;
	}
	Ref<ArrayMesh> mesh = Ref<ArrayMesh>(Object::cast_to<ArrayMesh>(target.resource));
	if (mesh.is_null()) {
		Dictionary data;
		data["handle"] = target.handle;
		data["expected"] = "ArrayMesh";
		data["got"] = target.resource != nullptr ? target.resource->get_class() : "null";
		return asset_failure("invalid_params", "target is not an ArrayMesh", data);
	}

	if (action == "get") {
		Dictionary data = mesh_metadata(p_ctx, mesh, args.has("include_arrays") && bool(args["include_arrays"]));
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "add_surface") {
		String primitive_text;
		if (!args.has("primitive")) {
			primitive_text = "triangles";
		} else if (!read_string_arg(args, "primitive", primitive_text, failure)) {
			return failure;
		}
		Mesh::PrimitiveType primitive = Mesh::PRIMITIVE_TRIANGLES;
		if (!parse_primitive(primitive_text, primitive)) {
			Dictionary data;
			data["param"] = "primitive";
			data["got"] = primitive_text;
			return asset_failure("invalid_params", "primitive is not supported", data);
		}
		if (!args.has("arrays") || args["arrays"].get_type() != Variant::DICTIONARY) {
			Dictionary data;
			data["param"] = "arrays";
			data["expected"] = "object with vertices/normals/uvs/indices...";
			return asset_failure("invalid_params", "add_surface needs arrays", data);
		}
		Array arrays;
		Dictionary summary;
		if (!build_mesh_arrays(args["arrays"], arrays, summary, failure)) {
			return failure;
		}
		const int flags = args.has("flags") ? int(double(args["flags"])) : 0;
		String surface_name;
		if (args.has("surface_name") && args["surface_name"].get_type() == Variant::STRING) {
			surface_name = String(args["surface_name"]).strip_edges();
		}
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["primitive"] = primitive_name(primitive);
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["arrays"] = summary;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_add_surface"] = true;
			data["surface_count_before"] = mesh->get_surface_count();
			return ToolResult::success(data);
		}
		if (mesh->get_surface_count() >= 256) {
			Dictionary fail_data;
			fail_data["limit"] = 256;
			return asset_failure("too_large", "too many mesh surfaces", fail_data);
		}
		mesh->add_surface_from_arrays(primitive, arrays, TypedArray<Array>(), Dictionary(), BitField<Mesh::ArrayFormat>(flags));
		if (!surface_name.is_empty()) {
			mesh->surface_set_name(mesh->get_surface_count() - 1, surface_name);
		}
		store.bump_revision(target.handle);
		data["surface_count"] = mesh->get_surface_count();
		data["surface"] = mesh->get_surface_count() - 1;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "remove_surface" || action == "set_material") {
		int surface = -1;
		if (!args.has("surface") || !read_int_arg(args, "surface", surface, failure)) {
			Dictionary data;
			data["param"] = "surface";
			data["expected"] = "int";
			return asset_failure("invalid_params", "this action needs a surface index", data);
		}
		if (surface < 0 || surface >= mesh->get_surface_count()) {
			Dictionary data;
			data["surface"] = surface;
			data["surface_count"] = mesh->get_surface_count();
			return asset_failure("invalid_params", "surface index is outside the mesh", data);
		}
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["surface"] = surface;
		data["surface_count_before"] = mesh->get_surface_count();
		data["applied"] = false;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (action == "set_material") {
			const int material_handle = args.has("material_handle") ? int(double(args["material_handle"])) : 0;
			Ref<Material> material;
			if (material_handle > 0) {
				AssetTarget material_target;
				if (!resolve_handle(p_ctx, material_handle, "Material", material_target, failure)) {
					return failure;
				}
				material = Ref<Material>(Object::cast_to<Material>(material_target.resource));
				if (material.is_null()) {
					Dictionary fail_data;
					fail_data["handle"] = material_handle;
					return asset_failure("invalid_params", "material handle is not a Material", fail_data);
				}
			}
			data["material_handle"] = material_handle;
			data["material_path"] = material.is_valid() ? material->get_path() : String();
			if (p_ctx.dry_run) {
				data["would_set_material"] = true;
				return ToolResult::success(data);
			}
			mesh->surface_set_material(surface, material);
			store.bump_revision(target.handle);
			data["applied"] = true;
			data["revision"] = int64_t(store.revision_of(target.handle));
			return ToolResult::success(data);
		}
		if (p_ctx.dry_run) {
			data["would_remove_surface"] = true;
			return ToolResult::success(data);
		}
		if (!p_ctx.confirmed) {
			data["confirm_request"] = vformat("remove surface %d from the mesh", surface);
			return asset_failure("confirmation_required", "removing a mesh surface needs confirmation", data);
		}
		mesh->surface_remove(surface);
		store.bump_revision(target.handle);
		data["applied"] = true;
		data["surface_count"] = mesh->get_surface_count();
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "clear") {
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["surface_count_before"] = mesh->get_surface_count();
		data["applied"] = false;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_clear"] = true;
			return ToolResult::success(data);
		}
		if (!p_ctx.confirmed) {
			data["confirm_request"] = "clear all surfaces of the mesh";
			return asset_failure("confirmation_required", "clearing a mesh needs confirmation", data);
		}
		mesh->clear_surfaces();
		store.bump_revision(target.handle);
		data["applied"] = true;
		data["surface_count"] = 0;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "trimesh_shape") {
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_create"] = true;
			return ToolResult::success(data);
		}
		Ref<ConcavePolygonShape3D> shape = mesh->create_trimesh_shape();
		if (shape.is_null()) {
			return asset_failure("precondition_failed", "trimesh shape could not be created", data);
		}
		const int handle = lease_resource(p_ctx, shape, String(), failure);
		if (handle == 0) {
			return failure;
		}
		data["handle"] = handle;
		data["type"] = shape->get_class();
		data["revision"] = int64_t(store.revision_of(handle));
		return ToolResult::success(data);
	}

	if (action == "save") {
		String path;
		if (!require_string_arg(args, "path", path, failure) || path.is_empty()) {
			Dictionary data;
			data["param"] = "path";
			data["expected"] = "res:// .res/.tres path";
			return asset_failure("invalid_params", "save needs a path", data);
		}
		Vector<String> extensions;
		extensions.push_back("res");
		extensions.push_back("tres");
		String logical;
		String absolute;
		if (!check_save_path(p_ctx, path, extensions, logical, absolute, failure)) {
			return failure;
		}
		const bool overwrite = args.has("overwrite") && bool(args["overwrite"]);
		if (!check_overwrite(logical, absolute, overwrite, target.path, failure)) {
			return failure;
		}
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = logical;
		data["exists"] = FileAccess::exists(absolute);
		data["overwrite"] = overwrite;
		data["applied"] = false;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_save"] = true;
			return ToolResult::success(data);
		}
		if (!p_ctx.confirmed) {
			data["confirm_request"] = vformat("write mesh file %s", logical);
			return asset_failure("confirmation_required", "saving a mesh file needs confirmation", data);
		}
		const Error save_error = ResourceSaver::save(mesh, logical, ResourceSaver::FLAG_CHANGE_PATH);
		if (save_error != OK) {
			Dictionary fail_data;
			fail_data["path"] = logical;
			fail_data["error"] = int(save_error);
			return asset_failure("write_failed", "mesh could not be saved", fail_data);
		}
		store.assign_path(target.handle, logical);
		store.bump_revision(target.handle);
		data["saved"] = true;
		data["applied"] = true;
		data["bytes"] = FileAccess::get_file_as_bytes(absolute).size();
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	Dictionary data;
	data["action"] = action;
	return asset_failure("invalid_params", "unknown mesh.mutate action", data);
}

ToolResult tool_multimesh_mutate(ToolContext &p_ctx) {
	const Dictionary &args = p_ctx.args;
	if (!args.has("action") || args["action"].get_type() != Variant::STRING) {
		Dictionary data;
		data["param"] = "action";
		data["expected"] = "create|load|get|set|instances_set|clear|save";
		return asset_failure("invalid_params", "multimesh.mutate needs an action", data);
	}
	const String action = String(args["action"]).strip_edges().to_lower();
	ResourceStore &store = p_ctx.host->get_resource_store();

	if (action == "create") {
		Ref<MultiMesh> multimesh = Ref<MultiMesh>(memnew(MultiMesh));
		String transform_format = "3d";
		if (args.has("transform_format")) {
			if (args["transform_format"].get_type() != Variant::STRING) {
				return asset_failure("invalid_params", "transform_format must be 2d or 3d");
			}
			transform_format = String(args["transform_format"]).strip_edges().to_lower();
		}
		if (transform_format != "2d" && transform_format != "3d") {
			Dictionary data;
			data["param"] = "transform_format";
			data["allowed"] = Array{ "2d", "3d" };
			data["got"] = transform_format;
			return asset_failure("invalid_params", "transform_format must be 2d or 3d", data);
		}
		int instance_count = 0;
		if (args.has("instance_count")) {
			ToolResult failure;
			if (!read_int_arg(args, "instance_count", instance_count, failure)) {
				return failure;
			}
		}
		if (instance_count < 0 || instance_count > 65536) {
			Dictionary data;
			data["param"] = "instance_count";
			data["range"] = Array{ 0, 65536 };
			return asset_failure("invalid_params", "instance_count is out of range", data);
		}
		const bool use_colors = args.has("use_colors") && bool(args["use_colors"]);
		const bool use_custom_data = args.has("use_custom_data") && bool(args["use_custom_data"]);
		Ref<Mesh> mesh;
		ToolResult failure;
		if (!resolve_multimesh_mesh(p_ctx, args, mesh, false, failure)) {
			return failure;
		}
		Dictionary data = multimesh_metadata(multimesh, false, 0);
		data["action"] = action;
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_create"] = true;
			data["transform_format"] = transform_format;
			data["instance_count"] = instance_count;
			data["use_colors"] = use_colors;
			data["use_custom_data"] = use_custom_data;
			if (mesh.is_valid()) {
				data["has_mesh"] = true;
				data["mesh_class"] = mesh->get_class();
				data["mesh_path"] = mesh->get_path();
			}
			return ToolResult::success(data);
		}
		multimesh->set_transform_format(transform_format == "2d" ? MultiMesh::TRANSFORM_2D : MultiMesh::TRANSFORM_3D);
		multimesh->set_use_colors(use_colors);
		multimesh->set_use_custom_data(use_custom_data);
		if (mesh.is_valid()) {
			multimesh->set_mesh(mesh);
		}
		multimesh->set_instance_count(instance_count);
		const int handle = lease_resource(p_ctx, multimesh, String(), failure);
		if (handle == 0) {
			return failure;
		}
		data = multimesh_metadata(multimesh, false, 0);
		data["action"] = action;
		data["handle"] = handle;
		data["applied"] = true;
		data["dry_run"] = false;
		data["undo_recorded"] = false;
		data["revision"] = int64_t(store.revision_of(handle));
		return ToolResult::success(data);
	}

	if (action == "load") {
		if (!args.has("path") || args["path"].get_type() != Variant::STRING ||
				String(args["path"]).strip_edges().is_empty()) {
			Dictionary data;
			data["param"] = "path";
			data["expected"] = "res:// .res/.tres MultiMesh";
			return asset_failure("invalid_params", "load needs a multimesh path", data);
		}
		const String path = String(args["path"]).strip_edges();
		PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
		if (!resolved.ok) {
			Dictionary data;
			data["path"] = path;
			data["reason"] = resolved.error_message;
			return asset_failure(resolved.error_code, "multimesh path is not allowed", data);
		}
		if (!ResourceLoader::exists(resolved.logical)) {
			Dictionary data;
			data["path"] = resolved.logical;
			return asset_failure("not_found", "multimesh resource does not exist", data);
		}
		Error load_error = OK;
		Ref<Resource> resource = ResourceLoader::load(resolved.logical, String(), ResourceLoader::CACHE_MODE_REUSE, &load_error);
		MultiMesh *loaded = resource.is_valid() ? Object::cast_to<MultiMesh>(resource.ptr()) : nullptr;
		if (loaded == nullptr) {
			Dictionary data;
			data["path"] = resolved.logical;
			data["expected"] = "MultiMesh";
			data["got"] = resource.is_valid() ? resource->get_class() : "null";
			return asset_failure("invalid_params", "resource is not a MultiMesh", data);
		}
		Ref<MultiMesh> multimesh = Ref<MultiMesh>(loaded);
		Dictionary data = multimesh_metadata(multimesh, false, 0);
		data["action"] = action;
		data["path"] = resolved.logical;
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_load"] = true;
			return ToolResult::success(data);
		}
		ToolResult failure;
		const int handle = lease_resource(p_ctx, multimesh, resolved.logical, failure);
		if (handle == 0) {
			return failure;
		}
		data["handle"] = handle;
		data["revision"] = int64_t(store.revision_of(handle));
		return ToolResult::success(data);
	}

	AssetTarget target;
	ToolResult failure;
	if (action == "save") {
		if (!args.has("handle") || args["handle"].get_type() != Variant::INT) {
			Dictionary data;
			data["param"] = "handle";
			data["expected"] = "MultiMesh handle";
			return asset_failure("invalid_params", "save needs a multimesh handle", data);
		}
		if (!resolve_handle(p_ctx, int(int64_t(args["handle"])), "MultiMesh", target, failure)) {
			return failure;
		}
	} else if (!resolve_multimesh_target(p_ctx, args, target, failure)) {
		return failure;
	}
	Ref<MultiMesh> multimesh = Ref<MultiMesh>(Object::cast_to<MultiMesh>(target.resource));
	if (multimesh.is_null()) {
		Dictionary data;
		data["handle"] = target.handle;
		data["expected"] = "MultiMesh";
		data["got"] = target.resource != nullptr ? target.resource->get_class() : "null";
		return asset_failure("invalid_params", "target is not a MultiMesh", data);
	}

	if (action == "get") {
		bool include_instances = args.has("include_instances") && bool(args["include_instances"]);
		int instance_limit = 16;
		if (args.has("instance_limit")) {
			if (!read_int_arg(args, "instance_limit", instance_limit, failure)) {
				return failure;
			}
		}
		if (instance_limit < 0 || instance_limit > 256) {
			Dictionary data;
			data["param"] = "instance_limit";
			data["range"] = Array{ 0, 256 };
			return asset_failure("invalid_params", "instance_limit is out of range", data);
		}
		Dictionary data = multimesh_metadata(multimesh, include_instances, instance_limit);
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "set") {
		bool has_change = false;
		bool use_colors = false;
		bool use_custom_data = false;
		bool has_colors = false;
		bool has_custom_data = false;
		int instance_count = -1;
		int visible_instance_count = -2;
		String transform_format;
		Ref<Mesh> mesh;
		if (args.has("transform_format")) {
			if (args["transform_format"].get_type() != Variant::STRING) {
				return asset_failure("invalid_params", "transform_format must be 2d or 3d");
			}
			transform_format = String(args["transform_format"]).strip_edges().to_lower();
			if (transform_format != "2d" && transform_format != "3d") {
				Dictionary data;
				data["param"] = "transform_format";
				data["allowed"] = Array{ "2d", "3d" };
				data["got"] = transform_format;
				return asset_failure("invalid_params", "transform_format must be 2d or 3d", data);
			}
			has_change = true;
		}
		if (args.has("use_colors")) {
			use_colors = bool(args["use_colors"]);
			has_colors = true;
			has_change = true;
		}
		if (args.has("use_custom_data")) {
			use_custom_data = bool(args["use_custom_data"]);
			has_custom_data = true;
			has_change = true;
		}
		if (args.has("instance_count")) {
			if (!read_int_arg(args, "instance_count", instance_count, failure)) {
				return failure;
			}
			if (instance_count < 0 || instance_count > 65536) {
				Dictionary data;
				data["param"] = "instance_count";
				data["range"] = Array{ 0, 65536 };
				return asset_failure("invalid_params", "instance_count is out of range", data);
			}
			has_change = true;
		}
		if (args.has("visible_instance_count")) {
			if (!read_int_arg(args, "visible_instance_count", visible_instance_count, failure)) {
				return failure;
			}
			has_change = true;
		}
		if (args.has("mesh_handle") || args.has("mesh_path")) {
			if (!resolve_multimesh_mesh(p_ctx, args, mesh, true, failure)) {
				return failure;
			}
			has_change = true;
		}
		if (!has_change) {
			return asset_failure("invalid_params", "set needs at least one field to change");
		}
		const int target_count = instance_count >= 0 ? instance_count : multimesh->get_instance_count();
		if (visible_instance_count != -2 && (visible_instance_count < -1 || visible_instance_count > target_count)) {
			Dictionary data;
			data["visible_instance_count"] = visible_instance_count;
			data["instance_count"] = target_count;
			return asset_failure("invalid_params", "visible_instance_count is out of range", data);
		}
		const MultiMesh::TransformFormat requested_format = transform_format == "2d" ? MultiMesh::TRANSFORM_2D : MultiMesh::TRANSFORM_3D;
		const bool format_changed = !transform_format.is_empty() && multimesh->get_transform_format() != requested_format;
		const bool colors_changed = has_colors && multimesh->is_using_colors() != use_colors;
		const bool custom_changed = has_custom_data && multimesh->is_using_custom_data() != use_custom_data;
		if ((format_changed || colors_changed || custom_changed) && target_count > 0) {
			Dictionary data;
			data["instance_count"] = multimesh->get_instance_count();
			data["fix"] = "set instance_count=0 first; Godot only allows changing transform_format/use_colors/use_custom_data on an empty MultiMesh";
			return asset_failure("precondition_failed", "format and color flags need an empty MultiMesh", data);
		}
		if (visible_instance_count == -2 && instance_count >= 0 && instance_count < multimesh->get_instance_count()) {
			visible_instance_count = -1;
		}
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["before"] = multimesh_metadata(multimesh, false, 0);
		data["applied"] = false;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_set"] = true;
			data["instance_count"] = target_count;
			data["visible_instance_count"] = visible_instance_count == -2 ? multimesh->get_visible_instance_count() : visible_instance_count;
			return ToolResult::success(data);
		}
		if (instance_count == 0) {
			multimesh->set_instance_count(0);
		}
		if (mesh.is_valid()) {
			multimesh->set_mesh(mesh);
		}
		if (has_colors) {
			multimesh->set_use_colors(use_colors);
		}
		if (has_custom_data) {
			multimesh->set_use_custom_data(use_custom_data);
		}
		if (!transform_format.is_empty()) {
			multimesh->set_transform_format(transform_format == "2d" ? MultiMesh::TRANSFORM_2D : MultiMesh::TRANSFORM_3D);
		}
		if (instance_count > 0) {
			multimesh->set_instance_count(instance_count);
		}
		if (visible_instance_count != -2) {
			multimesh->set_visible_instance_count(visible_instance_count);
		}
		store.bump_revision(target.handle);
		data["after"] = multimesh_metadata(multimesh, false, 0);
		data["applied"] = true;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "instances_set") {
		if (!args.has("instances") || args["instances"].get_type() != Variant::ARRAY) {
			Dictionary data;
			data["param"] = "instances";
			data["expected"] = "array of {index, transform?, color?, custom_data?}";
			return asset_failure("invalid_params", "instances_set needs an instances array", data);
		}
		const Array instances = args["instances"];
		if (instances.is_empty() || instances.size() > 4096) {
			Dictionary data;
			data["count"] = instances.size();
			data["range"] = Array{ 1, 4096 };
			return asset_failure("invalid_params", "instances array is empty or too large", data);
		}
		struct Edit {
			int index = 0;
			bool has_transform = false;
			Transform3D transform_3d;
			Transform2D transform_2d;
			bool has_color = false;
			Color color;
			bool has_custom_data = false;
			Color custom_data;
		};
		Vector<Edit> edits;
		const bool format_3d = multimesh->get_transform_format() == MultiMesh::TRANSFORM_3D;
		for (int i = 0; i < instances.size(); i++) {
			if (instances[i].get_type() != Variant::DICTIONARY) {
				Dictionary data;
				data["index"] = i;
				data["expected"] = "object";
				return asset_failure("invalid_params", "each instance edit must be an object", data);
			}
			const Dictionary edit_args = instances[i];
			Edit edit;
			if (!edit_args.has("index")) {
				Dictionary data;
				data["index"] = i;
				data["param"] = "index";
				return asset_failure("invalid_params", "each instance edit needs an index", data);
			}
			if (!read_int_arg(edit_args, "index", edit.index, failure)) {
				return failure;
			}
			if (edit.index < 0 || edit.index >= multimesh->get_instance_count()) {
				Dictionary data;
				data["index"] = edit.index;
				data["instance_count"] = multimesh->get_instance_count();
				return asset_failure("invalid_params", "instance index is outside the multimesh", data);
			}
			if (edit_args.has("transform")) {
				String reason;
				if (format_3d) {
					if (!parse_transform3d(edit_args["transform"], edit.transform_3d, reason)) {
						Dictionary data;
						data["index"] = edit.index;
						data["reason"] = reason;
						return asset_failure("invalid_params", "instance transform is invalid", data);
					}
				} else if (!parse_transform2d(edit_args["transform"], edit.transform_2d, reason)) {
					Dictionary data;
					data["index"] = edit.index;
					data["reason"] = reason;
					return asset_failure("invalid_params", "instance transform is invalid", data);
				}
				edit.has_transform = true;
			}
			if (edit_args.has("color")) {
				if (!multimesh->is_using_colors()) {
					return asset_failure("precondition_failed", "color needs use_colors=true on the MultiMesh");
				}
				String reason;
				if (!parse_color(edit_args["color"], edit.color, reason)) {
					Dictionary data;
					data["index"] = edit.index;
					data["reason"] = reason;
					return asset_failure("invalid_params", "instance color is invalid", data);
				}
				edit.has_color = true;
			}
			if (edit_args.has("custom_data")) {
				if (!multimesh->is_using_custom_data()) {
					return asset_failure("precondition_failed", "custom_data needs use_custom_data=true on the MultiMesh");
				}
				String reason;
				if (!parse_color(edit_args["custom_data"], edit.custom_data, reason)) {
					Dictionary data;
					data["index"] = edit.index;
					data["reason"] = reason;
					return asset_failure("invalid_params", "instance custom_data is invalid", data);
				}
				edit.has_custom_data = true;
			}
			if (!edit.has_transform && !edit.has_color && !edit.has_custom_data) {
				Dictionary data;
				data["index"] = edit.index;
				return asset_failure("invalid_params", "instance edit needs transform, color or custom_data", data);
			}
			edits.push_back(edit);
		}
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["count"] = edits.size();
		Array indices;
		for (const Edit &edit : edits) {
			indices.push_back(edit.index);
		}
		data["indices"] = indices;
		data["applied"] = false;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_set"] = true;
			return ToolResult::success(data);
		}
		for (const Edit &edit : edits) {
			if (edit.has_transform) {
				if (format_3d) {
					multimesh->set_instance_transform(edit.index, edit.transform_3d);
				} else {
					multimesh->set_instance_transform_2d(edit.index, edit.transform_2d);
				}
			}
			if (edit.has_color) {
				multimesh->set_instance_color(edit.index, edit.color);
			}
			if (edit.has_custom_data) {
				multimesh->set_instance_custom_data(edit.index, edit.custom_data);
			}
		}
		store.bump_revision(target.handle);
		data["applied"] = true;
		data["revision"] = int64_t(store.revision_of(target.handle));
		Array readback;
		const int readback_count = MIN(multimesh->get_instance_count(), 8);
		for (int i = 0; i < readback_count; i++) {
			readback.push_back(multimesh_instance_json(multimesh, i));
		}
		data["instances"] = readback;
		data["instances_truncated"] = readback_count < multimesh->get_instance_count();
		return ToolResult::success(data);
	}

	if (action == "clear") {
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["instance_count_before"] = multimesh->get_instance_count();
		data["applied"] = false;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_clear"] = true;
			return ToolResult::success(data);
		}
		if (!p_ctx.confirmed) {
			data["confirm_request"] = "clear all instances of the MultiMesh";
			return asset_failure("confirmation_required", "clearing a multimesh needs confirmation", data);
		}
		multimesh->set_visible_instance_count(-1);
		multimesh->set_instance_count(0);
		store.bump_revision(target.handle);
		data["instance_count"] = 0;
		data["applied"] = true;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "save") {
		if (!args.has("handle") || args["handle"].get_type() != Variant::INT) {
			Dictionary data;
			data["param"] = "handle";
			data["expected"] = "MultiMesh handle";
			return asset_failure("invalid_params", "save needs a multimesh handle", data);
		}
		String path;
		if (!require_string_arg(args, "path", path, failure) || path.is_empty()) {
			Dictionary data;
			data["param"] = "path";
			data["expected"] = "res:// .res/.tres path";
			return asset_failure("invalid_params", "save needs a path", data);
		}
		Vector<String> extensions;
		extensions.push_back("res");
		extensions.push_back("tres");
		String logical;
		String absolute;
		if (!check_save_path(p_ctx, path, extensions, logical, absolute, failure)) {
			return failure;
		}
		const bool overwrite = args.has("overwrite") && bool(args["overwrite"]);
		if (!check_overwrite(logical, absolute, overwrite, target.path, failure)) {
			return failure;
		}
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = logical;
		data["exists"] = FileAccess::exists(absolute);
		data["overwrite"] = overwrite;
		data["applied"] = false;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_save"] = true;
			return ToolResult::success(data);
		}
		if (!p_ctx.confirmed) {
			data["confirm_request"] = vformat("write multimesh file %s", logical);
			return asset_failure("confirmation_required", "saving a multimesh file needs confirmation", data);
		}
		const Error save_error = ResourceSaver::save(multimesh, logical, ResourceSaver::FLAG_CHANGE_PATH);
		if (save_error != OK) {
			Dictionary fail_data;
			fail_data["path"] = logical;
			fail_data["error"] = int(save_error);
			return asset_failure("write_failed", "multimesh could not be saved", fail_data);
		}
		store.assign_path(target.handle, logical);
		store.bump_revision(target.handle);
		data["saved"] = true;
		data["applied"] = true;
		data["bytes"] = FileAccess::get_file_as_bytes(absolute).size();
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	Dictionary data;
	data["action"] = action;
	return asset_failure("invalid_params", "unknown multimesh.mutate action", data);
}

namespace {

constexpr int CURVE_MAX_POINTS = 4096;
constexpr int CURVE_MAX_POINT_EDITS = 512;
constexpr int CURVE_MAX_SAMPLES = 512;

struct Curve1DPoint {
	Vector2 position;
	real_t left_tangent = 0.0;
	real_t right_tangent = 0.0;
	Curve::TangentMode left_mode = Curve::TANGENT_FREE;
	Curve::TangentMode right_mode = Curve::TANGENT_FREE;
};

struct Curve2DPoint {
	Vector2 position;
	Vector2 in;
	Vector2 out;
};

struct Curve3DPoint {
	Vector3 position;
	Vector3 in;
	Vector3 out;
	real_t tilt = 0.0;
};

String curve_kind(const Ref<Resource> &p_curve) {
	if (p_curve.is_valid() && Object::cast_to<Curve>(p_curve.ptr()) != nullptr) {
		return "curve";
	}
	if (p_curve.is_valid() && Object::cast_to<Curve2D>(p_curve.ptr()) != nullptr) {
		return "curve2d";
	}
	if (p_curve.is_valid() && Object::cast_to<Curve3D>(p_curve.ptr()) != nullptr) {
		return "curve3d";
	}
	return String();
}

String tangent_mode_name(Curve::TangentMode p_mode) {
	return p_mode == Curve::TANGENT_LINEAR ? "linear" : "free";
}

bool parse_tangent_mode(const Variant &p_value, Curve::TangentMode &r_mode, String &r_reason) {
	if (p_value.get_type() != Variant::STRING) {
		r_reason = "tangent mode must be free or linear";
		return false;
	}
	const String mode = String(p_value).strip_edges().to_lower();
	if (mode == "free") {
		r_mode = Curve::TANGENT_FREE;
		return true;
	}
	if (mode == "linear") {
		r_mode = Curve::TANGENT_LINEAR;
		return true;
	}
	r_reason = "tangent mode must be free or linear";
	return false;
}

bool read_curve_point_1d(const Dictionary &p_point, Curve1DPoint &r_out, String &r_reason) {
	double time = 0;
	double value = 0;
	if (p_point.has("time") && p_point.has("value")) {
		if (!read_number(p_point["time"], time) || !read_number(p_point["value"], value)) {
			r_reason = "time and value must be numbers";
			return false;
		}
	} else if (p_point.has("position")) {
		Vector2 position;
		if (!read_vec2(p_point["position"], position, r_reason)) {
			return false;
		}
		time = position.x;
		value = position.y;
	} else {
		r_reason = "curve point needs time/value or a 2-number position";
		return false;
	}
	r_out.position = Vector2(time, value);
	if (p_point.has("left_tangent")) {
		double tangent = 0;
		if (!read_number(p_point["left_tangent"], tangent)) {
			r_reason = "left_tangent must be a number";
			return false;
		}
		r_out.left_tangent = tangent;
	}
	if (p_point.has("right_tangent")) {
		double tangent = 0;
		if (!read_number(p_point["right_tangent"], tangent)) {
			r_reason = "right_tangent must be a number";
			return false;
		}
		r_out.right_tangent = tangent;
	}
	if (p_point.has("left_mode") && !parse_tangent_mode(p_point["left_mode"], r_out.left_mode, r_reason)) {
		return false;
	}
	if (p_point.has("right_mode") && !parse_tangent_mode(p_point["right_mode"], r_out.right_mode, r_reason)) {
		return false;
	}
	return true;
}

bool read_curve_point_2d(const Dictionary &p_point, Curve2DPoint &r_out, String &r_reason) {
	if (!p_point.has("position") || !read_vec2(p_point["position"], r_out.position, r_reason)) {
		if (r_reason.is_empty()) {
			r_reason = "curve2d point needs a 2-number position";
		}
		return false;
	}
	if (p_point.has("in") && !read_vec2(p_point["in"], r_out.in, r_reason)) {
		return false;
	}
	if (p_point.has("out") && !read_vec2(p_point["out"], r_out.out, r_reason)) {
		return false;
	}
	return true;
}

bool read_curve_point_3d(const Dictionary &p_point, Curve3DPoint &r_out, String &r_reason) {
	if (!p_point.has("position") || !read_vec3(p_point["position"], r_out.position, r_reason)) {
		if (r_reason.is_empty()) {
			r_reason = "curve3d point needs a 3-number position";
		}
		return false;
	}
	if (p_point.has("in") && !read_vec3(p_point["in"], r_out.in, r_reason)) {
		return false;
	}
	if (p_point.has("out") && !read_vec3(p_point["out"], r_out.out, r_reason)) {
		return false;
	}
	if (p_point.has("tilt")) {
		double tilt = 0;
		if (!read_number(p_point["tilt"], tilt)) {
			r_reason = "tilt must be a number";
			return false;
		}
		r_out.tilt = tilt;
	}
	return true;
}

Dictionary curve_point_json(const Ref<Resource> &p_curve, int p_index) {
	Dictionary out;
	out["index"] = p_index;
	if (Curve *curve = Object::cast_to<Curve>(p_curve.ptr())) {
		const Curve::Point point = curve->get_point(p_index);
		out["time"] = point.position.x;
		out["value"] = point.position.y;
		out["left_tangent"] = point.left_tangent;
		out["right_tangent"] = point.right_tangent;
		out["left_mode"] = tangent_mode_name(point.left_mode);
		out["right_mode"] = tangent_mode_name(point.right_mode);
	} else if (Curve2D *curve = Object::cast_to<Curve2D>(p_curve.ptr())) {
		out["position"] = vec2_json(curve->get_point_position(p_index));
		out["in"] = vec2_json(curve->get_point_in(p_index));
		out["out"] = vec2_json(curve->get_point_out(p_index));
	} else if (Curve3D *curve = Object::cast_to<Curve3D>(p_curve.ptr())) {
		out["position"] = vec3_json(curve->get_point_position(p_index));
		out["in"] = vec3_json(curve->get_point_in(p_index));
		out["out"] = vec3_json(curve->get_point_out(p_index));
		out["tilt"] = curve->get_point_tilt(p_index);
	}
	return out;
}

Dictionary curve_metadata(const Ref<Resource> &p_curve, bool p_include_points, int p_point_limit) {
	Dictionary out;
	const String kind = curve_kind(p_curve);
	out["type"] = p_curve.is_valid() ? p_curve->get_class() : "null";
	out["curve_type"] = kind;
	if (Curve *curve = Object::cast_to<Curve>(p_curve.ptr())) {
		out["point_count"] = curve->get_point_count();
		out["bake_resolution"] = curve->get_bake_resolution();
		out["min_value"] = curve->get_min_value();
		out["max_value"] = curve->get_max_value();
		out["min_domain"] = curve->get_min_domain();
		out["max_domain"] = curve->get_max_domain();
	} else if (Curve2D *curve = Object::cast_to<Curve2D>(p_curve.ptr())) {
		out["point_count"] = curve->get_point_count();
		out["bake_interval"] = curve->get_bake_interval();
		out["baked_length"] = curve->get_baked_length();
	} else if (Curve3D *curve = Object::cast_to<Curve3D>(p_curve.ptr())) {
		out["point_count"] = curve->get_point_count();
		out["bake_interval"] = curve->get_bake_interval();
		out["baked_length"] = curve->get_baked_length();
		out["closed"] = curve->is_closed();
		out["up_vector_enabled"] = curve->is_up_vector_enabled();
	}
	if (p_include_points && p_curve.is_valid()) {
		const int count = int(out.get("point_count", 0));
		const int read_count = MIN(count, p_point_limit);
		Array points;
		for (int i = 0; i < read_count; i++) {
			points.push_back(curve_point_json(p_curve, i));
		}
		out["points"] = points;
		out["points_truncated"] = read_count < count;
	}
	return out;
}

bool resolve_curve_target(ToolContext &p_ctx, const Dictionary &p_args, AssetTarget &r_target, ToolResult &r_failure) {
	const bool has_handle = p_args.has("handle") && p_args["handle"].get_type() == Variant::INT;
	const bool has_path = p_args.has("path") && p_args["path"].get_type() == Variant::STRING &&
			!String(p_args["path"]).strip_edges().is_empty();
	if (has_handle == has_path) {
		r_failure = asset_failure("invalid_params", "curve target needs exactly one of handle or path");
		return false;
	}
	if (has_handle) {
		if (!resolve_handle(p_ctx, int(int64_t(p_args["handle"])), String(), r_target, r_failure)) {
			return false;
		}
	} else {
		const String path = String(p_args["path"]).strip_edges();
		PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
		if (!resolved.ok) {
			Dictionary data;
			data["path"] = path;
			data["reason"] = resolved.error_message;
			r_failure = asset_failure(resolved.error_code, "curve path is not allowed", data);
			return false;
		}
		if (!ResourceLoader::exists(resolved.logical)) {
			Dictionary data;
			data["path"] = resolved.logical;
			r_failure = asset_failure("not_found", "curve resource does not exist", data);
			return false;
		}
		Error load_error = OK;
		Ref<Resource> resource = ResourceLoader::load(resolved.logical, String(), ResourceLoader::CACHE_MODE_REUSE, &load_error);
		if (resource.is_null()) {
			Dictionary data;
			data["path"] = resolved.logical;
			data["error"] = int(load_error);
			r_failure = asset_failure("invalid_params", "curve resource could not be loaded", data);
			return false;
		}
		r_target.resource = resource.ptr();
		r_target.handle = 0;
		r_target.path = resolved.logical;
	}
	const String kind = curve_kind(Ref<Resource>(r_target.resource));
	if (kind.is_empty()) {
		Dictionary data;
		data["handle"] = r_target.handle;
		data["path"] = r_target.path;
		data["expected"] = "Curve, Curve2D or Curve3D";
		data["got"] = r_target.resource != nullptr ? r_target.resource->get_class() : "null";
		r_failure = asset_failure("invalid_params", "target is not a curve resource", data);
		return false;
	}
	return true;
}

ToolResult curve_invalid_param(const String &p_param, const String &p_expected, const String &p_got) {
	Dictionary data;
	data["param"] = p_param;
	data["expected"] = p_expected;
	data["got"] = p_got;
	return asset_failure("invalid_params", "curve parameter is invalid", data);
}

} // namespace

ToolResult tool_curve_mutate(ToolContext &p_ctx) {
	const Dictionary &args = p_ctx.args;
	if (!args.has("action") || args["action"].get_type() != Variant::STRING) {
		Dictionary data;
		data["param"] = "action";
		data["expected"] = "create|load|get|set|points_set|point_add|point_set|point_remove|clear|sample|save";
		return asset_failure("invalid_params", "curve.mutate needs an action", data);
	}
	const String action = String(args["action"]).strip_edges().to_lower();
	ResourceStore &store = p_ctx.host->get_resource_store();
	ToolResult failure;

	if (action == "create") {
		String curve_type = "curve3d";
		if (args.has("curve_type")) {
			if (args["curve_type"].get_type() != Variant::STRING) {
				return curve_invalid_param("curve_type", "curve|curve2d|curve3d", Variant::get_type_name(args["curve_type"].get_type()));
			}
			curve_type = String(args["curve_type"]).strip_edges().to_lower();
		}
		if (curve_type != "curve" && curve_type != "curve2d" && curve_type != "curve3d") {
			return curve_invalid_param("curve_type", "curve|curve2d|curve3d", curve_type);
		}
		Ref<Resource> resource;
		if (curve_type == "curve") {
			resource = Ref<Resource>(memnew(Curve));
		} else if (curve_type == "curve2d") {
			resource = Ref<Resource>(memnew(Curve2D));
		} else {
			resource = Ref<Resource>(memnew(Curve3D));
		}
		Dictionary data = curve_metadata(resource, false, 0);
		data["action"] = action;
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_create"] = true;
			return ToolResult::success(data);
		}
		const int handle = lease_resource(p_ctx, resource, String(), failure);
		if (handle == 0) {
			return failure;
		}
		data["handle"] = handle;
		data["revision"] = int64_t(store.revision_of(handle));
		return ToolResult::success(data);
	}

	if (action == "load") {
		String path;
		if (!require_string_arg(args, "path", path, failure) || path.is_empty()) {
			return curve_invalid_param("path", "res:// .res/.tres curve", "missing");
		}
		PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
		if (!resolved.ok) {
			Dictionary data;
			data["path"] = path;
			data["reason"] = resolved.error_message;
			return asset_failure(resolved.error_code, "curve path is not allowed", data);
		}
		if (!ResourceLoader::exists(resolved.logical)) {
			Dictionary data;
			data["path"] = resolved.logical;
			return asset_failure("not_found", "curve resource does not exist", data);
		}
		Error load_error = OK;
		Ref<Resource> resource = ResourceLoader::load(resolved.logical, String(), ResourceLoader::CACHE_MODE_REUSE, &load_error);
		if (resource.is_null() || curve_kind(resource).is_empty()) {
			Dictionary data;
			data["path"] = resolved.logical;
			data["expected"] = "Curve, Curve2D or Curve3D";
			data["got"] = resource.is_valid() ? resource->get_class() : "null";
			return asset_failure("invalid_params", "resource is not a curve", data);
		}
		Dictionary data = curve_metadata(resource, false, 0);
		data["action"] = action;
		data["path"] = resolved.logical;
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_load"] = true;
			return ToolResult::success(data);
		}
		const int handle = lease_resource(p_ctx, resource, resolved.logical, failure);
		if (handle == 0) {
			return failure;
		}
		data["handle"] = handle;
		data["revision"] = int64_t(store.revision_of(handle));
		return ToolResult::success(data);
	}

	AssetTarget target;
	if (action == "save") {
		if (!args.has("handle") || args["handle"].get_type() != Variant::INT) {
			return curve_invalid_param("handle", "curve handle", "missing");
		}
		if (!resolve_handle(p_ctx, int(int64_t(args["handle"])), String(), target, failure)) {
			return failure;
		}
	} else if (!resolve_curve_target(p_ctx, args, target, failure)) {
		return failure;
	}
	Ref<Resource> curve = Ref<Resource>(target.resource);
	const String kind = curve_kind(curve);
	if (kind.is_empty()) {
		return asset_failure("invalid_params", "target is not a curve resource");
	}

	if (action == "get") {
		bool include_points = args.has("include_points") && bool(args["include_points"]);
		int point_limit = 64;
		if (args.has("point_limit")) {
			if (!read_int_arg(args, "point_limit", point_limit, failure)) {
				return failure;
			}
		}
		if (point_limit < 0 || point_limit > 256) {
			return curve_invalid_param("point_limit", "0..256", itos(point_limit));
		}
		Dictionary data = curve_metadata(curve, include_points, point_limit);
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "set") {
		bool has_change = false;
		double bake_interval = 0;
		int bake_resolution = 0;
		double min_value = 0;
		double max_value = 0;
		bool has_min = false;
		bool has_max = false;
		bool closed = false;
		bool up_vector_enabled = false;
		if (args.has("bake_interval")) {
			if (!read_number(args["bake_interval"], bake_interval)) {
				return curve_invalid_param("bake_interval", "number", Variant::get_type_name(args["bake_interval"].get_type()));
			}
			if (bake_interval < 0.001 || bake_interval > 100.0) {
				return curve_invalid_param("bake_interval", "0.001..100", String::num(bake_interval));
			}
			has_change = true;
		}
		if (args.has("bake_resolution")) {
			if (!read_int_arg(args, "bake_resolution", bake_resolution, failure)) {
				return failure;
			}
			if (bake_resolution < 1 || bake_resolution > 1000) {
				return curve_invalid_param("bake_resolution", "1..1000", itos(bake_resolution));
			}
			has_change = true;
		}
		if (args.has("min_value")) {
			if (!read_number(args["min_value"], min_value)) {
				return curve_invalid_param("min_value", "number", Variant::get_type_name(args["min_value"].get_type()));
			}
			has_min = true;
			has_change = true;
		}
		if (args.has("max_value")) {
			if (!read_number(args["max_value"], max_value)) {
				return curve_invalid_param("max_value", "number", Variant::get_type_name(args["max_value"].get_type()));
			}
			has_max = true;
			has_change = true;
		}
		if (args.has("closed")) {
			closed = bool(args["closed"]);
			has_change = true;
		}
		if (args.has("up_vector_enabled")) {
			up_vector_enabled = bool(args["up_vector_enabled"]);
			has_change = true;
		}
		if (!has_change) {
			return asset_failure("invalid_params", "set needs at least one field to change");
		}
		if (kind == "curve" && (args.has("bake_interval") || args.has("closed") || args.has("up_vector_enabled"))) {
			return asset_failure("invalid_params", "bake_interval/closed/up_vector_enabled require a Curve2D or Curve3D");
		}
		if (kind != "curve" && (args.has("bake_resolution") || has_min || has_max)) {
			return asset_failure("invalid_params", "bake_resolution/min_value/max_value require a Curve");
		}
		if (kind != "curve3d" && (args.has("closed") || args.has("up_vector_enabled"))) {
			return asset_failure("invalid_params", "closed/up_vector_enabled require a Curve3D");
		}
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["before"] = curve_metadata(curve, false, 0);
		data["applied"] = false;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_set"] = true;
			return ToolResult::success(data);
		}
		if (Curve *c = Object::cast_to<Curve>(curve.ptr())) {
			if (args.has("bake_resolution")) {
				c->set_bake_resolution(bake_resolution);
			}
			if (has_min) {
				c->set_min_value(min_value);
			}
			if (has_max) {
				c->set_max_value(max_value);
			}
		} else if (Curve2D *c2 = Object::cast_to<Curve2D>(curve.ptr())) {
			if (args.has("bake_interval")) {
				c2->set_bake_interval(bake_interval);
			}
		} else if (Curve3D *c3 = Object::cast_to<Curve3D>(curve.ptr())) {
			if (args.has("bake_interval")) {
				c3->set_bake_interval(bake_interval);
			}
			if (args.has("closed")) {
				c3->set_closed(closed);
			}
			if (args.has("up_vector_enabled")) {
				c3->set_up_vector_enabled(up_vector_enabled);
			}
		}
		store.bump_revision(target.handle);
		data["after"] = curve_metadata(curve, false, 0);
		data["applied"] = true;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "points_set") {
		if (!args.has("points") || args["points"].get_type() != Variant::ARRAY) {
			return curve_invalid_param("points", "array of point objects", "missing");
		}
		const Array points = args["points"];
		if (points.is_empty() || points.size() > CURVE_MAX_POINT_EDITS) {
			Dictionary data;
			data["count"] = points.size();
			data["range"] = Array{ 1, CURVE_MAX_POINT_EDITS };
			return asset_failure("invalid_params", "points array is empty or too large", data);
		}
		if (kind == "curve") {
			Vector<Curve1DPoint> parsed;
			for (int i = 0; i < points.size(); i++) {
				if (points[i].get_type() != Variant::DICTIONARY) {
					return curve_invalid_param("points", "array of point objects", Variant::get_type_name(points[i].get_type()));
				}
				Curve1DPoint point;
				String reason;
				if (!read_curve_point_1d(points[i], point, reason)) {
					Dictionary data;
					data["index"] = i;
					data["reason"] = reason;
					return asset_failure("invalid_params", "curve point is invalid", data);
				}
				parsed.push_back(point);
			}
			Curve *c = Object::cast_to<Curve>(curve.ptr());
			c->clear_points();
			for (int i = 0; i < parsed.size(); i++) {
				c->add_point(parsed[i].position, parsed[i].left_tangent, parsed[i].right_tangent, parsed[i].left_mode, parsed[i].right_mode);
			}
		} else if (kind == "curve2d") {
			Vector<Curve2DPoint> parsed;
			for (int i = 0; i < points.size(); i++) {
				if (points[i].get_type() != Variant::DICTIONARY) {
					return curve_invalid_param("points", "array of point objects", Variant::get_type_name(points[i].get_type()));
				}
				Curve2DPoint point;
				String reason;
				if (!read_curve_point_2d(points[i], point, reason)) {
					Dictionary data;
					data["index"] = i;
					data["reason"] = reason;
					return asset_failure("invalid_params", "curve2d point is invalid", data);
				}
				parsed.push_back(point);
			}
			Curve2D *c = Object::cast_to<Curve2D>(curve.ptr());
			c->clear_points();
			for (int i = 0; i < parsed.size(); i++) {
				c->add_point(parsed[i].position, parsed[i].in, parsed[i].out);
			}
		} else {
			Vector<Curve3DPoint> parsed;
			for (int i = 0; i < points.size(); i++) {
				if (points[i].get_type() != Variant::DICTIONARY) {
					return curve_invalid_param("points", "array of point objects", Variant::get_type_name(points[i].get_type()));
				}
				Curve3DPoint point;
				String reason;
				if (!read_curve_point_3d(points[i], point, reason)) {
					Dictionary data;
					data["index"] = i;
					data["reason"] = reason;
					return asset_failure("invalid_params", "curve3d point is invalid", data);
				}
				parsed.push_back(point);
			}
			Curve3D *c = Object::cast_to<Curve3D>(curve.ptr());
			c->clear_points();
			for (int i = 0; i < parsed.size(); i++) {
				c->add_point(parsed[i].position, parsed[i].in, parsed[i].out);
				c->set_point_tilt(i, parsed[i].tilt);
			}
		}
		store.bump_revision(target.handle);
		Dictionary data = curve_metadata(curve, true, 8);
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["applied"] = true;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "point_add") {
		if (!args.has("point") || args["point"].get_type() != Variant::DICTIONARY) {
			return curve_invalid_param("point", "point object", "missing");
		}
		if (kind == "curve") {
			if (args.has("index")) {
				return asset_failure("invalid_params", "Curve point_add does not support index insertion; use points_set");
			}
			Curve1DPoint point;
			String reason;
			if (!read_curve_point_1d(args["point"], point, reason)) {
				Dictionary data;
				data["reason"] = reason;
				return asset_failure("invalid_params", "curve point is invalid", data);
			}
			Curve *c = Object::cast_to<Curve>(curve.ptr());
			const int index = c->add_point(point.position, point.left_tangent, point.right_tangent, point.left_mode, point.right_mode);
			store.bump_revision(target.handle);
			return ToolResult::success(Dictionary{ { "action", action }, { "handle", target.handle }, { "index", index }, { "point", curve_point_json(curve, index) }, { "point_count", c->get_point_count() }, { "revision", int64_t(store.revision_of(target.handle)) } });
		}
		if (kind == "curve2d") {
			Curve2DPoint point;
			String reason;
			if (!read_curve_point_2d(args["point"], point, reason)) {
				Dictionary data;
				data["reason"] = reason;
				return asset_failure("invalid_params", "curve2d point is invalid", data);
			}
			int at = -1;
			if (args.has("index") && !read_int_arg(args, "index", at, failure)) {
				return failure;
			}
			Curve2D *c = Object::cast_to<Curve2D>(curve.ptr());
			c->add_point(point.position, point.in, point.out, at);
			const int index = at < 0 || at >= c->get_point_count() ? c->get_point_count() - 1 : at;
			store.bump_revision(target.handle);
			return ToolResult::success(Dictionary{ { "action", action }, { "handle", target.handle }, { "index", index }, { "point", curve_point_json(curve, index) }, { "point_count", c->get_point_count() }, { "revision", int64_t(store.revision_of(target.handle)) } });
		}
		Curve3DPoint point;
		String reason;
		if (!read_curve_point_3d(args["point"], point, reason)) {
			Dictionary data;
			data["reason"] = reason;
			return asset_failure("invalid_params", "curve3d point is invalid", data);
		}
		int at = -1;
		if (args.has("index") && !read_int_arg(args, "index", at, failure)) {
			return failure;
		}
		Curve3D *c = Object::cast_to<Curve3D>(curve.ptr());
		c->add_point(point.position, point.in, point.out, at);
		const int index = at < 0 || at >= c->get_point_count() ? c->get_point_count() - 1 : at;
		c->set_point_tilt(index, point.tilt);
		store.bump_revision(target.handle);
		return ToolResult::success(Dictionary{ { "action", action }, { "handle", target.handle }, { "index", index }, { "point", curve_point_json(curve, index) }, { "point_count", c->get_point_count() }, { "revision", int64_t(store.revision_of(target.handle)) } });
	}

	if (action == "point_set") {
		if (!args.has("index")) {
			return curve_invalid_param("index", "point index", "missing");
		}
		int index = 0;
		if (!read_int_arg(args, "index", index, failure)) {
			return failure;
		}
		if (!args.has("point") || args["point"].get_type() != Variant::DICTIONARY) {
			return curve_invalid_param("point", "point object", "missing");
		}
		if (kind == "curve") {
			Curve *c = Object::cast_to<Curve>(curve.ptr());
			if (index < 0 || index >= c->get_point_count()) {
				return curve_invalid_param("index", "0..point_count-1", itos(index));
			}
			Curve1DPoint point;
			String reason;
			if (!read_curve_point_1d(args["point"], point, reason)) {
				Dictionary data;
				data["reason"] = reason;
				return asset_failure("invalid_params", "curve point is invalid", data);
			}
			const int moved = c->set_point_offset(index, point.position.x);
			c->set_point_value(moved, point.position.y);
			c->set_point_left_tangent(moved, point.left_tangent);
			c->set_point_right_tangent(moved, point.right_tangent);
			c->set_point_left_mode(moved, point.left_mode);
			c->set_point_right_mode(moved, point.right_mode);
			store.bump_revision(target.handle);
			return ToolResult::success(Dictionary{ { "action", action }, { "handle", target.handle }, { "index", moved }, { "point", curve_point_json(curve, moved) }, { "point_count", c->get_point_count() }, { "revision", int64_t(store.revision_of(target.handle)) } });
		}
		if (kind == "curve2d") {
			Curve2D *c = Object::cast_to<Curve2D>(curve.ptr());
			if (index < 0 || index >= c->get_point_count()) {
				return curve_invalid_param("index", "0..point_count-1", itos(index));
			}
			Curve2DPoint point;
			String reason;
			if (!read_curve_point_2d(args["point"], point, reason)) {
				Dictionary data;
				data["reason"] = reason;
				return asset_failure("invalid_params", "curve2d point is invalid", data);
			}
			c->set_point_position(index, point.position);
			c->set_point_in(index, point.in);
			c->set_point_out(index, point.out);
			store.bump_revision(target.handle);
			return ToolResult::success(Dictionary{ { "action", action }, { "handle", target.handle }, { "index", index }, { "point", curve_point_json(curve, index) }, { "point_count", c->get_point_count() }, { "revision", int64_t(store.revision_of(target.handle)) } });
		}
		Curve3D *c = Object::cast_to<Curve3D>(curve.ptr());
		if (index < 0 || index >= c->get_point_count()) {
			return curve_invalid_param("index", "0..point_count-1", itos(index));
		}
		Curve3DPoint point;
		String reason;
		if (!read_curve_point_3d(args["point"], point, reason)) {
			Dictionary data;
			data["reason"] = reason;
			return asset_failure("invalid_params", "curve3d point is invalid", data);
		}
		c->set_point_position(index, point.position);
		c->set_point_in(index, point.in);
		c->set_point_out(index, point.out);
		c->set_point_tilt(index, point.tilt);
		store.bump_revision(target.handle);
		return ToolResult::success(Dictionary{ { "action", action }, { "handle", target.handle }, { "index", index }, { "point", curve_point_json(curve, index) }, { "point_count", c->get_point_count() }, { "revision", int64_t(store.revision_of(target.handle)) } });
	}

	if (action == "point_remove") {
		if (!args.has("index")) {
			return curve_invalid_param("index", "point index", "missing");
		}
		int index = 0;
		if (!read_int_arg(args, "index", index, failure)) {
			return failure;
		}
		int count = 0;
		if (Curve *c = Object::cast_to<Curve>(curve.ptr())) {
			count = c->get_point_count();
			if (index < 0 || index >= count) {
				return curve_invalid_param("index", "0..point_count-1", itos(index));
			}
			c->remove_point(index);
			count = c->get_point_count();
		} else if (Curve2D *c2 = Object::cast_to<Curve2D>(curve.ptr())) {
			count = c2->get_point_count();
			if (index < 0 || index >= count) {
				return curve_invalid_param("index", "0..point_count-1", itos(index));
			}
			c2->remove_point(index);
			count = c2->get_point_count();
		} else {
			Curve3D *c3 = Object::cast_to<Curve3D>(curve.ptr());
			count = c3->get_point_count();
			if (index < 0 || index >= count) {
				return curve_invalid_param("index", "0..point_count-1", itos(index));
			}
			c3->remove_point(index);
			count = c3->get_point_count();
		}
		store.bump_revision(target.handle);
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["index"] = index;
		data["point_count"] = count;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "clear") {
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["point_count_before"] = int(curve_metadata(curve, false, 0).get("point_count", 0));
		data["applied"] = false;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_clear"] = true;
			return ToolResult::success(data);
		}
		if (!p_ctx.confirmed) {
			data["confirm_request"] = "clear all points of the curve";
			return asset_failure("confirmation_required", "clearing a curve needs confirmation", data);
		}
		if (Curve *c = Object::cast_to<Curve>(curve.ptr())) {
			c->clear_points();
		} else if (Curve2D *c = Object::cast_to<Curve2D>(curve.ptr())) {
			c->clear_points();
		} else if (Curve3D *c = Object::cast_to<Curve3D>(curve.ptr())) {
			c->clear_points();
		}
		store.bump_revision(target.handle);
		data["point_count"] = 0;
		data["applied"] = true;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "sample") {
		if (!args.has("offsets") || args["offsets"].get_type() != Variant::ARRAY) {
			return curve_invalid_param("offsets", "array of numbers", "missing");
		}
		const Array offsets = args["offsets"];
		if (offsets.is_empty() || offsets.size() > CURVE_MAX_SAMPLES) {
			Dictionary data;
			data["count"] = offsets.size();
			data["range"] = Array{ 1, CURVE_MAX_SAMPLES };
			return asset_failure("invalid_params", "offsets array is empty or too large", data);
		}
		Vector<double> parsed;
		for (int i = 0; i < offsets.size(); i++) {
			double offset = 0;
			if (!read_number(offsets[i], offset)) {
				return curve_invalid_param("offsets", "numbers", Variant::get_type_name(offsets[i].get_type()));
			}
			parsed.push_back(offset);
		}
		Array values;
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["sample_kind"] = kind == "curve" ? "value" : (kind == "curve2d" ? "point2" : "point3");
		data["baked"] = kind != "curve";
		if (Curve *c = Object::cast_to<Curve>(curve.ptr())) {
			for (int i = 0; i < parsed.size(); i++) {
				values.push_back(c->sample(parsed[i]));
			}
		} else if (Curve2D *c = Object::cast_to<Curve2D>(curve.ptr())) {
			for (int i = 0; i < parsed.size(); i++) {
				values.push_back(vec2_json(c->sample_baked(parsed[i])));
			}
			data["baked_length"] = c->get_baked_length();
		} else if (Curve3D *c = Object::cast_to<Curve3D>(curve.ptr())) {
			for (int i = 0; i < parsed.size(); i++) {
				values.push_back(vec3_json(c->sample_baked(parsed[i])));
			}
			data["baked_length"] = c->get_baked_length();
		}
		data["values"] = values;
		return ToolResult::success(data);
	}

	if (action == "save") {
		String path;
		if (!require_string_arg(args, "path", path, failure) || path.is_empty()) {
			return curve_invalid_param("path", "res:// .res/.tres path", "missing");
		}
		Vector<String> extensions;
		extensions.push_back("res");
		extensions.push_back("tres");
		String logical;
		String absolute;
		if (!check_save_path(p_ctx, path, extensions, logical, absolute, failure)) {
			return failure;
		}
		const bool overwrite = args.has("overwrite") && bool(args["overwrite"]);
		if (!check_overwrite(logical, absolute, overwrite, target.path, failure)) {
			return failure;
		}
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = logical;
		data["exists"] = FileAccess::exists(absolute);
		data["overwrite"] = overwrite;
		data["applied"] = false;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_save"] = true;
			return ToolResult::success(data);
		}
		if (!p_ctx.confirmed) {
			data["confirm_request"] = vformat("write curve file %s", logical);
			return asset_failure("confirmation_required", "saving a curve file needs confirmation", data);
		}
		const Error save_error = ResourceSaver::save(curve, logical, ResourceSaver::FLAG_CHANGE_PATH);
		if (save_error != OK) {
			Dictionary fail_data;
			fail_data["path"] = logical;
			fail_data["error"] = int(save_error);
			return asset_failure("write_failed", "curve could not be saved", fail_data);
		}
		store.assign_path(target.handle, logical);
		store.bump_revision(target.handle);
		data["saved"] = true;
		data["applied"] = true;
		data["bytes"] = FileAccess::get_file_as_bytes(absolute).size();
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	Dictionary data;
	data["action"] = action;
	return asset_failure("invalid_params", "unknown curve.mutate action", data);
}

} // namespace agent
