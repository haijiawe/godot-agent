/**************************************************************************/
/*  editor_atmosphere.cpp                                                 */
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

#include "editor/themes/editor_atmosphere.h"

#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "editor/settings/editor_settings.h"
#include "scene/gui/color_rect.h"
#include "scene/resources/material.h"
#include "scene/resources/shader.h"
#include "scene/resources/style_box_flat.h"
#include "scene/resources/theme.h"

static const char *k_editor_atmosphere_shader = R"(
shader_type canvas_item;
render_mode unshaded;

uniform int style = 0;
uniform vec4 top_color : source_color = vec4(0.02, 0.03, 0.08, 1.0);
uniform vec4 bottom_color : source_color = vec4(0.07, 0.09, 0.18, 1.0);
uniform vec4 glow_color : source_color = vec4(0.45, 0.35, 1.0, 1.0);
uniform vec4 accent_color : source_color = vec4(0.65, 0.80, 1.0, 1.0);
uniform float aspect = 1.77;

float hash21(vec2 p) {
	p = fract(p * vec2(123.34, 456.21));
	p += dot(p, p + 45.32);
	return fract(p.x * p.y);
}

float noise2(vec2 p) {
	vec2 i = floor(p);
	vec2 f = fract(p);
	f = f * f * (3.0 - 2.0 * f);
	float a = hash21(i);
	float b = hash21(i + vec2(1.0, 0.0));
	float c = hash21(i + vec2(0.0, 1.0));
	float d = hash21(i + vec2(1.0, 1.0));
	return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

float fbm(vec2 p) {
	float value = 0.0;
	float amplitude = 0.55;
	for (int i = 0; i < 4; i++) {
		value += amplitude * noise2(p);
		p = p * 2.03 + vec2(13.7, 7.1);
		amplitude *= 0.48;
	}
	return value;
}

vec2 rotate2(vec2 p, float angle) {
	float c = cos(angle);
	float s = sin(angle);
	return vec2(c * p.x - s * p.y, s * p.x + c * p.y);
}

float star_layer(vec2 p, float scale, float density, float seed, float t) {
	vec2 grid = p * scale + seed;
	vec2 id = floor(grid);
	vec2 f = fract(grid) - 0.5;
	float h = hash21(id + seed);
	vec2 offset = vec2(hash21(id + vec2(1.7, 9.2)), hash21(id + vec2(8.3, 2.8))) - 0.5;
	float d = length(f - offset * 0.72);
	float core = smoothstep(0.055, 0.0, d);
	float halo = smoothstep(0.20, 0.0, d) * 0.24;
	float twinkle = 0.55 + 0.45 * sin(t * (0.55 + h * 2.6) + h * 6.283);
	float keep = step(1.0 - density, h);
	return (core + halo) * twinkle * keep;
}

float shooting_star(vec2 p, float t) {
	float cycle = 8.0;
	float local = fract(t / cycle);
	vec2 head = vec2(-0.18 + local * 1.72, 0.10 + local * 0.30);
	vec2 dir = normalize(vec2(1.0, 0.24));
	vec2 q = p - head;
	float along = dot(q, dir);
	float across = abs(dot(q, vec2(-dir.y, dir.x)));
	float tail = smoothstep(0.004, 0.0, across) * smoothstep(-0.24, 0.0, along) * smoothstep(0.015, -0.01, along);
	float head_glow = smoothstep(0.035, 0.0, length(q)) * 0.8;
	return (tail * 0.7 + head_glow) * smoothstep(0.0, 0.12, local) * smoothstep(1.0, 0.56, local);
}

float star_flare(vec2 p, vec2 center, float scale, float t) {
	vec2 d = p - center;
	float pulse = 0.65 + 0.35 * sin(t * 1.3 + center.x * 9.0);
	float core = exp(-length(d) * 58.0 / scale);
	float horizontal = exp(-abs(d.x) * 92.0 / scale) * exp(-abs(d.y) * 10.0 / scale);
	float vertical = exp(-abs(d.y) * 92.0 / scale) * exp(-abs(d.x) * 10.0 / scale);
	return (core + (horizontal + vertical) * 0.26) * pulse;
}

float aurora_band(vec2 p, float t, float seed) {
	float wobble = sin(p.x * 1.9 + t * 0.10 + seed * 4.0) * 0.060
			+ sin(p.x * 4.7 - t * 0.075 + seed * 2.0) * 0.024;
	float ridge = 0.18 + seed * 0.10 + wobble + p.y * 0.03;
	float band = exp(-abs(p.y - ridge) * 25.0);
	float curtain = smoothstep(0.30, 0.74, fbm(vec2(p.x * 2.4 + t * 0.03, seed * 7.0)));
	return band * curtain;
}

float galaxy_glow(vec2 p, float t) {
	vec2 q = p - vec2(aspect * 0.18, 0.24);
	q = rotate2(q, 0.55);
	float r = length(q);
	float angle = atan(q.y, q.x);
	float spiral = 0.5 + 0.5 * sin(r * 34.0 - angle * 3.0 + t * 0.12);
	float arms = smoothstep(0.55, 0.95, spiral) * smoothstep(0.55, 0.08, r);
	float core = exp(-r * 9.0);
	return core * 0.55 + arms * 0.35;
}

float ocean_bubbles(vec2 p, float t) {
	vec2 grid = vec2(p.x * 12.0, p.y * 7.0 + t * 0.38);
	vec2 id = floor(grid);
	vec2 f = fract(grid) - 0.5;
	float h = hash21(id);
	vec2 wobble = vec2(sin(t * 0.75 + h * 6.283) * 0.16, 0.0);
	float d = length((f - wobble) * vec2(1.0, 1.18));
	float radius = 0.055 + h * 0.10;
	float ring = smoothstep(radius, radius - 0.012, d) - smoothstep(radius * 0.66, radius * 0.54, d) * 0.58;
	return ring * step(0.90, h);
}

float caustic_web(vec2 p, float t) {
	float n = fbm(p * 2.1 + vec2(t * 0.04, -t * 0.02));
	float a = sin(p.x * 5.2 + n * 3.4 + t * 0.30);
	float b = sin(p.y * 6.8 - n * 2.6 - t * 0.24);
	return pow(max(0.0, 1.0 - abs(a + b) * 0.55), 10.0);
}

float plankton(vec2 p, float t) {
	vec2 grid = p * vec2(58.0, 36.0) + vec2(0.0, t * 0.55);
	vec2 id = floor(grid);
	vec2 f = fract(grid) - 0.5;
	float h = hash21(id + 4.7);
	float twinkle = 0.35 + 0.65 * (0.5 + 0.5 * sin(t * (0.8 + h * 2.2) + h * 6.283));
	return smoothstep(0.18, 0.0, length(f)) * twinkle * step(0.88, h);
}

float sakura_petals(vec2 p, float t) {
	vec2 grid = vec2(p.x * 7.0, p.y * 4.5 + t * 0.20);
	vec2 id = floor(grid);
	vec2 f = fract(grid) - 0.5;
	float h = hash21(id);
	float drift = sin(t * 0.55 + h * 6.283) * 0.28;
	vec2 q = rotate2(f - vec2(drift, 0.0), t * (0.35 + h * 0.35) + h * 6.283);
	float d = length(q * vec2(1.0, 2.25));
	float shape = smoothstep(0.068, 0.030, d);
	float vein = smoothstep(0.006, 0.0, abs(q.x)) * 0.24;
	return (shape - vein) * step(0.58, h);
}

float halftone(vec2 p, float scale) {
	vec2 g = fract(p * scale) - 0.5;
	return smoothstep(0.40, 0.16, length(g));
}

float speed_lines(vec2 p, float t) {
	vec2 focus = vec2(aspect * 0.20, 0.18);
	vec2 d = p - focus;
	float r = length(d);
	float a = atan(d.y, d.x);
	float lanes = pow(max(0.0, sin(a * 34.0 + sin(a * 4.0 + t * 0.15) * 1.6)), 26.0);
	float fade = smoothstep(0.10, 0.55, r) * smoothstep(1.55, 0.55, r);
	return lanes * fade;
}

void fragment() {
	vec2 uv = UV;
	vec2 p = vec2(uv.x * aspect, uv.y);
	float t = TIME;

	vec3 col = mix(top_color.rgb, bottom_color.rgb, smoothstep(0.0, 1.0, uv.y));
	col += glow_color.rgb * exp(-length(p - vec2(aspect * 0.80, 0.02)) * 3.2) * 0.075;
	col += accent_color.rgb * exp(-length(p - vec2(0.0, 0.15)) * 4.0) * 0.035;
	col *= 1.0 - 0.18 * smoothstep(0.55, 1.25, length((uv - 0.5) * vec2(1.2, 1.0)));

	if (style == 1) {
		float n1 = fbm(p * 1.2 + vec2(t * 0.010, 0.0));
		float n2 = fbm(p * 2.7 - vec2(t * 0.016, 0.035));
		float nebula = smoothstep(0.36, 0.88, n1) * 0.30 + smoothstep(0.44, 0.94, n2) * 0.16;
		col += mix(glow_color.rgb, accent_color.rgb, n2) * nebula;

		col += mix(accent_color.rgb, vec3(1.0, 0.42, 0.82), 0.35) * aurora_band(p, t, 0.0) * 0.11;
		col += mix(glow_color.rgb, vec3(0.35, 0.92, 1.0), 0.55) * aurora_band(p, t, 0.52) * 0.08;
		col += glow_color.rgb * galaxy_glow(p, t) * 0.42;

		float stars = 0.0;
		stars += star_layer(p, 24.0, 0.34, 1.0, t) * 1.2;
		stars += star_layer(p, 52.0, 0.26, 8.0, t) * 0.75;
		stars += star_layer(p, 96.0, 0.18, 19.0, t) * 0.44;
		col += stars * mix(vec3(1.0), accent_color.rgb, 0.42);
		col += accent_color.rgb * shooting_star(p, t) * 0.75;
		col += vec3(1.0, 0.72, 0.92) * shooting_star(p + vec2(0.42, 0.26), t * 0.83 + 4.0) * 0.35;

		col += vec3(0.92, 0.96, 1.0) * star_flare(p, vec2(aspect * 0.22, 0.19), 1.0, t) * 0.30;
		col += accent_color.rgb * star_flare(p, vec2(aspect * 0.74, 0.60), 0.8, t) * 0.22;
	} else if (style == 2) {
		float n = fbm(p * 2.0 + vec2(t * 0.05, -t * 0.02));
		float web = caustic_web(p, t);
		col += accent_color.rgb * web * 0.18 * smoothstep(0.0, 0.65, uv.y);

		float shafts = pow(max(0.0, sin(p.x * 8.0 + n * 2.8 - t * 0.09)), 14.0);
		col += glow_color.rgb * shafts * (1.0 - uv.y) * 0.12;
		col += accent_color.rgb * ocean_bubbles(p, t) * 0.28;
		col += vec3(0.55, 1.0, 0.92) * plankton(p, t) * 0.20;

		float surface = smoothstep(0.09, 0.0, uv.y) * (0.55 + 0.45 * sin(p.x * 4.5 + t * 0.8));
		col += accent_color.rgb * surface * 0.055;

		float current = sin(p.x * 3.0 + p.y * 7.0 + n * 4.2 + t * 0.32);
		col += glow_color.rgb * pow(max(0.0, 1.0 - abs(current)), 12.0) * 0.035 * smoothstep(0.15, 1.0, uv.y);

		float wave = sin(p.x * 4.6 + t * 0.55 + sin(p.x * 2.2 - t * 0.25) * 1.3);
		float wave_line = smoothstep(0.016, 0.0, abs(uv.y - (0.90 + wave * 0.007)));
		col += accent_color.rgb * wave_line * 0.09;
	} else if (style == 3) {
		float n = fbm(p * 1.6 + vec2(t * 0.012, 0.0));
		col += glow_color.rgb * smoothstep(0.35, 0.90, n) * 0.14;

		float diag = sin((p.x * 0.85 + p.y * 1.35) * 5.0 + t * 0.06);
		col += mix(glow_color.rgb, accent_color.rgb, 0.55) * smoothstep(0.86, 0.98, diag) * 0.055;

		float ht = halftone(p + vec2(t * 0.008, 0.0), 82.0);
		float ht_mask = smoothstep(0.55, 1.10, length(uv - vec2(0.82, 0.18))) * 0.55
				+ smoothstep(0.30, 0.95, length(uv - vec2(0.12, 0.84))) * 0.45;
		col += accent_color.rgb * ht * ht_mask * 0.10;

		col += mix(accent_color.rgb, vec3(1.0), 0.35) * speed_lines(p, t) * 0.12;
		col += accent_color.rgb * star_layer(p, 58.0, 0.20, 7.0, t) * 0.38;
		col += vec3(1.0, 0.92, 0.96) * star_layer(p, 94.0, 0.14, 21.0, t) * 0.22;
		col += vec3(1.0, 0.42, 0.70) * sakura_petals(p, t) * 0.52;

		col += accent_color.rgb * star_flare(p, vec2(aspect * 0.18, 0.25), 0.85, t) * 0.30;
		col += glow_color.rgb * star_flare(p, vec2(aspect * 0.70, 0.16), 0.70, t) * 0.22;
	}

	// Dither to keep the large gradients from banding on 8-bit displays.
	col += (hash21(FRAGCOORD.xy) - 0.5) / 255.0;
	COLOR = vec4(col, 1.0);
}
)";


