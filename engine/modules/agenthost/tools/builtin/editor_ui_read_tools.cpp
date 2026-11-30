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
// editor_ui_read_tools.cpp
// T1 只读工具：state.snapshot / screenshot / dock.list / viewport.camera.get / selection.get / menu.list / command.list / dialog.list
// helper 与工具声明在 editor_ui_internal.h；工具表与注册在 editor_ui_tools.cpp。

#include "tools/builtin/editor_ui_internal.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "scene/gui/item_list.h"
#include "scene/gui/option_button.h"
#include "scene/gui/tab_bar.h"
#include "scene/gui/tree.h"

namespace agenthost {
namespace editor_ui_detail {

#ifdef TOOLS_ENABLED

// editor_ui.screenshot 的 save_to：和 render.screenshot 同一套规则（只写 PNG、
// res:// 或 user://、父目录自动建）。这里不抽公共头，避免 tools/builtin 内部
// 为了十几行落盘代码多一条跨组头文件依赖。
bool _save_shot_png(const Ref<Image> &p_img, const String &p_save_to, String &r_error, int64_t &r_bytes) {
	const String path = p_save_to.strip_edges();
	if (!path.begins_with("res://") && !path.begins_with("user://")) {
		r_error = String::utf8("save_to 必须是 res:// 或 user:// 下的路径");
		return false;
	}
	if (!path.to_lower().ends_with(".png")) {
		r_error = String::utf8("save_to 只写 PNG，路径必须以 .png 结尾");
		return false;
	}
	ProjectSettings *ps = ProjectSettings::get_singleton();
	if (ps == nullptr) {
		r_error = String::utf8("ProjectSettings 不可用，无法把逻辑路径转成绝对路径");
		return false;
	}
	const String absolute = ps->globalize_path(path);
	const String dir = absolute.get_base_dir();
	if (!dir.is_empty()) {
		const Error mk = DirAccess::make_dir_recursive_absolute(dir);
		if (mk != OK && mk != ERR_ALREADY_EXISTS) {
			r_error = String::utf8("save_to 的父目录无法创建（错误码 ") + itos(int(mk)) + String::utf8("）：") + dir;
			return false;
		}
	}
	const Error err = p_img->save_png(absolute);
	if (err != OK) {
		r_error = String::utf8("截图无法写入 save_to（错误码 ") + itos(int(err)) + String::utf8("）：") + path;
		return false;
	}
	Error read_err = OK;
	const Vector<uint8_t> written = FileAccess::get_file_as_bytes(absolute, &read_err);
	if (read_err != OK) {
		r_error = String::utf8("截图写入后回读失败（错误码 ") + itos(int(read_err)) + String::utf8("）：") + path;
		return false;
	}
	r_bytes = int64_t(written.size());
	return true;
}

ToolOutcome _tool_state_snapshot(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	Array sections;
	if (args.has("filter")) {
		const Dictionary filter = args["filter"];
		static const char *const allowed[] = { "sections" };
		String bad;
		if (!_check_keys(filter, allowed, 1, bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("filter 不支持键 %s"), bad),
					_err_runtime("filter." + bad, "filter 只接受 {sections: [...]}"));
		}
		if (filter.has("sections")) {
			if (filter["sections"].get_type() != Variant::ARRAY) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.sections 必须是数组"),
						_err("filter.sections", "sections 取 \"main_screen\"/\"docks\"/\"tool_mode\"/\"snap\"/\"viewports\"/\"selection\"/\"dialogs\"/\"dirty\" 的任意组合"));
			}
			sections = filter["sections"];
			for (int i = 0; i < int(sections.size()); i++) {
				if (sections[i].get_type() != Variant::STRING) {
					return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
							String::utf8("filter.sections 的元素必须是字符串"),
							_err("filter.sections", "每个元素取 \"main_screen\"/\"docks\"/\"tool_mode\"/\"snap\"/\"viewports\"/\"selection\"/\"dialogs\"/\"dirty\""));
				}
				bool ok = false;
				for (int k = 0; k < int(sizeof(kSnapshotSections) / sizeof(kSnapshotSections[0])); k++) {
					if (String(sections[i]) == kSnapshotSections[k]) {
						ok = true;
						break;
					}
				}
				if (!ok) {
					return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
							vformat(String::utf8("未知的 section：%s"), String(sections[i])),
							_err("filter.sections", "section 只接受 \"main_screen\"/\"docks\"/\"tool_mode\"/\"snap\"/\"viewports\"/\"selection\"/\"dialogs\"/\"dirty\""));
				}
			}
		}
	}

	const int depth = args.has("depth") ? int(args["depth"]) : 1;
	return ToolOutcome::success(_snapshot(p_ctx, sections, depth));
}

