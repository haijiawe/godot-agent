<!--
dir
purpose: 机器可读的唯一事实来源：目录规则、能力位、协议、工具定义
owner: root
layer: 0
depends: []
forbidden: [engine, control-plane, tools]
-->
# specs/ — 机器可读的真相

这里放的是 **数据，不是散文**。散文在 [../docs/](../docs/README.md)，决策理由在 [../adr/](../adr/README.md)。

为什么单独抽一层：同一个事实要服务三个读者（人、agent、编译器/生成器）。
如果规则只写在散文里，agent 会读漏、代码会漂移。所以规则先落成 TOML，
再由检查器和代码生成器消费它。

## 文件清单

| 文件 | 内容 | 谁消费 |
|---|---|---|
| `layout.toml` | 目录规则的唯一事实来源（每个目录的 purpose/layer/依赖/禁区） | `tools/check-layout.py`、各目录 README 头部块 |
| `capabilities.toml` | 能力位（read/write/danger/reflect）、profile、确认门、配额 | `agenthost/dispatch`、`crates/schema` |
| `protocol.toml` | JSON-RPC 方法、事件、错误码、帧格式、连接参数 | `agenthost/protocol`、`crates/protocol`（生成） |
| `abbreviations.toml` | 允许的缩写白名单（`db`/`msg`/`rpc`…） | `tools/check-layout.py`（未来）、review |
| `tools/*.toml` | 工具定义，一个命名空间一个文件 | `crates/schema`、`tools/builtin` |

## 三条纪律

1. **改这里必须同步改消费者。** 改 `protocol.toml` 的错误码 → 重新生成 `crates/protocol` 与
   `agenthost/protocol/errors.gen.h`；跑 `python ../tools/check-layout.py`。
2. **不要在代码里硬编码这里有的字面量。** 错误码、方法名、能力位名，都从生成物来。
   `check-layout.py` 会扫 `-32xxx` 字面量并报警。
3. **这里不放代码，不放文档，不放图。** 只有 `.toml`（`specs/` 根允许 `.md`/`.json`）。

## 加一个工具定义的完整流程

1. 判断命名空间：`scene` / `resource` / `fs` / `editor` / `engine` / `render`（见
   [../docs/06-tool-surface.md](../docs/06-tool-surface.md)）
2. 在 `tools/<namespace>.toml` 追加一个 `[[tool]]` 块：`name`/`summary`/`capability`/`tier`/`undo`/`dry_run`
3. 加参数用 `[[tool.params]]`，加返回值用 `[[tool.returns]]`
4. 参数名必须从统一表里选（`handle`/`path`/`name`/`type`/`parent`/`properties`/`depth`/`limit`/`filter`/`dry_run`/`timeout_ms`/`confirm`）
5. 跑 `python ../tools/check-layout.py`，再跑 `cargo test -p schema`

## 反模式

- ❌ 在 `specs/` 写"我们计划以后支持 X" → 那是 `docs/11-roadmap.md` 的事
- ❌ 一个工具的定义分在两个文件里
- ❌ 新增缩写却不登记到 `abbreviations.toml`
- ❌ 改 `layout.toml` 不同步各目录 README 头部块（CI 会红）