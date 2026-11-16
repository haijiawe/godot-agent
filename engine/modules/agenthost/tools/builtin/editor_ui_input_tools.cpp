/**************************************************************************/
/*  editor_ui_input_tools.cpp                                             */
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

// editor_ui_input_tools.cpp
// L3 输入注入工具：viewport.click_at / viewport.drag / viewport.gizmo_drag / viewport.box_select
// helper 与工具声明在 editor_ui_internal.h；工具表与注册在 editor_ui_tools.cpp。
//
// 为什么这四个工具单独一个文件：它们属于 docs/14-ux-operations.md §1.3 里的 L3（输入注入）层，
// 风险模型与读写工具完全不同——失败方式不是"改错了数据"，而是"把用户的编辑器搞坏"：
// 留下悬挂的按下态、点到了别的地方、谎报点中了。因此这里的实现有三条固定套路：
//   1) 按下必须 RAII 成对收尾，任何中途 return 都会补发释放（见 _InpPairGuard）；
//   2) 坐标必须落在目标视口矩形内，越界直接报错并带上可修正的数据，绝不静默夹取；
//   3) 真执行后必须回读真实状态（选中集 / 节点 Transform3D / 相机）再判 applied，
//      因为 headless 或没有真实焦点的视口可能"事件发出去了但没人接"。
//
// dry_run 走的是同一个"事件计划"（Array of Dictionary）：dry_run 时把这个计划原样返回，
// 一个事件都不发；非 dry_run 时逐条把计划翻译成 InputEvent 再投递。这样计划与实发不可能不一致。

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
#endif // TOOLS_ENABLED

namespace agenthost {
namespace editor_ui_detail {

#ifdef TOOLS_ENABLED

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

// 计划 -> 真实事件。注意 InputEventMouseMotion 的 button_mask：3D 视口的拖拽分支
// （node_3d_editor_viewport.cpp:2721）只在 `get_button_mask().has_flag(LEFT)` 时才走
// update_transform，少了这个位，中间事件会被当成"移动鼠标"直接丢弃。
static Ref<InputEvent> _inp_build_event(const Dictionary &p_plan) {
	const String type = p_plan.get("type", String());
	const Vector2 local = p_plan["position"];
	const Vector2 global_pos = p_plan["global_position"];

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
		event->set_relative(p_plan["relative"]);
		event->set_button_mask(bool(p_plan.get("left_down", false)) ? BitField<MouseButtonMask>(MouseButtonMask::LEFT) : BitField<MouseButtonMask>());
		_inp_apply_mods(event, p_plan);
		return event;
	}

