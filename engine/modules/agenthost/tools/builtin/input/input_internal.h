/**************************************************************************/
/*  input_internal.h                                                      */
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
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE     */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

// input_internal.h
// L3 输入注入工具的共享 helper：修饰键、事件计划、目标视口解析、坐标换算、成对收尾、
// 选中集与变换差分、gizmo 几何。四个工具的实现分别在 viewport_pointer_tools.cpp 与
// viewport_gizmo_tools.cpp；工具声明在 editor_ui_internal.h，工具表在 editor_ui_tools.cpp。
//
// 为什么拆出这个子目录：这四个工具原先与全部 helper 挤在同一个 2088 行的 TU 里，
// 超过 1500 行上限；而 tools/builtin 的直接子项已到布局规则 3 的宽度上限，不能再在那里
// 平铺新文件，所以按"分组"收进 input/ 子目录（宽度换目录，不换文件数）。
//
// helper 与工具的三条固定套路一并留在这里：按下必须 RAII 成对收尾、坐标必须落在目标视口
// 矩形内（越界报错，绝不静默夹取）、真执行后必须回读真实状态再判 applied。

#pragma once

#include "tools/builtin/editor_ui_internal.h"

#ifdef TOOLS_ENABLED
// 复算 gizmo 屏幕尺寸要 editor scale（EDSCALE）与 3D gizmo 常量；
// 判 undo 版本要 EditorUndoRedoManager；世界->屏幕要 Camera3D::safe_unproject_position。
#include "core/input/input_event.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/scene/3d/node_3d_editor_constants.h"
#include "editor/themes/editor_scale.h"
#include "scene/3d/camera_3d.h"
#include "scene/3d/node_3d.h"
// 事件注入走 Viewport::push_input（见 _inp_emit 的说明），不能只 emit gui_input 信号。
#include "scene/main/viewport.h"

