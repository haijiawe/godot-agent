# 261 — 资产正向依赖与触摸输入

> 接 [260](260-real-model-and-tool-audit.md) 的缺口审计。本轮不新增产品工具，只扩两个已有入口：
> `resource.references` 和 `runtime.input`。工具面保持 **121 工具 / 12 能力位 / 23 岗位 / 57 包**。

## 1. `resource.references direction=dependencies`

### 1.1 问题

原来的 `resource.references` 只做反向查找：给一个资源，列出哪些文本资产引用它。做下面这些事时不够：

- 打包前想知道一个场景/目录到底拖进了多少资源；
- 改名/删除前想知道目标自己依赖谁；
- 查“这个纹理为什么被打进包里”；
- 查资源链有没有循环。

### 1.2 入口

```text
resource.references(
  path="res://main.tscn",
  direction="dependencies",
  recursive=true,
  depth=3
)
```

- `direction=users` 是原行为，默认；返回 `references`。
- `direction=dependencies` 返回 `dependencies`，每项含 `path`、`via`、`depth`。
- `recursive=false` 只看直接依赖；`true` 按 `depth` 逐层走，最多 8 层。
- `path` 可以是文件、目录，或 `res://` / `res:///` / `.` 表示整个项目。
- 目录会先收集项目内非隐藏、非 `.import` / `.uid` / `.tmp` / `.log` 的文件，再逐个走依赖。
- 循环用已入队路径集合截断，不会无限展开。
- 单次最多 500 条依赖、最多扫 4000 个根文件；超出时 `truncated=true`。
- `via` 是“从哪个资源走到这条依赖”，便于还原边，而不是只给一个扁平集合。

### 1.3 数据

```json
{
  "path": "res://main.tscn",
  "directory": false,
  "direction": "dependencies",
  "recursive": true,
  "depth": 3,
  "dependencies": [
    {"path": "res://env.tres", "via": "res://main.tscn", "depth": 1},
    {"path": "res://network_probe.gd", "via": "res://network_main.tscn", "depth": 1}
  ],
  "count": 2,
  "truncated": false
}
```

实现使用 `ResourceLoader::get_dependencies(path, &list, false)`，不自己解析 `.tscn` 文本；这样场景、资源、脚本里 Godot 认得的依赖都能拿到。`uid://` 依赖只报告，不继续展开，避免 UID 解析差异。

### 1.4 边界

- 依赖来自 `ResourceLoader` 的当前缓存/导入状态；未导入的源文件可能没有依赖，这是资产导入边界，不是图遍历遗漏。
- 只读，不加载资源实例，不触发写盘。
- 目录模式按文件聚合，`via` 会指向具体文件；不是“目录依赖目录”的抽象图。
- 不替代 `resource.relocate` 的引用重写；它只回答“依赖谁”。

## 2. `runtime.input kind=touch|touch_drag`

### 2.1 问题

原来 `runtime.input` 支持 action、键盘、手柄、鼠标、鼠标拖拽，但没有触摸。移动端项目在桌面/无头环境做试玩时，只能点鼠标，无法验证：

- `InputEventScreenTouch` 的按下/抬起；
- 手指索引、取消、双击；
- `InputEventScreenDrag` 的连续拖动；
- 触摸事件是否真的进入游戏节点的 `_input`。

### 2.2 入口

单点触摸：

```text
runtime.input(
  run_id,
  kind="touch",
  index=0,
  pressed=true,
  position=[0.2, 0.3],
  canceled=false,
  double_tap=false
)
```

触摸拖拽：

```text
runtime.input(
  run_id,
  kind="touch_drag",
  index=0,
  from=[0.2, 0.3],
  to=[0.6, 0.7],
  steps=8
)
```

也可以传 `path=[[x,y], ...]` 走任意折线；`steps` 只用于 `from/to` 直线插值，范围 1..64。