	return Ref<InputEvent>();
}

// 直接对"接线过的 Control"emit gui_input：这是引擎自己在 freelook 里用的注入方式
// （node_3d_editor_viewport.cpp:2033-2035 对 target_surface 做同样的事），
// 绕开了 Viewport::push_input 的焦点/鼠标捕获判定，headless 下才更可能真的被处理。
static bool _inp_emit(Control *p_target, const Dictionary &p_plan) {
	if (p_target == nullptr) {
		return false;
	}
	Ref<InputEvent> event = _inp_build_event(p_plan);
	if (event.is_null()) {
		return false;
	}
	p_target->emit_signal(StringName("gui_input"), event);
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

// ---------------------------------------------------------------------------
// viewport.click_at
// ---------------------------------------------------------------------------

ToolOutcome _tool_viewport_click_at(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	static const char *const top_allowed[] = { "properties", "timeout_ms" };
	String bad_key;
	if (!_check_keys(args, top_allowed, 2, bad_key)) {
		Dictionary data;
		data["param"] = bad_key;
		data["fix"] = String::utf8("viewport.click_at 只接受 properties 与 timeout_ms 两个顶层参数；坐标在各工具自己的 properties 里。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("存在未知的顶层参数"), data);
	}

	Dictionary props;
	ToolOutcome error;
	static const char *const allowed_props[] = { "screen_position", "coordinate_space", "button", "double_click", "pressed_only", "modifiers", "viewport_index" };
	if (!_inp_require_properties(args, "viewport.click_at", allowed_props, 7, props, error)) {
		return error;
	}

	if (!props.has("screen_position")) {
		Dictionary data;
		data["param"] = String("screen_position");
		data["fix"] = String::utf8("screen_position 是必填的 [x, y]：coordinate_space=\"screen\"（默认）时传编辑器主窗口像素坐标，\"viewport\" 时传视口内像素坐标。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("缺少 screen_position"), data);
	}
	Vector2 point;
	if (!_read_v2(props["screen_position"], point)) {
		Dictionary data;
		data["param"] = String("screen_position");
		data["fix"] = String::utf8("screen_position 必须是两个数字，例如 [640, 360]。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("screen_position 格式不对"), data);
	}

	bool viewport_space = false;
	if (props.has("coordinate_space")) {
		String space;
		if (!_read_string(props["coordinate_space"], space)) {
			Dictionary data;
			data["param"] = String("coordinate_space");
			data["fix"] = String::utf8("coordinate_space 只能是 \"screen\"（默认）或 \"viewport\"。");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("coordinate_space 类型不对"), data);
		}
		if (space == "viewport") {
			viewport_space = true;
		} else if (space != "screen") {
			Dictionary data;
			data["param"] = String("coordinate_space");
			data["got"] = space;
			Array available;
			available.push_back(String("screen"));
			available.push_back(String("viewport"));
			data["available"] = available;
			data["fix"] = String::utf8("coordinate_space 只能是 \"screen\" 或 \"viewport\"：\"screen\" 用编辑器主窗口坐标，\"viewport\" 用视口内坐标（视口左上角为原点）。");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("coordinate_space 取值非法"), data);
		}
	}

	MouseButton button = MouseButton::LEFT;
	if (props.has("button")) {
		String name;
		if (!_read_string(props["button"], name) || !_inp_parse_button(name, button)) {
			Dictionary data;
			data["param"] = String("button");
			Array available;
			available.push_back(String("left"));
			available.push_back(String("right"));
			available.push_back(String("middle"));
			data["available"] = available;
			data["fix"] = String::utf8("button 只能是 \"left\"/\"right\"/\"middle\"，不填默认 left。");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("button 取值非法"), data);
		}
	}

	bool double_click = false;
	if (props.has("double_click") && !_read_bool(props["double_click"], double_click)) {
		Dictionary data;
		data["param"] = String("double_click");
		data["fix"] = String::utf8("double_click 是布尔值：true 时按下事件带 double_click 位（编辑器会当成双击，例如场景树里的打开）。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("double_click 类型不对"), data);
	}

	bool pressed_only = false;
	if (props.has("pressed_only") && !_read_bool(props["pressed_only"], pressed_only)) {
		Dictionary data;
		data["param"] = String("pressed_only");
		data["fix"] = String::utf8("pressed_only 是布尔值：true 只发按下不发释放（用于起手拖拽，事后必须补释放）。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("pressed_only 类型不对"), data);
	}

	_InpMods mods;
	if (props.has("modifiers")) {
		String bad_mod;
		if (!_inp_read_mods(props["modifiers"], mods, bad_mod)) {
			Dictionary data;
			data["param"] = String("modifiers");
			data["got"] = bad_mod;
			Array available;
			available.push_back(String("shift"));
			available.push_back(String("ctrl"));
			available.push_back(String("alt"));
			data["available"] = available;
			data["fix"] = String::utf8("modifiers 是字符串数组，元素只能是 \"shift\"/\"ctrl\"/\"alt\"。");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("modifiers 取值非法"), data);
		}
	}

	int timeout_ms = 1000;
	if (!_inp_read_timeout(args, 50, 30000, 1000, timeout_ms, error)) {
		return error;
	}

	ToolOutcome dry_error;
	const int dry_state = _resolve_dry_run(p_ctx, dry_error);
	if (dry_state < 0) {
		return dry_error;
	}
	const bool dry = dry_state == 1;

	_InpSurface surface;
	if (!_inp_resolve_surface(p_ctx, false, props, surface, error)) {
		return error;
	}

	Vector2 local;
	if (!_inp_to_local(surface, point, viewport_space, "screen_position", local, error)) {
		return error;
	}
	const Vector2 global_pos = local + surface.global_rect.position;
	const String button_name = _inp_button_name(button);

	// 事件计划：dry_run 与真执行共用，保证"预演看到的序列"就是"真要发的序列"。
	// 释放事件总是先构造出来：即使 pressed_only=true 不放进计划，RAII guard 也要拿它兜底，
	// 否则一旦按下之后走了任何异常路径，就会留下一个永远按着的鼠标键。
	const Dictionary release_plan = _inp_plan_button(button_name, false, local, global_pos, double_click, mods);
	Array plan;
	plan.push_back(_inp_plan_button(button_name, true, local, global_pos, double_click, mods));
	if (!pressed_only) {
		plan.push_back(release_plan);
	}

	Dictionary result;
	result["timeout_ms"] = timeout_ms;
	result["dry_run"] = dry;

	Dictionary delivered;
	delivered["target"] = surface.is_3d ? String("3d_viewport") : String("2d_viewport");
	if (surface.is_3d) {
		delivered["viewport_index"] = surface.viewport_index;
	}
	delivered["at"] = _inp_space_point(point, viewport_space);
	delivered["local"] = _v2_to_array(local);
	result["delivered_to"] = delivered;

	if (dry) {
		// 一个事件都不发：坐标校验、目标解析都已经做完，但 Inject 一步都没有执行。
		result["handled"] = false;
		result["would_affect"] = String("unknown");
		result["events"] = plan;
		result["applied"] = false;
		Array warnings;
		warnings.push_back(String::utf8("dry_run：以上事件序列没有被注入，编辑器状态与此调用前完全相同。"));
		if (pressed_only) {
			warnings.push_back(String::utf8("dry_run 且 pressed_only=true：真执行时只会发按下、不发释放，鼠标会保持按下态直到你另行释放。"));
		}
		result["warnings"] = warnings;
		result["selection_before"] = _selection_snapshot(p_ctx, false, false);
		result["selection_after"] = _selection_snapshot(p_ctx, false, false);
		if (surface.is_3d) {
			result["camera"] = _camera3d_to_dict(surface.viewport_index);
		}
		result["snapshot_after"] = _snapshot_after(p_ctx);
		return ToolOutcome::success(result);
	}

	HashSet<String> selection_before;
	_inp_selected_paths(selection_before);

	_InpPairGuard guard;
	int injected = 0;
	guard.hold(surface.control, release_plan);
	_inp_emit(surface.control, plan[0]);
	injected++;
	for (int i = 1; i < plan.size(); i++) {
		if (_inp_emit(surface.control, plan[i])) {
			injected++;
		}
	}
	if (pressed_only) {
		// spec 语义要求保留按下态；guard 在这里主动放弃配对，并在结果里明确告知。
		guard.disarm();
	} else {
		guard.release_now(); // 已由上面的循环发过释放，这里只是幂等收尾
	}
	injected = MAX(injected, 0);

	// 回读：headless/无焦点视口可能"事件发出去了但没人接"，不回读就报 applied=true
	// 会让模型以为点中了，接着在错误的前提下继续操作。
	HashSet<String> selection_after;
	_inp_selected_paths(selection_after);
	Array added;
	Array removed;
	Dictionary selection_diff = _inp_diff_selection(selection_before, selection_after, added, removed);
	const bool selection_changed = !added.is_empty() || !removed.is_empty();

	Array warnings;
	if (!selection_changed) {
		warnings.push_back(String::utf8("事件已注入，但选中集没有变化：headless 或没有真实焦点的视口可能收到了事件却没有处理。先用 editor_ui.snapshot（sections 含 selection）确认当前选中，再决定要不要换坐标重试。"));
	}
	if (pressed_only) {
		warnings.push_back(String::utf8("pressed_only=true：按下事件已注入且不会自动释放。编辑器当前认为鼠标处于按下态，必须再用一次不带 pressed_only 的调用（或 box_select/drag）把释放事件补齐，否则用户后续的点选会全部变成拖拽。"));
	}

	result["events_injected"] = injected;
	result["handled"] = selection_changed;
	result["applied"] = selection_changed;
	result["selection_before"] = _selection_snapshot(p_ctx, false, false);
	result["selection_after"] = _selection_snapshot(p_ctx, false, false);
	result["selection"] = selection_diff;
	if (pressed_only) {
		// 按下态没有收尾：held 是给调用方的显式提醒，避免它以为这一步已经"干净结束"。
		result["held"] = true;
	}
	if (surface.is_3d) {
		result["camera_after"] = _camera3d_to_dict(surface.viewport_index);
	}
	result["warnings"] = warnings;
	result["snapshot_after"] = _snapshot_after(p_ctx);
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// viewport.drag
// ---------------------------------------------------------------------------

// 把一条折线（from -> to）展开成 motion 事件计划。
// 第一个中间点必须跨过引擎的拖拽阈值（node_3d_editor_viewport.cpp:2722 的 8*EDSCALE 像素），
// 否则事件会被当成"移动鼠标"而不是拖拽，节点和相机都不动。
static void _inp_push_drag_motions(Array &r_plan, const Vector2 &p_from, const Vector2 &p_to, const Vector2 &p_offset, int p_steps, bool p_left_down, const _InpMods &p_mods) {
	const int steps = MAX(p_steps, 1);
	Vector2 previous = p_from;
	for (int i = 1; i <= steps; i++) {
		const real_t t = real_t(i) / real_t(steps);
		const Vector2 current = p_from.lerp(p_to, t);
		r_plan.push_back(_inp_plan_motion(current, current + p_offset, current - previous, p_left_down, p_mods));
		previous = current;
	}
}

ToolOutcome _tool_viewport_drag(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	static const char *const top_allowed[] = { "properties", "timeout_ms" };
	String bad_key;
	if (!_check_keys(args, top_allowed, 2, bad_key)) {
		Dictionary data;
		data["param"] = bad_key;
		data["fix"] = String::utf8("viewport.drag 只接受 properties 与 timeout_ms 两个顶层参数。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("存在未知的顶层参数"), data);
	}

	Dictionary props;
	ToolOutcome error;
	static const char *const allowed_props[] = { "from", "to", "coordinate_space", "button", "steps", "duration_ms", "modifiers", "viewport_index" };
	if (!_inp_require_properties(args, "viewport.drag", allowed_props, 8, props, error)) {
		return error;
	}

	Vector2 from;
	if (!props.has("from")) {
		Dictionary data;
		data["param"] = String("from");
		data["fix"] = String::utf8("from 是必填的 [x, y] 起点坐标（默认屏幕坐标，见 coordinate_space）。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("缺少 from"), data);
	}
	if (!_read_v2(props["from"], from)) {
		Dictionary data;
		data["param"] = String("from");
		data["fix"] = String::utf8("from 必须是两个数字，例如 [640, 360]。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("from 格式不对"), data);
	}

	Vector2 to;
	if (!props.has("to")) {
		Dictionary data;
		data["param"] = String("to");
		data["fix"] = String::utf8("to 是必填的 [x, y] 终点坐标，和 from 同一个坐标系。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("缺少 to"), data);
	}
	if (!_read_v2(props["to"], to)) {
		Dictionary data;
		data["param"] = String("to");
		data["fix"] = String::utf8("to 必须是两个数字，例如 [800, 360]。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("to 格式不对"), data);
	}

	bool viewport_space = false;
	if (props.has("coordinate_space")) {
		String space;
		if (!_read_string(props["coordinate_space"], space)) {
			Dictionary data;
			data["param"] = String("coordinate_space");
			data["fix"] = String::utf8("coordinate_space 只能是 \"screen\"（默认）或 \"viewport\"。");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("coordinate_space 类型不对"), data);
		}
		if (space == "viewport") {
			viewport_space = true;
		} else if (space != "screen") {
			Dictionary data;
			data["param"] = String("coordinate_space");
			data["got"] = space;
			Array available;
			available.push_back(String("screen"));
			available.push_back(String("viewport"));
			data["available"] = available;
			data["fix"] = String::utf8("coordinate_space 只能是 \"screen\" 或 \"viewport\"。");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("coordinate_space 取值非法"), data);
		}
	}

	MouseButton button = MouseButton::LEFT;
	if (props.has("button")) {
		String name;
		if (!_read_string(props["button"], name) || !_inp_parse_button(name, button)) {
			Dictionary data;
			data["param"] = String("button");
			data["fix"] = String::utf8("button 只能是 \"left\"/\"right\"/\"middle\"，不填默认 left。");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("button 取值非法"), data);
		}
	}

	int steps = 8;
	if (props.has("steps")) {
		double raw = 0.0;
		if (!_read_number(props["steps"], raw)) {
			Dictionary data;
			data["param"] = String("steps");
			data["fix"] = String::utf8("steps 是整数：中途插值的 motion 事件数量，默认 8。");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("steps 类型不对"), data);
		}
		steps = int(raw);
		if (steps < 1 || steps > 64) {
			Dictionary data;
			data["param"] = String("steps");
			data["got"] = steps;
			data["min"] = 1;
			data["max"] = 64;
			data["fix"] = String::utf8("steps 必须在 1..64 之间（默认 8）。太少可能低于引擎的拖拽阈值，太多会挤占主线程预算。");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("steps 超出允许范围"), data);
		}
	}

	int duration_ms = 200;
	if (props.has("duration_ms")) {
		double raw = 0.0;
		if (!_read_number(props["duration_ms"], raw)) {
			Dictionary data;
			data["param"] = String("duration_ms");
			data["fix"] = String::utf8("duration_ms 是整数毫秒，默认 200。");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("duration_ms 类型不对"), data);
		}
		duration_ms = int(raw);
		if (duration_ms < 0 || duration_ms > 60000) {
			Dictionary data;
			data["param"] = String("duration_ms");
			data["got"] = duration_ms;
			data["fix"] = String::utf8("duration_ms 必须在 0..60000 毫秒之间。");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("duration_ms 超出允许范围"), data);
		}
	}

	_InpMods mods;
	if (props.has("modifiers")) {
		String bad_mod;
		if (!_inp_read_mods(props["modifiers"], mods, bad_mod)) {
			Dictionary data;
			data["param"] = String("modifiers");
			data["got"] = bad_mod;
			Array available;
			available.push_back(String("shift"));
			data["available"] = available;
			data["fix"] = String::utf8("drag 的 modifiers 目前只支持 \"shift\"（吸附）。");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("modifiers 取值非法"), data);
		}
		if (mods.ctrl || mods.alt) {
			Dictionary data;
			data["param"] = String("modifiers");
			data["fix"] = String::utf8("drag 只支持 \"shift\"：ctrl/alt 在 3D 视口里会改变拖拽语义（ctrl=旋转、alt=平移），在 drag 里语义不确定。");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("modifiers 含 drag 不支持的键"), data);
		}
	}

