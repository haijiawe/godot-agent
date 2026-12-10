#include "resource/canvas_tools.h"

#include "agent_host.h"
#include "core/core_bind.h"
#include "core/errors.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/object/object.h"
#include "core/path_sandbox.h"
#include "resource/resource_store.h"
#include "scene/resources/font.h"
#include "servers/text/text_server.h"
#include "workspace/workspace_util.h"

#include <cstring>

namespace agent {

namespace {

constexpr int CANVAS_MAX_DIMENSION = 4096;
constexpr int64_t CANVAS_MAX_PIXELS = 16 * 1024 * 1024;
constexpr int CANVAS_MAX_LAYERS = 16;
constexpr int CANVAS_MAX_HISTORY = 12;
constexpr int CANVAS_MAX_POINTS = 256;
constexpr int CANVAS_MAX_PIXELS_READ = 4096;
constexpr int CANVAS_MAX_TEXT = 4096;

// A canvas is deliberately a Resource so it shares the same session-scoped
// handle lifecycle as Image/ArrayMesh. Layers are kept inside the document:
// one handle is enough for the model to keep addressing the whole artwork,
// and temporary layer handles would otherwise burn the 256-handle budget.
class CanvasDocument : public Resource {
	GDCLASS(CanvasDocument, Resource);

public:
	struct Layer {
		Ref<Image> image;
		String name;
		float opacity = 1.0f;
		bool visible = true;
		String blend = "normal";
	};

	struct Snapshot {
		Vector<Layer> layers;
		int active_layer = 0;
		String label;
	};

	Vector<Layer> layers;
	int active_layer = 0;
	int width = 0;
	int height = 0;
	Color background = Color(0, 0, 0, 0);
	Vector<Snapshot> undo_stack;
	Vector<Snapshot> redo_stack;

	static void _bind_methods() {}

	Ref<Image> duplicate_image(const Ref<Image> &p_image) const {
		if (p_image.is_null()) {
			return Ref<Image>();
		}
		Ref<Image> copy;
		copy.instantiate();
		copy->copy_internals_from(p_image);
		return copy;
	}

	Snapshot make_snapshot(const String &p_label) const {
		Snapshot snapshot;
		snapshot.active_layer = active_layer;
		snapshot.label = p_label;
		snapshot.layers.resize(layers.size());
		for (int i = 0; i < layers.size(); i++) {
			snapshot.layers.write[i] = layers[i];
			snapshot.layers.write[i].image = duplicate_image(layers[i].image);
		}
		return snapshot;
	}

	void restore_snapshot(const Snapshot &p_snapshot) {
		layers.resize(p_snapshot.layers.size());
		for (int i = 0; i < p_snapshot.layers.size(); i++) {
			layers.write[i] = p_snapshot.layers[i];
			layers.write[i].image = duplicate_image(p_snapshot.layers[i].image);
		}
		active_layer = p_snapshot.active_layer;
	}

	void push_undo(const String &p_label) {
		if (undo_stack.size() >= CANVAS_MAX_HISTORY) {
			undo_stack.remove_at(0);
		}
		undo_stack.push_back(make_snapshot(p_label));
		redo_stack.clear();
	}

	bool undo() {
		if (undo_stack.is_empty()) {
			return false;
		}
		const Snapshot snapshot = undo_stack[undo_stack.size() - 1];
		undo_stack.remove_at(undo_stack.size() - 1);
		if (redo_stack.size() >= CANVAS_MAX_HISTORY) {
			redo_stack.remove_at(0);
		}
		redo_stack.push_back(make_snapshot(snapshot.label));
		restore_snapshot(snapshot);
		return true;
	}

	bool redo() {
		if (redo_stack.is_empty()) {
			return false;
		}
		const Snapshot snapshot = redo_stack[redo_stack.size() - 1];
		redo_stack.remove_at(redo_stack.size() - 1);
		if (undo_stack.size() >= CANVAS_MAX_HISTORY) {
			undo_stack.remove_at(0);
		}
		undo_stack.push_back(make_snapshot(snapshot.label));
		restore_snapshot(snapshot);
		return true;
	}

	Ref<Image> composite() const {
		Ref<Image> out = Image::create_empty(width, height, false, Image::FORMAT_RGBA8);
		if (out.is_null()) {
			return Ref<Image>();
		}
		out->fill(background);
		return composite_onto(out);
	}

	Ref<Image> composite_onto(const Ref<Image> &p_base) const {
		Ref<Image> out = p_base;
		for (int i = 0; i < layers.size(); i++) {
			const Layer &layer = layers[i];
			if (!layer.visible || layer.opacity <= 0.0f || layer.image.is_null()) {
				continue;
			}
			const Rect2i used = layer.image->get_used_rect();
			if (used.size.x <= 0 || used.size.y <= 0) {
				continue;
			}
			const Rect2i clipped = used.intersection(Rect2i(0, 0, width, height));
			for (int y = clipped.position.y; y < clipped.position.y + clipped.size.y; y++) {
				for (int x = clipped.position.x; x < clipped.position.x + clipped.size.x; x++) {
					Color src = layer.image->get_pixel(x, y);
					if (src.a <= 0.0f) {
						continue;
					}
					src.a *= layer.opacity;
					const Color dst = out->get_pixel(x, y);
					out->set_pixel(x, y, blend_pixels(dst, src, layer.blend));
				}
			}
		}
		return out;
	}

	static Color blend_pixels(const Color &p_dst, const Color &p_src, const String &p_mode) {
		if (p_src.a <= 0.0f) {
			return p_dst;
		}
		if (p_dst.a <= 0.0f) {
			return p_src;
		}
		Color src = p_src;
		const String mode = p_mode.strip_edges().to_lower();
		if (mode == "multiply") {
			src = Color(p_dst.r * p_src.r, p_dst.g * p_src.g, p_dst.b * p_src.b, p_src.a);
		} else if (mode == "screen") {
			src = Color(1.0f - (1.0f - p_dst.r) * (1.0f - p_src.r),
					1.0f - (1.0f - p_dst.g) * (1.0f - p_src.g),
					1.0f - (1.0f - p_dst.b) * (1.0f - p_src.b), p_src.a);
		} else if (mode == "add") {
			src = Color(MIN(1.0f, p_dst.r + p_src.r), MIN(1.0f, p_dst.g + p_src.g),
					MIN(1.0f, p_dst.b + p_src.b), p_src.a);
		} else if (mode == "overlay") {
			src = Color(
					p_dst.r < 0.5f ? 2.0f * p_dst.r * p_src.r : 1.0f - 2.0f * (1.0f - p_dst.r) * (1.0f - p_src.r),
					p_dst.g < 0.5f ? 2.0f * p_dst.g * p_src.g : 1.0f - 2.0f * (1.0f - p_dst.g) * (1.0f - p_src.g),
					p_dst.b < 0.5f ? 2.0f * p_dst.b * p_src.b : 1.0f - 2.0f * (1.0f - p_dst.b) * (1.0f - p_src.b),
					p_src.a);
		}
		return p_dst.blend(src);
	}
};

ToolResult canvas_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

bool read_number(const Variant &p_value, double &r_out) {
	if (p_value.get_type() == Variant::INT || p_value.get_type() == Variant::FLOAT) {
		r_out = double(p_value);
		return true;
	}
	return false;
}

bool read_int_arg(const Dictionary &p_args, const char *p_name, int &r_out, ToolResult &r_failure) {
	if (!p_args.has(p_name)) {
		return false;
	}
	double value = 0;
	if (!read_number(p_args[p_name], value)) {
		Dictionary data;
		data["param"] = p_name;
		data["expected"] = "number";
		r_failure = canvas_failure("invalid_params", "argument must be a number", data);
		return false;
	}
	r_out = int(value);
	return true;
}

bool require_int_arg(const Dictionary &p_args, const char *p_name, int &r_out, ToolResult &r_failure) {
	if (!p_args.has(p_name)) {
		Dictionary data;
		data["param"] = p_name;
		data["expected"] = "int";
		data["got"] = "missing";
		r_failure = canvas_failure("invalid_params", "required integer argument is missing", data);
		return false;
	}
	return read_int_arg(p_args, p_name, r_out, r_failure);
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
		bool byte_scale = false;
		for (int i = 0; i < values.size(); i++) {
			double number = 0;
			if (!read_number(values[i], number) || number < 0.0 || number > 255.0) {
				r_reason = "color components must be numbers in 0..1 or 0..255";
				return false;
			}
			if (number > 1.0) {
				byte_scale = true;
			}
			components[i] = float(number);
		}
		if (byte_scale) {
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
		bool byte_scale = false;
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
				byte_scale = true;
			}
			components[i] = float(number);
		}
		if (values.has("a")) {
			double alpha = 0;
			if (!read_number(values["a"], alpha) || alpha < 0.0 || alpha > 255.0) {
				r_reason = "color alpha must be a number in 0..1 or 0..255";
				return false;
			}
			if (alpha > 1.0) {
				byte_scale = true;
			}
			components[3] = float(alpha);
		}
		if (byte_scale) {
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
	r_reason = "vectors must be [x,y] or {x,y}";
	return false;
}

bool validate_dimensions(int p_width, int p_height, ToolResult &r_failure) {
	if (p_width < 1 || p_height < 1 || p_width > CANVAS_MAX_DIMENSION || p_height > CANVAS_MAX_DIMENSION) {
		Dictionary data;
		data["limit"] = CANVAS_MAX_DIMENSION;
		data["width"] = p_width;
		data["height"] = p_height;
		r_failure = canvas_failure("invalid_params", "canvas dimensions are out of range", data);
		return false;
	}
	if (int64_t(p_width) * int64_t(p_height) > CANVAS_MAX_PIXELS) {
		Dictionary data;
		data["limit_pixels"] = CANVAS_MAX_PIXELS;
		data["pixels"] = int64_t(p_width) * int64_t(p_height);
		r_failure = canvas_failure("too_large", "canvas has too many pixels", data);
		return false;
	}
	return true;
}

Ref<Image> new_layer_image(int p_width, int p_height, const Color &p_fill = Color(0, 0, 0, 0)) {
	Ref<Image> image = Image::create_empty(p_width, p_height, false, Image::FORMAT_RGBA8);
	if (image.is_valid()) {
		image->fill(p_fill);
	}
	return image;
}

bool load_image_path(ToolContext &p_ctx, const String &p_path, Ref<Image> &r_image, String &r_logical,
		ToolResult &r_failure) {
	PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(p_path);
	if (!resolved.ok) {
		Dictionary data;
		data["path"] = p_path;
		data["reason"] = resolved.error_message;
		r_failure = canvas_failure(resolved.error_code, "image path is not allowed", data);
		return false;
	}
	if (!FileAccess::exists(resolved.absolute)) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["fix"] = "pass an existing PNG/JPG/WebP/TGA/BMP image";
		r_failure = canvas_failure("not_found", "image file does not exist", data);
		return false;
	}
	Ref<Image> image;
	image.instantiate();
	const Error error = image->load(resolved.absolute);
	if (error != OK || image.is_null()) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["error"] = int(error);
		r_failure = canvas_failure("invalid_params", "image could not be loaded", data);
		return false;
	}
	if (image->get_format() != Image::FORMAT_RGBA8) {
		image->convert(Image::FORMAT_RGBA8);
	}
	r_image = image;
	r_logical = resolved.logical;
	return true;
}