- `index` 范围 0..9。
- `touch` 必须给 `position`；`pressed=false` 表示抬起。
- `touch_drag` 自动发一次按下、N 次 `InputEventScreenDrag`、一次抬起；`drag_events` 返回拖动事件数。
- 坐标沿用 `runtime.input` 的归一化视口坐标，并支持 `viewport` 指向 `SubViewport` / `SubViewportContainer`。
- 事件走与鼠标相同的 `_send_input_event` 路径：根视口走 `Input.parse_input_event`，子视口走 `Viewport.push_input`。
- `runtime.input` 仍是 T3、需要确认；没有新增工具，也没有放宽既有确认门。

### 2.3 返回

```json
{
  "kind": "touch_drag",
  "index": 0,
  "from": [320.0, 180.0],
  "to": [960.0, 420.0],
  "steps": 8,
  "use_path": false,
  "drag_events": 9,
  "pressed": true,
  "released": true,
  "viewport_width": 1600,
  "viewport_height": 900
}
```

### 2.4 边界

- 这是事件级触摸模拟，不是 OS 级多点触控协议；同时按多个手指需要分别调用 `touch` 并管理 `index`。
- `InputEventScreenDrag.velocity` 用 `relative * 60` 估算，不保证与真实设备速度一致；需要精确速度时用 `path` 和固定帧步进自行控制。
- 不模拟触摸压力、倾斜、手掌拒绝等设备特性。
- 触摸事件是否被 GUI 消费取决于项目自己的 Control 树；`_input` 探针能证明事件已进入 SceneTree，不证明某个按钮一定响应。

## 3. 验收

| 测试 | 结果 | 说明 |
| --- | --- | --- |
| Windows editor 构建 | exit 0 | 增量构建，0 错误 |
| `tests/g66_runtime_objects.py` | **80 / 0** | 触摸按下/抬起/索引/拖拽/缺 position 拒绝，事件真实到达 `_input` |
| `tests/g66_tool_layer.py` | **42 / 0** | 真实编辑器工具层转发触摸与拖拽 |
| `tests/g76_tools.py` | **171 / 0** | 正向依赖、递归项目依赖、错误 direction 拒绝；既有工具面未回归 |
| `tests/g71_input_targets.py` | **32 / 0** | 子视口/容器输入路由未回归 |
| `tests/g70_multiviewport_input.py` | **15 / 0** | 多视口输入未回归 |
| `tests/g168_tool_gaps.py` | **63 / 0** | 工具缺口与岗位工具范围未回归 |
| `tests/real_model_e2e.py --team` | **1/1 PASS** | 最终构建上重跑，父/子团队派工与 7 个基础用例全 PASS |
| `tools/check.py` | OK | 121 tools / 12 capabilities；23 岗位、121 可达、57 包；185 个 Python 文件语法 OK |

证据：

- [build.txt](evidence/g262/build.txt)
- [g66-runtime.txt](evidence/g262/g66-runtime.txt)
- [g66-tool.txt](evidence/g262/g66-tool.txt)
- [g76.txt](evidence/g262/g76.txt)
- [g71.txt](evidence/g262/g71.txt)
- [g70.txt](evidence/g262/g70.txt)
- [g168.txt](evidence/g262/g168.txt)
- [check.txt](evidence/g262/check.txt)
- [real-model.txt](evidence/g262/real-model.txt)

## 4. 下一批

按 260 的审计，下一批只选一个做深，不同时铺开：

1. `TileSet` 深度：terrain set/terrain、alternative tile、collision/navigation/occlusion polygon、animation columns、custom data。
2. `SpriteFrames`：创建/编辑 `SpriteFrames`，加动画、加帧、FPS/循环，并接到 `AnimatedSprite2D`。
3. GDScript LSP：hover/definition/references/completion。
4. 逐帧 profiler 与 MovieWriter：都属于运行时捕获，应该共用一套帧采样/录制生命周期。

不做：把 945 个可实例化类逐个包成工具，或为了“看起来全”给每个长尾能力开重复入口。
