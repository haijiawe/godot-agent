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
#pragma once

// ---------------------------------------------------------------------------
// editor_ui 的"这个动作危不危险"判定：对话框在哪儿 + 命令的风险分级
//
// 为什么单独一个头文件：
//   1. `docs/10-directory-rules.md` 规则 7（单文件 ≤1500 行）与规则 3（≤15 个子项）——
//      拆成两个文件会让 tools/builtin 变成 16 个子项，所以这两块留在一个文件里；
//   2. 它们本来就是同一件事的两半：`command.run` 要靠"有没有对话框"判断
//      destructive，`dialog.accept` 要靠同一套判据决定要不要签字。
//      放在一起，改判据时不会只改一半。
//   3. 这张风险表是**人工核对过的数据**（每个键都对着上游
//      `ED_SHORTCUT_AND_COMMAND(...)` 注册点核过），与周围的机械 helper 混在一起
//      时，改表的人很容易顺手改了别的；分开之后 diff 一眼能看出动的是哪一类。
//
// 本文件被 `editor_ui_internal.h` 在**命名空间内部**include（在它依赖的
// `_check_keys` / `_err` 等 helper 之后），所以这里不自己开 namespace，
// 也不要在这里 include 需要晚于本文件定义的东西。
// ---------------------------------------------------------------------------

#ifdef TOOLS_ENABLED

#include "core/io/file_access.h"
#include "core/string/ustring.h"
#include "core/templates/local_vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

#include "editor/editor_interface.h"
#include "scene/gui/base_button.h"
#include "scene/gui/button.h"
#include "scene/gui/file_dialog.h"
#include "scene/gui/line_edit.h"
#include "scene/main/node.h"
#include "scene/main/window.h"

// ===========================================================================
// 对话框
// ===========================================================================

inline void _collect_windows_recursive(Node *p_node, LocalVector<Window *> &r_out, int &r_visited, int p_max_nodes) {
	if (p_node == nullptr || r_visited >= p_max_nodes) {
		return;
	}
	r_visited++;
	if (Window *w = Object::cast_to<Window>(p_node)) {
		r_out.push_back(w);
	}
	const int child_count = p_node->get_child_count();
	for (int i = 0; i < child_count; i++) {
		_collect_windows_recursive(p_node->get_child(i), r_out, r_visited, p_max_nodes);
	}
}

// 所有窗口（含对话框）。跳过编辑器根窗口本身——它不是"弹出来的东西"。
inline void _collect_windows(LocalVector<Window *> &r_out) {
	SceneTree *tree = SceneTree::get_singleton();
	if (tree == nullptr) {
		return;
	}
	Window *root = tree->get_root();
	int visited = 0;
	const int child_count = root != nullptr ? root->get_child_count() : 0;
	for (int i = 0; i < child_count; i++) {
		_collect_windows_recursive(root->get_child(i), r_out, visited, 20000);
	}
}

inline String _dialog_kind(Window *p_window) {
	const String cls = String(p_window->get_class());
	if (cls.contains("FileDialog") || cls.contains("EditorFileDialog")) {
		return "file";
	}
	if (Object::cast_to<ConfirmationDialog>(p_window) != nullptr) {
		return "confirm";
	}
	if (Object::cast_to<AcceptDialog>(p_window) != nullptr) {
		return "alert";
	}
	if (p_window->is_popup()) {
		return "popup";
	}
	return "window";
}

inline Dictionary _dialog_to_dict(Window *p_window) {
	Dictionary d;
	d["id"] = String::num_int64((int64_t)p_window->get_instance_id());
	d["title"] = p_window->get_title();
	d["kind"] = _dialog_kind(p_window);
	d["visible"] = p_window->is_visible();
	d["exclusive"] = p_window->is_exclusive();
	d["transient"] = p_window->is_transient();

	if (AcceptDialog *ad = Object::cast_to<AcceptDialog>(p_window)) {
		d["ok_text"] = ad->get_ok_button_text();
		if (Button *ok = ad->get_ok_button()) {
			d["ok"] = ok->get_text();
		}
		if (ConfirmationDialog *cd = Object::cast_to<ConfirmationDialog>(p_window)) {
			d["cancel_text"] = cd->get_cancel_button_text();
			if (Button *cancel = cd->get_cancel_button()) {
				d["cancel"] = cancel->get_text();
			}
		}
		Label *label = ad->get_label();
		if (label != nullptr) {
			d["text"] = label->get_text();
		}
	}
	return d;
}

