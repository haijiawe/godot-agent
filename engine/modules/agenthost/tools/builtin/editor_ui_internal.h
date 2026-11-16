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
// editor_ui：让 agent "在编辑器里动手"的工具集。
//
// 契约：specs/tools/editor_ui.toml（24 个工具：T1 8 / T2 11 / T3 5）
// 机制：docs/14-ux-operations.md（三层：L1 命令层 > L2 状态层 > L3 输入注入）
//
// 本文件只实现 T1 全部 + T2 全部（19 个）。T3 一个都没实现，理由见
// tools/builtin/README.md 的 "editor_ui" 一节：
//   T3 全是"注入输入"（click_at / drag / gizmo_drag / box_select）或"替用户
//   按下确定"（dialog.accept）。它们会破坏用户正在进行的输入状态（按下的键
//   没抬起、拖拽中途插入事件），而且是唯一可能"看起来成功了但状态是半成品"
//   的一类工具。在没有真实的坐标/时序模型与可回滚事务之前，宁可让 agent
//   用 L1/L2 完成任务并在做不到时收到 unsupported，也不给它一个会留下半成品
//   的接口。
//
// 三条贯穿全文件的硬规则（违反任何一条，工具就是"看起来能用"的陷阱）：
//   1. 全部在**主线程**执行。dispatch 已断言 Thread::is_main_thread()，这里
//      不再起线程、不 sleep 等帧——等一帧就是等一个不确定的时刻。
//   2. **不进撤销栈**（ToolDef::undo 全为 false）。切主屏幕/移相机/改选中不是
//      "场景或资源内容"的变化，进撤销栈会让用户按一次 Ctrl+Z 把视野改回去
//      （docs/14 §5）。判据是"人看到的场景/资源内容有没有变"。
//   3. 每个有副作用的工具都要返回 snapshot_after / 截图。没有"人能看见的
//      变化"作为证据的写操作，视为未完成（docs/14 §3）——否则 agent 只能
//      相信自己的调用成功了，而它恰恰最不该相信这件事。
//
// 错误信息为什么写得这么啰嗦：真模型（deepseek）驱动 agent 实测时，含糊的
// 错误（"参数非法"）会让它原地打转重复同一个错误；带"可照抄的取值示例"
// 的错误能让它一次改对。所以每个 failure 的 data 里都有 fix/available。
// ---------------------------------------------------------------------------

#include "tools/builtin/register_builtin_tools.h"

#include "core/io/image.h"
#include "core/string/ustring.h"
#include "core/templates/local_vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

#include "dispatch/tool_registry.h"
#include "handle/handle_table.h"
#include "protocol/errors.h"
#include "scene_util/scene_path.h"

// 参数表长度。不用 std::size 是为了不依赖 <iterator> 被间接包含（单 TU 与
// 引擎构建的包含集不一样，少依赖一个头就少一处"我这儿能编、CI 编不过"）。
#define AGENTHOST_PARAM_COUNT(a) (int(((sizeof(a)) / sizeof((a)[0]))))

#ifdef TOOLS_ENABLED
#include "core/config/engine.h"
#include "core/input/shortcut.h"
#include "core/math/aabb.h"
#include "core/math/math_funcs.h"
#include "core/templates/hash_set.h"
#include "editor/docks/dock_tab_container.h"
#include "editor/docks/editor_dock.h"
#include "editor/docks/editor_dock_manager.h"
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_main_screen.h"
#include "editor/editor_node.h"
#include "editor/scene/3d/node_3d_editor_plugin.h"
#include "editor/scene/3d/node_3d_editor_viewport.h"
#include "editor/scene/canvas_item_editor_plugin.h"
#include "editor/settings/editor_command_palette.h"
#include "editor/settings/editor_settings.h"
#include "scene/3d/visual_instance_3d.h"
#include "scene/debugger/canvas_item_manipulator.h"
#include "scene/gui/base_button.h"
#include "scene/gui/dialogs.h"
// FileDialog 单独 include：破坏性判定的第三条规则要看"选中的路径是否已存在"，
// 而 dialogs.h 只前向声明了它。
#include "scene/gui/file_dialog.h"
// LineEdit 同理：dialog.accept 的 fill 要往输入框里写值。
#include "scene/gui/line_edit.h"
#include "scene/gui/menu_bar.h"
#include "scene/gui/menu_button.h"
#include "scene/gui/popup_menu.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "servers/rendering/rendering_server.h"
#endif // TOOLS_ENABLED

