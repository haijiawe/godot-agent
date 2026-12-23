/**************************************************************************/
/*  project_tools.cpp                                                     */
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

#include "project/project_tools.h"

#include "acceptance.h"
#include "agent_host.h"
#include "workspace/editor_file_sync.h"
#include "workspace/workspace_util.h"

#include "core/config/project_settings.h"
#include "core/input/input_event.h"
#include "core/input/input_map.h"
#include "core/io/config_file.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/keyboard.h"
#include "core/string/translation_server.h"
#include "core/templates/hash_set.h"
#include "core/variant/typed_array.h"
#include "core/variant/variant_utility.h"
#include "core/variant_json_util.h"
#ifdef TOOLS_ENABLED
#include "editor/export/editor_export.h"
#include "editor/export/editor_export_platform.h"
#include "editor/export/editor_export_preset.h"
#endif

namespace agent {

namespace {

constexpr int PROJECT_MAX_PLUGINS = 256;

ToolResult project_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

void remove_tree(const String &p_path) {
	Ref<DirAccess> dir = DirAccess::open(p_path);
	if (dir.is_valid()) {
		const PackedStringArray dirs = dir->get_directories();
		for (int i = 0; i < dirs.size(); i++) {
			remove_tree(p_path.path_join(dirs[i]));
		}
		const PackedStringArray files = dir->get_files();
		for (int i = 0; i < files.size(); i++) {
			dir->remove(files[i]);
		}
	}
	DirAccess::remove_absolute(p_path);
}

String plugin_enabled_path(const String &p_plugin) {
	if (p_plugin.begins_with("res://")) {
		return p_plugin;
	}
	return "res://" + p_plugin.trim_prefix("/");
}

bool plugin_is_enabled(const String &p_path, const PackedStringArray &p_enabled) {
	for (int i = 0; i < p_enabled.size(); i++) {
		if (p_enabled[i] == p_path) {
			return true;
		}
	}
	return false;
}

Array enabled_plugins() {
	Array out;
	const Variant value = ProjectSettings::get_singleton()->get_setting("editor_plugins/enabled", PackedStringArray());
	if (value.get_type() == Variant::PACKED_STRING_ARRAY || value.get_type() == Variant::ARRAY) {
		const PackedStringArray paths = value;
		for (int i = 0; i < paths.size(); i++) {
			out.push_back(paths[i]);
		}
	}
	return out;
}

Dictionary scan_plugins() {
	Dictionary out;
	Array plugins;
	const String addons = ProjectSettings::get_singleton()->globalize_path("res://addons");
	if (!DirAccess::dir_exists_absolute(addons)) {
		out["plugins"] = plugins;
		out["count"] = 0;
		return out;
	}
	Ref<DirAccess> dir = DirAccess::open(addons);
	if (dir.is_null()) {
		out["plugins"] = plugins;
		out["count"] = 0;
		return out;
	}
	const PackedStringArray enabled = ProjectSettings::get_singleton()->get_setting("editor_plugins/enabled", PackedStringArray());
	dir->list_dir_begin();
	String name = dir->get_next();
	while (!name.is_empty() && plugins.size() < PROJECT_MAX_PLUGINS) {
		if (!dir->current_is_dir() || name.begins_with(".")) {
			name = dir->get_next();
			continue;
		}
		const String config_path = "res://addons/" + name + "/plugin.cfg";
		if (FileAccess::exists(ProjectSettings::get_singleton()->globalize_path(config_path))) {
			Ref<ConfigFile> config;
			config.instantiate();
			Dictionary item;
			item["path"] = config_path;
			item["directory"] = name;
			if (config->load(ProjectSettings::get_singleton()->globalize_path(config_path)) == OK) {
				item["name"] = config->get_value("plugin", "name", name);
				item["description"] = config->get_value("plugin", "description", "");
				item["version"] = config->get_value("plugin", "version", "");
				item["script"] = config->get_value("plugin", "script", "");
			} else {
				item["name"] = name;
				item["description"] = "";
				item["version"] = "";
				item["script"] = "";
			}
			item["enabled"] = plugin_is_enabled(config_path, enabled);
			plugins.push_back(item);
		}
		name = dir->get_next();
	}
	dir->list_dir_end();
	out["plugins"] = plugins;
	out["count"] = plugins.size();
	return out;
}

bool write_text_file(const String &p_path, const String &p_text, String &r_error) {
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::WRITE);
	if (file.is_null()) {
		r_error = "cannot open " + p_path;
		return false;
	}
	file->store_string(p_text);
	file->close();
	note_written_file(p_path);
	return true;
}

#ifdef TOOLS_ENABLED
String preset_filter_name(EditorExportPreset::ExportFilter p_filter) {
	switch (p_filter) {
		case EditorExportPreset::EXPORT_SELECTED_SCENES:
			return "scenes";
		case EditorExportPreset::EXPORT_SELECTED_RESOURCES:
			return "resources";
		case EditorExportPreset::EXCLUDE_SELECTED_RESOURCES:
			return "exclude";
		case EditorExportPreset::EXPORT_CUSTOMIZED:
			return "customized";
		case EditorExportPreset::EXPORT_ALL_RESOURCES:
		default:
			return "all_resources";
	}
}

bool set_preset_filter(EditorExportPreset *p_preset, const String &p_filter, String &r_error) {
	if (p_filter == "all_resources") {
		p_preset->set_export_filter(EditorExportPreset::EXPORT_ALL_RESOURCES);
	} else if (p_filter == "scenes") {
		p_preset->set_export_filter(EditorExportPreset::EXPORT_SELECTED_SCENES);
	} else if (p_filter == "resources") {
		p_preset->set_export_filter(EditorExportPreset::EXPORT_SELECTED_RESOURCES);
	} else if (p_filter == "exclude") {
		p_preset->set_export_filter(EditorExportPreset::EXCLUDE_SELECTED_RESOURCES);
	} else if (p_filter == "customized") {
		p_preset->set_export_filter(EditorExportPreset::EXPORT_CUSTOMIZED);
	} else {
		r_error = "export_filter must be all_resources, scenes, resources, exclude or customized";
		return false;
	}
	return true;
}

bool valid_filter_name(const String &p_filter) {
	return p_filter == "all_resources" || p_filter == "scenes" || p_filter == "resources" ||
			p_filter == "exclude" || p_filter == "customized";
}

EditorExport *export_singleton() {
	EditorExport *export_node = EditorExport::get_singleton();
	if (export_node == nullptr) {
		return nullptr;
	}
	if (export_node->get_export_preset_count() == 0 &&
			FileAccess::exists(ProjectSettings::get_singleton()->globalize_path("res://export_presets.cfg"))) {
		export_node->load_config();
	}
	return export_node;
}

int find_preset(const String &p_name) {
	EditorExport *export_node = export_singleton();
	if (export_node == nullptr) {
		return -1;
	}
	for (int i = 0; i < export_node->get_export_preset_count(); i++) {
		Ref<EditorExportPreset> preset = export_node->get_export_preset(i);
		if (preset.is_valid() && preset->get_name() == p_name) {
			return i;
		}
	}
	return -1;
}

Dictionary preset_to_dictionary(const Ref<EditorExportPreset> &p_preset) {
	Dictionary item;
	item["name"] = p_preset->get_name();
	item["platform"] = p_preset->get_platform().is_valid() ? p_preset->get_platform()->get_name() : String();
	item["export_path"] = p_preset->get_export_path();
	item["export_filter"] = preset_filter_name(p_preset->get_export_filter());
	item["include_filter"] = p_preset->get_include_filter();
	item["exclude_filter"] = p_preset->get_exclude_filter();
	item["runnable"] = p_preset->is_runnable();
	item["dedicated_server"] = p_preset->is_dedicated_server();
	item["custom_features"] = p_preset->get_custom_features();
	Dictionary options;
	const HashMap<StringName, Variant> &values = p_preset->get_values();
	for (const KeyValue<StringName, Variant> &entry : values) {
		options[String(entry.key)] = entry.value;
	}
	item["options"] = options;
	return item;
}

Error save_preset_config() {
	EditorExport *export_node = export_singleton();
	if (export_node == nullptr) {
		return ERR_UNAVAILABLE;
	}
	Ref<ConfigFile> config;
	config.instantiate();
	for (int i = 0; i < export_node->get_export_preset_count(); i++) {
		Ref<EditorExportPreset> preset = export_node->get_export_preset(i);
		if (preset.is_null()) {
			continue;
		}
		const String section = "preset." + itos(i);
		config->set_value(section, "name", preset->get_name());
		config->set_value(section, "platform", preset->get_platform().is_valid() ? preset->get_platform()->get_name() : String());
		config->set_value(section, "runnable", preset->is_runnable());
		config->set_value(section, "dedicated_server", preset->is_dedicated_server());
		config->set_value(section, "custom_features", preset->get_custom_features());
		config->set_value(section, "export_filter", preset_filter_name(preset->get_export_filter()));
		config->set_value(section, "export_files", PackedStringArray());
		config->set_value(section, "include_filter", preset->get_include_filter());
		config->set_value(section, "exclude_filter", preset->get_exclude_filter());
		config->set_value(section, "export_path", preset->get_export_path());
		config->set_value(section, "patches", PackedStringArray());
		const String options_section = section + ".options";
		const HashMap<StringName, Variant> &values = preset->get_values();
		for (const KeyValue<StringName, Variant> &entry : values) {
			config->set_value(options_section, String(entry.key), entry.value);
		}
	}
	return config->save(ProjectSettings::get_singleton()->globalize_path("res://export_presets.cfg"));
}
#endif // TOOLS_ENABLED

bool input_action_name_ok(const String &p_name) {
	if (p_name.is_empty() || p_name.length() > 128 || p_name.contains("/") ||
			p_name.contains("\\") || p_name.contains("..") || p_name.begins_with(".")) {
		return false;
	}
	return true;
}

bool keycode_from_value(const Variant &p_value, Key &r_key) {
	if (p_value.get_type() == Variant::INT) {
		const int code = int(p_value);
		if (code <= 0) {
			return false;
		}
		r_key = Key(code);
		return true;
	}
	if (p_value.get_type() != Variant::STRING && p_value.get_type() != Variant::STRING_NAME) {
		return false;
	}
	const String text = String(p_value).strip_edges();
	if (text.is_empty()) {
		return false;
	}
	Key key = find_keycode(text);
	if (key == Key::NONE) {
		key = find_keycode(text.to_upper());
	}
	if (key == Key::NONE) {
		return false;
	}
	r_key = key;
	return true;
}

bool mouse_button_from_value(const Variant &p_value, MouseButton &r_button) {
	if (p_value.get_type() == Variant::INT) {
		const int value = int(p_value);
		if (value < int(MouseButton::LEFT) || value > int(MouseButton::MB_XBUTTON2)) {
			return false;
		}
		r_button = MouseButton(value);
		return true;
	}
	if (p_value.get_type() != Variant::STRING && p_value.get_type() != Variant::STRING_NAME) {
		return false;
	}
	const String text = String(p_value).strip_edges().to_lower();
	if (text == "left") {
		r_button = MouseButton::LEFT;
	} else if (text == "right") {
		r_button = MouseButton::RIGHT;
	} else if (text == "middle") {
		r_button = MouseButton::MIDDLE;
	} else if (text == "wheel_up") {
		r_button = MouseButton::WHEEL_UP;
	} else if (text == "wheel_down") {
		r_button = MouseButton::WHEEL_DOWN;
	} else if (text == "wheel_left") {
		r_button = MouseButton::WHEEL_LEFT;
	} else if (text == "wheel_right") {
		r_button = MouseButton::WHEEL_RIGHT;
	} else if (text == "xbutton1") {
		r_button = MouseButton::MB_XBUTTON1;
	} else if (text == "xbutton2") {
		r_button = MouseButton::MB_XBUTTON2;
	} else {
		return false;
	}
	return true;
}

bool joy_button_from_value(const Variant &p_value, JoyButton &r_button) {
	if (p_value.get_type() == Variant::INT) {
		const int value = int(p_value);
		if (value < 0 || value >= int(JoyButton::SDL_MAX)) {
			return false;
		}
		r_button = JoyButton(value);
		return true;
	}
	if (p_value.get_type() != Variant::STRING && p_value.get_type() != Variant::STRING_NAME) {
		return false;
	}
	const String text = String(p_value).strip_edges().to_lower();
	static const char *names[] = {
		"a", "b", "x", "y", "back", "guide", "start", "left_stick", "right_stick",
		"left_shoulder", "right_shoulder", "dpad_up", "dpad_down", "dpad_left", "dpad_right",
		"misc1", "paddle1", "paddle2", "paddle3", "paddle4", "touchpad"
	};
	static const JoyButton buttons[] = {
		JoyButton::A, JoyButton::B, JoyButton::X, JoyButton::Y, JoyButton::BACK, JoyButton::GUIDE,
		JoyButton::START, JoyButton::LEFT_STICK, JoyButton::RIGHT_STICK, JoyButton::LEFT_SHOULDER,
		JoyButton::RIGHT_SHOULDER, JoyButton::DPAD_UP, JoyButton::DPAD_DOWN, JoyButton::DPAD_LEFT,
		JoyButton::DPAD_RIGHT, JoyButton::MISC1, JoyButton::PADDLE1, JoyButton::PADDLE2,
		JoyButton::PADDLE3, JoyButton::PADDLE4, JoyButton::TOUCHPAD
	};
	for (int i = 0; i < int(sizeof(names) / sizeof(names[0])); i++) {
		if (text == names[i]) {
			r_button = buttons[i];
			return true;
		}
	}
	return false;
}

bool joy_axis_from_value(const Variant &p_value, JoyAxis &r_axis) {
	if (p_value.get_type() == Variant::INT) {
		const int value = int(p_value);
		if (value < 0 || value >= int(JoyAxis::MAX)) {
			return false;
		}
		r_axis = JoyAxis(value);
		return true;
	}
	if (p_value.get_type() != Variant::STRING && p_value.get_type() != Variant::STRING_NAME) {
		return false;
	}
	const String text = String(p_value).strip_edges().to_lower();
	if (text == "left_x") {
		r_axis = JoyAxis::LEFT_X;
	} else if (text == "left_y") {
		r_axis = JoyAxis::LEFT_Y;
	} else if (text == "right_x") {
		r_axis = JoyAxis::RIGHT_X;
	} else if (text == "right_y") {
		r_axis = JoyAxis::RIGHT_Y;
	} else if (text == "trigger_left") {
		r_axis = JoyAxis::TRIGGER_LEFT;
	} else if (text == "trigger_right") {
		r_axis = JoyAxis::TRIGGER_RIGHT;
	} else {
		return false;
	}
	return true;
}

Dictionary input_event_to_dictionary(const Ref<InputEvent> &p_event) {
	Dictionary out;
	if (p_event.is_null()) {
		return out;
	}
	out["class"] = p_event->get_class();
	out["device"] = p_event->get_device();
	if (InputEventKey *key = Object::cast_to<InputEventKey>(p_event.ptr())) {
		out["type"] = "key";
		out["keycode"] = int(key->get_keycode());
		out["keycode_name"] = String(find_keycode_name(key->get_keycode()));
		out["physical_keycode"] = int(key->get_physical_keycode());
		out["key_label"] = int(key->get_key_label());
		out["pressed"] = key->is_pressed();
		out["echo"] = key->is_echo();
		out["unicode"] = int(key->get_unicode());
	} else if (InputEventMouseButton *mouse = Object::cast_to<InputEventMouseButton>(p_event.ptr())) {
		out["type"] = "mouse_button";
		out["button_index"] = int(mouse->get_button_index());
		out["pressed"] = mouse->is_pressed();
		out["double_click"] = mouse->is_double_click();
		out["position"] = mouse->get_position();
		out["factor"] = mouse->get_factor();
	} else if (InputEventJoypadButton *joy = Object::cast_to<InputEventJoypadButton>(p_event.ptr())) {
		out["type"] = "joypad_button";
		out["button_index"] = int(joy->get_button_index());
		out["pressed"] = joy->is_pressed();
		out["pressure"] = joy->get_pressure();
	} else if (InputEventJoypadMotion *motion = Object::cast_to<InputEventJoypadMotion>(p_event.ptr())) {
		out["type"] = "joypad_motion";
		out["axis"] = int(motion->get_axis());
		out["axis_value"] = motion->get_axis_value();
	} else {
		out["type"] = "other";
	}
	return out;
}

bool input_event_from_dictionary(const Dictionary &p_data, Ref<InputEvent> &r_event, String &r_error) {
	const String type = String(p_data.get("type", "")).strip_edges().to_lower();
	const int device = p_data.has("device") ? int(p_data["device"]) : 0;
	if (type == "key") {
		Key keycode = Key::NONE;
		Key physical = Key::NONE;
		Key label = Key::NONE;
		if (p_data.has("keycode") && !keycode_from_value(p_data["keycode"], keycode)) {
			r_error = "keycode is not a known key";
			return false;
		}
		if (p_data.has("physical_keycode")) {
			if (!keycode_from_value(p_data["physical_keycode"], physical)) {
				r_error = "physical_keycode is not a known key";
				return false;
			}
		}
		if (p_data.has("key_label")) {
			if (!keycode_from_value(p_data["key_label"], label)) {
				r_error = "key_label is not a known key";
				return false;
			}
		}
		if (keycode == Key::NONE && physical == Key::NONE && label == Key::NONE) {
			r_error = "key event needs keycode, physical_keycode or key_label";
			return false;
		}
		Ref<InputEventKey> event;
		event.instantiate();
		event->set_device(device);
		event->set_keycode(keycode);
		event->set_physical_keycode(physical);
		event->set_key_label(label);
		event->set_pressed(p_data.has("pressed") ? bool(p_data["pressed"]) : true);
		event->set_echo(p_data.has("echo") ? bool(p_data["echo"]) : false);
		if (p_data.has("unicode")) {
			event->set_unicode(char32_t(uint32_t(p_data["unicode"])));
		}
		r_event = event;
		return true;
	}
	if (type == "mouse_button") {
		MouseButton button = MouseButton::LEFT;
		if (!p_data.has("button_index") || !mouse_button_from_value(p_data["button_index"], button)) {
			r_error = "button_index must be left, right, middle, wheel_up, wheel_down or an int";
			return false;
		}
		Ref<InputEventMouseButton> event;
		event.instantiate();
		event->set_device(device);
		event->set_button_index(button);
		event->set_pressed(p_data.has("pressed") ? bool(p_data["pressed"]) : true);
		event->set_double_click(p_data.has("double_click") ? bool(p_data["double_click"]) : false);
		if (p_data.has("position") && p_data["position"].get_type() == Variant::ARRAY) {
			const Array position = p_data["position"];
			if (position.size() >= 2) {
				event->set_position(Vector2(double(position[0]), double(position[1])));
			}
		}
		if (p_data.has("factor")) {
			event->set_factor(double(p_data["factor"]));
		}
		r_event = event;
		return true;
	}
	if (type == "joypad_button") {
		JoyButton button = JoyButton::A;
		if (!p_data.has("button_index") || !joy_button_from_value(p_data["button_index"], button)) {
			r_error = "button_index must be a known joypad button";
			return false;
		}
		Ref<InputEventJoypadButton> event;
		event.instantiate();
		event->set_device(device);
		event->set_button_index(button);
		event->set_pressed(p_data.has("pressed") ? bool(p_data["pressed"]) : true);
		event->set_pressure(p_data.has("pressure") ? double(p_data["pressure"]) : (bool(p_data.get("pressed", true)) ? 1.0 : 0.0));
		r_event = event;
		return true;
	}
	if (type == "joypad_motion") {
		JoyAxis axis = JoyAxis::LEFT_X;
		if (!p_data.has("axis") || !joy_axis_from_value(p_data["axis"], axis)) {
			r_error = "axis must be left_x, left_y, right_x, right_y, trigger_left or trigger_right";
			return false;
		}
		Ref<InputEventJoypadMotion> event;
		event.instantiate();
		event->set_device(device);
		event->set_axis(axis);
		event->set_axis_value(p_data.has("axis_value") ? CLAMP(double(p_data["axis_value"]), -1.0, 1.0) : 0.0);
		r_event = event;
		return true;
	}
	r_error = "event type must be key, mouse_button, joypad_button or joypad_motion";
	return false;
}

Dictionary input_action_to_dictionary(const String &p_action) {
	Dictionary out;
	out["name"] = p_action;
	out["deadzone"] = InputMap::get_singleton() != nullptr ? InputMap::get_singleton()->action_get_deadzone(StringName(p_action)) : 0.5;
	Array events;
	if (InputMap::get_singleton() != nullptr) {
		const List<Ref<InputEvent>> *list = InputMap::get_singleton()->action_get_events(StringName(p_action));
		if (list != nullptr) {
			for (const Ref<InputEvent> &event : *list) {
				events.push_back(input_event_to_dictionary(event));
			}
		}
	}
	out["events"] = events;
	out["event_count"] = events.size();
	return out;
}

void sync_input_setting(const String &p_action) {
	if (ProjectSettings::get_singleton() == nullptr || InputMap::get_singleton() == nullptr) {
		return;
	}
	Dictionary setting;
	setting["deadzone"] = InputMap::get_singleton()->action_get_deadzone(StringName(p_action));
	Array events;
	const List<Ref<InputEvent>> *list = InputMap::get_singleton()->action_get_events(StringName(p_action));
	if (list != nullptr) {
		for (const Ref<InputEvent> &event : *list) {
			events.push_back(event);
		}
	}
	setting["events"] = events;
	ProjectSettings::get_singleton()->set_setting("input/" + p_action, setting);
}

Error save_project_settings(bool &r_saved) {
	ProjectSettings *settings = ProjectSettings::get_singleton();
	r_saved = false;
	if (settings == nullptr) {
		return ERR_UNAVAILABLE;
	}
	const Error error = settings->save();
	r_saved = error == OK;
	return error;
}

bool autoload_path_ok(const String &p_path) {
	if (!p_path.begins_with("res://") || p_path.contains("..") || p_path.contains("\\")) {
		return false;
	}
	const String extension = p_path.get_extension().to_lower();
	if (extension != "gd" && extension != "tscn") {
		return false;
	}
	return FileAccess::exists(ProjectSettings::get_singleton()->globalize_path(p_path));
}

bool project_setting_path_ok(const String &p_path) {
	if (p_path.is_empty() || p_path.length() > 256) {
		return false;
	}
	if (p_path.begins_with("/") || p_path.ends_with("/") || p_path.contains("..") ||
			p_path.contains("//") || p_path.contains("\\") || p_path.contains("\n") || p_path.contains("\r")) {
		return false;
	}
	static const char *allowed_prefixes[] = {
		"application/", "audio/", "debug/", "display/", "filesystem/", "gui/",
		"internationalization/", "layer_names/", "memory/", "network/", "physics/",
		"rendering/", "threading/", "xr/"
	};
	for (const char *prefix : allowed_prefixes) {
		if (p_path.begins_with(prefix)) {
			return true;
		}
	}
	return false;
}

Variant project_value_to_json(const Variant &p_value) {
	Variant json_array;
	if (variant_to_json_array(p_value, json_array)) {
		return json_array;
	}
	switch (p_value.get_type()) {
		case Variant::NIL:
			return Variant();
		case Variant::BOOL:
		case Variant::INT:
		case Variant::FLOAT:
		case Variant::STRING:
		case Variant::STRING_NAME:
			return p_value;
		case Variant::ARRAY: {
			const Array in = p_value;
			Array out;
			for (int i = 0; i < in.size(); i++) {
				out.push_back(project_value_to_json(in[i]));
			}
			return out;
		}
		case Variant::DICTIONARY: {
			const Dictionary in = p_value;
			Dictionary out;
			const Array keys = in.keys();
			for (int i = 0; i < keys.size(); i++) {
				out[keys[i]] = project_value_to_json(in[keys[i]]);
			}
			return out;
		}
		case Variant::PACKED_STRING_ARRAY:
		case Variant::PACKED_INT32_ARRAY:
		case Variant::PACKED_INT64_ARRAY:
		case Variant::PACKED_FLOAT32_ARRAY:
		case Variant::PACKED_FLOAT64_ARRAY: {
			Array out;
			const Array in = p_value;
			for (int i = 0; i < in.size(); i++) {
				out.push_back(project_value_to_json(in[i]));
			}
			return out;
		}
		default:
			return VariantUtilityFunctions::var_to_str(p_value);
	}
}

String project_value_type(const Variant &p_value) {
	switch (p_value.get_type()) {
		case Variant::NIL:
			return "nil";
		case Variant::BOOL:
			return "bool";
		case Variant::INT:
			return "int";
		case Variant::FLOAT:
			return "float";
		case Variant::STRING:
		case Variant::STRING_NAME:
			return "string";
		case Variant::COLOR:
			return "color";
		case Variant::VECTOR2:
			return "vector2";
		case Variant::VECTOR2I:
			return "vector2i";
		case Variant::VECTOR3:
			return "vector3";
		case Variant::VECTOR3I:
			return "vector3i";
		case Variant::RECT2:
			return "rect2";
		case Variant::ARRAY:
			return "array";
		case Variant::DICTIONARY:
			return "dictionary";
		case Variant::PACKED_STRING_ARRAY:
			return "string_array";
		case Variant::PACKED_INT32_ARRAY:
		case Variant::PACKED_INT64_ARRAY:
			return "int_array";
		case Variant::PACKED_FLOAT32_ARRAY:
		case Variant::PACKED_FLOAT64_ARRAY:
			return "float_array";
		default:
			return Variant::get_type_name(p_value.get_type()).to_lower();
	}
}

Dictionary project_setting_to_dictionary(const String &p_name, const Variant &p_value) {
	Dictionary out;
	out["name"] = p_name;
	out["type"] = project_value_type(p_value);
	out["value"] = project_value_to_json(p_value);
	return out;
}

bool project_number_value(const Variant &p_value, double &r_out) {
	if (p_value.get_type() != Variant::INT && p_value.get_type() != Variant::FLOAT) {
		return false;
	}
	r_out = double(p_value);
	return Math::is_finite(r_out);
}

bool project_array_numbers(const Variant &p_value, int p_min, int p_max, Vector<double> &r_out) {
	if (p_value.get_type() != Variant::ARRAY) {
		return false;
	}
	const Array in = p_value;
	if (in.size() < p_min || in.size() > p_max) {
		return false;
	}
	r_out.clear();
	for (int i = 0; i < in.size(); i++) {
		double number = 0.0;
		if (!project_number_value(in[i], number)) {
			return false;
		}
		r_out.push_back(number);
	}
	return true;
}

bool project_setting_from_json(const Variant &p_spec, Variant &r_value, String &r_error) {
	// G292: a scalar is already unambiguous. Requiring {"type":"string","value":...}
	// for `run/main_scene` made G291 run2 spend a step on `expected object, got String`.
	switch (p_spec.get_type()) {
		case Variant::STRING:
		case Variant::STRING_NAME:
			r_value = String(p_spec);
			return true;
		case Variant::BOOL:
			r_value = bool(p_spec);
			return true;
		case Variant::INT:
		case Variant::FLOAT:
			r_value = p_spec;
			return true;
		default:
			break;
	}
	if (p_spec.get_type() != Variant::DICTIONARY) {
		r_error = "value must be a scalar (string/number/bool) or {\"type\":\"int\",\"value\":1920}";
		return false;
	}
	const Dictionary spec = p_spec;
	if (!spec.has("type") || !spec.has("value")) {
		r_error = "value must contain type and value";
		return false;
	}
	const String type = String(spec["type"]).strip_edges().to_lower();
	const Variant raw = spec["value"];

	if (type == "string") {
		if (raw.get_type() != Variant::STRING && raw.get_type() != Variant::STRING_NAME) {
			r_error = "value must be a string";
			return false;
		}
		r_value = String(raw);
		return true;
	}
	if (type == "bool") {
		if (raw.get_type() != Variant::BOOL) {
			r_error = "value must be a bool";
			return false;
		}
		r_value = bool(raw);
		return true;
	}
	if (type == "int") {
		double number = 0.0;
		if (!project_number_value(raw, number) || Math::floor(number) != number) {
			r_error = "value must be an integer";
			return false;
		}
		r_value = int64_t(number);
		return true;
	}
	if (type == "float") {
		double number = 0.0;
		if (!project_number_value(raw, number)) {
			r_error = "value must be a finite number";
			return false;
		}
		r_value = number;
		return true;
	}
	if (type == "color") {
		if (raw.get_type() == Variant::STRING) {
			const Color color = Color::from_string(String(raw), Color(-1, -1, -1, -1));
			if (color.r < 0.0f) {
				r_error = "color must be #rrggbb, #rrggbbaa or an [r,g,b,a] array";
				return false;
			}
			r_value = color;
			return true;
		}
		Vector<double> values;
		if (!project_array_numbers(raw, 3, 4, values)) {
			r_error = "color must be #rrggbb, #rrggbbaa or an [r,g,b,a] array";
			return false;
		}
		r_value = Color(values[0], values[1], values[2], values.size() == 4 ? values[3] : 1.0);
		return true;
	}
	if (type == "vector2") {
		Vector<double> values;
		if (!project_array_numbers(raw, 2, 2, values)) {
			r_error = "vector2 value must be [x,y]";
			return false;
		}
		r_value = Vector2(values[0], values[1]);
		return true;
	}
	if (type == "vector2i") {
		Vector<double> values;
		if (!project_array_numbers(raw, 2, 2, values) || Math::floor(values[0]) != values[0] || Math::floor(values[1]) != values[1]) {
			r_error = "vector2i value must be [x,y] integers";
			return false;
		}
		r_value = Vector2i(int(values[0]), int(values[1]));
		return true;
	}
	if (type == "vector3") {
		Vector<double> values;
		if (!project_array_numbers(raw, 3, 3, values)) {
			r_error = "vector3 value must be [x,y,z]";
			return false;
		}
		r_value = Vector3(values[0], values[1], values[2]);
		return true;
	}
	if (type == "vector3i") {
		Vector<double> values;
		if (!project_array_numbers(raw, 3, 3, values) || Math::floor(values[0]) != values[0] || Math::floor(values[1]) != values[1] || Math::floor(values[2]) != values[2]) {
			r_error = "vector3i value must be [x,y,z] integers";
			return false;
		}
		r_value = Vector3i(int(values[0]), int(values[1]), int(values[2]));
		return true;
	}
	if (type == "rect2") {
		Vector<double> values;
		if (!project_array_numbers(raw, 4, 4, values)) {
			r_error = "rect2 value must be [x,y,w,h]";
			return false;
		}
		r_value = Rect2(values[0], values[1], values[2], values[3]);
		return true;
	}
	if (type == "array") {
		if (raw.get_type() != Variant::ARRAY) {
			r_error = "value must be an array";
			return false;
		}
		r_value = raw;
		return true;
	}
	if (type == "dictionary") {
		if (raw.get_type() != Variant::DICTIONARY) {
			r_error = "value must be an object";
			return false;
		}
		r_value = raw;
		return true;
	}
	if (type == "string_array") {
		if (raw.get_type() != Variant::ARRAY) {
			r_error = "value must be an array of strings";
			return false;
		}
		const Array in = raw;
		PackedStringArray out;
		for (int i = 0; i < in.size(); i++) {
			if (in[i].get_type() != Variant::STRING && in[i].get_type() != Variant::STRING_NAME) {
				r_error = "value must be an array of strings";
				return false;
			}
			out.push_back(String(in[i]));
		}
		r_value = out;
		return true;
	}
	if (type == "int_array") {
		if (raw.get_type() != Variant::ARRAY) {
			r_error = "value must be an array of integers";
			return false;
		}
		const Array in = raw;
		PackedInt32Array out;
		for (int i = 0; i < in.size(); i++) {
			double number = 0.0;
			if (!project_number_value(in[i], number) || Math::floor(number) != number) {
				r_error = "value must be an array of integers";
				return false;
			}
			out.push_back(int(number));
		}
		r_value = out;
		return true;
	}
	if (type == "float_array") {
		if (raw.get_type() != Variant::ARRAY) {
			r_error = "value must be an array of numbers";
			return false;
		}
		const Array in = raw;
		PackedFloat32Array out;
		for (int i = 0; i < in.size(); i++) {
			double number = 0.0;
			if (!project_number_value(in[i], number)) {
				r_error = "value must be an array of numbers";
				return false;
			}
			out.push_back(float(number));
		}
		r_value = out;
		return true;
	}

	r_error = "unsupported type; use string, bool, int, float, color, vector2, vector2i, vector3, vector3i, rect2, array, dictionary, string_array, int_array or float_array";
	return false;
}

} // namespace