String EditorAtmosphere::normalize_style(const String &p_style) {
	const String value = p_style.strip_edges().to_lower().replace(" ", "_").replace("-", "_");
	if (value == "starry" || value == "starry_night" || value == "star") {
		return "starry";
	}
	if (value == "ocean" || value == "deep_ocean" || value == "sea") {
		return "ocean";
	}
	if (value == "sakura" || value == "sakura_night" || value == "cherry") {
		return "sakura";
	}
	return "graphite";
}

String EditorAtmosphere::current_style() {
	if (OS::get_singleton() != nullptr) {
		const String env_style = OS::get_singleton()->get_environment("AGENT_UI_THEME");
		if (!env_style.is_empty()) {
			return normalize_style(env_style);
		}
		const List<String> args = OS::get_singleton()->get_cmdline_user_args();
		for (const String &arg : args) {
			if (arg.begins_with("--agent-ui-theme=")) {
				return normalize_style(arg.get_slice("=", 1));
			}
		}
	}

	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings != nullptr) {
		// The global setting is authoritative. The old agent-only key is kept as
		// a migration path so existing users do not lose their chosen theme.
		const String global_style = normalize_style(String(settings->get_setting("interface/theme/atmosphere")));
		if (global_style != "graphite") {
			return global_style;
		}
		if (settings->has_setting("agent/ui/theme")) {
			return normalize_style(String(settings->get_setting("agent/ui/theme")));
		}
	}
	return "graphite";
}

