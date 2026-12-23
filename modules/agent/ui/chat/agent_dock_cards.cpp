/**************************************************************************/
/*  agent_dock_cards.cpp                                                  */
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

void AgentDock::_render_tool_group(const Array &p_cards, int p_start, int p_count, int p_ui_index) {
	if (chat_ui.cards == nullptr || p_count < 1) {
		return;
	}
	const Dictionary first = p_cards[p_start];
	const String first_call = String(first.get("call_id", ""));
	const String group_key = String::utf8("tool_group:") +
			(first_call.is_empty() ? itos(p_ui_index) : first_call);
	const bool expanded = chat_ui.expanded_cards.has(group_key)
			? bool(chat_ui.expanded_cards[group_key])
			: chat_ui.view_mode == "verbose";

	int failed = 0;
	int pending = 0;
	int total_ms = 0;
	int write_count = 0;
	Dictionary category_counts;
	Array category_order;
	Vector<String> target_paths;
	String running_category;
	String running_hint;
	for (int i = 0; i < p_count; i++) {
		if (p_cards[p_start + i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = p_cards[p_start + i];
		const String status = String(item.get("status", "info"));
		if (status == "failed" || status == "rejected" || status == "expired") {
			failed++;
		} else if (status == "pending" || status == "running" || status == "streaming") {
			pending++;
		}
		total_ms += int(item.get("ms", 0));
		const String tool = String(item.get("tool", ""));
		if (!_tool_row_is_read_only(tool)) {
			write_count++;
		}
		const String category = _tool_category(tool);
		if (!category_counts.has(category)) {
			category_order.push_back(category);
		}
		category_counts[category] = int(category_counts.get(category, 0)) + 1;
		const String path = _tool_row_path(Dictionary(item.get("args", Dictionary())));
		if (!path.is_empty() && !target_paths.has(path)) {
			target_paths.push_back(path);
		}
		if (status == "running" || status == "streaming" || status == "pending") {
			running_category = category;
			running_hint = path;
		}
	}

	// Claude Code prints a run of tool calls as one sentence instead of a card:
	// the transcript keeps its reading rhythm and a thirty-call run still reads
	// as one line. Details stay one click away.
	VBoxContainer *panel = memnew(VBoxContainer);
	panel->set_name("ToolGroup" + itos(p_ui_index));
	panel->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	panel->set_meta("kind", "tool_group");
	panel->set_meta("group_key", group_key);
	panel->set_theme_type_variation(ui_theme_variants::gap_variation(2));
	const bool all_done = failed == 0 && pending == 0;
	const String tool_style = EditorAtmosphere::current_style();
	Color group_accent = failed > 0 ? kAgentRed : all_done ? kAgentGreen
														   : kAgentAccent;
	if (tool_style != "graphite" && failed == 0) {
		group_accent = EditorAtmosphere::get_palette(tool_style).accent;
	}
	chat_ui.cards->add_child(panel);

	HBoxContainer *head = memnew(HBoxContainer);
	head->add_theme_constant_override("separation", 6);
	panel->add_child(head);

	Label *group_title = memnew(Label);
	group_title->set_name(kToolGroupTitle);
	String phrase;
	if (pending > 0 && !running_category.is_empty()) {
		phrase = _tool_category_phrase(running_category, true);
	} else if (!category_order.is_empty()) {
		phrase = _tool_category_summary(category_counts, category_order);
	} else {
		phrase = vformat("%d tool calls", p_count);
	}
	// One target in the run reads as the run's object ("Edited files · player.gd");
	// several targets would turn the header into a file list, which is what the
	// expanded rows are for.
	String full_target = !running_hint.is_empty() ? running_hint : (target_paths.size() == 1 ? String(target_paths[0]) : String());
	String target = full_target;
	if (!target.is_empty()) {
		phrase += String::utf8(" · ") + _shorten(target.trim_prefix("res://"), 38);
	}
	const String mark = failed > 0 ? String::utf8("✕ ") : pending > 0 ? String::utf8("… ")
																	  : String::utf8("✓ ");
	group_title->set_text(mark + phrase);
	group_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	group_title->set_tooltip_text(TTR("Consecutive tool calls; click any row to see arguments and results"));
	group_title->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	group_title->add_theme_color_override("font_color", group_accent);
	head->add_child(group_title);

	// A header that names a file is also the fastest way back into it: one click
	// opens the script or scene the run just touched, without hunting the tree.
	const String target_ext = full_target.get_extension().to_lower();
	if (!target_ext.is_empty() &&
			(target_ext == "tscn" || target_ext == "scn" || target_ext == "gd" || target_ext == "cs" ||
					target_ext == "shader" || target_ext == "gdshader" || target_ext == "txt" ||
					target_ext == "md" || target_ext == "json" || target_ext == "cfg")) {
		Button *anchor = memnew(Button);
		anchor->set_name(kToolGroupAnchor);
		anchor->set_text(String::utf8("↗"));
		anchor->set_flat(true);
		anchor->set_focus_mode(Control::FOCUS_ALL);
		anchor->set_tooltip_text(TTR("Open {v} in the editor").format(Dictionary({ { "v", full_target } })));
		anchor->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
		anchor->add_theme_color_override("font_hover_color", kAgentAccent);
		anchor->connect("pressed", callable_mp(this, &AgentDock::_open_artifact).bind(full_target));
		head->add_child(anchor);
	}

	if (total_ms > 0) {
		Label *elapsed = memnew(Label);
		elapsed->set_name(kToolGroupTime);
		elapsed->set_text(vformat(String::utf8("%.1fs"), double(total_ms) / 1000.0));
		elapsed->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
		head->add_child(elapsed);
	}

	Label *summary = memnew(Label);
	summary->set_name(kToolGroupSummary);
	summary->set_text(failed > 0
					? vformat("%d failed", failed)
					: pending > 0	  ? "Running"
					: write_count > 0 ? vformat("%d writes", write_count)
									  : "Read-only");
	summary->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	summary->add_theme_color_override("font_color",
			failed > 0 ? kAgentRed : pending > 0 ? kAgentAmber
												 : kAgentMuted);
	head->add_child(summary);

	if (failed > 0) {
		// The group can recover without the reader hunting the one red row: keep
		// the successful calls and re-run only the failed ones.
		Button *retry = memnew(Button);
		retry->set_name(kToolGroupRetry);
		retry->set_text(TTR("Retry"));
		retry->set_flat(true);
		retry->set_focus_mode(Control::FOCUS_ALL);
		retry->set_tooltip_text(TTR("Keep the successful calls and re-run only the failed ones"));
		retry->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
		retry->add_theme_color_override("font_color", kAgentRed);
		retry->add_theme_color_override("font_hover_color", kAgentText);
		retry->connect("pressed", callable_mp(this, &AgentDock::_retry_failed_steps));
		head->add_child(retry);
	}

	Button *toggle = memnew(Button);
	toggle->set_name(kToolGroupToggle);
	toggle->set_text(expanded ? "Collapse" : "Details");
	toggle->set_flat(true);
	toggle->set_focus_mode(Control::FOCUS_ALL);
	toggle->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	toggle->add_theme_color_override("font_hover_color", kAgentText);
	toggle->set_tooltip_text(expanded ? TTR("Collapse tool details") : TTR("Expand tool details"));
	toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_card_expanded).bind(group_key));
	head->add_child(toggle);

	VBoxContainer *group_rows = memnew(VBoxContainer);
	group_rows->set_name(kToolGroupRows);
	group_rows->set_theme_type_variation(ui_theme_variants::gap_variation(2));
	group_rows->set_visible(expanded);
	group_rows->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	// dsh clamps an expanded group to min(400px, 50vh) with faded edges: a thirty
	// call run must not push the answer out of the panel. The viewport is always
	// created and fitted to the measured content, so a short group never reserves
	// empty space and a long one scrolls inside itself.
	{
		Control *group_viewport = memnew(Control);
		group_viewport->set_name(kToolGroupViewport);
		group_viewport->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		group_viewport->set_clip_contents(true);
		group_viewport->set_custom_minimum_size(Size2(0,
				chat_ui.view_mode == "verbose" ? 0.0f : _tool_group_max_height()));
		group_viewport->set_visible(expanded);
		panel->add_child(group_viewport);

		ScrollContainer *group_scroll = memnew(ScrollContainer);
		group_scroll->set_name(kToolGroupScroll);
		group_scroll->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
		group_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
		group_viewport->add_child(group_scroll);
		group_scroll->add_child(group_rows);

		TextureRect *fade_top = memnew(TextureRect);
		fade_top->set_name(kToolGroupFadeTop);
		fade_top->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		fade_top->set_anchors_preset(Control::PRESET_TOP_WIDE);
		fade_top->set_offset(SIDE_BOTTOM, 14);
		fade_top->set_expand_mode(TextureRect::EXPAND_IGNORE_SIZE);
		fade_top->set_stretch_mode(TextureRect::STRETCH_SCALE);
		fade_top->set_texture(_tool_group_fade_texture(true));
		fade_top->set_visible(false);
		group_viewport->add_child(fade_top);

		TextureRect *fade_bottom = memnew(TextureRect);
		fade_bottom->set_name(kToolGroupFadeBottom);
		fade_bottom->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		fade_bottom->set_anchors_preset(Control::PRESET_BOTTOM_WIDE);
		fade_bottom->set_offset(SIDE_TOP, -22);
		fade_bottom->set_expand_mode(TextureRect::EXPAND_IGNORE_SIZE);
		fade_bottom->set_stretch_mode(TextureRect::STRETCH_SCALE);
		fade_bottom->set_texture(_tool_group_fade_texture(false));
		fade_bottom->set_visible(false);
		group_viewport->add_child(fade_bottom);

		group_rows->connect("minimum_size_changed",
				callable_mp(this, &AgentDock::_fit_tool_group).bind(group_viewport->get_instance_id(), group_rows->get_instance_id(), fade_top->get_instance_id(), fade_bottom->get_instance_id(), p_count >= 5 && chat_ui.view_mode != "verbose"));
		callable_mp(this, &AgentDock::_fit_tool_group)
				.bind(group_viewport->get_instance_id(), group_rows->get_instance_id(),
						fade_top->get_instance_id(), fade_bottom->get_instance_id(),
						p_count >= 5 && chat_ui.view_mode != "verbose")
				.call_deferred();
	}

	for (int i = 0; i < p_count; i++) {
		if (p_cards[p_start + i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = p_cards[p_start + i];
		const String tool = String(item.get("tool", ""));
		const String status = String(item.get("status", "info"));
		const String call_id = String(item.get("call_id", ""));
		const String row_key = String::utf8("tool_row:") +
				(call_id.is_empty() ? group_key + ":" + itos(i) : call_id);
		const bool row_open = chat_ui.expanded_cards.has(row_key) && bool(chat_ui.expanded_cards[row_key]);
		const Dictionary args = item.get("args", Dictionary());
		const String path = _tool_row_path(args);
		const String raw_summary = _first_content_line(String(item.get("content", "")));
		// "已完成" carries no information the ✓ and the row itself do not already
		// say; the timeline reads better when a row only adds what it learned.
		const String summary_probe = raw_summary.strip_edges();
		const String summary_text = (summary_probe.contains(String::utf8("已完成")) || summary_probe.contains("Completed") ||
											summary_probe.contains("Done") || summary_probe.contains("done"))
				? String()
				: raw_summary;

		HBoxContainer *row = memnew(HBoxContainer);
		row->set_name("ToolGroupRow" + itos(p_start + i));
		row->add_theme_constant_override("separation", 4);
		row->set_custom_minimum_size(Size2(0, 26));
		group_rows->add_child(row);

		Button *row_button = memnew(Button);
		// Keep the established detail-button name and call metadata so existing
		// probes can still reach a tool row after grouping.
		row_button->set_name("CardDetails" + itos(p_start + i));
		row_button->set_flat(true);
		row_button->set_text_alignment(HORIZONTAL_ALIGNMENT_LEFT);
		row_button->set_clip_text(true);
		row_button->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		row_button->set_custom_minimum_size(Size2(0, 26));
		row_button->set_focus_mode(Control::FOCUS_ALL);
		row_button->set_meta("kind", "tool");
		row_button->set_meta("call_id", call_id);
		// The rail glyph is what makes this read as a timeline rather than a list
		// of buttons; it is plain text so nothing has to be themed.
		String line = vformat(String::utf8("│ %s  %s"), _tool_row_icon(status), _tool_row_label(tool));
		if (!path.is_empty()) {
			line += String::utf8("  ") + path.trim_prefix("res://");
		}
		const String args_hint = _tool_row_args_hint(tool, args);
		if (!args_hint.is_empty()) {
			line += String::utf8("  ") + args_hint;
		}
		if (!summary_text.is_empty()) {
			line += String::utf8("  ·  ") + _shorten(summary_text, 80);
		}
		// The result line belongs on the row itself, not only inside the opened
		// group: a reader scanning the run wants "2 items" without a click.
		const String row_detail = String(item.get("detail", ""));
		if (!row_detail.is_empty()) {
			line += String::utf8("  ·  ") + _shorten(row_detail, 60);
		}
		row_button->set_text(line + (row_open ? String::utf8("  ▴") : String::utf8("  ▾")));
		row_button->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
		row_button->add_theme_color_override("font_color",
				status == "failed" || status == "rejected" || status == "expired"
						? Color(1.0f, 0.62f, 0.62f)
						: status == "pending" || status == "running"
						? Color(1.0f, 0.78f, 0.45f)
						: kAgentText);
		row_button->set_tooltip_text(TTR("{tool}\n{v1}\n\nClick to expand details inline").format(Dictionary({ { "tool", tool }, { "v1", path.is_empty() ? TTR("No path argument") : path } })));
		row_button->connect("pressed", callable_mp(this, &AgentDock::_on_tool_row_pressed).bind(row_key, item));
		row->add_child(row_button);

		if (expanded && row_open) {
			PanelContainer *detail_panel = memnew(PanelContainer);
			detail_panel->set_name("ToolRowDetail" + itos(p_start + i));
			detail_panel->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			detail_panel->add_theme_style_override("panel",
					_agent_stylebox(kAgentPanel2, kAgentBorder, 6, 8, 1));
			RichTextLabel *detail_text = memnew(RichTextLabel);
			detail_text->set_name("ToolRowDetailText" + itos(p_start + i));
			detail_text->set_fit_content(true);
			detail_text->set_scroll_active(false);
			detail_text->set_selection_enabled(true);
			detail_text->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
			detail_text->add_theme_font_size_override("normal_font_size", 13);
			detail_text->add_theme_constant_override("line_separation", 2);
			String detail_body;
			const String args_text = _format_tool_args_readable(args);
			if (!args_text.is_empty()) {
				detail_body += TTR("Arguments") + "\n" + args_text;
			}
			String result_body = String(item.get("result_text", "")).strip_edges();
			if (result_body.is_empty()) {
				result_body = String(item.get("content", "")).strip_edges();
			}
			if (!result_body.is_empty()) {
				if (!detail_body.is_empty()) {
					detail_body += "\n\n";
				}
				detail_body += TTR("Result") + "\n" + _shorten(result_body, 1800);
			}
			detail_text->set_text(detail_body.strip_edges());
			detail_panel->add_child(detail_text);
			group_rows->add_child(detail_panel);
		}

		if (expanded) {
			// One failed call already has a group-level Retry in the header; a
			// second identical button on the row only adds noise. Multi-failure
			// runs keep per-row retries because each kind of call may need a
			// different decision.
			if (failed > 1 && bool(item.get("retryable", false)) && !call_id.is_empty()) {
				Button *retry = memnew(Button);
				retry->set_name(kCardToolRetry);
				retry->set_text(TTR("Retry"));
				retry->set_focus_mode(Control::FOCUS_ALL);
				retry->set_tooltip_text(TTR("Re-run this failed tool call with the same arguments"));
				retry->set_meta("call_id", call_id);
				retry->connect("pressed", callable_mp(this, &AgentDock::_retry_tool).bind(call_id));
				row->add_child(retry);
			}
		}

		if (expanded && !row_open) {
			// A raw JSON dump turns one expanded tool group into a wall of text and
			// buries the result. Show the few scalar arguments that identify the
			// call, then a bounded head of the result.
			String args_brief;
			const Array keys = args.keys();
			int shown = 0;
			for (int k = 0; k < keys.size() && shown < 3; k++) {
				const String key = String(keys[k]);
				const Variant value = args[keys[k]];
				if (value.get_type() == Variant::ARRAY || value.get_type() == Variant::DICTIONARY) {
					continue;
				}
				// The model often emits whole numbers as floats; "400.0" reads like a
				// unit it never had, so integral floats print as integers.
				String value_text = String(value);
				if (value.get_type() == Variant::FLOAT) {
					const double d = value;
					if (Math::is_equal_approx(d, Math::round(d))) {
						value_text = itos(int64_t(Math::round(d)));
					}
				}
				if (!args_brief.is_empty()) {
					args_brief += ", ";
				}
				args_brief += key + "=" + value_text;
				shown++;
			}
			// The row already shows where it pointed; this line only adds the
			// arguments, and the full result stays in the tooltip and the card
			// dialog so one expanded group can not fill the whole panel.
			const String detail = args_brief.is_empty()
					? "(no arguments)"
					: vformat("Arguments %s", args_brief);
			Label *detail_label = memnew(Label);
			detail_label->set_name("ToolGroupDetail" + itos(p_start + i));
			detail_label->set_text(String::utf8("   ") + detail);
			detail_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
			detail_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
			group_rows->add_child(detail_label);
			// dsh reads each tool family by its own fields (path, exit code,
			// churn); that line belongs under the call it describes.
			const String card_detail = String(Dictionary(p_cards[p_start + i]).get("detail", ""));
			if (!card_detail.is_empty() && card_detail != row_detail) {
				Label *result_label = memnew(Label);
				result_label->set_name("ToolGroupResult" + itos(p_start + i));
				result_label->set_text(String::utf8("   ") + card_detail);
				result_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
				result_label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 13));
				group_rows->add_child(result_label);
			}
			// Grouping is how tool results reach the transcript now, so a screenshot
			// result has to keep its thumbnail here as well; the standalone card path
			// is no longer where these rows land.
			const String row_image_path = String(item.get("image_path", ""));
			if (!row_image_path.is_empty()) {
				const Ref<Texture2D> row_texture = _load_preview_texture_cached(row_image_path);
				if (row_texture.is_valid()) {
					TextureButton *row_preview = memnew(TextureButton);
					row_preview->set_name("CardImage" + itos(p_start + i));
					row_preview->set_texture_normal(row_texture);
					row_preview->set_ignore_texture_size(true);
					row_preview->set_stretch_mode(TextureButton::STRETCH_KEEP_ASPECT_CENTERED);
					row_preview->set_custom_minimum_size(Size2(240, 135));
					row_preview->set_focus_mode(Control::FOCUS_ALL);
					row_preview->set_tooltip_text(TTR("Click to view the full screenshot\n") + row_image_path);
					row_preview->connect("pressed", callable_mp(this, &AgentDock::_open_card_details).bind(item));
					group_rows->add_child(row_preview);
				}
			}
			// Verbose exists to answer "what did it actually do?" A one-line
			// churn summary cannot answer that for a file read, a diff or a log,
			// so show the head of the real result in place. It stays bounded and
			// the card dialog still has the whole payload.
			if (chat_ui.view_mode == "verbose") {
				const String result_payload = String(item.get("result_text", item.get("content", "")));
				String result_body = result_payload.strip_edges();
				if (result_body.length() > 1600) {
					result_body = result_body.substr(0, 1600) + String::utf8("\n…");
				}
				if (!result_body.is_empty() && result_body != card_detail) {
					Label *body_label = memnew(Label);
					body_label->set_name("ToolGroupBody" + itos(p_start + i));
					body_label->set_text(String::utf8("   ") + result_body);
					body_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
					body_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
					group_rows->add_child(body_label);
				}
			}
		}
	}
}

