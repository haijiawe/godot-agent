/**************************************************************************/
/*  agent_dock_shift_internal.h                                           */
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

#include "ui/dock/agent_dock.h"

#ifdef TOOLS_ENABLED

#include "agent_host.h"
#include "ui/shared/ui_detail.h"
#include "ui/shared/ui_theme_variants.h"
#include "ui/widgets/agent_atmosphere_control.h"

#include "core/input/input_event.h"
#include "core/io/json.h"
#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/string/translation_server.h"
#include "editor/editor_interface.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/color_rect.h"
#include "scene/gui/label.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/margin_container.h"
#include "scene/gui/menu_button.h"
#include "scene/gui/panel_container.h"
#include "scene/gui/progress_bar.h"
#include "scene/gui/rich_text_label.h"
#include "scene/gui/scroll_container.h"
#include "scene/gui/separator.h"
#include "scene/gui/split_container.h"
#include "scene/gui/text_edit.h"
#include "scene/main/canvas_layer.h"
#include "scene/resources/font.h"
#include "scene/resources/style_box.h"
#include "scene/resources/style_box_flat.h"
#include "scene/resources/style_box_line.h"
#include "scene/resources/theme.h"

namespace agent {

using namespace ui_detail;

namespace {

// Neutral Graphite palette: charcoal surfaces with a cool blue primary
// accent. Green is kept only for semantic "ok" states.
const Color kShiftBg(0.094f, 0.101f, 0.114f); // #181A1D
const Color kShiftTop(0.118f, 0.126f, 0.141f); // #1E2024
const Color kShiftCard(0.146f, 0.156f, 0.174f); // #25282C
const Color kShiftCardAlt(0.110f, 0.118f, 0.133f); // #1C1E22
const Color kShiftBorder(0.224f, 0.238f, 0.263f); // #393D43
const Color kShiftBorderSoft(0.180f, 0.191f, 0.212f); // #2E3136
const Color kShiftInputBorder(0.205f, 0.216f, 0.238f); // #34373D
const Color kShiftText(0.905f, 0.914f, 0.933f); // #E7E9EE
const Color kShiftBright(0.965f, 0.970f, 0.980f); // #F6F7FA
const Color kShiftSoft(0.800f, 0.820f, 0.860f); // #CCD1DB
const Color kShiftMuted(0.615f, 0.647f, 0.705f); // #9DA5B4
const Color kShiftAccent(0.392f, 0.654f, 1.0f); // #64A7FF
const Color kShiftAccentHover(0.500f, 0.740f, 1.0f); // #80BDFF
const Color kShiftAccentLight(0.730f, 0.860f, 1.0f); // #BADBFF
const Color kShiftAccentInk(0.980f, 0.990f, 1.0f); // #FAFCFF
const Color kShiftGreen(0.1333f, 0.7725f, 0.3686f); // #22C55E
const Color kShiftGreenLight(0.5255f, 0.9373f, 0.6745f); // #86EFAC
const Color kShiftGreenInk(0.0196f, 0.1804f, 0.0863f); // #052E16
const Color kShiftAmber(0.9843f, 0.7490f, 0.1412f); // #FBBF24
const Color kShiftAmberLight(0.9882f, 0.8275f, 0.3020f); // #FCD34D
const Color kShiftRed(0.9725f, 0.4431f, 0.4431f); // #F87171
const Color kShiftRedLight(0.9882f, 0.6471f, 0.6471f); // #FCA5A5
const Color kShiftBlue(0.561f, 0.902f, 1.0f); // #8FE6FF
const Color kShiftBlueDeep(0.141f, 0.859f, 1.0f); // #24DBFF

// The design prototype was laid out on a 1600x900 canvas; the 1920x1080
// reference scales it by 1.2. Apply the same factor to SHIFT type and spacing
// so the native panel keeps the mock's visual density at 1920 wide.
const float kShiftScale = 1.2f;
inline int _shift_sp(int p_px) {
	return MAX(1, int(Math::round(double(p_px) * kShiftScale)));
}

struct ShiftTone {
	Color fg;
	Color bg;
	Color border;
};

Ref<StyleBoxFlat> _shift_box(const Color &p_bg, const Color &p_border, int p_radius = 8, int p_pad_x = 0, int p_pad_y = 0, int p_border_w = 1) {
	Ref<StyleBoxFlat> box;
	box.instantiate();
	box->set_bg_color(p_bg);
	box->set_border_color(p_border);
	box->set_border_width_all(p_border_w);
	box->set_corner_radius_all(p_radius);
	box->set_content_margin(SIDE_LEFT, p_pad_x);
	box->set_content_margin(SIDE_RIGHT, p_pad_x);
	box->set_content_margin(SIDE_TOP, p_pad_y);
	box->set_content_margin(SIDE_BOTTOM, p_pad_y);
	return box;
}

Ref<StyleBoxFlat> _shift_box_side(const Color &p_bg, const Color &p_border, int p_radius, int p_pad_l, int p_pad_r, int p_pad_t, int p_pad_b, int p_border_w = 1, Side p_side = SIDE_BOTTOM) {
	Ref<StyleBoxFlat> box = _shift_box(p_bg, p_border, p_radius, 0, 0, 0);
	box->set_border_width_all(0);
	box->set_border_width(p_side, p_border_w);
	box->set_content_margin(SIDE_LEFT, p_pad_l);
	box->set_content_margin(SIDE_RIGHT, p_pad_r);
	box->set_content_margin(SIDE_TOP, p_pad_t);
	box->set_content_margin(SIDE_BOTTOM, p_pad_b);
	return box;
}

// Transcript items use a flat, continuous list: square rows separated by a
// single hairline, with tinted backgrounds reserved for state instead of cards.
Ref<StyleBoxFlat> _shift_list_box(const Color &p_bg, int p_pad_l = 10, int p_pad_r = 8, int p_pad_t = 5, int p_pad_b = 7, int p_border_w = 1) {
	Ref<StyleBoxFlat> box = _shift_box(p_bg, Color(kShiftBorderSoft.r, kShiftBorderSoft.g, kShiftBorderSoft.b, 0.70f), 0, 0, 0, 0);
	box->set_border_width_all(0);
	box->set_border_width(SIDE_BOTTOM, p_border_w);
	box->set_content_margin(SIDE_LEFT, p_pad_l);
	box->set_content_margin(SIDE_RIGHT, p_pad_r);
	box->set_content_margin(SIDE_TOP, p_pad_t);
	box->set_content_margin(SIDE_BOTTOM, p_pad_b);
	return box;
}

// Floating overlays (permission picker, composer card) borrow the same soft
// charcoal shadow so they lift off the flat SHIFT surface.
Ref<StyleBoxFlat> _shift_elevated_box(const Color &p_bg, const Color &p_border, int p_radius, int p_pad_x = 0, int p_pad_y = 0) {
	Ref<StyleBoxFlat> box = _shift_box(p_bg, p_border, p_radius, p_pad_x, p_pad_y, 1);
	box->set_shadow_color(Color(0.01f, 0.012f, 0.02f, 0.55f));
	box->set_shadow_size(16);
	box->set_shadow_offset(Vector2(0, 4));
	return box;
}

// Subtle neutral scrollbars so scrollable lists stay part of the SHIFT surface
// instead of falling back to the stock gray track.
void _shift_style_scrollbars(ScrollContainer *p_scroll) {
	if (p_scroll == nullptr) {
		return;
	}
	VScrollBar *bar = p_scroll->get_v_scroll_bar();
	if (bar == nullptr) {
		return;
	}
	Ref<StyleBoxFlat> track = _shift_box(Color(0, 0, 0, 0), Color(0, 0, 0, 0), 3, 0, 0, 0);
	track->set_content_margin(SIDE_LEFT, 3);
	track->set_content_margin(SIDE_RIGHT, 3);
	Ref<StyleBoxFlat> grab = _shift_box(Color(kShiftBorder.r, kShiftBorder.g, kShiftBorder.b, 0.92f), Color(0, 0, 0, 0), 3, 0, 0, 0);
	Ref<StyleBoxFlat> grab_hot = _shift_box(Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.85f), Color(0, 0, 0, 0), 3, 0, 0, 0);
	bar->add_theme_style_override("scroll", track);
	bar->add_theme_style_override("scroll_focus", track);
	bar->add_theme_style_override("grabber", grab);
	bar->add_theme_style_override("grabber_highlight", grab_hot);
	bar->add_theme_style_override("grabber_pressed", grab_hot);
}

ShiftTone _shift_tone(const String &p_class) {
	if (p_class == "ok") {
		return { kShiftGreenLight, Color(kShiftGreen.r, kShiftGreen.g, kShiftGreen.b, 0.12f), Color(kShiftGreen.r, kShiftGreen.g, kShiftGreen.b, 0.35f) };
	}
	if (p_class == "run") {
		return { kShiftAmberLight, Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.12f), Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.35f) };
	}
	if (p_class == "hold") {
		return { kShiftRedLight, Color(kShiftRed.r, kShiftRed.g, kShiftRed.b, 0.12f), Color(kShiftRed.r, kShiftRed.g, kShiftRed.b, 0.35f) };
	}
	if (p_class == "blue") {
		return { kShiftBlue, Color(kShiftBlueDeep.r, kShiftBlueDeep.g, kShiftBlueDeep.b, 0.12f), Color(kShiftBlueDeep.r, kShiftBlueDeep.g, kShiftBlueDeep.b, 0.35f) };
	}
	return { kShiftSoft, Color(0.70f, 0.74f, 0.82f, 0.14f), Color(0.70f, 0.74f, 0.82f, 0.32f) };
}

