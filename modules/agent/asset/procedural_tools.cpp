/**************************************************************************/
/*  procedural_tools.cpp                                                  */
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

#include "asset/procedural_tools.h"

#include "core/config/project_settings.h"
#include "core/core_bind.h"
#include "core/errors.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/io/resource_saver.h"
#include "core/math/math_funcs.h"
#include "core/math/random_number_generator.h"
#include "scene/resources/audio/audio_stream_wav.h"
#ifdef TOOLS_ENABLED
#include "editor/file_system/editor_file_system.h"
#endif

namespace agent {

namespace {

constexpr int PROC_MAX_TEXTURE_SIZE = 2048;
constexpr int PROC_MAX_SOUND_MS = 5000;
constexpr int PROC_MAX_SOUND_RATE = 48000;
constexpr int PROC_MIN_SOUND_RATE = 8000;
constexpr int PROC_MAX_PREVIEW_SIZE = 1024;

ToolResult proc_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

bool proc_color(const Variant &p_value, Color &r_color) {
	if (p_value.get_type() == Variant::STRING) {
		const String text = String(p_value).strip_edges();
		if (text.is_empty()) {
			return false;
		}
		const Color parsed = Color::from_string(text, Color(-1, -1, -1, -1));
		if (parsed.r < 0.0f) {
			return false;
		}
		r_color = parsed;
		return true;
	}
	if (p_value.get_type() == Variant::ARRAY) {
		const Array values = p_value;
		if (values.size() >= 3) {
			r_color = Color(float(values[0]), float(values[1]), float(values[2]), values.size() >= 4 ? float(values[3]) : 1.0f);
			return true;
		}
	}
	return false;
}

Array proc_colors(const Dictionary &p_args, const Array &p_defaults) {
	Array colors;
	if (p_args.has("colors") && p_args["colors"].get_type() == Variant::ARRAY) {
		const Array raw = p_args["colors"];
		for (int i = 0; i < raw.size() && colors.size() < 4; i++) {
			Color color;
			if (proc_color(raw[i], color)) {
				colors.push_back(color);
			}
		}
	}
	if (colors.is_empty()) {
		return p_defaults.duplicate();
	}
	return colors;
}

Color proc_pick(const Array &p_colors, int p_index) {
	if (p_colors.is_empty()) {
		return Color(1, 1, 1, 1);
	}
	return p_colors[CLAMP(p_index, 0, p_colors.size() - 1)];
}

float proc_hash(int p_x, int p_y, int p_seed) {
	uint32_t h = uint32_t(p_x) * 374761393u + uint32_t(p_y) * 668265263u + uint32_t(p_seed) * 2147483647u;
	h = (h ^ (h >> 13)) * 1274126177u;
	h = h ^ (h >> 16);
	return float(h & 0xFFFFFFu) / float(0xFFFFFFu);
}

void proc_fill_noise(const Ref<Image> &p_image, const Array &p_colors, int p_seed, bool p_clouds) {
	const int w = p_image->get_width();
	const int h = p_image->get_height();
	const Color dark = proc_pick(p_colors, 0);
	const Color light = proc_pick(p_colors, 1);
	const int gw = p_clouds ? 6 : 24;
	const int gh = p_clouds ? 6 : 24;
	const int octaves = p_clouds ? 4 : 2;

	Vector<float> grid;
	grid.resize(gw * gh);
	RandomNumberGenerator rng;
	rng.set_seed(uint64_t(p_seed));
	for (int i = 0; i < grid.size(); i++) {
		grid.write[i] = rng.randf();
	}

	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const float u = (w <= 1) ? 0.0f : float(x) / float(w - 1);
			const float v = (h <= 1) ? 0.0f : float(y) / float(h - 1);
			float total = 0.0f;
			float weight = 1.0f;
			float scale = 1.0f;
			for (int octave = 0; octave < octaves; octave++) {
				const float sx = u * float(gw - 1) * scale;
				const float sy = v * float(gh - 1) * scale;
				const int x0 = CLAMP(int(Math::floor(sx)), 0, gw - 1);
				const int y0 = CLAMP(int(Math::floor(sy)), 0, gh - 1);
				const int x1 = MIN(x0 + 1, gw - 1);
				const int y1 = MIN(y0 + 1, gh - 1);
				const float fx = sx - float(x0);
				const float fy = sy - float(y0);
				const float a = grid[y0 * gw + x0];
				const float b = grid[y0 * gw + x1];
				const float c = grid[y1 * gw + x0];
				const float d = grid[y1 * gw + x1];
				const float top = a + (b - a) * fx;
				const float bottom = c + (d - c) * fx;
				total += (top + (bottom - top) * fy) * weight;
				weight *= 0.5f;
				scale *= 2.0f;
			}
			p_image->set_pixel(x, y, dark.lerp(light, CLAMP(total, 0.0f, 1.0f)));
		}
	}
}