bool resolve_document(ToolContext &p_ctx, const Dictionary &p_args, Ref<CanvasDocument> &r_document,
		int &r_handle, ToolResult &r_failure) {
	if (!p_args.has("handle") || p_args["handle"].get_type() != Variant::INT) {
		Dictionary data;
		data["param"] = "handle";
		data["expected"] = "int returned by canvas.create";
		r_failure = canvas_failure("invalid_params", "canvas action needs a canvas handle", data);
		return false;
	}
	const int handle = int(int64_t(p_args["handle"]));
	ResourceStore &store = p_ctx.host->get_resource_store();
	ResourceHandleStatus status = ResourceHandleStatus::UNKNOWN;
	Resource *resource = store.resolve(handle, p_ctx.session_id, status);
	if (status == ResourceHandleStatus::STALE) {
		Dictionary data;
		data["handle"] = handle;
		data["reason"] = "stale_handle";
		data["fix"] = "create or load the canvas again";
		r_failure = canvas_failure(err::STALE_HANDLE, "canvas handle is stale", data);
		return false;
	}
	if (status != ResourceHandleStatus::OK || resource == nullptr) {
		Dictionary data;
		data["handle"] = handle;
		data["reason"] = status == ResourceHandleStatus::UNKNOWN ? "unknown_handle" : "not_found";
		data["fix"] = "create or load the canvas again";
		r_failure = canvas_failure("unknown_handle", "canvas handle is unknown", data);
		return false;
	}
	CanvasDocument *document = Object::cast_to<CanvasDocument>(resource);
	if (document == nullptr) {
		Dictionary data;
		data["handle"] = handle;
		data["expected"] = "CanvasDocument";
		data["got"] = resource->get_class();
		r_failure = canvas_failure("invalid_params", "handle is not a canvas", data);
		return false;
	}
	r_document = Ref<CanvasDocument>(document);
	r_handle = handle;
	return true;
}

int layer_index(const CanvasDocument &p_document, const Dictionary &p_args, bool p_default_active = true) {
	int index = p_default_active ? p_document.active_layer : -1;
	if (p_args.has("layer")) {
		double value = 0;
		if (read_number(p_args["layer"], value)) {
			index = int(value);
		}
	}
	return index;
}

void draw_disk(const Ref<Image> &p_image, const Vector2 &p_center, float p_radius, const Color &p_color) {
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
			p_image->set_pixel(x, y, p_image->get_pixel(x, y).blend(color));
		}
	}
}

void draw_line(const Ref<Image> &p_image, const Vector2 &p_from, const Vector2 &p_to, float p_radius,
		const Color &p_color) {
	const float radius = MAX(p_radius, 0.5f);
	const float length = p_from.distance_to(p_to);
	const int steps = MAX(1, int(Math::ceil(length / MAX(radius * 0.35f, 0.5f))));
	for (int i = 0; i <= steps; i++) {
		const float t = float(i) / float(steps);
		draw_disk(p_image, p_from.lerp(p_to, t), radius, p_color);
	}
}

void fill_rect(const Ref<Image> &p_image, const Rect2i &p_rect, const Color &p_color) {
	const int x0 = MAX(0, p_rect.position.x);
	const int y0 = MAX(0, p_rect.position.y);
	const int x1 = MIN(p_image->get_width(), p_rect.position.x + p_rect.size.x);
	const int y1 = MIN(p_image->get_height(), p_rect.position.y + p_rect.size.y);
	for (int y = y0; y < y1; y++) {
		for (int x = x0; x < x1; x++) {
			p_image->set_pixel(x, y, p_image->get_pixel(x, y).blend(p_color));
		}
	}
}

void draw_polyline(const Ref<Image> &p_image, const Vector<Vector2> &p_points, float p_radius, const Color &p_color,
		bool p_closed) {
	if (p_points.size() < 2) {
		return;
	}
	for (int i = 1; i < p_points.size(); i++) {
		draw_line(p_image, p_points[i - 1], p_points[i], p_radius, p_color);
	}
	if (p_closed) {
		draw_line(p_image, p_points[p_points.size() - 1], p_points[0], p_radius, p_color);
	}
}

void fill_polygon(const Ref<Image> &p_image, const Vector<Vector2> &p_points, const Color &p_color) {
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
				p_image->set_pixel(x, y, p_image->get_pixel(x, y).blend(p_color));
			}
		}
	}
}

void fill_ellipse(const Ref<Image> &p_image, const Rect2i &p_rect, const Color &p_color) {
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
				p_image->set_pixel(x, y, p_image->get_pixel(x, y).blend(p_color));
			}
		}
	}
}

void draw_ellipse(const Ref<Image> &p_image, const Rect2i &p_rect, float p_radius, const Color &p_color) {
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
			draw_line(p_image, previous, point, p_radius, p_color);
		}
		previous = point;
	}
}

bool read_points(const Dictionary &p_args, Vector<Vector2> &r_points, int p_min, ToolResult &r_failure) {
	if (!p_args.has("points") || p_args["points"].get_type() != Variant::ARRAY) {
		Dictionary data;
		data["param"] = "points";
		data["expected"] = "array of [x,y] or {x,y}";
		r_failure = canvas_failure("invalid_params", "drawing needs a points array", data);
		return false;
	}
	const Array values = p_args["points"];
	if (values.size() < p_min) {
		Dictionary data;
		data["param"] = "points";
		data["min"] = p_min;
		data["got"] = values.size();
		r_failure = canvas_failure("invalid_params", "not enough points", data);
		return false;
	}
	if (values.size() > CANVAS_MAX_POINTS) {
		Dictionary data;
		data["param"] = "points";
		data["limit"] = CANVAS_MAX_POINTS;
		data["got"] = values.size();
		r_failure = canvas_failure("too_large", "too many points", data);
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
			r_failure = canvas_failure("invalid_params", "point is invalid", data);
			return false;
		}
		r_points.push_back(point);
	}
	return true;
}

void draw_glyph(const Ref<Image> &p_layer, TextServer *p_ts, const RID &p_rid, int p_font_size, int64_t p_glyph,
		const Vector2 &p_pen, const Color &p_color, HashMap<int, Ref<Image>> &r_atlas_cache, int &r_ink) {
	if (p_glyph <= 0) {
		return;
	}
	const Vector2i size(p_font_size, 0);
	p_ts->font_render_glyph(p_rid, size, p_glyph);
	const int64_t texture_index = p_ts->font_get_glyph_texture_idx(p_rid, size, p_glyph);
	if (texture_index < 0) {
		return;
	}
	Ref<Image> atlas;
	if (!r_atlas_cache.has(int(texture_index))) {
		atlas = p_ts->font_get_texture_image(p_rid, size, texture_index);
		if (atlas.is_valid() && atlas->get_format() != Image::FORMAT_RGBA8 && atlas->get_format() != Image::FORMAT_LA8 &&
				atlas->get_format() != Image::FORMAT_L8) {
			atlas->convert(Image::FORMAT_RGBA8);
		}
		r_atlas_cache[int(texture_index)] = atlas;
	} else {
		atlas = r_atlas_cache[int(texture_index)];
	}
	if (atlas.is_null()) {
		return;
	}
	const Rect2 uv = p_ts->font_get_glyph_uv_rect(p_rid, size, p_glyph);
	const Vector2 offset = p_ts->font_get_glyph_offset(p_rid, size, p_glyph);
	const int x0 = MAX(0, int(Math::floor(uv.position.x)));
	const int y0 = MAX(0, int(Math::floor(uv.position.y)));
	const int x1 = MIN(atlas->get_width(), int(Math::ceil(uv.position.x + uv.size.x)));
	const int y1 = MIN(atlas->get_height(), int(Math::ceil(uv.position.y + uv.size.y)));
	const int dest_x = int(Math::round(p_pen.x + offset.x));
	const int dest_y = int(Math::round(p_pen.y + offset.y));
	const bool color_atlas = atlas->get_format() == Image::FORMAT_RGBA8;
	for (int y = y0; y < y1; y++) {
		for (int x = x0; x < x1; x++) {
			const Color texel = atlas->get_pixel(x, y);
			float coverage = color_atlas ? texel.a : texel.r * texel.a;
			if (coverage <= 0.0f) {
				continue;
			}
			const int px = dest_x + (x - x0);
			const int py = dest_y + (y - y0);
			if (px < 0 || py < 0 || px >= p_layer->get_width() || py >= p_layer->get_height()) {
				continue;
			}
			r_ink++;
			Color glyph = p_color;
			glyph.a *= coverage;
			if (color_atlas) {
				glyph.r *= texel.r;
				glyph.g *= texel.g;
				glyph.b *= texel.b;
			}
			p_layer->set_pixel(px, py, p_layer->get_pixel(px, py).blend(glyph));
		}
	}
}