	int timeout_ms = 3000;
	if (!_inp_read_timeout(args, 100, 30000, 3000, timeout_ms, error)) {
		return error;
	}

	ToolOutcome dry_error;
	const int dry_state = _resolve_dry_run(p_ctx, dry_error);
	if (dry_state < 0) {
		return dry_error;
	}
	const bool dry = dry_state == 1;

	_InpSurface surface;
	if (!_inp_resolve_surface(p_ctx, false, props, surface, error)) {
		return error;
	}

	Vector2 from_local;
	if (!_inp_to_local(surface, from, viewport_space, "from", from_local, error)) {
		return error;
	}
	Vector2 to_local;
	if (!_inp_to_local(surface, to, viewport_space, "to", to_local, error)) {
		return error;
	}

	const Vector2 offset = surface.global_rect.position;
	const Vector2 from_global = from_local + offset;
	const Vector2 to_global = to_local + offset;
	const String button_name = _inp_button_name(button);
	const real_t travel = from_local.distance_to(to_local);

	// 位移太小的"拖拽"在引擎侧不会产生任何拖拽语义：3D 视口的拖拽阈值在
	// 4 px 上下，低于它的 press→motion→release 序列只会被当成一次点击，
	// 于是回包说"拖了"、场景却一点没动——这正是最坏的那种失败（谎报成功）。
	// 阈值取 2 px：足够容下浮点误差与坐标取整，又远低于任何真实拖拽。
	constexpr real_t kMinDragTravel = 2.0;
	if (travel < kMinDragTravel) {
		Dictionary data;
		data["param"] = String("properties");
		data["got"] = vformat(String::utf8("from=%s to=%s 位移 %.2f px"), from, to, double(travel));
		data["min_travel"] = double(kMinDragTravel);
		data["fix"] = String::utf8("位移小于 2 px 的拖拽会被引擎当成点击。要点击请用 editor_ui.viewport.click_at；要拖拽请把 to 放到至少 2 px 之外（真实 3D 拖拽通常要 4 px 以上才会被引擎接受）");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("from 与 to 的位移太小，不构成拖拽"), data);
	}

	Array plan;
	plan.push_back(_inp_plan_button(button_name, true, from_local, from_global, false, mods));
	_inp_push_drag_motions(plan, from_local, to_local, Vector2(), steps, true, mods);
	plan.push_back(_inp_plan_button(button_name, false, to_local, to_global, false, mods));

	Dictionary result;
	result["timeout_ms"] = timeout_ms;
	result["duration_ms"] = duration_ms;
	result["steps"] = steps;
	result["dry_run"] = dry;

	Dictionary delivered;
	delivered["target"] = surface.is_3d ? String("3d_viewport") : String("2d_viewport");
	if (surface.is_3d) {
		delivered["viewport_index"] = surface.viewport_index;
	}
	delivered["from"] = _inp_space_point(from, viewport_space);
	delivered["to"] = _inp_space_point(to, viewport_space);
	result["delivered_to"] = delivered;

	Array warnings;
	// 引擎的拖拽判定阈值是 8*EDSCALE 像素（node_3d_editor_viewport.cpp:2722）：
	// 位移比这还小时视口会把它当点击，拖拽根本不会发生。
	const real_t drag_threshold = 8.0f * MAX(real_t(1), real_t(EDSCALE));
	if (travel < drag_threshold) {
		warnings.push_back(vformat(String::utf8("起点到终点只有 %.1f 像素，低于引擎的拖拽阈值 %.1f 像素：编辑器很可能把这次注入当成点击，节点和相机都不会动。"), travel, drag_threshold));
	}

	if (dry) {
		result["handled"] = false;
		result["would_affect"] = String("unknown");
		result["events"] = plan;
		result["events_injected"] = 0;
		result["changed_nodes"] = Array();
		result["applied"] = false;
		warnings.push_back(String::utf8("dry_run：以上事件序列没有被注入，编辑器状态与此调用前完全相同。"));
		result["warnings"] = warnings;
		result["selection_before"] = _selection_snapshot(p_ctx, false, false);
		result["selection_after"] = _selection_snapshot(p_ctx, false, false);
		if (surface.is_3d) {
			result["camera_before"] = _camera3d_to_dict(surface.viewport_index);
			result["camera_after"] = _camera3d_to_dict(surface.viewport_index);
		}
		result["snapshot_after"] = _snapshot_after(p_ctx);
		return ToolOutcome::success(result);
	}

	HashSet<String> selection_before;
	_inp_selected_paths(selection_before);
	Dictionary transforms_before;
	Dictionary handles_before;
	_inp_collect_selected_transforms(p_ctx, transforms_before, handles_before);
	Dictionary camera_before;
	if (surface.is_3d) {
		camera_before = _camera3d_to_dict(surface.viewport_index);
	}
	const uint64_t undo_before = _inp_undo_version();

	_InpPairGuard guard;
	int injected = 0;
	guard.hold(surface.control, plan[plan.size() - 1]);
	_inp_emit(surface.control, plan[0]);
	injected++;
	for (int i = 1; i < plan.size(); i++) {
		if (_inp_emit(surface.control, plan[i])) {
			injected++;
		}
	}
	guard.release_now();

	Dictionary transforms_after;
	Dictionary handles_after;
	_inp_collect_selected_transforms(p_ctx, transforms_after, handles_after);
	Array changed_nodes = _inp_diff_transforms(transforms_before, transforms_after, handles_before);

	HashSet<String> selection_after;
	_inp_selected_paths(selection_after);
	Array added;
	Array removed;
	Dictionary selection_diff = _inp_diff_selection(selection_before, selection_after, added, removed);

	Dictionary camera_after;
	bool camera_changed = false;
	if (surface.is_3d) {
		camera_after = _camera3d_to_dict(surface.viewport_index);
		camera_changed = camera_before != camera_after;
	}

	const uint64_t undo_after = _inp_undo_version();
	const int64_t undo_delta = int64_t(undo_after) - int64_t(undo_before);

	// applied 的判据：场景真的变了、或相机真的动了。只比较"选中集变没变"不够——
	// 拖动物体不会改变选中集。反过来只有 undo 版本涨了也不算：空 action 也会涨版本。
	const bool applied = !changed_nodes.is_empty() || camera_changed;

	if (!applied) {
		warnings.push_back(String::utf8("拖拽事件已注入，但场景里没有节点的变换发生变化、相机也没动。常见原因：按下没落在手柄/物体上（被当成点选或框选）、视口没有真实焦点、或 from/to 位移低于拖拽阈值。"));
	}
	if (!changed_nodes.is_empty() && undo_delta <= 0) {
		warnings.push_back(String::utf8("节点变换变了但没有产生 UndoRedo action：引擎的 commit_transform 应该已经建了 action，若确实没建，这次修改无法用 Ctrl+Z 撤销。"));
	}
	if (changed_nodes.is_empty() && camera_changed && undo_delta > 0) {
		warnings.push_back(String::utf8("只动了相机却出现了新的 undo 版本：可能是别处的操作在同时写撤销栈，请核对 undo_seq。"));
	}
	if (!added.is_empty() || !removed.is_empty()) {
		warnings.push_back(String::utf8("这次拖拽同时改变了选中集：按下点大概率没有命中手柄或物体，事件被编辑器当成点拖选处理了。"));
	}

	result["events_injected"] = injected;
	result["handled"] = applied;
	result["changed_nodes"] = changed_nodes;
	result["applied"] = applied;
	result["selection_before"] = _selection_snapshot(p_ctx, false, false);
	result["selection_after"] = _selection_snapshot(p_ctx, false, false);
	result["selection"] = selection_diff;
	if (surface.is_3d) {
		result["camera_before"] = camera_before;
		result["camera_after"] = camera_after;
	}
	result["warnings"] = warnings;
	result["snapshot_after"] = _snapshot_after(p_ctx);

	// undo_seq 交给框架（dispatcher_tools_call.cpp:456 会把 outcome.undo_seq>0 写进 result.undo_seq，
	// 否则写 null）。只移相机时这里保持 0 → 序列化成 null，符合 spec「只移动相机则 undo_seq=null」。
	ToolOutcome outcome = ToolOutcome::success(result);
	if (undo_delta > 0) {
		outcome.undo_seq = undo_delta;
	}
	return outcome;
}

