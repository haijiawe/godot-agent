# G205 审批偏好移出正文

## 1. 结论

G204 的真窗口截图暴露了另一个“多余”元素：只要有会话级工具偏好，`ApprovalPreferences` + `PreferencePanel` 就永久占据对话正文末尾，显示 `本会话审批偏好 1 条`、工具列表和 `移除选中 / 清空偏好`。它和任务卡、待审条、输入区抢空间，也不符合设计稿的对话层级。

G205 把这两块控件从正文移到一个 `PopupPanel`：

1. 正文里不再出现审批偏好列表；
2. 顶栏 `⋯` 菜单新增 `审批偏好`，打开 400×260 的弹窗；
3. 弹窗里保留完整能力：工具列表、移除选中、清空偏好；
4. 没有偏好时弹窗显示空态，不再用可见性隐藏整个面板。

## 2. 界面

```text
ChatMain
├─ AgentHeader ⋯
│  └─ AgentHeaderMorePopup
│     └─ 审批偏好 (id=8)
├─ ChatBodyScroll
│  └─ ChatBody（不再有 PreferencePanel / ApprovalPreferences）
├─ ChatChangesBar
├─ PendingChangesBar
├─ ChatComposer
└─ ChatStatusBar

PreferencePopup (PopupPanel, 400×260)
└─ PreferencePopupBody
   ├─ 审批偏好
   ├─ 当前会话记住的工具级允许 / 拒绝，不改变权限档位。
   ├─ ApprovalPreferences
   └─ PreferencePanel
      ├─ PreferenceList
      └─ PreferenceActions：移除选中 / 清空偏好
```

## 3. 代码位置

- `engine/modules/agent/ui/agent_dock.cpp`
  - `AgentDock()`：`ApprovalPreferences` / `PreferencePanel` 不再挂到 `chat_body`，改为挂到 `PreferencePopup` 的内容盒；`AgentHeaderMorePopup` 增加 `审批偏好` 项。
  - `_on_header_more_pressed()`：`id=8` 调用 `_open_preference_popup()`。
  - `_render_preferences()`：不再根据 `has_preferences` 隐藏面板；空态显示“本会话还没有审批偏好。”，按钮禁用。
  - `_open_preference_popup()`：强制刷新一次偏好并 `popup_centered(Size2(400, 260))`。
- `engine/modules/agent/ui/agent_dock.h`：新增 `preference_popup` 与 `_open_preference_popup()`。

## 4. 验证

| 项目 | 结果 |
|---|---|
| 构建 | `scons: done building targets`，EXIT=0 |
| G200 + G204 真窗口 | `G200_RESULT=PASS`；更新后的 `docs/evidence/g204/pending-bar.png` 中审批偏好面板已从正文消失 |
| G166 真窗口 | `G166_CHECKS=84`（新增 `g205_preference_menu_item`） |
| G75 / G201 | `G75_RESULT=PASS` / `G201_RESULT=PASS` |
| 仓库校验 | `tools/check.py` 通过（提交前执行） |

## 5. 限制

- 偏好入口在顶栏 `⋯` 菜单里，不在输入框工具栏；这是为了不再增加输入区按钮。
- 弹窗打开时不会自动选中某条偏好；先点列表项再点“移除选中”。
- G6 的旧探针仍通过 `tabs.find_child("PreferencePanel")` 查找控件，节点仍在 `WorkbenchTabs` 下，但弹窗默认隐藏；旧探针若要求“面板可见”需要改口径。
