/**************************************************************************/
/*  agent_dock_shift.cpp                                                  */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* SHIFT (String::utf8("值班台")) front-end for the Agent dock.                          */
/*                                                                        */
/* The legacy chat widgets remain in the tree for automation probes, but  */
/* SHIFT owns the visible surface: top bar, thread bar, bubble transcript */
/* with subagent report bubbles, collapsible task drawer above the        */
/* approval bar / composer, and a subagent overlay with full threads.     */
/**************************************************************************/

#include "ui/dock/agent_dock.h"

#ifdef TOOLS_ENABLED

#include "core/io/json.h"
#include "ui/widgets/agent_atmosphere_control.h"
#include "core/input/input_event.h"
#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/string/translation_server.h"
#include "editor/editor_interface.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/color_rect.h"
#include "scene/main/canvas_layer.h"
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
#include "scene/resources/font.h"
#include "scene/resources/style_box.h"
#include "scene/resources/style_box_flat.h"
#include "scene/resources/style_box_line.h"
#include "scene/resources/theme.h"
#include "agent_host.h"
#include "ui/shared/ui_detail.h"
#include "ui/shared/ui_theme_variants.h"

namespace agent {

using namespace ui_detail;

namespace {

// Sakura Night palette: plum base with hot-pink primary accent and cyan
// secondary accent (matches the classic agent dock colours). Green is kept
// only for semantic "ok" states.
const Color kShiftBg(0.090f, 0.063f, 0.125f); // #171020
const Color kShiftTop(0.118f, 0.086f, 0.165f); // #1E162A
const Color kShiftCard(0.149f, 0.106f, 0.204f); // #261B34
const Color kShiftCardAlt(0.110f, 0.075f, 0.153f); // #1C1327
const Color kShiftBorder(0.302f, 0.204f, 0.384f); // #4D3462
const Color kShiftBorderSoft(0.212f, 0.145f, 0.282f); // #362548
const Color kShiftInputBorder(0.251f, 0.176f, 0.345f); // #402D58
const Color kShiftText(0.941f, 0.902f, 0.965f); // #F0E6F6
const Color kShiftBright(0.992f, 0.972f, 0.996f); // #FDF8FE
const Color kShiftSoft(0.863f, 0.792f, 0.914f); // #DCCAE9
const Color kShiftMuted(0.706f, 0.631f, 0.776f); // #B4A1C6
const Color kShiftAccent(1.0f, 0.165f, 0.592f); // #FF2A97
const Color kShiftAccentHover(1.0f, 0.373f, 0.686f); // #FF5FAF
const Color kShiftAccentLight(1.0f, 0.639f, 0.827f); // #FFA3D3
const Color kShiftAccentInk(1.0f, 0.972f, 0.988f); // #FFFAFC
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

// Floating overlays (permission picker, composer card) borrow the same soft
// dark-plum shadow so they lift off the flat SHIFT surface.
Ref<StyleBoxFlat> _shift_elevated_box(const Color &p_bg, const Color &p_border, int p_radius, int p_pad_x = 0, int p_pad_y = 0) {
	Ref<StyleBoxFlat> box = _shift_box(p_bg, p_border, p_radius, p_pad_x, p_pad_y, 1);
	box->set_shadow_color(Color(0.02f, 0.01f, 0.03f, 0.55f));
	box->set_shadow_size(16);
	box->set_shadow_offset(Vector2(0, 4));
	return box;
}

// Thin plum scrollbars so scrollable lists read as part of the Sakura surface
// instead of falling back to the stock grey track.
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
	return { kShiftSoft, Color(0.78f, 0.68f, 0.85f, 0.14f), Color(0.78f, 0.68f, 0.85f, 0.32f) };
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
		Color(0.204f, 0.827f, 0.600f), Color(0.984f, 0.749f, 0.141f),
		Color(0.973f, 0.443f, 0.443f), Color(0.376f, 0.647f, 0.980f),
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
	Label *label = _shift_make_label(p_glyph, p_font, Color(0.102f, 0.043f, 0.125f), true);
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
	bar->add_theme_style_override("background", _shift_box(Color(0.165f, 0.110f, 0.205f), Color(0, 0, 0, 0), 99, 0, 0, 0));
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
			const Color line = Color(0.80f, 0.61f, 0.89f, 0.95f);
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

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------

void AgentDock::_build_shift_ui() {
	// --- Header: avatar + title + "对话" tab + subagent button + status -----
	if (header_panel != nullptr) {
		// One flat plum surface for header, feed, task bar and composer; hairline
		// dividers carry the structure instead of shifting background colors.
		header_panel->add_theme_style_override("panel", _shift_box_side(kShiftBg, kShiftBorderSoft, 0, 16, 10, 0, 0, 1, SIDE_BOTTOM));
		header_panel->set_custom_minimum_size(Size2(0, 58));
	}
	HBoxContainer *header_row = nullptr;
	if (header_panel != nullptr && header_panel->get_child_count() > 0) {
		header_row = Object::cast_to<HBoxContainer>(header_panel->get_child(0));
	}
	if (header_row != nullptr) {
		// The SHIFT dock lives in a compact right column (about 24% of the
		// viewport), so the header keeps only the essential controls visible at
		// all times instead of letting labels push the column past 800px.
		header_row->add_theme_constant_override("separation", 3);

		if (history_button != nullptr && history_button->get_parent() != nullptr) {
			history_button->get_parent()->remove_child(history_button);
		}
		if (new_chat_button != nullptr && new_chat_button->get_parent() != nullptr) {
			new_chat_button->get_parent()->remove_child(new_chat_button);
		}
		if (chat_team_badge != nullptr) {
			chat_team_badge->set_visible(false);
		}
		if (session_title_label != nullptr) {
			session_title_label->set_custom_minimum_size(Size2(0, 0));
			session_title_label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 18));
			session_title_label->add_theme_font_size_override("font_size", 18);
			session_title_label->add_theme_color_override("font_color", kShiftBright);
			const Ref<Font> bold = _shift_bold_font();
			if (bold.is_valid()) {
				session_title_label->add_theme_font_override("font", bold);
			}
			session_title_label->set_text(TTR(String::utf8("值班台")));
			session_title_label->set_clip_text(true);
			session_title_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		}
		if (session_meta_label != nullptr) {
			session_meta_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
			session_meta_label->add_theme_font_size_override("font_size", 13);
			session_meta_label->add_theme_color_override("font_color", kShiftMuted);
			session_meta_label->set_clip_text(true);
			session_meta_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		}
		VBoxContainer *title_box = session_title_label != nullptr
				? Object::cast_to<VBoxContainer>(session_title_label->get_parent()->get_parent())
				: nullptr;
		if (title_box != nullptr) {
			title_box->add_theme_constant_override("separation", -3);
			title_box->set_custom_minimum_size(Size2(88, 0));
			title_box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			Node *old_pill = title_box->find_child("AgentStatusPill", true, false);
			if (old_pill != nullptr) {
				Control *old_ctrl = Object::cast_to<Control>(old_pill);
				if (old_ctrl != nullptr) {
					old_ctrl->set_visible(false);
				}
			}
			// Drop legacy subtitle text such as "No session"; SHIFT owns it. The compact
// header keeps only the single-line title so it stays crisp at ~460px.
			if (session_meta_label != nullptr) {
				session_meta_label->set_text(TTR(String::utf8("主助手 & 子代理")));
				session_meta_label->set_visible(false);
			}
		}

		shift_header_avatar = _shift_make_avatar(TTR(String::utf8("值")), kShiftAccent, 28, 13, "ShiftHeaderAvatar");
		header_row->add_child(shift_header_avatar);
		header_row->move_child(shift_header_avatar, 0);

		shift_header_tab = memnew(PanelContainer);
		shift_header_tab->set_name("ShiftHeaderTab");
		Ref<StyleBoxFlat> tab_box = _shift_box(Color(0, 0, 0, 0), Color(0, 0, 0, 0), 0, 2, 0, 0);
		tab_box->set_border_width(SIDE_BOTTOM, 2);
		tab_box->set_border_color(kShiftAccent);
		tab_box->set_content_margin(SIDE_TOP, 13);
		tab_box->set_content_margin(SIDE_BOTTOM, 12);
		shift_header_tab->add_theme_style_override("panel", tab_box);
		shift_header_tab->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		Label *tab_label = _shift_make_label(TTR(String::utf8("对话")), 10, kShiftBright, true);
		shift_header_tab->add_child(tab_label);
		header_row->add_child(shift_header_tab);
		header_row->move_child(shift_header_tab, MIN(2, header_row->get_child_count() - 1));

		shift_subagents_button = memnew(Button);
		shift_subagents_button->set_name("ShiftSubagentsButton");
		shift_subagents_button->set_custom_minimum_size(Size2(58, 34));
		shift_subagents_button->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		shift_subagents_button->set_tooltip_text(TTR(String::utf8("查看所有子代理")));
		shift_subagents_button->connect("pressed", callable_mp(this, &AgentDock::_on_shift_subagents_pressed));
		_shift_style_button(shift_subagents_button, Color(0, 0, 0, 0), Color(1, 1, 1, 0.055f), Color(0, 0, 0, 0), kShiftText, 6, 8, 5);
		MarginContainer *sub_overlay = memnew(MarginContainer);
		sub_overlay->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
		sub_overlay->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		sub_overlay->add_theme_constant_override("margin_left", 4);
		sub_overlay->add_theme_constant_override("margin_right", 4);
		HBoxContainer *sub_row = memnew(HBoxContainer);
		sub_row->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		sub_row->set_alignment(BoxContainer::ALIGNMENT_CENTER);
		sub_row->add_theme_constant_override("separation", 4);
		sub_overlay->add_child(sub_row);
		sub_row->add_child(memnew(ShiftBranchIcon));
		Label *sub_text = _shift_make_label(TTR(String::utf8("子代理")), 11, kShiftText, true);
		sub_text->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		sub_text->set_visible(false);
		sub_row->add_child(sub_text);
		PanelContainer *count_pill = memnew(PanelContainer);
		count_pill->set_name("ShiftSubagentsCountPill");
		count_pill->set_custom_minimum_size(Size2(22, 20));
		count_pill->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		count_pill->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		count_pill->add_theme_style_override("panel", _shift_box(kShiftAccent, Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.55f), 10, 4, 1, 1));
		shift_subagents_count_label = _shift_make_label("0", 10, kShiftAccentInk, true);
		shift_subagents_count_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
		shift_subagents_count_label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		count_pill->add_child(shift_subagents_count_label);
		sub_row->add_child(count_pill);
		Label *caret = _shift_make_label(String::utf8("▼"), 8, kShiftMuted, true);
		caret->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		caret->set_visible(false);
		sub_row->add_child(caret);
		shift_subagents_button->add_child(sub_overlay);
		header_row->add_child(shift_subagents_button);
		header_row->move_child(shift_subagents_button, MIN(3, header_row->get_child_count() - 1));

		Control *spacer = memnew(Control);
		spacer->set_name("ShiftHeaderSpacer");
		spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		spacer->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		header_row->add_child(spacer);
		// Keep header_meta as the trailing group (settings / more).
		Node *header_meta_node = header_row->find_child("AgentHeaderMeta", true, false);
		if (header_meta_node == nullptr && header_settings != nullptr) {
			header_meta_node = header_settings->get_parent();
		}
		if (header_meta_node != nullptr && header_meta_node->get_parent() == header_row) {
			header_row->move_child(header_meta_node, header_row->get_child_count() - 1);
		}

