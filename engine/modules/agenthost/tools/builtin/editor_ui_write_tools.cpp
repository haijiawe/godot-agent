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
// editor_ui_write_tools.cpp
// T2 写工具（非视口）：main_screen.switch / dock.toggle / selection.set / selection.add / dialog.cancel
// helper 与工具声明在 editor_ui_internal.h；工具表与注册在 editor_ui_tools.cpp。

#include "tools/builtin/editor_ui_internal.h"

#include "scene/gui/item_list.h"
#include "scene/gui/option_button.h"
#include "scene/gui/tab_bar.h"
#include "scene/gui/tree.h"

namespace agenthost {
namespace editor_ui_detail {

#ifdef TOOLS_ENABLED

ToolOutcome _tool_main_screen_switch(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	EditorMainScreen *ms = _main_screen();
	if (ms == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("编辑器主屏幕还没创建（编辑器可能在启动或关闭中）。"));
	}

	String name;
	if (!_read_string(args["name"], name)) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("name 必须是字符串"),
				_err("name", "name 取 \"2D\"/\"3D\"/\"Script\"/\"AssetLib\"/\"Game\"（不区分大小写）"));
	}

	String strategy = "focus";
	if (args.has("properties")) {
		const Dictionary props = args["properties"];
		static const char *const allowed[] = { "strategy" };
		String bad;
		if (!_check_keys(props, allowed, 1, bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("properties 不支持键 %s"), bad),
					_err_runtime("properties." + bad, "properties 只接受 {strategy: \"focus\"|\"next\"|\"prev\"}"));
		}
		if (props.has("strategy")) {
			if (!_read_string(props["strategy"], strategy)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("strategy 必须是字符串"),
						_err("properties.strategy", "strategy 取 \"focus\"/\"next\"/\"prev\""));
			}
			if (strategy != "focus" && strategy != "next" && strategy != "prev") {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						vformat(String::utf8("未知的 strategy：%s"), strategy),
						_err("properties.strategy", "strategy 取 \"focus\"/\"next\"/\"prev\""));
			}
		}
	}

	const String previous = _current_main_screen_title();

	if (strategy == "next") {
		ms->select_next();
	} else if (strategy == "prev") {
		ms->select_prev();
	} else {
		LocalVector<EditorDock *> screens;
		Array names;
		_collect_main_screens(screens, names);

		const String wanted = _screen_key(name);
		int target_index = -1;
		for (int i = 0; i < int(screens.size()); i++) {
			const String title = _dock_title(screens[i]);
			const String key = _screen_key(title);
			if (key == wanted || title.to_lower() == name.strip_edges().to_lower() ||
					screens[i]->get_effective_layout_key().to_lower() == name.strip_edges().to_lower()) {
				target_index = i;
				break;
			}
			// "3d" 允许匹配到 "3d" 前缀（未来的 "3D Basic" 之类）。
			if (!wanted.is_empty() && key.begins_with(wanted)) {
				target_index = i;
				break;
			}
		}

		if (target_index < 0) {
			Dictionary data;
			data["available"] = names;
			data["fix"] = String::utf8("name 从 available 里原样取一个（例如 \"3D\"）");
			return ToolOutcome::failure(rpc::ErrorCode::NotFound,
					vformat(String::utf8("没有名为 %s 的主屏幕"), name), data);
		}
		ms->set_current_tab(target_index);
	}

	const String current = _current_main_screen_title();
	Dictionary result;
	result["previous"] = previous;
	result["current"] = current;
	result["changed"] = previous != current;
	result["visible_docks"] = _open_dock_names(64);
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// T1：editor_ui.dock.list
// ---------------------------------------------------------------------------

ToolOutcome _tool_dock_toggle(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	String name;
	if (!_read_string(args["name"], name)) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("name 必须是字符串"),
				_err("name", "name 取面板标题，例如 \"Inspector\"；不确定时先调 editor_ui.dock.list"));
	}

	bool want_open = false;
	bool has_open = false;
	bool want_focus = false;
	bool want_floating = false;
	bool want_visible = false;
	if (args.has("properties")) {
		const Dictionary props = args["properties"];
		static const char *const allowed[] = { "open", "focus", "floating", "visible" };
		String bad;
		if (!_check_keys(props, allowed, 4, bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("properties 不支持键 %s"), bad),
					_err_runtime("properties." + bad, "properties 只接受 {open: bool, focus: bool, floating: bool, visible: bool}"));
		}
		if (props.has("open")) {
			if (!_read_bool(props["open"], want_open)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("properties.open 必须是布尔值"),
						_err("properties.open", "open 取 true/false；省略 = 在开与关之间切换"));
			}
			has_open = true;
		}
		if (props.has("focus")) {
			if (!_read_bool(props["focus"], want_focus)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("properties.focus 必须是布尔值"),
						_err("properties.focus", "focus 取 true/false"));
			}
		}
		if (props.has("floating")) {
			if (!_read_bool(props["floating"], want_floating)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("properties.floating 必须是布尔值"),
						_err("properties.floating", "floating 取 true/false"));
			}
		}
		if (props.has("visible")) {
			if (!_read_bool(props["visible"], want_visible)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("properties.visible 必须是布尔值"),
						_err("properties.visible", "visible 取 true/false"));
			}
		}
	}

	// 找面板：先精确（引擎的 get_dock_by_name 也是精确匹配，
	// editor_dock_manager.cpp:197），再大小写不敏感，再包含匹配。
	EditorDockManager *mgr = EditorDockManager::get_singleton();
	LocalVector<EditorDock *> all;
	_collect_docks(all);

	EditorDock *target = nullptr;
	if (mgr != nullptr) {
		target = mgr->get_dock_by_name(name);
	}
	if (target == nullptr) {
		for (EditorDock *dock : all) {
			if (dock != nullptr && _dock_title(dock).to_lower() == name.strip_edges().to_lower()) {
				target = dock;
				break;
			}
		}
	}
	if (target == nullptr) {
		Array candidates;
		for (EditorDock *dock : all) {
			if (dock != nullptr && int(candidates.size()) < 40 && _dock_title(dock).to_lower().contains(name.strip_edges().to_lower())) {
				candidates.push_back(_dock_title(dock));
			}
		}
		if (candidates.size() == 1) {
			for (EditorDock *dock : all) {
				if (dock != nullptr && _dock_title(dock) == String(candidates[0])) {
					target = dock;
					break;
				}
			}
		} else if (candidates.size() > 1) {
			Dictionary data;
			data["candidates"] = candidates;
			data["fix"] = String::utf8("name 有歧义，从 candidates 里原样取一个更完整的标题");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("name=%s 匹配到多个面板"), name), data);
		}
	}

	if (target == nullptr) {
		Array available;
		for (EditorDock *dock : all) {
			if (dock != nullptr && int(available.size()) < 60) {
				available.push_back(_dock_title(dock));
			}
		}
		Dictionary data;
		data["available"] = available;
		data["fix"] = String::utf8("name 从 available 里原样取一个（精确标题）");
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("没有名为 %s 的面板"), name), data);
	}

	const bool was_open = target->is_dock_open();
	const bool should_open = has_open ? want_open : !was_open;

	if (mgr == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("EditorDockManager 还没创建，面板系统未就绪。"));
	}

	if (want_floating) {
		mgr->make_dock_floating(target);
	}
	if (should_open) {
		mgr->open_dock(target);
		if (want_visible) {
			target->make_visible();
		}
		if (want_focus) {
			// force_focus_dock 会忽略 can_switch_dock() 的限制：agent 明确要求
			// 聚焦时就该真的聚焦，而不是被"当前面板不允许切换"悄悄拒掉。
			mgr->force_focus_dock(target);
		}
	} else {
		mgr->close_dock(target);
	}

	Dictionary result;
	result["name"] = _dock_title(target);
	result["was_open"] = was_open;
	result["is_open"] = target->is_dock_open();
	result["focused"] = _dock_is_current(target);
	result["slot"] = int(target->get_current_slot());
	result["snapshot_after"] = _snapshot_after(p_ctx);
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// T2：editor_ui.tool_mode.set
//
// 3D 侧没有公开 setter（node_3d_editor_plugin.h:457 只有 getter），所以只能
// 走命令层 L1：命令面板执行的就是 ED_SHORTCUT 绑定的那个 callable
// （editor_command_palette.cpp:268-276），等价于按下 W/E/R/V。
// ---------------------------------------------------------------------------