Color _shift_avatar_bg(const String &p_role) {
	const String r = p_role.to_lower();
	if (r.contains("scene") || r.contains("inspect")) {
		return Color(0.204f, 0.827f, 0.600f); // #34D399
	}
	if (r.contains("script") || r.contains("code") || r.contains("coder") || r.contains("write") ||
			r.contains("editor") || r.contains("implement") || r.contains("dev") || r.contains("patch")) {
		return Color(0.984f, 0.749f, 0.141f); // #FBBF24
	}
	if (r.contains("qa") || r.contains("verify") || r.contains("test") || r.contains("check") || r.contains("viewer")) {
		return Color(0.973f, 0.443f, 0.443f); // #F87171
	}
	if (r.contains("ui") || r.contains("visual") || r.contains("guard") || r.contains("orchestr")) {
		return Color(0.376f, 0.647f, 0.980f); // #60A5FA
	}
	if (r.contains("admin") || r.contains("lead") || r.contains("planner")) {
		return Color(0.545f, 0.510f, 0.965f); // #8B82F6
	}
	// Unknown/custom roles still get a stable colored tile rather than a flat
	// gray square, picking from the SHIFT palette by hash.
	static const Color palette[] = {
		Color(0.204f, 0.827f, 0.600f),
		Color(0.984f, 0.749f, 0.141f),
		Color(0.973f, 0.443f, 0.443f),
		Color(0.376f, 0.647f, 0.980f),
		Color(0.545f, 0.510f, 0.965f),
	};
	const int hash = r.is_empty() ? 0 : int(r.hash() & 0x7fffffff);
	return palette[hash % 5];
}

String _shift_role_zh(const String &p_role, const String &p_fallback) {
	const String r = p_role.to_lower();
	if (r == "scene" || r.contains("scene")) {
		return TTR(String::utf8("场景侦察"));
	}
	if (r == "script" || r.contains("script") || r == "coder" || r.contains("code")) {
		return TTR(String::utf8("脚本实现"));
	}
	if (r == "qa" || r.contains("qa") || r.contains("verify") || r.contains("test")) {
		return TTR(String::utf8("视口验证"));
	}
	if (r.contains("orchestr") || r.contains("planner") || r.contains("lead")) {
		return TTR(String::utf8("编排助理"));
	}
	if (r == "admin" || r.contains("admin")) {
		return TTR(String::utf8("管理员"));
	}
	if (r == "viewer" || r.contains("viewer")) {
		return TTR(String::utf8("观察员"));
	}
	if (r == "editor") {
		return TTR(String::utf8("脚本实现"));
	}
	if (r.contains("guard")) {
		return TTR(String::utf8("守卫"));
	}
	if (r == "ui" || r.contains("ui")) {
		return TTR(String::utf8("界面实现"));
	}
	if (r.contains("doc")) {
		return TTR(String::utf8("文档整理"));
	}
	if (r.contains("review")) {
		return TTR(String::utf8("代码审查"));
	}
	if (!p_fallback.strip_edges().is_empty()) {
		return p_fallback.strip_edges();
	}
	return r.is_empty() ? TTR(String::utf8("子代理")) : r;
}

String _shift_status_label(const String &p_status) {
	const String s = p_status.to_lower();
	if (s == "done" || s == "completed" || s == "success" || s == "ok") {
		return TTR(String::utf8("已完成"));
	}
	if (s == "running" || s == "starting" || s == "in_progress" || s == "streaming") {
		return TTR(String::utf8("运行中"));
	}
	if (s == "paused") {
		return TTR(String::utf8("已暂停"));
	}
	if (s == "waiting_approval") {
		return TTR(String::utf8("待审批"));
	}
	if (s == "queued") {
		return TTR(String::utf8("排队中"));
	}
	if (s == "failed" || s == "error") {
		return TTR(String::utf8("失败"));
	}
	if (s == "timeout" || s == "timed_out") {
		return TTR(String::utf8("超时"));
	}
	if (s == "cancelled" || s == "canceled") {
		return TTR(String::utf8("已取消"));
	}
	if (s == "interrupted") {
		return TTR(String::utf8("已中断"));
	}
	return TTR(String::utf8("待命"));
}

String _shift_status_class(const String &p_status) {
	const String s = p_status.to_lower();
	if (s == "done" || s == "completed" || s == "success" || s == "ok") {
		return "ok";
	}
	if (s == "running" || s == "starting" || s == "in_progress" || s == "streaming") {
		return "run";
	}
	if (s == "paused" || s == "waiting_approval" || s == "failed" || s == "error" || s == "timeout" || s == "timed_out" || s == "interrupted") {
		return "hold";
	}
	return "idle";
}

bool _shift_is_terminal(const String &p_status) {
	const String s = p_status.to_lower();
	return s == "done" || s == "completed" || s == "success" || s == "failed" || s == "error" ||
			s == "timeout" || s == "timed_out" || s == "cancelled" || s == "canceled" || s == "interrupted";
}

bool _shift_is_running(const String &p_status) {
	const String s = p_status.to_lower();
	return s == "running" || s == "starting" || s == "in_progress";
}

String _shift_clean_text(const String &p_text, int p_max = 0) {
	String t = p_text.replace("\r", " ").replace("\n", " ").replace("\t", " ").strip_edges();
	while (t.contains("  ")) {
		t = t.replace("  ", " ");
	}
	if (p_max > 0 && t.length() > p_max) {
		t = t.substr(0, p_max - 1).strip_edges() + String::utf8("…");
	}
	return t;
}

String _shift_report_preview(const String &p_text, int p_max = 120) {
	String t = p_text.replace("\r", "");
	t = t.replace(String::utf8("\n- "), String::utf8("\n• ")).replace(String::utf8("\n* "), String::utf8("\n• "));
	t = t.replace("**", "").replace("`", "");
	t = _shift_clean_text(t, 0);
	if (t.length() > p_max) {
		t = t.substr(0, p_max - 1).strip_edges() + String::utf8("…");
	}
	return t;
}

String _shift_task_title(const String &p_display, const String &p_task, int p_max = 30) {
	String title = p_display.strip_edges();
	if (title.is_empty() && !p_task.strip_edges().is_empty()) {
		const String tail = _team_task_tail(p_task).strip_edges();
		const String first = tail.is_empty() ? p_task.strip_edges() : tail;
		title = first;
	}
	title = _shift_clean_text(title, 0);
	if (title.is_empty()) {
		return TTR(String::utf8("未命名任务"));
	}
	// Prefer the first sentence/line as the short task headline.
	const int stop = title.find(String::utf8("。"));
	if (stop > 0 && stop < p_max) {
		title = title.substr(0, stop);
	}
	return _shift_clean_text(title, p_max);
}

