#include "resource/image_value_util.h"

#include "core/core_bind.h"
#include "core/math/math_funcs.h"

namespace agent {

bool read_number(const Variant &p_value, double &r_out) {
	if (p_value.get_type() == Variant::INT) {
		r_out = double(int64_t(p_value));
		return true;
	}
	if (p_value.get_type() == Variant::FLOAT) {
		r_out = double(p_value);
		return Math::is_finite(r_out);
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

void blend_pixel(const Ref<Image> &p_image, int p_x, int p_y, const Color &p_color) {
	if (p_x < 0 || p_y < 0 || p_x >= p_image->get_width() || p_y >= p_image->get_height()) {
		return;
	}
	p_image->set_pixel(p_x, p_y, p_image->get_pixel(p_x, p_y).blend(p_color));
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
			blend_pixel(p_image, x, y, color);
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
			blend_pixel(p_image, x, y, p_color);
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
				blend_pixel(p_image, x, y, p_color);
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
				blend_pixel(p_image, x, y, p_color);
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

Dictionary image_preview_json(const Ref<Image> &p_image, int p_max_size) {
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

void attach_image_preview(const Dictionary &p_args, const Ref<Image> &p_image, Dictionary &r_data) {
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
	r_data["preview"] = image_preview_json(p_image, max_size);
	r_data["preview_mime"] = "image/png";
}

} // namespace agent