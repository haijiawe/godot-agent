/**************************************************************************/
/*  editor_ui_tools.cpp                                                   */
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
// editor_ui_view_tools.cpp
// T2 写工具（视口与命令）：tool_mode.set / snap.set / viewport.camera.set / viewport.focus_selection / viewport.zoom / command.run
// helper 与工具声明在 editor_ui_internal.h；工具表与注册在 editor_ui_tools.cpp。

#include "tools/builtin/editor_ui_internal.h"

namespace agenthost {
namespace editor_ui_detail {

#ifdef TOOLS_ENABLED

ToolOutcome _tool_tool_mode_set(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	String name;
	if (!_read_string(args["name"], name)) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("name 必须是字符串"),
				_err("name", "name 取 select/move/rotate/scale/transform/ruler（3D），或 select/move/rotate/scale（2D）"));
	}
	name = name.to_lower();

	String space = _current_screen_key();
	bool has_viewport_index = false;
	int viewport_index = 0;
	if (args.has("filter")) {
		const Dictionary filter = args["filter"];
		static const char *const allowed[] = { "space", "viewport_index" };
		String bad;
		if (!_check_keys(filter, allowed, 2, bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("filter 不支持键 %s"), bad),
					_err_runtime("filter." + bad, "filter 只接受 {space: \"3d\"|\"2d\", viewport_index: int}"));
		}
		if (filter.has("space")) {
			if (!_read_string(filter["space"], space)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.space 必须是字符串"),
						_err("filter.space", "space 取 \"3d\" 或 \"2d\""));
			}
			space = space.to_lower();
		}
		if (filter.has("viewport_index")) {
			double vi = 0.0;
			if (!_read_number(filter["viewport_index"], vi)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.viewport_index 必须是数字"),
						_err("filter.viewport_index", "viewport_index 取 0..3"));
			}
			viewport_index = int(vi);
			has_viewport_index = true;
		}
	}

	ToolOutcome dry_error;
	const int dry_state = _resolve_dry_run(p_ctx, dry_error);
	if (dry_state < 0) {
		return dry_error;
	}
	const bool dry = dry_state == 1;
	Array warnings;
	String previous;
	bool applied = false;

	if (space == "3d") {
		Node3DEditor *editor = _editor_3d();
		if (editor == nullptr) {
			return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
					String::utf8("3D 编辑器还没创建（当前可能不在 3D 主屏幕）。"),
					_err("filter.space", "先用 editor_ui.main_screen.switch 切到 \"3D\"，再调用本工具"));
		}
		previous = _tool_mode_name(editor->get_tool_mode());

		// 命令键按契约里的名字映射。lock/unlock/group/ungroup/list_select 只有
		// ToolMode 枚举、没有独立的 ED_SHORTCUT（node_3d_editor_plugin.cpp 的
		// 快捷键表里没有它们），所以没有可执行的命令入口。
		String command;
		if (name == "select") {
			command = "spatial_editor/tool_select";
		} else if (name == "move") {
			command = "spatial_editor/tool_move";
		} else if (name == "rotate") {
			command = "spatial_editor/tool_rotate";
		} else if (name == "scale") {
			command = "spatial_editor/tool_scale";
		} else if (name == "transform") {
			command = "spatial_editor/tool_transform";
		} else if (name == "ruler") {
			command = "spatial_editor/measure";
		} else if (name == "list_select" || name == "lock" || name == "unlock" || name == "group" || name == "ungroup") {
			Dictionary data;
			data["supported"] = [] {
				Array a;
				a.push_back("select");
				a.push_back("move");
				a.push_back("rotate");
				a.push_back("scale");
				a.push_back("transform");
				a.push_back("ruler");
				return a;
			}();
			data["fix"] = String::utf8("3D 上这几个模式没有独立快捷键命令，也没有公开 setter；用 supported 里的值，或让用户手动切换");
			return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
					vformat(String::utf8("3D 不支持通过工具切换到 %s"), name), data);
		} else {
			Dictionary data;
			data["supported"] = [] {
				Array a;
				a.push_back("select");
				a.push_back("move");
				a.push_back("rotate");
				a.push_back("scale");
				a.push_back("transform");
				a.push_back("ruler");
				return a;
			}();
			data["fix"] = String::utf8("name 从 supported 里取一个");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("未知的工具模式：%s"), name), data);
		}

		if (has_viewport_index) {
			// 3D 的工具模式是编辑器级的（不是逐视口），指定视口只能用于
			// 把焦点放过去，否则会给人"我只改了这个视口"的错觉。
			Node3DEditorViewport *vp = _viewport3d(viewport_index);
			if (vp == nullptr) {
				return ToolOutcome::failure(rpc::ErrorCode::NotFound,
						vformat(String::utf8("3D 视口 %d 不存在"), viewport_index),
						_err("filter.viewport_index", "viewport_index 取 0..3"));
			}
			warnings.push_back(String::utf8("3D 工具模式是编辑器级状态，viewport_index 只用于校验视口存在"));
		}

		if (dry) {
			Dictionary result;
			result["space"] = "3d";
			result["previous"] = previous;
			// dry_run 时 current 是"将会变成什么"，不是当前值。
			result["current"] = name;
			result["applied"] = false;
			result["dry_run"] = true;
			if (!warnings.is_empty()) {
				result["warnings"] = warnings;
			}
			return ToolOutcome::success(result);
		}

		if (!_run_action(command)) {
			Dictionary data;
			data["command"] = command;
			data["fix"] = String::utf8("这个键既不在命令面板里，EditorSettings 里也没有同名快捷键：该构建可能没编入 3D 编辑器插件");
			return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
					vformat(String::utf8("命令 %s 不可用"), command), data);
		}
		applied = true;
		// current 读真实状态而不是回显请求值：命令层执行失败时返回值仍会变，
		// 但 get_tool_mode() 不会——这是唯一能验证"真的切了"的信号。
		const String actual = _tool_mode_name(editor->get_tool_mode());
		Dictionary result;
		result["space"] = "3d";
		result["previous"] = previous;
		result["current"] = actual;
		result["applied"] = applied && actual == name;
		if (actual != name) {
			warnings.push_back(vformat(String::utf8("请求 %s，但实际模式是 %s"), name, actual));
		}
		if (!warnings.is_empty()) {
			result["warnings"] = warnings;
		}
		return ToolOutcome::success(result);
	}

	if (space == "2d") {
		CanvasItemEditor *editor = CanvasItemEditor::get_singleton();
		if (editor == nullptr) {
			return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
					String::utf8("2D 编辑器还没创建（当前可能不在 2D 主屏幕）。"),
					_err("filter.space", "先用 editor_ui.main_screen.switch 切到 \"2D\""));
		}
		previous = _tool_mode2d_name(editor->get_current_tool());

		CanvasItemManipulator::Tool tool = CanvasItemManipulator::TOOL_MAX;
		if (name == "select") {
			tool = CanvasItemManipulator::TOOL_SELECT;
		} else if (name == "move") {
			tool = CanvasItemManipulator::TOOL_MOVE;
		} else if (name == "rotate") {
			tool = CanvasItemManipulator::TOOL_ROTATE;
		} else if (name == "scale") {
			tool = CanvasItemManipulator::TOOL_SCALE;
		} else {
			Dictionary data;
			data["supported"] = [] {
				Array a;
				a.push_back("select");
				a.push_back("move");
				a.push_back("rotate");
				a.push_back("scale");
				return a;
			}();
			data["fix"] = String::utf8("2D 上 name 从 supported 里取一个");
			return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
					vformat(String::utf8("2D 不支持工具模式 %s"), name), data);
		}

		if (!dry) {
			editor->set_current_tool(tool);
		}
		const String actual = _tool_mode2d_name(editor->get_current_tool());
		Dictionary result;
		result["space"] = "2d";
		result["previous"] = previous;
		result["current"] = dry ? name : actual;
		result["applied"] = !dry && actual == name;
		if (dry) {
			result["dry_run"] = true;
		}
		if (!warnings.is_empty()) {
			result["warnings"] = warnings;
		}
		return ToolOutcome::success(result);
	}

	Dictionary data;
	data["space"] = space;
	data["fix"] = String::utf8("本工具只在 \"2D\"/\"3D\" 主屏幕下有意义；先用 main_screen.switch 切过去");
	return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
			vformat(String::utf8("当前主屏幕（%s）没有工具模式"), space), data);
}

