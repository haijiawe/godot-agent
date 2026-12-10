# 260 — 真实模型验收与工具缺口审计

> 历史快照：本文的工具数口径是 121。当前 127 工具与最新缺口复核见 [290-tool-surface-audit.md](290-tool-surface-audit.md)。

## 1. 真实模型验收

### 1.1 环境

| 项 | 值 |
| --- | --- |
| 网关 | `http://127.0.0.1:3425/v1` |
| 模型 | `auto/deepseek-v4.1-flash` |
| 测试 | `tests/real_model_e2e.py --team` |
| 运行次数 | 1 |
| 结果 | `REAL_RESULT=PASS`，`REAL_FAILURES=0` |

网关的 `/v1/models` 返回 200，模型声明支持 `tools`。测试脚本通过子进程环境传入测试 key，不写入仓库、命令行或日志。

### 1.2 覆盖

| 用例 | 检查 | 结果 |
| --- | --- | --- |
| `read_project` | 读取 `project.godot`，报告 `application/config/name` | PASS |
| `search_needle` | 搜索唯一标记 `ORANGE_LANTERN_42`，报告文件与行列 | PASS |
| `query_scene` | 查询 `main_scene.tscn` 节点树 | PASS |
| `create_node` | 创建节点、回读 live scene、撤销 | PASS |
| `rotate_box` | 3D gizmo 旋转、回读、撤销 | PASS |
| `long_horizon` | 一次批量创建两个节点、属性回读、撤销 | PASS |
| `chat_chinese` | 中文对话且不调用工具 | PASS |
| `team_dispatch` | 父代理 `agent.team catalog/spawn/wait`，`designer` 子代理真实读文件并返回项目名 | PASS |

`team_dispatch` 的父代理最终报告包含 `child_id=sub-1`、岗位 `designer`、成员工具 `workspace_read` / `project_query`，并明确说明交叉校验一致、全程只读。这说明岗位提示词里的“完成标准 / 报告要求”确实进入了请求，子代理没有只回一句泛化结论。

### 1.3 结论与边界

- 当前提示词硬化后的真实模型团队派工链路可用，不是只在 mock 里拼字符串。
- 这是 **1 次真实运行**，不是统计显著性结论；也没有做“改前 23 岗位 vs 改后 23 岗位”的 A/B 双跑。
- 真实模型只覆盖 `designer` 一个成员岗位；其他 22 个岗位的专业行为仍由 G161 mock 断言和岗位标准覆盖，不能把本次结果外推成“23 个岗位都已真实模型验收”。
- 真实模型输出仍有 `rotate_box` 的 `status=max_steps`，但探针按工具状态确认旋转已应用并撤销，所以该用例的核心断言仍通过；这是步数预算边界，不是工具失败。

证据：[real-model.txt](evidence/g262/real-model.txt)。

## 2. 工具缺口审计

审计口径不是“每个 ClassDB 方法都要有专用工具”，而是三层：

- **语义工具**：高频工作流有专用入口、类型校验、dry-run/确认门/UndoRedo。
- **通用导轨**：长尾对象走 `scene.mutate` / `resource.mutate` / `engine.object` / `engine.call`。
- **硬缺口**：通用导轨也做不了，或做起来会误导、不可验证、不可回滚。

当前工具面：**121 工具 / 12 能力位 / 23 岗位 / 57 包**。

### 2.1 覆盖矩阵

