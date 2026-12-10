# 294 — G294 工具面人体工学：把"schema 说了但做不到"的四个洞堵上

> 来源：G293 两次真实模型跑（spec 组 47 次调用 / 15 次失败，art 组 56 次 / 13 次失败）的调用日志。
> 这一轮不新增工具，只修"契约与实现不一致"和"模型能看见的地址却用不了"。

## 1. 四个缺陷

| # | 现象（真实模型原文） | 根因 | 修法 |
|---|---|---|---|
| A | `engine.object {action:"inspect", kind:"singleton", name:"AgentHost"}` → `invalid_params: this action needs a positive handle` | schema 声明了 `kind/name/path`，但 `inspect/get/set/call/release` 只认 `handle`；`attach` 里有单例解析，别的动作没接 | `tool_engine_object` 在 `handle<=0` 且给了 `name` 或 `path` 时先跑一遍 `attach` 的解析（节点 / `res://` 资源 / 单例），拿到句柄再继续；dry_run 仍回 `would_attach` 预览 |
| B | `runtime.run {action:"stop"}` → `unsupported_action: action must be start or query`，而工具摘要写着 "…or stop" | 摘要与实现不一致 | `action=stop` ≡ `query` + `stop=true`；错误信息改 `action must be start, query or stop` 并给 `allowed` + `fix` |
| C | `runtime.object {action:"inspect", path:"/root/Main"}` → `not_found`，随后模型改用 `tree` 再猜句柄 | 游戏侧 `GameObjectService` 的 inspect/get/set/call/release 只走 `_resolve(handle)` | `handle<=0` 且给了 `path` 时先走 `_attach`（节点自动挂句柄）再分发；`path` 为空时回 `invalid_params` + `accepted:["handle","path"]` + 中文 `fix` |
| D | `workspace.apply_patch` 5 次 `invalid_patch`：`*** End Patch` 尾行、`@@ func xxx()` 无行号 hunk、hunk 行数与声明不符 | 解析器只认严格 unified `@@ -a,b +c,d @@` | 新增 apply-patch 解析：`*** Begin/Update/Add/Delete File`、`*** End Patch`、`*** Move to:`（明确报不支持重命名）；`@@` 或 `@@ 上下文` 视为**锚点 hunk**，应用时按上下文块搜索定位；声明计数与正文不符时按正文修正并在 `normalized` 里回报 |

### 1.1 第五个洞：被截断的一轮被当成"做完了"

修完上面四条、重跑真实模型时当场撞上：`auto/deepseek-v4.1-flash` 在 `agent.team` 回了 `unsupported` 之后，把 **16384 个输出 token 全用在隐藏思考上**（网关 usage 里 `completion_tokens_details.reasoning_tokens=16384`），正文和工具调用都是 0，`finish_reason=length`。旧循环把这一轮当成正常回答：追加一条**空的 assistant 消息**、状态写 `done:length`、整个任务在第 2 步结束。

三处改动：

| 位置 | 行为 |
|---|---|
| `_finish_stream`（`length` 分支） | 不再收尾。有半截正文就先落进 transcript 并清空缓冲；然后注入一条**中文 user 提示**（"不要再推演，立刻调用一个工具……单个文件一次写入不超过 200 行"），重发请求。连续截断上限 `max_truncation_retries`（默认 2），超了才收尾，并写一条可读的说明而不是留白 |
| 正常收尾 | 空正文不再写入空 assistant 消息（多数 OpenAI 兼容网关会拒绝这种历史），改成确定性说明 + `status=done:empty` |
| `agent.team`（无团队策略） | 失败结果补 `hint`：这个工程没有团队策略，单人模式不需要选岗位，直接调具体工具。之前只有一句 `unsupported`，模型没有出口 |

`tests/g294_truncation.py` 用一个假网关（前三帧 `finish_reason=length`、无正文）复现：**9/9**，包括"重试时发出去的是 user 消息""请求历史里没有空 assistant""重试预算用完后有可读说明"。

### 1.2 素材"写了但没导入"

run2 画了 9 张 PNG，`canvas.export` 回 `saved=true`，但文件没有 `.import` 侧车，`Sprite2D` 挂上去是空白，而所有逻辑判据照样通过。G293 的结论是"让模型自己再调一次 `resource.import_settings`"，真实模型并不会记得。

改成 `canvas.export` 落盘后**同步导入一次**（`ResourceImportQueue::import_now`），回包带 `imported`；失败才回 `import_error` + 中文 `fix`。同一处也覆盖 `jpg/webp`。

### 1.3 读回被裁成"看起来没写完"

`workspace.read` 本来就有 `offset/limit`（默认 12000 字符）并回报 `truncated`/`total_chars`，但 `tool_result_text` 为了省上下文又把 JSON 里的长字符串裁到 3000 字符。模型读到 7 KB 脚本的 3000 字符 + `…[truncated]`，判断"文件没落盘/只写了一半"，于是连续四次整文件重写（2761 → 3491 → 6748 → 7159 字节）。

改法：当结果是**工具自己已经分页过**的读取（`data.total_chars` 存在且 `truncated=false`，且不超过 16 KB）时，外层不再二次裁剪，直接信任工具的分页信息。

### 1.4 证据档拿到空对话