		shift_header_status_pill = _shift_make_pill(TTR(String::utf8("● 待命")), "ok", &shift_header_status_label, "ShiftHeaderStatusPill");
		shift_header_status_label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 10));
		shift_header_status_label->add_theme_font_size_override("font_size", 13);
		header_row->add_child(shift_header_status_pill);
		int pill_index = header_meta_node != nullptr && header_meta_node->get_parent() == header_row
				? header_meta_node->get_index()
				: header_row->get_child_count() - 1;
		header_row->move_child(shift_header_status_pill, pill_index);

		// The header carries identity and status only. The model picker lives on the
		// composer card, so a narrow Agent column never grows a second row up here.
		if (chat_plan_chip != nullptr) {
			HBoxContainer *composer_toolbar = Object::cast_to<HBoxContainer>(find_child("ChatComposerToolbar", true, false));
			if (composer_toolbar != nullptr && chat_plan_chip->get_parent() != composer_toolbar) {
				chat_plan_chip->reparent(composer_toolbar);
			}
			chat_plan_chip->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
			chat_plan_chip->set_custom_minimum_size(Size2(0, 28));
		}
		if (header_meta_node != nullptr && header_meta_node->get_parent() == header_row) {
			header_row->move_child(header_meta_node, header_row->get_child_count() - 1);
			if (BoxContainer *meta_box = Object::cast_to<BoxContainer>(header_meta_node)) {
				meta_box->add_theme_constant_override("separation", 0);
			}
		}

		if (region_labels_toggle != nullptr) {
			region_labels_toggle->set_visible(false);
		}
		if (header_settings != nullptr) {
			header_settings->set_custom_minimum_size(Size2(28, 28));
			header_settings->set_tooltip_text(TTR(String::utf8("设置")));
			_shift_style_button(header_settings, Color(0, 0, 0, 0), Color(1, 1, 1, 0.06f), Color(0, 0, 0, 0), kShiftMuted, 6, 4, 2);
		}
		if (header_more != nullptr) {
			header_more->set_custom_minimum_size(Size2(28, 28));
			header_more->set_tooltip_text(TTR(String::utf8("更多")));
			_shift_style_button(header_more, Color(0, 0, 0, 0), Color(1, 1, 1, 0.06f), Color(0, 0, 0, 0), kShiftMuted, 6, 4, 2);
		}
	}

	// Root background of the dock follows the prototype navy.
	VBoxContainer *chat_main = chat_split != nullptr ? Object::cast_to<VBoxContainer>(chat_split->get_parent()) : nullptr;
	VBoxContainer *chat_tab = chat_main != nullptr ? Object::cast_to<VBoxContainer>(chat_main->get_parent()->get_parent()) : nullptr;
	if (chat_tab != nullptr) {
		chat_tab->set_theme_type_variation(StringName());
	}

	// --- Thread bar is inserted above the transcript split -------------------
	if (chat_main != nullptr) {
		chat_main->add_theme_constant_override("separation", 0);
	}
	if (chat_main != nullptr && chat_split != nullptr) {
		shift_thread_bar = memnew(PanelContainer);
		shift_thread_bar->set_name("ShiftThreadBar");
		shift_thread_bar->add_theme_style_override("panel", _shift_box_side(kShiftBg, kShiftBorderSoft, 0, 16, 12, 0, 0, 1, SIDE_BOTTOM));
		shift_thread_bar->set_custom_minimum_size(Size2(0, 52));
		HBoxContainer *tb = memnew(HBoxContainer);
		tb->add_theme_constant_override("separation", 8);
		shift_thread_bar->add_child(tb);

		shift_back_button = memnew(Button);
		shift_back_button->set_name("ShiftBackButton");
		shift_back_button->set_text(String::utf8("← 主对话"));
		shift_back_button->set_tooltip_text(TTR(String::utf8("返回主对话")));
		shift_back_button->set_custom_minimum_size(Size2(0, 32));
		shift_back_button->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		shift_back_button->set_visible(false);
		_shift_style_button(shift_back_button, Color(0, 0, 0, 0), Color(1, 1, 1, 0.06f), Color(0, 0, 0, 0), kShiftBlue, 6, 8, 3);
		shift_back_button->add_theme_font_size_override("font_size", 13);
		shift_back_button->connect("pressed", callable_mp(this, &AgentDock::_on_shift_back_pressed));
		tb->add_child(shift_back_button);

		shift_thread_avatar = _shift_make_avatar(TTR(String::utf8("值")), kShiftAccent, 26, 12, "ShiftThreadAvatar");
		tb->add_child(shift_thread_avatar);
		shift_thread_avatar_label = Object::cast_to<Label>(shift_thread_avatar->get_child(0));

		VBoxContainer *thread_text = memnew(VBoxContainer);
		thread_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		thread_text->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		thread_text->add_theme_constant_override("separation", -2);
		tb->add_child(thread_text);
		shift_thread_title = _shift_make_label(TTR(String::utf8("主对话")), 12, kShiftBright, true, "ShiftThreadTitle");
		shift_thread_title->set_clip_text(true);
		shift_thread_title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		thread_text->add_child(shift_thread_title);
		shift_thread_subtitle = _shift_make_label(String(), 10, kShiftMuted, false, "ShiftThreadSubtitle");
		shift_thread_subtitle->set_clip_text(true);
		shift_thread_subtitle->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		shift_thread_subtitle->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		thread_text->add_child(shift_thread_subtitle);

		shift_thread_status_pill = _shift_make_pill(TTR(String::utf8("● 待命")), "ok", &shift_thread_status_label, "ShiftThreadStatusPill");
		shift_thread_status_label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 12));
		shift_thread_status_label->add_theme_font_size_override("font_size", 13);
		tb->add_child(shift_thread_status_pill);

		HBoxContainer *thread_tools = memnew(HBoxContainer);
		thread_tools->set_name("ShiftThreadTools");
		thread_tools->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		thread_tools->add_theme_constant_override("separation", 2);
		tb->add_child(thread_tools);
		if (history_button != nullptr) {
			thread_tools->add_child(history_button);
			history_button->set_custom_minimum_size(Size2(32, 32));
			history_button->set_tooltip_text(TTR(String::utf8("历史对话")));
			_shift_style_button(history_button, Color(0, 0, 0, 0), Color(1, 1, 1, 0.07f), Color(0, 0, 0, 0), kShiftMuted, 6, 4, 2);
		}
		if (new_chat_button != nullptr) {
			thread_tools->add_child(new_chat_button);
			new_chat_button->set_custom_minimum_size(Size2(26, 26));
			new_chat_button->set_tooltip_text(TTR(String::utf8("新对话")));
			_shift_style_button(new_chat_button, Color(0, 0, 0, 0), Color(1, 1, 1, 0.07f), Color(0, 0, 0, 0), kShiftMuted, 6, 4, 2);
		}
		// History / new chat live in the top header meta group so the main view
		// only needs one header row (the thread bar is reserved for subagent threads).
		Node *meta_group = header_row != nullptr ? header_row->find_child("AgentHeaderMeta", true, false) : nullptr;
		if (meta_group == nullptr && header_settings != nullptr) {
			meta_group = header_settings->get_parent();
		}
		if (meta_group != nullptr) {
			tb->remove_child(thread_tools);
			meta_group->add_child(thread_tools);
			// Switching back to the parent chat lives in the same header row:
			// the subagent view keeps the identical single-row header and only
			// swaps the transcript + meta/status below it.
			if (shift_back_button != nullptr && shift_back_button->get_parent() == tb) {
				tb->remove_child(shift_back_button);
				meta_group->add_child(shift_back_button);
			}
			if (shift_back_button != nullptr && shift_back_button->get_parent() == meta_group) {
				meta_group->move_child(shift_back_button, 0);
				meta_group->move_child(thread_tools, 1);
			} else {
				meta_group->move_child(thread_tools, 0);
			}
		}

		chat_main->add_child(shift_thread_bar);
		chat_main->move_child(shift_thread_bar, chat_split->get_index());
		// Legacy two-row thread bar is retired; the top header carries switching.
		shift_thread_bar->set_visible(false);
	}

	// --- Transcript feed ------------------------------------------------------
	if (chat_body_scroll != nullptr) {
		HBoxContainer *scroll_row = Object::cast_to<HBoxContainer>(chat_body_scroll->get_parent());
		if (scroll_row != nullptr) {
			shift_feed_scroll = memnew(ScrollContainer);
			shift_feed_scroll->set_name("ShiftFeedScroll");
			shift_feed_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			shift_feed_scroll->set_v_size_flags(Control::SIZE_EXPAND_FILL);
			shift_feed_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
			shift_feed_scroll->set_vertical_scroll_mode(ScrollContainer::SCROLL_MODE_AUTO);
			shift_feed_scroll->set_follow_focus(false);
			MarginContainer *feed_margin = memnew(MarginContainer);
			feed_margin->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			feed_margin->add_theme_constant_override("margin_left", 16);
			feed_margin->add_theme_constant_override("margin_right", 16);
			feed_margin->add_theme_constant_override("margin_top", 12);
			feed_margin->add_theme_constant_override("margin_bottom", 12);
			shift_feed_scroll->add_child(feed_margin);
			shift_feed = memnew(VBoxContainer);
			shift_feed->set_name("ShiftFeed");
			shift_feed->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			shift_feed->set_v_size_flags(Control::SIZE_EXPAND_FILL);
			shift_feed->add_theme_constant_override("separation", 0);
			feed_margin->add_child(shift_feed);
			scroll_row->add_child(shift_feed_scroll);
			scroll_row->move_child(shift_feed_scroll, chat_body_scroll->get_index() + 1);
			chat_body_scroll->set_visible(false);
			_shift_style_scrollbars(shift_feed_scroll);
		}
	}
	// Hide duplicate rails/legacy strips that SHIFT replaces.
	if (chat_turn_rail != nullptr) {
		chat_turn_rail->set_visible(false);
	}
	if (game_context_bar != nullptr) {
		game_context_bar->set_visible(false);
	}
	if (chat_team_strip != nullptr) {
		chat_team_strip->set_visible(false);
	}
	if (chat_status != nullptr) {
		chat_status->set_visible(false);
	}
	Control *status_bar_node = Object::cast_to<Control>(find_child("ChatStatusBar", true, false));
	if (status_bar_node != nullptr) {
		status_bar_node->set_visible(false);
	}
	// SHIFT paints a flat navy surface instead of the editor atmosphere layer.
	if (atmosphere != nullptr) {
		atmosphere->set_visible(false);
	}
	if (chat_tab != nullptr && chat_tab->get_parent() != nullptr) {
		Node *content_root = chat_tab->get_parent()->get_parent();
		if (content_root != nullptr) {
			ColorRect *bg = memnew(ColorRect);
			bg->set_name("ShiftBackground");
			bg->set_color(kShiftBg);
			bg->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			content_root->add_child(bg);
			int box_index = 0;
			for (int i = 0; i < content_root->get_child_count(); i++) {
				if (content_root->get_child(i)->is_ancestor_of(chat_tab)) {
					box_index = i;
					break;
				}
			}
			content_root->move_child(bg, box_index);
		}
	}

	// --- Approval bar (rebuilt as the SHIFT pending-approval strip) ----------
	if (approval_card != nullptr) {
		approval_card->add_theme_style_override("panel", _shift_box(Color(0, 0, 0, 0), Color(0, 0, 0, 0), 0, 12, 6, 0));
		approval_card->set_custom_minimum_size(Size2(0, 64));
	}
	PanelContainer *approval_inner = memnew(PanelContainer);
	approval_inner->set_name("ShiftApprovalInner");
	// Warm plum card with an amber leading rail: it must read as the one
	// blocking decision on screen without shouting over the transcript.
	Ref<StyleBoxFlat> approval_box = _shift_box(Color(0.172f, 0.108f, 0.196f, 0.98f), Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.50f), 12, 12, 10, 1);
	approval_box->set_border_width(SIDE_LEFT, 3);
	approval_box->set_shadow_color(Color(0.02f, 0.01f, 0.03f, 0.45f));
	approval_box->set_shadow_size(12);
	approval_box->set_shadow_offset(Vector2(0, 3));
	approval_inner->add_theme_style_override("panel", approval_box);
	if (approval_card != nullptr && approval_card->get_child_count() > 0) {
		// Detach the reusable widgets from the legacy row before replacing it.
		if (approval_label != nullptr && approval_label->get_parent() != nullptr) {
			approval_label->get_parent()->remove_child(approval_label);
		}
		approval_approve = Object::cast_to<Button>(approval_card->find_child("ApprovalAllow", true, false));
		approval_reject = Object::cast_to<Button>(approval_card->find_child("ApprovalReject", true, false));
		approval_allow_always = Object::cast_to<Button>(approval_card->find_child("ApprovalAllowAlways", true, false));
		approval_reject_always = Object::cast_to<Button>(approval_card->find_child("ApprovalRejectAlways", true, false));
		if (approval_approve != nullptr && approval_approve->get_parent() != nullptr) {
			approval_approve->get_parent()->remove_child(approval_approve);
		}
		if (approval_reject != nullptr && approval_reject->get_parent() != nullptr) {
			approval_reject->get_parent()->remove_child(approval_reject);
		}
		if (approval_allow_always != nullptr && approval_allow_always->get_parent() != nullptr) {
			approval_allow_always->get_parent()->remove_child(approval_allow_always);
		}
		if (approval_reject_always != nullptr && approval_reject_always->get_parent() != nullptr) {
			approval_reject_always->get_parent()->remove_child(approval_reject_always);
		}
		_shift_clear_children(approval_card);
		if (approval_row != nullptr) {
			approval_row = nullptr;
		}
		approval_card->add_child(approval_inner);
		if (approval_allow_always != nullptr) {
			approval_card->add_child(approval_allow_always);
			approval_allow_always->set_visible(false);
		}
		if (approval_reject_always != nullptr) {
			approval_card->add_child(approval_reject_always);
			approval_reject_always->set_visible(false);
		}

		VBoxContainer *approval_col = memnew(VBoxContainer);
		approval_col->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		approval_col->add_theme_constant_override("separation", 6);
		approval_inner->add_child(approval_col);

		approval_row = memnew(HBoxContainer);
		approval_row->set_name("ApprovalRow");
		approval_row->add_theme_constant_override("separation", 10);
		approval_col->add_child(approval_row);

		PanelContainer *tag = memnew(PanelContainer);
		tag->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		tag->add_theme_style_override("panel", _shift_box(Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.14f), Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.38f), 99, 9, 4, 1));
		shift_approval_tag = _shift_make_label(TTR(String::utf8("待审批 01")), 10, kShiftAmberLight, true);
		tag->add_child(shift_approval_tag);
		approval_row->add_child(tag);

		VBoxContainer *approval_text_box = memnew(VBoxContainer);
		approval_text_box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		approval_text_box->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		approval_text_box->add_theme_constant_override("separation", 0);
		approval_row->add_child(approval_text_box);

		if (approval_label != nullptr) {
			approval_label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 14));
			approval_label->add_theme_font_size_override("font_size", 14);
			const Ref<Font> approval_bold = _shift_bold_font();
			if (approval_bold.is_valid()) {
				approval_label->add_theme_font_override("font", approval_bold);
			}
			approval_label->add_theme_color_override("font_color", kShiftBright);
			approval_label->set_clip_text(true);
			approval_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			approval_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			approval_text_box->add_child(approval_label);
		}
		shift_approval_meta = _shift_make_label(String(), 10, kShiftMuted, false, "ShiftApprovalMeta");
		shift_approval_meta->set_clip_text(true);
		shift_approval_meta->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		shift_approval_meta->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		approval_text_box->add_child(shift_approval_meta);

		shift_approval_toggle = memnew(Button);
		shift_approval_toggle->set_name("ShiftApprovalToggle");
		shift_approval_toggle->set_text(TTR(String::utf8("查看改动 ▾")));
		shift_approval_toggle->set_tooltip_text(TTR(String::utf8("展开或收起将要写入的改动")));
		shift_approval_toggle->set_custom_minimum_size(Size2(0, 32));
		shift_approval_toggle->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		shift_approval_toggle->set_focus_mode(Control::FOCUS_ALL);
		_shift_style_button(shift_approval_toggle, Color(kShiftBlue.r, kShiftBlue.g, kShiftBlue.b, 0.08f), Color(kShiftBlue.r, kShiftBlue.g, kShiftBlue.b, 0.16f), Color(kShiftBlue.r, kShiftBlue.g, kShiftBlue.b, 0.30f), kShiftBlue, 7, 9, 4);
		shift_approval_toggle->add_theme_font_size_override("font_size", 12);
		shift_approval_toggle->connect("pressed", callable_mp(this, &AgentDock::_on_shift_approval_toggle_pressed));
		approval_row->add_child(shift_approval_toggle);

		shift_approval_countdown = _shift_make_label(String(), 10, kShiftAmberLight, false, "ShiftApprovalCountdown");
		shift_approval_countdown->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		approval_row->add_child(shift_approval_countdown);

		if (approval_approve != nullptr) {
			approval_approve->set_text(TTR(String::utf8("允许写入 ⏎")));
			approval_approve->set_custom_minimum_size(Size2(104, 34));
			approval_approve->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
			approval_approve->add_theme_font_size_override("font_size", 13);
			_shift_style_button(approval_approve, kShiftAccent, kShiftAccentHover, kShiftAccent.lightened(0.12f), kShiftAccentInk, 8, 12, 5);
			if (Ref<StyleBoxFlat> approve_box = approval_approve->get_theme_stylebox("normal"); approve_box.is_valid()) {
				approve_box->set_shadow_color(Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.24f));
				approve_box->set_shadow_size(6);
				approve_box->set_shadow_offset(Vector2(0, 2));
			}
			approval_row->add_child(approval_approve);
		}
		if (approval_reject != nullptr) {
			approval_reject->set_text(TTR(String::utf8("拒绝")));
			approval_reject->set_custom_minimum_size(Size2(64, 34));
			approval_reject->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
			approval_reject->add_theme_font_size_override("font_size", 13);
			_shift_style_button(approval_reject, Color(0.130f, 0.082f, 0.170f), Color(0.200f, 0.130f, 0.260f), kShiftBorder, kShiftText, 8, 12, 5);
			approval_row->add_child(approval_reject);
		}

		shift_approval_detail_scroll = memnew(ScrollContainer);
		shift_approval_detail_scroll->set_name("ShiftApprovalDetailScroll");
		shift_approval_detail_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		shift_approval_detail_scroll->set_custom_minimum_size(Size2(0, 120));
		shift_approval_detail_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
		shift_approval_detail_scroll->set_vertical_scroll_mode(ScrollContainer::SCROLL_MODE_AUTO);
		shift_approval_detail_scroll->set_visible(false);
		approval_col->add_child(shift_approval_detail_scroll);
		_shift_style_scrollbars(shift_approval_detail_scroll);
		PanelContainer *detail_surface = memnew(PanelContainer);
		detail_surface->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		detail_surface->add_theme_style_override("panel", _shift_box(Color(0.055f, 0.033f, 0.082f), kShiftBorderSoft, 8, 12, 10, 1));
		shift_approval_detail_scroll->add_child(detail_surface);
		shift_approval_detail = memnew(RichTextLabel);
		shift_approval_detail->set_name("ShiftApprovalDetail");
		shift_approval_detail->set_use_bbcode(true);
		shift_approval_detail->set_fit_content(true);
		shift_approval_detail->set_scroll_active(false);
		shift_approval_detail->set_selection_enabled(true);
		shift_approval_detail->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
		shift_approval_detail->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		_shift_apply_rich_mono(shift_approval_detail, 10, kShiftSoft);
		detail_surface->add_child(shift_approval_detail);
	}

	// --- Collapsible task drawer above the approval bar / composer ------------
	if (chat_main != nullptr) {
		// The task drawer floats as its own rounded card, inset like the composer
		// beneath it instead of reading as a full-bleed table.
		MarginContainer *task_wrap = memnew(MarginContainer);
		task_wrap->set_name("ShiftTaskWrap");
		task_wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		task_wrap->add_theme_constant_override("margin_left", 12);
		task_wrap->add_theme_constant_override("margin_right", 12);
		task_wrap->add_theme_constant_override("margin_top", 0);
		task_wrap->add_theme_constant_override("margin_bottom", 8);
		shift_task_panel = memnew(PanelContainer);
		shift_task_panel->set_name("ShiftTaskPanel");
		shift_task_panel->add_theme_style_override("panel", _shift_box(Color(0.118f, 0.086f, 0.165f, 0.94f), kShiftBorderSoft, 12, 0, 0, 1));
		shift_task_panel->set_visible(false);
		VBoxContainer *task_col = memnew(VBoxContainer);
		task_col->add_theme_constant_override("separation", 0);
		shift_task_panel->add_child(task_col);

		shift_task_toggle = memnew(Button);
		shift_task_toggle->set_name("ShiftTaskToggle");
		shift_task_toggle->set_custom_minimum_size(Size2(0, 40));
		shift_task_toggle->set_tooltip_text(TTR(String::utf8("收起或展开任务列表")));
		_shift_style_button(shift_task_toggle, Color(0, 0, 0, 0), Color(1, 1, 1, 0.04f), Color(0, 0, 0, 0), kShiftText, 12, 0, 0);
		shift_task_toggle->connect("pressed", callable_mp(this, &AgentDock::_on_shift_task_toggle));
		// Its header overlay lives inside a Button (not a Container), so it only
		// picks up the button's real width when the button reports a resize.
		shift_task_toggle->connect("resized", callable_mp(this, &AgentDock::_shift_fit_button_overlays));
		task_col->add_child(shift_task_toggle);
		MarginContainer *task_head_margin = memnew(MarginContainer);
		task_head_margin->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
		task_head_margin->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		task_head_margin->add_theme_constant_override("margin_left", 14);
		task_head_margin->add_theme_constant_override("margin_right", 12);
		shift_task_toggle->add_child(task_head_margin);
		HBoxContainer *task_head = memnew(HBoxContainer);
		task_head->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		task_head->add_theme_constant_override("separation", 8);
		task_head_margin->add_child(task_head);
		Label *task_icon = _shift_make_label(String::utf8("▤"), 11, kShiftBlue, true);
		task_head->add_child(task_icon);
		shift_task_title = _shift_make_label(TTR(String::utf8("任务 0")), 12, kShiftBright, true, "ShiftTaskTitle");
		task_head->add_child(shift_task_title);
		shift_task_summary = _shift_make_label(String(), 11, kShiftMuted, false, "ShiftTaskSummary");
		shift_task_summary->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		shift_task_summary->set_clip_text(true);
		shift_task_summary->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		task_head->add_child(shift_task_summary);
		shift_task_current = _shift_make_label(String(), 10, kShiftAmberLight, false, "ShiftTaskCurrent");
		shift_task_current->set_clip_text(true);
		shift_task_current->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		task_head->add_child(shift_task_current);
		shift_task_toggle_label = _shift_make_label(TTR(String::utf8("收起 ▴")), 11, kShiftBlue, false, "ShiftTaskToggleLabel");
		task_head->add_child(shift_task_toggle_label);
		_shift_ignore_mouse_recursive(task_head_margin);

		shift_task_scroll = memnew(ScrollContainer);
		shift_task_scroll->set_name("ShiftTaskScroll");
		shift_task_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
		shift_task_scroll->set_vertical_scroll_mode(ScrollContainer::SCROLL_MODE_AUTO);
		shift_task_scroll->set_custom_minimum_size(Size2(0, 0));
		task_col->add_child(shift_task_scroll);
		_shift_style_scrollbars(shift_task_scroll);
		MarginContainer *task_list_margin = memnew(MarginContainer);
		task_list_margin->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		task_list_margin->add_theme_constant_override("margin_left", 8);
		task_list_margin->add_theme_constant_override("margin_right", 8);
		task_list_margin->add_theme_constant_override("margin_top", 0);
		task_list_margin->add_theme_constant_override("margin_bottom", 8);
		shift_task_scroll->add_child(task_list_margin);
		shift_task_rows = memnew(VBoxContainer);
		shift_task_rows->set_name("ShiftTaskRows");
		shift_task_rows->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		shift_task_rows->add_theme_constant_override("separation", 6);
		task_list_margin->add_child(shift_task_rows);

		task_wrap->add_child(shift_task_panel);
		chat_main->add_child(task_wrap);
		if (approval_card != nullptr && approval_card->get_parent() == chat_main) {
			chat_main->move_child(task_wrap, approval_card->get_index());
		}
	}

	// --- Composer restyle -----------------------------------------------------
	if (chat_composer != nullptr) {
		// Float the composer as a rounded card inset inside the dock. It reads as
		// an input surface instead of a full-bleed footer and shares the elevated
		// plum language of the menus. The wrapper is only created once.
		Node *composer_parent = chat_composer->get_parent();
		if (composer_parent != nullptr && composer_parent->get_name() != StringName("ShiftComposerWrap")) {
			MarginContainer *composer_wrap = memnew(MarginContainer);
			composer_wrap->set_name("ShiftComposerWrap");
			composer_wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			composer_wrap->add_theme_constant_override("margin_left", 12);
			composer_wrap->add_theme_constant_override("margin_right", 12);
			composer_wrap->add_theme_constant_override("margin_top", 0);
			composer_wrap->add_theme_constant_override("margin_bottom", 12);
			const int composer_index = chat_composer->get_index();
			composer_parent->remove_child(chat_composer);
			composer_parent->add_child(composer_wrap);
			composer_parent->move_child(composer_wrap, composer_index);
			composer_wrap->add_child(chat_composer);
		}
		Ref<StyleBoxFlat> composer_box = _shift_elevated_box(kShiftCardAlt, kShiftInputBorder, 14, 12, 8);
		composer_box->set_shadow_color(Color(0.02f, 0.01f, 0.03f, 0.45f));
		composer_box->set_shadow_size(10);
		composer_box->set_shadow_offset(Vector2(0, 3));
		chat_composer->add_theme_style_override("panel", composer_box);
	}
	if (chat_input != nullptr) {
		chat_input->add_theme_font_size_override("font_size", _shift_sp(13));
		chat_input->add_theme_color_override("font_color", kShiftBright);
		chat_input->add_theme_color_override("font_placeholder_color", kShiftMuted);
		chat_input->add_theme_color_override("caret_color", kShiftAccent);
		chat_input->add_theme_color_override("selection_color", Color(1.0f, 0.165f, 0.592f, 0.30f));
		Ref<StyleBoxEmpty> input_bg;
		input_bg.instantiate();
		// Both states use zero text margins (the empty normal box has none), so
		// focusing never nudges the text; only a slim pink underline appears.
		Ref<StyleBoxFlat> input_focus = _shift_box_side(Color(0, 0, 0, 0), Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.75f), 0, 0, 0, 0, 0, 1, SIDE_BOTTOM);
		chat_input->add_theme_style_override("normal", input_bg);
		chat_input->add_theme_style_override("focus", input_focus);
		chat_input->add_theme_style_override("read_only", input_bg);
		chat_input->set("placeholder_text", TTR(String::utf8("交给主助手一件事，子代理的回报会出现在这里…")));
		chat_input->set_custom_minimum_size(Size2(0, 50));
	}
	if (chat_composer != nullptr && chat_composer->get_child_count() > 0) {
		VBoxContainer *composer_col = Object::cast_to<VBoxContainer>(chat_composer->get_child(0));
		if (composer_col != nullptr) {
			// Top line of the composer card: who the message goes to on the left,
			// the model picker on the right. Keeping the picker on this line gives
			// it the full card width instead of fighting the chip row below.
			HBoxContainer *composer_top_row = Object::cast_to<HBoxContainer>(composer_col->find_child("ShiftComposerTopRow", true, false));
			if (composer_top_row == nullptr) {
				composer_top_row = memnew(HBoxContainer);
				composer_top_row->set_name("ShiftComposerTopRow");
				composer_top_row->add_theme_constant_override("separation", 6);
				composer_col->add_child(composer_top_row);
				composer_col->move_child(composer_top_row, 0);
				Label *send_to_label = _shift_make_label(TTR(String::utf8("发给主助手")), 10, kShiftMuted, true, "ShiftComposerHeader");
				composer_top_row->add_child(send_to_label);
				Control *top_spacer = memnew(Control);
				top_spacer->set_name("ShiftComposerTopSpacer");
				top_spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				top_spacer->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				composer_top_row->add_child(top_spacer);
			}
			if (chat_model_button != nullptr) {
				if (chat_model_button->get_parent() != composer_top_row) {
					chat_model_button->reparent(composer_top_row);
				}
				composer_top_row->move_child(chat_model_button, composer_top_row->get_child_count() - 1);
				chat_model_button->set_h_size_flags(Control::SIZE_SHRINK_END);
				chat_model_button->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				chat_model_button->set_flat(false);
				chat_model_button->set_clip_text(true);
				chat_model_button->set_custom_minimum_size(Size2(96, 20));
				chat_model_button->set_tooltip_text(TTR(String::utf8("选择模型与推理等级")));
				// Outlined pill instead of a bare text whisper: the picker now reads
				// as a control sitting on the composer's top line.
				_shift_style_button(chat_model_button, Color(0.165f, 0.115f, 0.215f, 0.78f), Color(0.230f, 0.160f, 0.290f, 0.92f), kShiftBorderSoft, kShiftSoft, 6, 7, 2);
				// The name/effort/chevron row is anchored inside this Button, which is
				// not a Container: re-fit it whenever the chip gets its real size.
				chat_model_button->connect("resized", callable_mp(this, &AgentDock::_shift_fit_button_overlays));
				callable_mp(this, &AgentDock::_shift_fit_button_overlays).call_deferred();
				if (chat_model_chip_name != nullptr) {
					chat_model_chip_name->add_theme_color_override("font_color", kShiftSoft);
					chat_model_chip_name->add_theme_font_size_override("font_size", 11);
					chat_model_chip_name->set_clip_text(true);
					chat_model_chip_name->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
					chat_model_chip_name->set_custom_minimum_size(Size2(0, 0));
				}
				if (chat_model_button->get_child_count() > 0) {
					if (MarginContainer *model_pad = Object::cast_to<MarginContainer>(chat_model_button->get_child(0))) {
						model_pad->add_theme_constant_override("margin_left", 7);
						model_pad->add_theme_constant_override("margin_right", 6);
						model_pad->add_theme_constant_override("margin_top", 0);
						model_pad->add_theme_constant_override("margin_bottom", 0);
					}
				}
				if (chat_model_chip_name != nullptr) {
					if (HBoxContainer *model_line = Object::cast_to<HBoxContainer>(chat_model_chip_name->get_parent())) {
						model_line->add_theme_constant_override("separation", 2);
						for (int i = 0; i < model_line->get_child_count(); i++) {
							Label *part = Object::cast_to<Label>(model_line->get_child(i));
							if (part != nullptr && part != chat_model_chip_name && part != chat_model_chip_effort) {
								part->add_theme_font_size_override("font_size", 10);
								part->add_theme_color_override("font_color", kShiftMuted);
							}
						}
					}
				}
				if (chat_model_chip_effort != nullptr) {
					chat_model_chip_effort->add_theme_color_override("font_color", kShiftMuted);
					chat_model_chip_effort->add_theme_font_size_override("font_size", 10);
					chat_model_chip_effort->set_text("Default");
					chat_model_chip_effort->set_visible(false);
				}
			}
			if (chat_model_search != nullptr) {
				chat_model_search->set_custom_minimum_size(Size2(0, 26));
				chat_model_search->add_theme_font_size_override("font_size", 12);
				chat_model_search->add_theme_color_override("font_color", kShiftBright);
				chat_model_search->add_theme_color_override("font_placeholder_color", kShiftMuted);
				chat_model_search->add_theme_style_override("normal", _shift_box(kShiftCardAlt, kShiftBorderSoft, 6, 8, 3));
				chat_model_search->add_theme_style_override("focus", _shift_box(kShiftCardAlt, Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.55f), 6, 8, 3));
			}
			if (chat_model_menu_model_value != nullptr) {
				chat_model_menu_model_value->add_theme_color_override("font_color", kShiftMuted);
				chat_model_menu_model_value->add_theme_font_size_override("font_size", 12);
			}
			if (chat_model_menu_effort_value != nullptr) {
				chat_model_menu_effort_value->add_theme_color_override("font_color", kShiftMuted);
				chat_model_menu_effort_value->add_theme_font_size_override("font_size", 12);
			}
			// The list pane's count line sits right above the provider group title;
			// as a quiet caption it stops reading like a second heading.
			if (chat_model_status != nullptr) {
				chat_model_status->add_theme_color_override("font_color", kShiftMuted);
				chat_model_status->add_theme_font_size_override("font_size", 10);
			}
			if (chat_model_popup != nullptr) {
				Ref<StyleBoxFlat> shift_model_box = _shift_box(kShiftCard, kShiftBorder, 12, 4, 1);
				shift_model_box->set_shadow_color(Color(0.02f, 0.01f, 0.03f, 0.55f));
				shift_model_box->set_shadow_size(14);
				chat_model_popup->add_theme_style_override("panel", shift_model_box);
				if (ScrollContainer *model_scroll = Object::cast_to<ScrollContainer>(chat_model_popup->find_child("ChatModelMenuScroll", true, false))) {
					_shift_style_scrollbars(model_scroll);
				}
				// Root pane: two rounded picker rows plus a quiet action link and
				// hairline separator, matching the popup shell instead of the
				// stock flat editor rows.
				const Color menu_hover(0.230f, 0.160f, 0.290f, 0.92f);
				if (chat_model_menu_root != nullptr) {
					for (int i = 0; i < chat_model_menu_root->get_child_count(); i++) {
						Node *child = chat_model_menu_root->get_child(i);
						if (Button *menu_row = Object::cast_to<Button>(child)) {
							_shift_style_button(menu_row, Color(0, 0, 0, 0), menu_hover, Color(0, 0, 0, 0), kShiftSoft, 9, 0, 0);
							MarginContainer *pad = menu_row->get_child_count() > 0 ? Object::cast_to<MarginContainer>(menu_row->get_child(0)) : nullptr;
							HBoxContainer *line = pad != nullptr && pad->get_child_count() > 0 ? Object::cast_to<HBoxContainer>(pad->get_child(0)) : nullptr;
							if (line != nullptr) {
								for (int c = 0; c < line->get_child_count(); c++) {
									Label *part = Object::cast_to<Label>(line->get_child(c));
									if (part == nullptr || part == chat_model_menu_model_value || part == chat_model_menu_effort_value) {
										continue;
									}
									if (c == 0) {
										part->add_theme_font_size_override("font_size", 13);
										part->add_theme_color_override("font_color", kShiftSoft);
									} else {
										part->add_theme_font_size_override("font_size", 14);
										part->add_theme_color_override("font_color", kShiftMuted);
									}
								}
							}
						} else if (HSeparator *sep = Object::cast_to<HSeparator>(child)) {
							Ref<StyleBoxLine> line_style;
							line_style.instantiate();
							line_style->set_color(Color(kShiftBorderSoft.r, kShiftBorderSoft.g, kShiftBorderSoft.b, 0.85f));
							line_style->set_thickness(1);
							sep->add_theme_style_override("separator", line_style);
						}
					}
				}
				if (chat_manage_models != nullptr) {
					chat_manage_models->set_custom_minimum_size(Size2(0, 36));
					_shift_style_button(chat_manage_models, Color(0, 0, 0, 0), menu_hover, Color(0, 0, 0, 0), kShiftBlue, 9, 10, 8);
					chat_manage_models->add_theme_font_size_override("font_size", 13);
				}
				const char *popup_back_names[2] = { "ChatModelMenuBack", "ChatEffortMenuBack" };
				for (const char *back_name : popup_back_names) {
					Button *back = Object::cast_to<Button>(chat_model_popup->find_child(back_name, true, false));
					if (back == nullptr) {
						continue;
					}
					back->set_custom_minimum_size(Size2(28, 28));
					back->add_theme_font_size_override("font_size", 16);
					_shift_style_button(back, Color(0, 0, 0, 0), menu_hover, Color(0, 0, 0, 0), kShiftSoft, 7, 4, 2);
					Node *head = back->get_parent();
					if (head != nullptr && head->get_child_count() > 1) {
						if (Label *pane_title = Object::cast_to<Label>(head->get_child(1))) {
							pane_title->add_theme_font_size_override("font_size", 13);
							pane_title->add_theme_color_override("font_color", kShiftBright);
							const Ref<Font> pane_bold = _shift_bold_font();
							if (pane_bold.is_valid()) {
								pane_title->add_theme_font_override("font", pane_bold);
							}
						}
					}
				}
				if (chat_reasoning_hint != nullptr) {
					chat_reasoning_hint->add_theme_font_size_override("font_size", 10);
					chat_reasoning_hint->add_theme_color_override("font_color", kShiftMuted);
				}
			}
			if (chat_command_popup != nullptr) {
				Ref<StyleBoxFlat> shift_cmd_box = _shift_box(kShiftCard, kShiftBorder, 12, 6, 1);
				shift_cmd_box->set_shadow_color(Color(0.02f, 0.01f, 0.03f, 0.55f));
				shift_cmd_box->set_shadow_size(14);
				chat_command_popup->add_theme_style_override("panel", shift_cmd_box);
			}
		}
	}
	if (chat_view_button != nullptr) {
		chat_view_button->set_visible(false);
	}
	if (chat_jobs_button != nullptr) {
		chat_jobs_button->set_visible(false);
	}
	Control *composer_hint_node = Object::cast_to<Control>(find_child("ComposerHint", true, false));
	if (composer_hint_node != nullptr) {
		composer_hint_node->set_visible(false);
	}
	if (chat_jump_row != nullptr) {
		chat_jump_row->set_visible(false);
	}
	if (chat_send != nullptr) {
		chat_send->set_text(TTR(String::utf8("发送 ↑")));
		chat_send->set_custom_minimum_size(Size2(70, 32));
		chat_send->add_theme_font_size_override("font_size", 13);
		_shift_style_button(chat_send, kShiftAccent, kShiftAccentHover, kShiftAccent, kShiftAccentInk, 16, 12, 5);
		// The send pill is the single filled control in the composer, so it gets
		// a soft pink halo that brightens on hover.
		Ref<StyleBoxFlat> send_normal = _shift_box(kShiftAccent, kShiftAccent.lightened(0.12f), 16, 12, 5, 1);
		send_normal->set_shadow_color(Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.26f));
		send_normal->set_shadow_size(8);
		send_normal->set_shadow_offset(Vector2(0, 2));
		Ref<StyleBoxFlat> send_hover = _shift_box(kShiftAccentHover, kShiftAccentLight, 16, 12, 5, 1);
		send_hover->set_shadow_color(Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.42f));
		send_hover->set_shadow_size(12);
		send_hover->set_shadow_offset(Vector2(0, 3));
		Ref<StyleBoxFlat> send_pressed = _shift_box(kShiftAccent.darkened(0.12f), kShiftAccent, 16, 12, 5, 1);
		chat_send->add_theme_style_override("normal", send_normal);
		chat_send->add_theme_style_override("hover", send_hover);
		chat_send->add_theme_style_override("pressed", send_pressed);
	}
	if (chat_cancel != nullptr) {
		chat_cancel->set_text(TTR(String::utf8("■ 停止")));
		chat_cancel->set_tooltip_text(TTR(String::utf8("停止当前运行")));
		chat_cancel->set_custom_minimum_size(Size2(72, 32));
		chat_cancel->add_theme_font_size_override("font_size", 13);
		_shift_style_button(chat_cancel, Color(0.22f, 0.08f, 0.12f), Color(0.33f, 0.10f, 0.16f), Color(0.50f, 0.16f, 0.24f), kShiftRedLight, 16, 9, 4);
	}
	if (tier_button != nullptr) {
		tier_button->set_visible(false);
	}
	if (game_context_attach != nullptr) {
		game_context_attach->set_visible(false);
	}
	if (game_context_attach != nullptr) {
		game_context_attach->set_custom_minimum_size(Size2(30, 30));
		_shift_style_button(game_context_attach, Color(0, 0, 0, 0), Color(1, 1, 1, 0.07f), Color(0, 0, 0, 0), kShiftMuted, 6, 4, 2);
	}
	MenuButton *action_menu = Object::cast_to<MenuButton>(find_child("ChatActionMenu", true, false));
	if (action_menu != nullptr) {
		action_menu->set_custom_minimum_size(Size2(28, 28));
		action_menu->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		action_menu->add_theme_font_size_override("font_size", 16);
		_shift_style_button(action_menu, Color(0, 0, 0, 0), Color(0.230f, 0.160f, 0.290f, 0.92f), Color(0, 0, 0, 0), kShiftSoft, 7, 6, 2);
	}
	if (tier_button != nullptr) {
		tier_button->add_theme_font_size_override("font_size", 12);
	}
	if (chat_plan_chip != nullptr) {
		_shift_style_button(chat_plan_chip, Color(kShiftBlueDeep.r, kShiftBlueDeep.g, kShiftBlueDeep.b, 0.12f),
				Color(kShiftBlueDeep.r, kShiftBlueDeep.g, kShiftBlueDeep.b, 0.22f),
				Color(kShiftBlueDeep.r, kShiftBlueDeep.g, kShiftBlueDeep.b, 0.35f), kShiftBlue, 6, 9, 3);
		chat_plan_chip->add_theme_font_size_override("font_size", 13);
	}
	if (HBoxContainer *toolbar_row = Object::cast_to<HBoxContainer>(find_child("ChatComposerToolbar", true, false))) {
		toolbar_row->add_theme_constant_override("separation", 6);
		if (toolbar_row->find_child("ShiftComposerHint", true, false) == nullptr) {
			Label *composer_hint = _shift_make_label(TTR(String::utf8("Enter 发送 / Shift+Enter 换行")), 10, kShiftMuted, false, "ShiftComposerHint");
			composer_hint->set_visible(false);
			composer_hint->set_tooltip_text(TTR(String::utf8("Enter 发送 / Shift+Enter 换行")));
			composer_hint->set_mouse_filter(Control::MOUSE_FILTER_PASS);
			toolbar_row->add_child(composer_hint);
			if (chat_send != nullptr && chat_send->get_parent() == toolbar_row) {
				toolbar_row->move_child(composer_hint, chat_send->get_index());
			}
		}
		const Color chip_bg(0.165f, 0.115f, 0.215f, 0.78f);
		const Color chip_hover(0.230f, 0.160f, 0.290f, 0.92f);
		shift_at_chip = memnew(Button);
		shift_at_chip->set_name("ShiftAtChip");
		shift_at_chip->set_text(TTR(String::utf8("@ 引用")));
		shift_at_chip->set_tooltip_text(TTR(String::utf8("引用工程文件或历史会话")));
		shift_at_chip->set_focus_mode(Control::FOCUS_ALL);
		shift_at_chip->set_custom_minimum_size(Size2(0, 28));
		shift_at_chip->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		shift_at_chip->add_theme_font_size_override("font_size", 12);
		_shift_style_button(shift_at_chip, chip_bg, chip_hover, kShiftBorderSoft, kShiftSoft, 7, 9, 3);
		shift_at_chip->connect("pressed", callable_mp(this, &AgentDock::_on_shift_at_chip_pressed));
		toolbar_row->add_child(shift_at_chip);
		toolbar_row->move_child(shift_at_chip, 0);

		shift_perm_chip = memnew(Button);
		shift_perm_chip->set_name("ShiftPermissionChip");
		shift_perm_chip->set_text(TTR(String::utf8("自动审批 ⌄")));
		shift_perm_chip->set_tooltip_text(TTR(String::utf8("当前权限：自动审批。点击切换权限")));
		shift_perm_chip->set_focus_mode(Control::FOCUS_ALL);
		shift_perm_chip->set_custom_minimum_size(Size2(0, 28));
		shift_perm_chip->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		shift_perm_chip->add_theme_font_size_override("font_size", 12);
		_shift_style_button(shift_perm_chip, chip_bg, chip_hover, kShiftBorderSoft, kShiftSoft, 7, 9, 3);
		shift_perm_chip->connect("pressed", callable_mp(this, &AgentDock::_on_shift_permission_chip_pressed));
		toolbar_row->add_child(shift_perm_chip);
		toolbar_row->move_child(shift_perm_chip, 1);
	}

	// One permission picker instead of two toggle chips: the chip shows the
	// current level, and the list opens above it with the four levels, the
	// active one checked. A transparent scrim closes it on any outside click.
	shift_perm_layer = memnew(CanvasLayer);
	shift_perm_layer->set_name("ShiftPermissionLayer");
	shift_perm_layer->set_layer(99);
	add_child(shift_perm_layer);

	shift_perm_scrim = memnew(ColorRect);
	shift_perm_scrim->set_name("ShiftPermissionScrim");
	shift_perm_scrim->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	shift_perm_scrim->set_color(Color(0, 0, 0, 0.0f));
	shift_perm_scrim->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	shift_perm_scrim->set_visible(false);
	shift_perm_scrim->connect("gui_input", callable_mp(this, &AgentDock::_on_shift_permission_scrim_input));
	shift_perm_layer->add_child(shift_perm_scrim);

	shift_perm_panel = memnew(PanelContainer);
	shift_perm_panel->set_name("ShiftPermissionPanel");
	shift_perm_panel->set_visible(false);
	shift_perm_panel->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	shift_perm_panel->add_theme_style_override("panel", _shift_elevated_box(kShiftCard, kShiftBorder, 12));
	shift_perm_layer->add_child(shift_perm_panel);

	MarginContainer *perm_margin = memnew(MarginContainer);
	perm_margin->add_theme_constant_override("margin_left", 6);
	perm_margin->add_theme_constant_override("margin_right", 6);
	perm_margin->add_theme_constant_override("margin_top", 6);
	perm_margin->add_theme_constant_override("margin_bottom", 6);
	shift_perm_panel->add_child(perm_margin);

	VBoxContainer *perm_col = memnew(VBoxContainer);
	perm_col->add_theme_constant_override("separation", 2);
	perm_margin->add_child(perm_col);

	MarginContainer *perm_title_pad = memnew(MarginContainer);
	perm_title_pad->add_theme_constant_override("margin_left", 8);
	perm_title_pad->add_theme_constant_override("margin_right", 8);
	perm_col->add_child(perm_title_pad);
	Label *perm_title = _shift_make_label(TTR(String::utf8("权限")), 10, kShiftMuted, true);
	perm_title->set_custom_minimum_size(Size2(0, 24));
	perm_title->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	perm_title_pad->add_child(perm_title);

	const char *perm_names[4] = { "每次询问", "自动审批", "全部允许", "只读" };
	const char *perm_hints[4] = { "每次写入都先询问", "常规写入自动执行，高风险仍询问", "不再确认任何操作", "只能读取和查询，不允许修改" };
	const String perm_tiers[4] = { "write", "danger", "full", "read-only" };
	shift_perm_rows.clear();
	for (int i = 0; i < 4; i++) {
		Button *row = memnew(Button);
		row->set_name(String("ShiftPermissionRow") + itos(i));
		row->set_text(String::utf8("　") + TTR(String::utf8(perm_names[i])));
		row->set_meta("tier", perm_tiers[i]);
		row->set_meta("label", TTR(String::utf8(perm_names[i])));
		row->set_text_alignment(HORIZONTAL_ALIGNMENT_LEFT);
		row->set_focus_mode(Control::FOCUS_ALL);
		row->set_custom_minimum_size(Size2(0, 32));
		row->set_tooltip_text(TTR(String::utf8(perm_hints[i])));
		row->add_theme_font_size_override("font_size", 12);
		_shift_style_button(row, Color(0, 0, 0, 0), Color(1, 1, 1, 0.06f), Color(0, 0, 0, 0), kShiftSoft, 7, 10, 0);
		row->connect("pressed", callable_mp(this, &AgentDock::_on_shift_permission_pick).bind(perm_tiers[i]));
		perm_col->add_child(row);
		shift_perm_rows.push_back(row);
	}
	if (shift_perm_panel != nullptr) {
		shift_perm_panel->set_custom_minimum_size(Size2(176, 0));
	}
	if (flow_approval_card != nullptr) {
		flow_approval_card->set_visible(false);
	}

	// --- Subagent overlay -----------------------------------------------------
	shift_sub_popup = memnew(Control);
	shift_sub_popup->set_name("ShiftSubagentsPopup");
	shift_sub_popup->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	shift_sub_popup->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	shift_sub_popup->set_visible(false);
	add_child(shift_sub_popup);

	shift_sub_scrim = memnew(ColorRect);
	shift_sub_scrim->set_name("ShiftSubagentsScrim");
	shift_sub_scrim->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	shift_sub_scrim->set_color(Color(10.0f / 255.0f, 6.0f / 255.0f, 15.0f / 255.0f, 0.55f));
	shift_sub_scrim->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	shift_sub_scrim->connect("gui_input", callable_mp(this, &AgentDock::_on_shift_sub_scrim_input));
	shift_sub_popup->add_child(shift_sub_scrim);

	shift_sub_panel = memnew(PanelContainer);
	shift_sub_panel->set_name("ShiftSubagentsPanel");
	shift_sub_panel->add_theme_style_override("panel", _shift_elevated_box(kShiftCard, kShiftBorder, 12));
	shift_sub_panel->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	shift_sub_popup->add_child(shift_sub_panel);
	VBoxContainer *pop_col = memnew(VBoxContainer);
	pop_col->add_theme_constant_override("separation", 0);
	shift_sub_panel->add_child(pop_col);

	PanelContainer *pop_head = memnew(PanelContainer);
	Ref<StyleBoxFlat> pop_head_box = _shift_box_side(Color(0.145f, 0.100f, 0.190f), kShiftBorder, 12, 14, 12, 10, 9, 1, SIDE_BOTTOM);
	pop_head_box->set_corner_radius(CORNER_BOTTOM_LEFT, 0);
	pop_head_box->set_corner_radius(CORNER_BOTTOM_RIGHT, 0);
	pop_head->add_theme_style_override("panel", pop_head_box);
	pop_col->add_child(pop_head);
	HBoxContainer *pop_head_row = memnew(HBoxContainer);
	pop_head_row->add_theme_constant_override("separation", 8);
	pop_head->add_child(pop_head_row);
	Label *pop_title = _shift_make_label(TTR(String::utf8("子代理")), 13, kShiftBright, true);
	pop_head_row->add_child(pop_title);
	shift_sub_count_label = _shift_make_label("0", 10, kShiftAccentInk, true, "ShiftSubCountLabel");
	PanelContainer *pop_count_pill = memnew(PanelContainer);
	pop_count_pill->add_theme_style_override("panel", _shift_box(kShiftAccent, kShiftAccent, 9, 7, 2, 0));
	pop_count_pill->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	shift_sub_count_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	pop_count_pill->add_child(shift_sub_count_label);
	pop_head_row->add_child(pop_count_pill);
	shift_sub_summary_label = _shift_make_label(String(), 10, kShiftMuted, false, "ShiftSubSummaryLabel");
	shift_sub_summary_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	pop_head_row->add_child(shift_sub_summary_label);
	Button *pop_close = memnew(Button);
	pop_close->set_name("ShiftSubCloseButton");
	pop_close->set_text(String::utf8("✕"));
	pop_close->set_custom_minimum_size(Size2(28, 28));
	pop_close->set_tooltip_text(TTR(String::utf8("关闭")));
	pop_close->add_theme_font_size_override("font_size", 12);
	_shift_style_button(pop_close, Color(0, 0, 0, 0), Color(1, 1, 1, 0.08f), Color(0, 0, 0, 0), kShiftMuted, 7, 4, 2);
	pop_close->connect("pressed", callable_mp(this, &AgentDock::_on_shift_sub_popup_close));
	pop_head_row->add_child(pop_close);

	PanelContainer *pop_hint_bar = memnew(PanelContainer);
	pop_hint_bar->add_theme_style_override("panel", _shift_box_side(Color(0.110f, 0.075f, 0.153f, 0.55f), kShiftBorderSoft, 0, 14, 14, 7, 7, 1, SIDE_BOTTOM));
	pop_col->add_child(pop_hint_bar);
	HBoxContainer *pop_hint_row = memnew(HBoxContainer);
	pop_hint_bar->add_child(pop_hint_row);
	Label *pop_hint = _shift_make_label(TTR(String::utf8("点击任意子代理，打开它的对话")), 10, kShiftMuted, false);
	pop_hint->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	pop_hint_row->add_child(pop_hint);

	ScrollContainer *pop_scroll = memnew(ScrollContainer);
	pop_scroll->set_name("ShiftSubListScroll");
	pop_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	pop_scroll->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	pop_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	pop_scroll->set_vertical_scroll_mode(ScrollContainer::SCROLL_MODE_AUTO);
	pop_col->add_child(pop_scroll);
	_shift_style_scrollbars(pop_scroll);
	MarginContainer *pop_margin = memnew(MarginContainer);
	pop_margin->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	pop_margin->add_theme_constant_override("margin_left", 10);
	pop_margin->add_theme_constant_override("margin_right", 10);
	pop_margin->add_theme_constant_override("margin_top", 8);
	pop_margin->add_theme_constant_override("margin_bottom", 10);
	pop_scroll->add_child(pop_margin);
	shift_sub_rows = memnew(VBoxContainer);
	shift_sub_rows->set_name("ShiftSubRows");
	shift_sub_rows->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	shift_sub_rows->add_theme_constant_override("separation", 6);
	pop_margin->add_child(shift_sub_rows);

	// Start on the main thread.
	shift_view_key = String();
	shift_tasks_open = true;
	shift_sub_popup_open = false;
}

