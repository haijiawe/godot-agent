# G410 领域手册（playbook）：让 agent 像专家那样用引擎

## 为什么要这一层

工具面已经有 170 个工具，但"有工具"和"会用"是两件事。同一批工具，专家用起来是两个调用解决，新手用起来是八次试错——差别不在工具，在于**知道先做什么、参数填什么、哪一步会静默失败**。

这份知识原来只存在于系统提示里（`kSystemPromptZh` 那二十几行），问题和它解决的问题一样明显：它是 C++ 字符串，改一句话要重新编译；它只有一份，无法按领域拆分；它没有被校验，写着写着就会引用已经改名的工具。

上游 `crates/experts` 给了正确形状，这里学的是它的三条规则，不是它的代码：

1. **拒绝，不警告**。上游丢掉一行 `tools:` 会把只读审阅者变成能跑命令的人格。所以拼错的键、缺的字段、悬空的交叉引用，整份拒绝并点名文件。
2. **正文是字节**。评审过的正文就是模型看到的正文，加载器不做规范化、不裁剪、不重排。
3. **一个命名空间**。同名手册要么被明确覆盖并报告，要么是错误；不存在"看谁先加载"。

## 一篇手册长什么样

`modules/agent/playbooks/<slug>.md`，frontmatter 只有六个键：

```markdown
---
name: runtime-verification
title: 用 playtest 证明游戏真的能玩
summary: 断言的写法、等待的正确姿势，以及为什么 engine.call 不能当验收证据
when: 要验证一个玩法是否生效、复现一个只在运行时出现的问题、或者准备收尾交付时
roles: [qa, godot, orchestrator]
tools: [playtest.run, runtime.run, runtime.wait, runtime.command]
see: [game-skeleton, gdscript-authoring]
---
正文……
```

- `name`：slug，只允许 `a-z0-9-`，≤48 字符。它是模型要逐字复制的标识符、项目覆盖时的文件名、覆盖报告里的键，所以一个字符集管三处。
- `title` / `summary` / `when` 必填。`when` 是索引里那半句触发条件，缺了它就没人知道什么时候该读。
- `roles` 可空（空=对所有岗位适用）；`tools` 是这篇手册声称用到的工具，`playbook.check` 会逐个对着真实注册表验证；`see` 是交叉引用，指向不存在的 slug 会被拒。
- frontmatter 只接受标量（`skills` 那套解析器：嵌套值、块标量、重复键都拒绝）。长文本的归宿是正文，不是 frontmatter。

## 三层，后面的覆盖前面的

```
内置（编译进二进制） → user://agent_playbooks → <project>/.agent/playbooks
```

- 内置从 `playbooks/*.md` 经 `tools/gen-playbooks.py` 编译成 `playbook/playbook_builtin.cpp`（非 ASCII 字节写成八进制转义，生成文件是纯 ASCII，不受构建机源码字符集影响）。`tools/check.py` 会重算一遍并对比，表过期直接失败。
- 项目层同名文件**替换**内置正文，不是追加：覆盖后内置那段话不再出现（g410 用标记断言了这一点）。
- 每次覆盖都进 `overrides`，格式是 `<slug>: <新路径> (<层>) overrides <旧路径> (<层>)`。静默覆盖和静默丢弃是同一种错误。

## 两级校验，各管一件事

**扫描期（结构）**：键名白名单、必填字段、slug 字符集、正文非空、正文不许留 `TODO`/`FIXME`、单文件 ≤64 KB（超了拒绝而不是截断——截断过的手册没人评审过）、同一层内同名即错。所有失败进 `problems`，带文件路径与怎么改。

**`playbook.check`（语义）**：只有它能回答"手册说的是真的吗"，因为只有它拿得到宿主：

