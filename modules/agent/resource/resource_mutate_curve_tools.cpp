/**************************************************************************/
/*  resource_mutate_curve_tools.cpp                                       */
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

namespace {

namespace {

constexpr int CURVE_MAX_POINTS = 4096;
constexpr int CURVE_MAX_POINT_EDITS = 512;
constexpr int CURVE_MAX_SAMPLES = 512;

struct Curve1DPoint {
	Vector2 position;
	real_t left_tangent = 0.0;
	real_t right_tangent = 0.0;
	Curve::TangentMode left_mode = Curve::TANGENT_FREE;
	Curve::TangentMode right_mode = Curve::TANGENT_FREE;
};

struct Curve2DPoint {
	Vector2 position;
	Vector2 in;
	Vector2 out;
};

struct Curve3DPoint {
	Vector3 position;
	Vector3 in;
	Vector3 out;
	real_t tilt = 0.0;
};

String curve_kind(const Ref<Resource> &p_curve) {
	if (p_curve.is_valid() && Object::cast_to<Curve>(p_curve.ptr()) != nullptr) {
		return "curve";
	}
	if (p_curve.is_valid() && Object::cast_to<Curve2D>(p_curve.ptr()) != nullptr) {
		return "curve2d";
	}
	if (p_curve.is_valid() && Object::cast_to<Curve3D>(p_curve.ptr()) != nullptr) {
		return "curve3d";
	}
	return String();
}

String tangent_mode_name(Curve::TangentMode p_mode) {
	return p_mode == Curve::TANGENT_LINEAR ? "linear" : "free";
}

bool parse_tangent_mode(const Variant &p_value, Curve::TangentMode &r_mode, String &r_reason) {
	if (p_value.get_type() != Variant::STRING) {
		r_reason = "tangent mode must be free or linear";
		return false;
	}
	const String mode = String(p_value).strip_edges().to_lower();
	if (mode == "free") {
		r_mode = Curve::TANGENT_FREE;
		return true;
	}
	if (mode == "linear") {
		r_mode = Curve::TANGENT_LINEAR;
		return true;
	}
	r_reason = "tangent mode must be free or linear";
	return false;
}

bool read_curve_point_1d(const Dictionary &p_point, Curve1DPoint &r_out, String &r_reason) {
	double time = 0;
	double value = 0;
	if (p_point.has("time") && p_point.has("value")) {
		if (!read_number(p_point["time"], time) || !read_number(p_point["value"], value)) {
			r_reason = "time and value must be numbers";
			return false;
		}
	} else if (p_point.has("position")) {
		Vector2 position;
		if (!read_vec2(p_point["position"], position, r_reason)) {
			return false;
		}
		time = position.x;
		value = position.y;
	} else {
		r_reason = "curve point needs time/value or a 2-number position";
		return false;
	}
	r_out.position = Vector2(time, value);
	if (p_point.has("left_tangent")) {
		double tangent = 0;
		if (!read_number(p_point["left_tangent"], tangent)) {
			r_reason = "left_tangent must be a number";
			return false;
		}
		r_out.left_tangent = tangent;
	}
	if (p_point.has("right_tangent")) {
		double tangent = 0;
		if (!read_number(p_point["right_tangent"], tangent)) {
			r_reason = "right_tangent must be a number";
			return false;
		}
		r_out.right_tangent = tangent;
	}
	if (p_point.has("left_mode") && !parse_tangent_mode(p_point["left_mode"], r_out.left_mode, r_reason)) {
		return false;
	}
	if (p_point.has("right_mode") && !parse_tangent_mode(p_point["right_mode"], r_out.right_mode, r_reason)) {
		return false;
	}
	return true;
}

bool read_curve_point_2d(const Dictionary &p_point, Curve2DPoint &r_out, String &r_reason) {
	if (!p_point.has("position") || !read_vec2(p_point["position"], r_out.position, r_reason)) {
		if (r_reason.is_empty()) {
			r_reason = "curve2d point needs a 2-number position";
		}
		return false;
	}
	if (p_point.has("in") && !read_vec2(p_point["in"], r_out.in, r_reason)) {
		return false;
	}
	if (p_point.has("out") && !read_vec2(p_point["out"], r_out.out, r_reason)) {
		return false;
	}
	return true;
}

bool read_curve_point_3d(const Dictionary &p_point, Curve3DPoint &r_out, String &r_reason) {
	if (!p_point.has("position") || !read_vec3(p_point["position"], r_out.position, r_reason)) {
		if (r_reason.is_empty()) {
			r_reason = "curve3d point needs a 3-number position";
		}
		return false;
	}
	if (p_point.has("in") && !read_vec3(p_point["in"], r_out.in, r_reason)) {
		return false;
	}
	if (p_point.has("out") && !read_vec3(p_point["out"], r_out.out, r_reason)) {
		return false;
	}
	if (p_point.has("tilt")) {
		double tilt = 0;
		if (!read_number(p_point["tilt"], tilt)) {
			r_reason = "tilt must be a number";
			return false;
		}
		r_out.tilt = tilt;
	}
	return true;
}

Dictionary curve_point_json(const Ref<Resource> &p_curve, int p_index) {
	Dictionary out;
	out["index"] = p_index;
	if (Curve *curve = Object::cast_to<Curve>(p_curve.ptr())) {
		const Curve::Point point = curve->get_point(p_index);
		out["time"] = point.position.x;
		out["value"] = point.position.y;
		out["left_tangent"] = point.left_tangent;
		out["right_tangent"] = point.right_tangent;
		out["left_mode"] = tangent_mode_name(point.left_mode);
		out["right_mode"] = tangent_mode_name(point.right_mode);
	} else if (Curve2D *curve = Object::cast_to<Curve2D>(p_curve.ptr())) {
		out["position"] = vec2_json(curve->get_point_position(p_index));
		out["in"] = vec2_json(curve->get_point_in(p_index));
		out["out"] = vec2_json(curve->get_point_out(p_index));
	} else if (Curve3D *curve = Object::cast_to<Curve3D>(p_curve.ptr())) {
		out["position"] = vec3_json(curve->get_point_position(p_index));
		out["in"] = vec3_json(curve->get_point_in(p_index));
		out["out"] = vec3_json(curve->get_point_out(p_index));
		out["tilt"] = curve->get_point_tilt(p_index);
	}
	return out;
}

Dictionary curve_metadata(const Ref<Resource> &p_curve, bool p_include_points, int p_point_limit) {
	Dictionary out;
	const String kind = curve_kind(p_curve);
	out["type"] = p_curve.is_valid() ? p_curve->get_class() : "null";
	out["curve_type"] = kind;
	if (Curve *curve = Object::cast_to<Curve>(p_curve.ptr())) {
		out["point_count"] = curve->get_point_count();
		out["bake_resolution"] = curve->get_bake_resolution();
		out["min_value"] = curve->get_min_value();
		out["max_value"] = curve->get_max_value();
		out["min_domain"] = curve->get_min_domain();
		out["max_domain"] = curve->get_max_domain();
	} else if (Curve2D *curve = Object::cast_to<Curve2D>(p_curve.ptr())) {
		out["point_count"] = curve->get_point_count();
		out["bake_interval"] = curve->get_bake_interval();
		out["baked_length"] = curve->get_baked_length();
	} else if (Curve3D *curve = Object::cast_to<Curve3D>(p_curve.ptr())) {
		out["point_count"] = curve->get_point_count();
		out["bake_interval"] = curve->get_bake_interval();
		out["baked_length"] = curve->get_baked_length();
		out["closed"] = curve->is_closed();
		out["up_vector_enabled"] = curve->is_up_vector_enabled();
	}
	if (p_include_points && p_curve.is_valid()) {
		const int count = int(out.get("point_count", 0));
		const int read_count = MIN(count, p_point_limit);
		Array points;
		for (int i = 0; i < read_count; i++) {
			points.push_back(curve_point_json(p_curve, i));
		}
		out["points"] = points;
		out["points_truncated"] = read_count < count;
	}
	return out;
}

bool resolve_curve_target(ToolContext &p_ctx, const Dictionary &p_args, AssetTarget &r_target, ToolResult &r_failure) {
	const bool has_handle = p_args.has("handle") && p_args["handle"].get_type() == Variant::INT;
	const bool has_path = p_args.has("path") && p_args["path"].get_type() == Variant::STRING &&
			!String(p_args["path"]).strip_edges().is_empty();
	if (has_handle == has_path) {
		r_failure = asset_failure("invalid_params", "curve target needs exactly one of handle or path");
		return false;
	}
	if (has_handle) {
		if (!resolve_handle(p_ctx, int(int64_t(p_args["handle"])), String(), r_target, r_failure)) {
			return false;
		}
	} else {
		const String path = String(p_args["path"]).strip_edges();
		PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
		if (!resolved.ok) {
			Dictionary data;
			data["path"] = path;
			data["reason"] = resolved.error_message;
			r_failure = asset_failure(resolved.error_code, "curve path is not allowed", data);
			return false;
		}
		if (!ResourceLoader::exists(resolved.logical)) {
			Dictionary data;
			data["path"] = resolved.logical;
			r_failure = asset_failure("not_found", "curve resource does not exist", data);
			return false;
		}
		Error load_error = OK;
		Ref<Resource> resource = ResourceLoader::load(resolved.logical, String(), ResourceLoader::CACHE_MODE_REUSE, &load_error);
		if (resource.is_null()) {
			Dictionary data;
			data["path"] = resolved.logical;
			data["error"] = int(load_error);
			r_failure = asset_failure("invalid_params", "curve resource could not be loaded", data);
			return false;
		}
		r_target.resource = resource.ptr();
		r_target.handle = 0;
		r_target.path = resolved.logical;
	}
	const String kind = curve_kind(Ref<Resource>(r_target.resource));
	if (kind.is_empty()) {
		Dictionary data;
		data["handle"] = r_target.handle;
		data["path"] = r_target.path;
		data["expected"] = "Curve, Curve2D or Curve3D";
		data["got"] = r_target.resource != nullptr ? r_target.resource->get_class() : "null";
		r_failure = asset_failure("invalid_params", "target is not a curve resource", data);
		return false;
	}
	return true;
}

ToolResult curve_invalid_param(const String &p_param, const String &p_expected, const String &p_got) {
	Dictionary data;
	data["param"] = p_param;
	data["expected"] = p_expected;
	data["got"] = p_got;
	return asset_failure("invalid_params", "curve parameter is invalid", data);
}

} // namespace

} // namespace

