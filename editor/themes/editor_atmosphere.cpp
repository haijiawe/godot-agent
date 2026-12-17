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

// Midnight Arcade: barely-there perspective grid under a distant horizon. The
// surface stays almost flat; the grid is a watermark, not a poster.
float arcade_grid(vec2 p, float horizon, float t) {
	if (p.y <= horizon) {
		return 0.0;
	}
	float depth = (p.y - horizon) / max(1.0 - horizon, 0.001);
	float z = 1.0 / max(depth, 0.02);
	float gx = abs(fract((p.x - aspect * 0.5) * z * 1.15 + 0.5) - 0.5) / max(z * 0.35, 0.02);
	float row = abs(fract(z * 0.55 - t * 0.45) - 0.5) / 0.5;
	float line_x = 1.0 - smoothstep(0.0, 0.10, gx);
	float line_y = 1.0 - smoothstep(0.0, 0.16, 1.0 - row);
	float fade = 1.0 - smoothstep(0.0, 0.95, depth);
	return (line_x * 0.45 + line_y * 0.55) * fade;
}

// Copper Forge: sparse specks rising through warm smoke.
float ember_field(vec2 p, float t) {
	vec2 grid = vec2(p.x * 21.0, p.y * 13.0 + t * 0.62);
	vec2 id = floor(grid);
	vec2 f = fract(grid) - 0.5;
	float h = hash21(id + 3.1);
	vec2 wobble = vec2(sin(t * 0.8 + h * 6.283) * 0.20, 0.0);
	float d = length((f - wobble) * vec2(1.0, 1.2));
	float core = smoothstep(0.055, 0.0, d);
	float halo = smoothstep(0.22, 0.0, d) * 0.20;
	float flicker = 0.7 + 0.3 * sin(t * (0.9 + h * 2.2) + h * 17.0);
	return (core + halo) * flicker * step(0.80, h);
}

// Nordic Frost: soft snow dust and a faint ice-star glint.
float frost_crystal(vec2 p, vec2 center, float t) {
	vec2 q = p - center;
	float r = length(q);
	float a = atan(q.y, q.x);
	float rays = pow(max(0.0, sin(a * 6.0 + 0.35)), 26.0);
	float sparkle = 0.7 + 0.3 * sin(t * 0.5 + a * 3.0);
	float body = rays * sparkle * (1.0 - smoothstep(0.03, 0.36, r));
	float core = exp(-r * 14.0) * 0.45;
	return body + core;
}

float snow_field(vec2 p, float t) {
	vec2 grid = vec2(p.x * 31.0, p.y * 17.0 + t * 0.20);
	vec2 id = floor(grid);
	vec2 f = fract(grid) - 0.5;
	float h = hash21(id + 9.4);
	vec2 wobble = vec2(sin(t * 0.4 + h * 6.283) * 0.16, 0.0);
	float d = length(f - wobble);
	float twinkle = 0.5 + 0.5 * sin(t * (0.4 + h * 1.2) + h * 12.0);
	return smoothstep(0.09, 0.0, d) * (0.6 + 0.4 * twinkle) * step(0.86, h);
}

