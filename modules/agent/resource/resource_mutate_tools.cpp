/**************************************************************************/
/*  resource_mutate_tools.cpp                                             */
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

#include "resource/resource_mutate_internal.h"

namespace agent {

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
		data["preview"] = image_preview_json(image, max_size);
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
		attach_image_preview(args, image, data);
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
			draw_polyline(image, points, float(thickness) * 0.5f, color, closed);
		} else if (shape == "line") {
			draw_polyline(image, points, float(thickness) * 0.5f, color, closed);
		} else if (shape == "rect") {
			if (fill) {
				fill_rect(image, rect, color);
			}
			const int outline = stroke_width > 0 ? stroke_width : (fill ? 0 : thickness);
			if (outline > 0) {
				const float half = float(outline) * 0.5f;
				const Vector2 a(rect.position);
				const Vector2 b(rect.position.x + rect.size.x, rect.position.y);
				const Vector2 c(rect.position.x + rect.size.x, rect.position.y + rect.size.y);
				const Vector2 d(rect.position.x, rect.position.y + rect.size.y);
				draw_line(image, a, b, half, fill ? stroke_color : color);
				draw_line(image, b, c, half, fill ? stroke_color : color);
				draw_line(image, c, d, half, fill ? stroke_color : color);
				draw_line(image, d, a, half, fill ? stroke_color : color);
			}
		} else if (shape == "ellipse") {
			if (fill) {
				fill_ellipse(image, rect, color);
			}
			const int outline = stroke_width > 0 ? stroke_width : (fill ? 0 : thickness);
			if (outline > 0) {
				draw_ellipse(image, rect, float(outline) * 0.5f, fill ? stroke_color : color);
			}
		} else if (shape == "polygon") {
			if (fill) {
				fill_polygon(image, points, color);
			}
			const int outline = stroke_width > 0 ? stroke_width : (fill ? 0 : thickness);
			if (outline > 0) {
				draw_polyline(image, points, float(outline) * 0.5f, fill ? stroke_color : color, true);
			}
		}
		store.bump_revision(target.handle);
		data["undo_recorded"] = true;
		data["undo_depth"] = canvas_history_array(image, "agent_canvas_undo").size();
		data["revision"] = int64_t(store.revision_of(target.handle));
		attach_image_preview(args, image, data);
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
		Dictionary data;
		if (!prepare_save(p_ctx, path, extensions, target.path, target.handle, logical, absolute, data, failure)) {
			return failure;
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

bool prepare_resource_save_action(ToolContext &p_ctx, const Dictionary &p_args, const String &p_stored_path, int p_handle,
		String &r_logical, String &r_absolute, Dictionary &r_data, ToolResult &r_failure) {
	String path;
	if (!read_save_path_arg(p_args, path, r_failure)) {
		return false;
	}
	Vector<String> extensions;
	extensions.push_back("res");
	extensions.push_back("tres");
	return prepare_save(p_ctx, path, extensions, p_stored_path, p_handle, r_logical, r_absolute, r_data, r_failure);
}

} // namespace agent
