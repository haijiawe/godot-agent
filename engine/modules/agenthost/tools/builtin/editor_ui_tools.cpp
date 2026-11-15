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

// 参数表长度。不用 std::size 是为了不依赖 <iterator> 被间接包含（单 TU 与
// 引擎构建的包含集不一样，少依赖一个头就少一处"我这儿能编、CI 编不过"）。
#define AGENTHOST_PARAM_COUNT(a) (int(((sizeof(a)) / sizeof((a)[0]))))

#ifdef TOOLS_ENABLED
#include "core/config/engine.h"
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
#include "scene/gui/dialogs.h"
#include "scene/gui/menu_bar.h"
#include "scene/gui/menu_button.h"
#include "scene/gui/popup_menu.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "servers/rendering_server.h"
#endif // TOOLS_ENABLED

namespace agenthost {
namespace {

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
Dictionary _err(const char *p_param, const char *p_fix) {
	Dictionary data;
	if (p_param) {
		data["param"] = String::utf8(p_param);
	}
	if (p_fix) {
		data["fix"] = String::utf8(p_fix);
	}
	return data;
}

Dictionary _err_runtime(const String &p_param, const String &p_fix) {
	Dictionary data;
	data["param"] = p_param;
	data["fix"] = p_fix;
	return data;
}

// 只接受"本身就是数字"的值。JSON 解码器已把整数归一化成 INT
// （io/rpc_codec.cpp 的 _normalize_json_numbers），但工具也可能被内部代码
// 直接调用，两种都认。
bool _read_number(const Variant &p_value, double &r_number) {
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

bool _read_bool(const Variant &p_value, bool &r_out) {
	if (p_value.get_type() != Variant::BOOL) {
		return false;
	}
	r_out = bool(p_value);
	return true;
}

bool _read_string(const Variant &p_value, String &r_out) {
	if (p_value.get_type() != Variant::STRING) {
		return false;
	}
	r_out = p_value;
	return true;
}

// [x,y] 或 {x,y}
bool _read_v2(const Variant &p_value, Vector2 &r_out) {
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
bool _read_v3(const Variant &p_value, Vector3 &r_out) {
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

Array _v2_to_array(const Vector2 &p_v) {
	Array a;
	a.push_back(p_v.x);
	a.push_back(p_v.y);
	return a;
}

Array _v3_to_array(const Vector3 &p_v) {
	Array a;
	a.push_back(p_v.x);
	a.push_back(p_v.y);
	a.push_back(p_v.z);
	return a;
}

Array _size_to_array(const Size2i &p_size) {
	Array a;
	a.push_back(p_size.x);
	a.push_back(p_size.y);
	return a;
}

Dictionary _aabb_to_dict(const AABB &p_aabb) {
	Dictionary d;
	d["position"] = _v3_to_array(p_aabb.position);
	d["size"] = _v3_to_array(p_aabb.size);
	return d;
}

// Transform2D 拆成 x / y / origin 三个可读字段，而不是 6 个裸浮点数组：
// agent 需要理解"这是相机/画布的基向量"，裸数组会被当成矩阵乱用。
Dictionary _transform2d_to_dict(const Transform2D &p_t) {
	Dictionary d;
	d["x"] = _v2_to_array(p_t.get_x());
	d["y"] = _v2_to_array(p_t.get_y());
	d["origin"] = _v2_to_array(p_t.get_origin());
	return d;
}

// 白名单校验：properties / filter 只接受契约里写过的键。
//
// 为什么必须拒绝未知键而不是忽略：静默忽略会让 agent 以为设置生效了，然后
// 在"没变化"的返回上继续推理（同 scene_tools.cpp 对 filter 的处理）。
bool _check_keys(const Dictionary &p_dict, const char *const *p_allowed, int p_count, String &r_bad) {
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



// 节点路径要不要回给调用方。
//
// 编辑器内部节点（@EditorNode@12345、@CanvasItemEditor@678 之类）的路径对
// 调用方毫无用处：它既不能用作后续参数，也不稳定（每个会话都变）。docs/06
// §3.3.1 要求回"逻辑路径"。所以含 '@' 的路径一律判定为不可用。
bool _node_logical_path(const Node *p_node, String &r_path) {
	if (p_node == nullptr) {
		return false;
	}
	const String path = p_node->get_path();
	if (path.contains("@")) {
		return false;
	}
	r_path = path;
	return true;
}

// Node::get_path() 对游离节点（不在树上）返回空串，这里给个可读的替代。
String _node_path_or_label(Node *p_node) {
	if (p_node == nullptr) {
		return String();
	}
	String path;
	if (_node_logical_path(p_node, path)) {
		return path;
	}
	return vformat("%s#%d", p_node->get_class(), int(p_node->get_instance_id()));
}

enum class ResolveResult {
	OK,
	STALE,
	UNKNOWN,
};

// 句柄 → 节点。判据交给 HandleTable（它比对 ObjectID 的 validator，见
// core/object/object_id.h），工具不自己判断"这个指针还能不能用"。
ResolveResult _resolve_node(HandleTable &p_handles, int p_handle, Node *&r_node, String &r_reason) {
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

EditorMainScreen *_main_screen() {
	return EditorNode::get_editor_main_screen();
}

String _dock_title(EditorDock *p_dock) {
	if (p_dock == nullptr) {
		return String();
	}
	// get_display_title() 已经处理了"名字带 @ 时退而用子节点名"的情况
	// （editor/docks/editor_dock.cpp:266），比直接读 get_name() 稳。
	return p_dock->get_display_title();
}

// 当前主屏幕的名字。没有主屏幕（早期启动/关闭中）返回空串。
String _current_main_screen_title() {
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
String _screen_key(const String &p_title) {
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

String _current_screen_key() {
	return _screen_key(_current_main_screen_title());
}

// 收集所有主屏幕标签（按标签顺序），顺便给出名字清单用于报错提示。
void _collect_main_screens(LocalVector<EditorDock *> &r_out, Array &r_names) {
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
void _collect_docks_recursive(Node *p_node, LocalVector<EditorDock *> &r_out, HashSet<EditorDock *> &r_seen, int &r_visited, int p_max_nodes) {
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

void _collect_docks(LocalVector<EditorDock *> &r_out) {
	HashSet<EditorDock *> seen;
	EditorDockManager *mgr = EditorDockManager::get_singleton();
	if (mgr != nullptr) {
		for (int slot = 0; slot < int(EditorDock::DockSlot::MAX); slot++) {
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

Dictionary _dock_to_dict(EditorDock *p_dock, int p_depth) {
	Dictionary d;
	const String title = _dock_title(p_dock);
	d["name"] = title;
	d["title"] = title;
	d["layout_key"] = p_dock->get_effective_layout_key();
	d["open"] = p_dock->is_dock_open();
	d["slot"] = int(p_dock->get_current_slot());
	d["floating"] = p_dock->get_current_layout() == EditorDock::DockLayout::FLOATING;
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
bool _dock_is_current(EditorDock *p_dock) {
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

Array _open_dock_names(int p_limit) {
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

EditorCommandPalette *_palette() {
	return EditorCommandPalette::get_singleton();
}

void _palette_actions(List<String> &r_out) {
	EditorCommandPalette *cp = _palette();
	if (cp == nullptr) {
		return;
	}
	cp->get_actions_list(&r_out);
}

bool _palette_has(const String &p_key) {
	List<String> actions;
	_palette_actions(actions);
	for (const String &key : actions) {
		if (key == p_key) {
			return true;
		}
	}
	return false;
}

bool _palette_run(const String &p_key) {
	if (!_palette_has(p_key)) {
		return false;
	}
	_palette()->execute_command(p_key);
	return true;
}

// 命令键的显示名。Command::name 是私有成员（editor_command_palette.h:46-52），
// 拿不到，所以从键的最后一段推导：spatial_editor/focus_selection → "focus selection"。
String _command_display_name(const String &p_key) {
	String tail = p_key;
	const int slash = p_key.rfind("/");
	if (slash >= 0) {
		tail = p_key.substr(slash + 1);
	}
	return tail.replace("_", " ");
}

String _shortcut_text(const String &p_key) {
	Ref<Shortcut> sc = ED_GET_SHORTCUT(p_key);
	if (sc.is_null()) {
		return String();
	}
	return sc->get_as_text();
}

// 找不到命令时给"最像的几个"候选。LLM 猜键名时最常见的错误是"记错前缀"
// （tool_move vs spatial_editor/tool_move），给它候选比让它重新 list 便宜。
Array _similar_commands(const String &p_needle, int p_max) {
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

Node3DEditor *_editor_3d() {
	return Node3DEditor::get_singleton();
}

int _viewport3d_count() {
	return int(Node3DEditor::VIEWPORTS_COUNT);
}

Node3DEditorViewport *_viewport3d(int p_index) {
	Node3DEditor *editor = _editor_3d();
	if (editor == nullptr || p_index < 0 || p_index >= _viewport3d_count()) {
		return nullptr;
	}
	return editor->get_editor_viewport(p_index);
}

// 3D 相机状态。position 是**聚焦点**的世界坐标而不是眼睛位置——这是引擎
// 自己的语义（node_3d_editor_viewport.cpp:5331），照抄不解释会让 agent 以为
// "相机在原点"，所以下面单独加了 eye 字段。
Dictionary _camera3d_to_dict(int p_index) {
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
	const Vector3 forward = Vector3(Math::sin(yr) * Math::cos(xr), -Math::sin(xr), Math::cos(yr) * Math::cos(xr));
	d["eye"] = _v3_to_array(focus - forward * real_t(distance));

	SubViewport *sub = vp->get_viewport_node();
	if (sub != nullptr) {
		d["viewport_size"] = _size_to_array(sub->get_size());
	}
	return d;
}

Dictionary _camera2d_to_dict() {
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
String _tool_mode_name(Node3DEditor::ToolMode p_mode) {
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

String _tool_mode2d_name(CanvasItemManipulator::Tool p_tool) {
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

EditorSelection *_selection() {
	EditorInterface *ei = EditorInterface::get_singleton();
	return ei != nullptr ? ei->get_selection() : nullptr;
}

// 选中集快照：handles 是给 agent 后续调用用的句柄，paths 是给人/日志看的
// 逻辑路径，types 是类名（agent 据此判断"能不能 set position"）。
Dictionary _selection_snapshot(ToolContext &p_ctx, bool p_top_only, bool p_include_metadata) {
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
			meta["read_only"] = node->is_read_only();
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

void _collect_windows_recursive(Node *p_node, LocalVector<Window *> &r_out, int &r_visited, int p_max_nodes) {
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
void _collect_windows(LocalVector<Window *> &r_out) {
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

String _dialog_kind(Window *p_window) {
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

Dictionary _dialog_to_dict(Window *p_window) {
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

bool _dialog_matches_name(Window *p_window, const String &p_name, bool &r_ambiguous) {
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

// 找对话框。重名时要求用 id —— 两个同名对话框里点错一个的后果是"确定"到
// 另一个上，属不可接受的不确定性。
Window *_find_dialog(const String &p_name, bool &r_ambiguous, Array &r_candidates) {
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

bool _any_dialog_visible() {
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

constexpr int64_t kShotEnvelopeReserve = 4096;
constexpr int kShotMinWidth = 320;

String _base64_encode(const Vector<uint8_t> &p_data) {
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

Ref<Image> _capture_viewport(Viewport *p_viewport, String &r_error) {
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

Ref<Image> _fit_width(Ref<Image> p_image, int p_max_width) {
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
Ref<Image> _crop_rect(Ref<Image> p_image, const Rect2 &p_rect, const Size2 &p_viewport_size) {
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
void _draw_marker(Ref<Image> p_image, const Point2i &p_center, int p_radius, const Color &p_color) {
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

const char *const kSnapshotSections[] = {
	"main_screen",
	"docks",
	"tool_mode",
	"snap",
	"viewports",
	"selection",
	"dialogs",
	"dirty",
};

bool _section_wanted(const Array &p_sections, const char *p_name) {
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

Dictionary _snapshot(ToolContext &p_ctx, const Array &p_sections, int p_depth) {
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
Dictionary _snapshot_after(ToolContext &p_ctx) {
	return _snapshot(p_ctx, Array(), 1);
}

// ===========================================================================
// 工具实现
// ===========================================================================

// ---------------------------------------------------------------------------
// T1：editor_ui.state.snapshot
// ---------------------------------------------------------------------------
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
			target = EditorInterface::get_singleton()->get_editor_viewport_2d();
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
			_draw_marker(image, center, 12, Color(1, 0.2, 0.2));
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

	Dictionary result;
	// __bin__ 是二进制旁路流 id（docs/05 §12）。M1/M2 还没实现旁路，所以这里
	// 恒为空串，真实负载走 base64——与 render.screenshot 保持一致，避免两套
	// 截图工具在下游表现出两种形状。
	result["__bin__"] = String();
	result["base64"] = base64;
	result["width"] = image->get_width();
	result["height"] = image->get_height();
	result["format"] = format;
	result["bytes"] = int64_t(bytes.size());
	result["region"] = region_kind;
	result["captured_frame"] = int64_t(Engine::get_singleton()->get_frames_drawn());
	if (!warnings.is_empty()) {
		result["warnings"] = warnings;
	}
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// T2：editor_ui.main_screen.switch
// ---------------------------------------------------------------------------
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

	const bool dry = p_ctx.dry_run || (args.has("dry_run") ? bool(args["dry_run"]) : false);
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

		if (!_palette_run(command)) {
			Dictionary data;
			data["command"] = command;
			data["fix"] = String::utf8("命令面板里没有这个键：该构建可能没编入 3D 编辑器插件");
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

	const bool dry = p_ctx.dry_run || (args.has("dry_run") ? bool(args["dry_run"]) : false);
	Array warnings;

	// 读-改-写整份 state：Node3DEditor::set_state 是按字典里出现的键逐项回写
	// 的（node_3d_editor_plugin.cpp:434-489），所以只放要改的键。
	Dictionary patch;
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
			if (dry) {
				warnings.push_back(String::utf8("dry_run：将会执行命令 spatial_editor/view_grid"));
			} else if (!_palette_run("spatial_editor/view_grid")) {
				warnings.push_back(String::utf8("命令 spatial_editor/view_grid 不可用，网格未改变"));
			}
		}
	}

	if (!dry && !patch.is_empty()) {
		editor->set_state(patch);
	}

	const Dictionary after = dry ? current_state : editor->get_state();
	Dictionary result;
	result["enabled"] = after.get("snap_enabled", false);
	result["translate"] = after.get("translate_snap", 0.0);
	result["rotate"] = after.get("rotate_snap", 0.0);
	result["scale"] = after.get("scale_snap", 0.0);
	result["local_coords"] = after.get("local_coords", false);
	result["grid"] = after.get("show_grid", false);
	result["vertex"] = after.get("vertex_snap_use_collision", false);
	bool applied = false;
	if (!dry) {
		for (const KeyValue<Variant, Variant> &kv : patch) {
			if (String(kv.key) == "snap_enabled" && bool(after.get("snap_enabled", false)) != bool(kv.value)) {
				continue;
			}
			applied = true;
			break;
		}
	}
	result["applied"] = applied;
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
// T1：editor_ui.viewport.camera.get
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

	const bool dry = p_ctx.dry_run || (args.has("dry_run") ? bool(args["dry_run"]) : false);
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

	const bool dry = p_ctx.dry_run || (args.has("dry_run") ? bool(args["dry_run"]) : false);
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

	bool focused = _palette_run(command);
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

	const bool dry = p_ctx.dry_run || (args.has("dry_run") ? bool(args["dry_run"]) : false);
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

	if (mode == "replace" || p_add_only) {
		if (mode == "replace") {
			sel->clear();
		}
		for (Node *node : nodes) {
			sel->add_node(node);
		}
	} else if (mode == "add") {
		for (Node *node : nodes) {
			sel->add_node(node);
		}
	} else {
		for (Node *node : nodes) {
			sel->remove_node(node);
		}
	}
	// update() 默认延迟到帧末：这里不传 false，因为工具在主线程内被调用，
	// 立即 update 会让面板在"一半选中"的状态下刷新一次（闪烁 + 多余信号）。
	sel->update();

	if (want_focus) {
		EditorInterface *ei = EditorInterface::get_singleton();
		if (ei != nullptr && !nodes.is_empty()) {
			ei->edit_node(nodes[0]);
		}
	}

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

	LocalVector<MenuBar *> bars;
	int visited = 0;
	_collect_menu_bars_recursive(gui_base, bars, visited, 20000);
	if (bars.is_empty()) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("没找到主菜单栏（MenuBar）。这个版本的编辑器可能用了别的菜单实现。"));
	}

	Array menus;
	Array items;
	bool truncated = false;

	for (MenuBar *bar : bars) {
		const int child_count = bar->get_child_count();
		for (int i = 0; i < child_count; i++) {
			MenuButton *button = Object::cast_to<MenuButton>(bar->get_child(i));
			if (button == nullptr) {
				continue;
			}
			const String title = button->get_text();
			if (!menu_filter.is_empty()) {
				const String wanted = menu_filter.to_lower();
				const String lower = title.to_lower();
				if (lower != wanted && !lower.begins_with(wanted)) {
					continue;
				}
			}
			Dictionary menu_entry;
			menu_entry["name"] = title;
			menu_entry["index"] = i;
			menu_entry["item_count"] = button->get_popup() != nullptr ? button->get_popup()->get_item_count() : 0;
			menus.push_back(menu_entry);
			_flatten_popup(button->get_popup(), depth, limit, enabled_only, text_contains, title, items, truncated);
			if (int(items.size()) >= limit) {
				truncated = true;
				break;
			}
		}
	}

	if (menus.is_empty() && !menu_filter.is_empty()) {
		Array available;
		for (MenuBar *bar : bars) {
			for (int i = 0; i < bar->get_child_count(); i++) {
				if (MenuButton *b = Object::cast_to<MenuButton>(bar->get_child(i))) {
					available.push_back(b->get_text());
				}
			}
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
	bool has_shortcut_only = false;
	bool filter_has_shortcut = false;
	if (args.has("filter")) {
		const Dictionary filter = args["filter"];
		static const char *const allowed[] = { "text_contains", "has_shortcut", "shortcut_contains" };
		String bad;
		if (!_check_keys(filter, allowed, 3, bad)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("filter 不支持键 %s"), bad),
					_err_runtime("filter." + bad, "filter 只接受 {text_contains, has_shortcut, shortcut_contains}"));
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

	// 破坏性启发式。等 spec 给出权威清单后应替换掉这一层猜测。
	const String lower_key = key.to_lower();
	const bool destructive = lower_key.contains("save") || lower_key.contains("export") ||
			lower_key.contains("quit") || lower_key.contains("reload") ||
			lower_key.contains("delete") || lower_key.contains("remove") ||
			lower_key.contains("clear");
	const bool has_confirm = args.has("confirm") && args["confirm"].get_type() == Variant::STRING && !String(args["confirm"]).is_empty();
	if (destructive && !has_confirm) {
		Dictionary data;
		data["command"] = key;
		data["destructive"] = true;
		data["fix"] = String::utf8("对同一个命令再调一次并在 confirm 里写 \"run\"，例如 {\"name\": \"项目/保存\", \"confirm\": \"run\"}。确认这确实是要改项目/文件的动作");
		return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
				vformat(String::utf8("命令 %s 可能修改项目或文件，需要 confirm"), key), data);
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
// T2：editor_ui.dialog.cancel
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

// ===========================================================================
// 工具表
//
// 字段顺序照 dispatch/tool_registry.h 的 ToolDef：name / namespace /
// capability / summary / tier / undo / dry_run / async / params / count / fn。
// undo 一律 false，理由见文件头第 2 条硬规则。
// ===========================================================================

// ---- editor_ui.state.snapshot ----
const ParamSpec kStateSnapshotParams[] = {
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "只取关心的部分：{sections: [...]}。省略 = 全部" },
	{ "depth", "int", false, dv_int(1), 1, 4, false, nullptr, "面板/菜单树的展开层数。1 = 只到一级面板名" },
};

// ---- editor_ui.screenshot ----
const ParamSpec kScreenshotParams[] = {
	{ "properties", "object", false, dv_none(), 0, 0, false, nullptr, "可选：{region, viewport_index, annotate, max_width, format}" },
	{ "timeout_ms", "int", false, dv_int(3000), 100, 30000, false, nullptr, "等待渲染完成的上限；超时返回 busy" },
};

// ---- editor_ui.main_screen.switch ----
const ParamSpec kMainScreenSwitchParams[] = {
	{ "name", "string", true, dv_none(), 0, 0, false, nullptr, "目标主屏幕，如 \"2D\"/\"3D\"/\"Script\"/\"AssetLib\"" },
	{ "properties", "object", false, dv_none(), 0, 0, false, nullptr, "可选：{strategy: \"focus\"|\"next\"|\"prev\"}" },
	{ "timeout_ms", "int", false, dv_int(2000), 100, 30000, false, nullptr, "等待切换完成的上限" },
};

// ---- editor_ui.dock.list ----
const ParamSpec kDockListParams[] = {
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "只返回匹配项：{open: bool, slot: int, name_contains: \"...\"}" },
	{ "limit", "int", false, dv_int(100), 1, 500, true, nullptr, "最多返回多少个面板" },
};

// ---- editor_ui.dock.toggle ----
const ParamSpec kDockToggleParams[] = {
	{ "name", "string", true, dv_none(), 0, 0, false, nullptr, "面板标题，如 \"Inspector\"" },
	{ "properties", "object", false, dv_none(), 0, 0, false, nullptr, "可选：{open, focus, floating, visible}" },
	{ "timeout_ms", "int", false, dv_int(2000), 100, 30000, false, nullptr, "等待切换完成的上限" },
};

// ---- editor_ui.tool_mode.set ----
const ParamSpec kToolModeSetParams[] = {
	{ "name", "enum", true, dv_none(), 0, 0, false, "select|move|rotate|scale|transform|list_select|ruler|lock|unlock|group|ungroup", "目标工具模式" },
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "{space: \"3d\"|\"2d\", viewport_index: int}" },
	{ "dry_run", "bool", false, dv_bool(false), 0, 0, false, nullptr, "true = 只回显会切到哪个模式" },
};

// ---- editor_ui.snap.set ----
const ParamSpec kSnapSetParams[] = {
	{ "properties", "object", true, dv_none(), 0, 0, false, nullptr, "{enabled, translate, rotate, scale, vertex, local_coords, grid} 至少一项" },
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "{space: \"3d\"|\"2d\"}" },
	{ "dry_run", "bool", false, dv_bool(false), 0, 0, false, nullptr, "true = 只回显改后数值" },
};

// ---- editor_ui.viewport.camera.get ----
const ParamSpec kCameraGetParams[] = {
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "{space: \"3d\"|\"2d\", viewport_index: int}。省略 = 全部" },
};

// ---- editor_ui.viewport.camera.set ----
const ParamSpec kCameraSetParams[] = {
	{ "properties", "object", true, dv_none(), 0, 0, false, nullptr, "{position, x_rotation, y_rotation, distance, orthogonal, fov, zoom}" },
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "{space, viewport_index}" },
	{ "dry_run", "bool", false, dv_bool(false), 0, 0, false, nullptr, "true = 只回显改后的相机参数" },
};

// ---- editor_ui.viewport.focus_selection ----
const ParamSpec kFocusSelectionParams[] = {
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "{space, viewport_index, mode: \"selection\"|\"aabb\"|\"origin\"}" },
	{ "dry_run", "bool", false, dv_bool(false), 0, 0, false, nullptr, "true = 只回显将对准哪个包围盒" },
};

// ---- editor_ui.viewport.zoom ----
const ParamSpec kViewportZoomParams[] = {
	{ "properties", "object", true, dv_none(), 0, 0, false, nullptr, "{factor, delta, anchor, viewport_index}，factor 与 delta 二选一" },
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "{space, viewport_index}" },
	{ "dry_run", "bool", false, dv_bool(false), 0, 0, false, nullptr, "true = 只回显缩放后的距离" },
};

// ---- editor_ui.selection.get ----
const ParamSpec kSelectionGetParams[] = {
	{ "properties", "object", false, dv_none(), 0, 0, false, nullptr, "{scope: \"top\"|\"full\", include_metadata: bool}" },
};

// ---- editor_ui.selection.set ----
const ParamSpec kSelectionSetParams[] = {
	{ "handle", "array", true, dv_none(), 0, 0, false, nullptr, "节点句柄数组；空数组 = 清空选中" },
	{ "properties", "object", false, dv_none(), 0, 0, false, nullptr, "{mode: \"replace\"|\"add\"|\"remove\", focus: bool, ensure_visible: bool}" },
	{ "limit", "int", false, dv_int(200), 1, 5000, false, nullptr, "单次最多选中多少个" },
};

// ---- editor_ui.selection.add ----
const ParamSpec kSelectionAddParams[] = {
	{ "handle", "array", true, dv_none(), 0, 0, false, nullptr, "要追加的节点句柄数组" },
	{ "limit", "int", false, dv_int(200), 1, 5000, false, nullptr, "追加后选中总数上限" },
};

// ---- editor_ui.menu.list ----
const ParamSpec kMenuListParams[] = {
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "{menu, text_contains, enabled_only}" },
	{ "depth", "int", false, dv_int(2), 1, 4, false, nullptr, "子菜单展开层数" },
	{ "limit", "int", false, dv_int(200), 1, 2000, true, nullptr, "最多返回条目数" },
};

// ---- editor_ui.command.list ----
const ParamSpec kCommandListParams[] = {
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "{text_contains, has_shortcut, shortcut_contains}" },
	{ "limit", "int", false, dv_int(300), 1, 2000, true, nullptr, "最多返回多少条命令" },
};

// ---- editor_ui.command.run ----
const ParamSpec kCommandRunParams[] = {
	{ "name", "string", true, dv_none(), 0, 0, false, nullptr, "命令键，来自 editor_ui.command.list" },
	{ "properties", "object", false, dv_none(), 0, 0, false, nullptr, "{args: [...], expect_screen: \"3d\"|\"2d\"|\"script\"}" },
	{ "timeout_ms", "int", false, dv_int(5000), 50, 30000, false, nullptr, "命令执行 + 界面稳定下来的上限" },
	{ "confirm", "string", false, dv_none(), 0, 0, false, nullptr, "会改项目/文件的命令必须带 confirm" },
};

// ---- editor_ui.dialog.list ----
const ParamSpec kDialogListParams[] = {
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "{visible_only, exclusive_only, text_contains}" },
	{ "limit", "int", false, dv_int(50), 1, 200, true, nullptr, "最多返回多少个对话框" },
};

// ---- editor_ui.dialog.cancel ----
const ParamSpec kDialogCancelParams[] = {
	{ "name", "string", true, dv_none(), 0, 0, false, nullptr, "对话框标题或 id" },
	{ "properties", "object", false, dv_none(), 0, 0, false, nullptr, "{button: \"cancel\"|\"no\", close_window: bool}" },
	{ "timeout_ms", "int", false, dv_int(3000), 100, 30000, false, nullptr, "等待对话框关闭的上限" },
};

const ToolDef kEditorUiTools[] = {
	{ "editor_ui.state.snapshot", "editor_ui", "editor.ui.read", "一次性读回界面全貌：主屏幕、面板、工具模式、吸附、相机、选中、对话框、脏标记", "T1", false, false, false, kStateSnapshotParams, (int)AGENTHOST_PARAM_COUNT(kStateSnapshotParams), &_tool_state_snapshot },
	{ "editor_ui.screenshot", "editor_ui", "render.read", "截取编辑器画面给 LLM 看，可指定区域并叠加坐标标记；UX 操作的验收证据", "T1", false, false, true, kScreenshotParams, (int)AGENTHOST_PARAM_COUNT(kScreenshotParams), &_tool_screenshot },
	{ "editor_ui.main_screen.switch", "editor_ui", "editor.ui.write", "切换编辑器主屏幕（2D/3D/Script/AssetLib），等价于点顶部标签", "T2", false, false, false, kMainScreenSwitchParams, (int)AGENTHOST_PARAM_COUNT(kMainScreenSwitchParams), &_tool_main_screen_switch },
	{ "editor_ui.dock.list", "editor_ui", "editor.ui.read", "列出编辑器面板：名字、是否打开、所在槽位、是否可关闭", "T1", false, false, false, kDockListParams, (int)AGENTHOST_PARAM_COUNT(kDockListParams), &_tool_dock_list },
	{ "editor_ui.dock.toggle", "editor_ui", "editor.ui.write", "打开/关闭/聚焦/浮动一个编辑器面板", "T2", false, false, false, kDockToggleParams, (int)AGENTHOST_PARAM_COUNT(kDockToggleParams), &_tool_dock_toggle },
	{ "editor_ui.tool_mode.set", "editor_ui", "editor.ui.write", "切换 3D/2D 视口工具模式（选择/移动/旋转/缩放/变换/标尺）", "T2", false, false, false, kToolModeSetParams, (int)AGENTHOST_PARAM_COUNT(kToolModeSetParams), &_tool_tool_mode_set },
	{ "editor_ui.snap.set", "editor_ui", "editor.ui.write", "开关吸附并设置平移/旋转/缩放步长", "T2", false, false, false, kSnapSetParams, (int)AGENTHOST_PARAM_COUNT(kSnapSetParams), &_tool_snap_set },
	{ "editor_ui.viewport.camera.get", "editor_ui", "editor.ui.read", "读视口相机：聚焦点、朝向角、距离、正交/透视、FOV、视口尺寸", "T1", false, false, false, kCameraGetParams, (int)AGENTHOST_PARAM_COUNT(kCameraGetParams), &_tool_camera_get },
	{ "editor_ui.viewport.camera.set", "editor_ui", "editor.ui.write", "把视口相机放到指定位置与朝向（移动的是镜头，不是场景节点）", "T2", false, false, false, kCameraSetParams, (int)AGENTHOST_PARAM_COUNT(kCameraSetParams), &_tool_camera_set },
	{ "editor_ui.viewport.focus_selection", "editor_ui", "editor.ui.write", "把视口对准当前选中的节点（等价 Focus Selection）", "T2", false, false, false, kFocusSelectionParams, (int)AGENTHOST_PARAM_COUNT(kFocusSelectionParams), &_tool_focus_selection },
	{ "editor_ui.viewport.zoom", "editor_ui", "editor.ui.write", "缩放视口：3D 改相机距离（2D 无公开 setter）", "T2", false, false, false, kViewportZoomParams, (int)AGENTHOST_PARAM_COUNT(kViewportZoomParams), &_tool_viewport_zoom },
	{ "editor_ui.selection.get", "editor_ui", "editor.ui.read", "读当前选中的节点，区分顶层选中与全部选中；顺序是用户实际选择先后", "T1", false, false, false, kSelectionGetParams, (int)AGENTHOST_PARAM_COUNT(kSelectionGetParams), &_tool_selection_get },
	{ "editor_ui.selection.set", "editor_ui", "editor.select", "把选中集替换/增删成给定节点列表（会触发面板联动刷新）", "T2", false, false, false, kSelectionSetParams, (int)AGENTHOST_PARAM_COUNT(kSelectionSetParams), &_tool_selection_set },
	{ "editor_ui.selection.add", "editor_ui", "editor.select", "把节点追加进当前选中集（对已选中节点幂等）", "T2", false, false, false, kSelectionAddParams, (int)AGENTHOST_PARAM_COUNT(kSelectionAddParams), &_tool_selection_add },
	{ "editor_ui.menu.list", "editor_ui", "editor.ui.read", "列出编辑器菜单项（File/Project/Debug/Settings/Help 及子菜单）、快捷键、勾选与禁用状态", "T1", false, false, false, kMenuListParams, (int)AGENTHOST_PARAM_COUNT(kMenuListParams), &_tool_menu_list },
	{ "editor_ui.command.list", "editor_ui", "editor.ui.read", "列出命令面板里所有可执行命令及其快捷键文本", "T1", false, false, false, kCommandListParams, (int)AGENTHOST_PARAM_COUNT(kCommandListParams), &_tool_command_list },
	{ "editor_ui.command.run", "editor_ui", "editor.ui.write", "执行一条编辑器命令（按命令键），等价于在命令面板里选中按回车", "T2", false, false, true, kCommandRunParams, (int)AGENTHOST_PARAM_COUNT(kCommandRunParams), &_tool_command_run },
	{ "editor_ui.dialog.list", "editor_ui", "editor.ui.read", "列出当前打开的对话框：标题、正文、按钮、是否独占、是否文件选择类", "T1", false, false, false, kDialogListParams, (int)AGENTHOST_PARAM_COUNT(kDialogListParams), &_tool_dialog_list },
	{ "editor_ui.dialog.cancel", "editor_ui", "editor.ui.dialog", "点对话框的取消/否/Esc，用于从不确定的对话框里安全退出", "T2", false, false, true, kDialogCancelParams, (int)AGENTHOST_PARAM_COUNT(kDialogCancelParams), &_tool_dialog_cancel },
};

#endif // TOOLS_ENABLED

} // namespace

void register_editor_ui_tools(ToolRegistry &r_registry) {
#ifdef TOOLS_ENABLED
	for (const ToolDef &def : kEditorUiTools) {
		r_registry.add(def);
	}
#else
	// 模板构建（game 导出）里没有编辑器，UX 工具一个都不注册。
	// 为什么不是"注册但一调就失败"：那样 agent 会在 tools.list 里看见它们，
	// 然后反复尝试一个永远不可能成功的动作。看不见 = 不存在，这是正确的语义。
	(void)r_registry;
#endif
}

} // namespace agenthost