ToolOutcome _selection_apply(ToolContext &p_ctx, const bool p_add_only) {
	const Dictionary &args = *p_ctx.args;

	if (args["handle"].get_type() != Variant::ARRAY) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("handle 必须是数组"),
				_err("handle", "handle 取 scene.tree.get / scene.node.find 返回的句柄数组，例如 [12, 15]；空数组表示清空"));
	}
	const Array handle_array = args["handle"];

	const int limit = args.has("limit") ? int(args["limit"]) : 200;
	if (int(handle_array.size()) > limit) {
		Dictionary data;
		data["count"] = int(handle_array.size());
		data["limit"] = limit;
		data["fix"] = String::utf8("分批选中：一次不超过 limit 个句柄，或用 scene.node.find 缩小范围");
		return ToolOutcome::failure(rpc::ErrorCode::QuotaExceeded,
				String::utf8("一次要选中的节点数超过上限"), data);
	}

	String mode = p_add_only ? "add" : "replace";
	bool want_focus = false;
	bool want_ensure_visible = false;
	if (args.has("properties")) {
		const Dictionary props = args["properties"];
		static const char *const allowed[] = { "mode", "focus", "ensure_visible" };
		String bad;
		if (!_check_keys(props, allowed, 3, bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("properties 不支持键 %s"), bad),
					_err_runtime("properties." + bad, "properties 只接受 {mode: \"replace\"|\"add\"|\"remove\", focus: bool, ensure_visible: bool}"));
		}
		if (props.has("mode") && !p_add_only) {
			if (!_read_string(props["mode"], mode)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("properties.mode 必须是字符串"),
						_err("properties.mode", "mode 取 \"replace\" / \"add\" / \"remove\""));
			}
			if (mode != "replace" && mode != "add" && mode != "remove") {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						vformat(String::utf8("未知的 mode：%s"), mode),
						_err("properties.mode", "mode 取 \"replace\" / \"add\" / \"remove\""));
			}
		}
		if (props.has("focus")) {
			if (!_read_bool(props["focus"], want_focus)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("properties.focus 必须是布尔值"),
						_err("properties.focus", "focus 取 true/false"));
			}
		}
		if (props.has("ensure_visible")) {
			if (!_read_bool(props["ensure_visible"], want_ensure_visible)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("properties.ensure_visible 必须是布尔值"),
						_err("properties.ensure_visible", "ensure_visible 取 true/false"));
			}
		}
	}

	EditorSelection *sel = _selection();
	if (sel == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("编辑器选择集还没创建。"));
	}

	// 先把所有句柄解析完再动选择集：一个个改的话，中途遇到失效句柄会留下
	// "只选了一半"的半成品状态。
	LocalVector<Node *> nodes;
	HandleTable &handle_table = *p_ctx.handles;
	for (int i = 0; i < int(handle_array.size()); i++) {
		double raw = 0.0;
		if (!_read_number(handle_array[i], raw)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("handle 数组的元素必须是数字"),
					_err("handle", "元素取 scene.tree.get 返回的整数句柄，例如 [12, 15]"));
		}
		Node *node = nullptr;
		String reason;
		const ResolveResult rr = _resolve_node(handle_table, int(raw), node, reason);
		if (rr != ResolveResult::OK) {
			Dictionary data;
			data["handle"] = int(raw);
			data["index"] = i;
			data["fix"] = String::utf8("重新取句柄：scene.tree.get 或 scene.node.find；句柄在节点被删除/替换后立即失效");
			return ToolOutcome::failure(rr == ResolveResult::STALE ? rpc::ErrorCode::StaleHandle : rpc::ErrorCode::NotFound,
					reason, data);
		}
		nodes.push_back(node);
	}

	const Dictionary before = _selection_snapshot(p_ctx, false, false);
	Array previous_paths = before.get("paths", Array());

	// 先算出"最终应该是哪一批节点"，再动 focus。
	//
	// 顺序很关键：EditorInterface::edit_node() 会走 EditorNode::push_item() →
	// _edit_current()，而 _edit_current() 里有一句
	// SceneTreeDock::get_singleton()->set_selection({current_node})
	// （editor/editor_node.cpp），**它会把选中集重置成只有一个节点**。
	// 早先的写法是"按 mode 设置选中集，最后再 focus"，于是 focus=true 且
	// 传多个句柄时，回包里的 selected 只剩一个——真实模型在"批量建 10 个
	// 节点再全选"这条任务上连撞两次，最后被迫改用 mode=add 绕过。
	LocalVector<Node *> intended;
	HashSet<ObjectID> seen;
	if (mode == "replace") {
		for (Node *node : nodes) {
			const ObjectID id = node->get_instance_id();
			if (seen.has(id)) {
				continue;
			}
			seen.insert(id);
			intended.push_back(node);
		}
	} else if (mode == "add" || p_add_only) {
		const List<Node *> current = sel->get_full_selected_node_list();
		for (Node *node : current) {
			const ObjectID id = node->get_instance_id();
			if (seen.has(id)) {
				continue;
			}
			seen.insert(id);
			intended.push_back(node);
		}
		for (Node *node : nodes) {
			const ObjectID id = node->get_instance_id();
			if (seen.has(id)) {
				continue;
			}
			seen.insert(id);
			intended.push_back(node);
		}
	} else {
		HashSet<ObjectID> drop;
		for (Node *node : nodes) {
			drop.insert(node->get_instance_id());
		}
		const List<Node *> current = sel->get_full_selected_node_list();
		for (Node *node : current) {
			if (drop.has(node->get_instance_id())) {
				continue;
			}
			intended.push_back(node);
		}
	}

	// focus 放在设置选中集**之前**：它会重置选中集，放在后面等于把刚设好的
	// 选中集打掉。focus 的语义是"在主面板/检视器里打开这个节点"，与选中集
	// 本来就是两件事。
	if (want_focus && !nodes.is_empty()) {
		EditorInterface *ei = EditorInterface::get_singleton();
		if (ei != nullptr) {
			ei->edit_node(nodes[0]);
		}
	}

	sel->clear();
	for (Node *node : intended) {
		sel->add_node(node);
	}
	// update() 默认延迟到帧末：这里不传 false，因为工具在主线程内被调用，
	// 立即 update 会让面板在"一半选中"的状态下刷新一次（闪烁 + 多余信号）。
	sel->update();

	const Dictionary after = _selection_snapshot(p_ctx, false, false);
	Array after_paths = after.get("paths", Array());

	Array warnings;
	if (want_ensure_visible) {
		warnings.push_back(String::utf8("ensure_visible 未实现：场景树的滚动定位在 SceneTreeDock 私有实现里，没有公开 API"));
	}

	Dictionary result;
	result["selected"] = after_paths;
	result["previous"] = previous_paths;
	result["changed"] = previous_paths != after_paths;
	result["snapshot_after"] = _snapshot_after(p_ctx);
	if (!p_add_only) {
		result["mode"] = mode;
	} else {
		result["added"] = int(nodes.size());
		result["count"] = int(after.get("count", 0));
	}
	if (!warnings.is_empty()) {
		result["warnings"] = warnings;
	}
	return ToolOutcome::success(result);
}

