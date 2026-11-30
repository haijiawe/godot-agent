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
// editor_ui_tools.cpp
// 只放工具表与注册：19 个 ParamSpec 表 + kEditorUiTools + register_editor_ui_tools。
// 实现见 editor_ui_read_tools.cpp / editor_ui_write_tools.cpp / editor_ui_view_tools.cpp，
// 共用 helper 见 editor_ui_internal.h。

#include "tools/builtin/editor_ui_internal.h"

namespace agenthost {

namespace {

#ifdef TOOLS_ENABLED

using namespace editor_ui_detail;

// ===========================================================================
// 工具表
//
// 字段顺序照 dispatch/tool_registry.h 的 ToolDef：name / namespace /
// capability / summary / tier / undo / dry_run / async / params / count / fn。
// undo 一律 false，理由见文件头第 2 条硬规则。
// ===========================================================================

// ---- editor_ui.state.snapshot ----
const ParamSpec kStateSnapshotParams[] = {
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "只取关心的部分：{sections: [\"main_screen\",\"docks\",\"tool_mode\",\"snap\",\"viewports\",\"selection\",\"dialogs\",\"dirty\"]}。省略 = 全部" },
	{ "depth", "int", false, dv_int(1), 1, 4, false, nullptr, "面板/菜单树的展开层数。1 = 只到一级面板名" },
};

// ---- editor_ui.screenshot ----
const ParamSpec kScreenshotParams[] = {
	{ "properties", "object", false, dv_none(), 0, 0, false, nullptr, "可选：{region, viewport_index, annotate, max_width, format}" },
	{ "save_to", "string", false, dv_none(), 0, 0, false, nullptr, "可选：res:// 或 user:// 下的 .png 路径；写盘后仍会回 base64" },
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
};

// ---- editor_ui.snap.set ----
const ParamSpec kSnapSetParams[] = {
	{ "properties", "object", true, dv_none(), 0, 0, false, nullptr, "{enabled, translate, rotate, scale, vertex, local_coords, grid} 至少一项" },
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "{space: \"3d\"|\"2d\"}" },
};

// ---- editor_ui.viewport.camera.get ----
const ParamSpec kCameraGetParams[] = {
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "{space: \"3d\"|\"2d\", viewport_index: int}。省略 = 全部" },
};

// ---- editor_ui.viewport.camera.set ----
const ParamSpec kCameraSetParams[] = {
	{ "properties", "object", true, dv_none(), 0, 0, false, nullptr, "{position, x_rotation, y_rotation, distance, orthogonal, fov, zoom}" },
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "{space, viewport_index}" },
};

// ---- editor_ui.viewport.focus_selection ----
const ParamSpec kFocusSelectionParams[] = {
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "{space, viewport_index, mode: \"selection\"|\"aabb\"|\"origin\"}" },
};

// ---- editor_ui.viewport.zoom ----
const ParamSpec kViewportZoomParams[] = {
	{ "properties", "object", true, dv_none(), 0, 0, false, nullptr, "{factor, delta, anchor, viewport_index}，factor 与 delta 二选一" },
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "{space, viewport_index}" },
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

// ---- editor_ui.menu.run ----
const ParamSpec kMenuRunParams[] = {
	{ "menu", "string", true, dv_none(), 0, 0, false, nullptr, "菜单标题，如 \"File\"/\"Project\"；来自 editor_ui.menu.list 的 menus[].name" },
	{ "item", "string", false, dv_none(), 0, 0, false, nullptr, "菜单项显示文字，可写 \"File/Save Scene\" 这样的路径；与 item_id/index 三选一" },
	{ "item_id", "int", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr, "菜单项 id（PopupMenu item id）；与 item/index 三选一" },
	{ "index", "int", false, dv_none(), 0, 100000, false, nullptr, "菜单项下标（0 起）；与 item/item_id 三选一" },
	{ "allow_risk", "bool", false, dv_bool(false), 0, 0, false, nullptr, "允许执行会弹对话框的菜单项。**不能**绕过 destructive：那类必须走确认门拿 token" },
};

// ---- editor_ui.control.list ----
const ParamSpec kControlListParams[] = {
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "{under, type, text_contains, visible_only, selectable_only}" },
	{ "limit", "int", false, dv_int(300), 1, 2000, true, nullptr, "最多返回多少个控件" },
};

// ---- editor_ui.control.select ----
const ParamSpec kControlSelectParams[] = {
	{ "name", "string", true, dv_none(), 0, 0, false, nullptr, "控件名或显示文字；来自 editor_ui.control.list" },
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "{under: \"Inspector\", type: \"Tree\"}" },
	{ "item", "object", true, dv_none(), 0, 0, false, nullptr, "{index: int} 或 {text: \"...\"}；Tree 可再给 column: int" },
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
	{ "allow_risk", "bool", false, dv_bool(false), 0, 0, false, nullptr, "允许执行会弹对话框（opens_dialog）的命令。**不能**绕过 destructive：那类必须走确认门拿 token" },
};