// ---------------------------------------------------------------------------
// T1：editor_ui.screenshot
// ---------------------------------------------------------------------------
ToolOutcome _tool_screenshot(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	const String save_to = args.has("save_to") ? String(args["save_to"]).strip_edges() : String();
	if (!save_to.is_empty() &&
			((!save_to.begins_with("res://") && !save_to.begins_with("user://")) || !save_to.to_lower().ends_with(".png"))) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("save_to 必须是 res:// 或 user:// 下的 .png 路径"),
				_err("save_to", "例如 user://shots/dock.png；父目录会自动创建"));
	}

	Dictionary props;
	if (args.has("properties")) {
		props = args["properties"];
	}
	static const char *const allowed[] = { "region", "viewport_index", "annotate", "max_width", "format" };
	String bad;
	if (!_check_keys(props, allowed, 5, bad)) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("properties 不支持键 %s"), bad),
				_err_runtime("properties." + bad, "properties 只接受 {region, viewport_index, annotate, max_width, format}"));
	}

	String region_kind = "main_screen";
	Rect2 region_rect;
	bool has_explicit_rect = false;
	if (props.has("region")) {
		const Variant &rv = props["region"];
		if (rv.get_type() == Variant::STRING) {
			region_kind = String(rv);
			if (region_kind != "viewport" && region_kind != "main_screen" && region_kind != "dialog") {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						vformat(String::utf8("未知的 region：%s"), region_kind),
						_err("properties.region", "region 取 \"viewport\"/\"main_screen\"/\"dialog\"，或 [x,y,w,h]"));
			}
		} else if (rv.get_type() == Variant::ARRAY) {
			const Array a = rv;
			if (int(a.size()) != 4) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("region 数组必须是 [x, y, w, h] 四个数"),
						_err("properties.region", "region 取 [x, y, w, h]，例如 [0, 0, 800, 600]"));
			}
			double c[4] = { 0, 0, 0, 0 };
			for (int i = 0; i < 4; i++) {
				if (!_read_number(a[i], c[i])) {
					return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
							String::utf8("region 的四个分量必须是数字"),
							_err("properties.region", "region 取 [x, y, w, h]，例如 [0, 0, 800, 600]"));
				}
			}
			region_kind = "rect";
			has_explicit_rect = true;
			region_rect = Rect2(real_t(c[0]), real_t(c[1]), real_t(c[2]), real_t(c[3]));
		} else {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("region 必须是字符串或 [x,y,w,h]"),
					_err("properties.region", "region 取 \"viewport\"/\"main_screen\"/\"dialog\"，或 [x,y,w,h]"));
		}
	}

	int max_width = 0;
	if (props.has("max_width")) {
		double mw = 0.0;
		if (!_read_number(props["max_width"], mw) || mw < 1.0) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("max_width 必须是正数"),
					_err("properties.max_width", "max_width 取像素宽度，例如 1280；省略 = 不缩放"));
		}
		max_width = int(mw);
	}

	String format = "png";
	if (props.has("format")) {
		if (!_read_string(props["format"], format)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("format 必须是字符串"),
					_err("properties.format", "format 取 \"png\"（当前只支持 png）"));
		}
		if (format != "png") {
			// 只做 png：jpeg/webp 的量化参数会引入"看起来像 bug"的色块，
			// 而截图是验收证据，不该有损。
			return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
					vformat(String::utf8("暂不支持 format=%s"), format),
					_err("properties.format", "format 只接受 \"png\""));
		}
	}

	Array annotate;
	if (props.has("annotate")) {
		if (props["annotate"].get_type() != Variant::ARRAY) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("annotate 必须是数组"),
					_err("properties.annotate", "annotate 取 [{\"screen_position\": [x,y], \"label\": \"...\"}]"));
		}
		annotate = props["annotate"];
	}

	// ---- 选目标视口 ----
	Viewport *target = nullptr;
	String error;
	Size2 target_size;
	if (region_kind == "dialog") {
		LocalVector<Window *> windows;
		_collect_windows(windows);
		for (Window *w : windows) {
			if (w != nullptr && Object::cast_to<AcceptDialog>(w) != nullptr && w->is_visible()) {
				target = w;
			}
		}
		if (target == nullptr) {
			return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
					String::utf8("当前没有可见的对话框可以截图。先调 editor_ui.dialog.list 看有没有打开的对话框。"),
					_err("properties.region", "region 取 \"dialog\" 前先确认 editor_ui.dialog.list 里有 visible=true 的项"));
		}
		target_size = Size2(target->get_visible_rect().size);
	} else if (region_kind == "viewport") {
		int index = 0;
		if (props.has("viewport_index")) {
			double vi = 0.0;
			if (!_read_number(props["viewport_index"], vi)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("viewport_index 必须是数字"),
						_err("properties.viewport_index", "viewport_index 取 0..3（3D）或 -1（2D）"));
			}
			index = int(vi);
		}
		if (index < 0) {
			// get_editor_viewport_2d() 内部解引用 EditorNode（editor_interface.cpp:435-437），
			// 所以要先确认 EditorNode 在。游戏进程里它不在。
			EditorInterface *ei = EditorNode::get_singleton() != nullptr ? EditorInterface::get_singleton() : nullptr;
			target = ei != nullptr ? ei->get_editor_viewport_2d() : nullptr;
		} else {
			Node3DEditorViewport *vp = _viewport3d(index);
			target = vp != nullptr ? (Viewport *)vp->get_viewport_node() : nullptr;
			if (target == nullptr) {
				return ToolOutcome::failure(rpc::ErrorCode::NotFound,
						vformat(String::utf8("3D 视口 %d 不存在"), index),
						_err("properties.viewport_index", "viewport_index 取 0..3；要用 2D 视口请传 -1"));
			}
		}
		if (target != nullptr) {
			target_size = Size2(target->get_visible_rect().size);
		}
	} else {
		SceneTree *tree = SceneTree::get_singleton();
		target = tree != nullptr ? tree->get_root() : nullptr;
		if (target != nullptr) {
			target_size = Size2(target->get_visible_rect().size);
		}
	}

	if (target == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("找不到可截图的视口：编辑器界面还没起来，或没有打开的场景。"),
				_err(nullptr, "确认编辑器已完全启动（editor_ui.state.snapshot 能返回 main_screen）"));
	}

	Ref<Image> image = _capture_viewport(target, error);
	if (image.is_null()) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, error,
				_err(nullptr, "去掉 --headless 运行；若刚启动则等一帧后重试"));
	}

	// 主屏幕区域要再裁一次：region=main_screen 时调用方要的是"主屏幕那块"，
	// 不是整个窗口（窗口里还有面板和菜单）。
	EditorMainScreen *main_screen = _main_screen();
	if (region_kind == "main_screen" && main_screen != nullptr) {
		const Rect2 rect = main_screen->get_global_rect();
		Ref<Image> cropped = _crop_rect(image, rect, target_size);
		if (cropped.is_valid()) {
			image = cropped;
			region_rect = rect;
			has_explicit_rect = true;
		}
	}
	if (has_explicit_rect) {
		Ref<Image> cropped = _crop_rect(image, region_rect, target_size);
		if (cropped.is_valid()) {
			image = cropped;
		}
	}

	Array warnings;
	if (!annotate.is_empty()) {
		for (int i = 0; i < int(annotate.size()); i++) {
			if (annotate[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary item = annotate[i];
			Vector2 pos;
			if (!_read_v2(item.get("position", item.get("screen_position", Variant())), pos)) {
				warnings.push_back(String::utf8("annotate 项缺少 screen_position: [x,y]，已跳过"));
				continue;
			}
			const double sx = double(image->get_width()) / MAX(1.0, double(target_size.x));
			const double sy = double(image->get_height()) / MAX(1.0, double(target_size.y));
			const Point2i center(int(Math::round(double(pos.x) * sx)), int(Math::round(double(pos.y) * sy)));
			_draw_marker(image, center, 12, Color(1.0f, 0.2f, 0.2f));
			if (item.has("label")) {
				// 文字标签画不出来：引擎没有可用的字体栅格化入口给这里用，
				// 自己贴位图字体是另一种"看起来能用"的坏接口。老实说清楚。
				warnings.push_back(String::utf8("annotate 的 label 未绘制（无字体栅格化路径）；标记框已画，label 请放进调用方自己的说明里"));
			}
		}
	}

	if (max_width > 0) {
		image = _fit_width(image, max_width);
	}

	// ---- 编码 + 帧预算 ----
	String base64;
	Vector<uint8_t> bytes;
	for (int attempt = 0; attempt < 6; attempt++) {
		bytes = image->save_png_to_buffer();
		base64 = _base64_encode(bytes);
		const int64_t projected = int64_t(base64.length()) + kShotEnvelopeReserve;
		if (projected <= int64_t(rpc::kMaxFrameBytes)) {
			break;
		}
		if (image->get_width() <= kShotMinWidth) {
			Dictionary data;
			data["bytes"] = int64_t(bytes.size());
			data["max_frame_bytes"] = int64_t(rpc::kMaxFrameBytes);
			data["width"] = image->get_width();
			data["height"] = image->get_height();
			data["fix"] = String::utf8("降低 max_width（例如 800）或缩小 region 后重试");
			return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
					String::utf8("截图编码后超过单帧上限，且已缩到最小宽度"), data);
		}
		const int new_width = MAX(kShotMinWidth, image->get_width() * 7 / 10);
		image = _fit_width(image, new_width);
		warnings.push_back(String::utf8("截图超过单帧上限，已自动缩小"));
	}

	int64_t saved_bytes = 0;
	if (!save_to.is_empty()) {
		String save_error;
		if (!_save_shot_png(image, save_to, save_error, saved_bytes)) {
			Dictionary data;
			data["reason"] = String::utf8("save_to_unwritable");
			data["save_to"] = save_to;
			return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, save_error, data);
		}
	}

	Dictionary result;
	// __bin__ 由 dispatcher 统一填（blob=true 且超过阈值才有）；工具只回 base64。
	// 与 render.screenshot 保持同一形状，避免两套截图工具在下游表现不同。
	result["base64"] = base64;
	result["width"] = image->get_width();
	result["height"] = image->get_height();
	result["format"] = format;
	result["bytes"] = int64_t(bytes.size());
	result["region"] = region_kind;
	result["captured_frame"] = int64_t(Engine::get_singleton()->get_frames_drawn());
	if (!save_to.is_empty()) {
		result["saved_to"] = save_to;
		result["saved_bytes"] = saved_bytes;
	}
	if (!warnings.is_empty()) {
		result["warnings"] = warnings;
	}
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// T2：editor_ui.main_screen.switch
// ---------------------------------------------------------------------------

