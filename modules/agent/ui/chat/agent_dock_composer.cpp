/**************************************************************************/
/*  agent_dock_composer.cpp                                               */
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

#include "ui/dock/agent_dock.h"
#include "ui/shared/ui_detail.h"
#include "ui/shared/ui_names.h"
#include "ui/shared/ui_theme_variants.h"
#include "ui/widgets/agent_atmosphere_control.h"
#include "ui/widgets/agent_composer_input.h"
#include "ui/widgets/agent_dock_resize_handle.h"

#ifdef TOOLS_ENABLED

#include "agent_host.h"
#include "llm/llm_providers.h"
#include "llm/message_content_util.h"
#include "visual/execution_presentation.h"
#include "visual/preview_service.h"

#include "core/agent_prompt.h"
#include "core/config/project_settings.h"
#include "core/input/input_event.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/http_client.h"
#include "core/io/image.h"
#include "core/io/json.h"
#include "core/io/resource.h"
#include "core/io/resource_loader.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/message_queue.h"
#include "core/object/script_language.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/string/translation_server.h"
#include "core/templates/hash_set.h"
#include "editor/docks/filesystem_dock.h"
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/export/editor_export.h"
#include "editor/gui/editor_bottom_panel.h"
#include "editor/inspector/editor_inspector.h"
#include "editor/inspector/editor_property_name_processor.h"
#include "editor/inspector/editor_resource_picker.h"
#include "editor/script/script_editor_base.h"
#include "editor/script/script_editor_plugin.h"
#include "editor/settings/editor_settings.h"
#include "editor/themes/editor_atmosphere.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/center_container.h"
#include "scene/gui/check_box.h"
#include "scene/gui/check_button.h"
#include "scene/gui/color_rect.h"
#include "scene/gui/dialogs.h"
#include "scene/gui/grid_container.h"
#include "scene/gui/item_list.h"
#include "scene/gui/label.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/margin_container.h"
#include "scene/gui/menu_button.h"
#include "scene/gui/option_button.h"
#include "scene/gui/panel.h"
#include "scene/gui/panel_container.h"
#include "scene/gui/popup.h"
#include "scene/gui/progress_bar.h"
#include "scene/gui/rich_text_label.h"
#include "scene/gui/scroll_container.h"
#include "scene/gui/separator.h"
#include "scene/gui/spin_box.h"
#include "scene/gui/split_container.h"
#include "scene/gui/tab_container.h"
#include "scene/gui/text_edit.h"
#include "scene/gui/texture_button.h"
#include "scene/gui/texture_rect.h"
#include "scene/gui/tree.h"
#include "scene/main/canvas_layer.h"
#include "scene/main/http_request.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "scene/resources/animation.h"
#include "scene/resources/gradient.h"
#include "scene/resources/gradient_texture.h"
#include "scene/resources/image_texture.h"
#include "scene/resources/style_box_flat.h"
#include "scene/resources/theme.h"
#include "servers/audio/audio_server.h"
#include "servers/display/display_server.h"

namespace agent {

using namespace ui_names;
using namespace ui_detail;

void AgentDock::_on_header_more_pressed(int p_id) {
	switch (p_id) {
		case 0:
			_reset_chat();
			break;
		case 1:
			_toggle_chat_history();
			break;
		case 2:
		case 9:
			_open_workbench();
			break;
		case 3:
			_review_changes_in_editor();
			break;
		case 4:
			_open_workbench();
			break;
		case 8:
			_open_preference_popup();
			break;
		case 10:
			_select_tier(0);
			break;
		case 5:
			_open_settings();
			break;
		case 6:
			_toggle_context();
			break;
		case 7:
			_toggle_chat_raw();
			break;
		case 11:
			_toggle_region_labels();
			break;
		default:
			break;
	}
}

void AgentDock::_refresh_game_context() {
	if (game_ui.context_scene == nullptr || game_ui.context_selection == nullptr ||
			game_ui.context_script == nullptr || game_ui.context_detail == nullptr) {
		return;
	}
	String scene_path;
	bool scene_open = false;
	String scene_label = TTR("No scene open");
	String selection_short;
	String selection_full;
	String script_path;
	String script_label = String::utf8("—");

	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor != nullptr) {
		Node *root = editor->get_edited_scene_root();
		if (root != nullptr) {
			scene_open = true;
			scene_path = root->get_scene_file_path();
			if (scene_path.is_empty()) {
				scene_label = root->get_name();
			} else {
				scene_label = scene_path.get_file();
			}
		}
		EditorSelection *selection = editor->get_selection();
		if (selection != nullptr) {
			const List<Node *> nodes = selection->get_full_selected_node_list();
			int shown = 0;
			for (Node *node : nodes) {
				if (node == nullptr) {
					continue;
				}
				const String node_path = root != nullptr ? String(root->get_path_to(node)) : String(node->get_name());
				if (shown < 2) {
					if (!selection_short.is_empty()) {
						selection_short += String::utf8("、");
					}
					selection_short += node->get_name();
				}
				if (!selection_full.is_empty()) {
					selection_full += String::utf8("；");
				}
				selection_full += vformat("%s (%s)", node_path, node->get_class());
				shown++;
			}
			if (shown > 2) {
				selection_short += vformat(String::utf8(" +%d"), shown - 2);
			}
		}
		ScriptEditor *script_editor = ScriptEditor::get_singleton();
		if (script_editor != nullptr) {
			ScriptEditorBase *current = script_editor->get_current_editor();
			if (current != nullptr) {
				const Ref<Resource> resource = current->get_edited_resource();
				if (resource.is_valid()) {
					script_path = resource->get_path();
					script_label = script_path.is_empty() ? resource->get_name() : script_path.get_file();
				}
			}
		}
	}

	game_ui.context_scene->set_text(scene_label);
	if (scene_path.is_empty()) {
		game_ui.context_scene->set_tooltip_text(!scene_open
						? TTR("No scene is currently open")
						: TTR("Unsaved scene: ") + scene_label);
	} else {
		game_ui.context_scene->set_tooltip_text(scene_path);
	}
	if (selection_short.is_empty()) {
		selection_short = String::utf8("—");
	}
	if (selection_full.is_empty()) {
		selection_full = TTR("No node selected");
	}
	game_ui.context_selection->set_text(selection_short);
	game_ui.context_selection->set_tooltip_text(selection_full);
	game_ui.context_script->set_text(script_label);
	game_ui.context_script->set_tooltip_text(script_path.is_empty()
					? TTR("No script open")
					: script_path);
	game_ui.context_detail->set_text(TTR("Selection {selection_short} | Script {script_label}").format(Dictionary({ { "selection_short", selection_short }, { "script_label", script_label } })));
	game_ui.context_detail->set_tooltip_text(TTR("Selected node: {selection_full}\nCurrent script: {v1}").format(Dictionary({ { "selection_full", selection_full }, { "v1", script_path.is_empty() ? TTR("No script open") : script_path } })));
	_sync_game_context_chips();
	_refresh_session_meta();
}

void AgentDock::_sync_game_context_chips() {
	if (game_ui.context_scene_chip != nullptr) {
		game_ui.context_scene_chip->set_visible(game_ui.context_show_scene);
	}
	if (game_ui.context_selection_chip != nullptr) {
		game_ui.context_selection_chip->set_visible(game_ui.context_show_selection);
	}
	if (game_ui.context_script_chip != nullptr) {
		game_ui.context_script_chip->set_visible(game_ui.context_show_script);
	}
	if (game_ui.context_add != nullptr) {
		PopupMenu *popup = game_ui.context_add->get_popup();
		if (popup != nullptr) {
			for (int i = 0; i < 3 && i < popup->get_item_count(); i++) {
				const bool active = i == 0 ? game_ui.context_show_scene
						: i == 1		   ? game_ui.context_show_selection
										   : game_ui.context_show_script;
				popup->set_item_checked(i, active);
			}
		}
	}
}

void AgentDock::_set_game_context_visible(int p_kind, bool p_visible) {
	switch (p_kind) {
		case 0:
			game_ui.context_show_scene = p_visible;
			break;
		case 1:
			game_ui.context_show_selection = p_visible;
			break;
		case 2:
			game_ui.context_show_script = p_visible;
			break;
		default:
			return;
	}
	_sync_game_context_chips();
}

