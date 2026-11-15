<!-- dir
purpose: crate 源码：生成物与手写实现
owner: control-plane
layer: 2
depends: []
forbidden: [tools, editor, undo]
file_types: [.rs, .md]
max_files: 15
-->
# src/ — crate 源码

两个文件，分工写在 [../README.md](../README.md) 里：

| 文件 | 谁写 | 能不能手改 |
|---|---|---|
| `generated.rs` | `tools/gen-protocol.py --rust` | **不能**，下次生成会覆盖 |
| `lib.rs` | 人 | 能 |

`generated.rs` 的开头注释里写着"DO NOT EDIT"和重新生成的命令——不要删，那是给下一个
打开这个文件的人（或 agent）看的唯一提示。