ToolResult tool_project_query(ToolContext &p_ctx) {
	ProjectSettings *settings = ProjectSettings::get_singleton();
	if (settings == nullptr) {
		return project_failure("unsupported", "ProjectSettings singleton is unavailable");
	}
	Dictionary data;
	data["project_name"] = settings->get_setting("application/config/name", "");
	data["project_root"] = settings->get_resource_path();
	data["main_scene"] = settings->get_setting("application/run/main_scene", "");
	data["config_version"] = settings->get_setting("config_version", 5);
	data["features"] = settings->get_setting("application/config/features", PackedStringArray());
	data["locale"] = TranslationServer::get_singleton() != nullptr ? TranslationServer::get_singleton()->get_locale() : String();
	data["autoloads"] = Dictionary();
	Dictionary autoloads;
	List<PropertyInfo> properties;
	settings->get_property_list(&properties);
	for (const PropertyInfo &info : properties) {
		const String property = String(info.name);
		if (property.begins_with("autoload/")) {
			autoloads[property.trim_prefix("autoload/")] = settings->get_setting(property);
		}
	}
	data["autoloads"] = autoloads;
	const Dictionary plugins = scan_plugins();
	data["plugins"] = plugins.get("plugins", Array());
	data["plugin_count"] = plugins.get("count", 0);
	data["enabled_plugins"] = enabled_plugins();
	Array presets;
#ifdef TOOLS_ENABLED
	EditorExport *export_node = export_singleton();
	if (export_node != nullptr) {
		for (int i = 0; i < export_node->get_export_preset_count(); i++) {
			Ref<EditorExportPreset> preset = export_node->get_export_preset(i);
			if (preset.is_valid()) {
				presets.push_back(preset_to_dictionary(preset));
			}
		}
	}
#endif
	data["export_presets"] = presets;
	data["export_preset_count"] = presets.size();
	if (p_ctx.args.has("include_settings") && bool(p_ctx.args["include_settings"])) {
		const String prefix = String(p_ctx.args.get("setting_prefix", "")).strip_edges();
		const int limit = CLAMP(int(p_ctx.args.get("setting_limit", 64)), 1, 512);
		Array settings_out;
		List<PropertyInfo> setting_properties;
		settings->get_property_list(&setting_properties);
		bool truncated = false;
		for (const PropertyInfo &info : setting_properties) {
			if (settings_out.size() >= limit) {
				truncated = true;
				break;
			}
			const String property = String(info.name);
			if (!settings->has_setting(property)) {
				continue;
			}
			if (!project_setting_path_ok(property)) {
				continue;
			}
			if (!prefix.is_empty() && !property.begins_with(prefix)) {
				continue;
			}
			settings_out.push_back(project_setting_to_dictionary(property, settings->get_setting(property)));
		}
		data["settings"] = settings_out;
		data["setting_count"] = settings_out.size();
		data["settings_truncated"] = truncated;
	}
	return ToolResult::success(data);
}

