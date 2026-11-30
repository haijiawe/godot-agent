<!--
dir
purpose: 运行时闭环测试专用 Godot 项目：一个在跑、会动、会响应输入动作的最小游戏
owner: root
layer: 5
depends: []
forbidden: []
-->
# tests/fixtures_runtime/ — 运行时闭环的被测项目

只为一个目的存在：给 `runtime.*` 工具与 `test_runtime.py` 提供一个**真的在跑**的游戏进程。

| 文件 | 内容 |
|---|---|
| `project.godot` | 定义 `input` 里的 `jump` 动作（空格键），`run/main_scene = res://main.tscn` |
| `main.tscn` | `Main`(Node3D, 挂 `main.gd`) + `Box`(MeshInstance3D)，结构尽量小 |
| `main.gd` | 暴露三个可观察量：`frame_count`（每帧 +1）、`elapsed`（每帧加 delta）、`press_count`（每帧轮询 `Input.is_action_pressed("jump")`） |

## 为什么不复用 tests/fixtures

`tests/fixtures` 的结构被编辑器侧测试的断言绑死了（`Main/Box/Cam/Group/ChildA/Deep/ChildB`），
改它会连带改一堆断言；而且那边只在编辑器进程里用，游戏模式的断言需要的是"进程自己在跑"。

## 三个量怎么分工

- **冻结时钟**：`frame_count` 继续涨（进程没停）而 `elapsed` 停住（时间被冻）——两个一起看才能
  区分"真冻住了"和"进程死了"。
- **输入注入**：`press_count` 只在 `Input.is_action_pressed("jump")` 为真时涨；`press` 之前涨、
  `release` 之后停，就是注入闭环的证据。
- 用轮询而不是 `_input()`：`runtime.action.press` 只改 `Input` 的动作状态，不伪造 `InputEvent`，
  事件回调本来就不会被触发。
