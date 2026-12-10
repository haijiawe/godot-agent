# Agent 模块命名与目录边界

状态：生效。规则先定，代码改名分批执行；不要求一次改完。

适用：`engine/modules/agent`，以及 `D:\godot-master\godot-master\modules\agent`
的 junction。

## 1. 边界

- 源码真身只在 `engine/modules/agent`。
- Godot 检出不存第二份源码；`modules/agent` 只是 junction。
- 不把模块拆成 `agent_core` / `agent_llm` / `agent_ui` 等多个顶层模块。
  只有出现独立编译开关或独立生命周期时才拆；优先在模块内条件编译。
- 模块内部按 agent 的职责分目录，不按 Godot 的 `scene/`、`editor/`、`core/`
  源码层硬套。`scene/`、`editor/`、`resource/` 这里的含义是“面向这类对象的工具域”。

## 2. 模块根

根目录只放接入文件，不放具体业务实现：

```text
config.py
SCsub
register_types.h / register_types.cpp
agent_host.h / agent_host.cpp
register_tools.h / register_tools.cpp
```

- `register_tools.cpp` 由 `tools/gen-tool-specs.py` 从 `specs/tools/*.toml` 生成，
  不手改。
- 新增根级文件前先问：它是不是模块入口？不是就放对应子目录。

## 3. 目录职责

| 目录 | 放什么 |
| --- | --- |
| `core/` | 工具协议、能力位、错误码、会话、路径沙箱等基础设施 |
| `workspace/` | 文件读写、搜索、补丁、Git、工作区会话 |
| `llm/` | 模型协议、流式请求、上下文、计划执行、子代理 |
| `task/` | 任务生命周期与任务工具 |
| `editor/` | 编辑器/界面/视图工具 |
| `ui/` | Agent 右栏本体（`AgentDock`） |
| `scene/` | 场景节点、创建、查询、保存、信号、骨骼 |
| `resource/` | `Resource` 对象级读写、导入、资源变更 |
| `asset/` | 项目资产引用、迁移、删除 |
| `project/` | 项目创建与项目级操作 |
| `world/` | 世界环境、GI、导航、物理等场景级工具 |
| `runtime/` | 游戏进程内运行时控制、输入、截图、步进 |
| `audio/` | 音频总线、播放、效果器 |
| `animation/` | 动画与 AnimationTree |
| `material/` | 材质与 ShaderMaterial |
| `tilemap/` | TileMap / GridMap |
| `logs/` | 日志读取与清理 |
| `script/` | 脚本执行、格式化、重构 |
| `theme/` | 主题工具 |
| `localization/` | 本地化工具 |
| `debug/` | 调试、探针、诊断工具 |
| `external/` | 外部桥与进程间入口 |
| `tests/` | 模块内 C++ 测试；Python 测试仍放仓库根 `tests/` |

不新增 `utils/`、`misc/`、`common/`、`helpers/` 这类含糊目录。

## 4. 文件、类、工具命名

- C++ 文件用小写 snake_case：`<domain>_<subject>.h/.cpp`。
- 一组工具用复数 `_tools`；服务用 `_service`；存储用 `_store`；
  右栏控件用 `_dock` / `_panel`。
- 一个文件只放一个主类，或一组同域工具函数；不要用 `new`、`old`、`copy`、
  `tmp` 这类临时名。
- 类名用 `Agent<Thing>`；`Manager` 只给真正持有生命周期的对象；
  新文件不再用 `Util` 这种无职责名。
- 工具函数：`tool_<domain>_<verb>`；工具 ID：`<domain>.<verb>`；
  规格文件：`specs/tools/<domain>.toml`。
- 测试：Python `tests/gMMM_<slug>.py`；夹具 `tests/fixtures/gMMM-<slug>/`；
  模块内 C++ 测试用 `tests/test_<domain>.cpp`。
- 文档：`docs/NNN-gMMM-<slug>.md`；`NNN` 是流水号，`gMMM` 是里程碑号，
  两者不一一对应。

## 5. 第一批改名（已完成）

本轮只改文件名与 include/spec 路径，不改行为；2026-12-07 完成。

| 原名 | 现名 | 原因 |
| --- | --- | --- |
| `runtime/runtime_tool.*` | `runtime/runtime_tools.*` | 一个文件承载 18 个运行时工具，应为复数 |
| `workspace/git_tool.*` | `workspace/git_tools.*` | 同上，工具组用复数 |
| `workspace/patch_tool.*` | `workspace/patch_tools.*` | 同上 |
| `workspace/search_tool.*` | `workspace/search_tools.*` | 同上 |
| `resource/asset_tools.*` | `resource/resource_mutate_tools.*` | 与 `asset/asset_tools.*` 重名；这里实际是 image/mesh/multimesh/curve 变更 |
| `asset/asset_tools.*` | `asset/resource_ref_tools.*` | 这里实际是资源引用/迁移/删除 |
| `probe_tools.cpp` | `debug/contract_probe_tools.cpp` | 契约探针不是产品工具面，应归 `debug/` |

历史文档和 `docs/evidence/` 里的旧路径是当时的构建记录，不回改；以本表和当前源码为准。

以下保留不动：

- `workspace/workspace_util.*`：文件名含糊，后续按职责拆 `workspace_fs` / `workspace_txn`，
  不直接改名了事。
- `audio/audio_playback.cpp`：它是 `audio_tools.h` 的播放实现分片，不单独造头文件。
- `ui/agent_dock.*`：模块唯一右栏控件，名字已稳定。

## 6. 后续改名执行顺序

1. 先 `git mv` 改文件名，不改行为。
2. 更新 `#include`、`specs/tools/*.toml` 的 `header`。
3. 跑 `python tools/gen-tool-specs.py` 重新生成 `register_tools.cpp`。
4. 跑 `python tools/check.py`。
5. 构建并跑对应回归；至少确认工具面数量与 `tools.list` 可见性不变。
6. 单独提交，不与行为改动混在一起。

## 7. Godot 侧改动

- 源码不搬进 `D:\godot-master\godot-master`。
- Godot 需要改行为时，只动 junction 和 `engine/patches/`；模块源码路径保持不变。
- 构建参数继续带 `module_agenthost_enabled=no module_agent_enabled=yes`，
  避免 v1 `agenthost` 与 v2 `agent` 注册冲突。
