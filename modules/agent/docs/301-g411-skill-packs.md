# 301 · G411 随包技能包与角色作用域

> 状态：已实现、已真机验收。`skill.load` 从"读用户放的资料"扩成"随引擎出厂的资料也能装"，并给技能包加上角色声明与子目录树。

## 1. 为什么要有这一层

G410 把"专家怎么用这套工具"写成了 playbook，回答的是**在这个工具面里按什么顺序做**。它不回答另一半问题：**引擎本身该怎么用**。这部分知识原来靠模型自己的记忆，结果是三类错：

- 方法名记错（`instance` 与 `instantiate`、`set_deferred` 该不该用）；
- 惯用法错（该用 `_physics_process` 的地方用 `_process`，该用信号的地方轮询）；
- 版本错（拿 3.x 的写法套 4.x）。

把官方手册搬进来能解决前两类，但**不能整包搬**：4.4 的手册导出 HTML 约 1.4 GB，其中绝大部分是类参考——而类参考 `engine.classdb` 已经能按签名回答，且永远和本引擎同版本。真正缺的是"讲判断"的部分：教程与最佳实践。

于是这条线的分工是：

| 层 | 内容 | 校验 | 更新方式 |
| --- | --- | --- | --- |
| `playbook` | 本工程验证过的工具顺序与参数 | `playbook.check` 对真实注册表 | 写 md，重编译 |
| `skill`（随包） | 引擎语义、惯用法、为什么 | 抓取脚本 + 生成器一致性 | 重跑 `tools/fetch-godot-docs.py` |
| `engine.classdb` | 方法签名、枚举、默认值 | 引擎自身 | 随引擎 |

## 2. godot-docs 包是怎么来的

`tools/fetch-godot-docs.py` 抓 18 篇 `docs.godotengine.org/en/stable` 的教程/最佳实践页，抽出 Sphinx 的 `div[itemprop=articleBody]`，转成 Markdown，写到 `skills/godot-docs/reference/<slug>.md`。

- 单页上限 90 000 字符，超了截断并在文件末尾标注；单页小于 2 000 字符视为"页面结构变了"直接失败，避免把导航文本当正文。
- 连接抖动重试 3 次；标题旁的小图标（私用区码位）在转换时清掉。
- 每篇文件头写死来源 URL 与版本，便于日后核对。
- 覆盖范围刻意排除：类参考（有 `engine.classdb`）、C#、GDExtension、平台部署细节。

**许可**：正文是 CC BY 3.0，不是本仓库的 MIT。`skills/godot-docs/ATTRIBUTION.md` 是必须随包走的文件，生成器把它一并打进归档（g411 有断言）。

## 3. 多文件包怎么进二进制