static ToolResult _project_create(ToolContext &p_ctx);

ToolResult tool_project_setting(ToolContext &p_ctx) {
	ProjectSettings *settings = ProjectSettings::get_singleton();
	if (settings == nullptr) {
		return project_failure("unsupported", "ProjectSettings singleton is unavailable");
	}
	const String action = String(p_ctx.args.get("action", "set")).strip_edges().to_lower();
	if (action == "create") {
		return _project_create(p_ctx);
	}
	if (action != "set" && action != "erase") {
		Dictionary data;
		data["param"] = "action";
		data["got"] = action;
		Array allowed;
		allowed.push_back("set");
		allowed.push_back("erase");
		allowed.push_back("create");
		data["allowed"] = allowed;
		return project_failure("invalid_params", "action must be set, erase or create", data);
	}
	const String setting = String(p_ctx.args.get("setting", "")).strip_edges();
	if (setting.is_empty()) {
		return project_failure("invalid_params", "setting is required");
	}
	if (!project_setting_path_ok(setting)) {
		Dictionary data;
		data["setting"] = setting;
		data["fix"] = "use a project setting under application/, display/, rendering/, physics/, audio/, layer_names/, gui/, network/, xr/, internationalization/, filesystem/, debug/, threading/ or memory/";
		return project_failure("invalid_params", "setting path is not allowed", data);
	}

	const bool erase = p_ctx.args.has("erase") ? bool(p_ctx.args["erase"]) : false;
	const bool save = p_ctx.args.has("save") ? bool(p_ctx.args["save"]) : true;
	const bool existed = settings->has_setting(setting);
	const Variant before = existed ? settings->get_setting(setting) : Variant();

	Dictionary data;
	data["setting"] = setting;
	data["before_exists"] = existed;
	data["before"] = existed ? project_value_to_json(before) : Variant();
	data["before_type"] = existed ? project_value_type(before) : String();
	data["erase"] = erase;
	data["saved"] = false;

	Variant value;
	if (!erase) {
		if (!p_ctx.args.has("value")) {
			return project_failure("invalid_params", "value is required unless erase=true");
		}
		String value_error;
		if (!project_setting_from_json(p_ctx.args["value"], value, value_error)) {
			Dictionary failure_data;
			failure_data["setting"] = setting;
			failure_data["reason"] = value_error;
			return project_failure("invalid_params", "value is invalid", failure_data);
		}
		data["type"] = project_value_type(value);
		data["value"] = project_value_to_json(value);
	}

	if (p_ctx.dry_run) {
		if (erase) {
			data["would_erase"] = existed;
		} else {
			data["would_set"] = true;
		}
		return ToolResult::success(data);
	}

	if (erase) {
		if (!existed) {
			data["erased"] = false;
			return ToolResult::success(data);
		}
		settings->clear(setting);
		data["erased"] = true;
	} else {
		settings->set_setting(setting, value);
		data["erased"] = false;
	}
	if (save) {
		bool saved = false;
		const Error error = save_project_settings(saved);
		data["saved"] = saved;
		data["save_error"] = int(error);
	}
	const bool after_exists = settings->has_setting(setting);
	data["after_exists"] = after_exists;
	data["after"] = after_exists ? project_value_to_json(settings->get_setting(setting)) : Variant();
	data["after_type"] = after_exists ? project_value_type(settings->get_setting(setting)) : String();
	return ToolResult::success(data);
}