float AgentDock::_tool_group_max_height() const {
	// Verbose is the "show me everything" mode: the group grows to its content
	// instead of hiding behind a half-screen window with fade edges.
	if (chat_ui.view_mode == "verbose") {
		return 100000.0f;
	}
	// dsh caps at min(400px, 50vh) of the transcript's own viewport. An editor
	// dock is tall while its chat area is not, so the chat body is the viewport
	// that matters: a group has to fit behind its header without hiding the
	// composer or the answer.
	if (chat_ui.body_scroll != nullptr && chat_ui.body_scroll->get_size().y > 0) {
		return MIN(400.0f, chat_ui.body_scroll->get_size().y * 0.5f);
	}
	return MIN(400.0f, get_viewport_rect().size.y * 0.5f);
}

void AgentDock::_fit_tool_group(ObjectID p_viewport, ObjectID p_rows, ObjectID p_fade_top, ObjectID p_fade_bottom, bool p_force_max) {
	Control *viewport = Object::cast_to<Control>(ObjectDB::get_instance(p_viewport));
	VBoxContainer *rows = Object::cast_to<VBoxContainer>(ObjectDB::get_instance(p_rows));
	if (viewport == nullptr || rows == nullptr) {
		return;
	}
	const float max_h = _tool_group_max_height();
	const float content_h = rows->get_combined_minimum_size().y;
	// Autowrapped labels report a minimum height only once they have a width, so
	// a long group is sized to the cap directly instead of trusting an early
	// measurement that would leave it smaller than its content.
	const float target = p_force_max ? max_h : MIN(max_h, MAX(12.0f, content_h));
	if (Math::abs(viewport->get_custom_minimum_size().y - target) > 0.5f) {
		viewport->set_custom_minimum_size(Size2(0, target));
	}
	const bool clamped = p_force_max || content_h > max_h + 2.0f;
	Control *fade_top = Object::cast_to<Control>(ObjectDB::get_instance(p_fade_top));
	Control *fade_bottom = Object::cast_to<Control>(ObjectDB::get_instance(p_fade_bottom));
	if (fade_top != nullptr) {
		fade_top->set_visible(clamped);
	}
	if (fade_bottom != nullptr) {
		fade_bottom->set_visible(clamped);
	}
}

void AgentDock::_render_turn_row(int p_turn_id, const Dictionary &p_stats, bool p_open, int p_index) {
	// The folded form of one settled turn: same chrome as the Think row — a
	// quiet line, the transcript only when the reader opens it.
	HBoxContainer *row = memnew(HBoxContainer);
	row->set_name("TurnRow" + itos(p_turn_id));
	row->add_theme_constant_override("separation", 6);
	chat_ui.cards->add_child(row);

	Button *toggle = memnew(Button);
	toggle->set_name("TurnToggle" + itos(p_turn_id));
	const int steps = int(p_stats.get("steps", 0));
	const int tools = int(p_stats.get("tools", 0));
	const int tokens = int(p_stats.get("tokens", 0));
	String line = vformat("Turn %d", p_turn_id);
	if (p_stats.has("prompt")) {
		line += String::utf8(" · “") + String(p_stats.get("prompt", "")) + String::utf8("”");
	}
	if (steps > 0) {
		line += String::utf8(" · ") + itos(steps) + (steps == 1 ? " step" : " steps");
	}
	if (tools > 0) {
		line += String::utf8(" · ") + itos(tools) + (tools == 1 ? " tool" : " tools");
	}
	if (tokens > 0) {
		line += String::utf8(" · ") + _format_token_count(tokens) + " tok";
	}
	const double started = double(p_stats.get("started", 0.0));
	const double ended = double(p_stats.get("ended", 0.0));
	if (started > 0.0 && ended > started) {
		line += String::utf8(" · ") + _run_elapsed_label(uint64_t((ended - started) * 1000.0));
	}
	if (bool(p_stats.get("failed", false))) {
		line += " · failed";
	}
	if (bool(p_stats.get("stopped", false))) {
		line += " · stopped";
	}
	toggle->set_text((p_open ? String::utf8("▾ ") : String::utf8("▸ ")) + line);
	toggle->set_flat(true);
	toggle->set_focus_mode(Control::FOCUS_ALL);
	toggle->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	toggle->add_theme_color_override("font_hover_color", kAgentText);
	toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_card_expanded).bind(vformat("turn:%d", p_turn_id)));
	row->add_child(toggle);

	HSeparator *rule = memnew(HSeparator);
	rule->set_name("TurnRule" + itos(p_turn_id));
	rule->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	row->add_child(rule);

	const String copy_text = String(p_stats.get("copy", ""));
	if (!copy_text.is_empty()) {
		Button *copy = memnew(Button);
		copy->set_name("TurnCopy" + itos(p_turn_id));
		copy->set_text(TTR("Copy"));
		copy->set_flat(true);
		copy->set_focus_mode(Control::FOCUS_NONE);
		copy->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
		copy->add_theme_color_override("font_hover_color", kAgentText);
		copy->connect("pressed", callable_mp(this, &AgentDock::_copy_card_message).bind(copy, copy_text));
		row->add_child(copy);
	}
}

void AgentDock::_add_turn_anchor(int p_turn) {
	if (chat_ui.cards == nullptr) {
		return;
	}
	Control *anchor = memnew(Control);
	anchor->set_name("TurnAnchor" + itos(p_turn));
	anchor->set_custom_minimum_size(Size2(0, 0));
	anchor->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	chat_ui.cards->add_child(anchor);
}

void AgentDock::_scroll_to_turn(int p_turn) {
	if (chat_ui.cards == nullptr || chat_ui.body_scroll == nullptr) {
		return;
	}
	Control *anchor = Object::cast_to<Control>(chat_ui.cards->find_child("TurnAnchor" + itos(p_turn), true, false));
	VScrollBar *bar = chat_ui.body_scroll->get_v_scroll_bar();
	if (anchor == nullptr || bar == nullptr) {
		return;
	}
	// The anchor's offset inside the scroll content is stable no matter where the
	// transcript is currently scrolled; screen positions are not.
	Control *content = Object::cast_to<Control>(chat_ui.body_scroll->find_child("ChatBody", true, false));
	if (anchor == nullptr || bar == nullptr || content == nullptr) {
		return;
	}
	const double target = anchor->get_global_position().y - content->get_global_position().y;
	chat_ui.scroll_guard = true;
	bar->set_value(MAX(0.0, target - 6.0));
	chat_ui.scroll_guard = false;
	chat_ui.follow_bottom = false;
	if (chat_ui.jump_row != nullptr) {
		chat_ui.jump_row->set_visible(false);
	}
}

