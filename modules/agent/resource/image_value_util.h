#pragma once

#include "core/io/image.h"
#include "core/math/color.h"
#include "core/math/rect2i.h"
#include "core/math/vector2.h"
#include "core/math/vector3.h"
#include "core/string/ustring.h"
#include "core/variant/variant.h"

namespace agent {

bool read_number(const Variant &p_value, double &r_out);
bool parse_color(const Variant &p_value, Color &r_out, String &r_reason);
String color_hex(const Color &p_color);
Dictionary color_json(const Color &p_color);
bool parse_rect(const Variant &p_value, Rect2i &r_rect, String &r_reason);
bool parse_vec2(const Variant &p_value, Vector2 &r_out, String &r_reason);
bool parse_vec3(const Variant &p_value, Vector3 &r_out, String &r_reason);

void blend_pixel(const Ref<Image> &p_image, int p_x, int p_y, const Color &p_color);
void draw_disk(const Ref<Image> &p_image, const Vector2 &p_center, float p_radius, const Color &p_color);
void draw_line(const Ref<Image> &p_image, const Vector2 &p_from, const Vector2 &p_to, float p_radius, const Color &p_color);
void fill_rect(const Ref<Image> &p_image, const Rect2i &p_rect, const Color &p_color);
void draw_polyline(const Ref<Image> &p_image, const Vector<Vector2> &p_points, float p_radius, const Color &p_color,
		bool p_closed);
void fill_polygon(const Ref<Image> &p_image, const Vector<Vector2> &p_points, const Color &p_color);
void fill_ellipse(const Ref<Image> &p_image, const Rect2i &p_rect, const Color &p_color);
void draw_ellipse(const Ref<Image> &p_image, const Rect2i &p_rect, float p_radius, const Color &p_color);
Dictionary image_preview_json(const Ref<Image> &p_image, int p_max_size);
void attach_image_preview(const Dictionary &p_args, const Ref<Image> &p_image, Dictionary &r_data);

} // namespace agent