引擎启动时没有 `res://`，所以随包技能必须编进二进制；而一个包是**目录**（SKILL.md + reference/*.md），不能一个文件一个 C 字符串。

`tools/gen-bundled-skills.py` 把它们拼成一条扁平字节流，用两行头记录边界：

```
\x1ePACK godot-docs
\x1eFILE SKILL.md
...bytes...
\x1eFILE reference/signals.md
...bytes...
```

- 记录标记用 U+001E（文件分隔符）：Markdown 正文不可能出现，生成器遇到就直接报错。
- 非 ASCII 与 `"`、`\`、换行按 C 字面量转义（非 ASCII 走三位八进制，生成文件保持纯 ASCII，不受构建机字符集影响）。
- 长字面量切块时按"转义原子"切，不会把 `\342` 切成 `\34` + `2`。
- `skill/bundled_skills.cpp` 解析归档、校验相对路径（拒绝 `..`、绝对路径、盘符、反斜杠），再落盘。
- `tools/check.py` 的 `[5/7] bundled skills`：重算归档与 `skill/skill_bundled.cpp` 比对，过期即 FAIL。
- **空归档是合法状态**：`skills/` 为空时生成器出 `""` / size 0，`check.py` 打印 `no shipped packs` 而不是让构建失败（早先版本空目录直接 `SystemExit(1)`，删掉一个包就构建不了，这是一个真实的坑）。

## 4. 装到哪、什么时候装、为什么不覆盖

首次启动（`AgentHost::skills_reload()`）把每个包写到 `user://agent_skills/<pack>/`，然后正常的技能扫描就把它当普通技能看见。

规则只有一条：**目标包里已经有 `SKILL.md` 就不写**。

- 用户在 `user://` 里改过的东西不会被一次升级悄悄替换；
- 想回到出厂版本，删掉那个目录再启动即可（g411 的第三段就是这条）；
- 项目里放一份 `.agent/skills/godot-docs/` 可以整包覆盖随包版本——扫描顺序里项目优先，重名只留第一个。

启动日志一行 `AGENT_SKILL_PACKS packs=24 written=24 kept=0 problems=0`（G412 加进来 23 篇岗位技能后；只有 docs 时是 `packs=1`）；`skills_status()` 把它们一起返回（`packs`、`packs_shipped`、`packs_written`、`packs_kept`、每个技能的 `roles`/`files` 数）。

`--agent-bundled-skills=0` 关闭安装，给"必须看到空名册"的探针用（g404 就是这样一个探针）。

## 5. 角色作用域

`SKILL.md` 的 frontmatter 多认一个键：

```yaml
roles: [godot, engine-dev, tech-art]
```

- 格式容错：`[a, b]`、`a, b`、`a b` 等价；只接受 `a-z0-9-`，非法条目丢弃并进 warnings，不因为一个拼写把整包判死。
- 不写 `roles` = 所有角色可用。这是故意的默认值：忘了写不该让包消失。
- 校验是**建议性**的：`skill.load list=true role=art` 会过滤名册并回报 `hidden_by_role`；按名字加载一个不属于该角色的包仍然成功，只带一条 warning。理由是角色清单会随团队预设变化，硬拒绝会造成"昨天还能读的文档今天打不开"。

## 6. 子目录树

文档包必然有子目录，所以 `SkillEntry.files` 改成递归列举：

- 相对路径、`/` 分隔（`reference/gdscript-basics.md`）；
- 深度上限 4 层、条目上限 240，超了标 `files_truncated` 并在 warnings 说明"按路径读仍然可以"；
- 报错信息里列文件也封顶 40 条，避免一个错误回包把上下文吃满；
- `file=` 的目录包含性校验不变：`..`、绝对路径、盘符仍然拒绝。g411 用 `../../../../secret.txt` 复验了这条。

## 7. 与 playbook 的边界

两个工具的描述里互相指路，避免模型在两名册间随机挑：

- `skill.load`：装进来的资料包；要"这个任务按什么顺序做"用 `playbook.load`。
- `playbook.load`：本引擎自己的规程；第三方文档在 `skill.load`。

系统提示里追加一条：手册管顺序，godot-docs 管语义；签名一律以 `engine.classdb` 为准（文档是 4.4 stable，引擎是 4.8-dev）；两者冲突以手册为准并说明冲突。

## 8. 本轮同时补的五篇手册

`animation-workflow`、`tilemap-level`、`physics-tuning`、`save-and-persistence`、`performance-profiling`。写法与前八篇一致：只写能对过实现的 op 名与参数（`animation.mutate` 的 `track.add/key.insert`、`tilemap.mutate` 的 `cells.terrain_connect`、`physics.mutate` 只有 `layer/mask/disabled`、`runtime.stats` 的 `script_start/script/script_stop`），把"会静默失败的地方"单独列出（坐标单位、`active` 没开、`AdvanceCondition` 不能判 false、`is_on_floor` 依赖 `up_direction`、`res://` 不可写、改名换 `user://` 目录）。

## 9. 验收

`tests/g411_skill_packs.py`（四次真实启动，37 项）。探针**按二进制实际随包情况自适应**：有包就断言安装语义，没包就断言零写入。当前有包，所以走前一支：

- 首次启动 `packs=24 written=24 kept=0 problems=0`（当前随包数；只有 docs 时是 `packs=1`），`SKILL.md`/`ATTRIBUTION.md`/`reference/*.md`（≥10 篇）都在盘上；
- 名册里 `godot-docs` 带角色、带 `reference/...` 文件、不含 `SKILL.md` 自身；索引页列得出各篇；
- 随便挑一篇已落盘的文档读，正文 > 400 字符且带来源 URL（不写死 slug，换包不会假过）；
- `role=art` 过滤掉 godot-docs、保留用户的 `art-notes`、`hidden_by_role=1`；
- 角色不匹配仍加载但给 warning；
- `..` 逃逸被拒且不泄漏 secret；
- 第二次启动 `written=0 kept=1`，且用户追加的标记还在；
- 删目录后第三次启动 `written=1`，标记消失（回到出厂版本）；
- 清空安装目录后加 `--agent-bundled-skills=0`：不打日志、不写盘，项目包照常可读。

没包时的分支保留着：`packs=0`、零写入、`user://agent_skills/` 不被创建。

同构建回归：`g410_playbooks.py` 61/0（内置手册 8→13，探针清单同步）、`g404_skills.py` 41/0（加 `--agent-bundled-skills=0` 保持"空名册"语义）、`g409_market.py` 51/0、`g162` PASS、`tools/check.py` OK。

## 10. 已知边界

- 文档是 4.4 stable 的**快照**，不随引擎分支更新；要更新只能重跑抓取脚本并重编译。版本差异靠系统提示与 `SKILL.md` 里的三条硬规矩约束，不靠自动比对。
- 只覆盖 18 篇，没有类参考、没有 C#、没有 GDExtension、没有各平台部署细节。类签名永远查 `engine.classdb`。
- 随包技能只写 `user://agent_skills/`，不写项目目录；项目想覆盖就自己放一份。
- `roles` 不是权限：它只影响名册过滤与提示，不参与能力位判定。