void AgentDock::_on_game_context_toggle(int p_kind) {
	bool next = false;
	switch (p_kind) {
		case 0:
			next = game_ui.context_show_scene;
			break;
		case 1:
			next = game_ui.context_show_selection;
			break;
		case 2:
			next = game_ui.context_show_script;
			break;
		default:
			return;
	}
	_set_game_context_visible(p_kind, !next);
}

void AgentDock::_focus_game_context(int p_kind) {
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor == nullptr) {
		return;
	}
	if (p_kind == 0) {
		Node *root = editor->get_edited_scene_root();
		if (root == nullptr) {
			if (chat_ui.status != nullptr) {
				chat_ui.status->set_text(TTR("No scene is currently open"));
			}
			return;
		}
		editor->set_main_screen_editor(root->is_class("Node3D") ? "3D" : "2D");
		editor->edit_node(root);
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("Located the current scene in the editor"));
		}
		return;
	}
	if (p_kind == 1) {
		EditorSelection *selection = editor->get_selection();
		if (selection == nullptr) {
			return;
		}
		const List<Node *> nodes = selection->get_full_selected_node_list();
		const List<Node *>::Element *first = nodes.front();
		Node *node = first != nullptr ? first->get() : nullptr;
		if (node == nullptr) {
			if (chat_ui.status != nullptr) {
				chat_ui.status->set_text(TTR("No node selected"));
			}
			return;
		}
		editor->set_main_screen_editor(node->is_class("Node3D") ? "3D" : "2D");
		editor->edit_node(node);
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("Located the selected node in the editor"));
		}
		return;
	}
	if (p_kind == 2) {
		ScriptEditor *script_editor = ScriptEditor::get_singleton();
		ScriptEditorBase *current = script_editor != nullptr ? script_editor->get_current_editor() : nullptr;
		Ref<Resource> resource = current != nullptr ? current->get_edited_resource() : Ref<Resource>();
		Ref<Script> script = Ref<Script>(Object::cast_to<Script>(resource.ptr()));
		if (script.is_valid()) {
			editor->set_main_screen_editor("Script");
			editor->edit_script(script, -1, 0, true);
			if (chat_ui.status != nullptr) {
				chat_ui.status->set_text(TTR("Located the current script in the editor"));
			}
			return;
		}
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("No script open"));
		}
	}
}

void AgentDock::_on_game_context_chip_input(const Ref<InputEvent> &p_event, int p_kind) {
	const Ref<InputEventMouseButton> mouse_button = p_event;
	if (mouse_button.is_valid() && mouse_button->is_pressed() &&
			mouse_button->get_button_index() == MouseButton::LEFT) {
		_focus_game_context(p_kind);
		if (get_viewport() != nullptr) {
			get_viewport()->set_input_as_handled();
		}
	}
}

String AgentDock::_game_context_block() const {
	const String project_name = String(ProjectSettings::get_singleton()->get_setting("application/config/name", ""));
	String scene = game_ui.context_scene != nullptr ? game_ui.context_scene->get_text() : TTR("No scene open");
	if (game_ui.context_scene != nullptr) {
		const String scene_path = game_ui.context_scene->get_tooltip_text();
		if (!scene_path.is_empty() && scene_path != TTR("No scene is currently open")) {
			scene = scene_path;
		}
	}
	const String selection = game_ui.context_selection != nullptr ? game_ui.context_selection->get_text() : String::utf8("—");
	const String script = game_ui.context_script != nullptr ? game_ui.context_script->get_text() : String::utf8("—");
	const String detail = game_ui.context_detail != nullptr ? game_ui.context_detail->get_text() : TTR("Selection - | Script -");
	String block = TTR("(Project context: ");
	if (!project_name.is_empty()) {
		block += TTR("Project {project_name}; ").format(Dictionary({ { "project_name", project_name } }));
	}
	if (game_ui.context_show_scene && game_ui.context_show_selection && game_ui.context_show_script) {
		block += TTR("Scene {scene}; {detail})").format(Dictionary({ { "scene", scene }, { "detail", detail } }));
		return block;
	}
	bool wrote = false;
	if (game_ui.context_show_scene) {
		block += TTR("Scene {scene}").format(Dictionary({ { "scene", scene } }));
		wrote = true;
	}
	if (game_ui.context_show_selection) {
		if (wrote) {
			block += String::utf8("; ");
		}
		block += TTR("Selection {selection}").format(Dictionary({ { "selection", selection } }));
		wrote = true;
	}
	if (game_ui.context_show_script) {
		if (wrote) {
			block += String::utf8("; ");
		}
		block += TTR("Script {script}").format(Dictionary({ { "script", script } }));
		wrote = true;
	}
	if (!wrote) {
		block += TTR("No attached context");
	}
	block += String::utf8(")");
	return block;
}

String AgentDock::_game_action_prompt(int p_index) const {
	String prompt;
	switch (p_index) {
		case 0:
			prompt = TTR("Inspect the current scene's node tree, script attachments, signal connections, collision/navigation/material references. Report only issues that cause runtime errors, broken references, or obvious performance problems, and give directly actionable fixes.");
			break;
		case 1:
			prompt = TTR("Check the current script and scene for compile/runtime errors. Reproduce first, find the root cause and fix it, then run the relevant tests or launch the game to verify.");
			break;
		case 2:
			prompt = TTR("Build a minimal playable slice in the current scene: player control, collision, goal, win/lose conditions, restart. Modify the scene and scripts directly and make it work in the running game.");
			break;
		case 3:
			prompt = TTR("Run the main/current scene and collect console errors, warnings, frame time, and screenshots. Run for 10 seconds, then list the problems and suggest fixes.");
			break;
		case 4:
			prompt = TTR("Scan project resources for missing references, unused resources, abnormal import settings, and circular dependencies. List them by severity and give fix actions.");
			break;
		case 5:
			prompt = TTR("Check the export preset and build a Windows executable. Launch it once in a clean directory and confirm there are no missing resources, script errors, or startup crashes.");
			break;
		default:
			prompt = TTR("Read the current project and scene first, then tell me the three most important issues to address.");
			break;
	}
	return prompt + " " + _game_context_block();
}

void AgentDock::_insert_composer_text(const String &p_text) {
	if (chat_ui.input == nullptr) {
		return;
	}
	const String current = chat_ui.input->get_text();
	if (current.strip_edges().is_empty()) {
		chat_ui.input->set_text(p_text);
	} else {
		chat_ui.input->set_text(current + " " + p_text);
	}
	chat_ui.input->grab_focus();
	const int last_line = chat_ui.input->get_line_count() - 1;
	chat_ui.input->set_caret_line(last_line);
	chat_ui.input->set_caret_column(chat_ui.input->get_line(last_line).length());
}