bool draw_text(CanvasDocument *p_document, CanvasDocument::Layer &p_layer, const Dictionary &p_args,
		ToolResult &r_failure, int &r_ink) {
	if (!p_args.has("text") || p_args["text"].get_type() != Variant::STRING) {
		Dictionary data;
		data["param"] = "text";
		data["expected"] = "string";
		r_failure = canvas_failure("invalid_params", "text action needs text", data);
		return false;
	}
	const String text = p_args["text"];
	if (text.length() > CANVAS_MAX_TEXT) {
		Dictionary data;
		data["param"] = "text";
		data["limit"] = CANVAS_MAX_TEXT;
		data["got"] = text.length();
		r_failure = canvas_failure("too_large", "text is too long", data);
		return false;
	}
	int font_size = 32;
	if (p_args.has("font_size")) {
		if (!read_int_arg(p_args, "font_size", font_size, r_failure)) {
			return false;
		}
	}
	font_size = CLAMP(font_size, 6, 256);
	int font_weight = 400;
	if (p_args.has("font_weight")) {
		if (!read_int_arg(p_args, "font_weight", font_weight, r_failure)) {
			return false;
		}
	}
	font_weight = CLAMP(font_weight, 100, 900);
	int line_spacing = 4;
	if (p_args.has("line_spacing")) {
		if (!read_int_arg(p_args, "line_spacing", line_spacing, r_failure)) {
			return false;
		}
	}
	line_spacing = CLAMP(line_spacing, 0, 256);
	int letter_spacing = 0;
	if (p_args.has("letter_spacing")) {
		if (!read_int_arg(p_args, "letter_spacing", letter_spacing, r_failure)) {
			return false;
		}
	}
	letter_spacing = CLAMP(letter_spacing, -64, 256);
	int max_width = 0;
	if (p_args.has("max_width")) {
		if (!read_int_arg(p_args, "max_width", max_width, r_failure)) {
			return false;
		}
	}
	max_width = MAX(0, max_width);
	int x = 0;
	int y = 0;
	if (p_args.has("x") && !read_int_arg(p_args, "x", x, r_failure)) {
		return false;
	}
	if (p_args.has("y") && !read_int_arg(p_args, "y", y, r_failure)) {
		return false;
	}
	Color color(1, 1, 1, 1);
	if (p_args.has("color")) {
		String reason;
		if (!parse_color(p_args["color"], color, reason)) {
			Dictionary data;
			data["param"] = "color";
			data["reason"] = reason;
			r_failure = canvas_failure("invalid_params", "text color is invalid", data);
			return false;
		}
	}
	String align = "left";
	if (p_args.has("align") && p_args["align"].get_type() == Variant::STRING) {
		align = String(p_args["align"]).strip_edges().to_lower();
	}
	if (align != "left" && align != "center" && align != "right") {
		Dictionary data;
		data["param"] = "align";
		data["got"] = align;
		r_failure = canvas_failure("invalid_params", "align must be left, center or right", data);
		return false;
	}
	PackedStringArray font_names;
	if (p_args.has("font_names") && p_args["font_names"].get_type() == Variant::ARRAY) {
		const Array names = p_args["font_names"];
		for (int i = 0; i < names.size(); i++) {
			if (names[i].get_type() == Variant::STRING) {
				font_names.push_back(String(names[i]));
			}
		}
	}
	if (font_names.is_empty()) {
		font_names.push_back("Microsoft YaHei");
		font_names.push_back("PingFang SC");
		font_names.push_back("Noto Sans CJK SC");
		font_names.push_back("Segoe UI");
		font_names.push_back("Arial");
	}
	Ref<TextServer> ts = TextServerManager::get_singleton()->get_primary_interface();
	if (ts.is_null()) {
		r_failure = canvas_failure("precondition_failed", "no text server is available");
		return false;
	}
	Ref<SystemFont> font;
	font.instantiate();
	font->set_font_names(font_names);
	font->set_font_weight(font_weight);
	const TypedArray<RID> rids = font->get_rids();
	if (rids.size() == 0) {
		r_failure = canvas_failure("precondition_failed", "no system font could be resolved", Dictionary());
		return false;
	}
	const RID rid = rids[0];
	const double ascent = ts->font_get_ascent(rid, font_size);
	const double descent = ts->font_get_descent(rid, font_size);
	const double line_height = MAX(1.0, ascent + descent) + double(line_spacing);

	Vector<Vector<int>> lines;
	Vector<int> current_line;
	double current_width = 0.0;
	for (int i = 0; i < text.length(); i++) {
		const char32_t codepoint = text[i];
		if (codepoint == U'\n') {
			lines.push_back(current_line);
			current_line.clear();
			current_width = 0.0;
			continue;
		}
		const int64_t glyph = ts->font_get_glyph_index(rid, font_size, codepoint, 0);
		const double advance = glyph > 0 ? ts->font_get_glyph_advance(rid, font_size, glyph).x : double(font_size) * 0.5;
		if (max_width > 0 && !current_line.is_empty() && current_width + advance > double(max_width)) {
			lines.push_back(current_line);
			current_line.clear();
			current_width = 0.0;
		}
		current_line.push_back(int(codepoint));
		current_width += advance + double(letter_spacing);
	}
	lines.push_back(current_line);

	HashMap<int, Ref<Image>> atlas_cache;
	const double baseline_y = double(y) + ascent;
	for (int line_index = 0; line_index < lines.size(); line_index++) {
		const Vector<int> &line = lines[line_index];
		double line_width = 0.0;
		for (int i = 0; i < line.size(); i++) {
			const int64_t glyph = ts->font_get_glyph_index(rid, font_size, line[i], 0);
			const double advance = glyph > 0 ? ts->font_get_glyph_advance(rid, font_size, glyph).x : double(font_size) * 0.5;
			line_width += advance + double(letter_spacing);
		}
		double pen_x = double(x);
		if (align == "center") {
			pen_x = max_width > 0 ? double(x) + (double(max_width) - line_width) * 0.5 : double(x) - line_width * 0.5;
		} else if (align == "right") {
			pen_x = max_width > 0 ? double(x) + double(max_width) - line_width : double(x) - line_width;
		}
		const double baseline = baseline_y + double(line_index) * line_height;
		for (int i = 0; i < line.size(); i++) {
			const int64_t glyph = ts->font_get_glyph_index(rid, font_size, line[i], 0);
			draw_glyph(p_layer.image, ts.ptr(), rid, font_size, glyph, Vector2(pen_x, baseline), color, atlas_cache, r_ink);
			const double advance = glyph > 0 ? ts->font_get_glyph_advance(rid, font_size, glyph).x : double(font_size) * 0.5;
			pen_x += advance + double(letter_spacing);
		}
	}
	return true;
}

bool color_within(const Color &p_color, const Color &p_target, int p_tolerance) {
	if (p_tolerance <= 0) {
		return p_color == p_target;
	}
	const float limit = float(p_tolerance) / 255.0f;
	return Math::abs(p_color.r - p_target.r) <= limit &&
			Math::abs(p_color.g - p_target.g) <= limit &&
			Math::abs(p_color.b - p_target.b) <= limit &&
			Math::abs(p_color.a - p_target.a) <= limit;
}

int flood_fill(const Ref<Image> &p_image, int p_x, int p_y, const Color &p_color, int p_tolerance) {
	const int width = p_image->get_width();
	const int height = p_image->get_height();
	if (p_x < 0 || p_y < 0 || p_x >= width || p_y >= height) {
		return 0;
	}
	const Color target = p_image->get_pixel(p_x, p_y);
	if (target == p_color && p_tolerance <= 0) {
		return 0;
	}
	Vector<uint8_t> visited;
	visited.resize(width * height);
	memset(visited.ptrw(), 0, size_t(width * height));
	Vector<Vector2i> stack;
	stack.push_back(Vector2i(p_x, p_y));
	int filled = 0;
	while (!stack.is_empty()) {
		const Vector2i seed = stack[stack.size() - 1];
		stack.remove_at(stack.size() - 1);
		const int seed_index = seed.y * width + seed.x;
		if (visited[seed_index] || !color_within(p_image->get_pixel(seed.x, seed.y), target, p_tolerance)) {
			continue;
		}
		int left = seed.x;
		while (left > 0) {
			const int index = seed.y * width + left - 1;
			if (visited[index] || !color_within(p_image->get_pixel(left - 1, seed.y), target, p_tolerance)) {
				break;
			}
			left--;
		}
		int right = seed.x;
		while (right + 1 < width) {
			const int index = seed.y * width + right + 1;
			if (visited[index] || !color_within(p_image->get_pixel(right + 1, seed.y), target, p_tolerance)) {
				break;
			}
			right++;
		}
		for (int x = left; x <= right; x++) {
			const int index = seed.y * width + x;
			if (visited[index]) {
				continue;
			}
			visited.write[index] = 1;
			p_image->set_pixel(x, seed.y, p_color);
			filled++;
			if (seed.y > 0) {
				const int above = (seed.y - 1) * width + x;
				if (!visited[above] && color_within(p_image->get_pixel(x, seed.y - 1), target, p_tolerance)) {
					stack.push_back(Vector2i(x, seed.y - 1));
				}
			}
			if (seed.y + 1 < height) {
				const int below = (seed.y + 1) * width + x;
				if (!visited[below] && color_within(p_image->get_pixel(x, seed.y + 1), target, p_tolerance)) {
					stack.push_back(Vector2i(x, seed.y + 1));
				}
			}
		}
	}
	return filled;
}

