/**************************************************************************/
/*  agent_dock_review.cpp                                                 */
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
#include "ui/shared/ui_tokens.h"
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
using namespace ui_tokens;
using namespace ui_detail;

void AgentDock::_render_resources(AgentHost *p_host) {
	if (chrome_ui.resources_list == nullptr || chrome_ui.resources_status == nullptr) {
		return;
	}
	const Array items = p_host->llm_resources();
	const String signature = JSON::stringify(items);
	if (signature == render_ui.last_resources_signature) {
		return;
	}
	render_ui.last_resources_signature = signature;
	chrome_ui.resource_items = items.duplicate(true);
	chrome_ui.resources_list->clear();
	for (int i = 0; i < items.size(); i++) {
		if (items[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = items[i];
		const String path = String(item.get("path", ""));
		const bool applied = bool(item.get("applied", false));
		const String text = TTR("[{v}] {path}\n{v2} | {v3} | {v4} times{v5}").format(Dictionary({ { "v", _resource_kind_label(String(item.get("kind", "file"))) }, { "path", path }, { "v2", String(item.get("tool", "")) }, { "v3", _resource_action_label(String(item.get("action", "use"))) }, { "v4", int(item.get("count", 1)) }, { "v5", applied ? TTR(" | applied") : String() } }));
		chrome_ui.resources_list->add_item(text);
	}
	if (items.is_empty()) {
		chrome_ui.resources_status->set_text(TTR("This chat has not touched any files yet."));
	} else {
		chrome_ui.resources_status->set_text(TTR("{v} files; double-click to reveal in the file system.").format(Dictionary({ { "v", items.size() } })));
	}
	if (review_ui.files != nullptr) {
		const String previous_review_path = review_ui.selected != nullptr
				? review_ui.selected->get_tooltip_text()
				: String();
		review_ui.files->clear();
		int written = 0;
		int staged_written = 0;
		int total_added = 0;
		int total_removed = 0;
		int current_run_written = 0;
		String current_run_first_path;
		String current_run_signature;
		String first_written_path;
		int first_added = 0;
		int first_removed = 0;
		bool first_diff_supported = false;
		String write_signature;
		for (int i = 0; i < items.size(); i++) {
			if (items[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary item = items[i];
			if (String(item.get("action", "")) != "write") {
				continue;
			}
			if (bool(item.get("reverted", false))) {
				continue;
			}
			if (bool(item.get("applied", false))) {
				continue;
			}
			const String path = String(item.get("path", ""));
			if (path.is_empty()) {
				continue;
			}
			const bool in_current_run = !chrome_ui.run_resource_baseline.has(path) ||
					int(item.get("count", 1)) > int(chrome_ui.run_resource_baseline[path]);
			if (in_current_run) {
				current_run_written++;
				if (current_run_first_path.is_empty()) {
					current_run_first_path = path;
				}
				current_run_signature += vformat(String::utf8("%s|%d;"), path, int(item.get("count", 1)));
			}
			if (first_written_path.is_empty()) {
				first_written_path = path;
			}
			const bool diff_supported = bool(item.get("diff_supported", false));
			const bool staged = bool(item.get("staged", false));
			if (staged) {
				staged_written++;
			}
			const int item_added = int(item.get("added", 0));
			const int item_removed = int(item.get("removed", 0));
			total_added += item_added;
			total_removed += item_removed;
			const String change = diff_supported
					? vformat(String::utf8("  +%d −%d"), item_added, item_removed)
					: String();
			write_signature += vformat(String::utf8("%s|%d|%d|%d;"), path,
					int(item.get("count", 1)), int(item.get("added", 0)), int(item.get("removed", 0)));
			if (written == 0) {
				first_added = int(item.get("added", 0));
				first_removed = int(item.get("removed", 0));
				first_diff_supported = diff_supported;
			}
			const String display_path = path.trim_prefix("res://");
			review_ui.files->add_item(display_path + change);
			review_ui.files->set_item_tooltip(review_ui.files->get_item_count() - 1,
					TTR("{path}\n{v1} | {v2} | {v3} times | {v4}").format(Dictionary({ { "path", path }, { "v1", String(item.get("tool", "")) }, { "v2", _resource_action_label(String(item.get("action", "write"))) }, { "v3", int(item.get("count", 1)) }, { "v4", staged ? TTR("Staged") : TTR("Written") } })));
			Dictionary meta;
			meta["path"] = path;
			meta["staged"] = staged;
			meta["diff_available"] = bool(item.get("diff_available", false));
			meta["diff_supported"] = diff_supported;
			meta["diff_reason"] = String(item.get("diff_reason", ""));
			meta["before_exists"] = bool(item.get("before_exists", true));
			meta["after_exists"] = bool(item.get("after_exists", true));
			meta["added"] = int(item.get("added", 0));
			meta["removed"] = int(item.get("removed", 0));
			meta["diff"] = item.get("diff", Array());
			review_ui.files->set_item_metadata(review_ui.files->get_item_count() - 1, meta);
			written++;
		}
		if (review_ui.status != nullptr) {
			if (written == 0) {
				review_ui.status->set_text(TTR("No pending changes in this chat; applied or reverted files no longer need review."));
			} else if (staged_written == written) {
				review_ui.status->set_text(TTR("{written} files | +{total_added} -{total_removed} | changes staged").format(Dictionary({ { "written", written }, { "total_added", total_added }, { "total_removed", total_removed } })));
			} else if (staged_written == 0) {
				review_ui.status->set_text(TTR("{written} files | +{total_added} -{total_removed} | written to disk").format(Dictionary({ { "written", written }, { "total_added", total_added }, { "total_removed", total_removed } })));
			} else {
				review_ui.status->set_text(TTR("{written} files | +{total_added} -{total_removed} | {staged_written} staged / {v4} written").format(Dictionary({ { "written", written }, { "total_added", total_added }, { "total_removed", total_removed }, { "staged_written", staged_written }, { "v4", written - staged_written } })));
			}
		}
		if (review_ui.banner_title != nullptr) {
			const Array pending_approvals = p_host->llm_pending_approvals();
			review_ui.banner_title->set_text(pending_approvals.is_empty()
							? TTR("Changes in this chat")
							: TTR("{v} tool calls awaiting approval").format(Dictionary({ { "v", pending_approvals.size() } })));
		}
		if (review_ui.meta != nullptr) {
			if (written == 0) {
				review_ui.meta->set_text(TTR("No pending changes; this clears after you apply or revert."));
			} else if (staged_written == written) {
				review_ui.meta->set_text(TTR("Changes are staged; they are written to project files only after Apply. Revert discards the staging."));
			} else if (staged_written == 0) {
				review_ui.meta->set_text(TTR("Changes were written directly to project files; Revert tries to restore the previous content and keeps them pending if it cannot."));
			} else {
				review_ui.meta->set_text(TTR("Staged changes are written only after Apply; written changes are already on disk, and Revert tries to restore the previous content."));
			}
		}
		if (review_ui.keep != nullptr) {
			if (written == 0) {
				review_ui.keep->set_text(TTR("Apply 0 files"));
			} else if (staged_written == 0) {
				review_ui.keep->set_text(TTR("Keep {written} written files").format(Dictionary({ { "written", written } })));
			} else if (staged_written == written) {
				review_ui.keep->set_text(TTR("Apply {written} files").format(Dictionary({ { "written", written } })));
			} else {
				review_ui.keep->set_text(TTR("Apply {staged_written} staged files").format(Dictionary({ { "staged_written", staged_written } })));
			}
			review_ui.keep->set_disabled(written == 0);
		}
		if (review_ui.ask != nullptr) {
			review_ui.ask->set_disabled(written == 0);
		}
		_update_review_file_bar();
		if (chat_ui.changes_bar != nullptr) {
			if (current_run_signature != chat_ui.changes_ack_signature) {
				chat_ui.changes_ack_signature = current_run_signature;
				chat_ui.changes_acknowledged = false;
			}
			chat_ui.changes_bar->set_visible(current_run_written > 0 && !chat_ui.changes_acknowledged);
		}
		if (chat_ui.changes_label != nullptr) {
			chat_ui.changes_label->set_text(current_run_written > 0
							? TTR("{current_run_written} files pending review").format(Dictionary({ { "current_run_written", current_run_written } }))
							: String());
			chat_ui.changes_label->set_tooltip_text(current_run_written > 0
							? TTR("Files touched by this run; staged changes need Apply, written changes can be kept or reverted")
							: String());
		}
		if (chat_ui.changes_keep != nullptr) {
			chat_ui.changes_keep->set_disabled(current_run_written == 0);
		}
		if (chat_ui.changes_revert != nullptr) {
			chat_ui.changes_revert->set_disabled(current_run_written == 0);
		}
		if (chat_ui.changes_detail != nullptr) {
			String detail;
			if (current_run_written == 1) {
				detail = current_run_first_path.trim_prefix("res://");
			} else if (current_run_written > 1) {
				detail = TTR("{v} and {v1} more").format(Dictionary({ { "v", current_run_first_path.trim_prefix("res://") }, { "v1", current_run_written } }));
			}
			if (written > 0 && first_diff_supported) {
				detail += vformat(String::utf8("  +%d −%d"), first_added, first_removed);
			}
			chat_ui.changes_detail->set_text(detail);
			chat_ui.changes_detail->set_tooltip_text(detail);
		}
		if (review_ui.selected != nullptr) {
			review_ui.selected->set_text(written == 0
							? TTR("No changed files")
							: TTR("Select a file to show its path"));
			if (written == 0) {
				review_ui.selected->set_tooltip_text(String());
			}
		}
		if (written == 0 && review_ui.diff_view != nullptr && !chat_ui.has_pending_diff) {
			review_ui.diff_view->clear();
			review_ui.diff_view->append_text(vformat("[center][color=#8f98a6]%s\n%s[/color][/center]",
					TTR("No files have been written in this chat yet."),
					TTR("Select a file above to see the real diff; changes are staged and only written to project files after you apply them.")));
		}
		if (written > 0) {
			int selected_index = -1;
			for (int i = 0; i < review_ui.files->get_item_count(); i++) {
				const Variant item_metadata = review_ui.files->get_item_metadata(i);
				if (item_metadata.get_type() == Variant::DICTIONARY &&
						String(Dictionary(item_metadata).get("path", "")) == previous_review_path) {
					selected_index = i;
					break;
				}
			}
			const bool previous_still_present = selected_index >= 0;
			if (!previous_still_present) {
				selected_index = 0;
			}
			review_ui.files->select(selected_index);
			if (!previous_still_present) {
				_select_review_file(selected_index);
			} else if (review_ui.selected != nullptr) {
				// Keep the selected path and counts current without replacing a
				// manual patch preview that the user may be reading.
				const Dictionary meta = review_ui.files->get_item_metadata(selected_index);
				const String path = String(meta.get("path", ""));
				String label = path.trim_prefix("res://");
				if (bool(meta.get("diff_supported", false))) {
					label += vformat(String::utf8("  +%d −%d"),
							int(meta.get("added", 0)), int(meta.get("removed", 0)));
				}
				review_ui.selected->set_text(label);
				review_ui.selected->set_tooltip_text(path);
			}
		}
		_refresh_session_meta();
	}
}

void AgentDock::_open_artifact(const String &p_path) {
	if (p_path.is_empty()) {
		return;
	}
	EditorInterface *ei = EditorInterface::get_singleton();
	if (ei == nullptr) {
		return;
	}
	if (chat_ui.status != nullptr) {
		// The confirmation must survive the next poll; otherwise the status line
		// snaps back to the turn numbers before the tab has even opened.
		chrome_ui.status_hold_ms = (OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0) + 2500;
	}
	const String extension = p_path.get_extension().to_lower();
	if (extension == "tscn" || extension == "scn") {
		ei->open_scene_from_path(p_path);
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("Opened scene {path}").format(Dictionary({ { "path", p_path } })));
		}
		return;
	}
	if (extension == "gd" || extension == "cs" || extension == "shader" || extension == "gdshader") {
		const Ref<Resource> resource = ResourceLoader::load(p_path);
		const Ref<Script> script = Ref<Script>(Object::cast_to<Script>(resource.ptr()));
		if (script.is_valid()) {
			ei->edit_script(script, 0, 0, true);
			if (chat_ui.status != nullptr) {
				chat_ui.status->set_text(TTR("Opened script {path}").format(Dictionary({ { "path", p_path } })));
			}
			return;
		}
	}
	// Text-like artifacts belong in the editor too. Godot's script editor can
	// host TextFile tabs for .txt/.md/.json and other editable text formats, so
	// do not send the user to an external app just because the file is not a
	// .gd script. The OS viewer remains the fallback for images and binaries.
	ScriptEditor *script_editor = ei->get_script_editor();
	DocumentEditorContainer *document_editor = script_editor != nullptr ? script_editor->get_script_container() : nullptr;
	if (document_editor != nullptr && document_editor->can_open_file(p_path)) {
		ei->set_main_screen_editor("Script");
		document_editor->open_file(p_path);
		script_editor->focus_editor();
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("Opened in editor: {path}").format(Dictionary({ { "path", p_path } })));
		}
		return;
	}
	// Images expand inline in the conversation, so the user never loses the
	// surrounding chat or gets sent to a desktop image viewer.
	if (extension == "png" || extension == "jpg" || extension == "jpeg" || extension == "webp") {
		_show_artifact_preview(p_path);
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("Previewing {path}").format(Dictionary({ { "path", p_path } })));
		}
		return;
	}
	const String absolute = ProjectSettings::get_singleton()->globalize_path(p_path);
	const Error opened = OS::get_singleton()->shell_open(absolute);
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(opened == OK
						? TTR("Opened {path}").format(Dictionary({ { "path", p_path } }))
						: TTR("Cannot open {path}").format(Dictionary({ { "path", p_path } })));
	}
}