inline bool _dialog_matches_name(Window *p_window, const String &p_name, bool &r_ambiguous) {
	const String title = p_window->get_title();
	if (title == p_name) {
		return true;
	}
	const String id = String::num_int64((int64_t)p_window->get_instance_id());
	if (id == p_name) {
		return true;
	}
	// 允许用 id 的短形式（最后 6 位）：LLM 抄长数字容易抄错一位。
	if (p_name.length() >= 4 && id.ends_with(p_name)) {
		r_ambiguous = true;
		return true;
	}
	return false;
}

// 收集一个窗口里的所有 Button / LineEdit。
//
// 为什么不用 AcceptDialog::get_ok_button()/get_cancel_button()：
// 自定义对话框（EditorFileDialog、导出面板）的按钮不是通过 _add_button 建的，
// 只能按控件树找。深度上限与 _collect_windows 一致（20000 个节点），
// 防止某个野生对话框把自己的子树做成环。
inline void _collect_dialog_buttons_recursive(Node *p_node, LocalVector<Button *> &r_out, int &r_visited, int p_max_nodes) {
	if (p_node == nullptr || r_visited >= p_max_nodes) {
		return;
	}
	r_visited++;
	if (Button *b = Object::cast_to<Button>(p_node)) {
		r_out.push_back(b);
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_collect_dialog_buttons_recursive(p_node->get_child(i), r_out, r_visited, p_max_nodes);
	}
}

inline void _collect_dialog_buttons(Window *p_window, LocalVector<Button *> &r_out) {
	int visited = 0;
	_collect_dialog_buttons_recursive(p_window, r_out, visited, 20000);
}

inline void _collect_line_edits_recursive(Node *p_node, LocalVector<LineEdit *> &r_out, int &r_visited, int p_max_nodes) {
	if (p_node == nullptr || r_visited >= p_max_nodes) {
		return;
	}
	r_visited++;
	if (LineEdit *le = Object::cast_to<LineEdit>(p_node)) {
		r_out.push_back(le);
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_collect_line_edits_recursive(p_node->get_child(i), r_out, r_visited, p_max_nodes);
	}
}

// 按控件树顺序收集输入框。fill 里的 "line_edit_N" 就按这个顺序取第 N 个 ——
// 这是给"我不知道这些输入框叫什么名字"的调用方准备的退路；知道名字的应该
// 直接用控件名，比序号稳定。
inline void _collect_line_edits(Window *p_window, LocalVector<LineEdit *> &r_out) {
	int visited = 0;
	_collect_line_edits_recursive(p_window, r_out, visited, 20000);
}

// 按控件树顺序收集所有 Control。
//
// 与 _collect_dialog_buttons 的区别：那个只认 Button 且只在一个对话框里找；
// 这里要覆盖整个编辑器窗口树，因为 agent 面板的按钮既不在对话框里、也不在
// 3D 视口的 surface 上。深度上限同样是 20000 个节点。
inline void _collect_controls_recursive(Node *p_node, LocalVector<Control *> &r_out, int &r_visited, int p_max_nodes) {
	if (p_node == nullptr || r_visited >= p_max_nodes) {
		return;
	}
	r_visited++;
	if (Control *c = Object::cast_to<Control>(p_node)) {
		r_out.push_back(c);
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_collect_controls_recursive(p_node->get_child(i), r_out, r_visited, p_max_nodes);
	}
}

inline void _collect_controls(Node *p_root, LocalVector<Control *> &r_out) {
	int visited = 0;
	_collect_controls_recursive(p_root, r_out, visited, 20000);
}

// 控件的"人读名字"：按钮优先给显示文字，其次给控件名。
inline String _control_label(Control *p_control) {
	if (p_control == nullptr) {
		return String();
	}
	if (Button *b = Object::cast_to<Button>(p_control)) {
		const String text = b->get_text().strip_edges();
		if (!text.is_empty()) {
			return text;
		}
	}
	return String(p_control->get_name());
}

// 这个控件的祖先里有没有名字（或标题）匹配 p_scope 的节点。
// 用途：区分"面板里的发送按钮"和别处的同名按钮。
inline bool _control_under(Control *p_control, const String &p_scope) {
	if (p_control == nullptr || p_scope.is_empty()) {
		return true;
	}
	const String needle = p_scope.strip_edges().to_lower();
	for (Node *n = p_control; n != nullptr; n = n->get_parent()) {
		if (String(n->get_name()).to_lower() == needle) {
			return true;
		}
		if (Window *w = Object::cast_to<Window>(n)) {
			if (w->get_title().to_lower() == needle || w->get_title().to_lower().contains(needle)) {
				return true;
			}
		}
		if (EditorDock *d = Object::cast_to<EditorDock>(n)) {
			if (_dock_title(d).to_lower() == needle || _dock_title(d).to_lower().contains(needle)) {
				return true;
			}
		}
	}
	return false;
}

