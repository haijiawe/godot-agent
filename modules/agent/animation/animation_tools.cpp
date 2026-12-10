#include "animation/animation_tools.h"

#include <climits>
#include <cmath>

#include "agent_host.h"
#include "core/errors.h"
#include "core/io/resource.h"
#include "core/io/resource_loader.h"
#include "core/math/math_funcs.h"
#include "core/object/class_db.h"
#include "core/object/undo_redo.h"
#include "scene/animation/animation_blend_tree.h"
#include "scene/animation/animation_node_state_machine.h"
#include "scene/animation/animation_player.h"
#include "scene/animation/animation_tree.h"
#include "scene/main/node.h"
#include "scene/resources/animation.h"
#include "scene/resources/animation_library.h"
#include "scene/resources/audio/audio_stream.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#include "editor/editor_undo_redo_manager.h"
#endif

namespace agent {

namespace {

constexpr int kMaxAnimations = 256;
constexpr int kMaxTracks = 512;
constexpr int kMaxKeysPerTrack = 512;
constexpr int kMaxTotalKeys = 4096;
constexpr int kMaxMutationOperations = 256;
constexpr int kMaxKeysPerOperation = 512;
constexpr int kMaxTreeStates = 128;
constexpr int kMaxTreeTransitions = 256;
constexpr int kMaxTreeParameters = 128;
constexpr int kMaxTreeString = 256;

#ifdef TOOLS_ENABLED
struct PlayerRef {
	AnimationPlayer *player = nullptr;
	Node *node = nullptr;
	Node *scene_root = nullptr;
};

struct TreeRef {
	AnimationTree *tree = nullptr;
	Node *node = nullptr;
	Node *scene_root = nullptr;
};

struct ClipRef {
	Ref<AnimationLibrary> library;
	Ref<Animation> animation;
	String library_name;
	String animation_name;
};

struct MutationStats {
	int tracks_added = 0;
	int tracks_removed = 0;
	int keys_inserted = 0;
	int keys_updated = 0;
	int keys_removed = 0;
};
#endif

static Dictionary error_data(const String &p_key = String(), const Variant &p_value = Variant()) {
	Dictionary data;
	if (!p_key.is_empty()) {
		data[p_key] = p_value;
	}
	return data;
}

static ToolResult invalid_params(const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure("invalid_params", p_message, p_data);
}

static ToolResult op_failure(const String &p_code, const String &p_message, int p_index,
		const String &p_param = String(), const Variant &p_expected = Variant(),
		const Variant &p_got = Variant()) {
	Dictionary data;
	data["operation_index"] = p_index;
	if (!p_param.is_empty()) {
		data["param"] = p_param;
	}
	if (p_expected.get_type() != Variant::NIL) {
		data["expected"] = p_expected;
	}
	if (p_got.get_type() != Variant::NIL) {
		data["got"] = p_got;
	}
	return ToolResult::failure(p_code, p_message, data);
}

static bool read_string(const Dictionary &p_dict, const String &p_key, String &r_value) {
	if (!p_dict.has(p_key) || p_dict[p_key].get_type() != Variant::STRING) {
		return false;
	}
	r_value = p_dict[p_key];
	return true;
}

static bool read_number(const Variant &p_value, double &r_out) {
	if (p_value.get_type() == Variant::INT) {
		r_out = double(int64_t(p_value));
		return true;
	}
	if (p_value.get_type() == Variant::FLOAT) {
		r_out = double(p_value);
		return Math::is_finite(r_out);
	}
	return false;
}

static bool read_number_field(const Dictionary &p_dict, const String &p_key, double &r_out) {
	return p_dict.has(p_key) && read_number(p_dict[p_key], r_out);
}

static bool read_vector2_value(const Variant &p_value, Vector2 &r_out) {
	Array array;
	if (p_value.get_type() == Variant::ARRAY) {
		array = p_value;
	} else if (p_value.get_type() == Variant::DICTIONARY) {
		const Dictionary dict = p_value;
		array.push_back(dict.get("x", Variant()));
		array.push_back(dict.get("y", Variant()));
	} else {
		return false;
	}
	if (array.size() != 2) {
		return false;
	}
	double x = 0.0;
	double y = 0.0;
	if (!read_number(array[0], x) || !read_number(array[1], y) ||
			!Math::is_finite(x) || !Math::is_finite(y)) {
		return false;
	}
	r_out = Vector2(x, y);
	return true;
}

static bool read_vector3_value(const Variant &p_value, Vector3 &r_out) {
	Array array;
	if (p_value.get_type() == Variant::ARRAY) {
		array = p_value;
	} else if (p_value.get_type() == Variant::DICTIONARY) {
		const Dictionary dict = p_value;
		array.push_back(dict.get("x", Variant()));
		array.push_back(dict.get("y", Variant()));
		array.push_back(dict.get("z", Variant()));
	} else {
		return false;
	}
	if (array.size() != 3) {
		return false;
	}
	double x = 0.0;
	double y = 0.0;
	double z = 0.0;
	if (!read_number(array[0], x) || !read_number(array[1], y) || !read_number(array[2], z) ||
			!Math::is_finite(x) || !Math::is_finite(y) || !Math::is_finite(z)) {
		return false;
	}
	r_out = Vector3(x, y, z);
	return true;
}

static bool read_int_field(const Dictionary &p_dict, const String &p_key, int &r_out) {
	if (!p_dict.has(p_key)) {
		return false;
	}
	double value = 0.0;
	if (!read_number(p_dict[p_key], value) || value != Math::floor(value) ||
			value < double(INT32_MIN) || value > double(INT32_MAX)) {
		return false;
	}
	r_out = int(value);
	return true;
}

static bool read_bool_field(const Dictionary &p_dict, const String &p_key, bool &r_out) {
	if (!p_dict.has(p_key) || p_dict[p_key].get_type() != Variant::BOOL) {
		return false;
	}
	r_out = bool(p_dict[p_key]);
	return true;
}

static bool array_numbers(const Variant &p_value, int p_count, double *r_values) {
	if (p_value.get_type() != Variant::ARRAY) {
		return false;
	}
	const Array values = p_value;
	if (values.size() != p_count) {
		return false;
	}
	for (int i = 0; i < p_count; i++) {
		if (!read_number(values[i], r_values[i])) {
			return false;
		}
	}
	return true;
}

static Variant json_safe(const Variant &p_value, int p_depth = 0) {
	if (p_depth > 4) {
		return String("<max-depth>");
	}
	switch (p_value.get_type()) {
		case Variant::NIL:
		case Variant::BOOL:
		case Variant::INT:
		case Variant::FLOAT:
		case Variant::STRING:
		case Variant::STRING_NAME:
			return p_value;
		case Variant::NODE_PATH:
			return String(p_value);
		case Variant::VECTOR2: {
			const Vector2 value = p_value;
			Array out;
			out.push_back(value.x);
			out.push_back(value.y);
			return out;
		}
		case Variant::VECTOR2I: {
			const Vector2i value = p_value;
			Array out;
			out.push_back(value.x);
			out.push_back(value.y);
			return out;
		}
		case Variant::VECTOR3: {
			const Vector3 value = p_value;
			Array out;
			out.push_back(value.x);
			out.push_back(value.y);
			out.push_back(value.z);
			return out;
		}
		case Variant::VECTOR3I: {
			const Vector3i value = p_value;
			Array out;
			out.push_back(value.x);
			out.push_back(value.y);
			out.push_back(value.z);
			return out;
		}
		case Variant::QUATERNION: {
			const Quaternion value = p_value;
			Array out;
			out.push_back(value.x);
			out.push_back(value.y);
			out.push_back(value.z);
			out.push_back(value.w);
			return out;
		}
		case Variant::COLOR: {
			const Color value = p_value;
			Array out;
			out.push_back(value.r);
			out.push_back(value.g);
			out.push_back(value.b);
			out.push_back(value.a);
			return out;
		}
		case Variant::ARRAY: {
			const Array values = p_value;
			Array out;
			const int limit = MIN(values.size(), 256);
			for (int i = 0; i < limit; i++) {
				out.push_back(json_safe(values[i], p_depth + 1));
			}
			return out;
		}
		case Variant::DICTIONARY: {
			const Dictionary values = p_value;
			Dictionary out;
			int count = 0;
			for (const KeyValue<Variant, Variant> &entry : values) {
				if (count++ >= 128) {
					break;
				}
				out[json_safe(entry.key, p_depth + 1)] = json_safe(entry.value, p_depth + 1);
			}
			return out;
		}
		case Variant::OBJECT: {
			Object *object = p_value;
			if (object == nullptr) {
				return Variant();
			}
			Resource *resource = Object::cast_to<Resource>(object);
			Dictionary out;
			out["type"] = object->get_class();
			if (resource != nullptr && !resource->get_path().is_empty()) {
				out["path"] = resource->get_path();
			}
			return out;
		}
		default:
			return String(Variant::get_type_name(p_value.get_type()));
	}
}

static String node_logical_path(Node *p_root, Node *p_node) {
	if (p_root == nullptr || p_node == nullptr) {
		return String();
	}
	const String root_logical = "/root/" + String(p_root->get_name());
	if (p_node == p_root) {
		return root_logical;
	}
	const String relative = String(p_root->get_path_to(p_node));
	return relative.is_empty() ? root_logical : root_logical + "/" + relative;
}

static Node *resolve_scene_node(Node *p_root, const String &p_path) {
	if (p_root == nullptr) {
		return nullptr;
	}
	String path = p_path.strip_edges();
	const String root_logical = "/root/" + String(p_root->get_name());
	if (path.is_empty() || path == "." || path == String(p_root->get_name()) || path == root_logical) {
		return p_root;
	}
	const String root_abs = String(p_root->get_path());
	if (path.begins_with(root_abs + "/")) {
		path = path.substr(root_abs.length() + 1);
	} else if (path.begins_with(root_logical + "/")) {
		path = path.substr(root_logical.length() + 1);
	} else if (path.begins_with("/")) {
		return nullptr;
	}
	while (path.begins_with("/")) {
		path = path.substr(1);
	}
	if (path.is_empty()) {
		return p_root;
	}
	return p_root->get_node_or_null(NodePath(path));
}

static String track_type_name(Animation::TrackType p_type) {
	switch (p_type) {
		case Animation::TYPE_VALUE:
			return "value";
		case Animation::TYPE_POSITION_3D:
			return "position";
		case Animation::TYPE_ROTATION_3D:
			return "rotation";
		case Animation::TYPE_SCALE_3D:
			return "scale";
		case Animation::TYPE_BLEND_SHAPE:
			return "blend_shape";
		case Animation::TYPE_METHOD:
			return "method";
		case Animation::TYPE_BEZIER:
			return "bezier";
		case Animation::TYPE_AUDIO:
			return "audio";
		case Animation::TYPE_ANIMATION:
			return "animation";
	}
	return "unknown";
}

static bool parse_track_type(const String &p_name, Animation::TrackType &r_type) {
	if (p_name == "value") {
		r_type = Animation::TYPE_VALUE;
	} else if (p_name == "position") {
		r_type = Animation::TYPE_POSITION_3D;
	} else if (p_name == "rotation") {
		r_type = Animation::TYPE_ROTATION_3D;
	} else if (p_name == "scale") {
		r_type = Animation::TYPE_SCALE_3D;
	} else if (p_name == "blend_shape") {
		r_type = Animation::TYPE_BLEND_SHAPE;
	} else if (p_name == "method") {
		r_type = Animation::TYPE_METHOD;
	} else if (p_name == "bezier") {
		r_type = Animation::TYPE_BEZIER;
	} else if (p_name == "audio") {
		r_type = Animation::TYPE_AUDIO;
	} else if (p_name == "animation") {
		r_type = Animation::TYPE_ANIMATION;
	} else {
		return false;
	}
	return true;
}

static String interpolation_name(Animation::InterpolationType p_type) {
	switch (p_type) {
		case Animation::INTERPOLATION_NEAREST:
			return "nearest";
		case Animation::INTERPOLATION_LINEAR:
			return "linear";
		case Animation::INTERPOLATION_CUBIC:
			return "cubic";
		case Animation::INTERPOLATION_LINEAR_ANGLE:
			return "linear_angle";
		case Animation::INTERPOLATION_CUBIC_ANGLE:
			return "cubic_angle";
		case Animation::INTERPOLATION_MAKIMA:
			return "makima";
		case Animation::INTERPOLATION_MAKIMA_ANGLE:
			return "makima_angle";
	}
	return "unknown";
}

static bool parse_interpolation(const String &p_name, Animation::InterpolationType &r_type) {
	if (p_name == "nearest") {
		r_type = Animation::INTERPOLATION_NEAREST;
	} else if (p_name == "linear") {
		r_type = Animation::INTERPOLATION_LINEAR;
	} else if (p_name == "cubic") {
		r_type = Animation::INTERPOLATION_CUBIC;
	} else if (p_name == "linear_angle") {
		r_type = Animation::INTERPOLATION_LINEAR_ANGLE;
	} else if (p_name == "cubic_angle") {
		r_type = Animation::INTERPOLATION_CUBIC_ANGLE;
	} else if (p_name == "makima") {
		r_type = Animation::INTERPOLATION_MAKIMA;
	} else if (p_name == "makima_angle") {
		r_type = Animation::INTERPOLATION_MAKIMA_ANGLE;
	} else {
		return false;
	}
	return true;
}

static String loop_mode_name(Animation::LoopMode p_mode) {
	switch (p_mode) {
		case Animation::LOOP_NONE:
			return "none";
		case Animation::LOOP_LINEAR:
			return "linear";
		case Animation::LOOP_PINGPONG:
			return "pingpong";
	}
	return "unknown";
}

static bool parse_loop_mode(const String &p_name, Animation::LoopMode &r_mode) {
	if (p_name == "none") {
		r_mode = Animation::LOOP_NONE;
	} else if (p_name == "linear") {
		r_mode = Animation::LOOP_LINEAR;
	} else if (p_name == "pingpong") {
		r_mode = Animation::LOOP_PINGPONG;
	} else if (p_name == "ping_pong") {
		r_mode = Animation::LOOP_PINGPONG;
	} else {
		return false;
	}
	return true;
}

static bool split_clip_name(const String &p_full, String &r_library, String &r_animation) {
	int slash = -1;
	for (int i = 0; i < p_full.length(); i++) {
		if (p_full[i] == '/') {
			slash = i;
		}
	}
	if (slash >= 0) {
		r_library = p_full.substr(0, slash);
		r_animation = p_full.substr(slash + 1);
	} else {
		r_library = String();
		r_animation = p_full;
	}
	if (!AnimationLibrary::is_valid_library_name(r_library) ||
			!AnimationLibrary::is_valid_animation_name(r_animation)) {
		return false;
	}
	return true;
}

#ifdef TOOLS_ENABLED
static Array clip_names(AnimationPlayer *p_player) {
	Array out;
	LocalVector<StringName> libraries;
	p_player->get_animation_library_list(&libraries);
	for (const StringName &library_name : libraries) {
		const Ref<AnimationLibrary> library = p_player->get_animation_library(library_name);
		if (library.is_null()) {
			continue;
		}
		LocalVector<StringName> names;
		library->get_animation_list(&names);
		for (const StringName &name : names) {
			const String full = library_name.is_empty() ? String(name) : String(library_name) + "/" + String(name);
			out.push_back(full);
			if (out.size() >= kMaxAnimations) {
				return out;
			}
		}
	}
	return out;
}

static Array clip_summaries(AnimationPlayer *p_player, bool &r_truncated) {
	Array out;
	r_truncated = false;
	LocalVector<StringName> libraries;
	p_player->get_animation_library_list(&libraries);
	for (const StringName &library_name : libraries) {
		const Ref<AnimationLibrary> library = p_player->get_animation_library(library_name);
		if (library.is_null()) {
			continue;
		}
		LocalVector<StringName> names;
		library->get_animation_list(&names);
		for (const StringName &name : names) {
			if (out.size() >= kMaxAnimations) {
				r_truncated = true;
				continue;
			}
			const Ref<Animation> animation = library->get_animation(name);
			const String full = library_name.is_empty() ? String(name) : String(library_name) + "/" + String(name);
			Dictionary item;
			item["name"] = full;
			item["library"] = String(library_name);
			item["animation"] = String(name);
			if (animation.is_valid()) {
				item["length"] = animation->get_length();
				item["loop_mode"] = loop_mode_name(animation->get_loop_mode());
				item["step"] = animation->get_step();
				item["track_count"] = animation->get_track_count();
			}
			out.push_back(item);
		}
	}
	return out;
}

static bool find_clip(AnimationPlayer *p_player, const String &p_full, ClipRef &r_clip, String &r_error) {
	String requested_library;
	String requested_animation;
	if (!split_clip_name(p_full, requested_library, requested_animation)) {
		r_error = "animation name contains an invalid library or animation name";
		return false;
	}

	LocalVector<StringName> libraries;
	p_player->get_animation_library_list(&libraries);
	for (const StringName &library_name : libraries) {
		const Ref<AnimationLibrary> library = p_player->get_animation_library(library_name);
		if (library.is_null()) {
			continue;
		}
		LocalVector<StringName> names;
		library->get_animation_list(&names);
		for (const StringName &name : names) {
			const String full = library_name.is_empty() ? String(name) : String(library_name) + "/" + String(name);
			if (full != p_full) {
				continue;
			}
			r_clip.library = library;
			r_clip.animation = library->get_animation(name);
			r_clip.library_name = String(library_name);
			r_clip.animation_name = String(name);
			return r_clip.animation.is_valid();
		}
	}
	r_error = "animation was not found in the AnimationPlayer";
	return false;
}

static Ref<Animation> duplicate_animation(const Ref<Animation> &p_animation) {
	if (p_animation.is_null()) {
		return Ref<Animation>();
	}
	const Ref<Resource> duplicate = p_animation->duplicate(true);
	return Ref<Animation>(Object::cast_to<Animation>(duplicate.ptr()));
}

static Ref<Animation> make_animation_copy(const Ref<Animation> &p_animation) {
	Ref<Animation> copy = duplicate_animation(p_animation);
	return copy;
}

static double player_position(AnimationPlayer *p_player) {
	if (String(p_player->get_current_animation()).is_empty()) {
		return 0.0;
	}
	return p_player->get_current_animation_position();
}

static Dictionary playback_snapshot(AnimationPlayer *p_player, Node *p_root) {
	Dictionary data;
	data["node"] = node_logical_path(p_root, p_player);
	data["current"] = String(p_player->get_current_animation());
	data["playing"] = p_player->is_playing();
	const double position = player_position(p_player);
	data["position"] = position;
	data["position_ms"] = int64_t(position * 1000.0 + 0.5);
	data["speed_scale"] = p_player->get_speed_scale();
	Array queue;
	const TypedArray<StringName> names = p_player->get_queue();
	for (int i = 0; i < names.size(); i++) {
		queue.push_back(String(names[i]));
	}
	data["queue"] = queue;
	return data;
}

static bool parse_player(ToolContext &p_ctx, PlayerRef &r_player, ToolResult &r_failure) {
	EditorInterface *editor = EditorInterface::get_singleton();
	if (!p_ctx.host->is_editor() || editor == nullptr) {
		r_failure = ToolResult::failure("precondition_failed", "animation tools are only available in the editor process");
		return false;
	}
	Node *root = editor->get_edited_scene_root();
	if (root == nullptr) {
		Dictionary data;
		data["fix"] = "open a scene in the editor before calling animation tools";
		r_failure = ToolResult::failure("precondition_failed", "there is no edited scene", data);
		return false;
	}
	if (!p_ctx.args.has("node") || p_ctx.args["node"].get_type() != Variant::STRING) {
		r_failure = invalid_params("node must be a logical node path string");
		return false;
	}
	const String path = String(p_ctx.args["node"]);
	Node *node = resolve_scene_node(root, path);
	if (node == nullptr) {
		Dictionary data;
		data["path"] = path;
		data["param"] = "node";
		data["fix"] = "use a logical path such as /root/Main/AnimationPlayer";
		r_failure = ToolResult::failure("not_found", "node was not found in the edited scene", data);
		return false;
	}
	AnimationPlayer *player = Object::cast_to<AnimationPlayer>(node);
	if (player == nullptr) {
		Dictionary data;
		data["path"] = node_logical_path(root, node);
		data["expected"] = "AnimationPlayer";
		data["got"] = node->get_class();
		r_failure = invalid_params("node is not an AnimationPlayer", data);
		return false;
	}
	r_player.player = player;
	r_player.node = node;
	r_player.scene_root = root;
	return true;
}

static bool parse_tree(ToolContext &p_ctx, TreeRef &r_tree, ToolResult &r_failure) {
#ifdef TOOLS_ENABLED
	EditorInterface *editor = EditorInterface::get_singleton();
	if (!p_ctx.host->is_editor() || editor == nullptr) {
		r_failure = ToolResult::failure("precondition_failed", "animation tree tools are only available in the editor process");
		return false;
	}
	Node *root = editor->get_edited_scene_root();
	if (root == nullptr) {
		Dictionary data;
		data["fix"] = "open a scene in the editor before calling animation tree tools";
		r_failure = ToolResult::failure("precondition_failed", "there is no edited scene", data);
		return false;
	}
	if (!p_ctx.args.has("node") || p_ctx.args["node"].get_type() != Variant::STRING) {
		r_failure = invalid_params("node must be a logical node path string");
		return false;
	}
	const String path = String(p_ctx.args["node"]);
	Node *node = resolve_scene_node(root, path);
	if (node == nullptr) {
		Dictionary data;
		data["path"] = path;
		data["param"] = "node";
		data["fix"] = "use a logical path such as /root/Main/AnimationTree";
		r_failure = ToolResult::failure("not_found", "node was not found in the edited scene", data);
		return false;
	}
	AnimationTree *tree = Object::cast_to<AnimationTree>(node);
	if (tree == nullptr) {
		Dictionary data;
		data["path"] = node_logical_path(root, node);
		data["expected"] = "AnimationTree";
		data["got"] = node->get_class();
		r_failure = invalid_params("node is not an AnimationTree", data);
		return false;
	}
	r_tree.tree = tree;
	r_tree.node = node;
	r_tree.scene_root = root;
	return true;
#else
	r_failure = ToolResult::failure("unsupported", "animation tree tools are only available in an editor build");
	return false;
#endif
}

static Ref<AnimationNodeStateMachine> tree_state_machine(AnimationTree *p_tree) {
	if (p_tree == nullptr) {
		return Ref<AnimationNodeStateMachine>();
	}
	const Ref<AnimationRootNode> root = p_tree->get_root_animation_node();
	if (root.is_null()) {
		return Ref<AnimationNodeStateMachine>();
	}
	return Ref<AnimationNodeStateMachine>(Object::cast_to<AnimationNodeStateMachine>(root.ptr()));
}

static Ref<AnimationNodeStateMachine> resolve_nested_state_machine(
		AnimationNodeStateMachine *p_root, const String &p_path, String &r_error, String &r_missing) {
	if (p_root == nullptr) {
		r_error = "root state machine is null";
		return Ref<AnimationNodeStateMachine>();
	}
	Ref<AnimationNodeStateMachine> current(p_root);
	const Vector<String> segments = p_path.split("/", false);
	for (const String &raw : segments) {
		const String segment = raw.strip_edges();
		if (segment.is_empty()) {
			continue;
		}
		if (!current->has_node(StringName(segment))) {
			r_missing = segment;
			return Ref<AnimationNodeStateMachine>();
		}
		const Ref<AnimationNode> node = current->get_node(StringName(segment));
		AnimationNodeStateMachine *nested = node.is_valid() ? Object::cast_to<AnimationNodeStateMachine>(node.ptr()) : nullptr;
		if (nested == nullptr) {
			r_error = vformat("state '%s' is not an AnimationNodeStateMachine", segment);
			return Ref<AnimationNodeStateMachine>();
		}
		current = Ref<AnimationNodeStateMachine>(nested);
	}
	return current;
}
static Ref<AnimationNodeStateMachinePlayback> tree_playback(AnimationTree *p_tree) {
	if (p_tree == nullptr) {
		return Ref<AnimationNodeStateMachinePlayback>();
	}
	return p_tree->get("parameters/playback");
}

static Array vector2_json(const Vector2 &p_value);

static String blend_tree_kind(const Ref<AnimationNode> &p_node) {
	if (p_node.is_null()) {
		return String();
	}
	if (Object::cast_to<AnimationNodeAnimation>(p_node.ptr()) != nullptr) {
		return "animation";
	}
	if (Object::cast_to<AnimationNodeBlend2>(p_node.ptr()) != nullptr) {
		return "blend2";
	}
	if (Object::cast_to<AnimationNodeBlend3>(p_node.ptr()) != nullptr) {
		return "blend3";
	}
	if (Object::cast_to<AnimationNodeAdd2>(p_node.ptr()) != nullptr) {
		return "add2";
	}
	if (Object::cast_to<AnimationNodeAdd3>(p_node.ptr()) != nullptr) {
		return "add3";
	}
	if (Object::cast_to<AnimationNodeTimeScale>(p_node.ptr()) != nullptr) {
		return "time_scale";
	}
	if (Object::cast_to<AnimationNodeTimeSeek>(p_node.ptr()) != nullptr) {
		return "time_seek";
	}
	if (Object::cast_to<AnimationNodeTransition>(p_node.ptr()) != nullptr) {
		return "transition";
	}
	if (Object::cast_to<AnimationNodeBlendTree>(p_node.ptr()) != nullptr) {
		return "blend_tree";
	}
	if (Object::cast_to<AnimationNodeStateMachine>(p_node.ptr()) != nullptr) {
		return "state_machine";
	}
	return p_node->get_class();
}

static Dictionary blend_tree_snapshot(AnimationNodeBlendTree *p_blend) {
	Dictionary out;
	Array nodes;
	bool truncated = false;
	const LocalVector<StringName> names = p_blend->get_node_list();
	for (const StringName &name : names) {
		if (String(name) == "output") {
			continue;
		}
		if (nodes.size() >= kMaxTreeStates) {
			truncated = true;
			break;
		}
		const Ref<AnimationNode> node = p_blend->get_node(name);
		Dictionary entry;
		entry["name"] = String(name);
		entry["kind"] = blend_tree_kind(node);
		entry["position"] = vector2_json(p_blend->get_node_position(name));
		if (node.is_valid()) {
			entry["type"] = node->get_class();
			entry["caption"] = node->get_caption();
			entry["input_count"] = node->get_input_count();
			const AnimationNodeAnimation *animation_node = Object::cast_to<AnimationNodeAnimation>(node.ptr());
			if (animation_node != nullptr) {
				entry["animation"] = String(animation_node->get_animation());
			}
		}
		nodes.push_back(entry);
	}

	Array connections;
	bool connections_truncated = false;
	LocalVector<AnimationNodeBlendTree::NodeConnection> raw_connections;
	p_blend->get_node_connections(&raw_connections);
	for (const AnimationNodeBlendTree::NodeConnection &connection : raw_connections) {
		if (connections.size() >= kMaxTreeTransitions) {
			connections_truncated = true;
			break;
		}
		Dictionary entry;
		entry["from"] = String(connection.output_node);
		entry["to"] = String(connection.input_node);
		entry["port"] = connection.input_index;
		connections.push_back(entry);
	}

	out["nodes"] = nodes;
	out["node_count"] = nodes.size();
	out["nodes_truncated"] = truncated;
	out["connections"] = connections;
	out["connection_count"] = connections.size();
	out["connections_truncated"] = connections_truncated;
	return out;
}

static bool read_blend_name(const Dictionary &p_args, String &r_name, ToolResult &r_failure) {
	if (!p_args.has("name") || p_args["name"].get_type() != Variant::STRING) {
		r_failure = invalid_params("name must be a non-empty string");
		return false;
	}
	r_name = String(p_args["name"]).strip_edges();
	if (r_name.is_empty() || r_name.length() > kMaxTreeString) {
		r_failure = invalid_params("name must be a non-empty string");
		return false;
	}
	if (r_name == "output") {
		Dictionary data;
		data["name"] = r_name;
		data["reason"] = "output is the implicit BlendTree output node";
		r_failure = ToolResult::failure("invalid_params", "output is reserved", data);
		return false;
	}
	if (r_name.contains_char('/')) {
		Dictionary data;
		data["name"] = r_name;
		data["reason"] = "BlendTree node names cannot contain '/'";
		r_failure = ToolResult::failure("invalid_params", "invalid BlendTree node name", data);
		return false;
	}
	return true;
}

static String blend_connection_error_name(AnimationNodeBlendTree::ConnectionError p_error) {
	switch (p_error) {
		case AnimationNodeBlendTree::CONNECTION_OK:
			return "ok";
		case AnimationNodeBlendTree::CONNECTION_ERROR_NO_INPUT:
			return "no_input";
		case AnimationNodeBlendTree::CONNECTION_ERROR_NO_INPUT_INDEX:
			return "no_input_index";
		case AnimationNodeBlendTree::CONNECTION_ERROR_NO_OUTPUT:
			return "no_output";
		case AnimationNodeBlendTree::CONNECTION_ERROR_SAME_NODE:
			return "same_node";
		case AnimationNodeBlendTree::CONNECTION_ERROR_CONNECTION_EXISTS:
			return "connection_exists";
	}
	return "unknown";
}

static Ref<AnimationNode> make_blend_tree_node(
		const String &p_kind, const String &p_animation, String &r_error) {
	if (p_kind == "animation") {
		if (p_animation.strip_edges().is_empty()) {
			r_error = "blend.add kind=animation needs a non-empty animation";
			return Ref<AnimationNode>();
		}
		Ref<AnimationNodeAnimation> node;
		node.instantiate();
		node->set_animation(StringName(p_animation));
		return node;
	}
	if (p_kind == "blend2") {
		Ref<AnimationNodeBlend2> node;
		node.instantiate();
		return node;
	}
	if (p_kind == "blend3") {
		Ref<AnimationNodeBlend3> node;
		node.instantiate();
		return node;
	}
	if (p_kind == "add2") {
		Ref<AnimationNodeAdd2> node;
		node.instantiate();
		return node;
	}
	if (p_kind == "add3") {
		Ref<AnimationNodeAdd3> node;
		node.instantiate();
		return node;
	}
	if (p_kind == "time_scale") {
		Ref<AnimationNodeTimeScale> node;
		node.instantiate();
		return node;
	}
	if (p_kind == "time_seek") {
		Ref<AnimationNodeTimeSeek> node;
		node.instantiate();
		return node;
	}
	if (p_kind == "transition") {
		Ref<AnimationNodeTransition> node;
		node.instantiate();
		return node;
	}
	r_error = "unknown blend node kind";
	return Ref<AnimationNode>();
}

static String transition_switch_mode_name(AnimationNodeStateMachineTransition::SwitchMode p_mode) {
	switch (p_mode) {
		case AnimationNodeStateMachineTransition::SWITCH_MODE_IMMEDIATE:
			return "immediate";
		case AnimationNodeStateMachineTransition::SWITCH_MODE_SYNC:
			return "sync";
		case AnimationNodeStateMachineTransition::SWITCH_MODE_AT_END:
			return "at_end";
	}
	return "unknown";
}

static String transition_advance_mode_name(AnimationNodeStateMachineTransition::AdvanceMode p_mode) {
	switch (p_mode) {
		case AnimationNodeStateMachineTransition::ADVANCE_MODE_DISABLED:
			return "disabled";
		case AnimationNodeStateMachineTransition::ADVANCE_MODE_ENABLED:
			return "enabled";
		case AnimationNodeStateMachineTransition::ADVANCE_MODE_AUTO:
			return "auto";
	}
	return "unknown";
}

static String state_machine_type_name(AnimationNodeStateMachine::StateMachineType p_type) {
	switch (p_type) {
		case AnimationNodeStateMachine::STATE_MACHINE_TYPE_ROOT:
			return "root";
		case AnimationNodeStateMachine::STATE_MACHINE_TYPE_NESTED:
			return "nested";
		case AnimationNodeStateMachine::STATE_MACHINE_TYPE_GROUPED:
			return "grouped";
	}
	return "unknown";
}

static bool read_state_machine_type(const String &p_name, AnimationNodeStateMachine::StateMachineType &r_type) {
	const String name = p_name.strip_edges().to_lower();
	if (name == "root") {
		r_type = AnimationNodeStateMachine::STATE_MACHINE_TYPE_ROOT;
		return true;
	}
	if (name == "nested") {
		r_type = AnimationNodeStateMachine::STATE_MACHINE_TYPE_NESTED;
		return true;
	}
	if (name == "grouped" || name == "group") {
		r_type = AnimationNodeStateMachine::STATE_MACHINE_TYPE_GROUPED;
		return true;
	}
	return false;
}

static Array vector2_json(const Vector2 &p_value) {
	Array out;
	out.push_back(p_value.x);
	out.push_back(p_value.y);
	return out;
}

static Dictionary tree_state_machine_snapshot(AnimationNodeStateMachine *p_state_machine) {
	Dictionary out;
	const LocalVector<StringName> names = p_state_machine->get_node_list();
	Array states;
	bool states_truncated = false;
	for (const StringName &name : names) {
		if (states.size() >= kMaxTreeStates) {
			states_truncated = true;
			break;
		}
		const Ref<AnimationNode> node = p_state_machine->get_node(name);
		Dictionary state;
		state["name"] = String(name);
		if (node.is_valid()) {
			state["type"] = node->get_class();
			state["caption"] = node->get_caption();
			const AnimationNodeAnimation *animation_node = Object::cast_to<AnimationNodeAnimation>(node.ptr());
			if (animation_node != nullptr) {
				state["animation"] = String(animation_node->get_animation());
			}
		} else {
			state["type"] = String();
		}
		state["position"] = vector2_json(p_state_machine->get_node_position(name));
		states.push_back(state);
	}
	out["states"] = states;
	out["state_count"] = states.size();
	out["states_truncated"] = states_truncated;

	Array transitions;
	bool transitions_truncated = false;
	const int transition_count = p_state_machine->get_transition_count();
	for (int i = 0; i < transition_count; i++) {
		if (transitions.size() >= kMaxTreeTransitions) {
			transitions_truncated = true;
			break;
		}
		const Ref<AnimationNodeStateMachineTransition> transition = p_state_machine->get_transition(i);
		Dictionary entry;
		entry["index"] = i;
		entry["from"] = String(p_state_machine->get_transition_from(i));
		entry["to"] = String(p_state_machine->get_transition_to(i));
		if (transition.is_valid()) {
			entry["switch_mode"] = transition_switch_mode_name(transition->get_switch_mode());
			entry["advance_mode"] = transition_advance_mode_name(transition->get_advance_mode());
			entry["advance_condition"] = String(transition->get_advance_condition());
			entry["advance_expression"] = transition->get_advance_expression();
			entry["xfade_time"] = transition->get_xfade_time();
			entry["priority"] = transition->get_priority();
			entry["reset"] = transition->is_reset();
			entry["break_loop_at_end"] = transition->is_loop_broken_at_end();
		}
		transitions.push_back(entry);
	}
	out["transitions"] = transitions;
	out["transition_count"] = transition_count;
	out["transitions_truncated"] = transitions_truncated;
	out["state_machine_type"] = state_machine_type_name(p_state_machine->get_state_machine_type());
	out["allow_transition_to_self"] = p_state_machine->is_allow_transition_to_self();
	out["reset_ends"] = p_state_machine->are_ends_reset();
	out["graph_offset"] = vector2_json(p_state_machine->get_graph_offset());
	return out;
}

static Dictionary tree_playback_snapshot(AnimationTree *p_tree) {
	Dictionary out;
	const Ref<AnimationNodeStateMachinePlayback> playback = tree_playback(p_tree);
	if (playback.is_null()) {
		return out;
	}
	out["current"] = String(playback->get_current_node());
	out["playing"] = playback->is_playing();
	out["is_end"] = playback->is_end();
	out["fading_from"] = String(playback->get_fading_from_node());
	out["current_position"] = playback->get_current_play_pos();
	out["current_length"] = playback->get_current_length();
	out["fading_from_position"] = playback->get_fading_from_play_pos();
	out["fading_from_length"] = playback->get_fading_from_length();
	out["fading_time"] = playback->get_fading_time();
	out["fading_pos"] = playback->get_fading_pos();
	Array path;
	const Vector<StringName> travel_path = playback->get_travel_path();
	for (const StringName &state : travel_path) {
		path.push_back(String(state));
	}
	out["travel_path"] = path;
	return out;
}

static bool is_tree_parameter(const PropertyInfo &p_info) {
	if (!String(p_info.name).begins_with("parameters/")) {
		return false;
	}
	// parameters/playback is a read-only runtime handle for state machines, not a
	// user parameter. Keep it out of listings and out of the Object setter path.
	if (String(p_info.name) == "parameters/playback") {
		return false;
	}
	if (p_info.usage & PROPERTY_USAGE_READ_ONLY) {
		return false;
	}
	if (p_info.usage & PROPERTY_USAGE_INTERNAL) {
		return false;
	}
	if (!(p_info.usage & PROPERTY_USAGE_EDITOR)) {
		return false;
	}
	switch (p_info.type) {
		case Variant::BOOL:
		case Variant::INT:
		case Variant::FLOAT:
		case Variant::STRING:
		case Variant::STRING_NAME:
		case Variant::VECTOR2:
		case Variant::VECTOR3:
		case Variant::COLOR:
		case Variant::NODE_PATH:
		case Variant::ARRAY:
		case Variant::DICTIONARY:
		case Variant::OBJECT:
			return true;
		default:
			return false;
	}
}

static bool find_tree_parameter(AnimationTree *p_tree, const String &p_name, String &r_full_name, PropertyInfo &r_info) {
	const String requested = p_name.strip_edges();
	r_full_name = requested.begins_with("parameters/") ? requested : "parameters/" + requested;
	List<PropertyInfo> properties;
	p_tree->get_property_list(&properties);
	for (const PropertyInfo &info : properties) {
		if (info.name == StringName(r_full_name) && is_tree_parameter(info)) {
			r_info = info;
			return true;
		}
	}
	// State-machine advance conditions live under parameters/conditions/<name>;
	// accept the short condition name when it is unambiguous.
	if (!requested.begins_with("parameters/")) {
		String match;
		int matches = 0;
		for (const PropertyInfo &info : properties) {
			if (!is_tree_parameter(info)) {
				continue;
			}
			const String name = String(info.name);
			if (name == requested || name.ends_with("/" + requested)) {
				match = name;
				matches++;
			}
		}
		if (matches == 1) {
			r_full_name = match;
			for (const PropertyInfo &info : properties) {
				if (info.name == StringName(match) && is_tree_parameter(info)) {
					r_info = info;
					return true;
				}
			}
		}
	}
	return false;
}

static Array tree_parameter_names(AnimationTree *p_tree) {
	Array names;
	List<PropertyInfo> properties;
	p_tree->get_property_list(&properties);
	for (const PropertyInfo &info : properties) {
		if (!is_tree_parameter(info)) {
			continue;
		}
		if (names.size() >= kMaxTreeParameters) {
			break;
		}
		names.push_back(String(info.name));
	}
	return names;
}

static bool parse_parameter_range(const PropertyInfo &p_info, double &r_min, double &r_max,
		bool &r_allow_less, bool &r_allow_greater) {
	r_allow_less = false;
	r_allow_greater = false;
	if (p_info.hint != PROPERTY_HINT_RANGE) {
		return false;
	}
	const PackedStringArray parts = p_info.hint_string.split(",");
	if (parts.size() < 2 || !parts[0].is_valid_float() || !parts[1].is_valid_float()) {
		return false;
	}
	r_min = parts[0].to_float();
	r_max = parts[1].to_float();
	for (int i = 2; i < parts.size(); i++) {
		if (parts[i] == "or_less") {
			r_allow_less = true;
		} else if (parts[i] == "or_greater") {
			r_allow_greater = true;
		}
	}
	return Math::is_finite(r_min) && Math::is_finite(r_max) && r_min <= r_max;
}

static bool tree_value_equal(const Variant &p_left, const Variant &p_right) {
	if (p_left.get_type() == Variant::FLOAT && p_right.get_type() == Variant::FLOAT) {
		return Math::is_equal_approx(double(p_left), double(p_right));
	}
	if (p_left.get_type() == Variant::STRING && p_right.get_type() == Variant::STRING_NAME) {
		return String(p_left) == String(p_right);
	}
	if (p_left.get_type() == Variant::STRING_NAME && p_right.get_type() == Variant::STRING) {
		return String(p_left) == String(p_right);
	}
	return p_left.get_type() == p_right.get_type() && p_left == p_right;
}

static bool validate_tree_parameter(const String &p_name, const PropertyInfo &p_info, const Variant &p_value,
		Node *p_scene_root, Variant &r_out, String &r_error) {
	if (p_info.type == Variant::BOOL) {
		if (p_value.get_type() != Variant::BOOL) {
			r_error = "parameter needs a bool";
			return false;
		}
		r_out = bool(p_value);
		return true;
	}
	if (p_info.type == Variant::STRING || p_info.type == Variant::STRING_NAME) {
		if (p_value.get_type() != Variant::STRING && p_value.get_type() != Variant::STRING_NAME) {
			r_error = "parameter needs a string";
			return false;
		}
		const String text = String(p_value);
		if (text.length() > kMaxTreeString) {
			r_error = "parameter string is too long";
			return false;
		}
		r_out = p_info.type == Variant::STRING_NAME ? Variant(StringName(text)) : Variant(text);
		return true;
	}
	if (p_info.type == Variant::VECTOR2) {
		Vector2 value;
		if (!read_vector2_value(p_value, value)) {
			r_error = "parameter needs a Vector2 [x, y]";
			return false;
		}
		r_out = value;
		return true;
	}
	if (p_info.type == Variant::VECTOR3) {
		Vector3 value;
		if (!read_vector3_value(p_value, value)) {
			r_error = "parameter needs a Vector3 [x, y, z]";
			return false;
		}
		r_out = value;
		return true;
	}
	if (p_info.type == Variant::COLOR) {
		Color value;
		if (p_value.get_type() == Variant::STRING) {
			value = Color::html(String(p_value));
		} else if (p_value.get_type() == Variant::ARRAY) {
			const Array array = p_value;
			if (array.size() < 3 || array.size() > 4) {
				r_error = "parameter needs a Color [r, g, b] or [r, g, b, a]";
				return false;
			}
			double rgba[4] = { 1.0, 1.0, 1.0, 1.0 };
			for (int i = 0; i < array.size(); i++) {
				if (!read_number(array[i], rgba[i])) {
					r_error = "Color components must be numbers";
					return false;
				}
			}
			value = Color(rgba[0], rgba[1], rgba[2], rgba[3]);
		} else {
			r_error = "parameter needs a Color as #rrggbbaa or [r, g, b, a]";
			return false;
		}
		r_out = value;
		return true;
	}
	if (p_info.type == Variant::NODE_PATH) {
		if (p_value.get_type() != Variant::STRING && p_value.get_type() != Variant::NODE_PATH) {
			r_error = "parameter needs a NodePath string";
			return false;
		}
		const String text = String(p_value);
		if (text.length() > kMaxTreeString) {
			r_error = "parameter NodePath is too long";
			return false;
		}
		r_out = NodePath(text);
		return true;
	}
	if (p_info.type == Variant::OBJECT) {
		if (p_value.get_type() == Variant::NIL) {
			r_out = Variant();
			return true;
		}
		Object *object = nullptr;
		Ref<Resource> resource;
		if (p_value.get_type() == Variant::DICTIONARY) {
			const Dictionary spec = p_value;
			const String resource_path = spec.has("resource") ? String(spec["resource"]).strip_edges() : String();
			const String node_path = spec.has("node") ? String(spec["node"]).strip_edges() : String();
			if (resource_path.is_empty() && node_path.is_empty()) {
				r_error = "Object parameter needs {\"resource\": \"res://...\"} or {\"node\": \"/root/...\"}";
				return false;
			}
			if (!resource_path.is_empty()) {
				if (!ResourceLoader::exists(resource_path)) {
					r_error = vformat("resource does not exist: %s", resource_path);
					return false;
				}
				resource = ResourceLoader::load(resource_path, "", ResourceLoader::CACHE_MODE_REUSE);
				if (resource.is_null()) {
					r_error = vformat("resource could not be loaded: %s", resource_path);
					return false;
				}
				object = resource.ptr();
			} else {
				object = resolve_scene_node(p_scene_root, node_path);
				if (object == nullptr) {
					r_error = vformat("scene node was not found: %s", node_path);
					return false;
				}
			}
		} else if (p_value.get_type() == Variant::STRING) {
			const String text = String(p_value).strip_edges();
			if (text.begins_with("/root/") || text.begins_with("node://")) {
				const String node_path = text.begins_with("node://") ? text.substr(7) : text;
				object = resolve_scene_node(p_scene_root, node_path);
				if (object == nullptr) {
					r_error = vformat("scene node was not found: %s", node_path);
					return false;
				}
			} else {
				if (!ResourceLoader::exists(text)) {
					r_error = vformat("resource does not exist: %s", text);
					return false;
				}
				resource = ResourceLoader::load(text, "", ResourceLoader::CACHE_MODE_REUSE);
				if (resource.is_null()) {
					r_error = vformat("resource could not be loaded: %s", text);
					return false;
				}
				object = resource.ptr();
			}
		} else {
			r_error = "Object parameter needs a resource path, a node path or a {resource|node} object";
			return false;
		}
		const String expected_class = p_info.hint_string.strip_edges();
		if (!expected_class.is_empty() && expected_class != "Object" && !object->is_class(expected_class)) {
			r_error = vformat("parameter needs an object of class %s, got %s", expected_class, object->get_class());
			return false;
		}
		r_out = resource.is_valid() ? Variant(resource) : Variant(object);
		return true;
	}
	if (p_info.type == Variant::ARRAY) {
		if (p_value.get_type() != Variant::ARRAY || Array(p_value).size() > 1024) {
			r_error = "parameter needs an array (max 1024 items)";
			return false;
		}
		r_out = Array(p_value).duplicate(true);
		return true;
	}
	if (p_info.type == Variant::DICTIONARY) {
		if (p_value.get_type() != Variant::DICTIONARY || Dictionary(p_value).size() > 256) {
			r_error = "parameter needs an object (max 256 keys)";
			return false;
		}
		r_out = Dictionary(p_value).duplicate(true);
		return true;
	}
	double number = 0.0;
	if (!read_number(p_value, number)) {
		r_error = p_info.type == Variant::INT ? "parameter needs an int" : "parameter needs a number";
		return false;
	}
	if (p_info.type == Variant::INT) {
		if (number != Math::floor(number) || number < double(INT32_MIN) || number > double(INT32_MAX)) {
			r_error = "parameter needs an int";
			return false;
		}
	}
	double range_min = 0.0;
	double range_max = 0.0;
	bool allow_less = false;
	bool allow_greater = false;
	if (parse_parameter_range(p_info, range_min, range_max, allow_less, allow_greater) &&
			((!allow_less && number < range_min) || (!allow_greater && number > range_max))) {
		r_error = vformat("parameter is outside its range [%s, %s]", String::num(range_min), String::num(range_max));
		return false;
	}
	r_out = p_info.type == Variant::INT ? Variant(int64_t(number)) : Variant(float(number));
	(void)p_name;
	return true;
}

static Dictionary tree_parameters_snapshot(AnimationTree *p_tree, bool &r_truncated) {
	Dictionary parameters;
	r_truncated = false;
	List<PropertyInfo> properties;
	p_tree->get_property_list(&properties);
	for (const PropertyInfo &info : properties) {
		if (!is_tree_parameter(info)) {
			continue;
		}
		if (parameters.size() >= kMaxTreeParameters) {
			r_truncated = true;
			break;
		}
		parameters[String(info.name)] = json_safe(p_tree->get(info.name));
	}
	return parameters;
}

static Dictionary tree_snapshot(AnimationTree *p_tree, Node *p_root, bool p_include_parameters) {
	Dictionary data;
	data["node"] = node_logical_path(p_root, p_tree);
	data["active"] = p_tree->is_active();
	data["animation_player"] = String(p_tree->get_animation_player());
	data["advance_expression_base_node"] = String(p_tree->get_advance_expression_base_node());
	const Ref<AnimationRootNode> root_node = p_tree->get_root_animation_node();
	data["root_type"] = root_node.is_valid() ? root_node->get_class() : String();
	const Ref<AnimationNodeStateMachine> state_machine = tree_state_machine(p_tree);
	if (state_machine.is_valid()) {
		data["state_machine"] = tree_state_machine_snapshot(state_machine.ptr());
		data["state_machine_type"] = state_machine_type_name(state_machine->get_state_machine_type());
		data["playback"] = tree_playback_snapshot(p_tree);
	}
	data["parameters_included"] = p_include_parameters;
	if (p_include_parameters) {
		bool truncated = false;
		const Dictionary parameters = tree_parameters_snapshot(p_tree, truncated);
		data["parameters"] = parameters;
		data["parameter_count"] = parameters.size();
		data["parameters_truncated"] = truncated;
	}
	return data;
}

static bool read_tree_state(AnimationTree *p_tree, const String &p_state, StringName &r_state, ToolResult &r_failure) {
	const Ref<AnimationNodeStateMachine> state_machine = tree_state_machine(p_tree);
	if (state_machine.is_null()) {
		r_failure = ToolResult::failure("precondition_failed", "AnimationTree root is not an AnimationNodeStateMachine");
		return false;
	}
	const String state = p_state.strip_edges();
	if (state.is_empty()) {
		r_failure = invalid_params("state must be a non-empty string");
		return false;
	}
	if (!state_machine->has_node(StringName(state))) {
		Dictionary data;
		data["state"] = state;
		Array available;
		const LocalVector<StringName> names = state_machine->get_node_list();
		for (const StringName &name : names) {
			available.push_back(String(name));
		}
		data["available"] = available;
		r_failure = ToolResult::failure("not_found", "state was not found in the AnimationNodeStateMachine", data);
		return false;
	}
	r_state = StringName(state);
	return true;
}

static Ref<AnimationNodeStateMachine> duplicate_tree_state_machine(const Ref<AnimationNodeStateMachine> &p_state_machine) {
	if (p_state_machine.is_null()) {
		return Ref<AnimationNodeStateMachine>();
	}
	const Ref<Resource> duplicate = p_state_machine->duplicate(true);
	return Ref<AnimationNodeStateMachine>(Object::cast_to<AnimationNodeStateMachine>(duplicate.ptr()));
}

static bool read_tree_vector2(const Dictionary &p_args, const String &p_key, Vector2 &r_out) {
	if (!p_args.has(p_key)) {
		return false;
	}
	const Variant value = p_args[p_key];
	if (value.get_type() != Variant::ARRAY) {
		return false;
	}
	const Array array = value;
	if (array.size() != 2) {
		return false;
	}
	double x = 0.0;
	double y = 0.0;
	if (!read_number(array[0], x) || !read_number(array[1], y) ||
			!Math::is_finite(x) || !Math::is_finite(y)) {
		return false;
	}
	r_out = Vector2(x, y);
	return true;
}

static bool read_tree_state_arg(const Dictionary &p_args, String &r_state, ToolResult &r_failure) {
	if (!p_args.has("state") || p_args["state"].get_type() != Variant::STRING) {
		r_failure = invalid_params("state must be a non-empty string");
		return false;
	}
	r_state = String(p_args["state"]).strip_edges();
	if (r_state.is_empty()) {
		r_failure = invalid_params("state must be a non-empty string");
		return false;
	}
	if (r_state.length() > kMaxTreeString) {
		r_failure = invalid_params("state name is too long");
		return false;
	}
	return true;
}

static bool parse_tree_switch_mode(const String &p_text, AnimationNodeStateMachineTransition::SwitchMode &r_mode) {
	if (p_text == "immediate") {
		r_mode = AnimationNodeStateMachineTransition::SWITCH_MODE_IMMEDIATE;
		return true;
	}
	if (p_text == "sync") {
		r_mode = AnimationNodeStateMachineTransition::SWITCH_MODE_SYNC;
		return true;
	}
	if (p_text == "at_end") {
		r_mode = AnimationNodeStateMachineTransition::SWITCH_MODE_AT_END;
		return true;
	}
	return false;
}

static bool parse_tree_advance_mode(const String &p_text, AnimationNodeStateMachineTransition::AdvanceMode &r_mode) {
	if (p_text == "disabled") {
		r_mode = AnimationNodeStateMachineTransition::ADVANCE_MODE_DISABLED;
		return true;
	}
	if (p_text == "enabled") {
		r_mode = AnimationNodeStateMachineTransition::ADVANCE_MODE_ENABLED;
		return true;
	}
	if (p_text == "auto") {
		r_mode = AnimationNodeStateMachineTransition::ADVANCE_MODE_AUTO;
		return true;
	}
	return false;
}

static bool apply_tree_transition_fields(const Dictionary &p_args,
		const Ref<AnimationNodeStateMachineTransition> &p_transition, bool &r_any, ToolResult &r_failure) {
	r_any = false;
	if (p_args.has("switch_mode")) {
		String text;
		if (!read_string(p_args, "switch_mode", text)) {
			r_failure = invalid_params("switch_mode must be a string");
			return false;
		}
		AnimationNodeStateMachineTransition::SwitchMode mode;
		if (!parse_tree_switch_mode(text, mode)) {
			Dictionary data;
			data["param"] = "switch_mode";
			data["got"] = text;
			Array allowed;
			allowed.push_back("immediate");
			allowed.push_back("sync");
			allowed.push_back("at_end");
			data["allowed"] = allowed;
			r_failure = invalid_params("switch_mode must be immediate, sync or at_end", data);
			return false;
		}
		p_transition->set_switch_mode(mode);
		r_any = true;
	}
	if (p_args.has("advance_mode")) {
		String text;
		if (!read_string(p_args, "advance_mode", text)) {
			r_failure = invalid_params("advance_mode must be a string");
			return false;
		}
		AnimationNodeStateMachineTransition::AdvanceMode mode;
		if (!parse_tree_advance_mode(text, mode)) {
			Dictionary data;
			data["param"] = "advance_mode";
			data["got"] = text;
			Array allowed;
			allowed.push_back("disabled");
			allowed.push_back("enabled");
			allowed.push_back("auto");
			data["allowed"] = allowed;
			r_failure = invalid_params("advance_mode must be disabled, enabled or auto", data);
			return false;
		}
		p_transition->set_advance_mode(mode);
		r_any = true;
	}
	if (p_args.has("advance_condition")) {
		String text;
		if (!read_string(p_args, "advance_condition", text)) {
			r_failure = invalid_params("advance_condition must be a string");
			return false;
		}
		text = text.strip_edges();
		if (text.length() > kMaxTreeString) {
			r_failure = invalid_params("advance_condition is too long");
			return false;
		}
		p_transition->set_advance_condition(StringName(text));
		r_any = true;
	}
	if (p_args.has("advance_expression")) {
		String text;
		if (!read_string(p_args, "advance_expression", text)) {
			r_failure = invalid_params("advance_expression must be a string");
			return false;
		}
		if (text.length() > kMaxTreeString) {
			r_failure = invalid_params("advance_expression is too long");
			return false;
		}
		p_transition->set_advance_expression(text);
		r_any = true;
	}
	if (p_args.has("xfade_ms")) {
		int value = 0;
		if (!read_int_field(p_args, "xfade_ms", value) || value < 0) {
			r_failure = invalid_params("xfade_ms must be a non-negative int");
			return false;
		}
		p_transition->set_xfade_time(float(value) / 1000.0f);
		r_any = true;
	}
	if (p_args.has("priority")) {
		int value = 0;
		if (!read_int_field(p_args, "priority", value)) {
			r_failure = invalid_params("priority must be an int");
			return false;
		}
		p_transition->set_priority(value);
		r_any = true;
	}
	if (p_args.has("reset")) {
		bool value = false;
		if (!read_bool_field(p_args, "reset", value)) {
			r_failure = invalid_params("reset must be a bool");
			return false;
		}
		p_transition->set_reset(value);
		r_any = true;
	}
	if (p_args.has("break_loop_at_end")) {
		bool value = false;
		if (!read_bool_field(p_args, "break_loop_at_end", value)) {
			r_failure = invalid_params("break_loop_at_end must be a bool");
			return false;
		}
		p_transition->set_break_loop_at_end(value);
		r_any = true;
	}
	return true;
}

static bool read_track_index(const Dictionary &p_op, int p_index, int p_track_count, int &r_track,
		ToolResult &r_failure) {
	if (!read_int_field(p_op, "track", r_track)) {
		r_failure = op_failure("invalid_params", "track must be an integer", p_index, "track", "int",
				Variant::get_type_name(p_op.has("track") ? p_op["track"].get_type() : Variant::NIL));
		return false;
	}
	if (r_track < 0 || r_track >= p_track_count) {
		Dictionary data;
		data["operation_index"] = p_index;
		data["track"] = r_track;
		data["track_count"] = p_track_count;
		r_failure = ToolResult::failure("not_found", "track index is out of range", data);
		return false;
	}
	return true;
}

static bool load_audio_stream(const String &p_path, Ref<AudioStream> &r_stream, String &r_error) {
	const String path = p_path.strip_edges();
	if (path.is_empty()) {
		r_error = "audio keys require a non-empty stream path";
		return false;
	}
	if (!path.begins_with("res://") && !path.begins_with("user://")) {
		r_error = "audio stream must be a res:// or user:// path";
		return false;
	}
	if (!ResourceLoader::exists(path)) {
		r_error = "audio stream was not found: " + path;
		return false;
	}
	const Ref<Resource> resource = ResourceLoader::load(path, "", ResourceLoader::CACHE_MODE_REUSE);
	if (resource.is_null()) {
		r_error = "audio stream could not be loaded: " + path;
		return false;
	}
	AudioStream *stream = Object::cast_to<AudioStream>(resource.ptr());
	if (stream == nullptr) {
		r_error = "resource is not an AudioStream: " + path;
		return false;
	}
	r_stream = Ref<AudioStream>(stream);
	return true;
}

static Variant audio_key_json(const Variant &p_value) {
	if (p_value.get_type() != Variant::DICTIONARY) {
		return json_safe(p_value);
	}
	const Dictionary source = p_value;
	Dictionary out;
	out["start_offset"] = source.has("start_offset") ? source["start_offset"] : Variant(0.0);
	out["end_offset"] = source.has("end_offset") ? source["end_offset"] : Variant(0.0);
	const Ref<Resource> resource = source.has("stream") ? source["stream"] : Variant();
	const AudioStream *stream = Object::cast_to<AudioStream>(resource.ptr());
	if (stream == nullptr) {
		out["stream"] = Variant();
		out["stream_type"] = Variant();
	} else {
		out["stream"] = stream->get_path().is_empty() ? String() : String(stream->get_path());
		out["stream_type"] = stream->get_class();
	}
	return out;
}

static bool make_key_value(Animation *p_animation, int p_track, const Dictionary &p_key, Variant &r_value,
		String &r_error) {
	const Animation::TrackType type = p_animation->track_get_type(p_track);
	switch (type) {
		case Animation::TYPE_VALUE: {
			if (!p_key.has("value")) {
				r_error = "value track keys require a value field";
				return false;
			}
			r_value = p_key["value"];
			return true;
		}
		case Animation::TYPE_POSITION_3D: {
			if (p_key.has("value") && p_key["value"].get_type() == Variant::VECTOR3) {
				r_value = p_key["value"];
				return true;
			}
			double values[3];
			if (!p_key.has("value") || !array_numbers(p_key["value"], 3, values)) {
				r_error = "position keys require value as [x, y, z]";
				return false;
			}
			r_value = Vector3((float)values[0], (float)values[1], (float)values[2]);
			return true;
		}
		case Animation::TYPE_ROTATION_3D: {
			if (p_key.has("value") && p_key["value"].get_type() == Variant::QUATERNION) {
				r_value = p_key["value"];
				return true;
			}
			double values[4];
			if (!p_key.has("value") || !array_numbers(p_key["value"], 4, values)) {
				r_error = "rotation keys require value as [x, y, z, w]";
				return false;
			}
			r_value = Quaternion((float)values[0], (float)values[1], (float)values[2], (float)values[3]);
			return true;
		}
		case Animation::TYPE_SCALE_3D: {
			if (p_key.has("value") && p_key["value"].get_type() == Variant::VECTOR3) {
				r_value = p_key["value"];
				return true;
			}
			double values[3];
			if (!p_key.has("value") || !array_numbers(p_key["value"], 3, values)) {
				r_error = "scale keys require value as [x, y, z]";
				return false;
			}
			r_value = Vector3((float)values[0], (float)values[1], (float)values[2]);
			return true;
		}
		case Animation::TYPE_BLEND_SHAPE: {
			double value = 0.0;
			if (!p_key.has("value") || !read_number(p_key["value"], value)) {
				r_error = "blend_shape keys require a numeric value";
				return false;
			}
			r_value = value;
			return true;
		}
		case Animation::TYPE_METHOD: {
			String method;
			if (!read_string(p_key, "method", method) || method.strip_edges().is_empty()) {
				r_error = "method keys require a non-empty method string";
				return false;
			}
			Array args;
			if (p_key.has("args")) {
				if (p_key["args"].get_type() != Variant::ARRAY) {
					r_error = "method keys require args to be an array";
					return false;
				}
				args = p_key["args"];
			}
			Dictionary value;
			value["method"] = StringName(method);
			value["args"] = args;
			r_value = value;
			return true;
		}
		case Animation::TYPE_BEZIER: {
			if (p_key.has("value") && p_key["value"].get_type() == Variant::ARRAY &&
					Array(p_key["value"]).size() == 5) {
				r_value = p_key["value"];
				return true;
			}
			double value = 0.0;
			double in_handle[2];
			double out_handle[2];
			if (!p_key.has("value") || !read_number(p_key["value"], value) ||
					!p_key.has("in_handle") || !array_numbers(p_key["in_handle"], 2, in_handle) ||
					!p_key.has("out_handle") || !array_numbers(p_key["out_handle"], 2, out_handle)) {
				r_error = "bezier keys require value plus in_handle/out_handle as [x, y] pairs";
				return false;
			}
			Array value_array;
			value_array.push_back(value);
			value_array.push_back(in_handle[0]);
			value_array.push_back(in_handle[1]);
			value_array.push_back(out_handle[0]);
			value_array.push_back(out_handle[1]);
			r_value = value_array;
			return true;
		}
		case Animation::TYPE_ANIMATION: {
			String animation;
			if (!read_string(p_key, "animation", animation) || animation.strip_edges().is_empty()) {
				r_error = "animation track keys require a non-empty animation string";
				return false;
			}
			r_value = StringName(animation);
			return true;
		}
		case Animation::TYPE_AUDIO: {
			Dictionary source = p_key;
			if (p_key.has("value") && p_key["value"].get_type() == Variant::DICTIONARY) {
				source = p_key["value"];
			}
			String stream_path;
			if (!read_string(source, "stream", stream_path)) {
				r_error = "audio keys require a stream path string";
				return false;
			}
			Ref<AudioStream> stream;
			if (!load_audio_stream(stream_path, stream, r_error)) {
				return false;
			}
			double start_offset = 0.0;
			double end_offset = 0.0;
			if (source.has("start_offset") &&
					(!read_number(source["start_offset"], start_offset) || start_offset < 0.0)) {
				r_error = "audio start_offset must be a non-negative number";
				return false;
			}
			if (source.has("end_offset") &&
					(!read_number(source["end_offset"], end_offset) || end_offset < 0.0)) {
				r_error = "audio end_offset must be a non-negative number";
				return false;
			}
			if (end_offset > 0.0 && end_offset < start_offset) {
				r_error = "audio end_offset must be zero or greater than start_offset";
				return false;
			}
			Dictionary value;
			value["stream"] = stream;
			value["start_offset"] = (real_t)start_offset;
			value["end_offset"] = (real_t)end_offset;
			r_value = value;
			return true;
		}
	}
	r_error = "unsupported track type";
	return false;
}

static bool insert_keys(Animation *p_animation, int p_track, const Array &p_keys, int p_index,
		MutationStats &r_stats, ToolResult &r_failure) {
	if (p_keys.size() > kMaxKeysPerOperation) {
		return false;
	}
	for (int i = 0; i < p_keys.size(); i++) {
		if (p_keys[i].get_type() != Variant::DICTIONARY) {
			r_failure = op_failure("invalid_params", "each key must be an object", p_index, "keys",
					"object", Variant::get_type_name(p_keys[i].get_type()));
			return false;
		}
		const Dictionary key = p_keys[i];
		double time = 0.0;
		if (!read_number_field(key, "time", time) || time < 0.0 || time > p_animation->get_length() + 0.0001) {
			Dictionary data;
			data["operation_index"] = p_index;
			data["key_index"] = i;
			data["param"] = "time";
			data["length"] = p_animation->get_length();
			r_failure = ToolResult::failure("invalid_params", "key time must be between 0 and the animation length", data);
			return false;
		}
		double transition = 1.0;
		if (key.has("transition") && (!read_number(key["transition"], transition) || transition < 0.0)) {
			r_failure = op_failure("invalid_params", "key transition must be a non-negative number", p_index,
					"transition", "number", Variant::get_type_name(key["transition"].get_type()));
			return false;
		}
		Variant value;
		String error;
		if (!make_key_value(p_animation, p_track, key, value, error)) {
			Dictionary data;
			data["operation_index"] = p_index;
			data["key_index"] = i;
			data["track"] = p_track;
			data["track_type"] = track_type_name(p_animation->track_get_type(p_track));
			data["reason"] = error;
			r_failure = ToolResult::failure("invalid_params", error, data);
			return false;
		}
		const int inserted = p_animation->track_insert_key(p_track, time, value, (real_t)transition);
		if (inserted < 0) {
			Dictionary data;
			data["operation_index"] = p_index;
			data["key_index"] = i;
			data["track"] = p_track;
			data["track_type"] = track_type_name(p_animation->track_get_type(p_track));
			r_failure = ToolResult::failure("invalid_params", "track_insert_key rejected the key", data);
			return false;
		}
		r_stats.keys_inserted++;
	}
	return true;
}

static bool apply_operations(Animation *p_animation, const Array &p_operations, bool p_creating,
		MutationStats &r_stats, ToolResult &r_failure) {
	if (p_operations.size() > kMaxMutationOperations) {
		Dictionary data;
		data["count"] = p_operations.size();
		data["max"] = kMaxMutationOperations;
		r_failure = ToolResult::failure("invalid_params", "too many animation operations", data);
		return false;
	}

	bool saw_create = false;
	for (int i = 0; i < p_operations.size(); i++) {
		if (p_operations[i].get_type() != Variant::DICTIONARY) {
			r_failure = op_failure("invalid_params", "operation must be an object", i, "operations", "object",
					Variant::get_type_name(p_operations[i].get_type()));
			return false;
		}
		const Dictionary op = p_operations[i];
		String op_name;
		if (!read_string(op, "op", op_name)) {
			r_failure = op_failure("invalid_params", "operation requires an op string", i, "op", "string",
					Variant::get_type_name(op.has("op") ? op["op"].get_type() : Variant::NIL));
			return false;
		}

		if (op_name == "create") {
			if (!p_creating) {
				r_failure = op_failure("conflict", "create requires an animation that does not exist", i, "op",
						"existing animation", "create");
				return false;
			}
			if (saw_create || i != 0) {
				r_failure = op_failure("invalid_params", "create must be the first operation", i, "op", "create", op_name);
				return false;
			}
			saw_create = true;
			if (op.has("length")) {
				double length = 0.0;
				if (!read_number(op["length"], length) || length <= 0.0) {
					r_failure = op_failure("invalid_params", "create length must be a positive number", i, "length",
							"number > 0", Variant::get_type_name(op["length"].get_type()));
					return false;
				}
				p_animation->set_length(length);
			}
			if (op.has("loop_mode")) {
				String loop;
				Animation::LoopMode mode;
				if (!read_string(op, "loop_mode", loop) || !parse_loop_mode(loop, mode)) {
					r_failure = op_failure("invalid_params", "loop_mode must be none, linear or pingpong", i,
							"loop_mode", "none|linear|pingpong", op.has("loop_mode") ? op["loop_mode"] : Variant());
					return false;
				}
				p_animation->set_loop_mode(mode);
			}
			if (op.has("step")) {
				double step = 0.0;
				if (!read_number(op["step"], step) || step < 0.0) {
					r_failure = op_failure("invalid_params", "step must be a non-negative number", i, "step",
							"number >= 0", Variant::get_type_name(op["step"].get_type()));
					return false;
				}
				p_animation->set_step((float)step);
			}
			continue;
		}
		if (op_name == "delete") {
			r_failure = op_failure("invalid_params", "delete must be the only operation", i, "op", "delete", op_name);
			return false;
		}
		if (p_creating && !saw_create) {
			r_failure = op_failure("invalid_params", "creating an animation requires a create operation first", i,
					"op", "create", op_name);
			return false;
		}

		if (op_name == "set") {
			bool changed = false;
			if (op.has("length")) {
				double length = 0.0;
				if (!read_number(op["length"], length) || length <= 0.0) {
					r_failure = op_failure("invalid_params", "length must be a positive number", i, "length",
							"number > 0", Variant::get_type_name(op["length"].get_type()));
					return false;
				}
				p_animation->set_length(length);
				changed = true;
			}
			if (op.has("loop_mode")) {
				String loop;
				Animation::LoopMode mode;
				if (!read_string(op, "loop_mode", loop) || !parse_loop_mode(loop, mode)) {
					r_failure = op_failure("invalid_params", "loop_mode must be none, linear or pingpong", i,
							"loop_mode", "none|linear|pingpong", op.has("loop_mode") ? op["loop_mode"] : Variant());
					return false;
				}
				p_animation->set_loop_mode(mode);
				changed = true;
			}
			if (op.has("step")) {
				double step = 0.0;
				if (!read_number(op["step"], step) || step < 0.0) {
					r_failure = op_failure("invalid_params", "step must be a non-negative number", i, "step",
							"number >= 0", Variant::get_type_name(op["step"].get_type()));
					return false;
				}
				p_animation->set_step((float)step);
				changed = true;
			}
			if (!changed) {
				r_failure = op_failure("invalid_params", "set requires length, loop_mode or step", i, "op", "set", op_name);
				return false;
			}
			continue;
		}

		if (op_name == "track.add") {
			String type_name;
			Animation::TrackType type;
			if (!read_string(op, "type", type_name) || !parse_track_type(type_name, type)) {
				r_failure = op_failure("invalid_params", "track.add requires a known track type", i, "type",
						"value|position|rotation|scale|blend_shape|method|bezier|audio|animation", op.has("type") ? op["type"] : Variant());
				return false;
			}
			String path;
			if (op.has("path")) {
				if (!read_string(op, "path", path)) {
					r_failure = op_failure("invalid_params", "track.add path must be a string", i, "path", "NodePath", op["path"]);
					return false;
				}
				path = path.strip_edges();
			}
			if (path.is_empty() && type != Animation::TYPE_AUDIO) {
				r_failure = op_failure("invalid_params", "track.add requires a non-empty path", i, "path", "NodePath", op.has("path") ? op["path"] : Variant());
				return false;
			}
			int at = -1;
			if (op.has("at") && !read_int_field(op, "at", at)) {
				r_failure = op_failure("invalid_params", "track.add at must be an integer", i, "at", "int", op["at"]);
				return false;
			}
			if (at < -1 || at > p_animation->get_track_count()) {
				r_failure = op_failure("invalid_params", "track.add at is out of range", i, "at", "int in track range", at);
				return false;
			}
			const int track = p_animation->add_track(type, at);
			if (track < 0) {
				r_failure = op_failure("invalid_params", "add_track failed", i, "op", "track.add", op_name);
				return false;
			}
			if (!path.is_empty()) {
				p_animation->track_set_path(track, NodePath(path));
			}
			if (op.has("interpolation")) {
				String interpolation;
				Animation::InterpolationType type_value;
				if (!read_string(op, "interpolation", interpolation) ||
						!parse_interpolation(interpolation, type_value)) {
					r_failure = op_failure("invalid_params", "track.add interpolation is invalid", i, "interpolation",
							"nearest|linear|cubic|linear_angle|cubic_angle|makima|makima_angle", op["interpolation"]);
					return false;
				}
				p_animation->track_set_interpolation_type(track, type_value);
			}
			if (op.has("loop_wrap")) {
				bool loop_wrap = true;
				if (!read_bool_field(op, "loop_wrap", loop_wrap)) {
					r_failure = op_failure("invalid_params", "track.add loop_wrap must be a bool", i, "loop_wrap", "bool", op["loop_wrap"]);
					return false;
				}
				p_animation->track_set_interpolation_loop_wrap(track, loop_wrap);
			}
			if (op.has("enabled")) {
				bool enabled = true;
				if (!read_bool_field(op, "enabled", enabled)) {
					r_failure = op_failure("invalid_params", "track.add enabled must be a bool", i, "enabled", "bool", op["enabled"]);
					return false;
				}
				p_animation->track_set_enabled(track, enabled);
			}
			if (op.has("use_blend")) {
				if (type != Animation::TYPE_AUDIO) {
					r_failure = op_failure("invalid_params", "use_blend is only valid for audio tracks", i, "use_blend", "audio track", op["use_blend"]);
					return false;
				}
				bool use_blend = false;
				if (!read_bool_field(op, "use_blend", use_blend)) {
					r_failure = op_failure("invalid_params", "track.add use_blend must be a bool", i, "use_blend", "bool", op["use_blend"]);
					return false;
				}
				p_animation->audio_track_set_use_blend(track, use_blend);
			}
			if (op.has("keys")) {
				if (op["keys"].get_type() != Variant::ARRAY) {
					r_failure = op_failure("invalid_params", "track.add keys must be an array", i, "keys", "array", op["keys"]);
					return false;
				}
				if (!insert_keys(p_animation, track, op["keys"], i, r_stats, r_failure)) {
					return false;
				}
			}
			r_stats.tracks_added++;
			continue;
		}

		if (op_name == "track.update") {
			int track = 0;
			if (!read_track_index(op, i, p_animation->get_track_count(), track, r_failure)) {
				return false;
			}
			bool changed = false;
			if (op.has("path")) {
				String path;
				if (!read_string(op, "path", path)) {
					r_failure = op_failure("invalid_params", "track.update path must be a string", i, "path", "NodePath", op["path"]);
					return false;
				}
				path = path.strip_edges();
				if (path.is_empty() && p_animation->track_get_type(track) != Animation::TYPE_AUDIO) {
					r_failure = op_failure("invalid_params", "track.update path must be non-empty", i, "path", "NodePath", op["path"]);
					return false;
				}
				p_animation->track_set_path(track, NodePath(path));
				changed = true;
			}
			if (op.has("interpolation")) {
				String interpolation;
				Animation::InterpolationType type_value;
				if (!read_string(op, "interpolation", interpolation) ||
						!parse_interpolation(interpolation, type_value)) {
					r_failure = op_failure("invalid_params", "track.update interpolation is invalid", i, "interpolation",
							"nearest|linear|cubic|linear_angle|cubic_angle|makima|makima_angle", op["interpolation"]);
					return false;
				}
				p_animation->track_set_interpolation_type(track, type_value);
				changed = true;
			}
			if (op.has("loop_wrap")) {
				bool loop_wrap = true;
				if (!read_bool_field(op, "loop_wrap", loop_wrap)) {
					r_failure = op_failure("invalid_params", "track.update loop_wrap must be a bool", i, "loop_wrap", "bool", op["loop_wrap"]);
					return false;
				}
				p_animation->track_set_interpolation_loop_wrap(track, loop_wrap);
				changed = true;
			}
			if (op.has("enabled")) {
				bool enabled = true;
				if (!read_bool_field(op, "enabled", enabled)) {
					r_failure = op_failure("invalid_params", "track.update enabled must be a bool", i, "enabled", "bool", op["enabled"]);
					return false;
				}
				p_animation->track_set_enabled(track, enabled);
				changed = true;
			}
			if (op.has("use_blend")) {
				if (p_animation->track_get_type(track) != Animation::TYPE_AUDIO) {
					r_failure = op_failure("invalid_params", "use_blend is only valid for audio tracks", i, "use_blend", "audio track", op["use_blend"]);
					return false;
				}
				bool use_blend = false;
				if (!read_bool_field(op, "use_blend", use_blend)) {
					r_failure = op_failure("invalid_params", "track.update use_blend must be a bool", i, "use_blend", "bool", op["use_blend"]);
					return false;
				}
				p_animation->audio_track_set_use_blend(track, use_blend);
				changed = true;
			}
			if (op.has("imported")) {
				bool imported = false;
				if (!read_bool_field(op, "imported", imported)) {
					r_failure = op_failure("invalid_params", "track.update imported must be a bool", i, "imported", "bool", op["imported"]);
					return false;
				}
				p_animation->track_set_imported(track, imported);
				changed = true;
			}
			if (!changed) {
				r_failure = op_failure("invalid_params", "track.update requires at least one field", i, "op", "track.update", op_name);
				return false;
			}
			continue;
		}

		if (op_name == "track.remove") {
			int track = 0;
			if (!read_track_index(op, i, p_animation->get_track_count(), track, r_failure)) {
				return false;
			}
			p_animation->remove_track(track);
			r_stats.tracks_removed++;
			continue;
		}

		if (op_name == "key.insert") {
			int track = 0;
			if (!read_track_index(op, i, p_animation->get_track_count(), track, r_failure)) {
				return false;
			}
			if (!op.has("keys") || op["keys"].get_type() != Variant::ARRAY) {
				r_failure = op_failure("invalid_params", "key.insert requires a keys array", i, "keys", "array", op.has("keys") ? op["keys"] : Variant());
				return false;
			}
			if (!insert_keys(p_animation, track, op["keys"], i, r_stats, r_failure)) {
				return false;
			}
			continue;
		}

		if (op_name == "key.update") {
			int track = 0;
			if (!read_track_index(op, i, p_animation->get_track_count(), track, r_failure)) {
				return false;
			}
			int key_index = 0;
			if (!read_int_field(op, "key", key_index) || key_index < 0 ||
					key_index >= p_animation->track_get_key_count(track)) {
				r_failure = op_failure("invalid_params", "key.update requires a valid key index", i, "key", "int in key range", op.has("key") ? op["key"] : Variant());
				return false;
			}
			bool changed = false;
			if (op.has("value")) {
				Variant value;
				String error;
				if (!make_key_value(p_animation, track, op, value, error)) {
					Dictionary data;
					data["operation_index"] = i;
					data["track"] = track;
					data["key"] = key_index;
					data["reason"] = error;
					r_failure = ToolResult::failure("invalid_params", error, data);
					return false;
				}
				p_animation->track_set_key_value(track, key_index, value);
				changed = true;
			}
			if (op.has("transition")) {
				double transition = 0.0;
				if (!read_number(op["transition"], transition) || transition < 0.0) {
					r_failure = op_failure("invalid_params", "key.update transition must be a non-negative number", i, "transition", "number >= 0", op["transition"]);
					return false;
				}
				p_animation->track_set_key_transition(track, key_index, (real_t)transition);
				changed = true;
			}
			if (op.has("time")) {
				double time = 0.0;
				if (!read_number(op["time"], time) || time < 0.0 || time > p_animation->get_length() + 0.0001) {
					r_failure = op_failure("invalid_params", "key.update time must be between 0 and the animation length", i, "time", "time in clip", op["time"]);
					return false;
				}
				p_animation->track_set_key_time(track, key_index, time);
				changed = true;
			}
			if (!changed) {
				r_failure = op_failure("invalid_params", "key.update requires value, transition or time", i, "op", "key.update", op_name);
				return false;
			}
			r_stats.keys_updated++;
			continue;
		}

		if (op_name == "key.remove") {
			int track = 0;
			if (!read_track_index(op, i, p_animation->get_track_count(), track, r_failure)) {
				return false;
			}
			int key_index = -1;
			if (op.has("key")) {
				if (!read_int_field(op, "key", key_index) || key_index < 0 ||
						key_index >= p_animation->track_get_key_count(track)) {
					r_failure = op_failure("invalid_params", "key.remove key index is out of range", i, "key", "int in key range", op["key"]);
					return false;
				}
			} else if (op.has("time")) {
				double time = 0.0;
				if (!read_number(op["time"], time)) {
					r_failure = op_failure("invalid_params", "key.remove time must be a number", i, "time", "number", op["time"]);
					return false;
				}
				key_index = p_animation->track_find_key(track, time, Animation::FIND_MODE_EXACT);
				if (key_index < 0) {
					Dictionary data;
					data["operation_index"] = i;
					data["track"] = track;
					data["time"] = time;
					r_failure = ToolResult::failure("not_found", "no key exists at that exact time", data);
					return false;
				}
			} else {
				r_failure = op_failure("invalid_params", "key.remove requires key or time", i, "op", "key.remove", op_name);
				return false;
			}
			p_animation->track_remove_key(track, key_index);
			r_stats.keys_removed++;
			continue;
		}

		Dictionary data;
		data["operation_index"] = i;
		data["op"] = op_name;
		data["allowed"] = "create,set,track.add,track.update,track.remove,key.insert,key.update,key.remove,delete";
		r_failure = ToolResult::failure("invalid_params", "unknown animation operation", data);
		return false;
	}
	return true;
}

static Dictionary track_summary(Animation *p_animation, int p_track, bool p_include_keys, int &r_key_budget,
		bool &r_truncated) {
	Dictionary track;
	track["index"] = p_track;
	track["type"] = track_type_name(p_animation->track_get_type(p_track));
	track["path"] = String(p_animation->track_get_path(p_track));
	track["interpolation"] = interpolation_name(p_animation->track_get_interpolation_type(p_track));
	track["loop_wrap"] = p_animation->track_get_interpolation_loop_wrap(p_track);
	track["enabled"] = p_animation->track_is_enabled(p_track);
	track["imported"] = p_animation->track_is_imported(p_track);
	if (p_animation->track_get_type(p_track) == Animation::TYPE_AUDIO) {
		track["use_blend"] = p_animation->audio_track_is_use_blend(p_track);
	}
	const int count = p_animation->track_get_key_count(p_track);
	track["key_count"] = count;
	if (!p_include_keys) {
		return track;
	}
	Array keys;
	const int limit = MIN(count, kMaxKeysPerTrack);
	for (int i = 0; i < limit; i++) {
		if (r_key_budget <= 0) {
			r_truncated = true;
			break;
		}
		Dictionary key;
		key["index"] = i;
		key["time"] = p_animation->track_get_key_time(p_track, i);
		key["transition"] = p_animation->track_get_key_transition(p_track, i);
		const Variant value = p_animation->track_get_key_value(p_track, i);
		key["value"] = p_animation->track_get_type(p_track) == Animation::TYPE_AUDIO ? audio_key_json(value) : json_safe(value);
		keys.push_back(key);
		r_key_budget--;
	}
	if (count > limit) {
		r_truncated = true;
	}
	track["keys"] = keys;
	return track;
}

static Dictionary mutation_summary(const Ref<Animation> &p_animation, const MutationStats &p_stats) {
	Dictionary data;
	data["length"] = p_animation.is_valid() ? p_animation->get_length() : 0.0;
	data["loop_mode"] = p_animation.is_valid() ? loop_mode_name(p_animation->get_loop_mode()) : "unknown";
	data["step"] = p_animation.is_valid() ? p_animation->get_step() : 0.0;
	data["track_count"] = p_animation.is_valid() ? p_animation->get_track_count() : 0;
	data["tracks_added"] = p_stats.tracks_added;
	data["tracks_removed"] = p_stats.tracks_removed;
	data["keys_inserted"] = p_stats.keys_inserted;
	data["keys_updated"] = p_stats.keys_updated;
	data["keys_removed"] = p_stats.keys_removed;
	return data;
}
#endif // TOOLS_ENABLED

} // namespace

ToolResult tool_animation_query(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	PlayerRef player_ref;
	ToolResult failure;
	if (!parse_player(p_ctx, player_ref, failure)) {
		return failure;
	}
	AnimationPlayer *player = player_ref.player;
	Array warnings;
	Dictionary data;
	data["node"] = node_logical_path(player_ref.scene_root, player_ref.node);
	data["scene_version"] = int64_t(p_ctx.host->get_scene_version(player_ref.scene_root));
	bool animations_truncated = false;
	Array clips = clip_summaries(player, animations_truncated);
	data["animations"] = clips;
	data["animations_truncated"] = animations_truncated;
	if (animations_truncated) {
		warnings.push_back("animation list was truncated at 256 clips");
	}
	data["current"] = String(player->get_current_animation());
	data["playing"] = player->is_playing();
	data["position"] = player_position(player);
	data["speed_scale"] = player->get_speed_scale();
	data["default_blend_time"] = player->get_default_blend_time();
	Array queue;
	const TypedArray<StringName> names = player->get_queue();
	for (int i = 0; i < names.size(); i++) {
		queue.push_back(String(names[i]));
	}
	data["queue"] = queue;

	if (p_ctx.args.has("animation")) {
		if (p_ctx.args["animation"].get_type() != Variant::STRING) {
			return invalid_params("animation must be a string");
		}
		const String full = String(p_ctx.args["animation"]);
		ClipRef clip;
		String error;
		if (!find_clip(player, full, clip, error)) {
			Dictionary error_data;
			error_data["animation"] = full;
			error_data["available"] = clip_names(player);
			error_data["reason"] = error;
			return ToolResult::failure("not_found", "animation was not found in the AnimationPlayer", error_data);
		}
		bool include_keys = true;
		if (p_ctx.args.has("include_keys")) {
			if (p_ctx.args["include_keys"].get_type() != Variant::BOOL) {
				return invalid_params("include_keys must be a bool");
			}
			include_keys = bool(p_ctx.args["include_keys"]);
		}
		int key_budget = kMaxTotalKeys;
		bool truncated = false;
		Array tracks;
		const int track_limit = MIN(clip.animation->get_track_count(), kMaxTracks);
		for (int i = 0; i < track_limit; i++) {
			tracks.push_back(track_summary(clip.animation.ptr(), i, include_keys, key_budget, truncated));
		}
		if (clip.animation->get_track_count() > track_limit) {
			truncated = true;
		}
		Dictionary detail;
		detail["name"] = full;
		detail["library"] = clip.library_name;
		detail["animation"] = clip.animation_name;
		detail["length"] = clip.animation->get_length();
		detail["loop_mode"] = loop_mode_name(clip.animation->get_loop_mode());
		detail["step"] = clip.animation->get_step();
		detail["track_count"] = clip.animation->get_track_count();
		detail["tracks"] = tracks;
		detail["truncated"] = truncated;
		data["animation"] = detail;
		if (truncated) {
			warnings.push_back("animation detail was truncated by query limits");
		}
	}
	return ToolResult::success(data, warnings);
#else
	return ToolResult::failure("unsupported", "animation.query is only available in an editor build");
#endif
}

ToolResult tool_animation_playback(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	PlayerRef player_ref;
	ToolResult failure;
	if (!parse_player(p_ctx, player_ref, failure)) {
		return failure;
	}
	AnimationPlayer *player = player_ref.player;

	String action = "play";
	if (p_ctx.args.has("action")) {
		if (!read_string(p_ctx.args, "action", action)) {
			return invalid_params("action must be a string");
		}
	}
	if (action != "play" && action != "seek" && action != "stop" && action != "queue") {
		Dictionary data;
		data["action"] = action;
		Array allowed;
		allowed.push_back("play");
		allowed.push_back("seek");
		allowed.push_back("stop");
		allowed.push_back("queue");
		data["allowed"] = allowed;
		return invalid_params("action must be play, seek, stop or queue", data);
	}

	bool keep_state = false;
	if (p_ctx.args.has("keep_state") && !read_bool_field(p_ctx.args, "keep_state", keep_state)) {
		return invalid_params("keep_state must be a bool");
	}
	bool clear_queue = false;
	if (p_ctx.args.has("clear") && !read_bool_field(p_ctx.args, "clear", clear_queue)) {
		return invalid_params("clear must be a bool");
	}

	double position = 0.0;
	const bool has_position = p_ctx.args.has("position_ms");
	if (has_position) {
		if (p_ctx.args["position_ms"].get_type() != Variant::INT) {
			return invalid_params("position_ms must be an integer");
		}
		const int64_t position_ms = int64_t(p_ctx.args["position_ms"]);
		if (position_ms < 0) {
			return invalid_params("position_ms must be non-negative");
		}
		position = double(position_ms) / 1000.0;
	}

	String requested_animation;
	bool has_animation = false;
	if (p_ctx.args.has("animation")) {
		if (!read_string(p_ctx.args, "animation", requested_animation)) {
			return invalid_params("animation must be a string");
		}
		has_animation = !requested_animation.strip_edges().is_empty();
	}

	if (action == "stop") {
		const double position_before = player_position(player);
		const String current_before = String(player->get_current_animation());
		if (p_ctx.dry_run) {
			Dictionary data = playback_snapshot(player, player_ref.scene_root);
			data["action"] = action;
			data["keep_state"] = keep_state;
			data["position_before"] = position_before;
			data["current_before"] = current_before;
			data["would_stop"] = true;
			return ToolResult::success(data);
		}
		player->stop(keep_state);
		Dictionary data = playback_snapshot(player, player_ref.scene_root);
		data["action"] = action;
		data["stopped"] = true;
		data["keep_state"] = keep_state;
		data["position_before"] = position_before;
		data["current_before"] = current_before;
		return ToolResult::success(data);
	}

	if (action == "queue" && clear_queue) {
		if (p_ctx.dry_run) {
			Dictionary data = playback_snapshot(player, player_ref.scene_root);
			data["action"] = action;
			data["would_clear"] = true;
			return ToolResult::success(data);
		}
		player->clear_queue();
		Dictionary data = playback_snapshot(player, player_ref.scene_root);
		data["action"] = action;
		data["cleared"] = true;
		return ToolResult::success(data);
	}

	String animation_name = requested_animation;
	if (!has_animation) {
		if (action == "seek") {
			animation_name = String(player->get_current_animation());
			if (animation_name.is_empty()) {
				Dictionary data;
				data["param"] = "animation";
				data["fix"] = "pass animation when no clip is currently playing";
				return ToolResult::failure("precondition_failed", "there is no current animation to seek", data);
			}
		} else {
			return invalid_params("animation is required for this action");
		}
	}

	ClipRef clip;
	String find_error;
	if (!find_clip(player, animation_name, clip, find_error)) {
		Dictionary data;
		data["animation"] = animation_name;
		data["available"] = clip_names(player);
		data["reason"] = find_error;
		return ToolResult::failure("not_found", "animation was not found in the AnimationPlayer", data);
	}
	const double length = clip.animation.is_valid() ? clip.animation->get_length() : 0.0;
	if ((action == "seek" || (action == "play" && has_position)) && has_position) {
		if (position < 0.0 || (length > 0.0 && position > length)) {
			Dictionary data;
			data["param"] = "position";
			data["min"] = 0.0;
			data["max"] = length;
			data["got"] = position;
			data["length"] = length;
			return invalid_params("position must be within the animation length", data);
		}
	}
	if (action == "seek" && !has_position) {
		return invalid_params("position is required for seek");
	}

	if (p_ctx.dry_run) {
		Dictionary data = playback_snapshot(player, player_ref.scene_root);
		data["action"] = action;
		data["animation"] = animation_name;
		data["length"] = length;
		if (action == "play" || action == "seek") {
			data["would_play"] = action == "play";
			data["would_seek"] = action == "seek" || has_position;
			if (has_position) {
				data["position"] = position;
				data["position_ms"] = int64_t(position * 1000.0 + 0.5);
			}
		} else if (action == "queue") {
			data["would_queue"] = true;
		}
		return ToolResult::success(data);
	}

	if (action == "play" || action == "seek") {
		player->play(StringName(animation_name));
		if (has_position) {
			player->seek(position, true);
		}
		Dictionary data = playback_snapshot(player, player_ref.scene_root);
		data["action"] = action;
		data["animation"] = animation_name;
		data["length"] = length;
		data["played"] = action == "play";
		data["seeked"] = action == "seek" || has_position;
		data["undo_recorded"] = false;
		return ToolResult::success(data);
	}

	player->queue(StringName(animation_name));
	Dictionary data = playback_snapshot(player, player_ref.scene_root);
	data["action"] = action;
	data["animation"] = animation_name;
	data["length"] = length;
	data["queued"] = 1;
	data["undo_recorded"] = false;
	return ToolResult::success(data);
#else
	return ToolResult::failure("unsupported", "animation.playback is only available in an editor build");
#endif
}

ToolResult tool_animation_mutate(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	PlayerRef player_ref;
	ToolResult failure;
	if (!parse_player(p_ctx, player_ref, failure)) {
		return failure;
	}
	EditorInterface *editor = EditorInterface::get_singleton();
	EditorUndoRedoManager *undo_redo = editor != nullptr ? editor->get_editor_undo_redo() : nullptr;
	if (undo_redo == nullptr) {
		return ToolResult::failure("precondition_failed", "the editor undo manager is not available");
	}
	if (!p_ctx.args.has("animation") || p_ctx.args["animation"].get_type() != Variant::STRING) {
		return invalid_params("animation must be a non-empty string");
	}
	const String full = String(p_ctx.args["animation"]);
	if (full.strip_edges().is_empty()) {
		return invalid_params("animation must be a non-empty string");
	}
	if (!p_ctx.args.has("operations") || p_ctx.args["operations"].get_type() != Variant::ARRAY) {
		return invalid_params("operations must be an array");
	}
	const Array operations = p_ctx.args["operations"];
	const uint64_t current_version = p_ctx.host->get_scene_version(player_ref.scene_root);
	if (p_ctx.args.has("base_version")) {
		if (p_ctx.args["base_version"].get_type() != Variant::INT) {
			return invalid_params("base_version must be an integer");
		}
		const int64_t base_version = int64_t(p_ctx.args["base_version"]);
		if (base_version <= 0) {
			return invalid_params("base_version must be positive");
		}
		if (uint64_t(base_version) != current_version) {
			Dictionary data;
			data["reason"] = "scene_version_mismatch";
			data["base_version"] = base_version;
			data["current_version"] = int64_t(current_version);
			data["fix"] = "run animation.query or scene.query again and pass the returned scene_version";
			return ToolResult::failure("conflict", "scene changed since base_version was read", data);
		}
	}

	String library_name;
	String animation_name;
	if (!split_clip_name(full, library_name, animation_name)) {
		Dictionary data;
		data["animation"] = full;
		data["fix"] = "use a name like walk or library/walk; /, :, , and [ are not allowed";
		return invalid_params("animation name is invalid", data);
	}

	ClipRef clip;
	String find_error;
	const bool exists = find_clip(player_ref.player, full, clip, find_error);
	bool first_create = false;
	bool first_delete = false;
	if (operations.size() > 0 && operations[0].get_type() == Variant::DICTIONARY) {
		String first_op;
		if (read_string(operations[0], "op", first_op)) {
			first_create = first_op == "create";
			first_delete = first_op == "delete";
		}
	}
	if (!exists && !first_create) {
		Dictionary data;
		data["animation"] = full;
		data["available"] = clip_names(player_ref.player);
		data["reason"] = find_error;
		data["fix"] = "include { \"op\": \"create\" } as the first operation to create a new animation";
		return ToolResult::failure("not_found", "animation was not found in the AnimationPlayer", data);
	}
	if (exists && first_create) {
		Dictionary data;
		data["animation"] = full;
		data["fix"] = "omit the create operation when updating an existing animation";
		return ToolResult::failure("conflict", "animation already exists", data);
	}
	if (first_delete && operations.size() != 1) {
		Dictionary data;
		data["animation"] = full;
		data["fix"] = "send delete as the only operation";
		return invalid_params("delete must be the only operation", data);
	}

	if (first_delete) {
		Dictionary dry_data;
		dry_data["node"] = node_logical_path(player_ref.scene_root, player_ref.node);
		dry_data["animation"] = full;
		dry_data["created"] = false;
		dry_data["deleted"] = true;
		dry_data["changed"] = true;
		dry_data["operation_count"] = 1;
		dry_data["scene_version"] = int64_t(current_version);
		dry_data["undo_recorded"] = false;
		if (p_ctx.dry_run) {
			dry_data["dry_run"] = true;
			dry_data["would_delete"] = true;
			return ToolResult::success(dry_data);
		}
		undo_redo->create_action("Agent: animation.mutate", UndoRedo::MERGE_DISABLE, player_ref.scene_root);
		undo_redo->add_do_method(clip.library.ptr(), "remove_animation", StringName(clip.animation_name));
		undo_redo->add_undo_method(clip.library.ptr(), "add_animation", StringName(clip.animation_name), clip.animation);
		undo_redo->commit_action(true);
		static uint64_t delete_sequence = 0;
		const uint64_t sequence = ++delete_sequence;
		dry_data["scene_version"] = int64_t(p_ctx.host->get_scene_version(player_ref.scene_root));
		dry_data["undo_recorded"] = true;
		dry_data["undo_seq"] = int64_t(sequence);
		ToolResult result = ToolResult::success(dry_data);
		result.undo_seq = sequence;
		return result;
	}

	if (operations.is_empty() && exists) {
		Dictionary data;
		data["node"] = node_logical_path(player_ref.scene_root, player_ref.node);
		data["animation"] = full;
		data["changed"] = false;
		data["scene_version"] = int64_t(current_version);
		return ToolResult::success(data);
	}

	Ref<Animation> before = exists ? duplicate_animation(clip.animation) : Ref<Animation>();
	Ref<Animation> after = exists ? make_animation_copy(clip.animation) : Ref<Animation>();
	if (!exists) {
		after.instantiate();
		after->set_length(1.0);
	}
	if (after.is_null()) {
		return ToolResult::failure("precondition_failed", "could not duplicate the animation resource");
	}

	MutationStats stats;
	if (!apply_operations(after.ptr(), operations, !exists, stats, failure)) {
		return failure;
	}
	if (after->get_length() <= 0.0) {
		return invalid_params("animation length must be positive");
	}

	Dictionary data;
	data["node"] = node_logical_path(player_ref.scene_root, player_ref.node);
	data["animation"] = full;
	data["created"] = !exists;
	data["deleted"] = false;
	data["changed"] = true;
	data["operation_count"] = operations.size();
	data["scene_version"] = int64_t(current_version);
	data["summary"] = mutation_summary(after, stats);

	if (p_ctx.dry_run) {
		data["dry_run"] = true;
		data["would_create"] = !exists;
		data["undo_recorded"] = false;
		return ToolResult::success(data);
	}

	Ref<AnimationLibrary> target_library;
	if (exists) {
		target_library = clip.library;
	} else if (player_ref.player->has_animation_library(StringName(library_name))) {
		target_library = player_ref.player->get_animation_library(StringName(library_name));
	}
	bool created_library = false;
	if (!exists && target_library.is_null()) {
		target_library.instantiate();
		created_library = true;
	}
	if (target_library.is_null()) {
		Dictionary error;
		error["animation"] = full;
		error["library"] = library_name;
		return ToolResult::failure("precondition_failed", "could not resolve the target animation library", error);
	}

	undo_redo->create_action("Agent: animation.mutate", UndoRedo::MERGE_DISABLE, player_ref.scene_root);
	if (!exists && created_library) {
		undo_redo->add_do_method(player_ref.player, "add_animation_library", StringName(library_name), target_library);
		undo_redo->add_undo_method(player_ref.player, "remove_animation_library", StringName(library_name));
	}
	undo_redo->add_do_method(target_library.ptr(), "add_animation", StringName(animation_name), after);
	if (exists) {
		undo_redo->add_undo_method(target_library.ptr(), "add_animation", StringName(animation_name), before);
	} else {
		undo_redo->add_undo_method(target_library.ptr(), "remove_animation", StringName(animation_name));
	}
	undo_redo->commit_action(true);

	static uint64_t mutate_sequence = 0;
	const uint64_t sequence = ++mutate_sequence;
	data["undo_recorded"] = true;
	data["undo_seq"] = int64_t(sequence);
	data["scene_version"] = int64_t(p_ctx.host->get_scene_version(player_ref.scene_root));
	ToolResult result = ToolResult::success(data);
	result.undo_seq = sequence;
	return result;
#else
	return ToolResult::failure("unsupported", "animation.mutate is only available in an editor build");
#endif
}

ToolResult tool_animation_tree_graph(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	TreeRef tree_ref;
	ToolResult failure;
	if (!parse_tree(p_ctx, tree_ref, failure)) {
		return failure;
	}
	AnimationTree *tree = tree_ref.tree;
	EditorInterface *editor = EditorInterface::get_singleton();
	EditorUndoRedoManager *undo_redo = editor != nullptr ? editor->get_editor_undo_redo() : nullptr;
	if (undo_redo == nullptr) {
		return ToolResult::failure("precondition_failed", "editor undo/redo is unavailable");
	}

	String action;
	if (!p_ctx.args.has("action") || !read_string(p_ctx.args, "action", action)) {
		return invalid_params("action is required for animation.tree_graph");
	}
	if (action != "state.add" && action != "state.remove" && action != "state.set" &&
			action != "transition.add" && action != "transition.remove" && action != "transition.set" &&
			action != "blend.add" && action != "blend.remove" && action != "blend.set" &&
			action != "blend.connect" && action != "blend.disconnect" && action != "blend.move" &&
			action != "machine.set") {
		Dictionary data;
		data["action"] = action;
		Array allowed;
		allowed.push_back("state.add");
		allowed.push_back("state.remove");
		allowed.push_back("state.set");
		allowed.push_back("transition.add");
		allowed.push_back("transition.remove");
		allowed.push_back("transition.set");
		allowed.push_back("blend.add");
		allowed.push_back("blend.remove");
		allowed.push_back("blend.set");
		allowed.push_back("blend.connect");
		allowed.push_back("blend.disconnect");
		allowed.push_back("blend.move");
		allowed.push_back("machine.set");
		data["allowed"] = allowed;
		return invalid_params("unknown animation.tree_graph action", data);
	}

	const Ref<AnimationNodeStateMachine> before = tree_state_machine(tree);
	if (before.is_null()) {
		return ToolResult::failure("precondition_failed", "AnimationTree root is not an AnimationNodeStateMachine");
	}
	const Ref<AnimationNodeStateMachine> after_root = duplicate_tree_state_machine(before);
	if (after_root.is_null()) {
		return ToolResult::failure("internal", "could not duplicate the AnimationNodeStateMachine");
	}
	Ref<AnimationNodeStateMachine> after = after_root;
	String machine_path;
	if (p_ctx.args.has("machine_path")) {
		if (!read_string(p_ctx.args, "machine_path", machine_path)) {
			return invalid_params("machine_path must be a string");
		}
		machine_path = machine_path.strip_edges();
	}
	if (!machine_path.is_empty()) {
		String resolve_error;
		String resolve_missing;
		after = resolve_nested_state_machine(after_root.ptr(), machine_path, resolve_error, resolve_missing);
		if (after.is_null()) {
			Dictionary error;
			error["machine_path"] = machine_path;
			if (!resolve_missing.is_empty()) {
				error["missing"] = resolve_missing;
			}
			if (!resolve_error.is_empty()) {
				error["reason"] = resolve_error;
			}
			return ToolResult::failure("not_found", "nested state machine was not found", error);
		}
	}

	Dictionary data;
	Ref<AnimationNodeBlendTree> edited_blend;
	String state;
	bool is_state_action = action.begins_with("state.");
	if (is_state_action) {
		if (!read_tree_state_arg(p_ctx.args, state, failure)) {
			return failure;
		}
		if (state == "Start" || state == "End") {
			Dictionary error;
			error["state"] = state;
			error["reason"] = "Start and End are reserved state machine nodes";
			return ToolResult::failure("invalid_params", "cannot edit a reserved state machine node", error);
		}
	}

	if (action == "machine.set") {
		String type_name;
		if (!p_ctx.args.has("state_machine_type") || !read_string(p_ctx.args, "state_machine_type", type_name)) {
			return invalid_params("machine.set needs state_machine_type as root, nested or grouped");
		}
		AnimationNodeStateMachine::StateMachineType machine_type;
		if (!read_state_machine_type(type_name, machine_type)) {
			Dictionary error;
			error["param"] = "state_machine_type";
			error["got"] = type_name;
			Array allowed;
			allowed.push_back("root");
			allowed.push_back("nested");
			allowed.push_back("grouped");
			error["allowed"] = allowed;
			return invalid_params("state_machine_type must be root, nested or grouped", error);
		}
		after->set_state_machine_type(machine_type);
		data["machine_path"] = machine_path;
		data["state_machine_type"] = state_machine_type_name(machine_type);
		data["machine_changed"] = true;
	}

	if (action == "state.add") {
		if (after->has_node(StringName(state))) {
			Dictionary error;
			error["state"] = state;
			const LocalVector<StringName> names = after->get_node_list();
			Array available;
			for (const StringName &name : names) {
				available.push_back(String(name));
			}
			error["available"] = available;
			return ToolResult::failure("conflict", "state already exists", error);
		}
		Ref<AnimationNode> node;
		String kind = "animation";
		if (p_ctx.args.has("kind")) {
			if (!read_string(p_ctx.args, "kind", kind)) {
				return invalid_params("kind must be a string");
			}
			kind = kind.strip_edges().to_lower();
		}
		if (kind == "state_machine") {
			Ref<AnimationNodeStateMachine> nested;
			nested.instantiate();
			node = nested;
			data["kind"] = kind;
		} else if (kind == "blend_tree") {
			Ref<AnimationNodeBlendTree> blend;
			blend.instantiate();
			node = blend;
			data["kind"] = kind;
		} else if (kind == "animation") {
			Ref<AnimationNodeAnimation> animation_node;
			animation_node.instantiate();
			String animation;
			if (p_ctx.args.has("animation")) {
				if (!read_string(p_ctx.args, "animation", animation)) {
					return invalid_params("animation must be a string");
				}
				animation = animation.strip_edges();
				if (animation.length() > kMaxTreeString) {
					return invalid_params("animation name is too long");
				}
				AnimationPlayer *player = Object::cast_to<AnimationPlayer>(tree->get_node_or_null(tree->get_animation_player()));
				if (player == nullptr) {
					Dictionary error;
					error["animation"] = animation;
					error["animation_player"] = String(tree->get_animation_player());
					return ToolResult::failure("not_found", "AnimationTree animation_player does not resolve to an AnimationPlayer", error);
				}
				if (!player->has_animation(StringName(animation))) {
					Dictionary error;
					error["animation"] = animation;
					error["available"] = clip_names(player);
					return ToolResult::failure("not_found", "animation was not found in the AnimationPlayer", error);
				}
				animation_node->set_animation(StringName(animation));
				data["animation"] = animation;
			}
			node = animation_node;
			data["kind"] = kind;
		} else {
			Dictionary error;
			error["kind"] = kind;
			Array allowed;
			allowed.push_back("animation");
			allowed.push_back("state_machine");
			allowed.push_back("blend_tree");
			error["allowed"] = allowed;
			return invalid_params("unknown state kind", error);
		}
		Vector2 position;
		if (p_ctx.args.has("position") && !read_tree_vector2(p_ctx.args, "position", position)) {
			return invalid_params("position must be [x, y]");
		}
		after->add_node(StringName(state), node, position);
		data["added"] = true;
		data["state"] = state;
		data["position"] = vector2_json(position);
	} else if (action == "state.remove") {
		if (!after->has_node(StringName(state))) {
			Dictionary error;
			error["state"] = state;
			const LocalVector<StringName> names = after->get_node_list();
			Array available;
			for (const StringName &name : names) {
				available.push_back(String(name));
			}
			error["available"] = available;
			return ToolResult::failure("not_found", "state was not found in the AnimationNodeStateMachine", error);
		}
		after->remove_node(StringName(state));
		data["removed"] = true;
		data["state"] = state;
	} else if (action == "state.set") {
		if (!after->has_node(StringName(state))) {
			Dictionary error;
			error["state"] = state;
			return ToolResult::failure("not_found", "state was not found in the AnimationNodeStateMachine", error);
		}
		const Ref<AnimationNode> node = after->get_node(StringName(state));
		if (node.is_null()) {
			return ToolResult::failure("internal", "state machine node is unavailable");
		}
		bool changed = false;
		if (p_ctx.args.has("position")) {
			Vector2 position;
			if (!read_tree_vector2(p_ctx.args, "position", position)) {
				return invalid_params("position must be [x, y]");
			}
			after->set_node_position(StringName(state), position);
			data["position"] = vector2_json(position);
			changed = true;
		}
		if (p_ctx.args.has("animation")) {
			String animation;
			if (!read_string(p_ctx.args, "animation", animation)) {
				return invalid_params("animation must be a string");
			}
			AnimationNodeAnimation *animation_node = Object::cast_to<AnimationNodeAnimation>(node.ptr());
			if (animation_node == nullptr) {
				Dictionary error;
				error["state"] = state;
				error["expected"] = "AnimationNodeAnimation";
				error["got"] = node->get_class();
				return ToolResult::failure("invalid_params", "state is not an AnimationNodeAnimation", error);
			}
			animation_node->set_animation(StringName(animation.strip_edges()));
			data["animation"] = animation.strip_edges();
			changed = true;
		}
		if (!changed) {
			return invalid_params("state.set needs position or animation");
		}
		data["set"] = true;
		data["state"] = state;
	} else if (action == "transition.add") {
		String from;
		String to;
		if (!read_string(p_ctx.args, "from", from) || !read_string(p_ctx.args, "to", to)) {
			return invalid_params("from and to must be strings");
		}
		from = from.strip_edges();
		to = to.strip_edges();
		if (from.is_empty() || to.is_empty()) {
			return invalid_params("from and to must be non-empty state names");
		}
		if (!after->has_node(StringName(from)) || !after->has_node(StringName(to))) {
			Dictionary error;
			error["from"] = from;
			error["to"] = to;
			const LocalVector<StringName> names = after->get_node_list();
			Array available;
			for (const StringName &name : names) {
				available.push_back(String(name));
			}
			error["available"] = available;
			return ToolResult::failure("not_found", "transition endpoint was not found", error);
		}
		Ref<AnimationNodeStateMachineTransition> transition;
		transition.instantiate();
		bool any = false;
		if (!apply_tree_transition_fields(p_ctx.args, transition, any, failure)) {
			return failure;
		}
		after->add_transition(StringName(from), StringName(to), transition);
		data["added"] = true;
		data["from"] = from;
		data["to"] = to;
		data["transition_index"] = after->get_transition_count() - 1;
	} else if (action == "transition.remove") {
		int index = 0;
		if (!read_int_field(p_ctx.args, "index", index)) {
			return invalid_params("index is required for transition.remove");
		}
		if (index < 0 || index >= after->get_transition_count()) {
			Dictionary error;
			error["index"] = index;
			error["transition_count"] = after->get_transition_count();
			return invalid_params("transition index is out of range", error);
		}
		after->remove_transition_by_index(index);
		data["removed"] = true;
		data["transition_index"] = index;
	} else if (action == "transition.set") {
		int index = 0;
		if (!read_int_field(p_ctx.args, "index", index)) {
			return invalid_params("index is required for transition.set");
		}
		if (index < 0 || index >= after->get_transition_count()) {
			Dictionary error;
			error["index"] = index;
			error["transition_count"] = after->get_transition_count();
			return invalid_params("transition index is out of range", error);
		}
		const Ref<AnimationNodeStateMachineTransition> transition = after->get_transition(index);
		if (transition.is_null()) {
			return ToolResult::failure("internal", "state machine transition is unavailable");
		}
		bool any = false;
		if (!apply_tree_transition_fields(p_ctx.args, transition, any, failure)) {
			return failure;
		}
		const bool has_from = p_ctx.args.has("from");
		const bool has_to = p_ctx.args.has("to");
		if (has_from != has_to) {
			return invalid_params("transition.set needs both from and to when moving an endpoint");
		}
		String new_from;
		String new_to;
		bool endpoints_changed = false;
		if (has_from) {
			if (!read_string(p_ctx.args, "from", new_from) || !read_string(p_ctx.args, "to", new_to)) {
				return invalid_params("from and to must be strings");
			}
			new_from = new_from.strip_edges();
			new_to = new_to.strip_edges();
			if (new_from.is_empty() || new_to.is_empty()) {
				return invalid_params("from and to must be non-empty state names");
			}
			if (!after->has_node(StringName(new_from)) || !after->has_node(StringName(new_to))) {
				Dictionary error;
				error["from"] = new_from;
				error["to"] = new_to;
				const LocalVector<StringName> names = after->get_node_list();
				Array available;
				for (const StringName &name : names) {
					available.push_back(String(name));
				}
				error["available"] = available;
				return ToolResult::failure("not_found", "transition endpoint was not found", error);
			}
			const StringName previous_from = after->get_transition_from(index);
			const StringName previous_to = after->get_transition_to(index);
			endpoints_changed = previous_from != StringName(new_from) || previous_to != StringName(new_to);
			if (endpoints_changed) {
				for (int i = 0; i < after->get_transition_count(); i++) {
					if (i == index) {
						continue;
					}
					if (after->get_transition_from(i) == StringName(new_from) && after->get_transition_to(i) == StringName(new_to)) {
						Dictionary error;
						error["from"] = new_from;
						error["to"] = new_to;
						error["existing_index"] = i;
						return ToolResult::failure("conflict", "a transition with the same endpoints already exists", error);
					}
				}
			}
			data["from"] = new_from;
			data["to"] = new_to;
			data["previous_from"] = String(previous_from);
			data["previous_to"] = String(previous_to);
			data["endpoints_changed"] = endpoints_changed;
			any = true;
		}
		if (!any) {
			return invalid_params("transition.set needs at least one transition field");
		}
		if (endpoints_changed) {
			Vector<StringName> froms;
			Vector<StringName> tos;
			Vector<Ref<AnimationNodeStateMachineTransition>> transitions;
			const int count = after->get_transition_count();
			for (int i = 0; i < count; i++) {
				froms.push_back(after->get_transition_from(i));
				tos.push_back(after->get_transition_to(i));
				transitions.push_back(after->get_transition(i));
			}
			for (int i = 0; i < count; i++) {
				after->remove_transition_by_index(0);
			}
			for (int i = 0; i < count; i++) {
				const StringName from = i == index ? StringName(new_from) : froms[i];
				const StringName to = i == index ? StringName(new_to) : tos[i];
				after->add_transition(from, to, transitions[i]);
			}
		}
		data["set"] = true;
		data["transition_index"] = index;
	} else if (action.begins_with("blend.")) {
		if (!read_tree_state_arg(p_ctx.args, state, failure)) {
			return failure;
		}
		if (state == "Start" || state == "End") {
			Dictionary error;
			error["state"] = state;
			error["reason"] = "Start and End are reserved state machine nodes";
			return ToolResult::failure("invalid_params", "cannot edit a reserved state machine node", error);
		}
		const Ref<AnimationNode> state_node = after->get_node(StringName(state));
		if (state_node.is_null()) {
			Dictionary error;
			error["state"] = state;
			const LocalVector<StringName> names = after->get_node_list();
			Array available;
			for (const StringName &name : names) {
				available.push_back(String(name));
			}
			error["available"] = available;
			return ToolResult::failure("not_found", "BlendTree state was not found", error);
		}
		AnimationNodeBlendTree *blend_raw = Object::cast_to<AnimationNodeBlendTree>(state_node.ptr());
		if (blend_raw == nullptr) {
			Dictionary error;
			error["state"] = state;
			error["expected"] = "AnimationNodeBlendTree";
			error["got"] = state_node->get_class();
			return ToolResult::failure("precondition_failed", "state is not an AnimationNodeBlendTree", error);
		}
		Ref<AnimationNodeBlendTree> blend(blend_raw);
		edited_blend = blend;
		data["state"] = state;

		if (action == "blend.add") {
			String name;
			if (!read_blend_name(p_ctx.args, name, failure)) {
				return failure;
			}
			if (blend->has_node(StringName(name))) {
				Dictionary error;
				error["name"] = name;
				return ToolResult::failure("conflict", "BlendTree node already exists", error);
			}
			String kind = "animation";
			if (p_ctx.args.has("kind")) {
				if (!read_string(p_ctx.args, "kind", kind)) {
					return invalid_params("kind must be a string");
				}
				kind = kind.strip_edges().to_lower();
			}
			String animation;
			if (p_ctx.args.has("animation") && !read_string(p_ctx.args, "animation", animation)) {
				return invalid_params("animation must be a string");
			}
			String node_error;
			const Ref<AnimationNode> new_node = make_blend_tree_node(kind, animation, node_error);
			if (new_node.is_null()) {
				Dictionary error;
				error["kind"] = kind;
				error["reason"] = node_error;
				Array allowed;
				allowed.push_back("animation");
				allowed.push_back("blend2");
				allowed.push_back("blend3");
				allowed.push_back("add2");
				allowed.push_back("add3");
				allowed.push_back("time_scale");
				allowed.push_back("time_seek");
				allowed.push_back("transition");
				error["allowed"] = allowed;
				return ToolResult::failure("invalid_params", "could not create BlendTree node", error);
			}
			Vector2 position;
			if (p_ctx.args.has("position") && !read_tree_vector2(p_ctx.args, "position", position)) {
				return invalid_params("position must be [x, y]");
			}
			blend->add_node(StringName(name), new_node, position);
			data["blend_node"] = name;
			data["kind"] = kind;
			data["position"] = vector2_json(position);
			data["added"] = true;
		} else if (action == "blend.remove") {
			String name;
			if (!read_blend_name(p_ctx.args, name, failure)) {
				return failure;
			}
			if (!blend->has_node(StringName(name))) {
				Dictionary error;
				error["name"] = name;
				error["available"] = blend_tree_snapshot(blend.ptr())["nodes"];
				return ToolResult::failure("not_found", "BlendTree node was not found", error);
			}
			blend->remove_node(StringName(name));
			data["blend_node"] = name;
			data["removed"] = true;
		} else if (action == "blend.set") {
			String name;
			if (!read_blend_name(p_ctx.args, name, failure)) {
				return failure;
			}
			if (!blend->has_node(StringName(name))) {
				Dictionary error;
				error["name"] = name;
				return ToolResult::failure("not_found", "BlendTree node was not found", error);
			}
			const Ref<AnimationNode> node = blend->get_node(StringName(name));
			bool changed = false;
			if (p_ctx.args.has("animation")) {
				String animation;
				if (!read_string(p_ctx.args, "animation", animation)) {
					return invalid_params("animation must be a string");
				}
				AnimationNodeAnimation *animation_node = Object::cast_to<AnimationNodeAnimation>(node.ptr());
				if (animation_node == nullptr) {
					Dictionary error;
					error["name"] = name;
					error["reason"] = "animation can only be set on an animation node";
					return ToolResult::failure("invalid_params", "node is not an animation node", error);
				}
				animation_node->set_animation(StringName(animation));
				data["animation"] = animation;
				changed = true;
			}
			if (p_ctx.args.has("position")) {
				Vector2 position;
				if (!read_tree_vector2(p_ctx.args, "position", position)) {
					return invalid_params("position must be [x, y]");
				}
				blend->set_node_position(StringName(name), position);
				data["position"] = vector2_json(position);
				changed = true;
			}
			if (!changed) {
				return invalid_params("blend.set needs animation or position");
			}
			data["blend_node"] = name;
			data["set"] = true;
		} else if (action == "blend.move") {
			String name;
			if (!read_blend_name(p_ctx.args, name, failure)) {
				return failure;
			}
			if (!blend->has_node(StringName(name))) {
				Dictionary error;
				error["name"] = name;
				return ToolResult::failure("not_found", "BlendTree node was not found", error);
			}
			Vector2 position;
			if (!p_ctx.args.has("position") || !read_tree_vector2(p_ctx.args, "position", position)) {
				return invalid_params("blend.move needs position as [x, y]");
			}
			blend->set_node_position(StringName(name), position);
			data["blend_node"] = name;
			data["position"] = vector2_json(position);
			data["moved"] = true;
		} else if (action == "blend.connect") {
			String from;
			String to;
			if (!p_ctx.args.has("from") || !read_string(p_ctx.args, "from", from) || from.strip_edges().is_empty()) {
				return invalid_params("blend.connect needs a non-empty from");
			}
			if (!p_ctx.args.has("to") || !read_string(p_ctx.args, "to", to) || to.strip_edges().is_empty()) {
				return invalid_params("blend.connect needs a non-empty to");
			}
			from = from.strip_edges();
			to = to.strip_edges();
			int port = 0;
			if (p_ctx.args.has("port") && !read_int_field(p_ctx.args, "port", port)) {
				return invalid_params("port must be an integer");
			}
			if (port < 0) {
				return invalid_params("port must be >= 0");
			}
			const AnimationNodeBlendTree::ConnectionError connection_error =
					blend->can_connect_node(StringName(to), port, StringName(from));
			if (connection_error != AnimationNodeBlendTree::CONNECTION_OK) {
				Dictionary error;
				error["from"] = from;
				error["to"] = to;
				error["port"] = port;
				error["reason"] = blend_connection_error_name(connection_error);
				return ToolResult::failure("conflict", "BlendTree connection is not allowed", error);
			}
			blend->connect_node(StringName(to), port, StringName(from));
			data["from"] = from;
			data["to"] = to;
			data["port"] = port;
			data["connected"] = true;
		} else if (action == "blend.disconnect") {
			String to;
			if (!p_ctx.args.has("to") || !read_string(p_ctx.args, "to", to) || to.strip_edges().is_empty()) {
				return invalid_params("blend.disconnect needs a non-empty to");
			}
			to = to.strip_edges();
			int port = 0;
			if (p_ctx.args.has("port") && !read_int_field(p_ctx.args, "port", port)) {
				return invalid_params("port must be an integer");
			}
			if (port < 0) {
				return invalid_params("port must be >= 0");
			}
			if (to != "output" && !blend->has_node(StringName(to))) {
				Dictionary error;
				error["to"] = to;
				return ToolResult::failure("not_found", "BlendTree destination node was not found", error);
			}
			bool found = false;
			LocalVector<AnimationNodeBlendTree::NodeConnection> connections;
			blend->get_node_connections(&connections);
			for (const AnimationNodeBlendTree::NodeConnection &connection : connections) {
				if (String(connection.input_node) == to && connection.input_index == port) {
					found = true;
					break;
				}
			}
			if (!found) {
				Dictionary error;
				error["to"] = to;
				error["port"] = port;
				return ToolResult::failure("not_found", "BlendTree connection was not found", error);
			}
			blend->disconnect_node(StringName(to), port);
			data["to"] = to;
			data["port"] = port;
			data["disconnected"] = true;
		}
	}

	data["node"] = node_logical_path(tree_ref.scene_root, tree);
	data["action"] = action;
	data["machine_path"] = machine_path;
	data["changed"] = true;
	data["state_machine"] = tree_state_machine_snapshot(after.ptr());
	data["state_machine_root"] = tree_state_machine_snapshot(after_root.ptr());
	if (edited_blend.is_valid()) {
		data["blend_tree"] = blend_tree_snapshot(edited_blend.ptr());
	}
	data["undo_recorded"] = false;
	if (p_ctx.dry_run) {
		data["dry_run"] = true;
		data["would_change"] = true;
		data["scene_version"] = int64_t(p_ctx.host->get_scene_version(tree_ref.scene_root));
		return ToolResult::success(data);
	}

	const bool active_before = tree->is_active();
	undo_redo->create_action("Agent: animation.tree_graph", UndoRedo::MERGE_DISABLE, tree_ref.scene_root);
	undo_redo->add_do_method(tree, "set_tree_root", after_root);
	undo_redo->add_do_method(tree, "set_active", active_before);
	undo_redo->add_undo_method(tree, "set_tree_root", before);
	undo_redo->add_undo_method(tree, "set_active", active_before);
	undo_redo->commit_action(true);
	tree->advance(0.0);

	static uint64_t graph_sequence = 0;
	const uint64_t sequence = ++graph_sequence;
	data["undo_recorded"] = true;
	data["undo_seq"] = int64_t(sequence);
	data["scene_version"] = int64_t(p_ctx.host->get_scene_version(tree_ref.scene_root));
	ToolResult result = ToolResult::success(data);
	result.undo_seq = sequence;
	return result;
#else
	return ToolResult::failure("unsupported", "animation.tree_graph is only available in an editor build");
#endif
}

ToolResult tool_animation_tree_query(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	TreeRef tree_ref;
	ToolResult failure;
	if (!parse_tree(p_ctx, tree_ref, failure)) {
		return failure;
	}
	bool include_parameters = false;
	if (p_ctx.args.has("include_parameters") && !read_bool_field(p_ctx.args, "include_parameters", include_parameters)) {
		return invalid_params("include_parameters must be a bool");
	}
	Dictionary data = tree_snapshot(tree_ref.tree, tree_ref.scene_root, include_parameters);
	if (p_ctx.args.has("state")) {
		String state;
		if (!read_string(p_ctx.args, "state", state) || state.strip_edges().is_empty()) {
			return invalid_params("state must be a non-empty string");
		}
		state = state.strip_edges();
		const Ref<AnimationNodeStateMachine> machine = tree_state_machine(tree_ref.tree);
		if (machine.is_null()) {
			return ToolResult::failure("precondition_failed", "AnimationTree root is not an AnimationNodeStateMachine");
		}
		Ref<AnimationNodeStateMachine> blend_machine = machine;
		if (p_ctx.args.has("machine_path")) {
			String machine_path;
			if (!read_string(p_ctx.args, "machine_path", machine_path)) {
				return invalid_params("machine_path must be a string");
			}
			machine_path = machine_path.strip_edges();
			if (!machine_path.is_empty()) {
				String resolve_error;
				String resolve_missing;
				blend_machine = resolve_nested_state_machine(machine.ptr(), machine_path, resolve_error, resolve_missing);
				if (blend_machine.is_null()) {
					Dictionary error;
					error["machine_path"] = machine_path;
					if (!resolve_missing.is_empty()) {
						error["missing"] = resolve_missing;
					}
					if (!resolve_error.is_empty()) {
						error["reason"] = resolve_error;
					}
					return ToolResult::failure("not_found", "nested state machine was not found", error);
				}
			}
		}
		const Ref<AnimationNode> node = blend_machine->get_node(StringName(state));
		AnimationNodeBlendTree *blend = node.is_valid() ? Object::cast_to<AnimationNodeBlendTree>(node.ptr()) : nullptr;
		if (blend == nullptr) {
			Dictionary error;
			error["state"] = state;
			error["expected"] = "AnimationNodeBlendTree";
			error["got"] = node.is_valid() ? node->get_class() : String("missing");
			return ToolResult::failure("not_found", "blend tree state was not found", error);
		}
		data["blend_state"] = state;
		data["blend_tree"] = blend_tree_snapshot(blend);
	}
	return ToolResult::success(data);
#else
	return ToolResult::failure("unsupported", "animation.tree_query is only available in an editor build");
#endif
}

ToolResult tool_animation_tree(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	TreeRef tree_ref;
	ToolResult failure;
	if (!parse_tree(p_ctx, tree_ref, failure)) {
		return failure;
	}
	AnimationTree *tree = tree_ref.tree;

	String action = "set";
	if (p_ctx.args.has("action") && !read_string(p_ctx.args, "action", action)) {
		return invalid_params("action must be a string");
	}
	if (action != "set" && action != "start" && action != "travel" && action != "next" && action != "stop") {
		Dictionary data;
		data["action"] = action;
		Array allowed;
		allowed.push_back("set");
		allowed.push_back("start");
		allowed.push_back("travel");
		allowed.push_back("next");
		allowed.push_back("stop");
		data["allowed"] = allowed;
		return invalid_params("action must be set, start, travel, next or stop", data);
	}

	bool has_active = p_ctx.args.has("active");
	bool active = false;
	if (has_active && !read_bool_field(p_ctx.args, "active", active)) {
		return invalid_params("active must be a bool");
	}
	bool has_parameters = p_ctx.args.has("parameters");
	if (action != "set" && (has_active || has_parameters)) {
		return invalid_params("active and parameters are only valid for action=set");
	}

	Dictionary requested_parameters;
	if (has_parameters) {
		if (p_ctx.args["parameters"].get_type() != Variant::DICTIONARY || Dictionary(p_ctx.args["parameters"]).is_empty()) {
			return invalid_params("parameters must be a non-empty object");
		}
		requested_parameters = p_ctx.args["parameters"];
	}
	if (action == "set" && !has_active && !has_parameters) {
		return invalid_params("set needs active or parameters");
	}

	Vector<String> parameter_names;
	Vector<Variant> old_values;
	Vector<Variant> new_values;
	bool changed = false;
	if (has_parameters) {
		for (const KeyValue<Variant, Variant> &kv : requested_parameters) {
			if (kv.key.get_type() != Variant::STRING) {
				return invalid_params("parameter names must be strings");
			}
			const String requested_name = String(kv.key);
			String full_name;
			PropertyInfo info;
			if (!find_tree_parameter(tree, requested_name, full_name, info)) {
				Dictionary data;
				data["param"] = requested_name;
				data["available"] = tree_parameter_names(tree);
				return ToolResult::failure("invalid_params", "unknown or read-only AnimationTree parameter", data);
			}
			Variant normalized;
			String error;
			if (!validate_tree_parameter(full_name, info, kv.value, tree_ref.scene_root, normalized, error)) {
				Dictionary data;
				data["param"] = full_name;
				data["expected"] = Variant::get_type_name(info.type);
				data["got"] = kv.value;
				data["reason"] = error;
				return ToolResult::failure("invalid_params", "AnimationTree parameter value is invalid", data);
			}
			const Variant current = tree->get(full_name);
			if (!tree_value_equal(current, normalized)) {
				changed = true;
			}
			parameter_names.push_back(full_name);
			old_values.push_back(current);
			new_values.push_back(normalized);
		}
	}
	bool active_before = tree->is_active();
	if (has_active && active_before != active) {
		changed = true;
	}

	if (action == "set") {
		if (p_ctx.dry_run) {
			Dictionary data = tree_snapshot(tree, tree_ref.scene_root, has_parameters);
			data["action"] = action;
			data["dry_run"] = true;
			data["would_set"] = true;
			data["changed"] = changed;
			data["undo_recorded"] = false;
			return ToolResult::success(data);
		}
		for (int i = 0; i < parameter_names.size(); i++) {
			tree->set(parameter_names[i], new_values[i]);
			const Variant current = tree->get(parameter_names[i]);
			if (!tree_value_equal(current, new_values[i])) {
				for (int j = 0; j <= i; j++) {
					tree->set(parameter_names[j], old_values[j]);
				}
				Dictionary data;
				data["param"] = parameter_names[i];
				data["expected"] = new_values[i];
				data["got"] = current;
				data["rolled_back"] = true;
				return ToolResult::failure("internal", "AnimationTree parameter could not be applied", data);
			}
		}
		if (has_active) {
			tree->set_active(active);
			if (tree->is_active() != active) {
				for (int i = 0; i < parameter_names.size(); i++) {
					tree->set(parameter_names[i], old_values[i]);
				}
				tree->set_active(active_before);
				Dictionary data;
				data["expected"] = active;
				data["got"] = tree->is_active();
				data["rolled_back"] = true;
				return ToolResult::failure("internal", "AnimationTree active state could not be applied", data);
			}
		}
		Dictionary data = tree_snapshot(tree, tree_ref.scene_root, has_parameters);
		data["action"] = action;
		data["changed"] = changed;
		data["undo_recorded"] = false;
		return ToolResult::success(data);
	}

	const Ref<AnimationNodeStateMachine> state_machine = tree_state_machine(tree);
	if (state_machine.is_null()) {
		return ToolResult::failure("precondition_failed", "AnimationTree root is not an AnimationNodeStateMachine");
	}
	const Ref<AnimationNodeStateMachinePlayback> playback = tree_playback(tree);
	if (playback.is_null()) {
		return ToolResult::failure("precondition_failed", "AnimationTree state machine playback is unavailable");
	}
	if (!tree->is_active()) {
		Dictionary data;
		data["param"] = "active";
		data["fix"] = "call animation.tree with action=set and active=true first";
		return ToolResult::failure("precondition_failed", "AnimationTree must be active for state machine control", data);
	}

	const String current_before = String(playback->get_current_node());
	StringName requested_state;
	bool reset = true;
	bool reset_on_teleport = true;
	if (action == "start" || action == "travel") {
		if (!p_ctx.args.has("state") || p_ctx.args["state"].get_type() != Variant::STRING) {
			return invalid_params("state is required for start and travel");
		}
		if (!read_tree_state(tree, String(p_ctx.args["state"]), requested_state, failure)) {
			return failure;
		}
		if (action == "start" && p_ctx.args.has("reset") && !read_bool_field(p_ctx.args, "reset", reset)) {
			return invalid_params("reset must be a bool");
		}
		if (action == "travel" && p_ctx.args.has("reset_on_teleport") &&
				!read_bool_field(p_ctx.args, "reset_on_teleport", reset_on_teleport)) {
			return invalid_params("reset_on_teleport must be a bool");
		}
	}

	if (p_ctx.dry_run) {
		Dictionary data = tree_snapshot(tree, tree_ref.scene_root, false);
		data["action"] = action;
		data["dry_run"] = true;
		data["current_before"] = current_before;
		data["undo_recorded"] = false;
		if (action == "start") {
			data["state"] = String(requested_state);
			data["reset"] = reset;
			data["would_start"] = true;
		} else if (action == "travel") {
			data["state"] = String(requested_state);
			data["reset_on_teleport"] = reset_on_teleport;
			data["would_travel"] = true;
		} else if (action == "next") {
			data["would_next"] = true;
		} else {
			data["would_stop"] = true;
		}
		return ToolResult::success(data);
	}

	if (action == "start") {
		playback->start(requested_state, reset);
	} else if (action == "travel") {
		playback->travel(requested_state, reset_on_teleport);
	} else if (action == "next") {
		playback->next();
	} else {
		playback->stop();
	}
	tree->advance(0.0);

	Dictionary data = tree_snapshot(tree, tree_ref.scene_root, false);
	data["action"] = action;
	data["current_before"] = current_before;
	data["undo_recorded"] = false;
	if (action == "start") {
		data["state"] = String(requested_state);
		data["reset"] = reset;
		data["started"] = true;
	} else if (action == "travel") {
		data["state"] = String(requested_state);
		data["reset_on_teleport"] = reset_on_teleport;
		data["traveled"] = true;
	} else if (action == "next") {
		data["stepped"] = true;
	} else {
		data["stopped"] = true;
	}
	return ToolResult::success(data);
#else
	return ToolResult::failure("unsupported", "animation.tree is only available in an editor build");
#endif
}

} // namespace agent