ToolOutcome _tool_dock_list(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	// 过滤条件先落到三个局部变量，收集时逐条排除——比"先全收再筛"省一次
	// 深拷贝，也让"顺序 = 界面顺序"这件事不被筛选打乱。
	bool filter_open = false;
	bool has_filter_open = false;
	int filter_slot = -1;
	String name_contains;

	if (args.has("filter")) {
		const Dictionary filter = args["filter"];
		static const char *const allowed[] = { "open", "slot", "name_contains" };
		String bad;
		if (!_check_keys(filter, allowed, 3, bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("filter 不支持键 %s"), bad),
					_err_runtime("filter." + bad, "filter 只接受 {open: bool, slot: int, name_contains: \"...\"}"));
		}
		if (filter.has("open")) {
			if (!_read_bool(filter["open"], filter_open)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.open 必须是布尔值"),
						_err("filter.open", "filter.open 取 true 或 false"));
			}
			has_filter_open = true;
		}
		if (filter.has("slot")) {
			double slot = 0.0;
			if (!_read_number(filter["slot"], slot)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.slot 必须是数字"),
						_err("filter.slot", "filter.slot 取 0..11（对应 EditorDock::DockSlot）"));
			}
			filter_slot = int(slot);
		}
		if (filter.has("name_contains")) {
			if (!_read_string(filter["name_contains"], name_contains)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.name_contains 必须是字符串"),
						_err("filter.name_contains", "例如 \"Inspector\""));
			}
		}
	}

	const int limit = args.has("limit") ? int(args["limit"]) : 100;

	Array docks;
	int total = 0;
	LocalVector<EditorDock *> list;
	_collect_docks(list);
	for (EditorDock *dock : list) {
		if (dock == nullptr) {
			continue;
		}
		if (has_filter_open && dock->is_dock_open() != filter_open) {
			continue;
		}
		if (filter_slot >= 0 && int(dock->get_current_slot()) != filter_slot) {
			continue;
		}
		if (!name_contains.is_empty() && !_dock_title(dock).to_lower().contains(name_contains.to_lower())) {
			continue;
		}
		total++;
		if (int(docks.size()) < limit) {
			docks.push_back(_dock_to_dict(dock, 2));
		}
	}

	Dictionary result;
	result["docks"] = docks;
	result["total"] = total;
	// 参数被夹过也算截断（specs/protocol.toml [params]：limit 是唯一允许夹取的参数）。
	result["truncated"] = total > int(docks.size()) || p_ctx.args_clamped;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// T2：editor_ui.dock.toggle
