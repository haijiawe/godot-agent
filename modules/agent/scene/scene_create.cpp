#include "scene/scene_create.h"

#include "agent_host.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/resource_saver.h"
#include "core/object/class_db.h"
#include "scene/main/node.h"
#include "scene/resources/packed_scene.h"
#include "scene/scene_query.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/file_system/editor_file_system.h"
#endif

namespace agent {

namespace {

ToolResult scene_create_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

bool is_scene_path(const String &p_path) {
	return p_path.ends_with(".tscn") || p_path.ends_with(".scn");
}

bool restore_file(const String &p_absolute, bool p_had_file, const Vector<uint8_t> &p_old_bytes) {
	if (p_had_file) {
		Ref<FileAccess> file = FileAccess::open(p_absolute, FileAccess::WRITE);
		if (file.is_null()) {
			return false;
		}
		file->store_buffer(p_old_bytes.ptr(), p_old_bytes.size());
		return true;
	}
	if (!FileAccess::exists(p_absolute)) {
		return true;
	}
	return DirAccess::remove_absolute(p_absolute) == OK;
}

} // namespace

ToolResult tool_scene_create(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (EditorNode::get_singleton() == nullptr) {
		return scene_create_failure("precondition_failed", "scene.create requires an editor process");
	}
	EditorInterface *ei = EditorInterface::get_singleton();
	if (ei == nullptr) {
		return scene_create_failure("precondition_failed", "EditorInterface is not available");
	}

	const String requested_path = p_ctx.args.has("path") ? String(p_ctx.args["path"]).strip_edges() : String();
	if (requested_path.is_empty()) {
		Dictionary data;
		data["param"] = "path";
		data["expected"] = "res:// path to a new .tscn or .scn file";
		return scene_create_failure("invalid_params", "scene.create needs a path", data);
	}
	if (!requested_path.begins_with("res://") || requested_path.contains("..") || requested_path.contains("\\")) {
		Dictionary data;
		data["path"] = requested_path;
		data["reason"] = "not_res_path";
		return scene_create_failure("path_denied", "scene.create only accepts paths inside res://", data);
	}
	if (!is_scene_path(requested_path)) {
		Dictionary data;
		data["path"] = requested_path;
		data["reason"] = "not_scene_extension";
		return scene_create_failure("path_denied", "scene.create only accepts .tscn or .scn files", data);
	}

	const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(requested_path);
	if (!resolved.ok || !resolved.logical.begins_with("res://")) {
		Dictionary data;
		data["path"] = requested_path;
		data["reason"] = resolved.error_message;
		return scene_create_failure(resolved.ok ? "path_denied" : resolved.error_code, "scene path is not allowed", data);
	}
	const String logical = resolved.logical;

	String root_type = p_ctx.args.has("root_type") ? String(p_ctx.args["root_type"]).strip_edges() : String("Node3D");
	if (root_type.is_empty()) {
		Dictionary data;
		data["param"] = "root_type";
		data["expected"] = "Node-derived class name";
		return scene_create_failure("invalid_params", "root_type must not be empty", data);
	}
	const StringName root_type_name(root_type);
	if (!ClassDB::class_exists(root_type_name) || !ClassDB::is_parent_class(root_type_name, StringName("Node"))) {
		Dictionary data;
		data["root_type"] = root_type;
		data["expected"] = "a registered Node-derived class";
		data["fix"] = "pass a concrete Node class such as Node, Node2D, Node3D or Control";
		return scene_create_failure("invalid_params", "root_type is not a Node-derived class", data);
	}
	if (!ClassDB::can_instantiate(root_type_name)) {
		Dictionary data;
		data["root_type"] = root_type;
		data["reason"] = "abstract";
		return scene_create_failure("invalid_params", "root_type cannot be instantiated", data);
	}

	const String requested_root_name = p_ctx.args.has("root_name") ? String(p_ctx.args["root_name"]).strip_edges() : String();
	String root_name = requested_root_name;
	if (root_name.is_empty()) {
		root_name = logical.get_file().get_basename();
	}
	root_name = root_name.validate_node_name();
	if (root_name.is_empty()) {
		Dictionary data;
		data["param"] = "root_name";
		data["expected"] = "a non-empty node name";
		return scene_create_failure("invalid_params", "root_name must not be empty", data);
	}
	if (!requested_root_name.is_empty() && requested_root_name != root_name) {
		Dictionary data;
		data["root_name"] = requested_root_name;
		data["sanitized"] = root_name;
		data["reason"] = "invalid_node_name";
		return scene_create_failure("invalid_params", "root_name contains characters that are not valid in a node name", data);
	}

	const bool open_after = !p_ctx.args.has("open") || bool(p_ctx.args["open"]);
	const bool overwrite = p_ctx.args.has("overwrite") && bool(p_ctx.args["overwrite"]);
	const bool exists = FileAccess::exists(resolved.absolute);

	const PackedStringArray open_scenes = ei->get_open_scenes();
	const PackedStringArray unsaved_scenes = ei->get_unsaved_scenes();
	Node *edited_root = ei->get_edited_scene_root();
	const bool currently_edited = edited_root != nullptr && edited_root->get_scene_file_path() == logical;
	if (open_scenes.has(logical) || currently_edited || unsaved_scenes.has(logical)) {
		Dictionary data;
		data["path"] = logical;
		data["reason"] = "scene_is_open";
		data["fix"] = "close the open scene before recreating it";
		return scene_create_failure("conflict", "target scene is already open in the editor", data);
	}
	if (exists && !overwrite) {
		Dictionary data;
		data["path"] = logical;
		data["exists"] = true;
		data["fix"] = "pass overwrite=true after confirming the replacement";
		return scene_create_failure("precondition_failed", "target scene already exists", data);
	}

	Dictionary data;
	data["path"] = logical;
	data["root_type"] = root_type;
	data["root_name"] = root_name;
	data["exists"] = exists;
	data["overwrite"] = overwrite;
	data["open"] = open_after;
	data["applied"] = false;
	data["dry_run"] = p_ctx.dry_run;
	if (p_ctx.dry_run) {
		data["would_create"] = true;
		if (exists) {
			data["bytes"] = FileAccess::get_size(resolved.absolute);
		}
		return ToolResult::success(data);
	}

	if (exists && overwrite && !p_ctx.confirmed) {
		Dictionary confirm;
		confirm["path"] = logical;
		confirm["exists"] = true;
		confirm["confirm_request"] = "replace an existing scene file";
		return scene_create_failure("confirmation_required", "replacing an existing scene needs confirmation", confirm);
	}

	Vector<uint8_t> old_bytes;
	if (exists) {
		Error read_error = OK;
		old_bytes = FileAccess::get_file_as_bytes(resolved.absolute, &read_error);
		if (read_error != OK) {
			Dictionary fail;
			fail["path"] = logical;
			fail["error"] = int(read_error);
			fail["fix"] = "make the target scene readable before replacing it";
			return scene_create_failure("write_failed", "could not snapshot the target scene", fail);
		}
		Ref<FileAccess> probe = FileAccess::open(resolved.absolute, FileAccess::READ_WRITE);
		if (probe.is_null()) {
			Dictionary fail;
			fail["path"] = logical;
			fail["fix"] = "remove the read-only flag or choose another path";
			return scene_create_failure("precondition_failed", "target scene is not writable", fail);
		}
	} else {
		const String parent = resolved.absolute.get_base_dir();
		if (!DirAccess::dir_exists_absolute(parent)) {
			// Saving a new scene under a fresh folder is normal editor work (Save As does
			// it too); requiring the caller to mkdir first just fails the common case.
			const Error mkdir_error = DirAccess::make_dir_recursive_absolute(parent);
			if (mkdir_error != OK) {
				Dictionary fail;
				fail["path"] = logical;
				fail["error"] = int(mkdir_error);
				fail["fix"] = "create the target directory by hand and retry";
				return scene_create_failure("write_failed", "could not create the target directory", fail);
			}
		}
	}

	Object *instantiated = ClassDB::instantiate(root_type_name);
	Node *root = Object::cast_to<Node>(instantiated);
	if (root == nullptr) {
		if (instantiated != nullptr) {
			memdelete(instantiated);
		}
		Dictionary fail;
		fail["root_type"] = root_type;
		return scene_create_failure("invalid_params", "root_type did not instantiate a Node", fail);
	}
	root->set_name(StringName(root_name));

	Ref<PackedScene> packed;
	packed.instantiate();
	const Error pack_error = packed->pack(root);
	memdelete(root);
	if (pack_error != OK) {
		const bool restored = restore_file(resolved.absolute, exists, old_bytes);
		Dictionary fail;
		fail["path"] = logical;
		fail["error"] = int(pack_error);
		fail["restored"] = restored;
		return scene_create_failure("write_failed", "could not pack the new scene", fail);
	}

	const Error save_error = ResourceSaver::save(packed, logical, ResourceSaver::FLAG_CHANGE_PATH);
	const bool file_written = FileAccess::exists(resolved.absolute) && FileAccess::get_size(resolved.absolute) > 0;
	if (save_error != OK || !file_written) {
		const bool restored = restore_file(resolved.absolute, exists, old_bytes);
		Dictionary fail;
		fail["path"] = logical;
		fail["error"] = int(save_error);
		fail["file_exists"] = FileAccess::exists(resolved.absolute);
		fail["restored"] = restored;
		if (!restored) {
			fail["restore_failed"] = true;
		}
		fail["fix"] = "check that the target is writable and the path has a supported scene extension";
		return scene_create_failure("write_failed", "scene could not be created", fail);
	}

	if (EditorFileSystem *file_system = EditorFileSystem::get_singleton()) {
		file_system->update_file(logical);
	}
	invalidate_scene_cache(logical);

	data["applied"] = true;
	data["created"] = true;
	data["overwritten"] = exists;
	data["bytes"] = FileAccess::get_size(resolved.absolute);
	data["sha256"] = FileAccess::get_sha256(resolved.absolute);

	if (open_after) {
		ei->open_scene_from_path(logical);
		Node *after_root = ei->get_edited_scene_root();
		const String after_path = after_root != nullptr ? after_root->get_scene_file_path() : String();
		const bool ready = after_root != nullptr && after_path == logical;
		data["opened"] = ready;
		data["status"] = ready ? "ready" : "loading";
		if (ready) {
			data["root"] = "/root/" + String(after_root->get_name());
			data["root_name"] = String(after_root->get_name());
			data["root_type"] = String(after_root->get_class());
		}
	} else {
		data["opened"] = false;
		data["status"] = "created";
	}

	return ToolResult::success(data);
#else
	return scene_create_failure("unsupported", "scene.create requires an editor build");
#endif
}

} // namespace agent
