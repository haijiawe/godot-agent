#include "scene/skeleton_tools.h"

#include "agent_host.h"
#include "core/object/class_db.h"
#include "core/object/undo_redo.h"
#include "core/os/os.h"
#include "scene/3d/skeleton_3d.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "scene/resources/3d/skin.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#include "editor/editor_undo_redo_manager.h"
#endif

namespace agent {

namespace {

constexpr int SKELETON_MAX_BONES = 4096;

struct BoneState {
	String name;
	int parent = -1;
	Transform3D rest;
	Vector3 position;
	Quaternion rotation;
	Vector3 scale = Vector3(1, 1, 1);
	bool enabled = true;
	Vector3 skin_scale = Vector3(1, 1, 1);
};

ToolResult skeleton_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

bool read_number(const Variant &p_value, double &r_out) {
	if (p_value.get_type() == Variant::INT || p_value.get_type() == Variant::FLOAT) {
		r_out = double(p_value);
		return true;
	}
	return false;
}

bool read_int(const Variant &p_value, int &r_out) {
	double number = 0;
	if (!read_number(p_value, number)) {
		return false;
	}
	r_out = int(number);
	return true;
}

bool parse_vec3(const Variant &p_value, Vector3 &r_out, String &r_reason) {
	if (p_value.get_type() == Variant::ARRAY) {
		const Array values = p_value;
		if (values.size() != 3) {
			r_reason = "vectors must have 3 numbers";
			return false;
		}
		double x = 0;
		double y = 0;
		double z = 0;
		if (!read_number(values[0], x) || !read_number(values[1], y) || !read_number(values[2], z)) {
			r_reason = "vectors must contain numbers";
			return false;
		}
		r_out = Vector3(x, y, z);
		return true;
	}
	if (p_value.get_type() == Variant::DICTIONARY) {
		const Dictionary values = p_value;
		double x = 0;
		double y = 0;
		double z = 0;
		if (!values.has("x") || !values.has("y") || !values.has("z") ||
				!read_number(values["x"], x) || !read_number(values["y"], y) || !read_number(values["z"], z)) {
			r_reason = "vector objects need numeric x, y and z";
			return false;
		}
		r_out = Vector3(x, y, z);
		return true;
	}
	r_reason = "vector must be an array or object";
	return false;
}

bool parse_quaternion(const Variant &p_value, Quaternion &r_out, String &r_reason) {
	const Array values = p_value;
	if (values.size() != 4) {
		r_reason = "rotation must be a quaternion array with 4 numbers";
		return false;
	}
	double x = 0;
	double y = 0;
	double z = 0;
	double w = 0;
	if (!read_number(values[0], x) || !read_number(values[1], y) || !read_number(values[2], z) || !read_number(values[3], w)) {
		r_reason = "rotation must contain numbers";
		return false;
	}
	r_out = Quaternion(x, y, z, w);
	if (r_out.length_squared() < 0.000001f) {
		r_reason = "rotation quaternion must not be zero";
		return false;
	}
	r_out.normalize();
	return true;
}

bool parse_euler_degrees(const Variant &p_value, Quaternion &r_out, String &r_reason) {
	Vector3 degrees;
	if (!parse_vec3(p_value, degrees, r_reason)) {
		return false;
	}
	r_out = Basis::from_euler(degrees * (3.14159265358979323846 / 180.0), EulerOrder::XYZ).get_rotation_quaternion();
	return true;
}

bool parse_transform(const Variant &p_value, Transform3D &r_out, String &r_reason) {
	if (p_value.get_type() != Variant::DICTIONARY) {
		r_reason = "transform must be an object with position/rotation/scale";
		return false;
	}
	const Dictionary value = p_value;
	Vector3 position = Vector3();
	Quaternion rotation = Quaternion();
	Vector3 scale = Vector3(1, 1, 1);
	if (value.has("position") && !parse_vec3(value["position"], position, r_reason)) {
		r_reason = "transform.position: " + r_reason;
		return false;
	}
	if (value.has("rotation")) {
		if (!parse_quaternion(value["rotation"], rotation, r_reason)) {
			r_reason = "transform.rotation: " + r_reason;
			return false;
		}
	} else if (value.has("rotation_degrees")) {
		if (!parse_euler_degrees(value["rotation_degrees"], rotation, r_reason)) {
			r_reason = "transform.rotation_degrees: " + r_reason;
			return false;
		}
	}
	if (value.has("scale") && !parse_vec3(value["scale"], scale, r_reason)) {
		r_reason = "transform.scale: " + r_reason;
		return false;
	}
	r_out = Transform3D(Basis(rotation, scale), position);
	return true;
}

Array vec3_json(const Vector3 &p_value) {
	Array out;
	out.push_back(p_value.x);
	out.push_back(p_value.y);
	out.push_back(p_value.z);
	return out;
}

Array quaternion_json(const Quaternion &p_value) {
	Array out;
	out.push_back(p_value.x);
	out.push_back(p_value.y);
	out.push_back(p_value.z);
	out.push_back(p_value.w);
	return out;
}

Dictionary transform_json(const Transform3D &p_value) {
	Dictionary out;
	out["position"] = vec3_json(p_value.origin);
	out["rotation"] = quaternion_json(p_value.basis.get_rotation_quaternion());
	out["scale"] = vec3_json(p_value.basis.get_scale());
	Array basis;
	for (int row = 0; row < 3; row++) {
		for (int column = 0; column < 3; column++) {
			basis.push_back(p_value.basis.rows[row][column]);
		}
	}
	out["basis"] = basis;
	return out;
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

Skeleton3D *skeleton_argument(ToolContext &p_ctx, Node *&r_root, ToolResult &r_failure) {
	r_root = edited_root();
	if (r_root == nullptr) {
		r_failure = skeleton_failure("precondition_failed", "no edited scene is open");
		return nullptr;
	}
	const String path = p_ctx.args.has("node") ? String(p_ctx.args["node"]).strip_edges() : String();
	if (path.is_empty()) {
		Dictionary data;
		data["param"] = "node";
		r_failure = skeleton_failure("invalid_params", "skeleton.mutate needs a node path", data);
		return nullptr;
	}
	Node *node = resolve_node(r_root, path);
	if (node == nullptr) {
		Dictionary data;
		data["node"] = path;
		r_failure = skeleton_failure("not_found", "node was not found", data);
		return nullptr;
	}
	Skeleton3D *skeleton = Object::cast_to<Skeleton3D>(node);
	if (skeleton == nullptr) {
		Dictionary data;
		data["node"] = logical_path(node, r_root);
		data["class"] = node->get_class();
		r_failure = skeleton_failure("invalid_params", "node is not a Skeleton3D", data);
		return nullptr;
	}
	return skeleton;
}

int bone_index_argument(const Dictionary &p_args, Skeleton3D *p_skeleton, bool p_required, ToolResult &r_failure) {
	int index = -1;
	if (p_args.has("bone")) {
		if (!read_int(p_args["bone"], index)) {
			Dictionary data;
			data["param"] = "bone";
			data["expected"] = "int";
			r_failure = skeleton_failure("invalid_params", "bone must be an integer index", data);
			return -1;
		}
	}
	if (p_args.has("bone_name")) {
		const String name = String(p_args["bone_name"]).strip_edges();
		const int found = p_skeleton->find_bone(name);
		if (found < 0) {
			Dictionary data;
			data["bone_name"] = name;
			Array available;
			for (int i = 0; i < p_skeleton->get_bone_count(); i++) {
				available.push_back(p_skeleton->get_bone_name(i));
			}
			data["available"] = available;
			r_failure = skeleton_failure("not_found", "bone name was not found", data);
			return -1;
		}
		if (index >= 0 && index != found) {
			Dictionary data;
			data["bone"] = index;
			data["bone_name"] = name;
			data["found"] = found;
			r_failure = skeleton_failure("invalid_params", "bone and bone_name refer to different bones", data);
			return -1;
		}
		index = found;
	}
	if (index < 0 && p_required) {
		Dictionary data;
		data["param"] = "bone";
		r_failure = skeleton_failure("invalid_params", "bone or bone_name is required", data);
		return -1;
	}
	if (index >= p_skeleton->get_bone_count()) {
		Dictionary data;
		data["bone"] = index;
		data["bone_count"] = p_skeleton->get_bone_count();
		r_failure = skeleton_failure("invalid_params", "bone index is outside the skeleton", data);
		return -1;
	}
	return index;
}

Vector<BoneState> capture_bones(Skeleton3D *p_skeleton) {
	Vector<BoneState> out;
	const int count = p_skeleton->get_bone_count();
	for (int i = 0; i < count; i++) {
		BoneState state;
		state.name = p_skeleton->get_bone_name(i);
		state.parent = p_skeleton->get_bone_parent(i);
		state.rest = p_skeleton->get_bone_rest(i);
		state.position = p_skeleton->get_bone_pose_position(i);
		state.rotation = p_skeleton->get_bone_pose_rotation(i);
		state.scale = p_skeleton->get_bone_pose_scale(i);
		state.enabled = p_skeleton->is_bone_enabled(i);
		state.skin_scale = p_skeleton->get_bone_skin_scale(i);
		out.push_back(state);
	}
	return out;
}

#ifdef TOOLS_ENABLED
void add_restore_operations(EditorUndoRedoManager *p_undo, Skeleton3D *p_skeleton, const Vector<BoneState> &p_state) {
	p_undo->add_undo_method(p_skeleton, "clear_bones");
	for (int i = 0; i < p_state.size(); i++) {
		const BoneState &bone = p_state[i];
		p_undo->add_undo_method(p_skeleton, "add_bone", bone.name);
		p_undo->add_undo_method(p_skeleton, "set_bone_parent", i, bone.parent);
		p_undo->add_undo_method(p_skeleton, "set_bone_rest", i, bone.rest);
		p_undo->add_undo_method(p_skeleton, "set_bone_pose_position", i, bone.position);
		p_undo->add_undo_method(p_skeleton, "set_bone_pose_rotation", i, bone.rotation);
		p_undo->add_undo_method(p_skeleton, "set_bone_pose_scale", i, bone.scale);
		p_undo->add_undo_method(p_skeleton, "set_bone_enabled", i, bone.enabled);
		p_undo->add_undo_method(p_skeleton, "set_bone_skin_scale", i, bone.skin_scale);
	}
}
#endif

bool parse_pose_fields(const Dictionary &p_args, Vector3 &r_position, Quaternion &r_rotation, Vector3 &r_scale, String &r_reason) {
	if (p_args.has("position") && !parse_vec3(p_args["position"], r_position, r_reason)) {
		r_reason = "position: " + r_reason;
		return false;
	}
	if (p_args.has("rotation")) {
		if (!parse_quaternion(p_args["rotation"], r_rotation, r_reason)) {
			r_reason = "rotation: " + r_reason;
			return false;
		}
	} else if (p_args.has("rotation_degrees")) {
		if (!parse_euler_degrees(p_args["rotation_degrees"], r_rotation, r_reason)) {
			r_reason = "rotation_degrees: " + r_reason;
			return false;
		}
	}
	if (p_args.has("scale") && !parse_vec3(p_args["scale"], r_scale, r_reason)) {
		r_reason = "scale: " + r_reason;
		return false;
	}
	return true;
}

Dictionary skeleton_summary(ToolContext &p_ctx, Skeleton3D *p_skeleton, Node *p_root, const String &p_action) {
	Dictionary data;
	data["action"] = p_action;
	data["node"] = logical_path(p_skeleton, p_root);
	data["bone_count"] = p_skeleton->get_bone_count();
	data["motion_scale"] = p_skeleton->get_motion_scale();
	data["show_rest_only"] = p_skeleton->is_show_rest_only();
	Array bones;
	for (int i = 0; i < p_skeleton->get_bone_count(); i++) {
		Dictionary bone;
		bone["index"] = i;
		bone["name"] = p_skeleton->get_bone_name(i);
		bone["parent"] = p_skeleton->get_bone_parent(i);
		bone["rest"] = transform_json(p_skeleton->get_bone_rest(i));
		bone["pose"] = transform_json(p_skeleton->get_bone_pose(i));
		bone["global_rest"] = transform_json(p_skeleton->get_bone_global_rest(i));
		bone["global_pose"] = transform_json(p_skeleton->get_bone_global_pose(i));
		bone["enabled"] = p_skeleton->is_bone_enabled(i);
		bone["skin_scale"] = vec3_json(p_skeleton->get_bone_skin_scale(i));
		bones.push_back(bone);
	}
	data["bones"] = bones;
	data["undo_recorded"] = false;
	(void)p_ctx;
	return data;
}

ToolResult tool_skeleton_get(ToolContext &p_ctx, Skeleton3D *p_skeleton, Node *p_root) {
	return ToolResult::success(skeleton_summary(p_ctx, p_skeleton, p_root, "get"));
}

ToolResult tool_skeleton_add(ToolContext &p_ctx, Skeleton3D *p_skeleton, Node *p_root) {
#ifdef TOOLS_ENABLED
	if (!p_ctx.args.has("name") || String(p_ctx.args["name"]).strip_edges().is_empty()) {
		Dictionary data;
		data["param"] = "name";
		return skeleton_failure("invalid_params", "add_bone needs a bone name", data);
	}
	const String name = String(p_ctx.args["name"]).strip_edges();
	if (name.contains_char(':') || name.contains_char('/')) {
		Dictionary data;
		data["name"] = name;
		return skeleton_failure("invalid_params", "bone names cannot contain ':' or '/'", data);
	}
	if (p_skeleton->find_bone(name) >= 0) {
		Dictionary data;
		data["name"] = name;
		return skeleton_failure("conflict", "a bone with that name already exists", data);
	}
	if (p_skeleton->get_bone_count() >= SKELETON_MAX_BONES) {
		Dictionary data;
		data["limit"] = SKELETON_MAX_BONES;
		return skeleton_failure("too_large", "skeleton has too many bones", data);
	}
	int parent = -1;
	if (p_ctx.args.has("parent") && !read_int(p_ctx.args["parent"], parent)) {
		Dictionary data;
		data["param"] = "parent";
		return skeleton_failure("invalid_params", "parent must be an integer bone index", data);
	}
	if (p_ctx.args.has("parent_name")) {
		const String parent_name = String(p_ctx.args["parent_name"]).strip_edges();
		parent = p_skeleton->find_bone(parent_name);
		if (parent < 0) {
			Dictionary data;
			data["parent_name"] = parent_name;
			return skeleton_failure("not_found", "parent bone name was not found", data);
		}
	}
	if (parent < -1 || parent >= p_skeleton->get_bone_count()) {
		Dictionary data;
		data["parent"] = parent;
		data["bone_count"] = p_skeleton->get_bone_count();
		return skeleton_failure("invalid_params", "parent bone is outside the skeleton", data);
	}
	Transform3D rest;
	String reason;
	if (p_ctx.args.has("rest")) {
		if (!parse_transform(p_ctx.args["rest"], rest, reason)) {
			Dictionary data;
			data["param"] = "rest";
			data["reason"] = reason;
			return skeleton_failure("invalid_params", "rest transform is invalid", data);
		}
	}
	Vector3 position = rest.origin;
	Quaternion rotation = rest.basis.get_rotation_quaternion();
	Vector3 scale = rest.basis.get_scale();
	if (!parse_pose_fields(p_ctx.args, position, rotation, scale, reason)) {
		Dictionary data;
		data["reason"] = reason;
		return skeleton_failure("invalid_params", "pose transform is invalid", data);
	}
	Dictionary data;
	data["action"] = "add_bone";
	data["node"] = logical_path(p_skeleton, p_root);
	data["name"] = name;
	data["parent"] = parent;
	data["index"] = p_skeleton->get_bone_count();
	data["applied"] = !p_ctx.dry_run;
	data["dry_run"] = p_ctx.dry_run;
	data["undo_recorded"] = false;
	if (p_ctx.dry_run) {
		data["would_add"] = true;
		return ToolResult::success(data);
	}
	EditorUndoRedoManager *undo = EditorUndoRedoManager::get_singleton();
	if (undo == nullptr) {
		return skeleton_failure("precondition_failed", "the editor undo manager is not available");
	}
	const Vector<BoneState> before = capture_bones(p_skeleton);
	undo->create_action("Agent: skeleton.add_bone", UndoRedo::MERGE_DISABLE, p_skeleton);
	undo->add_do_method(p_skeleton, "add_bone", name);
	undo->add_do_method(p_skeleton, "set_bone_parent", int(before.size()), parent);
	undo->add_do_method(p_skeleton, "set_bone_rest", int(before.size()), rest);
	undo->add_do_method(p_skeleton, "set_bone_pose_position", int(before.size()), position);
	undo->add_do_method(p_skeleton, "set_bone_pose_rotation", int(before.size()), rotation);
	undo->add_do_method(p_skeleton, "set_bone_pose_scale", int(before.size()), scale);
	add_restore_operations(undo, p_skeleton, before);
	undo->commit_action(true);
	data["bone_count"] = p_skeleton->get_bone_count();
	data["undo_recorded"] = true;
	return ToolResult::success(data);
#else
	(void)p_ctx;
	(void)p_skeleton;
	(void)p_root;
	return skeleton_failure("unsupported", "skeleton editing requires the editor build");
#endif
}

ToolResult tool_skeleton_set(ToolContext &p_ctx, Skeleton3D *p_skeleton, Node *p_root) {
#ifdef TOOLS_ENABLED
	ToolResult failure;
	const int index = bone_index_argument(p_ctx.args, p_skeleton, true, failure);
	if (index < 0) {
		return failure;
	}
	Dictionary data;
	data["action"] = "set";
	data["node"] = logical_path(p_skeleton, p_root);
	data["bone"] = index;
	data["name"] = p_skeleton->get_bone_name(index);
	Array changed;
	String reason;
	Transform3D rest;
	Vector3 position = p_skeleton->get_bone_pose_position(index);
	Quaternion rotation = p_skeleton->get_bone_pose_rotation(index);
	Vector3 scale = p_skeleton->get_bone_pose_scale(index);
	Vector3 skin_scale = p_skeleton->get_bone_skin_scale(index);
	bool enabled = p_skeleton->is_bone_enabled(index);
	int parent = p_skeleton->get_bone_parent(index);
	if (p_ctx.args.has("rest")) {
		if (!parse_transform(p_ctx.args["rest"], rest, reason)) {
			Dictionary fail_data;
			fail_data["param"] = "rest";
			fail_data["reason"] = reason;
			return skeleton_failure("invalid_params", "rest transform is invalid", fail_data);
		}
		changed.push_back("rest");
	}
	if (!parse_pose_fields(p_ctx.args, position, rotation, scale, reason)) {
		Dictionary fail_data;
		fail_data["reason"] = reason;
		return skeleton_failure("invalid_params", "pose transform is invalid", fail_data);
	}
	if (p_ctx.args.has("position")) {
		changed.push_back("position");
	}
	if (p_ctx.args.has("rotation") || p_ctx.args.has("rotation_degrees")) {
		changed.push_back("rotation");
	}
	if (p_ctx.args.has("scale")) {
		changed.push_back("scale");
	}
	if (p_ctx.args.has("enabled")) {
		if (p_ctx.args["enabled"].get_type() != Variant::BOOL) {
			Dictionary fail_data;
			fail_data["param"] = "enabled";
			return skeleton_failure("invalid_params", "enabled must be a boolean", fail_data);
		}
		enabled = bool(p_ctx.args["enabled"]);
		changed.push_back("enabled");
	}
	if (p_ctx.args.has("skin_scale")) {
		if (!parse_vec3(p_ctx.args["skin_scale"], skin_scale, reason)) {
			Dictionary fail_data;
			fail_data["param"] = "skin_scale";
			fail_data["reason"] = reason;
			return skeleton_failure("invalid_params", "skin_scale is invalid", fail_data);
		}
		changed.push_back("skin_scale");
	}
	if (p_ctx.args.has("parent")) {
		if (!read_int(p_ctx.args["parent"], parent)) {
			Dictionary fail_data;
			fail_data["param"] = "parent";
			return skeleton_failure("invalid_params", "parent must be an integer bone index", fail_data);
		}
		changed.push_back("parent");
	}
	if (p_ctx.args.has("parent_name")) {
		const String parent_name = String(p_ctx.args["parent_name"]).strip_edges();
		parent = p_skeleton->find_bone(parent_name);
		if (parent < 0) {
			Dictionary fail_data;
			fail_data["parent_name"] = parent_name;
			return skeleton_failure("not_found", "parent bone name was not found", fail_data);
		}
		changed.push_back("parent");
	}
	if (parent < -1 || parent >= p_skeleton->get_bone_count() || parent == index) {
		Dictionary fail_data;
		fail_data["parent"] = parent;
		fail_data["bone"] = index;
		return skeleton_failure("invalid_params", "parent bone must be another bone or -1", fail_data);
	}
	if (changed.is_empty()) {
		return skeleton_failure("invalid_params", "set needs at least one changed field");
	}
	data["changed"] = changed;
	data["applied"] = !p_ctx.dry_run;
	data["dry_run"] = p_ctx.dry_run;
	data["undo_recorded"] = false;
	if (p_ctx.dry_run) {
		data["would_change"] = true;
		return ToolResult::success(data);
	}
	EditorUndoRedoManager *undo = EditorUndoRedoManager::get_singleton();
	if (undo == nullptr) {
		return skeleton_failure("precondition_failed", "the editor undo manager is not available");
	}
	const Array changed_fields = changed;
	undo->create_action("Agent: skeleton.set", UndoRedo::MERGE_DISABLE, p_skeleton);
	for (int i = 0; i < changed_fields.size(); i++) {
		const String field = changed_fields[i];
		if (field == "rest") {
			undo->add_do_property(p_skeleton, vformat("bones/%d/rest", index), rest);
			undo->add_undo_property(p_skeleton, vformat("bones/%d/rest", index), p_skeleton->get_bone_rest(index));
		} else if (field == "position") {
			undo->add_do_property(p_skeleton, vformat("bones/%d/position", index), position);
			undo->add_undo_property(p_skeleton, vformat("bones/%d/position", index), p_skeleton->get_bone_pose_position(index));
		} else if (field == "rotation") {
			undo->add_do_property(p_skeleton, vformat("bones/%d/rotation", index), rotation);
			undo->add_undo_property(p_skeleton, vformat("bones/%d/rotation", index), p_skeleton->get_bone_pose_rotation(index));
		} else if (field == "scale") {
			undo->add_do_property(p_skeleton, vformat("bones/%d/scale", index), scale);
			undo->add_undo_property(p_skeleton, vformat("bones/%d/scale", index), p_skeleton->get_bone_pose_scale(index));
		} else if (field == "enabled") {
			undo->add_do_property(p_skeleton, vformat("bones/%d/enabled", index), enabled);
			undo->add_undo_property(p_skeleton, vformat("bones/%d/enabled", index), p_skeleton->is_bone_enabled(index));
		} else if (field == "skin_scale") {
			undo->add_do_property(p_skeleton, vformat("bones/%d/skin_scale", index), skin_scale);
			undo->add_undo_property(p_skeleton, vformat("bones/%d/skin_scale", index), p_skeleton->get_bone_skin_scale(index));
		} else if (field == "parent") {
			undo->add_do_property(p_skeleton, vformat("bones/%d/parent", index), parent);
			undo->add_undo_property(p_skeleton, vformat("bones/%d/parent", index), p_skeleton->get_bone_parent(index));
		}
	}
	undo->commit_action(true);
	data["undo_recorded"] = true;
	return ToolResult::success(data);
#else
	(void)p_ctx;
	(void)p_skeleton;
	(void)p_root;
	return skeleton_failure("unsupported", "skeleton editing requires the editor build");
#endif
}

ToolResult tool_skeleton_reset(ToolContext &p_ctx, Skeleton3D *p_skeleton, Node *p_root) {
#ifdef TOOLS_ENABLED
	ToolResult failure;
	const bool all = !p_ctx.args.has("bone") && !p_ctx.args.has("bone_name");
	const int index = all ? -1 : bone_index_argument(p_ctx.args, p_skeleton, true, failure);
	if (!all && index < 0) {
		return failure;
	}
	const bool reset_skin_scale = p_ctx.args.has("reset_skin_scale") && bool(p_ctx.args["reset_skin_scale"]);
	Dictionary data;
	data["action"] = "reset";
	data["node"] = logical_path(p_skeleton, p_root);
	data["all"] = all;
	if (!all) {
		data["bone"] = index;
	}
	data["reset_skin_scale"] = reset_skin_scale;
	data["applied"] = !p_ctx.dry_run;
	data["dry_run"] = p_ctx.dry_run;
	data["undo_recorded"] = false;
	if (p_ctx.dry_run) {
		data["would_reset"] = true;
		return ToolResult::success(data);
	}
	EditorUndoRedoManager *undo = EditorUndoRedoManager::get_singleton();
	if (undo == nullptr) {
		return skeleton_failure("precondition_failed", "the editor undo manager is not available");
	}
	undo->create_action("Agent: skeleton.reset", UndoRedo::MERGE_DISABLE, p_skeleton);
	if (all) {
		undo->add_do_method(p_skeleton, "reset_bone_poses", reset_skin_scale);
		for (int i = 0; i < p_skeleton->get_bone_count(); i++) {
			undo->add_undo_method(p_skeleton, "set_bone_pose_position", i, p_skeleton->get_bone_pose_position(i));
			undo->add_undo_method(p_skeleton, "set_bone_pose_rotation", i, p_skeleton->get_bone_pose_rotation(i));
			undo->add_undo_method(p_skeleton, "set_bone_pose_scale", i, p_skeleton->get_bone_pose_scale(i));
			if (reset_skin_scale) {
				undo->add_undo_method(p_skeleton, "set_bone_skin_scale", i, p_skeleton->get_bone_skin_scale(i));
			}
		}
	} else {
		undo->add_do_method(p_skeleton, "reset_bone_pose", index, reset_skin_scale);
		undo->add_undo_method(p_skeleton, "set_bone_pose_position", index, p_skeleton->get_bone_pose_position(index));
		undo->add_undo_method(p_skeleton, "set_bone_pose_rotation", index, p_skeleton->get_bone_pose_rotation(index));
		undo->add_undo_method(p_skeleton, "set_bone_pose_scale", index, p_skeleton->get_bone_pose_scale(index));
		if (reset_skin_scale) {
			undo->add_undo_method(p_skeleton, "set_bone_skin_scale", index, p_skeleton->get_bone_skin_scale(index));
		}
	}
	undo->commit_action(true);
	data["undo_recorded"] = true;
	return ToolResult::success(data);
#else
	(void)p_ctx;
	(void)p_skeleton;
	(void)p_root;
	return skeleton_failure("unsupported", "skeleton editing requires the editor build");
#endif
}

ToolResult tool_skeleton_clear(ToolContext &p_ctx, Skeleton3D *p_skeleton, Node *p_root) {
#ifdef TOOLS_ENABLED
	Dictionary data;
	data["action"] = "clear";
	data["node"] = logical_path(p_skeleton, p_root);
	data["bone_count"] = p_skeleton->get_bone_count();
	data["applied"] = false;
	data["dry_run"] = p_ctx.dry_run;
	data["undo_recorded"] = false;
	if (p_ctx.dry_run) {
		data["would_clear"] = true;
		return ToolResult::success(data);
	}
	if (!p_ctx.confirmed) {
		data["confirm_request"] = "clear all bones on " + logical_path(p_skeleton, p_root);
		return skeleton_failure("confirmation_required", "clearing a skeleton needs confirmation", data);
	}
	EditorUndoRedoManager *undo = EditorUndoRedoManager::get_singleton();
	if (undo == nullptr) {
		return skeleton_failure("precondition_failed", "the editor undo manager is not available");
	}
	const Vector<BoneState> before = capture_bones(p_skeleton);
	undo->create_action("Agent: skeleton.clear", UndoRedo::MERGE_DISABLE, p_skeleton);
	undo->add_do_method(p_skeleton, "clear_bones");
	add_restore_operations(undo, p_skeleton, before);
	undo->commit_action(true);
	data["applied"] = true;
	data["bone_count"] = p_skeleton->get_bone_count();
	data["undo_recorded"] = true;
	return ToolResult::success(data);
#else
	(void)p_ctx;
	(void)p_skeleton;
	(void)p_root;
	return skeleton_failure("unsupported", "skeleton editing requires the editor build");
#endif
}

ToolResult tool_skeleton_skin_create(ToolContext &p_ctx, Skeleton3D *p_skeleton, Node *p_root) {
	Dictionary data;
	data["action"] = "skin_create";
	data["node"] = logical_path(p_skeleton, p_root);
	data["bone_count"] = p_skeleton->get_bone_count();
	data["applied"] = !p_ctx.dry_run;
	data["dry_run"] = p_ctx.dry_run;
	data["undo_recorded"] = false;
	if (p_ctx.dry_run) {
		data["would_create"] = true;
		return ToolResult::success(data);
	}
	Ref<Skin> skin = p_skeleton->create_skin_from_rest_transforms();
	if (skin.is_null()) {
		return skeleton_failure("precondition_failed", "skin could not be created");
	}
	String code;
	String message;
	const int handle = p_ctx.host->get_resource_store().acquire(skin, String(), p_ctx.session_id, code, message);
	if (handle == 0) {
		Dictionary fail_data;
		fail_data["reason"] = message;
		return skeleton_failure(code.is_empty() ? "internal" : code, message, fail_data);
	}
	data["handle"] = handle;
	data["bind_count"] = skin->get_bind_count();
	data["revision"] = int64_t(p_ctx.host->get_resource_store().revision_of(handle));
	return ToolResult::success(data);
}

} // namespace

ToolResult tool_skeleton_mutate(ToolContext &p_ctx) {
	const String action = p_ctx.args.has("action") ? String(p_ctx.args["action"]).strip_edges().to_lower() : String("get");
	if (action != "get" && action != "add_bone" && action != "set" && action != "reset" && action != "clear" && action != "skin_create") {
		Dictionary data;
		data["action"] = action;
		return skeleton_failure("invalid_params", "unknown skeleton.mutate action", data);
	}
	Node *root = nullptr;
	ToolResult failure;
	Skeleton3D *skeleton = skeleton_argument(p_ctx, root, failure);
	if (skeleton == nullptr) {
		return failure;
	}
	if (action == "get") {
		return tool_skeleton_get(p_ctx, skeleton, root);
	}
	if (action == "add_bone") {
		return tool_skeleton_add(p_ctx, skeleton, root);
	}
	if (action == "set") {
		return tool_skeleton_set(p_ctx, skeleton, root);
	}
	if (action == "reset") {
		return tool_skeleton_reset(p_ctx, skeleton, root);
	}
	if (action == "clear") {
		return tool_skeleton_clear(p_ctx, skeleton, root);
	}
	return tool_skeleton_skin_create(p_ctx, skeleton, root);
}

} // namespace agent
