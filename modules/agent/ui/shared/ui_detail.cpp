/**************************************************************************/
/*  ui_detail.cpp                                                         */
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

#include "ui/shared/ui_detail.h"

#include "ui/shared/ui_names.h"
#include "ui/shared/ui_theme_variants.h"
#include "ui/shared/ui_tokens.h"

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
namespace ui_detail {

using namespace ui_names;
using namespace ui_tokens;

String _shorten(const String &p_text, int p_limit) {
	if (p_text.length() <= p_limit) {
		return p_text;
	}
	return p_text.substr(0, p_limit) + TTR("...");
}

// dsh keeps the token cost compact enough to sit in one message header row.
String _format_token_count(int p_tokens) {
	if (p_tokens >= 1000000) {
		return vformat("%.1fM", p_tokens / 1000000.0);
	}
	if (p_tokens >= 1000) {
		return vformat("%.1fk", p_tokens / 1000.0);
	}
	return itos(p_tokens);
}

// Same clock the transcript chrome shows: local wall time, minutes only.
String _format_message_clock(double p_unix_time) {
	if (p_unix_time <= 0.0 || Time::get_singleton() == nullptr) {
		return String();
	}
	const Dictionary datetime = Time::get_singleton()->get_datetime_dict_from_unix_time((int64_t)p_unix_time);
	return vformat("%02d:%02d", int(datetime.get("hour", 0)), int(datetime.get("minute", 0)));
}

// Team members receive a long role brief followed by the actual delegated task.
// The dock should show the task/result, not the repeated role boilerplate.
String _team_task_tail(const String &p_task) {
	const String marker = TTR("Task:\n");
	const int pos = p_task.find(marker);
	if (pos < 0) {
		return p_task.strip_edges();
	}
	return p_task.substr(pos + marker.length()).strip_edges();
}

String _clock_label(int64_t p_seconds) {
	const int64_t seconds = MAX(0, p_seconds);
	if (seconds < 3600) {
		return vformat(String::utf8("%02d:%02d"), int(seconds / 60), int(seconds % 60));
	}
	return vformat(String::utf8("%d:%02d:%02d"), int(seconds / 3600),
			int((seconds % 3600) / 60), int(seconds % 60));
}

String _elapsed_label(uint64_t p_then_ms) {
	const Time *time = Time::get_singleton();
	if (time == nullptr || p_then_ms == 0) {
		return String();
	}
	const uint64_t now_ms = uint64_t(time->get_unix_time_from_system() * 1000.0);
	const int64_t seconds = int64_t(now_ms > p_then_ms ? (now_ms - p_then_ms) / 1000 : 0);
	return _clock_label(seconds);
}

String _ticks_ago_label(uint64_t p_then_ticks) {
	const OS *os = OS::get_singleton();
	if (os == nullptr || p_then_ticks == 0) {
		return String();
	}
	const uint64_t now_ms = os->get_ticks_msec();
	const int64_t seconds = int64_t(now_ms > p_then_ticks ? (now_ms - p_then_ticks) / 1000 : 0);
	return _clock_label(seconds);
}

// A running turn's elapsed time: dsh updates it every whole second, and switches
// to minutes once the wait passes a minute.
String _run_elapsed_label(uint64_t p_ms) {
	const uint64_t seconds = p_ms / 1000;
	if (seconds < 60) {
		return vformat("%ds", int(seconds));
	}
	return vformat("%dm %02ds", int(seconds / 60), int(seconds % 60));
}

// Borrow the running editor's own icon set. A hand-drawn icon would read as a
// plugin bolted onto Godot; these read as part of the editor.
Ref<Texture2D> _editor_icon(const String &p_name) {
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor == nullptr) {
		return Ref<Texture2D>();
	}
	Ref<Theme> theme = editor->get_editor_theme();
	if (theme.is_null()) {
		return Ref<Texture2D>();
	}
	Ref<Texture2D> icon = theme->get_icon(p_name, "EditorIcons");
	if (icon.is_null() && p_name != "File") {
		icon = theme->get_icon("File", "EditorIcons");
	}
	return icon;
}

Ref<Texture2D> _class_icon(const String &p_class, const String &p_fallback) {
	EditorNode *editor = EditorNode::get_singleton();
	if (editor == nullptr) {
		return Ref<Texture2D>();
	}
	return editor->get_class_icon(p_class, p_fallback);
}

String _localized_property_name(const String &p_property, const String &p_class) {
	EditorPropertyNameProcessor *processor = EditorPropertyNameProcessor::get_singleton();
	if (processor == nullptr) {
		return p_property;
	}
	return processor->process_name(p_property, EditorPropertyNameProcessor::STYLE_LOCALIZED,
			p_property, p_class);
}

Ref<Texture2D> _resize_preview(const Ref<Image> &p_image, bool &r_resized) {
	if (p_image.is_null() || p_image->is_empty()) {
		return Ref<Texture2D>();
	}
	const int width = p_image->get_width();
	const int height = p_image->get_height();
	if (width <= kPreviewMaxDimension && height <= kPreviewMaxDimension) {
		return ImageTexture::create_from_image(p_image);
	}
	const double scale = double(kPreviewMaxDimension) / double(MAX(width, height));
	const int target_width = MAX(1, int(width * scale));
	const int target_height = MAX(1, int(height * scale));
	p_image->resize(target_width, target_height, Image::INTERPOLATE_BILINEAR);
	r_resized = true;
	return ImageTexture::create_from_image(p_image);
}

Ref<Texture2D> _read_preview_texture(const String &p_path, bool &r_resized) {
	const String extension = p_path.get_extension().to_lower();
	if (extension != "png" && extension != "jpg" && extension != "jpeg" && extension != "webp") {
		return Ref<Texture2D>();
	}
	if (p_path.begins_with("res://")) {
		const Ref<Texture2D> imported = ResourceLoader::load(p_path, "Texture2D");
		if (imported.is_valid() && imported->get_width() > 0) {
			if (imported->get_width() <= kPreviewMaxDimension && imported->get_height() <= kPreviewMaxDimension) {
				return imported;
			}
			const Ref<Image> image = imported->get_image();
			if (image.is_valid()) {
				return _resize_preview(image, r_resized);
			}
			return Ref<Texture2D>();
		}
	}
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::READ);
	if (file.is_null() || file->get_length() > 16 * 1024 * 1024) {
		return Ref<Texture2D>();
	}
	const Ref<Image> image = Image::load_from_file(p_path);
	return _resize_preview(image, r_resized);
}

String _session_display_label(const String &p_session_id) {
	const String id = p_session_id.strip_edges();
	if (id.begins_with("s") && id.substr(1).is_valid_int()) {
		return TTR("Chat ") + id.substr(1);
	}
	return id.is_empty() ? TTR("Chat") : TTR("Chat ") + id;
}

String _format_context_window(int p_tokens) {
	if (p_tokens <= 0) {
		return TTR("Unknown");
	}
	if (p_tokens >= 1000000) {
		return String::num(p_tokens / 1000000.0, 1) + "M";
	}
	if (p_tokens >= 1000) {
		return itos((p_tokens + 500) / 1000) + "k";
	}
	return itos(p_tokens);
}

String _status_suffix(const String &p_status) {
	if (p_status == "repair_budget_exhausted") {
		return TTR("Stopped: repair budget exhausted");
	}
	if (p_status == "max_steps") {
		return TTR("Stopped: step limit reached");
	}
	return String();
}

String _tier_label(const String &p_tier) {
	if (p_tier == "write") {
		return TTR("Ask Every Time");
	}
	if (p_tier == "danger") {
		return TTR("Auto Approve");
	}
	if (p_tier == "full") {
		return TTR("Allow All");
	}
	return TTR("Read-only Lock");
}

Color _tier_color(const String &p_tier) {
	if (p_tier == "write") {
		return kInfoBlueSoft;
	}
	if (p_tier == "danger") {
		return Color(1.0f, 0.55f, 0.42f);
	}
	if (p_tier == "full") {
		return Color(0.78f, 0.62f, 1.0f);
	}
	return Color(0.92f, 0.72f, 0.38f);
}

String _card_kind_label(const String &p_kind) {
	if (p_kind == "message") {
		return TTR("Message");
	}
	if (p_kind == "tool") {
		return TTR("Tool");
	}
	if (p_kind == "approval") {
		return TTR("Approval");
	}
	if (p_kind == "plan") {
		return TTR("Plan");
	}
	if (p_kind == "error") {
		return TTR("Error");
	}
	if (p_kind == "note") {
		return TTR("Info");
	}
	if (p_kind == "artifact") {
		return TTR("Artifact");
	}
	return TTR("Other");
}