Dictionary AgentDock::_artifact_attachment_info(const Variant &p_data) const {
	Dictionary info;
	String attachment_title = TTR("Dropped data");
	String subtitle;
	String icon = "File";
	Array attachment_paths;
	Array unsupported_paths;
	Ref<Texture2D> icon_texture;
	String clean = _artifact_context_text(p_data);
	const String context_prefix = TTR("(Dropped data: ");
	if (clean.begins_with(context_prefix)) {
		clean = clean.substr(context_prefix.length());
	}
	if (clean.ends_with(TTR(")"))) {
		clean = clean.substr(0, clean.length() - 1);
	}
	subtitle = clean.strip_edges();
	auto apply_path_attachment = [&](const Vector<String> &p_paths, const String &p_dir_label, const String &p_file_label, const String &p_subtitle) {
		const bool first_is_dir = _artifact_path_is_dir(p_paths[0]);
		attachment_title = p_paths[0].get_file();
		if (attachment_title.is_empty()) {
			attachment_title = first_is_dir ? p_dir_label : p_file_label;
		}
		if (p_paths.size() > 1) {
			attachment_title = TTR("{v} and {v1} more").format(Dictionary({ { "v", attachment_title }, { "v1", p_paths.size() } }));
		}
		subtitle = p_subtitle;
		icon = first_is_dir ? "Folder" : "File";
		if (!first_is_dir) {
			for (int i = 0; i < p_paths.size(); i++) {
				if (DirAccess::dir_exists_absolute(p_paths[i])) {
					continue;
				}
				if (_is_user_attachment_path(p_paths[i])) {
					attachment_paths.push_back(p_paths[i]);
				} else {
					unsupported_paths.push_back(p_paths[i]);
				}
			}
		}
	};

	if (p_data.get_type() == Variant::DICTIONARY) {
		const Dictionary payload = p_data;
		const String type = String(payload.get("type", ""));
		if (type == "nodes") {
			const Array nodes = payload.get("nodes", Array());
			if (!nodes.is_empty()) {
				const NodePath first_path = nodes[0];
				const String first = String(first_path);
				attachment_title = first.get_file();
				if (attachment_title.is_empty()) {
					attachment_title = "Scene nodes";
				}
				if (nodes.size() > 1) {
					attachment_title = TTR("{v} nodes").format(Dictionary({ { "v", nodes.size() } }));
				}
				subtitle = first;
				Node *first_node = nullptr;
				if (get_tree() != nullptr) {
					Node *scene_root = Object::cast_to<Node>(payload.get("scene_root", Variant()));
					if (scene_root == nullptr) {
						scene_root = get_tree()->get_edited_scene_root();
					}
					if (scene_root != nullptr) {
						first_node = scene_root->get_node_or_null(first_path);
					}
					if (first_node == nullptr && get_tree()->get_root() != nullptr) {
						first_node = get_tree()->get_root()->get_node_or_null(first_path);
					}
				}
				if (first_node != nullptr) {
					icon_texture = _class_icon(first_node->get_class(), "Node3D");
				}
			} else {
				attachment_title = "Scene nodes";
			}
			icon = "Node3D";
		} else if (type == "files" || type == "files_and_dirs") {
			const Vector<String> paths = _string_paths_from_variant(payload.get("files", Variant()));
			if (!paths.is_empty()) {
				apply_path_attachment(paths, TTR("Folder"), TTR("File"), paths[0]);
			}
		} else if (type == "os_files") {
			const Vector<String> paths = _string_paths_from_variant(payload.get("os_files", PackedStringArray()));
			const Array originals = payload.get("os_originals", Array());
			if (!paths.is_empty()) {
				apply_path_attachment(paths, TTR("Local folder"), TTR("Local file"), !originals.is_empty() ? String(originals[0]) : paths[0]);
			}
		} else if (type == "resource") {
			Resource *resource = Object::cast_to<Resource>(payload.get("resource", Variant()));
			if (resource != nullptr) {
				const String reference = _artifact_object_reference(resource);
				attachment_title = reference.get_file();
				if (_is_user_attachment_path(reference)) {
					attachment_paths.push_back(reference);
				}
				if (attachment_title.is_empty()) {
					attachment_title = resource->get_name();
				}
				if (attachment_title.is_empty()) {
					attachment_title = resource->get_class();
				}
				subtitle = resource->get_class();
				icon_texture = _class_icon(resource->get_class(), "File");
				const int frame = int(payload.get("frame", -1));
				if (frame >= 0) {
					subtitle += TTR(" | frame {v}").format(Dictionary({ { "v", frame + 1 } }));
				}
				const String animation = String(payload.get("animation", ""));
				if (!animation.is_empty()) {
					subtitle += vformat(String::utf8(" · %s"), animation);
				}
			}
		} else if (type == "obj_property") {
			const String property = String(payload.get("property", ""));
			Object *object = payload.get("object", Variant());
			attachment_title = property.is_empty()
					? TTR("Inspector property")
					: _localized_property_name(property, object != nullptr ? object->get_class() : String());
			subtitle = _artifact_object_reference(object);
			icon = "Edit";
		} else if (type == "property_array_element") {
			const String array_prefix = String(payload.get("property_array_prefix", ""));
			const int index = int(payload.get("index", -1));
			attachment_title = array_prefix.is_empty()
					? TTR("Item {v}").format(Dictionary({ { "v", index + 1 } }))
					: vformat(String::utf8("%s[%d]"), array_prefix, index);
			subtitle = _artifact_object_reference(payload.get("object", Variant()));
			icon = "Edit";
		} else if (type == "audio_bus_effect" || type == "move_audio_bus") {
			attachment_title = _artifact_audio_bus_text(int(payload.get("bus", payload.get("index", -1))));
			subtitle = type == "audio_bus_effect" ? TTR("Audio effect") : TTR("Audio bus");
			icon = type == "audio_bus_effect" ? "AudioEffect" : "AudioBusLayout";
		} else if (type == "animation_track") {
			const String track_path = String(payload.get("track_path", ""));
			const String group = String(payload.get("group", ""));
			attachment_title = !track_path.is_empty() ? track_path : (!group.is_empty() ? group : TTR("Animation track"));
			subtitle = TTR("Animation track");
			icon = "Animation";
		} else if (type == "skeleton_bone") {
			const String bone = _artifact_tree_item_text(payload.get("source", Variant()));
			attachment_title = bone.is_empty() ? TTR("Bone") : bone;
			subtitle = TTR("Bone");
			icon = "Skeleton3D";
		} else if (type == "script_list_element") {
			attachment_title = _artifact_script_text(payload.get("script_list_element", Variant()));
			subtitle = TTR("Script");
			icon = "Script";
		} else if (type == "autoload") {
			const Variant autoload_value = payload.get("autoloads", Variant());
			if (autoload_value.get_type() == Variant::PACKED_STRING_ARRAY) {
				const PackedStringArray autoloads = autoload_value;
				if (!autoloads.is_empty()) {
					attachment_title = autoloads[0];
				}
			} else if (autoload_value.get_type() == Variant::ARRAY) {
				const Array autoloads = autoload_value;
				if (!autoloads.is_empty()) {
					attachment_title = String(autoloads[0]);
				}
			}
			subtitle = TTR("Autoload");
			icon = "Node";
		} else if (type.is_empty() && payload.has("input_type")) {
			attachment_title = _artifact_action_text(payload);
			subtitle = TTR("Input map");
			icon = "Keyboard";
		} else if (type == "localization_editor_translation_item" || type == "localization_editor_pot_item") {
			const String item = _artifact_tree_item_text(payload.get("item", Variant()));
			attachment_title = item.is_empty() ? TTR("Translation entry") : item;
			subtitle = type == "localization_editor_translation_item" ? TTR("Translation") : TTR("Translation template");
			icon = "Translation";
		} else if (type == "export_preset") {
			const int index = int(payload.get("preset", -1));
			EditorExport *exporter = EditorExport::get_singleton();
			if (exporter != nullptr && index >= 0 && index < exporter->get_export_preset_count()) {
				const Ref<EditorExportPreset> preset = exporter->get_export_preset(index);
				if (preset.is_valid()) {
					attachment_title = preset->get_name();
				}
			}
			if (attachment_title == TTR("Dropped data")) {
				attachment_title = TTR("Export preset");
			}
			subtitle = TTR("Export preset");
			icon = "GodotFile";
		} else if (type == "export_patch") {
			attachment_title = TTR("Patch {v}").format(Dictionary({ { "v", int(payload.get("patch", 0)) + 1 } }));
			subtitle = TTR("Export patch");
			icon = "GodotFile";
		} else if (type == "create_favorite_drag") {
			const String class_name = String(payload.get("class", ""));
			attachment_title = class_name.is_empty() ? TTR("Create node") : class_name;
			subtitle = TTR("Create node");
			if (!class_name.is_empty()) {
				icon_texture = _class_icon(class_name, "Add");
			}
			icon = "Add";
		} else if (type.is_empty() && payload.has("id")) {
			const String name = String(payload.get("name", ""));
			attachment_title = name.is_empty() ? TTR("Node {v}").format(Dictionary({ { "v", int(payload.get("id", -1)) } })) : name;
			subtitle = TTR("Visual shader");
			icon = "Shader";
		}
	} else if (p_data.get_type() == Variant::STRING) {
		String path = p_data;
		if (path.begins_with("\"") && path.ends_with("\"") && path.length() > 1) {
			path = path.substr(1, path.length() - 2);
		}
		attachment_title = path == "." ? TTR("Scene root") : path.get_file();
		if (attachment_title.is_empty()) {
			attachment_title = TTR("Remote node");
		}
		subtitle = TTR("Remote scene node");
		icon = "Node3D";
		if (get_tree() != nullptr) {
			const NodePath node_path = path;
			Node *scene_root = get_tree()->get_edited_scene_root();
			Node *node = scene_root != nullptr ? scene_root->get_node_or_null(node_path) : nullptr;
			if (node == nullptr && get_tree()->get_root() != nullptr) {
				node = get_tree()->get_root()->get_node_or_null(node_path);
			}
			if (node != nullptr) {
				icon_texture = _class_icon(node->get_class(), "Node3D");
			}
		}
	} else if (p_data.get_type() == Variant::OBJECT) {
		Object *object = p_data;
		if (object != nullptr) {
			attachment_title = _artifact_object_reference(object).get_file();
			if (attachment_title.is_empty()) {
				attachment_title = object->get_class();
			}
			subtitle = object->get_class();
			icon = Object::cast_to<Node>(object) != nullptr ? "Node3D" : "File";
			icon_texture = _class_icon(object->get_class(), icon);
		}
	} else if (p_data.get_type() == Variant::ARRAY) {
		const Array array = p_data;
		attachment_title = TTR("{v} items").format(Dictionary({ { "v", array.size() } }));
		icon = "FileList";
	} else if (p_data.get_type() == Variant::PACKED_STRING_ARRAY) {
		const PackedStringArray paths = p_data;
		if (!paths.is_empty()) {
			const bool first_is_dir = _artifact_path_is_dir(paths[0]);
			attachment_title = paths[0].get_file();
			if (attachment_title.is_empty()) {
				attachment_title = first_is_dir ? TTR("Folder") : TTR("File");
			}
			if (paths.size() > 1) {
				attachment_title = TTR("{v} and {v1} more").format(Dictionary({ { "v", attachment_title }, { "v1", paths.size() } }));
			}
			subtitle = paths[0];
			icon = first_is_dir ? "Folder" : "File";
		}
	}

	if (attachment_title.strip_edges().is_empty()) {
		attachment_title = TTR("Dropped data");
	}
	if (subtitle.strip_edges().is_empty()) {
		subtitle = clean;
	}
	info["title"] = attachment_title;
	info["subtitle"] = subtitle;
	info["icon"] = icon;
	if (!unsupported_paths.is_empty()) {
		info["attachment_rejected"] = unsupported_paths.size();
		info["attachment_note"] = TTR("{v} files are not supported; supported: images, PDF, WAV/MP3, MP4/WEBM/MOV").format(Dictionary({ { "v", unsupported_paths.size() } }));
	}
	if (!attachment_paths.is_empty()) {
		info["attachment_paths"] = attachment_paths;
	}
	if (icon_texture.is_valid()) {
		info["icon_texture"] = icon_texture;
	}
	return info;
}