ToolOutcome _tool_selection_set(ToolContext &p_ctx) {
	return _selection_apply(p_ctx, false);
}

ToolOutcome _tool_selection_add(ToolContext &p_ctx) {
	return _selection_apply(p_ctx, true);
}

// ---------------------------------------------------------------------------
// T1：editor_ui.menu.list
//
// 编辑器的主菜单是私有成员（editor_node.h:743 protected），只能从 gui_base
// 向下遍历找 MenuBar 的 MenuButton 子节点。
// ---------------------------------------------------------------------------

ToolOutcome _tool_dialog_cancel(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	String name;
	if (!_read_string(args["name"], name)) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("name 必须是字符串"),
				_err("name", "name 取对话框标题或 id，来自 editor_ui.dialog.list"));
	}

	String button = "cancel";
	bool close_window = false;
	if (args.has("properties")) {
		const Dictionary props = args["properties"];
		static const char *const allowed[] = { "button", "close_window" };
		String bad;
		if (!_check_keys(props, allowed, 2, bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("properties 不支持键 %s"), bad),
					_err_runtime("properties." + bad, "properties 只接受 {button: \"cancel\"|\"no\", close_window: bool}"));
		}
		if (props.has("button")) {
			if (!_read_string(props["button"], button)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("properties.button 必须是字符串"),
						_err("properties.button", "button 取 \"cancel\" 或 \"no\""));
			}
			if (button != "cancel" && button != "no") {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						vformat(String::utf8("未知的 button：%s"), button),
						_err("properties.button", "button 取 \"cancel\" 或 \"no\""));
			}
		}
		if (props.has("close_window")) {
			if (!_read_bool(props["close_window"], close_window)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("properties.close_window 必须是布尔值"),
						_err("properties.close_window", "close_window 取 true/false"));
			}
		}
	}

	bool ambiguous = false;
	Array candidates;
	Window *window = _find_dialog(name, ambiguous, candidates);
	if (window == nullptr) {
		Array available;
		LocalVector<Window *> windows;
		_collect_windows(windows);
		for (Window *w : windows) {
			if (w != nullptr && Object::cast_to<AcceptDialog>(w) != nullptr && int(available.size()) < 40) {
				Dictionary entry;
				entry["title"] = w->get_title();
				entry["id"] = String::num_int64((int64_t)w->get_instance_id());
				entry["visible"] = w->is_visible();
				available.push_back(entry);
			}
		}
		Dictionary data;
		data["available"] = available;
		data["fix"] = String::utf8("name 从 available 里取 title 或 id；先调 editor_ui.dialog.list 确认它还在");
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("没有匹配的对话框：%s"), name), data);
	}
	if (ambiguous) {
		Dictionary data;
		data["candidates"] = candidates;
		data["fix"] = String::utf8("有多个对话框匹配，name 改用 id（candidates 里的一串数字）");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("name=%s 匹配到多个对话框"), name), data);
	}

	Array warnings;
	const String dialog_title = window->get_title();
	const String dialog_id = String::num_int64((int64_t)window->get_instance_id());

	if (AcceptDialog *ad = Object::cast_to<AcceptDialog>(window)) {
		Button *target_button = nullptr;
		if (ConfirmationDialog *cd = Object::cast_to<ConfirmationDialog>(window)) {
			target_button = cd->get_cancel_button();
		}
		if (button == "no" && target_button == nullptr) {
			warnings.push_back(String::utf8("该对话框没有\"否\"按钮，已回退到 cancel/关闭"));
		}
		if (target_button != nullptr) {
			// 直接 emit 按钮的 pressed 信号：AcceptDialog::_add_button 就是把
			// 取消按钮的 pressed 接到 _cancel_pressed() 上的
			// （scene/gui/dialogs.cpp:380），所以这条路径和用户真的点下去等效，
			// 但不需要伪造鼠标事件。
			target_button->emit_signal(SNAME("pressed"));
		} else if (close_window) {
			window->hide();
			warnings.push_back(String::utf8("没有取消按钮，已直接关闭窗口（close_window=true）"));
		} else if (ad->get_ok_button() != nullptr) {
			// 只有 OK 的 AlertDialog：没有任何"取消"语义的按钮可点。
			Dictionary data;
			data["dialog"] = dialog_title;
			data["id"] = dialog_id;
			data["fix"] = String::utf8("这种提示框只有确定按钮。要么带 {\"close_window\": true} 直接关闭，要么把内容当作信息读完继续");
			return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
					String::utf8("这个对话框没有取消按钮（只有确定），拒绝替用户按下确定"), data);
		} else {
			window->hide();
		}
	} else {
		window->hide();
	}

	Dictionary result;
	result["dialog"] = dialog_title;
	result["id"] = dialog_id;
	result["button"] = button;
	result["closed"] = !window->is_visible();
	result["snapshot_after"] = _snapshot_after(p_ctx);
	if (!warnings.is_empty()) {
		result["warnings"] = warnings;
	}
	return ToolOutcome::success(result);
}


// ---------------------------------------------------------------------------
// T3：editor_ui.dialog.accept
//
// 与 dialog.cancel 的结构对称，但拦截逻辑完全不同：取消永远安全，确定可能
// 覆盖文件、丢弃未保存内容、改项目设置。所以这里三道闸门：
//   1. dry_run —— 只报判定结果与将要点的按钮，不点；
//   2. 破坏性判定（docs/14 §4.1）—— 判不出来也按破坏性处理；
//   3. 确认门 —— ctx.confirmed 为假就返回 ConfirmationRequired，由 dispatcher
//      签发 token。注意 allow_risk 在这里**故意不认**：那是调用方自己给自己
//      签字，而"用户的工作没了"必须由用户签字。
// ---------------------------------------------------------------------------

