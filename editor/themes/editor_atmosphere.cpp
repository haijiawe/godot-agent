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

// Neon Arcade: perspective grid receding into a striped synthwave sun.
float arcade_grid(vec2 p, float horizon, float t) {
	if (p.y <= horizon) {
		return 0.0;
	}
	float depth = (p.y - horizon) / max(1.0 - horizon, 0.001);
	float z = 1.0 / max(depth, 0.02);
	float gx = abs(fract((p.x - aspect * 0.5) * z * 1.15 + 0.5) - 0.5) / max(z * 0.35, 0.02);
	float row = abs(fract(z * 0.55 - t * 0.45) - 0.5) / 0.5;
	float line_x = 1.0 - smoothstep(0.0, 0.12, gx);
	float line_y = 1.0 - smoothstep(0.0, 0.18, 1.0 - row);
	float fade = 1.0 - smoothstep(0.0, 1.0, depth * 0.92);
	return (line_x * 0.55 + line_y * 0.65) * fade;
}

// Ember Forge: sparks and drifting ash rising from a distant furnace.
float ember_field(vec2 p, float t) {
	vec2 grid = vec2(p.x * 24.0, p.y * 15.0 + t * 0.85);
	vec2 id = floor(grid);
	vec2 f = fract(grid) - 0.5;
	float h = hash21(id + 3.1);
	vec2 wobble = vec2(sin(t * 1.2 + h * 6.283) * 0.22, 0.0);
	float d = length((f - wobble) * vec2(1.0, 1.2));
	float core = smoothstep(0.07, 0.0, d);
	float halo = smoothstep(0.26, 0.0, d) * 0.26;
	float flicker = 0.55 + 0.45 * sin(t * (1.4 + h * 3.2) + h * 19.0);
	return (core + halo) * flicker * step(0.60, h);
}

// Frostspire: six-point ice crystal flare plus drifting snow.
float frost_crystal(vec2 p, vec2 center, float t) {
	vec2 q = p - center;
	float r = length(q);
	float a = atan(q.y, q.x);
	float rays = pow(max(0.0, sin(a * 6.0 + 0.35)), 20.0);
	float sparkle = 0.65 + 0.35 * sin(t * 0.8 + a * 3.0);
	float body = rays * sparkle * (1.0 - smoothstep(0.04, 0.48, r));
	float core = exp(-r * 11.0) * 0.55;
	float ring = (1.0 - smoothstep(0.0, 0.012, abs(r - 0.22 - 0.015 * sin(t * 0.6)))) * 0.18;
	return body + core + ring;
}

float snow_field(vec2 p, float t) {
	vec2 grid = vec2(p.x * 34.0, p.y * 19.0 + t * 0.32);
	vec2 id = floor(grid);
	vec2 f = fract(grid) - 0.5;
	float h = hash21(id + 9.4);
	vec2 wobble = vec2(sin(t * 0.55 + h * 6.283) * 0.18, 0.0);
	float d = length(f - wobble);
	float twinkle = 0.45 + 0.55 * sin(t * (0.7 + h * 1.8) + h * 12.0);
	return smoothstep(0.11, 0.0, d) * (0.55 + 0.45 * twinkle) * step(0.78, h);
}

// Terminal Green: falling columns of luminous glyph cells.
float terminal_rain(vec2 p, float t) {
	vec2 grid = vec2(p.x * 44.0, p.y * 10.0 - t * 0.55);
	vec2 id = floor(grid);
	vec2 f = fract(grid);
	float column = hash21(vec2(id.x, 1.7));
	float head = fract(t * (0.08 + column * 0.14) + column * 7.0);
	float trail = smoothstep(0.0, 0.35, id.y * 0.02 - head * 0.4 + 0.5);
	float flicker = step(0.30, hash21(vec2(id.x * 0.73 + id.y * 0.19, floor(t * 5.0 + column * 13.0))));
	vec2 c = f - vec2(0.5, 0.5);
	float cell = smoothstep(0.16, 0.05, abs(c.x)) * smoothstep(0.18, 0.06, abs(c.y));
	return cell * flicker * trail * step(0.42, column);
}

