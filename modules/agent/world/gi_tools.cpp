#include "world/gi_tools.h"

#include "agent_host.h"
#include "core/io/dir_access.h"
#include "core/object/class_db.h"
#include "core/object/undo_redo.h"
#include "core/os/os.h"
#include "scene/3d/lightmap_gi.h"
#include "scene/3d/voxel_gi.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#include "editor/editor_undo_redo_manager.h"
#endif

namespace agent {

namespace {

ToolResult gi_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

#ifdef TOOLS_ENABLED
Node *edited_root() {
	EditorInterface *editor = EditorInterface::get_singleton();
	return editor != nullptr ? editor->get_edited_scene_root() : nullptr;
}
#else
Node *edited_root() {
	return nullptr;
}
#endif

Node *resolve_node(Node *p_root, const String &p_path) {
	if (p_root == nullptr || p_path.is_empty() || p_path == "." ||
			p_path == String(p_root->get_name()) || p_path == String(p_root->get_path())) {
		return p_root;
	}
	const String root_path = String(p_root->get_path());
	if (p_path.begins_with(root_path + "/")) {
		return p_root->get_node_or_null(p_path.substr(root_path.length() + 1));
	}
	const String logical_root = "/root/" + String(p_root->get_name());
	if (p_path == logical_root) {
		return p_root;
	}
	if (p_path.begins_with(logical_root + "/")) {
		return p_root->get_node_or_null(p_path.substr(logical_root.length() + 1));
	}
	if (p_path.begins_with("/root/")) {
		SceneTree *tree = p_root->get_tree();
		if (tree != nullptr) {
			Node *found = tree->get_root()->get_node_or_null(p_path.trim_prefix("/root/"));
			if (found != nullptr) {
				return found;
			}
		}
		const String suffix = "/" + String(p_root->get_name()) + "/";
		const int split = p_path.find(suffix);
		if (split >= 0) {
			return p_root->get_node_or_null(p_path.substr(split + suffix.length()));
		}
	}
	if (p_path.begins_with("/")) {
		return p_root->get_node_or_null(p_path);
	}
	return p_root->get_node_or_null(p_path);
}

String logical_path(Node *p_node, Node *p_root) {
	if (p_node == nullptr) {
		return String();
	}
	if (p_root == nullptr) {
		return String(p_node->get_path());
	}
	const String root_path = String(p_root->get_path());
	const String node_path = String(p_node->get_path());
	if (node_path == root_path) {
		return "/root/" + String(p_root->get_name());
	}
	if (node_path.begins_with(root_path + "/")) {
		return "/root/" + String(p_root->get_name()) + node_path.substr(root_path.length());
	}
	return node_path;
}

LightmapGI::BakeQuality parse_quality(const String &p_value) {
	if (p_value == "low") {
		return LightmapGI::BAKE_QUALITY_LOW;
	}
	if (p_value == "high") {
		return LightmapGI::BAKE_QUALITY_HIGH;
	}
	if (p_value == "ultra") {
		return LightmapGI::BAKE_QUALITY_ULTRA;
	}
	return LightmapGI::BAKE_QUALITY_MEDIUM;
}

VoxelGI::Subdiv parse_subdiv(int p_value) {
	switch (p_value) {
		case 64:
			return VoxelGI::SUBDIV_64;
		case 256:
			return VoxelGI::SUBDIV_256;
		case 512:
			return VoxelGI::SUBDIV_512;
		default:
			return VoxelGI::SUBDIV_128;
	}
}

String bake_error_name(LightmapGI::BakeError p_error) {
	switch (p_error) {
		case LightmapGI::BAKE_ERROR_OK:
			return "ok";
		case LightmapGI::BAKE_ERROR_NO_SCENE_ROOT:
			return "no_scene_root";
		case LightmapGI::BAKE_ERROR_FOREIGN_DATA:
			return "foreign_data";
		case LightmapGI::BAKE_ERROR_NO_LIGHTMAPPER:
			return "no_lightmapper";
		case LightmapGI::BAKE_ERROR_NO_SAVE_PATH:
			return "no_save_path";
		case LightmapGI::BAKE_ERROR_NO_MESHES:
			return "no_meshes";
		case LightmapGI::BAKE_ERROR_USER_ABORTED:
			return "user_aborted";
		default:
			return "unknown";
	}
}

String bake_error_code(LightmapGI::BakeError p_error) {
	switch (p_error) {
		case LightmapGI::BAKE_ERROR_NO_SAVE_PATH:
			return "invalid_params";
		case LightmapGI::BAKE_ERROR_NO_LIGHTMAPPER:
			return "unsupported";
		case LightmapGI::BAKE_ERROR_FOREIGN_DATA:
			return "conflict";
		case LightmapGI::BAKE_ERROR_NO_MESHES:
		case LightmapGI::BAKE_ERROR_NO_SCENE_ROOT:
			return "precondition_failed";
		case LightmapGI::BAKE_ERROR_USER_ABORTED:
			return "cancelled";
		default:
			return "precondition_failed";
	}
}

bool check_lightmap_path(ToolContext &p_ctx, const String &p_path, String &r_logical, String &r_absolute, ToolResult &r_failure) {
	if (p_path.strip_edges().is_empty()) {
		Dictionary data;
		data["param"] = "save_path";
		r_failure = gi_failure("invalid_params", "lightmap baking needs a save path", data);
		return false;
	}
	const String extension = p_path.get_extension().to_lower();
	if (extension != "lmbake") {
		Dictionary data;
		data["param"] = "save_path";
		data["expected"] = "res:// .lmbake path";
		data["got"] = extension;
		r_failure = gi_failure("invalid_params", "lightmap save path must end with .lmbake", data);
		return false;
	}
	PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(p_path);
	if (!resolved.ok) {
		Dictionary data;
		data["path"] = p_path;
		data["reason"] = resolved.error_message;
		r_failure = gi_failure(resolved.error_code, "lightmap save path is not allowed", data);
		return false;
	}
	r_logical = resolved.logical;
	r_absolute = resolved.absolute;
	return true;
}

} // namespace

ToolResult tool_gi_bake(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	Node *root = edited_root();
	if (root == nullptr) {
		return gi_failure("precondition_failed", "no edited scene is open");
	}
	const String node_path = p_ctx.args.has("node") ? String(p_ctx.args["node"]).strip_edges() : String();
	if (node_path.is_empty()) {
		Dictionary data;
		data["param"] = "node";
		return gi_failure("invalid_params", "gi.bake needs a node path", data);
	}
	Node *node = resolve_node(root, node_path);
	if (node == nullptr) {
		Dictionary data;
		data["node"] = node_path;
		return gi_failure("not_found", "GI node was not found", data);
	}

	String kind = p_ctx.args.has("kind") ? String(p_ctx.args["kind"]).strip_edges().to_lower() : String();
	if (kind.is_empty()) {
		if (Object::cast_to<LightmapGI>(node) != nullptr) {
			kind = "lightmap";
		} else if (Object::cast_to<VoxelGI>(node) != nullptr) {
			kind = "voxel";
		}
	}
	if (kind != "lightmap" && kind != "voxel") {
		Dictionary data;
		data["node"] = logical_path(node, root);
		data["class"] = node->get_class();
		data["allowed"] = Array{ "lightmap", "voxel" };
		return gi_failure("invalid_params", "node must be a LightmapGI or VoxelGI", data);
	}

	Node *from = node->get_parent();
	if (p_ctx.args.has("from")) {
		const String from_path = String(p_ctx.args["from"]).strip_edges();
		from = resolve_node(root, from_path);
		if (from == nullptr) {
			Dictionary data;
			data["from"] = from_path;
			return gi_failure("not_found", "bake source node was not found", data);
		}
	}
	if (from == nullptr) {
		return gi_failure("precondition_failed", "GI node has no parent to bake from");
	}

	const bool save_scene = p_ctx.args.has("save_scene") && bool(p_ctx.args["save_scene"]);
	const bool overwrite = p_ctx.args.has("overwrite") && bool(p_ctx.args["overwrite"]);
	Dictionary data;
	data["action"] = "bake";
	data["node"] = logical_path(node, root);
	data["kind"] = kind;
	data["from"] = logical_path(from, root);
	data["applied"] = false;
	data["dry_run"] = p_ctx.dry_run;
	data["undo_recorded"] = false;

	if (kind == "lightmap") {
		LightmapGI *lightmap = Object::cast_to<LightmapGI>(node);
		if (lightmap == nullptr) {
			Dictionary fail_data;
			fail_data["node"] = logical_path(node, root);
			fail_data["class"] = node->get_class();
			return gi_failure("invalid_params", "node is not a LightmapGI", fail_data);
		}
		String save_path;
		if (p_ctx.args.has("save_path")) {
			save_path = String(p_ctx.args["save_path"]).strip_edges();
		} else {
			const String scene_path = String(root->get_scene_file_path());
			if (!scene_path.is_empty()) {
				save_path = scene_path.get_basename() + ".lmbake";
			}
		}
		String logical;
		String absolute;
		ToolResult path_failure;
		if (!check_lightmap_path(p_ctx, save_path, logical, absolute, path_failure)) {
			return path_failure;
		}
		data["save_path"] = logical;
		data["exists"] = FileAccess::exists(absolute);
		data["overwrite"] = overwrite;
		if (FileAccess::exists(absolute) && !overwrite) {
			Dictionary fail_data;
			fail_data["path"] = logical;
			fail_data["fix"] = "pass overwrite=true to replace the baked data";
			return gi_failure("conflict", "lightmap data already exists", fail_data);
		}
		const String quality_text = p_ctx.args.has("quality") ? String(p_ctx.args["quality"]).strip_edges().to_lower() : "medium";
		data["quality"] = quality_text;
		data["would_bake"] = p_ctx.dry_run;
		if (p_ctx.dry_run) {
			return ToolResult::success(data);
		}
		if (!p_ctx.confirmed) {
			data["confirm_request"] = vformat("bake LightmapGI to %s", logical);
			return gi_failure("confirmation_required", "baking lightmap data needs confirmation", data);
		}
		const LightmapGI::BakeQuality old_quality = lightmap->get_bake_quality();
		const Ref<LightmapGIData> old_data = lightmap->get_light_data();
		lightmap->set_bake_quality(parse_quality(quality_text));
		const LightmapGI::BakeError error = lightmap->bake(from, absolute);
		data["error"] = int(error);
		data["error_name"] = bake_error_name(error);
		if (error != LightmapGI::BAKE_ERROR_OK) {
			lightmap->set_bake_quality(old_quality);
			Dictionary fail_data = data;
			fail_data["fix"] = "check that the scene has static meshes with UV2 and a lightmapper is available";
			return gi_failure(bake_error_code(error), "lightmap bake failed", fail_data);
		}
		const Ref<LightmapGIData> new_data = lightmap->get_light_data();
		data["light_data"] = new_data.is_valid() ? new_data->get_path() : String();
		data["baked"] = new_data.is_valid();
		if (new_data.is_valid()) {
			EditorUndoRedoManager *undo = EditorUndoRedoManager::get_singleton();
			if (undo != nullptr) {
				undo->create_action("Agent: gi.bake lightmap", UndoRedo::MERGE_DISABLE, lightmap);
				undo->add_do_property(lightmap, "bake_quality", int(parse_quality(quality_text)));
				undo->add_undo_property(lightmap, "bake_quality", int(old_quality));
				undo->add_do_property(lightmap, "light_data", new_data);
				undo->add_undo_property(lightmap, "light_data", old_data);
				undo->commit_action(true);
				data["undo_recorded"] = true;
			}
		}
		if (save_scene) {
			const Error save_error = EditorInterface::get_singleton()->save_scene();
			data["save_error"] = int(save_error);
			data["scene_saved"] = save_error == OK;
		}
		data["applied"] = true;
		return ToolResult::success(data);
	}

	VoxelGI *voxel = Object::cast_to<VoxelGI>(node);
	if (voxel == nullptr) {
		Dictionary fail_data;
		fail_data["node"] = logical_path(node, root);
		fail_data["class"] = node->get_class();
		return gi_failure("invalid_params", "node is not a VoxelGI", fail_data);
	}
	const int subdiv_value = p_ctx.args.has("subdiv") ? int(double(p_ctx.args["subdiv"])) : 128;
	if (subdiv_value != 64 && subdiv_value != 128 && subdiv_value != 256 && subdiv_value != 512) {
		Dictionary fail_data;
		fail_data["param"] = "subdiv";
		fail_data["allowed"] = Array{ 64, 128, 256, 512 };
		return gi_failure("invalid_params", "voxel subdiv must be 64, 128, 256 or 512", fail_data);
	}
	const VoxelGI::Subdiv subdiv = parse_subdiv(subdiv_value);
	data["subdiv"] = subdiv_value;
	data["would_bake"] = p_ctx.dry_run;
	if (p_ctx.dry_run) {
		return ToolResult::success(data);
	}
	if (!p_ctx.confirmed) {
		data["confirm_request"] = vformat("bake VoxelGI %s", logical_path(node, root));
		return gi_failure("confirmation_required", "baking voxel GI needs confirmation", data);
	}
	const VoxelGI::Subdiv old_subdiv = voxel->get_subdiv();
	const Ref<VoxelGIData> old_data = voxel->get_probe_data();
	voxel->set_subdiv(subdiv);
	voxel->bake(from);
	const Ref<VoxelGIData> new_data = voxel->get_probe_data();
	data["probe_data"] = new_data.is_valid() ? new_data->get_path() : String();
	data["baked"] = new_data.is_valid();
	if (!new_data.is_valid()) {
		voxel->set_subdiv(old_subdiv);
		return gi_failure("precondition_failed", "voxel bake produced no probe data");
	}
	EditorUndoRedoManager *undo = EditorUndoRedoManager::get_singleton();
	if (undo != nullptr) {
		undo->create_action("Agent: gi.bake voxel", UndoRedo::MERGE_DISABLE, voxel);
		undo->add_do_property(voxel, "subdiv", int(subdiv));
		undo->add_undo_property(voxel, "subdiv", int(old_subdiv));
		undo->add_do_property(voxel, "probe_data", new_data);
		undo->add_undo_property(voxel, "probe_data", old_data);
		undo->commit_action(true);
		data["undo_recorded"] = true;
	}
	if (save_scene) {
		const Error save_error = EditorInterface::get_singleton()->save_scene();
		data["save_error"] = int(save_error);
		data["scene_saved"] = save_error == OK;
	}
	data["applied"] = true;
	return ToolResult::success(data);
#else
	(void)p_ctx;
	return gi_failure("unsupported", "gi.bake requires the editor build");
#endif
}

} // namespace agent