// ---------------------------------------------------------------------------
// Data projection: host subagents + roster history + queue -> SHIFT entries
// ---------------------------------------------------------------------------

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
		while (j >= 0 && (active_items[j].created_ms > key.created_ms ||
				(active_items[j].created_ms == key.created_ms && active_items[j].order > key.order))) {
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

	// Indent tool cards into the transcript text column so they sit under the
	// assistant turn as compact cards instead of full-bleed table rows.
	MarginContainer *wrap = memnew(MarginContainer);
	wrap->set_name("ShiftToolRowWrap");
	wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	wrap->add_theme_constant_override("margin_left", 34);
	wrap->add_theme_constant_override("margin_right", 0);
	wrap->add_theme_constant_override("margin_top", 4);
	wrap->add_theme_constant_override("margin_bottom", 4);

	PanelContainer *line = memnew(PanelContainer);
	line->set_name("ShiftToolRow");
	line->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	const Color card_bg = tool_running ? Color(0.165f, 0.112f, 0.170f, 0.86f) : (tool_ok ? Color(0.110f, 0.075f, 0.153f, 0.82f) : Color(kShiftRed.r, kShiftRed.g, kShiftRed.b, 0.08f));
	const Color card_border = tool_running ? Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.34f) : (tool_ok ? kShiftBorderSoft : Color(kShiftRed.r, kShiftRed.g, kShiftRed.b, 0.35f));
	line->add_theme_style_override("panel", _shift_box(card_bg, card_border, 10, 0, 0, 1));
	wrap->add_child(line);
	VBoxContainer *col = memnew(VBoxContainer);
	col->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	col->add_theme_constant_override("separation", 0);
	line->add_child(col);

	Button *head = memnew(Button);
	head->set_name("ShiftToolHeader");
	head->set_custom_minimum_size(Size2(0, 32));
	head->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	head->set_focus_mode(Control::FOCUS_ALL);
	head->set_tooltip_text(full_text);
	_shift_style_button(head, Color(0, 0, 0, 0), Color(1, 1, 1, 0.05f), Color(0, 0, 0, 0), kShiftText, 10, 0, 0);
	if (p_on_toggle.is_valid()) {
		head->connect("pressed", p_on_toggle);
	}
	col->add_child(head);

	MarginContainer *hm = memnew(MarginContainer);
	hm->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	hm->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	hm->add_theme_constant_override("margin_left", 10);
	hm->add_theme_constant_override("margin_right", 8);
	hm->add_theme_constant_override("margin_top", 5);
	hm->add_theme_constant_override("margin_bottom", 5);
	head->add_child(hm);
	HBoxContainer *h = memnew(HBoxContainer);
	h->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	h->add_theme_constant_override("separation", 8);
	hm->add_child(h);
	// Glyph + color: success/running/failure must not rely on hue alone.
	const Color dot_color = tool_running ? kShiftAmber : (tool_ok ? kShiftGreenLight : kShiftRed);
	const String status_glyph = tool_running ? String::utf8("●") : (tool_ok ? String::utf8("✓") : String::utf8("✕"));
	h->add_child(_shift_make_label(status_glyph, 10, dot_color, true));
	h->add_child(_shift_make_label(tool_name, 12, kShiftSoft, true));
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
		dm->add_theme_constant_override("margin_left", 10);
		dm->add_theme_constant_override("margin_right", 10);
		dm->add_theme_constant_override("margin_top", 0);
		dm->add_theme_constant_override("margin_bottom", 10);
		col->add_child(dm);
		// Output lives on its own darker code surface so it reads as data, not
		// as more chat prose.
		PanelContainer *detail_surface = memnew(PanelContainer);
		detail_surface->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		detail_surface->add_theme_style_override("panel", _shift_box(Color(0.055f, 0.033f, 0.082f), kShiftBorderSoft, 8, 10, 8, 1));
		dm->add_child(detail_surface);
		RichTextLabel *detail = memnew(RichTextLabel);
		detail->set_name("ShiftToolDetail");
		detail->set_use_bbcode(false);
		detail->set_fit_content(true);
		detail->set_scroll_active(false);
		detail->set_selection_enabled(true);
		detail->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
		detail->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		_shift_apply_rich_mono(detail, 11, kShiftSoft);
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
	section->add_theme_constant_override("margin_left", 34);
	section->add_theme_constant_override("margin_right", 0);
	section->add_theme_constant_override("margin_top", 6);
	section->add_theme_constant_override("margin_bottom", 4);
	// Checklist lives on the same quiet card surface as tool rows.
	PanelContainer *card = memnew(PanelContainer);
	card->set_name("ShiftPlanCard");
	card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	card->add_theme_style_override("panel", _shift_box(Color(0.110f, 0.075f, 0.153f, 0.82f), kShiftBorderSoft, 11, 10, 8, 1));
	section->add_child(card);
	VBoxContainer *list = memnew(VBoxContainer);
	list->set_name("ShiftPlanList");
	list->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	list->add_theme_constant_override("separation", 5);
	card->add_child(list);

	Button *head = memnew(Button);
	head->set_name("ShiftPlanHeader");
	head->set_custom_minimum_size(Size2(0, 30));
	head->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	head->set_focus_mode(Control::FOCUS_ALL);
	head->set_default_cursor_shape(Control::CURSOR_POINTING_HAND);
	head->set_tooltip_text(TTR(String::utf8("点击展开或收起计划")));
	_shift_style_button(head, Color(0, 0, 0, 0), Color(1, 1, 1, 0.05f), Color(0, 0, 0, 0), kShiftText, 8, 0, 0);
	if (p_on_toggle.is_valid()) {
		head->connect("pressed", p_on_toggle);
	}
	list->add_child(head);
	MarginContainer *hm = memnew(MarginContainer);
	hm->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	hm->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	hm->add_theme_constant_override("margin_left", 2);
	hm->add_theme_constant_override("margin_right", 4);
	hm->add_theme_constant_override("margin_top", 3);
	hm->add_theme_constant_override("margin_bottom", 3);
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
	String summary = vformat(TTR(String::utf8("%d/%d 步")), done, total);
	if (failed > 0) {
		summary += vformat(TTR(String::utf8(" · %d 失败")), failed);
	}
	const Color summary_color = failed > 0 ? kShiftRedLight : (total > 0 && done >= total ? kShiftGreenLight : kShiftMuted);
	h->add_child(_shift_make_label(summary, 11, summary_color, false));
	h->add_child(_shift_make_label(p_expanded ? String::utf8("▾") : String::utf8("▸"), 10, kShiftMuted, false));
	_shift_ignore_mouse_recursive(hm);

	if (p_expanded && total > 0) {
		const String cls = failed > 0 ? String("hold") : (done >= total ? String("ok") : String("blue"));
		ProgressBar *bar = _shift_make_progress(cls, float(done) / float(total), 1.0f, "ShiftPlanProgress");
		bar->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		bar->set_custom_minimum_size(Size2(0, 4));
		list->add_child(bar);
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
			// The active step gets a soft amber lane so progress is visible at a
			// glance without turning the whole checklist into a stack of cards.
			PanelContainer *step_row = memnew(PanelContainer);
			step_row->set_name("ShiftPlanStepRow");
			step_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			const Color step_bg = is_running ? Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.08f) : (is_failed ? Color(kShiftRed.r, kShiftRed.g, kShiftRed.b, 0.07f) : Color(0, 0, 0, 0));
			const Color step_border = is_running ? Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.24f) : (is_failed ? Color(kShiftRed.r, kShiftRed.g, kShiftRed.b, 0.28f) : Color(0, 0, 0, 0));
			step_row->add_theme_style_override("panel", _shift_box(step_bg, step_border, 7, 6, 3, 1));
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
				PanelContainer *tool_chip = memnew(PanelContainer);
				tool_chip->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				tool_chip->set_tooltip_text(tool);
				tool_chip->add_theme_style_override("panel", _shift_box(Color(1, 1, 1, 0.045f), kShiftBorderSoft, 5, 6, 2, 1));
				Label *tool_label = _shift_make_label(tool, 9, kShiftMuted, false);
				tool_label->set_custom_minimum_size(Size2(118, 0));
				tool_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
				tool_label->set_clip_text(true);
				tool_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				tool_label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				tool_chip->add_child(tool_label);
				row->add_child(tool_chip);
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
	row->add_theme_style_override("panel", _shift_box_side(Color(0, 0, 0, 0), Color(kShiftBorderSoft.r, kShiftBorderSoft.g, kShiftBorderSoft.b, 0.70f), 0, 2, 2, 6, 6, 1, SIDE_BOTTOM));
	HBoxContainer *h = memnew(HBoxContainer);
	h->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	h->add_theme_constant_override("separation", 8);
	row->add_child(h);
	// Color-coded extension badge: scenes pink, scripts cyan, images green.
	const Color kind_color = _shift_artifact_kind_color(path);
	PanelContainer *kind_chip = memnew(PanelContainer);
	kind_chip->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	kind_chip->set_custom_minimum_size(Size2(38, 0));
	kind_chip->add_theme_style_override("panel", _shift_box(Color(kind_color.r, kind_color.g, kind_color.b, 0.12f), Color(kind_color.r, kind_color.g, kind_color.b, 0.30f), 5, 7, 2, 1));
	Label *kind = _shift_make_label(_shift_artifact_kind_zh(path), 9, kind_color, true);
	kind->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	kind_chip->add_child(kind);
	h->add_child(kind_chip);
	VBoxContainer *meta = memnew(VBoxContainer);
	meta->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	meta->add_theme_constant_override("separation", 0);
	h->add_child(meta);
	const String file_name = path.get_file().is_empty() ? path : path.get_file();
	Label *name = _shift_make_label(file_name, 12, kShiftBright, true);
	name->set_clip_text(true);
	name->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	name->set_tooltip_text(path);
	meta->add_child(name);
	String dir = path.get_base_dir().trim_prefix("res://");
	if (dir.is_empty()) {
		dir = String("res://");
	}
	const int added = int(p_res.get("added", 0));
	const int removed = int(p_res.get("removed", 0));
	HBoxContainer *sub = memnew(HBoxContainer);
	sub->add_theme_constant_override("separation", 5);
	meta->add_child(sub);
	Label *dir_label = _shift_make_label(dir, 10, kShiftMuted, false);
	dir_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	dir_label->set_clip_text(true);
	dir_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	dir_label->set_tooltip_text(path.get_base_dir());
	sub->add_child(dir_label);
	if (added > 0) {
		sub->add_child(_shift_make_label(vformat(String::utf8("+%d"), added), 10, kShiftGreenLight, true));
	}
	if (removed > 0) {
		sub->add_child(_shift_make_label(vformat(String::utf8("−%d"), removed), 10, kShiftRedLight, true));
	}
	const bool staged = bool(p_res.get("staged", false));
	if (staged) {
		PanelContainer *staged_pill = memnew(PanelContainer);
		staged_pill->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		staged_pill->add_theme_style_override("panel", _shift_box(Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.12f), Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.32f), 99, 8, 3, 1));
		staged_pill->add_child(_shift_make_label(TTR(String::utf8("待审")), 10, kShiftAmberLight, true));
		h->add_child(staged_pill);
	}
	Button *open = memnew(Button);
	open->set_name("ShiftArtifactOpen");
	open->set_text(TTR(String::utf8("打开")));
	open->set_focus_mode(Control::FOCUS_ALL);
	open->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	open->set_default_cursor_shape(Control::CURSOR_POINTING_HAND);
	open->add_theme_font_size_override("font_size", _shift_sp(10));
	_shift_style_button(open, Color(kShiftBlue.r, kShiftBlue.g, kShiftBlue.b, 0.08f), Color(kShiftBlue.r, kShiftBlue.g, kShiftBlue.b, 0.18f), Color(kShiftBlue.r, kShiftBlue.g, kShiftBlue.b, 0.28f), kShiftBlue, 6, 8, 3);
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
	_shift_style_button(reveal, Color(0, 0, 0, 0), Color(1, 1, 1, 0.06f), kShiftBorderSoft, kShiftSoft, 6, 8, 3);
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
	wrap->add_theme_constant_override("margin_top", 3);
	wrap->add_theme_constant_override("margin_bottom", 3);
	PanelContainer *row = memnew(PanelContainer);
	row->set_name("ShiftQueuedRow");
	row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	// Next-step steers look like a warm stub of the composer: visibly waiting,
	// not yet part of the transcript.
	Ref<StyleBoxFlat> queued_box = _shift_box(Color(0.165f, 0.106f, 0.188f, 0.94f), Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.34f), 10, 12, 7, 1);
	queued_box->set_border_width(SIDE_LEFT, 3);
	row->add_theme_style_override("panel", queued_box);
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
		h->add_child(_shift_make_label(vformat(TTR(String::utf8("+%d 附件")), attachments.size()), 10, kShiftMuted, false));
	}
	Button *cancel = memnew(Button);
	cancel->set_name("ShiftQueuedCancel");
	cancel->set_text(TTR(String::utf8("取消")));
	cancel->set_focus_mode(Control::FOCUS_ALL);
	cancel->set_default_cursor_shape(Control::CURSOR_POINTING_HAND);
	cancel->set_tooltip_text(TTR(String::utf8("从下一步队列移除")));
	cancel->add_theme_font_size_override("font_size", _shift_sp(10));
	_shift_style_button(cancel, Color(0, 0, 0, 0), Color(kShiftRed.r, kShiftRed.g, kShiftRed.b, 0.12f), Color(kShiftRed.r, kShiftRed.g, kShiftRed.b, 0.28f), kShiftMuted, 6, 8, 3);
	cancel->add_theme_color_override("font_hover_color", kShiftRedLight);
	if (p_cancel.is_valid()) {
		cancel->connect("pressed", p_cancel);
	}
	h->add_child(cancel);
	return wrap;
}

} // namespace