// 找对话框。重名时要求用 id —— 两个同名对话框里点错一个的后果是"确定"到
// 另一个上，属不可接受的不确定性。
inline Window *_find_dialog(const String &p_name, bool &r_ambiguous, Array &r_candidates) {
	LocalVector<Window *> windows;
	_collect_windows(windows);
	Window *found = nullptr;
	int matches = 0;
	for (Window *w : windows) {
		if (w == nullptr || Object::cast_to<AcceptDialog>(w) == nullptr) {
			continue;
		}
		bool ambiguous = false;
		if (_dialog_matches_name(w, p_name, ambiguous)) {
			matches++;
			if (found == nullptr) {
				found = w;
			}
			r_candidates.push_back(String::num_int64((int64_t)w->get_instance_id()));
		}
	}
	if (matches > 1) {
		r_ambiguous = true;
	}
	return found;
}

inline bool _any_dialog_visible() {
	LocalVector<Window *> windows;
	_collect_windows(windows);
	for (Window *w : windows) {
		if (w != nullptr && Object::cast_to<AcceptDialog>(w) != nullptr && w->is_visible()) {
			return true;
		}
	}
	return false;
}

// ---------------------------------------------------------------------------
// 命令的风险分级：command.list 报出来，command.run 据此拦截。
//
// 为什么必须有一张表，而不是"看键名猜"：
//   键名完全不统一 —— `editor/editor_2d` 只是切主屏幕，
//   `editor/save_all_scenes` 会写盘，`editor/clear_project_cache` 删掉整个
//   项目的导入缓存。按子串猜既漏（clear 不在 save/delete 里）又误伤。
//
// 表里的键都是从上游 `ED_SHORTCUT_AND_COMMAND(...)` 的实际注册点扒下来的
// （editor/editor_node.cpp:9076-9178 一带、editor/editor_log.cpp:493 等），
// 不是编的。表外的键按启发式兜底，并在回包里把 risk_source 标成
// "heuristic" —— 调用方有权知道这一条不是权威结论。
// ---------------------------------------------------------------------------
enum class UiRisk {
	SAFE,
	OPENS_DIALOG,
	DESTRUCTIVE,
};

inline const char *_ui_risk_name(UiRisk p_risk) {
	switch (p_risk) {
		case UiRisk::OPENS_DIALOG:
			return "opens_dialog";
		case UiRisk::DESTRUCTIVE:
			return "destructive";
		case UiRisk::SAFE:
		default:
			return "safe";
	}
}

struct UiRiskEntry {
	const char *key;
	UiRisk risk;
	const char *why;
};