ToolOutcome _tool_dialog_accept(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	String name;
	if (!_read_string(args["name"], name)) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("name 必须是字符串"),
				_err("name", "name 取对话框标题或 id，来自 editor_ui.dialog.list"));
	}

	String button = "ok";
	String button_text;
	Dictionary fill;
	if (args.has("properties")) {
		const Dictionary props = args["properties"];
		static const char *const allowed[] = { "button", "button_text", "fill" };
		String bad;
		if (!_check_keys(props, allowed, 3, bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("properties 不支持键 %s"), bad),
					_err_runtime("properties." + bad, "properties 只接受 {button, button_text, fill}"));
		}
		if (props.has("button")) {
			if (!_read_string(props["button"], button)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("properties.button 必须是字符串"),
						_err("properties.button", "button 取 \"ok\"、\"yes\" 或 \"custom\""));
			}
			if (button != "ok" && button != "yes" && button != "custom") {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						vformat(String::utf8("未知的 button：%s"), button),
						_err("properties.button", "button 取 \"ok\"、\"yes\" 或 \"custom\""));
			}
		}
		if (props.has("button_text")) {
			if (!_read_string(props["button_text"], button_text)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("properties.button_text 必须是字符串"), _err("properties.button_text", "例如 \"是\""));
			}
		}
		if (props.has("fill")) {
			if (props["fill"].get_type() != Variant::DICTIONARY) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("properties.fill 必须是对象"),
						_err("properties.fill", "fill 取 {输入框名: 值}，例如 {\"line_edit_0\": \"res://main.tscn\"}"));
			}
			fill = props["fill"];
		}
	}

	bool ambiguous = false;
	Array candidates;
	Window *window = _find_dialog(name, ambiguous, candidates);
	if (window == nullptr) {
		Array available;
		LocalVector<Window *> windows;
		_collect_windows(windows);
		for (Window *w : windows) {
			if (w != nullptr && Object::cast_to<AcceptDialog>(w) != nullptr && int(available.size()) < 40) {
				Dictionary entry;
				entry["title"] = w->get_title();
				entry["id"] = String::num_int64((int64_t)w->get_instance_id());
				entry["visible"] = w->is_visible();
				available.push_back(entry);
			}
		}
		Dictionary data;
		data["available"] = available;
		data["fix"] = String::utf8("name 从 available 里取 title 或 id；先调 editor_ui.dialog.list 确认它还在");
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("没有匹配的对话框：%s"), name), data);
	}
	if (ambiguous) {
		Dictionary data;
		data["candidates"] = candidates;
		data["fix"] = String::utf8("有多个对话框匹配，name 改用 id（candidates 里的一串数字）");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("name=%s 匹配到多个对话框"), name), data);
	}

	AcceptDialog *ad = Object::cast_to<AcceptDialog>(window);
	if (ad == nullptr) {
		Dictionary data;
		data["dialog"] = window->get_title();
		data["fix"] = String::utf8("这个窗口不是 AcceptDialog（没有确定按钮）。要关它请用 editor_ui.dialog.cancel");
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("目标窗口不是 AcceptDialog"), data);
	}

	// 找按钮：ok/yes 走约定接口，custom 按文字找。
	Button *target_button = nullptr;
	if (button == "ok") {
		target_button = ad->get_ok_button();
	} else if (button == "yes") {
		if (ConfirmationDialog *cd = Object::cast_to<ConfirmationDialog>(window)) {
			target_button = cd->get_ok_button();
		} else {
			target_button = ad->get_ok_button();
		}
	} else if (button == "custom") {
		if (button_text.is_empty()) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("button=\"custom\" 时必须给 button_text"),
					_err("properties.button_text", "例如 \"覆盖\""));
		}
		LocalVector<Button *> buttons;
		_collect_dialog_buttons(window, buttons);
		for (Button *b : buttons) {
			if (b != nullptr && b->get_text() == button_text) {
				target_button = b;
				break;
			}
		}
		if (target_button == nullptr) {
			Array texts;
			for (Button *b : buttons) {
				if (b != nullptr) {
					texts.push_back(b->get_text());
				}
			}
			Dictionary data;
			data["available_buttons"] = texts;
			data["fix"] = String::utf8("button_text 从 available_buttons 里原样取一个（区分大小写与省略号）");
			return ToolOutcome::failure(rpc::ErrorCode::NotFound,
					vformat(String::utf8("对话框里没有文字为\"%s\"的按钮"), button_text), data);
		}
	}
	if (target_button == nullptr) {
		Dictionary data;
		data["dialog"] = window->get_title();
		data["fix"] = String::utf8("这个对话框没有该按钮；先 editor_ui.dialog.list 看它有哪些按钮");
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("目标对话框没有可点的确定按钮"), data);
	}

	const String dialog_title = window->get_title();
	const String dialog_id = String::num_int64((int64_t)window->get_instance_id());

	// 破坏性判定独立于是否放行：即使已经拿到 token，也要把 destructive 报回去，
	// 让上层能进审计日志（spec 的 returns 里有这个字段）。
	String destructive_reason;
	const bool destructive = _dialog_is_destructive(window, target_button->get_text(), destructive_reason);

	// 填输入框（dry_run 不填）。
	Array fill_warnings;
	if (!fill.is_empty() && !p_ctx.dry_run) {
		LocalVector<LineEdit *> edits;
		_collect_line_edits(window, edits);
		for (const KeyValue<Variant, Variant> &kv : fill) {
			const String key = kv.key;
			LineEdit *hit = nullptr;
			if (key.begins_with("line_edit_") && key.substr(10).is_valid_int()) {
				const int idx = (int)key.substr(10).to_int();
				if (idx >= 0 && idx < int(edits.size())) {
					hit = edits[idx];
				}
			} else {
				for (LineEdit *le : edits) {
					if (le != nullptr && le->get_name() == key) {
						hit = le;
						break;
					}
				}
			}
			if (hit == nullptr) {
				fill_warnings.push_back(vformat(String::utf8("找不到输入框 %s，已跳过"), key));
				continue;
			}
			hit->set_text(String(kv.value));
		}
	}

	if (p_ctx.dry_run) {
		Dictionary result;
		result["dialog"] = dialog_title;
		result["id"] = dialog_id;
		result["button"] = target_button->get_text();
		result["dry_run"] = true;
		result["destructive"] = destructive;
		result["destructive_reason"] = destructive_reason;
		result["would_fill"] = fill;
		if (!destructive) {
			result["note"] = String::utf8("这条命令没有破坏性，但 dialog.accept 一律走确认门（规格如此）");
		}
		return ToolOutcome::success(result);
	}

	if (destructive && !p_ctx.confirmed) {
		Dictionary data;
		data["dialog"] = dialog_title;
		data["id"] = dialog_id;
		data["button"] = target_button->get_text();
		data["destructive"] = true;
		data["destructive_reason"] = destructive_reason;
		data["confirm_request"] = vformat(String::utf8("点对话框\"%s\"的\"%s\"（%s）"), dialog_title, target_button->get_text(), destructive_reason);
		data["fix"] = String::utf8("确认要这么做，就按协议把 data.confirm_token 原样放进下一次 tools.call 的 params.confirm。不确定就先调 editor_ui.dialog.cancel");
		return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
				vformat(String::utf8("点\"%s\"有破坏性（%s）"), target_button->get_text(), destructive_reason), data);
	}

	// 真正点下去：与用户点按钮同一段代码（AcceptDialog::_add_button 就是把
	// 按钮的 pressed 接到处理器上的），不需要伪造鼠标事件。
	target_button->emit_signal(SNAME("pressed"));

	Dictionary result;
	result["dialog"] = dialog_title;
	result["id"] = dialog_id;
	result["button"] = target_button->get_text();
	result["closed"] = !window->is_visible();
	result["destructive"] = destructive;
	result["destructive_reason"] = destructive_reason;
	result["snapshot_after"] = _snapshot_after(p_ctx);
	if (!fill_warnings.is_empty()) {
		result["warnings"] = fill_warnings;
	}
	return ToolOutcome::success(result);
}

