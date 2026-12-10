# G232 — Agent 右栏配色、空态层级与 560 px 设计稿宽度

用户反馈右栏“没有颜色、UI 感觉差”。这一轮不再继续解释“设计稿是完整任务态、真机是测试态”，而是把编辑器里静态可见的部分补上设计稿的语义色和层次，同时把右栏最小宽度从 520 对齐到设计稿的 560。

## 1. 宽度

`AgentDock` 构造中的最小宽度改为 `560 × 300`。设计稿 `.agent` 为 560 px，真机在 1920×991 窗口下右栏宽度从 520 变为 560。

## 2. 语义色

新增与设计稿一致的语义色常量：

| 名称 | 值 | 用途 |
| --- | --- | --- |
| `kAgentAccent` | `#6ba8ff` | 场景、主要操作、发送按钮 |
| `kAgentAmber` | `#eda838` | 脚本报错、待审、运行中 |
| `kAgentGreen` | `#4cc770` | 完成、保留、选中 |
| `kAgentPurple` | `#b880ff` | 脚本、动作菜单 |
| `kAgentRed` | `#f26666` | 失败、撤销 |

## 3. 改了什么

- **空态**：新增 46 px 的蓝色 `AI` 徽标；说明文字提亮；“就绪”一行使用绿色；四张快捷卡从统一灰底改为蓝 / 琥珀 / 绿 / 紫四种语义底色、左侧 3 px 色条、彩色图标和 46 px 行高，悬停边框使用各自强调色。
- **上下文条**：场景 / 选中 / 脚本三个 chip 分别使用蓝 / 绿 / 紫标题和 11 px 编辑器图标。
- **输入栏**：`@ 上下文` 蓝色、`/ 动作` 紫色、权限琥珀色、模型浅蓝；发送按钮改为唯一填充蓝色主按钮，带 hover/pressed/disabled 三态；撤销用红色。
- **消息**：用户气泡增加蓝色描边和轻阴影；助手头像改为 24 px 蓝色 `AI` 圆标并加描边。
- **卡片**：工具组全部完成时左边框和“全部完成”摘要转为绿色；执行中保持蓝色，失败转红色。底部待审条分别使用蓝色（已暂存）与琥珀色（待审批）表面，审阅 / 保留 / 撤销有独立字色。

## 4. 验证

- 构建：`scons platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6`，EXIT=0。
- `tests/g166_workbench_layout.py --headful`：`G166_CHECKS=108`，EXIT=0。
- `tests/g200_review_diff.py --headful`：`G200_REVIEW_DIFF=PASS`、`G200_RESULT=PASS`。
- `tests/g72_approval.py --shot`：`G72_RESULT=PASS`，审批卡截图生成。
- `python tools/check.py`：`tool-contracts: OK (123 tools, 12 capabilities)`、`python syntax: OK (173 files)`、`checks: OK`。

截图：

- `docs/evidence/g232/chat-empty.png`：空态，1920×991，右栏 560，四张彩色快捷卡。
- `docs/evidence/g232/chat-staged.png`：测试会话，蓝色用户气泡、绿色完成工具组、蓝色暂存条、蓝色发送按钮。
- `docs/evidence/g232/approval.png`：琥珀审批卡，“允许一次 / 总是允许 / 拒绝”三级字色。

## 5. 边界

- 顶部仍是 Godot 原生 dock 标签栏（检查器 / 信号 / 分组 / 智能体），与设计稿的自绘标题栏不同；这是编辑器外壳，不在本轮改。
- 设计稿是“修复玩家贴墙抖动”的完整示例任务，真机 G200 会话只有两个工具和一次暂存；内容态不同，但配色规则已统一。
- 560 px 在 1920 宽窗口下已验证；更窄窗口的中央视口挤压仍建议后续按窗口宽度做 520/560 自适应。