- `tools` 里每个名字必须能在 `ToolRegistry` 里找到，否则 `unknown_tool` + 修复建议。**工具名属于这个构建，没有正当的差异**，所以这是硬错误。
- `roles` 里每个名字必须存在于当前团队策略，否则进 `role_warnings`。**角色名属于某个预设**，换预设后本就不该存在，所以只提醒不判错。
- 没有加载策略时 `roles_verified=false` 并写明"没有校验角色"，而不是给一张干净的健康证明。

这套分工是这次实现里最值得保留的决定：结构错误在写的时候就知道，语义错误只有在引擎里才知道，两者混在一起会让"手册写得对不对"变成一个说不清的问题。

## 内置的八篇

| slug | 解决什么 |
| --- | --- |
| `game-skeleton` | 从空工程到能跑：主场景/输入/骨架/一次一个机制/验收契约的正确顺序 |
| `scene-authoring` | 节点该建成什么、六个 op 怎么排、为什么不手改 `.tscn` |
| `gdscript-authoring` | 三步验证（诊断→script.run→playtest）、四处静默失败、改名走工具 |
| `runtime-verification` | `playtest.run` 的步骤与 `expect`、四种等待、为什么 `engine.call` 不算证据 |
| `2d-art-audio` | 三种出图工具的边界、画布坐标与回读节奏、像素风导入设置 |
| `ui-layout-and-theme` | 容器→锚点→坐标的层级、`size_flags` 的坑、主题当资源管 |
| `engine-introspection` | `classdb/object/call/static/expression` 的分工与"什么时候必须停" |
| `ship-and-export` | 导入干净→验收全绿→导出能跑三道门，以及导出后要验什么 |

每篇都写成"判断 + 真实参数 + 已知的坑"，不是工具清单。写的时候逐条对过 `specs/tools/*.toml` 与实现：`scene.mutate` 的规范 op 是 `create/set/delete/duplicate/reparent/connect/group`（`instance`/`add` 是别名）；`ui.layout` 的 `anchor` 只接受十二个预设名；`connect` 会校验信号与方法的签名；`properties.script` 挂脚本由 g293 覆盖。

## 接到哪里

- `AgentHost::playbooks_reload()` 在宿主初始化时跑一次（紧跟 `skills_reload()`），输出 `AGENT_PLAYBOOKS_LOADED playbooks=N problems=N overrides=N`。
- 索引折进 `playbook.load` 的工具描述：`Available playbooks: <slug> — <when>; …`（最多 10 条，其余提示用 `playbook.list`）。这样模型在第一份请求里就知道有哪些手册，不用为"发现"花一次调用。
- 系统提示加了一段：领域任务先 `playbook.list` 看有没有对应手册，再 `playbook.load` 取正文；读到不存在的工具说明手册过时，要报告而不是照做。
- 手册进 `shared` 工具基线，23 个岗位都可达。

## 验收

`tests/g410_playbooks.py`（56 项 0 失败）：内置八篇都在、启动扫描行 `problems=3`、索引长度真的折进描述；项目覆盖正文赢且内置段落消失；四个坏文件（拼错键、缺 `when`、悬空 `see`、编造的工具名）分别被拒绝或被 `check` 抓住；角色名对不上只提醒；`limit`/`query`/`role` 三个过滤各断言正反两面。

同轮回归：`g409_market` 51/0、`g162_full_access` PASS、`tools/check.py` OK（170 工具 / 23 岗位 / 170 可达 / 62 包）。

## 没有做的部分

- **不做名册与团队提示拼装**。上游 `experts` 还负责"专家集合 + 团队提示 + coordinator"，本仓库这部分已经在 `team_policy`（23 岗位、包、标准、审批门），再搬一套会变成两套角色定义互相冲。
- **不做自动选择**。哪一轮该读哪篇是模型的判断，不是扫描器的。这里只保证"想读的时候一定读得到，读懂的一定是真的"。
- **不做写入器**。没有 `playbook new`：手册是要被评审的文本，生成器只会生产看起来像手册的东西。