void AgentDock::_reveal_artifact(const String &p_path) {
	if (p_path.is_empty()) {
		return;
	}
	FileSystemDock *dock = EditorInterface::get_singleton()->get_file_system_dock();
	if (dock == nullptr) {
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("The FileSystem panel is unavailable."));
		}
		return;
	}
	dock->navigate_to_path(p_path);
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(TTR("Revealed {path}").format(Dictionary({ { "path", p_path } })));
	}
}

void AgentDock::_open_resource(int p_index) {
	if (chrome_ui.resources_list == nullptr || chrome_ui.resources_status == nullptr ||
			p_index < 0 || p_index >= chrome_ui.resource_items.size()) {
		return;
	}
	if (chrome_ui.resource_items[p_index].get_type() != Variant::DICTIONARY) {
		return;
	}
	const String path = String(Dictionary(chrome_ui.resource_items[p_index]).get("path", ""));
	if (path.is_empty()) {
		return;
	}
	_reveal_in_filesystem(path, chrome_ui.resources_status);
}

void AgentDock::_select_review_file(int p_index) {
	if (review_ui.files == nullptr || review_ui.selected == nullptr ||
			p_index < 0 || p_index >= review_ui.files->get_item_count()) {
		return;
	}
	Dictionary meta;
	const String path = _review_file_path(review_ui.files, p_index, &meta);
	if (path.is_empty()) {
		review_ui.selected->set_text(TTR("No file selected"));
		review_ui.selected->set_tooltip_text(String());
		return;
	}
	String label = path.trim_prefix("res://");
	if (bool(meta.get("diff_supported", false))) {
		label += vformat(String::utf8("  +%d −%d"),
				int(meta.get("added", 0)), int(meta.get("removed", 0)));
	}
	review_ui.selected->set_text(label);
	review_ui.selected->set_tooltip_text(path);
	_render_review_diff(meta);
	if (review_ui.files->get_current() != p_index) {
		review_ui.files->select(p_index);
	}
	_update_review_file_bar();
}