// 只登记"不是 safe"的：safe 是默认值，把 76 条全写进来只会让这张表更容易漏。
inline const UiRiskEntry *_command_risk_table(int &r_count) {
	static const UiRiskEntry table[] = {
		// —— 会写盘、会丢未保存内容、会改项目 ——
		{ "editor/save_scene", UiRisk::DESTRUCTIVE, "直接覆盖场景文件；写盘之后旧的磁盘内容就没了" },
		{ "editor/save_scene_as", UiRisk::DESTRUCTIVE, "另存为会新建或覆盖一个 .tscn 文件" },
		{ "editor/save_all_scenes", UiRisk::DESTRUCTIVE, "一次覆盖所有已修改的场景文件" },
		{ "editor/close_scene", UiRisk::DESTRUCTIVE, "关场景时若有未保存修改会弹是否保存，选错即丢改动" },
		{ "editor/close_all_scenes", UiRisk::DESTRUCTIVE, "同上，而且是全部场景" },
		{ "editor/file_quit", UiRisk::DESTRUCTIVE, "退出编辑器，未保存内容按对话框选择处理" },
		{ "editor/quit_to_project_list", UiRisk::DESTRUCTIVE, "关项目回项目管理器" },
		{ "editor/reload_saved_scene", UiRisk::DESTRUCTIVE, "丢弃内存里的修改，重新从磁盘加载" },
		{ "editor/reload_current_project", UiRisk::DESTRUCTIVE, "重载整个项目（会先关掉当前所有场景）" },
		{ "editor/clear_project_cache", UiRisk::DESTRUCTIVE, "删掉项目的导入缓存目录，之后要重新导入所有资源" },
		{ "editor/upgrade_project", UiRisk::DESTRUCTIVE, "按新版本重写 project.godot 与场景格式，不可逆" },
		// 注：上游 editor_node.cpp:9205 确实用 ED_SHORTCUT_AND_COMMAND 注册了
		// editor/download_project_source，但它没被刷进命令面板（真机 command.list 的 80 条里
		// 没有它），而 command.run 走面板，所以这个键永远到不了。表里留着它会让
		// “风险表是面板命令的子集”这条不变量失真，等上游修好再放回来。
		{ "editor/export", UiRisk::DESTRUCTIVE, "导出会写包文件，且通常先弹导出对话框" },
		{ "editor/replace_in_files", UiRisk::DESTRUCTIVE, "在文件中替换会真的改文件" },

		// —— 会弹模态对话框 / 打开新窗口 ——
		{ "editor/new_scene", UiRisk::OPENS_DIALOG, "弹新建场景选择框" },
		{ "editor/new_inherited_scene", UiRisk::OPENS_DIALOG, "弹继承场景选择框" },
		{ "editor/open_scene", UiRisk::OPENS_DIALOG, "弹文件对话框" },
		{ "editor/quick_open_scene", UiRisk::OPENS_DIALOG, "弹快速打开列表，等用户输入" },
		{ "editor/quick_open_script", UiRisk::OPENS_DIALOG, "弹快速打开列表，等用户输入" },
		{ "editor/reopen_closed_scene", UiRisk::OPENS_DIALOG, "弹最近关闭列表" },
		{ "editor/project_settings", UiRisk::OPENS_DIALOG, "打开项目设置面板（会切走焦点）" },
		{ "editor/editor_settings", UiRisk::OPENS_DIALOG, "打开编辑器设置面板" },
		{ "editor/find_in_files", UiRisk::OPENS_DIALOG, "打开在文件中查找面板" },
		{ "editor/take_screenshot", UiRisk::OPENS_DIALOG, "写一张截图到磁盘，并可能弹出保存位置" },
		{ "editor/template_generator/generate", UiRisk::OPENS_DIALOG, "实测会连弹两个对话框（项目设置提示 + 文件对话框），headless 下会一直悬着" },
		{ "editor/run_project", UiRisk::OPENS_DIALOG, "启动游戏子进程，编辑器进入运行态" },
		{ "editor/run_current_scene", UiRisk::OPENS_DIALOG, "启动当前场景，编辑器进入运行态" },
		{ "editor/run_specific_scene", UiRisk::OPENS_DIALOG, "先弹场景选择框再运行" },
	};
	r_count = int(sizeof(table) / sizeof(table[0]));
	return table;
}

// 兜底启发式：只在表里查不到时用。
//
// 判据比"contains(save)"更保守一点：宁可多要一次确认，也不要让 agent 悄悄
// 覆盖用户的文件。误报的代价是 agent 多问一句；漏报的代价是用户的工作没了。
inline UiRisk _command_risk(const String &p_key, String &r_why, String &r_source) {
	int count = 0;
	const UiRiskEntry *table = _command_risk_table(count);
	for (int i = 0; i < count; i++) {
		if (p_key == String(table[i].key)) {
			r_why = String::utf8(table[i].why);
			r_source = "table";
			return table[i].risk;
		}
	}

	r_source = "heuristic";
	const String k = p_key.to_lower();
	struct Mark {
		const char *needle;
		UiRisk risk;
		const char *why;
	};
	static const Mark marks[] = {
		{ "save", UiRisk::DESTRUCTIVE, "键名含 save：多半会写盘" },
		{ "export", UiRisk::DESTRUCTIVE, "键名含 export：多半会写包文件" },
		{ "quit", UiRisk::DESTRUCTIVE, "键名含 quit：会退出编辑器或项目" },
		{ "reload", UiRisk::DESTRUCTIVE, "键名含 reload：多半会丢弃内存状态" },
		{ "delete", UiRisk::DESTRUCTIVE, "键名含 delete：会删东西" },
		{ "remove", UiRisk::DESTRUCTIVE, "键名含 remove：会删东西" },
		{ "clear", UiRisk::DESTRUCTIVE, "键名含 clear：会清空某处" },
		{ "upgrade", UiRisk::DESTRUCTIVE, "键名含 upgrade：可能重写工程文件" },
		{ "open", UiRisk::OPENS_DIALOG, "键名含 open：多半会弹选择框" },
		{ "new", UiRisk::OPENS_DIALOG, "键名含 new：多半会弹新建对话框" },
		{ "settings", UiRisk::OPENS_DIALOG, "键名含 settings：会打开设置面板" },
		{ "find", UiRisk::OPENS_DIALOG, "键名含 find：多半会打开查找面板" },
		{ "replace", UiRisk::OPENS_DIALOG, "键名含 replace：会打开替换面板" },
		{ "generate", UiRisk::OPENS_DIALOG, "键名含 generate：多半会弹生成向导" },
		{ "run", UiRisk::OPENS_DIALOG, "键名含 run：会让编辑器进入运行态" },
	};
	for (const Mark &m : marks) {
		if (k.contains(String(m.needle))) {
			r_why = String::utf8(m.why);
			return m.risk;
		}
	}

	r_why = String::utf8("键名未命中任何已知或可疑模式，按安全处理（risk_source=heuristic 说明这只是猜测）");
	return UiRisk::SAFE;
}