void fragment() {
	vec2 uv = UV;
	vec2 p = vec2(uv.x * aspect, uv.y);
	float t = TIME;

	vec3 col = mix(top_color.rgb, bottom_color.rgb, smoothstep(0.0, 1.0, uv.y));
	col += glow_color.rgb * exp(-length(p - vec2(aspect * 0.80, 0.02)) * 3.2) * 0.022;
	col += accent_color.rgb * exp(-length(p - vec2(0.0, 0.15)) * 4.0) * 0.014;
	col *= 1.0 - 0.10 * smoothstep(0.55, 1.25, length((uv - 0.5) * vec2(1.2, 1.0)));

	if (style == 1) {
		// A quiet night sky. The chrome is opaque, so stars only need to carry
		// the open canvas; a dense nebula here would compete with the 3D grid.
		float haze = fbm(p * 1.1 + vec2(t * 0.006, 0.0));
		col += glow_color.rgb * smoothstep(0.58, 0.92, haze) * 0.040;
		col += mix(glow_color.rgb, accent_color.rgb, 0.55) * aurora_band(p, t, 0.0) * 0.022;

		float stars = 0.0;
		stars += star_layer(p, 34.0, 0.16, 1.0, t) * 0.52;
		stars += star_layer(p, 78.0, 0.10, 8.0, t) * 0.26;
		col += mix(vec3(1.0), accent_color.rgb, 0.35) * stars;
		col += accent_color.rgb * shooting_star(p, t) * 0.22;
	} else if (style == 2) {
		// Deep water as an abstract field: a soft surface line, faint shafts
		// and sparse plankton. No whale or jellyfish under the docks; the
		// editor is a tool, not an aquarium poster.
		vec3 water_top = top_color.rgb;
		vec3 water_mid = mix(top_color.rgb, glow_color.rgb, 0.14);
		vec3 water_deep = bottom_color.rgb;
		col = mix(water_top, water_mid, smoothstep(0.02, 0.38, uv.y));
		col = mix(col, water_deep, smoothstep(0.32, 1.0, uv.y));

		float surface_y = 0.100 + sin(p.x * 2.8 + t * 0.72) * 0.005
				+ sin(p.x * 7.0 - t * 0.90) * 0.002;
		float surface = 1.0 - smoothstep(0.0, 0.0028, abs(uv.y - surface_y));
		col += vec3(0.55, 0.92, 0.95) * surface * 0.16;

		float shafts = 0.0;
		for (int i = 0; i < 3; i++) {
			float fi = float(i);
			float sx = aspect * (0.12 + fi * 0.32) + sin(t * 0.08 + fi * 1.9) * 0.045;
			float width = 0.034 + fi * 0.012;
			float d = abs(p.x - sx - (p.y - 0.10) * 0.34);
			shafts += (1.0 - smoothstep(width * 0.20, width, d))
					* smoothstep(0.95, 0.12, p.y);
		}
		col += mix(glow_color.rgb, vec3(0.55, 0.95, 1.0), 0.55) * shafts * 0.014;
		col += accent_color.rgb * plankton(p, t) * 0.09;
		col += vec3(0.72, 0.98, 1.0) * bubble_stream(p, 0.18, t, 0.13) * 0.10;
	} else if (style == 3) {
		// Manga paper, not a neon poster. The canvas gets one hard diagonal,
		// a whisper of screentone and a few petals; the chrome carries the
		// magenta accent through selection and focus instead.
		col = mix(top_color.rgb, bottom_color.rgb, smoothstep(0.0, 1.0, pow(uv.y, 0.90)));
		col += glow_color.rgb * exp(-length((p - vec2(aspect * 0.92, 0.06)) * vec2(1.0, 1.2)) * 3.0) * 0.045;
		col += accent_color.rgb * exp(-length((p - vec2(0.0, 0.92)) * vec2(1.2, 1.0)) * 3.0) * 0.022;

		float cut = p.y - (0.085 + p.x * 0.075);
		float ink = 1.0 - smoothstep(0.0, 0.004, abs(cut));
		col = mix(col, vec3(0.006, 0.004, 0.010), ink * 0.20);
		col += glow_color.rgb * (1.0 - smoothstep(0.0, 0.0018, abs(cut - 0.010))) * 0.07;

		float ht = halftone(p + vec2(t * 0.004, 0.0), 120.0);
		float ht_mask = smoothstep(0.30, 0.02, length((uv - vec2(0.06, 0.92)) * vec2(1.0, 1.4)));
		col += mix(glow_color.rgb, accent_color.rgb, 0.35) * ht * ht_mask * 0.028;

		col += mix(vec3(1.0, 0.45, 0.72), vec3(1.0), 0.28) * sakura_petals(p, t) * 0.20;
		col += accent_color.rgb * star_flare(p, vec2(aspect * 0.88, 0.12), 0.80, t) * 0.08;
	} else if (style == 4) {
		// Neon Arcade: a dusk sky over an endless wireframe highway. Magenta and
		// cyan split the horizon so the chrome can borrow either without looking
		// like a recoloured Starry Night.
		vec3 dusk_top = top_color.rgb;
		vec3 dusk_mid = mix(top_color.rgb, glow_color.rgb, 0.42);
		vec3 dusk_low = mix(glow_color.rgb, vec3(1.0, 0.55, 0.26), 0.55);
		float horizon = 0.58;
		col = mix(dusk_top, dusk_mid, smoothstep(0.0, horizon, uv.y));
		col = mix(col, dusk_low, smoothstep(horizon - 0.10, horizon + 0.08, uv.y) * 0.30);
		col = mix(col, bottom_color.rgb, smoothstep(horizon, 1.0, uv.y));

		vec2 sun_p = p - vec2(aspect * 0.72, 0.43);
		float sun_d = length(sun_p);
		float sun = 1.0 - smoothstep(0.165, 0.175, sun_d);
		float bands = step(0.34, fract((sun_p.y + 0.2) * 26.0));
		col += mix(vec3(1.0, 0.38, 0.62), vec3(1.0, 0.78, 0.42), smoothstep(-0.16, 0.16, sun_p.y)) * sun * (0.55 + 0.45 * bands) * 0.42;
		col += glow_color.rgb * exp(-sun_d * 5.0) * 0.10;
		col += accent_color.rgb * arcade_grid(p, horizon, t) * 0.34;
		col += accent_color.rgb * (1.0 - smoothstep(0.0, 0.004, abs(uv.y - horizon))) * 0.30;
		// A few scanlines bind the backdrop to the arcade cabinet feel.
		col *= 1.0 - 0.035 * step(0.5, fract(uv.y * 240.0));
	} else if (style == 5) {
		// Ember Forge: obsidian with a low furnace glow and slow rising sparks.
		col = mix(top_color.rgb, bottom_color.rgb, smoothstep(0.0, 1.0, uv.y));
		vec2 forge_p = vec2(aspect * 0.18, 0.88);
		float forge_d = length((p - forge_p) * vec2(0.7, 1.0));
		col += glow_color.rgb * exp(-forge_d * 3.4) * 0.12;
		col += mix(glow_color.rgb, accent_color.rgb, 0.5) * fbm(p * 2.0 + vec2(t * 0.015, -t * 0.02)) * 0.035;
		col += mix(vec3(1.0, 0.82, 0.45), accent_color.rgb, 0.35) * ember_field(p, t) * 0.30;
		float anvil = 1.0 - smoothstep(0.0, 0.010, abs(p.y - (0.80 - p.x * 0.035)));
		col += accent_color.rgb * anvil * 0.05;
		col *= 1.0 - 0.12 * smoothstep(0.55, 1.3, length((uv - 0.5) * vec2(1.15, 1.0)));
	} else if (style == 6) {
		// Frostspire: glacial night with an aurora curtain, snow and a crystal
		// flare in the corner. Cooler and calmer than Starry Night.
		vec3 ice_top = top_color.rgb;
		vec3 ice_mid = mix(top_color.rgb, accent_color.rgb, 0.16);
		col = mix(ice_top, ice_mid, smoothstep(0.0, 0.45, uv.y));
		col = mix(col, bottom_color.rgb, smoothstep(0.40, 1.0, uv.y));
		col += glow_color.rgb * aurora_band(p, t, 0.15) * 0.11;
		col += mix(glow_color.rgb, accent_color.rgb, 0.45) * aurora_band(p * vec2(0.8, 1.2), t * 0.7 + 3.0, 0.48) * 0.07;
		col += mix(vec3(1.0), accent_color.rgb, 0.35) * frost_crystal(p, vec2(aspect * 0.84, 0.18), t) * 0.16;
		col += vec3(0.86, 0.95, 1.0) * snow_field(p, t) * 0.14;
		// Faint ridge line along the bottom edge like a distant mountain rim.
		float ridge = 0.86 + sin(p.x * 3.1 + 0.4) * 0.025 + sin(p.x * 7.3) * 0.010;
		float rim = 1.0 - smoothstep(0.0, 0.006, abs(p.y - ridge));
		col += accent_color.rgb * rim * 0.06;
	} else if (style == 7) {
		// Terminal Green: a dark CRT with phosphor rain, scanlines and a subtle
		// glass vignette. Deliberately high-contrast only in the open canvas.
		col = mix(top_color.rgb, bottom_color.rgb, smoothstep(0.0, 1.0, uv.y));
		col += glow_color.rgb * exp(-length((p - vec2(aspect * 0.5, 0.5)) * vec2(0.5, 0.8)) * 2.6) * 0.035;
		col += mix(accent_color.rgb, glow_color.rgb, 0.4) * terminal_rain(p, t) * 0.22;
		col *= 1.0 - 0.14 * step(0.5, fract(uv.y * 220.0));
		col *= 1.0 - 0.16 * smoothstep(0.45, 1.25, length((uv - 0.5) * vec2(1.15, 1.0)));
		float sweep = fract(t * 0.045);
		col += accent_color.rgb * (1.0 - smoothstep(0.0, 0.035, abs(uv.y - sweep))) * 0.025;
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
	if (value == "arcade" || value == "neon_arcade" || value == "neon" || value == "synthwave") {
		return "arcade";
	}
	if (value == "ember" || value == "ember_forge" || value == "forge" || value == "volcano") {
		return "ember";
	}
	if (value == "frost" || value == "frostspire" || value == "ice" || value == "glacier") {
		return "frost";
	}
	if (value == "terminal" || value == "terminal_green" || value == "crt" || value == "phosphor") {
		return "terminal";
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
	if (style == "arcade") {
		return "Neon Arcade";
	}
	if (style == "ember") {
		return "Ember Forge";
	}
	if (style == "frost") {
		return "Frostspire";
	}
	if (style == "terminal") {
		return "Terminal Green";
	}
	return "Graphite";
}

int EditorAtmosphere::shader_mode(const String &p_style) {
	const String style = normalize_style(p_style);
	if (style == "starry") {
		return 1;
	}
	if (style == "ocean") {
		return 2;
	}
	if (style == "sakura") {
		return 3;
	}
	if (style == "arcade") {
		return 4;
	}
	if (style == "ember") {
		return 5;
	}
	if (style == "frost") {
		return 6;
	}
	if (style == "terminal") {
		return 7;
	}
	return 0;
}

int EditorAtmosphere::corner_radius(const String &p_style) {
	const String style = normalize_style(p_style);
	if (style == "sakura") {
		return 0; // cut manga paper
	}
	if (style == "terminal") {
		return 2; // CRT glass corner
	}
	if (style == "ember") {
		return 3; // forged metal, almost square
	}
	if (style == "arcade") {
		return 4; // arcade bezel
	}
	if (style == "ocean" || style == "graphite") {
		return 6;
	}
	if (style == "starry") {
		return 8;
	}
	if (style == "frost") {
		return 10; // smooth ice
	}
	return 6;
}

EditorAtmosphere::Palette EditorAtmosphere::get_palette(const String &p_style) {
	const String style = normalize_style(p_style);
	Palette palette;
	if (style == "starry") {
		// Near-neutral midnight chrome with one cool accent. The sky is allowed
		// to be expressive only in the open canvas; docks stay opaque and quiet.
		palette.top = Color(0.016f, 0.022f, 0.045f);
		palette.bottom = Color(0.035f, 0.045f, 0.078f);
		palette.glow = Color(0.30f, 0.26f, 0.55f);
		palette.accent = Color(0.55f, 0.78f, 1.0f);
		palette.surface = Color(0.055f, 0.066f, 0.094f);
		palette.surface_alt = Color(0.082f, 0.098f, 0.137f);
		palette.border = Color(0.22f, 0.27f, 0.35f);
	} else if (style == "ocean") {
		// Deep slate-teal water, not a bright aquarium. The surface light is
		// confined to the canvas so labels never sit on a glowing wave.
		palette.top = Color(0.018f, 0.075f, 0.100f);
		palette.bottom = Color(0.005f, 0.028f, 0.040f);
		palette.glow = Color(0.00f, 0.52f, 0.62f);
		palette.accent = Color(0.35f, 0.85f, 0.92f);
		palette.surface = Color(0.031f, 0.066f, 0.078f);
		palette.surface_alt = Color(0.051f, 0.105f, 0.122f);
		palette.border = Color(0.14f, 0.30f, 0.35f);
	} else if (style == "sakura") {
		// Ink-black manga paper with a single hot-magenta accent and a cyan
		// secondary hairline. No rainbow card fills, no comic art under text.
		palette.top = Color(0.030f, 0.025f, 0.040f);
		palette.bottom = Color(0.070f, 0.030f, 0.060f);
		palette.glow = Color(1.0f, 0.16f, 0.48f);
		palette.accent = Color(0.14f, 0.86f, 1.0f);
		palette.surface = Color(0.052f, 0.043f, 0.062f);
		palette.surface_alt = Color(0.080f, 0.060f, 0.092f);
		palette.border = Color(0.26f, 0.17f, 0.30f);
		palette.accent2 = Color(1.0f, 0.16f, 0.48f);
	} else if (style == "arcade") {
		// Midnight cabinet: magenta sunset over a cyan wireframe highway.
		palette.top = Color(0.035f, 0.018f, 0.105f);
		palette.bottom = Color(0.115f, 0.030f, 0.160f);
		palette.glow = Color(1.0f, 0.22f, 0.62f);
		palette.accent = Color(0.26f, 0.90f, 1.0f);
		palette.accent2 = Color(1.0f, 0.55f, 0.26f);
		palette.surface = Color(0.078f, 0.050f, 0.138f);
		palette.surface_alt = Color(0.120f, 0.078f, 0.205f);
		palette.border = Color(0.35f, 0.25f, 0.56f);
	} else if (style == "ember") {
		// Obsidian forge: warm charcoal with brass hairlines and molten accents.
		palette.top = Color(0.075f, 0.045f, 0.035f);
		palette.bottom = Color(0.024f, 0.017f, 0.017f);
		palette.glow = Color(1.0f, 0.40f, 0.12f);
		palette.accent = Color(1.0f, 0.62f, 0.24f);
		palette.accent2 = Color(1.0f, 0.82f, 0.46f);
		palette.surface = Color(0.110f, 0.085f, 0.075f);
		palette.surface_alt = Color(0.160f, 0.120f, 0.100f);
		palette.border = Color(0.36f, 0.25f, 0.18f);
	} else if (style == "frost") {
		// Glacial night: ice blue and violet under an aurora curtain.
		palette.top = Color(0.032f, 0.085f, 0.150f);
		palette.bottom = Color(0.012f, 0.032f, 0.072f);
		palette.glow = Color(0.30f, 0.92f, 0.84f);
		palette.accent = Color(0.62f, 0.88f, 1.0f);
		palette.accent2 = Color(0.72f, 0.56f, 1.0f);
		palette.surface = Color(0.052f, 0.095f, 0.142f);
		palette.surface_alt = Color(0.086f, 0.140f, 0.200f);
		palette.border = Color(0.24f, 0.36f, 0.48f);
	} else if (style == "terminal") {
		// CRT phosphor: near-black green glass with amber secondary readouts.
		palette.top = Color(0.008f, 0.030f, 0.018f);
		palette.bottom = Color(0.003f, 0.012f, 0.008f);
		palette.glow = Color(0.18f, 1.0f, 0.46f);
		palette.accent = Color(0.45f, 1.0f, 0.62f);
		palette.accent2 = Color(1.0f, 0.80f, 0.30f);
		palette.surface = Color(0.020f, 0.055f, 0.032f);
		palette.surface_alt = Color(0.035f, 0.085f, 0.050f);
		palette.border = Color(0.15f, 0.38f, 0.22f);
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
	material->set_shader_parameter("style", shader_mode(next_style));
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
	const bool anime = style == "sakura";
		const bool neon = style == "arcade" || style == "terminal";
		const bool forged = style == "ember";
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

			if (panel_like) {
				// Each world owns a shape language: cut manga paper, sharp neon
				// bezels, forged metal, smooth ice. The editor chrome follows the
				// same radius the Agent dock uses.
				flat->set_corner_radius_all(corner_radius(style));
			}

			if (list_selected) {
				// Selection is a dark accent-tinted row with a thin left rule,
				// not a saturated fill that swallows the label.
				const Color selection = anime ? palette.glow : palette.accent;
				Color tinted = palette.surface_alt.lerp(selection, anime ? 0.16f : (neon ? 0.22f : (forged ? 0.10f : 0.14f)));
				tinted.a = 1.0f;
				flat->set_bg_color(tinted);
				flat->set_border_width(SIDE_LEFT, 2);
				flat->set_border_color(Color(selection.r, selection.g, selection.b, 0.66f));
				continue;
			}

			if (bottom_tab) {
				// The selected bottom tab is a quiet raised surface with an
				// accent underline, matching the active dock tabs above.
				const bool selected_tab = style_name == "tab_selected";
				const Color selection = anime ? palette.glow : palette.accent;
				Color tinted = selected_tab ? palette.surface_alt : palette.surface;
				tinted.a = 1.0f;
				flat->set_bg_color(tinted);
				flat->set_border_width_all(0);
				flat->set_border_width(SIDE_TOP, selected_tab ? 2 : 1);
				flat->set_border_color(Color(selection.r, selection.g, selection.b,
						selected_tab ? 0.88f : 0.14f));
				continue;
			}

			if (menu_hover) {
				// Menus highlight with a neutral raised surface and an accent
				// label; the row itself must not become a glowing blue pill.
				const bool pressed = style_name == "pressed";
				Color tinted = palette.surface_alt.lerp(ui_accent, pressed ? 0.08f : 0.04f);
				tinted.a = 1.0f;
				flat->set_bg_color(tinted);
				flat->set_border_width_all(0);
				continue;
			}

			if (tab_active) {
				// Active tabs read as the current document, not as a button.
				// The accent is a 2 px underline; the surface stays neutral.
				const bool selected_tab = style_name == "tab_selected" || style_name == "button_pressed";
				const Color selection = anime ? palette.glow : palette.accent;
				Color tinted = selected_tab ? palette.surface_alt : palette.surface;
				tinted.a = 1.0f;
				flat->set_bg_color(tinted);
				flat->set_border_width_all(0);
				flat->set_border_width(SIDE_TOP, selected_tab ? 2 : 1);
				flat->set_border_color(Color(selection.r, selection.g, selection.b,
						selected_tab ? 0.90f : 0.10f));
				continue;
			}

			const bool accent_surface = style_name.contains("selected") || style_name.contains("pressed") ||
					style_name.contains("hover") || style_name.contains("focus") ||
					style_name.contains("cursor") || style_name.contains("progress");
			const bool semantic_fill = type_name == "ProgressBar" || type_name.contains("Slider");

			if (bg.a >= 0.02f && bg.get_luminance() <= 0.72f && !accent_surface && !semantic_fill) {
				// Opaque surfaces are the core of the redesign: the animated
				// canvas must never show through a label or a tree row.
				const float delta = (bg.get_luminance() - base_lum) * 0.72f;
				const float target_lum = CLAMP(palette.surface.get_luminance() + delta, 0.018f, 0.22f);
				Color tinted = palette.surface * (target_lum / MAX(palette.surface.get_luminance(), 0.001f));
				tinted.a = 1.0f;
				flat->set_bg_color(tinted);
			}

			const Color border = flat->get_border_color();
			const bool accent_border = style_name.contains("focus") || style_name.contains("pressed");
			if (border.a > 0.0f || accent_border) {
				if (accent_border) {
					flat->set_border_color(Color(ui_accent.r, ui_accent.g, ui_accent.b, 0.68f));
				} else {
					const bool neutral_border = border.get_s() < 0.18f;
					if (neutral_border || panel_like) {
						// One neutral hairline for structure. Accent borders are
						// reserved for selection, focus and the active tab.
						flat->set_border_color(Color(palette.border.r, palette.border.g, palette.border.b,
								MIN(0.62f, MAX(border.a, 0.20f))));
					}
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
