#include "ui/dock/agent_dock.h"
#include "ui/shared/ui_names.h"
#include "ui/shared/ui_detail.h"
#include "ui/shared/ui_tokens.h"
#include "ui/widgets/agent_composer_input.h"
#include "ui/widgets/agent_dock_resize_handle.h"
#include "ui/widgets/agent_atmosphere_control.h"

#ifdef TOOLS_ENABLED

#include "agent_host.h"
#include "llm/message_content_util.h"
#include "core/agent_prompt.h"
#include "llm/llm_providers.h"
#include "visual/execution_presentation.h"
#include "visual/preview_service.h"

#include "core/io/json.h"
#include "core/io/http_client.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/io/resource.h"
#include "core/io/resource_loader.h"
#include "core/input/input_event.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/string/translation_server.h"
#include "core/config/project_settings.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/message_queue.h"
#include "core/object/script_language.h"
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
#include "scene/resources/image_texture.h"
#include "scene/gui/tree.h"
#include "scene/main/window.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/http_request.h"
#include "scene/main/canvas_layer.h"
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
	if (resources_list == nullptr || resources_status == nullptr) {
		return;
	}
	const Array items = p_host->llm_resources();
	const String signature = JSON::stringify(items);
	if (signature == last_resources_signature) {
		return;
	}
	last_resources_signature = signature;
	resource_items = items.duplicate(true);
	resources_list->clear();
	for (int i = 0; i < items.size(); i++) {
		if (items[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = items[i];
		const String path = String(item.get("path", ""));
		const bool applied = bool(item.get("applied", false));
		const String text = vformat(TTR("[%s] %s\n%s | %s | %d times%s"),
				_resource_kind_label(String(item.get("kind", "file"))), path,
				String(item.get("tool", "")), _resource_action_label(String(item.get("action", "use"))),
				int(item.get("count", 1)), applied ? TTR(" | applied") : String());
		resources_list->add_item(text);
	}
	if (items.is_empty()) {
		resources_status->set_text(TTR("This chat has not touched any files yet."));
	} else {
		resources_status->set_text(vformat(TTR("%d files; double-click to reveal in the file system."), items.size()));
	}
	if (review_files != nullptr) {
		const String previous_review_path = review_selected != nullptr
				? review_selected->get_tooltip_text()
				: String();
		review_files->clear();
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
			const bool in_current_run = !run_resource_baseline.has(path) ||
					int(item.get("count", 1)) > int(run_resource_baseline[path]);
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
			review_files->add_item(display_path + change);
			review_files->set_item_tooltip(review_files->get_item_count() - 1,
					vformat(TTR("%s\n%s | %s | %d times | %s"), path,
							String(item.get("tool", "")), _resource_action_label(String(item.get("action", "write"))),
							int(item.get("count", 1)),
							staged ? TTR("Staged") : TTR("Written")));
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
			review_files->set_item_metadata(review_files->get_item_count() - 1, meta);
			written++;
		}
		if (review_status != nullptr) {
			if (written == 0) {
				review_status->set_text(TTR("No pending changes in this chat; applied or reverted files no longer need review."));
			} else if (staged_written == written) {
				review_status->set_text(vformat(TTR("%d files | +%d -%d | changes staged"),
						written, total_added, total_removed));
			} else if (staged_written == 0) {
				review_status->set_text(vformat(TTR("%d files | +%d -%d | written to disk"),
						written, total_added, total_removed));
			} else {
				review_status->set_text(vformat(TTR("%d files | +%d -%d | %d staged / %d written"),
						written, total_added, total_removed, staged_written, written - staged_written));
			}
		}
		if (review_banner_title != nullptr) {
			const Array pending_approvals = p_host->llm_pending_approvals();
			review_banner_title->set_text(pending_approvals.is_empty()
					? TTR("Changes in this chat")
					: vformat(TTR("%d tool calls awaiting approval"), pending_approvals.size()));
		}
		if (review_meta != nullptr) {
			if (written == 0) {
				review_meta->set_text(TTR("No pending changes; this clears after you apply or revert."));
			} else if (staged_written == written) {
				review_meta->set_text(TTR("Changes are staged; they are written to project files only after Apply. Revert discards the staging."));
			} else if (staged_written == 0) {
				review_meta->set_text(TTR("Changes were written directly to project files; Revert tries to restore the previous content and keeps them pending if it cannot."));
			} else {
				review_meta->set_text(TTR("Staged changes are written only after Apply; written changes are already on disk, and Revert tries to restore the previous content."));
			}
		}
		if (review_keep != nullptr) {
			if (written == 0) {
				review_keep->set_text(TTR("Apply 0 files"));
			} else if (staged_written == 0) {
				review_keep->set_text(vformat(TTR("Keep %d written files"), written));
			} else if (staged_written == written) {
				review_keep->set_text(vformat(TTR("Apply %d files"), written));
			} else {
				review_keep->set_text(vformat(TTR("Apply %d staged files"), staged_written));
			}
			review_keep->set_disabled(written == 0);
		}
		if (review_ask != nullptr) {
			review_ask->set_disabled(written == 0);
		}
		_update_review_file_bar();
		if (changes_bar != nullptr) {
			if (current_run_signature != changes_ack_signature) {
				changes_ack_signature = current_run_signature;
				changes_acknowledged = false;
			}
			changes_bar->set_visible(current_run_written > 0 && !changes_acknowledged);
		}
		if (changes_label != nullptr) {
			changes_label->set_text(current_run_written > 0
					? vformat(TTR("%d files pending review"), current_run_written)
					: String());
			changes_label->set_tooltip_text(current_run_written > 0
					? TTR("Files touched by this run; staged changes need Apply, written changes can be kept or reverted")
					: String());
		}
		if (changes_keep != nullptr) {
			changes_keep->set_disabled(current_run_written == 0);
		}
		if (changes_revert != nullptr) {
			changes_revert->set_disabled(current_run_written == 0);
		}
		if (changes_detail != nullptr) {
			String detail;
			if (current_run_written == 1) {
				detail = current_run_first_path.trim_prefix("res://");
			} else if (current_run_written > 1) {
				detail = vformat(TTR("%s and %d more"), current_run_first_path.trim_prefix("res://"), current_run_written);
			}
			if (written > 0 && first_diff_supported) {
				detail += vformat(String::utf8("  +%d −%d"), first_added, first_removed);
			}
			changes_detail->set_text(detail);
			changes_detail->set_tooltip_text(detail);
		}
		if (review_selected != nullptr) {
			review_selected->set_text(written == 0
					? TTR("No changed files")
					: TTR("Select a file to show its path"));
			if (written == 0) {
				review_selected->set_tooltip_text(String());
			}
		}
		if (written == 0 && diff_view != nullptr && !has_pending_diff) {
			diff_view->clear();
			diff_view->append_text(vformat("[center][color=#8f98a6]%s\n%s[/color][/center]",
					TTR("No files have been written in this chat yet."),
					TTR("Select a file above to see the real diff; changes are staged and only written to project files after you apply them.")));
		}
		if (written > 0) {
			int selected_index = -1;
			for (int i = 0; i < review_files->get_item_count(); i++) {
				const Variant item_metadata = review_files->get_item_metadata(i);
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
			review_files->select(selected_index);
			if (!previous_still_present) {
				_select_review_file(selected_index);
			} else if (review_selected != nullptr) {
				// Keep the selected path and counts current without replacing a
				// manual patch preview that the user may be reading.
				const Dictionary meta = review_files->get_item_metadata(selected_index);
				const String path = String(meta.get("path", ""));
				String label = path.trim_prefix("res://");
				if (bool(meta.get("diff_supported", false))) {
					label += vformat(String::utf8("  +%d −%d"),
							int(meta.get("added", 0)), int(meta.get("removed", 0)));
				}
				review_selected->set_text(label);
				review_selected->set_tooltip_text(path);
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
	if (chat_status != nullptr) {
		// The confirmation must survive the next poll; otherwise the status line
		// snaps back to the turn numbers before the tab has even opened.
		status_hold_ms = (OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0) + 2500;
	}
	const String extension = p_path.get_extension().to_lower();
	if (extension == "tscn" || extension == "scn") {
		ei->open_scene_from_path(p_path);
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(TTR("Opened scene %s"), p_path));
		}
		return;
	}
	if (extension == "gd" || extension == "cs" || extension == "shader" || extension == "gdshader") {
		const Ref<Resource> resource = ResourceLoader::load(p_path);
		const Ref<Script> script = Ref<Script>(Object::cast_to<Script>(resource.ptr()));
		if (script.is_valid()) {
			ei->edit_script(script, 0, 0, true);
			if (chat_status != nullptr) {
				chat_status->set_text(vformat(TTR("Opened script %s"), p_path));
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
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(TTR("Opened in editor: %s"), p_path));
		}
		return;
	}
	// Images expand inline in the conversation, so the user never loses the
	// surrounding chat or gets sent to a desktop image viewer.
	if (extension == "png" || extension == "jpg" || extension == "jpeg" || extension == "webp") {
		_show_artifact_preview(p_path);
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(TTR("Previewing %s"), p_path));
		}
		return;
	}
	const String absolute = ProjectSettings::get_singleton()->globalize_path(p_path);
	const Error opened = OS::get_singleton()->shell_open(absolute);
	if (chat_status != nullptr) {
		chat_status->set_text(opened == OK
				? vformat(TTR("Opened %s"), p_path)
				: vformat(TTR("Cannot open %s"), p_path));
	}
}