void AgentDock::_render_review_diff(const Dictionary &p_meta) {
	if (review_ui.diff_view == nullptr) {
		return;
	}
	review_ui.diff_view->clear();
	if (!bool(p_meta.get("diff_available", false))) {
		review_ui.diff_view->push_color(kAgentMuted);
		review_ui.diff_view->add_text(TTR("No pre-write baseline; new writes record real diffs starting with this version.\n"));
		review_ui.diff_view->pop();
		return;
	}
	const String path = String(p_meta.get("path", ""));
	const bool before_exists = bool(p_meta.get("before_exists", true));
	const bool after_exists = bool(p_meta.get("after_exists", true));
	if (!before_exists) {
		review_ui.diff_view->push_color(kOkGreenMuted);
		review_ui.diff_view->add_text(TTR("New file\n"));
		review_ui.diff_view->pop();
	} else if (!after_exists) {
		review_ui.diff_view->push_color(kFailRedWarm);
		review_ui.diff_view->add_text(TTR("Deleted file\n"));
		review_ui.diff_view->pop();
	}
	if (!bool(p_meta.get("diff_supported", false))) {
		const String reason = String(p_meta.get("diff_reason", ""));
		review_ui.diff_view->push_color(kAgentMuted);
		review_ui.diff_view->add_text(reason == "too_large"
						? TTR("File too large; no line-by-line diff was generated.\n")
						: TTR("Binary file; text diff is not shown.\n"));
		review_ui.diff_view->pop();
		return;
	}
	const int added = int(p_meta.get("added", 0));
	const int removed = int(p_meta.get("removed", 0));
	review_ui.diff_view->push_color(kInfoBluePale2);
	review_ui.diff_view->add_text(vformat(String::utf8("%s  +%d −%d\n\n"), path.trim_prefix("res://"), added, removed));
	review_ui.diff_view->pop();
	if (added == 0 && removed == 0) {
		review_ui.diff_view->push_color(kAgentMuted);
		review_ui.diff_view->add_text(TTR("Content is identical to the pre-write version.\n"));
		review_ui.diff_view->pop();
		return;
	}
	const Array ops = p_meta.get("diff", Array());
	const int max_lines = 300;
	for (int i = 0; i < ops.size(); i++) {
		if (i >= max_lines) {
			review_ui.diff_view->push_color(kAgentMuted);
			review_ui.diff_view->add_text(TTR("... diff too long; truncated.\n"));
			review_ui.diff_view->pop();
			break;
		}
		if (ops[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary op = ops[i];
		const String kind = String(op.get("op", "ctx"));
		const String text = String(op.get("text", ""));
		Color color = kAgentMuted;
		String prefix = " ";
		int line = int(op.get("new", 0));
		if (kind == "add") {
			color = kOkGreenMuted;
			prefix = "+";
		} else if (kind == "del") {
			color = kFailRedWarm;
			prefix = "-";
			line = int(op.get("old", 0));
		}
		review_ui.diff_view->push_color(color);
		review_ui.diff_view->add_text(vformat(String::utf8("%s %4d  %s\n"), prefix, line, text));
		review_ui.diff_view->pop();
	}
}

void AgentDock::_review_changes_in_editor() {
	String path;
	if (review_ui.files != nullptr && review_ui.files->get_item_count() > 0) {
		int index = review_ui.files->get_current();
		if (index < 0) {
			index = 0;
		}
		path = _review_file_path(review_ui.files, index);
	}
	if (path.is_empty() && review_ui.selected != nullptr) {
		const String selected_path = review_ui.selected->get_tooltip_text();
		if (selected_path.begins_with("res://")) {
			path = selected_path;
		}
	}
	if (path.is_empty()) {
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("No changed files to locate in the editor yet."));
		}
		return;
	}
	_open_artifact(path);
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(TTR("Located the changed file in the editor"));
	}
}