void apply_layer_rect(CanvasDocument::Layer &p_layer, const Rect2i &p_rect, const Color &p_color, bool p_gradient,
		const Color &p_color2, int p_angle) {
	const int x0 = MAX(0, p_rect.position.x);
	const int y0 = MAX(0, p_rect.position.y);
	const int x1 = MIN(p_layer.image->get_width(), p_rect.position.x + p_rect.size.x);
	const int y1 = MIN(p_layer.image->get_height(), p_rect.position.y + p_rect.size.y);
	if (x0 >= x1 || y0 >= y1) {
		return;
	}
	if (!p_gradient) {
		for (int y = y0; y < y1; y++) {
			for (int x = x0; x < x1; x++) {
				p_layer.image->set_pixel(x, y, p_layer.image->get_pixel(x, y).blend(p_color));
			}
		}
		return;
	}
	const float radians = Math::deg_to_rad(float(p_angle));
	const Vector2 direction(Math::cos(radians), Math::sin(radians));
	const Vector2 center(float(p_rect.position.x) + float(p_rect.size.x) * 0.5f,
			float(p_rect.position.y) + float(p_rect.size.y) * 0.5f);
	const float half_extent = MAX(1.0f, (Math::abs(float(p_rect.size.x) * direction.x) +
			Math::abs(float(p_rect.size.y) * direction.y)) * 0.5f);
	for (int y = y0; y < y1; y++) {
		for (int x = x0; x < x1; x++) {
			const Vector2 point(float(x) + 0.5f, float(y) + 0.5f);
			const float projection = (point - center).dot(direction);
			const float t = CLAMP(0.5f + projection / (2.0f * half_extent), 0.0f, 1.0f);
			const Color color = p_color.lerp(p_color2, t);
			p_layer.image->set_pixel(x, y, p_layer.image->get_pixel(x, y).blend(color));
		}
	}
}

void blend_image_onto(const Ref<Image> &p_dest, const Ref<Image> &p_src, const Vector2i &p_offset, float p_opacity,
		const String &p_blend) {
	const int x0 = MAX(0, p_offset.x);
	const int y0 = MAX(0, p_offset.y);
	const int x1 = MIN(p_dest->get_width(), p_offset.x + p_src->get_width());
	const int y1 = MIN(p_dest->get_height(), p_offset.y + p_src->get_height());
	for (int y = y0; y < y1; y++) {
		for (int x = x0; x < x1; x++) {
			Color src = p_src->get_pixel(x - p_offset.x, y - p_offset.y);
			if (src.a <= 0.0f) {
				continue;
			}
			src.a *= p_opacity;
			p_dest->set_pixel(x, y, CanvasDocument::blend_pixels(p_dest->get_pixel(x, y), src, p_blend));
		}
	}
}

void put_rect(Dictionary &r_data, const Rect2i &p_rect) {
	Dictionary rect;
	rect["x"] = p_rect.position.x;
	rect["y"] = p_rect.position.y;
	rect["width"] = p_rect.size.x;
	rect["height"] = p_rect.size.y;
	r_data["rect"] = rect;
}

Dictionary canvas_state(const CanvasDocument &p_document, int p_handle) {
	Dictionary data;
	data["handle"] = p_handle;
	data["width"] = p_document.width;
	data["height"] = p_document.height;
	data["background"] = color_json(p_document.background);
	data["active_layer"] = p_document.active_layer;
	data["layer_count"] = p_document.layers.size();
	data["undo_depth"] = p_document.undo_stack.size();
	data["redo_depth"] = p_document.redo_stack.size();
	Array layers;
	for (int i = 0; i < p_document.layers.size(); i++) {
		const CanvasDocument::Layer &layer = p_document.layers[i];
		Dictionary item;
		item["index"] = i;
		item["name"] = layer.name;
		item["opacity"] = layer.opacity;
		item["visible"] = layer.visible;
		item["blend"] = layer.blend;
		item["width"] = layer.image.is_valid() ? layer.image->get_width() : 0;
		item["height"] = layer.image.is_valid() ? layer.image->get_height() : 0;
		if (layer.image.is_valid()) {
			const Rect2i used = layer.image->get_used_rect();
			put_rect(item, used);
		}
		layers.push_back(item);
	}
	data["layers"] = layers;
	return data;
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

void attach_preview(const Dictionary &p_args, const Ref<Image> &p_image, Dictionary &r_data) {
	bool include_preview = true;
	if (p_args.has("include_preview")) {
		include_preview = bool(p_args["include_preview"]);
	}
	if (!include_preview) {
		return;
	}
	int max_size = 384;
	if (p_args.has("max_size")) {
		double value = 0;
		if (read_number(p_args["max_size"], value)) {
			max_size = CLAMP(int(value), 64, 1024);
		}
	}
	r_data["preview"] = canvas_preview(p_image, max_size);
	r_data["preview_mime"] = "image/png";
}

int lease_canvas(ToolContext &p_ctx, const Ref<Resource> &p_resource, ToolResult &r_failure) {
	ResourceStore &store = p_ctx.host->get_resource_store();
	String code;
	String message;
	const int handle = store.acquire(p_resource, String(), p_ctx.session_id, code, message);
	if (handle == 0) {
		Dictionary data;
		data["reason"] = message;
		r_failure = canvas_failure(code.is_empty() ? "internal" : code, message, data);
		return 0;
	}
	return handle;
}

bool check_save_path(ToolContext &p_ctx, const String &p_path, const Vector<String> &p_extensions, String &r_logical,
		String &r_absolute, ToolResult &r_failure) {
	PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(p_path);
	if (!resolved.ok) {
		Dictionary data;
		data["path"] = p_path;
		data["reason"] = resolved.error_message;
		r_failure = canvas_failure(resolved.error_code, "save path is not allowed", data);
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
		r_failure = canvas_failure("invalid_params", "save path has an unsupported extension", data);
		return false;
	}
	r_logical = resolved.logical;
	r_absolute = resolved.absolute;
	return true;
}

} // namespace

ToolResult tool_canvas_create(ToolContext &p_ctx) {
	ResourceStore &store = p_ctx.host->get_resource_store();
	int width = 256;
	int height = 256;
	ToolResult failure;
	if (p_ctx.args.has("width") && !read_int_arg(p_ctx.args, "width", width, failure)) {
		return failure;
	}
	if (p_ctx.args.has("height") && !read_int_arg(p_ctx.args, "height", height, failure)) {
		return failure;
	}
	if (!validate_dimensions(width, height, failure)) {
		return failure;
	}
	Color background(0, 0, 0, 0);
	if (p_ctx.args.has("background")) {
		String reason;
		if (!parse_color(p_ctx.args["background"], background, reason)) {
			Dictionary data;
			data["param"] = "background";
			data["reason"] = reason;
			return canvas_failure("invalid_params", "background color is invalid", data);
		}
	}
	Ref<CanvasDocument> document;
	document.instantiate();
	document->width = width;
	document->height = height;
	document->background = background;
	CanvasDocument::Layer base;
	base.name = TTR("Background");
	base.image = new_layer_image(width, height);
	document->layers.push_back(base);
	document->active_layer = 0;

	if (p_ctx.args.has("source") && p_ctx.args["source"].get_type() == Variant::STRING) {
		const String source_path = String(p_ctx.args["source"]).strip_edges();
		if (!source_path.is_empty()) {
			Ref<Image> source;
			String logical;
			if (!load_image_path(p_ctx, source_path, source, logical, failure)) {
				return failure;
			}
			const String fit = p_ctx.args.has("source_fit") ? String(p_ctx.args["source_fit"]).strip_edges().to_lower() : "contain";
			if (fit != "stretch" && fit != "contain" && fit != "cover" && fit != "none") {
				Dictionary data;
				data["param"] = "source_fit";
				data["got"] = fit;
				return canvas_failure("invalid_params", "source_fit must be stretch, contain, cover or none", data);
			}
			Ref<Image> placed = new_layer_image(width, height);
			Ref<Image> scaled;
			scaled.instantiate();
			scaled->copy_internals_from(source);
			if (fit == "stretch") {
				scaled->resize(width, height, Image::INTERPOLATE_LANCZOS);
				placed->blend_rect(scaled, Rect2i(0, 0, width, height), Vector2i(0, 0));
			} else if (fit == "none") {
				placed->blend_rect(scaled, Rect2i(0, 0, scaled->get_width(), scaled->get_height()), Vector2i(0, 0));
			} else {
				const float scale = fit == "cover"
						? MAX(float(width) / float(source->get_width()), float(height) / float(source->get_height()))
						: MIN(float(width) / float(source->get_width()), float(height) / float(source->get_height()));
				const int sw = MAX(1, int(Math::round(float(source->get_width()) * scale)));
				const int sh = MAX(1, int(Math::round(float(source->get_height()) * scale)));
				scaled->resize(sw, sh, Image::INTERPOLATE_LANCZOS);
				if (fit == "cover") {
					const int crop_x = MAX(0, (sw - width) / 2);
					const int crop_y = MAX(0, (sh - height) / 2);
					Ref<Image> cropped = scaled->get_region(Rect2i(crop_x, crop_y, MIN(width, sw), MIN(height, sh)));
					placed->blend_rect(cropped, Rect2i(0, 0, cropped->get_width(), cropped->get_height()), Vector2i(0, 0));
				} else {
					const int dx = (width - sw) / 2;
					const int dy = (height - sh) / 2;
					placed->blend_rect(scaled, Rect2i(0, 0, sw, sh), Vector2i(dx, dy));
				}
			}
			CanvasDocument::Layer source_layer;
			source_layer.name = p_ctx.args.has("layer_name") ? String(p_ctx.args["layer_name"]) : TTR("Assets");
			source_layer.image = placed;
			document->layers.push_back(source_layer);
			document->active_layer = 1;
		}
	}

	Dictionary data = canvas_state(*document.ptr(), 0);
	data["action"] = "create";
	data["applied"] = !p_ctx.dry_run;
	data["dry_run"] = p_ctx.dry_run;
	data["undo_recorded"] = false;
	if (p_ctx.dry_run) {
		data["would_create"] = true;
		return ToolResult::success(data);
	}
	const int handle = lease_canvas(p_ctx, document, failure);
	if (handle == 0) {
		return failure;
	}
	data["handle"] = handle;
	data["revision"] = int64_t(store.revision_of(handle));
	return ToolResult::success(data);
}