void AgentDock::_add_composer_attachment(const Variant &p_data, const String &p_context) {
	if (p_context.strip_edges().is_empty()) {
		return;
	}
	for (int i = 0; i < chat_ui.composer_attachment_data.size(); i++) {
		const Dictionary existing = chat_ui.composer_attachment_data[i];
		if (String(existing.get("context", "")) == p_context) {
			return;
		}
	}
	const Dictionary info = _artifact_attachment_info(p_data);
	Dictionary item;
	item["title"] = String(info.get("title", TTR("Dropped data")));
	item["subtitle"] = String(info.get("subtitle", ""));
	item["icon"] = String(info.get("icon", "File"));
	if (info.has("icon_texture")) {
		item["icon_texture"] = info["icon_texture"];
	}
	item["context"] = p_context;
	if (info.has("attachment_paths")) {
		item["attachment_paths"] = info["attachment_paths"];
	}
	item["attachment_rejected"] = info.get("attachment_rejected", 0);
	item["attachment_note"] = info.get("attachment_note", String());
	chat_ui.composer_attachment_data.push_back(item);
	_rebuild_composer_attachments();
	if (chat_ui.input != nullptr) {
		chat_ui.input->grab_focus();
	}
}

void AgentDock::_rebuild_composer_attachments() {
	if (chat_ui.composer_attachments == nullptr) {
		return;
	}
	while (chat_ui.composer_attachments->get_child_count() > 0) {
		Node *child = chat_ui.composer_attachments->get_child(0);
		chat_ui.composer_attachments->remove_child(child);
		child->queue_free();
	}
	chat_ui.composer_attachments->set_visible(!chat_ui.composer_attachment_data.is_empty());
	for (int i = 0; i < chat_ui.composer_attachment_data.size(); i++) {
		const Dictionary item = chat_ui.composer_attachment_data[i];
		const String attachment_note = String(item.get("attachment_note", String()));
		const bool has_rejected = int(item.get("attachment_rejected", 0)) > 0;
		PanelContainer *chip = memnew(PanelContainer);
		chip->set_name("ComposerAttachment" + itos(i));
		chip->set_meta("artifact_icon", String(item.get("icon", "File")));
		chip->add_theme_style_override("panel", _agent_stylebox(kAgentPanel2, kAgentBorder, 5, 6, 1));
		chip->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		chip->set_tooltip_text(has_rejected
						? String(item.get("context", "")) + "\n" + attachment_note
						: String(item.get("context", "")));
		chat_ui.composer_attachments->add_child(chip);

		HBoxContainer *row = memnew(HBoxContainer);
		row->set_theme_type_variation(ui_theme_variants::gap_variation(6));
		chip->add_child(row);

		Ref<Texture2D> icon;
		if (item.has("icon_texture")) {
			icon = item["icon_texture"];
		}
		if (icon.is_null()) {
			icon = _editor_icon(String(item.get("icon", "File")));
		}
		if (icon.is_valid()) {
			TextureRect *icon_rect = memnew(TextureRect);
			icon_rect->set_name("ComposerAttachmentIcon" + itos(i));
			icon_rect->set_texture(icon);
			icon_rect->set_custom_minimum_size(Size2(20, 20));
			icon_rect->set_expand_mode(TextureRect::EXPAND_IGNORE_SIZE);
			icon_rect->set_stretch_mode(TextureRect::STRETCH_KEEP_ASPECT_CENTERED);
			row->add_child(icon_rect);
		}

		VBoxContainer *texts = memnew(VBoxContainer);
		texts->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		texts->set_theme_type_variation(ui_theme_variants::gap_variation(0));
		row->add_child(texts);

		Label *title_label = memnew(Label);
		title_label->set_name("ComposerAttachmentTitle" + itos(i));
		title_label->set_text(String(item.get("title", TTR("Dropped data"))));
		title_label->set_clip_text(true);
		title_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		title_label->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
		title_label->add_theme_color_override("font_color", kAgentText);
		texts->add_child(title_label);

		Label *subtitle_label = memnew(Label);
		subtitle_label->set_name("ComposerAttachmentSubtitle" + itos(i));
		subtitle_label->set_text(has_rejected ? attachment_note : String(item.get("subtitle", "")));
		subtitle_label->set_clip_text(true);
		subtitle_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		subtitle_label->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
		subtitle_label->add_theme_color_override("font_color", has_rejected ? kAgentAmber : kAgentMuted);
		texts->add_child(subtitle_label);

		Button *remove = memnew(Button);
		remove->set_name("ComposerAttachmentClose" + itos(i));
		remove->set_text(String::utf8("×"));
		remove->set_flat(true);
		remove->set_tooltip_text(TTR("Remove attachment"));
		remove->set_focus_mode(Control::FOCUS_ALL);
		remove->set_theme_type_variation(ui_theme_variants::font_size_variation(15));
		remove->connect("pressed", callable_mp(this, &AgentDock::_remove_composer_attachment).bind(i));
		row->add_child(remove);
	}
}

void AgentDock::_remove_composer_attachment(int p_index) {
	if (p_index < 0 || p_index >= chat_ui.composer_attachment_data.size()) {
		return;
	}
	chat_ui.composer_attachment_data.remove_at(p_index);
	_rebuild_composer_attachments();
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(TTR("Attachment removed."));
	}
}

String AgentDock::_composer_attachment_context() const {
	String block;
	for (int i = 0; i < chat_ui.composer_attachment_data.size(); i++) {
		const Dictionary item = chat_ui.composer_attachment_data[i];
		if (int(item.get("attachment_rejected", 0)) > 0 && !item.has("attachment_paths")) {
			continue;
		}
		const String context = String(item.get("context", "")).strip_edges();
		if (context.is_empty()) {
			continue;
		}
		if (!block.is_empty()) {
			block += "\n";
		}
		block += context;
	}
	return block;
}

