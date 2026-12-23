# docs 目录规则

`docs/` 只放三类内容：可读文档、按里程碑归档的证据、生成型参考。规则由
`tools/check.py` 的 `layout` 步骤检查。

## 1. 文件命名

- 里程碑文档：`NNN-gMMM-<slug>.md`
  - `NNN` 是**文档流水号**，全目录唯一、只增不减、不复用。
  - `gMMM` 是**里程碑号**，同一里程碑可以有多篇文档。
  - 两者不是一一对应。`240-g232-agent-color.md` 表示“第 240 篇文档，讲 G232”，
    不是“G240”；不要把它改成 `232-g232-...`。
- 总纲/长期规格：`NNN-<slug>.md`，例如 `00-plan.md`、`02-functional-spec.md`。
- 新增文档：`NNN = 当前最大编号 + 1`；同一里程碑的第二篇继续用下一个 `NNN`，
  文件名保留同一个 `gMMM`。
- 不改变 `NNN` 来“对齐”里程碑号；补 `gMMM` 可以，但要同步所有引用。旧链接和提交记录比整齐更重要。
- 每个编号文档必须在 `INDEX.md` 有一行；新增、改名、删除时同步索引。

## 2. 目录分类

| 路径 | 只放什么 |
| --- | --- |
| `docs/INDEX.md` | 文档地图，按 `NNN` 排序 |
| `docs/reference/` | 生成型参考（Godot API 索引、API 导出），不放里程碑文档 |
| `../agent-evidence/gMMM/`（仓库外归档） | 该里程碑的截图、日志、JSON 证据；不放源码，文档中用纯文本路径引用，不写 Markdown 链接 |
| `docs/design/<项目>-vN/` | 设计稿与导出图；一个版本一个目录 |
| `docs/` 根 | 编号文档、`INDEX.md`、`README.md`；不再新增 `images/` 等大杂烩目录 |

截图优先归档到仓库外 `agent-evidence/gMMM/`（F4），不要塞回 `docs/images/` 或重新提交进仓库。证据文件名用小写字母、
数字、连字符或下划线，扩展名按内容选择（`.png`、`.json`、`.txt`、`.log`）。

## 3. 新增一篇文档的最小步骤

1. 取当前最大 `NNN` 加一。
2. 用 `NNN-gMMM-<slug>.md` 命名，写清楚验收命令与证据路径。
3. 在 `INDEX.md` 追加一行，编号、链接、一句话描述都写全。
4. 证据归档到仓库外 `agent-evidence/gMMM/`，不要放临时目录或 `qa/`；文档引用证据用纯文本路径，不要写指向 `evidence/` 的 Markdown 链接。
5. 跑 `python tools/check.py`。
