# G202 上下文条与动作菜单

## 1. 结论

G199 之后，输入区上方仍是“两行上下文 + 六个常驻动作按钮”：场景一行、选中/脚本一行，再加一排 `场景诊断 / 修复脚本 / 生成玩法 / 运行试玩 / 资源体检 / 导出构建`。它占掉约 60 px 高度，且和设计稿的 32 px 单行上下文条不一致。

G202 把它收成一行：

1. `GameContextBar` 变成 32 px 单行，三枚 chip：`场景` / `选中` / `脚本`，值超长时省略并保留 tooltip。
2. 末尾只留 `+`（带入上下文）和刷新图标；`@ 上下文` 仍在输入框工具栏。
3. 六个动作不再常驻，收进输入区 `/ 动作` 菜单；选中后仍只填输入框，不自动发送。

## 2. 界面

```text
ChatMain
├─ GameContextBar (PanelContainer, 32 px)
│  └─ GameContextRow
│     ├─ GameContextSceneChip     场景  main.tscn
│     ├─ GameContextSelectionChip 选中  Main
│     ├─ GameContextScriptChip    脚本  player.gd
│     ├─ GameContextAdd           +
│     └─ GameContextRefresh       刷新图标
├─ ChatBodyScroll
└─ ChatComposer
   └─ ChatComposerToolbar
      ├─ GameContextAttach  @ 上下文
      ├─ ChatActionMenu     / 动作  （六项）
      └─ 权限 / 模型 / 取消 / 发送
```

| 区域 | 实现 |
|---|---|
| 场景 chip | `GameContextScene`，值来自当前编辑场景；未打开时显示 `未打开场景` |
| 选中 chip | `GameContextSelection`，最多显示两个节点，超过追加 `+N`；tooltip 带完整路径和类型 |
| 脚本 chip | `GameContextScript`，脚本编辑器当前资源；未打开显示 `—` |
| `+` | `GameContextAdd`，把完整工程上下文追加到输入框 |
| 刷新 | `GameContextRefresh`，重新读取场景、选中节点和脚本 |
| 隐藏 backing | `GameContextDetail` 不显示，仍保存 `选中 X · 脚本 Y`，供 `_game_context_block()` 使用 |

动作菜单六项：`场景诊断 / 修复脚本 / 生成玩法 / 运行试玩 / 资源体检 / 导出构建`，全部走 `_on_game_action()`，与空态四张能力卡共用同一套 prompt。

## 3. 代码位置

- `engine/modules/agent/ui/agent_dock.cpp`
  - `_make_context_chip()`：caption + 可截断 value 的 chip 构造。
  - `AgentDock::AgentDock()`：`GameContextBar` / `GameContextRow` / 三个 chip / `GameContextAdd` / `GameContextRefresh`。
  - `AgentDock::_refresh_game_context()`：同时写三个 chip、隐藏 backing 和 tooltip。
  - `ChatActionMenu`：六项与 `id_pressed` 连接。
- `engine/modules/agent/ui/agent_dock.h`：新增 `game_context_selection`、`game_context_script`；移除 `game_actions` / `game_action_buttons`。
- `tests/fixtures/g166-workbench-layout/addons/g166_probe/plugin.gd`：断言三枚 chip、菜单六项、点击第 3 项填入“可玩”prompt；截图前清掉动作提示。
- `tests/g166_workbench_layout.py`：新增 `game_context_chip_count`，动作菜单数量改为 6。
- `tests/fixtures/g126-project/addons/g126_probe/plugin.gd`：G201 截图前打开 `main.tscn`、选中根节点并刷新上下文，证据图能显示真实 chips。

## 4. 验证

| 项目 | 结果 |
|---|---|
| 构建 | `scons: done building targets`，EXIT=0 |
| G166 真窗口 | `G166_CHECKS=81`；新增 `game_context_chip_count`，`game_action_count=6` |
| G201 工具组 | `G201_RESULT=PASS`，headful 截图更新 |
| G75 卡片 | `G75_RESULT=PASS` |
| G200 审阅 diff | `G200_RESULT=PASS` |
| G126 / G133 | `G126_RESULT=PASS` / `G133_RESULT=PASS` |
| 仓库校验 | `tools/check.py` 通过（提交前执行） |

证据：

- `docs/evidence/g202/contextbar.png`：32 px 上下文条与空态。
- `docs/evidence/g201/tool-group.png`：真实 `main.tscn` + `Main` 选中后的 chips，和工具组同屏。

## 5. 限制

- chip 目前只读，不响应点击定位；定位仍走文件系统/场景树。
- `脚本` 值依赖脚本编辑器已打开资源；未打开时显示 `—`。
- 动作菜单仍是“填输入框”，不自动发送；这是刻意保留的用户确认点。
- 空态四张能力卡仍保留（G175），与 `/ 动作` 的六项不是同一组入口；前者是首屏引导，后者是随时可调用菜单。