void AgentDock::_reveal_artifact(const String &p_path) {
	if (p_path.is_empty()) {
		return;
	}
	FileSystemDock *dock = EditorInterface::get_singleton()->get_file_system_dock();
	if (dock == nullptr) {
		if (chat_status != nullptr) {
			chat_status->set_text(TTR("The FileSystem panel is unavailable."));
		}
		return;
	}
	dock->navigate_to_path(p_path);
	if (chat_status != nullptr) {
		chat_status->set_text(vformat(TTR("Revealed %s"), p_path));
	}
}

void AgentDock::_open_resource(int p_index) {
	if (resources_list == nullptr || resources_status == nullptr ||
			p_index < 0 || p_index >= resource_items.size()) {
		return;
	}
	if (resource_items[p_index].get_type() != Variant::DICTIONARY) {
		return;
	}
	const String path = String(Dictionary(resource_items[p_index]).get("path", ""));
	if (path.is_empty()) {
		return;
	}
	_reveal_in_filesystem(path, resources_status);
}

void AgentDock::_select_review_file(int p_index) {
	if (review_files == nullptr || review_selected == nullptr ||
			p_index < 0 || p_index >= review_files->get_item_count()) {
		return;
	}
	Dictionary meta;
	const String path = _review_file_path(review_files, p_index, &meta);
	if (path.is_empty()) {
		review_selected->set_text(TTR("No file selected"));
		review_selected->set_tooltip_text(String());
		return;
	}
	String label = path.trim_prefix("res://");
	if (bool(meta.get("diff_supported", false))) {
		label += vformat(String::utf8("  +%d −%d"),
				int(meta.get("added", 0)), int(meta.get("removed", 0)));
	}
	review_selected->set_text(label);
	review_selected->set_tooltip_text(path);
	_render_review_diff(meta);
	if (review_files->get_current() != p_index) {
		review_files->select(p_index);
	}
	_update_review_file_bar();
}