// ---- editor_ui.dialog.list ----
const ParamSpec kDialogListParams[] = {
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "{visible_only, exclusive_only, text_contains}" },
	{ "limit", "int", false, dv_int(50), 1, 200, true, nullptr, "最多返回多少个对话框" },
};

// ---- editor_ui.dialog.accept ----
const ParamSpec kDialogAcceptParams[] = {
	{ "name", "string", true, dv_none(), 0, 0, false, nullptr, "对话框标题或 id" },
	{ "properties", "object", false, dv_none(), 0, 0, false, nullptr, "{button: \"ok\"|\"yes\"|\"custom\", button_text: \"...\", fill: {\"line_edit_0\": \"值\"}}" },
	{ "timeout_ms", "int", false, dv_int(5000), 100, 30000, false, nullptr, "等待对话框关闭的上限" },
};

// ---- editor_ui.dialog.cancel ----
const ParamSpec kDialogCancelParams[] = {
	{ "name", "string", true, dv_none(), 0, 0, false, nullptr, "对话框标题或 id" },
	{ "properties", "object", false, dv_none(), 0, 0, false, nullptr, "{button: \"cancel\"|\"no\", close_window: bool}" },
	{ "timeout_ms", "int", false, dv_int(3000), 100, 30000, false, nullptr, "等待对话框关闭的上限" },
};

const ParamSpec kControlPressParams[] = {
	{ "name", "string", true, dv_none(), 0, 0, false, nullptr, "控件名（Node::get_name()）或按钮上显示的文字，例如 \"发送\"" },
	{ "filter", "object", false, dv_none(), 0, 0, false, nullptr, "{under: \"Agent\"（祖先面板名）, type: \"Button\"（类名）, text: \"发送\"（按钮文字子串）}" },
	{ "properties", "object", false, dv_none(), 0, 0, false, nullptr, "{set_text: \"先写进同容器输入框的文本\"}" },
};

// ---- editor_ui.viewport.*（T3 输入注入，见 docs/14 §1.3）----
// 只有四个 T3 工具用 editor.ui.input（危险位），所以默认档/写档都看不到，
// 必须 --agent-allow-danger 才能出现。undo 只有 drag/gizmo_drag 为 true：
// click_at 与 box_select 只动选中集，选中不进撤销栈（docs/07 §3）。
const ParamSpec kViewportClickAtParams[] = {
	{ "properties", "object", true, dv_none(), 0, 0, false, nullptr, "{screen_position: [x,y]（必填）, coordinate_space: \"screen\"|\"viewport\", button: \"left\"|\"right\"|\"middle\", double_click: bool, pressed_only: bool, modifiers: {shift, ctrl, alt}, viewport_index: int}" },
	{ "timeout_ms", "int", false, dv_int(1000), 50, 30000, false, nullptr, "等事件被处理完的上限" },
};

const ParamSpec kViewportDragParams[] = {
	{ "properties", "object", true, dv_none(), 0, 0, false, nullptr, "{from: [x,y], to: [x,y]（必填）, coordinate_space, button, steps: int 1..64（默认 8）, duration_ms: int, modifiers: {shift}, viewport_index: int}" },
	{ "timeout_ms", "int", false, dv_int(3000), 100, 30000, false, nullptr, "整段拖拽 + 等待编辑器稳定下来的上限" },
};

const ParamSpec kViewportGizmoDragParams[] = {
	{ "handle", "handle", true, dv_none(), 0, 0, false, nullptr, "被拖的节点句柄。必须已在选中集里，否则先调 editor_ui.selection.set" },
	{ "properties", "object", true, dv_none(), 0, 0, false, nullptr, "{mode: \"move\"|\"rotate\"|\"scale\"（必填）, axis: \"x\"|\"y\"|\"z\"|\"xz\"|\"xy\"|\"yz\"|\"view\", amount: float, snap: bool, viewport_index: int}" },
	{ "timeout_ms", "int", false, dv_int(3000), 100, 30000, false, nullptr, "拖拽注入 + 等待编辑器稳定下来的上限" },
};

const ParamSpec kViewportBoxSelectParams[] = {
	{ "properties", "object", true, dv_none(), 0, 0, false, nullptr, "{from: [x,y], to: [x,y]（必填）, coordinate_space, additive: bool, viewport_index: int}" },
	{ "timeout_ms", "int", false, dv_int(3000), 100, 30000, false, nullptr, "等待框选完成的上限" },
};

