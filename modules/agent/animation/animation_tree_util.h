#pragma once

#include "core/object/object.h"
#include "core/variant/dictionary.h"

class AnimationTree;

namespace agent {

Dictionary animation_tree_playback_state(AnimationTree *p_tree);
bool is_animation_tree_parameter(const PropertyInfo &p_info);
bool find_animation_tree_parameter(AnimationTree *p_tree, const String &p_name, String &r_full_name, PropertyInfo &r_info);

} // namespace agent