namespace agenthost {
namespace editor_ui_detail {

// ---------------------------------------------------------------------------
// 修饰键
// ---------------------------------------------------------------------------

struct _InpMods {
	bool shift = false;
	bool ctrl = false;
	bool alt = false;
};

// spec 里 modifiers 只允许 "shift"/"ctrl"/"alt" 三个串（drag 只有 shift）。
// 不认识的串必须报错而不是忽略：静默丢掉 alt 会让"绕轴心旋转"变成"绕原点旋转"。
static bool _inp_read_mods(const Variant &p_value, _InpMods &r_mods, String &r_bad) {
	if (p_value.get_type() == Variant::NIL) {
		return true;
	}
	if (p_value.get_type() != Variant::ARRAY) {
		r_bad = String::utf8("<不是数组>");
		return false;
	}
	const Array mods = p_value;
	for (int i = 0; i < mods.size(); i++) {
		String name;
		if (!_read_string(mods[i], name)) {
			r_bad = String::utf8("<元素不是字符串>");
			return false;
		}
		if (name == "shift") {
			r_mods.shift = true;
		} else if (name == "ctrl") {
			r_mods.ctrl = true;
		} else if (name == "alt") {
			r_mods.alt = true;
		} else {
			r_bad = name;
			return false;
		}
	}
	return true;
}

// ---------------------------------------------------------------------------
// 事件计划（dry_run 返回的就是它，真执行逐条翻译成 InputEvent）
// ---------------------------------------------------------------------------

static String _inp_button_name(MouseButton p_button) {
	switch (p_button) {
		case MouseButton::RIGHT:
			return String("right");
		case MouseButton::MIDDLE:
			return String("middle");
		default:
			return String("left");
	}
}

static bool _inp_parse_button(const String &p_name, MouseButton &r_button) {
	if (p_name == "left") {
		r_button = MouseButton::LEFT;
		return true;
	}
	if (p_name == "right") {
		r_button = MouseButton::RIGHT;
		return true;
	}
	if (p_name == "middle") {
		r_button = MouseButton::MIDDLE;
		return true;
	}
	return false;
}

// 坐标回显必须带空间标签（docs/14-ux-operations.md §2.3）：裸给两个数字时，
// 模型下一轮无法判断这两个数该按屏幕坐标还是视口坐标理解，会系统性地点偏。
static Dictionary _inp_space_point(const Vector2 &p_point, bool p_viewport_space) {
	Dictionary out;
	out["space"] = p_viewport_space ? String("viewport") : String("screen");
	out["xy"] = _v2_to_array(p_point);
	return out;
}

static void _inp_store_mods(Dictionary &r_plan, const _InpMods &p_mods) {
	r_plan["shift"] = p_mods.shift;
	r_plan["ctrl"] = p_mods.ctrl;
	r_plan["alt"] = p_mods.alt;
}

static Dictionary _inp_plan_button(const String &p_button, bool p_pressed, const Vector2 &p_local, const Vector2 &p_global, bool p_double_click, const _InpMods &p_mods) {
	Dictionary plan;
	plan["type"] = String("mouse_button");
	plan["button"] = p_button;
	plan["pressed"] = p_pressed;
	plan["position"] = _v2_to_array(p_local);
	plan["global_position"] = _v2_to_array(p_global);
	plan["double_click"] = p_double_click;
	_inp_store_mods(plan, p_mods);
	return plan;
}

static Dictionary _inp_plan_motion(const Vector2 &p_local, const Vector2 &p_global, const Vector2 &p_relative, bool p_left_down, const _InpMods &p_mods) {
	Dictionary plan;
	plan["type"] = String("mouse_motion");
	plan["position"] = _v2_to_array(p_local);
	plan["global_position"] = _v2_to_array(p_global);
	plan["relative"] = _v2_to_array(p_relative);
	plan["left_down"] = p_left_down;
	_inp_store_mods(plan, p_mods);
	return plan;
}

static void _inp_apply_mods(const Ref<InputEventWithModifiers> &p_event, const Dictionary &p_plan) {
	p_event->set_shift_pressed(bool(p_plan.get("shift", false)));
	p_event->set_ctrl_pressed(bool(p_plan.get("ctrl", false)));
	p_event->set_alt_pressed(bool(p_plan.get("alt", false)));
}

// 计划里的坐标是 Array（`_v2_to_array` 存的，为了 dry_run 能直接回 JSON）。
// 读回来**必须**用 `_read_v2`：`Vector2(plan["position"])` 是 Variant(Array) →
// Vector2 的非法转换，不报错、静默给 (0, 0)。2026-11-17 真窗口实测就是被这一条
// 卡住的：事件确实发出去了，但坐标全是原点，`gui_find_control` 找到的是左上角
// 那个控件，3D 视口一次都没收到——表现和"事件没发出去"一模一样。
static Vector2 _inp_plan_v2(const Dictionary &p_plan, const char *p_key) {
	Vector2 out;
	if (!_read_v2(p_plan.get(p_key, Variant()), out)) {
		return Vector2();
	}
	return out;
}

// 计划 -> 真实事件。注意 InputEventMouseMotion 的 button_mask：3D 视口的拖拽分支
// （node_3d_editor_viewport.cpp:2721）只在 `get_button_mask().has_flag(LEFT)` 时才走
// update_transform，少了这个位，中间事件会被当成"移动鼠标"直接丢弃。
static Ref<InputEvent> _inp_build_event(const Dictionary &p_plan) {
	const String type = p_plan.get("type", String());
	Vector2 local;
	Vector2 global_pos;
	// 坐标解析不出来就**返回空事件**：宁可少发一条、让上层报"计划与实发不一致"，
	// 也不能拿默认值 (0,0) 去发——那会静默点到窗口左上角，看上去一切正常。
	if (!_read_v2(p_plan.get("position", Variant()), local) || !_read_v2(p_plan.get("global_position", Variant()), global_pos)) {
		return Ref<InputEvent>();
	}

	if (type == "mouse_button") {
		MouseButton button = MouseButton::LEFT;
		if (!_inp_parse_button(p_plan.get("button", String("left")), button)) {
			return Ref<InputEvent>();
		}
		Ref<InputEventMouseButton> event;
		event.instantiate();
		event->set_position(local);
		event->set_global_position(global_pos);
		event->set_button_index(button);
		event->set_pressed(bool(p_plan.get("pressed", false)));
		event->set_double_click(bool(p_plan.get("double_click", false)));
		event->set_factor(1.0);
		const bool pressed = bool(p_plan.get("pressed", false));
		event->set_button_mask(pressed ? BitField<MouseButtonMask>(MouseButtonMask(1 << (int(button) - 1))) : BitField<MouseButtonMask>());
		_inp_apply_mods(event, p_plan);
		return event;
	}

	if (type == "mouse_motion") {
		Ref<InputEventMouseMotion> event;
		event.instantiate();
		event->set_position(local);
		event->set_global_position(global_pos);
		event->set_relative(_inp_plan_v2(p_plan, "relative"));
		event->set_button_mask(bool(p_plan.get("left_down", false)) ? BitField<MouseButtonMask>(MouseButtonMask::LEFT) : BitField<MouseButtonMask>());
		_inp_apply_mods(event, p_plan);
		return event;
	}

	return Ref<InputEvent>();
}

// 事件必须走 Viewport::push_input，不能直接 emit gui_input 信号。
//
// 这条是 2026-11-17 真窗口实测改出来的（此前只在 headless 验过，掩盖了问题）。
// 当时的写法是 `p_target->emit_signal(SNAME("gui_input"), event)`，理由是上游
// node_3d_editor_viewport.cpp:2033-2035 对 freelook 的 target_surface 也这么干。
// 但那是那一条路径的特例，不是通用做法：`Control::_call_gui_input`
// （scene/gui/control.cpp:2623-2637）是**先发 gui_input 信号、再调 C++ 虚函数
// gui_input()**，而 Node3DEditorViewport 的鼠标处理全在那个虚函数里（信号只通知
// 连过来的脚本/插件）。于是我们发出去的信号一个 handler 都没有，视口完全不动——
// 表现就是每次注入都回 applied=false、handled=false，而 headless 下"没有焦点所以
// 没反应"恰好长得一模一样，问题就这样藏了三个工具一整轮。
//
// push_input 自己会按坐标用 gui_find_control 找到鼠标下的控件，再调
// _call_gui_input（信号与虚函数都会跑到），并且替我们维护按下/释放的 mouse_focus
// 配对。代价是：实际接收者可能不是我们解析出的 surface.control（被上层浮层挡住时
// 就会是这样）——这正是真实点击的语义，所以结果里 delivered_to 只说明"我们瞄准了
// 哪里"，不宣称"谁收到了"。
// 计划与实发必须逐条对上。少发一条都说明有条目没能构造出来（例如坐标解析失败），
// 这种时候绝不能回成功：2026-11-17 之前就是因为回包照旧 ok=true，坐标全被静默转成
// (0,0) 也看不出来（见 docs/16-gotchas.md §7.37）。
static bool _inp_check_injected(int p_injected, int p_planned, ToolOutcome &r_error) {
	if (p_injected == p_planned) {
		return true;
	}
	Dictionary data;
	data["injected"] = p_injected;
	data["planned"] = p_planned;
	data["fix"] = String::utf8("有条事件没能构造出来（通常是坐标解析失败）。先用 dry_run=true 看回包里的 events 计划，逐条确认 position 与 global_position 都是真实坐标而不是 [0, 0]。");
	r_error = ToolOutcome::failure(rpc::ErrorCode::InternalError, String::utf8("事件计划与实发不一致"), data);
	return false;
}

static bool _inp_emit(Control *p_target, const Dictionary &p_plan) {
	if (p_target == nullptr || !p_target->is_inside_tree()) {
		return false;
	}
	Ref<InputEventMouse> event = _inp_build_event(p_plan);
	if (event.is_null()) {
		return false;
	}
	Viewport *viewport = p_target->get_viewport();
	if (viewport == nullptr) {
		return false;
	}
	// in_local_coords=true：事件坐标按视口局部坐标解释，也就是 Control::get_global_rect()
	// 所在的坐标系。计划里的 global_position 正是这个坐标系下的点（local + rect.position）。
	const Vector2 target_global = _inp_plan_v2(p_plan, "global_position");
	event->set_position(target_global);
	event->set_global_position(target_global);
	viewport->push_input(event, true);
	return true;
}

// ---------------------------------------------------------------------------
// 注入目标（2D / 3D 视口的"接线 Control"）
// ---------------------------------------------------------------------------

struct _InpSurface {
	Control *control = nullptr;
	bool is_3d = false;
	int viewport_index = -1;
	Rect2 global_rect;
};

static bool _inp_resolve_surface(ToolContext &p_ctx, bool p_force_3d, const Dictionary &p_props, _InpSurface &r_surface, ToolOutcome &r_error) {
	(void)p_ctx;

	// viewport_index：0..3 只对 3D 有意义。给了越界值必须报错，
	// 因为"静默改用 0 号视口"会让 agent 以为自己在用户正在看的那个视口里操作。
	int requested = -1;
	if (p_props.has("viewport_index")) {
		double raw = 0.0;
		if (!_read_number(p_props["viewport_index"], raw)) {
			r_error = ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("viewport_index 必须是整数"), _err_runtime(String("viewport_index"), String::utf8("viewport_index 是 3D 视口下标，整数 0..3；2D 视口不用它")));
			return false;
		}
		requested = int(raw);
		if (requested < 0 || requested >= _viewport3d_count()) {
			Dictionary data;
			data["param"] = String("viewport_index");
			data["got"] = requested;
			Array available;
			for (int i = 0; i < _viewport3d_count(); i++) {
				available.push_back(i);
			}
			data["available"] = available;
			data["fix"] = vformat(String::utf8("viewport_index 只能取 0..%d（3D 视口有 %d 个分屏）；不知道用哪个就整条参数省略，默认取最后使用过的那个视口。"), _viewport3d_count() - 1, _viewport3d_count());
			r_error = ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("viewport_index 越界"), data);
			return false;
		}
	}