void AgentDock::_view_artifact_in_editor(const String &p_path) {
	if (p_path.is_empty()) {
		_review_changes_in_editor();
		return;
	}
	_open_artifact(p_path);
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(TTR("Located the changed file in the editor"));
	}
}

void AgentDock::_open_editor_bottom_panel(const String &p_name) {
	EditorBottomPanel *panel = EditorNode::get_bottom_panel();
	if (panel != nullptr) {
		const String raw = p_name;
		const String translated = TTR(p_name);
		for (int i = 0; i < panel->get_tab_count(); i++) {
			const String tab_title = String(panel->get_tab_title(i)).strip_edges();
			if (tab_title == raw || tab_title == translated || tab_title.find(raw) >= 0 || tab_title.find(translated) >= 0) {
				panel->set_current_tab(i);
				panel->show();
				if (chat_ui.status != nullptr) {
					chat_ui.status->set_text(TTR("Opened the editor's {translated} panel.").format(Dictionary({ { "translated", translated } })));
				}
				return;
			}
		}
	}
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(TTR("The editor's {v} panel is not available.").format(Dictionary({ { "v", TTR(p_name) } })));
	}
}

void AgentDock::_view_output() {
	_open_editor_bottom_panel("Output");
}

void AgentDock::_open_review_file(int p_index) {
	if (review_ui.files == nullptr || review_ui.status == nullptr ||
			p_index < 0 || p_index >= review_ui.files->get_item_count()) {
		return;
	}
	const String path = _review_file_path(review_ui.files, p_index);
	if (path.is_empty()) {
		return;
	}
	_select_review_file(p_index);
	_reveal_in_filesystem(path, review_ui.status);
}

