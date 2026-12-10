# G203 底部状态条

## 1. 结论

G202 把上下文压成 32 px 单行后，运行状态仍留在 `ChatBody` 滚动区里，位于审批卡之后。结果是：

- 状态文字和对话正文争夺同一块滚动空间；
- 用户往上翻记录时，当前步骤/预算状态会一起滚走；
- 设计稿的 `.agent-status` 是输入区下方的固定底条，不是正文的一部分。

G203 把 `ChatStatus` 从 `ChatBody` 移到 `ChatComposer` 下方，新增 22 px `ChatStatusBar`：

1. 状态条固定在面板底部，不随对话滚动；
2. 顶部 1 px 分隔线，内容边距 4 px，与输入区同属一个视觉组；
3. 状态文字单行、超出省略，保留完整 tooltip 所需文本；
4. 字号从 11 降到 9，避免底条抢标题和工具卡的主次。

## 2. 界面

```text
ChatMain
├─ GameContextBar (32 px)
├─ ChatBodyScroll
├─ ChatComposer
│  └─ ChatComposerToolbar / ChatActions / ComposerHint
└─ ChatStatusBar (22 px)
   └─ ChatStatusRow
      └─ ChatStatus (单行省略)
```

| 节点 | 实现 |
|---|---|
| `ChatStatusBar` | `PanelContainer`，`kAgentBg` 背景 + 顶部 1 px `kAgentBorder`，最小高 22 px |
| `ChatStatusRow` | `HBoxContainer`，状态文字 `SIZE_EXPAND_FILL` |
| `ChatStatus` | 复用原 Label，`reparent()` 到状态条；关闭自动换行、开启 `clip_text` 和 `OVERRUN_TRIM_ELLIPSIS`，字号 9 |

## 3. 代码位置

- `engine/modules/agent/ui/agent_dock.cpp`
  - `AgentDock::AgentDock()`：`ChatComposer`/`ComposerHint` 之后创建 `ChatStatusBar` 与 `ChatStatusRow`，把已有 `chat_status` reparent 进去。
- `tests/fixtures/g166-workbench-layout/addons/g166_probe/plugin.gd`
  - 新增 `chat_statusbar_present`、`chat_status_below_composer`；后者比较状态条与输入区的 `get_global_rect()`。
- `tests/g166_workbench_layout.py`
  - `REQUIRED` 增加上述两项，G166 检查数从 81 变为 83。

## 4. 验证

| 项目 | 结果 |
|---|---|
| 构建 | `scons: done building targets`，EXIT=0 |
| G166 真窗口 | `G166_CHECKS=83`，`chat_statusbar_present` / `chat_status_below_composer` 通过 |
| G201 工具组 | `G201_RESULT=PASS`，真窗口截图显示底条状态 `完成 · 第 1 步 · 工具 3 次 …` |
| 回归 | G75、G200、G126、G133 通过 |
| 仓库校验 | `tools/check.py` 通过（提交前执行） |

证据：

- `docs/evidence/g203/status-bar.png`：底条位于输入区下方；空态时底条仍占位，不挤压输入区。
- `docs/evidence/g201/tool-group.png`：活跃会话中底条显示步骤、工具次数与预算状态。

## 5. 限制

- 底条只显示 `ChatStatus` 文本；设计稿右侧的“上下文 28% / 1 个文件 / main.tscn”仍是分开的信息，没有合并进这一行。
- 状态文字过长时省略，不提供展开；完整信息仍在会话顶栏、上下文面板和审阅页。
- 底条高度固定 22 px，不随字体缩放或高 DPI 自适应；后续若改字号需要同步调最小高。