// Compact names for the tool-run rows. Unknown tools keep their wire name so
// the user can still copy it into a bug report.
String _tool_row_label(const String &p_tool) {
	const String tool = p_tool.to_lower();
	if (tool == "workspace.read" || tool == "workspace_read") {
		return TTR("Read File");
	}
	if (tool == "workspace.list" || tool == "workspace_list") {
		return TTR("List Directory");
	}
	if (tool == "workspace.apply_patch" || tool == "workspace_apply_patch") {
		return TTR("Apply Patch");
	}
	if (tool == "workspace.write" || tool == "workspace_write") {
		return TTR("Write File");
	}
	if (tool == "scene.mutate" || tool == "scene_mutate") {
		return TTR("Mutate Scene");
	}
	if (tool == "scene.query" || tool == "scene_query") {
		return TTR("Query Scene");
	}
	if (tool == "scene.list" || tool == "scene_list") {
		return TTR("List Scenes");
	}
	if (tool == "scene.batch" || tool == "scene_batch") {
		return TTR("Batch Scene");
	}
	if (tool == "scene.tree.get" || tool == "scene_tree_get") {
		return TTR("Read Scene");
	}
	if (tool == "scene.node.get" || tool == "scene_node_get") {
		return TTR("Read Node");
	}
	if (tool == "scene.node.find" || tool == "scene_node_find") {
		return TTR("Find Node");
	}
	if (tool == "task.plan" || tool == "task_plan") {
		return TTR("Update Plan");
	}
	if (tool == "task.verify" || tool == "task_verify") {
		return TTR("Verify Task");
	}
	if (tool == "runtime.play" || tool == "runtime_play") {
		return TTR("Run Playtest");
	}
	if (tool == "editor.scene.open" || tool == "editor_scene_open") {
		return TTR("Open Scene");
	}
	if (tool == "logs.read" || tool == "logs_read") {
		return TTR("Read Logs");
	}
	if (tool == "workspace.search" || tool == "workspace_search") {
		return TTR("Search Files");
	}
	if (tool == "workspace.edit" || tool == "workspace_edit") {
		return TTR("Edit File");
	}
	if (tool == "script.read" || tool == "script_read") {
		return TTR("Read Script");
	}
	if (tool == "script.write" || tool == "script_write") {
		return TTR("Write Script");
	}
	if (tool == "script.edit" || tool == "script_edit") {
		return TTR("Edit Script");
	}
	if (tool == "script.search" || tool == "script_search") {
		return TTR("Search Scripts");
	}
	if (tool == "editor.ui_query" || tool == "editor_ui_query" || tool == "editor.ui.query") {
		return TTR("Inspect Editor");
	}
	if (tool == "editor.ui.snapshot" || tool == "editor_ui_snapshot") {
		return TTR("Snapshot Editor");
	}
	if (tool == "editor.ui_edit" || tool == "editor_ui_edit" ||
			tool == "editor.ui_act" || tool == "editor_ui_act") {
		return TTR("Operate Editor");
	}
	if (tool == "editor.view" || tool == "editor_view") {
		return TTR("View Editor");
	}
	if (tool == "resource.query" || tool == "resource_query") {
		return TTR("Query Resource");
	}
	if (tool == "resource.list" || tool == "resource_list") {
		return TTR("List Resources");
	}
	if (tool == "resource.get" || tool == "resource_get") {
		return TTR("Read Resource");
	}
	if (tool == "project.get" || tool == "project_get") {
		return TTR("Read Project");
	}
	if (tool == "project.query" || tool == "project_query") {
		return TTR("Query Project");
	}
	if (tool == "engine.object" || tool == "engine_object") {
		return TTR("Inspect Object");
	}
	if (tool == "logs.query" || tool == "logs_query") {
		return TTR("Query Logs");
	}
	if (tool == "font.query" || tool == "font_query") {
		return TTR("Query Fonts");
	}
	if (tool == "font.list" || tool == "font_list") {
		return TTR("List Fonts");
	}
	if (tool == "asset.query" || tool == "asset_query") {
		return TTR("Query Assets");
	}
	return p_tool;
}

String _tool_row_path(const Dictionary &p_args) {
	static const char *keys[] = {
		"path", "scene_path", "node_path", "script_path", "file", "file_path", "url", "target"
	};
	for (const char *key : keys) {
		const String value = String(p_args.get(key, "")).strip_edges();
		if (!value.is_empty()) {
			return value;
		}
	}
	return String();
}

void _append_readable_arg_lines(const Dictionary &p_args, const String &p_prefix, PackedStringArray &r_lines, int p_depth) {
	const Array keys = p_args.keys();
	for (int i = 0; i < keys.size(); i++) {
		const String key = String(keys[i]);
		const String name = p_prefix.is_empty() ? key : p_prefix + "." + key;
		const Variant value = p_args[keys[i]];
		const Variant::Type type = value.get_type();
		if (type == Variant::DICTIONARY) {
			const Dictionary nested = value;
			if (nested.is_empty()) {
				r_lines.push_back(name + ": {}");
			} else if (p_depth < 2) {
				_append_readable_arg_lines(nested, name, r_lines, p_depth + 1);
			} else {
				r_lines.push_back(name + ": " + TTR("{v} fields").format(Dictionary({ { "v", nested.size() } })));
			}
		} else if (type == Variant::ARRAY) {
			const Array array = value;
			if (array.is_empty()) {
				r_lines.push_back(name + ": []");
				continue;
			}
			PackedStringArray parts;
			for (int j = 0; j < array.size() && j < 4; j++) {
				const Variant &item = array[j];
				parts.push_back(item.get_type() == Variant::ARRAY || item.get_type() == Variant::DICTIONARY
								? String::utf8("…")
								: String(item));
			}
			String value_text = String(", ").join(parts);
			if (array.size() > 4) {
				value_text += String::utf8(" …");
			}
			r_lines.push_back(name + ": " + value_text);
		} else if (type == Variant::NIL) {
			r_lines.push_back(name + ": " + TTR("none"));
		} else {
			String value_text = String(value);
			if (type == Variant::FLOAT) {
				const double d = value;
				if (Math::is_equal_approx(d, Math::round(d))) {
					value_text = itos(int64_t(Math::round(d)));
				}
			}
			r_lines.push_back(name + ": " + value_text);
		}
	}
}

String _format_tool_args_readable(const Dictionary &p_args) {
	PackedStringArray lines;
	_append_readable_arg_lines(p_args, String(), lines, 0);
	return String("\n").join(lines);
}

// The group header must say whether the run changed anything. A green
// "全部完成" on a run of 33 reads is technically true but misleading: the task
// may have produced no change at all. Unknown tools count as writes so an
// unrecognized read-only tool never gets the stronger claim.
bool _tool_row_is_read_only(const String &p_tool) {
	const String tool = p_tool.to_lower();
	if (tool == "workspace.read" || tool == "workspace_read" ||
			tool == "workspace.list" || tool == "workspace_list" ||
			tool == "workspace.search" || tool == "workspace_search" ||
			tool == "scene.tree.get" || tool == "scene_tree_get" ||
			tool == "scene.node.get" || tool == "scene_node_get" ||
			tool == "scene.node.find" || tool == "scene_node_find" ||
			tool == "scene.query" || tool == "scene_query" ||
			tool == "scene.list" || tool == "scene_list" ||
			tool == "editor.ui_query" || tool == "editor_ui_query" ||
			tool == "editor.ui.snapshot" || tool == "editor_ui_snapshot" ||
			tool == "editor.ui.query" || tool == "ui.query" || tool == "ui_query" ||
			tool == "font.query" || tool == "font_query" ||
			tool == "video.query" || tool == "video_query" ||
			tool == "resource.get" || tool == "resource_get" ||
			tool == "resource.list" || tool == "resource_list" ||
			tool == "resource.query" || tool == "resource_query" ||
			tool == "script.read" || tool == "script_read" ||
			tool == "script.search" || tool == "script_search" ||
			tool == "project.get" || tool == "project_get" ||
			tool == "project.query" || tool == "project_query" ||
			tool == "engine.object" || tool == "engine_object" ||
			tool == "logs.query" || tool == "logs_query" ||
			tool == "font.list" || tool == "font_list" ||
			tool == "font.query" || tool == "font_query" ||
			tool == "asset.query" || tool == "asset_query" ||
			tool == "logs.read" || tool == "logs_read" ||
			tool == "editor.view" || tool == "editor_view" ||
			tool == "editor.ui.snapshot" || tool == "editor_ui_snapshot") {
		return true;
	}
	return false;
}

String _tool_row_args_hint(const String &p_tool, const Dictionary &p_args) {
	const String tool = p_tool.to_lower();
	if (tool == "workspace.read" || tool == "workspace_read") {
		if (p_args.has("offset")) {
			return "offset " + itos(int(p_args.get("offset", 0)));
		}
	}
	if (tool == "workspace.search" || tool == "workspace_search") {
		const String query = String(p_args.get("query", "")).strip_edges();
		if (!query.is_empty()) {
			return String::utf8("“") + _shorten(query, 24) + String::utf8("”");
		}
	}
	if (p_args.has("node_path")) {
		return _shorten(String(p_args.get("node_path", "")), 42);
	}
	if (p_args.has("scene_path")) {
		return _shorten(String(p_args.get("scene_path", "")).trim_prefix("res://"), 42);
	}
	return String();
}

// dsh summarizes a run of calls with a category sentence instead of the wire
// names, because a header is skimmed, not read. The engine needs two categories
// dsh never had: browsing the editor and operating it — in a game task that is
// most of what actually happens.
String _tool_category(const String &p_tool) {
	const String tool = p_tool.to_lower().replace(".", "_");
	if (tool == "editor_ui_query" || tool == "editor_ui_snapshot" || tool == "ui_query" ||
			tool == "scene_query" || tool == "scene_tree_get" || tool == "scene_node_get" ||
			tool == "scene_node_find" || tool == "editor_view") {
		return "inspect";
	}
	if (tool == "editor_ui_edit" || tool == "editor_ui_act" || tool == "ui_edit" || tool == "ui_act") {
		return "operate";
	}
	if (tool == "scene_mutate" || tool == "scene_batch" || tool == "scene_node_set") {
		return "scene";
	}
	if (tool == "runtime_play") {
		return "play";
	}
	if (tool == "workspace_read" || tool == "script_read" || tool == "resource_read" ||
			tool == "logs_read" || tool == "file_read") {
		return "read";
	}
	if (tool == "workspace_list" || tool == "workspace_search" || tool == "script_search" ||
			tool == "scene_list" || tool == "resource_list") {
		return "search";
	}
	if (tool == "workspace_write" || tool == "script_write" || tool == "file_write") {
		return "write";
	}
	if (tool == "workspace_apply_patch" || tool == "workspace_edit" || tool == "script_edit") {
		return "edit";
	}
	if (tool == "task_plan") {
		return "plan";
	}
	if (tool == "task_verify") {
		return "verify";
	}
	return "tools";
}

String _tool_category_phrase(const String &p_category, bool p_running) {
	if (p_category == "inspect") {
		return p_running ? "Inspecting editor" : "Inspected editor";
	}
	if (p_category == "operate") {
		return p_running ? "Operating editor" : "Operated editor";
	}
	if (p_category == "scene") {
		return p_running ? "Editing scene" : "Edited scene";
	}
	if (p_category == "play") {
		return p_running ? "Running the game" : "Ran the game";
	}
	if (p_category == "read") {
		return p_running ? "Reading files" : "Read files";
	}
	if (p_category == "search") {
		return p_running ? "Searching project" : "Searched project";
	}
	if (p_category == "write") {
		return p_running ? "Writing files" : "Wrote files";
	}
	if (p_category == "edit") {
		return p_running ? "Editing files" : "Edited files";
	}
	if (p_category == "plan") {
		return p_running ? "Updating plan" : "Updated plan";
	}
	if (p_category == "verify") {
		return p_running ? "Verifying result" : "Verified result";
	}
	return p_running ? "Calling tools" : "Called tools";
}