// ---------------------------------------------------------------------------

ToolOutcome _tool_camera_get(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	String space = _current_screen_key();
	int only_index = -1;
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
						_err("filter.viewport_index", "viewport_index 取 0..3（3D）或 -1（2D）"));
			}
			only_index = int(vi);
		}
	}

	Array viewports;
	if (space == "3d" && _editor_3d() != nullptr) {
		Node3DEditor *editor = _editor_3d();
		Node3DEditorViewport *last = editor->get_last_used_viewport();
		int active = 0;
		for (int i = 0; i < _viewport3d_count(); i++) {
			if (_viewport3d(i) == last) {
				active = i;
				break;
			}
		}
		for (int i = 0; i < _viewport3d_count(); i++) {
			if (only_index >= 0 && i != only_index) {
				continue;
			}
			Dictionary cam = _camera3d_to_dict(i);
			if (!cam.is_empty()) {
				viewports.push_back(cam);
			}
		}
		if (only_index >= 0 && viewports.is_empty()) {
			return ToolOutcome::failure(rpc::ErrorCode::NotFound,
					vformat(String::utf8("3D 视口 %d 不存在"), only_index),
					_err("filter.viewport_index", "viewport_index 取 0..3"));
		}
		Dictionary first;
		if (!viewports.is_empty()) {
			first = viewports[0];
		}
		Dictionary result;
		result["viewports"] = viewports;
		result["active_index"] = active;
		if (first.has("viewport_size")) {
			result["viewport_size"] = first["viewport_size"];
		}
		return ToolOutcome::success(result);
	}

	if (space == "2d") {
		Dictionary cam = _camera2d_to_dict();
		if (cam.is_empty()) {
			return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
					String::utf8("2D 编辑器还没创建。先切到 \"2D\" 主屏幕。"),
					_err("filter.space", "先用 editor_ui.main_screen.switch 切到 \"2D\""));
		}
		Dictionary result;
		result["viewports"] = Array();
		Array list;
		list.push_back(cam);
		result["viewports"] = list;
		result["active_index"] = 0;
		if (cam.has("viewport_size")) {
			result["viewport_size"] = cam["viewport_size"];
		}
		return ToolOutcome::success(result);
	}

	// space 既不是 2d 也不是 3d（例如当前在 Script 屏幕）：两个都试一遍，
	// 有多少给多少——这比报错有用，因为"我在 Script 里问相机"是常见的探索行为。
	Array all;
	if (_editor_3d() != nullptr) {
		for (int i = 0; i < _viewport3d_count(); i++) {
			Dictionary cam = _camera3d_to_dict(i);
			if (!cam.is_empty()) {
				all.push_back(cam);
			}
		}
	}
	Dictionary cam2d = _camera2d_to_dict();
	if (!cam2d.is_empty()) {
		all.push_back(cam2d);
	}
	if (all.is_empty()) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("当前没有可用的视口（编辑器可能还在启动）。"));
	}
	Dictionary result;
	result["viewports"] = all;
	result["active_index"] = 0;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// T2：editor_ui.viewport.camera.set
