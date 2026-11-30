<!--
dir
purpose: 最小测试用 Godot 项目与场景文件
owner: root
layer: 5
depends: []
forbidden: []
-->
# tests/fixtures/ — 测试用最小项目

给集成测试提供**结构已知**的场景。断言里的期望值直接来自这里的文件，
不从响应里反推——否则测试只能证明"引擎跟自己一致"。

## 场景树（`main.tscn`）

```
Main (Node3D)                     depth 0
├── Box (MeshInstance3D)          depth 1
├── Cam (Camera3D)                depth 1
└── Group (Node3D)                depth 1
    ├── ChildA (Node3D)           depth 2
    │   └── Deep (Node3D)         depth 3   ← depth=2 时必须被截断
    └── ChildB (Node3D)           depth 2
```

这个结构不是随意的，每一层都在验一件事：

| 结构 | 验证什么 |
|---|---|
| 三种不同类型（Node3D / MeshInstance3D / Camera3D） | `scene.tree.get` 回报的 type 来自真实 `get_class()`，不是猜的 |
| `Group` 下有两个兄弟 | 递归遍历不会漏掉同层第二个子节点（手写递归的经典 bug） |
| `ChildA` 下还有一层 `Deep` | `depth=2` 的截断真的生效，不是"返回全部再假装截断" |
| 根只有一个 `Main` | 根节点识别正确（不是把 `/root` 或编辑器包装节点当成场景根） |

已用引擎实测校验（`--headless --script` 加载并打印），输出与上表逐行一致。

## 文件

| 文件 | 说明 |
|---|---|
| `project.godot` | `config_version=5`；主场景指向 `res://main.tscn`；不引任何插件 |
| `main.tscn` | 7 个节点的场景，`[gd_scene format=3]` |
| `binary_probe.bin` | 80 KB 确定性字节（`(i*37+11)%256`），给二进制旁路当大载荷 |
| `README.md` | 本文件 |

刻意**没有**的东西：脚本、贴图、材质、autoload、插件、`res://.godot/` 导入缓存。
场景里没有 `Mesh` 资源的 `MeshInstance3D` 也能正常实例化——
测试只要结构，不要能渲染。

## 改这个目录时必须同步改的地方

`tests/integration/test_m1.py` 顶部有三个常量是从这个场景抄过去的：

```python
FIXTURE_ROOT = "Main"
FIXTURE_NODES_DEPTH2 = ["Main", "Box", "Cam", "Group", "ChildA", "ChildB"]
FIXTURE_HIDDEN_BY_DEPTH2 = ["Deep"]
```

这个耦合是**故意的**：期望值写死在测试里，改场景就会立刻红，而不是
"场景改了、测试跟着响应变、看起来一直绿"。

## 硬约束

- **要最小。** 需要 50 个节点的场景用脚本生成，不要提交一个大 `.tscn`。
- **不加依赖。** 超过一个文件、多于必需节点，就说明测试要验证的东西太复杂了。
- **不要提交导入缓存。** `.godot/` 目录不进仓库（见 `specs/layout.toml` 的 `skip_dirs`）。
- 这里的文件**只读给人看**，测试运行时不会修改它。要测写操作，用临时目录复制一份。