// ---------------------------------------------------------------------------
// T2：editor_ui.snap.set
// ---------------------------------------------------------------------------
ToolOutcome _tool_snap_set(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	if (!args.has("properties")) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("properties 是必填的"),
				_err("properties", "properties 取 {enabled: bool, translate: float, rotate: float, scale: float, local_coords: bool, grid: bool} 的任意组合"));
	}
	const Dictionary props = args["properties"];
	if (props.is_empty()) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("properties 不能是空对象"),
				_err("properties", "至少给一项，例如 {\"enabled\": true} 或 {\"translate\": 0.5}"));
	}
	static const char *const allowed[] = { "enabled", "translate", "rotate", "scale", "vertex", "local_coords", "grid" };
	String bad;
	if (!_check_keys(props, allowed, 7, bad)) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("properties 不支持键 %s"), bad),
				_err_runtime("properties." + bad, "properties 只接受 enabled/translate/rotate/scale/vertex/local_coords/grid"));
	}

	String space = _current_screen_key();
	if (args.has("filter")) {
		const Dictionary filter = args["filter"];
		static const char *const f_allowed[] = { "space" };
		String f_bad;
		if (!_check_keys(filter, f_allowed, 1, f_bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("filter 不支持键 %s"), f_bad),
					_err_runtime("filter." + f_bad, "filter 只接受 {space: \"3d\"|\"2d\"}"));
		}
		if (filter.has("space")) {
			if (!_read_string(filter["space"], space)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.space 必须是字符串"),
						_err("filter.space", "space 取 \"3d\" 或 \"2d\""));
			}
			space = space.to_lower();
		}
	}

	if (space != "3d") {
		Dictionary data;
		data["space"] = space;
		data["fix"] = String::utf8("吸附在 2D 侧是 canvas_item_editor 的私有状态，没有公开 get/set；只支持 \"3d\"");
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("2D 侧不支持通过工具设置吸附"), data);
	}

	Node3DEditor *editor = _editor_3d();
	if (editor == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("3D 编辑器还没创建。先切到 \"3D\" 主屏幕。"),
				_err("filter.space", "先用 editor_ui.main_screen.switch 切到 \"3D\""));
	}

	ToolOutcome dry_error;
	const int dry_state = _resolve_dry_run(p_ctx, dry_error);
	if (dry_state < 0) {
		return dry_error;
	}
	const bool dry = dry_state == 1;
	Array warnings;

	// 读-改-写整份 state：Node3DEditor::set_state 是按字典里出现的键逐项回写
	// 的（node_3d_editor_plugin.cpp:434-489），所以只放要改的键。
	Dictionary patch;
	// grid 走命令而不是 patch（set_state 不回写 show_grid），所以它是否"生效"
	// 要单独记账，否则只改 grid 时 applied 会说 false 而网格其实变了。
	bool grid_requested = false;
	bool grid_would_change = false;
	bool requested_grid_value = false;
	const Dictionary current_state = editor->get_state();

	if (props.has("enabled")) {
		bool v = false;
		if (!_read_bool(props["enabled"], v)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("properties.enabled 必须是布尔值"),
					_err("properties.enabled", "enabled 取 true/false"));
		}
		patch["snap_enabled"] = v;
	}
	if (props.has("translate")) {
		double v = 0.0;
		if (!_read_number(props["translate"], v) || v <= 0.0) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("properties.translate 必须是正数（米）"),
					_err("properties.translate", "例如 0.5 表示平移吸附 0.5 米"));
		}
		patch["translate_snap"] = real_t(v);
	}
	if (props.has("rotate")) {
		double v = 0.0;
		if (!_read_number(props["rotate"], v) || v <= 0.0) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("properties.rotate 必须是正数（度）"),
					_err("properties.rotate", "例如 15 表示旋转吸附 15 度"));
		}
		patch["rotate_snap"] = real_t(v);
	}
	if (props.has("scale")) {
		double v = 0.0;
		if (!_read_number(props["scale"], v) || v <= 0.0) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("properties.scale 必须是正数"),
					_err("properties.scale", "例如 0.1 表示缩放吸附步长 0.1"));
		}
		patch["scale_snap"] = real_t(v);
	}
	if (props.has("local_coords")) {
		bool v = false;
		if (!_read_bool(props["local_coords"], v)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("properties.local_coords 必须是布尔值"),
					_err("properties.local_coords", "local_coords 取 true/false"));
		}
		patch["local_coords"] = v;
	}
	if (props.has("vertex")) {
		bool v = false;
		if (!_read_bool(props["vertex"], v)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("properties.vertex 必须是布尔值"),
					_err("properties.vertex", "vertex 取 true/false"));
		}
		// 顶点吸附没有公开的开关入口：ToolOptions 里没有它
		// （node_3d_editor_plugin.h:87-93），状态字典里也只有 origin_mode /
		// use_collision 两个子项，没有"是否启用"。
		warnings.push_back(String::utf8("顶点吸附没有公开的开关 API（只有 spatial_editor/vertex_snap 快捷键），已忽略 vertex"));
	}
	if (props.has("grid")) {
		bool v = false;
		if (!_read_bool(props["grid"], v)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("properties.grid 必须是布尔值"),
					_err("properties.grid", "grid 取 true/false"));
		}
		// 网格开关在状态字典里可读（show_grid）但 set_state 不回写它
		// （node_3d_editor_plugin.cpp:434-489 没有 show_grid 分支），只能走命令。
		const bool current_grid = bool(current_state.get("show_grid", false));
		if (current_grid != v) {
			grid_requested = true;
			requested_grid_value = v;
			if (dry) {
				grid_would_change = true;
				warnings.push_back(String::utf8("dry_run：将会执行命令 spatial_editor/view_grid"));
			} else if (!_run_action("spatial_editor/view_grid")) {
				warnings.push_back(String::utf8("命令 spatial_editor/view_grid 不可用，网格未改变"));
			}
			// 命令成功也只说明"事件发出去了"，是否生效由下面的真实状态比对判定。
		}
	}

	if (!dry && !patch.is_empty()) {
		editor->set_state(patch);
	}

	// dry_run 时 after 必须是"应用 patch 之后的样子"，而不是当前值。
	// 预演的价值在于让调用方看到将会变成什么（docs/06 §3.3.3）；
	// 回当前值等于没预演，调用方会以为"改了也没变化"。
	Dictionary after;
	if (dry) {
		after = current_state.duplicate();
		for (const KeyValue<Variant, Variant> &kv : patch) {
			after[kv.key] = kv.value;
		}
	} else {
		after = editor->get_state();
	}

	Dictionary result;
	result["enabled"] = after.get("snap_enabled", false);
	result["translate"] = after.get("translate_snap", 0.0);
	result["rotate"] = after.get("rotate_snap", 0.0);
	result["scale"] = after.get("scale_snap", 0.0);
	result["local_coords"] = after.get("local_coords", false);
	result["grid"] = after.get("show_grid", false);
	result["vertex"] = after.get("vertex_snap_use_collision", false);

	// applied 的语义是"真实状态现在就是请求的样子"，不是"我执行过代码"。
	// 逐项把 patch 里的值跟真实状态比对：任一项不匹配就不能说成功。
	// （曾经这里只特判了 snap_enabled、其它键无条件置 true，于是只改 grid 时
	//  回 applied:false 而网格其实变了、改 translate 时又不校验是否真生效。）
	// grid 走命令，不经过 patch，所以它单独用 "命令后再读真实状态" 判定。
	bool applied = false;
	if (!dry) {
		bool patch_ok = false;
		if (!patch.is_empty()) {
			patch_ok = true;
			for (const KeyValue<Variant, Variant> &kv : patch) {
				const Variant cur = after.get(kv.key, Variant());
				bool same = false;
				if (cur.get_type() == Variant::FLOAT && kv.value.get_type() == Variant::FLOAT) {
					same = Math::is_equal_approx(double(cur), double(kv.value));
				} else if (cur.get_type() == Variant::FLOAT && kv.value.get_type() == Variant::INT) {
					same = Math::is_equal_approx(double(cur), double(int64_t(kv.value)));
				} else if (cur.get_type() == Variant::INT && kv.value.get_type() == Variant::FLOAT) {
					same = Math::is_equal_approx(double(int64_t(cur)), double(kv.value));
				} else {
					same = (cur.get_type() == kv.value.get_type()) && (cur == kv.value);
				}
				if (!same) {
					patch_ok = false;
					warnings.push_back(vformat(String::utf8("设置 %s 没有生效：期望 %s，实际 %s"),
							String(kv.key), String(Variant(kv.value)), String(cur)));
					break;
				}
			}
		}
		applied = patch_ok;
		// grid 走命令，命令"发出去了"不等于"生效了"：必须再读真实状态。
		// （实测过：命令返回 true 但 show_grid 没变——把命令的返回值当成
		//  生效会让我们对 agent 撒谎。）
		if (grid_requested) {
			const bool now = bool(after.get("show_grid", false));
			if (now == requested_grid_value) {
				applied = true;
			} else {
				warnings.push_back(vformat(String::utf8("网格没有变成 %s（命令已发出但状态未变，可能是 headless 下网格不参与构建）"),
						requested_grid_value ? "true" : "false"));
			}
		}
	}
	result["applied"] = applied;
	if (dry) {
		result["dry_run"] = true;
		// 预演专用：告诉调用方"真执行的话会改动什么"。
		if (!patch.is_empty() || grid_would_change) {
			result["would_apply"] = true;
		}
	}
	if (!warnings.is_empty()) {
		result["warnings"] = warnings;
	}
	result["snapshot_after"] = _snapshot_after(p_ctx);
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// T1：editor_ui.viewport.camera.get
// ---------------------------------------------------------------------------