// G414: an InputMap action that code names but the project never defines does
// not fail until the key is pressed. Nothing scanned the sources for the names
// they use, so this was invisible until runtime.
struct ActionUse {
	String name;
	String file;
	int line = 0;
};

static void _collect_source_files(const String &p_dir, Vector<String> &r_out, int p_limit) {
	Vector<String> extensions;
	extensions.push_back("gd");
	extensions.push_back("tscn");
	workspace_util::collect_files_by_extension(p_dir, extensions, r_out, p_limit);
}

static String _quoted_after(const String &p_line, int p_from) {
	int quote = p_line.find("\"", p_from);
	if (quote < 0) {
		quote = p_line.find("&\"", p_from);
		if (quote >= 0) {
			quote += 1;
		}
	}
	if (quote < 0) {
		return String();
	}
	const int close = p_line.find("\"", quote + 1);
	if (close < 0) {
		return String();
	}
	return p_line.substr(quote + 1, close - quote - 1);
}

ToolResult tool_project_input(ToolContext &p_ctx) {
	InputMap *map = InputMap::get_singleton();
	if (map == nullptr) {
		return project_failure("unsupported", "InputMap singleton is unavailable");
	}
	const String action = String(p_ctx.args.get("action", "list")).strip_edges().to_lower();
	const String name = String(p_ctx.args.get("name", "")).strip_edges();
	const bool include_events = p_ctx.args.has("include_events") ? bool(p_ctx.args["include_events"]) : true;
	const bool save = p_ctx.args.has("save") ? bool(p_ctx.args["save"]) : true;

	if (action == "list") {
		const TypedArray<StringName> names = map->get_actions();
		Array actions;
		for (int i = 0; i < names.size() && actions.size() < 256; i++) {
			const String action_name = String(names[i]);
			if (include_events) {
				actions.push_back(input_action_to_dictionary(action_name));
			} else {
				Dictionary item;
				item["name"] = action_name;
				item["deadzone"] = map->action_get_deadzone(StringName(action_name));
				const List<Ref<InputEvent>> *events = map->action_get_events(StringName(action_name));
				item["event_count"] = events != nullptr ? events->size() : 0;
				actions.push_back(item);
			}
		}
		Dictionary data;
		data["actions"] = actions;
		data["count"] = actions.size();
		data["truncated"] = names.size() > actions.size();
		return ToolResult::success(data);
	}

	if (action != "audit") {
		if (name.is_empty()) {
			return project_failure("invalid_params", "name is required");
		}
		if (!input_action_name_ok(name)) {
			return project_failure("invalid_params", "action name must be a simple name without '/', '\\\\' or '..'");
		}
	}

	if (action == "audit") {
		const bool include_addons = p_ctx.args.has("include_addons") && bool(p_ctx.args["include_addons"]);
		Vector<String> files;
		_collect_source_files("res://", files, 2000);
		const TypedArray<StringName> defined = map->get_actions();
		HashSet<String> known;
		Array defined_names;
		for (int i = 0; i < defined.size(); i++) {
			known.insert(String(defined[i]));
			defined_names.push_back(String(defined[i]));
		}
		Vector<ActionUse> uses;
		int files_scanned = 0;
		int lines_scanned = 0;
		for (int f = 0; f < files.size(); f++) {
			const String path = files[f];
			if (!include_addons && path.begins_with("res://addons/")) {
				continue;
			}
			Ref<FileAccess> file = FileAccess::open(path, FileAccess::READ);
			if (file.is_null()) {
				continue;
			}
			const PackedStringArray lines = file->get_as_utf8_string().split("\n");
			files_scanned++;
			for (int i = 0; i < lines.size(); i++) {
				lines_scanned++;
				const String &line = lines[i];
				int from = 0;
				while (true) {
					const int at = line.find("is_action", from);
					const int tscn_at = line.find("action = &\"", from);
					if (at < 0 && tscn_at < 0) {
						break;
					}
					const bool tscn_form = at < 0 || (tscn_at >= 0 && tscn_at < at);
					const int cursor = tscn_form ? tscn_at + 10 : at + 9;
					const String literal = _quoted_after(line, cursor);
					from = MAX(at, tscn_at) + 1;
					if (literal.is_empty() || uses.size() >= 512) {
						continue;
					}
					ActionUse use;
					use.name = literal;
					use.file = path;
					use.line = i + 1;
					uses.push_back(use);
				}
			}
		}
		Array missing;
		Array used;
		HashSet<String> seen_used;
		for (int i = 0; i < uses.size(); i++) {
			if (!seen_used.has(uses[i].name)) {
				seen_used.insert(uses[i].name);
				Dictionary item;
				item["name"] = uses[i].name;
				item["defined"] = known.has(uses[i].name);
				used.push_back(item);
			}
			if (known.has(uses[i].name) || missing.size() >= 200) {
				continue;
			}
			Dictionary item;
			item["name"] = uses[i].name;
			item["file"] = uses[i].file;
			item["line"] = uses[i].line;
			item["reason"] = "code names this action but InputMap has no such action";
			missing.push_back(item);
		}
		Array unused;
		for (int i = 0; i < defined_names.size(); i++) {
			// Built-in ui_* actions always exist and are never named in project
			// code; only actions this project actually declares are worth
			// reporting as unused.
			const String action_name = String(defined_names[i]);
			if (ProjectSettings::get_singleton() == nullptr ||
					!ProjectSettings::get_singleton()->has_setting("input/" + action_name)) {
				continue;
			}
			if (!seen_used.has(action_name)) {
				unused.push_back(action_name);
			}
		}
		Dictionary data;
		data["missing"] = missing;
		data["missing_count"] = missing.size();
		data["used"] = used;
		data["used_count"] = used.size();
		data["defined"] = defined_names;
		data["defined_count"] = defined_names.size();
		data["unused"] = unused;
		data["unused_count"] = unused.size();
		data["files_scanned"] = files_scanned;
		data["lines_scanned"] = lines_scanned;
		if (!missing.is_empty()) {
			data["fix"] = "Add the action with project.input action=set, or fix the name in the file named by each entry.";
		}
		return ToolResult::success(data);
	}

	if (action == "get") {
		if (!map->has_action(StringName(name))) {
			Dictionary data;
			data["name"] = name;
			return project_failure("not_found", "input action does not exist", data);
		}
		Dictionary data = input_action_to_dictionary(name);
		data["input_setting"] = ProjectSettings::get_singleton() != nullptr && ProjectSettings::get_singleton()->has_setting("input/" + name);
		return ToolResult::success(data);
	}

	if (action == "set") {
		const bool exists = map->has_action(StringName(name));
		const Dictionary before = exists ? input_action_to_dictionary(name) : Dictionary();
		const double requested_deadzone = p_ctx.args.has("deadzone") ? double(p_ctx.args["deadzone"]) : -1.0;
		const bool set_deadzone = requested_deadzone >= 0.0;
		const double deadzone = set_deadzone ? requested_deadzone : (exists ? map->action_get_deadzone(StringName(name)) : 0.5);
		if (set_deadzone && deadzone > 1.0) {
			return project_failure("invalid_params", "deadzone must be between 0 and 1");
		}
		Vector<Ref<InputEvent>> parsed_events;
		if (p_ctx.args.has("events")) {
			if (p_ctx.args["events"].get_type() != Variant::ARRAY) {
				return project_failure("invalid_params", "events must be an array");
			}
			const Array events = p_ctx.args["events"];
			if (events.size() > 64) {
				return project_failure("too_large", "an action accepts at most 64 events in one call");
			}
			for (int i = 0; i < events.size(); i++) {
				if (events[i].get_type() != Variant::DICTIONARY) {
					return project_failure("invalid_params", "each event must be an object");
				}
				Ref<InputEvent> event;
				String error;
				if (!input_event_from_dictionary(events[i], event, error)) {
					Dictionary data;
					data["event_index"] = i;
					data["reason"] = error;
					return project_failure("invalid_params", "input event is invalid", data);
				}
				parsed_events.push_back(event);
			}
		}
		const bool merge = p_ctx.args.has("merge") ? bool(p_ctx.args["merge"]) : false;
		Dictionary data;
		data["name"] = name;
		data["before"] = before;
		data["deadzone"] = deadzone;
		data["event_count"] = p_ctx.args.has("events") ? parsed_events.size() : (before.is_empty() ? 0 : int(before.get("event_count", 0)));
		data["merge"] = merge;
		data["created"] = !exists;
		if (p_ctx.dry_run) {
			data["would_set"] = true;
			data["saved"] = false;
			return ToolResult::success(data);
		}
		if (!exists) {
			map->add_action(StringName(name), float(deadzone));
		} else {
			map->action_set_deadzone(StringName(name), float(deadzone));
		}
		if (p_ctx.args.has("events")) {
			if (!merge) {
				map->action_erase_events(StringName(name));
			}
			for (int i = 0; i < parsed_events.size(); i++) {
				map->action_add_event(StringName(name), parsed_events[i]);
			}
		}
		sync_input_setting(name);
		const Dictionary after = input_action_to_dictionary(name);
		data["after"] = after;
		data["event_count"] = after.get("event_count", 0);
		data["saved"] = false;
		if (save) {
			bool saved = false;
			const Error error = save_project_settings(saved);
			data["saved"] = saved;
			data["save_error"] = int(error);
		}
		return ToolResult::success(data);
	}

	if (action == "erase") {
		if (!map->has_action(StringName(name))) {
			Dictionary data;
			data["name"] = name;
			return project_failure("not_found", "input action does not exist", data);
		}
		Dictionary data;
		data["name"] = name;
		data["before"] = input_action_to_dictionary(name);
		data["saved"] = false;
		if (p_ctx.dry_run) {
			data["would_erase"] = true;
			return ToolResult::success(data);
		}
		map->erase_action(StringName(name));
		if (ProjectSettings::get_singleton() != nullptr) {
			ProjectSettings::get_singleton()->clear("input/" + name);
		}
		data["erased"] = true;
		if (save) {
			bool saved = false;
			const Error error = save_project_settings(saved);
			data["saved"] = saved;
			data["save_error"] = int(error);
		}
		return ToolResult::success(data);
	}

	return project_failure("invalid_params", "action must be list, get, set or erase");
}