	const String screen = _current_screen_key();
	const bool want_3d = p_force_3d || screen == "3d";

	if (want_3d) {
		Node3DEditor *editor = _editor_3d();
		if (editor == nullptr) {
			Dictionary data;
			data["param"] = String("screen");
			data["fix"] = String::utf8("先在编辑器里打开一个场景，并确保主屏幕是 3D（编辑器顶部点 3D），然后重试。");
			r_error = ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, String::utf8("3D 编辑器不可用，无法定位 3D 视口"), data);
			return false;
		}

		int index = requested;
		if (index < 0) {
			// 默认对准用户最后操作过的那个分屏，而不是固定的 0 号：
			// 四分屏下 0 号经常不是用户正在看的那个，点错视口比报错更浪费一轮。
			Node3DEditorViewport *last = editor->get_last_used_viewport();
			index = 0;
			for (int i = 0; i < _viewport3d_count(); i++) {
				if (editor->get_editor_viewport(i) == last) {
					index = i;
					break;
				}
			}
		}

		Node3DEditorViewport *viewport = _viewport3d(index);
		if (viewport == nullptr || viewport->get_surface() == nullptr) {
			Dictionary data;
			data["param"] = String("viewport_index");
			data["got"] = index;
			data["fix"] = String::utf8("该分屏还没有初始化（四分屏模式下未激活的分屏可能是空的）；改用 viewport_index=0，或先在编辑器里点一下那块视口。");
			r_error = ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, String::utf8("指定的 3D 视口不可用"), data);
			return false;
		}

		Control *surface = viewport->get_surface();
		const Rect2 rect = surface->get_global_rect();
		if (rect.size.x <= 0 || rect.size.y <= 0) {
			Dictionary data;
			data["param"] = String("viewport_rect");
			data["viewport_rect"] = Dictionary();
			Dictionary vr;
			vr["x"] = rect.position.x;
			vr["y"] = rect.position.y;
			vr["w"] = rect.size.x;
			vr["h"] = rect.size.y;
			data["viewport_rect"] = vr;
			data["fix"] = String::utf8("视口尺寸为 0（窗口被最小化或视口还没布局完）；先把编辑器窗口还原/等编辑器布局完成再重试。");
			r_error = ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, String::utf8("3D 视口尺寸为 0"), data);
			return false;
		}

		r_surface.control = surface;
		r_surface.is_3d = true;
		r_surface.viewport_index = index;
		r_surface.global_rect = rect;
		return true;
	}

	if (screen == "2d") {
		CanvasItemEditor *editor2d = CanvasItemEditor::get_singleton();
		if (editor2d == nullptr || editor2d->get_viewport_control() == nullptr) {
			Dictionary data;
			data["param"] = String("screen");
			data["fix"] = String::utf8("2D 编辑器还没打开；先双击一个场景文件把 2D 编辑器打开（或切到 2D 主屏幕）再重试。");
			r_error = ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, String::utf8("2D 编辑器不可用，无法定位 2D 视口"), data);
			return false;
		}
		Control *control = editor2d->get_viewport_control();
		const Rect2 rect = control->get_global_rect();
		if (rect.size.x <= 0 || rect.size.y <= 0) {
			Dictionary data;
			data["param"] = String("viewport_rect");
			data["fix"] = String::utf8("2D 视口尺寸为 0（窗口被最小化或视口还没布局完）；先把编辑器窗口还原再重试。");
			r_error = ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, String::utf8("2D 视口尺寸为 0"), data);
			return false;
		}
		r_surface.control = control;
		r_surface.is_3d = false;
		r_surface.viewport_index = -1;
		r_surface.global_rect = rect;
		return true;
	}

	Dictionary data;
	data["param"] = String("screen");
	data["current_screen"] = screen;
	Array available;
	available.push_back(String("3d"));
	available.push_back(String("2d"));
	data["available"] = available;
	data["fix"] = String::utf8("视口注入只能指向 2D 或 3D 视口。当前主屏幕不是它们；先切到 3D 或 2D 主屏幕（编辑器顶部的 3D/2D 按钮）再重试。");
	r_error = ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, String::utf8("当前主屏幕没有可注入的视口"), data);
	return false;
}

