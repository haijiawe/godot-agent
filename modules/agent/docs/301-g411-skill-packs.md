# 301 · G411 技能包管线与角色作用域

> 状态：已实现、已真机验收。`skill.load` 从"只读用户放的资料"扩成"编译期随包的资料也能装"，并给技能包加上角色声明与子目录树。
>
> **本树不带任何包。** `skills/` 目录不存在，归档为空，启动时一个文件都不写。管线的价值是"以后要随包发资料不用改 C++"，不是"现在带了一份资料"。

## 1. 为什么要有这一层

G410 把"专家怎么用这套工具"写成了 playbook，回答的是**在这个工具面里按什么顺序做**。它不回答另一半问题：**引擎本身该怎么用**。这部分知识原来靠模型自己的记忆，结果是三类错：方法名记错、惯用法错（该用 `_physics_process` 的地方用 `_process`）、版本错（拿 3.x 的写法套 4.x）。

补这一半有两条路：把资料编进二进制，或者让用户在项目里放。两者都要，于是有了"随包 + 用户放 + 项目放"三层，以及统一的角色声明与文件树。

| 层 | 内容 | 校验 | 更新方式 |
| --- | --- | --- | --- |
| `playbook` | 本工程验证过的工具顺序与参数 | `playbook.check` 对真实注册表 | 写 md，重编译 |
| `skill`（随包） | 装进来的资料包 | 生成器一致性 + `skill.load` 索引 | 放 md，重编译 |
| `engine.classdb` | 方法签名、枚举、默认值 | 引擎自身 | 随引擎 |

## 2. 为什么现在一个包都不带

上一版曾把 Godot 官方文档的 18 篇教程编进二进制（`godot-docs`，CC BY 3.0）。那份内容已整体移除，原因只有一条：**它不是本仓库的著作权内容**。本树对外按 MIT 理解，把第三方正文编进二进制会让许可边界变模糊；而它本来是拿别人的资料做验证，验证完就该拿走。

移除的边界划得很清：**机制留、内容走**。

- 删：`skills/godot-docs/**`（20 个文件，含正文与 `ATTRIBUTION.md`）。
- 留：归档格式、生成器、装包器、角色作用域、子目录树、`role=` 参数、`--agent-bundled-skills` 开关、`check.py` 的第 5 步、`g411` 探针。
- 顺手改：系统提示不再点名某个包（"装了资料包就读，列不出来是正常现象，缺了读 classdb 或源码，不要因此停下"），`skill.toml` 的示例名改成中性的 `team-conventions`。

要重新引入第三方文档，走 `tools/fetch-godot-docs.py`（默认写到 `skills/godot-docs/`，重跑生成器就会随包）。这条路径是**显式选择**：脚本在仓库里，内容不在，跑之前得自己判断许可。

## 3. 多文件包怎么进二进制

引擎启动时没有 `res://`，所以随包技能必须编进二进制；而一个包是**目录**（SKILL.md + 子目录），不能一个文件一个 C 字符串。

`tools/gen-bundled-skills.py` 把它们拼成一条扁平字节流，用两行头记录边界：

```
\x1ePACK <pack name>
\x1eFILE SKILL.md
...bytes...
\x1eFILE reference/<topic>.md
...bytes...
```

- 记录标记用 U+001E（文件分隔符）：Markdown 正文不可能出现，生成器遇到就直接报错。
- 非 ASCII 与 `"`、`\`、换行按 C 字面量转义（非 ASCII 走三位八进制，生成文件保持纯 ASCII，不受构建机字符集影响）。
- 长字面量切块时按"转义原子"切，不会把 `\342` 切成 `\34` + `2`。
- **空是合法状态**：没有包时生成 `""` / size 0，`check.py` 第 5 步接受并打印 `no shipped packs`，而不是让构建失败。这一条是这次移除后才成立的——上一版空目录直接 `SystemExit(1)`。
- `skill/bundled_skills.cpp` 解析归档、校验相对路径（拒绝 `..`、绝对路径、盘符、反斜杠），再落盘。
- `tools/check.py` 的 `[5/6] bundled skills` 重算归档并比对 `skill/skill_bundled.cpp`，过期即 FAIL，所以手工改生成物、或改了 `skills/` 忘了重跑，都会被挡。

## 4. 装到哪、什么时候装、为什么不覆盖

首次启动（`AgentHost::skills_reload()`）把每个包写到 `user://agent_skills/<pack>/`，然后正常的技能扫描就把它当普通技能看见。

规则只有一条：**目标包里已经有 `SKILL.md` 就不写**。

- 用户在 `user://` 里改过的东西不会被一次升级悄悄替换；
- 想回到出厂版本，删掉那个目录再启动即可；
- 项目里放一份 `.agent/skills/<pack>/` 可以整包覆盖随包版本——扫描顺序里项目优先，重名只留第一个；
- 没有包时不留空目录：`user://agent_skills/` 不会被创建（g411 有断言）。

