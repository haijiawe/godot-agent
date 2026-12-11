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

// A hard-edged ellipse used to assemble the whale and other silhouette shapes.
float solid_ellipse(vec2 p, vec2 center, vec2 radius, float softness) {
	vec2 q = (p - center) / max(radius, vec2(0.0001));
	float d = length(q);
	return 1.0 - smoothstep(1.0 - softness, 1.0, d);
}

// One large, deliberately readable whale. The editor background is mostly seen
// through gaps between docks, so a detailed illustration would be wasted; a
// bold silhouette with a lit back reads instantly at this scale.
float whale_silhouette(vec2 p, vec2 center, float scale, float facing) {
	vec2 q = (p - center) / scale;
	q.x *= facing;

	float body = solid_ellipse(q, vec2(0.02, 0.0), vec2(0.40, 0.105), 0.055);
	body = max(body, solid_ellipse(q, vec2(0.34, 0.005), vec2(0.16, 0.090), 0.050));
	body = max(body, solid_ellipse(q, vec2(0.46, -0.012), vec2(0.070, 0.048), 0.060));
	body = max(body, solid_ellipse(q, vec2(-0.40, 0.0), vec2(0.11, 0.042), 0.050));

	vec2 tail_a = rotate2(q - vec2(-0.51, 0.070), -0.86);
	vec2 tail_b = rotate2(q - vec2(-0.51, -0.070), 0.86);
	body = max(body, solid_ellipse(tail_a, vec2(0.0), vec2(0.155, 0.032), 0.060));
	body = max(body, solid_ellipse(tail_b, vec2(0.0), vec2(0.155, 0.032), 0.060));

	vec2 fin = rotate2(q - vec2(0.10, -0.085), -0.58);
	body = max(body, solid_ellipse(fin, vec2(0.0), vec2(0.145, 0.026), 0.060));

	vec2 dorsal = rotate2(q - vec2(-0.10, 0.095), 0.38);
	body = max(body, solid_ellipse(dorsal, vec2(0.0), vec2(0.075, 0.025), 0.060));
	return body;
}

float bubble_stream(vec2 p, float x, float t, float seed) {
	float bubbles = 0.0;
	for (int i = 0; i < 9; i++) {
		float fi = float(i);
		float cycle = fract(seed + fi * 0.137 - t * 0.034);
		vec2 c = vec2(x + sin(t * 0.62 + seed * 8.0 + fi * 1.7) * 0.011,
				1.08 - cycle * 1.16);
		float radius = 0.0032 + hash21(vec2(seed, fi)) * 0.0060;
		float d = length((p - c) * vec2(1.0, 1.18));
		float outer = 1.0 - smoothstep(radius * 0.70, radius, d);
		float inner = 1.0 - smoothstep(radius * 0.16, radius * 0.42, d);
		bubbles += max(outer - inner, 0.0) * (0.55 + 0.45 * sin(t * 1.4 + fi + seed * 9.0));
	}
	return bubbles;
}

float jellyfish(vec2 p, vec2 center, float scale, float t) {
	vec2 q = (p - center) / scale;
	float d = length(q * vec2(1.0, 1.42));
	float bell = (1.0 - smoothstep(0.90, 1.0, d)) * step(q.y, 0.0);
	float rim = (1.0 - smoothstep(0.045, 0.11, abs(d - 0.96))) * step(q.y, -0.02);

	float tentacles = 0.0;
	for (int i = 0; i < 5; i++) {
		float fi = float(i);
		float yy = max(q.y, 0.0);
		float xx = (fi - 2.0) * 0.22 + sin(t * 0.82 + fi * 1.4 + yy * 2.4) * 0.075;
		float width = 0.026;
		tentacles += (1.0 - smoothstep(width, width * 2.8, abs(q.x - xx))) *
				step(0.0, q.y) * (1.0 - smoothstep(0.55, 1.28, q.y));
	}
	return bell * 0.55 + rim * 0.42 + tentacles * 0.22;
}