ToolResult tool_curve_mutate(ToolContext &p_ctx) {
	const Dictionary &args = p_ctx.args;
	if (!args.has("action") || args["action"].get_type() != Variant::STRING) {
		Dictionary data;
		data["param"] = "action";
		data["expected"] = "create|load|get|set|points_set|point_add|point_set|point_remove|clear|sample|save";
		return asset_failure("invalid_params", "curve.mutate needs an action", data);
	}
	const String action = String(args["action"]).strip_edges().to_lower();
	ResourceStore &store = p_ctx.host->get_resource_store();
	ToolResult failure;

	if (action == "create") {
		String curve_type = "curve3d";
		if (args.has("curve_type")) {
			if (args["curve_type"].get_type() != Variant::STRING) {
				return curve_invalid_param("curve_type", "curve|curve2d|curve3d", Variant::get_type_name(args["curve_type"].get_type()));
			}
			curve_type = String(args["curve_type"]).strip_edges().to_lower();
		}
		if (curve_type != "curve" && curve_type != "curve2d" && curve_type != "curve3d") {
			return curve_invalid_param("curve_type", "curve|curve2d|curve3d", curve_type);
		}
		Ref<Resource> resource;
		if (curve_type == "curve") {
			resource = Ref<Resource>(memnew(Curve));
		} else if (curve_type == "curve2d") {
			resource = Ref<Resource>(memnew(Curve2D));
		} else {
			resource = Ref<Resource>(memnew(Curve3D));
		}
		Dictionary data = curve_metadata(resource, false, 0);
		data["action"] = action;
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_create"] = true;
			return ToolResult::success(data);
		}
		const int handle = lease_resource(p_ctx, resource, String(), failure);
		if (handle == 0) {
			return failure;
		}
		data["handle"] = handle;
		data["revision"] = int64_t(store.revision_of(handle));
		return ToolResult::success(data);
	}

	if (action == "load") {
		String path;
		if (!require_string_arg(args, "path", path, failure) || path.is_empty()) {
			return curve_invalid_param("path", "res:// .res/.tres curve", "missing");
		}
		PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
		if (!resolved.ok) {
			Dictionary data;
			data["path"] = path;
			data["reason"] = resolved.error_message;
			return asset_failure(resolved.error_code, "curve path is not allowed", data);
		}
		if (!ResourceLoader::exists(resolved.logical)) {
			Dictionary data;
			data["path"] = resolved.logical;
			return asset_failure("not_found", "curve resource does not exist", data);
		}
		Error load_error = OK;
		Ref<Resource> resource = ResourceLoader::load(resolved.logical, String(), ResourceLoader::CACHE_MODE_REUSE, &load_error);
		if (resource.is_null() || curve_kind(resource).is_empty()) {
			Dictionary data;
			data["path"] = resolved.logical;
			data["expected"] = "Curve, Curve2D or Curve3D";
			data["got"] = resource.is_valid() ? resource->get_class() : "null";
			return asset_failure("invalid_params", "resource is not a curve", data);
		}
		Dictionary data = curve_metadata(resource, false, 0);
		data["action"] = action;
		data["path"] = resolved.logical;
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_load"] = true;
			return ToolResult::success(data);
		}
		const int handle = lease_resource(p_ctx, resource, resolved.logical, failure);
		if (handle == 0) {
			return failure;
		}
		data["handle"] = handle;
		data["revision"] = int64_t(store.revision_of(handle));
		return ToolResult::success(data);
	}

	AssetTarget target;
	if (action == "save") {
		if (!args.has("handle") || args["handle"].get_type() != Variant::INT) {
			return curve_invalid_param("handle", "curve handle", "missing");
		}
		if (!resolve_handle(p_ctx, int(int64_t(args["handle"])), String(), target, failure)) {
			return failure;
		}
	} else if (!resolve_curve_target(p_ctx, args, target, failure)) {
		return failure;
	}
	Ref<Resource> curve = Ref<Resource>(target.resource);
	const String kind = curve_kind(curve);
	if (kind.is_empty()) {
		return asset_failure("invalid_params", "target is not a curve resource");
	}

	if (action == "get") {
		bool include_points = args.has("include_points") && bool(args["include_points"]);
		int point_limit = 64;
		if (args.has("point_limit")) {
			if (!read_int_arg(args, "point_limit", point_limit, failure)) {
				return failure;
			}
		}
		if (point_limit < 0 || point_limit > 256) {
			return curve_invalid_param("point_limit", "0..256", itos(point_limit));
		}
		Dictionary data = curve_metadata(curve, include_points, point_limit);
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "set") {
		bool has_change = false;
		double bake_interval = 0;
		int bake_resolution = 0;
		double min_value = 0;
		double max_value = 0;
		bool has_min = false;
		bool has_max = false;
		bool closed = false;
		bool up_vector_enabled = false;
		if (args.has("bake_interval")) {
			if (!read_number(args["bake_interval"], bake_interval)) {
				return curve_invalid_param("bake_interval", "number", Variant::get_type_name(args["bake_interval"].get_type()));
			}
			if (bake_interval < 0.001 || bake_interval > 100.0) {
				return curve_invalid_param("bake_interval", "0.001..100", String::num(bake_interval));
			}
			has_change = true;
		}
		if (args.has("bake_resolution")) {
			if (!read_int_arg(args, "bake_resolution", bake_resolution, failure)) {
				return failure;
			}
			if (bake_resolution < 1 || bake_resolution > 1000) {
				return curve_invalid_param("bake_resolution", "1..1000", itos(bake_resolution));
			}
			has_change = true;
		}
		if (args.has("min_value")) {
			if (!read_number(args["min_value"], min_value)) {
				return curve_invalid_param("min_value", "number", Variant::get_type_name(args["min_value"].get_type()));
			}
			has_min = true;
			has_change = true;
		}
		if (args.has("max_value")) {
			if (!read_number(args["max_value"], max_value)) {
				return curve_invalid_param("max_value", "number", Variant::get_type_name(args["max_value"].get_type()));
			}
			has_max = true;
			has_change = true;
		}
		if (args.has("closed")) {
			closed = bool(args["closed"]);
			has_change = true;
		}
		if (args.has("up_vector_enabled")) {
			up_vector_enabled = bool(args["up_vector_enabled"]);
			has_change = true;
		}
		if (!has_change) {
			return asset_failure("invalid_params", "set needs at least one field to change");
		}
		if (kind == "curve" && (args.has("bake_interval") || args.has("closed") || args.has("up_vector_enabled"))) {
			return asset_failure("invalid_params", "bake_interval/closed/up_vector_enabled require a Curve2D or Curve3D");
		}
		if (kind != "curve" && (args.has("bake_resolution") || has_min || has_max)) {
			return asset_failure("invalid_params", "bake_resolution/min_value/max_value require a Curve");
		}
		if (kind != "curve3d" && (args.has("closed") || args.has("up_vector_enabled"))) {
			return asset_failure("invalid_params", "closed/up_vector_enabled require a Curve3D");
		}
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["before"] = curve_metadata(curve, false, 0);
		data["applied"] = false;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_set"] = true;
			return ToolResult::success(data);
		}
		if (Curve *c = Object::cast_to<Curve>(curve.ptr())) {
			if (args.has("bake_resolution")) {
				c->set_bake_resolution(bake_resolution);
			}
			if (has_min) {
				c->set_min_value(min_value);
			}
			if (has_max) {
				c->set_max_value(max_value);
			}
		} else if (Curve2D *c2 = Object::cast_to<Curve2D>(curve.ptr())) {
			if (args.has("bake_interval")) {
				c2->set_bake_interval(bake_interval);
			}
		} else if (Curve3D *c3 = Object::cast_to<Curve3D>(curve.ptr())) {
			if (args.has("bake_interval")) {
				c3->set_bake_interval(bake_interval);
			}
			if (args.has("closed")) {
				c3->set_closed(closed);
			}
			if (args.has("up_vector_enabled")) {
				c3->set_up_vector_enabled(up_vector_enabled);
			}
		}
		store.bump_revision(target.handle);
		data["after"] = curve_metadata(curve, false, 0);
		data["applied"] = true;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "points_set") {
		if (!args.has("points") || args["points"].get_type() != Variant::ARRAY) {
			return curve_invalid_param("points", "array of point objects", "missing");
		}
		const Array points = args["points"];
		if (points.is_empty() || points.size() > CURVE_MAX_POINT_EDITS) {
			Dictionary data;
			data["count"] = points.size();
			data["range"] = Array{ 1, CURVE_MAX_POINT_EDITS };
			return asset_failure("invalid_params", "points array is empty or too large", data);
		}
		if (kind == "curve") {
			Vector<Curve1DPoint> parsed;
			for (int i = 0; i < points.size(); i++) {
				if (points[i].get_type() != Variant::DICTIONARY) {
					return curve_invalid_param("points", "array of point objects", Variant::get_type_name(points[i].get_type()));
				}
				Curve1DPoint point;
				String reason;
				if (!read_curve_point_1d(points[i], point, reason)) {
					Dictionary data;
					data["index"] = i;
					data["reason"] = reason;
					return asset_failure("invalid_params", "curve point is invalid", data);
				}
				parsed.push_back(point);
			}
			Curve *c = Object::cast_to<Curve>(curve.ptr());
			c->clear_points();
			for (int i = 0; i < parsed.size(); i++) {
				c->add_point(parsed[i].position, parsed[i].left_tangent, parsed[i].right_tangent, parsed[i].left_mode, parsed[i].right_mode);
			}
		} else if (kind == "curve2d") {
			Vector<Curve2DPoint> parsed;
			for (int i = 0; i < points.size(); i++) {
				if (points[i].get_type() != Variant::DICTIONARY) {
					return curve_invalid_param("points", "array of point objects", Variant::get_type_name(points[i].get_type()));
				}
				Curve2DPoint point;
				String reason;
				if (!read_curve_point_2d(points[i], point, reason)) {
					Dictionary data;
					data["index"] = i;
					data["reason"] = reason;
					return asset_failure("invalid_params", "curve2d point is invalid", data);
				}
				parsed.push_back(point);
			}
			Curve2D *c = Object::cast_to<Curve2D>(curve.ptr());
			c->clear_points();
			for (int i = 0; i < parsed.size(); i++) {
				c->add_point(parsed[i].position, parsed[i].in, parsed[i].out);
			}
		} else {
			Vector<Curve3DPoint> parsed;
			for (int i = 0; i < points.size(); i++) {
				if (points[i].get_type() != Variant::DICTIONARY) {
					return curve_invalid_param("points", "array of point objects", Variant::get_type_name(points[i].get_type()));
				}
				Curve3DPoint point;
				String reason;
				if (!read_curve_point_3d(points[i], point, reason)) {
					Dictionary data;
					data["index"] = i;
					data["reason"] = reason;
					return asset_failure("invalid_params", "curve3d point is invalid", data);
				}
				parsed.push_back(point);
			}
			Curve3D *c = Object::cast_to<Curve3D>(curve.ptr());
			c->clear_points();
			for (int i = 0; i < parsed.size(); i++) {
				c->add_point(parsed[i].position, parsed[i].in, parsed[i].out);
				c->set_point_tilt(i, parsed[i].tilt);
			}
		}
		store.bump_revision(target.handle);
		Dictionary data = curve_metadata(curve, true, 8);
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["applied"] = true;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "point_add") {
		if (!args.has("point") || args["point"].get_type() != Variant::DICTIONARY) {
			return curve_invalid_param("point", "point object", "missing");
		}
		if (kind == "curve") {
			if (args.has("index")) {
				return asset_failure("invalid_params", "Curve point_add does not support index insertion; use points_set");
			}
			Curve1DPoint point;
			String reason;
			if (!read_curve_point_1d(args["point"], point, reason)) {
				Dictionary data;
				data["reason"] = reason;
				return asset_failure("invalid_params", "curve point is invalid", data);
			}
			Curve *c = Object::cast_to<Curve>(curve.ptr());
			const int index = c->add_point(point.position, point.left_tangent, point.right_tangent, point.left_mode, point.right_mode);
			store.bump_revision(target.handle);
			return ToolResult::success(Dictionary{ { "action", action }, { "handle", target.handle }, { "index", index }, { "point", curve_point_json(curve, index) }, { "point_count", c->get_point_count() }, { "revision", int64_t(store.revision_of(target.handle)) } });
		}
		if (kind == "curve2d") {
			Curve2DPoint point;
			String reason;
			if (!read_curve_point_2d(args["point"], point, reason)) {
				Dictionary data;
				data["reason"] = reason;
				return asset_failure("invalid_params", "curve2d point is invalid", data);
			}
			int at = -1;
			if (args.has("index") && !read_int_arg(args, "index", at, failure)) {
				return failure;
			}
			Curve2D *c = Object::cast_to<Curve2D>(curve.ptr());
			c->add_point(point.position, point.in, point.out, at);
			const int index = at < 0 || at >= c->get_point_count() ? c->get_point_count() - 1 : at;
			store.bump_revision(target.handle);
			return ToolResult::success(Dictionary{ { "action", action }, { "handle", target.handle }, { "index", index }, { "point", curve_point_json(curve, index) }, { "point_count", c->get_point_count() }, { "revision", int64_t(store.revision_of(target.handle)) } });
		}
		Curve3DPoint point;
		String reason;
		if (!read_curve_point_3d(args["point"], point, reason)) {
			Dictionary data;
			data["reason"] = reason;
			return asset_failure("invalid_params", "curve3d point is invalid", data);
		}
		int at = -1;
		if (args.has("index") && !read_int_arg(args, "index", at, failure)) {
			return failure;
		}
		Curve3D *c = Object::cast_to<Curve3D>(curve.ptr());
		c->add_point(point.position, point.in, point.out, at);
		const int index = at < 0 || at >= c->get_point_count() ? c->get_point_count() - 1 : at;
		c->set_point_tilt(index, point.tilt);
		store.bump_revision(target.handle);
		return ToolResult::success(Dictionary{ { "action", action }, { "handle", target.handle }, { "index", index }, { "point", curve_point_json(curve, index) }, { "point_count", c->get_point_count() }, { "revision", int64_t(store.revision_of(target.handle)) } });
	}

	if (action == "point_set") {
		if (!args.has("index")) {
			return curve_invalid_param("index", "point index", "missing");
		}
		int index = 0;
		if (!read_int_arg(args, "index", index, failure)) {
			return failure;
		}
		if (!args.has("point") || args["point"].get_type() != Variant::DICTIONARY) {
			return curve_invalid_param("point", "point object", "missing");
		}
		if (kind == "curve") {
			Curve *c = Object::cast_to<Curve>(curve.ptr());
			if (index < 0 || index >= c->get_point_count()) {
				return curve_invalid_param("index", "0..point_count-1", itos(index));
			}
			Curve1DPoint point;
			String reason;
			if (!read_curve_point_1d(args["point"], point, reason)) {
				Dictionary data;
				data["reason"] = reason;
				return asset_failure("invalid_params", "curve point is invalid", data);
			}
			const int moved = c->set_point_offset(index, point.position.x);
			c->set_point_value(moved, point.position.y);
			c->set_point_left_tangent(moved, point.left_tangent);
			c->set_point_right_tangent(moved, point.right_tangent);
			c->set_point_left_mode(moved, point.left_mode);
			c->set_point_right_mode(moved, point.right_mode);
			store.bump_revision(target.handle);
			return ToolResult::success(Dictionary{ { "action", action }, { "handle", target.handle }, { "index", moved }, { "point", curve_point_json(curve, moved) }, { "point_count", c->get_point_count() }, { "revision", int64_t(store.revision_of(target.handle)) } });
		}
		if (kind == "curve2d") {
			Curve2D *c = Object::cast_to<Curve2D>(curve.ptr());
			if (index < 0 || index >= c->get_point_count()) {
				return curve_invalid_param("index", "0..point_count-1", itos(index));
			}
			Curve2DPoint point;
			String reason;
			if (!read_curve_point_2d(args["point"], point, reason)) {
				Dictionary data;
				data["reason"] = reason;
				return asset_failure("invalid_params", "curve2d point is invalid", data);
			}
			c->set_point_position(index, point.position);
			c->set_point_in(index, point.in);
			c->set_point_out(index, point.out);
			store.bump_revision(target.handle);
			return ToolResult::success(Dictionary{ { "action", action }, { "handle", target.handle }, { "index", index }, { "point", curve_point_json(curve, index) }, { "point_count", c->get_point_count() }, { "revision", int64_t(store.revision_of(target.handle)) } });
		}
		Curve3D *c = Object::cast_to<Curve3D>(curve.ptr());
		if (index < 0 || index >= c->get_point_count()) {
			return curve_invalid_param("index", "0..point_count-1", itos(index));
		}
		Curve3DPoint point;
		String reason;
		if (!read_curve_point_3d(args["point"], point, reason)) {
			Dictionary data;
			data["reason"] = reason;
			return asset_failure("invalid_params", "curve3d point is invalid", data);
		}
		c->set_point_position(index, point.position);
		c->set_point_in(index, point.in);
		c->set_point_out(index, point.out);
		c->set_point_tilt(index, point.tilt);
		store.bump_revision(target.handle);
		return ToolResult::success(Dictionary{ { "action", action }, { "handle", target.handle }, { "index", index }, { "point", curve_point_json(curve, index) }, { "point_count", c->get_point_count() }, { "revision", int64_t(store.revision_of(target.handle)) } });
	}

	if (action == "point_remove") {
		if (!args.has("index")) {
			return curve_invalid_param("index", "point index", "missing");
		}
		int index = 0;
		if (!read_int_arg(args, "index", index, failure)) {
			return failure;
		}
		int count = 0;
		if (Curve *c = Object::cast_to<Curve>(curve.ptr())) {
			count = c->get_point_count();
			if (index < 0 || index >= count) {
				return curve_invalid_param("index", "0..point_count-1", itos(index));
			}
			c->remove_point(index);
			count = c->get_point_count();
		} else if (Curve2D *c2 = Object::cast_to<Curve2D>(curve.ptr())) {
			count = c2->get_point_count();
			if (index < 0 || index >= count) {
				return curve_invalid_param("index", "0..point_count-1", itos(index));
			}
			c2->remove_point(index);
			count = c2->get_point_count();
		} else {
			Curve3D *c3 = Object::cast_to<Curve3D>(curve.ptr());
			count = c3->get_point_count();
			if (index < 0 || index >= count) {
				return curve_invalid_param("index", "0..point_count-1", itos(index));
			}
			c3->remove_point(index);
			count = c3->get_point_count();
		}
		store.bump_revision(target.handle);
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["index"] = index;
		data["point_count"] = count;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "clear") {
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["point_count_before"] = int(curve_metadata(curve, false, 0).get("point_count", 0));
		data["applied"] = false;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_clear"] = true;
			return ToolResult::success(data);
		}
		if (!p_ctx.confirmed) {
			data["confirm_request"] = "clear all points of the curve";
			return asset_failure("confirmation_required", "clearing a curve needs confirmation", data);
		}
		if (Curve *c = Object::cast_to<Curve>(curve.ptr())) {
			c->clear_points();
		} else if (Curve2D *c = Object::cast_to<Curve2D>(curve.ptr())) {
			c->clear_points();
		} else if (Curve3D *c = Object::cast_to<Curve3D>(curve.ptr())) {
			c->clear_points();
		}
		store.bump_revision(target.handle);
		data["point_count"] = 0;
		data["applied"] = true;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "sample") {
		if (!args.has("offsets") || args["offsets"].get_type() != Variant::ARRAY) {
			return curve_invalid_param("offsets", "array of numbers", "missing");
		}
		const Array offsets = args["offsets"];
		if (offsets.is_empty() || offsets.size() > CURVE_MAX_SAMPLES) {
			Dictionary data;
			data["count"] = offsets.size();
			data["range"] = Array{ 1, CURVE_MAX_SAMPLES };
			return asset_failure("invalid_params", "offsets array is empty or too large", data);
		}
		Vector<double> parsed;
		for (int i = 0; i < offsets.size(); i++) {
			double offset = 0;
			if (!read_number(offsets[i], offset)) {
				return curve_invalid_param("offsets", "numbers", Variant::get_type_name(offsets[i].get_type()));
			}
			parsed.push_back(offset);
		}
		Array values;
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["sample_kind"] = kind == "curve" ? "value" : (kind == "curve2d" ? "point2" : "point3");
		data["baked"] = kind != "curve";
		if (Curve *c = Object::cast_to<Curve>(curve.ptr())) {
			for (int i = 0; i < parsed.size(); i++) {
				values.push_back(c->sample(parsed[i]));
			}
		} else if (Curve2D *c = Object::cast_to<Curve2D>(curve.ptr())) {
			for (int i = 0; i < parsed.size(); i++) {
				values.push_back(vec2_json(c->sample_baked(parsed[i])));
			}
			data["baked_length"] = c->get_baked_length();
		} else if (Curve3D *c = Object::cast_to<Curve3D>(curve.ptr())) {
			for (int i = 0; i < parsed.size(); i++) {
				values.push_back(vec3_json(c->sample_baked(parsed[i])));
			}
			data["baked_length"] = c->get_baked_length();
		}
		data["values"] = values;
		return ToolResult::success(data);
	}

	if (action == "save") {
		String path;
		if (!require_string_arg(args, "path", path, failure) || path.is_empty()) {
			return curve_invalid_param("path", "res:// .res/.tres path", "missing");
		}
		Vector<String> extensions;
		extensions.push_back("res");
		extensions.push_back("tres");
		String logical;
		String absolute;
		Dictionary data;
		if (!prepare_save(p_ctx, path, extensions, target.path, target.handle, logical, absolute, data, failure)) {
			return failure;
		}
		if (!p_ctx.confirmed) {
			data["confirm_request"] = vformat("write curve file %s", logical);
			return asset_failure("confirmation_required", "saving a curve file needs confirmation", data);
		}
		const Error save_error = ResourceSaver::save(curve, logical, ResourceSaver::FLAG_CHANGE_PATH);
		if (save_error != OK) {
			Dictionary fail_data;
			fail_data["path"] = logical;
			fail_data["error"] = int(save_error);
			return asset_failure("write_failed", "curve could not be saved", fail_data);
		}
		store.assign_path(target.handle, logical);
		store.bump_revision(target.handle);
		data["saved"] = true;
		data["applied"] = true;
		data["bytes"] = FileAccess::get_file_as_bytes(absolute).size();
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	Dictionary data;
	data["action"] = action;
	return asset_failure("invalid_params", "unknown curve.mutate action", data);
}

} // namespace agent