String _lower_first_letter(const String &p_text) {
	if (p_text.is_empty()) {
		return p_text;
	}
	return p_text.substr(0, 1).to_lower() + p_text.substr(1);
}

// "Read files and searched project": dsh joins the busiest categories, lowercases
// the tail, and stops at three plus "and more".
String _tool_category_summary(const Dictionary &p_counts, const Array &p_order) {
	Vector<String> cats;
	for (int i = 0; i < p_order.size(); i++) {
		cats.push_back(String(p_order[i]));
	}
	for (int i = 1; i < cats.size(); i++) {
		for (int j = i; j > 0; j--) {
			const int left = int(p_counts.get(cats[j - 1], 0));
			const int right = int(p_counts.get(cats[j], 0));
			if (left >= right) {
				break;
			}
			const String tmp = cats[j - 1];
			cats.write[j - 1] = cats[j];
			cats.write[j] = tmp;
		}
	}
	String out;
	const int limit = MIN(3, cats.size());
	for (int i = 0; i < limit; i++) {
		const String phrase = _tool_category_phrase(cats[i], false);
		if (i == 0) {
			out = phrase;
		} else if (i == limit - 1 && limit == 2) {
			out += " and " + _lower_first_letter(phrase);
		} else {
			out += ", " + _lower_first_letter(phrase);
		}
	}
	if (cats.size() > 3) {
		out += " and more";
	}
	return out;
}

String _tool_row_icon(const String &p_status) {
	if (p_status == "ok" || p_status == "done" || p_status == "approved") {
		return String::utf8("✓");
	}
	if (p_status == "failed" || p_status == "rejected" || p_status == "expired") {
		return String::utf8("✕");
	}
	if (p_status == "pending" || p_status == "running" || p_status == "streaming") {
		return TTR("...");
	}
	return String::utf8("·");
}

String _provider_display_label(const String &p_provider) {
	if (p_provider.is_empty() || p_provider == "custom") {
		return TTR("Custom Endpoint");
	}
	const LlmProviderInfo *provider = find_llm_provider(p_provider);
	if (provider != nullptr) {
		return provider->label;
	}
	return p_provider;
}

// The host and LLM loop keep English messages as their internal contract. The
// Workbench translates the messages a user can actually hit, and leaves tool
// names, paths, model ids and protocol codes untouched.
bool _has_cjk(const String &p_text) {
	for (int i = 0; i < p_text.length(); i++) {
		const char32_t c = p_text[i];
		if ((c >= 0x3400 && c <= 0x4DBF) || (c >= 0x4E00 && c <= 0x9FFF) ||
				(c >= 0x3000 && c <= 0x303F) || (c >= 0xFF00 && c <= 0xFFEF)) {
			return true;
		}
	}
	return false;
}

String _error_message_label(const String &p_message) {
	const String translated = TTR(p_message);
	if (translated != p_message) {
		return translated;
	}
	if (p_message.begins_with("LLM budget exhausted")) {
		return TTR("Model budget is exhausted; raise the budget or start a new chat");
	}
	if (_has_cjk(p_message)) {
		return p_message;
	}
	return TTR("Operation failed; check the run log");
}

String _context_reason_label(const String &p_kind) {
	if (p_kind == "system_truncated") {
		return TTR("System prompt truncated");
	}
	if (p_kind == "newest_turn_truncated") {
		return TTR("Newest turn truncated");
	}
	if (p_kind == "context_budget") {
		return TTR("Context budget");
	}
	if (p_kind == "truncated_turn") {
		return TTR("Turn truncated");
	}
	return TTR("Context adjusted");
}

String _context_reason_detail(const String &p_kind, const String &p_detail) {
	if (p_kind == "system_truncated" && p_detail == "editor snapshot was shortened to fit the context budget") {
		return TTR("Editor snapshot was shortened to fit the context budget");
	}
	if (p_kind == "newest_turn_truncated" && p_detail == "the newest turn alone exceeded the budget and was shortened") {
		return TTR("The newest turn alone exceeded the budget and was shortened");
	}
	if (p_kind == "context_budget" && p_detail == "oldest turns omitted") {
		return TTR("Oldest turns omitted");
	}
	if (p_kind == "truncated_turn" && p_detail == "tool output or assistant text was shortened") {
		return TTR("Tool output or assistant text was shortened");
	}
	return TTR("Context was adjusted automatically");
}

String _resource_kind_label(const String &p_kind) {
	if (p_kind == "scene") {
		return TTR("Scene");
	}
	if (p_kind == "script") {
		return TTR("Script");
	}
	if (p_kind == "image") {
		return TTR("Image");
	}
	if (p_kind == "resource") {
		return TTR("Resource");
	}
	if (p_kind == "file") {
		return TTR("File");
	}
	return TTR("Resource");
}

String _resource_action_label(const String &p_action) {
	if (p_action == "open") {
		return TTR("Open");
	}
	if (p_action == "read") {
		return TTR("Read");
	}
	if (p_action == "write") {
		return TTR("Write");
	}
	if (p_action == "use") {
		return TTR("Use");
	}
	return TTR("Use");
}

String _severity_label(const String &p_severity) {
	if (p_severity == "error") {
		return TTR("Error");
	}
	if (p_severity == "warning") {
		return TTR("Warning");
	}
	if (p_severity == "info") {
		return TTR("Info");
	}
	return TTR("Info");
}

String _capability_summary(const Dictionary &p_described) {
	const Variant caps_value = p_described.get("capabilities", Variant());
	if (caps_value.get_type() != Variant::DICTIONARY) {
		return TTR("Model capabilities: not declared");
	}
	const Dictionary caps = caps_value;
	const bool tools = bool(caps.get("tools", true));
	const bool vision = bool(caps.get("vision", true));
	const int context_window = int(caps.get("context_window", 0));
	const String source = String(caps.get("source", "assumed"));
	const String matched = String(caps.get("matched", ""));

	String origin;
	if (source == "builtin") {
		origin = TTR("Source: built-in");
		if (!matched.is_empty()) {
			origin += " (" + _provider_display_label(matched) + ")";
		}
	} else if (source == "override") {
		origin = TTR("Source: manual override");
	} else {
		origin = TTR("Source: not catalogued (treated as compatible)");
	}
	return TTR("Model capabilities: tools {v} | vision {v1} | context {v2} | {origin}").format(Dictionary({ { "v", tools ? TTR("supported") : TTR("not supported") }, { "v1", vision ? TTR("supported") : TTR("not supported") }, { "v2", _format_context_window(context_window) }, { "origin", origin } }));
}

Color _role_color(const String &p_role) {
	if (p_role == "user") {
		return Color(0.56f, 0.78f, 1.0f);
	}
	if (p_role == "assistant") {
		return Color(0.65f, 0.88f, 0.65f);
	}
	return Color(0.78f, 0.78f, 0.78f);
}

Color _task_state_color(const String &p_state) {
	if (p_state == "done" || p_state == "verifying") {
		return kOkGreen;
	}
	if (p_state == "failed" || p_state == "repairing") {
		return kFailRed;
	}
	if (p_state == "executing" || p_state == "running") {
		return Color(0.55f, 0.78f, 1.0f);
	}
	return kNeutralLight;
}

Color _card_color(const String &p_kind, const String &p_status) {
	if (p_status == "failed" || p_status == "rejected" || p_status == "expired" || p_kind == "error") {
		return Color(0.20f, 0.135f, 0.14f);
	}
	if (p_kind == "tool") {
		// Tool calls sit inline in the conversation; keep the surface neutral so
		// a long run of successful calls does not turn the thread green.
		return Color(0.132f, 0.142f, 0.158f);
	}
	if (p_status == "ok" || p_status == "approved" || p_status == "done") {
		return Color(0.125f, 0.175f, 0.145f);
	}
	if (p_kind == "approval") {
		return Color(0.205f, 0.178f, 0.115f);
	}
	if (p_kind == "plan") {
		return Color(0.125f, 0.155f, 0.195f);
	}
	if (p_kind == "note") {
		return Color(0.152f, 0.155f, 0.165f);
	}
	return Color(0.142f, 0.152f, 0.170f);
}

// dsh fades the edges of a clamped process group instead of cutting the last
// row mid-glyph. A dark shadow gradient reads as a fade on every dock theme;
// matching the panel color exactly would only work on one of them.
Ref<Texture2D> _tool_group_fade_texture(bool p_top) {
	Ref<Gradient> gradient;
	gradient.instantiate();
	PackedFloat32Array offsets;
	offsets.push_back(0.0f);
	offsets.push_back(1.0f);
	PackedColorArray colors;
	const Color clear(0.0f, 0.0f, 0.0f, 0.0f);
	const Color solid(0.0f, 0.0f, 0.0f, 0.55f);
	if (p_top) {
		colors.push_back(solid);
		colors.push_back(clear);
	} else {
		colors.push_back(clear);
		colors.push_back(solid);
	}
	gradient->set_offsets(offsets);
	gradient->set_colors(colors);
	Ref<GradientTexture2D> texture;
	texture.instantiate();
	texture->set_gradient(gradient);
	texture->set_width(8);
	texture->set_height(32);
	texture->set_fill_from(Vector2(0, 0));
	texture->set_fill_to(Vector2(0, 1));
	return texture;
}

int _agent_theme_index(const String &p_id) {
	const String style = EditorAtmosphere::normalize_style(p_id);
	for (int i = 0; i < kAgentThemeCount; i++) {
		if (style == kAgentThemeIds[i]) {
			return i;
		}
	}
	return 0;
}

