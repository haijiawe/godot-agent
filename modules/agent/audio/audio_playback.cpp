#include "audio/audio_tools.h"

#include "agent_host.h"
#include "core/object/object.h"
#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#endif
#include "scene/2d/audio_stream_player_2d.h"
#include "scene/3d/audio_stream_player_3d.h"
#include "scene/audio/audio_stream_player.h"
#include "scene/main/node.h"
#include "scene/resources/audio/audio_stream.h"

namespace agent {

namespace {

constexpr int AUDIO_MAX_PLAYERS = 128;
constexpr int64_t AUDIO_MAX_POSITION_MS = 86400000;

struct AudioPlayerRef {
	Node *node = nullptr;
	AudioStreamPlayer *player = nullptr;
	AudioStreamPlayer2D *player_2d = nullptr;
	AudioStreamPlayer3D *player_3d = nullptr;
};

static String player_logical_path(Node *p_root, Node *p_node) {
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

static Ref<AudioStream> player_stream(const AudioPlayerRef &p_ref) {
	if (p_ref.player != nullptr) {
		return p_ref.player->get_stream();
	}
	if (p_ref.player_2d != nullptr) {
		return p_ref.player_2d->get_stream();
	}
	if (p_ref.player_3d != nullptr) {
		return p_ref.player_3d->get_stream();
	}
	return Ref<AudioStream>();
}

static bool player_is_playing(const AudioPlayerRef &p_ref) {
	if (p_ref.player != nullptr) {
		return p_ref.player->is_playing();
	}
	if (p_ref.player_2d != nullptr) {
		return p_ref.player_2d->is_playing();
	}
	if (p_ref.player_3d != nullptr) {
		return p_ref.player_3d->is_playing();
	}
	return false;
}

static bool player_is_paused(const AudioPlayerRef &p_ref) {
	if (p_ref.player != nullptr) {
		return p_ref.player->get_stream_paused();
	}
	if (p_ref.player_2d != nullptr) {
		return p_ref.player_2d->get_stream_paused();
	}
	if (p_ref.player_3d != nullptr) {
		return p_ref.player_3d->get_stream_paused();
	}
	return false;
}

static double player_position(const AudioPlayerRef &p_ref) {
	if (p_ref.player != nullptr) {
		return p_ref.player->get_playback_position();
	}
	if (p_ref.player_2d != nullptr) {
		return p_ref.player_2d->get_playback_position();
	}
	if (p_ref.player_3d != nullptr) {
		return p_ref.player_3d->get_playback_position();
	}
	return 0.0;
}

static float player_volume_db(const AudioPlayerRef &p_ref) {
	if (p_ref.player != nullptr) {
		return p_ref.player->get_volume_db();
	}
	if (p_ref.player_2d != nullptr) {
		return p_ref.player_2d->get_volume_db();
	}
	if (p_ref.player_3d != nullptr) {
		return p_ref.player_3d->get_volume_db();
	}
	return 0.0f;
}

static float player_pitch_scale(const AudioPlayerRef &p_ref) {
	if (p_ref.player != nullptr) {
		return p_ref.player->get_pitch_scale();
	}
	if (p_ref.player_2d != nullptr) {
		return p_ref.player_2d->get_pitch_scale();
	}
	if (p_ref.player_3d != nullptr) {
		return p_ref.player_3d->get_pitch_scale();
	}
	return 1.0f;
}

static String player_bus(const AudioPlayerRef &p_ref) {
	if (p_ref.player != nullptr) {
		return String(p_ref.player->get_bus());
	}
	if (p_ref.player_2d != nullptr) {
		return String(p_ref.player_2d->get_bus());
	}
	if (p_ref.player_3d != nullptr) {
		return String(p_ref.player_3d->get_bus());
	}
	return String();
}

static Dictionary player_snapshot(Node *p_root, const AudioPlayerRef &p_ref) {
	Dictionary data;
	data["node"] = player_logical_path(p_root, p_ref.node);
	data["class"] = p_ref.node != nullptr ? String(p_ref.node->get_class()) : String();
	const Ref<AudioStream> stream = player_stream(p_ref);
	data["stream"] = stream.is_valid() ? stream->get_path() : String();
	data["stream_type"] = stream.is_valid() ? String(stream->get_class()) : String();
	data["stream_length"] = stream.is_valid() ? stream->get_length() : 0.0;
	const double position = player_position(p_ref);
	data["playing"] = player_is_playing(p_ref);
	data["paused"] = player_is_paused(p_ref);
	data["position"] = position;
	data["position_ms"] = int64_t(position * 1000.0 + 0.5);
	data["volume_db"] = player_volume_db(p_ref);
	data["pitch_scale"] = player_pitch_scale(p_ref);
	data["bus"] = player_bus(p_ref);
	return data;
}

static void collect_players_recursive(Node *p_node, Node *p_root, Array &r_players, bool &r_truncated) {
	if (p_node == nullptr) {
		return;
	}
	AudioPlayerRef ref;
	ref.node = p_node;
	ref.player = Object::cast_to<AudioStreamPlayer>(p_node);
	ref.player_2d = Object::cast_to<AudioStreamPlayer2D>(p_node);
	ref.player_3d = Object::cast_to<AudioStreamPlayer3D>(p_node);
	if (ref.player != nullptr || ref.player_2d != nullptr || ref.player_3d != nullptr) {
		if (r_players.size() >= AUDIO_MAX_PLAYERS) {
			r_truncated = true;
			return;
		}
		r_players.push_back(player_snapshot(p_root, ref));
	}
	const int child_count = p_node->get_child_count();
	for (int i = 0; i < child_count; i++) {
		if (r_truncated) {
			return;
		}
		collect_players_recursive(p_node->get_child(i), p_root, r_players, r_truncated);
	}
}

static bool read_int_arg(const Dictionary &p_args, const String &p_name, int64_t &r_value) {
	if (!p_args.has(p_name)) {
		return false;
	}
	const Variant value = p_args[p_name];
	if (value.get_type() != Variant::INT) {
		return false;
	}
	r_value = int64_t(value);
	return true;
}

static ToolResult playback_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

static bool parse_audio_player(ToolContext &p_ctx, AudioPlayerRef &r_ref, Node *&r_root, ToolResult &r_failure) {
#ifdef TOOLS_ENABLED
	EditorInterface *editor = EditorInterface::get_singleton();
	if (!p_ctx.host->is_editor() || editor == nullptr) {
		r_failure = playback_failure("precondition_failed", "audio playback tools are only available in the editor process");
		return false;
	}
	r_root = editor->get_edited_scene_root();
	if (r_root == nullptr) {
		Dictionary data;
		data["fix"] = "open a scene in the editor before controlling audio playback";
		r_failure = playback_failure("precondition_failed", "there is no edited scene", data);
		return false;
	}
	if (!p_ctx.args.has("node") || p_ctx.args["node"].get_type() != Variant::STRING) {
		r_failure = playback_failure("invalid_params", "node must be a logical node path string");
		return false;
	}
	const String path = String(p_ctx.args["node"]);
	Node *node = resolve_scene_node(r_root, path);
	if (node == nullptr) {
		Dictionary data;
		data["path"] = path;
		data["param"] = "node";
		data["fix"] = "use a logical path such as /root/Main/Music";
		r_failure = playback_failure("not_found", "node was not found in the edited scene", data);
		return false;
	}
	r_ref.node = node;
	r_ref.player = Object::cast_to<AudioStreamPlayer>(node);
	r_ref.player_2d = Object::cast_to<AudioStreamPlayer2D>(node);
	r_ref.player_3d = Object::cast_to<AudioStreamPlayer3D>(node);
	if (r_ref.player == nullptr && r_ref.player_2d == nullptr && r_ref.player_3d == nullptr) {
		Dictionary data;
		data["path"] = player_logical_path(r_root, node);
		data["expected"] = "AudioStreamPlayer, AudioStreamPlayer2D or AudioStreamPlayer3D";
		data["got"] = node->get_class();
		r_failure = playback_failure("invalid_params", "node is not an audio stream player", data);
		return false;
	}
	return true;
#else
	(void)p_ctx;
	(void)r_ref;
	(void)r_root;
	r_failure = playback_failure("unsupported", "audio playback tools require the editor build");
	return false;
#endif
}

} // namespace

bool audio_collect_players(ToolContext &p_ctx, Array &r_players, bool &r_truncated, ToolResult &r_failure) {
#ifdef TOOLS_ENABLED
	EditorInterface *editor = EditorInterface::get_singleton();
	if (!p_ctx.host->is_editor() || editor == nullptr) {
		r_failure = playback_failure("precondition_failed", "audio player queries are only available in the editor process");
		return false;
	}
	Node *root = editor->get_edited_scene_root();
	if (root == nullptr) {
		Dictionary data;
		data["fix"] = "open a scene in the editor to list audio players";
		r_failure = playback_failure("precondition_failed", "there is no edited scene", data);
		return false;
	}
	r_truncated = false;
	collect_players_recursive(root, root, r_players, r_truncated);
	return true;
#else
	(void)p_ctx;
	(void)r_players;
	(void)r_truncated;
	r_failure = playback_failure("unsupported", "audio player queries require the editor build");
	return false;
#endif
}

ToolResult tool_audio_playback(ToolContext &p_ctx) {
	AudioPlayerRef ref;
	Node *root = nullptr;
	ToolResult failure;
	if (!parse_audio_player(p_ctx, ref, root, failure)) {
		return failure;
	}
	if (!p_ctx.args.has("action") || p_ctx.args["action"].get_type() != Variant::STRING) {
		return playback_failure("invalid_params", "action must be a string");
	}
	const String action = String(p_ctx.args["action"]).strip_edges();
	if (action != "play" && action != "seek" && action != "stop") {
		Dictionary data;
		Array allowed;
		allowed.push_back("play");
		allowed.push_back("seek");
		allowed.push_back("stop");
		data["param"] = "action";
		data["allowed"] = allowed;
		return playback_failure("invalid_params", "action must be play, seek or stop", data);
	}

	int64_t position_ms = 0;
	if (p_ctx.args.has("position_ms")) {
		if (!read_int_arg(p_ctx.args, "position_ms", position_ms)) {
			Dictionary data;
			data["param"] = "position_ms";
			data["expected"] = "int";
			data["got"] = Variant::get_type_name(p_ctx.args["position_ms"].get_type());
			return playback_failure("invalid_params", "position_ms must be an int", data);
		}
	}
	if (position_ms < 0 || position_ms > AUDIO_MAX_POSITION_MS) {
		Dictionary data;
		data["param"] = "position_ms";
		data["min"] = 0;
		data["max"] = AUDIO_MAX_POSITION_MS;
		data["got"] = position_ms;
		return playback_failure("invalid_params", "position_ms is out of range", data);
	}
	if (action == "seek" && !p_ctx.args.has("position_ms")) {
		Dictionary data;
		data["param"] = "position_ms";
		data["fix"] = "seek needs an explicit position_ms";
		return playback_failure("invalid_params", "seek requires position_ms", data);
	}
	if ((action == "play" || action == "seek") && player_stream(ref).is_null()) {
		Dictionary data;
		data["node"] = player_logical_path(root, ref.node);
		data["fix"] = "assign an AudioStream to the player before starting playback";
		return playback_failure("precondition_failed", "the audio player has no stream", data);
	}

	Dictionary before = player_snapshot(root, ref);
	if (p_ctx.dry_run) {
		before["action"] = action;
		before["changed"] = false;
		before["dry_run"] = true;
		before["undo_recorded"] = false;
		before["would_play"] = action == "play";
		before["would_seek"] = action == "seek";
		before["would_stop"] = action == "stop";
		before["requested_position_ms"] = position_ms;
		return ToolResult::success(before);
	}

	const double position_seconds = double(position_ms) / 1000.0;
	if (action == "play") {
		if (ref.player != nullptr) {
			ref.player->play(float(position_seconds));
		} else if (ref.player_2d != nullptr) {
			ref.player_2d->play(float(position_seconds));
		} else if (ref.player_3d != nullptr) {
			ref.player_3d->play(float(position_seconds));
		}
	} else if (action == "seek") {
		if (ref.player != nullptr) {
			ref.player->seek(float(position_seconds));
		} else if (ref.player_2d != nullptr) {
			ref.player_2d->seek(float(position_seconds));
		} else if (ref.player_3d != nullptr) {
			ref.player_3d->seek(float(position_seconds));
		}
	} else {
		if (ref.player != nullptr) {
			ref.player->stop();
		} else if (ref.player_2d != nullptr) {
			ref.player_2d->stop();
		} else if (ref.player_3d != nullptr) {
			ref.player_3d->stop();
		}
	}

	Dictionary data = player_snapshot(root, ref);
	data["action"] = action;
	data["changed"] = true;
	data["dry_run"] = false;
	data["undo_recorded"] = false;
	data["applied"] = true;
	data["requested_position_ms"] = position_ms;
	return ToolResult::success(data);
}

} // namespace agent
