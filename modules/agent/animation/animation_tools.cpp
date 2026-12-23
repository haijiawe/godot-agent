/**************************************************************************/
/*  animation_tools.cpp                                                   */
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

#include "animation/animation_tools_internal.h"

namespace agent {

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
	data["node"] = scene_node_logical_path(player_ref.scene_root, player_ref.node);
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

} // namespace agent