Array AgentDock::_composer_attachment_files() const {
	Array files;
	HashSet<String> seen;
	for (int i = 0; i < chat_ui.composer_attachment_data.size(); i++) {
		const Dictionary item = chat_ui.composer_attachment_data[i];
		if (!item.has("attachment_paths")) {
			continue;
		}
		const Array paths = item["attachment_paths"];
		for (int p = 0; p < paths.size(); p++) {
			const String path = String(paths[p]).strip_edges();
			if (path.is_empty() || seen.has(path)) {
				continue;
			}
			seen.insert(path);
			files.push_back(path);
		}
	}
	return files;
}

int AgentDock::_composer_attachment_rejected_count() const {
	int count = 0;
	for (int i = 0; i < chat_ui.composer_attachment_data.size(); i++) {
		const Dictionary item = chat_ui.composer_attachment_data[i];
		count += int(item.get("attachment_rejected", 0));
	}
	return count;
}

bool AgentDock::_can_drop_artifact(const Point2 &p_at_position, const Variant &p_data) const {
	(void)p_at_position;
	if (p_data.get_type() == Variant::DICTIONARY) {
		const Dictionary payload = p_data;
		const String type = String(payload.get("type", ""));
		// Dock tabs are editor layout drags, not data. Let the dock manager keep them.
		if (type == "tab" || type == "tab_container_tab") {
			return false;
		}
		if (!type.is_empty()) {
			return true;
		}
		return payload.has("nodes") || payload.has("files") || payload.has("resource") ||
				payload.has("property") || payload.has("input_type") || payload.has("item") ||
				payload.has("autoloads") || payload.has("id");
	}
	if (p_data.get_type() == Variant::OBJECT) {
		Object *object = p_data;
		return Object::cast_to<Node>(object) != nullptr || Object::cast_to<Resource>(object) != nullptr;
	}
	if (p_data.get_type() == Variant::STRING) {
		// The remote scene tree drags a quoted NodePath. Do not hijack ordinary
		// text selection drags, which are plain strings without the quotes.
		const String text = p_data;
		return text.begins_with("\"") && text.ends_with("\"") && text.length() > 1;
	}
	return p_data.get_type() == Variant::ARRAY || p_data.get_type() == Variant::PACKED_STRING_ARRAY;
}

String AgentDock::_artifact_object_reference(Object *p_object) const {
	if (p_object == nullptr) {
		return TTR("Unknown object");
	}
	Node *node = Object::cast_to<Node>(p_object);
	if (node != nullptr) {
		Node *scene_root = get_tree() != nullptr ? get_tree()->get_edited_scene_root() : nullptr;
		if (scene_root != nullptr) {
			if (node == scene_root) {
				return String(node->get_name());
			}
			if (scene_root->is_ancestor_of(node)) {
				return String(scene_root->get_path_to(node));
			}
		}
		return String(node->get_path());
	}
	Resource *resource = Object::cast_to<Resource>(p_object);
	if (resource != nullptr) {
		String path = resource->get_path();
		if (path.is_empty()) {
			path = resource->get_name();
		}
		if (path.is_empty()) {
			path = resource->get_class();
		}
		return path;
	}
	return p_object->get_class();
}

String AgentDock::_artifact_resource_text(const Dictionary &p_payload) const {
	Object *object = p_payload.get("resource", Variant());
	Resource *resource = Object::cast_to<Resource>(object);
	if (resource == nullptr) {
		return TTR("Cannot read");
	}
	String text = vformat(String::utf8("%s（%s）"), _artifact_object_reference(resource), resource->get_class());
	const int frame = int(p_payload.get("frame", -1));
	if (frame >= 0) {
		text += TTR(", frame {v}").format(Dictionary({ { "v", frame + 1 } }));
	}
	const String animation = String(p_payload.get("animation", ""));
	if (!animation.is_empty()) {
		text += TTR(", animation {animation}").format(Dictionary({ { "animation", animation } }));
	}
	Object *picker_object = nullptr;
	const Variant picker_value = p_payload.get("source_picker", Variant());
	if (picker_value.get_type() == Variant::OBJECT) {
		picker_object = picker_value;
	} else if (picker_value.get_type() == Variant::INT) {
		picker_object = ObjectDB::get_instance(ObjectID(uint64_t(int64_t(picker_value))));
	}
	EditorResourcePicker *picker = Object::cast_to<EditorResourcePicker>(picker_object);
	if (picker != nullptr) {
		Node *ancestor = picker->get_parent();
		while (ancestor != nullptr) {
			EditorProperty *property = Object::cast_to<EditorProperty>(ancestor);
			if (property != nullptr) {
				Object *edited = property->get_edited_object();
				const StringName property_name = property->get_edited_property();
				if (edited != nullptr && !property_name.is_empty()) {
					text = vformat(String::utf8("%s.%s = %s"),
							_artifact_object_reference(edited), property_name, text);
				}
				break;
			}
			ancestor = ancestor->get_parent();
		}
	}
	return text;
}

String AgentDock::_artifact_value_text(const Variant &p_value) const {
	if (p_value.get_type() == Variant::NIL) {
		return TTR("Empty");
	}
	if (p_value.get_type() == Variant::OBJECT) {
		Object *object = p_value;
		if (object == nullptr) {
			return TTR("Empty object");
		}
		Node *node = Object::cast_to<Node>(object);
		if (node != nullptr) {
			return TTR("Node {v} ({v1})").format(Dictionary({ { "v", _artifact_object_reference(node) }, { "v1", node->get_class() } }));
		}
		Resource *resource = Object::cast_to<Resource>(object);
		if (resource != nullptr) {
			return TTR("Resource {v} ({v1})").format(Dictionary({ { "v", _artifact_object_reference(resource) }, { "v1", resource->get_class() } }));
		}
		TreeItem *tree_item = Object::cast_to<TreeItem>(object);
		if (tree_item != nullptr) {
			const String text = tree_item->get_text(0);
			return text.is_empty() ? TTR("Tree item") : text;
		}
		return TTR("{v} object").format(Dictionary({ { "v", object->get_class() } }));
	}
	String text;
	if (p_value.get_type() == Variant::DICTIONARY || p_value.get_type() == Variant::ARRAY) {
		text = JSON::stringify(p_value, "", false);
	} else if (p_value.get_type() == Variant::STRING) {
		text = String(p_value).quote();
	} else {
		text = String(p_value);
	}
	text = text.replace("\n", " ").replace("\r", " ").strip_edges();
	if (text.length() > 220) {
		text = text.substr(0, 220) + TTR("...");
	}
	return text;
}

String AgentDock::_artifact_tree_item_text(const Variant &p_source) const {
	Object *object = nullptr;
	if (p_source.get_type() == Variant::INT) {
		object = ObjectDB::get_instance(ObjectID(uint64_t(int64_t(p_source))));
	} else if (p_source.get_type() == Variant::OBJECT) {
		object = p_source;
	}
	TreeItem *item = Object::cast_to<TreeItem>(object);
	if (item == nullptr) {
		return String();
	}
	String text = item->get_text(0);
	const Variant item_meta = item->get_metadata(0);
	if (item_meta.get_type() == Variant::STRING || item_meta.get_type() == Variant::NODE_PATH) {
		const String path = String(item_meta);
		if (!path.is_empty() && path != text) {
			text += String::utf8("（") + path + TTR(")");
		}
	}
	return text;
}

String AgentDock::_artifact_script_text(Object *p_object) const {
	if (p_object == nullptr) {
		return TTR("Unknown script");
	}
	ScriptEditorBase *editor = Object::cast_to<ScriptEditorBase>(p_object);
	if (editor != nullptr) {
		const String document = editor->get_document_name();
		if (!document.is_empty()) {
			return document;
		}
	}
	Node *node = Object::cast_to<Node>(p_object);
	if (node != nullptr) {
		Ref<Script> script = node->get_script();
		if (script.is_valid()) {
			const String path = script->get_path();
			if (!path.is_empty()) {
				return path;
			}
			if (!script->get_name().is_empty()) {
				return script->get_name();
			}
		}
	}
	return p_object->get_class();
}