// ---------------------------------------------------------------------------
// viewport.gizmo_drag
// ---------------------------------------------------------------------------

ToolOutcome _tool_viewport_gizmo_drag(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	static const char *const top_allowed[] = { "handle", "properties", "timeout_ms" };
	String bad_key;
	if (!_check_keys(args, top_allowed, 3, bad_key)) {
		Dictionary data;
		data["param"] = bad_key;
		data["fix"] = String::utf8("viewport.gizmo_drag 只接受 handle、properties 与 timeout_ms；handle 是顶层参数，拖拽参数放 properties。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("存在未知的顶层参数"), data);
	}

	if (!args.has("handle")) {
		Dictionary data;
		data["param"] = String("handle");
		data["fix"] = String::utf8("handle 是必填的节点句柄（type=handle）。先用 editor_ui.selection.set 选中要拖的节点，再把它返回的 handle 传进来。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("缺少 handle"), data);
	}
	double raw_handle = 0.0;
	if (!_read_number(args["handle"], raw_handle)) {
		Dictionary data;
		data["param"] = String("handle");
		data["fix"] = String::utf8("handle 必须是整数句柄（不是节点路径字符串）。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("handle 类型不对"), data);
	}
	const int handle = int(raw_handle);

	if (p_ctx.handles == nullptr) {
		Dictionary data;
		data["param"] = String("handle");
		data["fix"] = String::utf8("当前调用没有句柄表（内部错误），请重试或用 editor_ui.selection.set 重新取句柄。");
		return ToolOutcome::failure(rpc::ErrorCode::InternalError, String::utf8("句柄表不可用"), data);
	}

	Node *node = nullptr;
	String resolve_reason;
	const ResolveResult resolved = _resolve_node(*p_ctx.handles, handle, node, resolve_reason);
	if (resolved == ResolveResult::STALE) {
		Dictionary data;
		data["param"] = String("handle");
		data["handle"] = handle;
		data["fix"] = resolve_reason + String::utf8(" 重新取一次句柄（editor_ui.selection.get 或 snapshot 的 selection.handles）后再拖。");
		return ToolOutcome::failure(rpc::ErrorCode::StaleHandle, String::utf8("句柄已失效（对象已被删除或换了场景）"), data);
	}
	if (resolved == ResolveResult::UNKNOWN) {
		Dictionary data;
		data["param"] = String("handle");
		data["handle"] = handle;
		data["fix"] = resolve_reason + String::utf8(" 句柄必须来自本会话的工具返回（handle 表不认未发放过的号）。");
		return ToolOutcome::failure(rpc::ErrorCode::NotFound, String::utf8("句柄不存在"), data);
	}

	Node3D *node3d = Object::cast_to<Node3D>(node);
	if (node3d == nullptr) {
		Dictionary data;
		data["param"] = String("handle");
		data["handle"] = handle;
		data["type"] = String(node->get_class());
		data["fix"] = String::utf8("gizmo_drag 只能拖 Node3D 系节点（3D 物体）；2D 节点请用 viewport.drag 在 2D 视口里拖，或用 editor_ui.transform.set 改属性。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("目标节点不是 Node3D"), data);
	}

	Dictionary props;
	ToolOutcome error;
	static const char *const allowed_props[] = { "mode", "axis", "amount", "snap", "viewport_index" };
	if (!_inp_require_properties(args, "viewport.gizmo_drag", allowed_props, 5, props, error)) {
		return error;
	}

	String mode;
	if (!props.has("mode")) {
		Dictionary data;
		data["param"] = String("mode");
		Array available;
		available.push_back(String("move"));
		available.push_back(String("rotate"));
		available.push_back(String("scale"));
		data["available"] = available;
		data["fix"] = String::utf8("mode 是必填的：\"move\"（平移，米）/\"rotate\"（旋转，度）/\"scale\"（缩放，倍数）。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("缺少 mode"), data);
	}
	if (!_read_string(props["mode"], mode) || (mode != "move" && mode != "rotate" && mode != "scale")) {
		Dictionary data;
		data["param"] = String("mode");
		data["got"] = props.has("mode") ? String(Variant(props["mode"])) : String();
		Array available;
		available.push_back(String("move"));
		available.push_back(String("rotate"));
		available.push_back(String("scale"));
		data["available"] = available;
		data["fix"] = String::utf8("mode 只能是 \"move\"/\"rotate\"/\"scale\"。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("mode 取值非法"), data);
	}

	String axis;
	if (!props.has("axis")) {
		Dictionary data;
		data["param"] = String("axis");
		data["fix"] = String::utf8("axis 是必填的：\"x\"/\"y\"/\"z\" 拖单轴，\"xy\"/\"xz\"/\"yz\" 拖平面，\"view\" 只用于 rotate（绕视线旋转）。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("缺少 axis"), data);
	}
	if (!_read_string(props["axis"], axis)) {
		Dictionary data;
		data["param"] = String("axis");
		data["fix"] = String::utf8("axis 必须是字符串：\"x\"/\"y\"/\"z\"/\"xy\"/\"xz\"/\"yz\"/\"view\"。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("axis 类型不对"), data);
	}
	bool plane_axis_ok = false;
	const int single_axis = _inp_axis_index(axis);
	const int plane_index = _inp_plane_normal_index(axis, plane_axis_ok);
	const bool is_view_axis = axis == "view";
	if (single_axis < 0 && !plane_axis_ok && !is_view_axis) {
		Dictionary data;
		data["param"] = String("axis");
		data["got"] = axis;
		Array available;
		available.push_back(String("x"));
		available.push_back(String("y"));
		available.push_back(String("z"));
		available.push_back(String("xy"));
		available.push_back(String("xz"));
		available.push_back(String("yz"));
		available.push_back(String("view"));
		data["available"] = available;
		data["fix"] = String::utf8("axis 只能是 x/y/z（单轴）或 xy/xz/yz（平面）或 view（仅 rotate）。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("axis 取值非法"), data);
	}
	if (is_view_axis && mode != "rotate") {
		Dictionary data;
		data["param"] = String("axis");
		data["got"] = axis;
		data["fix"] = String::utf8("axis=\"view\"（绕视线旋转）只在 mode=\"rotate\" 下有对应手柄；平移/缩放请用 x/y/z/xy/xz/yz。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("axis=view 不支持该 mode"), data);
	}
	if (plane_axis_ok && mode == "rotate") {
		Dictionary data;
		data["param"] = String("axis");
		data["got"] = axis;
		data["fix"] = String::utf8("旋转手柄只有单轴（x/y/z）和 view，没有平面旋转；plane 轴请用 mode=\"move\" 或 \"scale\"。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("平面轴不支持 rotate"), data);
	}

	if (!props.has("amount")) {
		Dictionary data;
		data["param"] = String("amount");
		data["fix"] = String::utf8("amount 是必填的数量：move 是米、rotate 是度、scale 是倍数（1.0 表示不变，>1 放大）。负值表示反向。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("缺少 amount"), data);
	}
	double amount = 0.0;
	if (!_read_number(props["amount"], amount)) {
		Dictionary data;
		data["param"] = String("amount");
		data["fix"] = String::utf8("amount 必须是数字（move 米 / rotate 度 / scale 倍数）。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("amount 类型不对"), data);
	}
	if (mode == "scale" && Math::is_zero_approx(amount)) {
		Dictionary data;
		data["param"] = String("amount");
		data["got"] = amount;
		data["fix"] = String::utf8("scale 的 amount 是倍数，不能为 0；1.0 表示不变，0.5 表示缩到一半。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("scale 的 amount 不能为 0"), data);
	}

	bool snap = false;
	if (props.has("snap") && !_read_bool(props["snap"], snap)) {
		Dictionary data;
		data["param"] = String("snap");
		data["fix"] = String::utf8("snap 是布尔值：true 时按当前吸附步长取整（等价于拖拽时按住 Shift）。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("snap 类型不对"), data);
	}

	int timeout_ms = 3000;
	if (!_inp_read_timeout(args, 100, 30000, 3000, timeout_ms, error)) {
		return error;
	}

	ToolOutcome dry_error;
	const int dry_state = _resolve_dry_run(p_ctx, dry_error);
	if (dry_state < 0) {
		return dry_error;
	}
	const bool dry = dry_state == 1;

	_InpSurface surface;
	if (!_inp_resolve_surface(p_ctx, true, props, surface, error)) {
		return error;
	}

	Node3DEditor *editor = _editor_3d();
	Node3DEditorViewport *viewport = _viewport3d(surface.viewport_index);
	if (editor == nullptr || viewport == nullptr) {
		Dictionary data;
		data["param"] = String("viewport_index");
		data["fix"] = String::utf8("3D 编辑器不可用；先打开一个场景并切到 3D 主屏幕。");
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, String::utf8("3D 编辑器不可用"), data);
	}
	if (!editor->is_gizmo_visible()) {
		Dictionary data;
		data["param"] = String("mode");
		data["fix"] = String::utf8("3D 视口当前关闭了 gizmo 显示（视图菜单里的 Transform Gizmos）；先在视口右上角菜单里把 gizmo 打开，再用 gizmo_drag。");
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, String::utf8("3D 视口没有显示 gizmo"), data);
	}

	// 手柄是否存在取决于编辑器当前的 3D 工具模式（node_3d_editor_viewport.cpp:1504/1583/1690）：
	// translate 手柄只在 transform/move 模式画、rotate 只在 transform/rotate、scale 只在 scale。
	// 工具模式没有公开 setter（Node3DEditor 只有 get_tool_mode），所以这里只能报错并给出可照抄的切换方式，
	// 不能偷偷替用户切模式——那会让用户在不知道的情况下换了工具。
	const Node3DEditor::ToolMode tool_mode = editor->get_tool_mode();
	const String tool_mode_name = _tool_mode_name(tool_mode);
	bool mode_supported = false;
	if (mode == "move") {
		mode_supported = tool_mode == Node3DEditor::TOOL_MODE_TRANSFORM || tool_mode == Node3DEditor::TOOL_MODE_MOVE;
	} else if (mode == "rotate") {
		mode_supported = tool_mode == Node3DEditor::TOOL_MODE_TRANSFORM || tool_mode == Node3DEditor::TOOL_MODE_ROTATE;
	} else {
		mode_supported = tool_mode == Node3DEditor::TOOL_MODE_SCALE;
	}
	if (!mode_supported) {
		Dictionary data;
		data["param"] = String("mode");
		data["got"] = mode;
		data["tool_mode"] = tool_mode_name;
		Array available;
		if (mode == "scale") {
			available.push_back(String("move"));
			available.push_back(String("rotate"));
		}
		data["available"] = available;
		data["fix"] = vformat(String::utf8("3D 工具模式是「%s」，这种模式下没有 %s 手柄。要么把 mode 改成该模式支持的手柄，要么把 3D 视口切到对应模式（快捷键：Q=Transform、W=Move、E=Rotate、R=Scale），然后重试。"), tool_mode_name, mode);
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, String::utf8("当前 3D 工具模式没有该 gizmo 手柄"), data);
	}

	// 选中集：spec 明确要求"必须已在选中集里，否则先调 editor_ui.selection.set"。
	// 这里选择先把节点设进选中集（而不是直接报错），因为句柄已经拿到了、意图明确；
	// 若它本来不在选中集，会在结果里给一条 warning 说明我们改过选中集。
	EditorSelection *selection = _selection();
	const bool was_selected = selection != nullptr && selection->is_selected(node3d);
	if (!dry && !was_selected && selection != nullptr) {
		selection->clear();
		selection->add_node(node3d);
		selection->update();
	}

	// 用引擎自己的 gizmo 变换与几何来找手柄位置。
	const Transform3D gizmo = editor->get_gizmo_transform();
	real_t gizmo_scale = 0.0f;
	if (!_inp_gizmo_scale(viewport, gizmo, gizmo_scale)) {
		Dictionary data;
		data["param"] = String("mode");
		data["fix"] = String::utf8("算不出 gizmo 在屏幕上的尺寸（相机/视口还没就绪，或视口太矮）。先用 editor_ui.viewport.focus_selection 让相机对准选中物体，再重试。");
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, String::utf8("无法定位 gizmo 手柄"), data);
	}

	Camera3D *camera = viewport->get_camera_3d();
	if (camera == nullptr) {
		Dictionary data;
		data["param"] = String("viewport_index");
		data["fix"] = String::utf8("该 3D 视口没有相机；换一个 viewport_index 或重新打开场景。");
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, String::utf8("3D 视口没有相机"), data);
	}

	// 计算手柄世界坐标（按下点）与拖到的目标世界坐标。
	Vector3 press_world;
	Vector3 target_world;
	Vector3 gizmo_axis = Vector3();
	if (mode == "move" && single_axis >= 0) {
		gizmo_axis = gizmo.basis.get_column(single_axis).normalized();
		press_world = gizmo.origin + gizmo_axis * gizmo_scale * real_t(Node3DEditorConstants::GIZMO_ARROW_OFFSET + Node3DEditorConstants::GIZMO_ARROW_SIZE * 0.5);
		target_world = press_world + gizmo_axis * real_t(amount);
	} else if (mode == "move") {
		const Transform3D plane_gizmo = _inp_plane_gizmo_basis(gizmo, camera);
		const Vector3 ivec2 = plane_gizmo.basis.get_column((plane_index + 1) % 3).normalized();
		const Vector3 ivec3 = plane_gizmo.basis.get_column((plane_index + 2) % 3).normalized();
		gizmo_axis = (ivec2 + ivec3).normalized();
		press_world = plane_gizmo.origin + (ivec2 + ivec3) * gizmo_scale * real_t(Node3DEditorConstants::GIZMO_PLANE_DST + Node3DEditorConstants::GIZMO_PLANE_SIZE * 0.5);
		target_world = press_world + gizmo_axis * real_t(amount);
	} else if (mode == "scale") {
		if (single_axis < 0) {
			const Transform3D plane_gizmo = _inp_plane_gizmo_basis(gizmo, camera);
			const Vector3 ivec2 = plane_gizmo.basis.get_column((plane_index + 1) % 3).normalized();
			const Vector3 ivec3 = plane_gizmo.basis.get_column((plane_index + 2) % 3).normalized();
			gizmo_axis = (ivec2 + ivec3).normalized();
			press_world = plane_gizmo.origin + (ivec2 + ivec3) * gizmo_scale * real_t(Node3DEditorConstants::GIZMO_PLANE_DST + Node3DEditorConstants::GIZMO_PLANE_SIZE * 0.5);
		} else {
			gizmo_axis = gizmo.basis.get_column(single_axis).normalized();
			press_world = gizmo.origin + gizmo_axis * gizmo_scale * real_t(Node3DEditorConstants::GIZMO_SCALE_OFFSET + Node3DEditorConstants::GIZMO_SCALE_SIZE * 0.5);
		}
		// amount 是倍数：手柄从"原点 + L"拖到"原点 + L*amount"，鼠标位移与缩放比例同向。
		const Vector3 lever = press_world - gizmo.origin;
		target_world = gizmo.origin + lever * real_t(amount);
	} else {
		// rotate
		Vector3 axis_world;
		real_t radius = gizmo_scale * real_t(Node3DEditorConstants::GIZMO_CIRCLE_SIZE);
		if (is_view_axis) {
			axis_world = -camera->get_transform().basis.get_column(2).normalized();
			radius = gizmo_scale * real_t(editor->gizmo_view_rotation_scale);
			const Vector3 side = camera->get_transform().basis.get_column(0).normalized();
			press_world = gizmo.origin + side * radius;
		} else {
			axis_world = gizmo.basis.get_column(single_axis).normalized();
			if (!_inp_pick_ring_point(camera, gizmo, single_axis, radius, press_world)) {
				Dictionary data;
				data["param"] = String("axis");
				data["got"] = axis;
				data["fix"] = String::utf8("这条轴正对着相机，旋转环在屏幕上退化成一个点，拖不动；换一条不和视线平行的轴，或先转动相机视角。");
				return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, String::utf8("旋转手柄在屏幕上退化"), data);
			}
		}
		gizmo_axis = axis_world;
		const Basis rotation = Basis(axis_world, Math::deg_to_rad(real_t(amount)));
		target_world = gizmo.origin + rotation.xform(press_world - gizmo.origin);
	}

	Point2 press_screen;
	Point2 target_screen;
	if (!camera->safe_unproject_position(press_world, press_screen) || !camera->safe_unproject_position(target_world, target_screen)) {
		Dictionary data;
		data["param"] = String("axis");
		data["fix"] = String::utf8("手柄位置落到了相机背后（safe_unproject_position 失败）；先 focus_selection 让相机看向选中物体再重试。");
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, String::utf8("手柄位置在相机背后"), data);
	}

	// 3D 视口的 surface 局部坐标就是相机 unproject 的坐标系，所以这里直接用屏幕点当局部点。
	const Vector2 press_local = press_screen;
	const Vector2 target_local = target_screen;
	const Rect2 surface_rect = Rect2(Vector2(), surface.control->get_size());
	if (!surface_rect.has_point(press_local) || !surface_rect.has_point(target_local)) {
		Dictionary vr;
		vr["x"] = surface_rect.position.x;
		vr["y"] = surface_rect.position.y;
		vr["w"] = surface_rect.size.x;
		vr["h"] = surface_rect.size.y;
		Dictionary from_dict;
		from_dict["x"] = press_local.x;
		from_dict["y"] = press_local.y;
		Dictionary to_dict;
		to_dict["x"] = target_local.x;
		to_dict["y"] = target_local.y;
		Dictionary data;
		data["param"] = String("mode");
		data["viewport_rect"] = vr;
		data["got"] = from_dict;
		data["to"] = to_dict;
		data["fix"] = String::utf8("手柄或拖拽终点跑到视口外了（物体离相机太近/太远，或 amount 太大）。先 focus_selection 把选中物体放到视野中央，减小 amount，或换一个 viewport_index。");
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, String::utf8("手柄或终点不在视口内"), data);
	}

	// 引擎的拖拽阈值：位移不到 8*EDSCALE 像素时视口把 motion 当普通移动，(node_3d_editor_viewport.cpp:2722)
	// 拖拽不会生效，必须提前报错而不是发一串注定无效的事件。
	const real_t drag_threshold = 8.0f * MAX(real_t(1), real_t(EDSCALE));
	const real_t travel = press_local.distance_to(target_local);
	if (travel < drag_threshold) {
		Dictionary data;
		data["param"] = String("amount");
		data["got"] = amount;
		data["travel_px"] = travel;
		data["threshold_px"] = drag_threshold;
		data["fix"] = vformat(String::utf8("这个 amount 在屏幕上只有 %.1f 像素位移，低于引擎的拖拽阈值 %.1f 像素，拖拽不会被识别。把 amount 加大（倍数/米/度），或先把相机拉近（zoom_in）再试。"), travel, drag_threshold);
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("amount 太小，屏幕位移低于拖拽阈值"), data);
	}

	_InpMods motion_mods;
	motion_mods.shift = snap;

	// 中间插值：真拖拽的手感来自连续 motion。这里固定 6 步——steps 不在 gizmo_drag 的 spec 里，
	// 不发明参数；6 步足够让引擎的 update_transform 逐帧累积到目标值。
	const int steps = 6;
	Array plan;
	_InpMods press_mods;
	plan.push_back(_inp_plan_button(String("left"), true, press_local, press_local + surface.global_rect.position, false, press_mods));
	Vector2 previous = press_local;
	for (int i = 1; i <= steps; i++) {
		const real_t t = real_t(i) / real_t(steps);
		const Vector2 current = press_local.lerp(target_local, t);
		const Vector2 global_pos = current + surface.global_rect.position;
		plan.push_back(_inp_plan_motion(current, global_pos, current - previous, true, motion_mods));
		previous = current;
	}
	plan.push_back(_inp_plan_button(String("left"), false, target_local, target_local + surface.global_rect.position, false, motion_mods));

	const Transform3D node_before = node3d->get_transform();
	Dictionary node_path_dict;
	String node_path;
	_node_logical_path(node3d, node_path);

	Dictionary result;
	result["timeout_ms"] = timeout_ms;
	result["dry_run"] = dry;
	result["mode"] = mode;
	result["axis"] = axis;
	result["amount"] = amount;
	result["snap"] = snap;
	result["steps"] = steps;

	Dictionary delivered;
	delivered["target"] = String("3d_viewport");
	delivered["viewport_index"] = surface.viewport_index;
	delivered["at"] = _inp_space_point(press_local, true);
	delivered["to"] = _inp_space_point(target_local, true);
	delivered["handle_positions"] = Dictionary();
	Dictionary handles_positions;
	handles_positions["press_world"] = _v3_to_array(press_world);
	handles_positions["target_world"] = _v3_to_array(target_world);
	delivered["handle_positions"] = handles_positions;
	result["delivered_to"] = delivered;

	Array warnings;
	if (!was_selected) {
		warnings.push_back(String::utf8("这个节点本来不在选中集里；为了让 gizmo 动起来，本次调用先把它设成了唯一选中项（若在 dry_run 下则没有真的改）。"));
	}

	if (dry) {
		result["handled"] = false;
		result["would_affect"] = node_path.is_empty() ? String("unknown") : node_path;
		result["events"] = plan;
		result["events_injected"] = 0;
		result["changed_nodes"] = Array();
		result["applied"] = false;
		result["before"] = _inp_transform3d_dict(node_before);
		result["after"] = _inp_transform3d_dict(node_before);
		result["snapped_by"] = Variant();
		warnings.push_back(String::utf8("dry_run：以上事件序列没有被注入，选中集与节点变换都没有被修改。"));
		result["warnings"] = warnings;
		result["selection_before"] = _selection_snapshot(p_ctx, false, false);
		result["selection_after"] = _selection_snapshot(p_ctx, false, false);
		result["camera_before"] = _camera3d_to_dict(surface.viewport_index);
		result["camera_after"] = _camera3d_to_dict(surface.viewport_index);
		result["snapshot_after"] = _snapshot_after(p_ctx);
		return ToolOutcome::success(result);
	}

	const uint64_t undo_before = _inp_undo_version();

	_InpPairGuard guard;
	int injected = 0;
	guard.hold(surface.control, plan[plan.size() - 1]);
	_inp_emit(surface.control, plan[0]);
	injected++;
	for (int i = 1; i < plan.size(); i++) {
		if (_inp_emit(surface.control, plan[i])) {
			injected++;
		}
	}
	guard.release_now();

	const uint64_t undo_after = _inp_undo_version();
	const int64_t undo_delta = int64_t(undo_after) - int64_t(undo_before);
	const Transform3D node_after = node3d->get_transform();
	const bool transform_changed = !node_before.is_equal_approx(node_after);

	// snapped_by：读编辑器当前吸附步长（Node3DEditor::get_state 的 translate_snap/rotate_snap/scale_snap）。
	// snap=true 时我们靠 motion 事件带 Shift 让引擎自己吸附，所以这里报的是"吸附到的步长"，不是我们做的取整。
	Variant snapped_by;
	if (snap) {
		const Dictionary editor_state = editor->get_state();
		const bool snap_enabled = bool(editor_state.get("snap_enabled", false));
		if (snap_enabled) {
			if (mode == "rotate") {
				snapped_by = editor_state.get("rotate_snap", Variant());
			} else if (mode == "scale") {
				snapped_by = editor_state.get("scale_snap", Variant());
			} else {
				snapped_by = editor_state.get("translate_snap", Variant());
			}
		} else {
			warnings.push_back(String::utf8("snap=true 但编辑器当前关闭了吸附（snap_enabled=false），这次拖拽实际没有吸附；Open 3D 视口菜单里的 Snap 后再试。"));
		}
	}

	Array changed_nodes;
	if (transform_changed) {
		Dictionary entry;
		entry["path"] = node_path;
		entry["handle"] = handle;
		entry["before"] = _inp_transform3d_dict(node_before);
		entry["after"] = _inp_transform3d_dict(node_after);
		changed_nodes.push_back(entry);
	}
	if (!transform_changed) {
		warnings.push_back(String::utf8("事件已注入，但节点变换一点没变：按下点大概率没命中手柄（被当成点选），或视口没有真实焦点。用 viewport.screenshot 看一眼 gizmo 再调坐标，别直接重试同一个 amount。"));
	}
	if (transform_changed && undo_delta <= 0) {
		warnings.push_back(String::utf8("节点变换变了但撤销栈没有新增 action：引擎的 commit_transform 本应建好 action，若确实没建，这次修改无法 Ctrl+Z 撤销。"));
	}

	result["events_injected"] = injected;
	result["handled"] = transform_changed;
	result["before"] = _inp_transform3d_dict(node_before);
	result["after"] = _inp_transform3d_dict(node_after);
	result["changed_nodes"] = changed_nodes;
	result["snapped_by"] = snapped_by;
	result["applied"] = transform_changed;
	result["selection_before"] = _selection_snapshot(p_ctx, false, false);
	result["selection_after"] = _selection_snapshot(p_ctx, false, false);
	result["camera_before"] = _camera3d_to_dict(surface.viewport_index);
	result["camera_after"] = _camera3d_to_dict(surface.viewport_index);
	result["warnings"] = warnings;
	result["snapshot_after"] = _snapshot_after(p_ctx);
	(void)node_path_dict;

	ToolOutcome outcome = ToolOutcome::success(result);
	if (undo_delta > 0) {
		outcome.undo_seq = undo_delta;
	}
	return outcome;
}

// ---------------------------------------------------------------------------
// viewport.box_select
// ---------------------------------------------------------------------------

ToolOutcome _tool_viewport_box_select(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	static const char *const top_allowed[] = { "properties", "timeout_ms" };
	String bad_key;
	if (!_check_keys(args, top_allowed, 2, bad_key)) {
		Dictionary data;
		data["param"] = bad_key;
		data["fix"] = String::utf8("viewport.box_select 只接受 properties 与 timeout_ms 两个顶层参数。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("存在未知的顶层参数"), data);
	}

	Dictionary props;
	ToolOutcome error;
	static const char *const allowed_props[] = { "from", "to", "coordinate_space", "additive", "viewport_index" };
	if (!_inp_require_properties(args, "viewport.box_select", allowed_props, 5, props, error)) {
		return error;
	}

	Vector2 from;
	if (!props.has("from")) {
		Dictionary data;
		data["param"] = String("from");
		data["fix"] = String::utf8("from 是必填的 [x, y] 框选起点；coordinate_space=\"screen\"（默认）时是主窗口坐标，\"viewport\" 时是视口内坐标。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("缺少 from"), data);
	}
	if (!_read_v2(props["from"], from)) {
		Dictionary data;
		data["param"] = String("from");
		data["fix"] = String::utf8("from 必须是两个数字，例如 [100, 100]。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("from 格式不对"), data);
	}

	Vector2 to;
	if (!props.has("to")) {
		Dictionary data;
		data["param"] = String("to");
		data["fix"] = String::utf8("to 是必填的 [x, y] 框选终点，和 from 同一个坐标系。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("缺少 to"), data);
	}
	if (!_read_v2(props["to"], to)) {
		Dictionary data;
		data["param"] = String("to");
		data["fix"] = String::utf8("to 必须是两个数字，例如 [600, 500]。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("to 格式不对"), data);
	}

	bool viewport_space = false;
	if (props.has("coordinate_space")) {
		String space;
		if (!_read_string(props["coordinate_space"], space)) {
			Dictionary data;
			data["param"] = String("coordinate_space");
			data["fix"] = String::utf8("coordinate_space 只能是 \"screen\"（默认）或 \"viewport\"。");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("coordinate_space 类型不对"), data);
		}
		if (space == "viewport") {
			viewport_space = true;
		} else if (space != "screen") {
			Dictionary data;
			data["param"] = String("coordinate_space");
			data["got"] = space;
			Array available;
			available.push_back(String("screen"));
			available.push_back(String("viewport"));
			data["available"] = available;
			data["fix"] = String::utf8("coordinate_space 只能是 \"screen\" 或 \"viewport\"。");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("coordinate_space 取值非法"), data);
		}
	}

	bool additive = false;
	if (props.has("additive") && !_read_bool(props["additive"], additive)) {
		Dictionary data;
		data["param"] = String("additive");
		data["fix"] = String::utf8("additive 是布尔值：true 时把框到的节点追加到现有选中集（等价于按住 Shift 框选），false 时替换。");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("additive 类型不对"), data);
	}

	int timeout_ms = 3000;
	if (!_inp_read_timeout(args, 100, 30000, 3000, timeout_ms, error)) {
		return error;
	}

	ToolOutcome dry_error;
	const int dry_state = _resolve_dry_run(p_ctx, dry_error);
	if (dry_state < 0) {
		return dry_error;
	}
	const bool dry = dry_state == 1;

	_InpSurface surface;
	if (!_inp_resolve_surface(p_ctx, false, props, surface, error)) {
		return error;
	}

	Vector2 from_local;
	if (!_inp_to_local(surface, from, viewport_space, "from", from_local, error)) {
		return error;
	}
	Vector2 to_local;
	if (!_inp_to_local(surface, to, viewport_space, "to", to_local, error)) {
		return error;
	}

	_InpMods mods;
	mods.shift = additive; // 引擎用 shift 表示"追加到现有选中集"

	// 框选必须真的移动若干步：CanvasItemManipulator 与 3D 视口都会把"位移低于阈值"的
	// 按下-抬起对当成点击（canvas_item_manipulator.cpp:1297 的 DRAG_THRESHOLD），
	// 只发 press+release 会退化成"点了一下空白处"，即清空选中集。
	const int steps = 4;
	Array plan;
	plan.push_back(_inp_plan_button(String("left"), true, from_local, from_local + surface.global_rect.position, false, mods));
	Vector2 previous = from_local;
	for (int i = 1; i <= steps; i++) {
		const real_t t = real_t(i) / real_t(steps);
		const Vector2 current = from_local.lerp(to_local, t);
		plan.push_back(_inp_plan_motion(current, current + surface.global_rect.position, current - previous, true, mods));
		previous = current;
	}
	plan.push_back(_inp_plan_button(String("left"), false, to_local, to_local + surface.global_rect.position, false, mods));

	Dictionary result;
	result["timeout_ms"] = timeout_ms;
	result["steps"] = steps;
	result["dry_run"] = dry;

	Dictionary delivered;
	delivered["target"] = surface.is_3d ? String("3d_viewport") : String("2d_viewport");
	if (surface.is_3d) {
		delivered["viewport_index"] = surface.viewport_index;
	}
	delivered["from"] = _inp_space_point(from, viewport_space);
	delivered["to"] = _inp_space_point(to, viewport_space);
	delivered["additive"] = additive;
	result["delivered_to"] = delivered;

	Array warnings;
	const real_t box_w = Math::abs(to_local.x - from_local.x);
	const real_t box_h = Math::abs(to_local.y - from_local.y);
	if (box_w < 1.0f || box_h < 1.0f) {
		warnings.push_back(String::utf8("框选矩形宽或高小于 1 像素：引擎会把它当点击而不是框选，选中集可能被清空或只选中最上面那个物体。"));
	}

	if (dry) {
		result["handled"] = false;
		result["would_affect"] = String("unknown");
		result["events"] = plan;
		result["events_injected"] = 0;
		result["selected"] = Array();
		result["added"] = Array();
		result["removed"] = Array();
		result["applied"] = false;
		warnings.push_back(String::utf8("dry_run：以上事件序列没有被注入，选中集没有变化。"));
		result["warnings"] = warnings;
		result["selection_before"] = _selection_snapshot(p_ctx, false, false);
		result["selection_after"] = _selection_snapshot(p_ctx, false, false);
		if (surface.is_3d) {
			result["camera_before"] = _camera3d_to_dict(surface.viewport_index);
			result["camera_after"] = _camera3d_to_dict(surface.viewport_index);
		}
		result["snapshot_after"] = _snapshot_after(p_ctx);
		return ToolOutcome::success(result);
	}

	HashSet<String> selection_before;
	_inp_selected_paths(selection_before);

	_InpPairGuard guard;
	int injected = 0;
	guard.hold(surface.control, plan[plan.size() - 1]);
	_inp_emit(surface.control, plan[0]);
	injected++;
	for (int i = 1; i < plan.size(); i++) {
		if (_inp_emit(surface.control, plan[i])) {
			injected++;
		}
	}
	guard.release_now();

	HashSet<String> selection_after;
	_inp_selected_paths(selection_after);
	Array added;
	Array removed;
	Dictionary selection_diff = _inp_diff_selection(selection_before, selection_after, added, removed);
	const bool changed = !added.is_empty() || !removed.is_empty();

	if (!changed) {
		warnings.push_back(String::utf8("框选事件已注入，但选中集没有变化：要么框里确实没有可选对象，要么视口没有真实焦点（headless 常见）。先用 editor_ui.snapshot 确认框内有什么，再决定要不要换矩形重试。"));
	}
	if (additive && !added.is_empty() && (selection_after.size() < selection_before.size() + added.size() - removed.size())) {
		// 只是保守提示：additive 下"增了又减了"通常说明引擎按替换处理了。
		warnings.push_back(String::utf8("additive=true 但同时有节点被移出选中集，编辑器可能没把这次框选当成追加（shift 未生效）。"));
	}

	result["events_injected"] = injected;
	result["handled"] = changed;
	result["selected"] = _inp_sorted_array(selection_after);
	result["added"] = added;
	result["removed"] = removed;
	result["applied"] = changed;
	result["selection_before"] = _selection_snapshot(p_ctx, false, false);
	result["selection_after"] = _selection_snapshot(p_ctx, false, false);
	result["selection"] = selection_diff;
	result["warnings"] = warnings;
	result["snapshot_after"] = _snapshot_after(p_ctx);
	return ToolOutcome::success(result);
}

#else // TOOLS_ENABLED

// 非编辑器构建（导出模板/运行时）里没有 EditorNode、CanvasItemEditor 这些类，
// 视口注入也就没有意义。四个工具保留空实现，保证工具表在任何构建下都能链接，
// 调用方拿到的是明确的 Unsupported 而不是链接错误。
ToolOutcome _tool_viewport_click_at(ToolContext &p_ctx) {
	(void)p_ctx;
	return ToolOutcome::failure(rpc::ErrorCode::Unsupported, String::utf8("非编辑器构建不支持界面注入"));
}

ToolOutcome _tool_viewport_drag(ToolContext &p_ctx) {
	(void)p_ctx;
	return ToolOutcome::failure(rpc::ErrorCode::Unsupported, String::utf8("非编辑器构建不支持界面注入"));
}

ToolOutcome _tool_viewport_gizmo_drag(ToolContext &p_ctx) {
	(void)p_ctx;
	return ToolOutcome::failure(rpc::ErrorCode::Unsupported, String::utf8("非编辑器构建不支持界面注入"));
}

ToolOutcome _tool_viewport_box_select(ToolContext &p_ctx) {
	(void)p_ctx;
	return ToolOutcome::failure(rpc::ErrorCode::Unsupported, String::utf8("非编辑器构建不支持界面注入"));
}

#endif // TOOLS_ENABLED

} // namespace editor_ui_detail
} // namespace agenthost