String _agent_theme_id(int p_index) {
	return kAgentThemeIds[CLAMP(p_index, 0, kAgentThemeCount - 1)];
}

Color _agent_tinted_surface(const Color &p_accent, float p_strength) {
	const String style = EditorAtmosphere::current_style();
	if (EditorAtmosphere::has_editor_spec(style)) {
		const EditorAtmosphere::EditorSpec spec = EditorAtmosphere::get_editor_spec(style);
		return spec.surface_raised.lerp(p_accent, MIN(p_strength, 0.24f));
	}
	if (style != "graphite") {
		const EditorAtmosphere::Palette palette = EditorAtmosphere::get_palette(style);
		// Cards are neutral surfaces with a faint accent temperature, not
		// colored glass. One accent is enough; the icon and label carry meaning.
		return palette.surface_alt.lerp(p_accent, MIN(p_strength, 0.24f));
	}
	return Color(0.118f + p_accent.r * p_strength * 0.45f,
			0.126f + p_accent.g * p_strength * 0.45f,
			0.141f + p_accent.b * p_strength * 0.45f);
}

Color _agent_tinted_border(const Color &p_accent, float p_alpha) {
	return Color(p_accent.r, p_accent.g, p_accent.b, p_alpha);
}

// Card, chip and bubble accents follow the editor atmosphere. Semantic status
// colors stay visible, but they are mixed into the theme surface instead of
// becoming a flat gray block that ignores the rest of the editor.
Color _agent_chip_accent(int p_index) {
	static const Color defaults[] = { kAgentAccent, kAgentAmber, kAgentGreen, kAgentPurple };
	const int index = CLAMP(p_index, 0, 3);
	const String style = EditorAtmosphere::current_style();
	if (style == "graphite") {
		return defaults[index];
	}
	const EditorAtmosphere::Palette palette = EditorAtmosphere::get_palette(style);
	const Color base = palette.accent;
	const Color second = palette.accent2;
	switch (index) {
		case 0:
			return base;
		case 1:
			return base.lerp(second, 0.55f);
		case 2:
			return second;
		default:
			return base.lerp(kWhite, 0.30f);
	}
}

Color _agent_card_surface(const String &p_kind, const String &p_status) {
	const Color neutral = _card_color(p_kind, p_status);
	const String style = EditorAtmosphere::current_style();
	if (style == "graphite") {
		return neutral;
	}
	const bool quiet = p_kind == "tool" || p_kind == "note";
	if (EditorAtmosphere::has_editor_spec(style)) {
		const EditorAtmosphere::EditorSpec spec = EditorAtmosphere::get_editor_spec(style);
		Color surface = quiet ? spec.surface_base : spec.surface_raised;
		if (p_status == "failed" || p_status == "rejected" || p_status == "expired" || p_kind == "error") {
			surface = spec.surface_raised.lerp(spec.error, 0.14f);
		} else if (p_status == "ok" || p_status == "approved" || p_status == "done") {
			surface = spec.surface_raised.lerp(spec.success, 0.10f);
		} else if (p_kind == "approval") {
			surface = spec.surface_raised.lerp(spec.warning, 0.14f);
		}
		surface.a = 1.0f;
		return surface;
	}
	const EditorAtmosphere::Palette palette = EditorAtmosphere::get_palette(style);
	Color surface = quiet ? palette.surface_alt : palette.surface_alt.lerp(palette.surface, 0.35f);
	// Keep most of the neutral card tone; status is a small temperature shift,
	// not a different colored sticky note for every message kind.
	const float neutral_mix = 0.52f;
	Color tinted = surface.lerp(neutral, neutral_mix);
	if (p_status == "failed" || p_status == "rejected" || p_status == "expired" || p_kind == "error") {
		tinted = surface.lerp(kAgentRed, 0.14f);
	} else if (p_status == "ok" || p_status == "approved" || p_status == "done") {
		tinted = surface.lerp(kAgentGreen, 0.10f);
	} else if (p_kind == "approval") {
		tinted = surface.lerp(kAgentAmber, 0.14f);
	}
	tinted.a = 1.0f;
	return tinted;
}

Color _agent_user_surface() {
	const String style = EditorAtmosphere::current_style();
	if (style == "graphite") {
		return Color(0.172f, 0.270f, 0.415f);
	}
	if (EditorAtmosphere::has_editor_spec(style)) {
		const EditorAtmosphere::EditorSpec spec = EditorAtmosphere::get_editor_spec(style);
		Color surface = spec.surface_raised.lerp(spec.accent, 0.12f);
		surface.a = 1.0f;
		return surface;
	}
	const EditorAtmosphere::Palette palette = EditorAtmosphere::get_palette(style);
	Color surface = palette.surface_alt.lerp(palette.accent, 0.22f);
	surface.a = 1.0f;
	return surface;
}

static bool _agent_same_surface(const Color &p_a, const Color &p_b) {
	return Math::abs(p_a.r - p_b.r) < 0.004f && Math::abs(p_a.g - p_b.g) < 0.004f &&
			Math::abs(p_a.b - p_b.b) < 0.004f;
}

// Builds a fresh, unshared box with the atmosphere retargeting applied.
Ref<StyleBoxFlat> _agent_stylebox_build(const Color &p_bg, const Color &p_border, int p_radius,
		int p_margin, int p_border_width) {
	Ref<StyleBoxFlat> style;
	style.instantiate();
	Color bg = p_bg;
	Color border = p_border;
	const String atmosphere = EditorAtmosphere::current_style();
	if (EditorAtmosphere::has_editor_spec(atmosphere)) {
		// Dock widgets and the editor share one surface ramp: neutral panel
		// constants are retargeted to the current theme's layered tokens while
		// semantic and transparent colors pass through unchanged.
		const EditorAtmosphere::EditorSpec spec = EditorAtmosphere::get_editor_spec(atmosphere);
		if (_agent_same_surface(p_bg, kAgentBg)) {
			bg = spec.surface_mantle;
		} else if (_agent_same_surface(p_bg, kAgentOverlay)) {
			bg = spec.surface_overlay;
		} else if (_agent_same_surface(p_bg, kAgentPanel)) {
			bg = spec.surface_base;
		} else if (_agent_same_surface(p_bg, kAgentPanel2)) {
			bg = spec.surface_raised;
		} else if (_agent_same_surface(p_bg, kPanelRaised)) {
			bg = spec.surface_hover;
		}
		if (_agent_same_surface(p_border, kAgentBorder)) {
			border = Color(spec.border.r, spec.border.g, spec.border.b, p_border.a);
		}
	}
	style->set_bg_color(bg);
	style->set_border_width_all(p_border_width);
	style->set_border_color(border);
	const int shape_radius = EditorAtmosphere::corner_radius(atmosphere);
	if (atmosphere != "graphite") {
		// Worlds carry their own shape language: soft ice panels may grow rounder
		// than the generic card, while neon/forge panels tighten toward their
		// bezel radius. A call site asking for an even tighter radius keeps it.
		p_radius = MIN(p_radius, shape_radius);
		if (atmosphere == "frost") {
			p_radius = MIN(12, MAX(p_radius, shape_radius + 2));
		}
	}
	style->set_corner_radius_all(p_radius);
	style->set_content_margin_all(p_margin);
	return style;
}

// --- ui_theme cache (S3-D2) -------------------------------------------------
// Refresh paths ask for the same handful of boxes (card surface, chip, pill,
// hover wash, ...) on every card of every frame. Before the cache each call
// allocated and configured a new StyleBoxFlat; now the resolved box is shared
// for as long as the atmosphere/palette and geometry are unchanged. The key
// folds the atmosphere token ramp so a theme/palette switch misses by itself;
// _ui_theme_cache_clear() drops everything eagerly (settings dialog, teardown).
static HashMap<String, Ref<StyleBoxFlat>> &_stylebox_cache() {
	static HashMap<String, Ref<StyleBoxFlat>> cache;
	return cache;
}

static HashMap<String, Ref<Theme>> &_theme_cache() {
	static HashMap<String, Ref<Theme>> cache;
	return cache;
}

static String _stylebox_atmosphere_fingerprint() {
	const String atmosphere = EditorAtmosphere::current_style();
	if (!EditorAtmosphere::has_editor_spec(atmosphere)) {
		return atmosphere;
	}
	const EditorAtmosphere::EditorSpec spec = EditorAtmosphere::get_editor_spec(atmosphere);
	return atmosphere + "|" + spec.surface_mantle.to_html(true) + "|" + spec.surface_overlay.to_html(true) + "|" +
			spec.surface_base.to_html(true) + "|" + spec.surface_raised.to_html(true) + "|" + spec.surface_hover.to_html(true) + "|" +
			spec.border.to_html(true) + "|" + spec.accent.to_html(true) + "|" + itos(EditorAtmosphere::corner_radius(atmosphere));
}

Ref<StyleBoxFlat> _agent_stylebox(const Color &p_bg, const Color &p_border, int p_radius,
		int p_margin, int p_border_width) {
	const String key = _stylebox_atmosphere_fingerprint() + "|" + p_bg.to_html(true) + "|" + p_border.to_html(true) + "|" +
			itos(p_radius) + "/" + itos(p_margin) + "/" + itos(p_border_width);
	HashMap<String, Ref<StyleBoxFlat>> &cache = _stylebox_cache();
	Ref<StyleBoxFlat> *found = cache.getptr(key);
	if (found != nullptr && found->is_valid()) {
		return *found;
	}
	// Bounded: the key space is small (a few hundred distinct boxes), a palette
	// or alpha ramp change can mint more, so start clean rather than grow.
	if (cache.size() >= 4096) {
		cache.clear();
	}
	Ref<StyleBoxFlat> style = _agent_stylebox_build(p_bg, p_border, p_radius, p_margin, p_border_width);
	cache.insert(key, style);
	return style;
}

Ref<StyleBoxFlat> _agent_stylebox_unique(const Color &p_bg, const Color &p_border, int p_radius,
		int p_margin, int p_border_width) {
	return _agent_stylebox_build(p_bg, p_border, p_radius, p_margin, p_border_width);
}

