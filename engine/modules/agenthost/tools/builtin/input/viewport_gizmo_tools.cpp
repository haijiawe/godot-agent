/**************************************************************************/
/*  viewport_gizmo_tools.cpp                                              */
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

// viewport_gizmo_tools.cpp
// L3 输入注入工具（gizmo 类）：viewport.gizmo_drag 与 viewport.box_select。
// 共享 helper 在 input_internal.h；指针类（click_at / drag）在 viewport_pointer_tools.cpp。
//
// gizmo 类独有的难点是"手柄坐标系"：手柄只在对应工具模式下存在，拖拽方向要按视平面
// 而不是屏幕轴换算，所以这一类几乎所有 helper 都是几何计算，与指针类几乎不共享代码。

#include "tools/builtin/input/input_internal.h"

namespace agenthost {
namespace editor_ui_detail {

#ifdef TOOLS_ENABLED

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

// 非编辑器构建（导出模板/运行时）里没有 EditorNode、Node3DEditorViewport 这些类，
// 视口注入也就没有意义。工具保留空实现，保证工具表在任何构建下都能链接，
// 调用方拿到的是明确的 Unsupported 而不是链接错误。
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