// 越界必须报错而不是夹取：夹取会把"点错位置"悄悄变成"点了别的地方"，
// 模型拿到 success 后再也不会知道自己的坐标算错了。
static bool _inp_to_local(const _InpSurface &p_surface, const Vector2 &p_point, bool p_viewport_space, const char *p_param, Vector2 &r_local, ToolOutcome &r_error) {
	const Rect2 rect = p_viewport_space ? Rect2(Vector2(), p_surface.control->get_size()) : p_surface.global_rect;
	if (!rect.has_point(p_point)) {
		Dictionary vr;
		vr["x"] = rect.position.x;
		vr["y"] = rect.position.y;
		vr["w"] = rect.size.x;
		vr["h"] = rect.size.y;
		Dictionary got;
		got["x"] = p_point.x;
		got["y"] = p_point.y;

		Dictionary data;
		data["param"] = String(p_param);
		data["coordinate_space"] = p_viewport_space ? String("viewport") : String("screen");
		data["viewport_rect"] = vr;
		data["got"] = got;
		if (p_viewport_space) {
			data["fix"] = vformat(String::utf8("坐标 %s=%s 不在视口内（视口坐标原点在视口左上角，范围 data.viewport_rect）。改用一个落在 data.viewport_rect 里的点，或把 coordinate_space 设成 \"screen\" 并传主窗口坐标。"), String(p_param), String(Variant(p_point)));
		} else {
			data["fix"] = vformat(String::utf8("坐标 %s=%s 不在视口内（屏幕坐标 = 编辑器主窗口左上角 + 像素偏移，视口矩形见 data.viewport_rect）。用 data.viewport_rect 重算：视口内点 = 视口左上角 + 偏移，或把 coordinate_space 设成 \"viewport\" 直接传视口内坐标。"), String(p_param), String(Variant(p_point)));
		}
		r_error = ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("坐标落在视口范围之外"), data);
		return false;
	}
	r_local = p_viewport_space ? p_point : p_point - p_surface.global_rect.position;
	return true;
}