// 按控件名按下一个按钮，并且可以在按之前先把文本写进它旁边的输入框。
//
// 为什么需要这个工具：面板上的"发送"按钮是一个普通 Button，它既不接受
// push_input 合成事件（那需要屏幕坐标，而停靠面板的位置随窗口布局变化），
// 也不是对话框按钮（editor_ui.dialog.accept 只在 AcceptDialog 里找）。
// 直接把 pressed 信号打出来，等价于用户点它 —— 引擎里所有按钮处理器挂的
// 都是这个信号。
//
// 为什么 set_text 要"找同容器里的输入框"而不是另开一个参数指名字：调用方
// （模型或人）通常只知道"这是个搜索框/发送框"，不知道 LineEdit 的节点名；
// 同容器唯一输入框这条规则既确定又不需要额外发现步骤。找不到或不唯一就
// 报错让它显式指定，绝不猜。
ToolOutcome _tool_control_press(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	String name;
	if (!_read_string(args["name"], name) || name.strip_edges().is_empty()) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("name 必须是控件名或按钮文字"),
				_err("name", "name 取控件名（Node::get_name()）或按钮上显示的文字，例如 \"发送\"；不确定就先随便给个名字，错误回包的 data.candidates 会列出当前范围内的按钮"));
	}
	name = name.strip_edges();

	String scope;
	String type_filter;
	String text_filter;
	if (args.has("filter")) {
		const Dictionary filter = args["filter"];
		static const char *const allowed[] = { "under", "type", "text" };
		String bad;
		if (!_check_keys(filter, allowed, 3, bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("filter 不支持键 %s"), bad),
					_err_runtime("filter." + bad, "filter 只接受 {under: string, type: string, text: string}"));
		}
		if (filter.has("under") && !_read_string(filter["under"], scope)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("filter.under 必须是字符串"),
					_err("filter.under", "under 取祖先节点的名字，例如面板标题 \"Agent\""));
		}
		if (filter.has("type") && !_read_string(filter["type"], type_filter)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("filter.type 必须是字符串"),
					_err("filter.type", "type 取类名，例如 \"Button\"、\"LineEdit\""));
		}
		if (filter.has("text") && !_read_string(filter["text"], text_filter)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("filter.text 必须是字符串"),
					_err("filter.text", "text 取按钮上显示的文字（子串匹配）"));
		}
	}

	String set_text;
	bool want_set_text = false;
	if (args.has("properties")) {
		const Dictionary props = args["properties"];
		static const char *const allowed[] = { "set_text" };
		String bad;
		if (!_check_keys(props, allowed, 1, bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("properties 不支持键 %s"), bad),
					_err_runtime("properties." + bad, "properties 只接受 {set_text: string}"));
		}
		if (props.has("set_text")) {
			if (!_read_string(props["set_text"], set_text)) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						String::utf8("properties.set_text 必须是字符串"),
						_err("properties.set_text", "set_text 是要写进同容器输入框的文本"));
			}
			want_set_text = true;
		}
	}

	EditorNode *editor = EditorNode::get_singleton();
	if (editor == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("编辑器还没起来"),
				_err("name", "等编辑器初始化完成再调"));
	}

	LocalVector<Control *> controls;
	_collect_controls(editor, controls);

	LocalVector<Control *> matches;
	for (Control *control : controls) {
		if (control == nullptr || !control->is_visible_in_tree()) {
			continue;
		}
		if (!type_filter.is_empty() && !control->is_class(type_filter)) {
			continue;
		}
		if (!_control_under(control, scope)) {
			continue;
		}
		const String label = _control_label(control);
		const String node_name = String(control->get_name());
		bool hit = node_name.to_lower() == name.to_lower() || label.to_lower() == name.to_lower();
		if (!text_filter.is_empty()) {
			hit = hit && label.to_lower().contains(text_filter.to_lower());
		}
		if (hit) {
			matches.push_back(control);
		}
	}

	if (matches.is_empty()) {
		Array candidates;
		for (Control *control : controls) {
			if (control == nullptr || !control->is_visible_in_tree()) {
				continue;
			}
			if (!_control_under(control, scope)) {
				continue;
			}
			if (Object::cast_to<BaseButton>(control) == nullptr) {
				continue;
			}
			// 上限给 200 而不是 40：编辑器的按钮按控件树顺序排，停靠面板里的
			// 按钮往往排在最后，40 条会把它们全截掉 —— 明明能找到却说找不到，
			// 比不列候选更糟。
			if (int(candidates.size()) >= 200) {
				break;
			}
			candidates.push_back(_control_label(control));
		}
		Dictionary data = _err("name", "name 用控件的节点名或按钮文字。候选见 data.candidates（当前范围内的全部按钮文字）");
		data["candidates"] = candidates;
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("找不到控件 %s（范围内共 %d 个按钮）"), name, int(candidates.size())), data);
	}

	if (matches.size() > 1) {
		Array candidates;
		for (Control *control : matches) {
			if (int(candidates.size()) >= 40) {
				break;
			}
			candidates.push_back(vformat(String::utf8("%s（%s）"), _control_label(control), String(control->get_name())));
		}
		Dictionary data = _err("name", "用 filter.under / filter.type / filter.text 缩小到唯一一个");
		data["candidates"] = candidates;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("控件 %s 匹配到 %d 个"), name, int(matches.size())), data);
	}

	Control *target = matches[0];
	BaseButton *button = Object::cast_to<BaseButton>(target);
	const bool is_pressable = button != nullptr;

	// 目标不是按钮、又要求"按下" → 明确拒绝。写文本用 properties.set_text +
	// 让 target 是输入框本身是允许的（方便先填后按分两步做）。
	if (!is_pressable && !want_set_text) {
		Dictionary data = _err("name", "这个控件不是按钮。要写文本请给 properties.set_text；要按按钮请用按钮的控件名");
		data["control"] = String(target->get_name());
		data["type"] = target->get_class();
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("控件 %s 是 %s，不是按钮"), String(target->get_name()), target->get_class()), data);
	}
	if (is_pressable && button->is_disabled()) {
		Dictionary data = _err("name", "按钮当前是禁用的。多半是前置条件没满足（例如输入框还空着）——先把文本填进去再按");
		data["control"] = String(target->get_name());
		const String button_text = _control_label(button);
		data["text"] = button_text;
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("按钮\"%s\"处于禁用状态"), button_text), data);
	}

	// 找"同容器里的输入框"：先看目标自身，再看它的父节点子树。
	LineEdit *line_edit = Object::cast_to<LineEdit>(target);
	if (want_set_text && line_edit == nullptr) {
		Node *parent = target->get_parent();
		if (parent != nullptr) {
			LocalVector<Control *> siblings;
			_collect_controls(parent, siblings);
			for (Control *candidate : siblings) {
				if (candidate == target) {
					continue;
				}
				if (LineEdit *le = Object::cast_to<LineEdit>(candidate)) {
					if (line_edit != nullptr) {
						// 一个容器里多个输入框是歧义的：宁可让调用方显式指名字，
						// 也不要猜"它大概想填第一个"。
						Dictionary data = _err("properties.set_text", "同容器里有多个输入框，无法确定填哪个。改成对输入框本身调用（name 用输入框的控件名）");
						data["control"] = String(target->get_name());
						return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
								String::utf8("目标容器里不止一个输入框"), data);
					}
					line_edit = le;
				}
			}
		}
	}
	if (want_set_text && line_edit == nullptr) {
		Dictionary data = _err("properties.set_text", "同容器里找不到输入框。可以先对输入框本身调用（name 用输入框的控件名），再单独按按钮");
		data["control"] = String(target->get_name());
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("控件 %s 旁边没有输入框可填"), String(target->get_name())), data);
	}

	if (p_ctx.dry_run) {
		Dictionary result;
		result["control"] = String(target->get_name());
		result["type"] = target->get_class();
		result["text"] = _control_label(target);
		result["pressable"] = is_pressable;
		result["dry_run"] = true;
		if (want_set_text) {
			result["would_set_text"] = set_text;
			result["text_target"] = String(line_edit->get_name());
		}
		return ToolOutcome::success(result);
	}

	Dictionary result;
	result["control"] = String(target->get_name());
	result["type"] = target->get_class();
	result["text"] = _control_label(target);

	if (want_set_text) {
		line_edit->set_text(set_text);
		result["set_text"] = set_text;
		result["text_target"] = String(line_edit->get_name());
	}

	if (is_pressable) {
		button->emit_signal(SNAME("pressed"));
		result["pressed"] = true;
		// 按钮处理器可能把按钮自己禁掉或隐藏（发送后就地清空输入框），
		// 所以按下后再读一次状态，让调用方知道它现在还在不在。
		result["still_enabled"] = !button->is_disabled();
		result["snapshot_after"] = _snapshot_after(p_ctx);
	} else {
		result["pressed"] = false;
	}
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// T2：editor_ui.menu.run
//
// menu.list 只能"看"，command.run 只能覆盖命令面板里注册的键。纯菜单项
//（Save Scene / Project Settings / Quit 等）在这两者之间掉进了缝里。
// PopupMenu::activate_item 是引擎自己执行菜单项的那条路（popup_menu.cpp:3184），
// 等价于用户点它；代价是它也会执行 Save/Quit 这类动作，所以风险门必须与
// command.run 一致：destructive 要确认门 token，opens_dialog 要 allow_risk。
// ---------------------------------------------------------------------------
struct MenuHit {
	PopupMenu *popup = nullptr;
	int index = -1;
	int id = 0;
	String path;
	String text;
	bool disabled = false;
};

