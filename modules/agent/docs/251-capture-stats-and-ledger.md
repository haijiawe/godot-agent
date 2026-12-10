# 251 · 截图统计与旧账清理

> 工具面仍是 128 个：`runtime.capture` 增加 `stats` 参数，不是新工具。旧的 121/124 计数与已完成待补项已对齐到当时状态。后续 G252 合并 `agent.list` 后为 127。

## 1. 为什么加

`runtime.capture` 原来只能取单个像素，模型无法判断“截到的画面是不是空的”。真实模型看图时，空帧和正常帧都会得到一张 PNG，容易把黑屏当成有效反馈。MCP 对比里 Erodenn 已有截图空帧统计，这是本仓库的真实缺口（docs/246 P2）。

## 2. 能力

`runtime.capture` 新增可选参数 `stats`（bool，默认 false）。为 true 时，在缩放后的画面上按步长抽样（约 65k 点上限），返回：

| 字段 | 含义 |
|---|---|
| `sampled_pixels` | 实际抽样点数 |
| `non_empty_ratio` | 非全透明像素占比 |
| `unique_colors` | 抽样中不同 RGBA 颜色数，上限 1024 |
| `unique_colors_capped` | 颜色数是否撞到上限 |
| `mean_luminance` | 平均亮度 0–1 |
| `likely_blank` | 无可见像素，或只有单一颜色且未撞上限 |

`likely_blank` 只是“可能是空帧”的快速判断，不替代人眼；单色背景的正常画面也会被判为 blank，模型仍需结合 `sample_x/y` 与截图本身确认。

## 3. 兼容性

- 不传 `stats` 时行为与旧版一致，PNG/base64/sample 坐标都不变。
- 工具名、能力位、T3 分级、dry-run 语义都不变，工具总数仍 128。
- `runtime_manager.capture()` 只做参数转发；统计在引擎内 `runtime_server.cpp` 完成，不新增依赖。

## 4. 旧账清理

| 位置 | 旧 | 新 |
|---|---|---|
| docs/14 头部与两张工具表 | 121 个，旧域计数 | 128 个，24 组当前计数 |
| docs/14 §7.1/7.2/7.3 | 把 `scene.batch` Object/Resource、`runtime.capture` 像素采样、平面 gizmo 旋转列为待补 | 已关闭项与真实剩余项分开 |
| docs/245 | 审计时 124 | 标注审计快照，并指向本文 |
| docs/246 正文 | 124 个工具 | 128 个工具 |
| docs/247 表、图、来源 | 124；缺 `project.setting` 与 `shader.*` | 128；project 8 组、shader 3 件、截图统计改为已覆盖 |
| docs/INDEX 247 行 | 124 | 128 |

历史里程碑文档（docs/150–162、docs/76、旧 evidence）保留当时的 121 数字，作为当时快照，不回改。

## 5. 验证

- 构建：`BUILD_EXIT=0`，重编 `runtime_server.cpp` + `register_tools.cpp`，链接成功。
- `g68_tool_layer.py`（真窗口）：36 项 PASS，含 `runtime.capture reports frame stats`、`runtime.capture flags a visible frame as not blank`。
- `g236_gaps.py`：11 项 PASS，`runtime.capture accepts sample coordinates and stats`。
- `g168_tool_gaps.py`：63 项 PASS，工具面仍 128、能力位与缺口清单未回退。
- `tools/check.py`：四步 OK；团队作用域 `23 roles, 128 tools, 128 reachable, 60 bundles`，快照一致。
- 证据：`docs/evidence/g251/capture-stats.txt`。

## 6. 仍未做

- 7 组同效入口里，`agent.list` 已在 G252 并入 `agent.team status`；剩 6 组：`resource.import`、`scene.batch`、`project.create`、`runtime.stats`/`runtime.profile`、`logs.query`/`logs.file`、`audio.layout`。G253 已把 `logs.file` 并入 `logs.query`，当前剩 5 组。
- GDScript LSP、`scene.diff`、`asset.dependencies` 仍未做；截图帧间差异（不止空帧）也未做。
- 这次没有跑真实模型；`stats` 只是让模型多一个判空信号，真实视觉闭环仍按 `llm_vision.py` 单独验。