// ---------------------------------------------------------------------------
// 公共参数外壳
// ---------------------------------------------------------------------------

// properties 必须是对象且键必须是 spec 里列出的那些；多给键一律报错，
// 因为"多给的键被静默忽略"会让 agent 以为某个参数生效了（例如把 pressed_only 写成 press_only）。
static bool _inp_require_properties(const Dictionary &p_args, const char *p_tool, const char *const *p_allowed, int p_count, Dictionary &r_props, ToolOutcome &r_error) {
	if (!p_args.has("properties")) {
		Dictionary data;
		data["param"] = String("properties");
		data["fix"] = vformat(String::utf8("%s 的全部参数都放在 properties 对象里，例如 {\"properties\":{...}}。见 editor_ui.toml 里该工具的 properties 字段。"), String(p_tool));
		r_error = ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("缺少 properties 参数"), data);
		return false;
	}
	const Variant raw = p_args["properties"];
	if (raw.get_type() != Variant::DICTIONARY) {
		Dictionary data;
		data["param"] = String("properties");
		data["fix"] = String::utf8("properties 必须是对象（JSON object），不能是数组或标量。");
		r_error = ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("properties 不是对象"), data);
		return false;
	}
	const Dictionary props = raw;
	String bad;
	if (!_check_keys(props, p_allowed, p_count, bad)) {
		Dictionary data;
		data["param"] = bad;
		data["fix"] = vformat(String::utf8("%s 的 properties 里没有 \"%s\" 这个参数（参数名必须与 spec 逐字一致）。"), String(p_tool), bad);
		r_error = ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("properties 里有未知参数"), data);
		return false;
	}
	r_props = props;
	return true;
}

