#include "animation/sprite_frames_tools.h"

#include "core/errors.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "scene/2d/animated_sprite_2d.h"
#include "scene/main/node.h"
#include "scene/resources/sprite_frames.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#endif

namespace agent {

namespace {

constexpr int kMaxSpriteAnimations = 64;
constexpr int kMaxSpriteFrames = 512;
constexpr int kMaxSpriteOperations = 256;

ToolResult invalid_params(const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure("invalid_params", p_message, p_data);
}

bool read_int_field(const Dictionary &p_dict, const String &p_key, int &r_out) {
	if (!p_dict.has(p_key)) {
		return false;
	}
	const Variant value = p_dict[p_key];
	if (value.get_type() != Variant::INT && value.get_type() != Variant::FLOAT) {
		return false;
	}
	r_out = int(value);
	return true;
}

bool read_float_field(const Dictionary &p_dict, const String &p_key, double &r_out) {
	if (!p_dict.has(p_key)) {
		return false;
	}
	const Variant value = p_dict[p_key];
	if (value.get_type() != Variant::FLOAT && value.get_type() != Variant::INT) {
		return false;
	}
	r_out = double(value);
	return true;
}

bool read_loop_mode(const Variant &p_value, SpriteFrames::LoopMode &r_out) {
	if (p_value.get_type() == Variant::INT) {
		const int mode = int(p_value);
		if (mode < 0 || mode > 2) {
			return false;
		}
		r_out = SpriteFrames::LoopMode(mode);
		return true;
	}
	if (p_value.get_type() == Variant::STRING) {
		const String text = String(p_value).strip_edges().to_lower();
		if (text == "none") {
			r_out = SpriteFrames::LOOP_NONE;
		} else if (text == "linear") {
			r_out = SpriteFrames::LOOP_LINEAR;
		} else if (text == "pingpong" || text == "ping_pong") {
			r_out = SpriteFrames::LOOP_PINGPONG;
		} else {
			return false;
		}
		return true;
	}
	return false;
}

String loop_name(SpriteFrames::LoopMode p_mode) {
	switch (p_mode) {
		case SpriteFrames::LOOP_NONE:
			return "none";
		case SpriteFrames::LOOP_PINGPONG:
			return "pingpong";
		case SpriteFrames::LOOP_LINEAR:
		default:
			return "linear";
	}
}

Dictionary frame_summary(const Ref<SpriteFrames> &p_frames, const String &p_animation, int p_limit,
		bool &r_truncated) {
	Dictionary out;
	const int count = p_frames->get_frame_count(p_animation);
	out["frames"] = count;
	Array frames;
	const int limit = MIN(count, p_limit);
	for (int i = 0; i < limit; i++) {
		const Ref<Texture2D> texture = p_frames->get_frame_texture(p_animation, i);
		Dictionary frame;
		frame["index"] = i;
		frame["texture"] = texture.is_valid() ? String(texture->get_path()) : String();
		frame["duration"] = p_frames->get_frame_duration(p_animation, i);
		frames.push_back(frame);
	}
	out["frame_items"] = frames;
	if (count > limit) {
		out["frames_truncated"] = true;
		r_truncated = true;
	}
	return out;
}

Dictionary sprite_summary(const Ref<SpriteFrames> &p_frames, bool &r_truncated) {
	Dictionary out;
	out["path"] = p_frames.is_valid() ? String(p_frames->get_path()) : String();
	if (p_frames.is_null()) {
		out["empty"] = true;
		return out;
	}
	const Vector<String> names = p_frames->get_animation_names();
	out["animation_count"] = names.size();
	Array animations;
	const int limit = MIN(names.size(), kMaxSpriteAnimations);
	for (int i = 0; i < limit; i++) {
		const String animation = names[i];
		const int frame_count = p_frames->get_frame_count(animation);
		Dictionary item;
		item["name"] = animation;
		item["speed"] = p_frames->get_animation_speed(animation);
		item["loop"] = loop_name(p_frames->get_animation_loop_mode(animation));
		item["frame_count"] = frame_count;
		item["frames"] = frame_summary(p_frames, animation, 32, r_truncated)["frame_items"];
		if (frame_count > 32) {
			item["frames_truncated"] = true;
			r_truncated = true;
		}
		animations.push_back(item);
	}
	out["animations"] = animations;
	if (names.size() > limit) {
		out["animations_truncated"] = true;
		r_truncated = true;
	}
	return out;
}

Node *scene_root() {
#ifdef TOOLS_ENABLED
	EditorInterface *editor = EditorInterface::get_singleton();
	return editor != nullptr ? editor->get_edited_scene_root() : nullptr;
#else
	return nullptr;
#endif
}

Node *resolve_node(Node *p_root, const String &p_path) {
	if (p_root == nullptr) {
		return nullptr;
	}
	if (p_path.is_empty() || p_path == "/root") {
		return p_root;
	}
	String path = p_path;
	if (path.begins_with("/root/")) {
		path = path.trim_prefix("/root/");
	}
	if (path == p_root->get_name()) {
		return p_root;
	}
	if (path.begins_with(String(p_root->get_name()) + "/")) {
		path = path.trim_prefix(String(p_root->get_name()) + "/");
	}
	return p_root->get_node_or_null(NodePath(path));
}

Ref<Texture2D> load_texture(const String &p_path, ToolResult &r_failure) {
	if (p_path.is_empty()) {
		r_failure = invalid_params("texture is required");
		return Ref<Texture2D>();
	}
	Ref<Texture2D> texture = ResourceLoader::load(p_path, "Texture2D");
	if (texture.is_null()) {
		Dictionary data;
		data["texture"] = p_path;
		r_failure = ToolResult::failure("not_found", "texture could not be loaded", data);
	}
	return texture;
}

} // namespace

bool apply_animation_settings(SpriteFrames *p_frames, const String &p_animation, const Dictionary &p_op, ToolResult &r_failure) {
	if (p_op.has("speed")) {
		const double speed = double(p_op["speed"]);
		if (speed <= 0.0 || speed > 240.0) {
			r_failure = invalid_params("speed must be 0..240");
			return false;
		}
		p_frames->set_animation_speed(p_animation, speed);
	}
	if (p_op.has("loop")) {
		SpriteFrames::LoopMode mode;
		if (!read_loop_mode(p_op["loop"], mode)) {
			r_failure = invalid_params("loop must be none, linear, pingpong or 0..2");
			return false;
		}
		p_frames->set_animation_loop_mode(p_animation, mode);
	}
	return true;
}

ToolResult tool_sprite_frames_mutate(ToolContext &p_ctx) {
	const String path = p_ctx.args.has("path") ? String(p_ctx.args["path"]).strip_edges() : String();
	if (path.is_empty()) {
		return invalid_params("path is required");
	}
	const Array operations = p_ctx.args.has("operations") ? Array(p_ctx.args["operations"]) : Array();
	if (operations.is_empty()) {
		return invalid_params("operations must not be empty");
	}
	if (operations.size() > kMaxSpriteOperations) {
		return invalid_params("too many operations");
	}
	const bool save = p_ctx.args.has("save") ? bool(p_ctx.args["save"]) : true;
	const String node_path = p_ctx.args.has("node") ? String(p_ctx.args["node"]).strip_edges() : String();
	const String bind_animation = p_ctx.args.has("animation") ? String(p_ctx.args["animation"]).strip_edges() : String();

	Ref<SpriteFrames> frames;
	for (int i = 0; i < operations.size(); i++) {
		if (operations[i].get_type() != Variant::DICTIONARY) {
			return invalid_params("operation must be an object");
		}
		const Dictionary op = operations[i];
		const String action = op.has("action") ? String(op["action"]).strip_edges() : String();
		if (action.is_empty()) {
			return invalid_params("operation.action is required");
		}
		if (action == "create") {
			if (frames.is_valid()) {
				return invalid_params("sprite frames already exist");
			}
			if (ResourceLoader::exists(path, "SpriteFrames")) {
				return invalid_params("resource already exists; omit create to edit it");
			}
			frames.instantiate();
			continue;
		}
		if (frames.is_null()) {
			Ref<Resource> resource = ResourceLoader::load(path, "SpriteFrames");
			if (resource.is_null()) {
				Dictionary data;
				data["path"] = path;
				return ToolResult::failure("not_found", "SpriteFrames resource could not be loaded", data);
			}
			Ref<Resource> target = p_ctx.dry_run ? resource->duplicate(true) : resource;
			frames = Ref<SpriteFrames>(Object::cast_to<SpriteFrames>(target.ptr()));
			if (frames.is_null()) {
				return invalid_params("resource is not a SpriteFrames");
			}
		}

		if (action == "add_animation") {
			const String animation = op.has("animation") ? String(op["animation"]).strip_edges() : String();
			if (animation.is_empty()) {
				return invalid_params("animation is required");
			}
			if (frames->has_animation(animation)) {
				return invalid_params("animation already exists");
			}
			if (frames->get_animation_names().size() >= kMaxSpriteAnimations) {
				return invalid_params("too many animations");
			}
			frames->add_animation(animation);
			ToolResult settings_failure;
			if (!apply_animation_settings(frames.ptr(), animation, op, settings_failure)) {
				return settings_failure;
			}
		} else if (action == "remove_animation") {
			const String animation = op.has("animation") ? String(op["animation"]).strip_edges() : String();
			if (!frames->has_animation(animation)) {
				return invalid_params("animation does not exist");
			}
			frames->remove_animation(animation);
		} else if (action == "rename_animation") {
			const String animation = op.has("animation") ? String(op["animation"]).strip_edges() : String();
			const String new_name = op.has("new_name") ? String(op["new_name"]).strip_edges() : String();
			if (!frames->has_animation(animation) || new_name.is_empty() || frames->has_animation(new_name)) {
				return invalid_params("rename_animation needs an existing animation and a new unused name");
			}
			frames->rename_animation(animation, new_name);
		} else if (action == "set_animation") {
			const String animation = op.has("animation") ? String(op["animation"]).strip_edges() : String();
			if (!frames->has_animation(animation)) {
				return invalid_params("animation does not exist");
			}
			ToolResult settings_failure;
			if (!apply_animation_settings(frames.ptr(), animation, op, settings_failure)) {
				return settings_failure;
			}
		} else if (action == "add_frame" || action == "set_frame") {
			const String animation = op.has("animation") ? String(op["animation"]).strip_edges() : String();
			if (!frames->has_animation(animation)) {
				return invalid_params("animation does not exist");
			}
			Ref<Texture2D> texture;
			if (op.has("texture")) {
				ToolResult texture_failure;
				texture = load_texture(String(op["texture"]), texture_failure);
				if (texture.is_null()) {
					return texture_failure;
				}
			}
			double duration = 1.0;
			if (op.has("duration") && (!read_float_field(op, "duration", duration) || duration <= 0.0 || duration > 1000.0)) {
				return invalid_params("duration must be 0..1000");
			}
			if (action == "add_frame") {
				if (frames->get_frame_count(animation) >= kMaxSpriteFrames) {
					return invalid_params("too many frames");
				}
				if (texture.is_null()) {
					return invalid_params("add_frame needs texture");
				}
				int at = -1;
				if (op.has("at") && !read_int_field(op, "at", at)) {
					return invalid_params("at must be an integer");
				}
				frames->add_frame(animation, texture, duration, at);
			} else {
				int frame = 0;
				if (!op.has("frame") || !read_int_field(op, "frame", frame) ||
						frame < 0 || frame >= frames->get_frame_count(animation)) {
					return invalid_params("frame is out of range");
				}
				if (texture.is_null()) {
					texture = frames->get_frame_texture(animation, frame);
				}
				frames->set_frame(animation, frame, texture, duration);
			}
		} else if (action == "remove_frame") {
			const String animation = op.has("animation") ? String(op["animation"]).strip_edges() : String();
			int frame = 0;
			if (!frames->has_animation(animation) || !op.has("frame") ||
					!read_int_field(op, "frame", frame) || frame < 0 ||
					frame >= frames->get_frame_count(animation)) {
				return invalid_params("remove_frame needs an existing animation and frame");
			}
			frames->remove_frame(animation, frame);
		} else if (action == "clear_animation") {
			const String animation = op.has("animation") ? String(op["animation"]).strip_edges() : String();
			if (!frames->has_animation(animation)) {
				return invalid_params("animation does not exist");
			}
			frames->clear(animation);
		} else if (action == "clear_all") {
			frames->clear_all();
		} else {
			return invalid_params("unknown sprite frames operation");
		}
	}

	if (frames.is_null()) {
		return invalid_params("operations did not create sprite frames");
	}
	if (!p_ctx.dry_run && save) {
		const Error error = ResourceSaver::save(frames, path);
		if (error != OK) {
			Dictionary data;
			data["path"] = path;
			data["error"] = int(error);
			return ToolResult::failure("save_failed", "SpriteFrames could not be saved", data);
		}
	}

	Dictionary data;
	data["path"] = path;
	data["dry_run"] = p_ctx.dry_run;
	data["saved"] = !p_ctx.dry_run && save;
	bool truncated = false;
	data["sprite_frames"] = sprite_summary(frames, truncated);
	data["truncated"] = truncated;

	if (!node_path.is_empty()) {
		Node *root = scene_root();
		if (root == nullptr) {
			return invalid_params("node was requested but no scene is open");
		}
		Node *node = resolve_node(root, node_path);
		AnimatedSprite2D *sprite = Object::cast_to<AnimatedSprite2D>(node);
		if (sprite == nullptr) {
			Dictionary failure;
			failure["node"] = node_path;
			return invalid_params("node is not an AnimatedSprite2D", failure);
		}
		if (!bind_animation.is_empty() && !frames->has_animation(bind_animation)) {
			return invalid_params("animation does not exist on the edited SpriteFrames");
		}
		if (!p_ctx.dry_run) {
			sprite->set_sprite_frames(frames);
			if (!bind_animation.is_empty()) {
				sprite->set_animation(bind_animation);
			}
		}
		data["node"] = node_path;
		data["node_bound"] = !p_ctx.dry_run;
	}
	return ToolResult::success(data);
}

} // namespace agent
