# 338 — 三条红探针的收口：真实模型多轮、角色数漂移、发布门与审阅叠层

日期：2026-12-15
前置：`docs/337`（截图载荷被文本化删掉），HEAD `f4ba1056`

四条里没有新的引擎 bug：三条是探针按一个已经不存在的世界写的，一条是按“错的过程”
断言的。逐条给出为什么改探针而不是改引擎。

## 一、`g404m_skills_model`：真实模型需要第二轮以上

失败项是 `final answer names the skill` / `final answer quotes the description`，答复是
“我已经拿到了技能清单。为了确认「项目内安装」的那个技能，我再核对一下项目目录。”

探针只发两次请求：第二次的 `content` 直接当最终答复。真实模型在第二次仍然会调工具
（核对目录），于是 `content` 里只是一句过渡话，`tool_calls` 被丢掉了。

**修法**：把“继续喂工具结果直到模型不再调工具”做成一个最多四轮的循环，工具照常真实
执行、结果照常回填；只有模型停下来时才取 `content` 作为答复。工具与技能内容仍是真
executor 产出的，没有放松任何断言。

## 二、`g411_skill_packs`：角色数写死 23

`ROLE_COUNT = 23`，而 `core/team_policy.cpp` 已经是 25 个 `add_job()`（G414 加了
`tools`、`security`），于是三条断言同时红：包数、角色目录数、roster 里的 role 包数。
引擎本身是对的：`check.py` 的 `[6/7] role skills` 认 25 包。

**修法**：`ROLE_COUNT` 改为从 `core/team_policy.cpp` 数 `add_job(`，与 `check.py` 同一
真相源；顺带把文档串里的“23 game-team jobs”改掉，避免下一轮又照抄。

## 三、`g78r_release`：三处“过程假设”都过期了

1. **`task_plan_tools` 5 ≠ 3**：mock 用“请求里有多少条 tool 消息”推断进度。计划那一轮
   的上下文超了 history 预算（计划 JSON + 校验提示），上下文压缩把工具消息剪掉，计数
   回落，mock 把同样的步骤又发了一遍。mock 自己选的步骤，就该自己记：改成按 tag 的步
   进游标 `PROGRESS`。
2. **`task_plan_text` 拿到 `Northstar Studio`**：`decide()` 取“最后一条 user 消息”的标签。
   计划校验那一轮，引擎会追加一条不带标签的 user 提示，于是标签丢失、回落到默认的
   `read_project`。改成取“最后一条**带标签**的 user 消息”。同一原因下，`fault_after_malformed`
   的复读用了和首个任务相同的 `read_project` 标签，与步进游标撞车（第二步直接答复、不调
   工具），因此给它单独的 `read_project_recovered` 脚本。
3. **`side_scene_saved` 磁盘上没有改名**：agent 的写走审阅叠层，`scene.save` 只把场景文本
   **暂存**（`saved=false, staged=true, pending=N`），要点“保留”才落盘。发布门之前从不按
   这个按钮，于是内存里有 `AgentMarkerRenamed`、磁盘上没有，看起来像“保存丢了”。
   探针改为在 20 个任务之后调用 `llm_keep_writes()`（就是 dock 的保留按钮），并新增
   `side_changes_kept` 断言保留本身成功。

## 证据

| 探针 | 修前 | 修后 |
| --- | --- | --- |
| `g404m_skills_model` | FAIL 2/8 | PASS 8/8（真实网关，答复点名 `godot-scene-authoring` 并引描述） |
| `g411_skill_packs` | FAIL 3/44 | PASS 44/44，`G411_SHIPPED=26` |
| `g78r_release` | FAIL `task_plan_tools` / `task_plan_text` / `side_scene_saved` | PASS `FAILURES=0` |
| `g78r_release --bigscene` | — | PASS `FAILURES=0`（400 节点大场景） |

## 边界

- `g404m` 仍然依赖真实网关，网关不可达时自报 `SKIPPED` 并以 0 退出；这是既有约定。
- `g411` 的真相源现在是 C++ 里的岗位表，岗位增删不需要再改探针；`check.py` 与它读同一处。
- `g78r` 的 mock 步进游标假定同一 tag 在一个进程里只跑一轮；新增复用 tag 的用例时必须
  换标签（已在驱动里注明）。
- “保存需要保留”是设计而不是缺陷：审阅叠层的意义就是把磁盘写入留到最后一次显式确认。