static bool _inp_read_timeout(const Dictionary &p_args, int p_min, int p_max, int p_default, int &r_timeout, ToolOutcome &r_error) {
	r_timeout = p_default;
	if (!p_args.has("timeout_ms")) {
		return true;
	}
	double raw = 0.0;
	if (!_read_number(p_args["timeout_ms"], raw)) {
		Dictionary data;
		data["param"] = String("timeout_ms");
		data["fix"] = String::utf8("timeout_ms 必须是整数毫秒。");
		r_error = ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("timeout_ms 类型不对"), data);
		return false;
	}
	const int value = int(raw);
	if (value < p_min || value > p_max) {
		Dictionary data;
		data["param"] = String("timeout_ms");
		data["got"] = value;
		data["min"] = p_min;
		data["max"] = p_max;
		data["fix"] = vformat(String::utf8("timeout_ms 必须在 %d..%d 毫秒之间；不填就用默认值 %d。"), p_min, p_max, p_default);
		r_error = ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("timeout_ms 超出允许范围"), data);
		return false;
	}
	r_timeout = value;
	return true;
}

// ---------------------------------------------------------------------------
// 按下/抬起的 RAII 配对
// ---------------------------------------------------------------------------

// 按下事件投递出去、释放事件却没投（参数校验中途 return、目标解析失败、dry_run 分支、
// 上层异常），用户的真实鼠标就会一直呈"按下"状态：之后每次移动都变成拖拽、点选全部错位，
// 而且 agent 已经返回了，用户以为是编辑器坏了。docs/14-ux-operations.md §4 风险表把这条
// 列为注入类工具的头号风险，所以这里必须用析构收尾，不能靠每个 return 前手写一遍释放。
struct _InpPairGuard {
	Control *target = nullptr;
	Dictionary release_plan;
	bool held = false;
	int injected = 0;

	// 先记账再投递按下事件：投递之后任何一步出错，析构都还能补发一次对称的释放。
	void hold(Control *p_target, const Dictionary &p_release_plan) {
		target = p_target;
		release_plan = p_release_plan;
		held = true;
	}

	void release_now() {
		if (!held) {
			return;
		}
		held = false;
		if (target != nullptr && _inp_emit(target, release_plan)) {
			injected++;
		}
	}

	// 唯一的例外：click_at 的 pressed_only=true。spec 明确要求"只按下不释放，用于起手拖拽"，
	// 此时故意不配对（否则该参数没有意义），代价是编辑器里鼠标保持按下态，
	// 所以工具会在结果里给出 held=true 与对应 warning，提示调用方必须补一次释放。
	void disarm() {
		held = false;
	}

	~_InpPairGuard() {
		release_now();
	}
};

// ---------------------------------------------------------------------------
// 选中集与 3D 变换回读
// ---------------------------------------------------------------------------

static void _inp_selected_paths(HashSet<String> &r_paths) {
	EditorSelection *selection = _selection();
	if (selection == nullptr) {
		return;
	}
	for (Node *node : selection->get_full_selected_node_list()) {
		if (node == nullptr) {
			continue;
		}
		String path;
		if (_node_logical_path(node, path)) {
			r_paths.insert(path);
		}
	}
}

static Array _inp_sorted_array(const HashSet<String> &p_set) {
	List<String> values;
	for (const String &value : p_set) {
		values.push_back(value);
	}
	values.sort();
	Array out;
	for (const String &value : values) {
		out.push_back(value);
	}
	return out;
}

static Dictionary _inp_diff_selection(const HashSet<String> &p_before, const HashSet<String> &p_after, Array &r_added, Array &r_removed) {
	HashSet<String> added;
	HashSet<String> removed;
	for (const String &path : p_after) {
		if (!p_before.has(path)) {
			added.insert(path);
		}
	}
	for (const String &path : p_before) {
		if (!p_after.has(path)) {
			removed.insert(path);
		}
	}
	r_added = _inp_sorted_array(added);
	r_removed = _inp_sorted_array(removed);

	Dictionary changed;
	changed["selected"] = _inp_sorted_array(p_after);
	changed["added"] = r_added;
	changed["removed"] = r_removed;
	return changed;
}