// ---------------------------------------------------------------------------
// Interaction
// ---------------------------------------------------------------------------

void AgentDock::_on_shift_subagents_pressed() {
	shift_sub_popup_open = !shift_sub_popup_open;
	_render_shift(nullptr, shift_state_cache, shift_cards_cache);
}

void AgentDock::_on_shift_sub_scrim_input(const Ref<InputEvent> &p_event) {
	Ref<InputEventMouseButton> mb = p_event;
	if (mb.is_valid() && mb->get_button_index() == MouseButton::LEFT && mb->is_pressed()) {
		_on_shift_sub_popup_close();
	}
}

void AgentDock::_on_shift_sub_popup_close() {
	if (!shift_sub_popup_open) {
		return;
	}
	shift_sub_popup_open = false;
	_render_shift(nullptr, shift_state_cache, shift_cards_cache);
}

void AgentDock::_open_shift_thread(const String &p_key) {
	shift_view_key = p_key;
	shift_sub_popup_open = false;
	_render_shift(nullptr, shift_state_cache, shift_cards_cache);
}

void AgentDock::_on_shift_back_pressed() {
	_open_shift_thread(String());
}

void AgentDock::_on_shift_task_toggle() {
	bool was_at_bottom = true;
	if (shift_feed_scroll != nullptr) {
		if (VScrollBar *vbar = shift_feed_scroll->get_v_scroll_bar()) {
			was_at_bottom = vbar->get_value() >= vbar->get_max() - vbar->get_page() - 24.0;
		}
	}
	shift_tasks_open = !shift_tasks_open;
	if (shift_task_scroll != nullptr) {
		const int count = shift_task_rows != nullptr ? shift_task_rows->get_child_count() : 0;
		const bool show_rows = shift_tasks_open && count > 0;
		shift_task_scroll->set_visible(show_rows);
		if (show_rows) {
			const int visible_rows = MIN(count, 4);
			const int list_h = visible_rows * 46 + MAX(0, visible_rows - 1) * 6 + 8;
			shift_task_scroll->set_custom_minimum_size(Size2(0, list_h));
		}
	}
	if (shift_task_toggle_label != nullptr) {
		shift_task_toggle_label->set_text(shift_tasks_open ? TTR(String::utf8("收起 ▴")) : TTR(String::utf8("展开 ▾")));
	}
	if (shift_task_toggle != nullptr) {
		shift_task_toggle->set_tooltip_text(shift_tasks_open ? TTR(String::utf8("收起任务列表")) : TTR(String::utf8("展开任务列表")));
	}
	// Signature includes the drawer state so the next periodic refresh does not
	// snap the drawer back to its previous state.
	shift_last_signature = String();
	// Resizing the drawer changes the feed viewport height; keep the latest
	// message in view when the user was already reading at the bottom.
	if (was_at_bottom) {
		shift_feed_pending_scroll = -1.0;
		shift_feed_scroll_frames = 0;
	}
}

void AgentDock::_on_shift_thread_input(const Ref<InputEvent> &p_event, const String &p_key) {
	Ref<InputEventMouseButton> mb = p_event;
	if (mb.is_valid() && mb->get_button_index() == MouseButton::LEFT && mb->is_pressed()) {
		_open_shift_thread(p_key);
	}
}

void AgentDock::_on_shift_task_row_input(const Ref<InputEvent> &p_event, const String &p_key) {
	_on_shift_thread_input(p_event, p_key);
}

void AgentDock::_on_shift_starter_pressed(const String &p_text) {
	if (chat_input == nullptr) {
		return;
	}
	chat_input->set("text", p_text);
	chat_input->call("grab_focus");
	if (chat_send != nullptr && chat_send->is_visible()) {
		_send_chat();
	}
}

void AgentDock::_on_shift_at_chip_pressed() {
	if (chat_input == nullptr) {
		return;
	}
	chat_input->call("grab_focus");
	String text = chat_input->get_text();
	int pos = chat_input->get_caret_column();
	if (pos < 0 || pos > text.length()) {
		pos = text.length();
	}
	String insert = String::utf8("@");
	if (pos > 0) {
		const String prev = text.substr(pos - 1, 1);
		if (prev != " " && prev != "\n" && prev != "\t") {
			insert = String::utf8(" @");
		}
	}
	text = text.substr(0, pos) + insert + text.substr(pos);
	chat_input->set_text(text);
	chat_input->set_caret_column(pos + insert.length());
	_open_chat_reference_popup(String(), pos + insert.length());
}

void AgentDock::_on_shift_auto_chip_pressed() {
	const String cur = shift_tier_cache.is_empty() ? String("write") : shift_tier_cache;
	if (cur == "read-only") {
		const String prev = (shift_tier_before_readonly == "danger" || shift_tier_before_readonly == "full")
				? shift_tier_before_readonly
				: String("write");
		if (prev == "write") {
			_apply_shift_permission_tier("write");
		}
		_apply_shift_permission_tier("danger");
		return;
	}
	const String target = (cur == "danger" || cur == "full") ? String("write") : String("danger");
	_apply_shift_permission_tier(target);
}

void AgentDock::_on_shift_readonly_chip_pressed() {
	const String cur = shift_tier_cache.is_empty() ? String("write") : shift_tier_cache;
	if (cur == "read-only") {
		const String target = (shift_tier_before_readonly.is_empty() || shift_tier_before_readonly == "read-only")
				? String("write")
				: shift_tier_before_readonly;
		_apply_shift_permission_tier(target);
		return;
	}
	shift_tier_before_readonly = cur;
	_apply_shift_permission_tier("read-only");
}

void AgentDock::_apply_shift_permission_tier(const String &p_tier) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || p_tier.is_empty()) {
		return;
	}
	const Dictionary result = host->set_host_tier(p_tier);
	if (!bool(result.get("ok", false))) {
		shift_permission_error = String(result.get("message", String()));
		if (shift_permission_error.is_empty()) {
			shift_permission_error = TTR(String::utf8("当前无法切换权限"));
		}
		shift_tier_cache = String(host->get_snapshot().get("tier", shift_tier_cache));
		_refresh_shift_permission_chips(shift_tier_cache);
		shift_last_signature = String();
		_render_shift(host, host->llm_state(), host->llm_cards());
		return;
	}
	shift_permission_error = String();
	shift_tier_cache = String(result.get("tier", p_tier));
	_refresh_tier_button(shift_tier_cache);
	_refresh_shift_permission_chips(shift_tier_cache);
	shift_last_signature = String();
	_render_shift(host, host->llm_state(), host->llm_cards());
	refresh(host->get_snapshot());
}