void proc_fill_bricks(const Ref<Image> &p_image, const Array &p_colors, int p_seed, int p_cell) {
	const int w = p_image->get_width();
	const int h = p_image->get_height();
	const Color base = proc_pick(p_colors, 0);
	const Color mortar = proc_pick(p_colors, 1);
	const int brick_w = MAX(8, p_cell * 2);
	const int brick_h = MAX(6, p_cell);
	const int gap = MAX(1, p_cell / 8);

	for (int y = 0; y < h; y++) {
		const int row = y / brick_h;
		const int shift = (row & 1) ? brick_w / 2 : 0;
		for (int x = 0; x < w; x++) {
			const int local_x = (x + shift) % brick_w;
			const int local_y = y % brick_h;
			if (local_x < gap || local_y < gap) {
				p_image->set_pixel(x, y, mortar);
				continue;
			}
			const int brick_index = (x + shift) / brick_w;
			const float shade = 0.85f + proc_hash(brick_index, row, p_seed) * 0.3f;
			p_image->set_pixel(x, y, Color(base.r * shade, base.g * shade, base.b * shade, base.a));
		}
	}
}

void proc_fill_checker(const Ref<Image> &p_image, const Array &p_colors, int p_cell) {
	const int w = p_image->get_width();
	const int h = p_image->get_height();
	const Color a = proc_pick(p_colors, 0);
	const Color b = proc_pick(p_colors, 1);
	const int cell = MAX(2, p_cell);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const bool odd = ((x / cell) + (y / cell)) & 1;
			p_image->set_pixel(x, y, odd ? b : a);
		}
	}
}

void proc_fill_gradient(const Ref<Image> &p_image, const Array &p_colors) {
	const int w = p_image->get_width();
	const int h = p_image->get_height();
	const Color top = proc_pick(p_colors, 0);
	const Color bottom = proc_pick(p_colors, 1);
	for (int y = 0; y < h; y++) {
		const float t = (h <= 1) ? 0.0f : float(y) / float(h - 1);
		const Color row = top.lerp(bottom, t);
		for (int x = 0; x < w; x++) {
			p_image->set_pixel(x, y, row);
		}
	}
}

void proc_fill_stars(const Ref<Image> &p_image, const Array &p_colors, int p_seed) {
	const int w = p_image->get_width();
	const int h = p_image->get_height();
	const Color background = proc_pick(p_colors, 0);
	const Color star = proc_pick(p_colors, 1);
	RandomNumberGenerator rng;
	rng.set_seed(uint64_t(p_seed));

	p_image->fill(background);
	const int count = MAX(1, (w * h) / 1500);
	for (int i = 0; i < count; i++) {
		const int x = rng.randi_range(0, w - 1);
		const int y = rng.randi_range(0, h - 1);
		const int radius = rng.randi_range(0, 1);
		const float alpha = 0.35f + rng.randf() * 0.65f;
		for (int dy = -radius; dy <= radius; dy++) {
			for (int dx = -radius; dx <= radius; dx++) {
				const int px = x + dx;
				const int py = y + dy;
				if (px < 0 || py < 0 || px >= w || py >= h) {
					continue;
				}
				p_image->set_pixel(px, py, Color(star.r, star.g, star.b, alpha));
			}
		}
	}
}