// Transform3D 的 JSON 形式：{basis:[[x],[y],[z]], origin:[x,y,z]}。
// 不用 flattened 12 个数字，是因为模型更容易直接对着 basis/origin 两个语义块改。
static Dictionary _inp_transform3d_dict(const Transform3D &p_transform) {
	Array basis;
	basis.push_back(_v3_to_array(p_transform.basis.get_column(0)));
	basis.push_back(_v3_to_array(p_transform.basis.get_column(1)));
	basis.push_back(_v3_to_array(p_transform.basis.get_column(2)));
	Dictionary out;
	out["basis"] = basis;
	out["origin"] = _v3_to_array(p_transform.origin);
	return out;
}

// 选中集中所有 Node3D 的**局部**变换。取局部的原因：拖拽最终走的是
// node_3d_editor_viewport.cpp:6372 commit_transform() 里的 set_transform(original_local/new_local)，
// 撤销恢复的也是局部值；报全局值会让 before/after 与 undo 语义对不上。
// 同时记下 path -> handle，这样 changed_nodes 里能直接给出句柄，模型不用再查一次。
static void _inp_collect_selected_transforms(ToolContext &p_ctx, Dictionary &r_transforms, Dictionary &r_handles) {
	EditorSelection *selection = _selection();
	if (selection == nullptr) {
		return;
	}
	for (Node *node : selection->get_full_selected_node_list()) {
		Node3D *node3d = Object::cast_to<Node3D>(node);
		if (node3d == nullptr) {
			continue;
		}
		String path;
		if (!_node_logical_path(node3d, path)) {
			continue;
		}
		r_transforms[path] = node3d->get_transform();
		if (p_ctx.handles != nullptr) {
			r_handles[path] = p_ctx.handles->acquire(node3d, p_ctx.peer_id);
		}
	}
}

// 对比前后变换，产出 changed_nodes。只报"真的变了"的节点：
// 引擎在 commit_transform() 里是对所有选中节点无差别 set_transform，
// 因此 unchanged 的节点如果把 before/after 都塞进来，模型会误以为它们也被动过。
static Array _inp_diff_transforms(const Dictionary &p_before, const Dictionary &p_after, const Dictionary &p_handles) {
	Array changed;
	List<String> keys;
	for (const Variant *key = p_after.next(nullptr); key != nullptr; key = p_after.next(key)) {
		keys.push_back(String(*key));
	}
	keys.sort();
	for (const String &path : keys) {
		if (!p_before.has(path)) {
			continue;
		}
		const Transform3D current = p_after[path];
		const Transform3D previous = p_before[path];
		if (current.is_equal_approx(previous)) {
			continue;
		}
		Dictionary entry;
		entry["path"] = path;
		if (p_handles.has(path)) {
			entry["handle"] = p_handles[path];
		}
		entry["before"] = _inp_transform3d_dict(previous);
		entry["after"] = _inp_transform3d_dict(current);
		changed.push_back(entry);
	}
	return changed;
}

// undo_seq：读全局撤销栈的 version 差值。编辑器自己在 commit_transform() 里建 action，
// 工具不得再包一层（再包一层会让一次 Ctrl+Z 只退一半），所以这里只"数"不"建"。
static uint64_t _inp_undo_version() {
	EditorUndoRedoManager *manager = EditorUndoRedoManager::get_singleton();
	if (manager == nullptr) {
		return 0;
	}
	UndoRedo *history = manager->get_history_undo_redo(EditorUndoRedoManager::GLOBAL_HISTORY);
	if (history == nullptr) {
		return 0;
	}
	return history->get_version();
}

// ---------------------------------------------------------------------------
// gizmo 几何：把"要拖哪个轴"翻译成视口里的一个屏幕点
// ---------------------------------------------------------------------------