void AgentDock::_render_turn_rail(const Array &p_cards) {
	if (chat_ui.turn_rail == nullptr) {
		return;
	}
	Array turn_ids;
	Array prompts;
	for (int i = 0; i < p_cards.size(); i++) {
		if (p_cards[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary card = p_cards[i];
		if (String(card.get("kind", "")) != "message" || String(card.get("role", "")) != "user") {
			continue;
		}
		const int tid = int(card.get("turn_id", 0));
		if (tid <= 0) {
			continue;
		}
		turn_ids.push_back(tid);
		prompts.push_back(_shorten(String(card.get("content", "")).replace("\n", " ").strip_edges(), 40));
	}
	String signature;
	for (int i = 0; i < turn_ids.size(); i++) {
		signature += itos(int(turn_ids[i])) + ":" + String(prompts[i]) + "|";
	}
	if (signature == chat_ui.turn_rail_signature) {
		return;
	}
	chat_ui.turn_rail_signature = signature;
	struct TurnTickSpec {
		int tid = 0;
		String prompt;
		bool latest = false;
	};
	Vector<TurnTickSpec> ticks;
	if (turn_ids.size() >= 2) {
		ticks.resize(turn_ids.size());
		for (int i = 0; i < turn_ids.size(); i++) {
			ticks.write[i].tid = int(turn_ids[i]);
			ticks.write[i].prompt = String(prompts[i]);
			ticks.write[i].latest = i == turn_ids.size() - 1;
		}
	}
	// Keyed by turn id: adding a turn keeps the existing ticks (and their hover
	// state) alive instead of recreating the whole rail.
	reconcile_keyed_rows<TurnTickSpec>(chat_ui.turn_rail, ticks, [](const TurnTickSpec &p_spec) { return "tick:" + itos(p_spec.tid); }, [this](const TurnTickSpec &p_spec) -> Node * {
				Button *tick = memnew(Button);
				tick->set_name("TurnTick" + itos(p_spec.tid));
				tick->set_custom_minimum_size(Size2(0, 2));
				tick->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				tick->set_v_size_flags(Control::SIZE_EXPAND_FILL);
				tick->set_flat(true);
				tick->set_focus_mode(Control::FOCUS_NONE);
				tick->connect("pressed", callable_mp(this, &AgentDock::_scroll_to_turn).bind(p_spec.tid));
				return tick; }, [](Node *p_node, const TurnTickSpec &p_spec) {
				Button *tick = Object::cast_to<Button>(p_node);
				if (tick == nullptr) {
					return;
				}
				tick->set_tooltip_text(vformat("Turn %d · %s", p_spec.tid, p_spec.prompt));
				const Color accent(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, p_spec.latest ? 0.95f : 0.38f);
				const Color hover(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 1.0f);
				tick->add_theme_style_override("normal", _agent_stylebox(accent, kTransparent, 0, 0, 0));
				tick->add_theme_style_override("hover", _agent_stylebox(hover, kTransparent, 0, 0, 0));
				tick->add_theme_style_override("pressed", _agent_stylebox(hover, kTransparent, 0, 0, 0)); });
	chat_ui.turn_rail->set_visible(!ticks.is_empty());
}

Dictionary AgentDock::_artifact_receipt(const Dictionary &p_state, const Array &p_cards) const {
	Dictionary out;
	const String phase = String(p_state.get("phase", "idle"));
	if (phase != "done" && phase != "completed" && phase != "idle") {
		return out;
	}
	const Array resources = p_state.get("resources", Array());
	Array files;
	Vector<String> seen;
	if (resources.is_empty()) {
		// The live resource list is intentionally transient. After reopening a
		// chat, rebuild the latest run's receipt from its tool cards instead of
		// dropping the only durable evidence that files were produced.
		int last_user = -1;
		for (int i = 0; i < p_cards.size(); i++) {
			if (p_cards[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary card = p_cards[i];
			if (String(card.get("kind", "")) == "message" && String(card.get("role", "")) == "user") {
				last_user = i;
			}
		}
		for (int i = last_user + 1; i < p_cards.size(); i++) {
			if (p_cards[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary card = p_cards[i];
			if (String(card.get("kind", "")) != "tool" || String(card.get("status", "")) != "ok") {
				continue;
			}
			const String tool = String(card.get("tool", card.get("function", "")));
			const bool write_tool = tool.find("write") >= 0 || tool.find("create") >= 0 ||
					tool.find("save") >= 0 || tool.find("apply") >= 0 ||
					tool.find("mutate") >= 0 || tool.find("import") >= 0 ||
					tool.find("export") >= 0 || tool == "workspace.batch";
			if (!write_tool) {
				continue;
			}
			const Dictionary args = card.get("args", Dictionary());
			String path = String(args.get("path", ""));
			if (path.is_empty()) {
				path = String(args.get("scene_path", ""));
			}
			if (path.is_empty() && tool == "workspace.batch") {
				// Batch operations keep their outputs in an array. The receipt
				// only needs one representative destination, so use the first
				// copy/move target instead of dropping the whole run.
				for (const String &key : { String("operations"), String("ops"), String("items") }) {
					const Array operations = args.get(key, Array());
					for (int op_index = 0; op_index < operations.size(); op_index++) {
						if (operations[op_index].get_type() != Variant::DICTIONARY) {
							continue;
						}
						const Dictionary operation = operations[op_index];
						for (const String &field : { String("destination"), String("dest"), String("path"), String("target"), String("to") }) {
							const String candidate = String(operation.get(field, ""));
							if (!candidate.is_empty()) {
								path = candidate;
								break;
							}
						}
						if (!path.is_empty()) {
							break;
						}
					}
					if (!path.is_empty()) {
						break;
					}
				}
			}
			if (path.is_empty()) {
				const String patch = String(args.get("patch", ""));
				const PackedStringArray lines = patch.split("\n");
				for (int line_index = 0; line_index < lines.size(); line_index++) {
					const String line = lines[line_index].strip_edges();
					if (line.begins_with("*** Update File: ")) {
						path = line.trim_prefix("*** Update File: ").strip_edges();
						break;
					}
					if (line.begins_with("*** Add File: ")) {
						path = line.trim_prefix("*** Add File: ").strip_edges();
						break;
					}
				}
			}
			if (path.is_empty()) {
				continue;
			}
			if (!path.begins_with("res://") && !path.begins_with("user://")) {
				path = String("res://") + path.trim_prefix("./");
			}
			if (!path.begins_with("res://") || seen.has(path) || !FileAccess::exists(path)) {
				continue;
			}
			seen.push_back(path);
			Dictionary item;
			item["path"] = path;
			item["kind"] = _artifact_kind_label(path);
			item["staged"] = false;
			item["added"] = 0;
			item["removed"] = 0;
			const int64_t size = int64_t(FileAccess::get_size(path));
			if (size > 0) {
				item["size"] = String::humanize_size(uint64_t(size));
			}
			files.push_back(item);
		}
		if (files.is_empty()) {
			return out;
		}
		return _artifact_card_result(files, 0);
	}
	for (int i = 0; i < resources.size(); i++) {
		if (resources[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary resource = resources[i];
		if (String(resource.get("action", "")) != "write" || bool(resource.get("reverted", false))) {
			continue;
		}
		const String path = String(resource.get("path", ""));
		if (!path.begins_with("res://") || seen.has(path)) {
			continue;
		}
		if (chrome_ui.run_resource_baseline.has(path) &&
				int(resource.get("count", 1)) <= int(chrome_ui.run_resource_baseline[path])) {
			continue;
		}
		seen.push_back(path);
		Dictionary item;
		item["path"] = path;
		item["kind"] = _artifact_kind_label(path);
		item["staged"] = bool(resource.get("staged", false));
		item["added"] = int(resource.get("added", 0));
		item["removed"] = int(resource.get("removed", 0));
		if (!bool(item["staged"]) && bool(resource.get("after_exists", false))) {
			const int64_t size = int64_t(FileAccess::get_size(path));
			if (size > 0) {
				item["size"] = String::humanize_size(uint64_t(size));
			}
		}
		files.push_back(item);
	}
	if (files.is_empty()) {
		return out;
	}
	int staged_count = 0;
	for (int i = 0; i < files.size(); i++) {
		if (bool(Dictionary(files[i]).get("staged", false))) {
			staged_count++;
		}
	}
	// Same rule as the row below the answer: six rows, true count in the badge.
	return _artifact_card_result(files, staged_count);
}

bool AgentDock::_try_incremental_stream_update(const Array &p_cards) {
	if (chat_ui.cards == nullptr || p_cards.size() != render_ui.last_cards_count || render_ui.last_cards_count <= 0) {
		return false;
	}
	int live_start = 0;
	int live_end = 0;
	if (!_streaming_card_span(p_cards, live_start, live_end)) {
		return false;
	}
	const Array prefix = live_start > 0 ? p_cards.slice(0, live_start) : Array();
	if (_cards_fingerprint(prefix) != render_ui.last_cards_prefix_hash) {
		return false;
	}
	const Array suffix = live_end < p_cards.size() ? p_cards.slice(live_end, p_cards.size()) : Array();
	if (_cards_fingerprint(suffix) != render_ui.last_cards_suffix_hash) {
		return false;
	}
	for (int index = live_start; index < live_end; index++) {
		const Dictionary live = p_cards[index];
		const String kind = String(live.get("kind", ""));
		if (kind == "reasoning") {
			Label *body = Object::cast_to<Label>(chat_ui.cards->find_child("ThinkBody" + itos(index), true, false));
			if (body == nullptr) {
				continue;
			}
			const String think_text = String(live.get("content", ""));
			const String placeholder = String(live.get("placeholder", "")).strip_edges();
			body->set_text(think_text.strip_edges().is_empty() ? placeholder : think_text);
			Label *preview = Object::cast_to<Label>(chat_ui.cards->find_child("ThinkPreview" + itos(index), true, false));
			if (preview != nullptr) {
				String preview_body = think_text.strip_edges();
				if (preview_body.is_empty()) {
					preview_body = placeholder;
				}
				String preview_text;
				if (preview_body.length() > 72) {
					preview_text = preview_body.substr(preview_body.length() - 72);
				} else {
					preview_text = preview_body;
				}
				const int preview_limit = chat_ui.view_mode == "compact"					  ? 0
						: (chat_ui.view_mode == "detailed" || chat_ui.view_mode == "verbose") ? 200
																							  : 72;
				if (preview_limit > 0 && preview_text.length() > preview_limit) {
					preview_text = preview_text.substr(0, preview_limit) + String::utf8("…");
				}
				preview->set_text(preview_text.strip_edges());
			}
			continue;
		}
		if (kind == "message" && String(live.get("role", "")) == "assistant") {
			RichTextLabel *body = Object::cast_to<RichTextLabel>(chat_ui.cards->find_child("CardStream" + itos(index), true, false));
			if (body == nullptr) {
				body = Object::cast_to<RichTextLabel>(chat_ui.cards->find_child("CardText" + itos(index), true, false));
			}
			if (body == nullptr) {
				continue;
			}
			_render_markdown(body, String(live.get("content", "")), Array());
			body->set_meta_underline(false);
		}
	}
	return true;
}

void AgentDock::_render_cards(const Array &p_cards) {
	if (chat_ui.cards == nullptr) {
		return;
	}
	// dsh's work-details mode: verbosity is a chat-level preference, so read it
	// before deciding whether settled turns fold.
	EditorSettings *chat_view_settings = EditorSettings::get_singleton();
	if (chat_view_settings != nullptr && chat_view_settings->has_setting("agent/llm/view_mode")) {
		const String stored_view_mode = String(chat_view_settings->get_setting("agent/llm/view_mode")).strip_edges();
		if (!stored_view_mode.is_empty()) {
			chat_ui.view_mode = stored_view_mode;
		}
	}
	// Same fields the refresh guard hashes: see _cards_fingerprint.
	const String signature = String::num_uint64(_cards_fingerprint(p_cards));
	if (signature == render_ui.last_cards_signature) {
		return;
	}
	if (_try_incremental_stream_update(p_cards)) {
		render_ui.last_cards_signature = signature;
		return;
	}
	render_ui.last_cards_signature = signature;
	render_ui.last_cards_count = p_cards.size();
	int live_start = 0;
	int live_end = 0;
	if (_streaming_card_span(p_cards, live_start, live_end)) {
		render_ui.last_cards_prefix_hash = live_start > 0 ? _cards_fingerprint(p_cards.slice(0, live_start)) : uint64_t(0);
		render_ui.last_cards_suffix_hash = live_end < p_cards.size() ? _cards_fingerprint(p_cards.slice(live_end, p_cards.size())) : uint64_t(0);
	} else {
		render_ui.last_cards_prefix_hash = p_cards.size() > 1
				? _cards_fingerprint(p_cards.slice(0, p_cards.size() - 1))
				: uint64_t(0);
		render_ui.last_cards_suffix_hash = 0;
	}
	if (chat_ui.empty != nullptr) {
		chat_ui.empty->set_visible(p_cards.is_empty());
	}
	if (chat_ui.cards != nullptr) {
		chat_ui.cards->set_visible(!p_cards.is_empty() && !chat_ui.raw_visible);
	}
	if (chat_ui.cards_margin != nullptr) {
		chat_ui.cards_margin->set_visible(!p_cards.is_empty() && !chat_ui.raw_visible);
	}
	// Rebuilding every row resets the scroll range, so capture the reader's
	// position first: a streaming refresh must not move a transcript the user
	// scrolled up to read.
	int keep_scroll = 0;
	if (chat_ui.body_scroll != nullptr) {
		VScrollBar *keep_bar = chat_ui.body_scroll->get_v_scroll_bar();
		if (keep_bar != nullptr) {
			keep_scroll = int(keep_bar->get_value());
		}
	}
	const bool keep_following = chat_ui.follow_bottom;
	// Children are trimmed later, once the reusable leading prefix is known.
	// dsh ui-deliverables closes the answer with one scannable row of the files
	// this turn produced, separate from the receipt card. The declaration rides
	// each tool card (intent + locations), so a read, a delete and a failed call
	// contribute nothing, and a file written and then edited is one entry.
	Array produced_paths;
	Vector<String> produced_seen;
	for (int i = 0; i < p_cards.size(); i++) {
		if (p_cards[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary card = p_cards[i];
		if (String(card.get("kind", "")) != "tool" || String(card.get("intent", "")) != "edit" ||
				String(card.get("status", "")) != "ok") {
			continue;
		}
		const Array locations = card.get("locations", Array());
		for (int location_index = 0; location_index < locations.size(); location_index++) {
			const String path = String(locations[location_index]);
			if (path.is_empty() || produced_seen.has(path) || !FileAccess::exists(path)) {
				continue;
			}
			produced_seen.push_back(path);
			produced_paths.push_back(path);
		}
	}
	// Transcripts written before the declaration existed carry no intent or
	// locations. Rebuilding a receipt from the artifact card keeps those turns
	// readable instead of dropping the only evidence that files were produced.
	// dsh resolves a mention inside one turn's closing answer against that turn
	// only, so a token cannot open a file a different turn wrote. A user card
	// opens the group here.
	HashMap<int, Array> turn_produced;
	HashMap<int, bool> turn_tool_activity;
	{
		int turn = 0;
		for (int i = 0; i < p_cards.size(); i++) {
			if (p_cards[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary card = p_cards[i];
			const String kind = String(card.get("kind", ""));
			if (kind == "message" && String(card.get("role", "")) == "user") {
				turn++;
				continue;
			}
			if (kind == "tool") {
				turn_tool_activity[turn] = true;
			}
			if (kind != "tool" || String(card.get("intent", "")) != "edit" ||
					String(card.get("status", "")) != "ok") {
				continue;
			}
			const Array locations = card.get("locations", Array());
			if (locations.is_empty()) {
				continue;
			}
			Array &bucket = turn_produced[turn];
			for (int location_index = 0; location_index < locations.size(); location_index++) {
				const String path = String(locations[location_index]);
				if (!path.is_empty() && !bucket.has(path) && FileAccess::exists(path)) {
					bucket.push_back(path);
				}
			}
		}
	}
	Array receipt_paths;
	// Pre-collected over all cards so the list stays complete when the card that
	// declared the files is a reused node that is not rebuilt this pass.
	for (int i = 0; i < p_cards.size(); i++) {
		if (p_cards[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary artifact_card = p_cards[i];
		if (String(artifact_card.get("kind", "")) != "artifacts") {
			continue;
		}
		const Array artifact_files = artifact_card.get("files", Array());
		for (int f = 0; f < artifact_files.size(); f++) {
			if (artifact_files[f].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const String artifact_path = String(Dictionary(artifact_files[f]).get("path", ""));
			if (!artifact_path.is_empty() && !receipt_paths.has(artifact_path)) {
				receipt_paths.push_back(artifact_path);
			}
		}
	}
	int render_turn = 0;
	// dsh folds settled turns: the live turn stays open, older ones sit behind
	// one summary row unless the view mode is verbose or the reader opened it.
	const bool fold_turns = chat_ui.view_mode != "verbose";
	Dictionary turn_stats;
	int max_turn_id = 0;
	for (int t = 0; t < p_cards.size(); t++) {
		if (p_cards[t].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary turn_card = p_cards[t];
		const int tid = int(turn_card.get("turn_id", 0));
		if (tid <= 0) {
			continue;
		}
		max_turn_id = MAX(max_turn_id, tid);
		Dictionary stats = turn_stats.has(tid) ? Dictionary(turn_stats[tid]) : Dictionary();
		// The prompt opens the turn; counting it as a step would report
		// "4 steps" for a run the model finished in 3.
		if (String(turn_card.get("role", "")) != "user") {
			stats["steps"] = int(stats.get("steps", 0)) + 1;
		} else if (!stats.has("prompt")) {
			// A folded turn is skimmed, so its header carries the ask, not just
			// numbers: "Turn 2 · "lock the camera" · 3 steps".
			const String prompt = String(turn_card.get("content", "")).replace("\n", " ").strip_edges();
			if (!prompt.is_empty()) {
				stats["prompt"] = _shorten(prompt, 26);
			}
		}
		// The settled header also carries the turn's wall time and a one-click
		// copy of what the turn said, the way dsh's turn footer does.
		const String card_kind = String(turn_card.get("kind", ""));
		const String card_role = String(turn_card.get("role", ""));
		const String card_content = String(turn_card.get("content", ""));
		if (card_role == "user" && !card_content.is_empty()) {
			const String prior = String(stats.get("copy", ""));
			stats["copy"] = prior.is_empty() ? card_content : prior + "\n\n" + card_content;
		} else if (card_kind == "message" && card_role == "assistant" && !card_content.is_empty()) {
			const String prior = String(stats.get("copy", ""));
			stats["copy"] = prior.is_empty() ? card_content : prior + "\n\n" + card_content;
		}
		const double card_time = double(turn_card.get("unix_time", 0.0));
		if (card_time > 0.0) {
			if (card_role == "user" && !stats.has("started")) {
				stats["started"] = card_time;
			}
			stats["ended"] = MAX(double(stats.get("ended", 0.0)), card_time);
		}
		if (String(turn_card.get("kind", "")) == "tool") {
			stats["tools"] = int(stats.get("tools", 0)) + 1;
		}
		stats["tokens"] = int(stats.get("tokens", 0)) + int(Dictionary(turn_card.get("usage", Dictionary())).get("total", 0));
		if (String(turn_card.get("status", "")) == "failed" || String(turn_card.get("kind", "")) == "error") {
			stats["failed"] = true;
		}
		if (bool(turn_card.get("interrupted", false))) {
			stats["stopped"] = true;
		}
		turn_stats[tid] = stats;
	}
	int folded_turn = 0;
	bool turn_open = true;
	HashMap<int, bool> anchored_turns;
	int last_assistant_card_index = -1;
	for (int t = 0; t < p_cards.size(); t++) {
		if (p_cards[t].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary candidate = p_cards[t];
		if (String(candidate.get("kind", "")) == "message" &&
				String(candidate.get("role", "")) == "assistant" &&
				!String(candidate.get("content", "")).strip_edges().is_empty()) {
			last_assistant_card_index = t;
		}
	}
	// ---- Keyed card reuse --------------------------------------------------
	// Each card index owns the children it emitted last pass. When the leading
	// cards and the render-wide context (view mode, fold stats, expanded rows,
	// locale, theme, width) are unchanged, those nodes are kept and only the
	// changed tail is rebuilt instead of tearing down the whole transcript.
	const int render_width = (chat_ui.body_scroll != nullptr && chat_ui.body_scroll->get_size().x > 100)
			? int(chat_ui.body_scroll->get_size().x)
			: 520;
	Dictionary tool_activity_dict;
	{
		Vector<int> activity_keys;
		for (const KeyValue<int, bool> &E : turn_tool_activity) {
			activity_keys.push_back(E.key);
		}
		activity_keys.sort();
		for (int k = 0; k < activity_keys.size(); k++) {
			tool_activity_dict[activity_keys[k]] = turn_tool_activity[activity_keys[k]];
		}
	}
	Dictionary produced_dict;
	{
		Vector<int> produced_keys;
		for (const KeyValue<int, Array> &E : turn_produced) {
			produced_keys.push_back(E.key);
		}
		produced_keys.sort();
		for (int k = 0; k < produced_keys.size(); k++) {
			produced_dict[produced_keys[k]] = turn_produced[produced_keys[k]];
		}
	}
	const String render_global_token = chat_ui.view_mode + "|" + (fold_turns ? "f1" : "f0") + "|" +
			String(TranslationServer::get_singleton()->get_locale()) + "|" +
			String(EditorAtmosphere::current_style()) + "|" + itos(chrome_ui.ui_theme_id) + "|" + itos(render_width) + "|" +
			JSON::stringify(chat_ui.expanded_cards) + "|" + JSON::stringify(turn_stats) + "|" +
			JSON::stringify(tool_activity_dict) + "|" + JSON::stringify(produced_dict) + "|" + itos(max_turn_id);
	Array current_sigs;
	current_sigs.resize(p_cards.size());
	for (int i = 0; i < p_cards.size(); i++) {
		current_sigs[i] = p_cards[i].get_type() == Variant::DICTIONARY ? JSON::stringify(p_cards[i]) : String();
	}
	const Array prev_sigs = chat_ui.cards->get_meta("render_card_sigs", Array());
	const Array prev_children = chat_ui.cards->get_meta("render_card_children", Array());
	const Array prev_mentions = chat_ui.cards->get_meta("render_card_mentions", Array());
	const Array prev_mention_targets = chat_ui.cards->get_meta("render_mention_targets", Array());
	const String prev_token = String(chat_ui.cards->get_meta("render_global_token", String()));
	const int prev_extra = int(chat_ui.cards->get_meta("render_extra_children", 0));
	int reuse_limit = 0;
	if (prev_token == render_global_token) {
		int prev_total = prev_extra;
		for (int i = 0; i < prev_children.size(); i++) {
			prev_total += int(prev_children[i]);
		}
		// Only trust the cached bookkeeping while the tree still matches it
		// (another path may have cleared or appended to chat_cards).
		if (prev_total == chat_ui.cards->get_child_count()) {
			while (reuse_limit < p_cards.size() && reuse_limit < prev_sigs.size() &&
					reuse_limit < prev_children.size() && reuse_limit < prev_mentions.size() &&
					String(prev_sigs[reuse_limit]) == String(current_sigs[reuse_limit])) {
				reuse_limit++;
			}
		}
	}
	// A contiguous run of tool cards renders as one group, so the reuse
	// boundary must not fall inside such a run.
	while (reuse_limit > 0 && reuse_limit < p_cards.size() &&
			p_cards[reuse_limit].get_type() == Variant::DICTIONARY &&
			String(Dictionary(p_cards[reuse_limit]).get("kind", "")) == "tool" &&
			p_cards[reuse_limit - 1].get_type() == Variant::DICTIONARY &&
			String(Dictionary(p_cards[reuse_limit - 1]).get("kind", "")) == "tool") {
		reuse_limit--;
	}
	int reuse_child_cutoff = 0;
	int reuse_mention_count = 0;
	for (int i = 0; i < reuse_limit; i++) {
		reuse_child_cutoff += int(prev_children[i]);
		reuse_mention_count += int(prev_mentions[i]);
	}
	while (chat_ui.cards->get_child_count() > reuse_child_cutoff) {
		Node *child = chat_ui.cards->get_child(chat_ui.cards->get_child_count() - 1);
		chat_ui.cards->remove_child(child);
		child->queue_free();
	}
	artifact_ui.receipt_card = nullptr;
	chat_ui.mention_targets.clear();
	if (reuse_limit > 0) {
		const int kept_mentions = MIN(reuse_mention_count, prev_mention_targets.size());
		for (int i = 0; i < kept_mentions; i++) {
			chat_ui.mention_targets.push_back(String(prev_mention_targets[i]));
		}
	}
	Vector<int> card_child_starts;
	card_child_starts.resize(p_cards.size());
	card_child_starts.fill(-1);
	Vector<int> card_mention_starts;
	card_mention_starts.resize(p_cards.size());
	card_mention_starts.fill(-1);

	for (int i = 0; i < p_cards.size(); i++) {
		if (p_cards[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary card = p_cards[i];
		const int card_turn = int(card.get("turn_id", 0));
		const String kind = String(card.get("kind", "message"));
		const String role = String(card.get("role", ""));
		card_child_starts.write[i] = chat_ui.cards->get_child_count();
		card_mention_starts.write[i] = chat_ui.mention_targets.size();
		const bool skip_build = i < reuse_limit;
		if (fold_turns && card_turn > 0 && card_turn < max_turn_id) {
			const Dictionary stats = turn_stats.has(card_turn) ? Dictionary(turn_stats[card_turn]) : Dictionary();
			// dsh keeps failed and stopped turns open: the failure is part of the
			// answer, and a header cannot summarize a run that did not finish.
			if (!bool(stats.get("failed", false)) && !bool(stats.get("stopped", false))) {
				if (card_turn != folded_turn) {
					folded_turn = card_turn;
					const String turn_key = vformat("turn:%d", card_turn);
					turn_open = chat_ui.expanded_cards.has(turn_key) && bool(chat_ui.expanded_cards[turn_key]);
					if (!skip_build) {
						_add_turn_anchor(card_turn);
					}
					anchored_turns[card_turn] = true;
					if (!skip_build) {
						_render_turn_row(card_turn, stats, turn_open, i);
					}
				}
				// dsh folds the process, not the replies: the stage answers stay
				// in the transcript so the reader can follow what the run reported
				// without opening the turn.
				if (!turn_open && (kind == "tool" || kind == "tool_group" || kind == "reasoning")) {
					continue;
				}
			}
		}
		if (card_turn > 0 && !anchored_turns.has(card_turn)) {
			if (!skip_build) {
				_add_turn_anchor(card_turn);
			}
			anchored_turns[card_turn] = true;
		}
		const String status = String(card.get("status", "info"));
		const String card_title = String(card.get("title", ""));
		String content = String(card.get("content", ""));
		const Dictionary args = card.get("args", Dictionary());
		const String call_id = String(card.get("call_id", ""));
		const bool collapsed = bool(card.get("collapsed", false));
		if (kind == "message" && role == "user") {
			render_turn++;
		}
		if (skip_build) {
			if (kind == "tool") {
				int skip_group = 1;
				while (i + skip_group < p_cards.size() && p_cards[i + skip_group].get_type() == Variant::DICTIONARY &&
						String(Dictionary(p_cards[i + skip_group]).get("kind", "")) == "tool") {
					skip_group++;
				}
				i += skip_group - 1;
			}
			continue;
		}
		if (kind == "queued") {
			const int queue_index = int(card.get("queue_index", 0));
			PanelContainer *queued_row = memnew(PanelContainer);
			queued_row->set_name("QueuedRow" + itos(queue_index));
			queued_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			Ref<StyleBoxFlat> queued_style = _agent_stylebox_unique(_agent_tinted_surface(kAgentAmber, 0.05f),
					Color(kAgentAmber.r, kAgentAmber.g, kAgentAmber.b, 0.28f), 6, 7, 1);
			queued_style->set_border_width(SIDE_LEFT, 3);
			queued_row->add_theme_style_override("panel", queued_style);
			chat_ui.cards->add_child(queued_row);

			HBoxContainer *queued_box = memnew(HBoxContainer);
			queued_box->set_theme_type_variation(ui_theme_variants::gap_variation(6));
			queued_row->add_child(queued_box);

			Label *queued_mark = memnew(Label);
			queued_mark->set_text(String::utf8("◷"));
			queued_mark->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
			queued_mark->add_theme_color_override("font_color", kAgentAmber);
			queued_box->add_child(queued_mark);

			Label *queued_text = memnew(Label);
			queued_text->set_name("QueuedText" + itos(queue_index));
			queued_text->set_text(vformat("%s%s%s", String(card.get("queue_label", TTR("Queued"))), String::utf8(" · "), String(card.get("summary", ""))));
			queued_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			queued_text->set_clip_text(true);
			queued_text->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			queued_text->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
			queued_box->add_child(queued_text);

			Button *queued_edit = memnew(Button);
			queued_edit->set_name("QueuedEdit" + itos(queue_index));
			queued_edit->set_text(TTR("Edit"));
			queued_edit->set_flat(true);
			queued_edit->set_focus_mode(Control::FOCUS_ALL);
			queued_edit->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
			queued_edit->add_theme_color_override("font_hover_color", kAgentText);
			queued_edit->set_visible(!bool(card.get("has_attachments", false)));
			queued_edit->connect("pressed", callable_mp(this, &AgentDock::_edit_queued).bind(queue_index));
			queued_box->add_child(queued_edit);

			Button *queued_cancel = memnew(Button);
			queued_cancel->set_name("QueuedCancel" + itos(queue_index));
			queued_cancel->set_text(TTR("Cancel"));
			queued_cancel->set_flat(true);
			queued_cancel->set_focus_mode(Control::FOCUS_ALL);
			queued_cancel->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
			queued_cancel->add_theme_color_override("font_hover_color", kAgentRed);
			queued_cancel->connect("pressed", callable_mp(this, &AgentDock::_cancel_queued).bind(queue_index));
			queued_box->add_child(queued_cancel);
			continue;
		}
		if (kind == "context") {
			// A quiet process row, like dsh's context-injection row: the history
			// compaction happened, it is not an error, and it stays out of the
			// answer path.
			HBoxContainer *context_row = memnew(HBoxContainer);
			context_row->set_name(kContextRow);
			context_row->set_theme_type_variation(ui_theme_variants::gap_variation(5));
			chat_ui.cards->add_child(context_row);

			Label *context_mark = memnew(Label);
			context_mark->set_text(String::utf8("▤"));
			context_mark->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
			context_mark->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			context_row->add_child(context_mark);

			Label *context_text = memnew(Label);
			context_text->set_name(kContextRowText);
			context_text->set_text(String(card.get("summary", "")));
			context_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			context_text->set_clip_text(true);
			context_text->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			context_text->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
			context_row->add_child(context_text);
			continue;
		}
		if (kind == "artifacts") {
			PanelContainer *artifact_panel = memnew(PanelContainer);
			artifact_panel->set_name(kArtifactReceipt);
			artifact_panel->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			Ref<StyleBoxFlat> artifact_style = _agent_stylebox_unique(
					_agent_tinted_surface(kAgentAccent, 0.045f),
					Color(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 0.22f), 6, 9, 1);
			artifact_style->set_border_width(SIDE_LEFT, 3);
			artifact_panel->add_theme_style_override("panel", artifact_style);
			artifact_panel->set_tooltip_text(TTR("Files written by this run. Open scenes/scripts/text in the editor, preview images here, or reveal any resource in the FileSystem panel."));
			chat_ui.cards->add_child(artifact_panel);
			artifact_ui.receipt_card = artifact_panel;

			VBoxContainer *artifact_box = memnew(VBoxContainer);
			artifact_box->set_theme_type_variation(ui_theme_variants::gap_variation(3));
			artifact_panel->add_child(artifact_box);

			HBoxContainer *artifact_head = memnew(HBoxContainer);
			artifact_head->set_theme_type_variation(ui_theme_variants::gap_variation(7));
			artifact_box->add_child(artifact_head);

			Label *artifact_mark = memnew(Label);
			artifact_mark->set_text(String::utf8("◆"));
			artifact_mark->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
			artifact_mark->add_theme_color_override("font_color", Color(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 0.92f));
			artifact_mark->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			artifact_head->add_child(artifact_mark);

			Label *artifact_title = memnew(Label);
			artifact_title->set_text(String(card.get("title", TTR("Artifacts from this run"))));
			artifact_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			artifact_title->set_clip_text(true);
			artifact_title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			artifact_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 14));
			artifact_head->add_child(artifact_title);

			PanelContainer *artifact_summary_badge = memnew(PanelContainer);
			artifact_summary_badge->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			artifact_summary_badge->set_custom_minimum_size(Size2(108, 0));
			artifact_summary_badge->add_theme_style_override("panel",
					_agent_stylebox(Color(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 0.10f),
							Color(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 0.24f), 9, 5, 1));
			Label *artifact_summary = memnew(Label);
			artifact_summary->set_text(String(card.get("summary", "")));
			artifact_summary->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
			artifact_summary->set_clip_text(true);
			artifact_summary->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
			artifact_summary->add_theme_color_override("font_color", Color(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 0.94f));
			artifact_summary_badge->add_child(artifact_summary);
			artifact_head->add_child(artifact_summary_badge);

			const Array files = card.get("files", Array());
			for (int f = 0; f < files.size(); f++) {
				if (files[f].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary file = files[f];
				const String path = String(file.get("path", ""));
				if (!path.is_empty() && !receipt_paths.has(path)) {
					receipt_paths.push_back(path);
				}
				HBoxContainer *file_row = memnew(HBoxContainer);
				file_row->set_theme_type_variation(ui_theme_variants::gap_variation(7));
				artifact_box->add_child(file_row);

				PanelContainer *kind = _make_artifact_badge(path);
				file_row->add_child(kind);

				VBoxContainer *file_copy = memnew(VBoxContainer);
				file_copy->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				file_copy->set_theme_type_variation(ui_theme_variants::gap_variation(0));
				file_row->add_child(file_copy);

				Label *path_label = memnew(Label);
				path_label->set_text(path.get_file());
				path_label->set_tooltip_text(path);
				path_label->set_clip_text(true);
				path_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				path_label->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
				path_label->add_theme_color_override("font_color", Color(1, 1, 1, 0.90f));
				file_copy->add_child(path_label);

				Label *dir_label = memnew(Label);
				const String directory = path.get_base_dir().trim_prefix("res://");
				dir_label->set_text(directory.is_empty() ? String("res://") : directory);
				dir_label->set_tooltip_text(path.get_base_dir());
				dir_label->set_clip_text(true);
				dir_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				dir_label->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
				dir_label->add_theme_color_override("font_color", Color(kAgentMuted.r, kAgentMuted.g, kAgentMuted.b, 0.78f));
				file_copy->add_child(dir_label);

				String detail;
				if (bool(file.get("staged", false))) {
					detail = TTR("waiting for review");
				} else {
					const int added = int(file.get("added", 0));
					const int removed = int(file.get("removed", 0));
					if (added > 0 || removed > 0) {
						detail = vformat(String::utf8("+%d −%d"), added, removed);
					} else {
						detail = String(file.get("size", ""));
					}
				}
				if (!detail.is_empty()) {
					Label *detail_label = memnew(Label);
					detail_label->set_text(detail);
					detail_label->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
					detail_label->add_theme_color_override("font_color",
							bool(file.get("staged", false)) ? kAgentAmber : kAgentMuted);
					file_row->add_child(detail_label);
				}

				Button *open = memnew(Button);
				open->set_text(TTR("Open"));
				open->set_flat(true);
				open->set_focus_mode(Control::FOCUS_ALL);
				open->set_tooltip_text(TTR("Open scenes, scripts, and text files in the editor; preview images in this panel"));
				open->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
				open->add_theme_color_override("font_color", kInfoBluePaleAlt);
				open->set_custom_minimum_size(Size2(34, 0));
				open->connect("pressed", callable_mp(this, &AgentDock::_open_artifact).bind(path));
				file_row->add_child(open);

				Button *reveal = memnew(Button);
				reveal->set_text(TTR("Reveal"));
				reveal->set_flat(true);
				reveal->set_focus_mode(Control::FOCUS_ALL);
				reveal->set_tooltip_text(TTR("Reveal this file in the FileSystem panel"));
				reveal->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
				reveal->set_custom_minimum_size(Size2(34, 0));
				reveal->connect("pressed", callable_mp(this, &AgentDock::_reveal_artifact).bind(path));
				file_row->add_child(reveal);

				if (f + 1 < files.size()) {
					ColorRect *divider = memnew(ColorRect);
					divider->set_custom_minimum_size(Size2(0, 1));
					divider->set_color(kWashA055);
					divider->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
					artifact_box->add_child(divider);
				}
			}
			continue;
		}
		if (kind == "team") {
			PanelContainer *team_panel = memnew(PanelContainer);
			team_panel->set_name(kTeamActivity);
			team_panel->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			Color team_bg = _agent_tinted_surface(kAgentPurple, 0.08f);
			Color team_border = Color(0.28f, 0.24f, 0.42f);
			const String team_style_id = EditorAtmosphere::current_style();
			if (team_style_id != "graphite") {
				const EditorAtmosphere::Palette team_palette = EditorAtmosphere::get_palette(team_style_id);
				team_bg = team_palette.surface_alt.lerp(team_palette.accent, 0.10f);
				team_bg.a = 0.74f;
				team_border = Color(team_palette.accent.r, team_palette.accent.g, team_palette.accent.b, 0.32f);
			}
			Ref<StyleBoxFlat> team_style = _agent_stylebox_unique(
					team_bg, team_border, 6, 7, 1);
			team_style->set_border_width(SIDE_LEFT, 3);
			team_panel->add_theme_style_override("panel", team_style);
			team_panel->set_tooltip_text(TTR("Sub-agents dispatched by the main agent; running, queued, and recently finished appear here"));
			chat_ui.cards->add_child(team_panel);

			VBoxContainer *team_box = memnew(VBoxContainer);
			team_box->set_theme_type_variation(ui_theme_variants::gap_variation(2));
			team_panel->add_child(team_box);

			HBoxContainer *team_head = memnew(HBoxContainer);
			team_head->set_theme_type_variation(ui_theme_variants::gap_variation(6));
			team_box->add_child(team_head);

			Label *team_title = memnew(Label);
			team_title->set_name(kTeamActivityTitle);
			team_title->set_text(card_title.is_empty() ? TTR("Team Activity") : card_title);
			team_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 14));
			team_head->add_child(team_title);

			Label *team_summary = memnew(Label);
			team_summary->set_name(kTeamActivitySummary);
			team_summary->set_text(String(card.get("summary", "")));
			team_summary->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			team_summary->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
			team_summary->add_theme_color_override("font_color",
					status == "failed" ? kAgentRed : status == "running" ? kAgentAmber
																		 : kAgentMuted);
			team_head->add_child(team_summary);

			Label *team_marker = memnew(Label);
			team_marker->set_text(status == "failed" ? TTR("Needs Attention")
							: status == "running"	 ? TTR("In Progress")
													 : TTR("Finished"));
			team_marker->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
			team_marker->add_theme_color_override("font_color",
					status == "failed" ? kAgentRed : status == "running" ? kAgentAmber
																		 : kAgentGreen);
			team_head->add_child(team_marker);

			const Array members = card.get("members", Array());
			const int member_limit = MIN(members.size(), 8);
			for (int m = 0; m < member_limit; m++) {
				if (members[m].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary member = members[m];
				const String member_status = String(member.get("status", ""));
				const String team_key = String(member.get("key", "team:row:" + itos(m)));
				const bool team_expanded = chat_ui.expanded_cards.has(team_key) && bool(chat_ui.expanded_cards[team_key]);
				const int steps = int(member.get("steps", 0));
				const int max_steps = int(member.get("max_steps", 0));
				const int tool_calls = int(member.get("tool_call_count", 0));
				const int elapsed_ms = int(member.get("elapsed_ms", 0));
				const bool pending = !Dictionary(member.get("pending_write", Dictionary())).is_empty();
				String state_text;
				Color state_color = kAgentMuted;
				if (pending) {
					state_text = "Pending approval";
					state_color = kAgentAmber;
				} else if (member_status == "running") {
					state_text = TTR("{v}/{v1} steps").format(Dictionary({ { "v", steps }, { "v1", max_steps } }));
					state_color = kAgentAccent;
				} else if (member_status == "queued") {
					state_text = TTR("Queued");
					state_color = kInfoBlue;
				} else if (member_status == "done") {
					state_text = elapsed_ms >= 100
							? TTR("Done {v}s").format(Dictionary({ { "v", String::num(double(elapsed_ms) / 1000.0, 1) } }))
							: TTR("Done");
					state_color = kOkGreen;
				} else if (member_status == "failed" || member_status == "timeout") {
					state_text = _status_label(member_status);
					state_color = kAgentRed;
				} else if (member_status == "cancelled") {
					state_text = TTR("Cancelled");
				} else if (member_status == "interrupted") {
					state_text = TTR("Interrupted");
					state_color = kAgentAmber;
				} else {
					state_text = _status_label(member_status);
				}

				String detail = String(member.get("task", "")).strip_edges().replace("\n", " ");
				const String member_text = String(member.get("text", "")).strip_edges();
				if (member_status == "done" && !member_text.is_empty()) {
					detail = _first_content_line(member_text);
				} else {
					detail = _team_task_tail(String(member.get("task", ""))).replace("\n", " ");
				}
				if (detail.length() > 54) {
					detail = detail.substr(0, 54) + TTR("...");
				}
				if (detail.is_empty()) {
					detail = String(member.get("text", "")).strip_edges().replace("\n", " ");
					if (detail.length() > 54) {
						detail = detail.substr(0, 54) + TTR("...");
					}
				}

				HBoxContainer *team_row = memnew(HBoxContainer);
				team_row->set_name("TeamActivityRow" + itos(m));
				team_row->set_theme_type_variation(ui_theme_variants::gap_variation(4));
				team_row->set_custom_minimum_size(Size2(0, 24));
				team_row->set_mouse_filter(Control::MOUSE_FILTER_STOP);
				team_row->set_default_cursor_shape(Control::CURSOR_POINTING_HAND);
				team_row->set_tooltip_text(TTR("{role} | {state}\nClick to view sub-agent details\nTask: {task}\nSteps {steps}/{max_steps} | tools {tool_calls} | {seconds} s").format(Dictionary({ { "role", String(member.get("role_label", "")) }, { "state", state_text }, { "task", String(member.get("task", "")) }, { "steps", steps }, { "max_steps", max_steps }, { "tool_calls", tool_calls }, { "seconds", String::num(double(elapsed_ms) / 1000.0, 1) } })));
				team_row->connect("gui_input", callable_mp(this, &AgentDock::_on_team_activity_input).bind(team_key));
				team_box->add_child(team_row);

				Label *team_dot = memnew(Label);
				team_dot->set_text(String::utf8("●"));
				team_dot->set_theme_type_variation(ui_theme_variants::font_size_variation(10));
				team_dot->add_theme_color_override("font_color", state_color);
				team_row->add_child(team_dot);

				Label *team_role = memnew(Label);
				team_role->set_name(kTeamActivityRole);
				team_role->set_text(String(member.get("role_label", "")));
				team_role->set_custom_minimum_size(Size2(58, 0));
				team_role->set_clip_text(true);
				team_role->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				team_role->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 12));
				team_row->add_child(team_role);

				Label *team_state = memnew(Label);
				team_state->set_name(kTeamActivityState);
				team_state->set_text(state_text);
				team_state->set_custom_minimum_size(Size2(74, 0));
				team_state->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
				team_state->add_theme_color_override("font_color", state_color);
				team_row->add_child(team_state);

				Label *team_task = memnew(Label);
				team_task->set_name(kTeamActivityTask);
				team_task->set_text(detail);
				team_task->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				team_task->set_clip_text(true);
				team_task->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				team_task->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
				team_row->add_child(team_task);

				Button *team_open = memnew(Button);
				team_open->set_name(kTeamActivityOpen);
				team_open->set_text(team_expanded ? "Collapse" : TTR("Details"));
				team_open->set_flat(true);
				team_open->set_focus_mode(Control::FOCUS_ALL);
				team_open->set_custom_minimum_size(Size2(34, 0));
				team_open->set_tooltip_text(team_expanded ? TTR("Collapse this sub-agent's details") : TTR("Expand this sub-agent's task and result"));
				team_open->connect("pressed", callable_mp(this, &AgentDock::_toggle_card_expanded).bind(team_key));
				team_row->add_child(team_open);

				if (team_expanded) {
					PanelContainer *detail_panel = memnew(PanelContainer);
					detail_panel->set_name(kTeamMemberDetail);
					detail_panel->set_h_size_flags(Control::SIZE_EXPAND_FILL);
					Ref<StyleBoxFlat> detail_style = _agent_stylebox_unique(
							_agent_tinted_surface(kAgentAccent, 0.06f), Color(0.18f, 0.24f, 0.32f), 5, 7, 1);
					detail_style->set_border_width(SIDE_LEFT, 2);
					detail_panel->add_theme_style_override("panel", detail_style);
					team_box->add_child(detail_panel);

					VBoxContainer *detail_box = memnew(VBoxContainer);
					detail_box->set_theme_type_variation(ui_theme_variants::gap_variation(3));
					detail_panel->add_child(detail_box);

					HBoxContainer *detail_head = memnew(HBoxContainer);
					detail_head->set_theme_type_variation(ui_theme_variants::gap_variation(5));
					detail_box->add_child(detail_head);

					Label *detail_title = memnew(Label);
					detail_title->set_name(kTeamMemberDetailTitle);
					detail_title->set_text(TTR("Sub-agent | {v}").format(Dictionary({ { "v", String(member.get("role_label", "")) } })));
					detail_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
					detail_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 13));
					detail_head->add_child(detail_title);

					Label *detail_state = memnew(Label);
					detail_state->set_text(state_text);
					detail_state->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
					detail_state->add_theme_color_override("font_color", state_color);
					detail_head->add_child(detail_state);

					Button *detail_close = memnew(Button);
					detail_close->set_name(kTeamMemberClose);
					detail_close->set_text(TTR("Close"));
					detail_close->set_flat(true);
					detail_close->set_focus_mode(Control::FOCUS_ALL);
					detail_close->set_tooltip_text(TTR("Collapse this sub-agent's details"));
					detail_close->connect("pressed", callable_mp(this, &AgentDock::_toggle_card_expanded).bind(team_key));
					detail_head->add_child(detail_close);

					const String full_task = _team_task_tail(String(member.get("task", ""))).strip_edges();
					Label *task_caption = memnew(Label);
					task_caption->set_text(TTR("Task"));
					task_caption->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
					detail_box->add_child(task_caption);

					Label *task_text = memnew(Label);
					task_text->set_name(kTeamMemberTask);
					task_text->set_text(full_task.is_empty() ? TTR("(no task text)") : _shorten(full_task, 900));
					task_text->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
					task_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
					task_text->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 13));
					detail_box->add_child(task_text);

					Label *result_caption = memnew(Label);
					result_caption->set_text(TTR("Result"));
					result_caption->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
					detail_box->add_child(result_caption);

					const String full_text = String(member.get("text", "")).strip_edges();
					String result = full_text;
					if (result.is_empty()) {
						result = member_status == "running" ? TTR("Still running; the result appears when it finishes.")
								: member_status == "queued" ? TTR("Queued; not started yet.")
															: TTR("(no result yet)");
					}
					Label *result_text = memnew(Label);
					result_text->set_name(kTeamMemberResult);
					result_text->set_text(_shorten(result, 1600));
					result_text->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
					result_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
					result_text->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
					result_text->add_theme_color_override("font_color",
							member_status == "failed" || member_status == "timeout" ? kFailRedPale : kAgentText);
					detail_box->add_child(result_text);

					const String write_label = bool(member.get("write_enabled", false))
							? TTR("Write Access")
							: TTR("Read-only");
					Label *stats = memnew(Label);
					stats->set_name(kTeamMemberStats);
					stats->set_text(TTR("{write_label} | {steps}/{max_steps} steps | {tool_calls} tools | {seconds} s").format(Dictionary({ { "write_label", write_label }, { "steps", steps }, { "max_steps", max_steps }, { "tool_calls", tool_calls }, { "seconds", String::num(double(elapsed_ms) / 1000.0, 1) } })));
					stats->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
					detail_box->add_child(stats);

					const Array recent_tools = member.get("recent_tools", Array());
					const int tool_total = recent_tools.size();
					const int tool_limit = MIN(5, tool_total);
					Label *tools_caption = memnew(Label);
					tools_caption->set_text(tool_total == 0
									? TTR("Recent Tools")
									: tool_total > tool_limit
									? TTR("Recent Tools (latest {tool_limit} of {tool_total})").format(Dictionary({ { "tool_limit", tool_limit }, { "tool_total", tool_total } }))
									: TTR("Recent Tools ({v})").format(Dictionary({ { "v", tool_total } })));
					tools_caption->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
					detail_box->add_child(tools_caption);

					VBoxContainer *tools_box = memnew(VBoxContainer);
					tools_box->set_name(kTeamMemberTools);
					tools_box->set_theme_type_variation(ui_theme_variants::gap_variation(1));
					detail_box->add_child(tools_box);
					if (tool_total == 0) {
						Label *empty_tools = memnew(Label);
						empty_tools->set_name(kTeamMemberToolsEmpty);
						empty_tools->set_text(member_status == "running" ? TTR("No tools called yet.")
										: member_status == "queued"		 ? TTR("Queued; no tools called yet.")
																		 : TTR("No tool calls."));
						empty_tools->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
						tools_box->add_child(empty_tools);
					} else {
						for (int t = tool_total - tool_limit; t < tool_total; t++) {
							if (recent_tools[t].get_type() != Variant::DICTIONARY) {
								continue;
							}
							const Dictionary tool = recent_tools[t];
							const bool tool_ok = bool(tool.get("ok", false));
							const String tool_name = String(tool.get("name", "tool"));
							const String tool_code = String(tool.get("code", ""));
							const String tool_message = String(tool.get("message", ""));
							const int tool_ms = int(tool.get("ms", 0));
							HBoxContainer *tool_row = memnew(HBoxContainer);
							tool_row->set_name(kTeamMemberToolRow);
							tool_row->set_theme_type_variation(ui_theme_variants::gap_variation(4));
							tool_row->set_custom_minimum_size(Size2(0, 14));
							String tool_tip = vformat(String::utf8("%s · %s · %d ms"),
									tool_name, tool_ok ? TTR("Success") : TTR("Failed"), tool_ms);
							if (!tool_code.is_empty() && tool_code != "ok") {
								tool_tip += TTR("\nError code: ") + tool_code;
							}
							if (!tool_message.is_empty()) {
								tool_tip += String::utf8("\n") + _shorten(tool_message, 300);
							}
							tool_row->set_tooltip_text(tool_tip);
							tools_box->add_child(tool_row);

							Label *tool_dot = memnew(Label);
							tool_dot->set_name(kTeamMemberToolState);
							tool_dot->set_text(String::utf8("●"));
							tool_dot->set_theme_type_variation(ui_theme_variants::font_size_variation(9));
							tool_dot->add_theme_color_override("font_color", tool_ok ? kOkGreen : kAgentRed);
							tool_row->add_child(tool_dot);

							Label *tool_label = memnew(Label);
							tool_label->set_name(kTeamMemberToolName);
							tool_label->set_text(tool_name);
							tool_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
							tool_label->set_clip_text(true);
							tool_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
							tool_label->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
							tool_label->add_theme_color_override("font_color", tool_ok ? kAgentText : kFailRedPale);
							tool_row->add_child(tool_label);

							Label *tool_meta = memnew(Label);
							tool_meta->set_name(kTeamMemberToolMeta);
							tool_meta->set_text(tool_ms > 0 ? vformat(String::utf8("%d ms"), tool_ms) : String::utf8("<1 ms"));
							tool_meta->set_custom_minimum_size(Size2(48, 0));
							tool_meta->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
							tool_meta->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
							tool_row->add_child(tool_meta);
						}
					}

					const String error = String(member.get("error", "")).strip_edges();
					if (!error.is_empty()) {
						Label *error_label = memnew(Label);
						error_label->set_name(kTeamMemberError);
						error_label->set_text(TTR("Error: ") + _shorten(error, 600));
						error_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
						error_label->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
						error_label->add_theme_color_override("font_color", kAgentRed);
						detail_box->add_child(error_label);
					}
				}
			}
			if (members.size() > member_limit) {
				Label *team_more = memnew(Label);
				team_more->set_name(kTeamActivityMore);
				team_more->set_text(TTR("{v} more members; see the Team tab in the workbench").format(Dictionary({ { "v", members.size() - member_limit } })));
				team_more->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
				team_box->add_child(team_more);
			}
			continue;
		}
		if (kind == "retry") {
			// dsh's ModelRetryItem: one quiet line that says which attempt is
			// running, how long until it fires and why the last one died.
			HBoxContainer *retry_row = memnew(HBoxContainer);
			retry_row->set_name("RetryRow" + itos(i));
			retry_row->set_theme_type_variation(ui_theme_variants::gap_variation(6));
			chat_ui.cards->add_child(retry_row);

			Label *retry_dot = memnew(Label);
			retry_dot->set_text(String::utf8("↻"));
			retry_dot->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
			retry_dot->add_theme_color_override("font_color", kWarnAmberBright);
			retry_row->add_child(retry_dot);

			Label *retry_text = memnew(Label);
			retry_text->set_name("RetryText" + itos(i));
			retry_text->set_text(String(card.get("content", "")));
			retry_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			retry_text->set_clip_text(true);
			retry_text->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
			retry_row->add_child(retry_text);
			continue;
		}
		if (kind == "error") {
			// dsh keeps a dead turn in the transcript with its own error surface
			// and a retry, instead of leaving only a line in the status bar.
			PanelContainer *err_panel = memnew(PanelContainer);
			err_panel->set_name("ErrorCard" + itos(i));
			err_panel->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			Ref<StyleBoxFlat> err_style;
			err_style.instantiate();
			err_style->set_bg_color(Color(0.16f, 0.075f, 0.085f));
			err_style->set_border_width_all(1);
			err_style->set_border_color(kAgentRed);
			err_style->set_corner_radius_all(0);
			err_style->set_content_margin_all(10);
			err_panel->add_theme_style_override("panel", err_style);
			chat_ui.cards->add_child(err_panel);

			VBoxContainer *err_box = memnew(VBoxContainer);
			err_box->set_theme_type_variation(ui_theme_variants::gap_variation(6));
			err_panel->add_child(err_box);

			Label *err_title = memnew(Label);
			err_title->set_name("ErrorTitle" + itos(i));
			err_title->set_text(TTR("Turn failed"));
			err_title->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
			err_title->add_theme_color_override("font_color", kAgentRed);
			err_box->add_child(err_title);

			Label *err_body = memnew(Label);
			err_body->set_name("ErrorBody" + itos(i));
			err_body->set_text(String(card.get("content", "")));
			err_body->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
			err_body->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 13));
			err_box->add_child(err_body);

			Button *err_retry = memnew(Button);
			err_retry->set_name("ErrorRetry" + itos(i));
			err_retry->set_text(TTR("Retry"));
			err_retry->set_h_size_flags(Control::SIZE_SHRINK_BEGIN);
			err_retry->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
			err_retry->connect("pressed", callable_mp(this, &AgentDock::_retry_last_turn));
			err_box->add_child(err_retry);
			continue;
		}
		if (kind == "reasoning") {
			// dsh models the deliberation as a disclosure row above the answer:
			// a "Think" title, a one-line preview while it is folded, and the full
			// reasoning only after the reader opens it. It is not a bubble; it
			// must never compete with the answer for attention. Both labels exist
			// at all times and the toggle only flips visibility, because rebuilding
			// the transcript to fold one row moves the reader's scroll and steals
			// focus from the composer.
			const String expand_key = vformat("think:%d", i);
			// dsh's verbose mode opens the deliberation by default, compact hides
			// the preview entirely, and the two middle modes keep it one line.
			const bool think_open = chat_ui.expanded_cards.has(expand_key)
					? bool(chat_ui.expanded_cards[expand_key])
					: chat_ui.view_mode == "verbose";
			const bool think_live = bool(card.get("live", false)) || String(card.get("status", "")) == "streaming";
			VBoxContainer *think_box = memnew(VBoxContainer);
			think_box->set_name("ThinkRow" + itos(i));
			think_box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			think_box->set_theme_type_variation(ui_theme_variants::gap_variation(2));
			chat_ui.cards->add_child(think_box);

			HBoxContainer *think_head = memnew(HBoxContainer);
			think_head->set_theme_type_variation(ui_theme_variants::gap_variation(6));
			think_box->add_child(think_head);

			// dsh hangs the deliberation off a quiet rail so it reads as a note
			// about the answer rather than as another message in the thread.
			Panel *think_rail = memnew(Panel);
			think_rail->set_name("ThinkRail" + itos(i));
			think_rail->set_custom_minimum_size(Size2(2, 0));
			think_rail->set_h_size_flags(Control::SIZE_SHRINK_BEGIN);
			Ref<StyleBoxFlat> think_rail_style;
			think_rail_style.instantiate();
			think_rail_style->set_bg_color(kAgentBorder);
			think_rail_style->set_corner_radius_all(0);
			think_rail->add_theme_style_override("panel", think_rail_style);
			think_head->add_child(think_rail);

			Button *think_toggle = memnew(Button);
			think_toggle->set_name("ThinkToggle" + itos(i));
			think_toggle->set_text(think_live ? TTR("thinking") : TTR("Think"));
			think_toggle->set_meta("live", think_live);
			think_toggle->set_flat(true);
			think_toggle->set_focus_mode(Control::FOCUS_ALL);
			think_toggle->set_tooltip_text(TTR("Show the model's reasoning for this turn"));
			think_toggle->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
			think_toggle->add_theme_color_override("font_hover_color", kAgentText);
			think_head->add_child(think_toggle);

			const String think_text = String(card.get("content", ""));
			const String think_placeholder = String(card.get("placeholder", "")).strip_edges();
			String preview_body = think_text.strip_edges();
			if (preview_body.is_empty()) {
				preview_body = think_placeholder;
			}
			// dsh shows where the model is right now. Models usually emit the
			// deliberation as one long line, so a first-line preview froze for
			// the whole stream; the tail keeps moving as tokens arrive.
			String preview;
			if (think_live && preview_body.length() > 72) {
				preview = preview_body.substr(preview_body.length() - 72);
			} else if (think_live) {
				preview = preview_body;
			} else {
				preview = preview_body.get_slice("\n", 0).strip_edges();
			}
			preview = preview.strip_edges();
			// Each transcript mode states its own appetite for deliberation text.
			const int preview_limit = chat_ui.view_mode == "compact"					  ? 0
					: (chat_ui.view_mode == "detailed" || chat_ui.view_mode == "verbose") ? 200
																						  : 72;
			if (preview_limit > 0 && preview.length() > preview_limit) {
				preview = preview.substr(0, preview_limit) + String::utf8("…");
			}
			Label *think_preview = memnew(Label);
			think_preview->set_name("ThinkPreview" + itos(i));
			think_preview->set_text(preview);
			think_preview->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			think_preview->set_clip_text(true);
			think_preview->set_visible(!think_open && preview_limit > 0);
			think_preview->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
			think_head->add_child(think_preview);

			Label *think_body = memnew(Label);
			think_body->set_name("ThinkBody" + itos(i));
			const bool think_placeholder_only = think_text.strip_edges().is_empty() && !think_placeholder.is_empty();
			String think_display = think_text;
			if (think_placeholder_only) {
				think_display = think_placeholder;
			}
			think_body->set_text(think_display);
			if (think_placeholder_only) {
				think_body->add_theme_color_override("font_color", kAgentMuted);
			}
			think_body->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
			think_body->set_visible(think_open);
			think_body->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
			think_body->add_theme_color_override("font_color", kAgentMuted);
			// Indent the deliberation under the toggle so the 2px rail reads as
			// the note's spine instead of a line running through the text.
			MarginContainer *think_body_margin = memnew(MarginContainer);
			think_body_margin->add_theme_constant_override("margin_left", 10);
			think_body_margin->add_theme_constant_override("margin_right", 4);
			think_body_margin->add_child(think_body);
			think_box->add_child(think_body_margin);

			think_toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_think_row).bind(expand_key, think_body, think_preview, think_toggle));
			continue;
		}
		if (kind == "tool") {
			// Group any adjacent tool calls, including conversations restored
			// from disk. Older stored cards may not carry group_id, and a model
			// can split one logical run across several assistant messages; the
			// transcript should still collapse into one quiet run row.
			int group_count = 1;
			while (i + group_count < p_cards.size()) {
				if (p_cards[i + group_count].get_type() != Variant::DICTIONARY) {
					break;
				}
				const Dictionary next = p_cards[i + group_count];
				// A message card between tool calls still breaks the run, so
				// separate requests never collapse together.
				if (String(next.get("kind", "")) != "tool") {
					break;
				}
				group_count++;
			}
			// A single call also belongs to the run timeline: one row with the
			// result line beats a lone card that repeats the same summary.
			if (group_count >= 1) {
				_render_tool_group(p_cards, i, group_count, i);
				i += group_count - 1;
				continue;
			}
		}
		const bool is_user_message = kind == "message" && role == "user";
		const bool inline_edit_user = is_user_message && card.has("message_index") &&
				chat_ui.edit_message_index == int(card.get("message_index", -1));
		const bool is_assistant_message = kind == "message" && role == "assistant";
		const String expand_key = call_id.is_empty() ? vformat("%s:%d", kind, i) : call_id;
		const bool expanded = chat_ui.expanded_cards.has(expand_key) && bool(chat_ui.expanded_cards[expand_key]);

		PanelContainer *panel = memnew(PanelContainer);
		VBoxContainer *user_block = nullptr;
		panel->set_h_size_flags(is_user_message ? Control::SIZE_SHRINK_END : Control::SIZE_EXPAND_FILL);
		panel->set_meta("kind", kind);
		panel->set_meta("status", status);
		panel->set_meta("tool", card.get("tool", String()));
		panel->set_meta("call_id", call_id);
		Ref<StyleBoxFlat> style;
		style.instantiate();
		const int available_width = (chat_ui.body_scroll != nullptr && chat_ui.body_scroll->get_size().x > 100)
				? int(chat_ui.body_scroll->get_size().x)
				: 520;
		if (is_user_message) {
			const int max_width = MAX(160, int(available_width * 0.78f));
			// Size the bubble to the text instead of a fixed 200px column, so a
			// two-character prompt no longer paints a wide empty block.
			panel->set_custom_minimum_size(Size2(CLAMP(44 + int(content.length()) * 15, 64, max_width), 0));
			Color user_bg = _agent_user_surface();
			if (!EditorAtmosphere::has_editor_spec(EditorAtmosphere::current_style())) {
				user_bg = user_bg.lerp(kAgentPanel, 0.36f);
			}
			style = _agent_message_stylebox(user_bg, 16, 12);
			// A squared top-right corner reads as the speaker's edge, the way a
			// chat bubble points back at the person who typed it.
			style->set_corner_radius(CORNER_TOP_RIGHT, 4);
			style->set_border_width_all(1);
			{
				const Color edge = _agent_user_surface();
				style->set_border_color(Color(edge.r, edge.g, edge.b, 0.34f));
			}
			style->set_content_margin(SIDE_LEFT, 16);
			style->set_content_margin(SIDE_RIGHT, 16);
			style->set_content_margin(SIDE_TOP, 10);
			style->set_content_margin(SIDE_BOTTOM, 10);
		} else if (is_assistant_message) {
			// Replies read as transcript, not as another form field: the avatar
			// and byline carry the role, while the text sits directly on the
			// panel. A filled card around every short answer made the thread a
			// stack of boxes and stole width from the prose.
			style = _agent_message_stylebox(kTransparent, 0, 0);
		} else {
			style->set_bg_color(_agent_card_surface(kind, status));
			Color accent = Color(0.42f, 0.66f, 1.0f);
			const String card_style = EditorAtmosphere::current_style();
			if (card_style != "graphite") {
				accent = EditorAtmosphere::get_palette(card_style).accent;
			}
			if (status == "failed" || status == "rejected" || status == "expired" || kind == "error") {
				accent = kAgentRed;
			} else if ((status == "ok" || status == "approved" || status == "done") && kind != "tool") {
				accent = Color(0.48f, 0.86f, 0.58f);
			} else if (kind == "approval") {
				accent = kWarnAmberBright;
			}
			int card_radius = 12;
			if (card_style == "kyoto" || card_style == "ember") {
				card_radius = 8;
			} else if (card_style == "arcade" || card_style == "ocean") {
				card_radius = 10;
			} else if (card_style == "frost") {
				card_radius = 14;
			}
			style->set_border_width_all(1);
			style->set_border_width(SIDE_LEFT, 3);
			style->set_border_color(Color(accent.r, accent.g, accent.b, 0.62f));
			style->set_corner_radius_all(card_radius);
			style->set_content_margin_all(12);
		}
		panel->add_theme_style_override("panel", style);
		if (is_user_message) {
			user_block = memnew(VBoxContainer);
			user_block->set_name("CardBlock" + itos(i));
			user_block->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			user_block->set_theme_type_variation(ui_theme_variants::gap_variation(4));
			user_block->add_child(panel);
			chat_ui.cards->add_child(user_block);
		} else {
			chat_ui.cards->add_child(panel);
		}

		VBoxContainer *inner = memnew(VBoxContainer);
		inner->set_theme_type_variation(ui_theme_variants::gap_variation(6));
		panel->add_child(inner);

		HBoxContainer *head = memnew(HBoxContainer);
		head->add_theme_constant_override("separation", 8);
		head->set_visible(!is_user_message);
		inner->add_child(head);

		Label *title_label = memnew(Label);
		title_label->set_text(is_assistant_message ? TTR("Agent") : _shorten(card_title, 120));
		title_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		title_label->add_theme_font_size_override("font_size", is_assistant_message ? 10 : 12);
		title_label->set_modulate(is_assistant_message ? kAgentMuted : _role_color(role));
		head->add_child(title_label);

		if (kind == "plan") {
			Label *plan_dot = memnew(Label);
			plan_dot->set_text(String::utf8("●"));
			plan_dot->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
			plan_dot->add_theme_color_override("font_color", _task_state_color(status));
			head->add_child(plan_dot);
			head->move_child(plan_dot, 0);
		}

		if (is_assistant_message) {
			PanelContainer *avatar = memnew(PanelContainer);
			avatar->set_custom_minimum_size(Size2(22, 22));
			avatar->set_h_size_flags(Control::SIZE_SHRINK_BEGIN);
			avatar->set_tooltip_text(TTR("Agent"));
			Ref<StyleBoxFlat> avatar_style;
			avatar_style.instantiate();
			avatar_style->set_bg_color(Color(0.16f, 0.25f, 0.36f));
			avatar_style->set_border_width_all(0);
			avatar_style->set_corner_radius_all(11);
			avatar_style->set_content_margin_all(1);
			avatar->add_theme_style_override("panel", avatar_style);
			Label *avatar_text = memnew(Label);
			avatar_text->set_text("AI");
			avatar_text->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
			avatar_text->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
			avatar_text->set_theme_type_variation(ui_theme_variants::font_size_variation(11));
			avatar_text->add_theme_color_override("font_color", Color(0.86f, 0.94f, 1.0f));
			avatar->add_child(avatar_text);
			head->add_child(avatar);
			head->move_child(avatar, 0);
		}

		// The per-reply token pill is useful when the panel is wide, but at the
		// default dock width it turned the header into a dashboard. Keep it as a
		// quiet, width-gated detail; the status bar still carries turn spend.
		if (is_assistant_message) {
			const Dictionary usage = card.get("usage", Dictionary());
			const int usage_total = int(usage.get("total", 0));
			if (usage_total > 0) {
				Label *usage_pill = memnew(Label);
				usage_pill->set_name("CardUsage" + itos(i));
				usage_pill->set_text(_format_token_count(usage_total) + " tok");
				usage_pill->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
				usage_pill->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
				usage_pill->set_visible(available_width >= 420);
				usage_pill->set_tooltip_text(vformat("%d prompt + %d completion",
						int(usage.get("prompt", 0)), int(usage.get("completion", 0))));
				head->add_child(usage_pill);
			}
		}

		const double card_unix_time = double(card.get("unix_time", 0.0));
		if (card_unix_time > 0.0 && !is_user_message) {
			Label *clock_label = memnew(Label);
			clock_label->set_name("CardClock" + itos(i));
			clock_label->set_text(_format_message_clock(card_unix_time));
			clock_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
			clock_label->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
			clock_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
			head->add_child(clock_label);
		}

		Label *status_tag = memnew(Label);
		status_tag->set_text(_status_label(status));
		status_tag->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
		status_tag->set_modulate(_task_state_color(status));
		status_tag->set_visible(!is_user_message && !is_assistant_message &&
				!(kind == "tool" && (status == "ok" || status == "done")));
		head->add_child(status_tag);

		if (kind == "plan" || kind == "tool") {
			Button *locate = memnew(Button);
			locate->set_name("CardLocate" + itos(i));
			locate->set_text(kind == "plan" ? (call_id.is_empty() ? TTR("Task") : TTR("Current Step")) : TTR("Activity"));
			locate->set_focus_mode(Control::FOCUS_ALL);
			locate->set_tooltip_text(kind == "plan" ? TTR("Open the team drawer for this task") : TTR("Open the team drawer for recent activity"));
			locate->set_meta("kind", kind);
			locate->set_meta("call_id", call_id);
			locate->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
			locate->add_theme_color_override("font_hover_color", kAgentText);
			locate->add_theme_color_override("font_pressed_color", kAgentText);
			_agent_apply_outline_chip_styles(locate, 0, 6);
			locate->connect("pressed", callable_mp(this, &AgentDock::_locate_card).bind(kind, call_id));
			head->add_child(locate);
		}

		if (is_assistant_message) {
			const bool streaming_reply = status == "streaming";
			if (streaming_reply) {
				// A reply still being written has nothing to retry or copy yet; the
				// header says so in one quiet word instead of two dead buttons.
				Label *live_tag = memnew(Label);
				live_tag->set_name("CardStreamingTag" + itos(i));
				live_tag->set_text(TTR("Streaming"));
				live_tag->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
				live_tag->add_theme_color_override("font_color", kAgentAccent);
				live_tag->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
				head->add_child(live_tag);
			}
			// Frame names Retry as the escape hatch for "the model misread me".
			// It re-runs the same turn through the host instead of making the
			// user retype the prompt.
			Button *retry = memnew(Button);
			retry->set_name("CardRetryReply" + itos(i));
			retry->set_text(TTR("Retry"));
			retry->set_focus_mode(Control::FOCUS_ALL);
			retry->set_visible(!streaming_reply);
			retry->set_flat(true);
			retry->set_tooltip_text(TTR("Ask again with the same prompt"));
			retry->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
			retry->add_theme_color_override("font_hover_color", kAgentText);
			retry->add_theme_color_override("font_pressed_color", kAgentText);
			_agent_apply_ghost_button_styles(retry);
			retry->connect("pressed", callable_mp(this, &AgentDock::_retry_last_turn));
			head->add_child(retry);

			// Frame and Cline both put copy on the assistant reply itself; a
			// transcript you can not lift text out of forces a screenshot.
			Button *copy = memnew(Button);
			copy->set_name("CardCopy" + itos(i));
			copy->set_text(TTR("Copy"));
			copy->set_focus_mode(Control::FOCUS_ALL);
			copy->set_visible(!streaming_reply);
			copy->set_flat(true);
			copy->set_tooltip_text(TTR("Copy this reply"));
			copy->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
			copy->add_theme_color_override("font_hover_color", kAgentText);
			copy->add_theme_color_override("font_pressed_color", kAgentText);
			_agent_apply_ghost_button_styles(copy);
			copy->connect("pressed", callable_mp(this, &AgentDock::_copy_card_message).bind(copy, String(card.get("content", ""))));
			head->add_child(copy);
		}

		// Plan cards get the design's compact "where is the task" strip: one
		// glance at the steps and progress, without opening the task page.
		if (kind == "plan") {
			const Array plan_steps = card.get("steps", Array());
			int done_steps = 0;
			int passed_acceptance = 0;
			String step_line;
			int shown_steps = 0;
			for (int s = 0; s < plan_steps.size(); s++) {
				if (plan_steps[s].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary step = plan_steps[s];
				const String step_state = String(step.get("state", "pending"));
				if (step_state == "done") {
					done_steps++;
				}
				if (shown_steps < 4) {
					if (!step_line.is_empty()) {
						step_line += String::utf8("  [color=#596170]›[/color]  ");
					}
					String intent = String(step.get("intent", "Steps"));
					intent = _shorten(intent, 16);
					intent = intent.replace("[", "[lb]");
					step_line += vformat("[color=#%s]●[/color] %s",
							_task_state_color(step_state).to_html(false), intent);
					shown_steps++;
				}
			}
			if (plan_steps.size() > shown_steps) {
				step_line += vformat(String::utf8("  [color=#596170]› +%d[/color]"),
						plan_steps.size() - shown_steps);
			}
			const Array acceptance = card.get("acceptance", Array());
			for (int a = 0; a < acceptance.size(); a++) {
				if (acceptance[a].get_type() == Variant::DICTIONARY &&
						bool(Dictionary(acceptance[a]).get("passed", false))) {
					passed_acceptance++;
				}
			}
			if (!step_line.is_empty()) {
				RichTextLabel *plan_steps_label = memnew(RichTextLabel);
				plan_steps_label->set_name("CardPlanSteps" + itos(i));
				plan_steps_label->set_use_bbcode(true);
				plan_steps_label->set_text(step_line);
				plan_steps_label->set_fit_content(true);
				plan_steps_label->set_scroll_active(false);
				plan_steps_label->set_selection_enabled(false);
				plan_steps_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
				plan_steps_label->add_theme_font_size_override("normal_font_size", 13);
				plan_steps_label->add_theme_constant_override("line_separation", 1);
				inner->add_child(plan_steps_label);
			}
			ProgressBar *plan_progress = memnew(ProgressBar);
			plan_progress->set_name("CardPlanProgress" + itos(i));
			plan_progress->set_show_percentage(false);
			plan_progress->set_max(MAX(1, plan_steps.size()));
			plan_progress->set_value(done_steps);
			plan_progress->set_custom_minimum_size(Size2(0, 3));
			Ref<StyleBoxFlat> progress_bg;
			progress_bg.instantiate();
			progress_bg->set_bg_color(Color(1, 1, 1, 0.08f));
			progress_bg->set_corner_radius_all(2);
			Ref<StyleBoxFlat> progress_fill;
			progress_fill.instantiate();
			progress_fill->set_bg_color(Color(0.42f, 0.82f, 0.58f));
			progress_fill->set_corner_radius_all(2);
			plan_progress->add_theme_style_override("background", progress_bg);
			plan_progress->add_theme_style_override("fill", progress_fill);
			inner->add_child(plan_progress);

			Label *plan_summary = memnew(Label);
			plan_summary->set_text(TTR("{done_steps}/{v1} steps | verification {passed_acceptance}/{v3}").format(Dictionary({ { "done_steps", done_steps }, { "v1", plan_steps.size() }, { "passed_acceptance", passed_acceptance }, { "v3", acceptance.size() } })));
			plan_summary->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
			inner->add_child(plan_summary);
			// The step strip replaces the old text list; full details stay behind
			// the existing "详情" button.
			content = String();
		}

		const bool body_has_more = !content.strip_edges().is_empty() && (kind == "tool" || kind == "plan" || kind == "note" || content.length() > 240);

		if (body_has_more) {
			Button *toggle = memnew(Button);
			toggle->set_name("CardToggle" + itos(i));
			toggle->set_text(expanded ? "Collapse" : "Expand");
			toggle->set_focus_mode(Control::FOCUS_ALL);
			toggle->set_tooltip_text(TTR("Expand or collapse this section"));
			toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_card_expanded).bind(expand_key));
			head->add_child(toggle);
		}

		Button *details = memnew(Button);
		details->set_name("CardDetails" + itos(i));
		details->set_text(TTR("Details"));
		details->set_focus_mode(Control::FOCUS_ALL);
		details->set_tooltip_text(TTR("View full arguments and result"));
		details->set_meta("kind", kind);
		details->set_meta("tool", card.get("tool", String()));
		details->set_meta("call_id", call_id);
		details->connect("pressed", callable_mp(this, &AgentDock::_open_card_details).bind(card));
		details->set_visible(!is_user_message && !is_assistant_message);
		head->add_child(details);

		if (kind == "tool" && bool(card.get("retryable", false))) {
			const String call_id = String(card.get("call_id", ""));
			Button *retry = memnew(Button);
			retry->set_name(kCardToolRetry);
			retry->set_text(TTR("Retry Tool"));
			retry->set_focus_mode(Control::FOCUS_ALL);
			retry->set_tooltip_text(TTR("Re-run this failed tool call with the same arguments"));
			retry->set_meta("call_id", call_id);
			retry->connect("pressed", callable_mp(this, &AgentDock::_retry_tool).bind(call_id));
			head->add_child(retry);
		}
		if (kind == "error" && bool(card.get("retryable", false))) {
			Button *retry = memnew(Button);
			retry->set_name(kCardRetry);
			retry->set_text(TTR("Retry"));
			retry->set_focus_mode(Control::FOCUS_ALL);
			retry->set_tooltip_text(TTR("Resend the previous user request"));
			retry->connect("pressed", callable_mp(this, &AgentDock::_retry_chat));
			head->add_child(retry);

			Button *retry_failed = memnew(Button);
			retry_failed->set_name(kCardRetryFailedSteps);
			retry_failed->set_text(TTR("Retry Failed Step"));
			retry_failed->set_focus_mode(Control::FOCUS_ALL);
			retry_failed->set_tooltip_text(TTR("Keep successful results and re-run only the failed tool calls from the previous round"));
			retry_failed->connect("pressed", callable_mp(this, &AgentDock::_retry_failed_steps));
			head->add_child(retry_failed);
		}

		const bool compact_tool = !is_user_message && !is_assistant_message && !expanded && kind == "tool";
		if (compact_tool) {
			if (status != "ok" && status != "done") {
				String summary = _first_content_line(content);
				if (summary.begins_with("{") || summary.begins_with("[")) {
					summary = TTR("The call did not succeed; expand to see details");
				}
				if (!summary.is_empty()) {
					Label *summary_label = memnew(Label);
					summary_label->set_text(_shorten(summary, 140));
					summary_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
					summary_label->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
					summary_label->set_modulate(Color(1, 1, 1, 0.68f));
					inner->add_child(summary_label);
				}
			}
		} else {
			String body = content;
			if (kind == "tool" && !args.is_empty()) {
				body = TTR("Arguments ") + _shorten(JSON::stringify(args), expanded ? 1200 : 360) + "\n" + body;
			}
			if (inline_edit_user) {
				// Inline edit: the user's bubble itself becomes the editor, with
				// resend/cancel sitting right under the text like the normal footer.
				TextEdit *editor = memnew(TextEdit);
				editor->set_name(kEditMessageInput);
				editor->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				editor->set_custom_minimum_size(Size2(0, 96));
				editor->set_line_wrapping_mode(TextEdit::LINE_WRAPPING_BOUNDARY);
				editor->set_text(chat_ui.edit_message_draft);
				editor->connect("text_changed", callable_mp(this, &AgentDock::_on_edit_message_text_changed));
				inner->add_child(editor);
				chat_ui.edit_message_input = editor;
				HBoxContainer *edit_actions = memnew(HBoxContainer);
				edit_actions->set_name("InlineEditActions" + itos(i));
				edit_actions->set_alignment(BoxContainer::ALIGNMENT_END);
				edit_actions->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				edit_actions->set_theme_type_variation(ui_theme_variants::gap_variation(6));
				Button *resend = memnew(Button);
				resend->set_name(kEditMessageResend);
				resend->set_text(TTR("Resend from Here"));
				resend->set_focus_mode(Control::FOCUS_ALL);
				resend->connect("pressed", callable_mp(this, &AgentDock::_confirm_edit_message));
				edit_actions->add_child(resend);
				Button *cancel = memnew(Button);
				cancel->set_name(kEditMessageCancel);
				cancel->set_text(TTR("Cancel"));
				cancel->set_focus_mode(Control::FOCUS_ALL);
				cancel->connect("pressed", callable_mp(this, &AgentDock::_cancel_edit_message));
				edit_actions->add_child(cancel);
				inner->add_child(edit_actions);
			} else if (!body.strip_edges().is_empty()) {
				if (is_user_message || is_assistant_message) {
					RichTextLabel *content_label = memnew(RichTextLabel);
					// An in-flight answer gets its own name: probes and the stop path
					// need to tell "the model is still writing" from "the reader just
					// sent a prompt", and both are CardText once committed.
					content_label->set_name(String(status == "streaming" ? "CardStream" : "CardText") + itos(i));
					Ref<StyleBoxEmpty> rich_style;
					rich_style.instantiate();
					content_label->add_theme_style_override("normal", rich_style);
					content_label->add_theme_style_override("focus", rich_style);
					content_label->set_use_bbcode(true);
					// dsh chatFileMentions: an inline-code token in the closing
					// answer opens the file it names. Only assistant prose
					// resolves mentions, and only against this turn's files.
					Array turn_mentions;
					if (is_assistant_message) {
						const Array *bucket = turn_produced.getptr(render_turn);
						if (bucket != nullptr) {
							turn_mentions = *bucket;
						}
					}
					_render_markdown(content_label, body, turn_mentions);
					content_label->set_meta_underline(false);
					content_label->connect("meta_clicked", callable_mp(this, &AgentDock::_on_chat_mention_clicked));
					content_label->set_fit_content(true);
					content_label->set_scroll_active(false);
					content_label->set_selection_enabled(true);
					content_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
					content_label->add_theme_font_size_override("normal_font_size", 15);
					content_label->add_theme_constant_override("line_separation", 5);
					if (is_user_message) {
						Color user_text = Color(1, 1, 1, 0.96f);
						const String style_id = EditorAtmosphere::current_style();
						if (EditorAtmosphere::has_editor_spec(style_id)) {
							user_text = EditorAtmosphere::get_editor_spec(style_id).text;
						}
						content_label->add_theme_color_override("default_color", user_text);
					}
					if (is_assistant_message) {
						MarginContainer *content_margin = memnew(MarginContainer);
						// Replies sit flush with the transcript column; the byline and
						// avatar above already carry the role, so an extra 30px gutter
						// only stole writing width from a narrow dock.
						content_margin->add_theme_constant_override("margin_left", 0);
						content_margin->add_child(content_label);
						inner->add_child(content_margin);
					} else {
						inner->add_child(content_label);
					}
				} else {
					Label *content_label = memnew(Label);
					content_label->set_name("CardText" + itos(i));
					content_label->set_text(_shorten(body, expanded ? 6000 : 1800));
					content_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
					content_label->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
					content_label->set_modulate(Color(1, 1, 1, 0.84f));
					inner->add_child(content_label);
				}
			}
		}
		if (is_assistant_message && bool(card.get("interrupted", false))) {
			// A stop is a state of the answer, not a separate error card: keep the
			// partial text and say plainly that it was cut short.
			Label *stopped = memnew(Label);
			stopped->set_name("CardStopped" + itos(i));
			stopped->set_text(TTR("Stopped by you; this answer is partial"));
			stopped->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
			stopped->add_theme_color_override("font_color", kAgentAmber);
			inner->add_child(stopped);
		}
		if (is_assistant_message && status != "streaming") {
			// Closing answer actions mirror the right-dock split: changes and
			// run logs open in the editor, while a stopped run can be retried
			// without retyping the prompt.
			const bool *had_tools_ptr = turn_tool_activity.getptr(render_turn);
			const bool had_tools = had_tools_ptr != nullptr && *had_tools_ptr;
			const Array *files = turn_produced.getptr(render_turn);
			const bool had_files = files != nullptr && !files->is_empty();
			const bool interrupted = bool(card.get("interrupted", false));
			if (had_files || had_tools || interrupted) {
				HBoxContainer *card_actions = memnew(HBoxContainer);
				card_actions->set_name("CardActions" + itos(i));
				card_actions->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				card_actions->set_theme_type_variation(ui_theme_variants::gap_variation(6));
				MarginContainer *actions_margin = memnew(MarginContainer);
				actions_margin->add_theme_constant_override("margin_left", 0);
				actions_margin->add_child(card_actions);
				inner->add_child(actions_margin);

				auto add_action_button = [this, card_actions](const String &p_name, const String &p_text,
												 const String &p_tooltip, const Color &p_color) -> Button * {
					Button *button = memnew(Button);
					button->set_name(p_name);
					button->set_text(p_text);
					button->set_focus_mode(Control::FOCUS_ALL);
					button->set_tooltip_text(p_tooltip);
					button->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
					button->add_theme_color_override("font_color", p_color);
					button->add_theme_color_override("font_hover_color", kAgentText);
					button->add_theme_color_override("font_pressed_color", kAgentText);
					_agent_apply_accent_chip_styles(button);
					card_actions->add_child(button);
					return button;
				};

				if (had_files) {
					const String first_path = String((*files)[0]);
					Button *view_changes = add_action_button("CardViewChanges", TTR("View Changes"),
							TTR("Locate the changed files in the editor"), kInfoBlueMid);
					view_changes->connect("pressed", callable_mp(this, &AgentDock::_view_artifact_in_editor).bind(first_path));
				}
				if (had_tools) {
					Button *view_output = add_action_button("CardViewOutput", TTR("View Output"),
							TTR("Open the editor's Output panel"), kAgentMuted);
					view_output->connect("pressed", callable_mp(this, &AgentDock::_view_output));
				}
				if (interrupted) {
					Button *rerun = add_action_button("CardRerun", TTR("Run Again"),
							TTR("Rerun the last request"), kAgentAmber);
					rerun->connect("pressed", callable_mp(this, &AgentDock::_retry_last_turn));
				}
			}
		}
		if (is_user_message && !inline_edit_user) {
			// The prompt's chrome belongs under the bubble, not inside it: a clock
			// and a quiet text action. Keeping the action out of the typed area
			// stops the message from reading like a form field.
			HBoxContainer *footer = memnew(HBoxContainer);
			footer->set_name("CardFooter" + itos(i));
			footer->set_alignment(BoxContainer::ALIGNMENT_END);
			footer->set_theme_type_variation(ui_theme_variants::gap_variation(8));
			footer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			if (card_unix_time > 0.0) {
				Label *clock = memnew(Label);
				clock->set_name("CardClock" + itos(i));
				clock->set_text(_format_message_clock(card_unix_time));
				clock->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
				clock->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
				footer->add_child(clock);
			}
			if (card.has("message_index")) {
				Button *edit = memnew(Button);
				edit->set_name(kCardEditMessage);
				edit->set_text(TTR("Edit and Resend"));
				edit->set_focus_mode(Control::FOCUS_ALL);
				edit->set_flat(true);
				edit->set_tooltip_text(TTR("Branch from this message, keep the earlier context, and resend the edited content"));
				edit->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
				edit->add_theme_color_override("font_hover_color", kAgentText);
				edit->add_theme_color_override("font_pressed_color", kAgentText);
				_agent_apply_ghost_button_styles(edit);
				edit->set_h_size_flags(Control::SIZE_SHRINK_END);
				edit->connect("pressed", callable_mp(this, &AgentDock::_open_edit_message).bind(int(card.get("message_index", -1))));
				footer->add_child(edit);
			}
			if (footer->get_child_count() > 0) {
				if (user_block != nullptr) {
					user_block->add_child(footer);
				} else {
					inner->add_child(footer);
				}
			}
		}
		const String image_path = String(card.get("image_path", ""));
		if (!image_path.is_empty()) {
			const Ref<Texture2D> texture = _load_preview_texture_cached(image_path);
			if (texture.is_valid()) {
				TextureButton *preview = memnew(TextureButton);
				preview->set_name("CardImage" + itos(i));
				preview->set_texture_normal(texture);
				preview->set_ignore_texture_size(true);
				preview->set_stretch_mode(TextureButton::STRETCH_KEEP_ASPECT_CENTERED);
				preview->set_custom_minimum_size(Size2(240, 135));
				preview->set_focus_mode(Control::FOCUS_ALL);
				preview->set_tooltip_text(TTR("Click to view the full screenshot\n") + image_path);
				preview->connect("pressed", callable_mp(this, &AgentDock::_open_card_details).bind(card));
				inner->add_child(preview);
			}
		}
	}
	const int cards_child_end = chat_ui.cards->get_child_count();
	// Attribute the children and mention targets emitted in this pass back to
	// each card index so the next pass can keep an unchanged prefix.
	Array card_children;
	card_children.resize(p_cards.size());
	Array card_mentions;
	card_mentions.resize(p_cards.size());
	{
		int prev_processed = -1;
		int prev_start = 0;
		int prev_mention_start = 0;
		for (int i = 0; i < p_cards.size(); i++) {
			if (card_child_starts[i] < 0) {
				card_children[i] = 0;
				card_mentions[i] = 0;
				continue;
			}
			if (prev_processed >= 0) {
				card_children[prev_processed] = card_child_starts[i] - prev_start;
				card_mentions[prev_processed] = card_mention_starts[i] - prev_mention_start;
			}
			prev_processed = i;
			prev_start = card_child_starts[i];
			prev_mention_start = card_mention_starts[i];
		}
		if (prev_processed >= 0) {
			card_children[prev_processed] = cards_child_end - prev_start;
			card_mentions[prev_processed] = chat_ui.mention_targets.size() - prev_mention_start;
		}
	}
	for (int i = 0; i < reuse_limit && i < p_cards.size(); i++) {
		card_children[i] = int(prev_children[i]);
		card_mentions[i] = int(prev_mentions[i]);
	}
	if (reuse_limit > 0 && artifact_ui.receipt_card == nullptr) {
		artifact_ui.receipt_card = Object::cast_to<Control>(chat_ui.cards->find_child(kArtifactReceipt, true, false));
	}
	if (produced_paths.is_empty()) {
		produced_paths = receipt_paths;
	}
	// DSH ui-deliverables turn tail: "Produced" plus one chip per file, capped
	// at six with an overflow count, each chip opening the file like the card
	// rows do.
	if (!produced_paths.is_empty() && !chat_ui.raw_visible) {
		HBoxContainer *deliverable_row = memnew(HBoxContainer);
		deliverable_row->set_name(kChatDeliverablesRow);
		deliverable_row->set_theme_type_variation(ui_theme_variants::gap_variation(8));
		deliverable_row->set_alignment(BoxContainer::ALIGNMENT_BEGIN);
		chat_ui.cards->add_child(deliverable_row);

		Label *deliverable_label = memnew(Label);
		deliverable_label->set_name(kChatDeliverablesLabel);
		deliverable_label->set_text(TTR("Produced"));
		deliverable_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 14));
		deliverable_label->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
		deliverable_row->add_child(deliverable_label);

		HBoxContainer *chip_row = memnew(HBoxContainer);
		chip_row->set_theme_type_variation(ui_theme_variants::gap_variation(6));
		deliverable_row->add_child(chip_row);

		const int shown = MIN(6, produced_paths.size());
		for (int p = 0; p < shown; p++) {
			const String path = String(produced_paths[p]);
			Button *chip = memnew(Button);
			chip->set_name(vformat("ChatDeliverable%d", p));
			// dsh caps each chip at 320px and ellipsizes the tail, so one long
			// filename cannot push the row past the dock. Buttons have no max
			// width here, so the same cap is applied to the text.
			const String file_name = path.get_file();
			const int kChipChars = 34;
			chip->set_text(file_name.length() > kChipChars
							? file_name.substr(0, kChipChars - 1) + String::utf8("…")
							: file_name);
			chip->set_tooltip_text(path);
			chip->set_clip_text(true);
			chip->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			chip->set_flat(true);
			chip->set_focus_mode(Control::FOCUS_ALL);
			chip->set_custom_minimum_size(Size2(0, 22));
			chip->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
			chip->add_theme_color_override("font_hover_color", kAgentText);
			Ref<StyleBoxFlat> chip_style = _agent_stylebox(Color(0.16f, 0.20f, 0.26f, 0.55f),
					Color(0.30f, 0.40f, 0.52f, 0.30f), 6, 6, 1);
			chip->add_theme_style_override("normal", chip_style);
			Ref<StyleBoxFlat> chip_hover = _agent_stylebox(Color(0.22f, 0.28f, 0.36f, 0.75f),
					Color(0.42f, 0.56f, 0.72f, 0.50f), 6, 6, 1);
			chip->add_theme_style_override("hover", chip_hover);
			chip->connect("pressed", callable_mp(this, &AgentDock::_open_artifact).bind(path));
			chip_row->add_child(chip);
		}
		if (produced_paths.size() > shown) {
			Label *more = memnew(Label);
			more->set_name(kChatDeliverablesMore);
			more->set_text(TTR("+{v} more").format(Dictionary({ { "v", produced_paths.size() - shown } })));
			more->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
			more->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
			chip_row->add_child(more);
		}
	}
	chat_ui.cards->set_meta("render_card_sigs", current_sigs);
	chat_ui.cards->set_meta("render_card_children", card_children);
	chat_ui.cards->set_meta("render_card_mentions", card_mentions);
	chat_ui.cards->set_meta("render_mention_targets", chat_ui.mention_targets.duplicate());
	chat_ui.cards->set_meta("render_global_token", render_global_token);
	chat_ui.cards->set_meta("render_extra_children", chat_ui.cards->get_child_count() - cards_child_end);
	if (chat_ui.body_scroll != nullptr) {
		if (keep_following) {
			_scroll_chat_to_bottom(true);
		} else {
			chat_ui.body_scroll->set_deferred("scroll_vertical", keep_scroll);
		}
	}
}

} // namespace agent

#endif // TOOLS_ENABLED