void AgentDock::_refresh_shift_permission_chips(const String &p_tier) {
	shift_tier_cache = p_tier.is_empty() ? String("read-only") : p_tier;
	const bool readonly = shift_tier_cache == "read-only";
	const bool auto_on = shift_tier_cache == "danger" || shift_tier_cache == "full";
	const Color chip_bg(0.165f, 0.115f, 0.215f, 0.78f);
	const Color chip_hover(0.230f, 0.160f, 0.290f, 0.92f);
	if (shift_at_chip != nullptr) {
		_shift_style_button(shift_at_chip, Color(0.190f, 0.130f, 0.240f, 0.85f), chip_hover, kShiftBorderSoft, kShiftBlue, 7, 9, 3);
	}
	if (shift_perm_chip != nullptr) {
		String label = TTR(String::utf8("每次询问"));
		String hint = TTR(String::utf8("每次写入都会先询问"));
		if (readonly) {
			label = TTR(String::utf8("只读"));
			hint = TTR(String::utf8("只允许读取和查询，不允许修改工程"));
		} else if (shift_tier_cache == "full") {
			label = TTR(String::utf8("全部允许"));
			hint = TTR(String::utf8("不再确认任何写入或运行操作"));
		} else if (auto_on) {
			label = TTR(String::utf8("自动审批"));
			hint = TTR(String::utf8("常规写入自动执行，高风险操作仍需审批"));
		}
		shift_perm_chip->set_text(label + String::utf8(" ⌄"));
		shift_perm_chip->set_tooltip_text(vformat(TTR(String::utf8("当前权限：%s。点击切换")), label));
		if (readonly) {
			_shift_style_button(shift_perm_chip, Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.16f),
					Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.24f),
					Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.45f), kShiftAmberLight, 7, 9, 3);
		} else if (auto_on) {
			_shift_style_button(shift_perm_chip, Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.16f),
					Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.24f),
					Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.45f), kShiftAccentLight, 7, 9, 3);
		} else {
			_shift_style_button(shift_perm_chip, chip_bg, chip_hover, kShiftBorderSoft, kShiftSoft, 7, 9, 3);
		}
		shift_perm_chip->set_tooltip_text(vformat(TTR(String::utf8("当前权限：%s。点击切换")), label));
	}
	_refresh_shift_permission_popup();
}

void AgentDock::_refresh_shift_permission_popup() {
	if (shift_perm_rows.is_empty()) {
		return;
	}
	for (int i = 0; i < shift_perm_rows.size(); i++) {
		Button *row = shift_perm_rows[i];
		if (row == nullptr) {
			continue;
		}
		const String tier = String(row->get_meta("tier", String()));
		const bool active = tier == shift_tier_cache;
		const String name = String(row->get_meta("label", String()));
		row->set_text((active ? String::utf8("✓ ") : String::utf8("　")) + name);
		if (active) {
			_shift_style_button(row, Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.16f),
					Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.24f),
					Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.35f), kShiftAccentLight, 7, 10, 0);
		} else {
			_shift_style_button(row, Color(0, 0, 0, 0), Color(1, 1, 1, 0.06f), Color(0, 0, 0, 0), kShiftSoft, 7, 10, 0);
			row->add_theme_color_override("font_hover_color", kShiftBright);
		}
	}
}

void AgentDock::_on_shift_permission_chip_pressed() {
	if (shift_perm_panel != nullptr && shift_perm_panel->is_visible()) {
		_close_shift_permission_popup();
		return;
	}
	_open_shift_permission_popup();
}

void AgentDock::_on_shift_permission_scrim_input(const Ref<InputEvent> &p_event) {
	Ref<InputEventMouseButton> mouse = p_event;
	if (mouse.is_valid() && mouse->is_pressed() && mouse->get_button_index() == MouseButton::LEFT) {
		_close_shift_permission_popup();
	}
}

void AgentDock::_on_shift_permission_pick(const String &p_tier) {
	_close_shift_permission_popup();
	_apply_shift_permission_tier(p_tier);
}

void AgentDock::_open_shift_permission_popup() {
	if (shift_perm_panel == nullptr || shift_perm_chip == nullptr) {
		return;
	}
	_refresh_shift_permission_popup();
	shift_perm_panel->set_visible(true);
	const Size2 panel_size = shift_perm_panel->get_combined_minimum_size();
	const Vector2 chip_pos = shift_perm_chip->get_global_transform().get_origin();
	const Size2 chip_size = shift_perm_chip->get_size();
	Vector2 pos(chip_pos.x, chip_pos.y - panel_size.y - 6);
	if (pos.y < 8) {
		pos.y = chip_pos.y + chip_size.y + 6;
	}
	const Rect2 dock_rect = get_global_rect();
	if (dock_rect.size.x >= panel_size.x + 16) {
		pos.x = CLAMP(pos.x, dock_rect.position.x + 8.0f, dock_rect.position.x + dock_rect.size.x - panel_size.x - 8.0f);
	} else {
		pos.x = CLAMP(pos.x, 8.0f, MAX(8.0f, get_viewport_rect().size.x - panel_size.x - 8.0f));
	}
	shift_perm_panel->set_position(pos);
	shift_perm_panel->set_size(panel_size);
	if (shift_perm_scrim != nullptr) {
		shift_perm_scrim->set_visible(true);
	}
	shift_perm_open = true;
}

void AgentDock::_close_shift_permission_popup() {
	if (shift_perm_panel != nullptr) {
		shift_perm_panel->set_visible(false);
	}
	if (shift_perm_scrim != nullptr) {
		shift_perm_scrim->set_visible(false);
	}
	shift_perm_open = false;
}

void AgentDock::_on_shift_approval_toggle_pressed() {
	shift_approval_expanded = !shift_approval_expanded;
	shift_last_signature = String();
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		_render_shift(host, host->llm_state(), host->llm_cards());
	}
}

void AgentDock::_on_shift_tool_toggled(const String &p_key) {
	const bool was_expanded = shift_expanded_tools.has(p_key) && bool(shift_expanded_tools[p_key]);
	shift_expanded_tools[p_key] = !was_expanded;
	shift_last_signature = String();
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		_render_shift(host, host->llm_state(), host->llm_cards());
	}
}

void AgentDock::_on_shift_queued_cancel(int p_index) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	host->llm_steer_remove(host->chat_active_id(), p_index);
	shift_last_signature = String();
	_render_shift(host, host->llm_state(), host->llm_cards());
}

// ---------------------------------------------------------------------------
// Layout / ticking
// ---------------------------------------------------------------------------

void AgentDock::_layout_shift_overlays() {
	if (shift_sub_panel != nullptr) {
		const float dock_w = MAX(get_size().x, 320.0f);
		const float dock_h = MAX(get_size().y, 240.0f);
		const float pop_w = MIN(680.0f, dock_w - 24.0f);
		int rows = shift_sub_rows != nullptr ? shift_sub_rows->get_child_count() : 0;
		float content_h = 110.0f + float(MAX(1, rows)) * 68.0f;
		float pop_h = MIN(content_h, MAX(150.0f, dock_h - 140.0f));
		shift_sub_panel->set_anchor(SIDE_LEFT, 1.0f, false, false);
		shift_sub_panel->set_anchor(SIDE_RIGHT, 1.0f, false, false);
		shift_sub_panel->set_anchor(SIDE_TOP, 0.0f, false, false);
		shift_sub_panel->set_anchor(SIDE_BOTTOM, 0.0f, false, false);
		shift_sub_panel->set_offset(SIDE_LEFT, -pop_w - 14.0f);
		shift_sub_panel->set_offset(SIDE_RIGHT, -14.0f);
		shift_sub_panel->set_offset(SIDE_TOP, 64.0f);
		shift_sub_panel->set_offset(SIDE_BOTTOM, 64.0f + pop_h);
	}
	if (shift_feed_scroll != nullptr) {
		// Keep the scroll container sized to the remaining transcript space.
		shift_feed_scroll->set_custom_minimum_size(Size2(0, 0));
		if (shift_feed != nullptr) {
			MarginContainer *feed_margin = Object::cast_to<MarginContainer>(shift_feed->get_parent());
			if (feed_margin != nullptr) {
				const float h = MAX(0.0f, shift_feed_scroll->get_size().y - 24.0f);
				feed_margin->set_custom_minimum_size(Size2(0, h));
			}
		}
	}
}

void AgentDock::_tick_shift_ui(uint64_t p_now_ms) {
	// ScrollContainer max-scroll is only known after the rebuilt transcript has
	// been laid out; keep applying the pending target for a few frames so long
	// answers always land fully in view.
	if (shift_feed_pending_scroll > -1.5 && shift_feed_scroll != nullptr && shift_feed != nullptr) {
		VScrollBar *bar = shift_feed_scroll->get_v_scroll_bar();
		if (bar != nullptr) {
			const double max_scroll = MAX(0.0, bar->get_max() - bar->get_page());
			const double target = shift_feed_pending_scroll < 0.0 ? max_scroll : MIN(shift_feed_pending_scroll, max_scroll);
			shift_feed_scroll->set_v_scroll(int(ceil(target - 0.5)));
		}
		shift_feed_scroll_frames++;
		if (shift_feed_scroll_frames >= 8) {
			shift_feed_pending_scroll = -2.0;
		}
	}
	if (approval_card == nullptr || !approval_card->is_visible() || shift_approval_countdown == nullptr) {
		return;
	}
	const double now_sec = OS::get_singleton() != nullptr ? double(p_now_ms) / 1000.0 : 0.0;
	if (shift_approval_deadline > 0.0) {
		const int remaining = MAX(0, int(ceil(shift_approval_deadline - now_sec)));
		if (remaining > 0) {
			shift_approval_countdown->set_text(vformat(TTR(String::utf8("%d 秒后自动拒绝")), remaining));
		} else {
			shift_approval_countdown->set_text(TTR(String::utf8("即将自动拒绝")));
		}
	}
}

// ---------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------

// The SHIFT header overlays (chat chip row, task bar row) are anchored inside
// Buttons, which are not Containers: Godot never re-runs the anchor preset when
// the button's own size changes, so do it from the "resized" signal instead.
void AgentDock::_shift_fit_button_overlays() {
	const Button *buttons[2] = { chat_model_button, shift_task_toggle };
	for (const Button *button : buttons) {
		if (button == nullptr) {
			continue;
		}
		for (int i = 0; i < button->get_child_count(); i++) {
			MarginContainer *pad = Object::cast_to<MarginContainer>(button->get_child(i));
			if (pad != nullptr) {
				pad->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
			}
		}
	}
}

void AgentDock::_shift_fit_model_chip() {
	if (chat_model_button == nullptr || chat_model_chip_name == nullptr) {
		return;
	}
	const Ref<Font> name_font = chat_model_chip_name->get_theme_font("font");
	const int name_font_size = chat_model_chip_name->get_theme_font_size("font_size");
	float width = name_font.is_valid()
			? name_font->get_string_size(chat_model_chip_name->get_text(), HORIZONTAL_ALIGNMENT_LEFT, -1, name_font_size).x
			: chat_model_chip_name->get_combined_minimum_size().x;
	// Name label is clipped, so the line's own minimum size is exactly the
	// effort caption + gaps + chevron (hidden effort is excluded).
	if (Container *line = Object::cast_to<Container>(chat_model_chip_name->get_parent())) {
		width += line->get_combined_minimum_size().x;
		if (Container *pad = Object::cast_to<Container>(line->get_parent())) {
			width += pad->get_theme_constant("margin_left") + pad->get_theme_constant("margin_right");
		}
	}
	chat_model_button->set_custom_minimum_size(Size2(CLAMP(ceil(width) + 2.0f, 96.0f, 240.0f), 20));
}