void AgentDock::_scan_problems() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	Vector<String> paths;
	const String root = host->project_root_path();
	if (!root.is_empty()) {
		_collect_gd_files(root, String(), paths, 128);
	}
	Dictionary args;
	Array path_array;
	for (int i = 0; i < paths.size(); i++) {
		path_array.push_back(paths[i]);
	}
	args["paths"] = path_array;
	const ToolResult result = host->call_tool("workspace.diagnostics", args, false, false);
	review_ui.problems_view->clear();
	if (!result.ok) {
		review_ui.problems_status->set_text(TTR("Scan failed: {v}").format(Dictionary({ { "v", result.code } })));
		workbench_ui.problems_summary = TTR("Scan failed");
		review_ui.problems_view->push_color(Color(1, 0.5f, 0.5f));
		review_ui.problems_view->add_text(result.message);
		review_ui.problems_view->pop();
		return;
	}
	const Dictionary diag_data = result.data;
	Array diagnostics;
	if (diag_data.get("diagnostics", Variant()).get_type() == Variant::ARRAY) {
		diagnostics = diag_data["diagnostics"];
	}
	const int errors = int(diag_data.get("error_count", 0));
	const int warnings = int(diag_data.get("warning_count", 0));
	review_ui.problems_status->set_text(TTR("{errors} errors / {warnings} warnings").format(Dictionary({ { "errors", errors }, { "warnings", warnings } })));
	workbench_ui.problems_summary = review_ui.problems_status->get_text();
	if (diagnostics.is_empty()) {
		review_ui.problems_view->add_text(TTR("No diagnostics. If no scene is open, open one first."));
		return;
	}
	for (int i = 0; i < diagnostics.size(); i++) {
		if (diagnostics[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = diagnostics[i];
		const String path = String(item.get("path", ""));
		const int line = int(item.get("line", 1));
		const String severity = String(item.get("severity", "error"));
		const String meta = path + ":" + itos(line);
		review_ui.problems_view->push_color(severity == "error" ? kFailRedWarm : kWarnGold);
		review_ui.problems_view->append_text("[url=" + meta + "]");
		review_ui.problems_view->add_text(vformat("%s:%d  %s: %s\n", path, line, _severity_label(severity), String(item.get("message", ""))));
		review_ui.problems_view->append_text("[/url]");
		review_ui.problems_view->pop();
	}
}

void AgentDock::_on_problem_clicked(const Variant &p_meta) {
	const String meta = String(p_meta);
	const int colon = meta.rfind(":");
	if (colon <= 0) {
		return;
	}
	const String path = meta.substr(0, colon);
	const int line = meta.substr(colon + 1).to_int();
	EditorInterface *ei = EditorInterface::get_singleton();
	if (ei == nullptr) {
		return;
	}
	Ref<Resource> res = ResourceLoader::load(path);
	if (res.is_valid()) {
		Ref<Script> script;
		script = Ref<Script>(Object::cast_to<Script>(res.ptr()));
		if (script.is_valid()) {
			ei->edit_script(script, line, 0, true);
			ScriptEditor *editor = ei->get_script_editor();
			ScriptEditorBase *base = editor != nullptr ? editor->get_current_editor() : nullptr;
			Ref<Resource> edited = base != nullptr ? base->get_edited_resource() : Ref<Resource>();
			if (edited.is_valid() && edited->get_path() == path) {
				review_ui.problems_status->set_text(TTR("Jumped to {path}:{line}").format(Dictionary({ { "path", path }, { "line", line } })));
			} else {
				review_ui.problems_status->set_text(TTR("Jump failed: {path}").format(Dictionary({ { "path", path } })));
			}
			return;
		}
	}
	if (path.ends_with(".tscn") || path.ends_with(".scn")) {
		ei->open_scene_from_path(path);
		review_ui.problems_status->set_text(TTR("Opened scene {path}").format(Dictionary({ { "path", path } })));
		return;
	}
	review_ui.problems_status->set_text(TTR("Cannot jump to {path}").format(Dictionary({ { "path", path } })));
}

void AgentDock::_set_diff_buttons_enabled(bool p_pending) {
	if (review_ui.diff_accept != nullptr) {
		review_ui.diff_accept->set_disabled(!p_pending);
	}
	if (review_ui.diff_reject != nullptr) {
		review_ui.diff_reject->set_disabled(!p_pending);
	}
	if (chat_ui.pending_bar != nullptr) {
		chat_ui.pending_bar->set_visible(p_pending);
	}
	if (chat_ui.pending_keep != nullptr) {
		chat_ui.pending_keep->set_disabled(!p_pending);
	}
	if (chat_ui.pending_revert != nullptr) {
		chat_ui.pending_revert->set_disabled(!p_pending);
	}
}

void AgentDock::_preview_diff() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || review_ui.diff_input == nullptr) {
		return;
	}
	const String patch = review_ui.diff_input->get_text();
	if (patch.strip_edges().is_empty()) {
		review_ui.diff_status->set_text(TTR("The diff is empty."));
		return;
	}
	Dictionary args;
	args["patch"] = patch;
	const ToolResult result = host->call_tool("workspace.apply_patch", args, true, false);
	review_ui.diff_view->clear();
	if (!result.ok) {
		review_ui.diff_status->set_text(TTR("Preview failed: {v}").format(Dictionary({ { "v", result.code } })));
		review_ui.diff_view->push_color(kFailRedWarm);
		review_ui.diff_view->add_text(result.message);
		review_ui.diff_view->pop();
		chat_ui.has_pending_diff = false;
		chat_ui.pending_patch = String();
		_set_diff_buttons_enabled(false);
		return;
	}
	chat_ui.pending_patch = patch;
	chat_ui.has_pending_diff = true;
	_set_diff_buttons_enabled(true);
	review_ui.diff_status->set_text(TTR("Preview passed; nothing has been written."));
	_render_diff(result.data, result.message, true);
}

