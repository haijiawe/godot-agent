# 292 — 暂存写入必须能被工具收尾（changes.keep / changes.revert）

> G291 第一次真实模型跑通之前，先被这一层拦住：模型写文件、存场景都成功返回，
> 但字节一直待在会话暂存层里，回包只说 `written=false`，没有任何工具能应用它。
> 模型去翻编辑器界面找「保留」按钮，36 步全花在这上面。这篇记录现象、根因和补法。

## 1. 现象：一次真实的 36 步全耗在“找不到保留按钮”

夹具只有 `project.godot`，任务是从零做一个 960×540 的打砖块。真实模型
（`trae-cn/deepseek-v4.1-flash-max`）跑完 40 步上限前的成绩：

| 指标 | run1 |
|---|---|
| 步数 / 工具调用 | 36 / 59 |
| 审批次数 | 8 |
| 落盘的游戏文件 | `main.gd`（4.1 KB）、`paddle.gd`、`main.tscn`（只有根节点） |
| `main_scene` | 未设置 |
| playtest.run | 一次都没跑 |
| 结局 | `STATUS=max_steps`，最后一条是 `editor.ui_query` 查 `ReviewKeep` 按钮 |

对话原文（`docs/evidence/g291/dialogue-run1.md`）：

- 第 6 条：`workspace.write` 返回 `{"staged":true,"written":false}`；
- 第 29 条：模型读回 `staged_paths`，判断“两个 .gd 还处于暂存”；
- 第 30–46 条：连续 17 条消息在猜界面 —— `editor.ui_query` 试 `find`（不支持）、
  找 `Apply`/`Review`/`staged`/`Changes`，最后点 `ChatChangesKeepAll`（“全部保留”，
  实际只关闭提示条，不写盘）；
- 第 57–64 条：点「审阅」进 Diff 页，找到 `ReviewKeep`（“保留 3 个已写入文件”），
  才真的落盘；
- 第 85–88 条：`scene.save` 再次返回 `staged:true, saved:false`，模型说
  “场景保存也走了暂存。需要像刚才一样打开审阅面板点「保留」”，然后步数用完。

## 2. 根因：写入是“可编程的”，收尾不是

`llm_agent.cpp:2461` 对用户会话把 `stage_writes` 设为 `true`，于是所有写工具走
`AgentHost::stage_text_file`：字节进内存 overlay，磁盘不动。应用入口只有两个——
Dock 的「保留」（`AgentDock::_apply_review_changes` → `AgentHost::llm_keep_writes`）
和「撤销」。**工具面里没有任何等价 API**，所以：

1. `workspace.write` 回包只给 `staged/written` 两个布尔，不告诉模型下一步该调什么；
2. `scene.save` 同理，`saved=false` 看起来像失败；
3. 暂存中的脚本 `resource.query` 报 `not_found`（编辑器文件系统还没扫到）；
4. `workspace.batch` 的 `mkdir` 只认 `to`，模型先写 `path` 白丢一步；
5. Dock 文案两处自相矛盾（`ReviewMeta` 说“已直接写入项目文件”，
   `ReviewDiffHint` 说“应用后才会写入项目文件”），模型按前者认为已落盘。

第 5 条影响观感，第 1–3 条才是死结：**写操作给了 Agent，收尾却留在人的手里。**

## 3. 补法：把「保留」做成工具，并把下一步写进回包

| 改动 | 文件 | 说明 |
|---|---|---|
| 新增 `changes.keep` | `workspace/changes_tools.{h,cpp}` | 应用调用方 session 的全部暂存文件，返回 `applied/files/pending` |
| 新增 `changes.revert` | 同上 | 丢弃暂存，返回 `reverted/pending`；不碰磁盘 |
| 回包带 `next` | `workspace/workspace_write.cpp`、`scene/scene_save.cpp` | `staged=true` 时附 `pending` 计数与 `"call changes.keep to write the staged files to disk"` |
| 应用后刷新文件系统 | `agent_host.cpp` `apply_staged_files` | 普通文本文件也 `EditorFileSystem::update_file`，否则 `resource.query` 继续 `not_found` |
| `mkdir` 接受 `path` | `workspace/workspace_batch.cpp` | `mkdir` 只有一个路径语义，`path` 作为 `to` 的同义词 |
| 外部桥透传 `stage_writes` | `external/external_server.cpp` | 外部客户端与回归脚本能复现审阅模式 |
| 规格与授权 | `specs/tools/workspace.toml`、`team_policy.cpp` | 两个工具进 `write.workspace` 包；工具面 127 → **129** |