| 工作面 | 状态 | 说明 |
| --- | --- | --- |
| 场景/节点/信号/场景文件 | S | `scene.*`，批量 mutate、UndoRedo、跨场景操作 |
| 资源/导入/引用/保存 | S | `resource.*`、`workspace.batch`、引用图 |
| 脚本/诊断/符号 | S / G | 读写、AST 诊断、符号、重命名、格式化；无 LSP |
| 动画/AnimationTree | S | `animation.*`，含状态机、BlendTree、关键帧 |
| 音频 | S | 编辑器与运行时总线/效果器/播放 |
| 2D/TileMap/GridMap | S / G | 单元格与基础 TileSet；TileSet 深度数据仍是 G |
| 3D/物理/导航/环境/粒子 | S / G | 查询、烘焙、批量属性；CSG/关节等走通用导轨 |
| UI/主题/本地化 | S | 编辑器 UI 自动化、运行时 UI、Theme、Translation |
| 工程/导出/插件/设置 | S | `project.*`、`export.*`、`engine.settings` |
| 编辑器/文件系统 | S | UI、视口、截图、目录树、批量文件 |
| 运行中游戏 | S / X | 输入、截图、对象、场景、多人、XR；触摸输入本轮补齐 |
| 资产依赖图 | S | 反向引用已有；正向依赖本轮补齐 |
| 反射/通用对象 | S / G | `engine.classdb/call/object`，进程级单例有边界 |
| 性能剖析 | G | `runtime.stats frames>0` 只有聚合计数器，没有逐帧脚本/CPU 采样 |
| 脚本语言服务 | X | 无 hover/definition/references/completion 的 LSP |
| 录制/影片 | X | 无 MovieWriter / 逐帧录制入口 |
| 网络传输 | G / X | ENet 有；WebSocket/WebRTC/UPNP 没有专用入口 |
| C#/GDExtension | G | 可用 `engine.build` 跑自定义构建，但没有专用构建链 |
| MCP/扩展 API | X | 原生进程内工具层，不是 MCP server；无第三方工具热加载 |

### 2.2 真正还缺的能力

按“真实项目会卡住”的程度排序：

1. **TileSet 深度编辑**：当前只有建 TileSet、加 atlas、建/删 tile、tile size/shape；没有 terrain set/terrain、alternative tile、tile collision/navigation/occlusion polygon、animation columns、custom data、physics/navigation layer。2D 关卡做到地形笔刷和碰撞时会卡住。
2. **SpriteFrames / AnimatedSprite2D 作者化**：有 AnimationPlayer/AnimationTree，但不能创建 `SpriteFrames` 动画、加帧、设 FPS/循环。2D 角色动画仍要写脚本或手改 `.tres`。
3. **GDScript LSP**：有 AST 诊断、符号和文本搜索，但没有 hover、definition、references、completion。大型脚本工程里“找定义/找引用”仍靠 grep。
4. **逐帧性能剖析**：`runtime.stats` 能读 FPS、内存、节点、draw call 和帧样本，但没有脚本函数/CPU 分段的 profiler 捕获。
5. **MovieWriter / 游戏内录制**：截图有，逐帧影片没有。
6. **ENet 之外的传输**：WebSocket/WebRTC/UPNP 没有专用入口；多人仍是 ENet 主线。
7. **C#/GDExtension 构建链**：`engine.build` 可以跑配置好的命令，但没有项目类型识别、编译诊断和产物校验。
8. **MCP 标准适配 / 第三方工具扩展**：这是接入层，不是引擎核心功能；如果做，应是独立可选侧车，不能进引擎热路径。

### 2.3 不算缺口、暂不单开入口的能力

这些能力通用导轨已经能做，缺的是“顺手”，不是“做不到”：

- CSG、关节、Occluder、Path、Parallax、Control 锚点布局：`scene.mutate` / `engine.object` 可创建和设属性。
- 粒子 `ParticleProcessMaterial` 的曲线/渐变：`resource.mutate` + `engine.call` 可改，但需要更细的资源编辑体验。
- 着色器：文本 shader 有 query/mutate/validate；VisualShader 图没有专用入口，但可用通用导轨建资源。
- 多项目并行：当前是单项目编辑器进程，不是工具缺口，是产品边界。

### 2.4 本轮选择

本轮只补两个“真实工作流被卡住、且不需要新增工具入口”的缺口：

- `resource.references direction=dependencies`：资产正向依赖图。
- `runtime.input kind=touch|touch_drag`：移动端触摸输入。

选择理由：两者都能在现有工具上扩展，不增加第 122 个工具，不扩大岗位 schema 的工具数量，也不与已有入口重复。TileSet 深度和 SpriteFrames 需要新的资源数据模型与验收夹具，放到下一批单独做，避免把本轮变成“大而浅”的工具堆叠。

实现与验收见 [261-asset-dependencies-and-touch.md](261-asset-dependencies-and-touch.md)。