ToolResult tool_canvas_edit(ToolContext &p_ctx) {
	const Dictionary &args = p_ctx.args;
	if (!args.has("action") || args["action"].get_type() != Variant::STRING) {
		Dictionary data;
		data["param"] = "action";
		data["expected"] = "stroke|shape|text|fill|flood|gradient|clear|stamp|add_layer|select_layer|set_layer|duplicate_layer|remove_layer|move_layer|merge_layer|resize|crop|rotate|flip|undo|redo";
		return canvas_failure("invalid_params", "canvas.edit needs an action", data);
	}
	const String action = String(args["action"]).strip_edges().to_lower();
	Ref<CanvasDocument> document;
	int handle = 0;
	ToolResult failure;
	if (!resolve_document(p_ctx, args, document, handle, failure)) {
		return failure;
	}
	ResourceStore &store = p_ctx.host->get_resource_store();

	if (action == "undo" || action == "redo") {
		Dictionary data;
		data["action"] = action;
		data["handle"] = handle;
		data["dry_run"] = p_ctx.dry_run;
		const bool would_change = action == "undo" ? !document->undo_stack.is_empty() : !document->redo_stack.is_empty();
		if (p_ctx.dry_run) {
			data["would_change"] = would_change;
			data["undo_depth"] = document->undo_stack.size();
			data["redo_depth"] = document->redo_stack.size();
			return ToolResult::success(data);
		}
		if (!would_change) {
			data["reason"] = action == "undo" ? "nothing to undo" : "nothing to redo";
			return canvas_failure("precondition_failed", action == "undo" ? "canvas has no undo step" : "canvas has no redo step", data);
		}
		const bool changed = action == "undo" ? document->undo() : document->redo();
		store.bump_revision(handle);
		data["changed"] = changed;
		data["undo_depth"] = document->undo_stack.size();
		data["redo_depth"] = document->redo_stack.size();
		attach_preview(args, document->composite(), data);
		return ToolResult::success(data);
	}

	if (action == "add_layer") {
		if (document->layers.size() >= CANVAS_MAX_LAYERS) {
			Dictionary data;
			data["limit"] = CANVAS_MAX_LAYERS;
			return canvas_failure("too_large", "canvas has too many layers", data);
		}
	}
	if (action == "remove_layer" && document->layers.size() <= 1) {
		return canvas_failure("precondition_failed", "canvas needs at least one layer");
	}

	Dictionary data;
	data["action"] = action;
	data["handle"] = handle;
	data["dry_run"] = p_ctx.dry_run;
	data["applied"] = false;
	data["undo_recorded"] = !p_ctx.dry_run;

	if (action == "stroke" || action == "shape") {
		Vector<Vector2> points;
		if (action == "stroke") {
			if (!read_points(args, points, 2, failure)) {
				return failure;
			}
			Color color(0, 0, 0, 1);
			if (args.has("color")) {
				String reason;
				if (!parse_color(args["color"], color, reason)) {
					Dictionary fail_data;
					fail_data["param"] = "color";
					fail_data["reason"] = reason;
					return canvas_failure("invalid_params", "stroke color is invalid", fail_data);
				}
			}
			int thickness = 2;
			if (args.has("thickness") && !read_int_arg(args, "thickness", thickness, failure)) {
				return failure;
			}
			thickness = CLAMP(thickness, 1, 128);
			const bool closed = args.has("closed") && bool(args["closed"]);
			const int index = layer_index(*document.ptr(), args);
			if (index < 0 || index >= document->layers.size()) {
				Dictionary fail_data;
				fail_data["layer"] = index;
				fail_data["layer_count"] = document->layers.size();
				return canvas_failure("invalid_params", "layer index is out of range", fail_data);
			}
			data["layer"] = index;
			data["shape"] = "stroke";
			data["point_count"] = points.size();
			if (p_ctx.dry_run) {
				data["would_draw"] = true;
				return ToolResult::success(data);
			}
			document->push_undo(action);
			draw_polyline(document->layers[index].image, points, float(thickness) * 0.5f, color, closed);
			store.bump_revision(handle);
			data["applied"] = true;
			attach_preview(args, document->composite(), data);
			return ToolResult::success(data);
		} else {
			String shape = args.has("shape") && args["shape"].get_type() == Variant::STRING
					? String(args["shape"]).strip_edges().to_lower()
					: "rect";
			if (shape != "line" && shape != "rect" && shape != "ellipse" && shape != "polygon") {
				Dictionary fail_data;
				fail_data["param"] = "shape";
				fail_data["got"] = shape;
				return canvas_failure("invalid_params", "shape must be line, rect, ellipse or polygon", fail_data);
			}
			if (shape == "line" || shape == "polygon") {
				if (!read_points(args, points, shape == "polygon" ? 3 : 2, failure)) {
					return failure;
				}
			}
			Rect2i rect;
			if (shape == "rect" || shape == "ellipse") {
				String reason;
				if (!args.has("rect") || !parse_rect(args["rect"], rect, reason)) {
					Dictionary fail_data;
					fail_data["param"] = "rect";
					fail_data["reason"] = reason;
					return canvas_failure("invalid_params", "shape needs a valid rect", fail_data);
				}
				if (rect.position.x < 0 || rect.position.y < 0 || rect.position.x + rect.size.x > document->width ||
						rect.position.y + rect.size.y > document->height) {
					Dictionary fail_data;
					fail_data["param"] = "rect";
					fail_data["width"] = document->width;
					fail_data["height"] = document->height;
					return canvas_failure("invalid_params", "shape rect is outside the canvas", fail_data);
				}
			}
			Color color(0, 0, 0, 1);
			if (args.has("color")) {
				String reason;
				if (!parse_color(args["color"], color, reason)) {
					Dictionary fail_data;
					fail_data["param"] = "color";
					fail_data["reason"] = reason;
					return canvas_failure("invalid_params", "shape color is invalid", fail_data);
				}
			}
			int thickness = 2;
			if (args.has("thickness") && !read_int_arg(args, "thickness", thickness, failure)) {
				return failure;
			}
			thickness = CLAMP(thickness, 1, 128);
			int stroke_width = 0;
			if (args.has("stroke_width") && !read_int_arg(args, "stroke_width", stroke_width, failure)) {
				return failure;
			}
			stroke_width = CLAMP(stroke_width, 0, 128);
			Color stroke_color = color;
			if (args.has("stroke_color")) {
				String reason;
				if (!parse_color(args["stroke_color"], stroke_color, reason)) {
					Dictionary fail_data;
					fail_data["param"] = "stroke_color";
					fail_data["reason"] = reason;
					return canvas_failure("invalid_params", "stroke color is invalid", fail_data);
				}
			}
			const bool fill = args.has("fill") && bool(args["fill"]);
			const bool closed = args.has("closed") && bool(args["closed"]);
			const int index = layer_index(*document.ptr(), args);
			if (index < 0 || index >= document->layers.size()) {
				Dictionary fail_data;
				fail_data["layer"] = index;
				fail_data["layer_count"] = document->layers.size();
				return canvas_failure("invalid_params", "layer index is out of range", fail_data);
			}
			data["layer"] = index;
			data["shape"] = action == "stroke" ? "stroke" : String(args.has("shape") ? args["shape"] : "rect");
			data["point_count"] = points.size();
			if (p_ctx.dry_run) {
				data["would_draw"] = true;
				return ToolResult::success(data);
			}
			document->push_undo(action);
			Ref<Image> layer = document->layers[index].image;
			if (action == "stroke") {
				draw_polyline(layer, points, float(thickness) * 0.5f, color, closed);
			} else if (String(data["shape"]) == "line") {
				draw_polyline(layer, points, float(thickness) * 0.5f, color, closed);
			} else if (String(data["shape"]) == "rect") {
				if (fill) {
					fill_rect(layer, rect, color);
				}
				const int outline = stroke_width > 0 ? stroke_width : (fill ? 0 : thickness);
				if (outline > 0) {
					const float half = float(outline) * 0.5f;
					const Color outline_color = fill ? stroke_color : color;
					const Vector2 a(rect.position);
					const Vector2 b(rect.position.x + rect.size.x, rect.position.y);
					const Vector2 c(rect.position.x + rect.size.x, rect.position.y + rect.size.y);
					const Vector2 d(rect.position.x, rect.position.y + rect.size.y);
					draw_line(layer, a, b, half, outline_color);
					draw_line(layer, b, c, half, outline_color);
					draw_line(layer, c, d, half, outline_color);
					draw_line(layer, d, a, half, outline_color);
				}
			} else if (String(data["shape"]) == "ellipse") {
				if (fill) {
					fill_ellipse(layer, rect, color);
				}
				const int outline = stroke_width > 0 ? stroke_width : (fill ? 0 : thickness);
				if (outline > 0) {
					draw_ellipse(layer, rect, float(outline) * 0.5f, fill ? stroke_color : color);
				}
			} else if (String(data["shape"]) == "polygon") {
				if (fill) {
					fill_polygon(layer, points, color);
				}
				const int outline = stroke_width > 0 ? stroke_width : (fill ? 0 : thickness);
				if (outline > 0) {
					draw_polyline(layer, points, float(outline) * 0.5f, fill ? stroke_color : color, true);
				}
			}
			store.bump_revision(handle);
			data["applied"] = true;
			attach_preview(args, document->composite(), data);
			return ToolResult::success(data);
		}
	}

	if (action == "text") {
		const int index = layer_index(*document.ptr(), args);
		if (index < 0 || index >= document->layers.size()) {
			Dictionary fail_data;
			fail_data["layer"] = index;
			return canvas_failure("invalid_params", "layer index is out of range", fail_data);
		}
		data["layer"] = index;
		if (p_ctx.dry_run) {
			data["would_draw"] = true;
			return ToolResult::success(data);
		}
		document->push_undo(action);
		int ink = 0;
		if (!draw_text(document.ptr(), document->layers.write[index], args, failure, ink)) {
			document->undo_stack.remove_at(document->undo_stack.size() - 1);
			return failure;
		}
		store.bump_revision(handle);
		data["applied"] = true;
		data["ink_pixels"] = ink;
		attach_preview(args, document->composite(), data);
		return ToolResult::success(data);
	}

	if (action == "flood") {
		const int index = layer_index(*document.ptr(), args);
		if (index < 0 || index >= document->layers.size()) {
			Dictionary fail_data;
			fail_data["layer"] = index;
			return canvas_failure("invalid_params", "layer index is out of range", fail_data);
		}
		if (!args.has("x") || !args.has("y")) {
			Dictionary fail_data;
			fail_data["param"] = "x,y";
			fail_data["expected"] = "seed pixel inside the layer";
			return canvas_failure("invalid_params", "flood needs a seed point", fail_data);
		}
		int x = 0;
		int y = 0;
		if (!read_int_arg(args, "x", x, failure) || !read_int_arg(args, "y", y, failure)) {
			return failure;
		}
		if (x < 0 || y < 0 || x >= document->width || y >= document->height) {
			Dictionary fail_data;
			fail_data["x"] = x;
			fail_data["y"] = y;
			fail_data["width"] = document->width;
			fail_data["height"] = document->height;
			return canvas_failure("invalid_params", "flood seed is outside the canvas", fail_data);
		}
		Color color(1, 1, 1, 1);
		if (args.has("color")) {
			String reason;
			if (!parse_color(args["color"], color, reason)) {
				Dictionary fail_data;
				fail_data["param"] = "color";
				fail_data["reason"] = reason;
				return canvas_failure("invalid_params", "flood color is invalid", fail_data);
			}
		}
		int tolerance = 0;
		if (args.has("tolerance") && !read_int_arg(args, "tolerance", tolerance, failure)) {
			return failure;
		}
		tolerance = CLAMP(tolerance, 0, 255);
		data["layer"] = index;
		data["x"] = x;
		data["y"] = y;
		data["tolerance"] = tolerance;
		if (p_ctx.dry_run) {
			data["would_fill"] = true;
			return ToolResult::success(data);
		}
		document->push_undo(action);
		const int filled = flood_fill(document->layers[index].image, x, y, color, tolerance);
		store.bump_revision(handle);
		data["applied"] = true;
		data["filled_pixels"] = filled;
		data["color"] = color_json(color);
		attach_preview(args, document->composite(), data);
		return ToolResult::success(data);
	}

	if (action == "fill" || action == "gradient" || action == "clear") {
		const int index = layer_index(*document.ptr(), args);
		if (index < 0 || index >= document->layers.size()) {
			Dictionary fail_data;
			fail_data["layer"] = index;
			return canvas_failure("invalid_params", "layer index is out of range", fail_data);
		}
		Rect2i rect(0, 0, document->width, document->height);
		if (args.has("rect")) {
			String reason;
			if (!parse_rect(args["rect"], rect, reason)) {
				Dictionary fail_data;
				fail_data["param"] = "rect";
				fail_data["reason"] = reason;
				return canvas_failure("invalid_params", "fill rect is invalid", fail_data);
			}
		}
		Color color(1, 1, 1, 1);
		if (action == "clear") {
			color = Color(0, 0, 0, 0);
		} else if (args.has("color")) {
			String reason;
			if (!parse_color(args["color"], color, reason)) {
				Dictionary fail_data;
				fail_data["param"] = "color";
				fail_data["reason"] = reason;
				return canvas_failure("invalid_params", "fill color is invalid", fail_data);
			}
		}
		Color color2(0, 0, 0, 1);
		if (args.has("color2")) {
			String reason;
			if (!parse_color(args["color2"], color2, reason)) {
				Dictionary fail_data;
				fail_data["param"] = "color2";
				fail_data["reason"] = reason;
				return canvas_failure("invalid_params", "gradient end color is invalid", fail_data);
			}
		}
		int angle = 0;
		if (args.has("angle") && !read_int_arg(args, "angle", angle, failure)) {
			return failure;
		}
		data["layer"] = index;
		put_rect(data, rect);
		if (p_ctx.dry_run) {
			data["would_fill"] = true;
			return ToolResult::success(data);
		}
		document->push_undo(action);
		if (action == "clear") {
			Ref<Image> image = document->layers[index].image;
			const int x0 = MAX(0, rect.position.x);
			const int y0 = MAX(0, rect.position.y);
			const int x1 = MIN(image->get_width(), rect.position.x + rect.size.x);
			const int y1 = MIN(image->get_height(), rect.position.y + rect.size.y);
			for (int yy = y0; yy < y1; yy++) {
				for (int xx = x0; xx < x1; xx++) {
					image->set_pixel(xx, yy, Color(0, 0, 0, 0));
				}
			}
		} else {
			apply_layer_rect(document->layers.write[index], rect, color, action == "gradient", color2, angle);
		}
		store.bump_revision(handle);
		data["applied"] = true;
		attach_preview(args, document->composite(), data);
		return ToolResult::success(data);
	}

	if (action == "stamp") {
		Ref<Image> source;
		if (args.has("source_handle") && args["source_handle"].get_type() == Variant::INT) {
			ResourceStore &resource_store = p_ctx.host->get_resource_store();
			ResourceHandleStatus status = ResourceHandleStatus::UNKNOWN;
			Resource *resource = resource_store.resolve(int(int64_t(args["source_handle"])), p_ctx.session_id, status);
			Image *image = resource != nullptr ? Object::cast_to<Image>(resource) : nullptr;
			if (status != ResourceHandleStatus::OK || image == nullptr) {
				Dictionary fail_data;
				fail_data["param"] = "source_handle";
				return canvas_failure("invalid_params", "stamp source_handle is not a live Image", fail_data);
			}
			source = Ref<Image>(image);
		} else if (args.has("source_path") && args["source_path"].get_type() == Variant::STRING) {
			String logical;
			if (!load_image_path(p_ctx, String(args["source_path"]), source, logical, failure)) {
				return failure;
			}
		} else {
			Dictionary fail_data;
			fail_data["expected"] = "source_handle or source_path";
			return canvas_failure("invalid_params", "stamp needs source_handle or source_path", fail_data);
		}
		const int index = layer_index(*document.ptr(), args);
		if (index < 0 || index >= document->layers.size()) {
			Dictionary fail_data;
			fail_data["layer"] = index;
			return canvas_failure("invalid_params", "layer index is out of range", fail_data);
		}
		int x = 0;
		int y = 0;
		if (args.has("x") && !read_int_arg(args, "x", x, failure)) {
			return failure;
		}
		if (args.has("y") && !read_int_arg(args, "y", y, failure)) {
			return failure;
		}
		int scale = 100;
		if (args.has("scale") && !read_int_arg(args, "scale", scale, failure)) {
			return failure;
		}
		scale = CLAMP(scale, 1, 800);
		int opacity = 100;
		if (args.has("opacity") && !read_int_arg(args, "opacity", opacity, failure)) {
			return failure;
		}
		opacity = CLAMP(opacity, 0, 100);
		const String blend = args.has("blend") && args["blend"].get_type() == Variant::STRING
				? String(args["blend"]).strip_edges().to_lower()
				: "normal";
		data["layer"] = index;
		data["source_width"] = source->get_width();
		data["source_height"] = source->get_height();
		data["x"] = x;
		data["y"] = y;
		data["scale"] = scale;
		if (p_ctx.dry_run) {
			data["would_stamp"] = true;
			return ToolResult::success(data);
		}
		document->push_undo(action);
		Ref<Image> scaled;
		scaled.instantiate();
		scaled->copy_internals_from(source);
		const int sw = MAX(1, int(Math::round(float(source->get_width()) * float(scale) / 100.0f)));
		const int sh = MAX(1, int(Math::round(float(source->get_height()) * float(scale) / 100.0f)));
		scaled->resize(sw, sh, Image::INTERPOLATE_LANCZOS);
		blend_image_onto(document->layers[index].image, scaled, Vector2i(x, y), float(opacity) / 100.0f, blend);
		store.bump_revision(handle);
		data["applied"] = true;
		attach_preview(args, document->composite(), data);
		return ToolResult::success(data);
	}

	if (action == "add_layer") {
		String name = args.has("name") && args["name"].get_type() == Variant::STRING
				? String(args["name"])
				: vformat(TTR("Layer %d"), document->layers.size() + 1);
		Color fill(0, 0, 0, 0);
		if (args.has("color")) {
			String reason;
			if (!parse_color(args["color"], fill, reason)) {
				Dictionary fail_data;
				fail_data["param"] = "color";
				fail_data["reason"] = reason;
				return canvas_failure("invalid_params", "layer color is invalid", fail_data);
			}
		}
		int opacity = 100;
		if (args.has("opacity") && !read_int_arg(args, "opacity", opacity, failure)) {
			return failure;
		}
		opacity = CLAMP(opacity, 0, 100);
		CanvasDocument::Layer layer;
		layer.name = name;
		layer.image = new_layer_image(document->width, document->height, fill);
		layer.opacity = float(opacity) / 100.0f;
		layer.visible = !args.has("visible") || bool(args["visible"]);
		layer.blend = args.has("blend") && args["blend"].get_type() == Variant::STRING
				? String(args["blend"]).strip_edges().to_lower()
				: "normal";
		if (p_ctx.dry_run) {
			data["would_add_layer"] = name;
			return ToolResult::success(data);
		}
		document->push_undo(action);
		document->layers.push_back(layer);
		document->active_layer = document->layers.size() - 1;
		store.bump_revision(handle);
		data["applied"] = true;
		data["layer"] = document->active_layer;
		attach_preview(args, document->composite(), data);
		return ToolResult::success(data);
	}

	if (action == "select_layer") {
		const int index = layer_index(*document.ptr(), args, false);
		if (index < 0 || index >= document->layers.size()) {
			Dictionary fail_data;
			fail_data["layer"] = index;
			return canvas_failure("invalid_params", "layer index is out of range", fail_data);
		}
		if (!p_ctx.dry_run) {
			document->active_layer = index;
			store.bump_revision(handle);
			data["applied"] = true;
		}
		data["undo_recorded"] = false;
		data["layer"] = index;
		return ToolResult::success(data);
	}

	if (action == "set_layer") {
		const int index = layer_index(*document.ptr(), args, false);
		if (index < 0 || index >= document->layers.size()) {
			Dictionary fail_data;
			fail_data["layer"] = index;
			return canvas_failure("invalid_params", "layer index is out of range", fail_data);
		}
		String new_name;
		bool has_name = false;
		float new_opacity = document->layers[index].opacity;
		bool has_opacity = false;
		bool new_visible = document->layers[index].visible;
		bool has_visible = false;
		String new_blend = document->layers[index].blend;
		bool has_blend = false;
		if (args.has("name") && args["name"].get_type() == Variant::STRING) {
			new_name = String(args["name"]);
			has_name = true;
		}
		if (args.has("opacity")) {
			int opacity = 0;
			if (!read_int_arg(args, "opacity", opacity, failure)) {
				return failure;
			}
			new_opacity = float(CLAMP(opacity, 0, 100)) / 100.0f;
			has_opacity = true;
		}
		if (args.has("visible")) {
			new_visible = bool(args["visible"]);
			has_visible = true;
		}
		if (args.has("blend") && args["blend"].get_type() == Variant::STRING) {
			new_blend = String(args["blend"]).strip_edges().to_lower();
			has_blend = true;
		}
		if (p_ctx.dry_run) {
			data["layer"] = index;
			data["would_update"] = true;
			return ToolResult::success(data);
		}
		document->push_undo(action);
		CanvasDocument::Layer &layer = document->layers.write[index];
		if (has_name) {
			layer.name = new_name;
		}
		if (has_opacity) {
			layer.opacity = new_opacity;
		}
		if (has_visible) {
			layer.visible = new_visible;
		}
		if (has_blend) {
			layer.blend = new_blend;
		}
		store.bump_revision(handle);
		data["applied"] = true;
		data["layer"] = index;
		return ToolResult::success(data);
	}

	if (action == "duplicate_layer") {
		const int index = layer_index(*document.ptr(), args, false);
		if (index < 0 || index >= document->layers.size()) {
			Dictionary fail_data;
			fail_data["layer"] = index;
			return canvas_failure("invalid_params", "layer index is out of range", fail_data);
		}
		if (document->layers.size() >= CANVAS_MAX_LAYERS) {
			return canvas_failure("too_large", "canvas has too many layers");
		}
		if (p_ctx.dry_run) {
			data["would_duplicate"] = index;
			return ToolResult::success(data);
		}
		document->push_undo(action);
		CanvasDocument::Layer copy = document->layers[index];
		copy.name += " " + TTR("Copy");
		copy.image = document->duplicate_image(copy.image);
		document->layers.insert(index + 1, copy);
		document->active_layer = index + 1;
		store.bump_revision(handle);
		data["applied"] = true;
		data["layer"] = document->active_layer;
		attach_preview(args, document->composite(), data);
		return ToolResult::success(data);
	}

	if (action == "remove_layer") {
		const int index = layer_index(*document.ptr(), args, false);
		if (index < 0 || index >= document->layers.size()) {
			Dictionary fail_data;
			fail_data["layer"] = index;
			return canvas_failure("invalid_params", "layer index is out of range", fail_data);
		}
		if (p_ctx.dry_run) {
			data["would_remove"] = index;
			return ToolResult::success(data);
		}
		document->push_undo(action);
		document->layers.remove_at(index);
		document->active_layer = CLAMP(document->active_layer >= index ? document->active_layer - 1 : document->active_layer, 0, document->layers.size() - 1);
		store.bump_revision(handle);
		data["applied"] = true;
		attach_preview(args, document->composite(), data);
		return ToolResult::success(data);
	}

	if (action == "move_layer") {
		const int from = layer_index(*document.ptr(), args);
		int to = from;
		if (args.has("to")) {
			if (!read_int_arg(args, "to", to, failure)) {
				return failure;
			}
		}
		if (from < 0 || from >= document->layers.size() || to < 0 || to >= document->layers.size()) {
			Dictionary fail_data;
			fail_data["from"] = from;
			fail_data["to"] = to;
			fail_data["layer_count"] = document->layers.size();
			return canvas_failure("invalid_params", "layer move is out of range", fail_data);
		}
		if (p_ctx.dry_run) {
			data["would_move"] = true;
			data["from"] = from;
			data["to"] = to;
			return ToolResult::success(data);
		}
		document->push_undo(action);
		const CanvasDocument::Layer layer = document->layers[from];
		document->layers.remove_at(from);
		document->layers.insert(to, layer);
		document->active_layer = to;
		store.bump_revision(handle);
		data["applied"] = true;
		attach_preview(args, document->composite(), data);
		return ToolResult::success(data);
	}

	if (action == "merge_layer") {
		const int index = layer_index(*document.ptr(), args);
		if (index <= 0 || index >= document->layers.size()) {
			Dictionary fail_data;
			fail_data["layer"] = index;
			fail_data["min"] = 1;
			return canvas_failure("invalid_params", "merge_layer needs an active layer above the first", fail_data);
		}
		if (p_ctx.dry_run) {
			data["would_merge"] = index;
			return ToolResult::success(data);
		}
		document->push_undo(action);
		CanvasDocument::Layer &upper = document->layers.write[index];
		CanvasDocument::Layer &lower = document->layers.write[index - 1];
		blend_image_onto(lower.image, upper.image, Vector2i(0, 0), upper.opacity, upper.blend);
		document->layers.remove_at(index);
		document->active_layer = index - 1;
		store.bump_revision(handle);
		data["applied"] = true;
		attach_preview(args, document->composite(), data);
		return ToolResult::success(data);
	}

	if (action == "resize" || action == "crop") {
		int new_width = document->width;
		int new_height = document->height;
		Rect2i crop_rect(0, 0, document->width, document->height);
		if (action == "resize") {
			if (!require_int_arg(args, "width", new_width, failure) || !require_int_arg(args, "height", new_height, failure)) {
				return failure;
			}
			if (!validate_dimensions(new_width, new_height, failure)) {
				return failure;
			}
		} else {
			String reason;
			if (!args.has("rect") || !parse_rect(args["rect"], crop_rect, reason)) {
				Dictionary fail_data;
				fail_data["param"] = "rect";
				fail_data["reason"] = reason;
				return canvas_failure("invalid_params", "crop needs a valid rect", fail_data);
			}
			if (crop_rect.position.x < 0 || crop_rect.position.y < 0 ||
					crop_rect.position.x + crop_rect.size.x > document->width ||
					crop_rect.position.y + crop_rect.size.y > document->height) {
				return canvas_failure("invalid_params", "crop rect is outside the canvas");
			}
			new_width = crop_rect.size.x;
			new_height = crop_rect.size.y;
		}
		if (p_ctx.dry_run) {
			data["width"] = new_width;
			data["height"] = new_height;
			data["would_resize"] = true;
			return ToolResult::success(data);
		}
		document->push_undo(action);
		if (action == "crop") {
			for (int i = 0; i < document->layers.size(); i++) {
				document->layers.write[i].image = document->layers[i].image->get_region(crop_rect);
			}
		} else {
			int anchor = 0;
			if (args.has("anchor") && args["anchor"].get_type() == Variant::STRING) {
				const String anchor_name = String(args["anchor"]).strip_edges().to_lower();
				if (anchor_name == "center") {
					anchor = 1;
				} else if (anchor_name == "bottom_right") {
					anchor = 2;
				}
			}
			const int dx = anchor == 1 ? (new_width - document->width) / 2 : (anchor == 2 ? new_width - document->width : 0);
			const int dy = anchor == 1 ? (new_height - document->height) / 2 : (anchor == 2 ? new_height - document->height : 0);
			for (int i = 0; i < document->layers.size(); i++) {
				Ref<Image> resized = new_layer_image(new_width, new_height);
				resized->blend_rect(document->layers[i].image,
						Rect2i(0, 0, document->layers[i].image->get_width(), document->layers[i].image->get_height()),
						Vector2i(dx, dy));
				document->layers.write[i].image = resized;
			}
		}
		document->width = new_width;
		document->height = new_height;
		store.bump_revision(handle);
		data["applied"] = true;
		data["width"] = new_width;
		data["height"] = new_height;
		attach_preview(args, document->composite(), data);
		return ToolResult::success(data);
	}

	if (action == "rotate" || action == "flip") {
		if (action == "rotate") {
			int turn = 90;
			if (args.has("turn") && !read_int_arg(args, "turn", turn, failure)) {
				return failure;
			}
			if (turn != 90 && turn != 180 && turn != 270) {
				Dictionary fail_data;
				fail_data["param"] = "turn";
				Array allowed;
				allowed.push_back(90);
				allowed.push_back(180);
				allowed.push_back(270);
				fail_data["allowed"] = allowed;
				return canvas_failure("invalid_params", "rotate turn must be 90, 180 or 270", fail_data);
			}
			if (p_ctx.dry_run) {
				data["would_rotate"] = turn;
				return ToolResult::success(data);
			}
			document->push_undo(action);
			for (int i = 0; i < document->layers.size(); i++) {
				const int count = turn / 90;
				for (int step = 0; step < count; step++) {
					document->layers.write[i].image->rotate_90(CLOCKWISE);
				}
			}
			if (turn == 90 || turn == 270) {
				const int previous_width = document->width;
				document->width = document->height;
				document->height = previous_width;
			}
			data["turn"] = turn;
		} else {
			String axis = args.has("axis") && args["axis"].get_type() == Variant::STRING
					? String(args["axis"]).strip_edges().to_lower()
					: "x";
			if (axis != "x" && axis != "y" && axis != "xy") {
				Dictionary fail_data;
				fail_data["param"] = "axis";
				fail_data["got"] = axis;
				return canvas_failure("invalid_params", "flip axis must be x, y or xy", fail_data);
			}
			if (p_ctx.dry_run) {
				data["would_flip"] = axis;
				return ToolResult::success(data);
			}
			document->push_undo(action);
			for (int i = 0; i < document->layers.size(); i++) {
				if (axis == "x" || axis == "xy") {
					document->layers.write[i].image->flip_x();
				}
				if (axis == "y" || axis == "xy") {
					document->layers.write[i].image->flip_y();
				}
			}
			data["axis"] = axis;
		}
		store.bump_revision(handle);
		data["applied"] = true;
		data["width"] = document->width;
		data["height"] = document->height;
		attach_preview(args, document->composite(), data);
		return ToolResult::success(data);
	}

	return canvas_failure("invalid_params", "unknown canvas.edit action", data);
}

