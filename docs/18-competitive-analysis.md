# 18 · 竞品调研：Godot 的 agent 生态里谁在做什么

一句话：**通道层（MCP 遥控器）已经很拥挤，能力层（把能力长进引擎里）几乎是空的——
但"几乎"不等于"空"**，有两个方向完全一致的小项目在位：Solers（Godot fork + 引擎内
agent）与 GDLLM（in-editor harness）。

本文是调研记录，不是营销材料。**它同时记录了我们的弱项**，因为弱项才是下一步的输入。
调研方法与其局限见 §1，各家的判断都以原文为证据（引用 README / TOOLS.md 的原文）。

---

## 0. 结论（先看这段）

| 判断 | 内容 |
| --- | --- |
| 生态形状 | 三类东西，不是一类：① MCP 通道（遥控器）② 提示词技能（教 agent 写代码，**零引擎接口**）③ 引擎内 agent（把能力沉进引擎） |
| star 数不代表水平 | 榜首 39,985★ 的 Claude-Code-Game-Studios 与 9,348★ 的 awesome-gamedev-agent-skills **完全没有任何引擎接口**，是纯 markdown 工作流。star 数衡量的是传播，不是工程深度 |
| 我们的机制优势成立 | 撤销真栈、权限三层、`dry_run`、确认门、生成式契约、句柄生命周期——这六项里前四项**插件形态做不到**，不是自我安慰 |
| 但仍有短板 | **运行时自证**（✅ 冻结/注入/读状态 + `runtime.step` 帧门控异步步进）、**视觉**（✅ 4 固定视角 + `save_to` + `vision_mode` 路由已落地，仍缺 hi-godot 的 `game`/`cinematic` 视角）、**域宽度**（90 vs 120+ ops / 157；script 四件 + animation stop/queue/blend + TileMap/GridMap 批量 + 音频建删 bus/效果器链 + 材质贴图路径已补；仍缺更细的动画曲线编辑、audio 布局落盘） |
| 同位置竞品 | [Solers](https://github.com/brandlll-lee/SolersEngine)（38★，Godot 4.7.1 fork，"AI 成为引擎内一等操作者"）、[GDLLM](https://github.com/Exonfang/gdllm-godot-agentic-harness)（40★，in-editor harness）。两者都**规模很小**，Solers 仍是架构文档阶段 |
| 最该认真对待的一句 | Solers 的设计原则第 7 条：「能用插件验证的，不急着深 fork。只有当公开插件 API 阻碍稳定性、用户体验、性能或安全时，才把能力下沉到 C++ fork 层。」这是对**我们的核心选择**最有力的反论，见 §5 |

---

## 1. 调研方法与局限（先说清楚，免得后人当成穷举）

- 在 GitHub 用四组关键词按 star 降序取头部：`godot mcp`、`godot ai plugin`、
  `godot copilot`、`godot ai agent editor`；再补 `godot fork ai agent`、
  `godot engine native agent in-engine`。
- 头部项目逐个读 `README.md` / `docs/TOOLS.md` 原文，不依赖项目自述之外的二手评价。
- **局限一：没有真实安装量。** 公开数据只有 star / fork / last push。hi-godot 自述
  「21,000+ 月活、30M+ 调用」，这是**自述匿名遥测**，无法验证。
- **局限二：本轮撞了 GitHub 匿名 API 限流**（`rate_limit` 显示 `remaining: 0`，
  60 次/小时），后期部分 README 是通过 `raw.githubusercontent.com` 直取，仍有若干
  文档取不到（例如 `docs/SOLERS_TOOLS.md`、`modules/solers_ai/README.md` 均 404）。
  因此**这是"尽头采样"，不是穷举**。
- **局限三：`web_search` 工具在本环境不可用**（DeepSeek search 端点返回 401），
  全部结论来自 GitHub API + raw 文件。

---

## 2. 三类玩家（不是同一个赛道）

| 类别 | 代表（★ 为调研时 star） | 本质 | 工程深度 |
| --- | --- | --- | --- |
| **MCP 通道 / 遥控器** | [hi-godot/godot-ai](https://github.com/hi-godot/godot-ai) 3591 · [Coding-Solo/godot-mcp](https://github.com/Coding-Solo/godot-mcp) 6690 · [tugcantopaloglu/godot-mcp](https://github.com/tugcantopaloglu/godot-mcp) 520 · [youichi-uda/godot-mcp-pro](https://github.com/youichi-uda/godot-mcp-pro) 647 · [satelliteoflove/godot-mcp](https://github.com/satelliteoflove/godot-mcp) 188 · [fennara](https://github.com/fennaraOfficial/fennara-godot-ai) 320 | GDScript/C# addon + 外部 server；**agent 本体在 Claude Code / Cursor / Codex 里** | 差异极大，见 §3 |
| **提示词技能** | [Claude-Code-Game-Studios](https://github.com/Donchitos/Claude-Code-Game-Studios) 39985 · [awesome-gamedev-agent-skills](https://github.com/gamedev-skills/awesome-gamedev-agent-skills) 9348 · [GodotPrompter](https://github.com/jame581/GodotPrompter) 972 · [Game-Dev-Agentic-Skills](https://github.com/thedivergentai/Game-Dev-Agentic-Skills) 975 | 纯 markdown 工作流 + `AGENTS.md`，**没有引擎能力层**，靠文件系统 + headless 检查 | 与引擎无关 |
| **引擎内 agent** | [Solers](https://github.com/brandlll-lee/SolersEngine) 38 · [GDLLM](https://github.com/Exonfang/gdllm-godot-agentic-harness) 40 · [GAI](https://github.com/godot-fun/gai) 228 | 把 agent 循环沉进引擎/fork | 见 §4 |

> GAI 虽然"built in Godot"，但它是**把 Godot 当 UI 框架跑一个桌面 coding agent**，
> 仍然是"在外面读写文件"，不是给编辑器做能力层。归到"引擎内"只因它的载体是引擎。

---

## 3. 通道层三家，水平差得很开

### 3.1 hi-godot/godot-ai —— 工程化最完整，是我们唯一要认真对标的

原文证据（`docs/TOOLS.md`）：**46 个 MCP 工具 / 120+ 操作**，用 `<domain>_manage` 汇总
（"keeps the tool count well below the 100-tool caps some clients enforce"）。有 CI +
codecov + Discord + 安全公告流程。硬能力：

- `batch_execute`：**原子执行、首个错误即 rollback**
- `test_run`：在编辑器里跑 GDScript 测试套件（`McpTestSuite` API）
- `logs_read`：plugin / game / editor / 合并 四路日志缓冲
- `editor_screenshot`：`viewport` / `viewport_2d` / `cinematic` / `game` 四种视角，
  `save_to` 落盘、`include_image=false` 只回元数据、**vision routing**
- `project_run`：启动游戏并等 `_mcp_game_helper` 心跳，回 `game_status`
  （`live` / `not_live` / `break`，带 `run_id` 与 `stale_run_id`）
- stale revision 写前拒绝；**明确标注哪些操作不进编辑器 undo**（"file writes are not undoable"）

弱点：**没有能力位分层**（认证只到每台编辑器的轮换 token）；**没有 `dry_run` 预演**；
安全靠"标注"而不是机制。

### 3.2 satelliteoflove/godot-mcp —— 工具最少，但打中我们最缺的一环

21 工具 / 86 操作，主张是"**让 agent 验证自己的改动**"。原文：

- **确定性 playtest**：冻结游戏时钟、按精确步长推进，输入序列与游戏推进永不竞争
- **廉价观察**：运行时实体状态（位置、速度、动画态、自定义数据）走结构化 JSON，
  "大多数『屏幕上发生了什么』的问题不用花视觉 token 截图就能答"
- **真输入**：命名 action + 模拟量、手柄按钮与摇杆向量、带修饰键的原始按键、相对鼠标、文本输入
- **场景搭建**：在运行中的游戏里跑 GDScript（发武器、跳到第 3 波、生成测试 bot），
  不需要往游戏代码里埋调试钩子

示例流程（原文）：`run frozen=true` → `exec GameState.wave=3` →
`step_until "boss 存在"` → `runtime_state digest` → `step 500ms + dodge input` →
"值得花 token 时才截图"。

我们对应位置是空的。

### 3.3 tugcantopaloglu/godot-mcp —— 覆盖最广，工程最糙

157 工具（网络/3D/2D/UI/音频/动画树/文件 IO/运行时执行/物理/信号/项目创建），
基于 Coding-Solo 的架构扩展。但读全文：**`undo` / `dry_run` / `confirm` 各出现 0 次**，
安全只在 README 里一句"运行时求值与生成脚本用的是引擎进程账号权限，请用独立账号或容器"。
即"开放了任意代码执行，没有任何闸门"——这正是我们刻意不做的事。

### 3.4 元老与半停更

[Coding-Solo/godot-mcp](https://github.com/Coding-Solo/godot-mcp) 6690★ 是最早的
（2025-02），只有 20 个基础工具，**最后 push 2026-04，已半停更**；tug 那个 fork 就是在它上面长出来的。

---

## 4. 同位置竞品（必须承认它们存在）

### 4.1 Solers —— Godot 4.7.1 fork + 引擎内 agent

原文（`README.md` + `docs/SOLERS_ARCHITECTURE.md` v0.1，2026-06-06）：

> "Solers 是一个兼容 Godot 的 AI 原生游戏引擎发行版。它不是一个聊天插件，也不是一个
> 只会改代码的外部 AI 编程助手。Solers 的核心产品思想是：**让 AI 成为引擎内部的一等
> 操作者**，能够像人类开发者一样观察、修改、运行、验证和导出项目，并且所有操作都发生在
> 真实的编辑器与运行时状态之上。"

它的"不可妥协的设计原则"里，有四条与我们的做法逐条对应：

| Solers 原则 | 我们的对应实现 |
| --- | --- |
| "AI 操作必须可观察、可撤销、可审计，尽可能接入 Godot 的 undo/redo" | `UndoRedo` 真栈 + `undo_seq` + 每工具声明 `undo` |
| "优先使用引擎操作，而不是直接改文件" | 工具执行而非写 `.tscn` 文本 |
| **"工具面要少而精：30~40 个高质量、可组合、schema 清晰的工具，胜过 150 个浅层泛工具。工具数量不是护城河"** | 我们 90 / tug 157 —— 它明说 157 那种路线没有护城河 |
| "验证是生成的一部分。一次 run 不应停在『改完了』" | **我们缺这一环**（见 §6） |
| "BYOK 是底线" | 我们 `agent.llm.config`（endpoint/model/key 可配，不进仓库） |

它的架构闭环 "意图 → 计划 → 引擎原生操作 → 状态观察 → 自动验证 → 用户可理解的结果"
与我们的 `tools.call` 循环同构，但**它的"自动验证"是内建进闭环的，我们的不是**。

**成熟度**：`pushed_at` 2026-11-18，但架构文档是 v0.1 规划稿，工具文档路径取不到
（`docs/SOLERS_TOOLS.md`、`modules/solers_ai/README.md` 均 404）→ 判定为**仍在规划/早期**。

### 4.2 GDLLM —— in-editor agentic harness（插件形态）

原文：GDScript 插件，"fully transparent in-editor agentic harness"。
主张值得抄的两条：

- **"Compared to Opencode, GDLLM completes the same tasks in roughly half as many tokens"**
  —— 靠 **progressive disclosure**：主 agent 一开始几乎什么都不知道，按任务需要才拉取深知识。
- **"Edits, whenever possible, are automatically engine-validated after changes and errors
  are surfaced to agents"** —— 改完自动过引擎校验，错误回灌给 agent。
  我们有 `state.snapshot` 但没有"改完自动校验并把错误回灌"这条硬接线。

---

## 5. 开放问题：深 fork vs 薄插件（Solers 第 7 条原则）

Solers 明写：

> "能用插件验证的，不急着深 fork。只有当公开插件 API 阻碍稳定性、用户体验、性能或安全时，
> 才把能力下沉到 C++ fork 层。"

我们的选择**正好相反**（C++ 模块编译进引擎）。这条反论必须正面回答，否则我们的核心
选择就只是偏好。现有证据能支持到这个程度：

| 我们声称的深 fork 收益 | 证据强度 |
| --- | --- |
| 真 `UndoRedo` 集成（do/undo 双 step、`undo_seq` 可查） | **强**。插件可以通过 `EditorUndoRedoManager` 也拿到一部分——但"每个工具的 do/undo 成对生成、失败可回滚"要求我们拥有事务边界，插件只能"包一层" |
| 能力位三层强制（启动档 ∩ 会话档 ∩ 工具内） | **强**。启动档是**进程级**的（`--agent-write` / `--agent-allow-danger`），插件拿不到"这个进程允许被干什么"这个层面 |
| `dry_run` 预演（114 个工具里的写/控制类全有，返回 do/undo 两条 step） | **中**。插件也能试算，但要和真执行共用同一份代码路径才算数 |
| 句柄生命周期（租约 / STALE / 引用保活） | **中**。插件可以用 `instance_id` + 每次调用重解析，代价是每次多一次查找 |
| 生成式契约（`specs/*.toml` → C++/Rust/Python + CI 校验） | 与 fork 无关，纯工程纪律 |

**结论边界（必须诚实）**：我们还没验证过"薄插件 + 少量 C++ 补丁"能否拿到前三项。
在没有这个验证之前，**不能说深 fork 已被证明更优**，只能说"我们选的那条路确实拿到了
插件形态拿不到的三件事，代价是 rebase 与分发"。

**要不要补这个验证**（写一个最小插件原型，只做 `dry_run` + 能力位，量一下差多少）：
见 §7 的待办，目前**未做**。

---

## 6. 我们 vs 最好的竞品（诚实版，弱项加粗）

| 维度 | 我们（GodotAgent） | 最好的竞品 | 谁强 |
| --- | --- | --- | --- |
| 集成方式 | **C++ 模块编译进引擎** | GDScript addon + 外部 server | 我们（能碰 UndoRedo / ObjectDB / 主线程） |
| 撤销 | 真 `UndoRedo` 栈、`undo_seq` 可查、每工具声明 `undo` | hi-godot 标注"哪些可撤销" | **我们（机制 vs 文字）** |
| 预演 | 114 个工具里的写/控制类全有 `dry_run` | 基本没有 | **我们** |
| 权限 | 启动档 × 会话档 × 工具内三层，24 能力位 | 客户端权限设置 / 每编辑器 token | **我们** |
| 确认门 | destructive 必须签字 + token + 参数绑定 | 无 | **我们** |
| 契约 | `specs/*.toml` 生成三侧常量 + CI 校验 | 手写 schema | **我们** |
| 对象生命周期 | 句柄表 + 租约 + STALE + 引用保活 | revision / stale 检查 | **我们** |
| 批量原子 | 有 `tools.batch`（首错回滚） | hi-godot `batch_execute` 首错回滚 | **相当** |
| 测试运行 | 有 `script.test_run`（真机 106 条） | hi-godot `test_run` + `McpTestSuite` | **相当** |
| 日志回灌 | `logs.list` / `logs.read` 分 editor/game 两路；事件流里也能收 `log` | hi-godot `logs_read` 四路分源 | **部分相当**（我们两路，够当前） |
| **运行时闭环** | `runtime.*` 8 个工具（含 `runtime.step` 帧门控步进、`editor.run.scene` 起停）：冻结/步进/注入/读状态/音频总线 | satelliteoflove：冻结时钟 / 步进 / 注入 / 读运行时状态 | **相当**（game/cinematic 相机与场景重载仍缺） |
| **视觉** | 4 固定视角（top/front/right/back）+ `save_to` + `vision_mode`（auto/always/never）与每步图片预算；单视角/多视角都转 `image_url`，模型只看一轮 | hi-godot：4 视角截图 + `save_to` + vision routing | **相当**（仍缺 game/cinematic 视角） |
| 脚本编辑 | `script.create` / `script.patch` / `script.test_run` / `script.check`（parse 级检查，不执行） | 双方都有 `script.create/patch`（hi-godot 还带 GDScript 校验） | **部分相当**（校验仍他们） |
| 域宽度 | 114（scene 28 / resource 16 / editor_ui 28 / runtime 6 / logs 2 / script 5 / animation 11 / tilemap+gridmap 6 / audio 9 / material 3） | 157（tug）/ 120+ ops（hi-godot）：动画队列、TileMap 批量、音频效果器 | **仍偏窄，但四类最小闭环已补齐并加深** |
| 分发 | 需自建引擎二进制 | AssetLib 一键装 | 他们 |

**一句话解读**：我们的**机制深度**领先所有开源对手，**视觉**已追平固定视角/落盘/路由这一段，
**域宽度**仍有差距；运行时自证已有主体（冻结/步进/注入/读状态 + `runtime.step` + 真起停），
域宽度是“真正能在游戏引擎里做游戏”的门槛，不是加分项。

---

## 7. 由这份调研推出的下一步（按"能在引擎里干活"排序）

1. **运行时闭环**（对标 satelliteoflove）：✅ 主体已落地（`runtime.state.get` /
   `runtime.action.list` / `runtime.time.set` / `runtime.action.press|release` /
   `runtime.step` 帧门控步进）；`editor.run.scene` 真起停与 `engine.quit` 真退出码
   已在 `--tests lifecycle` 20/0 验证。
2. **快赢三件**（对标 hi-godot）：✅ 已全部落地——`tools.batch`（原子回滚）、
   `script.test_run`（跑 GDScript 套件）、`logs.list` / `logs.read`（日志分源）。
3. **视觉**：✅ 已补 4 固定视角（`view=top/front/right/back`，截完恢复相机）、
   `save_to` 落盘与 `vision_mode=auto|always|never` + 每步图片预算；真机
   `llm_vision.py` 14/14（4 视角非空且互异、PNG 头正确、相机恢复、auto 有图、
   never 为 0）。二进制旁路 ✅ 已接（`blob=true` → `__bin__`，M4/T3 真机验过）。
   仍缺 hi-godot 的 `game` / `cinematic` 视角。
4. **域宽度**：✅ 2026-11-30 已补 `script.create/patch` 与 P5 深度（animation
   stop/queue/blend、TileMap/GridMap 批量、音频建删 bus + 效果器、材质贴图路径）。
   仍缺更细的动画曲线编辑与 audio 布局落盘。
5. **可选验证**：薄插件原型（量“深 fork 到底多拿了什么”），见 §5，目前**未做**。

---

## 8. 调研清单（可复现）

按 star 降序读过的项目（`★` 为调研时数值，会变）：

```
Coding-Solo/godot-mcp                 6690   20 工具，2026-04 后半停更
hi-godot/godot-ai                     3591   46 工具 / 120+ 操作，CI+codecov，本段 §3.1
youichi-uda/godot-mcp-pro              647  162 工具
ee0pdt/Godot-MCP                       623   早期 fork，25 open issues
yurineko73/Godot-MCP-Native            879   原生 MCP Server，无外部依赖
DaxianLee/godot-mcp                    556
tugcantopaloglu/godot-mcp              520  157 工具，§3.3
tomyud1/godot-mcp                      455
IvanMurzak/Godot-MCP                   355   C#（.NET 项目）
fennaraOfficial/fennara-godot-ai       320   Rust + MCP + 内置 chat dock
satelliteoflove/godot-mcp              188   21 工具 / 86 操作，确定性 playtest，§3.2
godot-fun/gai                          228   引擎做 UI 的桌面 coding agent
brandlll-lee/SolersEngine               38   Godot fork + 引擎内 agent，§4.1
Exonfang/gdllm-godot-agentic-harness    40   in-editor harness，§4.2
minosvasilias/godot-copilot            291   代码补全（旧，davinci 时代）
jame581/GodotPrompter                  972   提示词技能，无引擎接口
Donchitos/Claude-Code-Game-Studios   39985   提示词技能，无引擎接口
gamedev-skills/awesome-gamedev-agent-skills 9348  提示词技能，无引擎接口
```

**读这份清单的纪律**：star 数不代表工程水平（前二名零引擎接口）；判据一律回到
"它的工具能不能改引擎状态、改完能不能自证"。
