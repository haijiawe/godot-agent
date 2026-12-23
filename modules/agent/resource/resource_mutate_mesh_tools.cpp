/**************************************************************************/
/*  resource_mutate_mesh_tools.cpp                                        */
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

ToolResult tool_mesh_mutate(ToolContext &p_ctx) {
	const Dictionary &args = p_ctx.args;
	if (!args.has("action") || args["action"].get_type() != Variant::STRING) {
		Dictionary data;
		data["param"] = "action";
		data["expected"] = "create|load|get|add_surface|clear|trimesh_shape|save";
		return asset_failure("invalid_params", "mesh.mutate needs an action", data);
	}
	const String action = String(args["action"]).strip_edges().to_lower();
	ResourceStore &store = p_ctx.host->get_resource_store();

	if (action == "create") {
		Ref<ArrayMesh> mesh = Ref<ArrayMesh>(memnew(ArrayMesh));
		Dictionary data;
		data["action"] = action;
		data["type"] = "ArrayMesh";
		data["surface_count"] = 0;
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_create"] = true;
			return ToolResult::success(data);
		}
		ToolResult failure;
		const int handle = lease_resource(p_ctx, mesh, String(), failure);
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
			data["expected"] = "res:// .res/.tres ArrayMesh";
			return asset_failure("invalid_params", "load needs a mesh path", data);
		}
		const String path = String(args["path"]).strip_edges();
		PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
		if (!resolved.ok) {
			Dictionary data;
			data["path"] = path;
			data["reason"] = resolved.error_message;
			return asset_failure(resolved.error_code, "mesh path is not allowed", data);
		}
		if (!ResourceLoader::exists(resolved.logical)) {
			Dictionary data;
			data["path"] = resolved.logical;
			return asset_failure("not_found", "mesh resource does not exist", data);
		}
		Error load_error = OK;
		Ref<Resource> resource = ResourceLoader::load(resolved.logical, String(), ResourceLoader::CACHE_MODE_REUSE, &load_error);
		ArrayMesh *mesh = resource.is_valid() ? Object::cast_to<ArrayMesh>(resource.ptr()) : nullptr;
		if (mesh == nullptr) {
			Dictionary data;
			data["path"] = resolved.logical;
			data["expected"] = "ArrayMesh";
			data["got"] = resource.is_valid() ? resource->get_class() : "null";
			return asset_failure("invalid_params", "resource is not an ArrayMesh", data);
		}
		Dictionary data;
		data["action"] = action;
		data["path"] = resolved.logical;
		data["type"] = "ArrayMesh";
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_load"] = true;
			data["surface_count"] = mesh->get_surface_count();
			return ToolResult::success(data);
		}
		ToolResult failure;
		const int handle = lease_resource(p_ctx, resource, resolved.logical, failure);
		if (handle == 0) {
			return failure;
		}
		data["handle"] = handle;
		data["surface_count"] = mesh->get_surface_count();
		data["revision"] = int64_t(store.revision_of(handle));
		return ToolResult::success(data);
	}

	AssetTarget target;
	ToolResult failure;
	if (action == "save") {
		if (!require_mesh_target_handle(args, failure) ||
				!resolve_handle(p_ctx, int(int64_t(args["handle"])), "ArrayMesh", target, failure)) {
			return failure;
		}
	} else if (!resolve_mesh_target(p_ctx, args, target, failure)) {
		return failure;
	}
	Ref<ArrayMesh> mesh = Ref<ArrayMesh>(Object::cast_to<ArrayMesh>(target.resource));
	if (mesh.is_null()) {
		Dictionary data;
		data["handle"] = target.handle;
		data["expected"] = "ArrayMesh";
		data["got"] = target.resource != nullptr ? target.resource->get_class() : "null";
		return asset_failure("invalid_params", "target is not an ArrayMesh", data);
	}

	if (action == "get") {
		Dictionary data = mesh_metadata(p_ctx, mesh, args.has("include_arrays") && bool(args["include_arrays"]));
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "add_surface") {
		String primitive_text;
		if (!args.has("primitive")) {
			primitive_text = "triangles";
		} else if (!read_string_arg(args, "primitive", primitive_text, failure)) {
			return failure;
		}
		Mesh::PrimitiveType primitive = Mesh::PRIMITIVE_TRIANGLES;
		if (!parse_primitive(primitive_text, primitive)) {
			Dictionary data;
			data["param"] = "primitive";
			data["got"] = primitive_text;
			return asset_failure("invalid_params", "primitive is not supported", data);
		}
		if (!args.has("arrays") || args["arrays"].get_type() != Variant::DICTIONARY) {
			Dictionary data;
			data["param"] = "arrays";
			data["expected"] = "object with vertices/normals/uvs/indices...";
			return asset_failure("invalid_params", "add_surface needs arrays", data);
		}
		Array arrays;
		Dictionary summary;
		if (!build_mesh_arrays(args["arrays"], arrays, summary, failure)) {
			return failure;
		}
		const int flags = args.has("flags") ? int(double(args["flags"])) : 0;
		String surface_name;
		if (args.has("surface_name") && args["surface_name"].get_type() == Variant::STRING) {
			surface_name = String(args["surface_name"]).strip_edges();
		}
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["primitive"] = primitive_name(primitive);
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["arrays"] = summary;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_add_surface"] = true;
			data["surface_count_before"] = mesh->get_surface_count();
			return ToolResult::success(data);
		}
		if (mesh->get_surface_count() >= 256) {
			Dictionary fail_data;
			fail_data["limit"] = 256;
			return asset_failure("too_large", "too many mesh surfaces", fail_data);
		}
		mesh->add_surface_from_arrays(primitive, arrays, TypedArray<Array>(), Dictionary(), BitField<Mesh::ArrayFormat>(flags));
		if (!surface_name.is_empty()) {
			mesh->surface_set_name(mesh->get_surface_count() - 1, surface_name);
		}
		store.bump_revision(target.handle);
		data["surface_count"] = mesh->get_surface_count();
		data["surface"] = mesh->get_surface_count() - 1;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "remove_surface" || action == "set_material") {
		int surface = -1;
		if (!args.has("surface") || !read_int_arg(args, "surface", surface, failure)) {
			Dictionary data;
			data["param"] = "surface";
			data["expected"] = "int";
			return asset_failure("invalid_params", "this action needs a surface index", data);
		}
		if (surface < 0 || surface >= mesh->get_surface_count()) {
			Dictionary data;
			data["surface"] = surface;
			data["surface_count"] = mesh->get_surface_count();
			return asset_failure("invalid_params", "surface index is outside the mesh", data);
		}
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["surface"] = surface;
		data["surface_count_before"] = mesh->get_surface_count();
		data["applied"] = false;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (action == "set_material") {
			const int material_handle = args.has("material_handle") ? int(double(args["material_handle"])) : 0;
			Ref<Material> material;
			if (material_handle > 0) {
				AssetTarget material_target;
				if (!resolve_handle(p_ctx, material_handle, "Material", material_target, failure)) {
					return failure;
				}
				material = Ref<Material>(Object::cast_to<Material>(material_target.resource));
				if (material.is_null()) {
					Dictionary fail_data;
					fail_data["handle"] = material_handle;
					return asset_failure("invalid_params", "material handle is not a Material", fail_data);
				}
			}
			data["material_handle"] = material_handle;
			data["material_path"] = material.is_valid() ? material->get_path() : String();
			if (p_ctx.dry_run) {
				data["would_set_material"] = true;
				return ToolResult::success(data);
			}
			mesh->surface_set_material(surface, material);
			store.bump_revision(target.handle);
			data["applied"] = true;
			data["revision"] = int64_t(store.revision_of(target.handle));
			return ToolResult::success(data);
		}
		if (p_ctx.dry_run) {
			data["would_remove_surface"] = true;
			return ToolResult::success(data);
		}
		if (!p_ctx.confirmed) {
			data["confirm_request"] = vformat("remove surface %d from the mesh", surface);
			return asset_failure("confirmation_required", "removing a mesh surface needs confirmation", data);
		}
		mesh->surface_remove(surface);
		store.bump_revision(target.handle);
		data["applied"] = true;
		data["surface_count"] = mesh->get_surface_count();
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "clear") {
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["surface_count_before"] = mesh->get_surface_count();
		data["applied"] = false;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_clear"] = true;
			return ToolResult::success(data);
		}
		if (!p_ctx.confirmed) {
			data["confirm_request"] = "clear all surfaces of the mesh";
			return asset_failure("confirmation_required", "clearing a mesh needs confirmation", data);
		}
		mesh->clear_surfaces();
		store.bump_revision(target.handle);
		data["applied"] = true;
		data["surface_count"] = 0;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "trimesh_shape") {
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_create"] = true;
			return ToolResult::success(data);
		}
		Ref<ConcavePolygonShape3D> shape = mesh->create_trimesh_shape();
		if (shape.is_null()) {
			return asset_failure("precondition_failed", "trimesh shape could not be created", data);
		}
		const int handle = lease_resource(p_ctx, shape, String(), failure);
		if (handle == 0) {
			return failure;
		}
		data["handle"] = handle;
		data["type"] = shape->get_class();
		data["revision"] = int64_t(store.revision_of(handle));
		return ToolResult::success(data);
	}

	if (action == "save") {
		String logical;
		String absolute;
		Dictionary data;
		if (!prepare_resource_save_action(p_ctx, args, target.path, target.handle, logical, absolute, data, failure)) {
			return failure;
		}
		if (!p_ctx.confirmed) {
			data["confirm_request"] = vformat("write mesh file %s", logical);
			return asset_failure("confirmation_required", "saving a mesh file needs confirmation", data);
		}
		const Error save_error = ResourceSaver::save(mesh, logical, ResourceSaver::FLAG_CHANGE_PATH);
		if (save_error != OK) {
			Dictionary fail_data;
			fail_data["path"] = logical;
			fail_data["error"] = int(save_error);
			return asset_failure("write_failed", "mesh could not be saved", fail_data);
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
	return asset_failure("invalid_params", "unknown mesh.mutate action", data);
}

ToolResult tool_multimesh_mutate(ToolContext &p_ctx) {
	const Dictionary &args = p_ctx.args;
	if (!args.has("action") || args["action"].get_type() != Variant::STRING) {
		Dictionary data;
		data["param"] = "action";
		data["expected"] = "create|load|get|set|instances_set|clear|save";
		return asset_failure("invalid_params", "multimesh.mutate needs an action", data);
	}
	const String action = String(args["action"]).strip_edges().to_lower();
	ResourceStore &store = p_ctx.host->get_resource_store();

	if (action == "create") {
		Ref<MultiMesh> multimesh = Ref<MultiMesh>(memnew(MultiMesh));
		String transform_format = "3d";
		if (args.has("transform_format")) {
			if (args["transform_format"].get_type() != Variant::STRING) {
				return asset_failure("invalid_params", "transform_format must be 2d or 3d");
			}
			transform_format = String(args["transform_format"]).strip_edges().to_lower();
		}
		if (transform_format != "2d" && transform_format != "3d") {
			Dictionary data;
			data["param"] = "transform_format";
			data["allowed"] = Array{ "2d", "3d" };
			data["got"] = transform_format;
			return asset_failure("invalid_params", "transform_format must be 2d or 3d", data);
		}
		int instance_count = 0;
		if (args.has("instance_count")) {
			ToolResult failure;
			if (!read_int_arg(args, "instance_count", instance_count, failure)) {
				return failure;
			}
		}
		if (instance_count < 0 || instance_count > 65536) {
			Dictionary data;
			data["param"] = "instance_count";
			data["range"] = Array{ 0, 65536 };
			return asset_failure("invalid_params", "instance_count is out of range", data);
		}
		const bool use_colors = args.has("use_colors") && bool(args["use_colors"]);
		const bool use_custom_data = args.has("use_custom_data") && bool(args["use_custom_data"]);
		Ref<Mesh> mesh;
		ToolResult failure;
		if (!resolve_multimesh_mesh(p_ctx, args, mesh, false, failure)) {
			return failure;
		}
		Dictionary data = multimesh_metadata(multimesh, false, 0);
		data["action"] = action;
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_create"] = true;
			data["transform_format"] = transform_format;
			data["instance_count"] = instance_count;
			data["use_colors"] = use_colors;
			data["use_custom_data"] = use_custom_data;
			if (mesh.is_valid()) {
				data["has_mesh"] = true;
				data["mesh_class"] = mesh->get_class();
				data["mesh_path"] = mesh->get_path();
			}
			return ToolResult::success(data);
		}
		multimesh->set_transform_format(transform_format == "2d" ? MultiMesh::TRANSFORM_2D : MultiMesh::TRANSFORM_3D);
		multimesh->set_use_colors(use_colors);
		multimesh->set_use_custom_data(use_custom_data);
		if (mesh.is_valid()) {
			multimesh->set_mesh(mesh);
		}
		multimesh->set_instance_count(instance_count);
		const int handle = lease_resource(p_ctx, multimesh, String(), failure);
		if (handle == 0) {
			return failure;
		}
		data = multimesh_metadata(multimesh, false, 0);
		data["action"] = action;
		data["handle"] = handle;
		data["applied"] = true;
		data["dry_run"] = false;
		data["undo_recorded"] = false;
		data["revision"] = int64_t(store.revision_of(handle));
		return ToolResult::success(data);
	}

	if (action == "load") {
		if (!args.has("path") || args["path"].get_type() != Variant::STRING ||
				String(args["path"]).strip_edges().is_empty()) {
			Dictionary data;
			data["param"] = "path";
			data["expected"] = "res:// .res/.tres MultiMesh";
			return asset_failure("invalid_params", "load needs a multimesh path", data);
		}
		const String path = String(args["path"]).strip_edges();
		PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
		if (!resolved.ok) {
			Dictionary data;
			data["path"] = path;
			data["reason"] = resolved.error_message;
			return asset_failure(resolved.error_code, "multimesh path is not allowed", data);
		}
		if (!ResourceLoader::exists(resolved.logical)) {
			Dictionary data;
			data["path"] = resolved.logical;
			return asset_failure("not_found", "multimesh resource does not exist", data);
		}
		Error load_error = OK;
		Ref<Resource> resource = ResourceLoader::load(resolved.logical, String(), ResourceLoader::CACHE_MODE_REUSE, &load_error);
		MultiMesh *loaded = resource.is_valid() ? Object::cast_to<MultiMesh>(resource.ptr()) : nullptr;
		if (loaded == nullptr) {
			Dictionary data;
			data["path"] = resolved.logical;
			data["expected"] = "MultiMesh";
			data["got"] = resource.is_valid() ? resource->get_class() : "null";
			return asset_failure("invalid_params", "resource is not a MultiMesh", data);
		}
		Ref<MultiMesh> multimesh = Ref<MultiMesh>(loaded);
		Dictionary data = multimesh_metadata(multimesh, false, 0);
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
		const int handle = lease_resource(p_ctx, multimesh, resolved.logical, failure);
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
		if (!args.has("handle") || args["handle"].get_type() != Variant::INT) {
			Dictionary data;
			data["param"] = "handle";
			data["expected"] = "MultiMesh handle";
			return asset_failure("invalid_params", "save needs a multimesh handle", data);
		}
		if (!resolve_handle(p_ctx, int(int64_t(args["handle"])), "MultiMesh", target, failure)) {
			return failure;
		}
	} else if (!resolve_multimesh_target(p_ctx, args, target, failure)) {
		return failure;
	}
	Ref<MultiMesh> multimesh = Ref<MultiMesh>(Object::cast_to<MultiMesh>(target.resource));
	if (multimesh.is_null()) {
		Dictionary data;
		data["handle"] = target.handle;
		data["expected"] = "MultiMesh";
		data["got"] = target.resource != nullptr ? target.resource->get_class() : "null";
		return asset_failure("invalid_params", "target is not a MultiMesh", data);
	}

	if (action == "get") {
		bool include_instances = args.has("include_instances") && bool(args["include_instances"]);
		int instance_limit = 16;
		if (args.has("instance_limit")) {
			if (!read_int_arg(args, "instance_limit", instance_limit, failure)) {
				return failure;
			}
		}
		if (instance_limit < 0 || instance_limit > 256) {
			Dictionary data;
			data["param"] = "instance_limit";
			data["range"] = Array{ 0, 256 };
			return asset_failure("invalid_params", "instance_limit is out of range", data);
		}
		Dictionary data = multimesh_metadata(multimesh, include_instances, instance_limit);
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "set") {
		bool has_change = false;
		bool use_colors = false;
		bool use_custom_data = false;
		bool has_colors = false;
		bool has_custom_data = false;
		int instance_count = -1;
		int visible_instance_count = -2;
		String transform_format;
		Ref<Mesh> mesh;
		if (args.has("transform_format")) {
			if (args["transform_format"].get_type() != Variant::STRING) {
				return asset_failure("invalid_params", "transform_format must be 2d or 3d");
			}
			transform_format = String(args["transform_format"]).strip_edges().to_lower();
			if (transform_format != "2d" && transform_format != "3d") {
				Dictionary data;
				data["param"] = "transform_format";
				data["allowed"] = Array{ "2d", "3d" };
				data["got"] = transform_format;
				return asset_failure("invalid_params", "transform_format must be 2d or 3d", data);
			}
			has_change = true;
		}
		if (args.has("use_colors")) {
			use_colors = bool(args["use_colors"]);
			has_colors = true;
			has_change = true;
		}
		if (args.has("use_custom_data")) {
			use_custom_data = bool(args["use_custom_data"]);
			has_custom_data = true;
			has_change = true;
		}
		if (args.has("instance_count")) {
			if (!read_int_arg(args, "instance_count", instance_count, failure)) {
				return failure;
			}
			if (instance_count < 0 || instance_count > 65536) {
				Dictionary data;
				data["param"] = "instance_count";
				data["range"] = Array{ 0, 65536 };
				return asset_failure("invalid_params", "instance_count is out of range", data);
			}
			has_change = true;
		}
		if (args.has("visible_instance_count")) {
			if (!read_int_arg(args, "visible_instance_count", visible_instance_count, failure)) {
				return failure;
			}
			has_change = true;
		}
		if (args.has("mesh_handle") || args.has("mesh_path")) {
			if (!resolve_multimesh_mesh(p_ctx, args, mesh, true, failure)) {
				return failure;
			}
			has_change = true;
		}
		if (!has_change) {
			return asset_failure("invalid_params", "set needs at least one field to change");
		}
		const int target_count = instance_count >= 0 ? instance_count : multimesh->get_instance_count();
		if (visible_instance_count != -2 && (visible_instance_count < -1 || visible_instance_count > target_count)) {
			Dictionary data;
			data["visible_instance_count"] = visible_instance_count;
			data["instance_count"] = target_count;
			return asset_failure("invalid_params", "visible_instance_count is out of range", data);
		}
		const MultiMesh::TransformFormat requested_format = transform_format == "2d" ? MultiMesh::TRANSFORM_2D : MultiMesh::TRANSFORM_3D;
		const bool format_changed = !transform_format.is_empty() && multimesh->get_transform_format() != requested_format;
		const bool colors_changed = has_colors && multimesh->is_using_colors() != use_colors;
		const bool custom_changed = has_custom_data && multimesh->is_using_custom_data() != use_custom_data;
		if ((format_changed || colors_changed || custom_changed) && target_count > 0) {
			Dictionary data;
			data["instance_count"] = multimesh->get_instance_count();
			data["fix"] = "set instance_count=0 first; Godot only allows changing transform_format/use_colors/use_custom_data on an empty MultiMesh";
			return asset_failure("precondition_failed", "format and color flags need an empty MultiMesh", data);
		}
		if (visible_instance_count == -2 && instance_count >= 0 && instance_count < multimesh->get_instance_count()) {
			visible_instance_count = -1;
		}
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["before"] = multimesh_metadata(multimesh, false, 0);
		data["applied"] = false;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_set"] = true;
			data["instance_count"] = target_count;
			data["visible_instance_count"] = visible_instance_count == -2 ? multimesh->get_visible_instance_count() : visible_instance_count;
			return ToolResult::success(data);
		}
		if (instance_count == 0) {
			multimesh->set_instance_count(0);
		}
		if (mesh.is_valid()) {
			multimesh->set_mesh(mesh);
		}
		if (has_colors) {
			multimesh->set_use_colors(use_colors);
		}
		if (has_custom_data) {
			multimesh->set_use_custom_data(use_custom_data);
		}
		if (!transform_format.is_empty()) {
			multimesh->set_transform_format(transform_format == "2d" ? MultiMesh::TRANSFORM_2D : MultiMesh::TRANSFORM_3D);
		}
		if (instance_count > 0) {
			multimesh->set_instance_count(instance_count);
		}
		if (visible_instance_count != -2) {
			multimesh->set_visible_instance_count(visible_instance_count);
		}
		store.bump_revision(target.handle);
		data["after"] = multimesh_metadata(multimesh, false, 0);
		data["applied"] = true;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "instances_set") {
		if (!args.has("instances") || args["instances"].get_type() != Variant::ARRAY) {
			Dictionary data;
			data["param"] = "instances";
			data["expected"] = "array of {index, transform?, color?, custom_data?}";
			return asset_failure("invalid_params", "instances_set needs an instances array", data);
		}
		const Array instances = args["instances"];
		if (instances.is_empty() || instances.size() > 4096) {
			Dictionary data;
			data["count"] = instances.size();
			data["range"] = Array{ 1, 4096 };
			return asset_failure("invalid_params", "instances array is empty or too large", data);
		}
		struct Edit {
			int index = 0;
			bool has_transform = false;
			Transform3D transform_3d;
			Transform2D transform_2d;
			bool has_color = false;
			Color color;
			bool has_custom_data = false;
			Color custom_data;
		};
		Vector<Edit> edits;
		const bool format_3d = multimesh->get_transform_format() == MultiMesh::TRANSFORM_3D;
		for (int i = 0; i < instances.size(); i++) {
			if (instances[i].get_type() != Variant::DICTIONARY) {
				Dictionary data;
				data["index"] = i;
				data["expected"] = "object";
				return asset_failure("invalid_params", "each instance edit must be an object", data);
			}
			const Dictionary edit_args = instances[i];
			Edit edit;
			if (!edit_args.has("index")) {
				Dictionary data;
				data["index"] = i;
				data["param"] = "index";
				return asset_failure("invalid_params", "each instance edit needs an index", data);
			}
			if (!read_int_arg(edit_args, "index", edit.index, failure)) {
				return failure;
			}
			if (edit.index < 0 || edit.index >= multimesh->get_instance_count()) {
				Dictionary data;
				data["index"] = edit.index;
				data["instance_count"] = multimesh->get_instance_count();
				return asset_failure("invalid_params", "instance index is outside the multimesh", data);
			}
			if (edit_args.has("transform")) {
				String reason;
				if (format_3d) {
					if (!parse_transform3d(edit_args["transform"], edit.transform_3d, reason)) {
						Dictionary data;
						data["index"] = edit.index;
						data["reason"] = reason;
						return asset_failure("invalid_params", "instance transform is invalid", data);
					}
				} else if (!parse_transform2d(edit_args["transform"], edit.transform_2d, reason)) {
					Dictionary data;
					data["index"] = edit.index;
					data["reason"] = reason;
					return asset_failure("invalid_params", "instance transform is invalid", data);
				}
				edit.has_transform = true;
			}
			if (edit_args.has("color")) {
				if (!multimesh->is_using_colors()) {
					return asset_failure("precondition_failed", "color needs use_colors=true on the MultiMesh");
				}
				String reason;
				if (!parse_color(edit_args["color"], edit.color, reason)) {
					Dictionary data;
					data["index"] = edit.index;
					data["reason"] = reason;
					return asset_failure("invalid_params", "instance color is invalid", data);
				}
				edit.has_color = true;
			}
			if (edit_args.has("custom_data")) {
				if (!multimesh->is_using_custom_data()) {
					return asset_failure("precondition_failed", "custom_data needs use_custom_data=true on the MultiMesh");
				}
				String reason;
				if (!parse_color(edit_args["custom_data"], edit.custom_data, reason)) {
					Dictionary data;
					data["index"] = edit.index;
					data["reason"] = reason;
					return asset_failure("invalid_params", "instance custom_data is invalid", data);
				}
				edit.has_custom_data = true;
			}
			if (!edit.has_transform && !edit.has_color && !edit.has_custom_data) {
				Dictionary data;
				data["index"] = edit.index;
				return asset_failure("invalid_params", "instance edit needs transform, color or custom_data", data);
			}
			edits.push_back(edit);
		}
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["count"] = edits.size();
		Array indices;
		for (const Edit &edit : edits) {
			indices.push_back(edit.index);
		}
		data["indices"] = indices;
		data["applied"] = false;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_set"] = true;
			return ToolResult::success(data);
		}
		for (const Edit &edit : edits) {
			if (edit.has_transform) {
				if (format_3d) {
					multimesh->set_instance_transform(edit.index, edit.transform_3d);
				} else {
					multimesh->set_instance_transform_2d(edit.index, edit.transform_2d);
				}
			}
			if (edit.has_color) {
				multimesh->set_instance_color(edit.index, edit.color);
			}
			if (edit.has_custom_data) {
				multimesh->set_instance_custom_data(edit.index, edit.custom_data);
			}
		}
		store.bump_revision(target.handle);
		data["applied"] = true;
		data["revision"] = int64_t(store.revision_of(target.handle));
		Array readback;
		const int readback_count = MIN(multimesh->get_instance_count(), 8);
		for (int i = 0; i < readback_count; i++) {
			readback.push_back(multimesh_instance_json(multimesh, i));
		}
		data["instances"] = readback;
		data["instances_truncated"] = readback_count < multimesh->get_instance_count();
		return ToolResult::success(data);
	}

	if (action == "clear") {
		Dictionary data;
		data["action"] = action;
		data["handle"] = target.handle;
		data["path"] = target.path;
		data["instance_count_before"] = multimesh->get_instance_count();
		data["applied"] = false;
		data["dry_run"] = p_ctx.dry_run;
		data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			data["would_clear"] = true;
			return ToolResult::success(data);
		}
		if (!p_ctx.confirmed) {
			data["confirm_request"] = "clear all instances of the MultiMesh";
			return asset_failure("confirmation_required", "clearing a multimesh needs confirmation", data);
		}
		multimesh->set_visible_instance_count(-1);
		multimesh->set_instance_count(0);
		store.bump_revision(target.handle);
		data["instance_count"] = 0;
		data["applied"] = true;
		data["revision"] = int64_t(store.revision_of(target.handle));
		return ToolResult::success(data);
	}

	if (action == "save") {
		if (!args.has("handle") || args["handle"].get_type() != Variant::INT) {
			Dictionary data;
			data["param"] = "handle";
			data["expected"] = "MultiMesh handle";
			return asset_failure("invalid_params", "save needs a multimesh handle", data);
		}
		String logical;
		String absolute;
		Dictionary data;
		if (!prepare_resource_save_action(p_ctx, args, target.path, target.handle, logical, absolute, data, failure)) {
			return failure;
		}
		if (!p_ctx.confirmed) {
			data["confirm_request"] = vformat("write multimesh file %s", logical);
			return asset_failure("confirmation_required", "saving a multimesh file needs confirmation", data);
		}
		const Error save_error = ResourceSaver::save(multimesh, logical, ResourceSaver::FLAG_CHANGE_PATH);
		if (save_error != OK) {
			Dictionary fail_data;
			fail_data["path"] = logical;
			fail_data["error"] = int(save_error);
			return asset_failure("write_failed", "multimesh could not be saved", fail_data);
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
	return asset_failure("invalid_params", "unknown multimesh.mutate action", data);
}

} // namespace agent