// gizmo_scale 是 Node3DEditorViewport 的私有成员（node_3d_editor_viewport.cpp:283），没有 getter，
// 只能按上游同一公式复算（node_3d_editor_viewport.cpp:5044-5058）。
// 复算只用于"找一个能命中手柄的屏幕点"，不参与最终变换：真正的位移/旋转/缩放由引擎
// 自己的 _compute_transform 从鼠标位移推出，所以这里偏几像素只影响命中率，不影响结果正确性。
static bool _inp_gizmo_scale(Node3DEditorViewport *p_viewport, const Transform3D &p_gizmo, real_t &r_scale) {
	Camera3D *camera = p_viewport->get_camera_3d();
	Control *surface = p_viewport->get_surface();
	if (camera == nullptr || surface == nullptr) {
		return false;
	}
	const real_t ed_scale = MAX(real_t(1), real_t(EDSCALE));
	const Transform3D camera_xform = camera->get_transform();
	const Vector3 camz = -camera_xform.get_basis().get_column(2).normalized();
	const Vector3 camy = -camera_xform.get_basis().get_column(1).normalized();
	const Plane plane = Plane(camz, camera_xform.origin);
	const real_t gizmo_d = MAX(Math::abs(plane.distance_to(p_gizmo.origin)), real_t(CMP_EPSILON));
	const real_t d0 = camera->unproject_position(camera_xform.origin + camz * gizmo_d).y;
	const real_t d1 = camera->unproject_position(camera_xform.origin + camz * gizmo_d + camy).y;
	const real_t dd = MAX(Math::abs(d0 - d1), real_t(CMP_EPSILON));
	const real_t gizmo_size = EDITOR_GET("editors/3d/manipulator_gizmo_size");
	const real_t base_height = 400.0f * ed_scale;
	const real_t surface_height = surface->get_size().height;
	if (base_height <= 0.0f || Math::is_zero_approx(dd)) {
		return false;
	}
	r_scale = (gizmo_size / Math::abs(dd)) * ed_scale * MIN(base_height, surface_height) / base_height;
	return r_scale > 0.0f;
}

// 复算引擎"平面手柄镜像"的基（node_3d_editor_viewport.cpp:1528-1537）：
// 透视相机下，朝相机反方向伸出的轴要翻转，否则平面手柄会被画到 gizmo 背后，
// 我们算出来的点是空的，注入的按下会落到空白处变成框选。
static Transform3D _inp_plane_gizmo_basis(const Transform3D &p_gizmo, Camera3D *p_camera) {
	Transform3D pt = p_gizmo;
	if (p_camera->get_projection() != Camera3D::PROJECTION_ORTHOGONAL) {
		const Vector3 dir = p_camera->get_global_position().direction_to(pt.origin);
		for (int i = 0; i < 3; i++) {
			const int sign = pt.basis.get_column(i).normalized().dot(dir) > CMP_EPSILON ? -1 : 1;
			pt.basis.set_column(i, real_t(sign) * pt.basis.get_column(i));
		}
	}
	return pt;
}

static int _inp_axis_index(const String &p_axis) {
	if (p_axis == "x") {
		return 0;
	}
	if (p_axis == "y") {
		return 1;
	}
	if (p_axis == "z") {
		return 2;
	}
	return -1;
}

// 平面轴 -> 平面法线所在的下标（xy 平面的法线是 z，即下标 2；以此类推）。
static int _inp_plane_normal_index(const String &p_axis, bool &r_ok) {
	r_ok = true;
	if (p_axis == "xy") {
		return 2;
	}
	if (p_axis == "xz") {
		return 1;
	}
	if (p_axis == "yz") {
		return 0;
	}
	r_ok = false;
	return -1;
}

// 旋转手柄：在垂直于 p_axis 的圆上挑一个投影后不至于和圆心重合的点
// （正对着相机的轴，圆会退化成一条线，必须换另一个基向量）。
static bool _inp_pick_ring_point(Camera3D *p_camera, const Transform3D &p_gizmo, int p_axis, real_t p_radius, Vector3 &r_point) {
	const Vector3 center = p_gizmo.origin;
	Point2 center_px;
	if (!p_camera->safe_unproject_position(center, center_px)) {
		return false;
	}
	const int other_a = (p_axis + 1) % 3;
	const int other_b = (p_axis + 2) % 3;
	const Vector3 candidates[4] = {
		p_gizmo.basis.get_column(other_a).normalized(),
		-p_gizmo.basis.get_column(other_a).normalized(),
		p_gizmo.basis.get_column(other_b).normalized(),
		-p_gizmo.basis.get_column(other_b).normalized()
	};
	real_t best_len = 0.0f;
	Vector3 best = Vector3();
	for (int i = 0; i < 4; i++) {
		Point2 px;
		if (!p_camera->safe_unproject_position(center + candidates[i] * p_radius, px)) {
			continue;
		}
		const real_t len = center_px.distance_to(px);
		if (len > best_len) {
			best_len = len;
			best = candidates[i];
		}
	}
	if (best_len <= 0.0f) {
		return false;
	}
	r_point = center + best * p_radius;
	return true;
}

} // namespace editor_ui_detail
} // namespace agenthost

#endif // TOOLS_ENABLED