static void _menu_hits_by_text(PopupMenu *p_menu, const Vector<String> &p_segments,
		int p_segment, const String &p_prefix, Vector<MenuHit> &r_out) {
	if (p_menu == nullptr || p_segment >= p_segments.size()) {
		return;
	}
	const String wanted = p_segments[p_segment].strip_edges().to_lower();
	for (int i = 0; i < p_menu->get_item_count(); i++) {
		if (p_menu->is_item_separator(i)) {
			continue;
		}
		const String text = p_menu->get_item_text(i);
		const String path = p_prefix.is_empty() ? text : p_prefix + "/" + text;
		const bool is_last = p_segment == p_segments.size() - 1;
		if (text.to_lower() == wanted) {
			if (is_last) {
				MenuHit hit;
				hit.popup = p_menu;
				hit.index = i;
				hit.id = p_menu->get_item_id(i);
				hit.path = path;
				hit.text = text;
				hit.disabled = p_menu->is_item_disabled(i);
				r_out.push_back(hit);
			} else if (PopupMenu *sub = p_menu->get_item_submenu_node(i)) {
				_menu_hits_by_text(sub, p_segments, p_segment + 1, path, r_out);
			}
		} else if (p_segments.size() == 1) {
			// 没给路径时允许在子菜单里按文字找：用户通常只知道
			// "Save Scene"，不知道它在 File 的哪个子菜单下。
			if (PopupMenu *sub = p_menu->get_item_submenu_node(i)) {
				_menu_hits_by_text(sub, p_segments, p_segment, path, r_out);
			}
		}
	}
}

static void _menu_hits_by_id(PopupMenu *p_menu, int p_id, const String &p_prefix, Vector<MenuHit> &r_out) {
	if (p_menu == nullptr) {
		return;
	}
	for (int i = 0; i < p_menu->get_item_count(); i++) {
		if (p_menu->is_item_separator(i)) {
			continue;
		}
		const String text = p_menu->get_item_text(i);
		const String path = p_prefix.is_empty() ? text : p_prefix + "/" + text;
		if (p_menu->get_item_id(i) == p_id) {
			MenuHit hit;
			hit.popup = p_menu;
			hit.index = i;
			hit.id = p_id;
			hit.path = path;
			hit.text = text;
			hit.disabled = p_menu->is_item_disabled(i);
			r_out.push_back(hit);
		}
		if (PopupMenu *sub = p_menu->get_item_submenu_node(i)) {
			_menu_hits_by_id(sub, p_id, path, r_out);
		}
	}
}

static UiRisk _menu_risk(const MenuHit &p_hit, String &r_why) {
	const String text = p_hit.path.to_lower();
	static const char *const destructive[] = {
		"quit", "exit", "delete", "remove", "clear", "save", "save as", "export",
		"import", "reload", "discard", "overwrite", "reset", "new scene", "close"
	};
	for (const char *needle : destructive) {
		if (text.contains(needle)) {
			r_why = vformat(String::utf8("菜单项文字含 \"%s\"，可能写盘或丢弃未保存内容"), String(needle));
			return UiRisk::DESTRUCTIVE;
		}
	}
	static const char *const opens_dialog[] = {
		"settings", "preferences", "about", "export", "import", "project settings",
		"editor settings", "configure", "manage"
	};
	for (const char *needle : opens_dialog) {
		if (text.contains(needle)) {
			r_why = vformat(String::utf8("菜单项文字含 \"%s\"，通常会打开对话框"), String(needle));
			return UiRisk::OPENS_DIALOG;
		}
	}
	r_why = String::utf8("未命中风险表，按普通菜单项处理");
	return UiRisk::SAFE;
}