void _ui_theme_cache_clear() {
	_stylebox_cache().clear();
	_theme_cache().clear();
}

// Conversation bubbles are the one surface that stays soft in every atmosphere.
// The cut-paper rule belongs to panels and tool cards; applying it to a chat
// message turns the transcript into a stack of hard rectangles.
Ref<StyleBoxFlat> _agent_message_stylebox(const Color &p_bg, int p_radius, int p_margin) {
	Ref<StyleBoxFlat> style;
	style.instantiate();
	style->set_bg_color(p_bg);
	style->set_border_width_all(0);
	style->set_corner_radius_all(p_radius);
	style->set_content_margin_all(p_margin);
	return style;
}

// DSH's composer and model menu are built from quiet, borderless rows: the
// surface supplies the card, a row only lights up under the pointer. Keeping
// that vocabulary in one helper is what stops the picker from drifting back
// into a stack of native buttons with mismatched paddings.
Ref<StyleBoxFlat> _agent_menu_row_style(const Color &p_bg, int p_radius) {
	Ref<StyleBoxFlat> style = _agent_stylebox(p_bg, kTransparent, p_radius, 0, 0);
	return style;
}

void _agent_apply_ghost_button_styles(Button *p_button) {
	const int radius = kRadiusSm;
	p_button->add_theme_style_override("normal", _agent_stylebox(kTransparent, kTransparent, radius, 4, 0));
	p_button->add_theme_style_override("hover", _agent_stylebox(kWashA06, kTransparent, radius, 4, 0));
	p_button->add_theme_style_override("pressed", _agent_stylebox(kWashA10, kTransparent, radius, 4, 0));
	p_button->add_theme_style_override("focus", _agent_stylebox(kTransparent, kAgentAccent, radius, 4, 1));
}

void _agent_apply_outline_chip_styles(Button *p_button, int p_radius, int p_margin) {
	p_button->add_theme_style_override("normal", _agent_stylebox(kTransparent, kAgentBorder, p_radius, p_margin, 1));
	p_button->add_theme_style_override("hover", _agent_stylebox(kWashA07, kAgentAccent, p_radius, p_margin, 1));
	p_button->add_theme_style_override("pressed", _agent_stylebox(kWashA12, kAgentAccent, p_radius, p_margin, 1));
	p_button->add_theme_style_override("focus", _agent_stylebox(kTransparent, kAgentAccent, p_radius, p_margin, 1));
}

void _agent_apply_accent_chip_styles(Button *p_button) {
	p_button->add_theme_style_override("normal", _agent_stylebox(kTransparent, kAgentBorder, 5, 6, 1));
	p_button->add_theme_style_override("hover", _agent_stylebox(_agent_tinted_surface(kAgentAccent, 0.12f), kAgentAccent, 5, 6, 1));
	p_button->add_theme_style_override("pressed", _agent_stylebox(_agent_tinted_surface(kAgentAccent, 0.20f), kAgentAccent, 5, 6, 1));
	p_button->add_theme_style_override("focus", _agent_stylebox(kTransparent, kAgentAccent, 5, 6, 1));
}

Button *_make_agent_menu_button(const Size2 &p_min_size, const Color &p_normal,
		const Color &p_hover, const Color &p_pressed) {
	Button *row = memnew(Button);
	row->set_text(String());
	row->set_flat(false);
	row->set_focus_mode(Control::FOCUS_ALL);
	row->set_custom_minimum_size(p_min_size);
	row->add_theme_style_override("normal", _agent_menu_row_style(p_normal));
	row->add_theme_style_override("hover", _agent_menu_row_style(p_hover));
	row->add_theme_style_override("pressed", _agent_menu_row_style(p_pressed));
	row->add_theme_style_override("focus", _agent_menu_row_style(kTransparent));
	return row;
}

HBoxContainer *_make_agent_menu_row_line(Button *p_row) {
	MarginContainer *pad = memnew(MarginContainer);
	pad->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	pad->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	pad->add_theme_constant_override("margin_left", 10);
	pad->add_theme_constant_override("margin_right", 8);
	p_row->add_child(pad);

	HBoxContainer *line = memnew(HBoxContainer);
	line->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	line->add_theme_constant_override("separation", 8);
	pad->add_child(line);
	return line;
}

HBoxContainer *_make_workbench_row_line(Button *p_row) {
	HBoxContainer *line = memnew(HBoxContainer);
	line->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	line->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	line->add_theme_constant_override("separation", 7);
	p_row->add_child(line);
	return line;
}

Button *_make_agent_menu_row(const String &p_title, const String &p_value, bool p_chevron, Label **r_value) {
	Button *row = _make_agent_menu_button(Size2(0, 40), kTransparent,
			kWashA055, kWashA09);
	HBoxContainer *line = _make_agent_menu_row_line(row);

	Label *title = memnew(Label);
	title->set_text(p_title);
	title->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 15));
	line->add_child(title);

	Label *value = memnew(Label);
	value->set_text(p_value);
	// Values are raw provider data (model ids, reasoning effort tokens), so they
	// must never be run through the editor translation tables.
	value->set_auto_translate_mode(Node::AUTO_TRANSLATE_MODE_DISABLED);
	value->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	value->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
	value->set_clip_text(true);
	value->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	value->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	value->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 14));
	line->add_child(value);
	if (r_value != nullptr) {
		*r_value = value;
	}

	if (p_chevron) {
		Label *chevron = memnew(Label);
		chevron->set_text(String::utf8("›"));
		chevron->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		chevron->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 16));
		line->add_child(chevron);
	}
	return row;
}

Button *_make_agent_menu_model_row(const String &p_name, bool p_selected) {
	Button *row = memnew(Button);
	row->set_text(String());
	row->set_flat(false);
	row->set_focus_mode(Control::FOCUS_ALL);
	row->set_custom_minimum_size(Size2(0, kListRowMinHeight));
	row->set_tooltip_text(p_name);
	// DSH's option row carries no selected fill: selection is signaled by the
	// 18px check on the right, and only the pointer paints a background.
	row->add_theme_style_override("normal", _agent_menu_row_style(kTransparent));
	row->add_theme_style_override("hover", _agent_menu_row_style(kWashA065));
	row->add_theme_style_override("pressed", _agent_menu_row_style(kWashA10));
	row->add_theme_style_override("focus", _agent_menu_row_style(kTransparent));

	MarginContainer *pad = memnew(MarginContainer);
	pad->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	pad->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	pad->add_theme_constant_override("margin_left", 8);
	pad->add_theme_constant_override("margin_right", 8);
	row->add_child(pad);

	HBoxContainer *line = memnew(HBoxContainer);
	line->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	line->add_theme_constant_override("separation", 8);
	pad->add_child(line);

	Label *name = memnew(Label);
	name->set_text(p_name);
	name->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	name->set_clip_text(true);
	name->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	name->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	name->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 15));
	line->add_child(name);

	Label *check = memnew(Label);
	check->set_text(p_selected ? String::utf8("✓") : String());
	check->set_custom_minimum_size(Size2(18, 0));
	check->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	check->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	check->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 14));
	line->add_child(check);
	return row;
}

String _artifact_code_for_path(const String &p_path) {
	const String ext = p_path.get_extension().to_lower();
	if (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "webp" || ext == "svg") {
		return "IMG";
	}
	if (ext == "tscn" || ext == "scn") {
		return "SCN";
	}
	if (ext == "gd" || ext == "cs" || ext == "shader" || ext == "gdshader") {
		return "GD";
	}
	if (ext == "tres" || ext == "res") {
		return "RES";
	}
	if (ext == "txt" || ext == "md" || ext == "json" || ext == "cfg" || ext == "ini") {
		return "TXT";
	}
	return "FILE";
}

Color _artifact_color_for_path(const String &p_path) {
	const String code = _artifact_code_for_path(p_path);
	if (code == "IMG") {
		return Color(0.94f, 0.58f, 0.78f);
	}
	if (code == "SCN") {
		return Color(0.70f, 0.58f, 1.0f);
	}
	if (code == "GD") {
		return Color(0.42f, 0.68f, 1.0f);
	}
	if (code == "RES") {
		return Color(0.92f, 0.72f, 0.36f);
	}
	if (code == "TXT") {
		return Color(0.42f, 0.82f, 0.74f);
	}
	return kAgentMuted;
}

void _apply_artifact_badge(PanelContainer *p_badge, const String &p_path) {
	if (p_badge == nullptr) {
		return;
	}
	Label *label = p_badge->get_child_count() > 0
			? Object::cast_to<Label>(p_badge->get_child(0))
			: nullptr;
	if (label == nullptr) {
		label = memnew(Label);
		label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
		label->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
		label->add_theme_font_size_override("font_size", 12);
		p_badge->add_child(label);
	}
	const Color color = _artifact_color_for_path(p_path);
	label->set_text(_artifact_code_for_path(p_path));
	label->add_theme_color_override("font_color", Color(color.r, color.g, color.b, 0.95f));
	p_badge->set_custom_minimum_size(Size2(38, 19));
	p_badge->add_theme_style_override("panel",
			_agent_stylebox(Color(color.r, color.g, color.b, 0.12f),
					Color(color.r, color.g, color.b, 0.34f), 4, 4, 1));
}

PanelContainer *_make_artifact_badge(const String &p_path) {
	PanelContainer *badge = memnew(PanelContainer);
	badge->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	_apply_artifact_badge(badge, p_path);
	return badge;
}

String _reasoning_label(const String &p_effort) {
	// Efforts come straight from the provider catalog, so the label is the
	// upstream token itself (first letter capitalized) instead of a translation:
	// "high" stays the level the provider named, not a localized word.
	const String effort = p_effort.strip_edges().to_lower();
	if (effort.is_empty() || effort == "auto" || effort == "default") {
		return "Default";
	}
	const String head = effort.substr(0, 1).to_upper();
	return head + effort.substr(1, effort.length() - 1);
}