void proc_fill_tiles(const Ref<Image> &p_image, const Array &p_colors, int p_seed, int p_cell) {
	const int w = p_image->get_width();
	const int h = p_image->get_height();
	const Color base = proc_pick(p_colors, 0);
	const Color line = proc_pick(p_colors, 1);
	const int cell = MAX(4, p_cell);
	const int line_width = MAX(1, p_cell / 16);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const int tx = x % cell;
			const int ty = y % cell;
			if (tx < line_width || ty < line_width) {
				p_image->set_pixel(x, y, line);
				continue;
			}
			const float shade = 0.9f + proc_hash(x / cell, y / cell, p_seed) * 0.2f;
			p_image->set_pixel(x, y, Color(base.r * shade, base.g * shade, base.b * shade, base.a));
		}
	}
}

void proc_fill_stripes(const Ref<Image> &p_image, const Array &p_colors, int p_cell) {
	const int w = p_image->get_width();
	const int h = p_image->get_height();
	const Color a = proc_pick(p_colors, 0);
	const Color b = proc_pick(p_colors, 1);
	const int cell = MAX(2, p_cell);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const bool odd = ((x + y) / cell) & 1;
			p_image->set_pixel(x, y, odd ? b : a);
		}
	}
}

Dictionary proc_preview(const Ref<Image> &p_image, int p_max_size) {
	Ref<Image> preview;
	preview.instantiate();
	preview->copy_internals_from(p_image);
	int width = preview->get_width();
	int height = preview->get_height();
	if (width > p_max_size || height > p_max_size) {
		const float ratio = float(p_max_size) / float(MAX(width, height));
		width = MAX(1, int(float(width) * ratio));
		height = MAX(1, int(float(height) * ratio));
		preview->resize(width, height, Image::INTERPOLATE_LANCZOS);
	}
	Dictionary out;
	out["mime"] = "image/png";
	out["base64"] = CoreBind::Marshalls::get_singleton()->raw_to_base64(preview->save_png_to_buffer());
	out["width"] = preview->get_width();
	out["height"] = preview->get_height();
	return out;
}

} // namespace

