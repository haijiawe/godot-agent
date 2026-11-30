<!-- dir
purpose: 工具定义 → LLM function-calling JSON Schema；命名规范化
owner: control-plane
layer: 3
depends: [protocol]
forbidden: [mcp]
file_types: [.rs, .toml, .md]
max_files: 15
-->
# crates/schema — 工具 schema

把 `specs/tools/*.toml` 里 114 个工具的契约，变成 LLM 与 MCP 客户端能直接吃的
`inputSchema`。**这里不执行任何工具**——执行在引擎侧（`engine/modules/agenthost`）。
这个 crate 只回答两个问题：*有哪些工具*、*每个工具收什么参数*。

## 生成链

```
specs/tools/*.toml                 ← 唯一事实来源（人写）
        │
        │  python tools/gen-schema.py
        ▼
src/tools.gen.rs                   ← 生成物，DO NOT EDIT（114 工具 / 310 参数）
        │
        │  lib.rs（手写：all / by_namespace / by_tier / json_schema）
        ▼
JSON Schema draft-07 片段          ← MCP `tools/list` 的 inputSchema
```

引擎侧 C++ 另有一份手写参数表（`tools/builtin/*.cpp` 里的 `ParamSpec` 数组）。
两份表不一致时，`tools.schema` 就会骗 agent（agent 按 schema 传 `depth=2`，引擎按 3 执行，
双方都不报错）。所以：

```powershell
python tools\gen-schema.py            # 重新生成
python tools\gen-schema.py --check    # 只校验；不一致退出码 1，并指出第几行不同
python tools\gen-schema.py --json     # 额外输出 tools.json（见下）
```

幂等：**内容不变就不写文件**（比较时剔除"生成时间"那一行），`--check` 连跑两次都通过，
`git status` 不会因为时间戳变脏。这条纪律和 `tools/gen-protocol.py` 是同一个。

## 文件

| 文件 | 谁写 | 能不能手改 |
|---|---|---|
| `src/tools.gen.rs` | `tools/gen-schema.py` | **不能**，下次生成覆盖 |
| `src/lib.rs` | 人 | 能（行为只放这里） |
| `tools.json` | `tools/gen-schema.py --json` | **不能**；默认不存在 |

Rust 模块名不能带点，所以 `lib.rs` 用 `#[path = "tools.gen.rs"] pub mod tools_gen;`
把生成物挂成模块。生成器只管数据，路径映射只写这一处。

## API

| 函数 | 用途 |
|---|---|
| `all() -> &'static [ToolDef]` | 全部 114 个，按名字升序 |
| `find(name) -> Option<&ToolDef>` | 按名字查 |
| `by_namespace(ns) -> Vec<&ToolDef>` | 按**名字首段**分组（不是定义文件） |
| `by_tier("T1") -> Vec<&ToolDef>` | 按层级筛 |
| `namespaces() -> Vec<&'static str>` | 出现过的命名空间 |
| `schema_for(&ToolDef) -> String` | 渲染 JSON Schema |
| `json_schema(name) -> Option<String>` | 按名字渲染；未知工具返回 `None` |
| `mcp_input_schema(name) -> String` | 总能返回值（未知工具给空对象 schema） |

两个版本是刻意分开的：未知工具名如果返回"空 schema"，调用方会把*工具不存在*当成
*这个工具不要参数*，然后带空参数去调用——这是最容易骗过上层的一类错误。

### 为什么 `namespace` 取名字首段

`resource.toml` 里住着 `fs.read` / `engine.info` / `render.screenshot`，`scene.toml` 里住着
`editor.undo` / `editor.selection.get`（共 9 个跨文件工具）。一个 spec 文件 = 一组要一起读的
工具，不是命名空间。而 agent 看见的、`tools.list` 分组的、MCP 索引的都是**名字**。
定义文件放在 `ToolDef::source`，回答"改契约去哪个文件"。

## JSON Schema 约定

| spec 类型 | JSON Schema |
|---|---|
| `int` | `{"type":"integer"}` + `minimum` / `maximum` |
| `float` | `{"type":"number"}` + `minimum` / `maximum` |
| `bool` | `{"type":"boolean"}` |
| `string` | `{"type":"string"}` |
| `array` | `{"type":"array"}`（spec 没写元素类型，故不加 `items`） |
| `object` | `{"type":"object"}` |
| `handle` | `{"type":"string","x-agenthost-type":"handle"}` |
| `path` | `{"type":"string","x-agenthost-type":"path"}` |
| `enum` | `{"type":"string","enum":[...]}` |

- `default` 原样保留类型：`int` 默认值是 `2` 不是 `"2"`，`bool` 是 `false` 不是 `"false"`
  （`ParamSpec::default_json` 存的是 JSON 文本，渲染时**不再加引号**）。
- 外层固定 `"additionalProperties": false`：未知参数拒绝，与 `specs/protocol.toml` 的
  `[params] unknown_param = "reject"` 一致——客户端就能在本地拦下来。
- 无必填参数的工具不写 `"required"` 键（空数组容易被客户端读成"必须传空"）。

## tools.json 的已知障碍

`--json` 会生成 `tools.json`（MCP 调试、外部工具、人肉 diff 用），幂等、已验证。
但 `specs/layout.toml` 里本目录的 `file_types` 是 `[.rs, .toml, .md]`，**没有 `.json`**，
所以 `tools/check-layout.py` 会因此报一条 WARN。要长期保留这个产物，需要仓库主人
在 `specs/layout.toml` 的 `control-plane/crates/schema` 条目里加上 `.json`
（本 crate 的脚本不改 `specs/`）。默认不生成，就是为了不让检查器无故变黄。

## 测试

```powershell
cargo test -p agenthost-schema
```

18 个测试，都是"契约被悄悄改掉就会红"的类型：工具总数 114、名字唯一且点分、无参工具只有
`audio.bus.list` / `editor.selection.get` / `engine.info` / `logs.list` / `scene.new` 五个
（写死，新增无参工具必须动测试）、`undo=true`
必须 `dry_run=true`、`depth` 的 `0/8/2` 必须活着传到 JSON Schema 里、bool 默认值不是字符串、
每个工具渲染出的 schema 括号平衡且包含它自己的每个参数名。

数字变了就改测试——但先确认 `specs/tools/*.toml` 的改动是有意的。