String _shift_recent_tool_text(const Dictionary &p_entry) {
	const Array tools = p_entry.get("recent_tools", Array());
	PackedStringArray parts;
	for (int i = tools.size() - 1; i >= 0 && parts.size() < 3; i--) {
		const Variant &tool = tools[i];
		String name;
		String arg;
		if (tool.get_type() == Variant::DICTIONARY) {
			const Dictionary d = tool;
			name = String(d.get("name", d.get("tool", String())));
			arg = String(d.get("args_preview", d.get("summary", d.get("args", String()))));
			if (arg.is_empty()) {
				const Variant args = d.get("args", Variant());
				if (args.get_type() == Variant::DICTIONARY) {
					const Dictionary ad = args;
					if (ad.has("path")) {
						arg = String(ad["path"]).get_file();
					} else if (ad.has("name")) {
						arg = String(ad["name"]);
					} else if (!ad.is_empty()) {
						arg = String(ad.keys()[0]);
					}
				}
			}
		} else {
			name = String(tool);
		}
		if (name.is_empty()) {
			continue;
		}
		if (!arg.is_empty()) {
			parts.push_back(name + String::utf8("(") + _shift_clean_text(arg, 18) + String::utf8(")"));
		} else {
			parts.push_back(name);
		}
	}
	if (parts.is_empty()) {
		return String();
	}
	return String(String::utf8(" · ")).join(parts);
}

String _shift_elapsed_short(int64_t p_ms) {
	if (p_ms <= 0) {
		return String();
	}
	const int64_t seconds = p_ms / 1000;
	if (seconds < 60) {
		return vformat(String::utf8("%ds"), int(seconds));
	}
	if (seconds < 3600) {
		return vformat(String::utf8("%d:%02d"), int(seconds / 60), int(seconds % 60));
	}
	return vformat(String::utf8("%d:%02d:%02d"), int(seconds / 3600), int((seconds % 3600) / 60), int(seconds % 60));
}

String _shift_elapsed_int(int64_t p_ms) {
	if (p_ms <= 0) {
		return String::utf8("0:00");
	}
	const int64_t seconds = p_ms / 1000;
	return vformat(String::utf8("%d:%02d"), int(seconds / 60), int(seconds % 60));
}

void _shift_clear_children(Node *p_node) {
	if (p_node == nullptr) {
		return;
	}
	while (p_node->get_child_count() > 0) {
		Node *child = p_node->get_child(0);
		p_node->remove_child(child);
		child->queue_free();
	}
}

void _shift_ignore_mouse_recursive(Node *p_node) {
	Control *ctrl = Object::cast_to<Control>(p_node);
	if (ctrl != nullptr) {
		ctrl->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_shift_ignore_mouse_recursive(p_node->get_child(i));
	}
}

Ref<Font> _shift_bold_font() {
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor != nullptr) {
		const Ref<Theme> theme = editor->get_editor_theme();
		if (theme.is_valid()) {
			Ref<Font> font = theme->get_font("bold_font", "RichTextLabel");
			if (font.is_valid()) {
				return font;
			}
			font = theme->get_font("bold_font", "Label");
			if (font.is_valid()) {
				return font;
			}
		}
	}
	return Ref<Font>();
}

// Editor code font (JetBrains Mono with CJK fallbacks) for diffs and tool output.
Ref<Font> _shift_mono_font() {
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor != nullptr) {
		const Ref<Theme> theme = editor->get_editor_theme();
		if (theme.is_valid()) {
			Ref<Font> font = theme->get_font("source", "EditorFonts");
			if (font.is_valid()) {
				return font;
			}
		}
	}
	return Ref<Font>();
}

Label *_shift_make_label(const String &p_text, int p_size, const Color &p_color, bool p_bold = false, const String &p_name = String()) {
	Label *label = memnew(Label);
	if (!p_name.is_empty()) {
		label->set_name(p_name);
	}
	label->set_text(p_text);
	const int font_size = _shift_sp(p_size);
	label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, font_size));
	label->add_theme_font_size_override("font_size", font_size);
	label->add_theme_color_override("font_color", p_color);
	if (p_bold) {
		const Ref<Font> bold = _shift_bold_font();
		if (bold.is_valid()) {
			label->add_theme_font_override("font", bold);
		}
	}
	return label;
}

void _shift_style_button(Button *p_button, const Color &p_bg, const Color &p_hover_bg, const Color &p_border,
		const Color &p_fg, int p_radius = 7, int p_pad_x = 10, int p_pad_y = 4) {
	if (p_button == nullptr) {
		return;
	}
	const Ref<StyleBoxFlat> normal = _shift_box(p_bg, p_border, p_radius, p_pad_x, p_pad_y, 1);
	const Ref<StyleBoxFlat> hover = _shift_box(p_hover_bg, p_border.lightened(0.14f), p_radius, p_pad_x, p_pad_y, 1);
	const Ref<StyleBoxFlat> pressed = _shift_box(p_hover_bg.darkened(0.16f), p_border, p_radius, p_pad_x, p_pad_y, 1);
	const Ref<StyleBoxFlat> disabled = _shift_box(Color(p_bg.r, p_bg.g, p_bg.b, 0.4f), Color(p_border.r, p_border.g, p_border.b, 0.35f), p_radius, p_pad_x, p_pad_y, 1);
	// 2px focus ring + tint: stays visible on transparent header/tool rows and
	// meets the focus-appearance contrast guidance without shifting layout.
	Ref<StyleBoxFlat> focus = _shift_box(Color(kShiftBlue.r, kShiftBlue.g, kShiftBlue.b, 0.10f), Color(kShiftBlue.r, kShiftBlue.g, kShiftBlue.b, 0.95f), p_radius, p_pad_x, p_pad_y, 2);
	p_button->add_theme_style_override("normal", normal);
	p_button->add_theme_style_override("hover", hover);
	p_button->add_theme_style_override("pressed", pressed);
	p_button->add_theme_style_override("disabled", disabled);
	p_button->add_theme_style_override("focus", focus);
	p_button->add_theme_color_override("font_color", p_fg);
	p_button->add_theme_color_override("font_hover_color", p_fg);
	p_button->add_theme_color_override("font_pressed_color", p_fg);
	p_button->add_theme_color_override("font_focus_color", p_fg);
	p_button->add_theme_color_override("font_disabled_color", Color(p_fg.r, p_fg.g, p_fg.b, 0.45f));
}

void _shift_apply_rich(RichTextLabel *p_rich, int p_size, const Color &p_color);
void _shift_apply_rich_mono(RichTextLabel *p_rich, int p_size, const Color &p_color);

PanelContainer *_shift_make_avatar(const String &p_glyph, const Color &p_bg, int p_size = 28, int p_font = 12, const String &p_name = String()) {
	PanelContainer *panel = memnew(PanelContainer);
	if (!p_name.is_empty()) {
		panel->set_name(p_name);
	}
	const int avatar_size = _shift_sp(p_size);
	panel->set_custom_minimum_size(Size2(avatar_size, avatar_size));
	panel->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	// The mock uses soft rounded squares, not circles.
	panel->add_theme_style_override("panel", _shift_box(p_bg, Color(1, 1, 1, 0.08f), MAX(5, avatar_size / 4), 0, 0, 1));
	Label *label = _shift_make_label(p_glyph, p_font, Color(0.040f, 0.055f, 0.080f), true);
	label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	label->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	label->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	panel->add_child(label);
	_shift_ignore_mouse_recursive(panel);
	return panel;
}

void _shift_style_pill(PanelContainer *p_pill, Label *p_label, const String &p_text, const String &p_class) {
	if (p_pill == nullptr || p_label == nullptr) {
		return;
	}
	const ShiftTone tone = _shift_tone(p_class);
	p_pill->add_theme_style_override("panel", _shift_box(tone.bg, tone.border, 99, 9, 4, 1));
	p_label->add_theme_color_override("font_color", tone.fg);
	p_label->set_text(p_text);
}

