/**************************************************************************/
/*  agent_dock_region_labels.cpp                                          */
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

#include "editor/editor_node.h"
#include "editor/gui/editor_bottom_panel.h"
#include "scene/gui/button.h"
#include "scene/gui/label.h"
#include "scene/gui/menu_button.h"
#include "scene/gui/panel.h"
#include "scene/resources/style_box_flat.h"

namespace agent {

using namespace ui_names;
using namespace ui_tokens;
using namespace ui_detail;

void AgentDock::_ensure_region_labels_overlay() {
	if (region_ui.labels_overlay != nullptr) {
		return;
	}
	EditorNode *editor = EditorNode::get_singleton();
	if (editor == nullptr || editor->get_gui_base() == nullptr) {
		return;
	}
	Control *gui = editor->get_gui_base();
	Control *overlay = memnew(Control);
	overlay->set_name(kAgentRegionLabelsOverlay);
	overlay->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	overlay->set_z_index(50);
	gui->add_child(overlay);
	overlay->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	overlay->set_visible(false);
	region_ui.labels_overlay = overlay;

	const String panel_names[4] = {
		"RegionLabelEditorLeft",
		"RegionLabelEditorCenter",
		"RegionLabelEditorBottom",
		"RegionLabelAgentRight",
	};
	const String badge_names[4] = {
		"RegionLabelTextEditorLeft",
		"RegionLabelTextEditorCenter",
		"RegionLabelTextEditorBottom",
		"RegionLabelTextAgentRight",
	};
	const String badge_texts[4] = {
		TTR("Editor region - Scene / Files"),
		TTR("Editor region - 3D / Script / Game"),
		TTR("Editor region - Output / Debugger"),
		TTR("Agent dock - Chat / Approval / Input"),
	};
	const Color outline = Color(0.36f, 0.61f, 1.0f);
	const Color agent_outline(0.89f, 0.29f, 0.49f);
	for (int i = 0; i < 4; i++) {
		const Color tint = i == 3 ? agent_outline : outline;
		Panel *panel = memnew(Panel);
		panel->set_name(panel_names[i]);
		panel->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		panel->add_theme_style_override("panel",
				_agent_stylebox(Color(tint.r, tint.g, tint.b, 0.045f), Color(tint.r, tint.g, tint.b, 0.72f), 0, 0, 2));
		overlay->add_child(panel);
		region_ui.label_panels.push_back(panel);

		Panel *badge_bg = memnew(Panel);
		badge_bg->set_name(badge_names[i] + "Bg");
		badge_bg->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		badge_bg->add_theme_style_override("panel",
				_agent_stylebox(Color(0.045f, 0.052f, 0.065f, 0.92f), Color(tint.r, tint.g, tint.b, 0.86f), 4, 0, 1));
		overlay->add_child(badge_bg);
		region_ui.label_badge_bgs.push_back(badge_bg);

		Label *badge = memnew(Label);
		badge->set_name(badge_names[i]);
		badge->set_text(badge_texts[i]);
		badge->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		badge->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		badge->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
		badge->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
		badge->add_theme_color_override("font_color", Color(tint.r, tint.g, tint.b, 0.98f).lerp(kWhite, 0.55f));
		overlay->add_child(badge);
		region_ui.label_badges.push_back(badge);
	}
}

void AgentDock::_set_region_labels_visible(bool p_visible) {
	if (p_visible) {
		_ensure_region_labels_overlay();
		if (region_ui.labels_overlay == nullptr) {
			return;
		}
	}
	region_ui.labels_visible = p_visible;
	if (region_ui.labels_overlay != nullptr) {
		region_ui.labels_overlay->set_visible(p_visible);
		if (p_visible) {
			region_ui.labels_refresh_ms = 0;
			_update_region_labels();
		}
	}
	if (region_ui.labels_toggle != nullptr) {
		region_ui.labels_toggle->set_pressed_no_signal(p_visible);
		region_ui.labels_toggle->set_tooltip_text(p_visible ? TTR("Hide region labels") : TTR("Show region labels"));
	}
	if (chrome_ui.header_more != nullptr) {
		PopupMenu *popup = chrome_ui.header_more->get_popup();
		const int index = popup->get_item_index(11);
		if (index >= 0) {
			popup->set_item_checked(index, p_visible);
		}
	}
}

void AgentDock::_toggle_region_labels() {
	_set_region_labels_visible(!region_ui.labels_visible);
}

void AgentDock::_update_region_labels() {
	if (region_ui.labels_overlay == nullptr || !region_ui.labels_overlay->is_visible()) {
		return;
	}
	Control *parent = Object::cast_to<Control>(region_ui.labels_overlay->get_parent());
	if (parent == nullptr) {
		return;
	}
	region_ui.labels_overlay->set_position(Vector2());
	region_ui.labels_overlay->set_size(parent->get_size());
	const Vector2 origin = region_ui.labels_overlay->get_global_position();

	Rect2 rects[4];
	bool has_rect[4] = { false, false, false, false };

	Node *main_hsplit = parent->find_child("DockHSplitMain", true, false);
	if (main_hsplit != nullptr) {
		Rect2 left_union;
		bool left_any = false;
		const char *left_names[2] = { "DockVSplitLeftL", "DockVSplitLeftR" };
		for (int i = 0; i < 2; i++) {
			Control *left = Object::cast_to<Control>(main_hsplit->find_child(left_names[i], true, false));
			if (left == nullptr || !left->is_visible_in_tree()) {
				continue;
			}
			const Rect2 r = left->get_global_rect();
			if (r.size.x < 20.0f || r.size.y < 20.0f) {
				continue;
			}
			if (!left_any) {
				left_union = r;
				left_any = true;
			} else {
				const float min_x = MIN(left_union.position.x, r.position.x);
				const float min_y = MIN(left_union.position.y, r.position.y);
				const float max_x = MAX(left_union.position.x + left_union.size.x, r.position.x + r.size.x);
				const float max_y = MAX(left_union.position.y + left_union.size.y, r.position.y + r.size.y);
				left_union = Rect2(min_x, min_y, max_x - min_x, max_y - min_y);
			}
		}
		if (left_any) {
			rects[0] = Rect2(left_union.position - origin, left_union.size);
			has_rect[0] = true;
		}

		Control *center = Object::cast_to<Control>(main_hsplit->find_child("DockVSplitCenter", true, false));
		Control *bottom = nullptr;
		if (EditorNode::get_singleton() != nullptr && EditorNode::get_singleton()->get_bottom_panel() != nullptr) {
			bottom = Object::cast_to<Control>(EditorNode::get_singleton()->get_bottom_panel());
		}
		Rect2 bottom_rect;
		bool bottom_valid = bottom != nullptr && bottom->is_visible_in_tree() &&
				bottom->get_global_rect().size.y > 20.0f && bottom->get_global_rect().size.x > 20.0f;
		if (bottom_valid) {
			bottom_rect = bottom->get_global_rect();
			rects[2] = Rect2(bottom_rect.position - origin, bottom_rect.size);
			has_rect[2] = true;
		}
		if (center != nullptr && center->is_visible_in_tree()) {
			Rect2 center_rect = center->get_global_rect();
			if (bottom_valid && bottom_rect.position.y > center_rect.position.y &&
					bottom_rect.position.y < center_rect.position.y + center_rect.size.y) {
				center_rect.size.y = bottom_rect.position.y - center_rect.position.y;
			}
			if (center_rect.size.x > 20.0f && center_rect.size.y > 20.0f) {
				rects[1] = Rect2(center_rect.position - origin, center_rect.size);
				has_rect[1] = true;
			}
		}
	}
	if (is_visible_in_tree()) {
		const Rect2 self_rect = get_global_rect();
		rects[3] = Rect2(self_rect.position - origin, self_rect.size);
		has_rect[3] = self_rect.size.x > 20.0f && self_rect.size.y > 20.0f;
	}

	for (int i = 0; i < 4 && i < region_ui.label_panels.size() && i < region_ui.label_badges.size() && i < region_ui.label_badge_bgs.size(); i++) {
		Control *panel = region_ui.label_panels[i];
		Control *badge_bg = region_ui.label_badge_bgs[i];
		Label *badge = region_ui.label_badges[i];
		if (panel == nullptr || badge_bg == nullptr || badge == nullptr) {
			continue;
		}
		if (!has_rect[i] || rects[i].size.x < 30.0f || rects[i].size.y < 24.0f) {
			panel->set_visible(false);
			badge_bg->set_visible(false);
			badge->set_visible(false);
			continue;
		}
		panel->set_visible(true);
		panel->set_position(rects[i].position);
		panel->set_size(rects[i].size);
		const Ref<Font> badge_font = badge->get_theme_font("font");
		const float text_width = badge_font.is_valid()
				? badge_font->get_string_size(badge->get_text(), HORIZONTAL_ALIGNMENT_LEFT, -1, 10).x
				: 180.0f;
		const float max_width = MAX(60.0f, rects[i].size.x - 20.0f);
		const float badge_width = MIN(MAX(140.0f, text_width * 1.2f + 24.0f), max_width);
		const Vector2 badge_pos = rects[i].position + Vector2(10, 8);
		badge_bg->set_visible(true);
		badge_bg->set_position(badge_pos);
		badge_bg->set_size(Size2(badge_width, 24.0f));
		badge->set_visible(true);
		badge->set_position(badge_pos + Vector2(8, 2));
		badge->set_size(Size2(badge_width - 16.0f, 20.0f));
	}
}

} // namespace agent

#endif // TOOLS_ENABLED