ToolResult tool_project_autoload(ToolContext &p_ctx) {
	ProjectSettings *settings = ProjectSettings::get_singleton();
	if (settings == nullptr) {
		return project_failure("unsupported", "ProjectSettings singleton is unavailable");
	}
	const String action = String(p_ctx.args.get("action", "list")).strip_edges().to_lower();
	const String name = String(p_ctx.args.get("name", "")).strip_edges();
	const bool save = p_ctx.args.has("save") ? bool(p_ctx.args["save"]) : true;

	auto parse_value = [](const Variant &p_value, String &r_path, bool &r_enabled) {
		String raw = String(p_value);
		r_enabled = raw.begins_with("*");
		r_path = r_enabled ? raw.substr(1) : raw;
	};

	if (action == "list") {
		Array autoloads;
		List<PropertyInfo> properties;
		settings->get_property_list(&properties);
		for (const PropertyInfo &info : properties) {
			const String property = String(info.name);
			if (!property.begins_with("autoload/")) {
				continue;
			}
			const String autoload_name = property.trim_prefix("autoload/");
			String path;
			bool enabled = false;
			parse_value(settings->get_setting(property), path, enabled);
			Dictionary item;
			item["name"] = autoload_name;
			item["path"] = path;
			item["enabled"] = enabled;
			autoloads.push_back(item);
			if (autoloads.size() >= 256) {
				break;
			}
		}
		Dictionary data;
		data["autoloads"] = autoloads;
		data["count"] = autoloads.size();
		return ToolResult::success(data);
	}

	if (name.is_empty()) {
		return project_failure("invalid_params", "name is required");
	}
	if (!input_action_name_ok(name)) {
		return project_failure("invalid_params", "autoload name must be a simple name without '/', '\\\\' or '..'");
	}
	const String key = "autoload/" + name;

	if (action == "get") {
		if (!settings->has_setting(key)) {
			Dictionary data;
			data["name"] = name;
			return project_failure("not_found", "autoload does not exist", data);
		}
		String path;
		bool enabled = false;
		parse_value(settings->get_setting(key), path, enabled);
		Dictionary data;
		data["name"] = name;
		data["path"] = path;
		data["enabled"] = enabled;
		data["exists"] = true;
		return ToolResult::success(data);
	}

	if (action == "set") {
		const String path = String(p_ctx.args.get("path", "")).strip_edges();
		if (!autoload_path_ok(path)) {
			Dictionary data;
			data["path"] = path;
			data["fix"] = "use an existing res:// .gd or .tscn file inside the project";
			return project_failure("invalid_params", "autoload path must be an existing res:// .gd or .tscn file", data);
		}
		const bool enabled = p_ctx.args.has("enabled") ? bool(p_ctx.args["enabled"]) : true;
		Dictionary before;
		if (settings->has_setting(key)) {
			String before_path;
			bool before_enabled = false;
			parse_value(settings->get_setting(key), before_path, before_enabled);
			before["path"] = before_path;
			before["enabled"] = before_enabled;
		}
		Dictionary data;
		data["name"] = name;
		data["path"] = path;
		data["enabled"] = enabled;
		data["before"] = before;
		data["created"] = before.is_empty();
		data["saved"] = false;
		if (p_ctx.dry_run) {
			data["would_set"] = true;
			return ToolResult::success(data);
		}
		settings->set_setting(key, (enabled ? "*" : "") + path);
		if (save) {
			bool saved = false;
			const Error error = save_project_settings(saved);
			data["saved"] = saved;
			data["save_error"] = int(error);
		}
		return ToolResult::success(data);
	}

	if (action == "erase") {
		if (!settings->has_setting(key)) {
			Dictionary data;
			data["name"] = name;
			return project_failure("not_found", "autoload does not exist", data);
		}
		String path;
		bool enabled = false;
		parse_value(settings->get_setting(key), path, enabled);
		Dictionary before;
		before["path"] = path;
		before["enabled"] = enabled;
		Dictionary data;
		data["name"] = name;
		data["before"] = before;
		data["saved"] = false;
		if (p_ctx.dry_run) {
			data["would_erase"] = true;
			return ToolResult::success(data);
		}
		settings->clear(key);
		data["erased"] = true;
		if (save) {
			bool saved = false;
			const Error error = save_project_settings(saved);
			data["saved"] = saved;
			data["save_error"] = int(error);
		}
		return ToolResult::success(data);
	}

	return project_failure("invalid_params", "action must be list, get, set or erase");
}