// ---------------------------------------------------------------------------

ToolOutcome _tool_selection_get(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	if (_selection() == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("编辑器选择集还没创建。"));
	}

	bool top_only = false;
	bool include_metadata = false;
	if (args.has("properties")) {
		const Dictionary props = args["properties"];
		static const char *const allowed[] = { "scope", "include_metadata" };
		String bad;
		if (!_check_keys(props, allowed, 2, bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("properties 不支持键 %s"), bad),
					_err_runtime("properties." + bad, "properties 只接受 {scope: \"top\"|\"full\", include_metadata: bool}"));
		}
		if (props.has("scope")) {
			String scope;
			if (!_read_string(props["scope"], scope)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("properties.scope 必须是字符串"),
						_err("properties.scope", "scope 取 \"top\" 或 \"full\"（默认 full）"));
			}
			if (scope != "top" && scope != "full") {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						vformat(String::utf8("未知的 scope：%s"), scope),
						_err("properties.scope", "scope 取 \"top\" 或 \"full\""));
			}
			top_only = scope == "top";
		}
		if (props.has("include_metadata")) {
			if (!_read_bool(props["include_metadata"], include_metadata)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("properties.include_metadata 必须是布尔值"),
						_err("properties.include_metadata", "include_metadata 取 true/false"));
			}
		}
	}

	const Dictionary snap = _selection_snapshot(p_ctx, top_only, include_metadata);
	return ToolOutcome::success(snap);
}

// 选中集的写操作共用体：selection.set 与 selection.add 只有 mode/幂等语义不同。

void _collect_menu_bars_recursive(Node *p_node, LocalVector<MenuBar *> &r_out, int &r_visited, int p_max_nodes) {
	if (p_node == nullptr || r_visited >= p_max_nodes) {
		return;
	}
	r_visited++;
	if (MenuBar *bar = Object::cast_to<MenuBar>(p_node)) {
		r_out.push_back(bar);
	}
	const int child_count = p_node->get_child_count();
	for (int i = 0; i < child_count; i++) {
		_collect_menu_bars_recursive(p_node->get_child(i), r_out, r_visited, p_max_nodes);
	}
}

// 把一个 PopupMenu 的条目摊平成数组。depth 控制子菜单展开层数。
void _flatten_popup(PopupMenu *p_menu, int p_depth_left, int p_limit, bool p_enabled_only, const String &p_text_contains, const String &p_menu_name, Array &r_out, bool &r_truncated) {
	if (p_menu == nullptr) {
		return;
	}
	const int count = p_menu->get_item_count();
	for (int i = 0; i < count; i++) {
		if (int(r_out.size()) >= p_limit) {
			r_truncated = true;
			return;
		}
		if (p_menu->is_item_separator(i)) {
			continue;
		}
		const String text = p_menu->get_item_text(i);
		const bool disabled = p_menu->is_item_disabled(i);
		if (p_enabled_only && disabled) {
			continue;
		}
		if (!p_text_contains.is_empty() && !text.to_lower().contains(p_text_contains.to_lower())) {
			continue;
		}

		Dictionary item;
		item["menu"] = p_menu_name;
		item["index"] = i;
		item["text"] = text;
		item["id"] = p_menu->get_item_id(i);
		item["disabled"] = disabled;
		item["separator"] = false;
		if (p_menu->is_item_radio_checkable(i) || p_menu->is_item_checkable(i)) {
			item["checked"] = p_menu->is_item_checked(i);
		}
		const String submenu = p_menu->get_item_submenu(i);
		if (!submenu.is_empty()) {
			item["submenu"] = submenu;
		}
		// 快捷键：条目自带的 accelerator 或 Shortcut 资源，两者取其一。
		String shortcut_text;
		if (Ref<Shortcut> sc = p_menu->get_item_shortcut(i); sc.is_valid()) {
			shortcut_text = sc->get_as_text();
		}
		item["shortcut"] = shortcut_text;
		r_out.push_back(item);

		if (p_depth_left > 1 && !submenu.is_empty()) {
			PopupMenu *sub = p_menu->get_item_submenu_node(i);
			if (sub != nullptr) {
				_flatten_popup(sub, p_depth_left - 1, p_limit, p_enabled_only, p_text_contains, p_menu_name + "/" + text, r_out, r_truncated);
			}
		}
	}
}