ToolOutcome _tool_camera_set(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	if (!args.has("properties")) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("properties 是必填的"),
				_err("properties", "properties 取 {position: [x,y,z], x_rotation: 度, y_rotation: 度, distance: 米, orthogonal: bool}"));
	}
	const Dictionary props = args["properties"];
	if (props.is_empty()) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("properties 不能是空对象"),
				_err("properties", "至少给一项，例如 {\"distance\": 10}"));
	}
	static const char *const allowed[] = { "position", "x_rotation", "y_rotation", "distance", "orthogonal", "fov", "zoom" };
	String bad;
	if (!_check_keys(props, allowed, 7, bad)) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("properties 不支持键 %s"), bad),
				_err_runtime("properties." + bad, "properties 只接受 position/x_rotation/y_rotation/distance/orthogonal/fov/zoom"));
	}

	String space = _current_screen_key();
	int index = 0;
	if (args.has("filter")) {
		const Dictionary filter = args["filter"];
		static const char *const f_allowed[] = { "space", "viewport_index" };
		String f_bad;
		if (!_check_keys(filter, f_allowed, 2, f_bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("filter 不支持键 %s"), f_bad),
					_err_runtime("filter." + f_bad, "filter 只接受 {space: \"3d\"|\"2d\", viewport_index: int}"));
		}
		if (filter.has("space")) {
			if (!_read_string(filter["space"], space)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.space 必须是字符串"),
						_err("filter.space", "space 取 \"3d\" 或 \"2d\""));
			}
			space = space.to_lower();
		}
		if (filter.has("viewport_index")) {
			double vi = 0.0;
			if (!_read_number(filter["viewport_index"], vi)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.viewport_index 必须是数字"),
						_err("filter.viewport_index", "viewport_index 取 0..3"));
			}
			index = int(vi);
		}
	}

	ToolOutcome dry_error;
	const int dry_state = _resolve_dry_run(p_ctx, dry_error);
	if (dry_state < 0) {
		return dry_error;
	}
	const bool dry = dry_state == 1;
	Array warnings;

	if (space == "2d" || props.has("zoom")) {
		if (props.has("zoom") && space != "3d") {
			Dictionary data;
			data["fix"] = String::utf8("2D 的 zoom 没有公开 setter（canvas_item_editor_plugin.h:419 是 private _update_zoom）；2D 视口只能用 editor_ui.viewport.focus_selection");
			return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
					String::utf8("2D 侧无法设置 zoom"), data);
		}
		if (space == "2d") {
			Dictionary data;
			data["fix"] = String::utf8("2D 的 view_offset / zoom 都没有公开 setter。能改 2D 视角的只有 focus_selection");
			return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
					String::utf8("2D 侧无法设置相机"), data);
		}
	}

	Node3DEditorViewport *vp = _viewport3d(index);
	if (vp == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("3D 视口 %d 不存在"), index),
				_err("filter.viewport_index", "viewport_index 取 0..3；省略 = 0"));
	}

	const Dictionary before = _camera3d_to_dict(index);

	Dictionary patch;
	if (props.has("position")) {
		Vector3 v;
		if (!_read_v3(props["position"], v)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("position 必须是 [x,y,z] 或 {x,y,z}"),
					_err("properties.position", "例如 [0, 2, 5]（世界坐标，表示相机聚焦点，不是眼睛位置）"));
		}
		patch["position"] = v;
	}
	if (props.has("x_rotation")) {
		double v = 0.0;
		if (!_read_number(props["x_rotation"], v)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("x_rotation 必须是数字（度）"),
					_err("properties.x_rotation", "例如 -30 表示向下俯视 30 度"));
		}
		patch["x_rotation"] = real_t(v);
	}
	if (props.has("y_rotation")) {
		double v = 0.0;
		if (!_read_number(props["y_rotation"], v)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("y_rotation 必须是数字（度）"),
					_err("properties.y_rotation", "例如 45 表示绕 Y 轴转 45 度"));
		}
		patch["y_rotation"] = real_t(v);
	}
	if (props.has("distance")) {
		double v = 0.0;
		if (!_read_number(props["distance"], v) || v <= 0.0) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("distance 必须是正数（米）"),
					_err("properties.distance", "例如 10 表示相机离聚焦点 10 米"));
		}
		patch["distance"] = real_t(v);
	}
	if (props.has("orthogonal")) {
		bool v = false;
		if (!_read_bool(props["orthogonal"], v)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("orthogonal 必须是布尔值"),
					_err("properties.orthogonal", "orthogonal 取 true（正交）/ false（透视）"));
		}
		patch["orthogonal"] = v;
	}
	if (props.has("fov")) {
		// fov 是编辑器级状态（Node3DEditor::get_state 的 fov），不在
		// Node3DEditorViewport::set_state 的接受键里（node_3d_editor_viewport.cpp:5170+）。
		double v = 0.0;
		if (!_read_number(props["fov"], v) || v <= 0.0 || v >= 180.0) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("fov 必须是 (0, 180) 之间的数字"),
					_err("properties.fov", "例如 70"));
		}
		warnings.push_back(String::utf8("fov 是编辑器级状态，视口 set_state 不写它；请用命令 spatial_editor/decrease_fov / increase_fov / reset_fov"));
	}

	if (!dry && !patch.is_empty()) {
		vp->set_state(patch);
	}

	const Dictionary after = dry ? before : _camera3d_to_dict(index);
	Dictionary result;
	result["before"] = before;
	result["after"] = after;
	result["applied"] = !dry && !patch.is_empty() && before != after;
	if (dry) {
		result["dry_run"] = true;
	}
	if (!warnings.is_empty()) {
		result["warnings"] = warnings;
	}
	result["snapshot_after"] = _snapshot_after(p_ctx);
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// T2：editor_ui.viewport.focus_selection
// ---------------------------------------------------------------------------
ToolOutcome _tool_focus_selection(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	String space = _current_screen_key();
	String mode = "selection";
	int index = 0;
	if (args.has("filter")) {
		const Dictionary filter = args["filter"];
		static const char *const allowed[] = { "space", "viewport_index", "mode" };
		String bad;
		if (!_check_keys(filter, allowed, 3, bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("filter 不支持键 %s"), bad),
					_err_runtime("filter." + bad, "filter 只接受 {space: \"3d\"|\"2d\", viewport_index: int, mode: \"selection\"|\"aabb\"|\"origin\"}"));
		}
		if (filter.has("space")) {
			if (!_read_string(filter["space"], space)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.space 必须是字符串"),
						_err("filter.space", "space 取 \"3d\" 或 \"2d\""));
			}
			space = space.to_lower();
		}
		if (filter.has("viewport_index")) {
			double vi = 0.0;
			if (!_read_number(filter["viewport_index"], vi)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.viewport_index 必须是数字"),
						_err("filter.viewport_index", "viewport_index 取 0..3"));
			}
			index = int(vi);
		}
		if (filter.has("mode")) {
			if (!_read_string(filter["mode"], mode)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.mode 必须是字符串"),
						_err("filter.mode", "mode 取 \"selection\" / \"aabb\" / \"origin\""));
			}
			if (mode != "selection" && mode != "aabb" && mode != "origin") {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						vformat(String::utf8("未知的 mode：%s"), mode),
						_err("filter.mode", "mode 取 \"selection\" / \"aabb\" / \"origin\""));
			}
		}
	}

	if (space == "2d") {
		Dictionary data;
		data["fix"] = String::utf8("2D 侧没有公开的 focus API；2D 视口请让用户手动按 F，或改用 editor_ui.command.run(\"canvas_item_editor/focus_selection\") 若存在");
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("2D 侧不支持通过工具聚焦"), data);
	}

	ToolOutcome dry_error;
	const int dry_state = _resolve_dry_run(p_ctx, dry_error);
	if (dry_state < 0) {
		return dry_error;
	}
	const bool dry = dry_state == 1;
	Array warnings;

	EditorSelection *sel = _selection();
	int selected_count = 0;
	AABB merged;
	bool has_aabb = false;
	if (sel != nullptr) {
		for (Node *node : sel->get_full_selected_node_list()) {
			if (node == nullptr) {
				continue;
			}
			selected_count++;
			if (VisualInstance3D *vi = Object::cast_to<VisualInstance3D>(node)) {
				const AABB box = vi->get_global_transform().xform(vi->get_aabb());
				if (!has_aabb) {
					merged = box;
					has_aabb = true;
				} else {
					merged = merged.merge(box);
				}
			}
		}
	}

	if (mode == "selection" && selected_count == 0) {
		// 静默对准原点是最坏的失败方式：agent 会以为"聚焦成功但场景里什么都没有"。
		Dictionary data;
		data["fix"] = String::utf8("先用 editor_ui.selection.set 或 selection.add 选中节点；mode=\"origin\" 可以显式对准世界原点");
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("当前没有选中任何节点，无法聚焦选中项"), data);
	}

	Dictionary result;
	result["viewport_index"] = index;
	result["target_aabb"] = has_aabb ? Variant(_aabb_to_dict(merged)) : Variant();

	if (dry) {
		result["focused"] = false;
		result["dry_run"] = true;
		result["camera_after"] = _camera3d_to_dict(index);
		return ToolOutcome::success(result);
	}

	if (_editor_3d() == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("3D 编辑器还没创建。先切到 \"3D\" 主屏幕。"),
				_err("filter.space", "先用 editor_ui.main_screen.switch 切到 \"3D\""));
	}

	String command;
	if (mode == "selection") {
		command = "spatial_editor/focus_selection";
	} else if (mode == "aabb") {
		command = "spatial_editor/focus_aabb";
	} else {
		command = "spatial_editor/focus_origin";
	}

	bool focused = _run_action(command);
	if (!focused) {
		// 命令不可用时的退路：视口自己有公开的 focus_selection()。
		Node3DEditorViewport *vp = _viewport3d(index);
		if (vp != nullptr && mode == "selection") {
			vp->focus_selection();
			focused = true;
			warnings.push_back(String::utf8("命令面板里没有 focus_selection，已直接调用 Node3DEditorViewport::focus_selection()"));
		} else {
			Dictionary data;
			data["command"] = command;
			data["fix"] = String::utf8("命令不可用时只有 mode=\"selection\" 有直接 API 退路");
			return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
					vformat(String::utf8("命令 %s 不可用"), command), data);
		}
	}

	result["focused"] = focused;
	result["camera_after"] = _camera3d_to_dict(index);
	if (!warnings.is_empty()) {
		result["warnings"] = warnings;
	}
	result["snapshot_after"] = _snapshot_after(p_ctx);
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// T2：editor_ui.viewport.zoom
// ---------------------------------------------------------------------------
ToolOutcome _tool_viewport_zoom(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	if (!args.has("properties")) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("properties 是必填的"),
				_err("properties", "properties 取 {factor: 1.2} 或 {delta: -2}（二选一），可加 viewport_index"));
	}
	const Dictionary props = args["properties"];
	static const char *const allowed[] = { "factor", "delta", "anchor", "viewport_index" };
	String bad;
	if (!_check_keys(props, allowed, 4, bad)) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("properties 不支持键 %s"), bad),
				_err_runtime("properties." + bad, "properties 只接受 {factor, delta, anchor, viewport_index}"));
	}
	if (!props.has("factor") && !props.has("delta")) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("factor 与 delta 至少给一个"),
				_err("properties", "放大 20% 用 {\"factor\": 1.2}；拉近 3 米用 {\"delta\": -3}"));
	}
	if (props.has("factor") && props.has("delta")) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("factor 与 delta 只能给一个"),
				_err("properties", "二选一：全量倍数用 factor，绝对增量用 delta"));
	}

	String space = _current_screen_key();
	int index = 0;
	if (args.has("filter")) {
		const Dictionary filter = args["filter"];
		static const char *const f_allowed[] = { "space", "viewport_index" };
		String f_bad;
		if (!_check_keys(filter, f_allowed, 2, f_bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("filter 不支持键 %s"), f_bad),
					_err_runtime("filter." + f_bad, "filter 只接受 {space: \"3d\"|\"2d\", viewport_index: int}"));
		}
		if (filter.has("space")) {
			if (!_read_string(filter["space"], space)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.space 必须是字符串"),
						_err("filter.space", "space 取 \"3d\" 或 \"2d\""));
			}
			space = space.to_lower();
		}
		if (filter.has("viewport_index")) {
			double vi = 0.0;
			if (!_read_number(filter["viewport_index"], vi)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.viewport_index 必须是数字"),
						_err("filter.viewport_index", "viewport_index 取 0..3"));
			}
			index = int(vi);
		}
	}
	if (props.has("viewport_index")) {
		double vi = 0.0;
		if (!_read_number(props["viewport_index"], vi)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("properties.viewport_index 必须是数字"),
					_err("properties.viewport_index", "viewport_index 取 0..3"));
		}
		index = int(vi);
	}

	if (space == "2d") {
		Dictionary data;
		data["fix"] = String::utf8("2D 的 zoom 是 CanvasItemEditor 的 private _update_zoom；只能让用户手动滚轮缩放");
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("2D 侧无法通过工具缩放视口"), data);
	}

	Node3DEditorViewport *vp = _viewport3d(index);
	if (vp == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("3D 视口 %d 不存在"), index),
				_err("filter.viewport_index", "viewport_index 取 0..3；省略 = 0"));
	}

	ToolOutcome dry_error;
	const int dry_state = _resolve_dry_run(p_ctx, dry_error);
	if (dry_state < 0) {
		return dry_error;
	}
	const bool dry = dry_state == 1;
	const Dictionary before = _camera3d_to_dict(index);
	const double before_distance = double(before.get("distance", 1.0f));

	// 3D 的"缩放"就是相机到聚焦点的距离。钳到 [0.05, 4000]：再小会穿过
	// 模型内部（近裁剪面），再大会飞出网格。
	constexpr double kMinDistance = 0.05;
	constexpr double kMaxDistance = 4000.0;

	double target_distance = before_distance;
	if (props.has("factor")) {
		double factor = 0.0;
		if (!_read_number(props["factor"], factor) || factor <= 0.0) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("factor 必须是正数"),
					_err("properties.factor", "放大 20% 用 1.2；缩小 20% 用 0.8"));
		}
		target_distance = before_distance / factor;
	} else {
		double delta = 0.0;
		if (!_read_number(props["delta"], delta)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("delta 必须是数字"),
					_err("properties.delta", "拉近（放大）用负数如 -3，拉远用正数如 3"));
		}
		target_distance = before_distance + delta;
	}

	bool clamped = false;
	if (target_distance < kMinDistance) {
		target_distance = kMinDistance;
		clamped = true;
	} else if (target_distance > kMaxDistance) {
		target_distance = kMaxDistance;
		clamped = true;
	}

	if (!dry) {
		Dictionary patch;
		patch["distance"] = real_t(target_distance);
		vp->set_state(patch);
	}

	Array warnings;
	if (props.has("anchor")) {
		warnings.push_back(String::utf8("anchor 未生效：3D 相机的缩放围绕聚焦点（position），不是围绕屏幕坐标"));
	}

	Dictionary result;
	result["before"] = before;
	result["after"] = dry ? before : _camera3d_to_dict(index);
	result["clamped"] = clamped;
	if (dry) {
		result["dry_run"] = true;
		result["would_be_distance"] = target_distance;
	}
	if (!warnings.is_empty()) {
		result["warnings"] = warnings;
	}
	result["snapshot_after"] = _snapshot_after(p_ctx);
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// T1：editor_ui.selection.get
// ---------------------------------------------------------------------------

