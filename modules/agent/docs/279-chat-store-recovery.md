# G279：会话不再因换路径/崩溃而“消失”

> 触发：G278 编辑器右栏只显示“新会话”，用户质疑历史对话去了哪里。
> 结论：G278 那份 store 本身就是空会话，但旧实现有多条会让历史“看起来消失”或真被覆盖的路径；G279 修掉这些路径。

## 1. 对话到底存在哪

| 项 | 位置 |
|---|---|
| 会话主文件 | `%APPDATA%\Godot\app_userdata\<工程名>\agent_chats_<identity-hash>.json` |
| 原子备份 | 同目录 `agent_chats_<hash>.json.bak` |
| 损坏隔离 | `agent_chats_<hash>.json.corrupt-<unix秒>[-n]` |
| 超量归档 | `%APPDATA%\Godot\app_userdata\<工程名>\agent_chats_archive.json` |
| 工程身份 | `<工程根>\.agent\project_id` |
| 视觉执行历史 | 同目录 `agent\visual\<identity-hash>\<chat_id>\execution.json` |

`user://` 不写进 `res://`，所以不会跟工程一起提交（`.agent/project_id` 例外，它是工程身份，随工程目录走）。

## 2. 旧实现为什么会“消失”

1. **key 是绝对路径的 SHA-256 前 12 位**。工程换 worktree、复制工程、临时目录跑一次，都会指向新的 `agent_chats_*.json`；旧文件还在，但 UI 只读新文件。
   证据：`Real Model Fixture` 目录下有 215 份 `agent_chats_*.json`、215 个不同 hash，其中 213 份非空。
2. **`save()` 直接 `FileAccess::open(path, WRITE)`**。先截断再写；崩溃/被杀/断电会留下半截 JSON。下次解析失败时静默返回，退出时又用空状态把原文件覆盖。
3. **空消息会话加载时重置 `title/approvals/tool_preferences`**。即使文件里有标题，只要没有消息，UI 就显示“新会话”。
4. **30 个会话 / 200 条消息上限直接删除**，没有归档。

## 3. G279 的修法

- 工程身份改为 `.agent/project_id`（首次运行生成 UUID）。移动整个工程目录，身份跟着走；`.agent` 不可写时退回工程名，最后才退回绝对路径。
- 首次启动若发现旧版 `agent_chats_<path-hash>.json`，自动迁移到新 key，旧文件保留不删。
- 主文件写入改为 `*.tmp` → rename，并保留上一版 `*.bak`；加载顺序是主文件 → `.bak` → 旧 path-hash 文件。
- 主文件损坏先改名隔离为 `.corrupt-<时间>`，再读 `.bak`；不会再被空会话覆盖。
- 空消息会话保留原标题、审批和工具偏好，不再重置。
- 会话上限 100，单会话 500 条；超过 100 时先把被裁会话写进 `agent_chats_archive.json`，归档失败就不裁。
- 加载时最多读 600 个会话，再按同一归档逻辑回落到 100。

## 4. 验收

新增 `tests/g279_chat_recovery.py`，用真实编辑器跑四个场景：

| 场景 | 断言 |
|---|---|
| 旧版迁移 | 旧 path-hash store 被迁移到新 key；标题和 2 条消息可见；旧文件保留；`.agent/project_id` 生成 |
| 移动工程 | 工程目录改名/移动后，store 路径不变，标题和消息仍可见 |
| 损坏主文件 | 主文件写成 `{"broken":`、`.bak` 保留完好；启动后恢复消息，并生成 `.corrupt-*` |
| 空会话标题 | `messages: []` 但标题为“空会话不该重置”；重启后标题不被重置 |

本机结果：

```text
G279_CHECK=legacy_migration PASS
G279_CHECK=project_move PASS
G279_CHECK=corrupt_backup PASS
G279_CHECK=empty_title PASS
G279_RESULT=PASS
```

回归：`tests/g73_chat.py` 两阶段仍 `G73_RESULT=PASS`（会话切换、并行、审批、重启恢复均未回退）。

构建注意：构建树里若还留着 v1 `modules/agenthost`，必须显式
`module_agenthost_enabled=no`，否则两个 AgentHost 同时注册会让 `AgentDock` 在
`RichTextLabel::add_image` 崩溃（本次第一次 G73 就是这样假失败），与 ChatStore 无关。

## 5. 还能做什么

- 旧 path-hash 文件只在“当前路径仍对得上”时自动迁移；工程已经搬走且没有 `.agent/project_id` 的，需要手动从旧文件恢复。
- `Real Model Fixture` 的 215 份历史文件属于测试临时工程，不会自动合并到 G278；它们是不同工程身份。
- 本次没有改模型配置的 per-chat 覆盖逻辑；“模型：未配置”若仍出现，是另一条设置/加载链路，另开任务排查。