void AgentDock::_render_review_diff(const Dictionary &p_meta) {
	if (diff_view == nullptr) {
		return;
	}
	diff_view->clear();
	if (!bool(p_meta.get("diff_available", false))) {
		diff_view->push_color(kAgentMuted);
		diff_view->add_text(TTR("No pre-write baseline; new writes record real diffs starting with this version.\n"));
		diff_view->pop();
		return;
	}
	const String path = String(p_meta.get("path", ""));
	const bool before_exists = bool(p_meta.get("before_exists", true));
	const bool after_exists = bool(p_meta.get("after_exists", true));
	if (!before_exists) {
		diff_view->push_color(kOkGreenMuted);
		diff_view->add_text(TTR("New file\n"));
		diff_view->pop();
	} else if (!after_exists) {
		diff_view->push_color(kFailRedWarm);
		diff_view->add_text(TTR("Deleted file\n"));
		diff_view->pop();
	}
	if (!bool(p_meta.get("diff_supported", false))) {
		const String reason = String(p_meta.get("diff_reason", ""));
		diff_view->push_color(kAgentMuted);
		diff_view->add_text(reason == "too_large"
				? TTR("File too large; no line-by-line diff was generated.\n")
				: TTR("Binary file; text diff is not shown.\n"));
		diff_view->pop();
		return;
	}
	const int added = int(p_meta.get("added", 0));
	const int removed = int(p_meta.get("removed", 0));
	diff_view->push_color(kInfoBluePale2);
	diff_view->add_text(vformat(String::utf8("%s  +%d −%d\n\n"), path.trim_prefix("res://"), added, removed));
	diff_view->pop();
	if (added == 0 && removed == 0) {
		diff_view->push_color(kAgentMuted);
		diff_view->add_text(TTR("Content is identical to the pre-write version.\n"));
		diff_view->pop();
		return;
	}
	const Array ops = p_meta.get("diff", Array());
	const int max_lines = 300;
	for (int i = 0; i < ops.size(); i++) {
		if (i >= max_lines) {
			diff_view->push_color(kAgentMuted);
			diff_view->add_text(TTR("... diff too long; truncated.\n"));
			diff_view->pop();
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
		diff_view->push_color(color);
		diff_view->add_text(vformat(String::utf8("%s %4d  %s\n"), prefix, line, text));
		diff_view->pop();
	}
}

void AgentDock::_review_changes_in_editor() {
	String path;
	if (review_files != nullptr && review_files->get_item_count() > 0) {
		int index = review_files->get_current();
		if (index < 0) {
			index = 0;
		}
		path = _review_file_path(review_files, index);
	}
	if (path.is_empty() && review_selected != nullptr) {
		const String selected_path = review_selected->get_tooltip_text();
		if (selected_path.begins_with("res://")) {
			path = selected_path;
		}
	}
	if (path.is_empty()) {
		if (chat_status != nullptr) {
			chat_status->set_text(TTR("No changed files to locate in the editor yet."));
		}
		return;
	}
	_open_artifact(path);
	if (chat_status != nullptr) {
		chat_status->set_text(TTR("Located the changed file in the editor"));
	}
}

void AgentDock::_view_artifact_in_editor(const String &p_path) {
	if (p_path.is_empty()) {
		_review_changes_in_editor();
		return;
	}
	_open_artifact(p_path);
	if (chat_status != nullptr) {
		chat_status->set_text(TTR("Located the changed file in the editor"));
	}
}

void AgentDock::_open_editor_bottom_panel(const String &p_name) {
	EditorBottomPanel *panel = EditorNode::get_bottom_panel();
	if (panel != nullptr) {
		const String raw = p_name;
		const String translated = TTR(p_name);
		for (int i = 0; i < panel->get_tab_count(); i++) {
			const String title = String(panel->get_tab_title(i)).strip_edges();
			if (title == raw || title == translated || title.find(raw) >= 0 || title.find(translated) >= 0) {
				panel->set_current_tab(i);
				panel->show();
				if (chat_status != nullptr) {
					chat_status->set_text(vformat(TTR("Opened the editor's %s panel."), translated));
				}
				return;
			}
		}
	}
	if (chat_status != nullptr) {
		chat_status->set_text(vformat(TTR("The editor's %s panel is not available."), TTR(p_name)));
	}
}

void AgentDock::_view_output() {
	_open_editor_bottom_panel("Output");
}

void AgentDock::_open_review_file(int p_index) {
	if (review_files == nullptr || review_status == nullptr ||
			p_index < 0 || p_index >= review_files->get_item_count()) {
		return;
	}
	const String path = _review_file_path(review_files, p_index);
	if (path.is_empty()) {
		return;
	}
	_select_review_file(p_index);
	_reveal_in_filesystem(path, review_status);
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
	problems_view->clear();
	if (!result.ok) {
		problems_status->set_text(vformat(TTR("Scan failed: %s"), result.code));
		workbench_problems_summary = TTR("Scan failed");
		problems_view->push_color(Color(1, 0.5f, 0.5f));
		problems_view->add_text(result.message);
		problems_view->pop();
		return;
	}
	const Dictionary diag_data = result.data;
	Array diagnostics;
	if (diag_data.get("diagnostics", Variant()).get_type() == Variant::ARRAY) {
		diagnostics = diag_data["diagnostics"];
	}
	const int errors = int(diag_data.get("error_count", 0));
	const int warnings = int(diag_data.get("warning_count", 0));
	problems_status->set_text(vformat(TTR("%d errors / %d warnings"), errors, warnings));
	workbench_problems_summary = problems_status->get_text();
	if (diagnostics.is_empty()) {
		problems_view->add_text(TTR("No diagnostics. If no scene is open, open one first."));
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
		problems_view->push_color(severity == "error" ? kFailRedWarm : kWarnGold);
		problems_view->append_text("[url=" + meta + "]");
		problems_view->add_text(vformat("%s:%d  %s: %s\n", path, line, _severity_label(severity), String(item.get("message", ""))));
		problems_view->append_text("[/url]");
		problems_view->pop();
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
				problems_status->set_text(vformat(TTR("Jumped to %s:%d"), path, line));
			} else {
				problems_status->set_text(vformat(TTR("Jump failed: %s"), path));
			}
			return;
		}
	}
	if (path.ends_with(".tscn") || path.ends_with(".scn")) {
		ei->open_scene_from_path(path);
		problems_status->set_text(vformat(TTR("Opened scene %s"), path));
		return;
	}
	problems_status->set_text(vformat(TTR("Cannot jump to %s"), path));
}