// Shared by the inline stage and the floating theater so effect pills keep the
// same visual language without rebuilding the same labels twice.
void _fill_effect_pills(HBoxContainer *p_box, const Array &p_effects, const String &p_prefix) {
	if (p_box == nullptr) {
		return;
	}
	while (p_box->get_child_count() > 0) {
		Node *child = p_box->get_child(0);
		p_box->remove_child(child);
		child->queue_free();
	}
	for (int i = 0; i < p_effects.size(); i++) {
		if (p_effects[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary effect = p_effects[i];
		const String kind = String(effect.get("kind", "modified"));
		const Color color = kind == "added" ? kAgentGreen
				: kind == "removed"			? kAgentRed
											: Color(0.95f, 0.78f, 0.38f);
		PanelContainer *pill = memnew(PanelContainer);
		pill->set_name(p_prefix + itos(i));
		Ref<StyleBoxFlat> pill_style = _agent_stylebox(
				_agent_tinted_surface(color, 0.10f), color, 4, 5, 1);
		pill->add_theme_style_override("panel", pill_style);
		p_box->add_child(pill);
		Label *label = memnew(Label);
		label->set_text(String(effect.get("label", "")));
		label->add_theme_font_size_override("font_size", 12);
		label->add_theme_color_override("font_color", color);
		pill->add_child(label);
	}
}

// A small repeated page intro. It gives non-chat tabs the same hierarchy as the
// conversation and team surfaces without adding another widget to every tab.
PanelContainer *_make_page_header(const String &p_title, const String &p_subtitle, const String &p_key) {
	PanelContainer *panel = memnew(PanelContainer);
	panel->set_name("PageHeader_" + p_key);
	Ref<StyleBoxFlat> style = _agent_stylebox_unique(kAgentPanel, kAgentAccent, 8, 12, 0);
	style->set_border_width(SIDE_LEFT, 3);
	style->set_content_margin(SIDE_TOP, 10);
	style->set_content_margin(SIDE_BOTTOM, 10);
	panel->add_theme_style_override("panel", style);

	VBoxContainer *box = memnew(VBoxContainer);
	box->set_name(kPageHeaderBody);
	box->set_theme_type_variation(ui_theme_variants::gap_variation(2));
	panel->add_child(box);

	Label *title = memnew(Label);
	title->set_name("PageTitle_" + p_key);
	title->set_text(p_title);
	title->set_theme_type_variation(ui_theme_variants::font_size_variation(17));
	title->add_theme_color_override("font_color", kAgentText);
	box->add_child(title);

	Label *subtitle = memnew(Label);
	subtitle->set_name("PageSubtitle_" + p_key);
	subtitle->set_text(p_subtitle);
	subtitle->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	subtitle->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	box->add_child(subtitle);

	return panel;
}

// A single-line context chip: muted caption plus one truncating value. Three of
// these replace the old two-line context block so the conversation header stays
// as dense as the editor's own title bars.
PanelContainer *_make_context_chip(const String &p_caption, const String &p_chip_name,
		const String &p_value_name, Label *&r_value, const String &p_icon,
		const Color &p_accent) {
	PanelContainer *chip = memnew(PanelContainer);
	chip->set_name(p_chip_name);
	chip->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chip->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	Ref<StyleBoxFlat> style = _agent_stylebox_unique(kAgentPanel2, kAgentBorder, kRadiusSm, 5, 1);
	style->set_content_margin(SIDE_TOP, 2);
	style->set_content_margin(SIDE_BOTTOM, 2);
	chip->add_theme_style_override("panel", style);

	HBoxContainer *row = memnew(HBoxContainer);
	row->set_name(p_chip_name + "Row");
	row->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	chip->add_child(row);

	if (!p_icon.is_empty()) {
		Ref<Texture2D> chip_icon = _editor_icon(p_icon);
		if (chip_icon.is_valid()) {
			TextureRect *icon_rect = memnew(TextureRect);
			icon_rect->set_texture(chip_icon);
			icon_rect->set_custom_minimum_size(Size2(11, 11));
			icon_rect->set_stretch_mode(TextureRect::STRETCH_KEEP_ASPECT_CENTERED);
			icon_rect->set_modulate(p_accent);
			icon_rect->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
			row->add_child(icon_rect);
		}
	}

	Label *caption = memnew(Label);
	caption->set_name(p_chip_name + "Caption");
	caption->set_text(p_caption);
	caption->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	caption->add_theme_color_override("font_color",
			Color(p_accent.r, p_accent.g, p_accent.b, 0.92f));
	row->add_child(caption);

	Label *value = memnew(Label);
	value->set_name(p_value_name);
	value->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	value->set_clip_text(true);
	value->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	value->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 13));
	row->add_child(value);
	r_value = value;
	return chip;
}

// Builds the dock theme from scratch. Kept separate from the cached entry point
// below so the cache wrapper stays a four-line lookup.
static Ref<Theme> _make_agent_theme_build(const String &p_style_id) {
	Ref<Theme> theme;
	theme.instantiate();

	theme->set_color("font_color", "Label", kAgentText);
	theme->set_font_size("font_size", "Label", 15);
	theme->set_color("font_shadow_color", "Label", kTransparent);

	// Colour-role variations. Base "Control" keeps the native class chain
	// (Label/Button styles, fonts, sizes) intact after the variation entries.
	theme->set_type_variation(ui_theme_variants::kMutedText, "Control");
	theme->set_color("font_color", ui_theme_variants::kMutedText, kAgentMuted);
	theme->set_type_variation(ui_theme_variants::kBodyText, "Control");
	theme->set_color("font_color", ui_theme_variants::kBodyText, kAgentText);
	theme->set_type_variation(ui_theme_variants::kGhostButton, "Button");
	theme->set_color("font_color", ui_theme_variants::kGhostButton, kAgentMuted);
	theme->set_color("font_hover_color", ui_theme_variants::kGhostButton, kAgentText);
	theme->set_color("font_pressed_color", ui_theme_variants::kGhostButton, kAgentText);
	for (int size = 10; size <= 24; size++) {
		const String muted_name = String(ui_theme_variants::role_font_variation(true, size));
		theme->set_type_variation(muted_name, "Control");
		theme->set_color("font_color", muted_name, kAgentMuted);
		theme->set_font_size("font_size", muted_name, size);
		const String body_name = String(ui_theme_variants::role_font_variation(false, size));
		theme->set_type_variation(body_name, "Control");
		theme->set_color("font_color", body_name, kAgentText);
		theme->set_font_size("font_size", body_name, size);
	}
	for (int size = 8; size <= 30; size++) {
		const String size_name = String(ui_theme_variants::font_size_variation(size));
		theme->set_type_variation(size_name, "Control");
		theme->set_font_size("font_size", size_name, size);
	}
	for (int gap = 0; gap <= 16; gap++) {
		const String gap_name = String(ui_theme_variants::gap_variation(gap));
		theme->set_type_variation(gap_name, "BoxContainer");
		theme->set_constant("separation", gap_name, gap);
	}

	Ref<StyleBoxFlat> button_normal = _agent_stylebox(kAgentPanel2, kAgentBorder, kRadiusMd, kSpaceSm, 1);
	Ref<StyleBoxFlat> button_hover = _agent_stylebox(kAgentPanel2.lightened(0.05f),
			Color(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 0.55f), kRadiusMd, kSpaceSm, 1);
	Ref<StyleBoxFlat> button_pressed = _agent_stylebox(kAgentBg, kAgentAccent, kRadiusMd, kSpaceSm, 1);
	Ref<StyleBoxFlat> button_disabled = _agent_stylebox(kAgentBg, kAgentBorder, kRadiusMd, kSpaceSm, 1);
	Ref<StyleBoxFlat> button_focus = _agent_stylebox(kTransparent, kAgentAccent, kRadiusMd, kSpaceSm, 1);
	theme->set_stylebox("normal", "Button", button_normal);
	theme->set_stylebox("hover", "Button", button_hover);
	theme->set_stylebox("pressed", "Button", button_pressed);
	theme->set_stylebox("disabled", "Button", button_disabled);
	theme->set_stylebox("focus", "Button", button_focus);
	theme->set_color("font_color", "Button", kAgentText);
	theme->set_color("font_hover_color", "Button", kWhite);
	theme->set_color("font_pressed_color", "Button", kWhite);
	theme->set_color("font_disabled_color", "Button", kAgentMuted);
	theme->set_font_size("font_size", "Button", 15);

	Ref<StyleBoxFlat> input_normal = _agent_stylebox(kAgentPanel2, kAgentBorder, 10, 9, 1);
	Ref<StyleBoxFlat> input_focus = _agent_stylebox(kPanelRaised,
			Color(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 0.7f), 10, 9, 1);
	theme->set_stylebox("normal", "LineEdit", input_normal);
	theme->set_stylebox("focus", "LineEdit", input_focus);
	theme->set_stylebox("read_only", "LineEdit", input_normal);
	theme->set_color("font_color", "LineEdit", kAgentText);
	theme->set_color("font_placeholder_color", "LineEdit", kAgentMuted);
	theme->set_color("caret_color", "LineEdit", kAgentAccent);
	theme->set_font_size("font_size", "LineEdit", 15);

	theme->set_stylebox("normal", "TextEdit", input_normal);
	theme->set_stylebox("focus", "TextEdit", input_focus);
	theme->set_color("font_color", "TextEdit", kAgentText);
	theme->set_color("font_placeholder_color", "TextEdit", kAgentMuted);
	theme->set_color("caret_color", "TextEdit", kAgentAccent);
	theme->set_font_size("font_size", "TextEdit", 15);

	theme->set_stylebox("panel", "PanelContainer", _agent_stylebox(kAgentPanel, kAgentBorder, 12, 10, 1));

	Ref<StyleBoxFlat> tab_panel = _agent_stylebox_unique(kAgentBg, kAgentBorder, 0, 0, 1);
	tab_panel->set_border_width(SIDE_TOP, 0);
	tab_panel->set_border_width(SIDE_LEFT, 0);
	tab_panel->set_border_width(SIDE_RIGHT, 0);
	theme->set_stylebox("panel", "TabContainer", tab_panel);

	Ref<StyleBoxFlat> tab_selected = _agent_stylebox_unique(kAgentPanel2, kAgentBorder, 6, 8, 1);
	tab_selected->set_border_width(SIDE_BOTTOM, 2);
	tab_selected->set_border_color(kAgentAccent);
	Ref<StyleBoxFlat> tab_unselected = _agent_stylebox(kTransparent, kTransparent, 6, 8, 0);
	Ref<StyleBoxFlat> tab_hovered = _agent_stylebox(kPanelRaised, kAgentBorder, 6, 8, 1);
	theme->set_stylebox("tab_selected", "TabContainer", tab_selected);
	theme->set_stylebox("tab_unselected", "TabContainer", tab_unselected);
	theme->set_stylebox("tab_hovered", "TabContainer", tab_hovered);
	theme->set_stylebox("tabbar_background", "TabContainer", _agent_stylebox(kTransparent, kTransparent, 0, 0, 0));
	theme->set_color("font_selected_color", "TabContainer", kWhite);
	theme->set_color("font_unselected_color", "TabContainer", kAgentMuted);
	theme->set_color("font_hovered_color", "TabContainer", kAgentText);
	theme->set_font_size("font_size", "TabContainer", 15);

	theme->set_stylebox("panel", "ItemList", _agent_stylebox(kAgentPanel, kAgentBorder, 12, 6, 1));
	theme->set_stylebox("selected", "ItemList", _agent_stylebox(kAgentPanel2, kAgentAccent, 8, 6, 1));
	theme->set_stylebox("selected_focus", "ItemList", _agent_stylebox(kAgentPanel2, kAgentAccent, 8, 6, 1));
	theme->set_stylebox("hovered", "ItemList", _agent_stylebox(Color(0.164f, 0.176f, 0.196f), kAgentBorder, 8, 6, 1));
	theme->set_color("font_color", "ItemList", kAgentText);
	theme->set_color("font_selected_color", "ItemList", kWhite);
	theme->set_font_size("font_size", "ItemList", 15);

	theme->set_color("default_color", "RichTextLabel", kAgentText);
	theme->set_font_size("normal_font_size", "RichTextLabel", 15);
	theme->set_stylebox("normal", "RichTextLabel", _agent_stylebox(kAgentBg, kAgentBorder, 12, 8, 1));

	theme->set_color("font_color", "CheckBox", kAgentText);
	theme->set_color("font_disabled_color", "CheckBox", kAgentMuted);
	// Quiet, slim scrollbars that sit back until the pointer is on them.
	for (int bar = 0; bar < 2; bar++) {
		const String bar_type = bar == 0 ? "VScrollBar" : "HScrollBar";
		Ref<StyleBoxFlat> bar_track = _agent_stylebox_unique(kTransparent, kTransparent, kRadiusXs, 0, 0);
		bar_track->set_content_margin(SIDE_LEFT, 3);
		bar_track->set_content_margin(SIDE_RIGHT, 3);
		bar_track->set_content_margin(SIDE_TOP, 3);
		bar_track->set_content_margin(SIDE_BOTTOM, 3);
		Ref<StyleBoxFlat> bar_grab = _agent_stylebox(kWashA12, kTransparent, kRadiusXs, 0, 0);
		Ref<StyleBoxFlat> bar_grab_hot = _agent_stylebox(Color(1, 1, 1, 0.20f), kTransparent, kRadiusXs, 0, 0);
		Ref<StyleBoxFlat> bar_grab_drag = _agent_stylebox(
				Color(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 0.62f), kTransparent, kRadiusXs, 0, 0);
		theme->set_stylebox("scroll", bar_type, bar_track);
		theme->set_stylebox("scroll_focus", bar_type, bar_track);
		theme->set_stylebox("grabber", bar_type, bar_grab);
		theme->set_stylebox("grabber_highlight", bar_type, bar_grab_hot);
		theme->set_stylebox("grabber_pressed", bar_type, bar_grab_drag);
	}
	theme->set_stylebox("separator", "HSeparator", _agent_stylebox(kAgentBorder, kAgentBorder, 0, 0, 0));
	theme->set_constant("separation", "HSeparator", 1);

	theme->set_color("title_color", "Window", kAgentText);
	theme->set_stylebox("panel", "PopupPanel", _agent_stylebox(kAgentPanel, kAgentBorder, 14, 8, 1));
	theme->set_stylebox("panel", "AcceptDialog", _agent_stylebox(kAgentPanel, kAgentBorder, 14, 10, 1));
	theme->set_color("font_color", "AcceptDialog", kAgentText);

	const String style_id = p_style_id.is_empty() ? EditorAtmosphere::current_style() : EditorAtmosphere::normalize_style(p_style_id);
	EditorAtmosphere::apply_to_theme(theme, style_id);
	if (style_id != "graphite") {
		if (EditorAtmosphere::has_editor_spec(style_id)) {
			const EditorAtmosphere::EditorSpec spec = EditorAtmosphere::get_editor_spec(style_id);
			theme->set_color("caret_color", "LineEdit", spec.accent);
			theme->set_color("caret_color", "TextEdit", spec.accent);
			theme->set_color("font_selected_color", "ItemList", spec.text);
			theme->set_color("font_selected_color", "TabContainer", spec.text);
		} else {
			const EditorAtmosphere::Palette palette = EditorAtmosphere::get_palette(style_id);
			theme->set_color("caret_color", "LineEdit", palette.accent);
			theme->set_color("caret_color", "TextEdit", palette.accent);
			theme->set_color("font_selected_color", "ItemList", kWhite);
			theme->set_color("font_selected_color", "TabContainer", kWhite);
		}
	}
	return theme;
}