void AgentDock::_accept_diff() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || !chat_ui.has_pending_diff) {
		return;
	}
	Dictionary args;
	args["patch"] = chat_ui.pending_patch;
	const ToolResult result = host->call_tool("workspace.apply_patch", args, false, true);
	if (!result.ok) {
		review_ui.diff_status->set_text(TTR("Accept failed: {v}").format(Dictionary({ { "v", result.code } })));
		review_ui.diff_view->clear();
		review_ui.diff_view->push_color(kFailRedWarm);
		review_ui.diff_view->add_text(result.message);
		review_ui.diff_view->pop();
		return;
	}
	chat_ui.has_pending_diff = false;
	chat_ui.pending_patch = String();
	_set_diff_buttons_enabled(false);
	review_ui.diff_status->set_text(TTR("Accepted and written to disk."));
	_render_diff(result.data, result.message, true);
	refresh(host->get_snapshot());
}

void AgentDock::_reject_diff() {
	chat_ui.has_pending_diff = false;
	chat_ui.pending_patch = String();
	_set_diff_buttons_enabled(false);
	review_ui.diff_status->set_text(TTR("Rejected; nothing was written."));
	review_ui.diff_view->clear();
	review_ui.diff_view->add_text(TTR("No changes were applied."));
}

void AgentDock::_acknowledge_changes() {
	if (chat_ui.changes_bar == nullptr) {
		return;
	}
	chat_ui.changes_acknowledged = true;
	chat_ui.changes_bar->set_visible(false);
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(TTR("This round of changes is kept; you can still review it later."));
	}
}