ToolOutcome _tool_menu_run(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	String menu_name;
	if (!_read_string(args["menu"], menu_name) || menu_name.strip_edges().is_empty()) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("menu 必须是非空字符串"),
				_err("menu", "menu 取菜单标题，例如 \"File\"、\"Project\"、\"Debug\"；editor_ui.menu.list 的 menus[].name"));
	}
	menu_name = menu_name.strip_edges();

	const bool has_item = args.has("item");
	const bool has_id = args.has("item_id");
	const bool has_index = args.has("index");
	if (!has_item && !has_id && !has_index) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("item / item_id / index 至少给一个"),
				_err("item", "item 取菜单项文字（可写 \"File/Save Scene\" 这样的路径），或 item_id/index"));
	}
	String item_text;
	if (has_item && !_read_string(args["item"], item_text)) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("item 必须是字符串"),
				_err("item", "item 取菜单项显示文字，例如 \"Save Scene\""));
	}
	const int item_id = has_id ? int(args["item_id"]) : 0;
	const int item_index = has_index ? int(args["index"]) : -1;

	EditorNode *editor = EditorNode::get_singleton();
	Control *gui_base = editor != nullptr ? editor->get_gui_base() : nullptr;
	if (gui_base == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("编辑器界面还没创建（可能在启动中）。"));
	}
	Vector<EditorMenuEntry> entries;
	_collect_editor_menu_entries(gui_base, entries);

	PopupMenu *popup = nullptr;
	Array available;
	for (const EditorMenuEntry &entry : entries) {
		available.push_back(entry.title);
		const String lower = entry.title.to_lower();
		const String wanted = menu_name.to_lower();
		if (popup == nullptr && (lower == wanted || lower.begins_with(wanted))) {
			popup = entry.popup;
		}
	}
	if (popup == nullptr) {
		Dictionary data = _err("menu", "menu 从 data.available 里取一个标题（不区分大小写）");
		data["available"] = available;
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("没有名为 \"%s\" 的菜单"), menu_name), data);
	}
	Vector<MenuHit> hits;
	if (has_id) {
		_menu_hits_by_id(popup, item_id, String(), hits);
	} else if (has_index) {
		if (item_index < 0 || item_index >= popup->get_item_count()) {
			Dictionary data = _err("index", "index 取 0..item_count-1；editor_ui.menu.list 的 items[].index");
			data["min"] = 0;
			data["max"] = popup->get_item_count() - 1;
			data["got"] = item_index;
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("index 超出菜单 \"%s\" 的条目范围"), menu_name), data);
		}
		if (popup->is_item_separator(item_index)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("index 指向分隔符，不是可执行菜单项"),
					_err("index", "换一个非分隔符的 index"));
		}
		MenuHit hit;
		hit.popup = popup;
		hit.index = item_index;
		hit.id = popup->get_item_id(item_index);
		hit.text = popup->get_item_text(item_index);
		hit.path = hit.text;
		hit.disabled = popup->is_item_disabled(item_index);
		hits.push_back(hit);
	} else {
		Vector<String> segments = item_text.split("/");
		Vector<String> cleaned;
		for (const String &segment : segments) {
			if (!segment.strip_edges().is_empty()) {
				cleaned.push_back(segment.strip_edges());
			}
		}
		if (cleaned.is_empty()) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("item 不能为空"),
					_err("item", "item 取菜单项文字，例如 \"Save Scene\""));
		}
		_menu_hits_by_text(popup, cleaned, 0, String(), hits);
	}

	if (hits.is_empty()) {
		Array candidates;
		// 只回菜单标题下的一层，提示足够具体又不会把 200 条全塞回来。
		for (int i = 0; i < popup->get_item_count() && int(candidates.size()) < 40; i++) {
			if (!popup->is_item_separator(i)) {
				candidates.push_back(popup->get_item_text(i));
			}
		}
		Dictionary data = _err("item", "item 用菜单项显示文字；候选见 data.candidates，或先用 editor_ui.menu.list 看完整路径");
		data["candidates"] = candidates;
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("菜单 \"%s\" 里找不到 item"), menu_name), data);
	}
	if (hits.size() > 1) {
		Array candidates;
		for (int i = 0; i < int(hits.size()) && i < 40; i++) {
			candidates.push_back(hits[i].path);
		}
		Dictionary data = _err("item", "匹配到多个菜单项；用 item 的完整路径（如 \"File/Save Scene\"）、item_id 或 index 指定唯一一个");
		data["candidates"] = candidates;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("菜单 \"%s\" 里匹配到 %d 个条目"), menu_name, int(hits.size())), data);
	}

	const MenuHit hit = hits[0];
	if (hit.disabled) {
		Dictionary data = _err("item", "这个菜单项当前是禁用的；先满足它的前置条件（例如先打开场景）");
		data["item"] = hit.path;
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("菜单项 \"%s\" 处于禁用状态"), hit.path), data);
	}

	bool allow_risk = false;
	if (args.has("allow_risk") && !_read_bool(args["allow_risk"], allow_risk)) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("allow_risk 必须是布尔值"),
				_err("allow_risk", "allow_risk 取 true/false"));
	}
	String risk_why;
	const UiRisk risk = _menu_risk(hit, risk_why);
	const bool blocked = !p_ctx.dry_run && !p_ctx.confirmed &&
			(risk == UiRisk::DESTRUCTIVE ||
					(risk == UiRisk::OPENS_DIALOG && !allow_risk));
	if (blocked) {
		Dictionary data;
		data["menu"] = menu_name;
		data["item"] = hit.path;
		data["risk"] = String(_ui_risk_name(risk));
		data["risk_why"] = risk_why;
		if (risk == UiRisk::DESTRUCTIVE) {
			data["confirm_request"] = vformat(String::utf8("执行菜单项 %s/%s（风险：%s）"),
					menu_name, hit.path, String(_ui_risk_name(risk)));
			data["fix"] = String::utf8("这条菜单项可能写盘或丢弃未保存内容。确认要这么做，就按协议把 data.confirm_token 原样放进下一次 tools.call 的 params.confirm（30 秒内有效，且参数不能改）");
			return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
					vformat(String::utf8("菜单项 \"%s/%s\" 有破坏性（%s），需要用户确认"),
							menu_name, hit.path, risk_why), data);
		}
		data["fix"] = String::utf8("这个菜单项会打开对话框。确认它不会把编辑器卡住，就再调一次并带 allow_risk=true");
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				vformat(String::utf8("菜单项 \"%s/%s\" 会打开对话框（%s），需要 allow_risk=true"),
						menu_name, hit.path, risk_why), data);
	}

	Dictionary result;
	result["menu"] = menu_name;
	result["item"] = hit.path;
	result["id"] = hit.id;
	result["index"] = hit.index;
	result["text"] = hit.text;
	result["risk"] = String(_ui_risk_name(risk));
	if (p_ctx.dry_run) {
		result["would_run"] = true;
		return ToolOutcome::success(result);
	}

	hit.popup->activate_item(hit.index);
	result["ran"] = true;
	result["snapshot_after"] = _snapshot_after(p_ctx);
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// T2：editor_ui.control.select
//
// control.press 只覆盖 Button；面板里的 Tree / ItemList / OptionButton / TabBar
// 需要"选中第 N 项"而不是"按下"。这里只做选择，不伪造鼠标事件：TreeItem::select
// 会走 Tree::item_selected，ItemList/OptionButton 的 select() 本身不发信号（读
// 引擎实现确认），所以补一次 item_selected；TabBar::set_current_tab 自己会发
// tab_selected。这样编辑器里挂在这些信号上的面板刷新逻辑会真的跑起来。
// ---------------------------------------------------------------------------
static Control *_find_named_control(Control *p_root, const String &p_name, const String &p_scope,
		const String &p_type, Array &r_candidates) {
	LocalVector<Control *> controls;
	_collect_controls(p_root, controls);
	LocalVector<Control *> matches;
	const String wanted = p_name.to_lower();
	for (Control *control : controls) {
		if (control == nullptr || !control->is_visible_in_tree()) {
			continue;
		}
		if (!p_type.is_empty() && !control->is_class(p_type)) {
			continue;
		}
		if (!_control_under(control, p_scope)) {
			continue;
		}
		const String label = _control_label(control);
		if (String(control->get_name()).to_lower() == wanted || label.to_lower() == wanted) {
			matches.push_back(control);
		}
	}
	if (matches.size() == 1) {
		return matches[0];
	}
	for (Control *control : matches) {
		if (int(r_candidates.size()) >= 40) {
			break;
		}
		r_candidates.push_back(vformat(String::utf8("%s（%s）"), _control_label(control), String(control->get_name())));
	}
	return nullptr;
}

static TreeItem *_tree_item_at(Tree *p_tree, int p_index) {
	if (p_tree == nullptr || p_tree->get_root() == nullptr || p_index < 0) {
		return nullptr;
	}
	TreeItem *item = p_tree->get_root();
	for (int i = 0; item != nullptr && i < p_index; i++) {
		item = item->get_next_in_tree();
	}
	return item;
}

static TreeItem *_tree_item_by_text(Tree *p_tree, const String &p_text, bool &r_ambiguous) {
	r_ambiguous = false;
	if (p_tree == nullptr || p_tree->get_root() == nullptr) {
		return nullptr;
	}
	const String wanted = p_text.to_lower();
	TreeItem *found = nullptr;
	int matches = 0;
	for (TreeItem *item = p_tree->get_root(); item != nullptr; item = item->get_next_in_tree()) {
		for (int column = 0; column < p_tree->get_columns(); column++) {
			const String text = item->get_text(column);
			if (text.to_lower() == wanted) {
				matches++;
				if (found == nullptr) {
					found = item;
				}
			}
		}
	}
	if (matches > 1) {
		r_ambiguous = true;
	}
	return found;
}