Ref<Theme> _make_agent_theme(const String &p_style_id) {
	const String style_id = p_style_id.is_empty() ? EditorAtmosphere::current_style() : EditorAtmosphere::normalize_style(p_style_id);
	const String key = style_id + "|" + _stylebox_atmosphere_fingerprint();
	HashMap<String, Ref<Theme>> &cache = _theme_cache();
	Ref<Theme> *found = cache.getptr(key);
	if (found != nullptr && found->is_valid()) {
		return *found;
	}
	Ref<Theme> theme = _make_agent_theme_build(p_style_id);
	cache.insert(key, theme);
	return theme;
}

void _collect_gd_files(const String &p_dir, const String &p_relative, Vector<String> &r_paths, int p_limit) {
	if (r_paths.size() >= p_limit) {
		return;
	}
	Ref<DirAccess> da = DirAccess::open(p_dir);
	if (da.is_null()) {
		return;
	}
	const PackedStringArray files = da->get_files();
	for (int i = 0; i < files.size() && r_paths.size() < p_limit; i++) {
		if (String(files[i]).ends_with(".gd")) {
			r_paths.push_back("res://" + (p_relative.is_empty() ? String() : p_relative + "/") + String(files[i]));
		}
	}
	const PackedStringArray dirs = da->get_directories();
	for (int i = 0; i < dirs.size() && r_paths.size() < p_limit; i++) {
		const String name = dirs[i];
		if (name.begins_with(".") || name == "addons") {
			continue;
		}
		_collect_gd_files(p_dir.path_join(name), p_relative.is_empty() ? name : p_relative + "/" + name, r_paths, p_limit);
	}
}

bool _is_user_attachment_path(const String &p_path) {
	const String ext = p_path.get_extension().to_lower();
	return ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "webp" ||
			ext == "pdf" || ext == "wav" || ext == "mp3" ||
			ext == "mp4" || ext == "m4v" || ext == "webm" || ext == "mov";
}

bool _artifact_path_is_dir(const String &p_path) {
	if (p_path.ends_with("/")) {
		return true;
	}
	String path = p_path;
	if (path.begins_with("res://") || path.begins_with("user://")) {
		path = ProjectSettings::get_singleton()->globalize_path(path);
	}
	return DirAccess::dir_exists_absolute(path);
}

Vector<String> _string_paths_from_variant(const Variant &p_value) {
	Vector<String> paths;
	if (p_value.get_type() == Variant::PACKED_STRING_ARRAY) {
		const PackedStringArray packed = p_value;
		for (int i = 0; i < packed.size(); i++) {
			paths.push_back(packed[i]);
		}
	} else if (p_value.get_type() == Variant::ARRAY) {
		const Array array = p_value;
		for (int i = 0; i < array.size(); i++) {
			paths.push_back(String(array[i]));
		}
	}
	return paths;
}

String _review_file_path(ItemList *p_review_files, int p_index, Dictionary *r_meta) {
	Dictionary meta;
	String path;
	if (p_review_files != nullptr && p_index >= 0 && p_index < p_review_files->get_item_count()) {
		const Variant item_metadata = p_review_files->get_item_metadata(p_index);
		if (item_metadata.get_type() == Variant::DICTIONARY) {
			meta = item_metadata;
			path = String(meta.get("path", ""));
		} else if (item_metadata.get_type() == Variant::STRING) {
			path = String(item_metadata);
		}
	}
	if (r_meta != nullptr) {
		*r_meta = meta;
	}
	return path;
}

void _reveal_in_filesystem(const String &p_path, Label *p_status) {
	if (p_status == nullptr) {
		return;
	}
	if (!p_path.begins_with("res://")) {
		p_status->set_text(TTR("{path} is outside the project resource directory and cannot be revealed in the file system.").format(Dictionary({ { "path", p_path } })));
		return;
	}
	FileSystemDock *dock = EditorInterface::get_singleton()->get_file_system_dock();
	if (dock == nullptr) {
		p_status->set_text(TTR("The FileSystem panel is unavailable."));
		return;
	}
	dock->navigate_to_path(p_path);
	p_status->set_text(TTR("Revealed {path}").format(Dictionary({ { "path", p_path } })));
}

String _artifact_kind_label(const String &p_path) {
	const String extension = p_path.get_extension().to_lower();
	if (extension == "tscn" || extension == "scn") {
		return "Scene";
	}
	if (extension == "gd" || extension == "cs" || extension == "shader" || extension == "gdshader") {
		return TTR("Script");
	}
	if (extension == "png" || extension == "jpg" || extension == "jpeg" || extension == "webp" || extension == "svg") {
		return TTR("Image");
	}
	if (extension == "tres" || extension == "res") {
		return TTR("Resource");
	}
	return TTR("File");
}

