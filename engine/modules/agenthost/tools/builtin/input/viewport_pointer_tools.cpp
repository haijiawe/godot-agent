/**************************************************************************/
/*  viewport_pointer_tools.cpp                                            */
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

// viewport_pointer_tools.cpp
// L3 输入注入工具（指针类）：viewport.click_at 与 viewport.drag。
// 共享 helper 在 input_internal.h；gizmo 类（gizmo_drag / box_select）在 viewport_gizmo_tools.cpp。
//
// 为什么按"指针"与"gizmo"而不是一个工具一个文件拆：这两类的失败方式不同——指针类的风险是
// 点到别的地方或留下悬挂按下态，gizmo 类的风险是手柄判错、把节点拖进墙里；两类各自需要
// 不同的"执行前预检"，放在一起反而比拆开更难 review。

#include "tools/builtin/input/input_internal.h"

namespace agenthost {
namespace editor_ui_detail {

#ifdef TOOLS_ENABLED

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
	if (_inp_emit(surface.control, plan[0])) {
		injected++;
	}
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
	if (!_inp_check_injected(injected, plan.size(), error)) {
		return error;
	}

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
	if (_inp_emit(surface.control, plan[0])) {
		injected++;
	}
	for (int i = 1; i < plan.size(); i++) {
		if (_inp_emit(surface.control, plan[i])) {
			injected++;
		}
	}
	guard.release_now();
	if (!_inp_check_injected(injected, plan.size(), error)) {
		return error;
	}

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

#else // TOOLS_ENABLED

// 非编辑器构建（导出模板/运行时）里没有 EditorNode、Node3DEditorViewport 这些类，
// 视口注入也就没有意义。工具保留空实现，保证工具表在任何构建下都能链接，
// 调用方拿到的是明确的 Unsupported 而不是链接错误。
ToolOutcome _tool_viewport_click_at(ToolContext &p_ctx) {
	(void)p_ctx;
	return ToolOutcome::failure(rpc::ErrorCode::Unsupported, String::utf8("非编辑器构建不支持界面注入"));
}

ToolOutcome _tool_viewport_drag(ToolContext &p_ctx) {
	(void)p_ctx;
	return ToolOutcome::failure(rpc::ErrorCode::Unsupported, String::utf8("非编辑器构建不支持界面注入"));
}

#endif // TOOLS_ENABLED

} // namespace editor_ui_detail
} // namespace agenthost