ToolOutcome _tool_control_select(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	String name;
	if (!_read_string(args["name"], name) || name.strip_edges().is_empty()) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("name 必须是非空字符串"),
				_err("name", "name 取控件名或显示文字；先用 editor_ui.control.list 找"));
	}
	name = name.strip_edges();

	String scope;
	String type_filter;
	if (args.has("filter")) {
		const Dictionary filter = args["filter"];
		static const char *const allowed[] = { "under", "type" };
		String bad;
		if (!_check_keys(filter, allowed, 2, bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("filter 不支持键 %s"), bad),
					_err_runtime("filter." + bad, "filter 只接受 {under, type}"));
		}
		if (filter.has("under") && !_read_string(filter["under"], scope)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("filter.under 必须是字符串"),
					_err("filter.under", "under 取祖先面板名"));
		}
		if (filter.has("type") && !_read_string(filter["type"], type_filter)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("filter.type 必须是字符串"),
					_err("filter.type", "type 取类名，例如 \"Tree\""));
		}
	}

	if (!args.has("item")) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("item 是必填项"),
				_err("item", "item 取 {index: int} 或 {text: \"...\"}，Tree 可再给 column"));
	}
	const Dictionary item = args["item"];
	static const char *const allowed_item[] = { "index", "text", "column" };
	String bad_item;
	if (!_check_keys(item, allowed_item, 3, bad_item)) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("item 不支持键 %s"), bad_item),
				_err_runtime("item." + bad_item, "item 只接受 {index, text, column}"));
	}
	const bool has_index = item.has("index");
	const bool has_text = item.has("text");
	if (has_index == has_text) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("item.index 与 item.text 必须二选一"),
				_err("item", "给 index（0 起）或 text（显示文字）之一"));
	}
	const int index = has_index ? int(item["index"]) : -1;
	String item_text;
	if (has_text && !_read_string(item["text"], item_text)) {
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("item.text 必须是字符串"),
				_err("item.text", "text 取列表项显示文字"));
	}
	const int column = item.has("column") ? int(item["column"]) : 0;

	EditorNode *editor = EditorNode::get_singleton();
	Control *gui_base = editor != nullptr ? editor->get_gui_base() : nullptr;
	if (gui_base == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("编辑器界面还没创建（可能在启动中）。"));
	}

	Array candidates;
	Control *target = _find_named_control(gui_base, name, scope, type_filter, candidates);
	if (target == nullptr) {
		Dictionary data = _err("name", "用 editor_ui.control.list 的 controls[].name/label 精确指定；候选见 data.candidates");
		data["candidates"] = candidates;
		return ToolOutcome::failure(candidates.is_empty() ? rpc::ErrorCode::NotFound : rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("找不到唯一控件 \"%s\""), name), data);
	}

	Tree *tree = Object::cast_to<Tree>(target);
	ItemList *item_list = Object::cast_to<ItemList>(target);
	OptionButton *option = Object::cast_to<OptionButton>(target);
	TabBar *tabs = Object::cast_to<TabBar>(target);
	if (tree == nullptr && item_list == nullptr && option == nullptr && tabs == nullptr) {
		Dictionary data = _err("name", "control.select 只处理 Tree / ItemList / OptionButton / TabBar；按钮用 control.press");
		data["control"] = String(target->get_name());
		data["type"] = target->get_class();
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("控件 %s 是 %s，不支持 select"), String(target->get_name()), target->get_class()), data);
	}

	Control *selected_control = target;
	int selected_index = index;
	String selected_text = item_text;
	if (tree != nullptr) {
		TreeItem *tree_item = nullptr;
		if (has_text) {
			bool ambiguous = false;
			tree_item = _tree_item_by_text(tree, item_text, ambiguous);
			if (ambiguous) {
				return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						vformat(String::utf8("Tree 里有多项文字是 \"%s\"；改用 item.index"), item_text),
						_err("item.text", "文字重名时用 item.index（从根节点 0 开始按树序）"));
			}
		} else {
			tree_item = _tree_item_at(tree, index);
		}
		if (tree_item == nullptr) {
			Dictionary data = _err("item", "用 item.index（从根节点 0 开始按树序）或 item.text（唯一的显示文字）");
			data["got_index"] = index;
			data["got_text"] = item_text;
			return ToolOutcome::failure(rpc::ErrorCode::NotFound,
					String::utf8("Tree 里找不到目标项"), data);
		}
		if (column < 0 || column >= tree->get_columns()) {
			Dictionary data = _err("item.column", "column 取 0..columns-1；control.list 的 columns 字段");
			data["min"] = 0;
			data["max"] = tree->get_columns() - 1;
			data["got"] = column;
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("Tree 列号越界"), data);
		}
		selected_index = -1;
		for (TreeItem *it = tree->get_root(); it != nullptr; it = it->get_next_in_tree()) {
			selected_index++;
			if (it == tree_item) {
				break;
			}
		}
		selected_text = tree_item->get_text(column);
		if (p_ctx.dry_run) {
			Dictionary result;
			result["control"] = String(target->get_name());
			result["type"] = target->get_class();
			result["index"] = selected_index;
			result["text"] = selected_text;
			result["column"] = column;
			result["would_select"] = true;
			return ToolOutcome::success(result);
		}
		tree_item->select(column, true);
		target->grab_focus();
	} else if (item_list != nullptr) {
		int idx = index;
		if (has_text) {
			idx = -1;
			for (int i = 0; i < item_list->get_item_count(); i++) {
				if (item_list->get_item_text(i).to_lower() == item_text.to_lower()) {
					idx = i;
					break;
				}
			}
		}
		if (idx < 0 || idx >= item_list->get_item_count()) {
			Dictionary data = _err("item", "index 取 0..item_count-1；control.list 的 item_count");
			data["min"] = 0;
			data["max"] = item_list->get_item_count() - 1;
			data["got_index"] = idx;
			data["got_text"] = item_text;
			return ToolOutcome::failure(rpc::ErrorCode::NotFound,
					String::utf8("ItemList 里找不到目标项"), data);
		}
		selected_index = idx;
		selected_text = item_list->get_item_text(idx);
		if (p_ctx.dry_run) {
			Dictionary result;
			result["control"] = String(target->get_name());
			result["type"] = target->get_class();
			result["index"] = idx;
			result["text"] = selected_text;
			result["would_select"] = true;
			return ToolOutcome::success(result);
		}
		item_list->select(idx, true);
		item_list->emit_signal(SNAME("item_selected"), idx);
		target->grab_focus();
	} else if (option != nullptr) {
		int idx = index;
		if (has_text) {
			idx = -1;
			for (int i = 0; i < option->get_item_count(); i++) {
				if (option->get_item_text(i).to_lower() == item_text.to_lower()) {
					idx = i;
					break;
				}
			}
		}
		if (idx < 0 || idx >= option->get_item_count()) {
			Dictionary data = _err("item", "index 取 0..item_count-1；control.list 的 item_count");
			data["min"] = 0;
			data["max"] = option->get_item_count() - 1;
			data["got_index"] = idx;
			data["got_text"] = item_text;
			return ToolOutcome::failure(rpc::ErrorCode::NotFound,
					String::utf8("OptionButton 里找不到目标项"), data);
		}
		selected_index = idx;
		selected_text = option->get_item_text(idx);
		if (p_ctx.dry_run) {
			Dictionary result;
			result["control"] = String(target->get_name());
			result["type"] = target->get_class();
			result["index"] = idx;
			result["text"] = selected_text;
			result["would_select"] = true;
			return ToolOutcome::success(result);
		}
		option->select(idx);
		// OptionButton::select 只改内部状态，不发信号（option_button.cpp 的
		// _select(p_idx, false)）；补一次 item_selected，编辑器里挂的处理器才会跑。
		option->emit_signal(SNAME("item_selected"), idx);
		target->grab_focus();
	} else {
		int idx = index;
		if (has_text) {
			idx = -1;
			for (int i = 0; i < tabs->get_tab_count(); i++) {
				if (tabs->get_tab_title(i).to_lower() == item_text.to_lower()) {
					idx = i;
					break;
				}
			}
		}
		if (idx < 0 || idx >= tabs->get_tab_count()) {
			Dictionary data = _err("item", "index 取 0..item_count-1；control.list 的 item_count");
			data["min"] = 0;
			data["max"] = tabs->get_tab_count() - 1;
			data["got_index"] = idx;
			data["got_text"] = item_text;
			return ToolOutcome::failure(rpc::ErrorCode::NotFound,
					String::utf8("TabBar 里找不到目标页"), data);
		}
		selected_index = idx;
		selected_text = tabs->get_tab_title(idx);
		if (p_ctx.dry_run) {
			Dictionary result;
			result["control"] = String(target->get_name());
			result["type"] = target->get_class();
			result["index"] = idx;
			result["text"] = selected_text;
			result["would_select"] = true;
			return ToolOutcome::success(result);
		}
		tabs->set_current_tab(idx);
		target->grab_focus();
	}

	Dictionary result;
	result["control"] = String(selected_control->get_name());
	result["type"] = selected_control->get_class();
	result["index"] = selected_index;
	result["text"] = selected_text;
	result["selected"] = true;
	result["snapshot_after"] = _snapshot_after(p_ctx);
	return ToolOutcome::success(result);
}

#endif // TOOLS_ENABLED

} // namespace editor_ui_detail
} // namespace agenthost