ToolResult tool_project_plugin(ToolContext &p_ctx) {
	const String action = String(p_ctx.args.get("action", "list")).strip_edges().to_lower();
	if (action == "list") {
		Dictionary data = scan_plugins();
		data["enabled_plugins"] = enabled_plugins();
		return ToolResult::success(data);
	}
	if (action != "enable" && action != "disable") {
		return project_failure("invalid_params", "action must be list, enable or disable");
	}
	const String requested = String(p_ctx.args.get("plugin", "")).strip_edges();
	if (requested.is_empty()) {
		return project_failure("precondition_failed", "plugin is required");
	}
	const Dictionary inventory = scan_plugins();
	const Array plugins = inventory.get("plugins", Array());
	Dictionary selected;
	for (int i = 0; i < plugins.size(); i++) {
		const Dictionary item = plugins[i];
		if (String(item.get("path", "")) == plugin_enabled_path(requested) ||
				String(item.get("name", "")) == requested ||
				String(item.get("directory", "")) == requested) {
			selected = item;
			break;
		}
	}
	if (selected.is_empty()) {
		Dictionary data;
		data["plugin"] = requested;
		data["available"] = plugins;
		return project_failure("not_found", "plugin was not found under res://addons", data);
	}
	const String path = String(selected.get("path", ""));
	PackedStringArray enabled = ProjectSettings::get_singleton()->get_setting("editor_plugins/enabled", PackedStringArray());
	Vector<String> next;
	for (int i = 0; i < enabled.size(); i++) {
		if (enabled[i] != path) {
			next.push_back(enabled[i]);
		}
	}
	const bool enable = action == "enable";
	if (enable) {
		next.push_back(path);
	}
	Dictionary data;
	data["plugin"] = path;
	data["name"] = selected.get("name", "");
	data["before"] = plugin_is_enabled(path, enabled);
	data["after"] = enable;
	data["enabled"] = enable;
	data["restart_required"] = data["before"] != data["after"];
	if (p_ctx.dry_run) {
		return ToolResult::success(data);
	}
	PackedStringArray next_array;
	for (int i = 0; i < next.size(); i++) {
		next_array.push_back(next[i]);
	}
	ProjectSettings::get_singleton()->set_setting("editor_plugins/enabled", next_array);
	const Error saved = ProjectSettings::get_singleton()->save();
	if (saved != OK) {
		data["reason"] = "save_failed";
		return project_failure("write_failed", "cannot save project.godot", data);
	}
	data["saved"] = true;
	return ToolResult::success(data);
}

static ToolResult _project_create(ToolContext &p_ctx) {
	const String requested_path = String(p_ctx.args.get("path", "")).strip_edges();
	if (requested_path.is_empty()) {
		return project_failure("precondition_failed", "path is required");
	}
	String absolute;
	if (requested_path.begins_with("res://")) {
		const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(requested_path);
		if (!resolved.ok) {
			Dictionary data;
			data["path"] = requested_path;
			data["reason"] = resolved.error_code;
			return project_failure(resolved.error_code, resolved.error_message, data);
		}
		absolute = resolved.absolute;
	} else if (requested_path.is_absolute_path()) {
		absolute = requested_path.simplify_path();
	} else {
		return project_failure("invalid_params", "path must be res://... or an absolute path");
	}
	if (!p_ctx.confirmed && !p_ctx.dry_run) {
		Dictionary data;
		data["path"] = absolute;
		data["confirm_request"] = "create a new Godot project at " + absolute;
		data["fix"] = "call request_confirmation() or retry with the confirm_token returned by this response";
		return project_failure("confirmation_required", "project creation requires confirmation", data);
	}
	if (DirAccess::dir_exists_absolute(absolute) || FileAccess::exists(absolute)) {
		Dictionary data;
		data["path"] = absolute;
		return project_failure("already_exists", "target path already exists", data);
	}
	const String project_name = String(p_ctx.args.get("name", absolute.get_file())).strip_edges();
	const String renderer = String(p_ctx.args.get("renderer", "gl_compatibility")).strip_edges();
	if (renderer != "gl_compatibility" && renderer != "forward_plus" && renderer != "mobile") {
		return project_failure("invalid_params", "renderer must be gl_compatibility, forward_plus or mobile");
	}
	if (project_name.is_empty()) {
		return project_failure("invalid_params", "name must not be empty");
	}
	String main_scene = String(p_ctx.args.get("main_scene", "main.tscn")).strip_edges();
	if (main_scene.begins_with("res://")) {
		main_scene = main_scene.trim_prefix("res://");
	}
	if (main_scene.is_empty() || main_scene.is_absolute_path() || main_scene.contains("..") ||
			main_scene.get_extension().to_lower() != "tscn") {
		return project_failure("invalid_params", "main_scene must be a relative .tscn path inside the project");
	}
	const String main_scene_absolute = absolute.path_join(main_scene);
	Dictionary data;
	data["path"] = absolute;
	data["name"] = project_name;
	data["exists"] = false;
	Array files;
	files.push_back("project.godot");
	files.push_back(main_scene);
	files.push_back("main.gd");
	data["files"] = files;
	data["main_scene"] = "res://" + main_scene;
	if (p_ctx.dry_run) {
		return ToolResult::success(data);
	}
	const String safe_name = project_name.replace("\"", "'");
	const String project_text = vformat(
			"; Engine configuration file.\n"
			"config_version=5\n\n"
			"[application]\n\n"
			"config/name=\"%s\"\n"
			"run/main_scene=\"res://%s\"\n\n"
			"[display]\n\n"
			"window/size/viewport_width=1152\n"
			"window/size/viewport_height=648\n"
			"window/stretch/mode=\"canvas_items\"\n\n"
			"[rendering]\n\n"
			"renderer/rendering_method=\"%s\"\n",
			safe_name, main_scene, renderer);
	const String scene_text =
			"[gd_scene load_steps=2 format=3]\n\n"
			"[ext_resource type=\"Script\" path=\"res://main.gd\" id=\"1_main\"]\n\n"
			"[node name=\"Main\" type=\"Node2D\"]\n"
			"script = ExtResource(\"1_main\")\n";
	const String script_text =
			"extends Node2D\n\n"
			"func _ready() -> void:\n"
			"\tprint(\"PROJECT_READY\")\n";
	const String project_file = absolute.path_join("project.godot");
	const String script_file = absolute.path_join("main.gd");

	// G230: the three bootstrap files enter the review overlay; the project
	// directory itself is created only when the user applies the change.
	if (p_ctx.stage_writes && p_ctx.host != nullptr && !p_ctx.session_id.is_empty()) {
		Array staged_files;
		Vector<String> staged_paths;
		struct StageItem {
			String path;
			String text;
		};
		const StageItem items[] = {
			{ project_file, project_text },
			{ main_scene_absolute, scene_text },
			{ script_file, script_text },
		};
		for (const StageItem &item : items) {
			String stage_error;
			if (!p_ctx.host->stage_text_file(p_ctx.session_id, item.path, item.path, String(), false, false,
						item.text, true, false, stage_error)) {
				for (int i = 0; i < staged_paths.size(); i++) {
					p_ctx.host->discard_staged_files(p_ctx.session_id, staged_paths[i]);
				}
				Dictionary fail = data;
				fail["reason"] = "staging_failed";
				return project_failure("write_failed", stage_error, fail);
			}
			staged_paths.push_back(item.path);
			Dictionary staged;
			staged["path"] = item.path;
			staged["before_exists"] = false;
			staged["before_text"] = String();
			staged["after_exists"] = true;
			staged_files.push_back(staged);
		}
		data["staged"] = true;
		data["created"] = false;
		data["written"] = false;
		data["staged_files"] = staged_files;
		return ToolResult::success(data);
	}

	if (DirAccess::make_dir_recursive_absolute(main_scene_absolute.get_base_dir()) != OK) {
		return project_failure("write_failed", "cannot create project directory", data);
	}
	String write_error;
	if (!write_text_file(project_file, project_text, write_error) ||
			!write_text_file(main_scene_absolute, scene_text, write_error) ||
			!write_text_file(script_file, script_text, write_error)) {
		remove_tree(absolute);
		return project_failure("write_failed", write_error, data);
	}
	data["created"] = true;
	data["open_hint"] = "engine.relaunch(project_path=...)";
	return ToolResult::success(data);
}

