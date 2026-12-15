# 336 — 快路径记账会话、任务行刷新与三条探针口径

日期：2026-12-15
前置：`docs/334`（外置桥背压）、`docs/335`（exec spawn 搬离主线程），HEAD `e8421290`

## 现场

任务循环那组四条在 `-j 1` 下红：`g8_editor_task`（`task_failure_step`，后来又变
`task_failure_state`）、`g9_task_loop`、`g10_task_verify`、`g3b_smoke`。
一条一条追，最后是三个彼此无关的原因。

## 一、真 bug：外置桥快路径把记账记到了别人的会话

`g8` 的失败点在两次失败读之间来回跳：有时 step 停在 `pending`/`attempts=0`，
有时记到 `attempts=1`、任务停在 `repairing` 而不是 `failed`（需要两次同码失败累到
`hard_failed`）。打点（`fprintf(stderr)`）读出的决定性一对是：

```
TASKTRACE main-call tool=task.plan session=s2
TASKTRACE main-call tool=task.status session=s2
TASKTRACE fast-read call=call-22 default_session=s1
TASKTRACE no-current session=s1 tool=workspace.read
TASKTRACE fast-read call=call-23 default_session=s1
TASKTRACE no-current session=s1 tool=workspace.read
TASKTRACE main-call tool=task.status session=s2
```

桥接连接在 `initialize` 时通过 `_ensure_connection_session` 拿到自己的会话（这里是
`s2`），但 `workspace.read` 走 **IO 线程快路径** 时，`_try_fast_workspace_read` 把
bookkeeping 塞进内部请求 `external/complete_read`，而 `complete_external_read` 只会
`_find_session(default_session_id)`（`s1`）。于是同一个客户端的一次工具调用被拆成两个
会话记账：

- `task.plan` 建的任务在 `s2`；
- 失败读的 `record_tool_result` / `call_count` / `last_call` / 审计落在 `s1`；
- `s1` 没有当前任务 → `no-current` → 步骤永远不动。

这也解释了为什么同一份代码时红时绿：那两次读偶尔没被快路径截走（主线程队列闸门关着
时会回落），走主线程就会记对会话。

**修法**（三处，最小面）：

| 文件 | 改动 |
| --- | --- |
| `external/external_server.h` | `_enqueue_read_bookkeeping` 增加 `const String &p_session_id` |
| `external/external_server.cpp` | `_try_fast_workspace_read` 传 `_connection_session(p_connection_id)`；实现体写入 `params["session_id"]` |
| `agent_host.cpp` | `complete_external_read` 先读 `session_id`，找不到才回落默认会话 |

IO 线程解析不出会话，但它是被连接调用的，连接自己知道会话 —— 把会话跟请求一起带上，
是这条路径上唯一不需要锁的做法。

## 二、真 bug：任务行最多晚半秒才更新

`g9` 偶尔报 `Task task-1 | Executing | 2/3 steps`，而后端 `task.status` 已经是
`verifying` / `3/3`。原因在 `AgentHost::_tick` 的刷新闸门：

```cpp
const uint64_t refresh_interval_ms = streaming ? 100 : 500;
if (now_ms >= dock_last_refresh_ms + refresh_interval_ms &&
		(call_count != dock_call_count || llm_revision != dock_llm_revision)) {
```

工具结束不请求刷新，只等这个 500 ms 的粗粒度 tick。真实编辑器里表现为“点完一步，
任务行半秒后才动”；headless 探针里 36 帧往往不到 500 ms，于是读到上一帧的 UI。

**修法**：`_finalize_tool_call` 里 `call_count++` 之后把 `dock_last_refresh_ms` 归零，
下一帧就刷新（一帧最多一次，不会比原来的 tick 更密）。工具结果本来就是任务行、最近调用、
审计行的唯一变更源，按调用刷新比按时间刷新更贴合语义。

## 三、探针口径：语言、文案与一个不可得的契约

