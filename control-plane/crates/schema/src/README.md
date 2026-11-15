<!-- dir
purpose: crate 源码：工具定义解析、命名规范化与 tools.gen.rs 生成物
owner: control-plane
layer: 4
depends: [protocol]
forbidden: [mcp, editor, undo]
file_types: [.rs, .md]
max_files: 15
-->
# schema/src — crate 源码

两个文件，分工和生成链写在 [../README.md](../README.md) 里（唯一事实来源是
`specs/tools/*.toml`，这里只做投影与渲染）：

| 文件 | 谁写 | 能不能手改 |
|---|---|---|
| `lib.rs` | 人 | 能 |
| `tools.gen.rs` | `tools/gen-schema.py` | **不能**，下次生成覆盖 |

## 为什么生成物叫 `tools.gen.rs`

`.gen` 是给两类读者看的标记：人和工具。`tools/check-layout.py` 按这个后缀识别
"生成物不做硬编码字面量检查"，人扫一眼也知道改了会被覆盖。

Rust 的模块名不能带点，所以 `lib.rs` 用：

```rust
#[path = "tools.gen.rs"]
pub mod tools_gen;
```

把生成物挂成模块 `tools_gen`。**路径映射只写这一处**：生成器只管写数据文件，
改文件名只需要动这一行。

## 零依赖是刻意的

JSON 是手写的，不引 serde。理由不是"省一个包"：

- 构建机可能没网；
- schema 输出的每个字节都要能对着 `specs/tools/*.toml` 解释；
- serde 的 `Option::is_none` 默认行为会把显式 `null` 和"缺字段"搞混，而这里必须精确。

## 改契约的正确路径

```powershell
# 改 specs/tools/*.toml，然后：
python tools\gen-schema.py            # 重新生成 tools.gen.rs
python tools\gen-schema.py --check    # 只校验，不一致退出码 1
cargo test -p agenthost-schema        # 契约被悄悄改掉会红
```

不要手改 `tools.gen.rs`：下次生成覆盖它，而且两份表（这里 vs 引擎侧
`tools/builtin/*.cpp` 的 `ParamSpec`）一旦分叉，`tools.schema` 就会骗 agent。