void AgentDock::_set_diff_buttons_enabled(bool p_pending) {
	if (diff_accept != nullptr) {
		diff_accept->set_disabled(!p_pending);
	}
	if (diff_reject != nullptr) {
		diff_reject->set_disabled(!p_pending);
	}
	if (pending_bar != nullptr) {
		pending_bar->set_visible(p_pending);
	}
	if (pending_keep != nullptr) {
		pending_keep->set_disabled(!p_pending);
	}
	if (pending_revert != nullptr) {
		pending_revert->set_disabled(!p_pending);
	}
}

void AgentDock::_preview_diff() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || diff_input == nullptr) {
		return;
	}
	const String patch = diff_input->get_text();
	if (patch.strip_edges().is_empty()) {
		diff_status->set_text(TTR("The diff is empty."));
		return;
	}
	Dictionary args;
	args["patch"] = patch;
	const ToolResult result = host->call_tool("workspace.apply_patch", args, true, false);
	diff_view->clear();
	if (!result.ok) {
		diff_status->set_text(vformat(TTR("Preview failed: %s"), result.code));
		diff_view->push_color(kFailRedWarm);
		diff_view->add_text(result.message);
		diff_view->pop();
		has_pending_diff = false;
		pending_patch = String();
		_set_diff_buttons_enabled(false);
		return;
	}
	pending_patch = patch;
	has_pending_diff = true;
	_set_diff_buttons_enabled(true);
	diff_status->set_text(TTR("Preview passed; nothing has been written."));
	_render_diff(result.data, result.message, true);
}