String EditorAtmosphere::display_name(const String &p_style) {
	const String style = normalize_style(p_style);
	if (style == "starry") {
		return "Starry Night";
	}
	if (style == "ocean") {
		return "Deep Ocean";
	}
	if (style == "sakura") {
		return "Sakura Night";
	}
	return "Graphite";
}

EditorAtmosphere::Palette EditorAtmosphere::get_palette(const String &p_style) {
	const String style = normalize_style(p_style);
	Palette palette;
	if (style == "starry") {
		palette.top = Color(0.008f, 0.010f, 0.045f);
		palette.bottom = Color(0.035f, 0.028f, 0.125f);
		palette.glow = Color(0.55f, 0.32f, 1.0f);
		palette.accent = Color(0.55f, 0.90f, 1.0f);
		palette.surface = Color(0.030f, 0.040f, 0.100f);
		palette.surface_alt = Color(0.060f, 0.070f, 0.160f);
		palette.border = Color(0.28f, 0.38f, 0.78f);
	} else if (style == "ocean") {
		palette.top = Color(0.002f, 0.018f, 0.030f);
		palette.bottom = Color(0.010f, 0.105f, 0.115f);
		palette.glow = Color(0.0f, 0.85f, 0.78f);
		palette.accent = Color(0.45f, 1.0f, 0.90f);
		palette.surface = Color(0.020f, 0.072f, 0.085f);
		palette.surface_alt = Color(0.035f, 0.120f, 0.130f);
		palette.border = Color(0.12f, 0.48f, 0.48f);
	} else if (style == "sakura") {
		palette.top = Color(0.055f, 0.020f, 0.085f);
		palette.bottom = Color(0.150f, 0.040f, 0.180f);
		palette.glow = Color(0.30f, 0.90f, 1.0f);
		palette.accent = Color(1.0f, 0.45f, 0.75f);
		palette.surface = Color(0.080f, 0.028f, 0.110f);
		palette.surface_alt = Color(0.120f, 0.045f, 0.150f);
		palette.border = Color(0.50f, 0.24f, 0.55f);
	} else {
		palette.top = Color(0.10f, 0.10f, 0.10f);
		palette.bottom = Color(0.10f, 0.10f, 0.10f);
		palette.glow = Color(0.34f, 0.62f, 1.0f);
		palette.accent = Color(0.34f, 0.62f, 1.0f);
		palette.surface = Color(0.14f, 0.14f, 0.14f);
		palette.surface_alt = Color(0.18f, 0.18f, 0.18f);
		palette.border = Color(0.30f, 0.30f, 0.30f);
	}
	return palette;
}

