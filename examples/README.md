<!--
dir
purpose: 能直接上手的示例工程：clone 下来就能起 agent 干活，不用先啃文档
owner: root
layer: 5
depends: []
forbidden: []
-->
# examples/ — 示例工程

这里的工程**不是测试夹具**。`tests/fixtures/` 是为断言服务的（场景结构一改测试就红），
而这里的工程是**给人看的**：第一次接触这个仓库的人，应该能在这里用 30 秒看到
agent 真的读到了场景、真的改了东西。

两者刻意分开，因为它们的约束正好相反：

| | `tests/fixtures/` | `examples/` |
|---|---|---|
| 存在的理由 | 给断言一个结构已知的场景 | 给陌生人一个能跑起来的起点 |
| 场景能不能改 | 改了就同步改测试期望 | 随便改，改成你想要的样子 |
| 依赖外部资源 | 不能（要能离线跑） | 尽量也不要 |

## 里面有什么

| 工程 | 演示什么 |
|---|---|
| [`demo-project`](demo-project/README.md) | 最小 3D 场景 + 三条新手任务：读场景树、改节点、建节点并截图 |
| [`plugin-prototype`](plugin-prototype/README.md) | 薄 GDScript 插件：能力位核对 + `dry_run` 信封，并列出插件替代不了 fork 的四件事 |

## 想自己加一个示例？

1. 目录用 `kebab-case`，一个目录演示一件事（别做"万物示例"）；
2. 必须有 `README.md`，顶部带 `<!-- dir ... -->` 头部块，并在 `specs/layout.toml` 里登记；
3. 工程要能**离线跑**：不引贴图/字体/模型文件，网格与材质用 `.tscn` 里的内联
   `sub_resource` 声明（`demo-project` 就是这么做的，照抄即可）；
4. `project.godot` 里 `renderer/rendering_method` 用 `gl_compatibility`
   （headless 与老显卡都能跑）；
5. 最后跑一遍 `python tools/check-layout.py`，黄了就修到绿。
