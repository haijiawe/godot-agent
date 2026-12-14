# 节点组织模式（Godot 实现）

在这套工具面里，场景结构是**用户唯一能看见和修改的东西**。下面几种模式都是为了让结构留在场景里，而不是留在 `_ready()` 的副作用里。

## 1. 固定对象进场景，动态对象才实例化

```
Main (Node2D)
├── World (Node2D)          # 关卡容器
├── Actors (Node2D)         # 玩家与敌人，具名
│   └── Player
├── HUD (CanvasLayer)
│   └── ScoreLabel
└── Systems (Node)          # 计时器、生成器
```

玩家、挡板、按钮、HUD 这类数量固定的对象用 `scene.mutate` 建成具名节点并设好位置；只有子弹、粒子、掉落物这种数量真正动态的才在运行时实例化。判据很简单：**用户要不要在检查器里改它**。

## 2. 一个场景一件事，组合优于继承

- 角色 = `CharacterBody2D` + 一个处理输入与移动的脚本，不继承出“会跑的角色”“会跳的角色”；
- 能力（可受伤、可拾取）做成子节点或组件脚本，用组挂在角色下；
- 场景之间的引用用 `@export var scene: PackedScene`，不要用 `load("res://...")` 写死路径。

## 3. 信号向上，调用向下

父节点可以直接调子节点的方法；子节点要通知父节点就发信号。反过来做（子节点 `get_parent().get_parent()` 找祖先）会在改层级时全断。

- 连信号用 `scene.signal`，不要手改 `.tscn` 文本；
- 改过方法名之后，先在 `workspace.search` 里搜一遍信号连接，再 `script.rename_symbol`。

## 4. 输入走 InputMap，不读裸键码

`project.input` 建 action（`move_left`、`jump`、`ui_accept`），脚本里只读 `Input.is_action_pressed("jump")`。这样手柄、触屏、改键都不用动脚本。

## 5. 状态机放脚本，动画状态机放 AnimationTree

- 玩法状态（待机/移动/受击/死亡）用脚本里的枚举 + `match`，一个函数管转移；
- 表现状态交给 `AnimationTree`，脚本只设参数（`animation.tree` 的 action）；
- 不要在 `_process` 里每帧判断“要不要换动画”，用信号或状态变化时切一次。

## 6. 数据放资源，不放在脚本常量里

```
res://data/enemies/slime.tres   # 名字、血量、速度、掉落
```
`resource.mutate` 改数值，`resource.references` 查谁在用。脚本里只保留“怎么用”，不保留“是多少”。

## 7. 存档只写 `user://`

`res://` 在导出后是只读的（甚至在 PCK 里），任何运行时写盘都必须落 `user://`。存档走 `playbook.load name=save-and-persistence` 那套：原子写、版本字段、往返验证。

## 8. 每个场景都能单独跑

`F6` 单跑当前场景不该报错：需要的 autoload 由 `project.autoload` 提供，不要依赖“从 Main 启动时才会创建”的全局状态。这条能省掉一半的“只在整局跑的时候才对”的调试。

## 落地顺序

1. `scene.create` 建空场景并保存；
2. `scene.mutate` 一次批量建节点（一次调用里排好父子与属性）；
3. `scene.signal` 连信号；
4. `workspace.write` 写脚本，`workspace.diagnostics` 清零；
5. `playtest.run` 跑一次，`runtime.capture` 截图。

顺序反了（先写脚本再想结构）就会出现“一堆节点在运行时凭空出现”的工程。