void EditorAtmosphere::_update_aspect() {
	const float new_aspect = get_size().y > 0.0f ? get_size().x / get_size().y : 1.77f;
	if (Math::is_equal_approx(new_aspect, last_aspect)) {
		return;
	}
	last_aspect = new_aspect;
	if (material.is_valid()) {
		material->set_shader_parameter("aspect", new_aspect);
	}
}

EditorAtmosphere::EditorAtmosphere() {
	set_name("EditorAtmosphere");
	set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	set_clip_contents(true);

	backdrop = memnew(ColorRect);
	backdrop->set_name("Backdrop");
	backdrop->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	backdrop->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	backdrop->set_color(Color(1, 1, 1, 1));
	add_child(backdrop);

	Ref<Shader> shader;
	shader.instantiate();
	shader->set_code(k_editor_atmosphere_shader);

	material.instantiate();
	material->set_shader(shader);
	backdrop->set_material(material);

	set_style("graphite");
	connect("resized", callable_mp(this, &EditorAtmosphere::_update_aspect));
}

void EditorAtmosphere::set_style(const String &p_style) {
	const String next_style = normalize_style(p_style);
	style_id = next_style;
	const bool enabled = next_style != "graphite";
	set_visible(enabled);
	if (!enabled) {
		return;
	}

	const Palette palette = get_palette(next_style);
	material->set_shader_parameter("style", next_style == "starry" ? 1 : (next_style == "ocean" ? 2 : 3));
	material->set_shader_parameter("top_color", palette.top);
	material->set_shader_parameter("bottom_color", palette.bottom);
	material->set_shader_parameter("glow_color", palette.glow);
	material->set_shader_parameter("accent_color", palette.accent);
	_update_aspect();
}