void AgentDock::_accept_diff() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || !has_pending_diff) {
		return;
	}
	Dictionary args;
	args["patch"] = pending_patch;
	const ToolResult result = host->call_tool("workspace.apply_patch", args, false, true);
	if (!result.ok) {
		diff_status->set_text(vformat(TTR("Accept failed: %s"), result.code));
		diff_view->clear();
		diff_view->push_color(kFailRedWarm);
		diff_view->add_text(result.message);
		diff_view->pop();
		return;
	}
	has_pending_diff = false;
	pending_patch = String();
	_set_diff_buttons_enabled(false);
	diff_status->set_text(TTR("Accepted and written to disk."));
	_render_diff(result.data, result.message, true);
	refresh(host->get_snapshot());
}

void AgentDock::_reject_diff() {
	has_pending_diff = false;
	pending_patch = String();
	_set_diff_buttons_enabled(false);
	diff_status->set_text(TTR("Rejected; nothing was written."));
	diff_view->clear();
	diff_view->add_text(TTR("No changes were applied."));
}

void AgentDock::_acknowledge_changes() {
	if (changes_bar == nullptr) {
		return;
	}
	changes_acknowledged = true;
	changes_bar->set_visible(false);
	if (chat_status != nullptr) {
		chat_status->set_text(TTR("This round of changes is kept; you can still review it later."));
	}
}