void AgentDock::_render_shift(AgentHost *p_host, const Dictionary &p_state, const Array &p_cards) {
	if (shift_feed == nullptr) {
		return;
	}
	if (p_host != nullptr) {
		shift_state_cache = p_state;
		shift_cards_cache = p_cards;
		shift_entries_cache = _shift_collect_entries(p_host);
	}
	// Legacy SHIFT replacements stay hidden even when _render_chat runs first.
	if (chat_team_badge != nullptr) {
		chat_team_badge->set_visible(false);
	}
	if (chat_team_strip != nullptr) {
		chat_team_strip->set_visible(false);
	}
	if (game_context_bar != nullptr) {
		game_context_bar->set_visible(false);
	}
	if (chat_turn_rail != nullptr) {
		chat_turn_rail->set_visible(false);
	}
	Control *shift_status_bar = Object::cast_to<Control>(find_child("ChatStatusBar", true, false));
	if (shift_status_bar != nullptr) {
		shift_status_bar->set_visible(false);
	}
	// The model chip shows the model id verbatim plus the upstream effort token
	// when the model exposes reasoning levels (_render_chat_model fills both just
	// before this runs); here we only size the chip to that text.
	if (chat_model_chip_name != nullptr) {
		_shift_fit_model_chip();
	}
	if (Label *shift_composer_hint = Object::cast_to<Label>(find_child("ShiftComposerHint", true, false))) {
		const String model_name = chat_model_chip_name != nullptr ? chat_model_chip_name->get_text().strip_edges() : String();
		const String hint_tail = TTR(String::utf8("Enter 发送 / Shift+Enter 换行"));
		shift_composer_hint->set_text(model_name.is_empty() ? hint_tail : model_name + String::utf8(" · ") + hint_tail);
	}
	const Dictionary state = shift_state_cache;
	const Array raw_cards = shift_cards_cache;
	Array entries = shift_entries_cache;

	// Validate the selected thread against live entries.
	if (!shift_view_key.is_empty() && _shift_find_entry(entries, shift_view_key).is_empty()) {
		shift_view_key = String();
	}
	const bool in_thread = !shift_view_key.is_empty();
	Dictionary view_entry = in_thread ? _shift_find_entry(entries, shift_view_key) : Dictionary();

	Dictionary sig_data;
	sig_data["view"] = shift_view_key;
	sig_data["tasks"] = shift_tasks_open;
	sig_data["popup"] = shift_sub_popup_open;
	sig_data["width"] = int(get_size().x);
	sig_data["state"] = state;
	sig_data["cards"] = raw_cards;
	sig_data["entries"] = entries;
	const String full_sig = JSON::stringify(sig_data);
	const String signature = uitos((uint64_t)full_sig.hash());
	if (p_host != nullptr && signature == shift_last_signature) {
		return;
	}
	shift_last_signature = signature;

	// Merge live assistant delta exactly like the legacy transcript so SHIFT
	// never duplicates or drops the streaming bubble.
	Array cards = raw_cards;
	const String phase = String(state.get("phase", "idle"));
	const String streaming_text = String(state.get("assistant_text", String()));
	if (phase == "streaming" && !streaming_text.is_empty()) {
		int last_user = -1;
		for (int i = cards.size() - 1; i >= 0; i--) {
			if (cards[i].get_type() == Variant::DICTIONARY && String(Dictionary(cards[i]).get("role", String())) == "user") {
				last_user = i;
				break;
			}
		}
		bool merged = false;
		for (int i = cards.size() - 1; i > last_user; i--) {
			if (cards[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			Dictionary card = cards[i];
			if (String(card.get("kind", String())) != "message" || String(card.get("role", String())) != "assistant") {
				continue;
			}
			const String committed = String(card.get("content", String())).strip_edges();
			const String live = streaming_text.strip_edges();
			if (live.begins_with(committed) || committed.begins_with(live)) {
				if (live.length() > committed.length()) {
					card["content"] = streaming_text;
				}
				card["status"] = "streaming";
				cards[i] = card;
				merged = true;
			}
			break;
		}
		if (!merged) {
			Dictionary streaming_card;
			streaming_card["kind"] = "message";
			streaming_card["role"] = "assistant";
			streaming_card["content"] = streaming_text;
			streaming_card["status"] = "streaming";
			streaming_card["unix_time"] = 0.0;
			cards.push_back(streaming_card);
		}
	}

	// Counts for chrome + task drawer.
	int running_count = 0;
	int done_count = 0;
	int paused_count = 0;
	int idle_count = 0;
	int report_count = 0;
	int64_t total_elapsed = 0;
	String first_running_role;
	int64_t first_running_steps = 0;
	int64_t first_running_max = 0;
	for (int i = 0; i < entries.size(); i++) {
		if (entries[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary e = entries[i];
		const String status = String(e.get("status", String()));
		if (_shift_is_running(status)) {
			running_count++;
			if (first_running_role.is_empty()) {
				first_running_role = String(e.get("role_label", String()));
				first_running_steps = int64_t(e.get("steps", 0));
				first_running_max = int64_t(e.get("max_steps", 0));
			}
		} else if (status == "paused" || status == "waiting_approval") {
			paused_count++;
		} else if (_shift_is_terminal(status)) {
			done_count++;
			report_count++;
		} else {
			idle_count++;
		}
		const int64_t elapsed = int64_t(e.get("elapsed_ms", 0));
		if (elapsed > 0) {
			total_elapsed += elapsed;
		}
	}

	const Variant approval_value = state.get("pending_approval", Variant());
	Dictionary approval;
	if (approval_value.get_type() == Variant::DICTIONARY) {
		approval = approval_value;
	}
	const bool has_approval = !approval.is_empty();

	// Auto-expand the task drawer while work is active or waiting; collapse it
	// to a slim summary row once every task is finished. Manual toggles win
	// until the next active/completed transition.
	const bool all_tasks_done = !entries.is_empty() && running_count == 0 && paused_count == 0 && idle_count == 0;
	const int tasks_auto_mode = entries.is_empty() ? -1 : (all_tasks_done ? 1 : 0);
	if (tasks_auto_mode != shift_tasks_auto_mode) {
		if (tasks_auto_mode >= 0) {
			shift_tasks_open = !all_tasks_done;
		}
		shift_tasks_auto_mode = tasks_auto_mode;
	}

	// Permission chips mirror the host tier so users can see and change the
	// current guardrails right next to the composer.
	String tier_now = String(state.get("tier", String()));
	if (tier_now.is_empty() && p_host != nullptr) {
		tier_now = String(p_host->get_snapshot().get("tier", "write"));
	}
	if (tier_now.is_empty()) {
		tier_now = shift_tier_cache.is_empty() ? String("write") : shift_tier_cache;
	}
	_refresh_shift_permission_chips(tier_now);
	const bool busy_now = phase == "streaming" || phase == "waiting_approval" || running_count > 0;
	const Array steer_pending_now = state.get("steer_pending_items", Array());
	const bool has_steer_pending_now = !steer_pending_now.is_empty() || !chat_steer_queue.is_empty();
	if (chat_cancel != nullptr) {
		chat_cancel->set_visible(busy_now);
	}
	if (Label *composer_header = Object::cast_to<Label>(find_child("ShiftComposerHeader", true, false))) {
		if (!shift_permission_error.is_empty()) {
			composer_header->set_text(TTR(String::utf8("权限切换失败：")) + _shift_clean_text(shift_permission_error, 46));
		} else if (busy_now) {
			composer_header->set_text(has_steer_pending_now
					? TTR(String::utf8("运行中 · 下一条已排队"))
					: TTR(String::utf8("运行中 · 发送将插话到下一步")));
		} else {
			composer_header->set_text(TTR(String::utf8("发给主助手")));
		}
	}
	if (chat_input != nullptr) {
		const String placeholder = busy_now
				? TTR(String::utf8("运行中…可继续输入下一步，发送后插话到当前步骤之后"))
				: TTR(String::utf8("描述你想做的事，@ 引用文件…"));
		chat_input->set("placeholder_text", placeholder);
	}

	// --- Header chrome -------------------------------------------------------
	const int sub_count = entries.size();
	if (shift_subagents_count_label != nullptr) {
		shift_subagents_count_label->set_text(itos(sub_count));
	}
	// An idle "0" badge is pure noise; the branch glyph alone stays as the entry
	// point and the badge only appears once there is something to look at.
	Control *sub_count_pill = Object::cast_to<Control>(find_child("ShiftSubagentsCountPill", true, false));
	if (sub_count_pill != nullptr) {
		sub_count_pill->set_visible(sub_count > 0);
	}
	if (shift_subagents_button != nullptr) {
		const bool active = shift_sub_popup_open || !shift_view_key.is_empty();
		shift_subagents_button->set_custom_minimum_size(Size2(sub_count > 0 ? 58 : 34, 34));
		_shift_style_button(shift_subagents_button,
				active ? Color(1.0f, 0.165f, 0.592f, 0.20f) : Color(0, 0, 0, 0),
				Color(1, 1, 1, 0.06f),
				active ? Color(1.0f, 0.165f, 0.592f, 0.45f) : Color(0, 0, 0, 0),
				active ? kShiftAccentLight : kShiftText, 7, 6, 5);
	}
	if (shift_header_status_pill != nullptr && shift_header_status_label != nullptr) {
		String text = TTR(String::utf8("● 待命"));
		String cls = "ok";
		if (in_thread) {
			const String sub_status = String(view_entry.get("status", "running"));
			text = String::utf8("● ") + _shift_status_label(sub_status);
			cls = _shift_status_class(sub_status);
		} else if (has_approval || phase == "waiting_approval") {
			text = TTR(String::utf8("● 待审批"));
			cls = "run";
		} else if (phase == "streaming" || running_count > 0) {
			text = TTR(String::utf8("● 运行中"));
			cls = "run";
		} else if (phase == "error" || phase == "failed") {
			text = TTR(String::utf8("● 需关注"));
			cls = "hold";
		} else if (phase == "done" || phase == "completed" || report_count > 0) {
			text = TTR(String::utf8("● 已完成"));
			cls = "ok";
		}
		_shift_style_status_plain(shift_header_status_pill, shift_header_status_label, text, cls);
		// Compact dot-only pill: the full status stays in the tooltip and in the
		// task/status surfaces, while the header keeps its narrow footprint.
		shift_header_status_label->set_text(String::utf8("●"));
		shift_header_status_pill->set_tooltip_text(text);
		shift_header_status_pill->set_visible(true);
	}
	if (session_title_label != nullptr) {
		session_title_label->set_text(TTR(String::utf8("值班台")));
	}
	if (session_meta_label != nullptr) {
		if (in_thread) {
			const String role_label = String(view_entry.get("role_label", TTR(String::utf8("子代理"))));
			session_meta_label->set_text(vformat(TTR(String::utf8("%s · 子代理")), role_label));
		} else {
			session_meta_label->set_text(vformat(TTR(String::utf8("主助手 · %d 条回报")), report_count));
		}
	}

	// --- Thread bar ----------------------------------------------------------
	if (shift_thread_bar != nullptr) {
		// One header row for both parent and subagent conversations; switching
		// between them swaps the header meta/status and the transcript feed.
		shift_thread_bar->set_visible(false);
	}
	if (shift_back_button != nullptr) {
		shift_back_button->set_visible(in_thread);
	}
	if (shift_thread_avatar != nullptr && shift_thread_avatar_label != nullptr) {
		if (in_thread) {
			const String role = String(view_entry.get("role", String()));
			const String role_label = String(view_entry.get("role_label", String()));
			const Color bg = _shift_avatar_bg(role);
			shift_thread_avatar->add_theme_style_override("panel", _shift_box(bg, Color(1, 1, 1, 0.08f), 9, 0, 0, 1));
			shift_thread_avatar_label->set_text(role_label.is_empty() ? TTR(String::utf8("子")) : role_label.substr(0, 1));
		} else {
			shift_thread_avatar->add_theme_style_override("panel", _shift_box(kShiftAccent, Color(1, 1, 1, 0.08f), 9, 0, 0, 1));
			shift_thread_avatar_label->set_text(TTR(String::utf8("值")));
		}
	}
	if (in_thread) {
		const String status = String(view_entry.get("status", "running"));
		const String status_cls = _shift_status_class(status);
		if (shift_thread_title != nullptr) {
			shift_thread_title->set_text(vformat(TTR(String::utf8("%s 子代理")), String(view_entry.get("role_label", TTR(String::utf8("子代理"))))));
		}
		if (shift_thread_subtitle != nullptr) {
			// Status already lives in the pill; the subtitle carries context only.
			shift_thread_subtitle->set_text(vformat(TTR(String::utf8("子代理对话 · 步骤 %s")), _shift_steps_text(view_entry)));
		}
		if (shift_thread_status_pill != nullptr && shift_thread_status_label != nullptr) {
			String text = String::utf8("● ") + _shift_status_label(status);
			if (status == "running" || status == "paused" || status == "waiting_approval") {
				text += String::utf8(" · ") + _shift_steps_text(view_entry);
			} else if (int(view_entry.get("max_steps", 0)) > 0) {
				text += String::utf8(" · ") + _shift_steps_text(view_entry);
			}
			_shift_style_status_plain(shift_thread_status_pill, shift_thread_status_label, text, status_cls);
		}
	} else {
		if (shift_thread_title != nullptr) {
			shift_thread_title->set_text(TTR(String::utf8("主对话")));
		}
		if (shift_thread_subtitle != nullptr) {
			String sub = vformat(TTR(String::utf8("与主助手对话 · %d 条回报")), report_count);
			if (has_approval) {
				sub += TTR(String::utf8(" · 待批准"));
			}
			shift_thread_subtitle->set_text(sub);
		}
		if (shift_thread_status_pill != nullptr && shift_thread_status_label != nullptr) {
			String text = TTR(String::utf8("● 待命"));
			String cls = "ok";
			if (has_approval || phase == "waiting_approval") {
				text = TTR(String::utf8("● 待审批"));
				cls = "run";
			} else if (phase == "streaming" || running_count > 0) {
				text = TTR(String::utf8("● 运行中"));
				cls = "run";
			} else if (phase == "error" || phase == "failed") {
				text = TTR(String::utf8("● 需关注"));
				cls = "hold";
			} else if (phase == "done" || phase == "completed" || report_count > 0) {
				text = TTR(String::utf8("● 已完成"));
				cls = "ok";
			}
			_shift_style_status_plain(shift_thread_status_pill, shift_thread_status_label, text, cls);
		}
	}
	Node *thread_tools_node = find_child("ShiftThreadTools", true, false);
	if (thread_tools_node != nullptr) {
		Control *thread_tools = Object::cast_to<Control>(thread_tools_node);
		if (thread_tools != nullptr) {
			// Quick history/new-chat buttons stay in the header "More" menu so the
			// compact header never grows past ~460px; hide the inline duplicates.
			thread_tools->set_visible(false);
		}
	}

	// --- Task drawer rows ----------------------------------------------------
	if (shift_task_panel != nullptr) {
		const bool has_tasks = !entries.is_empty();
		shift_task_panel->set_visible(has_tasks);
	}
	if (shift_task_title != nullptr) {
		shift_task_title->set_text(vformat(TTR(String::utf8("任务 %d")), entries.size()));
	}
	if (shift_task_summary != nullptr) {
		if (entries.is_empty()) {
			shift_task_summary->set_text(TTR(String::utf8("暂无委派任务")));
		} else if (all_tasks_done) {
			shift_task_summary->set_text(TTR(String::utf8("已完成")));
		} else {
			PackedStringArray stats;
			if (done_count > 0) {
				stats.push_back(vformat(TTR(String::utf8("%d 完成")), done_count));
			}
			if (running_count > 0) {
				stats.push_back(vformat(TTR(String::utf8("%d 运行")), running_count));
			}
			if (paused_count > 0) {
				stats.push_back(vformat(TTR(String::utf8("%d 暂停")), paused_count));
			}
			if (idle_count > 0) {
				stats.push_back(vformat(TTR(String::utf8("%d 待命")), idle_count));
			}
			shift_task_summary->set_text(String(String::utf8(" · ")).join(stats));
		}
	}
	if (shift_task_current != nullptr) {
		if (!first_running_role.is_empty()) {
			if (first_running_max > 0) {
				shift_task_current->set_text(vformat(TTR(String::utf8("● 当前：%s %d/%d")), first_running_role, int(first_running_steps), int(first_running_max)));
			} else {
				shift_task_current->set_text(vformat(TTR(String::utf8("● 当前：%s %d 步")), first_running_role, int(first_running_steps)));
			}
			shift_task_current->set_visible(true);
		} else {
			shift_task_current->set_visible(false);
		}
	}
	if (shift_task_toggle_label != nullptr) {
		shift_task_toggle_label->set_text(shift_tasks_open ? TTR(String::utf8("收起 ▴")) : TTR(String::utf8("展开 ▾")));
	}
	if (shift_task_rows != nullptr) {
		_shift_clear_children(shift_task_rows);
		for (int i = 0; i < entries.size(); i++) {
			if (entries[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary e = entries[i];
			const String key = String(e.get("key", String()));
			const String status = String(e.get("status", String()));
			const String cls = _shift_status_class(status);
			const bool active_row = key == shift_view_key;
			Button *row = memnew(Button);
			row->set_name("ShiftTaskRow");
			row->set_custom_minimum_size(Size2(0, 46));
			row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			row->set_focus_mode(Control::FOCUS_ALL);
			row->set_tooltip_text(String(e.get("task_title", String())));
			// Each task is a soft rounded row inside the drawer card; active row
			// picks up the pink accent, hover lifts the plum surface.
			Ref<StyleBoxFlat> row_normal;
			if (active_row) {
				row_normal = _shift_box(Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.12f), Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.38f), 10, 0, 0, 1);
			} else {
				row_normal = _shift_box(Color(0.149f, 0.106f, 0.204f, 0.55f), kShiftBorderSoft, 10, 0, 0, 1);
			}
			Ref<StyleBoxFlat> row_hover = _shift_box(Color(0.212f, 0.145f, 0.278f, 0.95f), active_row ? Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.55f) : kShiftBorder, 10, 0, 0, 1);
			Ref<StyleBoxFlat> row_pressed = _shift_box(Color(0.180f, 0.122f, 0.238f, 0.98f), active_row ? Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.55f) : kShiftBorder, 10, 0, 0, 1);
			Ref<StyleBoxFlat> row_focus = _shift_box(Color(0, 0, 0, 0), Color(kShiftBlue.r, kShiftBlue.g, kShiftBlue.b, 0.85f), 10, 0, 0, 2);
			row->add_theme_style_override("normal", row_normal);
			row->add_theme_style_override("hover", row_hover);
			row->add_theme_style_override("pressed", row_pressed);
			row->add_theme_style_override("focus", row_focus);
			row->connect("pressed", callable_mp(this, &AgentDock::_open_shift_thread).bind(key));
			// Inset rounded status rail: green done, amber running, red paused, blue idle.
			const Color rail_color = cls == "ok" ? Color(kShiftGreen.r, kShiftGreen.g, kShiftGreen.b, 0.80f) :
					(cls == "run" ? kShiftAmber :
					(cls == "hold" ? kShiftRed : kShiftBlueDeep));
			PanelContainer *rail = memnew(PanelContainer);
			rail->set_name("ShiftTaskRail");
			rail->set_anchors_and_offsets_preset(Control::PRESET_LEFT_WIDE);
			rail->set_offset(SIDE_LEFT, 0);
			rail->set_offset(SIDE_RIGHT, 3);
			rail->set_offset(SIDE_TOP, 9);
			rail->set_offset(SIDE_BOTTOM, -9);
			rail->add_theme_style_override("panel", _shift_box(rail_color, Color(0, 0, 0, 0), 2, 0, 0, 0));
			rail->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			row->add_child(rail);
			MarginContainer *rm = memnew(MarginContainer);
			rm->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
			rm->add_theme_constant_override("margin_left", 14);
			rm->add_theme_constant_override("margin_right", 10);
			rm->add_theme_constant_override("margin_top", 4);
			rm->add_theme_constant_override("margin_bottom", 4);
			rm->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			row->add_child(rm);
			HBoxContainer *rh = memnew(HBoxContainer);
			rh->add_theme_constant_override("separation", 7);
			rh->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			rm->add_child(rh);
			const String role_label = String(e.get("role_label", TTR(String::utf8("子代理"))));
			PanelContainer *role_badge = memnew(PanelContainer);
			role_badge->set_name("ShiftTaskRole");
			role_badge->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
			role_badge->add_theme_style_override("panel", _shift_box(_shift_avatar_bg(String(e.get("role", String()))), Color(1, 1, 1, 0.08f), 7, 6, 3, 1));
			Label *role_text = _shift_make_label(role_label, 10, Color(0.102f, 0.043f, 0.125f), true);
			role_text->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
			role_badge->add_child(role_text);
			rh->add_child(role_badge);
			Label *task = _shift_make_label(String(e.get("task_title", String())), 12, kShiftSoft, false);
			task->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			task->set_clip_text(true);
			task->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			rh->add_child(task);
			rh->add_child(_shift_make_progress(cls, _shift_progress_fraction(e), 36.0f));
			Label *steps = _shift_make_label(_shift_steps_text(e), 10, kShiftMuted, false);
			steps->set_custom_minimum_size(Size2(26, 0));
			steps->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
			rh->add_child(steps);
			if (_shift_is_terminal(status)) {
				Label *done_label = _shift_make_label(String::utf8("✓ ") + _shift_status_label(status), 10, cls == "ok" ? kShiftGreenLight : kShiftMuted, false);
				done_label->set_tooltip_text(String::utf8("● ") + _shift_status_label(status));
				rh->add_child(done_label);
			} else {
				rh->add_child(_shift_make_pill(String::utf8("● ") + _shift_status_label(status), cls, nullptr, String(), 6));
			}
			Label *chev = _shift_make_label(String::utf8("›"), 14, kShiftMuted, false);
			rh->add_child(chev);
			_shift_ignore_mouse_recursive(rm);
			shift_task_rows->add_child(row);
		}
		if (shift_task_scroll != nullptr) {
			const int count = shift_task_rows->get_child_count();
			const bool show_rows = shift_tasks_open && count > 0;
			shift_task_scroll->set_visible(show_rows);
			if (show_rows) {
				const int visible_rows = MIN(count, 4);
				const int list_h = visible_rows * 46 + MAX(0, visible_rows - 1) * 6 + 8;
				shift_task_scroll->set_custom_minimum_size(Size2(0, list_h));
			}
		}
	}

	// --- Approval bar --------------------------------------------------------
	const bool approval_present = has_approval && !chat_raw_visible;
	if (approval_card != nullptr) {
		approval_card->set_visible(approval_present);
	}
	if (flow_approval_card != nullptr) {
		flow_approval_card->set_visible(false);
	}
	if (approval_present) {
		const String a_tool = String(approval.get("tool", TTR(String::utf8("工具"))));
		const String a_args = JSON::stringify(approval.get("args", approval.get("arguments", Dictionary())));
		const String a_sig = a_tool + "|" + a_args + "|" + String(approval.get("call_id", String()));
		const int timeout_ms = int(approval.get("timeout_ms", approval.get("expires_in_ms", 0)));
		const double now_sec = OS::get_singleton() != nullptr ? double(OS::get_singleton()->get_ticks_msec()) / 1000.0 : 0.0;
		if (a_sig != shift_approval_signature) {
			shift_approval_signature = a_sig;
			shift_approval_deadline = timeout_ms > 0 ? now_sec + double(timeout_ms) / 1000.0 : 0.0;
			shift_approval_expanded = false;
			shift_approval_detail_sig = String();
		}
		const String diff_text = _shift_approval_diff_text(approval);
		if (shift_approval_toggle != nullptr) {
			shift_approval_toggle->set_text(shift_approval_expanded ? TTR(String::utf8("收起改动 ▴")) : TTR(String::utf8("查看改动 ▾")));
			shift_approval_toggle->set_tooltip_text(shift_approval_expanded
					? TTR(String::utf8("收起改动预览"))
					: TTR(String::utf8("展开将要写入的改动")));
		}
		if (shift_approval_detail_scroll != nullptr) {
			shift_approval_detail_scroll->set_visible(shift_approval_expanded);
			if (shift_approval_expanded) {
				const int diff_lines = diff_text.split("\n").size();
				const int detail_h = CLAMP(diff_lines * 18 + 26, 96, 224);
				shift_approval_detail_scroll->set_custom_minimum_size(Size2(0, detail_h));
			}
		}
		if (shift_approval_detail != nullptr && shift_approval_detail_sig != a_sig) {
			shift_approval_detail->clear();
			shift_approval_detail->append_text(_shift_diff_bbcode(diff_text));
			shift_approval_detail_sig = a_sig;
		}
		if (shift_approval_tag != nullptr) {
			shift_approval_tag->set_text(String::utf8("● ") + TTR(String::utf8("待审批 01")));
		}
		if (approval_label != nullptr) {
			approval_label->set_text(a_tool);
		}
		if (shift_approval_meta != nullptr) {
			String meta = _approval_summary(approval);
			if (meta.is_empty()) {
				meta = _shift_clean_text(a_args, 72);
			}
			meta = _shift_clean_text(meta, 82);
			meta += TTR(String::utf8(" · 请求者：")) + String(approval.get("requester", TTR(String::utf8("主助手"))));
			shift_approval_meta->set_text(meta);
		}
		if (approval_approve != nullptr) {
			const String label = a_tool.contains("save") || a_tool.contains("write") || a_tool.contains("apply") ?
					TTR(String::utf8("允许写入 ⏎")) : TTR(String::utf8("允许 ⏎"));
			approval_approve->set_text(label);
		}
		if (approval_reject != nullptr) {
			approval_reject->set_text(TTR(String::utf8("拒绝")));
		}
		if (shift_approval_countdown != nullptr) {
			if (timeout_ms > 0) {
				const int remaining = MAX(0, int(ceil(shift_approval_deadline - now_sec)));
				shift_approval_countdown->set_text(remaining > 0
						? vformat(TTR(String::utf8("%d 秒后自动拒绝")), remaining)
						: TTR(String::utf8("即将自动拒绝")));
			} else {
				shift_approval_countdown->set_text(TTR(String::utf8("等待确认")));
			}
		}
	} else {
		shift_approval_signature = String();
		shift_approval_deadline = 0.0;
		shift_approval_expanded = false;
		shift_approval_detail_sig = String();
		if (shift_approval_detail_scroll != nullptr) {
			shift_approval_detail_scroll->set_visible(false);
		}
	}

	// --- Subagent popup rows -------------------------------------------------
	if (shift_sub_popup != nullptr) {
		shift_sub_popup->set_visible(shift_sub_popup_open);
	}
	if (shift_sub_popup_open && shift_sub_rows != nullptr) {
		_shift_clear_children(shift_sub_rows);
		int pop_running = 0;
		int pop_done = 0;
		int pop_paused = 0;
		int pop_idle = 0;
		for (int i = 0; i < entries.size(); i++) {
			if (entries[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary e = entries[i];
			const String status = String(e.get("status", String()));
			if (_shift_is_running(status)) {
				pop_running++;
			} else if (status == "paused" || status == "waiting_approval") {
				pop_paused++;
			} else if (_shift_is_terminal(status)) {
				pop_done++;
			} else {
				pop_idle++;
			}
		}
		if (shift_sub_count_label != nullptr) {
			shift_sub_count_label->set_text(itos(entries.size()));
		}
		if (shift_sub_summary_label != nullptr) {
			shift_sub_summary_label->set_text(vformat(TTR(String::utf8("%d 完成 · %d 运行 · %d 暂停 · %d 待命")),
					pop_done, pop_running, pop_paused, pop_idle));
		}
		if (entries.is_empty()) {
			Label *empty = _shift_make_label(TTR(String::utf8("暂无子代理")), 12, kShiftMuted, false);
			empty->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
			empty->set_custom_minimum_size(Size2(0, 58));
			shift_sub_rows->add_child(empty);
		}
		for (int i = 0; i < entries.size(); i++) {
			if (entries[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary e = entries[i];
			const String key = String(e.get("key", String()));
			const String status = String(e.get("status", String()));
			const String cls = _shift_status_class(status);
			const bool active_row = key == shift_view_key;
			const String role_label = String(e.get("role_label", TTR(String::utf8("子代理"))));
			Button *row = memnew(Button);
			row->set_name("ShiftSubagentRow");
			row->set_custom_minimum_size(Size2(0, 64));
			row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			row->set_focus_mode(Control::FOCUS_ALL);
			row->set_tooltip_text(TTR(String::utf8("打开子代理对话")));
			// Rounded cards stacked in the popup; active thread wears the pink tint.
			Ref<StyleBoxFlat> row_normal;
			if (active_row) {
				row_normal = _shift_box(Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.13f), Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.40f), 10, 0, 0, 1);
			} else {
				row_normal = _shift_box(Color(0.149f, 0.106f, 0.204f, 0.52f), kShiftBorderSoft, 10, 0, 0, 1);
			}
			Ref<StyleBoxFlat> row_hover = _shift_box(Color(0.212f, 0.145f, 0.278f, 0.95f), active_row ? Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.58f) : kShiftBorder, 10, 0, 0, 1);
			Ref<StyleBoxFlat> row_pressed = _shift_box(Color(0.180f, 0.122f, 0.238f, 0.98f), active_row ? Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.58f) : kShiftBorder, 10, 0, 0, 1);
			row->add_theme_style_override("normal", row_normal);
			row->add_theme_style_override("hover", row_hover);
			row->add_theme_style_override("pressed", row_pressed);
			row->add_theme_style_override("focus", _shift_box(Color(0, 0, 0, 0), Color(kShiftBlue.r, kShiftBlue.g, kShiftBlue.b, 0.85f), 10, 0, 0, 2));
			row->connect("pressed", callable_mp(this, &AgentDock::_open_shift_thread).bind(key));
			MarginContainer *rm = memnew(MarginContainer);
			rm->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
			rm->add_theme_constant_override("margin_left", 10);
			rm->add_theme_constant_override("margin_right", 10);
			rm->add_theme_constant_override("margin_top", 6);
			rm->add_theme_constant_override("margin_bottom", 6);
			rm->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			row->add_child(rm);
			HBoxContainer *rh = memnew(HBoxContainer);
			rh->add_theme_constant_override("separation", 10);
			rh->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			rm->add_child(rh);
			PanelContainer *avatar = _shift_make_avatar(role_label.substr(0, 1), _shift_avatar_bg(String(e.get("role", String()))), 28, 12);
			rh->add_child(avatar);
			VBoxContainer *mid = memnew(VBoxContainer);
			mid->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			mid->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
			mid->add_theme_constant_override("separation", 0);
			mid->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			rh->add_child(mid);
			HBoxContainer *line1 = memnew(HBoxContainer);
			line1->add_theme_constant_override("separation", 6);
			line1->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			mid->add_child(line1);
			Label *name = _shift_make_label(role_label, 13, kShiftBright, true);
			line1->add_child(name);
			Label *task = _shift_make_label(String(e.get("task_title", String())), 12, kShiftSoft, false);
			task->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			task->set_clip_text(true);
			task->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			line1->add_child(task);
			HBoxContainer *line2 = memnew(HBoxContainer);
			line2->add_theme_constant_override("separation", 7);
			line2->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			mid->add_child(line2);
			line2->add_child(_shift_make_progress(cls, _shift_progress_fraction(e), 72.0f));
			Label *steps = _shift_make_label(_shift_steps_text(e), 11, kShiftMuted, false);
			line2->add_child(steps);
			String recent = _shift_recent_tool_text(e);
			if (!recent.is_empty()) {
				Label *tool = _shift_make_label(recent, 11, kShiftMuted, false);
				tool->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				tool->set_clip_text(true);
				tool->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				line2->add_child(tool);
			}
			VBoxContainer *right = memnew(VBoxContainer);
			right->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
			right->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			right->add_theme_constant_override("separation", 2);
			rh->add_child(right);
			if (_shift_is_terminal(status)) {
				Label *done_label = _shift_make_label(String::utf8("✓ ") + _shift_status_label(status), 10, cls == "ok" ? kShiftGreenLight : kShiftMuted, false);
				done_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
				right->add_child(done_label);
			} else {
				right->add_child(_shift_make_pill(String::utf8("● ") + _shift_status_label(status), cls));
			}
			Label *chev = _shift_make_label(String::utf8("›"), 14, kShiftMuted, false);
			chev->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
			right->add_child(chev);
			_shift_ignore_mouse_recursive(rm);
			shift_sub_rows->add_child(row);
		}
	}
	_layout_shift_overlays();

	// --- Feed ----------------------------------------------------------------
	ScrollContainer *feed_scroll = shift_feed_scroll;
	const bool view_changed = shift_rendered_view_key != shift_view_key;
	bool at_bottom = true;
	double old_scroll = 0.0;
	if (feed_scroll != nullptr) {
		if (VScrollBar *vbar = feed_scroll->get_v_scroll_bar()) {
			old_scroll = vbar->get_value();
			at_bottom = vbar->get_value() >= vbar->get_max() - vbar->get_page() - 24.0;
		}
	}
	_shift_clear_children(shift_feed);

	Array feed_cards = cards;
	Array feed_entries = entries;
	if (in_thread) {
		// Subagent conversations render through the same transcript stream as
		// the parent chat: the delegated prompt is a normal user row, replies use
		// the same assistant row and tools use the same list rows. Only the
		// header meta/status and the feed data change when switching.
		feed_entries = Array();
		const Array sub_cards = view_entry.get("cards", Array());
		if (!sub_cards.is_empty()) {
			feed_cards = sub_cards;
		} else {
			feed_cards = Array();
			Dictionary task_card;
			task_card["kind"] = "message";
			task_card["role"] = "user";
			String task_tail = _team_task_tail(String(view_entry.get("task_full", String()))).strip_edges();
			if (task_tail.is_empty()) {
				task_tail = String(view_entry.get("task_title", String()));
			}
			if (task_tail.is_empty()) {
				task_tail = TTR(String::utf8("未提供任务说明"));
			}
			task_card["content"] = task_tail;
			const int64_t created_ms = int64_t(view_entry.get("created_ms", 0));
			if (created_ms > 0) {
				task_card["unix_time"] = double(created_ms) / 1000.0;
			}
			feed_cards.push_back(task_card);
			const String fallback_status = String(view_entry.get("status", String()));
			String body = String(view_entry.get("text", String())).strip_edges();
			const String error_text = String(view_entry.get("error", String())).strip_edges();
			if (body.is_empty()) {
				if (!error_text.is_empty()) {
					body = error_text;
				} else if (_shift_is_running(fallback_status)) {
					body = TTR(String::utf8("正在执行任务…"));
				} else if (fallback_status == "queued") {
					body = TTR(String::utf8("等待空闲子代理槽位…"));
				} else {
					body = TTR(String::utf8("任务已结束，没有返回文本结果。"));
				}
			}
			if (!body.is_empty()) {
				Dictionary reply_card;
				reply_card["kind"] = "message";
				reply_card["role"] = "assistant";
				reply_card["content"] = body;
				const int64_t ended_ms = int64_t(view_entry.get("ended_ms", 0));
				if (ended_ms > 0) {
					reply_card["unix_time"] = double(ended_ms) / 1000.0;
				}
				feed_cards.push_back(reply_card);
			}
		}
	}

	// Empty conversation state --------------------------------------------
	if (!in_thread) {
		bool has_conversation = false;
		for (int i = 0; i < cards.size(); i++) {
			if (cards[i].get_type() == Variant::DICTIONARY) {
				const String kind = String(Dictionary(cards[i]).get("kind", String()));
				if (kind == "message") {
					has_conversation = true;
					break;
				}
			}
		}
		for (int i = 0; i < entries.size() && !has_conversation; i++) {
			if (entries[i].get_type() == Variant::DICTIONARY && _shift_is_terminal(String(Dictionary(entries[i]).get("status", String())))) {
				has_conversation = true;
			}
		}
		if (!has_conversation) {
			Control *top_spacer = memnew(Control);
			top_spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			top_spacer->set_v_size_flags(Control::SIZE_EXPAND_FILL);
			shift_feed->add_child(top_spacer);
			VBoxContainer *empty = memnew(VBoxContainer);
			empty->set_name("ShiftEmptyState");
			empty->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			empty->add_theme_constant_override("separation", 10);
			PanelContainer *logo = _shift_make_avatar(TTR(String::utf8("值")), kShiftAccent, 42, 19);
			logo->set_h_size_flags(Control::SIZE_SHRINK_CENTER);
			// Sakura halo behind the hero mark: one focal point before any text.
			Ref<StyleBoxFlat> logo_box = _shift_box(kShiftAccent, Color(1.0f, 0.74f, 0.88f, 0.55f), 12, 0, 0, 1);
			logo_box->set_shadow_color(Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.36f));
			logo_box->set_shadow_size(20);
			logo_box->set_shadow_offset(Vector2(0, 4));
			logo->add_theme_style_override("panel", logo_box);
			empty->add_child(logo);
			Label *title = _shift_make_label(TTR(String::utf8("值班台")), 20, kShiftBright, true);
			title->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
			empty->add_child(title);
			Label *sub = _shift_make_label(TTR(String::utf8("告诉主助手要做什么，子代理的回报会出现在这段对话里。")), 12, kShiftSoft, false);
			sub->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
			sub->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
			sub->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			empty->add_child(sub);
			Control *gap = memnew(Control);
			gap->set_custom_minimum_size(Size2(0, 4));
			empty->add_child(gap);
			// Starters are card rows, not bare text lines: card surface + hairline
			// + pink hover border make the three first moves obviously clickable.
			VBoxContainer *starter_col = memnew(VBoxContainer);
			starter_col->set_name("ShiftStarterList");
			starter_col->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			starter_col->add_theme_constant_override("separation", 8);
			empty->add_child(starter_col);
			Label *starter_caption = _shift_make_label(TTR(String::utf8("快速开始")), 10, kShiftMuted, true, "ShiftStarterCaption");
			starter_caption->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_LEFT);
			starter_col->add_child(starter_caption);
			const String starters[3] = {
				TTR(String::utf8("检查当前场景结构并说明节点和风险")),
				TTR(String::utf8("读取最近一次运行报错并给出修复")),
				TTR(String::utf8("运行项目并验证当前改动")),
			};
			for (int s = 0; s < 3; s++) {
				Button *starter = memnew(Button);
				starter->set_name("ShiftStarterButton");
				starter->set_custom_minimum_size(Size2(0, 48));
				starter->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				starter->set_focus_mode(Control::FOCUS_ALL);
				starter->set_tooltip_text(starters[s]);
				const Color starter_bg(0.149f, 0.106f, 0.204f, 0.78f);
				const Color starter_hover(0.212f, 0.145f, 0.278f, 0.96f);
				_shift_style_button(starter, starter_bg, starter_hover, kShiftBorderSoft, kShiftText, 11, 12, 8);
				starter->add_theme_style_override("hover", _shift_box(starter_hover, kShiftAccent, 11, 12, 8, 1));
				starter->add_theme_style_override("pressed", _shift_box(starter_hover.darkened(0.16f), kShiftAccent, 11, 12, 8, 1));
				starter->connect("pressed", callable_mp(this, &AgentDock::_on_shift_starter_pressed).bind(starters[s]));
				MarginContainer *starter_pad = memnew(MarginContainer);
				starter_pad->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
				starter_pad->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				starter_pad->add_theme_constant_override("margin_left", 14);
				starter_pad->add_theme_constant_override("margin_right", 14);
				starter_pad->add_theme_constant_override("margin_top", 0);
				starter_pad->add_theme_constant_override("margin_bottom", 0);
				HBoxContainer *starter_row = memnew(HBoxContainer);
				starter_row->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				starter_row->add_theme_constant_override("separation", 10);
				starter_pad->add_child(starter_row);
				Label *starter_lead = _shift_make_label(String::utf8("›"), 16, kShiftAccent, true);
				starter_lead->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				starter_lead->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				starter_row->add_child(starter_lead);
				Label *starter_text = _shift_make_label(starters[s], 13, kShiftText, false);
				starter_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				starter_text->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				starter_text->set_clip_text(true);
				starter_text->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				starter_text->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				starter_row->add_child(starter_text);
				Label *starter_arrow = _shift_make_label(String::utf8("→"), 12, kShiftMuted, false);
				starter_arrow->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				starter_arrow->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				starter_row->add_child(starter_arrow);
				starter->add_child(starter_pad);
				starter_col->add_child(starter);
			}
			shift_feed->add_child(empty);
			Control *bottom_spacer = memnew(Control);
			bottom_spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			bottom_spacer->set_v_size_flags(Control::SIZE_EXPAND_FILL);
			shift_feed->add_child(bottom_spacer);
			callable_mp(this, &AgentDock::_layout_shift_overlays).call_deferred();
		}
	}

	// Interleave feed_cards and terminal subagent report bubbles -------------- //
		struct FeedItem {
			double sort_key = 0.0;
			int order = 0;
			String type;
			Dictionary card;
			Dictionary entry;
		};
		Vector<FeedItem> items;
		int order = 0;
		double last_assistant_t = 0.0;
		double last_user_t = 0.0;
		auto normalize_card_time = [](const Variant &p_value) -> double {
			const double t = double(p_value);
			if (t <= 1000.0) {
				return 0.0;
			}
			return t > 1e11 ? t / 1000.0 : t;
		};
		// Tool/reasoning feed_cards carry no timestamp; anchor them to the closest
		// preceding message (or the first following one) so they interleave with
		// the transcript instead of all piling up at the top.
		Vector<double> card_base_t;
		card_base_t.resize(feed_cards.size());
		double anchor_t = 0.0;
		for (int i = 0; i < feed_cards.size(); i++) {
			double t = 0.0;
			if (feed_cards[i].get_type() == Variant::DICTIONARY) {
				t = normalize_card_time(Dictionary(feed_cards[i]).get("unix_time", 0.0));
			}
			if (t > 0.0) {
				anchor_t = t;
			}
			card_base_t.write[i] = t > 0.0 ? t : anchor_t;
		}
		double next_t = 0.0;
		for (int i = feed_cards.size() - 1; i >= 0; i--) {
			double t = 0.0;
			if (feed_cards[i].get_type() == Variant::DICTIONARY) {
				t = normalize_card_time(Dictionary(feed_cards[i]).get("unix_time", 0.0));
			}
			if (t > 0.0) {
				next_t = t;
			} else if (card_base_t[i] <= 0.0 && next_t > 0.0) {
				card_base_t.write[i] = next_t - 0.002;
			}
		}
		for (int i = 0; i < feed_cards.size(); i++) {
			if (feed_cards[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary card = feed_cards[i];
			if (String(card.get("kind", String())) != "message") {
				continue;
			}
			const double t = normalize_card_time(card.get("unix_time", 0.0));
			if (t <= 0.0) {
				continue;
			}
			const String role = String(card.get("role", String()));
			if (role == "assistant") {
				last_assistant_t = MAX(last_assistant_t, t);
			} else if (role == "user") {
				last_user_t = MAX(last_user_t, t);
			}
		}
		int report_seq = 0;
		bool feed_has_plan = false;
		for (int i = 0; i < feed_cards.size(); i++) {
			if (feed_cards[i].get_type() == Variant::DICTIONARY &&
					String(Dictionary(feed_cards[i]).get("kind", String())) == "plan") {
				feed_has_plan = true;
				break;
			}
		}
		double plan_tool_sort_key = 0.0;
		for (int i = 0; i < feed_cards.size(); i++) {
			if (feed_cards[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary card = feed_cards[i];
			const String kind = String(card.get("kind", String()));
			if (kind == "approval" || kind == "team" || kind == "artifacts" || kind == "context" ||
					kind == "queued") {
				continue;
			}
			if (kind == "message") {
				const String content = String(card.get("content", String()));
				if (content.strip_edges().is_empty() && String(card.get("role", String())) != "assistant") {
					continue;
				}
			}
			FeedItem item;
			item.type = "card";
			item.card = card;
			item.order = order++;
			const double raw_t = normalize_card_time(card.get("unix_time", 0.0));
			const double base_t = i < card_base_t.size() ? card_base_t[i] : raw_t;
			item.sort_key = base_t > 0.0
					? base_t + (raw_t > 0.0 ? 0.0 : double(item.order) * 0.000001)
					: (-1.0e9 + double(item.order) * 0.001);
			const String card_tool = String(card.get("tool", card.get("title", String()))).replace("_", ".");
			if (kind == "tool" && card_tool == "task.plan") {
				plan_tool_sort_key = item.sort_key;
			} else if (kind == "plan" && plan_tool_sort_key > 0.0) {
				// The plan card is emitted last by the presenter. Put the
				// checklist where task.plan was called, right after the user's
				// request, rather than after the closing answer.
				item.sort_key = plan_tool_sort_key + 0.0000005;
			}
			items.push_back(item);
		}
		for (int i = 0; i < feed_entries.size(); i++) {
			if (feed_entries[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary e = feed_entries[i];
			const String status = String(e.get("status", String()));
			if (!_shift_is_terminal(status)) {
				continue;
			}
			FeedItem item;
			item.type = "report";
			item.entry = e;
			item.order = order++;
			const int64_t ended_ms = int64_t(e.get("ended_ms", 0));
			if (ended_ms > 0) {
				item.sort_key = double(ended_ms) / 1000.0;
			} else if (last_assistant_t > 0.0) {
				// Host subagent records carry no timestamp; slot unattributed
				// reports right before the closing assistant message.
				item.sort_key = last_assistant_t - 0.002 + double(report_seq++) * 0.00001;
			} else if (last_user_t > 0.0) {
				item.sort_key = last_user_t + 0.002 + double(report_seq++) * 0.00001;
			} else {
				item.sort_key = 1.0e12 + double(item.order) * 0.001;
			}
			items.push_back(item);
		}
		for (int i = 1; i < items.size(); i++) {
			FeedItem key = items[i];
			int j = i - 1;
			while (j >= 0 && (items[j].sort_key > key.sort_key ||
					(items[j].sort_key == key.sort_key && items[j].order > key.order))) {
				items.write[j + 1] = items[j];
				j--;
			}
			items.write[j + 1] = key;
		}

		for (int i = 0; i < items.size(); i++) {
			const FeedItem &item = items[i];
			if (item.type == "report") {
				// Subagent report bubble -------------------------------------
				const Dictionary e = item.entry;
				const String key = String(e.get("key", String()));
				const String status = String(e.get("status", String()));
				const String cls = _shift_status_class(status);
				const String role_label = String(e.get("role_label", TTR(String::utf8("子代理"))));
				const String task_title = String(e.get("task_title", String()));
				PanelContainer *bubble = memnew(PanelContainer);
				bubble->set_name("ShiftReportBubble");
				// Quiet secondary source: flat surface + trailing divider instead of a
				// bordered card, so the main assistant answer stays the visual lead.
				bubble->add_theme_style_override("panel", _shift_box_side(Color(0, 0, 0, 0), kShiftBorderSoft, 0, 10, 2, 2, 10, 1, SIDE_BOTTOM));
				bubble->set_mouse_filter(Control::MOUSE_FILTER_STOP);
				bubble->set_default_cursor_shape(Control::CURSOR_POINTING_HAND);
				bubble->set_tooltip_text(TTR(String::utf8("点击查看完整对话")));
				bubble->connect("gui_input", callable_mp(this, &AgentDock::_on_shift_thread_input).bind(key));
				VBoxContainer *v = memnew(VBoxContainer);
				v->add_theme_constant_override("separation", 5);
				v->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				bubble->add_child(v);
				HBoxContainer *head = memnew(HBoxContainer);
				head->add_theme_constant_override("separation", 7);
				head->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				v->add_child(head);
				head->add_child(_shift_make_avatar(role_label.substr(0, 1), _shift_avatar_bg(String(e.get("role", String()))), 20, 9));
				Label *head_role = _shift_make_label(role_label, 12, kShiftBright, true);
				head->add_child(head_role);
				Label *head_title = _shift_make_label(TTR(String::utf8("子代理回报")), 11, kShiftMuted, false);
				head_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				head_title->set_clip_text(true);
				head_title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				head->add_child(head_title);
				if (_shift_is_terminal(status)) {
					head->add_child(_shift_make_label(String::utf8("✓ ") + _shift_status_label(status), 10, cls == "ok" ? kShiftGreenLight : kShiftMuted, false));
				} else {
					head->add_child(_shift_make_pill(String::utf8("● ") + _shift_status_label(status), cls));
				}
				const int64_t ended_ms = int64_t(e.get("ended_ms", 0));
				if (ended_ms > 0) {
					Label *clock = _shift_make_label(_format_message_clock(double(ended_ms) / 1000.0), 10, kShiftMuted, false);
					head->add_child(clock);
				}
				String body_text = String(e.get("text", String())).strip_edges();
				const String error_text = String(e.get("error", String())).strip_edges();
				if (body_text.is_empty()) {
					body_text = !error_text.is_empty() ? error_text : TTR(String::utf8("任务已结束，没有返回文本结果。"));
				}
				const String preview_text = _shift_report_preview(body_text, 120);
				MarginContainer *body_margin = memnew(MarginContainer);
				body_margin->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				body_margin->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				body_margin->add_theme_constant_override("margin_left", 27);
				RichTextLabel *body = memnew(RichTextLabel);
				body->set_use_bbcode(true);
				body->set_fit_content(true);
				body->set_scroll_active(false);
				body->set_selection_enabled(false);
				body->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
				body->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				body->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				_shift_apply_rich(body, 12, error_text == body_text && !error_text.is_empty() ? kShiftRedLight : kShiftSoft);
				_render_markdown(body, preview_text, Array());
				body_margin->add_child(body);
				v->add_child(body_margin);
				HBoxContainer *foot = memnew(HBoxContainer);
				foot->add_theme_constant_override("separation", 8);
				foot->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				v->add_child(foot);
				PackedStringArray bits;
				String recent = _shift_recent_tool_text(e);
				if (!recent.is_empty()) {
					bits.push_back(String::utf8("✓ ") + recent);
				}
				if (int(e.get("max_steps", 0)) > 0) {
					bits.push_back(vformat(TTR(String::utf8("步骤 %s")), _shift_steps_text(e)));
				}
				const int64_t elapsed = int64_t(e.get("elapsed_ms", 0));
				if (elapsed > 0) {
					bits.push_back(_shift_elapsed_short(elapsed));
				}
				Label *meta = _shift_make_label(String(String::utf8(" · ")).join(bits), 11, kShiftMuted, false);
				meta->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				meta->set_clip_text(true);
				meta->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				foot->add_child(meta);
				Button *view_btn = memnew(Button);
				view_btn->set_name("ShiftReportViewThread");
				view_btn->set_text(TTR(String::utf8("查看对话 →")));
				view_btn->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				view_btn->add_theme_font_size_override("font_size", 11);
				_shift_style_button(view_btn, Color(kShiftBlue.r, kShiftBlue.g, kShiftBlue.b, 0.07f), Color(kShiftBlue.r, kShiftBlue.g, kShiftBlue.b, 0.16f), Color(kShiftBlue.r, kShiftBlue.g, kShiftBlue.b, 0.26f), kShiftBlue, 7, 9, 3);
				view_btn->connect("pressed", callable_mp(this, &AgentDock::_open_shift_thread).bind(key));
				foot->add_child(view_btn);
				_shift_ignore_mouse_recursive(v);
				shift_feed->add_child(bubble);
				continue;
			}

			const Dictionary card = item.card;
			const String kind = String(card.get("kind", String()));
			const String role = String(card.get("role", String()));
			if (kind == "message" && role == "user") {
				// User turn: a compact plum card inset from the transcript edge so own
			// messages read as distinct input blocks without becoming chat-bubble
			// balloons.
			MarginContainer *wrap = memnew(MarginContainer);
			wrap->set_name("ShiftUserBubbleWrap");
			wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			wrap->add_theme_constant_override("margin_top", 6);
			wrap->add_theme_constant_override("margin_bottom", 6);
			PanelContainer *bubble = memnew(PanelContainer);
			bubble->set_name("ShiftUserBubble");
			bubble->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			bubble->add_theme_style_override("panel", _shift_box(Color(0.180f, 0.118f, 0.240f, 0.86f), kShiftBorderSoft, 12, 14, 10, 1));
			VBoxContainer *bv = memnew(VBoxContainer);
			bv->add_theme_constant_override("separation", 4);
			bubble->add_child(bv);
			HBoxContainer *user_head = memnew(HBoxContainer);
			user_head->add_theme_constant_override("separation", 8);
			bv->add_child(user_head);
			const String user_role = in_thread ? TTR(String::utf8("主助手")) : TTR(String::utf8("你"));
			user_head->add_child(_shift_make_label(user_role, 11, kShiftAccentLight, true));
			const double t = double(card.get("unix_time", 0.0));
			const String clock = _format_message_clock(t > 1000.0 && t > 1e11 ? t / 1000.0 : t);
			if (!clock.is_empty()) {
				user_head->add_child(_shift_make_label(clock, 10, kShiftMuted, false));
			}
			const String content = String(card.get("content", String()));
			Label *body = _shift_make_label(content, 13, kShiftBright, false);
			body->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
			body->add_theme_constant_override("line_spacing", 4);
			body->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			bv->add_child(body);
			wrap->add_child(bubble);
			shift_feed->add_child(wrap);
			} else if (kind == "message" && role == "assistant") {
				// Assistant turn: avatar column + quiet plum-tinted card. The main
				// assistant's "值" avatar carries a soft pink halo so the primary
				// voice in the transcript stays identifiable at a glance.
				HBoxContainer *row = memnew(HBoxContainer);
				row->set_name("ShiftAssistantBubbleRow");
				row->add_theme_constant_override("separation", 10);
				row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				const String sub_role_label = in_thread ? String(view_entry.get("role_label", TTR(String::utf8("子代理")))) : String();
				PanelContainer *assistant_avatar = in_thread
						? _shift_make_avatar(sub_role_label.substr(0, 1), _shift_avatar_bg(String(view_entry.get("role", String()))), 24, 11)
						: _shift_make_avatar(TTR(String::utf8("值")), kShiftAccent, 24, 11);
				if (!in_thread) {
					Ref<StyleBoxFlat> avatar_box = _shift_box(kShiftAccent, Color(1.0f, 0.74f, 0.88f, 0.42f), 11, 0, 0, 1);
					avatar_box->set_shadow_color(Color(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.30f));
					avatar_box->set_shadow_size(10);
					avatar_box->set_shadow_offset(Vector2(0, 2));
					assistant_avatar->add_theme_style_override("panel", avatar_box);
				}
				assistant_avatar->set_v_size_flags(Control::SIZE_SHRINK_BEGIN);
				row->add_child(assistant_avatar);
				VBoxContainer *col = memnew(VBoxContainer);
				col->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				col->add_theme_constant_override("separation", 4);
				row->add_child(col);
				HBoxContainer *head = memnew(HBoxContainer);
				head->add_theme_constant_override("separation", 6);
				col->add_child(head);
				head->add_child(_shift_make_label(in_thread ? sub_role_label : TTR(String::utf8("值班台")), 12, kShiftBright, true));
				head->add_child(_shift_make_label(in_thread ? TTR(String::utf8("子代理")) : TTR(String::utf8("主助手")), 10, kShiftMuted, false));
				const double t = double(card.get("unix_time", 0.0));
				const String clock = _format_message_clock(t > 1000.0 && t > 1e11 ? t / 1000.0 : t);
				if (!clock.is_empty()) {
					head->add_child(_shift_make_label(clock, 10, kShiftMuted, false));
				}
				if (String(card.get("status", String())) == "streaming") {
					head->add_child(_shift_make_pill(TTR(String::utf8("● 生成中")), "run"));
				}
				PanelContainer *bubble = memnew(PanelContainer);
				bubble->set_name("ShiftAssistantBubble");
				bubble->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				bubble->add_theme_style_override("panel", _shift_box(Color(0.110f, 0.075f, 0.153f, 0.78f), kShiftBorderSoft, 12, 12, 10, 1));
				col->add_child(bubble);
				RichTextLabel *body = memnew(RichTextLabel);
				body->set_use_bbcode(true);
				body->set_fit_content(true);
				body->set_scroll_active(false);
				body->set_selection_enabled(true);
				body->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
				body->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				_shift_apply_rich(body, 13, kShiftText);
				_render_markdown(body, String(card.get("content", String())), Array());
				bubble->add_child(body);
				MarginContainer *row_wrap = memnew(MarginContainer);
				row_wrap->set_name("ShiftAssistantBubbleWrap");
				row_wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				row_wrap->add_theme_constant_override("margin_top", 6);
				row_wrap->add_theme_constant_override("margin_bottom", 6);
				row_wrap->add_child(row);
				shift_feed->add_child(row_wrap);
			} else if (kind == "plan") {
				const String task_id = String(card.get("task_id", String()));
				const String plan_key = "plan|" + (task_id.is_empty() ? vformat("card:%d", i) : task_id);
				if (!shift_expanded_tools.has(plan_key)) {
					shift_expanded_tools[plan_key] = true;
				}
				const bool plan_expanded = bool(shift_expanded_tools[plan_key]);
				const Callable plan_toggle = callable_mp(this, &AgentDock::_on_shift_tool_toggled).bind(plan_key);
				shift_feed->add_child(_shift_make_plan_block(card, plan_toggle, plan_expanded));
			} else if (kind == "retry") {
				const String retry_body = String(card.get("content", card.get("title", String()))).strip_edges();
				MarginContainer *retry_wrap = memnew(MarginContainer);
				retry_wrap->set_name("ShiftRetryRowWrap");
				retry_wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				retry_wrap->add_theme_constant_override("margin_left", 34);
				retry_wrap->add_theme_constant_override("margin_top", 4);
				retry_wrap->add_theme_constant_override("margin_bottom", 4);
				PanelContainer *retry_row = memnew(PanelContainer);
				retry_row->set_name("ShiftRetryRow");
				retry_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				retry_row->add_theme_style_override("panel", _shift_box(Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.06f), Color(kShiftAmber.r, kShiftAmber.g, kShiftAmber.b, 0.25f), 10, 10, 6, 1));
				HBoxContainer *rh = memnew(HBoxContainer);
				rh->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				rh->add_theme_constant_override("separation", 7);
				retry_row->add_child(rh);
				rh->add_child(_shift_make_label(String::utf8("↻"), 11, kShiftAmber, true));
				Label *rl = _shift_make_label(vformat(TTR(String::utf8("重试 · %s")), _shift_clean_text(retry_body, 100)), 11, kShiftAmberLight, false);
				rl->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				rl->set_clip_text(true);
				rl->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				rl->set_tooltip_text(retry_body);
				rh->add_child(rl);
				retry_wrap->add_child(retry_row);
				shift_feed->add_child(retry_wrap);
			} else if (kind == "note") {
				const String note_text = String(card.get("content", String())).strip_edges();
				if (!note_text.is_empty() && !_shift_is_internal_plan_note(note_text)) {
					MarginContainer *note_wrap = memnew(MarginContainer);
					note_wrap->set_name("ShiftNoteRowWrap");
					note_wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
					note_wrap->add_theme_constant_override("margin_left", 34);
					note_wrap->add_theme_constant_override("margin_top", 4);
					note_wrap->add_theme_constant_override("margin_bottom", 4);
					PanelContainer *note_row = memnew(PanelContainer);
					note_row->set_name("ShiftNoteRow");
					note_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
					note_row->add_theme_style_override("panel", _shift_box(Color(0.110f, 0.075f, 0.153f, 0.60f), kShiftBorderSoft, 10, 12, 8, 1));
					Label *nl = _shift_make_label(note_text, 11, kShiftSoft, false);
					nl->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
					nl->add_theme_constant_override("line_spacing", 3);
					nl->set_h_size_flags(Control::SIZE_EXPAND_FILL);
					note_row->add_child(nl);
					note_wrap->add_child(note_row);
					shift_feed->add_child(note_wrap);
				}
			} else if (kind == "error" || String(card.get("status", String())) == "failed") {
				MarginContainer *err_wrap = memnew(MarginContainer);
				err_wrap->set_name("ShiftErrorCardWrap");
				err_wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				err_wrap->add_theme_constant_override("margin_left", 34);
				err_wrap->add_theme_constant_override("margin_top", 6);
				err_wrap->add_theme_constant_override("margin_bottom", 6);
				PanelContainer *err = memnew(PanelContainer);
				err->set_name("ShiftErrorCard");
				err->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				err->add_theme_style_override("panel", _shift_box(Color(kShiftRed.r, kShiftRed.g, kShiftRed.b, 0.09f), Color(kShiftRed.r, kShiftRed.g, kShiftRed.b, 0.38f), 12, 12, 10, 1));
				HBoxContainer *eh = memnew(HBoxContainer);
				eh->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				eh->add_theme_constant_override("separation", 8);
				err->add_child(eh);
				Label *eg = _shift_make_label(String::utf8("✕"), 11, kShiftRed, true);
				eg->set_v_size_flags(Control::SIZE_SHRINK_BEGIN);
				eh->add_child(eg);
				Label *et = _shift_make_label(String(card.get("content", card.get("title", TTR(String::utf8("执行失败"))))), 12, kShiftRedLight, false);
				et->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
				et->add_theme_constant_override("line_spacing", 4);
				et->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				eh->add_child(et);
				err_wrap->add_child(err);
				shift_feed->add_child(err_wrap);
			} else if (kind == "tool") {
				// The task.plan tool row is redundant once the checklist itself
				// is rendered at the same spot.
				if (feed_has_plan && _shift_card_tool_name(card).replace("_", ".") == "task.plan") {
					continue;
				}
				const String tcall = String(card.get("call_id", String()));
				const String tkey = "card|" + (tcall.is_empty() ? vformat("%d|%s", i, _shift_card_tool_name(card)) : tcall);
				const bool texpanded = shift_expanded_tools.has(tkey) && bool(shift_expanded_tools[tkey]);
				const Callable ttoggle = callable_mp(this, &AgentDock::_on_shift_tool_toggled).bind(tkey);
				shift_feed->add_child(_shift_make_tool_row(card, tkey, ttoggle, texpanded));
			} else if (kind == "reasoning") {
				// Keep reasoning folded to a quiet, indented hint line tucked under the
				// assistant answer instead of a stray full-width paragraph.
				const String content = String(card.get("content", String())).strip_edges();
				if (!content.is_empty()) {
					MarginContainer *think_wrap = memnew(MarginContainer);
					think_wrap->set_name("ShiftReasoningRow");
					think_wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
					think_wrap->add_theme_constant_override("margin_left", 34);
					think_wrap->add_theme_constant_override("margin_right", 4);
					think_wrap->add_theme_constant_override("margin_top", 2);
					think_wrap->add_theme_constant_override("margin_bottom", 2);
					HBoxContainer *th = memnew(HBoxContainer);
					th->set_h_size_flags(Control::SIZE_EXPAND_FILL);
					th->add_theme_constant_override("separation", 6);
					think_wrap->add_child(th);
					Label *think_glyph = _shift_make_label(String::utf8("◇"), 10, kShiftMuted, false);
					th->add_child(think_glyph);
					Label *think = _shift_make_label(vformat(TTR(String::utf8("思考 · %s")), _shift_clean_text(content, 74)), 10, kShiftMuted, false);
					think->set_h_size_flags(Control::SIZE_EXPAND_FILL);
					think->set_clip_text(true);
					think->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
					think->set_tooltip_text(content);
					th->add_child(think);
					shift_feed->add_child(think_wrap);
				}
			}
		}

		if (!in_thread) {
			// Context compaction notice: a quiet process row, never an error card.
			const Dictionary context_state = state.get("context", Dictionary());
			const int dropped_messages = int(context_state.get("dropped_messages", 0));
			if (dropped_messages > 0) {
				MarginContainer *ctx_wrap = memnew(MarginContainer);
				ctx_wrap->set_name("ShiftContextRowWrap");
				ctx_wrap->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				ctx_wrap->add_theme_constant_override("margin_left", 34);
				ctx_wrap->add_theme_constant_override("margin_right", 4);
				ctx_wrap->add_theme_constant_override("margin_top", 4);
				ctx_wrap->add_theme_constant_override("margin_bottom", 4);
				PanelContainer *ctx_row = memnew(PanelContainer);
				ctx_row->set_name("ShiftContextRow");
				ctx_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				ctx_row->add_theme_style_override("panel", _shift_box_side(Color(0, 0, 0, 0), kShiftBorderSoft, 0, 0, 3, 3, 3, 1, SIDE_BOTTOM));
				HBoxContainer *ch = memnew(HBoxContainer);
				ch->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				ch->add_theme_constant_override("separation", 7);
				ctx_row->add_child(ch);
				ch->add_child(_shift_make_label(String::utf8("▤"), 10, kShiftMuted, false));
				Label *cl = _shift_make_label(vformat(TTR(String::utf8("上下文已压缩 · 折叠 %d 条早期消息")), dropped_messages), 11, kShiftMuted, false);
				cl->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				cl->set_clip_text(true);
				cl->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				ch->add_child(cl);
				ctx_wrap->add_child(ctx_row);
				shift_feed->add_child(ctx_wrap);
			}

			// Artifacts from this run: files written in the session, as flat rows
			// under the answer. Reverted writes are hidden; staged writes say so.
			const Array resources = state.get("resources", Array());
			Array written_files;
			int staged_total = 0;
			for (int r = 0; r < resources.size(); r++) {
				if (resources[r].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary res = resources[r];
				if (String(res.get("action", String())) != "write" || bool(res.get("reverted", false))) {
					continue;
				}
				const String path = String(res.get("path", String()));
				if (path.is_empty()) {
					continue;
				}
				bool duplicate = false;
				for (int k = 0; k < written_files.size(); k++) {
					if (String(Dictionary(written_files[k]).get("path", String())) == path) {
						duplicate = true;
						break;
					}
				}
				if (duplicate) {
					continue;
				}
				written_files.push_back(res);
				if (bool(res.get("staged", false))) {
					staged_total++;
				}
			}
			if (!written_files.is_empty()) {
				MarginContainer *section = memnew(MarginContainer);
				section->set_name("ShiftArtifactsSection");
				section->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				section->add_theme_constant_override("margin_left", 34);
				section->add_theme_constant_override("margin_right", 0);
				section->add_theme_constant_override("margin_top", 8);
				section->add_theme_constant_override("margin_bottom", 4);
				PanelContainer *files_card = memnew(PanelContainer);
				files_card->set_name("ShiftArtifactsCard");
				files_card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				files_card->add_theme_style_override("panel", _shift_box(Color(0.110f, 0.075f, 0.153f, 0.78f), kShiftBorderSoft, 11, 12, 9, 1));
				section->add_child(files_card);
				VBoxContainer *list = memnew(VBoxContainer);
				list->set_name("ShiftArtifactsList");
				list->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				list->add_theme_constant_override("separation", 0);
				files_card->add_child(list);
				HBoxContainer *head = memnew(HBoxContainer);
				head->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				head->add_theme_constant_override("separation", 7);
				list->add_child(head);
				head->add_child(_shift_make_label(String::utf8("◆"), 10, kShiftBlue, true));
				head->add_child(_shift_make_label(TTR(String::utf8("改动文件")), 11, kShiftBlue, true));
				String summary = vformat(TTR(String::utf8("%d 个文件")), written_files.size());
				if (staged_total > 0) {
					summary += vformat(TTR(String::utf8(" · %d 待审")), staged_total);
				}
				Label *summary_label = _shift_make_label(summary, 11, staged_total > 0 ? kShiftAmberLight : kShiftMuted, false);
				summary_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				head->add_child(summary_label);
				const int shown_limit = MIN(written_files.size(), 6);
				for (int f = 0; f < shown_limit; f++) {
					const Dictionary res = written_files[f];
					const String path = String(res.get("path", String()));
					const Callable open_cb = callable_mp(this, &AgentDock::_open_artifact).bind(path);
					const Callable reveal_cb = callable_mp(this, &AgentDock::_reveal_artifact).bind(path);
					list->add_child(_shift_make_artifact_row(res, open_cb, reveal_cb));
				}
				if (written_files.size() > shown_limit) {
					Label *more = _shift_make_label(vformat(TTR(String::utf8("还有 %d 个文件")), written_files.size() - shown_limit), 10, kShiftMuted, false);
					list->add_child(more);
				}
				shift_feed->add_child(section);
			}

			// Next-step steering queue: user input accepted while the turn is still
			// running. Rendered at the bottom so it reads as pending composer input.
			const Array queued_items = state.get("steer_pending_items", Array());
			for (int q = 0; q < queued_items.size(); q++) {
				if (queued_items[q].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Callable cancel_cb = callable_mp(this, &AgentDock::_on_shift_queued_cancel).bind(q);
				shift_feed->add_child(_shift_make_queued_row(Dictionary(queued_items[q]), cancel_cb));
			}
		}

	shift_rendered_view_key = shift_view_key;

	// Scroll management: stick to bottom for new messages; opening a subagent
	// thread starts at the top (dispatch card first). The actual scroll is
	// applied over the next few process frames in _tick_shift_ui once layout of
	// the freshly rebuilt feed (including fit-content rich text) has settled.
	if (feed_scroll != nullptr) {
		if (view_changed) {
			shift_feed_pending_scroll = -1.0;
		} else if (at_bottom) {
			shift_feed_pending_scroll = -1.0;
		} else {
			shift_feed_pending_scroll = MAX(0.0, old_scroll);
		}
		shift_feed_scroll_frames = 0;
		if (shift_feed_pending_scroll == 0.0) {
			feed_scroll->set_v_scroll(0);
		}
	}
}

void AgentDock::_shift_style_model_popup_rows() {
	if (chat_model_group_list == nullptr && chat_model_effort_list == nullptr) {
		return;
	}
	const Color row_hover(0.230f, 0.160f, 0.290f, 0.92f);
	const Color row_selected_bg(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.13f);
	const Color row_selected_border(kShiftAccent.r, kShiftAccent.g, kShiftAccent.b, 0.36f);
	const Ref<Font> bold = _shift_bold_font();

	// Shared row skin for both the model list and the reasoning-effort list:
	// rounded rows with a pink-tinted selected state and an accent check mark.
	auto style_options = [&](VBoxContainer *p_list) {
		if (p_list == nullptr) {
			return;
		}
		for (int i = 0; i < p_list->get_child_count(); i++) {
			Node *child = p_list->get_child(i);
			if (Button *row = Object::cast_to<Button>(child)) {
				const String row_name = row->get_name();
				if (!row_name.begins_with("ChatModelMenuItem") && !row_name.begins_with("ChatEffortMenuItem")) {
					continue;
				}
				MarginContainer *pad = row->get_child_count() > 0 ? Object::cast_to<MarginContainer>(row->get_child(0)) : nullptr;
				HBoxContainer *line = pad != nullptr && pad->get_child_count() > 0 ? Object::cast_to<HBoxContainer>(pad->get_child(0)) : nullptr;
				if (line == nullptr) {
					continue;
				}
				Label *title = line->get_child_count() > 0 ? Object::cast_to<Label>(line->get_child(0)) : nullptr;
				Label *check = line->get_child_count() > 1 ? Object::cast_to<Label>(line->get_child(1)) : nullptr;
				const bool selected = check != nullptr && !check->get_text().is_empty();
				row->set_custom_minimum_size(Size2(0, 36));
				_shift_style_button(row, selected ? row_selected_bg : Color(0, 0, 0, 0), row_hover, selected ? row_selected_border : Color(0, 0, 0, 0),
						selected ? kShiftAccentLight : kShiftSoft, 9, 0, 0);
				if (title != nullptr) {
					title->add_theme_font_size_override("font_size", 13);
					title->add_theme_color_override("font_color", selected ? kShiftAccentLight : kShiftSoft);
					if (selected && bold.is_valid()) {
						title->add_theme_font_override("font", bold);
					}
				}
				if (check != nullptr) {
					check->add_theme_font_size_override("font_size", 13);
					check->add_theme_color_override("font_color", kShiftAccentLight);
				}
			} else if (Label *label = Object::cast_to<Label>(child)) {
				const String label_name = label->get_name();
				if (label_name.begins_with("ChatModelGroupTitle")) {
					label->add_theme_font_size_override("font_size", 10);
					label->add_theme_color_override("font_color", kShiftMuted);
				} else if (label_name.begins_with("ChatModelGroupBlocked")) {
					label->add_theme_font_size_override("font_size", 10);
					label->add_theme_color_override("font_color", kShiftAmberLight);
				} else {
					label->add_theme_color_override("font_color", kShiftMuted);
				}
			}
		}
	};
	style_options(chat_model_group_list);
	style_options(chat_model_effort_list);
}

} // namespace agent

#endif // TOOLS_ENABLED
