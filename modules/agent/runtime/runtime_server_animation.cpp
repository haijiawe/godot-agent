/**************************************************************************/
/*  runtime_server_animation.cpp                                          */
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

#include "runtime/runtime_server_internal.h"

// AnimationPlayer / AnimationTree helpers and the runtime.animation handler.

namespace agent {

bool _animation_player_state(Node *p_node, Dictionary &r_state) {
	AnimationPlayer *player = Object::cast_to<AnimationPlayer>(p_node);
	if (player == nullptr) {
		return false;
	}
	LocalVector<StringName> names;
	player->get_animation_list(&names);
	Array animations;
	for (const StringName &name : names) {
		animations.push_back(String(name));
	}
	r_state["path"] = String(p_node->get_path());
	r_state["name"] = String(p_node->get_name());
	r_state["class"] = String(p_node->get_class());
	r_state["current_animation"] = String(player->get_current_animation());
	r_state["playing"] = player->is_playing();
	r_state["position"] = player->get_current_animation_position();
	r_state["length"] = player->get_current_animation_length();
	r_state["speed_scale"] = player->get_speed_scale();
	r_state["default_blend_time"] = player->get_default_blend_time();
	r_state["root_node"] = String(player->get_root_node());
	r_state["animations"] = animations;
	r_state["animation_count"] = animations.size();
	return true;
}

void _collect_animation_players(Node *p_node, Array &r_players, int &r_scanned) {
	if (p_node == nullptr || r_players.size() >= 64 || r_scanned >= 4096) {
		return;
	}
	r_scanned++;
	Dictionary state;
	if (_animation_player_state(p_node, state)) {
		r_players.push_back(state);
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_collect_animation_players(p_node->get_child(i), r_players, r_scanned);
		if (r_players.size() >= 64 || r_scanned >= 4096) {
			return;
		}
	}
}

Variant _tree_parameter_json(const Variant &p_value) {
	switch (p_value.get_type()) {
		case Variant::NIL:
		case Variant::BOOL:
		case Variant::INT:
		case Variant::FLOAT:
		case Variant::STRING:
		case Variant::ARRAY:
		case Variant::DICTIONARY:
			return p_value;
		case Variant::STRING_NAME:
		case Variant::NODE_PATH:
			return String(p_value);
		case Variant::VECTOR2: {
			const Vector2 value = p_value;
			return Array{ value.x, value.y };
		}
		case Variant::VECTOR2I: {
			const Vector2i value = p_value;
			return Array{ value.x, value.y };
		}
		case Variant::VECTOR3: {
			const Vector3 value = p_value;
			return Array{ value.x, value.y, value.z };
		}
		case Variant::VECTOR3I: {
			const Vector3i value = p_value;
			return Array{ value.x, value.y, value.z };
		}
		case Variant::COLOR: {
			const Color value = p_value;
			return String("#") + value.to_html(true);
		}
		case Variant::OBJECT: {
			Object *object = p_value;
			return object != nullptr ? Variant(String(object->get_class())) : Variant();
		}
		default:
			return String(p_value);
	}
}

bool _animation_tree_state(Node *p_node, Dictionary &r_state) {
	AnimationTree *tree = Object::cast_to<AnimationTree>(p_node);
	if (tree == nullptr) {
		return false;
	}
	r_state["path"] = String(p_node->get_path());
	r_state["name"] = String(p_node->get_name());
	r_state["class"] = String(p_node->get_class());
	r_state["active"] = tree->is_active();
	r_state["animation_player"] = String(tree->get_animation_player());
	r_state["advance_expression_base_node"] = String(tree->get_advance_expression_base_node());
	const Ref<AnimationRootNode> root = tree->get_root_animation_node();
	r_state["root_type"] = root.is_valid() ? root->get_class() : String();

	Ref<AnimationNodeStateMachine> state_machine;
	if (root.is_valid()) {
		state_machine = Ref<AnimationNodeStateMachine>(Object::cast_to<AnimationNodeStateMachine>(root.ptr()));
	}
	if (state_machine.is_valid()) {
		Array states;
		const LocalVector<StringName> names = state_machine->get_node_list();
		for (const StringName &name : names) {
			states.push_back(String(name));
		}
		r_state["states"] = states;
		r_state["state_count"] = states.size();
		r_state["transition_count"] = state_machine->get_transition_count();
		const AnimationNodeStateMachine::StateMachineType type = state_machine->get_state_machine_type();
		r_state["state_machine_type"] = type == AnimationNodeStateMachine::STATE_MACHINE_TYPE_NESTED ? "nested" : type == AnimationNodeStateMachine::STATE_MACHINE_TYPE_GROUPED ? "grouped"
																																												: "root";
		r_state["playback"] = animation_tree_playback_state(tree);
	}

	Dictionary parameters;
	bool parameters_truncated = false;
	List<PropertyInfo> properties;
	tree->get_property_list(&properties);
	for (const PropertyInfo &info : properties) {
		if (!is_animation_tree_parameter(info)) {
			continue;
		}
		if (parameters.size() >= 128) {
			parameters_truncated = true;
			break;
		}
		parameters[String(info.name)] = _tree_parameter_json(tree->get(info.name));
	}
	r_state["parameters"] = parameters;
	r_state["parameter_count"] = parameters.size();
	r_state["parameters_truncated"] = parameters_truncated;
	return true;
}

void _collect_animation_trees(Node *p_node, Array &r_trees, int &r_scanned) {
	if (p_node == nullptr || r_trees.size() >= 64 || r_scanned >= 4096) {
		return;
	}
	r_scanned++;
	Dictionary state;
	if (_animation_tree_state(p_node, state)) {
		r_trees.push_back(state);
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_collect_animation_trees(p_node->get_child(i), r_trees, r_scanned);
		if (r_trees.size() >= 64 || r_scanned >= 4096) {
			return;
		}
	}
}

Array _tree_parameter_names(AnimationTree *p_tree) {
	Array names;
	List<PropertyInfo> properties;
	p_tree->get_property_list(&properties);
	for (const PropertyInfo &info : properties) {
		if (!is_animation_tree_parameter(info)) {
			continue;
		}
		names.push_back(String(info.name));
		if (names.size() >= 64) {
			break;
		}
	}
	return names;
}

bool _tree_value_equal(const Variant &p_left, const Variant &p_right) {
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

bool GameEndpoint::_handle_animation_tree(const Dictionary &p_params, bool p_dry_run, Dictionary &r_data, String &r_code, String &r_message) {
	const String action = p_params.has("action") ? String(p_params["action"]).strip_edges().to_lower() : String("tree_state");
	if (action == "tree_state") {
		Array trees;
		int scanned = 0;
		SceneTree *tree = SceneTree::get_singleton();
		_collect_animation_trees(tree != nullptr ? tree->get_root() : nullptr, trees, scanned);
		r_data["trees"] = trees;
		r_data["tree_count"] = trees.size();
		r_data["scanned_nodes"] = scanned;
		return true;
	}
	if (action != "tree_set" && action != "tree_start" && action != "tree_travel" && action != "tree_next" && action != "tree_stop") {
		r_data["action"] = action;
		r_data["allowed"] = Array{ "tree_state", "tree_set", "tree_start", "tree_travel", "tree_next", "tree_stop" };
		r_code = "invalid_params";
		r_message = "runtime.animation has an unknown tree action";
		return false;
	}
	const String tree_path = p_params.has("tree") ? String(p_params["tree"]).strip_edges() : String();
	Node *node = _resolve_rpc_node(tree_path, r_data, r_code, r_message);
	if (node == nullptr) {
		return false;
	}
	AnimationTree *tree = Object::cast_to<AnimationTree>(node);
	if (tree == nullptr) {
		r_data["tree"] = tree_path;
		r_data["expected"] = "AnimationTree";
		r_code = "invalid_params";
		r_message = "node is not an AnimationTree";
		return false;
	}
	Dictionary before;
	_animation_tree_state(node, before);
	r_data["tree"] = tree_path;
	r_data["before"] = before;

	if (action == "tree_set") {
		const bool has_active = p_params.has("active");
		const bool has_parameters = p_params.has("parameters");
		if (!has_active && !has_parameters) {
			r_code = "precondition_failed";
			r_message = "tree_set needs active or parameters";
			return false;
		}
		Dictionary requested;
		if (has_parameters) {
			if (p_params["parameters"].get_type() != Variant::DICTIONARY || Dictionary(p_params["parameters"]).is_empty()) {
				r_code = "invalid_params";
				r_message = "parameters must be a non-empty object";
				return false;
			}
			requested = p_params["parameters"];
		}
		Vector<String> names;
		Vector<Variant> old_values;
		Vector<Variant> new_values;
		bool changed = false;
		for (const KeyValue<Variant, Variant> &kv : requested) {
			if (kv.key.get_type() != Variant::STRING) {
				r_code = "invalid_params";
				r_message = "parameter names must be strings";
				return false;
			}
			const String requested_name = String(kv.key);
			String full_name;
			PropertyInfo info;
			if (!find_animation_tree_parameter(tree, requested_name, full_name, info)) {
				r_data["parameter"] = requested_name;
				r_data["available"] = _tree_parameter_names(tree);
				r_code = "not_found";
				r_message = "unknown or read-only AnimationTree parameter";
				return false;
			}
			Variant converted;
			String expected;
			String got;
			String coerce_code;
			if (!resource_value::coerce(kv.value, info, host->get_resource_store(), run_id, converted, expected, got, coerce_code)) {
				r_data["parameter"] = full_name;
				r_data["expected"] = expected;
				r_data["got"] = got;
				r_code = coerce_code.is_empty() ? String("invalid_params") : coerce_code;
				r_message = "AnimationTree parameter value is invalid";
				return false;
			}
			const Variant current = tree->get(full_name);
			if (!_tree_value_equal(current, converted)) {
				changed = true;
			}
			names.push_back(full_name);
			old_values.push_back(current);
			new_values.push_back(converted);
		}
		const bool active_before = tree->is_active();
		const bool active = has_active ? bool(p_params["active"]) : active_before;
		if (has_active && active != active_before) {
			changed = true;
		}
		if (p_dry_run) {
			r_data["would_set"] = true;
			r_data["changed"] = changed;
			r_data["active"] = active;
			r_data["applied"] = false;
			return true;
		}
		for (int i = 0; i < names.size(); i++) {
			tree->set(names[i], new_values[i]);
			const Variant current = tree->get(names[i]);
			if (!_tree_value_equal(current, new_values[i])) {
				for (int j = 0; j < i; j++) {
					tree->set(names[j], old_values[j]);
				}
				r_data["parameter"] = names[i];
				r_data["rolled_back"] = true;
				r_code = "internal";
				r_message = "AnimationTree parameter could not be applied";
				return false;
			}
		}
		if (has_active) {
			tree->set_active(active);
			if (tree->is_active() != active) {
				for (int i = 0; i < names.size(); i++) {
					tree->set(names[i], old_values[i]);
				}
				tree->set_active(active_before);
				r_data["rolled_back"] = true;
				r_code = "internal";
				r_message = "AnimationTree active state could not be applied";
				return false;
			}
		}
		Dictionary after;
		_animation_tree_state(node, after);
		r_data["after"] = after;
		r_data["changed"] = changed;
		r_data["applied"] = true;
		return true;
	}

	Ref<AnimationNodeStateMachine> state_machine;
	const Ref<AnimationRootNode> root = tree->get_root_animation_node();
	if (root.is_valid()) {
		state_machine = Ref<AnimationNodeStateMachine>(Object::cast_to<AnimationNodeStateMachine>(root.ptr()));
	}
	if (state_machine.is_null()) {
		r_code = "precondition_failed";
		r_message = "AnimationTree root is not an AnimationNodeStateMachine";
		return false;
	}
	const Ref<AnimationNodeStateMachinePlayback> playback = tree->get("parameters/playback");
	if (playback.is_null()) {
		r_code = "precondition_failed";
		r_message = "AnimationTree state machine playback is unavailable";
		return false;
	}
	if (!tree->is_active()) {
		r_data["parameter"] = "active";
		r_data["fix"] = "call runtime.animation with action=tree_set and active=true first";
		r_code = "precondition_failed";
		r_message = "AnimationTree must be active for state machine control";
		return false;
	}

	const String current_before = String(playback->get_current_node());
	StringName requested_state;
	bool reset = true;
	bool reset_on_teleport = true;
	if (action == "tree_start" || action == "tree_travel") {
		const String state = p_params.has("state") ? String(p_params["state"]).strip_edges() : String();
		if (state.is_empty()) {
			r_code = "precondition_failed";
			r_message = "runtime.animation action=" + action + " needs state";
			return false;
		}
		requested_state = StringName(state);
		if (!state_machine->has_node(requested_state)) {
			r_data["state"] = state;
			Array available;
			const LocalVector<StringName> names = state_machine->get_node_list();
			for (const StringName &name : names) {
				available.push_back(String(name));
			}
			r_data["available"] = available;
			r_code = "not_found";
			r_message = "state was not found in the AnimationTree state machine";
			return false;
		}
		if (action == "tree_start" && p_params.has("reset")) {
			reset = bool(p_params["reset"]);
		}
		if (action == "tree_travel" && p_params.has("reset_on_teleport")) {
			reset_on_teleport = bool(p_params["reset_on_teleport"]);
		}
	}

	if (p_dry_run) {
		r_data["current_before"] = current_before;
		r_data["applied"] = false;
		if (action == "tree_start") {
			r_data["state"] = String(requested_state);
			r_data["reset"] = reset;
			r_data["would_start"] = true;
		} else if (action == "tree_travel") {
			r_data["state"] = String(requested_state);
			r_data["reset_on_teleport"] = reset_on_teleport;
			r_data["would_travel"] = true;
		} else if (action == "tree_next") {
			r_data["would_next"] = true;
		} else {
			r_data["would_stop"] = true;
		}
		return true;
	}

	if (action == "tree_start") {
		playback->start(requested_state, reset);
	} else if (action == "tree_travel") {
		playback->travel(requested_state, reset_on_teleport);
	} else if (action == "tree_next") {
		playback->next();
	} else {
		playback->stop();
	}
	tree->advance(0.0);

	Dictionary after;
	_animation_tree_state(node, after);
	r_data["after"] = after;
	r_data["current_before"] = current_before;
	r_data["applied"] = true;
	if (action == "tree_start") {
		r_data["state"] = String(requested_state);
		r_data["reset"] = reset;
		r_data["started"] = true;
	} else if (action == "tree_travel") {
		r_data["state"] = String(requested_state);
		r_data["reset_on_teleport"] = reset_on_teleport;
		r_data["traveled"] = true;
	} else if (action == "tree_next") {
		r_data["stepped"] = true;
	} else {
		r_data["stopped"] = true;
	}
	return true;
}

bool GameEndpoint::_handle_animation(const Dictionary &p_params, bool p_dry_run, Dictionary &r_data, String &r_code, String &r_message) {
	const String action = p_params.has("action") ? String(p_params["action"]).strip_edges().to_lower() : String("state");
	if (action == "tree_state" || action.begins_with("tree_")) {
		return _handle_animation_tree(p_params, p_dry_run, r_data, r_code, r_message);
	}
	if (action == "state") {
		Array players;
		int scanned = 0;
		SceneTree *tree = SceneTree::get_singleton();
		_collect_animation_players(tree != nullptr ? tree->get_root() : nullptr, players, scanned);
		r_data["players"] = players;
		r_data["player_count"] = players.size();
		r_data["scanned_nodes"] = scanned;
		return true;
	}
	if (action != "play" && action != "seek" && action != "stop" && action != "queue") {
		r_data["action"] = action;
		r_data["allowed"] = Array{ "state", "play", "seek", "stop", "queue" };
		r_code = "invalid_params";
		r_message = "runtime.animation has an unknown action";
		return false;
	}
	const String player_path = p_params.has("player") ? String(p_params["player"]).strip_edges() : String();
	Node *node = _resolve_rpc_node(player_path, r_data, r_code, r_message);
	if (node == nullptr) {
		return false;
	}
	AnimationPlayer *player = Object::cast_to<AnimationPlayer>(node);
	if (player == nullptr) {
		r_data["player"] = player_path;
		r_data["expected"] = "AnimationPlayer";
		r_code = "invalid_params";
		r_message = "node is not an AnimationPlayer";
		return false;
	}
	Dictionary before;
	_animation_player_state(node, before);
	r_data["player"] = player_path;
	r_data["before"] = before;
	const String animation = p_params.has("animation") ? String(p_params["animation"]).strip_edges() : String();
	if ((action == "play" || action == "queue") && animation.is_empty()) {
		r_code = "precondition_failed";
		r_message = "runtime.animation action=" + action + " needs animation";
		return false;
	}
	if ((action == "play" || action == "queue") && !player->has_animation(StringName(animation))) {
		r_data["animation"] = animation;
		r_data["available"] = before.get("animations", Array());
		r_code = "not_found";
		r_message = "animation does not exist";
		return false;
	}
	if (p_dry_run) {
		r_data[String("would_") + action] = true;
		r_data["applied"] = false;
		return true;
	}
	if (action == "play") {
		const double blend = p_params.has("blend") ? double(p_params["blend"]) : 0.0;
		const double speed = p_params.has("speed") ? double(p_params["speed"]) : 1.0;
		const bool from_end = p_params.has("from_end") ? bool(p_params["from_end"]) : false;
		player->play(StringName(animation), blend, speed, from_end);
	} else if (action == "seek") {
		const double position = p_params.has("position") ? double(p_params["position"]) : 0.0;
		player->seek(position, true);
	} else if (action == "stop") {
		player->stop(p_params.has("keep_state") ? bool(p_params["keep_state"]) : false);
	} else if (action == "queue") {
		player->queue(StringName(animation));
	}
	Dictionary after;
	_animation_player_state(node, after);
	r_data["after"] = after;
	r_data["applied"] = true;
	return true;
}

void GameEndpoint::_m_runtime_animation(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	(void)p_method;
	Dictionary data;
	String code = "ok";
	String message;
	const bool dry_run = p_params.has("dry_run") ? bool(p_params["dry_run"]) : false;
	if (_handle_animation(p_params, dry_run, data, code, message)) {
		r_response["ok"] = true;
		r_response["data"] = data;
	} else {
		r_response["ok"] = false;
		r_response["code"] = code;
		r_response["message"] = message;
		r_response["data"] = data;
	}
}

} // namespace agent
