<!--
dir
purpose: 运行时工具：读运行中游戏的实时状态、列/注入输入动作、控制时间缩放与冻结（runtime 命名空间）
owner: engine
layer: 3
depends: [protocol, handle, dispatch, scene_util]
forbidden: [io]
-->
# engine/modules/agenthost/tools/builtin/runtime/ — 运行时闭环

五个工具，目的只有一个：让 agent 改完场景后能**自证跑得对**，而不是只能看文件内容。

| 工具 | 能力位 | 层级 | 干什么 |
|---|---|---|---|
| `runtime.state.get` | `scene.read` | T1 | 读运行中场景树的实时状态（帧号、时间缩放、冻结、暂停、主场景、指定节点的非默认属性） |
| `runtime.action.list` | `engine.read` | T1 | 列 `InputMap` 里已有的动作名（注入前先知道有哪些合法名字） |
| `runtime.time.set` | `engine.control` | T2 | 设时间缩放 / 冻结时钟（dry_run 只回报 would-be 值） |
| `runtime.action.press` | `input` | T2 | 按下某个输入动作（只改 `Input` 动作状态，不伪造 `InputEvent`，headless 可用） |
| `runtime.action.release` | `input` | T2 | 松开某个输入动作 |

## 为什么单独一个目录

`tools/builtin` 的直接子项（文件 + 子目录）已到 `specs/layout.toml` 规则 3 的宽度上限 15，
所以按已有惯例（`input/`、`resource/`）下沉一层。这里只有一个 TU，`SCsub` 用
`tools/builtin/runtime/*.cpp` 通配收集。

## 两条边界，别搞混

1. **和 `editor_ui.*` 不互相替代**：那些工具操作的是编辑器 UI（面板、对话框、快捷键），
   只在编辑器进程里有意义；这里的工具读/操作的是**正在跑的游戏进程**。两个进程里各有各的
   `SceneTree`，混着调等于在错误的树上动手。
2. **不新增能力位**：读侧复用 `scene.read` / `engine.read`，控制侧复用 `engine.control`，
   注入侧复用 `input`（后两个本来就在 `[group.danger]` 里）。加新能力位只会让启动档的
   组合爆炸，换不来任何新的授权语义。

## 为什么没有"步进 N 帧"

同步工具一次调用只在主线程某一帧里执行，没法"停在这里等 N 帧再回来"；要做只能走任务队列
分帧推进（M4 那一套）。当前给的是"冻结时钟 + 注入动作 + 读状态"，已经够 agent 做完一次
可验证的 playtest。