#ifdef TOOLS_ENABLED
ToolResult tool_export_preset(ToolContext &p_ctx) {
	EditorExport *export_node = export_singleton();
	if (export_node == nullptr) {
		return project_failure("unsupported", "EditorExport singleton is unavailable");
	}
	const String action = String(p_ctx.args.get("action", "list")).strip_edges().to_lower();
	if (action == "list") {
		Array presets;
		for (int i = 0; i < export_node->get_export_preset_count(); i++) {
			Ref<EditorExportPreset> preset = export_node->get_export_preset(i);
			if (preset.is_valid()) {
				presets.push_back(preset_to_dictionary(preset));
			}
		}
		Dictionary data;
		data["presets"] = presets;
		data["count"] = presets.size();
		return ToolResult::success(data);
	}
	if (action == "remove") {
		const String name = String(p_ctx.args.get("name", "")).strip_edges();
		const int index = find_preset(name);
		if (index < 0) {
			return project_failure("not_found", "export preset was not found");
		}
		Dictionary data;
		data["name"] = name;
		data["index"] = index;
		if (p_ctx.dry_run) {
			return ToolResult::success(data);
		}
		export_node->remove_export_preset(index);
		const Error saved = save_preset_config();
		if (saved != OK) {
			return project_failure("write_failed", "cannot save export_presets.cfg");
		}
		data["removed"] = true;
		return ToolResult::success(data);
	}
	if (action != "upsert") {
		return project_failure("invalid_params", "action must be list, upsert or remove");
	}
	const String name = String(p_ctx.args.get("name", "")).strip_edges();
	if (name.is_empty()) {
		return project_failure("precondition_failed", "name is required");
	}
	int index = find_preset(name);
	Ref<EditorExportPreset> preset;
	if (index >= 0) {
		preset = export_node->get_export_preset(index);
	} else {
		String platform_name = String(p_ctx.args.get("platform", "")).strip_edges();
		if (platform_name.is_empty() && export_node->get_export_platform_count() > 0) {
			platform_name = export_node->get_export_platform(0)->get_name();
		}
		if (platform_name.is_empty()) {
			return project_failure("precondition_failed", "platform is required when no export platform is registered");
		}
		Ref<EditorExportPlatform> platform;
		for (int i = 0; i < export_node->get_export_platform_count(); i++) {
			if (export_node->get_export_platform(i)->get_name() == platform_name) {
				platform = export_node->get_export_platform(i);
				break;
			}
		}
		if (platform.is_null()) {
			Array available;
			for (int i = 0; i < export_node->get_export_platform_count(); i++) {
				available.push_back(export_node->get_export_platform(i)->get_name());
			}
			Dictionary data;
			data["platform"] = platform_name;
			data["available"] = available;
			return project_failure("not_found", "export platform was not found", data);
		}
		preset = platform->create_preset();
		preset->set_name(name);
	}
	if (p_ctx.args.has("platform")) {
		const String platform_name = String(p_ctx.args["platform"]).strip_edges();
		if (!platform_name.is_empty() && (!preset->get_platform().is_valid() || preset->get_platform()->get_name() != platform_name)) {
			return project_failure("invalid_params", "platform cannot be changed on an existing preset");
		}
	}
	if (p_ctx.dry_run) {
		Dictionary preview = preset_to_dictionary(preset);
		if (p_ctx.args.has("export_path")) {
			preview["export_path"] = String(p_ctx.args["export_path"]);
		}
		if (p_ctx.args.has("export_filter")) {
			const String filter = String(p_ctx.args["export_filter"]);
			if (!valid_filter_name(filter)) {
				return project_failure("invalid_params", "export_filter must be all_resources, scenes, resources, exclude or customized");
			}
			preview["export_filter"] = filter;
		}
		if (p_ctx.args.has("include_filter")) {
			preview["include_filter"] = String(p_ctx.args["include_filter"]);
		}
		if (p_ctx.args.has("exclude_filter")) {
			preview["exclude_filter"] = String(p_ctx.args["exclude_filter"]);
		}
		if (p_ctx.args.has("runnable")) {
			preview["runnable"] = bool(p_ctx.args["runnable"]);
		}
		if (p_ctx.args.has("custom_features")) {
			preview["custom_features"] = String(p_ctx.args["custom_features"]);
		}
		if (p_ctx.args.has("options")) {
			if (p_ctx.args["options"].get_type() != Variant::DICTIONARY) {
				return project_failure("invalid_params", "options must be a dictionary");
			}
			Dictionary options = preview["options"];
			options = options.duplicate();
			const Dictionary requested = p_ctx.args["options"];
			const Array keys = requested.keys();
			for (int i = 0; i < keys.size(); i++) {
				const String key = keys[i];
				if (!preset->has(StringName(key))) {
					return project_failure("invalid_params", "unknown export option: " + key);
				}
				options[key] = requested[keys[i]];
			}
			preview["options"] = options;
		}
		preview["dry_run"] = true;
		return ToolResult::success(preview);
	}
	if (p_ctx.args.has("export_path")) {
		preset->set_export_path(String(p_ctx.args["export_path"]));
	}
	if (p_ctx.args.has("export_filter")) {
		String error;
		if (!set_preset_filter(preset.ptr(), String(p_ctx.args["export_filter"]), error)) {
			return project_failure("invalid_params", error);
		}
	}
	if (p_ctx.args.has("include_filter")) {
		preset->set_include_filter(String(p_ctx.args["include_filter"]));
	}
	if (p_ctx.args.has("exclude_filter")) {
		preset->set_exclude_filter(String(p_ctx.args["exclude_filter"]));
	}
	if (p_ctx.args.has("runnable")) {
		preset->set_runnable(bool(p_ctx.args["runnable"]));
	}
	if (p_ctx.args.has("custom_features")) {
		preset->set_custom_features(String(p_ctx.args["custom_features"]));
	}
	if (p_ctx.args.has("options")) {
		if (p_ctx.args["options"].get_type() != Variant::DICTIONARY) {
			return project_failure("invalid_params", "options must be a dictionary");
		}
		const Dictionary options = p_ctx.args["options"];
		const Array keys = options.keys();
		for (int i = 0; i < keys.size(); i++) {
			const String key = keys[i];
			bool valid = false;
			preset->set(StringName(key), options[keys[i]], &valid);
			if (!valid) {
				return project_failure("invalid_params", "unknown export option: " + key);
			}
		}
	}
	Dictionary data = preset_to_dictionary(preset);
	if (index < 0) {
		export_node->add_export_preset(preset);
	}
	const Error saved = save_preset_config();
	if (saved != OK) {
		return project_failure("write_failed", "cannot save export_presets.cfg");
	}
	data["saved"] = true;
	return ToolResult::success(data);
}