// Borderless dot + text status used in the header/thread bars so those rows
// stay list-like instead of stacking another capsule on every line.
void _shift_style_status_plain(PanelContainer *p_pill, Label *p_label, const String &p_text, const String &p_class) {
	if (p_pill == nullptr || p_label == nullptr) {
		return;
	}
	const ShiftTone tone = _shift_tone(p_class);
	p_pill->add_theme_style_override("panel", _shift_box(Color(0, 0, 0, 0), Color(0, 0, 0, 0), 0, 4, 1, 0));
	p_label->add_theme_color_override("font_color", tone.fg);
	p_label->set_text(p_text);
}

PanelContainer *_shift_make_pill(const String &p_text, const String &p_class, Label **r_label = nullptr, const String &p_name = String(), int p_pad_x = 8) {
	const ShiftTone tone = _shift_tone(p_class);
	PanelContainer *pill = memnew(PanelContainer);
	if (!p_name.is_empty()) {
		pill->set_name(p_name);
	}
	pill->set_h_size_flags(Control::SIZE_SHRINK_CENTER);
	pill->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	// Compact task-row pill so the task title keeps more horizontal room.
	pill->add_theme_style_override("panel", _shift_box(tone.bg, tone.border, 99, p_pad_x, 3, 1));
	Label *label = _shift_make_label(p_text, 10, tone.fg, true);
	label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	pill->add_child(label);
	if (r_label != nullptr) {
		*r_label = label;
	}
	return pill;
}

ProgressBar *_shift_make_progress(const String &p_class, float p_fraction, float p_width = 64.0f, const String &p_name = String()) {
	const ShiftTone tone = _shift_tone(p_class);
	ProgressBar *bar = memnew(ProgressBar);
	if (!p_name.is_empty()) {
		bar->set_name(p_name);
	}
	bar->set_show_percentage(false);
	bar->set_min(0.0);
	bar->set_max(1.0);
	bar->set_step(0.001);
	bar->set_value(CLAMP(p_fraction, 0.0, 1.0));
	bar->set_custom_minimum_size(Size2(p_width, 4));
	bar->set_h_size_flags(Control::SIZE_SHRINK_CENTER);
	bar->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	bar->add_theme_style_override("background", _shift_box(Color(0.18f, 0.20f, 0.24f), Color(0, 0, 0, 0), 99, 0, 0, 0));
	bar->add_theme_style_override("fill", _shift_box(tone.fg, Color(0, 0, 0, 0), 99, 0, 0, 0));
	bar->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	return bar;
}

float _shift_progress_fraction(const Dictionary &p_entry) {
	const String status = String(p_entry.get("status", ""));
	const int max_steps = int(p_entry.get("max_steps", 0));
	const int steps = int(p_entry.get("steps", 0));
	if (max_steps > 0) {
		return CLAMP(float(steps) / float(max_steps), 0.0f, 1.0f);
	}
	return _shift_is_terminal(status) ? 1.0f : 0.15f;
}

String _shift_steps_text(const Dictionary &p_entry) {
	const int max_steps = int(p_entry.get("max_steps", 0));
	const int steps = int(p_entry.get("steps", 0));
	if (max_steps > 0) {
		return vformat(String::utf8("%d/%d"), steps, max_steps);
	}
	return vformat(String::utf8("%d/—"), steps);
}

// Tiny self-drawn three-node branch glyph (avoids missing-glyph tofu in CJK fonts).
// GDCLASS is required: without it the engine never routes NOTIFICATION_DRAW to
// this class's _notification(), so the icon stayed invisible in real captures.
class ShiftBranchIcon : public Control {
	GDCLASS(ShiftBranchIcon, Control);

public:
	ShiftBranchIcon() {
		set_custom_minimum_size(Size2(16, 16));
		set_h_size_flags(Control::SIZE_SHRINK_CENTER);
		set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	}

protected:
	static void _bind_methods() {}
	void _notification(int p_what) {
		if (p_what == NOTIFICATION_DRAW) {
			const Color line = Color(0.72f, 0.78f, 0.88f, 0.95f);
			draw_line(Vector2(5.5f, 8.0f), Vector2(8.6f, 8.0f), line, 1.4f, true);
			draw_line(Vector2(8.6f, 8.0f), Vector2(8.6f, 4.2f), line, 1.4f, true);
			draw_line(Vector2(8.6f, 8.0f), Vector2(8.6f, 11.8f), line, 1.4f, true);
			draw_line(Vector2(8.6f, 4.2f), Vector2(10.6f, 4.2f), line, 1.4f, true);
			draw_line(Vector2(8.6f, 11.8f), Vector2(10.6f, 11.8f), line, 1.4f, true);
			draw_circle(Vector2(4.2f, 8.0f), 2.5f, kShiftBlueDeep);
			draw_circle(Vector2(12.0f, 4.2f), 2.1f, Color(0.16f, 0.82f, 0.54f));
			draw_circle(Vector2(12.0f, 11.8f), 2.1f, kShiftAccent);
		}
	}
};

} // namespace