会话归属是刻意选的：工具作用于**调用方 session**（`p_ctx.session_id`），不是 chat 的
LLM session。外部客户端、子代理都有自己的 session id，必须能自己收尾；Dock 的按钮仍走
`llm_keep_writes()`，那条路径额外记 UndoRedo。

## 4. 验证

`python tests/g292_changes_tools.py`（真引擎、无头）：

```
PASS tools_list_has_changes          PASS keep_applies
PASS tools_list_count_129            PASS keep_pending_zero
PASS batch_mkdir_path_alias          PASS keep_writes_disk
PASS write_staged                    PASS keep_refreshes_editor_filesystem
PASS write_not_on_disk               PASS write_second_staged
PASS write_names_next_tool           PASS revert_drops_staged
PASS write_reports_pending           PASS revert_keeps_disk_clean
PASS staged_resource_not_visible     PASS keep_dry_run
G292_RESULT=PASS passed=16 failed=0
```

其中 `keep_refreshes_editor_filesystem` 是这次最容易漏的一条：`changes.keep` 之后
立刻 `resource.query` 必须返回 `GDScript`，不能依赖下一次编辑器扫描。

### 4.1 同一夹具上的真实模型重跑（G291）

修复前（run1，36 步）：59 次工具调用、8 次审批、0 个可用场景，字节停在暂存层。

修复后（run2，40 步，`auto/deepseek-v4.1-flash`）：65 次调用、19 次审批、
**外部验收 12/12 PASS**。第 17–21 条消息的节奏是：

```
workspace_write -> {"staged":true,"pending":2,"next":"call changes.keep ..."}
workspace_write -> {"staged":true,"pending":2,"next":"call changes.keep ..."}
changes_keep    -> {"pending_before":2,"applied":2,"pending":0}
```

模型自己接着跑了两次 `playtest.run`、一次 `runtime.capture`、一次
`runtime.command` 读到 `state:"lose"`。run3（56 步）补齐 win/lose UI 与重开，
验收同样 12/12。产物归档在 `tests/fixtures/g291-breakout-model/`，脱离原临时目录
单独验收仍 12/12。证据与三轮对话见 `docs/evidence/g291/`。

## 4.2 顺手补的四处参数/环境摩擦

真实模型反复撞到的不是“功能缺失”，而是**参数形态和运行环境**：

| 现象（对话原文） | 补法 |
|---|---|
| `project_setting` 的 `value` 必须 `{type,value}`，给字符串报 `expected object, got String` | `project_setting_from_json` 接受标量（string/bool/int/float），按类型直接转 |
| `workspace.write` 想查 `path="."` 报 `path must name a file` | 沙箱把 `.` / `res://` 解析成项目根，`mode=tree` 可直接列根 |
| `test.run` 里 Node 脚本 `get_tree()` 为 null（`Parameter "data.tree" is null`） | 实例若是 Node，先 `add_child` 到 `SceneTree::get_root()`，调用后再摘除 |
| `test.run` 里 `await` 返回 `GDScriptFunctionState`，被判成 `passed:false` | 识别协程返回值，改回 `unsupported_coroutine` 并告诉模型用 `playtest.run` 的 wait 步骤 |

## 5. 边界

- `changes.keep` 仍是 T2 + 确认门：Agent 能自己收尾，但“把改动写进项目”这件事
  依旧要过一次批准，不是无条件放行。
- 未改 Dock 的两处矛盾文案（`ReviewMeta` / `ReviewDiffHint`）：人读起来别扭，
  但 Agent 已有工具路径，不依赖界面文字。记为已知遗留。
- `scene.save` 的暂存与 `apply_staged_files` 的场景版本校验保持不变；本轮未动
  “切场景/改场景导致 apply 失效”的规则。