String AgentDock::_artifact_audio_bus_text(int p_bus) const {
	AudioServer *server = AudioServer::get_singleton();
	if (server == nullptr || p_bus < 0 || p_bus >= server->get_bus_count()) {
		return TTR("Bus {bus}").format(Dictionary({ { "bus", p_bus } }));
	}
	return TTR("{v} (bus {bus})").format(Dictionary({ { "v", server->get_bus_name(p_bus) }, { "bus", p_bus } }));
}

String AgentDock::_artifact_audio_effect_text(int p_bus, int p_effect) const {
	const String bus = _artifact_audio_bus_text(p_bus);
	AudioServer *server = AudioServer::get_singleton();
	if (server == nullptr || p_bus < 0 || p_bus >= server->get_bus_count() ||
			p_effect < 0 || p_effect >= server->get_bus_effect_count(p_bus)) {
		return TTR("{bus} effect {v1}").format(Dictionary({ { "bus", bus }, { "v1", p_effect + 1 } }));
	}
	Ref<AudioEffect> effect = server->get_bus_effect(p_bus, p_effect);
	const String effect_class = effect.is_valid() ? effect->get_class() : TTR("Unknown effect");
	return TTR("{bus} effect {v1}: {effect_class}").format(Dictionary({ { "bus", bus }, { "v1", p_effect + 1 }, { "effect_class", effect_class } }));
}

String AgentDock::_artifact_animation_track_type(int p_type) const {
	switch (p_type) {
		case Animation::TYPE_VALUE:
			return TTR("Property value");
		case Animation::TYPE_POSITION_3D:
			return TTR("Position 3D");
		case Animation::TYPE_ROTATION_3D:
			return TTR("Rotation 3D");
		case Animation::TYPE_SCALE_3D:
			return TTR("Scale 3D");
		case Animation::TYPE_BLEND_SHAPE:
			return TTR("Blend shape");
		case Animation::TYPE_METHOD:
			return TTR("Method");
		case Animation::TYPE_BEZIER:
			return TTR("Bezier");
		case Animation::TYPE_AUDIO:
			return TTR("Audio");
		case Animation::TYPE_ANIMATION:
			return TTR("Animation");
		default:
			return TTR("Unknown ({type})").format(Dictionary({ { "type", p_type } }));
	}
}

String AgentDock::_artifact_action_text(const Dictionary &p_payload) const {
	const String input_type = String(p_payload.get("input_type", ""));
	TreeItem *item = nullptr;
	const Variant source = p_payload.get("source", Variant());
	if (source.get_type() == Variant::INT) {
		item = ObjectDB::get_instance<TreeItem>(ObjectID(uint64_t(int64_t(source))));
	} else if (source.get_type() == Variant::OBJECT) {
		item = Object::cast_to<TreeItem>(source);
	}
	if (item == nullptr) {
		return input_type == "event" ? TTR("Input event") : TTR("Input action");
	}
	const String label = item->get_text(0);
	if (input_type == "event") {
		String action_name;
		if (item->get_parent() != nullptr) {
			action_name = String(item->get_parent()->get_meta("__name", ""));
		}
		return action_name.is_empty()
				? TTR("Event {label}").format(Dictionary({ { "label", label } }))
				: TTR("Event {label} (action {action_name})").format(Dictionary({ { "label", label }, { "action_name", action_name } }));
	}
	String text = TTR("Action {label}").format(Dictionary({ { "label", label } }));
	const Variant action_value = item->get_meta("__action", Variant());
	if (action_value.get_type() == Variant::DICTIONARY) {
		const Array events = Dictionary(action_value).get("events", Array());
		text += TTR(" ({v} events)").format(Dictionary({ { "v", events.size() } }));
	}
	return text;
}

String AgentDock::_artifact_node_text(Node *p_node, Node *p_scene_root) const {
	if (p_node == nullptr) {
		return TTR("Unknown node");
	}
	String path;
	if (p_scene_root != nullptr && p_node == p_scene_root) {
		path = String(p_node->get_name());
	} else if (p_scene_root != nullptr && p_scene_root->is_ancestor_of(p_node)) {
		path = String(p_scene_root->get_path_to(p_node));
	} else {
		path = String(p_node->get_path());
	}
	String text = path + String::utf8("（") + p_node->get_class();
	if (p_scene_root != nullptr && p_node == p_scene_root) {
		text += TTR(", scene root");
	}
	Ref<Script> script = p_node->get_script();
	if (script.is_valid()) {
		const String script_path = script->get_path();
		if (!script_path.is_empty()) {
			text += TTR(", script {script_path}").format(Dictionary({ { "script_path", script_path } }));
		}
	}
	text += TTR(")");
	return text;
}

