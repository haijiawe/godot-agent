/**************************************************************************/
/*  animation_tools_tree.cpp                                              */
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
			Vector<StringName> forms;
			Vector<StringName> tos;
			Vector<Ref<AnimationNodeStateMachineTransition>> transitions;
			const int count = after->get_transition_count();
			for (int i = 0; i < count; i++) {
				forms.push_back(after->get_transition_from(i));
				tos.push_back(after->get_transition_to(i));
				transitions.push_back(after->get_transition(i));
			}
			for (int i = 0; i < count; i++) {
				after->remove_transition_by_index(0);
			}
			for (int i = 0; i < count; i++) {
				const StringName from = i == index ? StringName(new_from) : forms[i];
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

	data["node"] = scene_node_logical_path(tree_ref.scene_root, tree);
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
			if (!find_animation_tree_parameter(tree, requested_name, full_name, info)) {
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
