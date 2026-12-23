/**************************************************************************/
/*  runtime_server_internal.h                                             */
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

#pragma once

// Shared declarations for the runtime_server*.cpp split. Every handler file includes this
// header so the include set stays in one place; nothing here is part of the module API.
#include "agent_host.h"
#include "animation/animation_tree_util.h"
#include "resource/resource_value.h"
#include "runtime/runtime_server.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/core_bind.h"
#include "core/input/input.h"
#include "core/input/input_event.h"
#include "core/input/input_map.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/io/json.h"
#include "core/io/resource_loader.h"
#include "core/math/math_funcs.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/script_language.h"
#include "core/object/worker_thread_pool.h"
#include "core/os/keyboard.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/poll_wait.h"
#include "core/templates/hash_set.h"
#include "core/templates/local_vector.h"
#include "core/variant/callable.h"
#include "main/performance.h"
#include "scene/2d/audio_stream_player_2d.h"
#include "scene/3d/audio_stream_player_3d.h"
#include "scene/3d/camera_3d.h"
#include "scene/3d/physics/collision_object_3d.h"
#include "scene/animation/animation_node_state_machine.h"
#include "scene/animation/animation_player.h"
#include "scene/animation/animation_tree.h"
#include "scene/audio/audio_stream_player.h"
#include "scene/gui/base_button.h"
#include "scene/gui/control.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/scroll_bar.h"
#include "scene/gui/scroll_container.h"
#include "scene/gui/subviewport_container.h"
#include "scene/gui/text_edit.h"
#include "scene/main/multiplayer_api.h"
#include "scene/main/multiplayer_peer.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/viewport.h"
#include "scene/main/window.h"
#include "scene/resources/3d/world_3d.h"
#include "scene/resources/audio/audio_stream.h"
#include "servers/audio/audio_server.h"
#include "servers/display/display_server.h"
#include "servers/physics_3d/direct_states/physics_direct_space_state_3d.h"
#include "servers/physics_3d/queries/physics_ray_query_parameters_3d.h"
#include "servers/rendering/rendering_server.h"
#include "servers/xr/xr_interface.h"
#include "servers/xr/xr_server.h"

#include <cstdio>
#include <cstring>

namespace agent {

constexpr int64_t MAX_RUNTIME_REQUEST_BYTES = 4 * 1024 * 1024;
constexpr int64_t MAX_RUNTIME_OUTGOING_BYTES = 64 * 1024 * 1024;
constexpr int64_t OUTGOING_COMPACT_THRESHOLD = 64 * 1024;
constexpr int PROFILE_HISTORY_LIMIT = 240;

// Shapes the { ok, data, code, message } envelope shared by the per-method handlers.
inline void _runtime_set_result(Dictionary &r_response, bool p_ok, const Dictionary &p_data, const String &p_code, const String &p_message) {
	if (p_ok) {
		r_response["ok"] = true;
		r_response["data"] = p_data;
	} else {
		r_response["ok"] = false;
		r_response["code"] = p_code;
		r_response["message"] = p_message;
		r_response["data"] = p_data;
	}
}

// Per-domain helpers that used to live in runtime_server.cpp anonymous namespace.
void _dispose_script_instance(Object *p_instance);
bool _mouse_button_from_string(const String &p_text, MouseButton &r_button);
bool _read_vec2_numbers(const Array &p_array, Vector2 &r_out);
bool _read_position(const Array &p_array, const Size2 &p_viewport, Vector2 &r_out);
bool _read_relative(const Array &p_array, Vector2 &r_out);
bool _is_headless();
Ref<MultiplayerPeer> _make_multiplayer_peer(const String &p_transport, String &r_code, String &r_message);
SubViewport *_single_subviewport_child(SubViewportContainer *p_container, int &r_matches);
MouseButtonMask _mask_for_button(MouseButton p_button);
bool _joy_button_from_string(const String &p_text, JoyButton &r_button);
bool _joy_axis_from_string(const String &p_text, JoyAxis &r_axis);
String _control_text(Control *p_control);
bool _control_disabled(Control *p_control);
Rect2 _control_rect(Control *p_control);
ScrollContainer *_find_scroll_container(Control *p_control);
Dictionary _control_info(Control *p_control);
void _collect_controls(Node *p_node, int p_depth, int p_max_depth, const String &p_name, const String &p_text, const String &p_type, bool p_visible_only, Array &r_controls, int p_limit, bool &r_truncated);
bool _audio_player_state(Node *p_node, Dictionary &r_state);
void _collect_audio_players(Node *p_node, Array &r_players, int &r_scanned);
String _audio_value_preview(const Variant &p_value);
bool _is_audio_effect_parameter(const PropertyInfo &p_info);
Array _audio_effect_parameters(const Ref<AudioEffect> &p_effect);
Dictionary _audio_effect_summary(AudioServer *p_server, int p_bus, int p_effect);
Dictionary _audio_effect_state(AudioServer *p_server, int p_bus, int p_effect);
bool _find_audio_effect_parameter(const Ref<AudioEffect> &p_effect, const String &p_name, PropertyInfo &r_info);
bool _coerce_audio_effect_value(const PropertyInfo &p_info, const Variant &p_raw, Variant &r_value, String &r_error);
bool _audio_effect_value_matches(const Variant &p_current, const Variant &p_expected);
bool _apply_audio_effect_parameters(const Ref<AudioEffect> &p_effect, const Dictionary &p_parameters, String &r_error);
Array _audio_bus_names(AudioServer *p_server);
bool _audio_send_would_cycle(AudioServer *p_server, int p_from, const StringName &p_send);
Dictionary _audio_bus_state(AudioServer *p_server, int p_index);
int _find_audio_bus(AudioServer *p_server, const String &p_name);
bool _audio_apply_bus_fields(AudioServer *p_server, int p_index, const Dictionary &p_params, Dictionary &r_after, String &r_error);
bool _animation_player_state(Node *p_node, Dictionary &r_state);
void _collect_animation_players(Node *p_node, Array &r_players, int &r_scanned);
Variant _tree_parameter_json(const Variant &p_value);
bool _animation_tree_state(Node *p_node, Dictionary &r_state);
void _collect_animation_trees(Node *p_node, Array &r_trees, int &r_scanned);
Array _tree_parameter_names(AnimationTree *p_tree);
bool _tree_value_equal(const Variant &p_left, const Variant &p_right);
Dictionary _script_result_json(const Variant &p_result);

} // namespace agent