// A game that ships with flat ColorRects reads as a prototype no matter how
// correct the logic is. This turns a kind name plus two colors into a real
// texture, so the model can dress a level without any external asset.
ToolResult tool_image_generate(ToolContext &p_ctx) {
	ProjectSettings *settings = ProjectSettings::get_singleton();
	if (settings == nullptr) {
		return proc_failure("unsupported", "ProjectSettings singleton is unavailable");
	}
	const String kind = String(p_ctx.args.get("kind", "bricks")).strip_edges().to_lower();
	const int width = CLAMP(int(p_ctx.args.get("width", 512)), 8, PROC_MAX_TEXTURE_SIZE);
	const int height = CLAMP(int(p_ctx.args.get("height", width)), 8, PROC_MAX_TEXTURE_SIZE);
	const int seed = int(p_ctx.args.get("seed", 0));
	const int cell = CLAMP(int(p_ctx.args.get("cell", 32)), 2, 512);

	Array defaults;
	if (kind == "bricks") {
		defaults.push_back(Color::html("#8a5a44"));
		defaults.push_back(Color::html("#241a15"));
	} else if (kind == "checker") {
		defaults.push_back(Color::html("#f0f0f0"));
		defaults.push_back(Color::html("#1e1e1e"));
	} else if (kind == "gradient") {
		defaults.push_back(Color::html("#1b2838"));
		defaults.push_back(Color::html("#66c0f4"));
	} else if (kind == "stars") {
		defaults.push_back(Color::html("#050510"));
		defaults.push_back(Color::html("#ffffff"));
	} else if (kind == "tiles") {
		defaults.push_back(Color::html("#5a5f66"));
		defaults.push_back(Color::html("#1d2126"));
	} else if (kind == "stripes") {
		defaults.push_back(Color::html("#e0e0e0"));
		defaults.push_back(Color::html("#303030"));
	} else if (kind == "clouds") {
		defaults.push_back(Color::html("#0b1020"));
		defaults.push_back(Color::html("#8fb8ff"));
	} else if (kind == "noise") {
		defaults.push_back(Color::html("#000000"));
		defaults.push_back(Color::html("#ffffff"));
	} else {
		Dictionary data;
		data["expected"] = "bricks|checker|gradient|stars|tiles|stripes|clouds|noise";
		return proc_failure("invalid_params", vformat("unknown kind \"%s\"", kind), data);
	}

	Ref<Image> image = Image::create_empty(width, height, false, Image::FORMAT_RGBA8);
	const Array colors = proc_colors(p_ctx.args, defaults);

	if (kind == "bricks") {
		proc_fill_bricks(image, colors, seed, cell);
	} else if (kind == "checker") {
		proc_fill_checker(image, colors, cell);
	} else if (kind == "gradient") {
		proc_fill_gradient(image, colors);
	} else if (kind == "stars") {
		proc_fill_stars(image, colors, seed);
	} else if (kind == "tiles") {
		proc_fill_tiles(image, colors, seed, cell);
	} else if (kind == "stripes") {
		proc_fill_stripes(image, colors, cell);
	} else if (kind == "clouds") {
		proc_fill_noise(image, colors, seed, true);
	} else {
		proc_fill_noise(image, colors, seed, false);
	}

	const String path = String(p_ctx.args.get("path", "res://art/" + kind + ".png")).strip_edges();
	if (!path.begins_with("res://") || path.contains("..") || !path.ends_with(".png")) {
		return proc_failure("invalid_params", "path must be a res:// .png file");
	}
	const bool save = p_ctx.args.has("save") ? bool(p_ctx.args["save"]) : true;
	const bool overwrite = p_ctx.args.has("overwrite") ? bool(p_ctx.args["overwrite"]) : false;
	const String abs = settings->globalize_path(path);

	Dictionary data;
	data["kind"] = kind;
	data["path"] = path;
	data["width"] = width;
	data["height"] = height;
	data["saved"] = false;

	if (save && FileAccess::exists(abs) && !overwrite) {
		data["fix"] = TTR("The texture already exists: pass overwrite=true to replace it, or choose another path");
		return proc_failure("precondition_failed", "target exists", data);
	}
	if (save && p_ctx.dry_run) {
		data["would_save"] = true;
	} else if (save) {
		const String dir = abs.get_base_dir();
		DirAccess::make_dir_recursive_absolute(dir);
		const Error error = image->save_png(abs);
		if (error != OK) {
			data["fix"] = TTR("Cannot write the texture: check that the project directory is writable");
			return proc_failure("failed", vformat("save_png returned %d", int(error)), data);
		}
		data["saved"] = true;
		// A PNG on disk is not a texture: the game loads the imported resource.
		// The scan is asynchronous by design (one file per frame inside the
		// editor), so queue it here rather than importing a path the filesystem
		// has not discovered yet.
#ifdef TOOLS_ENABLED
		if (EditorFileSystem *file_system = EditorFileSystem::get_singleton()) {
			file_system->scan();
			data["import_queued"] = true;
			data["import_hint"] = TTR("The editor imports the new texture on its next frames; call resource.import_status before playtest if you need to wait for it");
		}
#endif
	}

	const bool include_preview = p_ctx.args.has("include_preview") ? bool(p_ctx.args["include_preview"]) : true;
	if (include_preview) {
		const int max_size = CLAMP(int(p_ctx.args.get("max_size", 384)), 64, PROC_MAX_PREVIEW_SIZE);
		data["preview"] = proc_preview(image, max_size);
		data["preview_mime"] = "image/png";
	}
	return ToolResult::success(data);
}