const ToolDef kEditorUiTools[] = {
	{ "editor_ui.state.snapshot", "editor_ui", "editor.ui.read", "一次性读回界面全貌：主屏幕、面板、工具模式、吸附、相机、选中、对话框、脏标记", "T1", false, false, false, kStateSnapshotParams, (int)AGENTHOST_PARAM_COUNT(kStateSnapshotParams), &_tool_state_snapshot },
	{ "editor_ui.screenshot", "editor_ui", "render.read", "截取编辑器画面给 LLM 看，可指定区域并叠加坐标标记；UX 操作的验收证据", "T1", false, false, true, kScreenshotParams, (int)AGENTHOST_PARAM_COUNT(kScreenshotParams), &_tool_screenshot },
	{ "editor_ui.main_screen.switch", "editor_ui", "editor.ui.write", "切换编辑器主屏幕（2D/3D/Script/AssetLib），等价于点顶部标签", "T2", false, false, false, kMainScreenSwitchParams, (int)AGENTHOST_PARAM_COUNT(kMainScreenSwitchParams), &_tool_main_screen_switch },
	{ "editor_ui.dock.list", "editor_ui", "editor.ui.read", "列出编辑器面板：名字、是否打开、所在槽位、是否可关闭", "T1", false, false, false, kDockListParams, (int)AGENTHOST_PARAM_COUNT(kDockListParams), &_tool_dock_list },
	{ "editor_ui.dock.toggle", "editor_ui", "editor.ui.write", "打开/关闭/聚焦/浮动一个编辑器面板", "T2", false, false, false, kDockToggleParams, (int)AGENTHOST_PARAM_COUNT(kDockToggleParams), &_tool_dock_toggle },
	{ "editor_ui.tool_mode.set", "editor_ui", "editor.ui.write", "切换 3D/2D 视口工具模式（选择/移动/旋转/缩放/变换/标尺）", "T2", false, true, false, kToolModeSetParams, (int)AGENTHOST_PARAM_COUNT(kToolModeSetParams), &_tool_tool_mode_set },
	{ "editor_ui.snap.set", "editor_ui", "editor.ui.write", "开关吸附并设置平移/旋转/缩放步长", "T2", false, true, false, kSnapSetParams, (int)AGENTHOST_PARAM_COUNT(kSnapSetParams), &_tool_snap_set },
	{ "editor_ui.viewport.camera.get", "editor_ui", "editor.ui.read", "读视口相机：聚焦点、朝向角、距离、正交/透视、FOV、视口尺寸", "T1", false, false, false, kCameraGetParams, (int)AGENTHOST_PARAM_COUNT(kCameraGetParams), &_tool_camera_get },
	{ "editor_ui.viewport.camera.set", "editor_ui", "editor.ui.write", "把视口相机放到指定位置与朝向（移动的是镜头，不是场景节点）", "T2", false, true, false, kCameraSetParams, (int)AGENTHOST_PARAM_COUNT(kCameraSetParams), &_tool_camera_set },
	{ "editor_ui.viewport.focus_selection", "editor_ui", "editor.ui.write", "把视口对准当前选中的节点（等价 Focus Selection）", "T2", false, true, false, kFocusSelectionParams, (int)AGENTHOST_PARAM_COUNT(kFocusSelectionParams), &_tool_focus_selection },
	{ "editor_ui.viewport.zoom", "editor_ui", "editor.ui.write", "缩放视口：3D 改相机距离（2D 无公开 setter）", "T2", false, true, false, kViewportZoomParams, (int)AGENTHOST_PARAM_COUNT(kViewportZoomParams), &_tool_viewport_zoom },
	{ "editor_ui.selection.get", "editor_ui", "editor.ui.read", "读当前选中的节点，区分顶层选中与全部选中；顺序是用户实际选择先后", "T1", false, false, false, kSelectionGetParams, (int)AGENTHOST_PARAM_COUNT(kSelectionGetParams), &_tool_selection_get },
	{ "editor_ui.selection.set", "editor_ui", "editor.select", "把选中集替换/增删成给定节点列表（会触发面板联动刷新）", "T2", false, false, false, kSelectionSetParams, (int)AGENTHOST_PARAM_COUNT(kSelectionSetParams), &_tool_selection_set },
	{ "editor_ui.selection.add", "editor_ui", "editor.select", "把节点追加进当前选中集（对已选中节点幂等）", "T2", false, false, false, kSelectionAddParams, (int)AGENTHOST_PARAM_COUNT(kSelectionAddParams), &_tool_selection_add },
	{ "editor_ui.menu.list", "editor_ui", "editor.ui.read", "列出编辑器菜单项（File/Project/Debug/Settings/Help 及子菜单）、快捷键、勾选与禁用状态", "T1", false, false, false, kMenuListParams, (int)AGENTHOST_PARAM_COUNT(kMenuListParams), &_tool_menu_list },
	{ "editor_ui.menu.run", "editor_ui", "editor.ui.write", "执行一个菜单项（按菜单标题 + 条目文字/id/index），等价于点它；破坏性条目走确认门", "T2", false, true, false, kMenuRunParams, (int)AGENTHOST_PARAM_COUNT(kMenuRunParams), &_tool_menu_run },
	{ "editor_ui.control.list", "editor_ui", "editor.ui.read", "列出编辑器里可见控件的名字/类型/文字/是否可选，覆盖 Tree/ItemList/OptionButton/TabBar", "T1", false, false, false, kControlListParams, (int)AGENTHOST_PARAM_COUNT(kControlListParams), &_tool_control_list },
	{ "editor_ui.control.select", "editor_ui", "editor.ui.write", "选中 Tree/ItemList/OptionButton/TabBar 里的一项，并触发对应 item_selected/tab_selected", "T2", false, true, false, kControlSelectParams, (int)AGENTHOST_PARAM_COUNT(kControlSelectParams), &_tool_control_select },
	{ "editor_ui.command.list", "editor_ui", "editor.ui.read", "列出命令面板里所有可执行命令及其快捷键文本", "T1", false, false, false, kCommandListParams, (int)AGENTHOST_PARAM_COUNT(kCommandListParams), &_tool_command_list },
	{ "editor_ui.command.run", "editor_ui", "editor.ui.write", "执行一条编辑器命令（按命令键），等价于在命令面板里选中按回车", "T2", false, false, true, kCommandRunParams, (int)AGENTHOST_PARAM_COUNT(kCommandRunParams), &_tool_command_run },
	{ "editor_ui.dialog.list", "editor_ui", "editor.ui.read", "列出当前打开的对话框：标题、正文、按钮、是否独占、是否文件选择类", "T1", false, false, false, kDialogListParams, (int)AGENTHOST_PARAM_COUNT(kDialogListParams), &_tool_dialog_list },
	{ "editor_ui.dialog.accept", "editor_ui", "editor.ui.dialog", "点对话框的确定/是/OK。危险：可能覆盖文件、丢弃未保存修改、改项目设置", "T3", false, true, true, kDialogAcceptParams, (int)AGENTHOST_PARAM_COUNT(kDialogAcceptParams), &_tool_dialog_accept },
	{ "editor_ui.dialog.cancel", "editor_ui", "editor.ui.write", "点对话框的取消/否/Esc，用于从不确定的对话框里安全退出", "T2", false, false, true, kDialogCancelParams, (int)AGENTHOST_PARAM_COUNT(kDialogCancelParams), &_tool_dialog_cancel },
	{ "editor_ui.control.press", "editor_ui", "editor.ui.input", "按控件名按下编辑器里的按钮（可先把文本写进它旁边的输入框）。危险：等价于替用户点按钮", "T3", false, true, true, kControlPressParams, (int)AGENTHOST_PARAM_COUNT(kControlPressParams), &_tool_control_press },
	// ---- T3 输入注入：只有 --agent-allow-danger 才可见。tier=T3、capability=editor.ui.input ----
	{ "editor_ui.viewport.click_at", "editor_ui", "editor.ui.input", "在视口里点一下（可选双击/只按下）。T3 危险：会污染用户正在进行的输入", "T3", false, true, true, kViewportClickAtParams, (int)AGENTHOST_PARAM_COUNT(kViewportClickAtParams), &_tool_viewport_click_at },
	{ "editor_ui.viewport.drag", "editor_ui", "editor.ui.input", "在视口里从 A 拖到 B（中间插入多条 motion）。T3 危险：可能改场景且依赖真实坐标时序", "T3", true, true, true, kViewportDragParams, (int)AGENTHOST_PARAM_COUNT(kViewportDragParams), &_tool_viewport_drag },
	{ "editor_ui.viewport.gizmo_drag", "editor_ui", "editor.ui.input", "拖 3D 手柄移动/旋转/缩放节点。T3 危险：写场景且需要手柄在屏幕上真实可见", "T3", true, true, true, kViewportGizmoDragParams, (int)AGENTHOST_PARAM_COUNT(kViewportGizmoDragParams), &_tool_viewport_gizmo_drag },
	{ "editor_ui.viewport.box_select", "editor_ui", "editor.ui.input", "在视口里框选。T3 危险：会改选中集且依赖真实坐标", "T3", false, true, true, kViewportBoxSelectParams, (int)AGENTHOST_PARAM_COUNT(kViewportBoxSelectParams), &_tool_viewport_box_select },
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