启动日志一行 `AGENT_SKILL_PACKS packs=0 written=0 kept=0 problems=0`；`skills_status()` 把它们一起返回（`packs`、`packs_shipped`、`packs_written`、`packs_kept`、每个技能的 `roles`/`files` 数）。

`--agent-bundled-skills=0` 关闭安装：此时连这行日志都不打，`g404` 用它保证"空名册"语义。

## 5. 角色作用域

`SKILL.md` 的 frontmatter 多认一个键：

```yaml
roles: [godot, engine-dev, tech-art]
```

- 格式容错：`[a, b]`、`a, b`、`a b` 等价；只接受 `a-z0-9-`，非法条目丢弃并进 warnings，不因为一个拼写把整包判死。
- 不写 `roles` = 所有角色可用。这是故意的默认值：忘了写不该让包消失。
- 校验是**建议性**的：`skill.load list=true role=art` 会过滤名册并回报 `hidden_by_role`；按名字加载一个不属于该角色的包仍然成功，只带一条 warning。理由是角色清单会随团队预设变化，硬拒绝会造成"昨天还能读的文档今天打不开"。
- `roles` 不是权限：不参与能力位判定，不改变 23 岗团队预设。

## 6. 子目录树

文档包必然有子目录，所以 `SkillEntry.files` 改成递归列举：

- 相对路径、`/` 分隔（`reference/palette.md`）；
- 深度上限 4 层、条目上限 240，超了标 `files_truncated` 并在 warnings 说明"按路径读仍然可以"；
- 报错信息里列文件也封顶 40 条，避免一个错误回包把上下文吃满；
- `file=` 的目录包含性校验不变：`..`、绝对路径、盘符仍然拒绝。g411 用 `../../../../secret.txt` 复验了这条。

## 7. 与 playbook 的边界

两个工具的描述里互相指路，避免模型在两名册间随机挑：

- `skill.load`：装进来的资料包；要"这个任务按什么顺序做"用 `playbook.load`。
- `playbook.load`：本引擎自己的规程；外部资料在 `skill.load`。

系统提示的原则：手册管顺序，资料包管语义，签名一律以 `engine.classdb` 为准；资料包是别人写的资料、不是本工程的规程，冲突时以手册为准并说明冲突。**不再点名任何具体包**，免得模型去找一个不存在的索引。

## 8. 本轮同时补的五篇手册

`animation-workflow`、`tilemap-level`、`physics-tuning`、`save-and-persistence`、`performance-profiling`。写法与前八篇一致：只写能对过实现的 op 名与参数（`animation.mutate` 的 `track.add/key.insert`、`tilemap.mutate` 的 `cells.terrain_connect`、`physics.mutate` 只有 `layer/mask/disabled`、`runtime.stats` 的 `script_start/script/script_stop`），把"会静默失败的地方"单独列出（坐标单位、`active` 没开、`AdvanceCondition` 不能判 false、`is_on_floor` 依赖 `up_direction`、`res://` 不可写、改名换 `user://` 目录）。

## 9. 验收

`tests/g411_skill_packs.py`（三次真实启动，31 项）：

- 每次启动都是 `packs=0 written=0 kept=0 problems=0`，且 `user://agent_skills/` 不被创建——空归档不是"忘了打包"；
- 项目包 `art-notes` 声明了 `roles`，名册回报角色；子目录文件 `reference/palette.md` 在文件树里、不含 `SKILL.md` 自身，按路径读得到正文；
- `role=art` 保留它、`hidden_by_role=0`；`role=narrative` 过滤掉它、`hidden_by_role=1`；
- 角色不匹配仍加载但给 warning（`scoped to roles`）；
- `..` 逃逸被拒且不泄漏 secret；
- `--agent-bundled-skills=0` 时不打 `AGENT_SKILL_PACKS` 行、不写盘，项目包照常可读。

同构建回归：`g410_playbooks.py` 61/0（内置手册 13 篇，探针清单同步）、`g404_skills.py` 41/0、`tools/check.py` OK（`bundled skills: OK (no shipped packs; skills/ is empty)`）。

## 10. 已知边界

- 随包技能只写 `user://agent_skills/`，不写项目目录；项目想覆盖就自己放一份。
- 没有包时这条管线是**空转**的：`bundled_skills` 的解析与落盘没有被任何真实内容走到，g411 只能断言"确实什么都没写"。真要有包，第一件事是把 g411 的 `packs=0` 段换成上一版的 `written=1 kept=1` 三段断言。
- `fetch-godot-docs.py` 只抓 18 篇教程，不含类参考、C#、GDExtension、各平台部署细节；类签名永远查 `engine.classdb`。脚本抓到的内容自带 CC BY 3.0，与 MIT 不是一套许可。
- 生成器只认 `skills/<pack>/**`；`user://` 与 `.agent/skills` 下的包不进二进制，本来就不该进。