namespace {

double proc_tone_at(const String &p_kind, double p_progress, double p_pitch, double p_duration) {
	if (p_kind == "coin") {
		return p_progress < 0.4 ? p_pitch * 2.0 : p_pitch * 3.0;
	}
	if (p_kind == "jump") {
		return p_pitch * (0.5 + p_progress);
	}
	if (p_kind == "hit") {
		return p_pitch * 0.5;
	}
	if (p_kind == "explode") {
		return 60.0;
	}
	if (p_kind == "laser") {
		return p_pitch * 4.0 * (1.0 - p_progress) + p_pitch * 0.3;
	}
	if (p_kind == "powerup") {
		const int step = MIN(3, int(p_progress * 4.0));
		return p_pitch * (1.0 + step * 0.5);
	}
	if (p_kind == "click") {
		return p_pitch * 2.0;
	}
	if (p_kind == "step") {
		return p_pitch * 0.5;
	}
	return p_pitch;
}

double proc_noise_mix(const String &p_kind) {
	if (p_kind == "hit" || p_kind == "noise" || p_kind == "explode") {
		return 1.0;
	}
	if (p_kind == "step") {
		return 0.5;
	}
	return 0.0;
}

} // namespace

// The same story as textures: a silent game feels unfinished. Synthesize the
// handful of sounds a prototype actually needs, offline and deterministic.
ToolResult tool_audio_generate(ToolContext &p_ctx) {
	ProjectSettings *settings = ProjectSettings::get_singleton();
	if (settings == nullptr) {
		return proc_failure("unsupported", "ProjectSettings singleton is unavailable");
	}
	const String kind = String(p_ctx.args.get("kind", "coin")).strip_edges().to_lower();
	const int duration_ms = CLAMP(int(p_ctx.args.get("duration_ms", 300)), 10, PROC_MAX_SOUND_MS);
	const double pitch = CLAMP(double(p_ctx.args.get("pitch", 440.0)), 20.0, 8000.0);
	const double volume = CLAMP(double(p_ctx.args.get("volume", 0.8)), 0.0, 1.0);
	const int rate = CLAMP(int(p_ctx.args.get("mix_rate", 44100)), PROC_MIN_SOUND_RATE, PROC_MAX_SOUND_RATE);
	const bool loop = p_ctx.args.has("loop") ? bool(p_ctx.args["loop"]) : false;
	const String format = String(p_ctx.args.get("format", "tres")).strip_edges().to_lower();

	Array allowed;
	allowed.push_back("coin");
	allowed.push_back("jump");
	allowed.push_back("hit");
	allowed.push_back("explode");
	allowed.push_back("laser");
	allowed.push_back("powerup");
	allowed.push_back("click");
	allowed.push_back("step");
	allowed.push_back("wave");
	allowed.push_back("noise");
	if (!allowed.has(kind)) {
		Dictionary data;
		data["expected"] = allowed;
		return proc_failure("invalid_params", vformat("unknown kind \"%s\"", kind), data);
	}
	if (format != "tres" && format != "wav") {
		return proc_failure("invalid_params", "format must be tres or wav");
	}
	if (loop && (kind == "click" || kind == "hit" || kind == "explode")) {
		return proc_failure("invalid_params", "one-shot kinds cannot loop; use wave or noise for a looping bed");
	}

	const int frames = MAX(1, int(int64_t(rate) * duration_ms / 1000));
	const double duration = double(frames) / double(rate);
	const double tau = Math::PI * 2.0;
	const double noise_mix = proc_noise_mix(kind);

	RandomNumberGenerator rng;
	rng.set_seed(uint64_t(int(p_ctx.args.get("seed", 7))));
	Vector<uint8_t> pcm;
	pcm.resize(frames * 2);
	int16_t *samples = reinterpret_cast<int16_t *>(pcm.ptrw());

	double phase = 0.0;
	for (int i = 0; i < frames; i++) {
		const double t = double(i) / double(rate);
		const double progress = duration <= 0.0 ? 1.0 : t / duration;
		const double freq = proc_tone_at(kind, progress, pitch, duration);
		phase += tau * freq / double(rate);

		double amp = 1.0;
		if (kind == "coin") {
			amp = (1.0 - progress) * (1.0 - progress);
		} else if (kind == "jump") {
			amp = (1.0 - progress) * (1.0 - progress);
		} else if (kind == "hit") {
			amp = (1.0 - progress) * (1.0 - progress);
		} else if (kind == "explode") {
			amp = Math::pow(1.0 - progress, 1.6);
		} else if (kind == "laser") {
			amp = 1.0 - progress;
		} else if (kind == "click") {
			amp = progress < 0.15 ? 1.0 : 0.0;
		} else if (kind == "step") {
			amp = 1.0 - progress;
		} else if (kind == "noise") {
			amp = 1.0 - progress;
		}

		// Fade the first and last few milliseconds so the file does not click.
		const double attack = MIN(1.0, t * 400.0);
		const double release = MIN(1.0, (duration - t) * 400.0);
		amp *= MIN(attack, release);

		const double tone = Math::sin(phase);
		const double noise = rng.randf() * 2.0 - 1.0;
		double mixed = 0.0;
		if (kind == "explode") {
			mixed = noise * 0.75 + tone * 0.25;
		} else {
			mixed = tone * (1.0 - noise_mix) + noise * noise_mix;
		}
		double value = mixed * amp * volume;
		value = CLAMP(value, -1.0, 1.0);
		samples[i] = int16_t(Math::round(value * 32767.0));
	}

	Ref<AudioStreamWAV> stream;
	stream.instantiate();
	stream->set_format(AudioStreamWAV::FORMAT_16_BITS);
	stream->set_mix_rate(rate);
	stream->set_stereo(false);
	stream->set_data(pcm);
	if (loop) {
		stream->set_loop_mode(AudioStreamWAV::LOOP_FORWARD);
		stream->set_loop_begin(0);
		stream->set_loop_end(frames);
	} else {
		stream->set_loop_mode(AudioStreamWAV::LOOP_DISABLED);
	}

	const String default_path = String("res://audio/") + kind + (format == "wav" ? ".wav" : ".tres");
	const String path = String(p_ctx.args.get("path", default_path)).strip_edges();
	if (!path.begins_with("res://") || path.contains("..")) {
		return proc_failure("invalid_params", "path must be a res:// path");
	}
	const String extension = path.get_extension().to_lower();
	if (extension != format) {
		Dictionary data;
		data["path"] = path;
		data["format"] = format;
		data["fix"] = TTR("path extension must match format: .tres for a ready-to-play stream, .wav for a plain file");
		return proc_failure("invalid_params", "path extension does not match format", data);
	}
	const bool save = p_ctx.args.has("save") ? bool(p_ctx.args["save"]) : true;
	const bool overwrite = p_ctx.args.has("overwrite") ? bool(p_ctx.args["overwrite"]) : false;
	const String abs = settings->globalize_path(path);

	Dictionary data;
	data["kind"] = kind;
	data["path"] = path;
	data["duration_ms"] = duration_ms;
	data["frames"] = frames;
	data["mix_rate"] = rate;
	data["loop"] = loop;
	data["saved"] = false;

	if (save && FileAccess::exists(abs) && !overwrite) {
		data["fix"] = TTR("The sound already exists: pass overwrite=true to replace it, or choose another path");
		return proc_failure("precondition_failed", "target exists", data);
	}
	if (save && p_ctx.dry_run) {
		data["would_save"] = true;
		return ToolResult::success(data);
	}
	if (save) {
		const String dir = abs.get_base_dir();
		DirAccess::make_dir_recursive_absolute(dir);
		Error error = OK;
		if (format == "wav") {
			error = stream->save_to_wav(abs);
		} else {
			error = ResourceSaver::save(stream, abs);
		}
		if (error != OK) {
			data["fix"] = TTR("Cannot write the sound: check that the project directory is writable");
			return proc_failure("failed", vformat("save returned %d", int(error)), data);
		}
		data["saved"] = true;
		// A .tres is loaded directly; a .wav is a source asset and must be
		// imported before the game can play it.
#ifdef TOOLS_ENABLED
		if (format == "wav") {
			if (EditorFileSystem *file_system = EditorFileSystem::get_singleton()) {
				file_system->scan();
				data["import_queued"] = true;
			}
		}
#endif
	}
	return ToolResult::success(data);
}

} // namespace agent