void AgentDock::_ask_about_review_diff() {
	String path;
	if (review_ui.selected != nullptr) {
		path = review_ui.selected->get_tooltip_text();
	}
	if (path.is_empty() && review_ui.files != nullptr && review_ui.files->get_item_count() > 0) {
		int index = review_ui.files->get_current();
		if (index < 0) {
			index = 0;
		}
		const Variant item_meta = review_ui.files->get_item_metadata(index);
		if (item_meta.get_type() == Variant::DICTIONARY) {
			path = String(Dictionary(item_meta).get("path", ""));
		}
	}
	const String prompt = path.is_empty()
			? TTR("Explain the changes in the current review and point out the risks.")
			: TTR("Explain the changes in {path} and point out the risks.").format(Dictionary({ { "path", path } }));
	_close_workbench();
	_insert_composer_text(prompt);
}

void AgentDock::_apply_review_changes() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary result = host->llm_keep_writes();
	const int applied = int(result.get("applied", 0));
	if (!bool(result.get("ok", false))) {
		String message = String(result.get("message", TTR("Apply failed"))).strip_edges();
		const Array conflicts = result.get("conflicts", Array());
		if (!conflicts.is_empty() && conflicts[0].get_type() == Variant::DICTIONARY) {
			const Dictionary first = conflicts[0];
			message = TTR("{v}: {v1}").format(Dictionary({ { "v", String(first.get("path", "")) }, { "v1", String(first.get("reason", message)) } }));
		}
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("Apply failed; no files were written: {message}").format(Dictionary({ { "message", message } })));
		}
		render_ui.last_resources_signature = String();
		_render_resources(host);
		return;
	}
	chat_ui.changes_acknowledged = true;
	if (chat_ui.changes_bar != nullptr) {
		chat_ui.changes_bar->set_visible(false);
	}
	render_ui.last_resources_signature = String();
	_render_resources(host);
	if (chat_ui.status != nullptr) {
		if (applied > 0) {
			chat_ui.status->set_text(TTR("Applied {applied} files; pending records cleared.").format(Dictionary({ { "applied", applied } })));
		} else {
			chat_ui.status->set_text(TTR("No files to apply."));
		}
	}
}