ToolResult tool_canvas_inspect(ToolContext &p_ctx) {
	const Dictionary &args = p_ctx.args;
	const String action = args.has("action") && args["action"].get_type() == Variant::STRING
			? String(args["action"]).strip_edges().to_lower()
			: "state";
	Ref<CanvasDocument> document;
	int handle = 0;
	ToolResult failure;
	if (!resolve_document(p_ctx, args, document, handle, failure)) {
		return failure;
	}
	if (action == "state" || action == "history") {
		Dictionary data = canvas_state(*document.ptr(), handle);
		data["action"] = action;
		if (action == "history") {
			Array undo;
			for (int i = 0; i < document->undo_stack.size(); i++) {
				undo.push_back(document->undo_stack[i].label);
			}
			Array redo;
			for (int i = 0; i < document->redo_stack.size(); i++) {
				redo.push_back(document->redo_stack[i].label);
			}
			data["undo_labels"] = undo;
			data["redo_labels"] = redo;
		}
		return ToolResult::success(data);
	}
	if (action == "preview") {
		int max_size = 512;
		if (args.has("max_size") && !read_int_arg(args, "max_size", max_size, failure)) {
			return failure;
		}
		max_size = CLAMP(max_size, 64, 1024);
		Dictionary data = canvas_state(*document.ptr(), handle);
		data["action"] = action;
		data["preview"] = canvas_preview(document->composite(), max_size);
		data["preview_mime"] = "image/png";
		return ToolResult::success(data);
	}
	if (action == "pixels") {
		Rect2i region;
		if (!args.has("region")) {
			Dictionary fail_data;
			fail_data["param"] = "region";
			fail_data["expected"] = "{x,y,width,height}, at most 4096 pixels";
			return canvas_failure("invalid_params", "pixels needs a region", fail_data);
		}
		String reason;
		if (!parse_rect(args["region"], region, reason)) {
			Dictionary fail_data;
			fail_data["param"] = "region";
			fail_data["reason"] = reason;
			return canvas_failure("invalid_params", "pixel region is invalid", fail_data);
		}
		if (region.position.x < 0 || region.position.y < 0 ||
				region.position.x + region.size.x > document->width ||
				region.position.y + region.size.y > document->height) {
			Dictionary fail_data;
			fail_data["param"] = "region";
			fail_data["width"] = document->width;
			fail_data["height"] = document->height;
			return canvas_failure("invalid_params", "pixel region is outside the canvas", fail_data);
		}
		if (int64_t(region.size.x) * int64_t(region.size.y) > CANVAS_MAX_PIXELS_READ) {
			Dictionary fail_data;
			fail_data["limit"] = CANVAS_MAX_PIXELS_READ;
			fail_data["count"] = int64_t(region.size.x) * int64_t(region.size.y);
			return canvas_failure("too_large", "pixel region is too large", fail_data);
		}
		Ref<Image> image = document->composite();
		Array pixels;
		for (int y = region.position.y; y < region.position.y + region.size.y; y++) {
			for (int x = region.position.x; x < region.position.x + region.size.x; x++) {
				Dictionary pixel;
				pixel["x"] = x;
				pixel["y"] = y;
				pixel["color"] = color_json(image->get_pixel(x, y));
				pixels.push_back(pixel);
			}
		}
		Dictionary data;
		data["action"] = action;
		data["handle"] = handle;
		put_rect(data, region);
		data["pixels"] = pixels;
		return ToolResult::success(data);
	}
	Dictionary data;
	data["action"] = action;
	return canvas_failure("invalid_params", "unknown canvas.inspect action", data);
}

