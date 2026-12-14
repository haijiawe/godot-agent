#include "resource/image_compare.h"

#include "agent_host.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/os/os.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

namespace agent {

namespace {

constexpr int64_t COMPARE_MAX_PIXELS = 4096LL * 4096LL;

Ref<Image> load_image(const String &p_path, ToolResult &r_failure) {
	Ref<Image> image;
	image.instantiate();
	const Error error = image->load(p_path);
	if (error != OK) {
		Dictionary data;
		data["path"] = p_path;
		data["error"] = int(error);
		r_failure = ToolResult::failure("not_found", "image could not be loaded", data);
		return Ref<Image>();
	}
	if (image->is_empty()) {
		Dictionary data;
		data["path"] = p_path;
		r_failure = ToolResult::failure("not_found", "image has no pixels", data);
		return Ref<Image>();
	}
	if (int64_t(image->get_width()) * int64_t(image->get_height()) > COMPARE_MAX_PIXELS) {
		Dictionary data;
		data["path"] = p_path;
		data["width"] = image->get_width();
		data["height"] = image->get_height();
		r_failure = ToolResult::failure("too_large", "image exceeds the comparison budget", data);
		return Ref<Image>();
	}
	if (image->get_format() != Image::FORMAT_RGBA8) {
		image->convert(Image::FORMAT_RGBA8);
	}
	return image;
}

Dictionary rect_json(int p_x, int p_y, int p_w, int p_h, int p_diff = -1, double p_ratio = -1.0) {
	Dictionary item;
	item["x"] = p_x;
	item["y"] = p_y;
	item["w"] = p_w;
	item["h"] = p_h;
	if (p_diff >= 0) {
		item["diff_pixels"] = p_diff;
	}
	if (p_ratio >= 0.0) {
		item["ratio"] = p_ratio;
	}
	return item;
}

} // namespace

ToolResult tool_image_compare(ToolContext &p_ctx) {
	const uint64_t started = OS::get_singleton()->get_ticks_msec();
	for (const char *required : { "a", "b" }) {
		if (!p_ctx.args.has(required) || String(p_ctx.args[required]).strip_edges().is_empty()) {
			Dictionary data;
			data["param"] = required;
			data["expected"] = "res:// or user:// image path";
			return ToolResult::failure("invalid_params", "image.compare needs two image paths", data);
		}
	}
	const String path_a = String(p_ctx.args["a"]).strip_edges();
	const String path_b = String(p_ctx.args["b"]).strip_edges();
	double tolerance = 0.02;
	if (p_ctx.args.has("tolerance")) {
		tolerance = CLAMP(double(p_ctx.args["tolerance"]), 0.0, 1.0);
	}
	int grid = 8;
	if (p_ctx.args.has("grid")) {
		grid = CLAMP(int(p_ctx.args["grid"]), 1, 32);
	}
	int max_regions = 5;
	if (p_ctx.args.has("max_regions")) {
		max_regions = CLAMP(int(p_ctx.args["max_regions"]), 1, 32);
	}

	ToolResult failure;
	const Ref<Image> image_a = load_image(path_a, failure);
	if (image_a.is_null()) {
		return failure;
	}
	const Ref<Image> image_b = load_image(path_b, failure);
	if (image_b.is_null()) {
		return failure;
	}

	const int width_a = image_a->get_width();
	const int height_a = image_a->get_height();
	const int width_b = image_b->get_width();
	const int height_b = image_b->get_height();
	const bool size_mismatch = width_a != width_b || height_a != height_b;
	const int width = MIN(width_a, width_b);
	const int height = MIN(height_a, height_b);
	if (width <= 0 || height <= 0) {
		return ToolResult::failure("invalid_params", "one image has no overlapping area with the other",
				Dictionary());
	}

	const uint8_t *data_a = image_a->get_data().ptr();
	const uint8_t *data_b = image_b->get_data().ptr();
	const int64_t stride_a = int64_t(width_a) * 4;
	const int64_t stride_b = int64_t(width_b) * 4;
	const int channel_limit = int(Math::round(tolerance * 255.0));

	int64_t diff_pixels = 0;
	int64_t compared_pixels = 0;
	double delta_sum = 0.0;
	int min_x = width, min_y = height, max_x = -1, max_y = -1;

	Vector<int> cell_counts;
	cell_counts.resize(grid * grid);
	for (int i = 0; i < cell_counts.size(); i++) {
		cell_counts.write[i] = 0;
	}
	// A mask is only built when a diff image is requested: it costs one byte per
	// pixel and most comparisons never write one.
	Vector<uint8_t> mask;
	const bool want_output = p_ctx.args.has("output") && !String(p_ctx.args["output"]).strip_edges().is_empty();
	if (want_output) {
		mask.resize(int64_t(width) * int64_t(height));
		for (int64_t i = 0; i < int64_t(mask.size()); i++) {
			mask.write[i] = 0;
		}
	}

	for (int y = 0; y < height; y++) {
		const uint8_t *row_a = data_a + int64_t(y) * stride_a;
		const uint8_t *row_b = data_b + int64_t(y) * stride_b;
		const int cell_y = MIN(grid - 1, int((int64_t(y) * grid) / height));
		for (int x = 0; x < width; x++) {
			const uint8_t *pixel_a = row_a + int64_t(x) * 4;
			const uint8_t *pixel_b = row_b + int64_t(x) * 4;
			int delta = 0;
			for (int c = 0; c < 4; c++) {
				const int left = int(pixel_a[c]);
				const int right = int(pixel_b[c]);
				const int channel = left > right ? left - right : right - left;
				if (channel > delta) {
					delta = channel;
				}
				delta_sum += double(channel);
			}
			compared_pixels++;
			if (delta > channel_limit) {
				diff_pixels++;
				const int cell_x = MIN(grid - 1, int((int64_t(x) * grid) / width));
				cell_counts.write[cell_y * grid + cell_x] += 1;
				if (x < min_x) {
					min_x = x;
				}
				if (y < min_y) {
					min_y = y;
				}
				if (x > max_x) {
					max_x = x;
				}
				if (y > max_y) {
					max_y = y;
				}
				if (want_output) {
					mask.write[int64_t(y) * int64_t(width) + int64_t(x)] = 1;
				}
			}
		}
	}

	// Pixels that exist in only one image count as different: a resize is a
	// change, not a pass.
	int64_t extra_pixels = 0;
	if (size_mismatch) {
		const int64_t area_a = int64_t(width_a) * int64_t(height_a);
		const int64_t area_b = int64_t(width_b) * int64_t(height_b);
		const int64_t overlap = int64_t(width) * int64_t(height);
		extra_pixels = (area_a - overlap) + (area_b - overlap);
	}

	Array regions;
	for (int i = 0; i < grid * grid; i++) {
		if (cell_counts[i] <= 0) {
			continue;
		}
		const int cell_x = i % grid;
		const int cell_y = i / grid;
		const int x0 = int((int64_t(cell_x) * width) / grid);
		const int x1 = int((int64_t(cell_x + 1) * width) / grid);
		const int y0 = int((int64_t(cell_y) * height) / grid);
		const int y1 = int((int64_t(cell_y + 1) * height) / grid);
		const int cell_area = MAX(1, (x1 - x0) * (y1 - y0));
		regions.push_back(rect_json(x0, y0, x1 - x0, y1 - y0, cell_counts[i], double(cell_counts[i]) / double(cell_area)));
	}
	// Sort by diff count, descending, and keep the requested number of regions.
	for (int i = 0; i < regions.size(); i++) {
		for (int j = i + 1; j < regions.size(); j++) {
			if (int(Dictionary(regions[j]).get("diff_pixels", 0)) > int(Dictionary(regions[i]).get("diff_pixels", 0))) {
				const Variant swap = regions[i];
				regions[i] = regions[j];
				regions[j] = swap;
			}
		}
	}
	while (regions.size() > max_regions) {
		regions.remove_at(regions.size() - 1);
	}

	const int64_t total = compared_pixels + extra_pixels;
	const double diff_ratio = total > 0 ? double(diff_pixels + extra_pixels) / double(total) : 0.0;
	const double mean_delta = compared_pixels > 0 ? delta_sum / (double(compared_pixels) * 4.0 * 255.0) : 0.0;

	Dictionary data;
	data["a"] = path_a;
	data["b"] = path_b;
	data["same"] = diff_pixels == 0 && !size_mismatch;
	data["diff_pixels"] = diff_pixels;
	data["extra_pixels"] = extra_pixels;
	data["total_pixels"] = total;
	data["diff_ratio"] = diff_ratio;
	data["mean_delta"] = mean_delta;
	data["tolerance"] = tolerance;
	data["size_mismatch"] = size_mismatch;
	Dictionary size;
	size["a"] = Vector2i(width_a, height_a);
	size["b"] = Vector2i(width_b, height_b);
	data["size"] = size;
	if (max_x >= 0) {
		data["bbox"] = rect_json(min_x, min_y, max_x - min_x + 1, max_y - min_y + 1, diff_pixels);
	} else {
		data["bbox"] = Dictionary();
	}
	data["regions"] = regions;

	if (want_output) {
		const String output = String(p_ctx.args["output"]).strip_edges();
		const String logical = output.begins_with("res://") || output.begins_with("user://") ? output : "res://" + output.trim_prefix("/");
		const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(logical);
		if (!resolved.ok) {
			Dictionary payload;
			payload["path"] = logical;
			payload["reason"] = resolved.error_message;
			return ToolResult::failure("invalid_params", "output path is outside the project sandbox", payload);
		}
		if (logical.get_extension().to_lower() != "png") {
			Dictionary payload;
			payload["path"] = logical;
			payload["expected"] = ".png";
			return ToolResult::failure("invalid_params", "the diff image must be written as .png", payload);
		}
		const bool overwrite = p_ctx.args.has("overwrite") && bool(p_ctx.args["overwrite"]);
		const bool exists = FileAccess::exists(resolved.absolute);
		data["output_path"] = logical;
		data["output_written"] = false;
		if (exists && !overwrite) {
			Dictionary payload;
			payload["path"] = logical;
			payload["exists"] = true;
			payload["fix"] = "pass overwrite=true to replace the existing diff image";
			payload["diff_ratio"] = diff_ratio;
			payload["same"] = diff_pixels == 0 && !size_mismatch;
			payload["bbox"] = data["bbox"];
			payload["regions"] = regions;
			return ToolResult::failure("precondition_failed", "diff image already exists", payload);
		}
		if (!p_ctx.dry_run) {
			Ref<Image> diff_image;
			diff_image.instantiate();
			diff_image->initialize_data(width, height, false, Image::FORMAT_RGBA8);
			Vector<uint8_t> out = diff_image->get_data();
			for (int y = 0; y < height; y++) {
				const uint8_t *row_a = data_a + int64_t(y) * stride_a;
				uint8_t *row_out = out.ptrw() + int64_t(y) * int64_t(width) * 4;
				for (int x = 0; x < width; x++) {
					const bool marked = mask[int64_t(y) * int64_t(width) + int64_t(x)] != 0;
					uint8_t *pixel = row_out + int64_t(x) * 4;
					if (marked) {
						pixel[0] = 255;
						pixel[1] = 0;
						pixel[2] = 255;
						pixel[3] = 255;
					} else {
						// Keep the baseline visible but dimmed, so the diff reads as
						// an overlay on the thing that changed.
						pixel[0] = uint8_t(row_a[x * 4 + 0] / 2);
						pixel[1] = uint8_t(row_a[x * 4 + 1] / 2);
						pixel[2] = uint8_t(row_a[x * 4 + 2] / 2);
						pixel[3] = 255;
					}
				}
			}
			diff_image->set_data(width, height, false, Image::FORMAT_RGBA8, out);
			const Error error = diff_image->save_png(resolved.absolute);
			if (error != OK) {
				Dictionary payload;
				payload["path"] = logical;
				payload["error"] = int(error);
				return ToolResult::failure("write_failed", "diff image could not be written", payload);
			}
			data["output_written"] = true;
		}
	}

	data["elapsed_ms"] = int64_t(OS::get_singleton()->get_ticks_msec()) - int64_t(started);
	if (diff_pixels > 0) {
		data["hint"] = "Compare the regions array first: a large ratio with one small region is usually a layout shift, many small regions are usually text or antialiasing.";
	}
	return ToolResult::success(data);
}

} // namespace agent