String AgentDock::_artifact_context_text(const Variant &p_data) const {
	Vector<String> items;
	String prefix;
	if (p_data.get_type() == Variant::DICTIONARY) {
		const Dictionary payload = p_data;
		const String type = String(payload.get("type", ""));
		if (type.is_empty() && payload.is_empty()) {
			return String();
		}
		if (type == "nodes" || (type.is_empty() && payload.has("nodes"))) {
			Array nodes = payload.get("nodes", Array());
			Node *scene_root = Object::cast_to<Node>(payload.get("scene_root", Variant()));
			if (scene_root == nullptr && get_tree() != nullptr) {
				scene_root = get_tree()->get_edited_scene_root();
			}
			String scene_path;
			if (scene_root != nullptr) {
				scene_path = scene_root->get_scene_file_path();
				if (scene_path.is_empty()) {
					scene_path = String(scene_root->get_name());
				}
			}
			const int limit = MIN(nodes.size(), 12);
			for (int i = 0; i < limit; i++) {
				const NodePath path = nodes[i];
				Node *node = nullptr;
				if (scene_root != nullptr) {
					node = scene_root->get_node_or_null(path);
				}
				if (node == nullptr && get_tree() != nullptr && get_tree()->get_root() != nullptr) {
					node = get_tree()->get_root()->get_node_or_null(path);
				}
				if (node != nullptr) {
					items.push_back(_artifact_node_text(node, scene_root));
				} else {
					items.push_back(TTR("Node ") + String(path));
				}
			}
			if (nodes.size() > limit) {
				items.push_back(TTR("{v} more nodes").format(Dictionary({ { "v", nodes.size() - limit } })));
			}
			prefix = scene_path.is_empty()
					? TTR("Node: ")
					: TTR("Nodes (scene {scene_path}):").format(Dictionary({ { "scene_path", scene_path } }));
		} else if (type == "os_files" || (type.is_empty() && payload.has("os_files"))) {
			const PackedStringArray paths = payload.get("os_files", PackedStringArray());
			const Array originals = payload.get("os_originals", Array());
			const int limit = MIN(paths.size(), 12);
			for (int i = 0; i < limit; i++) {
				const String path = paths[i];
				const bool is_dir = DirAccess::dir_exists_absolute(
						path.begins_with("user://") ? ProjectSettings::get_singleton()->globalize_path(path) : path);
				String text = (is_dir ? TTR("Local folder ") : TTR("Local file ")) + path;
				if (i < originals.size()) {
					const String original = String(originals[i]);
					if (!original.is_empty() && original != path) {
						text += TTR(" (from {original})").format(Dictionary({ { "original", original } }));
					}
				}
				items.push_back(text);
			}
			if (paths.size() > limit) {
				items.push_back(TTR("{v} more local files").format(Dictionary({ { "v", paths.size() - limit } })));
			}
			prefix.clear();
		} else if (type == "files" || type == "files_and_dirs" || (type.is_empty() && payload.has("files"))) {
			const Vector<String> paths = _string_paths_from_variant(payload.get("files", Variant()));
			const int limit = MIN(paths.size(), 12);
			for (int i = 0; i < limit; i++) {
				const String path = paths[i];
				const bool is_dir = path.ends_with("/");
				const String resource_type = is_dir ? String() : ResourceLoader::get_resource_type(path);
				String text = is_dir ? TTR("Folder ") : TTR("File ");
				text += path;
				if (!resource_type.is_empty()) {
					text += String::utf8("（") + resource_type + TTR(")");
				}
				items.push_back(text);
			}
			if (paths.size() > limit) {
				items.push_back(TTR("{v} more files").format(Dictionary({ { "v", paths.size() - limit } })));
			}
			prefix = payload.has("favorite") ? TTR("Favorite: ") : String();
		} else if (type == "resource" || (type.is_empty() && payload.has("resource"))) {
			items.push_back(_artifact_resource_text(payload));
			prefix = payload.has("frame") ? TTR("Sprite frame: ") : TTR("Resource: ");
		} else if (type == "obj_property" || (type.is_empty() && payload.has("property"))) {
			Object *object = payload.get("object", Variant());
			const String property = String(payload.get("property", ""));
			const Variant value = payload.get("value", Variant());
			String scene_hint;
			Node *node = Object::cast_to<Node>(object);
			if (node != nullptr && get_tree() != nullptr && get_tree()->get_edited_scene_root() != nullptr) {
				const String scene_path = get_tree()->get_edited_scene_root()->get_scene_file_path();
				if (!scene_path.is_empty()) {
					scene_hint = TTR(" (scene {scene_path})").format(Dictionary({ { "scene_path", scene_path } }));
				}
			}
			items.push_back(vformat(String::utf8("%s%s:%s = %s（%s）"),
					scene_hint, _artifact_object_reference(object), property,
					_artifact_value_text(value), Variant::get_type_name(value.get_type())));
			prefix = TTR("Property: ");
		} else if (type == "property_array_element") {
			const String array_prefix = String(payload.get("property_array_prefix", ""));
			const int index = int(payload.get("index", -1));
			String element = array_prefix.is_empty()
					? TTR("Item {v}").format(Dictionary({ { "v", index + 1 } }))
					: vformat(String::utf8("%s[%d]"), array_prefix, index);
			Object *object = payload.get("object", Variant());
			if (object != nullptr) {
				element = _artifact_object_reference(object) + String::utf8("：") + element;
			}
			items.push_back(element);
			prefix = TTR("Array element: ");
		} else if (type == "audio_bus_effect") {
			items.push_back(_artifact_audio_effect_text(
					int(payload.get("bus", -1)), int(payload.get("effect", -1))));
			prefix = TTR("Audio effect: ");
		} else if (type == "move_audio_bus") {
			items.push_back(_artifact_audio_bus_text(int(payload.get("index", -1))));
			prefix = TTR("Audio bus: ");
		} else if (type == "animation_track") {
			const String group = String(payload.get("group", ""));
			const int index = int(payload.get("index", -1));
			const int track_type = int(payload.get("track_type", -1));
			const String track_path = String(payload.get("track_path", ""));
			Ref<Animation> animation = payload.get("animation", Variant());
			String track = group.is_empty()
					? TTR("Index {index}").format(Dictionary({ { "index", index } }))
					: TTR("{group} (index {index})").format(Dictionary({ { "group", group }, { "index", index } }));
			if (!track_path.is_empty()) {
				track = track_path + TTR(" (index ") + itos(index) + TTR(")");
			}
			String detail = track;
			if (track_type >= 0) {
				detail += TTR(", type {v}").format(Dictionary({ { "v", _artifact_animation_track_type(track_type) } }));
			}
			if (animation.is_valid()) {
				detail = _artifact_object_reference(animation.ptr()) + String::utf8("：") + detail;
			}
			items.push_back(detail);
			prefix = TTR("Animation track: ");
		} else if (type == "skeleton_bone") {
			const String bone = _artifact_tree_item_text(payload.get("source", Variant()));
			items.push_back(bone.is_empty() ? TTR("Unknown bone") : bone);
			prefix = TTR("Bone: ");
		} else if (type == "script_list_element") {
			items.push_back(_artifact_script_text(payload.get("script_list_element", Variant())));
			prefix = TTR("Script: ");
		} else if (type == "autoload") {
			PackedStringArray autoloads;
			const Variant autoload_value = payload.get("autoloads", Variant());
			if (autoload_value.get_type() == Variant::PACKED_STRING_ARRAY) {
				autoloads = autoload_value;
			} else if (autoload_value.get_type() == Variant::ARRAY) {
				const Array array = autoload_value;
				for (int i = 0; i < array.size(); i++) {
					autoloads.push_back(String(array[i]));
				}
			}
			const int limit = MIN(autoloads.size(), 12);
			for (int i = 0; i < limit; i++) {
				const String name = autoloads[i];
				String detail = name;
				const ProjectSettings *settings = ProjectSettings::get_singleton();
				const String setting_name = "autoload/" + name;
				if (settings != nullptr && settings->has_setting(setting_name)) {
					String target = String(settings->get_setting(setting_name));
					if (target.begins_with("*")) {
						target = target.substr(1);
					}
					if (!target.is_empty()) {
						detail = vformat(String::utf8("%s（%s）"), name, target);
					}
				}
				items.push_back(detail);
			}
			if (autoloads.size() > limit) {
				items.push_back(TTR("{v} more autoloads").format(Dictionary({ { "v", autoloads.size() - limit } })));
			}
			prefix = TTR("Autoload: ");
		} else if (type == "localization_editor_translation_item" || type == "localization_editor_pot_item") {
			Object *item_object = payload.get("item", Variant());
			TreeItem *item = Object::cast_to<TreeItem>(item_object);
			String text = _artifact_tree_item_text(payload.get("item", Variant()));
			if (text.is_empty()) {
				text = TTR("Unknown entry");
			} else if (item != nullptr) {
				const int index = int(item->get_metadata(0));
				if (index >= 0) {
					text += TTR(" (item {index})").format(Dictionary({ { "index", index } }));
				}
			}
			items.push_back(text);
			prefix = type == "localization_editor_translation_item"
					? TTR("Translation: ")
					: TTR("Translation template: ");
		} else if (type == "export_preset") {
			const int index = int(payload.get("preset", -1));
			EditorExport *exporter = EditorExport::get_singleton();
			Ref<EditorExportPreset> preset;
			if (exporter != nullptr && index >= 0 && index < exporter->get_export_preset_count()) {
				preset = exporter->get_export_preset(index);
			}
			if (preset.is_valid()) {
				const Ref<EditorExportPlatform> platform = preset->get_platform();
				items.push_back(platform.is_valid()
								? vformat(String::utf8("%s（%s）"), preset->get_name(), platform->get_name())
								: preset->get_name());
			} else {
				items.push_back(TTR("Preset {v}").format(Dictionary({ { "v", index + 1 } })));
			}
			prefix = TTR("Export preset: ");
		} else if (type == "export_patch") {
			items.push_back(TTR("Patch {v}").format(Dictionary({ { "v", int(payload.get("patch", 0)) + 1 } })));
			prefix = TTR("Export patch: ");
		} else if (type.is_empty() && payload.has("input_type")) {
			items.push_back(_artifact_action_text(payload));
			prefix = TTR("Input map: ");
		} else if (type == "create_favorite_drag") {
			const String class_name = String(payload.get("class", ""));
			items.push_back(class_name.is_empty() ? TTR("Unknown node type") : class_name);
			prefix = TTR("Create node: ");
		} else if (type.is_empty() && payload.has("id")) {
			const int id = int(payload.get("id", -1));
			const String name = String(payload.get("name", ""));
			const String category = String(payload.get("category", ""));
			String detail = name.is_empty() ? TTR("ID {id}").format(Dictionary({ { "id", id } })) : name;
			if (!category.is_empty() && !name.is_empty()) {
				detail = category + String::utf8("/") + name;
			}
			if (!name.is_empty()) {
				detail += TTR(" (ID {id})").format(Dictionary({ { "id", id } }));
			}
			items.push_back(detail);
			prefix = TTR("Visual shader node: ");
		} else {
			const String label = type.is_empty() ? TTR("Data") : TTR("Data {type}").format(Dictionary({ { "type", type } }));
			String body;
			const LocalVector<Variant> keys = payload.get_key_list();
			int used = 0;
			for (const Variant &key : keys) {
				const String key_name = String(key);
				if (key_name == "type" || key_name == "from" || key_name == "scene_root" ||
						key_name == "source_picker" || key_name == "editor") {
					continue;
				}
				const String value = _artifact_value_text(payload.get(key, Variant()));
				if (value.is_empty()) {
					continue;
				}
				if (!body.is_empty()) {
					body += String::utf8("，");
				}
				body += key_name + String::utf8("=") + value;
				used++;
				if (used >= 12) {
					break;
				}
			}
			items.push_back(body.is_empty() ? label : label + String::utf8("：") + body);
			prefix.clear();
		}
	} else if (p_data.get_type() == Variant::STRING) {
		String path = p_data;
		if (path.begins_with("\"") && path.ends_with("\"") && path.length() > 1) {
			path = path.substr(1, path.length() - 2);
		}
		items.push_back(path == "." ? TTR("Scene root") : path);
		prefix = TTR("Remote scene node: ");
	} else if (p_data.get_type() == Variant::OBJECT) {
		Object *object = p_data;
		if (object == nullptr) {
			return String();
		}
		Node *node = Object::cast_to<Node>(object);
		if (node != nullptr) {
			Node *scene_root = get_tree() != nullptr ? get_tree()->get_edited_scene_root() : nullptr;
			items.push_back(_artifact_node_text(node, scene_root));
			prefix = TTR("Node: ");
		} else {
			Resource *resource = Object::cast_to<Resource>(object);
			if (resource != nullptr) {
				items.push_back(vformat(String::utf8("%s（%s）"), _artifact_object_reference(resource), resource->get_class()));
				prefix = TTR("Resource: ");
			} else {
				items.push_back(TTR("{v} object").format(Dictionary({ { "v", object->get_class() } })));
				prefix = TTR("Object: ");
			}
		}
	} else if (p_data.get_type() == Variant::PACKED_STRING_ARRAY) {
		const PackedStringArray paths = p_data;
		const int limit = MIN(paths.size(), 12);
		for (int i = 0; i < limit; i++) {
			items.push_back(paths[i]);
		}
		if (paths.size() > limit) {
			items.push_back(TTR("{v} more items").format(Dictionary({ { "v", paths.size() - limit } })));
		}
		prefix = TTR("Files: ");
	} else if (p_data.get_type() == Variant::ARRAY) {
		const Array array = p_data;
		const int limit = MIN(array.size(), 12);
		for (int i = 0; i < limit; i++) {
			items.push_back(_artifact_value_text(array[i]));
		}
		if (array.size() > limit) {
			items.push_back(TTR("{v} more items").format(Dictionary({ { "v", array.size() - limit } })));
		}
		prefix = TTR("Data: ");
	}

	if (items.is_empty()) {
		return String();
	}
	String body;
	for (int i = 0; i < items.size(); i++) {
		if (i > 0) {
			body += String::utf8("；");
		}
		body += items[i];
	}
	String block = TTR("(Dropped data: ") + prefix + body + TTR(")");
	if (block.length() > 1400) {
		block = block.substr(0, 1400) + String::utf8("…）");
	}
	return block;
}