void AgentDock::_revert_changes() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary result = host->llm_revert_writes();
	const int reverted = int(result.get("reverted", 0));
	const int skipped = int(result.get("skipped", 0));
	const int failed = int(result.get("failed", 0));
	// Re-render resources because the entries now carry reverted=true for the
	// files that were restored; the pending bar disappears when nothing is left.
	render_ui.last_resources_signature = String();
	_render_resources(host);
	if (chat_ui.status != nullptr) {
		if (reverted > 0 && skipped == 0 && failed == 0) {
			chat_ui.status->set_text(TTR("Reverted {reverted} files to their pre-write state.").format(Dictionary({ { "reverted", reverted } })));
		} else if (reverted > 0) {
			chat_ui.status->set_text(TTR("Reverted {reverted} files; {v1} skipped (changed after writing or not text) and remain pending.").format(Dictionary({ { "reverted", reverted }, { "v1", skipped + failed } })));
		} else {
			chat_ui.status->set_text(TTR("No files were reverted; {v} skipped (changed after writing, not text, or no pre-write baseline).").format(Dictionary({ { "v", skipped + failed } })));
		}
	}
}

void AgentDock::_render_diff(const Dictionary &p_data, const String &p_message, bool p_ok) {
	if (review_ui.diff_view == nullptr) {
		return;
	}
	if (!p_ok) {
		review_ui.diff_view->push_color(kFailRedWarm);
		review_ui.diff_view->add_text(p_message);
		review_ui.diff_view->pop();
		return;
	}
	review_ui.diff_view->clear();
	Array files;
	if (p_data.get("files", Variant()).get_type() == Variant::ARRAY) {
		files = p_data["files"];
	}
	for (int i = 0; i < files.size(); i++) {
		if (files[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary file = files[i];
		review_ui.diff_view->push_color(kInfoBluePale2);
		review_ui.diff_view->add_text(vformat("%s  %s  +%d -%d\n",
				String(file.get("action", "?")),
				String(file.get("path", "?")),
				int(file.get("added", 0)),
				int(file.get("removed", 0))));
		review_ui.diff_view->pop();
	}
	if (bool(p_data.get("already_applied", false))) {
		review_ui.diff_view->push_color(kWarnGold);
		review_ui.diff_view->add_text(TTR("\nThe patch was already applied; nothing changed this time.\n"));
		review_ui.diff_view->pop();
	}
	const String preview = String(p_data.get("preview", ""));
	const Vector<String> lines = preview.split("\n");
	for (int i = 0; i < lines.size(); i++) {
		const String line = lines[i];
		Color color(0.82f, 0.82f, 0.82f);
		if (line.begins_with("+") && !line.begins_with("+++")) {
			color = Color(0.45f, 0.85f, 0.45f);
		} else if (line.begins_with("-") && !line.begins_with("---")) {
			color = kFailRedWarm;
		} else if (line.begins_with("@@")) {
			color = Color(0.45f, 0.8f, 1.0f);
		}
		review_ui.diff_view->push_color(color);
		review_ui.diff_view->add_text(line + "\n");
		review_ui.diff_view->pop();
	}
}

} // namespace agent

#endif // TOOLS_ENABLED
