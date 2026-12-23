/**************************************************************************/
/*  animation_tools_mutate.cpp                                            */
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
		dry_data["node"] = scene_node_logical_path(player_ref.scene_root, player_ref.node);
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
		data["node"] = scene_node_logical_path(player_ref.scene_root, player_ref.node);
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
	data["node"] = scene_node_logical_path(player_ref.scene_root, player_ref.node);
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

} // namespace agent
