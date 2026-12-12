#include "video/video_tools.h"

#include "agent_host.h"
#include "core/io/resource_loader.h"
#include "scene/gui/video_stream_player.h"
#include "scene/main/node.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#endif

namespace agent {

namespace {

#ifdef TOOLS_ENABLED

Node *_find_video_node(Node *p_root, const String &p_path) {
	if (p_root == nullptr) {
		return nullptr;
	}
	Vector<Node *> stack;
	stack.push_back(p_root);
	while (!stack.is_empty()) {
		Node *node = stack[stack.size() - 1];
		stack.remove_at(stack.size() - 1);
		if (Object::cast_to<VideoStreamPlayer>(node) != nullptr) {
			if (p_path.is_empty() || String(p_root->get_path_to(node)) == p_path) {
				return node;
			}
		}
		const int child_count = node->get_child_count();
		for (int i = child_count - 1; i >= 0; i--) {
			stack.push_back(node->get_child(i));
		}
	}
	return nullptr;
}

Dictionary _describe(VideoStreamPlayer *p_player, Node *p_root) {
	Dictionary row;
	row["node_path"] = String(p_root->get_path_to(p_player));
	Ref<VideoStream> stream = p_player->get_stream();
	row["stream"] = stream.is_valid() ? stream->get_path() : String();
	row["stream_valid"] = stream.is_valid();
	row["autoplay"] = p_player->has_autoplay();
	row["loop"] = p_player->has_loop();
	row["volume"] = p_player->get_volume();
	row["volume_db"] = p_player->get_volume_db();
	row["paused"] = p_player->is_paused();
	row["playing"] = p_player->is_playing();
	row["bus"] = String(p_player->get_bus());
	row["expand"] = p_player->has_expand();
	row["speed_scale"] = p_player->get_speed_scale();
	row["stream_position"] = p_player->get_stream_position();
	return row;
}

#endif

} // namespace

ToolResult tool_video_query(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (!p_ctx.host->is_editor()) {
		return ToolResult::failure("unsupported", "video.query is only available in the editor process");
	}
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor == nullptr) {
		return ToolResult::failure("precondition_failed", "the editor interface is not ready");
	}
	Node *root = editor->get_edited_scene_root();
	if (root == nullptr) {
		return ToolResult::failure("precondition_failed", "open a scene before reading video players");
	}
	const String node_path = p_ctx.args.has("node") ? String(p_ctx.args["node"]).strip_edges() : String();
	VideoStreamPlayer *player = Object::cast_to<VideoStreamPlayer>(_find_video_node(root, node_path));
	Dictionary data;
	if (player == nullptr) {
		Array found;
		Vector<Node *> stack;
		stack.push_back(root);
		while (!stack.is_empty()) {
			Node *node = stack[stack.size() - 1];
			stack.remove_at(stack.size() - 1);
			if (VideoStreamPlayer *any = Object::cast_to<VideoStreamPlayer>(node)) {
				found.push_back(String(root->get_path_to(any)));
			}
			for (int i = node->get_child_count() - 1; i >= 0; i--) {
				stack.push_back(node->get_child(i));
			}
		}
		data["video_players"] = found;
		data["node"] = node_path;
		data["reason"] = "not_found";
		ToolResult result = ToolResult::failure("not_found", "no VideoStreamPlayer matched", data);
		result.data["video_players"] = found;
		return result;
	}
	data = _describe(player, root);
	data["scene"] = String(root->get_scene_file_path());
	return ToolResult::success(data);
#else
	(void)p_ctx;
	return ToolResult::failure("unsupported", "video.query is only available in an editor build");
#endif
}

ToolResult tool_video_mutate(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (!p_ctx.host->is_editor()) {
		return ToolResult::failure("unsupported", "video.mutate is only available in the editor process");
	}
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor == nullptr) {
		return ToolResult::failure("precondition_failed", "the editor interface is not ready");
	}
	Node *root = editor->get_edited_scene_root();
	if (root == nullptr) {
		return ToolResult::failure("precondition_failed", "open a scene before editing video players");
	}
	const String node_path = p_ctx.args.has("node") ? String(p_ctx.args["node"]).strip_edges() : String();
	VideoStreamPlayer *player = Object::cast_to<VideoStreamPlayer>(_find_video_node(root, node_path));
	Dictionary data;
	if (player == nullptr) {
		data["node"] = node_path;
		data["reason"] = "not_found";
		return ToolResult::failure("not_found", "no VideoStreamPlayer matched; create one with ui.layout or scene.mutate", data);
	}
	Dictionary before = _describe(player, root);
	Array changed;

	if (p_ctx.args.has("stream")) {
		const String stream_path = String(p_ctx.args["stream"]).strip_edges();
		if (stream_path.is_empty()) {
			player->set_stream(Ref<VideoStream>());
			changed.push_back("stream");
		} else {
			Ref<Resource> loaded = ResourceLoader::load(stream_path);
			if (loaded.is_null() || !loaded->is_class("VideoStream")) {
				data["stream"] = stream_path;
				data["reason"] = "not_a_video_stream";
				return ToolResult::failure("invalid_params", "stream must point at a VideoStream resource", data);
			}
			player->set_stream(Ref<VideoStream>(loaded));
			changed.push_back("stream");
		}
	}
	if (p_ctx.args.has("autoplay")) {
		player->set_autoplay(bool(p_ctx.args["autoplay"]));
		changed.push_back("autoplay");
	}
	if (p_ctx.args.has("loop")) {
		player->set_loop(bool(p_ctx.args["loop"]));
		changed.push_back("loop");
	}
	if (p_ctx.args.has("volume")) {
		player->set_volume(CLAMP(float(p_ctx.args["volume"]), 0.0f, 1.0f));
		changed.push_back("volume");
	}
	if (p_ctx.args.has("paused")) {
		player->set_paused(bool(p_ctx.args["paused"]));
		changed.push_back("paused");
	}
	if (p_ctx.args.has("speed_scale")) {
		player->set_speed_scale(float(p_ctx.args["speed_scale"]));
		changed.push_back("speed_scale");
	}
	if (p_ctx.args.has("expand")) {
		player->set_expand(bool(p_ctx.args["expand"]));
		changed.push_back("expand");
	}
	if (p_ctx.args.has("bus")) {
		player->set_bus(String(p_ctx.args["bus"]));
		changed.push_back("bus");
	}

	data["before"] = before;
	data["after"] = _describe(player, root);
	data["changed"] = changed;
	return ToolResult::success(data);
#else
	(void)p_ctx;
	return ToolResult::failure("unsupported", "video.mutate is only available in an editor build");
#endif
}

} // namespace agent
