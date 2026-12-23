/**************************************************************************/
/*  agent_dock_workbench.cpp                                              */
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

void AgentDock::_open_workbench() {
	if (workbench_ui.surface == nullptr || team_ui.overlay == nullptr) {
		return;
	}
	_close_card_details();
	_hide_artifact_preview();
	_close_chat_history();
	_show_workbench_page(0);
	team_ui.overlay->set_visible(true);
	workbench_ui.surface->set_visible(true);
	if (workbench_ui.context_bar != nullptr) {
		workbench_ui.context_bar->set_visible(true);
		Container *context_parent = Object::cast_to<Container>(workbench_ui.context_bar->get_parent_control());
		if (context_parent != nullptr) {
			context_parent->notification(Container::NOTIFICATION_SORT_CHILDREN);
		}
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		_update_workbench_surface(host, host->get_snapshot(), host->get_snapshot().get("task", Variant()));
	}
	Control *back = Object::cast_to<Control>(workbench_ui.surface->find_child("WorkbenchBack", true, false));
	if (back != nullptr) {
		back->grab_focus();
	}
}

void AgentDock::_close_workbench() {
	if (workbench_ui.surface == nullptr) {
		return;
	}
	workbench_ui.surface->set_visible(false);
	if (workbench_ui.context_bar != nullptr) {
		workbench_ui.context_bar->set_visible(false);
	}
	if (team_ui.overlay != nullptr) {
		team_ui.overlay->set_visible(false);
	}
}

void AgentDock::_on_workbench_auto_resume_toggled(bool p_enabled) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	host->llm_team_auto_resume(host->chat_active_id(), p_enabled);
}

void AgentDock::_toggle_workbench_queue() {
	workbench_ui.queue_expanded = !workbench_ui.queue_expanded;
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		_update_workbench_surface(host, host->get_snapshot(), host->get_snapshot().get("task", Variant()));
	}
}

void AgentDock::_toggle_workbench_activity() {
	workbench_ui.activity_expanded = !workbench_ui.activity_expanded;
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		_update_workbench_surface(host, host->get_snapshot(), host->get_snapshot().get("task", Variant()));
	}
}

void AgentDock::_toggle_workbench_task_steps() {
	workbench_ui.task_steps_expanded = !workbench_ui.task_steps_expanded;
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		_update_workbench_surface(host, host->get_snapshot(), host->get_snapshot().get("task", Variant()));
	}
}

void AgentDock::_on_workbench_more(int p_id) {
	if (p_id == 0) {
		_toggle_chat_history();
		return;
	}
	if (p_id == 1) {
		AgentHost *host = AgentHost::get_singleton();
		if (host != nullptr) {
			_update_workbench_surface(host, host->get_snapshot(), host->get_snapshot().get("task", Variant()));
		}
		return;
	}
	if (p_id == 2) {
		_close_workbench();
	}
}

void AgentDock::_show_workbench_row_details(const String &p_title, const String &p_body) {
	if (workbench_ui.row_details == nullptr || workbench_ui.row_details_text == nullptr) {
		return;
	}
	workbench_ui.row_details->set_title(p_title.is_empty() ? TTR("Workbench details") : p_title);
	workbench_ui.row_details_text->clear();
	workbench_ui.row_details_text->add_text(p_body);
	workbench_ui.row_details->popup_centered();
}

void AgentDock::_on_workbench_queue_row_input(const Ref<InputEvent> &p_event, const Dictionary &p_item, Control *p_anchor) {
	const Ref<InputEventMouseButton> mouse = p_event;
	if (mouse.is_valid() && mouse->is_pressed() && mouse->get_button_index() == MouseButton::RIGHT) {
		_open_workbench_queue_menu(p_item, p_anchor);
	}
}

void AgentDock::_open_workbench_queue_menu(const Dictionary &p_item, Control *p_anchor) {
	if (workbench_ui.queue_menu == nullptr || p_anchor == nullptr) {
		return;
	}
	workbench_ui.queue_menu_task_id = String(p_item.get("id", ""));
	workbench_ui.queue_menu_payload = JSON::stringify(p_item);
	const Vector2 screen = p_anchor->get_screen_position() + Vector2(0, p_anchor->get_size().y);
	workbench_ui.queue_menu->set_position(Vector2i(int(screen.x), int(screen.y)));
	workbench_ui.queue_menu->popup();
}