void AgentDock::_ask_about_review_diff() {
	String path;
	if (review_selected != nullptr) {
		path = review_selected->get_tooltip_text();
	}
	if (path.is_empty() && review_files != nullptr && review_files->get_item_count() > 0) {
		int index = review_files->get_current();
		if (index < 0) {
			index = 0;
		}
		const Variant item_meta = review_files->get_item_metadata(index);
		if (item_meta.get_type() == Variant::DICTIONARY) {
			path = String(Dictionary(item_meta).get("path", ""));
		}
	}
	const String prompt = path.is_empty()
			? TTR("Explain the changes in the current review and point out the risks.")
			: vformat(TTR("Explain the changes in %s and point out the risks."), path);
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
			message = vformat(TTR("%s: %s"), String(first.get("path", "")), String(first.get("reason", message)));
		}
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(TTR("Apply failed; no files were written: %s"), message));
		}
		last_resources_signature = String();
		_render_resources(host);
		return;
	}
	changes_acknowledged = true;
	if (changes_bar != nullptr) {
		changes_bar->set_visible(false);
	}
	last_resources_signature = String();
	_render_resources(host);
	if (chat_status != nullptr) {
		if (applied > 0) {
			chat_status->set_text(vformat(TTR("Applied %d files; pending records cleared."), applied));
		} else {
			chat_status->set_text(TTR("No files to apply."));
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
	last_resources_signature = String();
	_render_resources(host);
	if (chat_status != nullptr) {
		if (reverted > 0 && skipped == 0 && failed == 0) {
			chat_status->set_text(vformat(TTR("Reverted %d files to their pre-write state."), reverted));
		} else if (reverted > 0) {
			chat_status->set_text(vformat(
					TTR("Reverted %d files; %d skipped (changed after writing or not text) and remain pending."),
					reverted, skipped + failed));
		} else {
			chat_status->set_text(vformat(
					TTR("No files were reverted; %d skipped (changed after writing, not text, or no pre-write baseline)."),
					skipped + failed));
		}
	}
}

void AgentDock::_render_diff(const Dictionary &p_data, const String &p_message, bool p_ok) {
	if (diff_view == nullptr) {
		return;
	}
	if (!p_ok) {
		diff_view->push_color(kFailRedWarm);
		diff_view->add_text(p_message);
		diff_view->pop();
		return;
	}
	diff_view->clear();
	Array files;
	if (p_data.get("files", Variant()).get_type() == Variant::ARRAY) {
		files = p_data["files"];
	}
	for (int i = 0; i < files.size(); i++) {
		if (files[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary file = files[i];
		diff_view->push_color(kInfoBluePale2);
		diff_view->add_text(vformat("%s  %s  +%d -%d\n",
				String(file.get("action", "?")),
				String(file.get("path", "?")),
				int(file.get("added", 0)),
				int(file.get("removed", 0))));
		diff_view->pop();
	}
	if (bool(p_data.get("already_applied", false))) {
		diff_view->push_color(kWarnGold);
		diff_view->add_text(TTR("\nThe patch was already applied; nothing changed this time.\n"));
		diff_view->pop();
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
		diff_view->push_color(color);
		diff_view->add_text(line + "\n");
		diff_view->pop();
	}
}

} // namespace agent

#endif // TOOLS_ENABLED