namespace agenthost {
namespace editor_ui_detail {

#ifdef TOOLS_ENABLED
// ===========================================================================
// 小工具：错误 data、数值读取、容器转换
//
// 全部 file-local（匿名 namespace 内）。为什么自己写一份而不复用
// scene_tools.cpp 的：那些 helper 在各自 .cpp 的匿名 namespace 里，跨文件
// 不可见；把它们提到公共头会让 tools/builtin 内部产生新的耦合面，而每个
// 工具族需要的转换其实很少。
// ===========================================================================

// 出错时统一带上"下一步怎么做"。p_param 指出是哪个参数错了，p_fix 给出
// 可以直接照抄的取值示例——这是给 LLM 看的，不是给人看的。
inline Dictionary _err(const char *p_param, const char *p_fix) {
	Dictionary data;
	if (p_param) {
		data["param"] = String::utf8(p_param);
	}
	if (p_fix) {
		data["fix"] = String::utf8(p_fix);
	}
	return data;
}

inline Dictionary _err_runtime(const String &p_param, const String &p_fix) {
	Dictionary data;
	data["param"] = p_param;
	data["fix"] = p_fix;
	return data;
}

// 只接受"本身就是数字"的值。JSON 解码器已把整数归一化成 INT
// （io/rpc_codec.cpp 的 _normalize_json_numbers），但工具也可能被内部代码
// 直接调用，两种都认。
inline bool _read_number(const Variant &p_value, double &r_number) {
	switch (p_value.get_type()) {
		case Variant::INT:
			r_number = double(int64_t(p_value));
			return true;
		case Variant::FLOAT:
			r_number = double(p_value);
			return true;
		default:
			return false;
	}
}

inline bool _read_bool(const Variant &p_value, bool &r_out) {
	if (p_value.get_type() != Variant::BOOL) {
		return false;
	}
	r_out = bool(p_value);
	return true;
}

inline bool _read_string(const Variant &p_value, String &r_out) {
	if (p_value.get_type() != Variant::STRING) {
		return false;
	}
	r_out = p_value;
	return true;
}

// [x,y] 或 {x,y}
inline bool _read_v2(const Variant &p_value, Vector2 &r_out) {
	if (p_value.get_type() == Variant::ARRAY) {
		const Array a = p_value;
		if (int(a.size()) != 2) {
			return false;
		}
		double x = 0.0;
		double y = 0.0;
		if (!_read_number(a[0], x) || !_read_number(a[1], y)) {
			return false;
		}
		r_out = Vector2(real_t(x), real_t(y));
		return true;
	}
	if (p_value.get_type() == Variant::DICTIONARY) {
		const Dictionary d = p_value;
		double x = 0.0;
		double y = 0.0;
		if (!_read_number(d.get("x", Variant()), x) || !_read_number(d.get("y", Variant()), y)) {
			return false;
		}
		r_out = Vector2(real_t(x), real_t(y));
		return true;
	}
	return false;
}

// [x,y,z] 或 {x,y,z}
inline bool _read_v3(const Variant &p_value, Vector3 &r_out) {
	if (p_value.get_type() == Variant::ARRAY) {
		const Array a = p_value;
		if (int(a.size()) != 3) {
			return false;
		}
		double x = 0.0;
		double y = 0.0;
		double z = 0.0;
		if (!_read_number(a[0], x) || !_read_number(a[1], y) || !_read_number(a[2], z)) {
			return false;
		}
		r_out = Vector3(real_t(x), real_t(y), real_t(z));
		return true;
	}
	if (p_value.get_type() == Variant::DICTIONARY) {
		const Dictionary d = p_value;
		double x = 0.0;
		double y = 0.0;
		double z = 0.0;
		if (!_read_number(d.get("x", Variant()), x) || !_read_number(d.get("y", Variant()), y) ||
				!_read_number(d.get("z", Variant()), z)) {
			return false;
		}
		r_out = Vector3(real_t(x), real_t(y), real_t(z));
		return true;
	}
	return false;
}

inline Array _v2_to_array(const Vector2 &p_v) {
	Array a;
	a.push_back(p_v.x);
	a.push_back(p_v.y);
	return a;
}

inline Array _v3_to_array(const Vector3 &p_v) {
	Array a;
	a.push_back(p_v.x);
	a.push_back(p_v.y);
	a.push_back(p_v.z);
	return a;
}

inline Array _size_to_array(const Size2i &p_size) {
	Array a;
	a.push_back(p_size.x);
	a.push_back(p_size.y);
	return a;
}

inline Dictionary _aabb_to_dict(const AABB &p_aabb) {
	Dictionary d;
	d["position"] = _v3_to_array(p_aabb.position);
	d["size"] = _v3_to_array(p_aabb.size);
	return d;
}

// Transform2D 拆成 x / y / origin 三个可读字段，而不是 6 个裸浮点数组：
// agent 需要理解"这是相机/画布的基向量"，裸数组会被当成矩阵乱用。
inline Dictionary _transform2d_to_dict(const Transform2D &p_t) {
	Dictionary d;
	d["x"] = _v2_to_array(p_t[0]);
	d["y"] = _v2_to_array(p_t[1]);
	d["origin"] = _v2_to_array(p_t.get_origin());
	return d;
}

// 白名单校验：properties / filter 只接受契约里写过的键。
//
// 为什么必须拒绝未知键而不是忽略：静默忽略会让 agent 以为设置生效了，然后
// 在"没变化"的返回上继续推理（同 scene_tools.cpp 对 filter 的处理）。
inline bool _check_keys(const Dictionary &p_dict, const char *const *p_allowed, int p_count, String &r_bad) {
	for (const KeyValue<Variant, Variant> &kv : p_dict) {
		if (kv.key.get_type() != Variant::STRING) {
			r_bad = String::utf8("<非字符串键>");
			return false;
		}
		const String key = kv.key;
		bool found = false;
		for (int i = 0; i < p_count; i++) {
			if (key == p_allowed[i]) {
				found = true;
				break;
			}
		}
		if (!found) {
			r_bad = key;
			return false;
		}
	}
	return true;
}



// dry_run 的权威位置在 tools.call 的**外层**参数
// （dispatch/dispatcher.cpp 的 _method_tools_call 从外层取 dry_run，并校验该工具是否
// 支持预演）。内层 args.dry_run 只是宽容接受的写法。
//
// 但绝不能用 `p_ctx.dry_run || args.dry_run` 把两者混成一个布尔：外层没说要预演、
// 内层写了 dry_run=true 时，那样会"按预演执行"却把调用方以为的语义反向解释——
// 调用方以为只是问问，界面其实已经改了，而且返回值还标着 dry_run: true。
// 宁可报错让它改调用方式，也不能在这种事上自作聪明。
//
// 返回 1 = 真的预演；0 = 正常执行；-1 = 参数错（r_error 已填好，直接 return 它）。
inline int _resolve_dry_run(ToolContext &p_ctx, ToolOutcome &r_error) {
	bool inner = false;
	if (p_ctx.args != nullptr && p_ctx.args->has("dry_run")) {
		const Variant v = (*p_ctx.args)["dry_run"];
		inner = (v.get_type() == Variant::BOOL) ? bool(v) : false;
	}
	if (p_ctx.dry_run) {
		return 1;
	}
	if (inner) {
		Dictionary data = _err("dry_run", "把 dry_run 放到 tools.call 外层：{\"name\": \"...\", \"args\": {...}, \"dry_run\": true}");
		data["note"] = String::utf8("内层 args.dry_run 只是宽容接受。外层没说要预演时我不会按预演跑——那样你会以为只是问问，界面其实已经改了");
		r_error = ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("dry_run 必须放在 tools.call 的外层，不能只写在 args 里"), data);
		return -1;
	}
	return 0;
}

// 节点路径要不要回给调用方。
//
// 统一走 scene_util::scene_path()（docs/06 §3.3.1 的唯一实现）：节点落在当前编辑
// 场景里返回 /root/Main/Box 这种逻辑路径（is_logical=true）；不在编辑场景里
// （编辑器自己的 Docks、@EditorNode@12345 之类）返回真实路径但 is_logical=false。
// 对调用方来说非逻辑路径既不能当后续参数用、每个会话还会变，所以这里只放行逻辑
// 路径，其余交给 _node_path_or_label() 的标签兜底。
inline bool _node_logical_path(const Node *p_node, String &r_path) {
	if (p_node == nullptr) {
		return false;
	}
	bool logical = false;
	const String path = agenthost::scene_path(p_node, &logical);
	if (!logical || path.is_empty()) {
		return false;
	}
	r_path = path;
	return true;
}

// Node::get_path() 对游离节点（不在树上）返回空串，这里给个可读的替代。
inline String _node_path_or_label(Node *p_node) {
	if (p_node == nullptr) {
		return String();
	}
	String path;
	if (_node_logical_path(p_node, path)) {
		return path;
	}
	return vformat("%s#%d", p_node->get_class(), uint64_t(p_node->get_instance_id()));
}

enum class ResolveResult {
	OK,
	STALE,
	UNKNOWN,
};

// 句柄 → 节点。判据交给 HandleTable（它比对 ObjectID 的 validator，见
// core/object/object_id.h），工具不自己判断"这个指针还能不能用"。
inline ResolveResult _resolve_node(HandleTable &p_handles, int p_handle, Node *&r_node, String &r_reason) {
	HandleStatus status = HandleStatus::UNKNOWN;
	Object *obj = p_handles.resolve(p_handle, status);
	if (status == HandleStatus::STALE) {
		r_reason = String::utf8("句柄已失效：它指向的节点被释放或替换了。先用 scene.node.find 重新找到节点，再取新句柄。");
		return ResolveResult::STALE;
	}
	if (status == HandleStatus::UNKNOWN || obj == nullptr) {
		r_reason = String::utf8("句柄不存在：它不属于当前会话，或从未被签发过。先调 scene.tree.get 拿有效句柄。");
		return ResolveResult::UNKNOWN;
	}
	Node *node = Object::cast_to<Node>(obj);
	if (node == nullptr) {
		r_reason = String::utf8("句柄指向的不是节点。editor_ui 的节点类参数只接受 Node 的句柄。");
		return ResolveResult::UNKNOWN;
	}
	r_node = node;
	return ResolveResult::OK;
}

// ===========================================================================
// 主屏幕 / 面板
// ===========================================================================

inline EditorMainScreen *_main_screen() {
	return EditorNode::get_editor_main_screen();
}

inline String _dock_title(EditorDock *p_dock) {
	if (p_dock == nullptr) {
		return String();
	}
	// get_display_title() 已经处理了"名字带 @ 时退而用子节点名"的情况
	// （editor/docks/editor_dock.cpp:266），比直接读 get_name() 稳。
	return p_dock->get_display_title();
}

// 当前主屏幕的名字。没有主屏幕（早期启动/关闭中）返回空串。
inline String _current_main_screen_title() {
	EditorMainScreen *ms = _main_screen();
	if (ms == nullptr) {
		return String();
	}
	const int idx = ms->get_current_tab();
	if (idx < 0) {
		return String();
	}
	EditorDock *dock = ms->get_dock(idx);
	return _dock_title(dock);
}

// 主屏幕名字 → "3d"/"2d"/"script"/... 的小写短名。
// TTRC 是恒等宏（core/string/ustring.h:768），所以主屏幕名字永远是英文，
// 不随界面语言变化——这正是空格判定可以按字符串做的前提。
inline String _screen_key(const String &p_title) {
	const String t = p_title.strip_edges().to_lower();
	if (t == "3d" || t == "spatial") {
		return "3d";
	}
	if (t == "2d" || t == "canvas") {
		return "2d";
	}
	if (t == "script" || t == "scripts") {
		return "script";
	}
	if (t == "assetlib" || t == "asset_lib" || t == "assets") {
		return "assetlib";
	}
	if (t == "game" || t == "run") {
		return "game";
	}
	return t;
}

inline String _current_screen_key() {
	return _screen_key(_current_main_screen_title());
}

// 收集所有主屏幕标签（按标签顺序），顺便给出名字清单用于报错提示。
inline void _collect_main_screens(LocalVector<EditorDock *> &r_out, Array &r_names) {
	EditorMainScreen *ms = _main_screen();
	if (ms == nullptr) {
		return;
	}
	const int count = ms->get_tab_count();
	for (int i = 0; i < count; i++) {
		EditorDock *dock = ms->get_dock(i);
		if (dock == nullptr) {
			continue;
		}
		r_out.push_back(dock);
		r_names.push_back(_dock_title(dock));
	}
}

// 面板收集：先按槽位顺序取（这是"界面上实际排列顺序"），再用一次 GUI 树
// 遍历补上浮动的面板。
//
// 为什么要遍历 GUI 树：EditorDockManager::all_docks 是 private
// （editor/docks/editor_dock_manager.h:100），没有任何公开枚举接口。浮动
// 面板不在槽位容器里，只能从场景树里找。
inline void _collect_docks_recursive(Node *p_node, LocalVector<EditorDock *> &r_out, HashSet<EditorDock *> &r_seen, int &r_visited, int p_max_nodes) {
	if (p_node == nullptr || r_visited >= p_max_nodes) {
		return;
	}
	r_visited++;
	if (EditorDock *dock = Object::cast_to<EditorDock>(p_node)) {
		if (!r_seen.has(dock)) {
			r_seen.insert(dock);
			r_out.push_back(dock);
		}
	}
	const int child_count = p_node->get_child_count();
	for (int i = 0; i < child_count; i++) {
		_collect_docks_recursive(p_node->get_child(i), r_out, r_seen, r_visited, p_max_nodes);
	}
}

inline void _collect_docks(LocalVector<EditorDock *> &r_out) {
	HashSet<EditorDock *> seen;
	EditorDockManager *mgr = EditorDockManager::get_singleton();
	if (mgr != nullptr) {
		for (int slot = 0; slot < int(EditorDock::DOCK_SLOT_MAX); slot++) {
			DockTabContainer *container = mgr->get_dock_container(slot);
			if (container == nullptr) {
				continue;
			}
			const int tab_count = container->get_tab_count();
			for (int i = 0; i < tab_count; i++) {
				EditorDock *dock = container->get_dock(i);
				if (dock != nullptr && !seen.has(dock)) {
					seen.insert(dock);
					r_out.push_back(dock);
				}
			}
		}
	}
	SceneTree *tree = SceneTree::get_singleton();
	if (tree == nullptr) {
		return;
	}
	int visited = 0;
	_collect_docks_recursive(tree->get_root(), r_out, seen, visited, 4000);
}

inline Dictionary _dock_to_dict(EditorDock *p_dock, int p_depth) {
	Dictionary d;
	const String title = _dock_title(p_dock);
	d["name"] = title;
	d["title"] = title;
	d["layout_key"] = p_dock->get_effective_layout_key();
	d["open"] = p_dock->is_dock_open();
	d["slot"] = int(p_dock->get_current_slot());
	d["floating"] = p_dock->get_current_layout() == EditorDock::DOCK_LAYOUT_FLOATING;
	if (p_depth >= 2) {
		d["closable"] = p_dock->is_closable();
		d["global"] = p_dock->is_global();
		d["transient"] = p_dock->is_transient();
		d["visible"] = p_dock->is_visible_in_tree();
	}
	if (p_depth >= 3) {
		d["parent"] = _node_path_or_label(p_dock->get_parent());
	}
	return d;
}

// 面板是否有焦点。EditorDock 自己是 MarginContainer，焦点通常在子控件上，
// 所以用"它是不是父容器的当前标签"来判断——这正是"用户看到它在最前面"的
// 机器等价物。
inline bool _dock_is_current(EditorDock *p_dock) {
	if (p_dock == nullptr) {
		return false;
	}
	DockTabContainer *container = p_dock->get_parent_container();
	if (container == nullptr) {
		return false;
	}
	const int idx = container->get_current_tab();
	if (idx < 0) {
		return false;
	}
	return container->get_tab_control(idx) == p_dock;
}

inline Array _open_dock_names(int p_limit) {
	Array out;
	LocalVector<EditorDock *> docks;
	_collect_docks(docks);
	for (EditorDock *dock : docks) {
		if (int(out.size()) >= p_limit) {
			break;
		}
		if (dock != nullptr && dock->is_dock_open()) {
			out.push_back(_dock_title(dock));
		}
	}
	return out;
}

// ===========================================================================
// 命令层（L1）：命令面板是"最稳的一层"，但它对不存在的键会 ERR_FAIL_COND_MSG
// （editor/settings/editor_command_palette.cpp:253-266），所以调用前必须先查表。
// ===========================================================================

inline EditorCommandPalette *_palette() {
	return EditorCommandPalette::get_singleton();
}

inline void _palette_actions(List<String> &r_out) {
	EditorCommandPalette *cp = _palette();
	if (cp == nullptr) {
		return;
	}
	cp->get_actions_list(&r_out);
}

inline bool _palette_has(const String &p_key) {
	List<String> actions;
	_palette_actions(actions);
	for (const String &key : actions) {
		if (key == p_key) {
			return true;
		}
	}
	return false;
}

inline bool _palette_run(const String &p_key) {
	if (!_palette_has(p_key)) {
		return false;
	}
	_palette()->execute_command(p_key);
	return true;
}

// 用快捷键执行一个"只登记了快捷键、没进命令面板"的动作。
//
// 为什么需要这条路（4.8 的真实机制，不是猜的）：
//   ED_SHORTCUT(p_path, ...)          只把快捷键登记进 EditorSettings；
//   ED_SHORTCUT_AND_COMMAND(...)      额外调 EditorCommandPalette::add_shortcut_command()，
//                                     才会出现在命令面板的 commands 里
//                                     （editor_command_palette.cpp:358-366）。
// 3D 工具模式的 5 个用的是**前者**
// （node_3d_editor_plugin.cpp:3415/3427/3438/3449/3460），所以
// _palette_run("spatial_editor/tool_select") 恒为 false —— 这跟 headless 无关，
// 有界面的构建里命令面板同样搜不到它们。
//
// 三条回退路径，按顺序尝试：
//
// ① 找到持有**同一个 Shortcut 对象**的按钮，发它的 pressed 信号。
//    这就是用户点那个按钮时发生的事（connect 在 :3414/3426/3437/3448/3459，
//    连到 Node3DEditor::_menu_item_pressed），而且它不经过输入系统，所以
//    在 headless 里同样可靠。匹配用 Ref 指针同一性：ED_GET_SHORTCUT(p_path)
//    返回的就是当初 ED_SHORTCUT 登记、再 set_shortcut() 交给按钮的那个对象。
//
// ② 找到持有同一个 Shortcut 对象的 **PopupMenu check 项**，activate_item 它。
//    有些键只注册在菜单项上（node_3d_editor_plugin.cpp:3754 的
//    add_check_shortcut("spatial_editor/view_grid", ...)），没有对应按钮；
//    效果由菜单项处理器完成（:964 的 MENU_VIEW_GRID），所以激活该项＝用户点它。
//
// ③ 实在找不到，才把 Shortcut 包成 InputEventShortcut 塞进视口
//    （命令面板对 ED_SHORTCUT_AND_COMMAND 做的正是这件事：
//    editor_command_palette.cpp:289-294）。
//    **这条在 headless 下不生效**：快捷键要靠 shortcut_context 可见 + 视口
//    有焦点才会被接住，而 headless 的编辑器主屏幕不满足这些条件——实测
//    注入成功但 get_tool_mode() 不变（applied:false）。留它是因为在有界面的
//    构建里它是有效的，且成本只有几十行。
//
// 副作用要说清：注入的是"用户点了这个按钮/按了这个键"，所以
//   1. 它不进撤销栈（符合本文件的硬规则 2）；
//   2. 不能凭"注入成功"就报成功：调用方必须再读真实状态确认
//      （tool_mode.set 用 get_tool_mode() 复查，见 editor_ui_view_tools.cpp）。
inline BaseButton *_find_button_for_shortcut(Node *p_root, const Ref<Shortcut> &p_shortcut) {
	if (p_root == nullptr || p_shortcut.is_null()) {
		return nullptr;
	}
	BaseButton *btn = Object::cast_to<BaseButton>(p_root);
	if (btn != nullptr && btn->get_shortcut() == p_shortcut) {
		return btn;
	}
	const int n = p_root->get_child_count();
	for (int i = 0; i < n; i++) {
		BaseButton *found = _find_button_for_shortcut(p_root->get_child(i), p_shortcut);
		if (found != nullptr) {
			return found;
		}
	}
	return nullptr;
}

// 找持有同一个 Shortcut 对象的 PopupMenu 项。匹配同样用 Ref 指针同一性
// （add_check_shortcut 把同一个 Shortcut 对象交给了菜单项）。r_index 回填
// 命中的项下标；返回 nullptr 表示没找到。
inline PopupMenu *_find_menu_with_shortcut(Node *p_root, const Ref<Shortcut> &p_shortcut, int &r_index) {
	if (p_root == nullptr || p_shortcut.is_null()) {
		return nullptr;
	}
	PopupMenu *pm = Object::cast_to<PopupMenu>(p_root);
	if (pm != nullptr) {
		const int n = pm->get_item_count();
		for (int i = 0; i < n; i++) {
			if (pm->get_item_shortcut(i) == p_shortcut) {
				r_index = i;
				return pm;
			}
		}
	}
	const int n = p_root->get_child_count();
	for (int i = 0; i < n; i++) {
		PopupMenu *found = _find_menu_with_shortcut(p_root->get_child(i), p_shortcut, r_index);
		if (found != nullptr) {
			return found;
		}
	}
	return nullptr;
}

inline bool _run_shortcut(const String &p_key) {
	Ref<Shortcut> sc = ED_GET_SHORTCUT(p_key);
	if (sc.is_null()) {
		return false;
	}
	EditorNode *en = EditorNode::get_singleton();
	if (en == nullptr) {
		return false;
	}

	// 路径 ①：发按钮的 pressed（headless 下唯一可靠的路径）
	BaseButton *btn = _find_button_for_shortcut(en, sc);
	if (btn != nullptr) {
		// 用字面 StringName 而不是 SceneStringName 宏：那个宏要拖
		// scene/scene_string_names.h，而这里只需要一个字符串常量。
		btn->emit_signal(StringName("pressed"));
		return true;
	}

	// 路径 ②：激活菜单里的同名 check 项。
	// 像 spatial_editor/view_grid 这种键注册在 PopupMenu 的 check 项上
	// （node_3d_editor_plugin.cpp:3754 的 add_check_shortcut），既没有
	// 对应 BaseButton、也不在命令面板里。它的效果由菜单项处理器完成
	// （:964 的 MENU_VIEW_GRID 分支），所以"按下这一项"就是发它的
	// id_pressed；activate_item 自己**不**翻转 checked（翻转是处理器做的，
	// popup_menu.cpp:2581 的 toggle_item_checked 是另一个 API），不会双翻。
	int item_index = -1;
	PopupMenu *pm = _find_menu_with_shortcut(en, sc, item_index);
	if (pm != nullptr) {
		pm->activate_item(item_index);
		return true;
	}

	// 路径 ③：注入快捷键事件（有界面的构建里有效，headless 下不生效）
	if (en->get_viewport() == nullptr) {
		return false;
	}
	Ref<InputEventShortcut> ev;
	ev.instantiate();
	ev->set_shortcut(sc);
	en->get_viewport()->push_input(ev, false);
	return true;
}

// 执行一个动作：命令面板里有就走面板，没有就退回快捷键注入。
// 返回值只表示"事件已发出"，不表示"效果已发生"——效果必须由调用方读状态确认。
inline bool _run_action(const String &p_key) {
	if (_palette_run(p_key)) {
		return true;
	}
	return _run_shortcut(p_key);
}

// 命令键的显示名。Command::name 是私有成员（editor_command_palette.h:46-52），
// 拿不到，所以从键的最后一段推导：spatial_editor/focus_selection → "focus selection"。
inline String _command_display_name(const String &p_key) {
	String tail = p_key;
	const int slash = p_key.rfind("/");
	if (slash >= 0) {
		tail = p_key.substr(slash + 1);
	}
	return tail.replace("_", " ");
}

inline String _shortcut_text(const String &p_key) {
	Ref<Shortcut> sc = ED_GET_SHORTCUT(p_key);
	if (sc.is_null()) {
		return String();
	}
	return sc->get_as_text();
}

// 找不到命令时给"最像的几个"候选。LLM 猜键名时最常见的错误是"记错前缀"
// （tool_move vs spatial_editor/tool_move），给它候选比让它重新 list 便宜。
inline Array _similar_commands(const String &p_needle, int p_max) {
	Array out;
	List<String> actions;
	_palette_actions(actions);
	const String needle = p_needle.to_lower();
	// 先按"末段完全相同"（前缀记错），再按"末段包含"（记不全）。
	for (int pass = 0; pass < 2 && int(out.size()) < p_max; pass++) {
		for (const String &key : actions) {
			if (int(out.size()) >= p_max) {
				break;
			}
			const String lower = key.to_lower();
			String tail = lower;
			const int slash = lower.rfind("/");
			if (slash >= 0) {
				tail = lower.substr(slash + 1);
			}
			const bool hit = (pass == 0) ? (tail == needle.trim_prefix("spatial_editor/").trim_prefix("canvas_item_editor/")) : (lower.contains(needle) && !needle.is_empty());
			if (hit) {
				out.push_back(key);
			}
		}
	}
	return out;
}

// ===========================================================================
// 视口相机
// ===========================================================================

inline Node3DEditor *_editor_3d() {
	return Node3DEditor::get_singleton();
}

inline int _viewport3d_count() {
	return int(Node3DEditor::VIEWPORTS_COUNT);
}

inline Node3DEditorViewport *_viewport3d(int p_index) {
	Node3DEditor *editor = _editor_3d();
	if (editor == nullptr || p_index < 0 || p_index >= _viewport3d_count()) {
		return nullptr;
	}
	return editor->get_editor_viewport(p_index);
}

// 3D 相机状态。position 是**聚焦点**的世界坐标而不是眼睛位置——这是引擎
// 自己的语义（node_3d_editor_viewport.cpp:5331），照抄不解释会让 agent 以为
// "相机在原点"，所以下面单独加了 eye 字段。
inline Dictionary _camera3d_to_dict(int p_index) {
	Dictionary d;
	Node3DEditorViewport *vp = _viewport3d(p_index);
	if (vp == nullptr) {
		return d;
	}
	const Dictionary st = vp->get_state();
	const Vector3 focus = st.get("position", Vector3());
	const double distance = double(st.get("distance", 1.0f));
	const double x_rot = double(st.get("x_rotation", 0.0f));
	const double y_rot = double(st.get("y_rotation", 0.0f));

	d["space"] = "3d";
	d["index"] = p_index;
	d["position"] = _v3_to_array(focus);
	d["x_rotation"] = x_rot;
	d["y_rotation"] = y_rot;
	d["distance"] = distance;
	d["orthogonal"] = bool(st.get("orthogonal", false));
	d["view_type"] = st.get("view_type", String());
	d["display_mode"] = st.get("display_mode", String());

	Node3DEditor *editor = _editor_3d();
	if (editor != nullptr) {
		const Dictionary es = editor->get_state();
		d["fov"] = es.get("fov", 0.0);
		d["znear"] = es.get("znear", 0.0);
		d["zfar"] = es.get("zfar", 0.0);
	}

	// eye = focus - forward * distance。给"相机在哪"一个直接答案，省得 agent
	// 自己拿欧拉角算（它算错的方式通常不会报错，只会给一个错的坐标）。
	const double xr = Math::deg_to_rad(x_rot);
	const double yr = Math::deg_to_rad(y_rot);
	const Vector3 forward = Vector3(real_t(Math::sin(yr) * Math::cos(xr)), real_t(-Math::sin(xr)), real_t(Math::cos(yr) * Math::cos(xr)));
	d["eye"] = _v3_to_array(focus - forward * real_t(distance));

	SubViewport *sub = vp->get_viewport_node();
	if (sub != nullptr) {
		d["viewport_size"] = _size_to_array(sub->get_size());
	}
	return d;
}

inline Dictionary _camera2d_to_dict() {
	Dictionary d;
	CanvasItemEditor *editor = CanvasItemEditor::get_singleton();
	if (editor == nullptr) {
		return d;
	}
	d["space"] = "2d";
	d["index"] = 0;
	d["zoom"] = editor->get_zoom();
	d["view_offset"] = _v2_to_array(editor->get_view_offset());
	d["canvas_transform"] = _transform2d_to_dict(editor->get_canvas_transform());
	SubViewport *sub = EditorInterface::get_singleton()->get_editor_viewport_2d();
	if (sub != nullptr) {
		d["viewport_size"] = _size_to_array(sub->get_size());
	}
	return d;
}

// 3D 工具模式 → 契约里的名字。枚举顺序见 node_3d_editor_plugin.h:72-85。
inline String _tool_mode_name(Node3DEditor::ToolMode p_mode) {
	switch (p_mode) {
		case Node3DEditor::TOOL_MODE_TRANSFORM:
			return "transform";
		case Node3DEditor::TOOL_MODE_MOVE:
			return "move";
		case Node3DEditor::TOOL_MODE_ROTATE:
			return "rotate";
		case Node3DEditor::TOOL_MODE_SCALE:
			return "scale";
		case Node3DEditor::TOOL_MODE_SELECT:
			return "select";
		case Node3DEditor::TOOL_MODE_LIST_SELECT:
			return "list_select";
		case Node3DEditor::TOOL_LOCK_SELECTED:
			return "lock";
		case Node3DEditor::TOOL_UNLOCK_SELECTED:
			return "unlock";
		case Node3DEditor::TOOL_GROUP_SELECTED:
			return "group";
		case Node3DEditor::TOOL_UNGROUP_SELECTED:
			return "ungroup";
		case Node3DEditor::TOOL_RULER:
			return "ruler";
		case Node3DEditor::TOOL_MAX:
			return "max";
	}
	return String();
}

inline String _tool_mode2d_name(CanvasItemManipulator::Tool p_tool) {
	switch (p_tool) {
		case CanvasItemManipulator::TOOL_SELECT:
			return "select";
		case CanvasItemManipulator::TOOL_MOVE:
			return "move";
		case CanvasItemManipulator::TOOL_ROTATE:
			return "rotate";
		case CanvasItemManipulator::TOOL_SCALE:
			return "scale";
		case CanvasItemManipulator::TOOL_EDIT_PIVOT:
			return "edit_pivot";
		case CanvasItemManipulator::TOOL_PAN:
			return "pan";
		case CanvasItemManipulator::TOOL_MAX:
			return "max";
	}
	return String();
}

// ===========================================================================
// 选中集
// ===========================================================================

inline EditorSelection *_selection() {
	EditorInterface *ei = EditorInterface::get_singleton();
	return ei != nullptr ? ei->get_selection() : nullptr;
}

// 选中集快照：handles 是给 agent 后续调用用的句柄，paths 是给人/日志看的
// 逻辑路径，types 是类名（agent 据此判断"能不能 set position"）。
inline Dictionary _selection_snapshot(ToolContext &p_ctx, bool p_top_only, bool p_include_metadata) {
	Dictionary out;
	Array handles;
	Array paths;
	Array types;
	Array top_handles;
	Array metadata;

	EditorSelection *sel = _selection();
	if (sel == nullptr) {
		out["handles"] = handles;
		out["paths"] = paths;
		out["types"] = types;
		out["count"] = 0;
		out["top_handles"] = top_handles;
		return out;
	}

	List<Node *> nodes;
	if (p_top_only) {
		nodes = sel->get_top_selected_node_list();
	} else {
		nodes = sel->get_full_selected_node_list();
	}

	HandleTable &handle_table = *p_ctx.handles;
	for (Node *node : nodes) {
		if (node == nullptr) {
			continue;
		}
		handles.push_back(handle_table.acquire(node, p_ctx.peer_id));
		String path;
		if (_node_logical_path(node, path)) {
			paths.push_back(path);
		} else {
			paths.push_back(Variant());
		}
		types.push_back(String(node->get_class()));
		if (p_include_metadata) {
			Dictionary meta;
			meta["name"] = String(node->get_name());
			meta["owner"] = node->get_owner() != nullptr ? _node_path_or_label(node->get_owner()) : String();
			meta["child_count"] = node->get_child_count();
			// 4.8 的 Node 没有 is_read_only()（4.x 早期版本有，已移除）。
			// 用"有没有 owner"代替：没有 owner 的节点不会被存进场景文件，
			// 这正是用户直觉里的"这个节点是不是场景的一部分"。
			meta["owned"] = node->get_owner() != nullptr;
			metadata.push_back(meta);
		}
	}

	for (Node *node : sel->get_top_selected_node_list()) {
		if (node != nullptr) {
			top_handles.push_back(handle_table.acquire(node, p_ctx.peer_id));
		}
	}

	out["handles"] = handles;
	out["paths"] = paths;
	out["types"] = types;
	out["count"] = int(handles.size());
	out["top_handles"] = top_handles;
	if (p_include_metadata) {
		out["metadata"] = metadata;
	}
	return out;
}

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

// ===========================================================================
// 截图
// ===========================================================================

inline constexpr int64_t kShotEnvelopeReserve = 4096;
inline constexpr int kShotMinWidth = 320;

inline String _base64_encode(const Vector<uint8_t> &p_data) {
	static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	const int64_t n = p_data.size();
	const int64_t out_len = ((n + 2) / 3) * 4;
	Vector<uint8_t> buf;
	buf.resize(out_len + 1);
	const uint8_t *src = p_data.ptr();
	uint8_t *dst = buf.ptrw();
	int64_t i = 0;
	int64_t o = 0;
	while (i + 2 < n) {
		const uint32_t v = (uint32_t(src[i]) << 16) | (uint32_t(src[i + 1]) << 8) | uint32_t(src[i + 2]);
		dst[o++] = uint8_t(table[(v >> 18) & 63]);
		dst[o++] = uint8_t(table[(v >> 12) & 63]);
		dst[o++] = uint8_t(table[(v >> 6) & 63]);
		dst[o++] = uint8_t(table[v & 63]);
		i += 3;
	}
	if (i + 1 == n) {
		const uint32_t v = uint32_t(src[i]) << 16;
		dst[o++] = uint8_t(table[(v >> 18) & 63]);
		dst[o++] = uint8_t(table[(v >> 12) & 63]);
		dst[o++] = '=';
		dst[o++] = '=';
	} else if (i + 2 == n) {
		const uint32_t v = (uint32_t(src[i]) << 16) | (uint32_t(src[i + 1]) << 8);
		dst[o++] = uint8_t(table[(v >> 18) & 63]);
		dst[o++] = uint8_t(table[(v >> 12) & 63]);
		dst[o++] = uint8_t(table[(v >> 6) & 63]);
		dst[o++] = '=';
	}
	dst[o] = 0;
	return String::utf8((const char *)dst);
}

inline Ref<Image> _capture_viewport(Viewport *p_viewport, String &r_error) {
	if (p_viewport == nullptr) {
		r_error = String::utf8("视口不存在");
		return Ref<Image>();
	}
	Ref<ViewportTexture> texture = p_viewport->get_texture();
	if (texture.is_null()) {
		// headless 下没有渲染输出，这不是错误用法而是环境限制——错误里要说清
		// 楚，否则 agent 会反复重试一个永远不会成功的东西。
		r_error = String::utf8("没有渲染输出：headless 运行（--headless）不产生画面。去掉 --headless 后重试。");
		return Ref<Image>();
	}
	Ref<Image> image = texture->get_image();
	if (image.is_null() || image->is_empty()) {
		r_error = String::utf8("还没画过第一帧：编辑器刚启动时视口纹理是空的，等一帧后再截。");
		return Ref<Image>();
	}
#ifdef RD_ENABLED
	// HDR 2D 视口的像素是线性空间，直接编码会偏暗。编辑器自己也是这么处理的
	// （editor/editor_node.cpp:4153-4158）。
	if (RenderingServer::get_singleton()->viewport_is_using_hdr_2d(p_viewport->get_viewport_rid())) {
		image->linear_to_srgb();
	}
#endif
	return image;
}

inline Ref<Image> _fit_width(Ref<Image> p_image, int p_max_width) {
	if (p_image.is_null() || p_max_width <= 0 || p_image->get_width() <= p_max_width) {
		return p_image;
	}
	const double scale = double(p_max_width) / double(p_image->get_width());
	const int w = MAX(1, p_max_width);
	const int h = MAX(1, int(Math::round(double(p_image->get_height()) * scale)));
	Ref<Image> copy = p_image->duplicate();
	copy->resize(w, h, Image::INTERPOLATE_BILINEAR);
	return copy;
}

// 把"视口坐标里的矩形"换算成"图像像素矩形"再裁剪。用比例换算而不是
// 1:1，是因为编辑器视口可能是缩放渲染的（hiDPI / 内容缩放）。
inline Ref<Image> _crop_rect(Ref<Image> p_image, const Rect2 &p_rect, const Size2 &p_viewport_size) {
	if (p_image.is_null() || p_viewport_size.x <= 0 || p_viewport_size.y <= 0) {
		return Ref<Image>();
	}
	const double sx = double(p_image->get_width()) / double(p_viewport_size.x);
	const double sy = double(p_image->get_height()) / double(p_viewport_size.y);
	Rect2i rect;
	rect.position = Point2i(int(Math::round(double(p_rect.position.x) * sx)), int(Math::round(double(p_rect.position.y) * sy)));
	rect.size = Size2i(int(Math::round(double(p_rect.size.x) * sx)), int(Math::round(double(p_rect.size.y) * sy)));
	rect = rect.intersection(Rect2i(Point2i(), p_image->get_size()));
	if (rect.size.x <= 0 || rect.size.y <= 0) {
		return Ref<Image>();
	}
	return p_image->get_region(rect);
}

// 画一个空心方框标记（红/黄交替，便于在深色场景里看到）。
//
// 为什么画方框而不是十字：十字的中心点会被场景本身的高光吞掉，方框四条边
// 只要有两条落在背景上就能认出来。
inline void _draw_marker(Ref<Image> p_image, const Point2i &p_center, int p_radius, const Color &p_color) {
	if (p_image.is_null() || p_image->is_empty()) {
		return;
	}
	const int w = p_image->get_width();
	const int h = p_image->get_height();
	auto put = [&](int x, int y) {
		if (x >= 0 && y >= 0 && x < w && y < h) {
			p_image->set_pixel(x, y, p_color);
		}
	};
	const int r = MAX(3, p_radius);
	for (int t = -r; t <= r; t++) {
		put(p_center.x + t, p_center.y - r);
		put(p_center.x + t, p_center.y + r);
		put(p_center.x - r, p_center.y + t);
		put(p_center.x + r, p_center.y + t);
	}
}

// ===========================================================================
// 界面快照：UX 写操作的验收基准（docs/14 §3）
// ===========================================================================

inline const char *const kSnapshotSections[] = {
	"main_screen",
	"docks",
	"tool_mode",
	"snap",
	"viewports",
	"selection",
	"dialogs",
	"dirty",
};

inline bool _section_wanted(const Array &p_sections, const char *p_name) {
	if (p_sections.is_empty()) {
		return true;
	}
	for (int i = 0; i < int(p_sections.size()); i++) {
		if (String(p_sections[i]) == p_name) {
			return true;
		}
	}
	return false;
}

inline Dictionary _snapshot(ToolContext &p_ctx, const Array &p_sections, int p_depth) {
	Dictionary out;

	if (_section_wanted(p_sections, "main_screen")) {
		Dictionary ms;
		const String title = _current_main_screen_title();
		ms["title"] = title;
		ms["key"] = _screen_key(title);
		EditorMainScreen *main_screen = _main_screen();
		ms["index"] = main_screen != nullptr ? main_screen->get_current_tab() : -1;
		out["main_screen"] = ms;
	}

	if (_section_wanted(p_sections, "docks")) {
		Array docks;
		LocalVector<EditorDock *> list;
		_collect_docks(list);
		for (EditorDock *dock : list) {
			if (dock != nullptr) {
				docks.push_back(_dock_to_dict(dock, p_depth));
			}
		}
		out["docks"] = docks;
	}

	if (_section_wanted(p_sections, "tool_mode")) {
		Dictionary tm;
		const String space = _current_screen_key();
		tm["space"] = space;
		if (space == "3d") {
			Node3DEditor *editor = _editor_3d();
			tm["current"] = editor != nullptr ? _tool_mode_name(editor->get_tool_mode()) : String();
		} else if (space == "2d") {
			CanvasItemEditor *editor = CanvasItemEditor::get_singleton();
			tm["current"] = editor != nullptr ? _tool_mode2d_name(editor->get_current_tool()) : String();
		}
		out["tool_mode"] = tm;
	}

	if (_section_wanted(p_sections, "snap")) {
		Dictionary snap;
		Node3DEditor *editor = _editor_3d();
		if (editor != nullptr) {
			const Dictionary es = editor->get_state();
			snap["enabled"] = es.get("snap_enabled", false);
			snap["translate"] = es.get("translate_snap", 0.0);
			snap["rotate"] = es.get("rotate_snap", 0.0);
			snap["scale"] = es.get("scale_snap", 0.0);
			snap["local_coords"] = es.get("local_coords", false);
			snap["grid"] = es.get("show_grid", false);
			snap["vertex"] = es.get("vertex_snap_use_collision", false);
		}
		out["snap"] = snap;
	}

	if (_section_wanted(p_sections, "viewports")) {
		Array viewports;
		if (_editor_3d() != nullptr) {
			const int count = p_depth >= 2 ? _viewport3d_count() : 1;
			Node3DEditor *editor = _editor_3d();
			Node3DEditorViewport *last = editor != nullptr ? editor->get_last_used_viewport() : nullptr;
			int active = 0;
			for (int i = 0; i < _viewport3d_count(); i++) {
				if (_viewport3d(i) == last) {
					active = i;
					break;
				}
			}
			for (int i = 0; i < count; i++) {
				Dictionary cam = _camera3d_to_dict(i);
				if (!cam.is_empty()) {
					viewports.push_back(cam);
				}
			}
			out["active_index"] = active;
		}
		if (p_depth >= 2 || viewports.is_empty()) {
			Dictionary cam2d = _camera2d_to_dict();
			if (!cam2d.is_empty()) {
				viewports.push_back(cam2d);
			}
		}
		out["viewports"] = viewports;
	}

	if (_section_wanted(p_sections, "selection")) {
		out["selection"] = _selection_snapshot(p_ctx, false, false);
	}

	if (_section_wanted(p_sections, "dialogs")) {
		Dictionary dialogs;
		Array open;
		LocalVector<Window *> windows;
		_collect_windows(windows);
		for (Window *w : windows) {
			if (w != nullptr && Object::cast_to<AcceptDialog>(w) != nullptr && w->is_visible()) {
				open.push_back(_dialog_to_dict(w));
			}
		}
		dialogs["count"] = int(open.size());
		dialogs["open"] = open;
		out["dialogs"] = dialogs;
	}

	if (_section_wanted(p_sections, "dirty")) {
		Dictionary dirty;
		EditorInterface *ei = EditorInterface::get_singleton();
		if (ei != nullptr) {
			const PackedStringArray unsaved = ei->get_unsaved_scenes();
			Array names;
			for (int i = 0; i < unsaved.size(); i++) {
				names.push_back(unsaved[i]);
			}
			dirty["has_unsaved"] = !names.is_empty();
			dirty["unsaved_scenes"] = names;
		}
		out["dirty"] = dirty;
	}

	return out;
}

// 所有 T2 工具共用的后置证据：一小份快照。默认只取一级（省字节）。
inline Dictionary _snapshot_after(ToolContext &p_ctx) {
	return _snapshot(p_ctx, Array(), 1);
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

// 19 个工具的实现分散在三个 .cpp 里：
//   editor_ui_read_tools.cpp   T1（8 个只读）
//   editor_ui_write_tools.cpp  改界面状态里"非视口"的那部分
//   editor_ui_view_tools.cpp   视口/相机/工具模式/命令执行
// 拆文件不是审美：tools/check-layout.py 规定单文件不超过 1500 行（specs/layout.toml
// 的 [global] max_file_lines），一个 3800 行的文件会让规则失效，而规则失效的地方
// 就是下一个 agent 迷路的地方。
ToolOutcome _tool_state_snapshot(ToolContext &p_ctx);
ToolOutcome _tool_screenshot(ToolContext &p_ctx);
ToolOutcome _tool_main_screen_switch(ToolContext &p_ctx);
ToolOutcome _tool_dock_list(ToolContext &p_ctx);
ToolOutcome _tool_dock_toggle(ToolContext &p_ctx);
ToolOutcome _tool_tool_mode_set(ToolContext &p_ctx);
ToolOutcome _tool_snap_set(ToolContext &p_ctx);
ToolOutcome _tool_camera_get(ToolContext &p_ctx);
ToolOutcome _tool_camera_set(ToolContext &p_ctx);
ToolOutcome _tool_focus_selection(ToolContext &p_ctx);
ToolOutcome _tool_viewport_zoom(ToolContext &p_ctx);
ToolOutcome _tool_selection_get(ToolContext &p_ctx);
ToolOutcome _tool_selection_set(ToolContext &p_ctx);
ToolOutcome _tool_selection_add(ToolContext &p_ctx);
ToolOutcome _tool_menu_list(ToolContext &p_ctx);
ToolOutcome _tool_command_list(ToolContext &p_ctx);
ToolOutcome _tool_command_run(ToolContext &p_ctx);
ToolOutcome _tool_dialog_list(ToolContext &p_ctx);
ToolOutcome _tool_dialog_cancel(ToolContext &p_ctx);
ToolOutcome _tool_dialog_accept(ToolContext &p_ctx);
ToolOutcome _tool_viewport_click_at(ToolContext &p_ctx);
ToolOutcome _tool_viewport_drag(ToolContext &p_ctx);
ToolOutcome _tool_viewport_gizmo_drag(ToolContext &p_ctx);
ToolOutcome _tool_viewport_box_select(ToolContext &p_ctx);

} // namespace editor_ui_detail
} // namespace agenthost