Dictionary _artifact_card_result(const Array &p_files, int p_staged_count) {
	Dictionary out;
	const int total_files = p_files.size();
	Array shown_files;
	for (int i = 0; i < MIN(6, total_files); i++) {
		shown_files.push_back(p_files[i]);
	}
	out["kind"] = "artifacts";
	out["title"] = TTR("Artifacts from this run");
	out["files"] = shown_files;
	out["summary"] = p_staged_count > 0
			? TTR("{total_files} files | {staged_count} waiting for review").format(Dictionary({ { "total_files", total_files }, { "staged_count", p_staged_count } }))
			: TTR("{total_files} files written").format(Dictionary({ { "total_files", total_files } }));
	return out;
}

String _chat_title_from_list(const Array &p_chats, const String &p_chat_id) {
	for (int i = 0; i < p_chats.size(); i++) {
		if (p_chats[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary chat = p_chats[i];
		if (String(chat.get("id", "")) == p_chat_id) {
			return String(chat.get("title", ""));
		}
	}
	return String();
}

String _selected_chat_id(AgentHost *p_host, OptionButton *p_chat_select) {
	if (p_host == nullptr || p_chat_select == nullptr) {
		return String();
	}
	const int selected = p_chat_select->get_selected();
	if (selected < 0) {
		return String();
	}
	return String(p_chat_select->get_item_metadata(selected));
}

bool _md_table_separator(const String &p_line) {
	// A pipe row only becomes a table when the next line is the markdown
	// separator (`| --- | :--: |`); prose that happens to contain a pipe stays
	// prose, and a half-streamed table falls back to text until it is complete.
	const String line = p_line.strip_edges();
	if (line.find("|") < 0 || line.find("-") < 0) {
		return false;
	}
	const PackedStringArray cells = line.split("|");
	int ruled = 0;
	for (int i = 0; i < cells.size(); i++) {
		String cell = cells[i].strip_edges();
		if (cell.is_empty()) {
			continue;
		}
		if (cell.begins_with(":")) {
			cell = cell.substr(1);
		}
		if (cell.ends_with(":")) {
			cell = cell.substr(0, cell.length() - 1);
		}
		if (cell.is_empty()) {
			return false;
		}
		for (int c = 0; c < cell.length(); c++) {
			if (cell[c] != '-') {
				return false;
			}
		}
		ruled++;
	}
	return ruled >= 1;
}

PackedStringArray _md_table_cells(const String &p_line) {
	String line = p_line.strip_edges();
	if (line.begins_with("|")) {
		line = line.substr(1);
	}
	if (line.ends_with("|")) {
		line = line.substr(0, line.length() - 1);
	}
	PackedStringArray cells = line.split("|");
	for (int i = 0; i < cells.size(); i++) {
		cells.set(i, cells[i].strip_edges());
	}
	return cells;
}

int _md_widest_token(const String &p_text) {
	// Column width should fit the longest unbreakable token, not the whole cell:
	// a column of prose can wrap, an identifier like CharacterBody2D can not.
	int widest = 0;
	int run = 0;
	for (int i = 0; i < p_text.length(); i++) {
		const char32_t ch = p_text[i];
		if (ch == ' ' || ch == '\t') {
			widest = MAX(widest, run);
			run = 0;
		} else if (ch >= 0x2E80) {
			widest = MAX(widest, run);
			widest = MAX(widest, 2);
			run = 0;
		} else {
			run++;
		}
	}
	return MAX(widest, run);
}

bool _is_live_stream_card(const Variant &p_card) {
	if (p_card.get_type() != Variant::DICTIONARY) {
		return false;
	}
	const Dictionary card = p_card;
	if (String(card.get("status", "")) != "streaming") {
		return false;
	}
	const String kind = String(card.get("kind", ""));
	return kind == "reasoning" || (kind == "message" && String(card.get("role", "")) == "assistant");
}

bool _streaming_card_span(const Array &p_cards, int &r_start, int &r_end) {
	r_start = p_cards.size();
	r_end = p_cards.size();
	for (int i = p_cards.size() - 1; i >= 0; i--) {
		if (!_is_live_stream_card(p_cards[i])) {
			break;
		}
		r_start = i;
	}
	if (r_start == p_cards.size()) {
		return false;
	}
	r_end = p_cards.size();
	return true;
}

uint64_t _cards_fingerprint(const Array &p_cards) {
	uint64_t h = 1469598103934665603ULL;
	const uint64_t prime = 1099511628211ULL;
	const auto mix = [&h, prime](uint64_t p_value) {
		h ^= p_value;
		h *= prime;
	};
	mix(uint64_t(p_cards.size()));
	for (int i = 0; i < p_cards.size(); i++) {
		if (p_cards[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary card = p_cards[i];
		mix(uint64_t(String(card.get("kind", "")).hash()));
		mix(uint64_t(String(card.get("status", "")).hash()));
		mix(uint64_t(String(card.get("intent", "")).hash()));
		mix(uint64_t(String(card.get("call_id", "")).hash()));
		const Array locations = card.get("locations", Array());
		mix(uint64_t(locations.size()));
		for (int j = 0; j < locations.size(); j++) {
			mix(uint64_t(String(locations[j]).hash()));
		}
		const String text = String(card.get("text", ""));
		const String result = String(card.get("result", ""));
		mix(uint64_t(text.length()));
		mix(uint64_t(text.hash()));
		mix(uint64_t(result.length()));
		mix(uint64_t(result.hash()));
		// `content` is the field the transcript actually renders (answer text,
		// reasoning text, tool output). Leaving it out of the fingerprint made
		// every streaming update hash the same as the previous frame, so the
		// panel sat on the old transcript while tokens were already arriving.
		const String content = String(card.get("content", ""));
		mix(uint64_t(content.length()));
		mix(uint64_t(content.hash()));
	}
	return h;
}

void _variant_fingerprint_mix(uint64_t &r_hash, const Variant &p_value, int p_depth) {
	const uint64_t prime = 1099511628211ULL;
	const auto mix = [&r_hash, prime](uint64_t p_v) {
		r_hash ^= p_v;
		r_hash *= prime;
	};
	mix(uint64_t(p_value.get_type()));
	if (p_depth > 10) {
		return;
	}
	if (p_value.get_type() == Variant::ARRAY) {
		const Array array = p_value;
		mix(uint64_t(array.size()));
		for (int i = 0; i < array.size(); i++) {
			_variant_fingerprint_mix(r_hash, array[i], p_depth + 1);
		}
	} else if (p_value.get_type() == Variant::DICTIONARY) {
		const Dictionary dict = p_value;
		mix(uint64_t(dict.size()));
		for (const KeyValue<Variant, Variant> &E : dict) {
			_variant_fingerprint_mix(r_hash, E.key, p_depth + 1);
			_variant_fingerprint_mix(r_hash, E.value, p_depth + 1);
		}
	} else {
		mix(uint64_t(p_value.hash()));
	}
}

uint64_t _variant_fingerprint(const Variant &p_value) {
	uint64_t h = 1469598103934665603ULL;
	_variant_fingerprint_mix(h, p_value, 0);
	return h;
}

PanelContainer *_make_panel_header(const String &p_title, const String &p_subtitle,
		const String &p_title_name, const String &p_back_name, PanelHeaderParts *r_parts) {
	PanelContainer *header = memnew(PanelContainer);
	header->set_name("PanelHeader");
	header->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	Ref<StyleBoxEmpty> empty;
	empty.instantiate();
	header->add_theme_style_override("panel", empty);

	HBoxContainer *row = memnew(HBoxContainer);
	row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	row->add_theme_constant_override("separation", kSpaceSm);
	header->add_child(row);

	Button *back = memnew(Button);
	back->set_name(p_back_name);
	back->set_text(String::utf8("←"));
	back->set_tooltip_text(TTR("Back to overview"));
	back->set_focus_mode(Control::FOCUS_ALL);
	back->set_custom_minimum_size(Size2(kControlMd, kControlMd));
	back->set_v_size_flags(Control::SIZE_SHRINK_BEGIN);
	_agent_apply_ghost_button_styles(back);
	// Keep the shared panel header keyboard focus ring at the 2px baseline.
	back->add_theme_style_override("focus", _agent_stylebox(kTransparent, kAgentAccent, kRadiusSm, 4, 2));
	row->add_child(back);

	VBoxContainer *text = memnew(VBoxContainer);
	text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	text->add_theme_constant_override("separation", -2);
	row->add_child(text);

	Label *title = memnew(Label);
	title->set_name(p_title_name);
	title->set_text(p_title);
	title->set_clip_text(true);
	title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 15));
	text->add_child(title);

	Label *subtitle = nullptr;
	if (!p_subtitle.is_empty()) {
		subtitle = memnew(Label);
		subtitle->set_text(p_subtitle);
		subtitle->set_clip_text(true);
		subtitle->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		subtitle->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
		subtitle->add_theme_color_override("font_color", kAgentMuted);
		text->add_child(subtitle);
	}
	if (r_parts != nullptr) {
		r_parts->back = back;
		r_parts->title = title;
		r_parts->subtitle = subtitle;
	}
	return header;
}

PanelContainer *_make_panel_empty(const String &p_name, const String &p_title, const String &p_message) {
	PanelContainer *panel = memnew(PanelContainer);
	panel->set_name(p_name);
	panel->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	panel->add_theme_style_override("panel", _agent_stylebox(kTransparent, kAgentBorder, kRadiusMd, 14, 1));

	VBoxContainer *box = memnew(VBoxContainer);
	box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	box->add_theme_constant_override("separation", kSpaceXs);
	panel->add_child(box);

	Label *title = memnew(Label);
	title->set_text(p_title);
	title->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 13));
	box->add_child(title);

	Label *message = memnew(Label);
	message->set_text(p_message);
	message->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	message->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	message->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	message->add_theme_color_override("font_color", kAgentMuted);
	box->add_child(message);
	return panel;
}

} // namespace ui_detail
} // namespace agent

#endif // TOOLS_ENABLED