float comic_burst(vec2 p, vec2 focus, float t) {
	vec2 d = p - focus;
	float r = length(d);
	float a = atan(d.y, d.x);
	float wedges = pow(max(0.0, sin(a * 22.0 + sin(a * 5.0 + t * 0.12) * 1.1)), 9.0);
	return wedges * smoothstep(0.02, 0.16, r) * (1.0 - smoothstep(0.42, 1.15, r));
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
		// Deep water: a bright, living surface above a cobalt abyss. The old
		// version was a teal fog; this one has a readable horizon, god rays,
		// rising bubble columns and a whale silhouette so it reads as ocean
		// before the user parses a single UI label.
		vec3 water_top = top_color.rgb;
		vec3 water_mid = mix(top_color.rgb, glow_color.rgb, 0.20);
		vec3 water_deep = bottom_color.rgb;
		col = mix(water_top, water_mid, smoothstep(0.02, 0.42, uv.y));
		col = mix(col, water_deep, smoothstep(0.30, 1.0, uv.y));

		float surface_y = 0.100 + sin(p.x * 2.8 + t * 0.72) * 0.005
				+ sin(p.x * 7.0 - t * 0.90) * 0.002;
		float surface = 1.0 - smoothstep(0.0, 0.0028, abs(uv.y - surface_y));
		col += vec3(0.66, 1.0, 1.0) * surface * 0.30;
		col += accent_color.rgb * (1.0 - smoothstep(0.0, 0.17, uv.y)) * 0.055;

		float foam_noise = fbm(vec2(p.x * 8.0, t * 0.18));
		float foam = surface * smoothstep(0.40, 0.86, foam_noise);
		col += vec3(0.90, 1.0, 1.0) * foam * 0.26;

		float caustic_a = caustic_web(p * 1.45 + vec2(0.0, t * 0.02), t * 1.15);
		float caustic_b = caustic_web(rotate2(p, 0.40) * 1.03 + 3.7, t * 0.80);
		col += mix(accent_color.rgb, vec3(0.55, 1.0, 0.92), 0.45)
				* (caustic_a * 0.24 + caustic_b * 0.13)
				* smoothstep(0.05, 0.60, uv.y);

		float shafts = 0.0;
		for (int i = 0; i < 5; i++) {
			float fi = float(i);
			float sx = aspect * (0.07 + fi * 0.21) + sin(t * 0.10 + fi * 1.9) * 0.055;
			float width = 0.028 + fi * 0.010;
			float d = abs(p.x - sx - (p.y - 0.10) * 0.34);
			shafts += (1.0 - smoothstep(width * 0.18, width, d))
					* smoothstep(0.95, 0.12, p.y)
					* (0.65 + 0.35 * sin(t * 0.28 + fi * 2.0));
		}
		col += mix(glow_color.rgb, vec3(0.55, 0.95, 1.0), 0.60) * shafts * 0.038;

		col += vec3(0.72, 0.98, 1.0)
				* (bubble_stream(p, 0.13, t, 0.13)
						+ bubble_stream(p, 0.50, t, 0.47)
						+ bubble_stream(p, 0.84, t, 0.81))
				* 0.28;
		col += accent_color.rgb * star_layer(p * 0.9, 54.0, 0.10, 4.0, t) * 0.24;

		vec2 whale_center = vec2(aspect * (0.66 + 0.025 * sin(t * 0.045)),
				0.245 + 0.012 * sin(t * 0.09));
		float whale = whale_silhouette(p, whale_center, 1.05, -1.0);
		float whale_back = whale_silhouette(p - vec2(0.0, 0.006), whale_center, 1.05, -1.0);
		vec3 whale_body = mix(vec3(0.003, 0.038, 0.075), glow_color.rgb * 0.14, 0.38);
		col = mix(col, whale_body, whale * 0.68);
		col += accent_color.rgb * max(whale - whale_back, 0.0) * 0.34;
		// A single cyan eye turns the dark back into a readable animal instead
		// of an anonymous hill when only the strip above the docks is visible.
		vec2 eye_center = whale_center + vec2(-0.365, -0.015);
		float eye = solid_ellipse(p, eye_center, vec2(0.009, 0.009), 0.25);
		col += vec3(0.72, 1.0, 1.0) * eye * 0.70;

		col += mix(glow_color.rgb, vec3(0.75, 1.0, 1.0), 0.55)
				* jellyfish(p, vec2(aspect * 0.22, 0.36 + 0.015 * sin(t * 0.35)), 0.13, t) * 0.34;
		col += mix(accent_color.rgb, vec3(0.90, 1.0, 1.0), 0.60)
				* jellyfish(p, vec2(aspect * 0.78, 0.60 + 0.012 * sin(t * 0.42 + 2.0)), 0.09, t) * 0.22;

		// A small school gives scale to the open water and makes the upper half
		// move even when the whale is behind a dock.
		for (int i = 0; i < 7; i++) {
			float fi = float(i);
			vec2 fish_center = vec2(
					aspect * (0.20 + fi * 0.070) + sin(t * 0.12 + fi * 1.3) * 0.030,
					0.50 + sin(fi * 1.7) * 0.035 + sin(t * 0.30 + fi) * 0.008);
			vec2 fish_q = rotate2(p - fish_center, 0.12 + sin(fi) * 0.10);
			float body = solid_ellipse(fish_q, vec2(0.0), vec2(0.026, 0.0075), 0.22);
			float tail = solid_ellipse(fish_q, vec2(-0.030, 0.0), vec2(0.010, 0.0045), 0.18);
			col += accent_color.rgb * max(body, tail) * 0.16;
		}

		for (int band = 0; band < 3; band++) {
			float fi = float(band);
			float base = 0.900 + fi * 0.026;
			float wave_y = base + sin(p.x * (3.2 + fi * 0.7) + t * (0.60 + fi * 0.14) + fi * 1.7)
					* (0.006 + fi * 0.003);
			float crest = 1.0 - smoothstep(0.0, 0.0024, abs(uv.y - wave_y));
			col += mix(accent_color.rgb, vec3(0.70, 1.0, 1.0), 0.50) * crest * (0.12 - fi * 0.025);
			float fill = step(wave_y, uv.y);
			col = mix(col, mix(bottom_color.rgb, glow_color.rgb, 0.08 - fi * 0.02),
					fill * (0.11 - fi * 0.025));
		}
	} else if (style == 3) {
		// Anime key art: ink-black panels, cyan/magenta misregistration, a
		// harsh diagonal panel cut, screentone and a comic burst. This is
		// intentionally a graphic language, not a purple recolor of the sky.
		col = mix(top_color.rgb, bottom_color.rgb, smoothstep(0.0, 1.0, pow(uv.y, 0.82)));
		col += glow_color.rgb * exp(-length((p - vec2(aspect * 0.88, 0.86)) * vec2(1.0, 1.1)) * 2.3) * 0.13;
		col += accent_color.rgb * exp(-length((p - vec2(aspect * 0.10, 0.05)) * vec2(1.2, 1.0)) * 3.0) * 0.07;

		float cut_a = p.y - (0.155 + p.x * 0.17);
		float cut_b = p.y - (0.540 - p.x * 0.10);
		float ink_a = 1.0 - smoothstep(0.0, 0.006, abs(cut_a));
		float ink_b = 1.0 - smoothstep(0.0, 0.005, abs(cut_b));
		col = mix(col, vec3(0.006, 0.004, 0.015), ink_a * 0.55 + ink_b * 0.35);
		col += glow_color.rgb * (1.0 - smoothstep(0.0, 0.0025, abs(cut_a - 0.014))) * 0.22;
		col += accent_color.rgb * (1.0 - smoothstep(0.0, 0.0022, abs(cut_b - 0.012))) * 0.12;
		col = mix(col, col * 0.72, step(0.0, cut_a) * 0.35);

		float ht = halftone(p + vec2(t * 0.006, 0.0), 108.0);
		float ht_mask = smoothstep(0.62, 0.05, length((uv - vec2(0.23, 0.26)) * vec2(1.15, 1.0)))
				+ 0.70 * smoothstep(0.58, 0.05, length((uv - vec2(0.78, 0.72)) * vec2(1.0, 1.2)));
		col += mix(glow_color.rgb, accent_color.rgb, 0.38) * ht * min(ht_mask, 1.0) * 0.075;

		col += mix(glow_color.rgb, vec3(1.0), 0.40) * speed_lines(p, t) * 0.16;
		col += accent_color.rgb * speed_lines(p + vec2(1.4, -0.4), t * 0.80 + 3.0) * 0.08;
		col += mix(glow_color.rgb, vec3(1.0), 0.55)
				* comic_burst(p, vec2(aspect * 0.80, 0.10), t) * 0.14;

		col += accent_color.rgb * star_layer(p, 58.0, 0.22, 7.0, t) * 0.40;
		col += vec3(1.0, 0.92, 0.98) * star_layer(p, 94.0, 0.16, 21.0, t) * 0.26;
		col += mix(vec3(1.0, 0.45, 0.72), vec3(1.0), 0.28) * sakura_petals(p, t) * 0.58;

		col += accent_color.rgb * star_flare(p, vec2(aspect * 0.18, 0.22), 0.90, t) * 0.34;
		col += glow_color.rgb * star_flare(p, vec2(aspect * 0.72, 0.16), 0.75, t) * 0.28;

		float streak = pow(max(0.0, sin(p.y * 46.0 - t * 0.22)), 36.0)
				* smoothstep(0.20, 0.90, sin(p.x * 2.4 + t * 0.50));
		col += accent_color.rgb * streak * 0.030;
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
		// Sunlit cobalt surface falling into an ink-blue trench. The previous
		// palette was almost green-black, which read as fog rather than water.
		palette.top = Color(0.035f, 0.300f, 0.430f);
		palette.bottom = Color(0.003f, 0.025f, 0.060f);
		palette.glow = Color(0.00f, 0.78f, 0.92f);
		palette.accent = Color(0.48f, 0.98f, 1.0f);
		palette.surface = Color(0.012f, 0.095f, 0.145f);
		palette.surface_alt = Color(0.030f, 0.180f, 0.235f);
		palette.border = Color(0.10f, 0.48f, 0.60f);
	} else if (style == "sakura") {
		// Ink-black manga paper with electric cyan and hot magenta. Keep the
		// surfaces genuinely dark so the neon graphic layer can stay loud.
		palette.top = Color(0.010f, 0.008f, 0.030f);
		palette.bottom = Color(0.090f, 0.012f, 0.070f);
		palette.glow = Color(1.0f, 0.12f, 0.52f);
		palette.accent = Color(0.10f, 0.90f, 1.0f);
		palette.surface = Color(0.035f, 0.028f, 0.090f);
		palette.surface_alt = Color(0.090f, 0.045f, 0.150f);
		palette.border = Color(0.38f, 0.16f, 0.46f);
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
	const bool ocean = style == "ocean";
	const bool anime = style == "sakura";
	const Color ui_accent = anime ? palette.glow : palette.accent;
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
			const bool panel_like = type_name == "Panel" || type_name == "PanelContainer" ||
					type_name.contains("Tab") || type_name == "Button" || type_name == "MenuButton" ||
					type_name == "LineEdit" || type_name == "TextEdit" || type_name == "CodeEdit" ||
					type_name == "Tree" || type_name == "ItemList" || type_name == "PopupPanel" ||
					type_name == "PopupMenu" || type_name == "Window" || type_name == "AcceptDialog" ||
					type_name == "TooltipPanel" || type_name == "BottomPanel" || type_name == "SpinBox" ||
					type_name == "OptionButton" || type_name == "CheckBox" || type_name == "CheckButton";

			if (panel_like && (ocean || anime)) {
				// Ocean is glassy and soft; anime is deliberately cut from
				// paper with square corners. Shape is now part of the theme,
				// not just a hue shift.
				flat->set_corner_radius_all(anime ? 0 : 10);
			}

			if (list_selected) {
				// A neutral gray row was the last obvious "default theme" remnant
				// in the scene tree and item lists. Keep it dark enough for white
				// text, but let the selected row carry the scene accent.
				const Color selection = anime ? palette.glow : palette.accent;
				Color tinted = palette.surface.lerp(selection, anime ? 0.38f : 0.24f);
				tinted.a = 0.94f;
				flat->set_bg_color(tinted);
				flat->set_border_color(Color(selection.r, selection.g, selection.b, anime ? 0.72f : 0.34f));
				continue;
			}

			if (bottom_tab) {
				// Bottom-panel tabs use their own style type, so they need the
				// same treatment as dock tabs rather than falling through as a
				// semantic fill.
				const bool selected_tab = style_name == "tab_selected";
				const Color selection = anime ? palette.glow : palette.accent;
				Color tinted = palette.surface.lerp(selection, selected_tab ? (anime ? 0.58f : 0.30f) : 0.12f);
				tinted.a = selected_tab ? 0.96f : 0.84f;
				flat->set_bg_color(tinted);
				flat->set_border_color(Color(selection.r, selection.g, selection.b,
						selected_tab ? 0.72f : 0.28f));
				continue;
			}

			if (menu_hover) {
				// Menu items live on the top bar and in popups; without this they
				// stay default gray even though the shell around them is themed.
				const bool pressed = style_name == "pressed";
				const float amount = pressed ? 0.32f : 0.20f;
				Color tinted = palette.surface.lerp(ui_accent, amount);
				tinted.a = pressed ? 0.38f : 0.28f;
				flat->set_bg_color(tinted);
				flat->set_border_color(Color(ui_accent.r, ui_accent.g, ui_accent.b, 0.42f));
				continue;
			}

			if (tab_active) {
				// Active tabs are the clearest orientation cue in a dense editor.
				// Tint them with the scene accent while keeping the text contrast
				// intact, instead of leaving one default-blue tab in every dock.
				// Their source stylebox is often transparent, so set an absolute
				// alpha rather than scaling the (zero) source alpha.
				const bool selected_tab = style_name == "tab_selected" || style_name == "button_pressed";
				const Color selection = anime ? palette.glow : palette.accent;
				const float amount = selected_tab ? (anime ? 0.58f : 0.34f) : 0.14f;
				Color tinted = palette.surface.lerp(selection, amount);
				tinted.a = selected_tab ? 0.96f : 0.84f;
				flat->set_bg_color(tinted);
				flat->set_border_color(Color(anime ? palette.accent.r : selection.r,
						anime ? palette.accent.g : selection.g,
						anime ? palette.accent.b : selection.b,
						selected_tab ? 0.78f : 0.30f));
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
				const float surface_alpha = popup_surface ? 0.97f
						: (text_surface ? (anime ? 0.84f : (ocean ? 0.80f : 0.87f))
								: (anime ? 0.66f : (ocean ? 0.62f : 0.68f)));
				tinted.a = bg.a * surface_alpha;
				flat->set_bg_color(tinted);
			}

			const Color border = flat->get_border_color();
			if (border.a > 0.0f) {
				const Color edge = anime ? palette.glow : palette.accent;
				const bool neutral_border = border.get_s() < 0.18f;
				if (neutral_border || ((ocean || anime) && panel_like)) {
					flat->set_border_color(Color(edge.r, edge.g, edge.b,
							MIN(anime ? 0.46f : 0.32f, MAX(border.a, anime ? 0.24f : 0.16f))));
				}
			}
		}
	}

	// Text colors are separate from styleboxes. Keep the top menu and bottom
	// panel tabs legible while letting their hover/selected states share the
	// same accent as the rest of the shell.
	p_theme->set_color("font_hover_color", "MenuButton", ui_accent.lightened(0.24f));
	p_theme->set_color("font_pressed_color", "MenuButton", ui_accent.lightened(0.32f));
	p_theme->set_color("font_hover_color", "PopupMenu", ui_accent.lightened(0.24f));
	p_theme->set_color("font_hovered_color", "BottomPanel", ui_accent.lightened(0.20f));
	p_theme->set_color("font_selected_color", "BottomPanel", ui_accent.lightened(0.30f));
}