// MenuBar 的两种挂法都要认：完整菜单是 PopupMenu 直接做子节点（标题在
// Node::get_name），紧凑模式是 MenuButton 包一层（标题在 get_text）。
void _collect_editor_menu_entries(Control *p_root, Vector<EditorMenuEntry> &r_out) {
	LocalVector<MenuBar *> bars;
	int visited = 0;
	_collect_menu_bars_recursive(p_root, bars, visited, 20000);
	for (MenuBar *bar : bars) {
		for (int i = 0; i < bar->get_child_count(); i++) {
			Node *child = bar->get_child(i);
			if (PopupMenu *popup = Object::cast_to<PopupMenu>(child)) {
				EditorMenuEntry entry;
				entry.title = String(popup->get_name());
				entry.popup = popup;
				entry.index = i;
				r_out.push_back(entry);
			} else if (MenuButton *button = Object::cast_to<MenuButton>(child)) {
				EditorMenuEntry entry;
				entry.title = button->get_text();
				entry.popup = button->get_popup();
				entry.index = i;
				r_out.push_back(entry);
			}
		}
	}
}

ToolOutcome _tool_menu_list(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	String menu_filter;
	String text_contains;
	bool enabled_only = false;
	if (args.has("filter")) {
		const Dictionary filter = args["filter"];
		static const char *const allowed[] = { "menu", "text_contains", "enabled_only" };
		String bad;
		if (!_check_keys(filter, allowed, 3, bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("filter 不支持键 %s"), bad),
					_err_runtime("filter." + bad, "filter 只接受 {menu: \"file\"|\"project\"|\"debug\"|\"settings\"|\"help\"|\"tool\", text_contains: \"...\", enabled_only: bool}"));
		}
		if (filter.has("menu")) {
			if (!_read_string(filter["menu"], menu_filter)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.menu 必须是字符串"),
						_err("filter.menu", "menu 取 \"file\"/\"project\"/\"debug\"/\"settings\"/\"help\"/\"tool\"（或直接用菜单标题）"));
			}
		}
		if (filter.has("text_contains")) {
			if (!_read_string(filter["text_contains"], text_contains)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.text_contains 必须是字符串"),
						_err("filter.text_contains", "例如 \"Save\""));
			}
		}
		if (filter.has("enabled_only")) {
			if (!_read_bool(filter["enabled_only"], enabled_only)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.enabled_only 必须是布尔值"),
						_err("filter.enabled_only", "enabled_only 取 true/false"));
			}
		}
	}

	const int depth = args.has("depth") ? int(args["depth"]) : 2;
	const int limit = args.has("limit") ? int(args["limit"]) : 200;

	EditorNode *editor = EditorNode::get_singleton();
	Control *gui_base = editor != nullptr ? editor->get_gui_base() : nullptr;
	if (gui_base == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("编辑器界面还没创建（可能在启动中）。"));
	}

	Vector<EditorMenuEntry> entries;
	_collect_editor_menu_entries(gui_base, entries);
	if (entries.is_empty()) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("没找到主菜单栏（MenuBar）。这个版本的编辑器可能用了别的菜单实现。"));
	}

	Array menus;
	Array items;
	bool truncated = false;

	for (const EditorMenuEntry &entry : entries) {
		const String title = entry.title;
		if (!menu_filter.is_empty()) {
			const String wanted = menu_filter.to_lower();
			const String lower = title.to_lower();
			if (lower != wanted && !lower.begins_with(wanted)) {
				continue;
			}
		}
		Dictionary menu_entry;
		menu_entry["name"] = title;
		menu_entry["index"] = entry.index;
		menu_entry["item_count"] = entry.popup != nullptr ? entry.popup->get_item_count() : 0;
		menus.push_back(menu_entry);
		_flatten_popup(entry.popup, depth, limit, enabled_only, text_contains, title, items, truncated);
		if (int(items.size()) >= limit) {
			truncated = true;
			break;
		}
	}

	if (menus.is_empty() && !menu_filter.is_empty()) {
		Array available;
		for (const EditorMenuEntry &entry : entries) {
			available.push_back(entry.title);
		}
		Dictionary data;
		data["available"] = available;
		data["fix"] = String::utf8("filter.menu 从 available 里取一个标题（不区分大小写）");
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("没有名为 %s 的菜单"), menu_filter), data);
	}

	Dictionary result;
	result["menus"] = menus;
	result["items"] = items;
	result["truncated"] = truncated || p_ctx.args_clamped;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// T1：editor_ui.command.list