// Kyoto Ink: slow concentric ripple lines like a dry garden rake, drawn in
// wide, low-opacity strokes so they read as ink wash rather than UI chrome.
float kyoto_ripples(vec2 p, float t) {
	vec2 q = p - vec2(aspect * 0.78, 0.74);
	float r = length(q);
	float rings = 0.5 + 0.5 * sin((r * 22.0 - t * 0.22) + sin(r * 5.0 + t * 0.12) * 1.2);
	rings = pow(rings, 7.0);
	float mask = smoothstep(0.02, 0.22, r) * (1.0 - smoothstep(0.45, 1.05, r));
	return rings * mask;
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
		// Midnight Arcade (Tokyo Night school): a deep navy field with one quiet
		// horizon glow and a barely visible grid. The chrome stays calm; the
		// electric accent lives in selection, focus and syntax.
		col = mix(top_color.rgb, bottom_color.rgb, smoothstep(0.0, 1.0, uv.y));
		float horizon = 0.64;
		col += mix(glow_color.rgb, accent_color.rgb, 0.45) * exp(-abs(uv.y - horizon) * 16.0) * 0.050;
		col += glow_color.rgb * exp(-length((p - vec2(aspect * 0.78, 0.30)) * vec2(0.8, 1.0)) * 2.8) * 0.040;
		col += accent_color.rgb * exp(-length((p - vec2(0.0, 0.20)) * vec2(1.0, 1.2)) * 3.0) * 0.018;
		col += accent_color.rgb * arcade_grid(p, horizon, t) * 0.055;
		// Sparse pixel stars add texture without announcing themselves.
		col += mix(vec3(1.0), accent_color.rgb, 0.4) * star_layer(p, 46.0, 0.06, 4.0, t) * 0.09;
		col *= 1.0 - 0.10 * smoothstep(0.55, 1.3, length((uv - 0.5) * vec2(1.15, 1.0)));
	} else if (style == 5) {
		// Copper Forge (Rosé Pine school): warm charcoal, a low copper wash and
		// sparse embers. No heavy illustration; the warmth comes from surfaces.
		col = mix(top_color.rgb, bottom_color.rgb, smoothstep(0.0, 1.0, uv.y));
		vec2 forge_p = vec2(aspect * 0.16, 0.92);
		float forge_d = length((p - forge_p) * vec2(0.6, 1.0));
		col += glow_color.rgb * exp(-forge_d * 3.8) * 0.055;
		col += mix(glow_color.rgb, accent_color.rgb, 0.5) * fbm(p * 1.5 + vec2(t * 0.01, -t * 0.014)) * 0.018;
		col += mix(vec3(1.0, 0.80, 0.55), accent_color.rgb, 0.45) * ember_field(p, t) * 0.10;
		col *= 1.0 - 0.10 * smoothstep(0.58, 1.3, length((uv - 0.5) * vec2(1.15, 1.0)));
	} else if (style == 6) {
		// Nordic Frost (Nord school): blue-slate gradient, a slow aurora wash and
		// a few snow motes. Calm and legible, not a winter wallpaper.
		vec3 ice_top = top_color.rgb;
		vec3 ice_mid = mix(top_color.rgb, accent_color.rgb, 0.10);
		col = mix(ice_top, ice_mid, smoothstep(0.0, 0.45, uv.y));
		col = mix(col, bottom_color.rgb, smoothstep(0.40, 1.0, uv.y));
		col += glow_color.rgb * aurora_band(p, t, 0.15) * 0.050;
		col += mix(glow_color.rgb, accent_color.rgb, 0.45) * aurora_band(p * vec2(0.8, 1.2), t * 0.7 + 3.0, 0.48) * 0.032;
		col += mix(vec3(1.0), accent_color.rgb, 0.35) * frost_crystal(p, vec2(aspect * 0.86, 0.16), t) * 0.075;
		col += vec3(0.86, 0.95, 1.0) * snow_field(p, t) * 0.065;
		float ridge = 0.88 + sin(p.x * 2.7 + 0.4) * 0.020 + sin(p.x * 6.4) * 0.008;
		float rim = 1.0 - smoothstep(0.0, 0.004, abs(p.y - ridge));
		col += accent_color.rgb * rim * 0.035;
	} else if (style == 7) {
		// Kyoto Ink (Kanagawa school): dry-sumie gradient, one warm gold sun
		// disc and slow raked ripples in the corner. Muted on purpose.
		col = mix(top_color.rgb, bottom_color.rgb, smoothstep(0.0, 1.0, pow(uv.y, 0.92)));
		col += glow_color.rgb * exp(-length((p - vec2(aspect * 0.84, 0.24)) * vec2(0.9, 1.0)) * 3.6) * 0.045;
		float sun_d = length(p - vec2(aspect * 0.84, 0.24));
		col += glow_color.rgb * (1.0 - smoothstep(0.072, 0.080, sun_d)) * 0.11;
		col += accent_color.rgb * kyoto_ripples(p, t) * 0.045;
		col += mix(glow_color.rgb, accent_color.rgb, 0.4) * fbm(p * 1.8 + vec2(t * 0.006, 0.0)) * 0.016;
		// Faint washi grain.
		col *= 1.0 - 0.030 * fract(sin(dot(FRAGCOORD.xy, vec2(12.9898, 78.233))) * 43758.5453);
		col *= 1.0 - 0.10 * smoothstep(0.58, 1.3, length((uv - 0.5) * vec2(1.15, 1.0)));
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
	if (value == "arcade" || value == "midnight_arcade" || value == "neon_arcade" || value == "neon" || value == "tokyo_night") {
		return "arcade";
	}
	if (value == "ember" || value == "copper_forge" || value == "ember_forge" || value == "forge" || value == "rose_pine") {
		return "ember";
	}
	if (value == "frost" || value == "nordic_frost" || value == "frostspire" || value == "nord" || value == "ice") {
		return "frost";
	}
	if (value == "kyoto" || value == "kyoto_ink" || value == "kanagawa" || value == "ink" ||
			value == "terminal" || value == "terminal_green" || value == "crt" || value == "phosphor") {
		// "terminal" was an earlier flashy CRT theme; keep the alias so saved
		// settings migrate to its calmer Kyoto Ink successor instead of resetting.
		return "kyoto";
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
		return "Midnight Arcade";
	}
	if (style == "ember") {
		return "Copper Forge";
	}
	if (style == "frost") {
		return "Nordic Frost";
	}
	if (style == "kyoto") {
		return "Kyoto Ink";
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
	if (style == "kyoto") {
		return 7;
	}
	return 0;
}

int EditorAtmosphere::corner_radius(const String &p_style) {
	const String style = normalize_style(p_style);
	if (style == "sakura") {
		return 0; // cut manga paper
	}
	if (style == "ember") {
		return 4; // forged metal
	}
	if (style == "kyoto") {
		return 5; // hand-bound book block
	}
	if (style == "ocean" || style == "graphite" || style == "arcade" || style == "starry" || style == "frost") {
		return 6;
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
		// Midnight Arcade: Tokyo Night navy with electric cyan and violet.
		palette.top = Color(0.043f, 0.063f, 0.149f);
		palette.bottom = Color(0.027f, 0.039f, 0.094f);
		palette.glow = Color(0.486f, 0.361f, 1.0f);
		palette.accent = Color(0.361f, 0.784f, 1.0f);
		palette.accent2 = Color(1.0f, 0.416f, 0.757f);
		palette.surface = Color(0.067f, 0.090f, 0.169f);
		palette.surface_alt = Color(0.094f, 0.129f, 0.220f);
		palette.border = Color(0.165f, 0.208f, 0.314f);
	} else if (style == "ember") {
		// Copper Forge: Rosé Pine warmth, copper primary and rose secondary.
		palette.top = Color(0.102f, 0.082f, 0.078f);
		palette.bottom = Color(0.055f, 0.047f, 0.051f);
		palette.glow = Color(0.769f, 0.416f, 0.247f);
		palette.accent = Color(0.890f, 0.604f, 0.361f);
		palette.accent2 = Color(0.851f, 0.424f, 0.478f);
		palette.surface = Color(0.129f, 0.106f, 0.102f);
		palette.surface_alt = Color(0.169f, 0.137f, 0.133f);
		palette.border = Color(0.290f, 0.227f, 0.204f);
	} else if (style == "frost") {
		// Nordic Frost: Nord polar slate with frost cyan and sage secondary.
		palette.top = Color(0.106f, 0.141f, 0.188f);
		palette.bottom = Color(0.078f, 0.110f, 0.149f);
		palette.glow = Color(0.373f, 0.659f, 0.780f);
		palette.accent = Color(0.533f, 0.753f, 0.816f);
		palette.accent2 = Color(0.639f, 0.745f, 0.549f);
		palette.surface = Color(0.133f, 0.173f, 0.224f);
		palette.surface_alt = Color(0.165f, 0.212f, 0.271f);
		palette.border = Color(0.231f, 0.290f, 0.361f);
	} else if (style == "kyoto") {
		// Kyoto Ink: Kanagawa sumi ink, wave gold and muted vermilion.
		palette.top = Color(0.071f, 0.086f, 0.122f);
		palette.bottom = Color(0.047f, 0.055f, 0.078f);
		palette.glow = Color(0.878f, 0.686f, 0.408f);
		palette.accent = Color(0.902f, 0.725f, 0.502f);
		palette.accent2 = Color(0.769f, 0.455f, 0.431f);
		palette.surface = Color(0.102f, 0.118f, 0.157f);
		palette.surface_alt = Color(0.137f, 0.157f, 0.212f);
		palette.border = Color(0.227f, 0.251f, 0.329f);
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

bool EditorAtmosphere::has_editor_spec(const String &p_style) {
	const String style = normalize_style(p_style);
	return style == "arcade" || style == "ember" || style == "frost" || style == "kyoto";
}

EditorAtmosphere::EditorSpec EditorAtmosphere::get_editor_spec(const String &p_style) {
	const String style = normalize_style(p_style);
	EditorSpec spec;
	if (style == "arcade") {
		// Midnight Arcade — Tokyo Night.
		spec.base_color = Color(0.102f, 0.106f, 0.149f);
		spec.contrast = 0.24f;
		spec.icon_saturation = 1.0f;
		spec.corner_radius = 6;
		spec.surface_sunken = Color(0.071f, 0.075f, 0.110f);
		spec.surface_mantle = Color(0.086f, 0.086f, 0.118f);
		spec.surface_base = Color(0.102f, 0.106f, 0.149f);
		spec.surface_raised = Color(0.141f, 0.157f, 0.231f);
		spec.surface_hover = Color(0.188f, 0.208f, 0.286f);
		spec.surface_overlay = Color(0.161f, 0.180f, 0.259f);
		spec.border = Color(0.231f, 0.259f, 0.380f);
		spec.text = Color(0.753f, 0.792f, 0.961f);
		spec.text_secondary = Color(0.663f, 0.694f, 0.839f);
		spec.text_muted = Color(0.451f, 0.478f, 0.635f);
		spec.text_disabled = Color(0.290f, 0.322f, 0.471f);
		spec.accent = Color(0.478f, 0.635f, 0.969f);
		spec.accent_hover = Color(0.537f, 0.706f, 0.980f);
		spec.accent_pressed = Color(0.373f, 0.529f, 0.847f);
		spec.accent_soft = Color(0.215f, 0.262f, 0.394f);
		spec.error = Color(0.969f, 0.463f, 0.557f);
		spec.warning = Color(0.878f, 0.686f, 0.408f);
		spec.success = Color(0.620f, 0.808f, 0.416f);
		spec.info = Color(0.490f, 0.812f, 1.0f);
		spec.editor_bg = Color(0.094f, 0.098f, 0.141f);
		spec.keyword = Color(0.733f, 0.604f, 0.969f);
		spec.control_flow = Color(0.969f, 0.463f, 0.557f);
		spec.string = Color(0.620f, 0.808f, 0.416f);
		spec.number = Color(1.0f, 0.620f, 0.392f);
		spec.function = Color(0.478f, 0.635f, 0.969f);
		spec.type = Color(0.165f, 0.765f, 0.871f);
		spec.comment = Color(0.451f, 0.478f, 0.635f);
		spec.symbol = Color(0.537f, 0.867f, 1.0f);
		spec.annotation = Color(0.878f, 0.686f, 0.408f);
		spec.member = Color(0.451f, 0.855f, 0.792f);
	} else if (style == "ember") {
		// Copper Forge — Rosé Pine Moon.
		spec.base_color = Color(0.137f, 0.129f, 0.212f);
		spec.contrast = 0.22f;
		spec.icon_saturation = 1.0f;
		spec.corner_radius = 4;
		spec.surface_sunken = Color(0.102f, 0.094f, 0.149f);
		spec.surface_mantle = Color(0.122f, 0.114f, 0.180f);
		spec.surface_base = Color(0.137f, 0.129f, 0.212f);
		spec.surface_raised = Color(0.165f, 0.153f, 0.247f);
		spec.surface_hover = Color(0.208f, 0.192f, 0.294f);
		spec.surface_overlay = Color(0.224f, 0.208f, 0.322f);
		spec.border = Color(0.322f, 0.310f, 0.404f);
		spec.text = Color(0.878f, 0.871f, 0.957f);
		spec.text_secondary = Color(0.765f, 0.753f, 0.863f);
		spec.text_muted = Color(0.565f, 0.549f, 0.667f);
		spec.text_disabled = Color(0.337f, 0.322f, 0.431f);
		spec.accent = Color(0.914f, 0.631f, 0.471f);
		spec.accent_hover = Color(0.949f, 0.710f, 0.588f);
		spec.accent_pressed = Color(0.812f, 0.529f, 0.349f);
		spec.accent_soft = Color(0.330f, 0.258f, 0.296f);
		spec.error = Color(0.922f, 0.435f, 0.573f);
		spec.warning = Color(0.965f, 0.757f, 0.467f);
		spec.success = Color(0.612f, 0.796f, 0.561f);
		spec.info = Color(0.612f, 0.812f, 0.847f);
		spec.editor_bg = Color(0.110f, 0.102f, 0.165f);
		spec.keyword = Color(0.769f, 0.655f, 0.906f);
		spec.control_flow = Color(0.922f, 0.435f, 0.573f);
		spec.string = Color(0.965f, 0.757f, 0.467f);
		spec.number = Color(0.918f, 0.604f, 0.592f);
		spec.function = Color(0.914f, 0.631f, 0.471f);
		spec.type = Color(0.612f, 0.812f, 0.847f);
		spec.comment = Color(0.565f, 0.549f, 0.667f);
		spec.symbol = Color(0.565f, 0.549f, 0.667f);
		spec.annotation = Color(0.965f, 0.757f, 0.467f);
		spec.member = Color(0.612f, 0.812f, 0.847f);
	} else if (style == "frost") {
		// Nordic Frost — Nord.
		spec.base_color = Color(0.180f, 0.204f, 0.251f);
		spec.contrast = 0.24f;
		spec.icon_saturation = 0.9f;
		spec.corner_radius = 6;
		spec.surface_sunken = Color(0.141f, 0.161f, 0.200f);
		spec.surface_mantle = Color(0.161f, 0.180f, 0.224f);
		spec.surface_base = Color(0.180f, 0.204f, 0.251f);
		spec.surface_raised = Color(0.231f, 0.259f, 0.322f);
		spec.surface_hover = Color(0.263f, 0.298f, 0.369f);
		spec.surface_overlay = Color(0.231f, 0.259f, 0.322f);
		spec.border = Color(0.298f, 0.337f, 0.416f);
		spec.text = Color(0.925f, 0.937f, 0.957f);
		spec.text_secondary = Color(0.847f, 0.871f, 0.914f);
		spec.text_muted = Color(0.561f, 0.608f, 0.702f);
		spec.text_disabled = Color(0.298f, 0.337f, 0.416f);
		spec.accent = Color(0.533f, 0.753f, 0.816f);
		spec.accent_hover = Color(0.608f, 0.816f, 0.871f);
		spec.accent_pressed = Color(0.435f, 0.659f, 0.722f);
		spec.accent_soft = Color(0.298f, 0.368f, 0.430f);
		spec.error = Color(0.816f, 0.427f, 0.467f);
		spec.warning = Color(0.922f, 0.796f, 0.545f);
		spec.success = Color(0.639f, 0.745f, 0.549f);
		spec.info = Color(0.533f, 0.753f, 0.816f);
		spec.editor_bg = Color(0.153f, 0.173f, 0.212f);
		spec.keyword = Color(0.506f, 0.631f, 0.757f);
		spec.control_flow = Color(0.706f, 0.557f, 0.678f);
		spec.string = Color(0.639f, 0.745f, 0.549f);
		spec.number = Color(0.816f, 0.529f, 0.439f);
		spec.function = Color(0.533f, 0.753f, 0.816f);
		spec.type = Color(0.561f, 0.737f, 0.733f);
		spec.comment = Color(0.482f, 0.533f, 0.631f);
		spec.symbol = Color(0.847f, 0.871f, 0.914f);
		spec.annotation = Color(0.922f, 0.796f, 0.545f);
		spec.member = Color(0.671f, 0.817f, 0.865f);
	} else if (style == "kyoto") {
		// Kyoto Ink — Kanagawa Wave.
		spec.base_color = Color(0.122f, 0.122f, 0.157f);
		spec.contrast = 0.24f;
		spec.icon_saturation = 1.0f;
		spec.corner_radius = 5;
		spec.surface_sunken = Color(0.086f, 0.086f, 0.114f);
		spec.surface_mantle = Color(0.102f, 0.102f, 0.133f);
		spec.surface_base = Color(0.122f, 0.122f, 0.157f);
		spec.surface_raised = Color(0.165f, 0.165f, 0.216f);
		spec.surface_hover = Color(0.212f, 0.212f, 0.275f);
		spec.surface_overlay = Color(0.165f, 0.165f, 0.216f);
		spec.border = Color(0.271f, 0.271f, 0.353f);
		spec.text = Color(0.863f, 0.843f, 0.729f);
		spec.text_secondary = Color(0.784f, 0.753f, 0.576f);
		spec.text_muted = Color(0.545f, 0.541f, 0.478f);
		spec.text_disabled = Color(0.329f, 0.329f, 0.427f);
		spec.accent = Color(0.902f, 0.765f, 0.518f);
		spec.accent_hover = Color(0.941f, 0.831f, 0.612f);
		spec.accent_pressed = Color(0.788f, 0.647f, 0.400f);
		spec.accent_soft = Color(0.327f, 0.297f, 0.282f);
		spec.error = Color(0.894f, 0.408f, 0.463f);
		spec.warning = Color(0.863f, 0.647f, 0.380f);
		spec.success = Color(0.596f, 0.733f, 0.424f);
		spec.info = Color(0.498f, 0.706f, 0.792f);
		spec.editor_bg = Color(0.110f, 0.110f, 0.145f);
		spec.keyword = Color(0.584f, 0.498f, 0.722f);
		spec.control_flow = Color(0.894f, 0.408f, 0.463f);
		spec.string = Color(0.596f, 0.733f, 0.424f);
		spec.number = Color(0.863f, 0.647f, 0.380f);
		spec.function = Color(0.494f, 0.612f, 0.847f);
		spec.type = Color(0.478f, 0.659f, 0.624f);
		spec.comment = Color(0.545f, 0.541f, 0.478f);
		spec.symbol = Color(0.902f, 0.765f, 0.518f);
		spec.annotation = Color(0.753f, 0.639f, 0.431f);
		spec.member = Color(0.498f, 0.706f, 0.792f);
	}
	return spec;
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

	// Curated themes use a token-driven pass instead of the legacy single-surface
	// tint. It maps every generated StyleBox onto the theme's surface ramp and
	// assigns the five interaction states consistently across editor and dock.
	if (has_editor_spec(style)) {
		const EditorSpec spec = get_editor_spec(style);
		const int radius = spec.corner_radius;
		const float base_lum = spec.surface_base.get_luminance();
		const Color border_color = Color(spec.border.r, spec.border.g, spec.border.b, 0.62f);
		const Color focus_color = Color(spec.accent.r, spec.accent.g, spec.accent.b, 0.88f);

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
				const bool draw_center = flat->is_draw_center_enabled();
				const bool panel_like = type_name == "Panel" || type_name == "PanelContainer" ||
						type_name.contains("Tab") || type_name == "Button" || type_name == "MenuButton" ||
						type_name == "OptionButton" || type_name == "MenuBar" || type_name == "LineEdit" ||
						type_name == "TextEdit" || type_name == "CodeEdit" || type_name == "Tree" ||
						type_name == "ItemList" || type_name == "ProjectList" || type_name == "PopupPanel" ||
						type_name == "PopupMenu" || type_name == "Window" || type_name == "AcceptDialog" ||
						type_name == "ConfirmationDialog" || type_name == "TooltipPanel" ||
						type_name == "BottomPanel" || type_name == "SpinBox" || type_name == "CheckBox" ||
						type_name == "CheckButton";

				if (panel_like && !type_name.begins_with("Window")) {
					flat->set_corner_radius_all(radius);
				}

				// Explicit focus rings keep their hollow centre so the widget
				// below stays visible; only the border changes.
				if (style_name == "focus" || style_name == "tab_focus" || style_name == "selected_focus" ||
						style_name == "hovered_selected_focus") {
					if (draw_center && bg.a >= 0.02f) {
						flat->set_bg_color(spec.surface_raised);
					}
					flat->set_border_color(focus_color);
					flat->set_border_width_all(MAX(flat->get_border_width(SIDE_LEFT), 2));
					flat->set_corner_radius_all(radius);
					continue;
				}

				// Lists and trees: quiet rows, accent-tinted selection with a left rule.
				if ((type_name == "Tree" || type_name == "ItemList" || type_name == "ProjectList") &&
						(style_name == "selected" || style_name == "hovered_selected")) {
					flat->set_draw_center(true);
					flat->set_bg_color(spec.accent_soft);
					flat->set_border_width_all(0);
					flat->set_border_width(SIDE_LEFT, 2);
					flat->set_border_color(focus_color);
					flat->set_corner_radius_all(MAX(radius - 1, 0));
					continue;
				}
				if ((type_name == "Tree" || type_name == "ItemList" || type_name == "ProjectList") &&
						(style_name == "hovered" || style_name == "button_hover" ||
								style_name == "custom_button_hover" || style_name == "hovered_dimmed")) {
					flat->set_draw_center(true);
					flat->set_bg_color(spec.surface_hover);
					flat->set_border_width_all(0);
					flat->set_corner_radius_all(MAX(radius - 1, 2));
					continue;
				}

				// Tabs: the active tab is a raised surface under a 2 px accent rule.
				if (type_name == "TabContainer" || type_name == "TabBar") {
					if (style_name == "tab_selected" || style_name == "button_pressed") {
						flat->set_draw_center(true);
						flat->set_bg_color(spec.surface_raised);
						flat->set_border_width_all(0);
						flat->set_border_width(SIDE_TOP, 2);
						flat->set_border_color(focus_color);
					} else if (style_name == "tab_hovered" || style_name == "button_hover") {
						flat->set_draw_center(true);
						flat->set_bg_color(spec.surface_hover);
						flat->set_border_width_all(0);
						flat->set_border_width(SIDE_TOP, 2);
						flat->set_border_color(Color(spec.accent.r, spec.accent.g, spec.accent.b, 0.35f));
					} else if (style_name == "tab_unselected" || style_name == "tab_disabled" ||
							style_name == "tabbar_background") {
						flat->set_bg_color(type_name == "TabContainer" && style_name == "panel" ?
										spec.surface_base : spec.surface_mantle);
						flat->set_border_width_all(0);
					} else if (style_name == "panel") {
						flat->set_bg_color(spec.surface_base);
					}
					continue;
				}

				// Buttons: raised at rest, hover lifts, pressed takes accent tint.
				if (type_name == "Button" || type_name == "MenuButton" || type_name == "OptionButton" ||
						type_name == "MenuBar" || type_name == "CheckBox" || type_name == "CheckButton") {
					if (!draw_center || bg.a < 0.02f) {
						continue;
					}
					Color fill = spec.surface_raised;
					Color edge = border_color;
					if (style_name == "disabled") {
						fill = spec.surface_sunken;
						edge = Color(spec.border.r, spec.border.g, spec.border.b, 0.35f);
					} else if (style_name == "pressed" || style_name == "hover_pressed") {
						fill = spec.accent_soft;
						edge = focus_color;
					} else if (style_name == "hover") {
						fill = spec.surface_hover;
						edge = Color(spec.border.r, spec.border.g, spec.border.b, 0.80f);
					}
					flat->set_bg_color(fill);
					flat->set_border_width_all(MAX(flat->get_border_width(SIDE_LEFT), 1));
					flat->set_border_color(edge);
					flat->set_corner_radius_all(radius);
					continue;
				}

				// Input wells sit below the panel surface so fields read as inset.
				if (type_name == "LineEdit" || type_name == "TextEdit" || type_name == "CodeEdit" ||
						type_name == "SpinBox") {
					flat->set_bg_color(spec.surface_sunken);
					flat->set_border_width_all(MAX(flat->get_border_width(SIDE_LEFT), 1));
					flat->set_border_color(border_color);
					flat->set_corner_radius_all(radius);
					continue;
				}

				// Floating layers (popups, dialogs, tooltips) use the overlay
				// surface with a restrained shadow and a clear hairline.
				if (type_name == "PopupPanel" || type_name == "PopupMenu" || type_name == "Window" ||
						type_name == "AcceptDialog" || type_name == "ConfirmationDialog" ||
						type_name == "TooltipPanel") {
					if (draw_center) {
						flat->set_bg_color(style_name == "panel" && type_name == "Window" ?
										spec.surface_mantle : spec.surface_overlay);
					}
					if (type_name != "Window") {
						flat->set_border_width_all(MAX(flat->get_border_width(SIDE_LEFT), 1));
						flat->set_border_color(Color(spec.border.r, spec.border.g, spec.border.b, 0.80f));
						flat->set_corner_radius_all(type_name == "TooltipPanel" ? MAX(radius - 2, 2) : radius);
					}
					if (type_name == "PopupPanel" || type_name == "PopupMenu" || type_name == "AcceptDialog" ||
							type_name == "ConfirmationDialog") {
						flat->set_shadow_color(Color(0, 0, 0, 0.34f));
						flat->set_shadow_size(12);
						flat->set_shadow_offset(Vector2(0, 3));
					}
					continue;
				}

				if (type_name == "EditorStyles" && style_name == "Background") {
					flat->set_bg_color(spec.surface_mantle);
					flat->set_draw_center(true);
					continue;
				}

				if (type_name == "Panel") {
					flat->set_bg_color(spec.surface_mantle);
					flat->set_border_color(border_color);
					continue;
				}

				if (type_name == "PanelContainer") {
					if (draw_center && bg.a >= 0.02f) {
						flat->set_bg_color(spec.surface_base);
						if (flat->get_border_width(SIDE_LEFT) > 0) {
							flat->set_border_color(border_color);
						}
					}
					continue;
				}

				if ((type_name == "Tree" || type_name == "ItemList" || type_name == "ProjectList") &&
						(style_name == "panel" || style_name == "normal")) {
					flat->set_bg_color(spec.surface_base);
					if (flat->get_border_width(SIDE_LEFT) > 0) {
						flat->set_border_color(border_color);
					}
					continue;
				}

				// Fallback: quantise the generated luminance into the surface
				// ramp so auxiliary widgets stay in the same material family.
				const bool accent_surface = style_name.contains("selected") || style_name.contains("pressed") ||
						style_name.contains("hover") || style_name.contains("focus") ||
						style_name.contains("cursor") || style_name.contains("progress");
				const bool semantic_fill = type_name == "ProgressBar" || type_name.contains("Slider");
				if (draw_center && bg.a >= 0.02f && bg.get_luminance() <= 0.72f &&
						!accent_surface && !semantic_fill) {
					const float delta = (bg.get_luminance() - base_lum) / MAX(spec.contrast, 0.08f);
					Color target = spec.surface_base;
					if (delta < -0.65f) {
						target = spec.surface_sunken;
					} else if (delta < -0.12f) {
						target = spec.surface_mantle;
					} else if (delta < 0.30f) {
						target = spec.surface_base;
					} else if (delta < 0.85f) {
						target = spec.surface_raised;
					} else {
						target = spec.surface_hover;
					}
					target.a = 1.0f;
					flat->set_bg_color(target);
				}

				const Color border = flat->get_border_color();
				if (border.a > 0.0f) {
					const bool accent_border = style_name.contains("pressed") || style_name.contains("selected");
					if (accent_border) {
						flat->set_border_color(focus_color);
					} else if (border.get_s() < 0.18f || panel_like) {
						flat->set_border_color(border_color);
					}
				}
			}
		}

		// Text hierarchy: content is warm white, secondary labels are subdued,
		// and accent is reserved for links, hover and live state.
		p_theme->set_color("font_color", "Label", spec.text);
		p_theme->set_color("font_disabled_color", "Label", spec.text_disabled);
		p_theme->set_color("font_color", "Button", spec.text);
		p_theme->set_color("font_hover_color", "Button", spec.text);
		p_theme->set_color("font_pressed_color", "Button", spec.accent_hover);
		p_theme->set_color("font_focus_color", "Button", spec.text);
		p_theme->set_color("font_disabled_color", "Button", spec.text_disabled);
		p_theme->set_color("font_color", "MenuButton", spec.text);
		p_theme->set_color("font_hover_color", "MenuButton", spec.accent_hover);
		p_theme->set_color("font_pressed_color", "MenuButton", spec.accent_hover);
		p_theme->set_color("font_color", "OptionButton", spec.text);
		p_theme->set_color("font_hover_color", "OptionButton", spec.text);
		p_theme->set_color("font_pressed_color", "OptionButton", spec.text);
		p_theme->set_color("font_disabled_color", "OptionButton", spec.text_disabled);
		p_theme->set_color("font_color", "MenuBar", spec.text_secondary);
		p_theme->set_color("font_hover_color", "MenuBar", spec.text);
		p_theme->set_color("font_pressed_color", "MenuBar", spec.accent_hover);
		p_theme->set_color("font_color", "LineEdit", spec.text);
		p_theme->set_color("font_placeholder_color", "LineEdit", spec.text_muted);
		p_theme->set_color("font_uneditable_color", "LineEdit", spec.text_muted);
		p_theme->set_color("font_selected_color", "LineEdit", spec.text);
		p_theme->set_color("caret_color", "LineEdit", spec.accent);
		p_theme->set_color("selection_color", "LineEdit", Color(spec.accent, 0.30f));
		p_theme->set_color("font_color", "TextEdit", spec.text);
		p_theme->set_color("font_placeholder_color", "TextEdit", spec.text_muted);
		p_theme->set_color("font_readonly_color", "TextEdit", spec.text_muted);
		p_theme->set_color("font_selected_color", "TextEdit", spec.text);
		p_theme->set_color("caret_color", "TextEdit", spec.accent);
		p_theme->set_color("selection_color", "TextEdit", Color(spec.accent, 0.30f));
		p_theme->set_color("font_color", "CodeEdit", spec.text);
		p_theme->set_color("line_number_color", "CodeEdit", Color(spec.text_muted, 0.85f));
		p_theme->set_color("caret_color", "CodeEdit", spec.accent);
		p_theme->set_color("selection_color", "CodeEdit", Color(spec.accent, 0.30f));
		p_theme->set_color("font_color", "ItemList", spec.text);
		p_theme->set_color("font_selected_color", "ItemList", spec.text);
		p_theme->set_color("font_disabled_color", "ItemList", spec.text_disabled);
		p_theme->set_color("guide_color", "ItemList", Color(spec.border.r, spec.border.g, spec.border.b, 0.35f));
		p_theme->set_color("font_color", "Tree", spec.text);
		p_theme->set_color("font_selected_color", "Tree", spec.text);
		p_theme->set_color("font_disabled_color", "Tree", spec.text_disabled);
		p_theme->set_color("font_hovered_color", "Tree", spec.text);
		p_theme->set_color("guide_color", "Tree", Color(spec.border.r, spec.border.g, spec.border.b, 0.35f));
		p_theme->set_color("font_color", "TabContainer", spec.text_muted);
		p_theme->set_color("font_selected_color", "TabContainer", spec.text);
		p_theme->set_color("font_unselected_color", "TabContainer", spec.text_muted);
		p_theme->set_color("font_hovered_color", "TabContainer", spec.text_secondary);
		p_theme->set_color("font_color", "TabBar", spec.text_muted);
		p_theme->set_color("font_selected_color", "TabBar", spec.text);
		p_theme->set_color("font_unselected_color", "TabBar", spec.text_muted);
		p_theme->set_color("font_hovered_color", "TabBar", spec.text_secondary);
		p_theme->set_color("font_color", "PopupMenu", spec.text);
		p_theme->set_color("font_hover_color", "PopupMenu", spec.accent_hover);
		p_theme->set_color("font_disabled_color", "PopupMenu", spec.text_disabled);
		p_theme->set_color("font_accelerator_color", "PopupMenu", spec.text_muted);
		p_theme->set_color("font_separator_color", "PopupMenu", spec.text_muted);
		p_theme->set_color("font_color", "CheckBox", spec.text);
		p_theme->set_color("font_disabled_color", "CheckBox", spec.text_disabled);
		p_theme->set_color("font_hover_color", "CheckBox", spec.text);
		p_theme->set_color("font_pressed_color", "CheckBox", spec.text);
		p_theme->set_color("font_color", "CheckButton", spec.text);
		p_theme->set_color("font_disabled_color", "CheckButton", spec.text_disabled);
		p_theme->set_color("font_color", "LinkButton", spec.accent);
		p_theme->set_color("font_hover_color", "LinkButton", spec.accent_hover);
		p_theme->set_color("font_pressed_color", "LinkButton", spec.accent_pressed);
		p_theme->set_color("font_color", "TooltipLabel", spec.text);
		p_theme->set_color("default_color", "RichTextLabel", spec.text);
		p_theme->set_color("font_selected_color", "RichTextLabel", spec.text);
		p_theme->set_color("selection_color", "RichTextLabel", Color(spec.accent, 0.30f));
		p_theme->set_color("font_color", "ProgressBar", spec.text_secondary);

		// Editor-owned semantic colors used by custom-drawn widgets.
		p_theme->set_color("base_color", "Editor", spec.surface_mantle);
		p_theme->set_color("accent_color", "Editor", spec.accent);
		p_theme->set_color("dark_color_1", "Editor", spec.surface_sunken);
		p_theme->set_color("dark_color_3", "Editor", spec.border);
		p_theme->set_color("highlight_color", "Editor", Color(spec.accent, 0.275f));
		p_theme->set_color("warning_color", "Editor", spec.warning);
		p_theme->set_color("error_color", "Editor", spec.error);
		p_theme->set_color("success_color", "Editor", spec.success);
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
		const bool neon = style == "arcade" || style == "kyoto";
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

	if (has_editor_spec(style)) {
		// Curated worlds own their text hierarchy: warm white for content,
		// muted ink for secondary labels, accent reserved for hover/selection.
		const EditorSpec spec = get_editor_spec(style);
		const Color muted = spec.text_muted;
		const Color disabled = Color(spec.text, 0.35f);
		p_theme->set_color("font_color", "Label", spec.text);
		p_theme->set_color("font_color", "Button", spec.text);
		p_theme->set_color("font_hover_color", "Button", spec.text);
		p_theme->set_color("font_pressed_color", "Button", spec.text);
		p_theme->set_color("font_disabled_color", "Button", disabled);
		p_theme->set_color("font_color", "LineEdit", spec.text);
		p_theme->set_color("font_placeholder_color", "LineEdit", muted);
		p_theme->set_color("caret_color", "LineEdit", spec.symbol);
		p_theme->set_color("font_color", "TextEdit", spec.text);
		p_theme->set_color("font_placeholder_color", "TextEdit", muted);
		p_theme->set_color("caret_color", "TextEdit", spec.symbol);
		p_theme->set_color("font_color", "ItemList", spec.text);
		p_theme->set_color("font_selected_color", "ItemList", spec.text);
		p_theme->set_color("font_color", "Tree", spec.text);
		p_theme->set_color("font_selected_color", "Tree", spec.text);
		p_theme->set_color("font_color", "TabContainer", muted);
		p_theme->set_color("font_selected_color", "TabContainer", spec.text);
		p_theme->set_color("font_hovered_color", "TabContainer", spec.text);
		p_theme->set_color("font_color", "PopupMenu", spec.text);
		p_theme->set_color("font_disabled_color", "PopupMenu", disabled);
		p_theme->set_color("font_color", "CheckBox", spec.text);
		p_theme->set_color("font_color", "CheckButton", spec.text);
		p_theme->set_color("font_color", "TooltipLabel", spec.text);
		p_theme->set_color("default_color", "RichTextLabel", spec.text);
	}
}
