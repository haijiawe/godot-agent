#include "animation/animation_tree_util.h"

#include "scene/animation/animation_node_state_machine.h"
#include "scene/animation/animation_tree.h"

namespace agent {

Dictionary animation_tree_playback_state(AnimationTree *p_tree) {
	Dictionary out;
	if (p_tree == nullptr) {
		return out;
	}
	const Ref<AnimationNodeStateMachinePlayback> playback = p_tree->get("parameters/playback");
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

bool is_animation_tree_parameter(const PropertyInfo &p_info) {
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
		case Variant::VECTOR2I:
		case Variant::VECTOR3:
		case Variant::VECTOR3I:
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

bool find_animation_tree_parameter(AnimationTree *p_tree, const String &p_name, String &r_full_name, PropertyInfo &r_info) {
	if (p_tree == nullptr) {
		return false;
	}
	const String requested = p_name.strip_edges();
	r_full_name = requested.begins_with("parameters/") ? requested : "parameters/" + requested;
	List<PropertyInfo> properties;
	p_tree->get_property_list(&properties);
	for (const PropertyInfo &info : properties) {
		if (info.name == StringName(r_full_name) && is_animation_tree_parameter(info)) {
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
			if (!is_animation_tree_parameter(info)) {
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
				if (info.name == StringName(match) && is_animation_tree_parameter(info)) {
					r_info = info;
					return true;
				}
			}
		}
	}
	return false;
}

} // namespace agent