void AgentDock::_update_artifact_drop_overlay() {
	if (artifact_ui.drop_overlay == nullptr || !is_inside_tree()) {
		return;
	}
	const Rect2 rect = get_global_rect();
	artifact_ui.drop_overlay->set_position(rect.position);
	artifact_ui.drop_overlay->set_size(rect.size);
}

void AgentDock::_show_artifact_drop_overlay(bool p_show, const Variant &p_data) {
	if (artifact_ui.drop_overlay == nullptr) {
		return;
	}
	if (p_show) {
		_update_artifact_drop_overlay();
		if (artifact_ui.drop_preview != nullptr) {
			String preview = _artifact_context_text(p_data).strip_edges();
			if (preview.length() > 220) {
				preview = preview.substr(0, 220) + TTR("...");
			}
			artifact_ui.drop_preview->set_text(preview);
			artifact_ui.drop_preview->set_visible(!preview.is_empty());
		}
		artifact_ui.drop_overlay->show();
		artifact_ui.drop_overlay->move_to_front();
	} else {
		artifact_ui.drop_overlay->hide();
		if (artifact_ui.drop_preview != nullptr) {
			artifact_ui.drop_preview->set_text(String());
			artifact_ui.drop_preview->hide();
		}
	}
}

void AgentDock::_drop_artifact(const Point2 &p_at_position, const Variant &p_data) {
	(void)p_at_position;
	_show_artifact_drop_overlay(false);
	const String context = _artifact_context_text(p_data);
	if (context.is_empty()) {
		return;
	}
	_close_workbench();
	_add_composer_attachment(p_data, context);
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(TTR("Added {v} attachments; add your request and press Enter to send.").format(Dictionary({ { "v", chat_ui.composer_attachment_data.size() } })));
	}
}

bool AgentDock::can_accept_os_files(const Vector<String> &p_files) {
	return !p_files.is_empty();
}

String AgentDock::_stage_os_drop_path(const String &p_source) {
	if (p_source.strip_edges().is_empty()) {
		return String();
	}
	const String stage_dir = ProjectSettings::get_singleton()->globalize_path("user://agent/drops");
	if (DirAccess::make_dir_recursive_absolute(stage_dir) != OK) {
		return String();
	}
	const bool source_is_dir = DirAccess::dir_exists_absolute(p_source);
	const String base = p_source.replace("\\", "/").get_file();
	if (base.is_empty()) {
		return String();
	}
	String name = base;
	const String stem = base.get_basename();
	const String extension = base.get_extension();
	int suffix = 2;
	while (FileAccess::exists(stage_dir.path_join(name)) ||
			DirAccess::dir_exists_absolute(stage_dir.path_join(name))) {
		name = vformat("%s-%d%s", stem, suffix,
				extension.is_empty() ? String() : String(".") + extension);
		suffix++;
	}
	const String target = stage_dir.path_join(name);
	Error error = ERR_CANT_CREATE;
	if (source_is_dir) {
		Ref<DirAccess> dir = DirAccess::create(DirAccess::ACCESS_FILESYSTEM);
		if (dir.is_valid()) {
			error = dir->copy_dir(p_source, target);
		}
	} else {
		error = DirAccess::copy_absolute(p_source, target);
	}
	if (error != OK) {
		return String();
	}
	return String("user://agent/drops/") + name;
}

void AgentDock::accept_os_files(const Vector<String> &p_files) {
	PackedStringArray staged_paths;
	Array originals;
	for (const String &path : p_files) {
		if (path.strip_edges().is_empty()) {
			continue;
		}
		const String staged = _stage_os_drop_path(path);
		staged_paths.push_back(staged.is_empty() ? path : staged);
		originals.push_back(path);
	}
	if (staged_paths.is_empty()) {
		return;
	}
	Dictionary payload;
	payload["type"] = "os_files";
	payload["os_files"] = staged_paths;
	payload["os_originals"] = originals;
	_drop_artifact(Vector2(), payload);
}

void AgentDock::_on_game_action(int p_index) {
	_insert_composer_text(_game_action_prompt(p_index));
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(TTR("Action inserted into the input; add your request and press Enter to send."));
	}
}

void AgentDock::_on_chat_empty_chip_input(const Ref<InputEvent> &p_event, int p_index) {
	const Ref<InputEventMouseButton> mouse_button = p_event;
	if (mouse_button.is_valid() && mouse_button->get_button_index() == MouseButton::LEFT && mouse_button->is_pressed()) {
		_on_game_action(p_index);
		if (get_viewport() != nullptr) {
			get_viewport()->set_input_as_handled();
		}
	}
}

void AgentDock::_set_chat_empty_chip_hover(Control *p_chip, bool p_hover, int p_index) {
	if (p_chip == nullptr) {
		return;
	}
	const Color accent = _agent_chip_accent(p_index);
	Color bg;
	if (p_hover) {
		const String style = EditorAtmosphere::current_style();
		if (style != "graphite") {
			const EditorAtmosphere::Palette palette = EditorAtmosphere::get_palette(style);
			bg = palette.surface_alt.lerp(accent, 0.20f);
		} else {
			bg = Color(0.095f + accent.r * 0.16f, 0.110f + accent.g * 0.16f, 0.140f + accent.b * 0.16f);
		}
	} else {
		bg = _agent_tinted_surface(accent, 0.05f);
	}
	const Color border = p_hover ? accent : _agent_tinted_border(accent, 0.18f);
	// Keep the hover style's corner and padding identical to the resting chip:
	// changing either one on hover makes the label jump under the cursor, which
	// reads as a broken click.
	p_chip->add_theme_style_override("panel", _agent_stylebox(bg, border, 0, 10, 1));
}

void AgentDock::_attach_game_context() {
	_insert_composer_text(_game_context_block());
}

} // namespace agent

#endif // TOOLS_ENABLED
