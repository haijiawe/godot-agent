/**************************************************************************/
/*  agent_dock_team.cpp                                                   */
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
#include "ui/shared/ui_keyed_list.h"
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

String AgentDock::_subagent_roles_text(const Array &p_roles) const {
	String text;
	for (int i = 0; i < p_roles.size(); i++) {
		if (i > 0) {
			text += " + ";
		}
		text += _role_label(String(p_roles[i]));
	}
	return text.is_empty() ? TTR("Any") : text;
}

void AgentDock::_render_agents_roster(AgentHost *p_host) {
	if (agents_ui.roster == nullptr || p_host == nullptr) {
		return;
	}
	const Dictionary roster = p_host->llm_team_roster(p_host->chat_active_id());
	if (!bool(roster.get("ok", false))) {
		render_ui.last_roster_signature = String();
		if (team_ui.approval_bar != nullptr) {
			team_ui.approval_bar->set_visible(false);
		}
		if (agents_ui.roster_cards != nullptr) {
			while (agents_ui.roster_cards->get_child_count() > 0) {
				Node *child = agents_ui.roster_cards->get_child(0);
				agents_ui.roster_cards->remove_child(child);
				child->queue_free();
			}
		}
		agents_ui.roster->set_text(TTR("Team policy is unavailable; create .agent/team_policy.json at the project root and retry."));
		agents_ui.roster->set_visible(true);
		if (agents_ui.status != nullptr) {
			agents_ui.status->set_text(TTR("Team policy is unavailable."));
		}
		return;
	}

	const Dictionary lead = roster.get("lead", Dictionary());
	const Array members = roster.get("members", Array());
	const Array children = roster.get("children", Array());
	const Dictionary summary = roster.get("summary", Dictionary());
	const Array team_queue = roster.get("queue", Array());
	const bool auto_resume = bool(roster.get("auto_resume", true));
	if (agents_ui.auto_resume != nullptr) {
		agents_ui.auto_resume->set_pressed_no_signal(auto_resume);
	}
	const String lead_role = String(lead.get("name", roster.get("lead_role", "")));
	const String lead_label = String(lead.get("label", _role_label(lead_role)));
	const String lead_description = String(lead.get("description", ""));
	const String team_name = String(roster.get("team_name", team_name_for_preset(String(roster.get("preset", "")))));

	String pending_role;
	String pending_tool;
	String pending_call;
	int pending_count = 0;
	for (int i = 0; i < children.size(); i++) {
		if (children[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary child = children[i];
		const Dictionary pending_write = child.get("pending_write", Dictionary());
		if (pending_write.is_empty()) {
			continue;
		}
		pending_count++;
		if (pending_role.is_empty()) {
			const Array child_roles = child.get("roles", Array());
			pending_role = child_roles.is_empty() ? TTR("Member") : _role_label(String(child_roles[0]));
			pending_tool = String(pending_write.get("tool", ""));
			pending_call = String(pending_write.get("call_id", ""));
		}
	}
	if (team_ui.approval_bar != nullptr) {
		team_ui.approval_bar->set_visible(pending_count > 0);
		if (pending_count > 0 && team_ui.approval_status != nullptr) {
			String text = TTR("Write pending: {pending_role} | {pending_tool} (call {pending_call})").format(Dictionary({ { "pending_role", pending_role }, { "pending_tool", pending_tool }, { "pending_call", pending_call } }));
			if (pending_count > 1) {
				text += TTR(" | {v} more").format(Dictionary({ { "v", pending_count - 1 } }));
			}
			team_ui.approval_status->set_text(text);
			team_ui.approval_status->set_tooltip_text(TTR("After you approve or reject, the member continues; the write lands on the next frame."));
		}
	}

	// Persisted history describes the last known state after a restart; live
	// children below override it for roles that are currently working. Queued
	// work sits between the two: it is not a live child, but it is newer than
	// the last completed result.
	Dictionary role_states;
	for (int i = 0; i < team_queue.size(); i++) {
		if (team_queue[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary task = team_queue[i];
		const String role = String(task.get("role", ""));
		if (role.is_empty()) {
			continue;
		}
		if (role_states.has(role)) {
			Dictionary existing = role_states[role];
			existing["count"] = int(existing.get("count", 0)) + 1;
			role_states[role] = existing;
			continue;
		}
		Dictionary state;
		state["status"] = "queued";
		state["steps"] = 0;
		state["max_steps"] = int(task.get("max_steps", 0));
		state["tool_call_count"] = 0;
		state["elapsed_ms"] = 0;
		state["task"] = String(task.get("display_task", task.get("task", "")));
		state["write_enabled"] = bool(task.get("write", false));
		state["history"] = false;
		state["queued"] = true;
		state["count"] = 1;
		role_states[role] = state;
	}
	const Array team_history = roster.get("history", Array());
	for (int i = 0; i < team_history.size(); i++) {
		if (team_history[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary task = team_history[i];
		const String role = String(task.get("role", ""));
		if (role.is_empty() || role_states.has(role)) {
			continue;
		}
		Dictionary state;
		state["status"] = String(task.get("status", ""));
		state["steps"] = int(task.get("steps", 0));
		state["max_steps"] = int(task.get("max_steps", 0));
		state["tool_call_count"] = int(task.get("tool_calls", 0));
		state["elapsed_ms"] = int(task.get("elapsed_ms", 0));
		state["task"] = String(task.get("display_task", task.get("task", "")));
		state["write_enabled"] = bool(task.get("write", false));
		state["history"] = true;
		state["count"] = 1;
		role_states[role] = state;
	}

	// Live state is projected per role. A role can have more than one child;
	// running wins, otherwise the most recent child describes the card.
	for (int i = 0; i < children.size(); i++) {
		if (children[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary child = children[i];
		const Array roles = child.get("roles", Array());
		if (roles.is_empty()) {
			continue;
		}
		const String role = String(roles[0]);
		Dictionary state;
		const Variant existing = role_states.get(role, Variant());
		if (existing.get_type() == Variant::DICTIONARY) {
			state = existing;
		}
		const String status = String(child.get("status", ""));
		const bool running = status == "running";
		const String previous_status = String(state.get("status", ""));
		state["count"] = int(state.get("count", 0)) + 1;
		if (running) {
			state["running_count"] = int(state.get("running_count", 0)) + 1;
		}
		if (previous_status.is_empty() || running || previous_status != "running") {
			state["status"] = status;
			state["steps"] = int(child.get("steps", 0));
			state["max_steps"] = int(child.get("max_steps", 0));
			state["tool_call_count"] = int(child.get("tool_call_count", 0));
			state["elapsed_ms"] = int(child.get("elapsed_ms", 0));
			state["task"] = String(child.get("display_task", child.get("task", "")));
			state["write_enabled"] = bool(child.get("write_enabled", false));
			state["pending_write"] = child.get("pending_write", Dictionary()).duplicate(true);
		}
		role_states[role] = state;
	}

	// Rebuild only when the roster structure changes; status text is updated in
	// place so the 4x2 cards do not flicker on every polling tick.
	String structure = team_name + "|" + lead_role + "|" + lead_label;
	for (int i = 0; i < members.size(); i++) {
		if (members[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary member = members[i];
		structure += "|" + String(member.get("name", "")) + ":" + String(member.get("label", ""));
	}
	if (structure != render_ui.last_roster_signature || agents_ui.roster_cards == nullptr ||
			agents_ui.roster_cards->get_child_count() == 0) {
		render_ui.last_roster_signature = structure;
		struct RosterCardSpec {
			String role;
			String label;
			String description;
			bool lead = false;
		};
		Vector<RosterCardSpec> specs;
		RosterCardSpec lead_spec;
		lead_spec.role = lead_role;
		lead_spec.label = lead_label;
		lead_spec.description = lead_description;
		lead_spec.lead = true;
		specs.push_back(lead_spec);
		for (int i = 0; i < members.size(); i++) {
			if (members[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary member = members[i];
			RosterCardSpec spec;
			spec.role = String(member.get("name", ""));
			spec.label = String(member.get("label", ""));
			spec.description = String(member.get("description", ""));
			specs.push_back(spec);
		}
		// Keyed by role: adding/removing a member only touches the affected card.
		reconcile_keyed_rows<RosterCardSpec>(agents_ui.roster_cards, specs, [](const RosterCardSpec &p_spec) { return "role:" + p_spec.role; }, [this](const RosterCardSpec &p_spec) -> Node * {
					PanelContainer *card = memnew(PanelContainer);
					card->set_name("RosterCard_" + p_spec.role);
					card->set_custom_minimum_size(Size2(170, 64));
					card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
					card->set_meta("role", p_spec.role);
					card->set_meta("lead", p_spec.lead);
					card->set_meta("description", p_spec.description);
					VBoxContainer *box = memnew(VBoxContainer);
					box->set_name(kCardBody);
					box->set_theme_type_variation(ui_theme_variants::gap_variation(2));
					card->add_child(box);
					Label *title = memnew(Label);
					title->set_name(kRoleName);
					title->set_text(p_spec.label);
					title->set_clip_text(true);
					title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
					title->set_theme_type_variation(ui_theme_variants::font_size_variation(15));
					box->add_child(title);
					Label *subtitle = memnew(Label);
					subtitle->set_name(kRoleStatus);
					subtitle->set_clip_text(true);
					subtitle->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
					subtitle->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
					box->add_child(subtitle);
					Label *note = memnew(Label);
					note->set_name(kRoleTask);
					note->set_clip_text(true);
					note->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
					note->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
					box->add_child(note);
					return card; }, [](Node *p_node, const RosterCardSpec &p_spec) {
					PanelContainer *card = Object::cast_to<PanelContainer>(p_node);
					if (card == nullptr) {
						return;
					}
					card->set_meta("lead", p_spec.lead);
					card->set_meta("description", p_spec.description);
					Label *title = Object::cast_to<Label>(card->get_node_or_null(NodePath("CardBody/RoleName")));
					if (title != nullptr) {
						title->set_text(p_spec.label);
					} });
	}

	if (agents_ui.roster_cards != nullptr) {
		for (int i = 0; i < agents_ui.roster_cards->get_child_count(); i++) {
			PanelContainer *card = Object::cast_to<PanelContainer>(agents_ui.roster_cards->get_child(i));
			if (card == nullptr) {
				continue;
			}
			const bool is_lead = bool(card->get_meta("lead", false));
			const String role = String(card->get_meta("role", ""));
			Label *title_label = Object::cast_to<Label>(card->get_node_or_null(NodePath(String("CardBody/RoleName"))));
			Label *subtitle_label = Object::cast_to<Label>(card->get_node_or_null(NodePath(String("CardBody/RoleStatus"))));
			Label *note_label = Object::cast_to<Label>(card->get_node_or_null(NodePath(String("CardBody/RoleTask"))));
			if (title_label == nullptr || subtitle_label == nullptr) {
				continue;
			}

			String status_text = TTR("Standby");
			Color status_color = kAgentMuted;
			String detail = String(card->get_meta("description", ""));
			String card_note = detail;
			bool active_state = false;
			if (is_lead) {
				status_text = TTR("Lead");
				status_color = kAgentAccent;
				card_note = TTR("Orchestration | Write approval | Result summary");
			} else {
				const Variant state_value = role_states.get(role, Variant());
				if (state_value.get_type() == Variant::DICTIONARY) {
					active_state = true;
					const Dictionary state = state_value;
					const String status = String(state.get("status", ""));
					const int steps = int(state.get("steps", 0));
					const int max_steps = int(state.get("max_steps", 0));
					const int tool_calls = int(state.get("tool_call_count", 0));
					const int elapsed_ms = int(state.get("elapsed_ms", 0));
					const int count = int(state.get("count", 0));
					const Dictionary pending_write = state.get("pending_write", Dictionary());
					if (!pending_write.is_empty()) {
						status_text = TTR("Awaiting approval | {v}").format(Dictionary({ { "v", String(pending_write.get("tool", "")) } }));
						status_color = kWarnAmber;
					} else if (status == "queued") {
						status_text = TTR("Queued");
						status_color = kInfoBlue;
					} else if (status == "running") {
						status_text = TTR("Running | {steps}/{max_steps}").format(Dictionary({ { "steps", steps }, { "max_steps", max_steps } }));
						status_color = kAgentAccent;
					} else if (status == "done") {
						status_text = elapsed_ms >= 100 ? TTR("Done | {seconds} s").format(Dictionary({ { "seconds", String::num(double(elapsed_ms) / 1000.0, 1) } })) : TTR("Done");
						status_color = kOkGreen;
					} else if (status == "failed" || status == "timeout") {
						status_text = _status_label(status);
						status_color = kFailRed;
					} else if (status == "cancelled") {
						status_text = TTR("Cancelled");
						status_color = kAgentMuted;
					} else if (status == "interrupted") {
						status_text = TTR("Interrupted");
						status_color = kWarnAmber;
					}
					detail += TTR("\nStatus: {status} | {steps}/{max_steps} steps | {tool_calls} tool calls | {seconds} s | {dispatches} dispatches").format(Dictionary({ { "status", _status_label(status) }, { "steps", steps }, { "max_steps", max_steps }, { "tool_calls", tool_calls }, { "seconds", String::num(double(elapsed_ms) / 1000.0, 1) }, { "dispatches", count } }));
					if (!pending_write.is_empty()) {
						detail += TTR("\nAwaiting approval: {v} (call {v1})").format(Dictionary({ { "v", String(pending_write.get("tool", "")) }, { "v1", String(pending_write.get("call_id", "")) } }));
					}
					if (bool(state.get("write_enabled", false))) {
						detail += TTR("\nPermission: controlled write (each write is approved by the lead)");
					} else {
						detail += TTR("\nPermission: read-only");
					}
					const String task = String(state.get("task", "")).strip_edges();
					if (!task.is_empty()) {
						detail += TTR("\nTask: ") + (task.length() > 120 ? task.substr(0, 120) + TTR("...") : task);
						card_note = task.replace("\n", " ");
					}
				} else {
					detail += TTR("\nStatus: standby, not dispatched");
					card_note = TTR("Standby | ") + detail;
				}
			}

			title_label->add_theme_color_override("font_color", is_lead ? kAgentAccent : kAgentText);
			subtitle_label->set_text(status_text);
			subtitle_label->add_theme_color_override("font_color", status_color);
			if (note_label != nullptr) {
				if (card_note.length() > 44) {
					card_note = card_note.substr(0, 44) + TTR("...");
				}
				note_label->set_text(card_note);
				// Idle roles keep a two-line card; only the lead and roles with
				// live state spend a third line on the task summary.
				note_label->set_visible(!card_note.is_empty() && (is_lead || active_state));
			}
			card->set_tooltip_text(detail);
			card->add_theme_style_override("panel",
					_agent_stylebox(is_lead ? _agent_tinted_surface(kAgentAccent, 0.10f) : kAgentPanel,
							is_lead ? kAgentAccent : status_color, 8, 9, 1));
		}
	}

	if (agents_ui.active != nullptr) {
		while (agents_ui.active->get_child_count() > 0) {
			Node *child = agents_ui.active->get_child(0);
			agents_ui.active->remove_child(child);
			child->queue_free();
		}
		int running_count = 0;
		int done_count = 0;
		int failed_count = 0;
		for (int i = 0; i < members.size(); i++) {
			if (members[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary member = members[i];
			const String role = String(member.get("name", ""));
			const Variant state_value = role_states.get(role, Variant());
			if (state_value.get_type() != Variant::DICTIONARY) {
				continue;
			}
			const String status = String(Dictionary(state_value).get("status", ""));
			if (status == "running") {
				running_count++;
			} else if (status == "done") {
				done_count++;
			} else if (status == "failed" || status == "timeout") {
				failed_count++;
			}
		}

		Label *active_header = memnew(Label);
		active_header->set_name(kAgentsActiveTitle);
		active_header->set_text(TTR("Team activity | running {running_count} | done {done_count}{v2}").format(Dictionary({ { "running_count", running_count }, { "done_count", done_count }, { "v2", failed_count > 0 ? TTR(" | failed {count}").format(Dictionary({ { "count", failed_count } })) : String() } })));
		active_header->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
		agents_ui.active->add_child(active_header);

		auto add_activity_row = [&](const Dictionary &p_member, const Dictionary &p_state) {
			const String role = String(p_member.get("name", ""));
			const String label = String(p_member.get("label", _role_label(role)));
			const String status = String(p_state.get("status", ""));
			const int steps = int(p_state.get("steps", 0));
			const int max_steps = int(p_state.get("max_steps", 0));
			const int tool_calls = int(p_state.get("tool_call_count", 0));
			const int elapsed_ms = int(p_state.get("elapsed_ms", 0));
			const Dictionary pending_write = p_state.get("pending_write", Dictionary());
			const bool pending = !pending_write.is_empty();
			String status_text;
			Color status_color = kAgentMuted;
			if (pending) {
				status_text = "Pending approval";
				status_color = kAgentAmber;
			} else if (status == "queued") {
				status_text = TTR("Queued");
				status_color = kInfoBlue;
			} else if (status == "running") {
				status_text = TTR("Running {steps}/{max_steps}").format(Dictionary({ { "steps", steps }, { "max_steps", max_steps } }));
				status_color = kAgentAccent;
			} else if (status == "done") {
				status_text = elapsed_ms >= 100
						? TTR("Done {seconds}s").format(Dictionary({ { "seconds", String::num(double(elapsed_ms) / 1000.0, 1) } }))
						: TTR("Done");
				status_color = kOkGreen;
			} else if (status == "failed" || status == "timeout") {
				status_text = _status_label(status);
				status_color = kAgentRed;
			} else if (status == "cancelled") {
				status_text = TTR("Cancelled");
			} else if (status == "interrupted") {
				status_text = TTR("Interrupted");
				status_color = kAgentAmber;
			} else {
				status_text = status.is_empty() ? TTR("Standby") : _status_label(status);
			}

			String task = String(p_state.get("task", "")).strip_edges().replace("\n", " ");
			const String member_text = String(p_state.get("text", "")).strip_edges();
			if (status == "done" && !member_text.is_empty()) {
				task = _first_content_line(member_text);
			} else {
				task = _team_task_tail(String(p_state.get("task", ""))).replace("\n", " ");
			}
			if (task.length() > 46) {
				task = task.substr(0, 46) + TTR("...");
			}
			if (task.is_empty()) {
				task = String(p_state.get("text", "")).strip_edges().replace("\n", " ");
				if (task.length() > 46) {
					task = task.substr(0, 46) + TTR("...");
				}
			}

			HBoxContainer *row = memnew(HBoxContainer);
			row->set_name("AgentsActiveRow_" + role);
			row->set_theme_type_variation(ui_theme_variants::gap_variation(4));
			row->set_custom_minimum_size(Size2(0, 20));
			agents_ui.active->add_child(row);

			Label *dot = memnew(Label);
			dot->set_text(String::utf8("●"));
			dot->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
			dot->add_theme_color_override("font_color", status_color);
			row->add_child(dot);

			Label *name = memnew(Label);
			name->set_text(label);
			name->set_custom_minimum_size(Size2(64, 0));
			name->set_clip_text(true);
			name->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			name->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 13));
			row->add_child(name);

			Label *state_label = memnew(Label);
			state_label->set_text(status_text);
			state_label->set_custom_minimum_size(Size2(80, 0));
			state_label->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
			state_label->add_theme_color_override("font_color", status_color);
			row->add_child(state_label);

			Label *task_label = memnew(Label);
			task_label->set_text(task);
			task_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			task_label->set_clip_text(true);
			task_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			task_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
			row->add_child(task_label);
			row->set_tooltip_text(TTR("{label} | {status}\nTask: {task}\nSteps {steps}/{max_steps} | tools {tool_calls} | {seconds} s").format(Dictionary({ { "label", label }, { "status", status_text }, { "task", String(p_state.get("task", "")) }, { "steps", steps }, { "max_steps", max_steps }, { "tool_calls", tool_calls }, { "seconds", String::num(double(elapsed_ms) / 1000.0, 1) } })));
		};

		// Running and waiting roles first; completed/failed rows are recent
		// history, not the primary action surface.
		int shown = 0;
		for (int pass = 0; pass < 2 && shown < 8; pass++) {
			for (int i = 0; i < members.size() && shown < 8; i++) {
				if (members[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary member = members[i];
				const String role = String(member.get("name", ""));
				const Variant state_value = role_states.get(role, Variant());
				if (state_value.get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary state = state_value;
				const String status = String(state.get("status", ""));
				const bool active = status == "running" || status == "queued" ||
						!Dictionary(state.get("pending_write", Dictionary())).is_empty();
				if (pass == 0 && active) {
					add_activity_row(member, state);
					shown++;
				} else if (pass == 1 && !active &&
						(status == "done" || status == "failed" || status == "timeout" ||
								status == "cancelled" || status == "interrupted")) {
					add_activity_row(member, state);
					shown++;
				}
			}
		}
		if (shown == 0) {
			Label *empty = memnew(Label);
			empty->set_name(kAgentsActiveEmpty);
			empty->set_text(TTR("No running members; ask the project lead to dispatch work in chat, or expand the role catalog."));
			empty->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
			empty->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
			agents_ui.active->add_child(empty);
		} else if (shown < members.size()) {
			Label *more = memnew(Label);
			more->set_name(kAgentsActiveMore);
			more->set_text(TTR("{v} more roles on standby; expand the role catalog to view them").format(Dictionary({ { "v", members.size() - shown } })));
			more->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
			agents_ui.active->add_child(more);
		}
		agents_ui.active->set_meta("has_rows", shown > 0);
	}
	if (agents_ui.roster_toggle != nullptr) {
		agents_ui.roster_toggle->set_text(agents_ui.roster_expanded
						? TTR("Collapse roles")
						: TTR("Role catalog ({v})").format(Dictionary({ { "v", members.size() + 1 } })));
	}

	String member_names;
	for (int i = 0; i < members.size(); i++) {
		if (members[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary member = members[i];
		const String name = String(member.get("name", ""));
		if (!member_names.is_empty()) {
			member_names += String::utf8("、");
		}
		member_names += String(member.get("label", _role_label(name)));
	}
	const int running = int(summary.get("running", 0));
	const int writes_pending = int(summary.get("writes_pending", 0));
	String pending_line;
	if (writes_pending > 0) {
		pending_line = TTR("\nAwaiting approval: {writes_pending} member writes").format(Dictionary({ { "writes_pending", writes_pending } }));
	}
	String recent_line;
	if (!team_history.is_empty() && team_history[0].get_type() == Variant::DICTIONARY) {
		const Dictionary recent = team_history[0];
		String recent_text = String(recent.get("text", "")).strip_edges().replace("\n", " ");
		if (recent_text.length() > 90) {
			recent_text = recent_text.substr(0, 90) + TTR("...");
		}
		recent_line = TTR("\nLast: {v} | {v1}{v2}").format(Dictionary({ { "v", String(recent.get("role_label", _role_label(String(recent.get("role", ""))))) }, { "v1", _status_label(String(recent.get("status", ""))) }, { "v2", recent_text.is_empty() ? String() : String::utf8(" · ") + recent_text } }));
	}
	agents_ui.roster->set_text(TTR("Team: {team_name} | Lead: {lead_label}\nMembers ({v2}): {v3}{pending_line}{recent_line}").format(Dictionary({ { "team_name", team_name }, { "lead_label", lead_label }, { "v2", members.size() }, { "v3", member_names.is_empty() ? TTR("None") : member_names }, { "pending_line", pending_line }, { "recent_line", recent_line } })));
	// The dock is narrow; the roster is reference detail, not the primary
	// reading line. Keep the node current for probes and expose it as tooltip.
	agents_ui.roster->set_visible(false);
	if (agents_ui.status != nullptr) {
		agents_ui.status->set_tooltip_text(agents_ui.roster->get_text());
	}
}

void AgentDock::_toggle_agents_roster(bool p_expanded) {
	agents_ui.roster_expanded = p_expanded;
	if (agents_ui.roster_cards != nullptr) {
		agents_ui.roster_cards->set_visible(p_expanded && !agents_ui.report_pinned);
		if (agents_ui.roster_cards->is_visible()) {
			_update_team_columns();
		}
	}
	if (agents_ui.roster_toggle != nullptr) {
		agents_ui.roster_toggle->set_text(p_expanded
						? TTR("Collapse roles")
						: TTR("Role catalog"));
	}
}

void AgentDock::_set_agents_log_expanded(bool p_expanded) {
	agents_ui.log_expanded = p_expanded;
	if (agents_ui.view != nullptr) {
		agents_ui.view->set_visible(p_expanded);
	}
	if (agents_ui.log_toggle != nullptr) {
		agents_ui.log_toggle->set_text(p_expanded ? TTR("Collapse log") : TTR("Expand log"));
	}
}

void AgentDock::_toggle_agents_log() {
	_set_agents_log_expanded(!agents_ui.log_expanded);
}

void AgentDock::_set_team_auto_resume(bool p_enabled) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary result = host->llm_team_auto_resume(host->chat_active_id(), p_enabled);
	if (agents_ui.status != nullptr) {
		agents_ui.status->set_text(_error_message_label(String(result.get("message", p_enabled ? TTR("Auto-resume is on.") : TTR("Auto-resume is off.")))));
	}
	_render_agents_roster(host);
	_render_subagents(host);
}

void AgentDock::_decide_team_write(bool p_approve) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const String chat_id = host->chat_active_id();
	const Dictionary status = host->llm_team_status(chat_id);
	const Array children = status.get("children", Array());
	String child_id;
	String tool;
	for (int i = 0; i < children.size(); i++) {
		if (children[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary child = children[i];
		const Dictionary pending = child.get("pending_write", Dictionary());
		if (pending.is_empty()) {
			continue;
		}
		child_id = String(child.get("child_id", child.get("id", "")));
		tool = String(pending.get("tool", ""));
		break;
	}
	if (child_id.is_empty()) {
		if (agents_ui.status != nullptr) {
			agents_ui.status->set_text(TTR("No member writes are awaiting approval."));
		}
		_render_agents_roster(host);
		return;
	}
	const Dictionary out = host->llm_team_approve(
			chat_id, child_id, p_approve,
			p_approve ? String() : TTR("User rejected the member write on the Team page"),
			"user");
	if (bool(out.get("ok", false))) {
		if (agents_ui.status != nullptr) {
			agents_ui.status->set_text(p_approve
							? TTR("Approved member write | {tool}; it runs on the next frame.").format(Dictionary({ { "tool", tool } }))
							: TTR("Rejected member write | {tool}; it will not be written.").format(Dictionary({ { "tool", tool } })));
		}
	} else if (agents_ui.status != nullptr) {
		const String code = String(out.get("code", ""));
		agents_ui.status->set_text(code.is_empty()
						? TTR("Write approval failed; refresh the team page and retry.")
						: TTR("Write approval failed ({code}); refresh the team page and retry.").format(Dictionary({ { "code", code } })));
	}
	_render_agents_roster(host);
	_render_subagents(host);
}

void AgentDock::_render_team_report(AgentHost *p_host) {
	if (p_host == nullptr || agents_ui.view == nullptr) {
		return;
	}
	const Dictionary result = p_host->llm_team_report(p_host->chat_active_id());
	if (!bool(result.get("ok", false))) {
		if (agents_ui.status != nullptr) {
			agents_ui.status->set_text(TTR("Summary failed: team policy or chat is unavailable."));
		}
		return;
	}
	agents_ui.view->clear();
	agents_ui.view->add_text(String(result.get("report", "")));
	agents_ui.view->scroll_to_line(0);
	if (agents_ui.status != nullptr) {
		const Dictionary summary = result.get("summary", Dictionary());
		String status_text = TTR("Team summary | done {v} | running {v1} | queued {v2} | failed {v3}").format(Dictionary({ { "v", int(summary.get("done", 0)) }, { "v1", int(summary.get("running", 0)) }, { "v2", int(summary.get("queued", 0)) }, { "v3", int(summary.get("failed", 0)) } }));
		const int writes_pending = int(summary.get("writes_pending", 0));
		if (writes_pending > 0) {
			status_text += TTR(" | pending writes {writes_pending}").format(Dictionary({ { "writes_pending", writes_pending } }));
		}
		agents_ui.status->set_text(status_text);
	}
	if (agents_ui.cancel != nullptr) {
		agents_ui.cancel->set_disabled(true);
		agents_ui.cancel->set_visible(false);
	}
}

void AgentDock::_show_team_report() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	if (agents_ui.report_pinned) {
		// Return to the member list and the selected member's detail.
		agents_ui.report_pinned = false;
		if (agents_ui.report != nullptr) {
			agents_ui.report->set_text(TTR("Summary report"));
		}
		render_ui.last_subagents_signature = String();
		_render_subagents(host);
		return;
	}
	agents_ui.report_pinned = true;
	agents_ui.selected_subagent_id = String();
	if (agents_ui.list != nullptr) {
		agents_ui.list->deselect_all();
		agents_ui.list->set_visible(false);
		agents_ui.list->set_custom_minimum_size(Size2(0, 0));
	}
	if (agents_ui.roster != nullptr) {
		agents_ui.roster->set_visible(false);
	}
	if (agents_ui.roster_cards != nullptr) {
		agents_ui.roster_cards->set_visible(false);
	}
	if (agents_ui.active != nullptr) {
		agents_ui.active->set_visible(false);
	}
	if (agents_ui.roster_toggle != nullptr) {
		agents_ui.roster_toggle->set_visible(false);
	}
	if (agents_ui.report != nullptr) {
		agents_ui.report->set_text(TTR("Back to members"));
	}
	_set_agents_log_expanded(true);
	_render_team_report(host);
}

String AgentDock::_recent_chat_summary(AgentHost *p_host) const {
	if (p_host == nullptr) {
		return TTR("This chat has no messages yet.");
	}
	const Array history = p_host->llm_history();
	String user_text;
	String assistant_text;
	for (int i = history.size() - 1; i >= 0; i--) {
		if (history[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = history[i];
		const String role = String(message.get("role", ""));
		const String content = String(message.get("content", "")).strip_edges();
		if (content.is_empty()) {
			continue;
		}
		if (role == "user" && user_text.is_empty()) {
			user_text = content;
		} else if (role == "assistant" && assistant_text.is_empty()) {
			assistant_text = content;
		}
		if (!user_text.is_empty() && !assistant_text.is_empty()) {
			break;
		}
	}
	if (user_text.is_empty() && assistant_text.is_empty()) {
		return TTR("This chat has no messages yet.");
	}
	String summary;
	if (!user_text.is_empty()) {
		summary += TTR("User: ") + _shorten(user_text.replace("\n", " "), 32);
	}
	if (!assistant_text.is_empty()) {
		if (!summary.is_empty()) {
			summary += "\n";
		}
		summary += TTR("Agent: ") + _shorten(assistant_text.replace("\n", " "), 90);
	}
	return summary;
}

} // namespace agent

#endif // TOOLS_ENABLED