void EditorAtmosphere::apply_to_theme(const Ref<Theme> &p_theme, const String &p_style) {
	if (p_theme.is_null()) {
		return;
	}
	const String style = normalize_style(p_style);
	if (style == "graphite") {
		return;
	}

	// Light themes need a different contrast strategy. Keep their readability
	// untouched rather than applying a dark glass layer over them.
	if (p_theme->has_color(SNAME("background"), SNAME("Editor"))) {
		const Color editor_bg = p_theme->get_color(SNAME("background"), SNAME("Editor"));
		if (editor_bg.get_luminance() > 0.55f) {
			return;
		}
	}

	const Palette palette = get_palette(style);
	Ref<StyleBoxFlat> base_style = p_theme->get_stylebox(SNAME("Background"), SNAME("EditorStyles"));
	const float base_lum = base_style.is_valid() ? MAX(base_style->get_bg_color().get_luminance(), 0.01f) : 0.10f;

	List<StringName> types;
	p_theme->get_stylebox_type_list(&types);
	for (const StringName &type : types) {
		List<StringName> names;
		p_theme->get_stylebox_list(type, &names);
		for (const StringName &name : names) {
			Ref<StyleBoxFlat> flat = p_theme->get_stylebox(name, type);
			if (flat.is_null()) {
				continue;
			}
			const Color bg = flat->get_bg_color();
			const String type_name = String(type);
			const String style_name = String(name);
			const bool list_selected = (type_name == "Tree" || type_name == "ItemList") &&
					style_name.begins_with("selected");
			const bool bottom_tab = type_name == "BottomPanel" &&
					(style_name == "tab_selected" || style_name == "tab_hovered" || style_name == "pressed");
			const bool menu_hover = (type_name == "MenuButton" || type_name == "PopupMenu") &&
					(style_name == "hover" || style_name == "pressed");
			const bool tab_active = type_name.contains("Tab") &&
					(style_name == "tab_selected" || style_name == "tab_hovered" || style_name == "button_pressed");

			if (list_selected) {
				// A neutral gray row was the last obvious "default theme" remnant
				// in the scene tree and item lists. Keep it dark enough for white
				// text, but let the selected row carry the scene accent.
				Color tinted = palette.surface.lerp(palette.accent, 0.24f);
				tinted.a = 0.92f;
				flat->set_bg_color(tinted);
				flat->set_border_color(Color(palette.accent.r, palette.accent.g, palette.accent.b, 0.32f));
				continue;
			}

			if (bottom_tab) {
				// Bottom-panel tabs use their own style type, so they need the
				// same treatment as dock tabs rather than falling through as a
				// semantic fill.
				const bool selected_tab = style_name == "tab_selected";
				Color tinted = palette.surface.lerp(palette.accent, selected_tab ? 0.26f : 0.12f);
				tinted.a = selected_tab ? 0.94f : 0.82f;
				flat->set_bg_color(tinted);
				flat->set_border_color(Color(palette.accent.r, palette.accent.g, palette.accent.b,
						selected_tab ? 0.46f : 0.24f));
				continue;
			}

			if (menu_hover) {
				// Menu items live on the top bar and in popups; without this they
				// stay default gray even though the shell around them is themed.
				const bool pressed = style_name == "pressed";
				const float amount = pressed ? 0.24f : 0.16f;
				Color tinted = palette.surface.lerp(palette.accent, amount);
				tinted.a = pressed ? 0.28f : 0.20f;
				flat->set_bg_color(tinted);
				flat->set_border_color(Color(palette.accent.r, palette.accent.g, palette.accent.b, 0.24f));
				continue;
			}

			if (tab_active) {
				// Active tabs are the clearest orientation cue in a dense editor.
				// Tint them with the scene accent while keeping the text contrast
				// intact, instead of leaving one default-blue tab in every dock.
				// Their source stylebox is often transparent, so set an absolute
				// alpha rather than scaling the (zero) source alpha.
				const bool selected_tab = style_name == "tab_selected" || style_name == "button_pressed";
				const float amount = selected_tab ? 0.30f : 0.14f;
				Color tinted = palette.surface.lerp(palette.accent, amount);
				tinted.a = selected_tab ? 0.94f : 0.84f;
				flat->set_bg_color(tinted);
				flat->set_border_color(Color(palette.accent.r, palette.accent.g, palette.accent.b,
						selected_tab ? 0.52f : 0.28f));
				continue;
			}

			if (bg.a < 0.02f || bg.get_luminance() > 0.72f) {
				continue;
			}

			const bool text_surface = type_name == "TextEdit" || type_name == "CodeEdit" ||
					type_name == "LineEdit" || type_name == "Tree" || type_name == "ItemList" ||
					type_name == "RichTextLabel";
			const bool popup_surface = type_name.contains("Popup") || type_name == "AcceptDialog" ||
					type_name == "Window" || type_name == "TooltipPanel";
			const bool accent_surface = style_name.contains("selected") || style_name.contains("pressed") ||
					style_name.contains("hover") || style_name.contains("focus") ||
					style_name.contains("cursor") || style_name.contains("progress");
			const bool semantic_fill = type_name == "ProgressBar" || type_name.contains("Slider");

			if (!accent_surface && !semantic_fill) {
				const float delta = (bg.get_luminance() - base_lum) * 0.78f;
				const float target_lum = CLAMP(palette.surface.get_luminance() + delta, 0.018f, 0.24f);
				Color tinted = palette.surface * (target_lum / MAX(palette.surface.get_luminance(), 0.001f));
				tinted.a = bg.a * (text_surface ? 0.87f : (popup_surface ? 0.97f : 0.68f));
				flat->set_bg_color(tinted);
			}

			const Color border = flat->get_border_color();
			if (border.a > 0.0f && border.get_s() < 0.18f) {
				flat->set_border_color(Color(palette.accent.r, palette.accent.g, palette.accent.b,
						MIN(0.34f, border.a)));
			}
		}
	}

	// Text colors are separate from styleboxes. Keep the top menu and bottom
	// panel tabs legible while letting their hover/selected states share the
	// same accent as the rest of the shell.
	p_theme->set_color("font_hover_color", "MenuButton", palette.accent.lightened(0.24f));
	p_theme->set_color("font_pressed_color", "MenuButton", palette.accent.lightened(0.32f));
	p_theme->set_color("font_hover_color", "PopupMenu", palette.accent.lightened(0.24f));
	p_theme->set_color("font_hovered_color", "BottomPanel", palette.accent.lightened(0.20f));
	p_theme->set_color("font_selected_color", "BottomPanel", palette.accent.lightened(0.30f));
}