// ---------------------------------------------------------------------------
ToolOutcome _tool_command_list(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	String text_contains;
	String shortcut_contains;
	String risk_filter;
	bool has_shortcut_only = false;
	bool filter_has_shortcut = false;
	if (args.has("filter")) {
		const Dictionary filter = args["filter"];
		static const char *const allowed[] = { "text_contains", "has_shortcut", "shortcut_contains", "risk" };
		String bad;
		if (!_check_keys(filter, allowed, 4, bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("filter 不支持键 %s"), bad),
					_err_runtime("filter." + bad, "filter 只接受 {text_contains, has_shortcut, shortcut_contains, risk}"));
		}
		if (filter.has("risk")) {
			// 按风险筛比按名字筛有用得多：agent 常见的需求是"给我看看哪些
			// 命令会写盘"，而这类命令的键名毫无规律（save/export/clear/upgrade）。
			if (!_read_string(filter["risk"], risk_filter)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.risk 必须是字符串"),
						_err("filter.risk", "risk 取 \"safe\"|\"opens_dialog\"|\"destructive\""));
			}
			if (risk_filter != "safe" && risk_filter != "opens_dialog" && risk_filter != "destructive") {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						vformat(String::utf8("未知的 risk 值：%s"), risk_filter),
						_err("filter.risk", "risk 取 \"safe\"|\"opens_dialog\"|\"destructive\""));
			}
		}
		if (filter.has("text_contains")) {
			if (!_read_string(filter["text_contains"], text_contains)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.text_contains 必须是字符串"),
						_err("filter.text_contains", "例如 \"focus\""));
			}
		}
		if (filter.has("shortcut_contains")) {
			if (!_read_string(filter["shortcut_contains"], shortcut_contains)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.shortcut_contains 必须是字符串"),
						_err("filter.shortcut_contains", "例如 \"CmdOrCtrl+F\""));
			}
		}
		if (filter.has("has_shortcut")) {
			if (!_read_bool(filter["has_shortcut"], has_shortcut_only)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.has_shortcut 必须是布尔值"),
						_err("filter.has_shortcut", "has_shortcut 取 true/false"));
			}
			filter_has_shortcut = true;
		}
	}

	const int limit = args.has("limit") ? int(args["limit"]) : 300;

	List<String> actions;
	_palette_actions(actions);
	if (actions.is_empty()) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("命令面板还没注册任何命令（编辑器可能在启动中）。"));
	}

	Array commands;
	int total = 0;
	for (const String &key : actions) {
		const String shortcut = _shortcut_text(key);
		const bool has_sc = !shortcut.is_empty();
		if (filter_has_shortcut && has_sc != has_shortcut_only) {
			continue;
		}
		if (!text_contains.is_empty() && !key.to_lower().contains(text_contains.to_lower())) {
			continue;
		}
		if (!shortcut_contains.is_empty() && !shortcut.to_lower().contains(shortcut_contains.to_lower())) {
			continue;
		}
		total++;
		if (int(commands.size()) >= limit) {
			continue;
		}
		Dictionary entry;
		entry["key"] = key;
		entry["name"] = _command_display_name(key);
		entry["shortcut"] = shortcut;
		entry["has_shortcut"] = has_sc;
		// 风险分级：command.run 会据此拦截，所以必须在 list 阶段就让调用方
		// 看见，否则它只能靠"试一次看会不会被拒"来学，而试的那一次代价可能是
		// 覆盖用户的文件。
		String risk_why;
		String risk_source;
		const UiRisk risk = _command_risk(key, risk_why, risk_source);
		if (!risk_filter.is_empty() && String(_ui_risk_name(risk)) != risk_filter) {
			continue;
		}
		entry["risk"] = String(_ui_risk_name(risk));
		entry["risk_source"] = risk_source;
		entry["risk_why"] = risk_why;
		commands.push_back(entry);
	}

	Dictionary result;
	result["commands"] = commands;
	result["total"] = total;
	result["truncated"] = total > int(commands.size()) || p_ctx.args_clamped;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// T2：editor_ui.command.run
// ---------------------------------------------------------------------------

ToolOutcome _tool_dialog_list(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	bool visible_only = true;
	bool exclusive_only = false;
	String text_contains;
	if (args.has("filter")) {
		const Dictionary filter = args["filter"];
		static const char *const allowed[] = { "visible_only", "exclusive_only", "text_contains" };
		String bad;
		if (!_check_keys(filter, allowed, 3, bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("filter 不支持键 %s"), bad),
					_err_runtime("filter." + bad, "filter 只接受 {visible_only, exclusive_only, text_contains}"));
		}
		if (filter.has("visible_only")) {
			if (!_read_bool(filter["visible_only"], visible_only)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.visible_only 必须是布尔值"),
						_err("filter.visible_only", "visible_only 取 true/false（默认 true）"));
			}
		}
		if (filter.has("exclusive_only")) {
			if (!_read_bool(filter["exclusive_only"], exclusive_only)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.exclusive_only 必须是布尔值"),
						_err("filter.exclusive_only", "exclusive_only 取 true/false"));
			}
		}
		if (filter.has("text_contains")) {
			if (!_read_string(filter["text_contains"], text_contains)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("filter.text_contains 必须是字符串"),
						_err("filter.text_contains", "例如 \"Save changes\""));
			}
		}
	}

	const int limit = args.has("limit") ? int(args["limit"]) : 50;

	Array dialogs;
	int count = 0;
	String blocking_hint;
	LocalVector<Window *> windows;
	_collect_windows(windows);
	for (Window *w : windows) {
		if (w == nullptr) {
			continue;
		}
		AcceptDialog *ad = Object::cast_to<AcceptDialog>(w);
		if (ad == nullptr) {
			continue;
		}
		if (visible_only && !w->is_visible()) {
			continue;
		}
		if (exclusive_only && !w->is_exclusive()) {
			continue;
		}
		if (!text_contains.is_empty()) {
			const String title = w->get_title();
			String body;
			if (Label *label = ad->get_label()) {
				body = label->get_text();
			}
			if (!title.to_lower().contains(text_contains.to_lower()) && !body.to_lower().contains(text_contains.to_lower())) {
				continue;
			}
		}
		count++;
		if (w->is_visible() && w->is_exclusive() && blocking_hint.is_empty()) {
			blocking_hint = w->get_title();
		}
		if (int(dialogs.size()) < limit) {
			dialogs.push_back(_dialog_to_dict(w));
		}
	}

	Dictionary result;
	result["dialogs"] = dialogs;
	result["count"] = count;
	result["blocking_hint"] = blocking_hint;
	result["truncated"] = count > int(dialogs.size()) || p_ctx.args_clamped;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// T1：editor_ui.control.list