ToolResult tool_canvas_export(ToolContext &p_ctx) {
	const Dictionary &args = p_ctx.args;
	Ref<CanvasDocument> document;
	int handle = 0;
	ToolResult failure;
	if (!resolve_document(p_ctx, args, document, handle, failure)) {
		return failure;
	}
	if (!args.has("path") || args["path"].get_type() != Variant::STRING || String(args["path"]).strip_edges().is_empty()) {
		Dictionary data;
		data["param"] = "path";
		data["expected"] = "res:// .png/.jpg/.jpeg/.webp path";
		return canvas_failure("invalid_params", "canvas.export needs a path", data);
	}
	Vector<String> extensions;
	extensions.push_back("png");
	extensions.push_back("jpg");
	extensions.push_back("jpeg");
	extensions.push_back("webp");
	String logical;
	String absolute;
	if (!check_save_path(p_ctx, String(args["path"]), extensions, logical, absolute, failure)) {
		return failure;
	}
	const bool overwrite = args.has("overwrite") && bool(args["overwrite"]);
	const bool exists = FileAccess::exists(absolute);
	if (exists && !overwrite) {
		Dictionary data;
		data["path"] = logical;
		data["exists"] = true;
		data["fix"] = "pass overwrite=true after confirming the replacement";
		return canvas_failure("precondition_failed", "file already exists", data);
	}
	Dictionary data;
	data["action"] = "export";
	data["handle"] = handle;
	data["path"] = logical;
	data["absolute_path"] = absolute;
	data["exists"] = exists;
	data["overwrite"] = overwrite;
	data["applied"] = false;
	data["dry_run"] = p_ctx.dry_run;
	data["undo_recorded"] = false;
	if (p_ctx.dry_run) {
		data["would_save"] = true;
		return ToolResult::success(data);
	}
	if (!p_ctx.confirmed) {
		data["confirm_request"] = vformat("write canvas file %s", logical);
		return canvas_failure("confirmation_required", "exporting a canvas file needs confirmation", data);
	}
	Ref<Image> image = document->composite();
	const String extension = logical.get_extension().to_lower();
	Error save_error = OK;
	if (extension == "png") {
		save_error = image->save_png(absolute);
	} else if (extension == "jpg" || extension == "jpeg") {
		Ref<Image> rgb;
		rgb.instantiate();
		rgb->copy_internals_from(image);
		rgb->convert(Image::FORMAT_RGB8);
		int quality = 85;
		if (args.has("quality") && !read_int_arg(args, "quality", quality, failure)) {
			return failure;
		}
		save_error = rgb->save_jpg(absolute, float(CLAMP(quality, 1, 100)) / 100.0f);
	} else if (extension == "webp") {
		int quality = 85;
		if (args.has("quality") && !read_int_arg(args, "quality", quality, failure)) {
			return failure;
		}
		save_error = image->save_webp(absolute, false, float(CLAMP(quality, 1, 100)) / 100.0f);
	}
	if (save_error != OK) {
		Dictionary fail_data;
		fail_data["path"] = logical;
		fail_data["error"] = int(save_error);
		return canvas_failure("write_failed", "canvas could not be saved", fail_data);
	}
	data["saved"] = true;
	data["applied"] = true;
	data["bytes"] = FileAccess::get_file_as_bytes(absolute).size();
	data["width"] = image->get_width();
	data["height"] = image->get_height();
	data["format"] = extension;
	// G294: a PNG exported after the editor's initial scan has no `.import`
	// sidecar, so a Sprite2D pointed at it draws nothing while every gameplay
	// check still passes (the G293 art run shipped 10 such sprites). Import it
	// synchronously here instead of hoping the model remembers a second tool.
	if (p_ctx.host != nullptr) {
		Vector<String> written;
		written.push_back(absolute);
		Array results;
		String import_error;
		const bool imported = p_ctx.host->get_import_queue().import_now(written, results, import_error);
		data["imported"] = imported;
		if (!imported) {
			data["import_error"] = import_error;
			data["fix"] = vformat(TTR("Asset was written but import failed: call resource.import_settings {action:\"import\", paths:[\"%s\"]} to retry"), logical);
		}
	}
	return ToolResult::success(data);
}

} // namespace agent