// Data projection helpers shared by the SHIFT build and render passes.
namespace {

Dictionary _shift_entry_from_dict(const Dictionary &p_src, const String &p_key, bool p_is_queue) {
	Dictionary entry;
	const Array roles = p_src.get("roles", Array());
	String role = roles.is_empty() ? String(p_src.get("role", String())) : String(roles[0]);
	if (role.is_empty()) {
		role = String(p_src.get("role", String()));
	}
	const String child_id = String(p_src.get("child_id", String()));
	entry["key"] = p_key;
	entry["child_id"] = child_id;
	entry["role"] = role;
	entry["role_label"] = _shift_role_zh(role, String(p_src.get("role_label", String())));
	entry["status"] = String(p_src.get("status", p_is_queue ? "queued" : "running"));
	entry["task_full"] = String(p_src.get("task", String()));
	entry["display_task"] = String(p_src.get("display_task", String()));
	entry["task_title"] = _shift_task_title(String(p_src.get("display_task", String())), String(p_src.get("task", String())));
	entry["text"] = String(p_src.get("text", String()));
	entry["error"] = String(p_src.get("error", String()));
	entry["steps"] = int(p_src.get("steps", 0));
	entry["max_steps"] = int(p_src.get("max_steps", 0));
	entry["tool_calls"] = int(p_src.get("tool_call_count", p_src.get("tool_calls", 0)));
	entry["recent_tools"] = p_src.get("recent_tools", Array());
	entry["cards"] = p_src.get("cards", Array());
	entry["pending_write"] = p_src.get("pending_write", Dictionary());
	entry["write_enabled"] = bool(p_src.get("write_enabled", p_src.get("write", false)));
	entry["created_ms"] = int64_t(p_src.get("created_ms", p_src.get("started_ms", 0)));
	entry["started_ms"] = int64_t(p_src.get("started_ms", 0));
	entry["ended_ms"] = int64_t(p_src.get("ended_ms", 0));
	int64_t elapsed = int64_t(p_src.get("elapsed_ms", 0));
	if (elapsed <= 0 && int64_t(entry["ended_ms"]) > 0 && int64_t(entry["started_ms"]) > 0) {
		elapsed = int64_t(entry["ended_ms"]) - int64_t(entry["started_ms"]);
	}
	entry["elapsed_ms"] = MAX<int64_t>(elapsed, 0);
	entry["is_queue"] = p_is_queue;
	return entry;
}

Array _shift_collect_entries(AgentHost *p_host) {
	Array entries;
	if (p_host == nullptr) {
		return entries;
	}
	const String chat_id = p_host->chat_active_id();
	const Array active = p_host->llm_subagents(chat_id);
	const Dictionary roster = p_host->llm_team_roster(chat_id);
	const Array history = roster.get("history", Array());
	const Array queue = roster.get("queue", Array());

	// Active children arrive from a HashMap, so keep their own order stable by
	// created_ms before merging them into the ordered history list.
	struct ActiveItem {
		Dictionary data;
		int64_t created_ms = 0;
		int order = 0;
	};
	Vector<ActiveItem> active_items;
	HashMap<String, int> active_by_id;
	for (int i = 0; i < active.size(); i++) {
		if (active[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		ActiveItem item;
		item.data = active[i];
		item.created_ms = int64_t(item.data.get("created_ms", 0));
		item.order = i;
		active_items.push_back(item);
		if (!String(item.data.get("child_id", String())).is_empty()) {
			active_by_id[String(item.data.get("child_id", String()))] = active_items.size() - 1;
		}
	}
	for (int i = 1; i < active_items.size(); i++) {
		ActiveItem key = active_items[i];
		int j = i - 1;
		while (j >= 0 && (active_items[j].created_ms > key.created_ms || (active_items[j].created_ms == key.created_ms && active_items[j].order > key.order))) {
			active_items.write[j + 1] = active_items[j];
			j--;
		}
		active_items.write[j + 1] = key;
	}
	Vector<bool> consumed;
	consumed.resize(active_items.size());
	for (int i = 0; i < active_items.size(); i++) {
		consumed.write[i] = false;
	}

	for (int i = 0; i < history.size(); i++) {
		if (history[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary h = history[i];
		const String child_id = String(h.get("child_id", String()));
		const String key = !child_id.is_empty() ? String("child:") + child_id : String("hist:") + itos(i);
		Dictionary merged = h;
		if (!child_id.is_empty() && active_by_id.has(child_id)) {
			const int idx = active_by_id[child_id];
			if (idx >= 0 && idx < active_items.size()) {
				consumed.write[idx] = true;
				const Dictionary a = active_items[idx].data;
				// Live values win while a child is still attached to the host.
				const String a_status = String(a.get("status", String()));
				if (!a_status.is_empty()) {
					merged["status"] = a_status;
				}
				for (const char *field : { "steps", "max_steps", "tool_call_count", "elapsed_ms" }) {
					if (a.has(field)) {
						merged[field] = a[field];
					}
				}
				for (const char *field : { "recent_tools", "cards", "text", "error", "pending_write", "task", "display_task", "write_enabled" }) {
					if (a.has(field)) {
						const Variant &v = a[field];
						if (v.get_type() == Variant::ARRAY && Array(v).is_empty()) {
							continue;
						}
						if (v.get_type() == Variant::DICTIONARY && Dictionary(v).is_empty() && String(field) == "pending_write") {
							merged.erase(field);
							continue;
						}
						if (String(field) == "text" && String(v).is_empty() && !String(merged.get(field, "")).is_empty()) {
							continue;
						}
						merged[field] = v;
					}
				}
				// Live entries often omit timestamps; never let a zero wipe out
				// the archived history value.
				for (const char *field : { "created_ms", "started_ms", "ended_ms" }) {
					if (a.has(field)) {
						const int64_t av = int64_t(a[field]);
						const int64_t mv = int64_t(merged.get(field, 0));
						if (av > 0 || mv <= 0) {
							merged[field] = av;
						}
					}
				}
			}
		}
		entries.push_back(_shift_entry_from_dict(merged, key, false));
	}
	for (int i = 0; i < active_items.size(); i++) {
		if (consumed[i]) {
			continue;
		}
		const Dictionary a = active_items[i].data;
		String child_id = String(a.get("child_id", String()));
		if (child_id.is_empty()) {
			child_id = String("anon:") + itos(i);
		}
		entries.push_back(_shift_entry_from_dict(a, String("child:") + child_id, false));
	}
	for (int i = 0; i < queue.size(); i++) {
		if (queue[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary q = queue[i];
		Dictionary q_copy = q;
		q_copy["status"] = "queued";
		String key_id = String(q.get("id", q.get("child_id", String())));
		if (key_id.is_empty()) {
			key_id = itos(i);
		}
		entries.push_back(_shift_entry_from_dict(q_copy, String("queue:") + key_id, true));
	}
	return entries;
}

Dictionary _shift_find_entry(const Array &p_entries, const String &p_key) {
	for (int i = 0; i < p_entries.size(); i++) {
		if (p_entries[i].get_type() == Variant::DICTIONARY && String(Dictionary(p_entries[i]).get("key", String())) == p_key) {
			return p_entries[i];
		}
	}
	return Dictionary();
}

void _shift_apply_rich(RichTextLabel *p_rich, int p_size, const Color &p_color) {
	if (p_rich == nullptr) {
		return;
	}
	// The editor theme gives RichTextLabel an opaque dark "normal" stylebox;
	// SHIFT cards already own the surface, so keep the rich text transparent.
	Ref<StyleBoxEmpty> empty_style;
	empty_style.instantiate();
	p_rich->add_theme_style_override("normal", empty_style);
	p_rich->add_theme_style_override("focus", empty_style);
	const int scaled = _shift_sp(p_size);
	p_rich->add_theme_font_size_override("normal_font_size", scaled);
	p_rich->add_theme_font_size_override("bold_font_size", scaled);
	p_rich->add_theme_font_size_override("italics_font_size", scaled);
	p_rich->add_theme_font_size_override("mono_font_size", scaled);
	p_rich->add_theme_color_override("default_color", p_color);
	p_rich->add_theme_constant_override("line_separation", _shift_sp(p_size >= 13 ? 5 : 4));
}

void _shift_apply_rich_mono(RichTextLabel *p_rich, int p_size, const Color &p_color) {
	_shift_apply_rich(p_rich, p_size, p_color);
	if (p_rich == nullptr) {
		return;
	}
	const Ref<Font> mono = _shift_mono_font();
	if (mono.is_valid()) {
		p_rich->add_theme_font_override("normal_font", mono);
		p_rich->add_theme_font_override("bold_font", mono);
		p_rich->add_theme_font_override("mono_font", mono);
	}
	p_rich->add_theme_constant_override("line_separation", _shift_sp(3));
}

String _shift_card_tool_name(const Dictionary &p_card) {
	return String(p_card.get("tool", p_card.get("name", p_card.get("title", TTR(String::utf8("工具"))))));
}

String _shift_card_tool_summary(const Dictionary &p_card) {
	String summary = String(p_card.get("detail", String()));
	if (summary.is_empty()) {
		summary = String(p_card.get("content", p_card.get("summary", p_card.get("title", String()))));
	}
	if (summary.is_empty()) {
		const Variant args = p_card.get("args", Variant());
		if (args.get_type() == Variant::DICTIONARY) {
			const Dictionary ad = args;
			if (ad.has("path")) {
				summary = String(ad["path"]);
			} else if (!ad.is_empty()) {
				summary = JSON::stringify(ad);
			}
		} else if (args.get_type() == Variant::STRING) {
			summary = String(args);
		}
	}
	return _shift_clean_text(summary, 0);
}

String _shift_card_tool_result(const Dictionary &p_card) {
	const String status = String(p_card.get("status", "ok"));
	String full = String(p_card.get("result_text", String())).strip_edges();
	if (full.is_empty()) {
		const String message = String(p_card.get("content", String())).strip_edges();
		if (!message.is_empty() && message != TTR("Completed") && message != TTR("Waiting for tool result...")) {
			full = message;
		}
	}
	if (full.is_empty()) {
		const Variant args = p_card.get("args", Variant());
		if (args.get_type() == Variant::DICTIONARY && !Dictionary(args).is_empty()) {
			full = JSON::stringify(args, "  ");
		} else if (args.get_type() == Variant::STRING && !String(args).strip_edges().is_empty()) {
			full = String(args);
		}
	}
	if (full.is_empty()) {
		if (status == "running" || status == "streaming") {
			full = TTR(String::utf8("等待工具结果…"));
		} else if (status == "pending") {
			full = TTR(String::utf8("等待审批后执行"));
		} else {
			full = TTR(String::utf8("没有可显示的结果文本"));
		}
	}
	if (full.length() > 4000) {
		full = full.substr(0, 3999) + String::utf8("…");
	}
	return full;
}

// A compact chat-style tool card whose header toggles the full result inline.
Control *_shift_make_tool_row(const Dictionary &p_card, const String &p_key, const Callable &p_on_toggle, bool p_expanded) {
	const String tool_name = _shift_card_tool_name(p_card);
	const String tool_status = String(p_card.get("status", "ok"));
	const bool tool_ok = tool_status == "ok" || tool_status == "done" || tool_status == "success";
	const bool tool_running = tool_status == "running" || tool_status == "streaming";
	const String summary = _shift_card_tool_summary(p_card);
	const String full_text = _shift_card_tool_result(p_card);

	// Every process event is one flat list row: hairline separator, tinted only
	// while running or failed, so scanning the transcript reads top to bottom.
	MarginContainer *wrap = memnew(MarginContainer);
	wrap->set_name("ShiftToolRowWrap");
	wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	wrap->add_theme_constant_override("margin_left", 0);
	wrap->add_theme_constant_override("margin_right", 0);
	wrap->add_theme_constant_override("margin_top", 0);
	wrap->add_theme_constant_override("margin_bottom", 0);

	PanelContainer *line = memnew(PanelContainer);
	line->set_name("ShiftToolRow");
	line->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	const Color row_bg = tool_running ? Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.045f) : (tool_ok ? Color(0, 0, 0, 0) : Color(kShiftRed.r, kShiftRed.g, kShiftRed.b, 0.045f));
	line->add_theme_style_override("panel", _shift_list_box(row_bg, 0, 0, 0, 0));
	wrap->add_child(line);
	VBoxContainer *col = memnew(VBoxContainer);
	col->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	col->add_theme_constant_override("separation", 0);
	line->add_child(col);

	Button *head = memnew(Button);
	head->set_name("ShiftToolHeader");
	head->set_custom_minimum_size(Size2(0, 34));
	head->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	head->set_focus_mode(Control::FOCUS_ALL);
	head->set_default_cursor_shape(Control::CURSOR_POINTING_HAND);
	head->set_tooltip_text(full_text);
	_shift_style_button(head, Color(0, 0, 0, 0), Color(1, 1, 1, 0.045f), Color(1, 1, 1, 0.07f), kShiftText, 0, 0, 0);
	if (p_on_toggle.is_valid()) {
		head->connect("pressed", p_on_toggle);
	}
	col->add_child(head);

	MarginContainer *hm = memnew(MarginContainer);
	hm->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	hm->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	hm->add_theme_constant_override("margin_left", 10);
	hm->add_theme_constant_override("margin_right", 8);
	hm->add_theme_constant_override("margin_top", 6);
	hm->add_theme_constant_override("margin_bottom", 6);
	head->add_child(hm);
	HBoxContainer *h = memnew(HBoxContainer);
	h->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	h->add_theme_constant_override("separation", 8);
	hm->add_child(h);
	// Glyph + color: success/running/failure must not rely on hue alone.
	const Color dot_color = tool_running ? kShiftAmber : (tool_ok ? kShiftGreenLight : kShiftRed);
	const String status_glyph = tool_running ? String::utf8("●") : (tool_ok ? String::utf8("✓") : String::utf8("✕"));
	Label *glyph_label = _shift_make_label(status_glyph, 10, dot_color, true);
	glyph_label->set_custom_minimum_size(Size2(12, 0));
	h->add_child(glyph_label);
	h->add_child(_shift_make_label(tool_name, 12, tool_ok ? kShiftSoft : (tool_running ? kShiftBright : kShiftRedLight), true));
	if (!summary.is_empty()) {
		Label *sl = _shift_make_label(_shift_clean_text(summary, 120), 11, kShiftMuted, false);
		sl->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		sl->set_clip_text(true);
		sl->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		sl->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		h->add_child(sl);
	} else {
		Control *sp = memnew(Control);
		sp->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		sp->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		h->add_child(sp);
	}
	const int64_t elapsed = int64_t(p_card.get("elapsed_ms", p_card.get("ms", 0)));
	if (elapsed > 0) {
		h->add_child(_shift_make_label(_shift_elapsed_short(elapsed), 10, kShiftMuted, false));
	}
	Label *chev = _shift_make_label(p_expanded ? String::utf8("▾") : String::utf8("▸"), 10, kShiftMuted, false);
	h->add_child(chev);
	_shift_ignore_mouse_recursive(hm);

	if (p_expanded) {
		MarginContainer *dm = memnew(MarginContainer);
		dm->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		dm->add_theme_constant_override("margin_left", 30);
		dm->add_theme_constant_override("margin_right", 8);
		dm->add_theme_constant_override("margin_top", 0);
		dm->add_theme_constant_override("margin_bottom", 8);
		col->add_child(dm);
		// Output lives on its own darker code surface so it reads as data, not
		// as more chat prose.
		PanelContainer *detail_surface = memnew(PanelContainer);
		detail_surface->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		detail_surface->add_theme_style_override("panel", _shift_box(Color(0.055f, 0.060f, 0.070f), Color(kShiftBorderSoft.r, kShiftBorderSoft.g, kShiftBorderSoft.b, 0.55f), 6, 10, 8, 1));
		dm->add_child(detail_surface);
		RichTextLabel *detail = memnew(RichTextLabel);
		detail->set_name("ShiftToolDetail");
		detail->set_use_bbcode(false);
		detail->set_fit_content(true);
		detail->set_scroll_active(false);
		detail->set_selection_enabled(true);
		detail->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
		detail->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		_shift_apply_rich_mono(detail, 10, kShiftSoft);
		detail->set_text(full_text);
		detail_surface->add_child(detail);
	}
	(void)p_key;
	return wrap;
}

String _shift_approval_diff_text(const Dictionary &p_approval) {
	const Variant args_value = p_approval.get("args", p_approval.get("arguments", Variant()));
	if (args_value.get_type() != Variant::DICTIONARY) {
		return String(args_value).strip_edges();
	}
	const Dictionary args = args_value;
	const String patch = String(args.get("patch", String()));
	if (!patch.strip_edges().is_empty()) {
		return patch;
	}
	String out;
	if (args.has("files") && args.get("files", Variant()).get_type() == Variant::ARRAY) {
		const Array files = args.get("files", Array());
		for (int i = 0; i < files.size(); i++) {
			if (files[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary f = files[i];
			const String fpath = String(f.get("path", String()));
			const String fpatch = String(f.get("patch", String()));
			if (!fpatch.strip_edges().is_empty()) {
				out += fpatch + "\n";
				continue;
			}
			out += String::utf8("+++ b/") + fpath + "\n";
			const String fcontent = String(f.get("content", String()));
			if (!fcontent.is_empty()) {
				const PackedStringArray flines = fcontent.split("\n");
				for (int l = 0; l < flines.size() && l < 200; l++) {
					out += String::utf8("+") + flines[l] + "\n";
				}
			}
		}
		if (!out.is_empty()) {
			return out;
		}
	}
	const String content = String(args.get("content", String()));
	if (!content.is_empty() || args.has("content")) {
		const String path = String(args.get("path", String()));
		out += String::utf8("+++ b/") + path + "\n";
		const PackedStringArray clines = content.split("\n");
		for (int l = 0; l < clines.size() && l < 200; l++) {
			out += String::utf8("+") + clines[l] + "\n";
		}
		return out;
	}
	if (args.has("operations") && args.get("operations", Variant()).get_type() == Variant::ARRAY) {
		const Array ops = args.get("operations", Array());
		for (int i = 0; i < ops.size() && i < 20; i++) {
			out += JSON::stringify(ops[i], "  ") + "\n";
		}
		if (!out.is_empty()) {
			return out;
		}
	}
	return JSON::stringify(args, "  ");
}

String _shift_diff_bbcode(const String &p_diff) {
	const PackedStringArray lines = p_diff.split("\n");
	String bb;
	int shown = 0;
	for (int i = 0; i < lines.size(); i++) {
		const String line = lines[i];
		if (shown >= 260) {
			bb += String::utf8("[color=#B4A1C6]…[/color]");
			break;
		}
		if (line.is_empty() && i == lines.size() - 1) {
			continue;
		}
		String color = "#DCCAE9";
		if (line.begins_with("+++") || line.begins_with("---")) {
			color = "#FDF8FE";
		} else if (line.begins_with("@@")) {
			color = "#8FE6FF";
		} else if (line.begins_with("+")) {
			color = "#86EFAC";
		} else if (line.begins_with("-")) {
			color = "#FCA5A5";
		}
		const String safe = line.replace("[", "[lb]");
		bb += "[color=" + color + "]" + safe + "[/color]\n";
		shown++;
	}
	return bb.strip_edges();
}

// Plan checklist: flat list row group aligned with the tool rows. Steps keep a
// glyph + text state so progress never relies on color alone.
String _shift_plan_step_glyph(const String &p_state) {
	const String s = p_state.to_lower();
	if (s == "done" || s == "completed" || s == "passed" || s == "ok") {
		return String::utf8("✓");
	}
	if (s == "running" || s == "active" || s == "in_progress") {
		return String::utf8("●");
	}
	if (s == "failed" || s == "error") {
		return String::utf8("✕");
	}
	if (s == "skipped") {
		return String::utf8("–");
	}
	return String::utf8("○");
}

Color _shift_plan_step_color(const String &p_state) {
	const String s = p_state.to_lower();
	if (s == "done" || s == "completed" || s == "passed" || s == "ok") {
		return kShiftGreenLight;
	}
	if (s == "running" || s == "active" || s == "in_progress") {
		return kShiftAmber;
	}
	if (s == "failed" || s == "error") {
		return kShiftRed;
	}
	return kShiftMuted;
}

Control *_shift_make_plan_block(const Dictionary &p_card, const Callable &p_on_toggle, bool p_expanded) {
	const Array steps = p_card.get("steps", Array());
	int total = 0;
	int done = 0;
	int failed = 0;
	for (int i = 0; i < steps.size(); i++) {
		if (steps[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		total++;
		const String st = String(Dictionary(steps[i]).get("state", "pending")).to_lower();
		if (st == "done" || st == "completed" || st == "passed" || st == "ok") {
			done++;
		} else if (st == "failed" || st == "error") {
			failed++;
		}
	}
	MarginContainer *section = memnew(MarginContainer);
	section->set_name("ShiftPlanSection");
	section->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	section->add_theme_constant_override("margin_left", 0);
	section->add_theme_constant_override("margin_right", 0);
	section->add_theme_constant_override("margin_top", 0);
	section->add_theme_constant_override("margin_bottom", 0);
	VBoxContainer *list = memnew(VBoxContainer);
	list->set_name("ShiftPlanList");
	list->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	list->add_theme_constant_override("separation", 0);
	section->add_child(list);

	// Header is one hairline row; steps continue the same list underneath.
	PanelContainer *head_panel = memnew(PanelContainer);
	head_panel->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	head_panel->add_theme_style_override("panel", _shift_list_box(Color(0, 0, 0, 0), 0, 0, 0, 0));
	list->add_child(head_panel);
	Button *head = memnew(Button);
	head->set_name("ShiftPlanHeader");
	head->set_custom_minimum_size(Size2(0, 34));
	head->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	head->set_focus_mode(Control::FOCUS_ALL);
	head->set_default_cursor_shape(Control::CURSOR_POINTING_HAND);
	head->set_tooltip_text(TTR(String::utf8("点击展开或收起计划")));
	_shift_style_button(head, Color(0, 0, 0, 0), Color(1, 1, 1, 0.045f), Color(1, 1, 1, 0.07f), kShiftText, 0, 0, 0);
	if (p_on_toggle.is_valid()) {
		head->connect("pressed", p_on_toggle);
	}
	head_panel->add_child(head);
	MarginContainer *hm = memnew(MarginContainer);
	hm->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	hm->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	hm->add_theme_constant_override("margin_left", 10);
	hm->add_theme_constant_override("margin_right", 8);
	hm->add_theme_constant_override("margin_top", 6);
	hm->add_theme_constant_override("margin_bottom", 6);
	head->add_child(hm);
	HBoxContainer *h = memnew(HBoxContainer);
	h->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	h->add_theme_constant_override("separation", 7);
	hm->add_child(h);
	h->add_child(_shift_make_label(String::utf8("▤"), 11, kShiftBlue, true));
	h->add_child(_shift_make_label(TTR(String::utf8("计划")), 11, kShiftBlue, true));
	String plan_title = String(p_card.get("title", String())).strip_edges();
	if (plan_title.is_empty()) {
		plan_title = TTR(String::utf8("任务计划"));
	}
	Label *title_label = _shift_make_label(_shift_clean_text(plan_title, 60), 12, kShiftBright, true);
	title_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	title_label->set_clip_text(true);
	title_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	title_label->set_tooltip_text(plan_title);
	h->add_child(title_label);
	String summary = TTR(String::utf8("{done}/{total} 步")).format(Dictionary({ { "done", done }, { "total", total } }));
	if (failed > 0) {
		summary += TTR(String::utf8(" · {failed} 失败")).format(Dictionary({ { "failed", failed } }));
	}
	const Color summary_color = failed > 0 ? kShiftRedLight : (total > 0 && done >= total ? kShiftGreenLight : kShiftMuted);
	h->add_child(_shift_make_label(summary, 11, summary_color, false));
	h->add_child(_shift_make_label(p_expanded ? String::utf8("▾") : String::utf8("▸"), 10, kShiftMuted, false));
	_shift_ignore_mouse_recursive(hm);

	if (p_expanded && total > 0) {
		MarginContainer *pm = memnew(MarginContainer);
		pm->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		pm->add_theme_constant_override("margin_left", 30);
		pm->add_theme_constant_override("margin_right", 10);
		pm->add_theme_constant_override("margin_top", 2);
		pm->add_theme_constant_override("margin_bottom", 6);
		list->add_child(pm);
		const String cls = failed > 0 ? String("hold") : (done >= total ? String("ok") : String("blue"));
		ProgressBar *bar = _shift_make_progress(cls, float(done) / float(total), 1.0f, "ShiftPlanProgress");
		bar->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		bar->set_custom_minimum_size(Size2(0, 3));
		pm->add_child(bar);
		for (int i = 0; i < steps.size(); i++) {
			if (steps[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary step = steps[i];
			const String st = String(step.get("state", "pending")).to_lower();
			const String intent = String(step.get("intent", String())).strip_edges();
			const String tool = String(step.get("tool", String())).strip_edges();
			const bool is_running = st == "running" || st == "active" || st == "in_progress";
			const bool is_failed = st == "failed" || st == "error";
			// Active/failed steps get a faint tint on the same flat list row;
			// there are no nested cards or chips.
			PanelContainer *step_row = memnew(PanelContainer);
			step_row->set_name("ShiftPlanStepRow");
			step_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			const Color step_bg = is_running ? Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.045f) : (is_failed ? Color(kShiftRed.r, kShiftRed.g, kShiftRed.b, 0.04f) : Color(0, 0, 0, 0));
			step_row->add_theme_style_override("panel", _shift_list_box(step_bg, 6, 6, 4, 4));
			HBoxContainer *row = memnew(HBoxContainer);
			row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			row->add_theme_constant_override("separation", 7);
			step_row->add_child(row);
			Label *glyph = _shift_make_label(_shift_plan_step_glyph(st), 10, _shift_plan_step_color(st), true);
			glyph->set_custom_minimum_size(Size2(14, 0));
			glyph->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
			row->add_child(glyph);
			const String intent_text = intent.is_empty() ? TTR(String::utf8("未命名步骤")) : intent;
			Label *txt = _shift_make_label(_shift_clean_text(intent_text, 96), 12,
					is_failed ? kShiftRedLight : (is_running ? kShiftBright : kShiftSoft), is_running);
			txt->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			txt->set_clip_text(true);
			txt->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			String tip = intent_text;
			if (!tool.is_empty()) {
				tip += String::utf8(" · ") + tool;
			}
			txt->set_tooltip_text(tip);
			row->add_child(txt);
			if (!tool.is_empty()) {
				Label *tool_label = _shift_make_label(tool, 10, kShiftMuted, false);
				tool_label->set_custom_minimum_size(Size2(96, 0));
				tool_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
				tool_label->set_clip_text(true);
				tool_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				tool_label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				tool_label->set_tooltip_text(tool);
				row->add_child(tool_label);
			}
			list->add_child(step_row);
		}
	}
	return section;
}

bool _shift_is_internal_plan_note(const String &p_text) {
	static const char *prefixes[] = {
		"All plan steps are done.",
		"The plan is complete.",
		"task.verify failed.",
		"Some acceptance criteria are still failing.",
		"One or more plan steps failed.",
	};
	for (const char *prefix : prefixes) {
		if (p_text.begins_with(String(prefix))) {
			return true;
		}
	}
	return false;
}

String _shift_artifact_kind_zh(const String &p_path) {
	const String ext = p_path.get_extension().to_lower();
	if (ext == "tscn" || ext == "scn") {
		return TTR(String::utf8("场景"));
	}
	if (ext == "gd" || ext == "cs" || ext == "gdshader" || ext == "shader") {
		return TTR(String::utf8("脚本"));
	}
	if (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "webp" || ext == "svg") {
		return TTR(String::utf8("图片"));
	}
	if (ext == "tres" || ext == "res") {
		return TTR(String::utf8("资源"));
	}
	return TTR(String::utf8("文件"));
}

Color _shift_artifact_kind_color(const String &p_path) {
	const String ext = p_path.get_extension().to_lower();
	if (ext == "tscn" || ext == "scn") {
		return kShiftAccentLight;
	}
	if (ext == "gd" || ext == "cs" || ext == "gdshader" || ext == "shader") {
		return kShiftBlue;
	}
	if (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "webp" || ext == "svg") {
		return kShiftGreenLight;
	}
	if (ext == "tres" || ext == "res") {
		return kShiftAmberLight;
	}
	return kShiftMuted;
}

PanelContainer *_shift_make_artifact_row(const Dictionary &p_res, const Callable &p_open, const Callable &p_reveal) {
	const String path = String(p_res.get("path", String()));
	PanelContainer *row = memnew(PanelContainer);
	row->set_name("ShiftArtifactRow");
	row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	row->add_theme_style_override("panel", _shift_list_box(Color(0, 0, 0, 0), 8, 6, 4, 4));
	HBoxContainer *h = memnew(HBoxContainer);
	h->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	h->add_theme_constant_override("separation", 7);
	row->add_child(h);
	// Flat kind label: scenes pink, scripts cyan, images green — no badge box.
	const Color kind_color = _shift_artifact_kind_color(path);
	Label *kind = _shift_make_label(_shift_artifact_kind_zh(path), 9, kind_color, true);
	kind->set_custom_minimum_size(Size2(28, 0));
	kind->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	h->add_child(kind);
	const String file_name = path.get_file().is_empty() ? path : path.get_file();
	Label *name = _shift_make_label(file_name, 12, kShiftBright, true);
	name->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	name->set_custom_minimum_size(Size2(100, 0));
	name->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	name->set_clip_text(true);
	name->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	name->set_tooltip_text(path);
	h->add_child(name);
	String dir = path.get_base_dir().trim_prefix("res://");
	if (dir.is_empty()) {
		dir = String("res://");
	}
	Label *dir_label = _shift_make_label(dir, 10, kShiftMuted, false);
	dir_label->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	dir_label->set_custom_minimum_size(Size2(66, 0));
	dir_label->set_h_size_flags(Control::SIZE_FILL);
	dir_label->set_clip_text(true);
	dir_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	dir_label->set_tooltip_text(path.get_base_dir());
	h->add_child(dir_label);
	const int added = int(p_res.get("added", 0));
	const int removed = int(p_res.get("removed", 0));
	if (added > 0) {
		h->add_child(_shift_make_label(vformat(String::utf8("+%d"), added), 10, kShiftGreenLight, true));
	}
	if (removed > 0) {
		h->add_child(_shift_make_label(vformat(String::utf8("−%d"), removed), 10, kShiftRedLight, true));
	}
	if (bool(p_res.get("staged", false))) {
		h->add_child(_shift_make_label(TTR(String::utf8("待审")), 10, kShiftAmberLight, true));
	}
	Button *open = memnew(Button);
	open->set_name("ShiftArtifactOpen");
	open->set_text(TTR(String::utf8("打开")));
	open->set_focus_mode(Control::FOCUS_ALL);
	open->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	open->set_default_cursor_shape(Control::CURSOR_POINTING_HAND);
	open->add_theme_font_size_override("font_size", _shift_sp(10));
	_shift_style_button(open, Color(0, 0, 0, 0), Color(kShiftBlue.r, kShiftBlue.g, kShiftBlue.b, 0.12f), Color(0, 0, 0, 0), kShiftBlue, 4, 6, 2);
	if (p_open.is_valid()) {
		open->connect("pressed", p_open);
	}
	h->add_child(open);
	Button *reveal = memnew(Button);
	reveal->set_name("ShiftArtifactReveal");
	reveal->set_text(TTR(String::utf8("定位")));
	reveal->set_focus_mode(Control::FOCUS_ALL);
	reveal->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	reveal->set_default_cursor_shape(Control::CURSOR_POINTING_HAND);
	reveal->set_tooltip_text(TTR(String::utf8("在文件系统中定位")));
	reveal->add_theme_font_size_override("font_size", _shift_sp(10));
	_shift_style_button(reveal, Color(0, 0, 0, 0), Color(1, 1, 1, 0.06f), Color(0, 0, 0, 0), kShiftMuted, 4, 6, 2);
	reveal->add_theme_color_override("font_hover_color", kShiftSoft);
	if (p_reveal.is_valid()) {
		reveal->connect("pressed", p_reveal);
	}
	h->add_child(reveal);
	return row;
}

Control *_shift_make_queued_row(const Dictionary &p_item, const Callable &p_cancel) {
	const String full = String(p_item.get("prompt", String())).strip_edges();
	String preview = _shift_clean_text(full.replace("\n", " "), 120);
	if (preview.is_empty()) {
		preview = TTR(String::utf8("（无文本）"));
	}
	MarginContainer *wrap = memnew(MarginContainer);
	wrap->set_name("ShiftQueuedRowWrap");
	wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	wrap->add_theme_constant_override("margin_top", 0);
	wrap->add_theme_constant_override("margin_bottom", 0);
	PanelContainer *row = memnew(PanelContainer);
	row->set_name("ShiftQueuedRow");
	row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	// Queued steers are one amber-tinted list row: visibly waiting, not yet
	// part of the transcript.
	row->add_theme_style_override("panel", _shift_list_box(Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.04f), 10, 6, 5, 6));
	wrap->add_child(row);
	HBoxContainer *h = memnew(HBoxContainer);
	h->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	h->add_theme_constant_override("separation", 8);
	row->add_child(h);
	h->add_child(_shift_make_label(String::utf8("◷"), 11, kShiftAmber, true));
	h->add_child(_shift_make_label(TTR(String::utf8("已排队")), 11, kShiftAmberLight, true));
	Label *txt = _shift_make_label(preview, 12, kShiftText, false);
	txt->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	txt->set_clip_text(true);
	txt->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	txt->set_tooltip_text(full);
	h->add_child(txt);
	const Array attachments = p_item.get("attachments", Array());
	if (!attachments.is_empty()) {
		h->add_child(_shift_make_label(TTR(String::utf8("+{count} 附件")).format(Dictionary({ { "count", attachments.size() } })), 10, kShiftMuted, false));
	}
	Button *cancel = memnew(Button);
	cancel->set_name("ShiftQueuedCancel");
	cancel->set_text(TTR(String::utf8("取消")));
	cancel->set_focus_mode(Control::FOCUS_ALL);
	cancel->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	cancel->set_default_cursor_shape(Control::CURSOR_POINTING_HAND);
	cancel->set_tooltip_text(TTR(String::utf8("从下一步队列移除")));
	cancel->add_theme_font_size_override("font_size", _shift_sp(10));
	_shift_style_button(cancel, Color(0, 0, 0, 0), Color(kShiftRed.r, kShiftRed.g, kShiftRed.b, 0.12f), Color(0, 0, 0, 0), kShiftMuted, 4, 6, 2);
	cancel->add_theme_color_override("font_hover_color", kShiftRedLight);
	if (p_cancel.is_valid()) {
		cancel->connect("pressed", p_cancel);
	}
	h->add_child(cancel);
	return wrap;
}

} // namespace

} // namespace agent

#endif // TOOLS_ENABLED