//
// control.press 只能按按钮；面板里的 Tree / ItemList / OptionButton / TabBar
// 在 agent 眼里仍是黑盒。这个工具把可见控件摊平（名字、类型、文字、是否可选），
// 让下一步能用 control.select 精确点到某一项，而不是靠猜控件名。
// ---------------------------------------------------------------------------
ToolOutcome _tool_control_list(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	String scope;
	String type_filter;
	String text_filter;
	bool visible_only = true;
	bool selectable_only = false;
	if (args.has("filter")) {
		const Dictionary filter = args["filter"];
		static const char *const allowed[] = { "under", "type", "text_contains", "visible_only", "selectable_only" };
		String bad;
		if (!_check_keys(filter, allowed, 5, bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("filter 不支持键 %s"), bad),
					_err_runtime("filter." + bad, "filter 只接受 {under, type, text_contains, visible_only, selectable_only}"));
		}
		if (filter.has("under") && !_read_string(filter["under"], scope)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("filter.under 必须是字符串"),
					_err("filter.under", "under 取祖先面板名，例如 \"Inspector\""));
		}
		if (filter.has("type") && !_read_string(filter["type"], type_filter)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("filter.type 必须是字符串"),
					_err("filter.type", "type 取类名，例如 \"Tree\"、\"ItemList\"、\"OptionButton\"、\"TabBar\""));
		}
		if (filter.has("text_contains") && !_read_string(filter["text_contains"], text_filter)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("filter.text_contains 必须是字符串"),
					_err("filter.text_contains", "text_contains 取控件显示文字的子串"));
		}
		if (filter.has("visible_only") && !_read_bool(filter["visible_only"], visible_only)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("filter.visible_only 必须是布尔值"),
					_err("filter.visible_only", "visible_only 取 true/false"));
		}
		if (filter.has("selectable_only") && !_read_bool(filter["selectable_only"], selectable_only)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("filter.selectable_only 必须是布尔值"),
					_err("filter.selectable_only", "selectable_only 取 true/false"));
		}
	}

	const int limit = args.has("limit") ? int(args["limit"]) : 300;

	EditorNode *editor = EditorNode::get_singleton();
	Control *gui_base = editor != nullptr ? editor->get_gui_base() : nullptr;
	if (gui_base == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("编辑器界面还没创建（可能在启动中）。"));
	}

	LocalVector<Control *> controls;
	_collect_controls(gui_base, controls);

	Array out;
	int total = 0;
	for (Control *control : controls) {
		if (control == nullptr) {
			continue;
		}
		if (visible_only && !control->is_visible_in_tree()) {
			continue;
		}
		if (!type_filter.is_empty() && !control->is_class(type_filter)) {
			continue;
		}
		if (!_control_under(control, scope)) {
			continue;
		}
		const String label = _control_label(control);
		if (!text_filter.is_empty() && !label.to_lower().contains(text_filter.to_lower())) {
			continue;
		}

		Tree *tree = Object::cast_to<Tree>(control);
		ItemList *item_list = Object::cast_to<ItemList>(control);
		OptionButton *option = Object::cast_to<OptionButton>(control);
		TabBar *tabs = Object::cast_to<TabBar>(control);
		const bool selectable = tree != nullptr || item_list != nullptr || option != nullptr || tabs != nullptr;
		if (selectable_only && !selectable) {
			continue;
		}
		total++;
		if (int(out.size()) >= limit) {
			continue;
		}

		Dictionary entry;
		entry["name"] = String(control->get_name());
		entry["label"] = label;
		entry["type"] = control->get_class();
		entry["visible"] = control->is_visible_in_tree();
		entry["selectable"] = selectable;
		if (Node *parent = control->get_parent()) {
			entry["parent"] = String(parent->get_name());
		}
		if (BaseButton *button = Object::cast_to<BaseButton>(control)) {
			entry["disabled"] = button->is_disabled();
		}
		if (tree != nullptr) {
			entry["columns"] = tree->get_columns();
		}
		if (item_list != nullptr) {
			entry["item_count"] = item_list->get_item_count();
		}
		if (option != nullptr) {
			entry["item_count"] = option->get_item_count();
		}
		if (tabs != nullptr) {
			entry["item_count"] = tabs->get_tab_count();
		}
		out.push_back(entry);
	}

	Dictionary result;
	result["controls"] = out;
	result["count"] = total;
	result["truncated"] = total > int(out.size()) || p_ctx.args_clamped;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// T2：editor_ui.dialog.cancel
// ---------------------------------------------------------------------------

#endif // TOOLS_ENABLED

} // namespace editor_ui_detail
} // namespace agenthost