`g10` / `g9` 的 UI 断言混着两种语言：`g10` 写 `find("verifying")`，`g9` 写
`find("还没有任务计划")`。编辑器按系统语言本地化，同一个断言不可能同时成立 ——
在中文机器上 `g10` 红，锁成英文后 `g9` 红。

口径统一为 **探针钉死英文界面 + 断言对齐真实格式**：

- `tests/g10_task_verify.py`、`tests/g9_task_loop.py` 启动参数加 `--language en`。
- 真实格式是 `Task %s | %s | %d/%d steps | verification %d/%d`
  （`ui/agent_dock.cpp:19429`，`_status_label` 给首字母大写），断言改成
  `| Planning |` / `| Verifying |` / `verification 1/2` / `3/3 steps`。
- `g9` 的 `tabs_six` 改 `tabs_full`：真实页签已经是八个
  （`Chat/Agents/Approvals/Resources/Tasks/Activity/Problems/Diff`），断言与驱动
  `REQUIRED` 一起改。

`g3b` 的 `flaky_import_preserves_sidecar` 断言“失败后 `.import` 字节完全不变”。
打点证伪了它：

```
IMPTRACE fail path=res://g3b_import_flaky.png err=importer marked ... valid=false had=1 restored_len=850 now_len=850
```

`ResourceImportQueue::_import_one` 失败时确实把调用前的字节写回去了（850 = 850），
但编辑器会在随后的扫描里重新导入这份坏源，再写一次 `valid=false` —— 只要坏文件还在
工程里，字节相等就永远不可能成立。这个契约写错了对象：该保证的是
“失败不会留下半截/不可解析的 sidecar”，`valid=false` 是编辑器对失败的诚实记录。

- 探针改为 `flaky_import_sidecar_intact`：`ConfigFile.parse` 成功 + `deps/source_file`
  仍指向同一源；源文件 sha256 不变的检查原样保留。
- `resource_import.cpp` 的注释同步改成 best effort，并说明编辑器会重写 `valid=false`。

## 证据

| 探针 | 修前 | 修后 |
| --- | --- | --- |
| `g8_editor_task` | FAIL `task_failure_step` / `task_failure_state` | PASS 6.9s（单跑 + `-j 1` 批跑各一次） |
| `g9_task_loop` | FAIL `task_ui_verifying` / `task_ui_state_text` / `tabs_six` / `task_empty_status` | PASS 7.8s |
| `g10_task_verify` | FAIL `ui_verifying` / `ui_done` | PASS 13.6s |
| `g3b_smoke` | FAIL `flaky_import_preserves_sidecar` | PASS（`passes=102 fails=0`） |

`-j 1` 四条一起：`RUN_SUMMARY=4/4 failed=0 skipped=0`。

## 回归（`-j 1`，一次一个引擎）

| 探针 | 结果 |
| --- | --- |
| `g211_workbench_data` | PASS 13.3s |
| `g82_fast_read` | PASS 16.7s |
| `g13_external_robust` | PASS 25.3s |
| `g115_multi_client` | PASS 9.2s |
| `g146_external_policies` | PASS 12.5s |
| `g330_exec_bridge` | PASS 35.2s |

`RUN_SUMMARY=6/6 failed=0`。`python tools/check.py` 七步 OK
（173 工具 / 25 岗 / 13 playbook / 49 skill / 278 py）。

## 边界

- 快路径仍然只读、仍然在 IO 线程记账；会话现在跟着请求走，但 `chat_id` 这类
  更细的归属还没带上（外部桥调用没有 chat 概念）。
- 刷新闸门只在工具结束时清零。模型流式期间的 100 ms 节奏、以及审批/技能变更这些
  非工具事件仍走原来的 tick。
- `g3b` 里 `EditorInterface.save_scene()` 会打一条
  `Parameter "t" is null ... RendererDummy::TextureStorage::texture_2d_get`：headless
  的 dummy 渲染器被要一张空 RID 的纹理。它不影响探针结论，属于引擎侧的另一件事，
  未在本轮处理。