void AgentDock::_on_workbench_queue_menu(int p_id) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	if (p_id == 0) {
		_show_workbench_row_details(TTR("Queued task"), workbench_ui.queue_menu_payload);
		return;
	}
	Dictionary out;
	const String chat_id = host->chat_active_id();
	if (p_id == 1 || p_id == 2) {
		out = host->llm_team_queue_move(chat_id, workbench_ui.queue_menu_task_id, p_id == 1 ? -1 : 1);
	} else if (p_id == 3) {
		out = host->llm_team_cancel(chat_id, String(), workbench_ui.queue_menu_task_id);
	}
	if (chat_ui.status != nullptr) {
		if (bool(out.get("ok", false))) {
			chat_ui.status->set_text(p_id == 3 ? TTR("Queued task cancelled.")
											   : (p_id == 1 ? TTR("Queued task moved up.") : TTR("Queued task moved down.")));
		} else if (!out.is_empty()) {
			chat_ui.status->set_text(TTR("Queue operation failed: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
		}
	}
	_update_workbench_surface(host, host->get_snapshot(), host->get_snapshot().get("task", Variant()));
}

void AgentDock::_pause_workbench_member(const String &p_child_id) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || p_child_id.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_subagent_pause(host->chat_active_id(), p_child_id);
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(bool(out.get("ok", false))
						? TTR("The member pauses after the current step.")
						: TTR("Failed to pause member: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
	}
	_update_workbench_surface(host, host->get_snapshot(), host->get_snapshot().get("task", Variant()));
}

void AgentDock::_resume_workbench_member(const String &p_child_id) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || p_child_id.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_subagent_resume(host->chat_active_id(), p_child_id);
	if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(bool(out.get("ok", false))
						? TTR("Member resumed.")
						: TTR("Failed to resume member: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
	}
	_update_workbench_surface(host, host->get_snapshot(), host->get_snapshot().get("task", Variant()));
}

void AgentDock::_stop_workbench_member(const String &p_child_id) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || p_child_id.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_subagent_cancel(host->chat_active_id(), p_child_id,
			String::utf8("stopped from workbench"));
	if (bool(out.get("ok", false))) {
		if (chat_ui.status != nullptr) {
			chat_ui.status->set_text(TTR("Stopped the current task of one team member."));
		}
	} else if (chat_ui.status != nullptr) {
		chat_ui.status->set_text(TTR("Failed to stop member: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
	}
	_update_workbench_surface(host, host->get_snapshot(), host->get_snapshot().get("task", Variant()));
}

void AgentDock::_use_workbench_next_step() {
	if (workbench_ui.next_suggestion.strip_edges().is_empty()) {
		return;
	}
	if (chat_ui.input != nullptr) {
		chat_ui.input->set_text(workbench_ui.next_suggestion);
	}
	_close_workbench();
	_send_chat();
}

void AgentDock::_show_workbench_page(int p_page) {
	if (workbench_ui.surface == nullptr) {
		return;
	}
	const int previous_page = workbench_ui.active_page;
	const bool was_visible = workbench_ui.surface->is_visible();
	const int page = CLAMP(p_page, 0, 7);
	workbench_ui.active_page = page;
	Node *home = workbench_ui.surface->find_child(kWorkbenchHome, true, false);
	if (home != nullptr) {
		CanvasItem *item = Object::cast_to<CanvasItem>(home);
		if (item != nullptr) {
			item->set_visible(page == 0);
		}
	}
	const char *page_names[] = {
		"WorkbenchPageTasks",
		"WorkbenchPageTeam",
		"WorkbenchPageActivity",
		"WorkbenchPageProblems",
		"WorkbenchPageResources",
		"WorkbenchPageApprovals",
		"WorkbenchPageReview",
	};
	const char *page_titles[] = {
		"Tasks",
		"Team",
		"Recent Activity",
		"Project Check",
		"Chat Resources",
		"Approval Inbox",
		"Review Changes",
	};
	for (int i = 0; i < 7; i++) {
		Node *node = workbench_ui.surface->find_child(page_names[i], true, false);
		if (node == nullptr) {
			continue;
		}
		CanvasItem *item = Object::cast_to<CanvasItem>(node);
		if (item != nullptr) {
			item->set_visible(page == i + 1);
		}
	}
	if (workbench_ui.scope_hint != nullptr) {
		const String section = page == 0 ? TTR("Overview") : TTR(page_titles[page - 1]);
		workbench_ui.scope_hint->set_text(TTR("Workbench") + String::utf8(" / ") + section);
	}
	if (workbench_ui.subtitle != nullptr) {
		workbench_ui.subtitle->set_text(page == 0
						? TTR("Overview of the current task, team and review state.")
						: TTR("Back to overview to switch panels."));
	}
	ScrollContainer *scroll = Object::cast_to<ScrollContainer>(workbench_ui.surface->find_child("WorkbenchScroll", true, false));
	if (scroll != nullptr) {
		scroll->set_v_scroll(0);
	}
	if (page == 0 && was_visible) {
		AgentHost *host = AgentHost::get_singleton();
		if (host != nullptr) {
			_update_workbench_surface(host, host->get_snapshot(), host->get_snapshot().get("task", Variant()));
		}
	}
	if (was_visible) {
		if (page > 0) {
			const String back_name = String(page_names[page - 1]) + "Back";
			Button *back = Object::cast_to<Button>(workbench_ui.surface->find_child(back_name, true, false));
			if (back != nullptr && back->is_visible_in_tree()) {
				back->call_deferred("grab_focus");
			}
		} else if (previous_page > 0) {
			static const char *hub_names[] = {
				"WorkbenchHubTasks",
				"WorkbenchHubTeam",
				"WorkbenchHubActivity",
				"WorkbenchHubProblems",
				"WorkbenchHubResources",
				"WorkbenchHubApprovals",
				"WorkbenchHubReview",
			};
			Button *entry = Object::cast_to<Button>(workbench_ui.surface->find_child(hub_names[previous_page - 1], true, false));
			if (entry != nullptr && entry->is_visible_in_tree()) {
				entry->call_deferred("grab_focus");
			}
		}
	}
}

void AgentDock::_update_workbench_surface(AgentHost *p_host, const Dictionary &p_snapshot, const Variant &p_task) {
	if (workbench_ui.surface == nullptr || p_host == nullptr) {
		return;
	}
	const String chat_id = p_host->chat_active_id();
	const Array members = p_host->llm_subagents(chat_id);
	const Dictionary roster = p_host->llm_team_roster(chat_id);
	const Dictionary summary = roster.get("summary", Dictionary());
	const Array queue = roster.get("queue", Array());
	const int running = int(summary.get("running", 0));
	const int paused = int(summary.get("paused", 0));
	const int approvals = p_host->llm_pending_approvals().size();
	const Array recent_calls = p_host->get_recent_calls(12, chat_id);
	auto reset_rows = [](VBoxContainer *p_rows) {
		if (p_rows == nullptr) {
			return;
		}
		for (int i = p_rows->get_child_count() - 1; i >= 0; i--) {
			Node *row = p_rows->get_child(i);
			p_rows->remove_child(row);
			row->queue_free();
		}
	};
	String hub_badge;
	if (workbench_ui.head_badge != nullptr) {
		String badge;
		if (running > 0) {
			badge = TTR("{running} members running").format(Dictionary({ { "running", running } }));
		} else if (paused > 0) {
			badge = TTR("{paused} members paused").format(Dictionary({ { "paused", paused } }));
		} else if (!queue.is_empty()) {
			badge = TTR("Standby | queued {v}").format(Dictionary({ { "v", queue.size() } }));
		} else {
			badge = TTR("Standby");
		}
		if (paused > 0 && running > 0) {
			badge += TTR(" | {paused} paused").format(Dictionary({ { "paused", paused } }));
		}
		if (approvals > 0) {
			badge += TTR(" | {approvals} awaiting approval").format(Dictionary({ { "approvals", approvals } }));
		}
		hub_badge = badge;
		workbench_ui.head_badge->set_text(badge);
		workbench_ui.head_badge->add_theme_color_override("font_color",
				approvals > 0 ? kWarnAmberDeep : (running > 0 ? kAgentAccent : kAgentMuted));
	}
	if (workbench_ui.auto_resume != nullptr) {
		workbench_ui.auto_resume->set_pressed_no_signal(bool(roster.get("auto_resume", true)));
	}
	String hub_summary;
	String task_title;
	String task_state_label;
	int task_done = 0;
	int task_total = 0;
	if (p_task.get_type() == Variant::DICTIONARY && !Dictionary(p_task).is_empty()) {
		const Dictionary task = p_task;
		task_title = String(task.get("title", "")).strip_edges();
		task_state_label = _status_label(String(task.get("state", "planning")));
		const Array steps = task.get("steps", Array());
		task_total = steps.size();
		for (int i = 0; i < steps.size(); i++) {
			if (steps[i].get_type() == Variant::DICTIONARY &&
					String(Dictionary(steps[i]).get("state", "pending")) == "done") {
				task_done++;
			}
		}
	}
	if (workbench_ui.subtitle != nullptr && workbench_ui.active_page == 0) {
		const int role_count = Array(roster.get("members", Array())).size();
		if (!task_title.is_empty()) {
			String detail;
			if (approvals > 0) {
				detail = TTR("{approvals} tasks awaiting approval").format(Dictionary({ { "approvals", approvals } }));
			} else if (task_total > 0) {
				detail = TTR("{v}/{v1} steps").format(Dictionary({ { "v", task_done }, { "v1", task_total } }));
			}
			workbench_ui.subtitle->set_text(detail.is_empty() ? task_title : task_title + String::utf8(" · ") + detail);
			hub_summary = detail.is_empty() ? task_title : task_title + String::utf8(" · ") + detail;
		} else if (members.is_empty() && queue.is_empty()) {
			workbench_ui.subtitle->set_text(TTR("Overview of the current task, team and review state."));
			hub_summary = hub_badge;
		} else {
			workbench_ui.subtitle->set_text(TTR("{role_count} roles | running {running} | queued {v2}").format(Dictionary({ { "role_count", role_count }, { "running", running }, { "v2", queue.size() } })));
			hub_summary = TTR("{role_count} roles | running {running} | queued {v2}").format(Dictionary({ { "role_count", role_count }, { "running", running }, { "v2", queue.size() } }));
		}
	}
	if (workbench_ui.hub_summary != nullptr) {
		workbench_ui.hub_summary->set_text(hub_summary.is_empty() ? hub_badge : hub_summary);
	}
	auto set_hub_meta = [](Label *p_label, const String &p_text) {
		if (p_label != nullptr && p_label->get_text() != p_text) {
			p_label->set_text(p_text);
		}
	};
	if (workbench_ui.hub_tasks_meta != nullptr) {
		String meta = TTR("None");
		if (p_task.get_type() == Variant::DICTIONARY && !Dictionary(p_task).is_empty()) {
			meta = task_total > 0 ? TTR("{v}/{v1} steps").format(Dictionary({ { "v", task_done }, { "v1", task_total } })) : task_state_label;
		}
		set_hub_meta(workbench_ui.hub_tasks_meta, meta);
	}
	if (workbench_ui.hub_team_meta != nullptr) {
		String meta;
		if (running > 0) {
			meta = TTR("{running} members running").format(Dictionary({ { "running", running } }));
		} else if (paused > 0) {
			meta = TTR("{paused} members paused").format(Dictionary({ { "paused", paused } }));
		}
		if (!queue.is_empty()) {
			if (!meta.is_empty()) {
				meta += String::utf8(" · ");
			}
			meta += TTR("Queued {v}").format(Dictionary({ { "v", queue.size() } }));
		}
		set_hub_meta(workbench_ui.hub_team_meta, meta.is_empty() ? TTR("None") : meta);
	}
	if (workbench_ui.hub_activity_meta != nullptr) {
		set_hub_meta(workbench_ui.hub_activity_meta,
				recent_calls.is_empty() ? TTR("None") : TTR("Last {v} calls").format(Dictionary({ { "v", recent_calls.size() } })));
	}
	if (workbench_ui.hub_problems_meta != nullptr) {
		set_hub_meta(workbench_ui.hub_problems_meta,
				workbench_ui.problems_summary.is_empty() ? TTR("Not checked") : workbench_ui.problems_summary);
	}
	if (workbench_ui.hub_resources_meta != nullptr) {
		const int count = chrome_ui.resources_list != nullptr ? chrome_ui.resources_list->get_item_count() : 0;
		set_hub_meta(workbench_ui.hub_resources_meta,
				count > 0 ? TTR("{count} files").format(Dictionary({ { "count", count } })) : TTR("None"));
	}
	if (workbench_ui.hub_approvals_meta != nullptr) {
		set_hub_meta(workbench_ui.hub_approvals_meta,
				approvals > 0 ? TTR("{approvals} awaiting approval").format(Dictionary({ { "approvals", approvals } })) : TTR("None"));
		workbench_ui.hub_approvals_meta->add_theme_color_override("font_color",
				approvals > 0 ? kWarnAmberDeep : kAgentMuted);
	}
	if (workbench_ui.hub_review_meta != nullptr) {
		const int count = review_ui.files != nullptr ? review_ui.files->get_item_count() : 0;
		set_hub_meta(workbench_ui.hub_review_meta,
				count > 0 ? TTR("{count} files").format(Dictionary({ { "count", count } })) : TTR("None"));
	}

	if (workbench_ui.task_status != nullptr && workbench_ui.task_log != nullptr) {
		workbench_ui.task_log->clear();
		workbench_ui.next_suggestion = String();
		if (workbench_ui.task_progress != nullptr) {
			workbench_ui.task_progress->set_visible(false);
			workbench_ui.task_progress->set_value(0);
		}
		if (p_task.get_type() != Variant::DICTIONARY || Dictionary(p_task).is_empty()) {
			if (workbench_ui.task_title != nullptr) {
				workbench_ui.task_title->set_text(TTR("Current task"));
			}
			workbench_ui.task_status->set_text(TTR("No task plan yet."));
			workbench_ui.task_log->add_text(TTR("After the agent calls task.plan, the current task and steps appear here.\n"));
			if (workbench_ui.task_steps != nullptr) {
				workbench_ui.task_steps->set_visible(false);
			}
			workbench_ui.next_suggestion = TTR("Plan this task first, then start executing.");
		} else {
			const Dictionary task = p_task;
			const String task_id = String(task.get("task_id", "?"));
			const String plan_title = String(task.get("title", ""));
			const String state = String(task.get("state", "planning"));
			const Array steps = task.get("steps", Array());
			const Array acceptance = task.get("acceptance", Array());
			int done_steps = 0;
			int failed_steps = 0;
			String next_id;
			String next_intent;
			for (int i = 0; i < steps.size(); i++) {
				if (steps[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary step = steps[i];
				const String step_state = String(step.get("state", "pending"));
				if (step_state == "done") {
					done_steps++;
				} else if (step_state == "failed") {
					failed_steps++;
				}
				if (next_intent.is_empty() && step_state != "done" && step_state != "cancelled") {
					next_id = String(step.get("id", ""));
					next_intent = String(step.get("intent", ""));
				}
			}
			workbench_ui.task_status->set_text(TTR("Task {task_id} | {v1} | {done_steps}/{v3} steps | verification {v4}/{v5}").format(Dictionary({ { "task_id", task_id }, { "v1", _status_label(state) }, { "done_steps", done_steps }, { "v3", steps.size() }, { "v4", int(task.get("acceptance_passed", 0)) }, { "v5", int(task.get("acceptance_count", 0)) } })));
			if (workbench_ui.task_progress != nullptr) {
				workbench_ui.task_progress->set_visible(!steps.is_empty());
				workbench_ui.task_progress->set_max(MAX(1, steps.size()));
				workbench_ui.task_progress->set_value(done_steps);
			}
			if (workbench_ui.task_steps != nullptr) {
				workbench_ui.task_steps->set_visible(!steps.is_empty());
				workbench_ui.task_steps->set_text(workbench_ui.task_steps_expanded ? "Collapse" : "Steps");
			}
			if (workbench_ui.task_title != nullptr) {
				const String task_title_text = String(task.get("title", TTR("Untitled task"))).strip_edges();
				workbench_ui.task_title->set_text(task_title_text.is_empty() ? TTR("Current task") : task_title_text);
			}
			if (!workbench_ui.task_steps_expanded) {
				workbench_ui.task_log->push_color(kAgentMuted);
				if (!next_id.is_empty()) {
					workbench_ui.task_log->add_text(TTR("Next: {next_id}  {next_intent}\n").format(Dictionary({ { "next_id", next_id }, { "next_intent", next_intent } })));
				} else {
					workbench_ui.task_log->add_text(TTR("All steps are complete\n"));
				}
				workbench_ui.task_log->pop();
				workbench_ui.task_log->push_color(Color(kAgentMuted, 0.9f));
				workbench_ui.task_log->add_text(TTR("{v} steps | {done_steps} done\n").format(Dictionary({ { "v", steps.size() }, { "done_steps", done_steps } })));
				workbench_ui.task_log->pop();
			} else {
				// Full task plan projection migrated from the legacy Tasks tab:
				// title/state, per-step tool + match + error detail, acceptance
				// evidence and the most recent tool call.
				workbench_ui.task_log->push_color(_task_state_color(state));
				workbench_ui.task_log->add_text(plan_title + "\n");
				workbench_ui.task_log->pop();
				workbench_ui.task_log->add_text(TTR("Status {v}").format(Dictionary({ { "v", _status_label(state) } })) +
						(failed_steps > 0 ? TTR(" | failed steps {failed_steps}").format(Dictionary({ { "failed_steps", failed_steps } })) : String()) + "\n\n");
				workbench_ui.task_log->add_text(TTR("Steps\n"));
				for (int i = 0; i < steps.size(); i++) {
					if (steps[i].get_type() != Variant::DICTIONARY) {
						continue;
					}
					const Dictionary step = steps[i];
					const String step_state = String(step.get("state", "pending"));
					String icon = String::utf8("·");
					if (step_state == "done") {
						icon = String::utf8("✓");
					} else if (step_state == "running") {
						icon = String::utf8("→");
					} else if (step_state == "failed") {
						icon = String::utf8("!");
					}
					workbench_ui.task_log->push_color(_task_state_color(step_state));
					workbench_ui.task_log->add_text(vformat(String::utf8("%s %s  %s\n"), icon,
							String(step.get("id", "?")), String(step.get("intent", ""))));
					workbench_ui.task_log->pop();

					const String tool = String(step.get("tool", String()));
					const Dictionary match = step.get("match", Dictionary());
					String detail = TTR("     {v} | {v1} | attempt {v2}").format(Dictionary({ { "v", tool.is_empty() ? TTR("(no tool)") : tool }, { "v1", _status_label(step_state) }, { "v2", int(step.get("attempts", 0)) } }));
					if (!match.is_empty()) {
						detail += TTR(" | match ") + _shorten(JSON::stringify(match), 120);
					}
					workbench_ui.task_log->add_text(detail + "\n");
					const String error_code = String(step.get("error_code", String()));
					if (!error_code.is_empty()) {
						workbench_ui.task_log->add_text(TTR("     Error {error_code} | first {v1}\n").format(Dictionary({ { "error_code", error_code }, { "v1", String(step.get("first_error_code", error_code)) } })));
					}
				}
				if (!acceptance.is_empty()) {
					workbench_ui.task_log->add_text(TTR("\nVerification\n"));
					for (int i = 0; i < acceptance.size(); i++) {
						if (acceptance[i].get_type() != Variant::DICTIONARY) {
							continue;
						}
						const Dictionary item = acceptance[i];
						const bool passed = bool(item.get("passed", false));
						workbench_ui.task_log->push_color(passed ? kOkGreen : kNeutralLight);
						workbench_ui.task_log->add_text(vformat(String::utf8("  %s %s\n"),
								passed ? String::utf8("✓") : String::utf8("·"),
								String(item.get("description", ""))));
						workbench_ui.task_log->pop();
					}
				}
				const Dictionary last = task.get("last_tool", Dictionary());
				if (!last.is_empty()) {
					workbench_ui.task_log->add_text(TTR("\nRecent tools {v} | {v1} | {v2}\n").format(Dictionary({ { "v", String(last.get("tool", "?")) }, { "v1", bool(last.get("ok", false)) ? TTR("Success") : TTR("Failed") }, { "v2", String(last.get("code", "")) } })));
				}
			}
			if (!next_intent.is_empty()) {
				workbench_ui.next_suggestion = TTR("Continue with the next step: ") + next_intent;
			} else {
				workbench_ui.next_suggestion = TTR("This task is complete; review the result and suggest the next step.");
			}
		}
	}

	if (workbench_ui.team_status != nullptr && workbench_ui.team_log != nullptr) {
		workbench_ui.team_status->set_text(paused > 0
						? TTR("{running} running | {paused} paused").format(Dictionary({ { "running", running }, { "paused", paused } }))
						: TTR("{running} running").format(Dictionary({ { "running", running } })));
		workbench_ui.team_log->clear();
		const Array roles = roster.get("members", Array());
		Dictionary role_labels;
		for (int i = 0; i < roles.size(); i++) {
			if (roles[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary role_info = roles[i];
			role_labels[String(role_info.get("name", ""))] = String(role_info.get("label", role_info.get("name", "")));
		}
		// Row lists are derived from data + locale + theme. Rebuild only when one
		// of those changes; otherwise every refresh recreated the same rows.
		const String team_rows_sig = JSON::stringify(members) + "|" + JSON::stringify(roles) + "|" +
				String(TranslationServer::get_singleton()->get_locale()) + "|" + itos(chrome_ui.ui_theme_id);
		const bool rebuild_team_rows = workbench_ui.team_rows != nullptr &&
				String(workbench_ui.team_rows->get_meta("rows_sig", String())) != team_rows_sig;
		if (workbench_ui.team_rows != nullptr) {
			workbench_ui.team_rows->set_visible(!members.is_empty());
			if (rebuild_team_rows) {
				workbench_ui.team_rows->set_meta("rows_sig", team_rows_sig);
				for (int i = workbench_ui.team_rows->get_child_count() - 1; i >= 0; i--) {
					Node *row = workbench_ui.team_rows->get_child(i);
					workbench_ui.team_rows->remove_child(row);
					row->queue_free();
				}
			}
		}
		if (members.is_empty()) {
			workbench_ui.team_log->set_visible(true);
			if (!queue.is_empty() && !bool(roster.get("auto_resume", false))) {
				workbench_ui.team_log->add_text(TTR("Queue is paused; turn on auto-resume to start.\n"));
			} else if (!queue.is_empty()) {
				workbench_ui.team_log->add_text(TTR("Claiming a queued task...\n"));
			} else {
				workbench_ui.team_log->add_text(TTR("No members are running.\n"));
			}
			if (!roles.is_empty()) {
				String names;
				for (int i = 0; i < roles.size(); i++) {
					if (roles[i].get_type() != Variant::DICTIONARY) {
						continue;
					}
					if (!names.is_empty()) {
						names += String::utf8("、");
					}
					names += String(Dictionary(roles[i]).get("label", Dictionary(roles[i]).get("name", "")));
				}
				if (!names.is_empty()) {
					workbench_ui.team_log->add_text(TTR("Available roles: ") + names + "\n");
				}
			}
		} else {
			workbench_ui.team_log->set_visible(false);
			for (int i = 0; rebuild_team_rows && i < members.size() && i < 8; i++) {
				if (members[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary member = members[i];
				const Array member_roles = member.get("roles", Array());
				const String role = member_roles.is_empty() ? String() : String(member_roles[0]);
				const String role_label = String(role_labels.get(role, role.is_empty() ? TTR("Member") : role));
				const String status = String(member.get("status", "idle"));
				if (workbench_ui.team_rows == nullptr) {
					continue;
				}

				PanelContainer *member_card = memnew(PanelContainer);
				member_card->set_name(vformat("WorkbenchMemberCard%d", i + 1));
				member_card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				member_card->add_theme_style_override("panel",
						_agent_stylebox(kAgentPanel2, kAgentBorder, kRadiusSm, kSpaceSm, 1));
				workbench_ui.team_rows->add_child(member_card);

				HBoxContainer *row = memnew(HBoxContainer);
				row->set_name(vformat("WorkbenchMember%d", i + 1));
				row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				row->add_theme_constant_override("separation", kSpaceSm);
				member_card->add_child(row);

				PanelContainer *avatar = memnew(PanelContainer);
				avatar->set_custom_minimum_size(Size2(kControlMd, kControlMd));
				avatar->set_v_size_flags(Control::SIZE_SHRINK_BEGIN);
				avatar->add_theme_style_override("panel",
						_agent_stylebox(kAgentBg, kAgentBorder, kRadiusPill, 0, 1));
				row->add_child(avatar);
				Label *glyph = memnew(Label);
				glyph->set_text(role_label.substr(0, 1));
				glyph->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
				glyph->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
				glyph->set_theme_type_variation(ui_theme_variants::role_font_variation(true, kFontMeta));
				avatar->add_child(glyph);

				VBoxContainer *member_text = memnew(VBoxContainer);
				member_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				member_text->set_theme_type_variation(ui_theme_variants::gap_variation(kSpaceXs));
				row->add_child(member_text);

				HBoxContainer *member_head = memnew(HBoxContainer);
				member_head->set_theme_type_variation(ui_theme_variants::gap_variation(kSpaceXs));
				member_text->add_child(member_head);
				Label *name = memnew(Label);
				name->set_text(role_label);
				name->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				name->set_clip_text(true);
				name->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				name->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 13));
				member_head->add_child(name);

				PanelContainer *state_pill = memnew(PanelContainer);
				state_pill->set_name(vformat("WorkbenchMemberStatePill%d", i + 1));
				state_pill->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				const Color state_color = _task_state_color(status);
				Ref<StyleBoxFlat> state_pill_style = _agent_stylebox_unique(
						_agent_tinted_surface(state_color, 0.12f),
						_agent_tinted_border(state_color, 0.32f), kRadiusPill, 0, 1);
				state_pill_style->set_corner_radius_all(kRadiusPill);
				state_pill_style->set_content_margin(SIDE_LEFT, 7);
				state_pill_style->set_content_margin(SIDE_RIGHT, 7);
				state_pill_style->set_content_margin(SIDE_TOP, 1);
				state_pill_style->set_content_margin(SIDE_BOTTOM, 1);
				state_pill->add_theme_style_override("panel", state_pill_style);
				member_head->add_child(state_pill);
				Label *state = memnew(Label);
				state->set_name(vformat("WorkbenchMemberState%d", i + 1));
				state->set_text(_status_label(status));
				state->set_theme_type_variation(ui_theme_variants::font_size_variation(kFontMeta));
				state->add_theme_color_override("font_color", state_color);
				state_pill->add_child(state);

				Button *detail = memnew(Button);
				detail->set_name(vformat("WorkbenchMemberDetail%d", i + 1));
				detail->set_text(TTR("Details"));
				detail->set_flat(true);
				detail->set_focus_mode(Control::FOCUS_ALL);
				detail->set_custom_minimum_size(Size2(0, kControlMd));
				detail->set_tooltip_text(TTR("View member task, steps, and recent output"));
				detail->set_theme_type_variation(ui_theme_variants::role_font_variation(true, kFontMeta));
				detail->connect("pressed", callable_mp(this, &AgentDock::_show_workbench_row_details).bind(TTR("Member details"), JSON::stringify(member)));
				member_head->add_child(detail);
				if (status == "running") {
					Button *pause = memnew(Button);
					pause->set_name(vformat("WorkbenchMemberPause%d", i + 1));
					pause->set_text(TTR("Pause"));
					pause->set_flat(true);
					pause->set_focus_mode(Control::FOCUS_ALL);
					pause->set_custom_minimum_size(Size2(0, kControlMd));
					pause->set_tooltip_text(TTR("Pause after the current step without losing the chat or step progress"));
					pause->set_theme_type_variation(ui_theme_variants::font_size_variation(kFontMeta));
					pause->add_theme_color_override("font_color", kWarnAmberDeep);
					pause->connect("pressed", callable_mp(this, &AgentDock::_pause_workbench_member).bind(String(member.get("child_id", ""))));
					member_head->add_child(pause);
				} else if (status == "paused") {
					Button *resume = memnew(Button);
					resume->set_name(vformat("WorkbenchMemberResume%d", i + 1));
					resume->set_text(TTR("Resume"));
					resume->set_flat(true);
					resume->set_focus_mode(Control::FOCUS_ALL);
					resume->set_custom_minimum_size(Size2(0, kControlMd));
					resume->set_tooltip_text(TTR("Resume from the paused step"));
					resume->set_theme_type_variation(ui_theme_variants::font_size_variation(kFontMeta));
					resume->add_theme_color_override("font_color", kAgentAccent);
					resume->connect("pressed", callable_mp(this, &AgentDock::_resume_workbench_member).bind(String(member.get("child_id", ""))));
					member_head->add_child(resume);
				}
				if (status == "running" || status == "pausing" || status == "paused") {
					Button *stop = memnew(Button);
					stop->set_name(vformat("WorkbenchMemberStop%d", i + 1));
					stop->set_text(TTR("Stop"));
					stop->set_flat(true);
					stop->set_focus_mode(Control::FOCUS_ALL);
					stop->set_custom_minimum_size(Size2(0, kControlMd));
					stop->set_tooltip_text(TTR("Stop this member's current task"));
					stop->set_theme_type_variation(ui_theme_variants::font_size_variation(kFontMeta));
					stop->add_theme_color_override("font_color", kFailRed);
					stop->connect("pressed", callable_mp(this, &AgentDock::_stop_workbench_member).bind(String(member.get("child_id", ""))));
					member_head->add_child(stop);
				}

				Label *task_label = memnew(Label);
				task_label->set_text(_shorten(String(member.get("task", "")).strip_edges(), 80));
				task_label->set_clip_text(true);
				task_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				task_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, kFontMeta));
				member_text->add_child(task_label);

				ProgressBar *bar = memnew(ProgressBar);
				bar->set_name(vformat("WorkbenchMemberProgress%d", i + 1));
				bar->set_show_percentage(false);
				bar->set_custom_minimum_size(Size2(0, 2));
				bar->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				bar->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				bar->add_theme_style_override("background", _agent_stylebox(kAgentBg, kAgentBorder, 1, 0, 0));
				bar->add_theme_style_override("fill", _agent_stylebox(kAgentAccent, kAgentAccent, 1, 0, 0));
				const int max_steps = MAX(1, int(member.get("max_steps", 0)));
				bar->set_max(max_steps);
				bar->set_value(MIN(max_steps, int(member.get("steps", 0))));
				member_text->add_child(bar);
			}
		}
	}

	if (workbench_ui.queue_status != nullptr && workbench_ui.queue_log != nullptr) {
		workbench_ui.queue_status->set_text(TTR("Queued {v}").format(Dictionary({ { "v", queue.size() } })));
		workbench_ui.queue_log->clear();
		if (workbench_ui.queue_all != nullptr) {
			workbench_ui.queue_all->set_visible(queue.size() > 4);
			workbench_ui.queue_all->set_text(workbench_ui.queue_expanded ? "Collapse" : "View all");
		}
		const String queue_rows_sig = JSON::stringify(queue) + "|" + (workbench_ui.queue_expanded ? "1" : "0") + "|" +
				String(TranslationServer::get_singleton()->get_locale()) + "|" + itos(chrome_ui.ui_theme_id);
		const bool rebuild_queue_rows = workbench_ui.queue_rows != nullptr &&
				String(workbench_ui.queue_rows->get_meta("rows_sig", String())) != queue_rows_sig;
		if (rebuild_queue_rows) {
			workbench_ui.queue_rows->set_meta("rows_sig", queue_rows_sig);
			reset_rows(workbench_ui.queue_rows);
		}
		if (queue.is_empty()) {
			workbench_ui.queue_log->add_text(TTR("No queued tasks.\n"));
		} else {
			const int queue_limit = workbench_ui.queue_expanded ? queue.size() : MIN(4, queue.size());
			for (int i = 0; i < queue_limit; i++) {
				if (queue[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary item = queue[i];
				const String role = String(item.get("role_label", item.get("role", TTR("Member"))));
				const String task_text = _shorten(String(item.get("task", "")).strip_edges(), 120);
				const uint64_t queued_ms = uint64_t(item.get("queued_ms", item.get("created_ms", 0)));
				const String wait = _elapsed_label(queued_ms);
				workbench_ui.queue_log->add_text(TTR("- {task_text}\n  {role}{v2} | queued{v3}\n").format(Dictionary({ { "task_text", task_text }, { "role", role }, { "v2", int(item.get("resume_count", 0)) > 0 ? TTR(" (resumed after restart)") : String() }, { "v3", wait.is_empty() ? String() : String::utf8(" ") + wait } })));

				if (!rebuild_queue_rows) {
					continue;
				}
				Button *row = memnew(Button);
				row->set_name(vformat("WorkbenchQueueRow%d", i + 1));
				row->set_flat(true);
				row->set_focus_mode(Control::FOCUS_ALL);
				row->set_custom_minimum_size(Size2(0, 38));
				row->set_tooltip_text(TTR("Click for task details; right-click for queue actions"));
				row->connect("pressed", callable_mp(this, &AgentDock::_show_workbench_row_details).bind(TTR("Queued task"), JSON::stringify(item)));
				row->connect("gui_input", callable_mp(this, &AgentDock::_on_workbench_queue_row_input).bind(item, row));
				workbench_ui.queue_rows->add_child(row);

				HBoxContainer *line = _make_workbench_row_line(row);

				PanelContainer *dot = memnew(PanelContainer);
				dot->set_custom_minimum_size(Size2(6, 6));
				dot->set_h_size_flags(Control::SIZE_SHRINK_CENTER);
				dot->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				dot->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				dot->add_theme_style_override("panel", _agent_stylebox(kAgentMuted, kAgentMuted, 3, 0, 0));
				line->add_child(dot);

				VBoxContainer *body = memnew(VBoxContainer);
				body->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				body->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				body->set_theme_type_variation(ui_theme_variants::gap_variation(0));
				line->add_child(body);

				Label *task_label = memnew(Label);
				task_label->set_text(_shorten(task_text, 42));
				task_label->set_clip_text(true);
				task_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				task_label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				task_label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 13));
				body->add_child(task_label);

				Label *meta = memnew(Label);
				meta->set_text(TTR("{role} | queued{v1}").format(Dictionary({ { "role", role }, { "v1", int(item.get("resume_count", 0)) > 0 ? TTR(" | resumed after restart") : String() } })));
				meta->set_clip_text(true);
				meta->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				meta->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				meta->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
				body->add_child(meta);

				Label *time_label = memnew(Label);
				time_label->set_name(vformat("WorkbenchQueueTime%d", i + 1));
				time_label->set_text(wait.is_empty() ? TTR("Just now") : wait);
				time_label->set_custom_minimum_size(Size2(46, 0));
				time_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
				time_label->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				time_label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				time_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
				line->add_child(time_label);
				row->set_meta("then_ms", int64_t(queued_ms));
				row->set_meta("time_label", row->get_path_to(time_label));
			}
		}
	}

	if (workbench_ui.activity_status != nullptr && workbench_ui.activity_log != nullptr) {
		workbench_ui.activity_status->set_text(TTR("Last {v} calls").format(Dictionary({ { "v", recent_calls.size() } })));
		workbench_ui.activity_log->clear();
		if (workbench_ui.activity_all != nullptr) {
			workbench_ui.activity_all->set_visible(recent_calls.size() > 3);
			workbench_ui.activity_all->set_text(workbench_ui.activity_expanded ? "Collapse" : "View all");
		}
		const String activity_rows_sig = JSON::stringify(recent_calls) + "|" + (workbench_ui.activity_expanded ? "1" : "0") + "|" +
				String(TranslationServer::get_singleton()->get_locale()) + "|" + itos(chrome_ui.ui_theme_id);
		const bool rebuild_activity_rows = workbench_ui.activity_rows != nullptr &&
				String(workbench_ui.activity_rows->get_meta("rows_sig", String())) != activity_rows_sig;
		if (rebuild_activity_rows) {
			workbench_ui.activity_rows->set_meta("rows_sig", activity_rows_sig);
			reset_rows(workbench_ui.activity_rows);
		}
		if (recent_calls.is_empty()) {
			workbench_ui.activity_log->add_text(TTR("No tool calls yet.\n"));
		} else {
			const int activity_limit = workbench_ui.activity_expanded ? recent_calls.size() : MIN(3, recent_calls.size());
			for (int i = 0; i < activity_limit; i++) {
				if (recent_calls[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary call = recent_calls[i];
				const bool ok = bool(call.get("ok", false));
				const String ago = _ticks_ago_label(uint64_t(call.get("at_ms", 0)));
				const String tool_name = String(call.get("name", "?"));
				const String result_text = ok ? TTR("Success") : _status_label(String(call.get("code", "failed")));
				workbench_ui.activity_log->push_color(ok ? Color(0.55f, 0.86f, 0.6f) : kFailRed);
				workbench_ui.activity_log->add_text(TTR("{v} {tool_name} | {result_text} | {v3} ms{v4}\n").format(Dictionary({ { "v", ok ? String::utf8("✓") : String::utf8("!") }, { "tool_name", tool_name }, { "result_text", result_text }, { "v3", int64_t(call.get("elapsed_ms", 0)) }, { "v4", ago.is_empty() ? String() : String::utf8(" · ") + ago } })));
				workbench_ui.activity_log->pop();

				if (!rebuild_activity_rows) {
					continue;
				}
				Button *row = memnew(Button);
				row->set_name(vformat("WorkbenchActivityRow%d", i + 1));
				row->set_flat(true);
				row->set_focus_mode(Control::FOCUS_ALL);
				row->set_custom_minimum_size(Size2(0, 26));
				row->set_tooltip_text(TTR("Click for call details"));
				row->connect("pressed", callable_mp(this, &AgentDock::_show_workbench_row_details).bind(TTR("Tool call details"), JSON::stringify(call)));
				workbench_ui.activity_rows->add_child(row);

				HBoxContainer *line = _make_workbench_row_line(row);

				PanelContainer *dot = memnew(PanelContainer);
				dot->set_custom_minimum_size(Size2(6, 6));
				dot->set_h_size_flags(Control::SIZE_SHRINK_CENTER);
				dot->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				dot->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				dot->add_theme_style_override("panel", _agent_stylebox(ok ? kOkGreenTeal : kFailRed, ok ? kOkGreenTeal : kFailRed, 3, 0, 0));
				line->add_child(dot);

				Label *text = memnew(Label);
				text->set_text(TTR("{tool_name} | {result_text} | {v2} ms").format(Dictionary({ { "tool_name", tool_name }, { "result_text", result_text }, { "v2", int64_t(call.get("elapsed_ms", 0)) } })));
				text->set_clip_text(true);
				text->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				text->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				text->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				text->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 13));
				line->add_child(text);

				Label *time_label = memnew(Label);
				time_label->set_name(vformat("WorkbenchActivityTime%d", i + 1));
				time_label->set_text(ago.is_empty() ? TTR("Just now") : ago);
				time_label->set_custom_minimum_size(Size2(46, 0));
				time_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
				time_label->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				time_label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				time_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
				line->add_child(time_label);
				row->set_meta("then_ms", int64_t(call.get("at_ms", 0)));
				row->set_meta("time_label", row->get_path_to(time_label));
			}
		}
	}

	if (workbench_ui.next_log != nullptr) {
		workbench_ui.next_log->clear();
		if (workbench_ui.next_suggestion.strip_edges().is_empty()) {
			workbench_ui.next_log->add_text(TTR("No clear next step right now.\n"));
		} else {
			workbench_ui.next_log->add_text(workbench_ui.next_suggestion + "\n");
		}
	}
	if (workbench_ui.next_action != nullptr) {
		workbench_ui.next_action->set_visible(!workbench_ui.next_suggestion.strip_edges().is_empty());
	}
	if (workbench_ui.footer_hint != nullptr) {
		if (members.is_empty() && queue.is_empty()) {
			workbench_ui.footer_hint->set_text(TTR("Team state comes from the current chat; return to chat to add more goals."));
		} else {
			workbench_ui.footer_hint->set_text(TTR("Running {running} | paused {paused} | queued {v2} | auto-resume {v3}").format(Dictionary({ { "running", running }, { "paused", paused }, { "v2", queue.size() }, { "v3", bool(roster.get("auto_resume", true)) ? TTR("On") : TTR("Off") } })));
		}
	}
}

void AgentDock::_refresh_workbench_relative_times() {
	auto update_rows = [](VBoxContainer *p_rows, bool p_ticks) {
		if (p_rows == nullptr) {
			return;
		}
		for (int i = 0; i < p_rows->get_child_count(); i++) {
			Button *row = Object::cast_to<Button>(p_rows->get_child(i));
			if (row == nullptr || !row->has_meta("time_label")) {
				continue;
			}
			Label *label = Object::cast_to<Label>(row->get_node_or_null(row->get_meta("time_label")));
			if (label == nullptr) {
				continue;
			}
			const uint64_t then_ms = uint64_t(int64_t(row->get_meta("then_ms", 0)));
			const String text = p_ticks ? _ticks_ago_label(then_ms) : _elapsed_label(then_ms);
			label->set_text(text.is_empty() ? TTR("Just now") : text);
		}
	};
	update_rows(workbench_ui.queue_rows, false);
	update_rows(workbench_ui.activity_rows, true);
}

void AgentDock::_render_workbench_context(AgentHost *p_host) {
	if (p_host == nullptr) {
		return;
	}
	if (workbench_ui.context_text != nullptr) {
		const String summary = _recent_chat_summary(p_host);
		workbench_ui.context_text->set_text(TTR("Recent chat | ") + summary);
		workbench_ui.context_text->set_tooltip_text(TTR("Recent chat\n") + summary);
		// An empty session only needs one line; a real exchange gets the
		// three-line card so the agent's conclusion stays visible.
		workbench_ui.context_text->set_custom_minimum_size(Size2(0, summary.begins_with(TTR("Current chat")) ? 18 : 52));
	}
	if (chat_ui.team_badge != nullptr) {
		const Array members = p_host->llm_subagents(p_host->chat_active_id());
		const Dictionary roster = p_host->llm_team_roster(p_host->chat_active_id());
		const Array queue = roster.get("queue", Array());
		int running = 0;
		for (int i = 0; i < members.size(); i++) {
			if (members[i].get_type() == Variant::DICTIONARY &&
					String(Dictionary(members[i]).get("status", "")) == "running") {
				running++;
			}
		}
		if (members.is_empty() && queue.is_empty()) {
			chat_ui.team_badge->set_visible(false);
		} else {
			String badge = TTR("Team {v} | running {running}").format(Dictionary({ { "v", members.size() }, { "running", running } }));
			if (!queue.is_empty()) {
				badge += TTR(" | queued {v}").format(Dictionary({ { "v", queue.size() } }));
			}
			chat_ui.team_badge->set_text(badge);
			chat_ui.team_badge->set_tooltip_text(TTR("Team {v} people | running {running} | queued {v2} | auto-resume {v3}\nClick to open the team workbench").format(Dictionary({ { "v", members.size() }, { "running", running }, { "v2", queue.size() }, { "v3", bool(roster.get("auto_resume", true)) ? TTR("On") : TTR("Off") } })));
			chat_ui.team_badge->set_visible(true);
		}
	}
}

void AgentDock::_render_subagents(AgentHost *p_host) {
	if (agents_ui.list == nullptr || agents_ui.status == nullptr || agents_ui.view == nullptr) {
		return;
	}
	_render_agents_roster(p_host);
	_refresh_chat_jobs(p_host);
	const Array items = p_host->llm_subagents(p_host->chat_active_id());
	const Dictionary roster = p_host->llm_team_roster(p_host->chat_active_id());
	const Array team_history = roster.get("history", Array());
	const Array team_queue = roster.get("queue", Array());
	const bool auto_resume = bool(roster.get("auto_resume", true));
	if (agents_ui.auto_resume != nullptr) {
		agents_ui.auto_resume->set_pressed_no_signal(auto_resume);
	}
	const bool report_mode = agents_ui.report_pinned && (!items.is_empty() || !team_history.is_empty());
	if (agents_ui.roster != nullptr) {
		agents_ui.roster->set_visible(false);
	}
	if (agents_ui.roster_cards != nullptr) {
		agents_ui.roster_cards->set_visible(!report_mode && agents_ui.roster_expanded);
	}
	if (agents_ui.active != nullptr) {
		agents_ui.active->set_visible(!report_mode && bool(agents_ui.active->get_meta("has_rows", false)));
	}
	if (agents_ui.roster_toggle != nullptr) {
		agents_ui.roster_toggle->set_visible(!report_mode);
	}
	if (agents_ui.report != nullptr) {
		agents_ui.report->set_text(report_mode ? TTR("Back to members") : TTR("Summary report"));
	}
	const String signature = JSON::stringify(items) + "|q" + JSON::stringify(team_queue) + (auto_resume ? "|a1" : "|a0");
	if (items.is_empty()) {
		const Dictionary lead = roster.get("lead", Dictionary());
		const String lead_label = String(lead.get("label", TTR("Lead")));
		const Array history = team_history;
		const Array queue = team_queue;
		if (agents_ui.report_pinned && !history.is_empty()) {
			agents_ui.status->set_text(TTR("History | {v} team tasks (kept across restarts)").format(Dictionary({ { "v", history.size() } })));
			agents_ui.list->set_visible(false);
			agents_ui.list->set_custom_minimum_size(Size2(0, 0));
			if (agents_ui.report != nullptr) {
				agents_ui.report->set_disabled(false);
				agents_ui.report->set_visible(true);
				agents_ui.report->set_text(TTR("Back to members"));
			}
			if (agents_ui.cancel != nullptr) {
				agents_ui.cancel->set_disabled(true);
				agents_ui.cancel->set_visible(false);
			}
			_render_team_report(p_host);
			render_ui.last_subagents_signature = signature;
			return;
		}
		String status_text = queue.is_empty()
				? TTR("No running team members | waiting for {lead_label} to assign work").format(Dictionary({ { "lead_label", lead_label } }))
				: TTR("No running team members | {v} queued").format(Dictionary({ { "v", queue.size() } }));
		if (!history.is_empty()) {
			status_text += TTR(" | history {v} (kept across restarts)").format(Dictionary({ { "v", history.size() } }));
		}
		status_text += auto_resume ? TTR(" | auto-resume on") : TTR(" | auto-resume off");
		agents_ui.status->set_text(status_text);
		agents_ui.selected_subagent_id = String();
		agents_ui.report_pinned = false;
		agents_ui.list->set_visible(false);
		agents_ui.list->set_custom_minimum_size(Size2(0, 0));
		agents_ui.view->clear();
		agents_ui.view->add_text(TTR("After {lead_label} calls agent.team to form a team, members appear here.\nMembers have separate contexts and are read-only by default; the lead can grant controlled writes per task, and every write pauses for approval.\n").format(Dictionary({ { "lead_label", lead_label } })));
		if (!queue.is_empty()) {
			agents_ui.view->add_text(TTR("\nTask Queue (kept across restarts)\n"));
			for (int i = 0; i < queue.size() && i < 8; i++) {
				if (queue[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary task = queue[i];
				String task_text = String(task.get("task", "")).strip_edges();
				if (task_text.length() > 220) {
					task_text = task_text.substr(0, 220) + TTR("...");
				}
				agents_ui.view->add_text(TTR("- {v} | queued {v1}\n  Task: {task_text}\n").format(Dictionary({ { "v", String(task.get("role_label", _role_label(String(task.get("role", ""))))) }, { "v1", int(task.get("resume_count", 0)) > 0 ? TTR(" (resumed after restart)") : String() }, { "task_text", task_text } })));
			}
		}
		if (!history.is_empty()) {
			agents_ui.view->add_text(TTR("\nRecent Team History (kept across restarts)\n"));
			for (int i = 0; i < history.size() && i < 8; i++) {
				if (history[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary task = history[i];
				String task_text = String(task.get("task", "")).strip_edges();
				if (task_text.length() > 220) {
					task_text = task_text.substr(0, 220) + TTR("...");
				}
				String result = String(task.get("text", "")).strip_edges();
				if (result.length() > 360) {
					result = result.substr(0, 360) + TTR("...");
				}
				agents_ui.view->add_text(TTR("- {v} | {v1}\n  Task: {task_text}\n{v3}\n").format(Dictionary({ { "v", String(task.get("role_label", _role_label(String(task.get("role", ""))))) }, { "v1", _status_label(String(task.get("status", ""))) }, { "task_text", task_text }, { "v3", result.is_empty() ? String() : TTR("  Result: ") + result } })));
			}
		}
		agents_ui.view->scroll_to_line(0);
		if (agents_ui.report != nullptr) {
			agents_ui.report->set_disabled(history.is_empty() && queue.is_empty());
			agents_ui.report->set_visible(!history.is_empty() || !queue.is_empty());
		}
		if (agents_ui.cancel != nullptr) {
			agents_ui.cancel->set_disabled(true);
			agents_ui.cancel->set_visible(false);
		}
		render_ui.last_subagents_signature = signature;
		return;
	}
	if (signature == render_ui.last_subagents_signature) {
		return;
	}
	render_ui.last_subagents_signature = signature;
	agents_ui.subagent_items = items.duplicate(true);
	agents_ui.list->clear();
	int running = 0;
	int pending_writes = 0;
	int selected = -1;
	for (int i = 0; i < agents_ui.subagent_items.size(); i++) {
		if (agents_ui.subagent_items[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = agents_ui.subagent_items[i];
		const String child_id = String(item.get("child_id", ""));
		const String status = String(item.get("status", "?"));
		if (status == "running") {
			running++;
		}
		if (!Dictionary(item.get("pending_write", Dictionary())).is_empty()) {
			pending_writes++;
		}
		const int steps = int(item.get("steps", 0));
		const int max_steps = int(item.get("max_steps", 0));
		const int tool_calls = int(item.get("tool_call_count", 0));
		const int depth = MAX(1, int(item.get("depth", 1)));
		String indent;
		for (int d = 1; d < depth; d++) {
			indent += String::utf8("   ");
		}
		const bool write_enabled = bool(item.get("write_enabled", false));
		const bool pending_write = !Dictionary(item.get("pending_write", Dictionary())).is_empty();
		const String line = indent + TTR("Member {v} | {v1} | {v2}{v3} | {steps}/{max_steps} steps | {tool_calls} tool calls").format(Dictionary({ { "v", i + 1 }, { "v1", _status_label(status) }, { "v2", _subagent_roles_text(item.get("roles", Array())) }, { "v3", pending_write ? TTR(" | waiting for approval") : (write_enabled ? TTR(" | controlled write") : TTR(" | read-only")) }, { "steps", steps }, { "max_steps", max_steps }, { "tool_calls", tool_calls } }));
		agents_ui.list->add_item(line);
		const int index = agents_ui.list->get_item_count() - 1;
		agents_ui.list->set_item_metadata(index, child_id);
		if (child_id == agents_ui.selected_subagent_id) {
			selected = index;
		}
	}
	agents_ui.list->set_visible(!report_mode);
	const int list_rows = MAX(1, agents_ui.list->get_item_count());
	const int list_height = MIN(kListRowMinHeight * 2, MAX(kListRowMinHeight, list_rows * kControlMd + kSpaceSm));
	agents_ui.list->set_custom_minimum_size(report_mode ? Size2(0, 0) : Size2(0, list_height));
	if (agents_ui.report != nullptr) {
		agents_ui.report->set_disabled(false);
		agents_ui.report->set_visible(true);
	}
	if (agents_ui.cancel != nullptr) {
		agents_ui.cancel->set_visible(running > 0);
		agents_ui.cancel->set_disabled(running <= 0);
	}
	const String history_word = (running == 0 && team_queue.is_empty()) ? TTR("History") : TTR("Tasks");
	String status_text = TTR("Dispatched {v} | running {running} | queued {v2} | {history_word} {v4} | auto-resume {v5}").format(Dictionary({ { "v", agents_ui.subagent_items.size() }, { "running", running }, { "v2", team_queue.size() }, { "history_word", history_word }, { "v4", team_history.size() }, { "v5", auto_resume ? TTR("On") : TTR("Off") } }));
	if (pending_writes > 0) {
		status_text += TTR(" | {pending_writes} writes waiting for approval").format(Dictionary({ { "pending_writes", pending_writes } }));
	}
	agents_ui.status->set_text(status_text);
	if (agents_ui.report_pinned) {
		_render_team_report(p_host);
		return;
	}
	if (selected < 0 && agents_ui.list->get_item_count() > 0) {
		selected = 0;
	}
	if (selected >= 0) {
		agents_ui.list->select(selected);
		_on_subagent_selected(selected);
	}
}

void AgentDock::_on_subagent_selected(int p_index) {
	if (agents_ui.list == nullptr || agents_ui.view == nullptr ||
			p_index < 0 || p_index >= agents_ui.subagent_items.size()) {
		return;
	}
	if (agents_ui.subagent_items[p_index].get_type() != Variant::DICTIONARY) {
		return;
	}
	const Dictionary item = agents_ui.subagent_items[p_index];
	agents_ui.report_pinned = false;
	agents_ui.selected_subagent_id = String(item.get("child_id", ""));
	_set_agents_log_expanded(true);
	const String status = String(item.get("status", "?"));
	const String roles = _subagent_roles_text(item.get("roles", Array()));
	const int steps = int(item.get("steps", 0));
	const int max_steps = int(item.get("max_steps", 0));
	const int tool_calls = int(item.get("tool_call_count", 0));
	const int elapsed_ms = int(item.get("elapsed_ms", 0));
	String task = String(item.get("task", ""));
	if (task.length() > 600) {
		task = task.substr(0, 600) + TTR("...");
	}
	String result = String(item.get("text", ""));
	if (result.length() > 1200) {
		result = result.substr(0, 1200) + TTR("...");
	}
	const String error = String(item.get("error", ""));
	String member_id = agents_ui.selected_subagent_id;
	if (member_id.length() > 8) {
		member_id = member_id.substr(0, 8);
	}
	agents_ui.view->clear();
	agents_ui.view->add_text(TTR("Team member {member_id}\nStatus {status} | role {roles} | {write_mode}\nSteps {steps}/{max_steps} | tool calls {tool_calls} | {seconds} s\n\nTask\n{task}\n\nResult\n{result}\n").format(Dictionary({ { "member_id", member_id }, { "status", _status_label(status) }, { "roles", roles }, { "write_mode", bool(item.get("write_enabled", false)) ? TTR("Controlled Write") : TTR("Read-only") }, { "steps", steps }, { "max_steps", max_steps }, { "tool_calls", tool_calls }, { "seconds", String::num(double(elapsed_ms) / 1000.0, 1) }, { "task", task }, { "result", result.is_empty() ? TTR("(no result yet)") : result } })));
	const Dictionary pending_write = item.get("pending_write", Dictionary());
	if (!pending_write.is_empty()) {
		agents_ui.view->add_text(TTR("\nWaiting for approval\nTool {v} | call {v1}\n{v2}\nThe lead must run agent.team action=approve before it executes.\n").format(Dictionary({ { "v", String(pending_write.get("tool", "")) }, { "v1", String(pending_write.get("call_id", "")) }, { "v2", JSON::stringify(pending_write.get("args", Dictionary()), "  ") } })));
	}
	if (!error.is_empty()) {
		agents_ui.view->add_text(TTR("\nError\n") + _error_message_label(error) + "\n");
	}
	agents_ui.view->scroll_to_line(0);
	if (agents_ui.cancel != nullptr) {
		agents_ui.cancel->set_disabled(status != "running");
	}
}

void AgentDock::_cancel_selected_subagent() {
	if (agents_ui.selected_subagent_id.is_empty()) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary result = host->llm_subagent_cancel(
			host->chat_active_id(), agents_ui.selected_subagent_id, TTR("Cancelled in the agent workbench"));
	if (!bool(result.get("ok", false))) {
		if (agents_ui.status != nullptr) {
			agents_ui.status->set_text(TTR("Cancel failed: {v}").format(Dictionary({ { "v", _error_message_label(String(result.get("message", "unknown"))) } })));
		}
		return;
	}
	render_ui.last_subagents_signature = String();
	_render_subagents(host);
}

void AgentDock::_on_approval_selected(int p_index) {
	if (approval_ui.tray_list == nullptr || p_index < 0 || p_index >= approval_ui.tray_list->get_item_count()) {
		_set_approval_tray_buttons_enabled(false);
		return;
	}
	if (approval_ui.tray_list->is_selected(p_index)) {
		_set_approval_tray_buttons_enabled(true);
	}
}

void AgentDock::_render_approvals(AgentHost *p_host) {
	if (approval_ui.tray_list == nullptr || approval_ui.tray_status == nullptr) {
		return;
	}
	const Array pending = p_host->llm_pending_approvals();
	const String signature = JSON::stringify(pending);
	if (signature == render_ui.last_approvals_signature) {
		return;
	}
	render_ui.last_approvals_signature = signature;
	const String previous = _selected_approval_chat();
	approval_ui.tray_list->clear();
	int restored = -1;
	for (int i = 0; i < pending.size(); i++) {
		if (pending[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = pending[i];
		const String chat_id = String(item.get("chat_id", ""));
		if (chat_id.is_empty()) {
			continue;
		}
		const String chat_title = String(item.get("title", "New Chat")).strip_edges();
		const String tool = String(item.get("tool", "?"));
		const String args = _shorten(JSON::stringify(item.get("args", Dictionary())), 96);
		const int timeout_ms = int(item.get("expires_in_ms", 0));
		const String expiry = timeout_ms > 0
				? TTR("valid for {v} seconds").format(Dictionary({ { "v", MAX(1, (timeout_ms + 999) / 1000) } }))
				: String();
		const int index = approval_ui.tray_list->add_item(
				vformat(String::utf8("%s · %s · %s"), _shorten(chat_title, 34), tool, args));
		approval_ui.tray_list->set_item_metadata(index, chat_id);
		approval_ui.tray_list->set_item_tooltip(index,
				TTR("{chat_title}\nTool: {tool}\nArguments: {args}\nCall: {v3}\nValid: {v4}; denied automatically on timeout").format(Dictionary({ { "chat_title", chat_title }, { "tool", tool }, { "args", args }, { "v3", String(item.get("call_id", "")) }, { "v4", expiry.is_empty() ? TTR("Not set") : expiry } })));
		if (chat_id == previous) {
			restored = index;
		}
	}
	if (restored >= 0) {
		approval_ui.tray_list->select(restored);
		_set_approval_tray_buttons_enabled(true);
	} else {
		_set_approval_tray_buttons_enabled(false);
	}
	const int count = approval_ui.tray_list->get_item_count();
	approval_ui.tray_status->set_text(count > 0
					? vformat(agent_prompt("%d 个会话等待批准；允许/拒绝不会切换当前会话；超时自动拒绝。", "%d chats are waiting for approval; allow/deny does not switch chats; denied automatically on timeout."), count)
					: TTR("No calls waiting for approval."));
}

void AgentDock::_approve_selected_approval() {
	AgentHost *host = AgentHost::get_singleton();
	const String chat_id = _selected_approval_chat();
	if (host == nullptr || chat_id.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_approve_chat(chat_id, true);
	if (!bool(out.get("ok", false))) {
		approval_ui.tray_status->set_text(TTR("Approval failed: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
		return;
	}
	render_ui.last_approvals_signature = String();
	_render_approvals(host);
}

void AgentDock::_reject_selected_approval() {
	AgentHost *host = AgentHost::get_singleton();
	const String chat_id = _selected_approval_chat();
	if (host == nullptr || chat_id.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_approve_chat(chat_id, false, TTR("User rejected this tool call in the approval inbox"));
	if (!bool(out.get("ok", false))) {
		approval_ui.tray_status->set_text(TTR("Rejection failed: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
		return;
	}
	render_ui.last_approvals_signature = String();
	_render_approvals(host);
}

void AgentDock::_open_selected_approval() {
	AgentHost *host = AgentHost::get_singleton();
	const String chat_id = _selected_approval_chat();
	if (host == nullptr || chat_id.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_select_chat(chat_id);
	if (!bool(out.get("ok", false))) {
		approval_ui.tray_status->set_text(TTR("Failed to switch chat: {v}").format(Dictionary({ { "v", _error_message_label(String(out.get("message", ""))) } })));
		return;
	}
	render_ui.last_chat_list_signature = String();
	_render_chat(host);
}

void AgentDock::_toggle_context() {
	if (game_ui.context_panel == nullptr) {
		return;
	}
	const bool opening = !game_ui.context_panel->is_visible();
	game_ui.context_panel->set_visible(opening);
	if (opening) {
		AgentHost *host = AgentHost::get_singleton();
		if (host != nullptr) {
			_render_context(host);
		}
	}
}

void AgentDock::_render_context(AgentHost *p_host) {
	if (game_ui.context_status == nullptr || game_ui.context_view == nullptr) {
		return;
	}
	const Dictionary context = p_host->llm_context();
	game_ui.context_view->clear();
	if (!bool(context.get("ok", false))) {
		game_ui.context_status->set_text(TTR("Context unavailable: {v}").format(Dictionary({ { "v", _error_message_label(String(context.get("message", ""))) } })));
		return;
	}
	const int budget = int(context.get("budget_tokens", 0));
	const int used = int(context.get("used_tokens", 0));
	const int history_messages = int(context.get("history_messages", 0));
	const int used_messages = int(context.get("used_messages", 0));
	const int dropped = int(context.get("dropped_messages", 0));
	if (used <= 0) {
		game_ui.context_status->set_text(TTR("Budget {budget} tokens | {history_messages} history entries | waiting for the first request").format(Dictionary({ { "budget", budget }, { "history_messages", history_messages } })));
	} else {
		game_ui.context_status->set_text(TTR("Budget {budget} tokens | used about {used} | messages {used_messages}/{history_messages} | dropped {dropped}").format(Dictionary({ { "budget", budget }, { "used", used }, { "used_messages", used_messages }, { "history_messages", history_messages }, { "dropped", dropped } })));
	}
	game_ui.context_view->add_text(TTR("System prompt and project snapshot: about {v} tokens\n").format(Dictionary({ { "v", int(context.get("system_tokens", 0)) } })));
	const Dictionary ambient = context.get("ambient", Dictionary());
	if (!ambient.is_empty()) {
		const Array selected_nodes = ambient.get("selected_nodes", Array());
		const String open_script = String(ambient.get("open_script", ""));
		const Array recent_scenes = ambient.get("recent_scenes", Array());
		if (!selected_nodes.is_empty() || !open_script.is_empty() || !recent_scenes.is_empty()) {
			game_ui.context_view->push_color(kInfoBluePale);
			game_ui.context_view->add_text(TTR("Editor Context\n"));
			game_ui.context_view->pop();
			for (int i = 0; i < selected_nodes.size(); i++) {
				if (selected_nodes[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary item = selected_nodes[i];
				game_ui.context_view->add_text(TTR("  | selected {v} ({v1})\n").format(Dictionary({ { "v", String(item.get("path", "?")) }, { "v1", String(item.get("type", "?")) } })));
			}
			if (int(ambient.get("selected_count", 0)) > selected_nodes.size()) {
				game_ui.context_view->add_text(TTR("  | {v} more selected nodes not expanded\n").format(Dictionary({ { "v", int(ambient.get("selected_count", 0)) - selected_nodes.size() } })));
			}
			if (!open_script.is_empty()) {
				game_ui.context_view->add_text(TTR("  | current script {open_script}\n").format(Dictionary({ { "open_script", open_script } })));
			}
			if (!recent_scenes.is_empty()) {
				game_ui.context_view->add_text(TTR("  | recent scene {v}\n").format(Dictionary({ { "v", String(recent_scenes[0]) } })));
			}
		}
		game_ui.context_view->push_color(kInfoBluePale);
		game_ui.context_view->add_text(TTR("Project Snapshot\n"));
		game_ui.context_view->pop();
		game_ui.context_view->add_text(_shorten(JSON::stringify(ambient), 1600) + "\n");
	}
	const Array reasons = context.get("reasons", Array());
	if (!reasons.is_empty()) {
		game_ui.context_view->push_color(Color(1.0f, 0.82f, 0.45f));
		game_ui.context_view->add_text(TTR("Truncation Reasons\n"));
		game_ui.context_view->pop();
		for (int i = 0; i < reasons.size(); i++) {
			if (reasons[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary reason = reasons[i];
			const String reason_kind = String(reason.get("kind", "?"));
			game_ui.context_view->add_text(vformat(String::utf8("  · %s：%s\n"),
					_context_reason_label(reason_kind), _context_reason_detail(reason_kind, String(reason.get("detail", "")))));
		}
	}
	if (bool(context.get("system_truncated", false)) || bool(context.get("truncated", false))) {
		game_ui.context_view->push_color(Color(1.0f, 0.6f, 0.5f));
		game_ui.context_view->add_text(TTR("Some content was truncated this round; the model saw a shortened version.\n"));
		game_ui.context_view->pop();
	}
}

} // namespace agent

#endif // TOOLS_ENABLED
