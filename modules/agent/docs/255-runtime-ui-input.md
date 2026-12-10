# 255 · runtime.ui 补齐焦点、文本输入与滚动

> 状态：已实现并真机验收。工具面仍为 **121 个 / 12 个能力位 / T1 38 / T2 54 / T3 29**；本轮只扩展 `runtime.ui` 的 action，不新增工具。

G67 的 `runtime.ui` 只有 `query` 和 `click`。登录框、改名、搜索、长列表这些真实试玩流程还差三件事：把键盘焦点放到控件上、往输入框里写字并提交、把列表滚到目标项。G255 在同一个工具里补 `focus`、`type`、`scroll`，保持“一个能力一个入口”。

## 1. 新 action

| action | 目标 | 行为 |
|---|---|---|
| `focus` | 任意 `Control` | 校验 `is_visible_in_tree()` 且 `focus_mode != FOCUS_NONE`，调用 `grab_focus()`；回 `has_focus_before/after`、`focused`。不可见回 `hidden`，不可聚焦回 `focus_mode_none`，系统拒绝聚焦回 `focus_rejected` |
| `type` | `LineEdit` / `TextEdit` | 可先 `clear=true` 清空，再把 `text` 插入光标处；`LineEdit` 可 `submit=true`，通过 `text_submitted` 信号提交。回 `text_before/text_after/caret/focused/typed/submitted/changed` |
| `scroll` | `ScrollContainer` 或其后代 | 可传 `child` 把指定子控件滚入可视区；也可用 `delta_x/delta_y` 相对滚动，或 `absolute_x/absolute_y` 绝对定位。回 `container/scroll_before/scroll_after/scroll_max/scrolled` |

三个 action 都沿用 `runtime.ui` 的 T3、`editor_only=true`、`runtime.control`、requires `runtime.read`、`dry_run=true`。

## 2. 语义边界

- `type` 只接受 `LineEdit`/`TextEdit`；其他控件回 `invalid_params`。不可编辑回 `not_editable`，隐藏回 `hidden`。
- `submit` 只对 `LineEdit` 有效，因为 `TextEdit` 没有 `text_submitted` 信号；对 `TextEdit` 传 `submit=true` 回 `invalid_params`。
- `type` 走控件文本 API 和 `text_submitted` 信号，不是 IME 事件注入；输入法组合键、候选词、快捷键语义不在本轮范围。
- `scroll` 的目标是 `ScrollContainer` 时直接操作它；目标是内部 `Control` 时向上找最近的 `ScrollContainer`。没有容器回 `invalid_params`。
- `child` 必须是该容器的后代。不是后代会回 `invalid_params`，避免 `ensure_control_visible()` 抛错后仍报成功。`ensure_control_visible()` 负责把子控件滚入可视区；`delta_*` 与 `absolute_*` 在它之后应用。
- `absolute_x/absolute_y` 用 `-1` 表示“未提供”。真实工具层会按 schema 填默认值，因此代码只在值 `>= 0` 时覆盖滚动位置；否则 `child` 刚滚到的位置会被 `-1` 重置回 0。
- 只传 `path` 不传滚动参数时是只读查询，返回当前位置与最大值，不改滚动。这样 agent 可以先读再决定滚多少。
- `dry_run=true` 时 `focus` 只回 `would_focus`，`type` 只回 `would_type` 且不改文本，`scroll` 只回 `would_scroll` 且不改位置。
- 所有 action 的 `ok=true` 只代表操作已执行；业务是否生效仍要回读游戏状态。

## 3. 实现位置

- `engine/modules/agent/runtime/runtime_server.cpp`：`_handle_ui()` 新增 `focus/type/scroll` 分支；新增 `_find_scroll_container()`。
- `engine/modules/agent/runtime/runtime_manager.cpp`：`RuntimeManager::ui()` 放行 5 个 action 并转发新参数。
- `specs/tools/runtime.toml`：`runtime.ui` 的 action enum、`clear/submit/child/delta_x/delta_y/absolute_x/absolute_y` 参数。
- `engine/modules/agent/register_tools.cpp`：由 `tools/gen-tool-specs.py` 重新生成，仍为 121 工具。
- 夹具：`tests/fixtures/g4-project/g4_game.tscn` 增加 `ScrollContainer/VBox/DeepButton/BottomButton`；`g4_game.gd` 增加 `name_edit`、`last_submitted` 和 `text_submitted` 连接。

## 4. 验收

构建：`D:\godot-master\godot-master` 下 `module_agent_enabled=yes`，`BUILD_EXIT=0`，耗时 1 分 21 秒。

| 检查 | 结果 |
|---|---|
| `tools/check.py` | 121 tools / 12 capabilities；23 roles、121 reachable、57 bundles；snapshot OK |
| `tests/g67_runtime_ui_drag.py`（headless 直接游戏端点） | 63 / 0 |
| `tests/g67_tool_layer.py`（真编辑器外部桥 → runtime.run → runtime.ui） | 21 / 0 |

直连覆盖：focus 成功、dry-run 不聚焦、不可聚焦拒绝；type dry-run 不改文本、替换文本、追加到光标、`text_submitted` 到达游戏、`TextEdit` 拒绝 submit；scroll 初始位置、dry-run、child 滚入、绝对定位、相对滚动、从后代 Control 找祖先容器、拒绝非容器后代。

工具层覆盖：`runtime.ui` 在 danger 档可见；query/click/focus/type/scroll 全部经真实 schema 与外部桥执行；type 的 `text_submitted` 回读游戏状态；scroll 回读 `scroll_after > 0`；drag 回归仍通过。

证据：`docs/evidence/g255/runtime-ui-input.txt`。

## 5. 未覆盖

- 不做 IME/输入法事件注入，不模拟组合键、候选词和真实键盘布局。
- 不做遮挡检测；滚动只保证目标进入 `ScrollContainer` 的可视区，不保证没有被其他浮层盖住。
- 不覆盖 `ItemList`、`Tree`、`TabBar` 等自带选择/翻页语义的控件，这些仍走 `runtime.object call` 或游戏命令。
- `TextEdit` 的提交语义未定；当前直接拒绝 `submit=true`，没有用 `Ctrl+Enter` 猜业务意图。