ToolResult tool_export_run(ToolContext &p_ctx) {
	EditorExport *export_node = export_singleton();
	if (export_node == nullptr) {
		return project_failure("unsupported", "EditorExport singleton is unavailable");
	}
	const String name = String(p_ctx.args.get("name", "")).strip_edges();
	const int index = find_preset(name);
	if (index < 0) {
		return project_failure("not_found", "export preset was not found");
	}
	Ref<EditorExportPreset> preset = export_node->get_export_preset(index);
	if (preset.is_null() || preset->get_platform().is_null()) {
		return project_failure("unsupported", "export preset has no platform");
	}
	const bool debug = p_ctx.args.has("debug") ? bool(p_ctx.args["debug"]) : false;
	String output = String(p_ctx.args.get("output", preset->get_export_path())).strip_edges();
	if (output.is_empty()) {
		return project_failure("precondition_failed", "output is required when the preset has no export_path");
	}
	if (output.begins_with("res://")) {
		output = ProjectSettings::get_singleton()->globalize_path(output);
	} else if (!output.is_absolute_path()) {
		output = ProjectSettings::get_singleton()->globalize_path("res://").path_join(output);
	}
	output = output.simplify_path();
	String error;
	bool missing_templates = false;
	const bool can_export = preset->get_platform()->can_export(preset, error, missing_templates, debug);
	Dictionary data;
	data["preset"] = name;
	data["output"] = output;
	data["debug"] = debug;
	data["can_export"] = can_export;
	data["missing_templates"] = missing_templates;
	data["template_status"] = missing_templates ? "missing" : (can_export ? "ready" : "unavailable");
	if (missing_templates) {
		data["template_hint"] = "Install export templates matching this editor build (Editor > Manage Export Templates) before exporting.";
	}
	if (!error.is_empty()) {
		data["export_error"] = error;
	}
	if (p_ctx.dry_run) {
		data["dry_run"] = true;
		return ToolResult::success(data);
	}
	if (!p_ctx.confirmed) {
		data["confirm_request"] = "export preset '" + name + "' to " + output;
		data["fix"] = "call request_confirmation() or retry with the confirm_token returned by this response";
		return project_failure("confirmation_required", "export requires confirmation", data);
	}
	if (!can_export) {
		return project_failure("export_unavailable", "export configuration is not runnable", data);
	}
	const Error make_dir = DirAccess::make_dir_recursive_absolute(output.get_base_dir());
	if (make_dir != OK && make_dir != ERR_ALREADY_EXISTS) {
		return project_failure("write_failed", "cannot create export directory", data);
	}
	const Error exported = preset->get_platform()->export_project(preset, debug, output, 0, false);
	if (exported != OK) {
		data["error"] = int(exported);
		return project_failure("export_failed", "export_project failed", data);
	}
	if (!FileAccess::exists(output)) {
		return project_failure("export_failed", "export finished without an output file", data);
	}
	data["exported"] = true;
	data["size"] = int64_t(FileAccess::get_size(output));
	return ToolResult::success(data);
}
#else
ToolResult tool_export_preset(ToolContext &p_ctx) {
	(void)p_ctx;
	return project_failure("unsupported", "export preset tools require the editor build");
}

ToolResult tool_export_run(ToolContext &p_ctx) {
	(void)p_ctx;
	return project_failure("unsupported", "export.run requires the editor build");
}
#endif // TOOLS_ENABLED

// G295: the acceptance contract, exposed to the model. `read` hands over the
// machine-readable definition of done; `check` runs exactly the static checks
// the LLM turn gate and the playtest preflight use, so a model can see its own
// violations before it summarizes instead of learning them from the harness
// afterwards. Read-only: the contract is authored by the user or the harness,
// never by the agent that is being graded by it.
ToolResult tool_project_acceptance(ToolContext &p_ctx) {
	const ProjectSettings *settings = ProjectSettings::get_singleton();
	if (settings == nullptr) {
		return project_failure("unsupported", "ProjectSettings singleton is unavailable");
	}
	const String root = settings->globalize_path("res://");
	const String action = String(p_ctx.args.get("action", "check")).strip_edges().to_lower();
	if (action == "read") {
		const Dictionary loaded = acceptance_load_contract(root);
		Dictionary data;
		data["present"] = loaded.get("present", false);
		data["path"] = loaded.get("path", String());
		if (bool(loaded.get("present", false))) {
			data["contract"] = loaded.get("contract", Dictionary());
		}
		const String error = loaded.get("error", String());
		if (!error.is_empty()) {
			data["error"] = error;
			data["fix"] = TTR("The contract file is not valid JSON: fix it according to error, or delete it (deleting removes the acceptance gate)");
		} else if (!bool(loaded.get("present", false))) {
			data["hint"] = TTR("This project has no res://.agent/acceptance.json: follow the user brief and self-test with playtest.run before finishing.");
		}
		return ToolResult::success(data);
	}
	if (action == "check") {
		// G296: a team lead gets the execution clause too (did anyone actually
		// run the game after the last source write), not just the static contract.
		Dictionary data = p_ctx.host != nullptr
				? p_ctx.host->acceptance_report_for_chat(p_ctx.chat_id)
				: acceptance_check(root);
		if (!bool(data.get("present", false))) {
			data["hint"] = TTR("No acceptance contract; the check passes. If the user gave hard acceptance requirements, write them to res://.agent/acceptance.json so playtest.run and the finish gate can check them.");
		}
		if (!bool(data.get("ok", true))) {
			data["fix"] = TTR("Fix every item in violations using its fix, then call project.acceptance action=check again; after all pass, self-test with playtest.run.");
		}
		return ToolResult::success(data);
	}
	Array allowed;
	allowed.push_back("read");
	allowed.push_back("check");
	Dictionary data;
	data["allowed"] = allowed;
	data["fix"] = TTR("action must be read (read the contract) or check (static check against the contract); default is check");
	return project_failure("invalid_params", vformat("unknown action \"%s\"", action), data);
}

// The contract names the commands, but turning that JSON into working GDScript
// is exactly where a weak model stalls: it built the game, ran playtest, and
// still shipped no register_command. One call emits the wiring so the model
// only has to fill in what it actually observes.
ToolResult tool_project_acceptance_scaffold(ToolContext &p_ctx) {
	ProjectSettings *settings = ProjectSettings::get_singleton();
	if (settings == nullptr) {
		return project_failure("unsupported", "ProjectSettings singleton is unavailable");
	}
	const String root = settings->globalize_path("res://");
	const Dictionary loaded = acceptance_load_contract(root);
	if (!bool(loaded.get("present", false))) {
		Dictionary data;
		data["path"] = String(loaded.get("path", String()));
		data["hint"] = TTR("No res://.agent/acceptance.json, so there is nothing to scaffold. Finish with playtest.run, or write the contract first if the user gave hard requirements.");
		return project_failure("not_found", "no acceptance contract", data);
	}
	const Dictionary contract = loaded.get("contract", Dictionary());
	const Array commands = contract.get("commands", Array());

	Array required;
	for (int i = 0; i < commands.size(); i++) {
		const String name = String(commands[i]).strip_edges();
		if (!name.is_empty() && !required.has(name)) {
			required.push_back(name);
		}
	}
	if (required.is_empty()) {
		Dictionary data;
		data["hint"] = TTR("The contract lists no commands, so there is nothing to register. Add a \"commands\" array to res://.agent/acceptance.json if playtest must read game state.");
		return ToolResult::success(data);
	}

	// Command names are free-form JSON strings; GDScript method names are not.
	auto method_for = [](const String &p_name) {
		String out;
		for (int i = 0; i < p_name.length(); i++) {
			const char32_t c = p_name[i];
			const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
			out += ok ? String::chr(c) : String("_");
		}
		if (out.is_empty()) {
			out = "command";
		}
		if (out[0] >= '0' && out[0] <= '9') {
			out = "cmd_" + out;
		}
		return out;
	};

	String text;
	text += "# Generated by project.acceptance_scaffold from res://.agent/acceptance.json.\n";
	text += "# Registers every command the acceptance contract requires. Replace each\n";
	text += "# handler body with a real read of your game state: playtest asserts against\n";
	text += "# the keys you return here.\n";
	text += "extends Node\n\n";
	text += "func _ready() -> void:\n";
	text += "\tif not Engine.has_singleton(\"AgentHost\"):\n";
	text += "\t\treturn\n";
	text += "\tvar host: Object = Engine.get_singleton(\"AgentHost\")\n";
	for (int i = 0; i < required.size(); i++) {
		const String name = required[i];
		text += vformat("\thost.register_command(\"%s\", {}, _state_%s)\n", name, method_for(name));
	}
	text += "\n";
	for (int i = 0; i < required.size(); i++) {
		const String name = required[i];
		text += vformat("func _state_%s() -> Dictionary:\n", method_for(name));
		text += vformat("\t# TODO: return the live state that \"%s\" is asserted on.\n", name);
		text += "\treturn {}\n\n";
	}

	const String path = String(p_ctx.args.get("path", "res://agent_acceptance.gd")).strip_edges();
	if (!path.begins_with("res://") || path.contains("..") || path.contains("\\") || !path.ends_with(".gd")) {
		return project_failure("invalid_params", "path must be a res:// .gd file");
	}
	const bool write = p_ctx.args.has("write") ? bool(p_ctx.args["write"]) : true;
	const bool overwrite = p_ctx.args.has("overwrite") ? bool(p_ctx.args["overwrite"]) : false;
	const String abs = settings->globalize_path(path);

	Dictionary data;
	data["path"] = path;
	data["commands"] = required;
	data["text"] = text;
	data["written"] = false;

	if (!write) {
		return ToolResult::success(data);
	}
	if (FileAccess::exists(abs) && !overwrite) {
		data["fix"] = TTR("The file already exists: pass overwrite=true to replace it, or write the scaffold to another path");
		return project_failure("precondition_failed", "target exists", data);
	}
	if (p_ctx.dry_run) {
		data["would_write"] = true;
		return ToolResult::success(data);
	}

	const String dir = abs.get_base_dir();
	if (!DirAccess::dir_exists_absolute(dir)) {
		DirAccess::make_dir_recursive_absolute(dir);
	}
	Ref<FileAccess> file = FileAccess::open(abs, FileAccess::WRITE);
	if (file.is_null()) {
		data["fix"] = TTR("Cannot write the scaffold: check that the project directory is writable");
		return project_failure("failed", "cannot open the scaffold path for writing", data);
	}
	file->store_string(text);
	file->close();
	data["written"] = true;

	const bool autoload = p_ctx.args.has("autoload") ? bool(p_ctx.args["autoload"]) : false;
	if (autoload) {
		const String autoload_name = String(p_ctx.args.get("autoload_name", "AgentAcceptance")).strip_edges();
		if (!input_action_name_ok(autoload_name)) {
			data["fix"] = TTR("autoload_name must be a simple name without '/', '\\\\' or '..'; the script itself was written");
			return project_failure("invalid_params", "invalid autoload_name", data);
		}
		settings->set_setting("autoload/" + autoload_name, "*" + path);
		bool saved = false;
		const Error error = save_project_settings(saved);
		data["autoload"] = autoload_name;
		data["autoload_saved"] = saved;
		data["autoload_save_error"] = int(error);
		if (!saved) {
			data["autoload_fix"] = TTR("The autoload was set in memory but project.godot did not save; fix the save error before running the game");
		}
	}

	data["next"] = TTR("Fill each handler with the real state, then call project.acceptance action=check and playtest.run");
	return ToolResult::success(data);
}

} // namespace agent