驱动按 mtime 取 `agent_chats_*.json`，撞上一个刚被打开工程写出的 604 字节空档，把 192 条消息的对话档盖掉了——和"历史对话消失"是同一类观感问题，但发生在采集侧。改成**优先取有消息的档**、并在复制后打印 `msgs=` 供核对。

## 2. 关键实现点

- **选择器解析复用 attach**：`engine.object` 的 `name` 走 `Engine::has_singleton` + `_singleton_is_attachable`（非完全访问只放编辑器单例与服务端单例），`path` 走"编辑场景内节点 / `res://` 资源"两条既有分支。行为与 `action=attach` 完全一致，避免第二套解析规则。
- **锚点 hunk 的定位**：`PatchHunk.fuzzy`；应用层把 hunk 的旧侧行（`' '` 与 `'-'`）当作连续块，从上一个 hunk 的游标开始找第一个完全匹配的位置，找不到报 `hunk context block does not appear in the file`（带行号）。只有 `+` 行的纯插入 hunk 落在当前游标处。
- **删除整文件**：`*** Delete File:` 不带正文，解析出 `PatchFile.delete_all`，应用层直接删（文件不存在则 `already_applied`），仍然走事务备份与回滚、仍然要确认门。
- **宽容不静默**：所有宽容动作都写进 `PatchParseResult.notes`，回包 `data.normalized` + `warnings: ["patch_normalized: …"]`。模型能看见"你的补丁被怎么解释了"，人也能在审查面板里看见。

## 3. 验收判据的补丁（同一轮）

G293 的 art 组 12/12 通过但画面全空，因为 12 条判据只看 `playtest_state` 的逻辑值和"PNG 有字节"。`tests/g291_agent_game.py` 增加两条：

| 判据 | 判什么 | 失败样例 |
|---|---|---|
| `assets_imported` | 项目里每个 `png/svg/jpg/webp/wav/ogg/ttf/otf` 都有同名 `.import` 侧车（排除 `.godot/`、`addons/`） | art 组原始产物：10 张 PNG 全部缺侧车 |
| `capture_not_blank` | `runtime.capture stats=true` 的 `likely_blank=false`，且 `unique_colors` 达线：有素材 ≥64 色，纯节点 ≥3 色 | 全空画面只有背景一色 |

`--product` 事后审计（`--skip-model --product <tree>`）会先等导入扫描落定（`IMPORT_SETTLE_PENDING`），因为打开工程本身会触发导入；会话内跑不加等待——编辑器一直在跑，缺侧车就是模型自己没导入。

实测两个归档产物：

| 产物 | 素材 | `unique_colors` | 结果 |
|---|---|---|---|
| `tests/fixtures/g293-breakout-art`（允许素材） | 10 张 PNG | 1024（capped） | 14/14 PASS |
| `tests/fixtures/g291-breakout-model`（纯节点） | 0 | 153 | 14/14 PASS |

## 4. 回归

- 新增 `tests/g294_tool_ergonomics.py`：**31/0**（单例按 name、节点按 path、无选择器报错、`*** Add File`、`***` 无行号改文件、计数不符、`*** Delete File`、严格 diff 不回归、真游戏起停 + 按 path inspect + `action=stop`、canvas 导出即导入、`agent.team` 有中文出口）。
- 新增 `tests/g294_truncation.py`：**9/0**。
- 既有：`tests/g293_import_dir.py` 9/0、`tests/g293_scene_script_path.py` 9/0、`tests/g293_step_budget.py` 47/0、`tests/g292_changes_tools.py` 16/0、`tests/g76_tools.py` 196/0（129 工具）、`tests/g83_schema.py` 20/20。
- `tests/g83_schema.py` 两处断言是陈旧值（`workspace.read` 的 `mode` 早在 G281 就有 `bytes`），顺手对齐。
- `python tools/check.py` OK（129 工具 / 211 Python）。

## 5. 真实模型复跑（`--brief art`，`auto/deepseek-v4.1-flash`）

| 轮次 | 预算 | 结果 | 卡点 |
|---|---|---|---|
| run1 | 40 步 | 2 步 `done:length`，1/8 | 隐藏思考吃满 16384 token（§1.1） |
| run2 | 40 步 | 0/8 | 9 张 PNG 没有 `.import`（§1.2）；7 KB 脚本读回被裁成 3 KB（§1.3） |
| run3 | 64 步 | **5/9** | 模型把验收命令起名 `breakout_state`（brief 要求 `playtest_state`）、砖块做成 7×5=35 块 |

run3 产物（`tests/fixtures/g294-breakout-model/`）实机截图：深空星云背景、四色高光砖、青色胶囊挡板、中文 HUD「分数 40 · 砖块 31」；`runtime.capture stats` 报 `likely_blank=false`、`unique_colors=1024`（capped）。**素材链路已通**；剩下的红是模型没按 brief 注册命令与行列数不符，不是引擎画不出来。

## 6. 边界

- 锚点 hunk 只在"上下文块唯一"时可靠；重复块会命中第一处。带行号的 hunk 仍按行号，不受影响。
- `*** Move to:`（改名）明确不支持，仍是 `invalid_patch` + "renames are not supported"。
- `engine.object` 的 `name` 解析沿用 attach 的可挂载白名单：非完全访问下 `Engine`、`OS` 这类全局单例仍不可挂（这是安全边界，不是缺陷）。
- `assets_imported` 是"文件有侧车"而不是"侧车最新"：素材被替换但没重新导入仍会漏过，需要时再收紧到 mtime。