ToolOutcome _tool_command_run(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	String key;
	if (!_read_string(args["name"], key)) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("name 必须是字符串"),
				_err("name", "name 是命令键，来自 editor_ui.command.list，例如 \"spatial_editor/focus_selection\""));
	}
	key = key.strip_edges();

	Array command_args;
	String expect_screen;
	if (args.has("properties")) {
		const Dictionary props = args["properties"];
		static const char *const allowed[] = { "args", "expect_screen" };
		String bad;
		if (!_check_keys(props, allowed, 2, bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("properties 不支持键 %s"), bad),
					_err_runtime("properties." + bad, "properties 只接受 {args: [...], expect_screen: \"3d\"|\"2d\"|\"script\"}"));
		}
		if (props.has("args")) {
			if (props["args"].get_type() != Variant::ARRAY) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("properties.args 必须是数组"),
						_err("properties.args", "args 取位置参数数组，例如 []；多数命令不收参数"));
			}
			command_args = props["args"];
		}
		if (props.has("expect_screen")) {
			if (!_read_string(props["expect_screen"], expect_screen)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("properties.expect_screen 必须是字符串"),
						_err("properties.expect_screen", "expect_screen 取 \"3d\"/\"2d\"/\"script\""));
			}
		}
	}

	if (!command_args.is_empty()) {
		// EditorCommandPalette::execute_command 内部是 callable.callp(nullptr, 0, ...)
		// （editor_command_palette.cpp:261），无法传参。假装能传会让 agent 以为
		// 参数生效了而实际被忽略——这是最坏的失败方式。
		Dictionary data;
		data["fix"] = String::utf8("命令面板的 callable 不支持参数（callp 传的是 0 个参数）。需要参数的动作请找对应的专用工具，例如相机移动用 viewport.camera.set");
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("命令面板不支持带参数执行"), data);
	}

	if (!_palette_has(key)) {
		Dictionary data;
		data["similar"] = _similar_commands(key, 8);
		data["fix"] = String::utf8("name 从 editor_ui.command.list 里原样取一个键（区分大小写）；或从 similar 里挑一个");
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("没有命令键 %s"), key), data);
	}

	// 风险分级：表优先（29 条真实命令键），表外走启发式兜底并标明来源。
	String risk_why;
	String risk_source;
	const UiRisk risk = _command_risk(key, risk_why, risk_source);

	bool allow_risk = false;
	if (args.has("allow_risk")) {
		if (!_read_bool(args["allow_risk"], allow_risk)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("allow_risk 必须是布尔值"),
					_err("allow_risk", "allow_risk 取 true/false"));
		}
	}

	// 拦截规则：
	//   destructive  → 必须走确认门（token）。ctx.confirmed 表示 dispatcher 已经
	//                  校验并消耗过一个绑定了本次参数的有效 token。allow_risk
	//                  在这里**不够**：它是调用方自己签的字，而 destructive 的
	//                  意思是"用户的工作可能没了"，那必须是用户签的字。
	//   opens_dialog → allow_risk=true 即可。它只是"会弹框"，弹出来还能再 cancel，
	//                  代价是打断对话而不是丢数据。
	// 注意 dry_run 时不拦：预演本来就不执行，拦住反而让 agent 无法先问风险。
	const bool blocked = !p_ctx.dry_run && !p_ctx.confirmed &&
			(risk == UiRisk::DESTRUCTIVE ||
					(risk == UiRisk::OPENS_DIALOG && !allow_risk));
	if (blocked) {
		Dictionary data;
		data["command"] = key;
		data["risk"] = String(_ui_risk_name(risk));
		data["risk_source"] = risk_source;
		data["risk_why"] = risk_why;
		if (risk == UiRisk::DESTRUCTIVE) {
			data["confirm_request"] = vformat(String::utf8("执行命令 %s（风险：%s；%s）"), key, String(_ui_risk_name(risk)), risk_why);
			data["fix"] = String::utf8("这条命令可能写盘或丢弃未保存内容。确认要这么做，就按协议把 data.confirm_token 原样放进下一次 tools.call 的 params.confirm（30 秒内有效，且参数不能改）");
			return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
					vformat(String::utf8("命令 %s 有破坏性（%s），需要用户确认"), key, risk_why), data);
		}
		data["fix"] = String::utf8("这条命令会弹模态对话框。确认它不会把编辑器卡住，就再调一次并带 allow_risk=true（顶层参数，不是 properties 里的）");
		// 这里**不能**用 ConfirmationRequired：那是给"不可逆动作需要用户签字"的，
		// dispatcher 收到它就必须拿到 data.confirm_request 才肯签 token，否则判成
		// 工具实现错误（-32603）。而"弹对话框"缺的只是一个参数（allow_risk），
		// 不是签字——签了 token 反而会绕过 allow_risk 的本意。
		// 语义上它属于"前提没满足"，所以用 precondition_failed + data.fix。
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("命令 %s 会弹对话框（%s），需要 allow_risk=true"), key, risk_why), data);
	}

	// expect_screen：若当前主屏幕不符则先切过去。用命令键前缀猜目标屏幕
	// 不如让调用方明说，所以这里只在明确给了 expect_screen 时才切。
	Array warnings;
	if (!expect_screen.is_empty()) {
		const String wanted_key = _screen_key(expect_screen);
		const String current_key = _current_screen_key();
		if (!wanted_key.is_empty() && current_key != wanted_key) {
			EditorMainScreen *ms = _main_screen();
			if (ms != nullptr) {
				LocalVector<EditorDock *> screens;
				Array names;
				_collect_main_screens(screens, names);
				for (int i = 0; i < int(screens.size()); i++) {
					if (_screen_key(_dock_title(screens[i])) == wanted_key) {
						ms->set_current_tab(i);
						break;
					}
				}
			}
			if (_current_screen_key() != wanted_key) {
				warnings.push_back(vformat(String::utf8("期望屏幕 %s，但切换后仍在 %s"), expect_screen, _current_screen_key()));
			}
		}
	}

	const Dictionary before = _snapshot(p_ctx, Array(), 1);
	_palette()->execute_command(key);
	const Dictionary after = _snapshot(p_ctx, Array(), 1);

	// execute_command 返回 void，无法直接判断"命令是否真的做了事"。能给的
	// 最强信号是前后快照差异 + 是否弹出了对话框；都不动就明确告诉调用方
	// "无法验证"，而不是假装 executed=true 就是成功。
	const bool dialog_opened = _any_dialog_visible();
	const bool snapshot_changed = before != after;

	Dictionary result;
	result["command"] = key;
	result["executed"] = true;
	result["risk"] = String(_ui_risk_name(risk));
	result["risk_source"] = risk_source;
	result["snapshot_after"] = after;
	result["dialog_opened"] = dialog_opened;
	if (!snapshot_changed && !dialog_opened) {
		warnings.push_back(String::utf8("命令已分发，但界面快照没有变化、也没有弹出对话框：命令可能要求先满足某个前置条件（例如选中节点），或它本身是静默动作"));
	}
	if (!warnings.is_empty()) {
		result["warnings"] = warnings;
	}
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// T1：editor_ui.dialog.list
// ---------------------------------------------------------------------------

#endif // TOOLS_ENABLED

} // namespace editor_ui_detail
} // namespace agenthost