// ---------------------------------------------------------------------------
// 对话框的破坏性判定（docs/14 §4.1 的三条规则）。
//
// 判不出来就按"有破坏性"处理 —— 这是刻意的：让 agent 多花一轮拿 token，
// 好过让它替用户点了"不保存"。
// ---------------------------------------------------------------------------
inline bool _dialog_is_destructive(Window *p_window, const String &p_button, String &r_reason) {
	AcceptDialog *ad = Object::cast_to<AcceptDialog>(p_window);
	if (ad == nullptr) {
		r_reason = String::utf8("不是 AcceptDialog，无法判断语义，按有破坏性处理");
		return true;
	}

	// 规则 1：取消按钮的文字暴露了另一侧的语义。
	if (ConfirmationDialog *cd = Object::cast_to<ConfirmationDialog>(p_window)) {
		const Button *cancel_btn = cd->get_cancel_button();
		const String cancel_text = cancel_btn != nullptr ? cancel_btn->get_text() : String();
		const String lower_cancel = cancel_text.to_lower();
		if (lower_cancel.contains("discard") || lower_cancel.contains("don't save") ||
				lower_cancel.contains(String::utf8("不保存")) || lower_cancel.contains(String::utf8("放弃"))) {
			r_reason = vformat(String::utf8("取消按钮写着\"%s\"，说明另一侧是保存/丢弃这类不可逆选择"), cancel_text);
			return true;
		}
	}

	// 规则 2：正文提到未保存内容，且当前确实有未保存场景。
	const String text = ad->get_text();
	const String lower_text = text.to_lower();
	const bool mentions_unsaved = lower_text.contains("unsaved") || lower_text.contains("not saved") ||
			lower_text.contains(String::utf8("未保存")) || lower_text.contains(String::utf8("尚未保存")) ||
			lower_text.contains(String::utf8("丢弃")) || lower_text.contains(String::utf8("放弃"));
	if (mentions_unsaved) {
		EditorInterface *ei = EditorInterface::get_singleton();
		if (ei != nullptr) {
			const PackedStringArray unsaved = ei->get_unsaved_scenes();
			if (!unsaved.is_empty()) {
				r_reason = vformat(String::utf8("正文提到未保存内容，且当前有 %d 个场景未保存"), int(unsaved.size()));
				return true;
			}
		}
		r_reason = String::utf8("正文提到未保存内容，按有破坏性处理（无法确认当前是否真的没未保存内容）");
		return true;
	}

	// 规则 3：文件类对话框且目标已存在。
	if (FileDialog *fd = Object::cast_to<FileDialog>(p_window)) {
		const String current = fd->get_current_path();
		if (!current.is_empty() && FileAccess::exists(current)) {
			r_reason = vformat(String::utf8("文件对话框选中了已存在的路径 %s，确定可能覆盖它"), current);
			return true;
		}
	}

	// 规则 4（兜底）：按钮文字本身像"覆盖/替换"。
	const String lower_button = p_button.to_lower();
	if (lower_button.contains("overwrite") || lower_button.contains("replace") ||
			lower_button.contains(String::utf8("覆盖"))) {
		r_reason = String::utf8("按钮文字暗示覆盖/替换");
		return true;
	}

	r_reason = String::utf8("三条判据都没命中；仍然按不可逆处理（宁多问一次，也不要替用户丢工作）");
	return true;
}
#endif // TOOLS_ENABLED
