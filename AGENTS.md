# 项目规则（通用事实源）

> 本文件是仓库根 `AGENTS.md`，给 AI 编码工具和人共读，只写约束。模块更细的规则见 `modules/agent/AGENTS.md`；设计/验收记录见 `modules/agent/docs/`（入口 `INDEX.md`）。

## 1. 项目名片

- 项目：`godot-agent`，用途：在 Godot 4.8 编辑器内嵌 Agent 工作台（对话、工具调用、团队、审批）。
- 技术栈：C++（Godot 4.8 编辑器 API）、SCons 构建（`build.ps1`）、Python 3.15 探针与检查脚本（`D:\Dev\Python315\python.exe`）。
- 入口：`modules/agent/register_types.cpp` 注册并初始化 `AgentHost` 单例；`modules/agent/agent_host.cpp` 的 `_ensure_dock()` 创建 `AgentDock`；界面代码在 `modules/agent/ui/`。
- 常用命令（本机跑过）：
  - 构建：`.\build.ps1 -Jobs 6`（退出码 0，产物 `bin\godot.windows.editor.x86_64.console.exe`）
  - 单探针：`D:\Dev\Python315\python.exe modules/agent/tests/g6_workbench.py`（退出码 0，输出 `G6_RESULT=PASS`）
  - 模块检查：`D:\Dev\Python315\python.exe modules/agent/tools/check.py`（退出码 0，`checks: OK`）
  - 本机未安装 clang-format，lint 命令未验证；`.clang-format`、`.clang-tidy`、`.pre-commit-config.yaml` 已在仓库根。

## 2. 仓库地图与依赖方向

```
godot-master/
  modules/agent/         编辑器内嵌 Agent 模块（本项目主要改动区）
    register_types.cpp   模块入口：注册并初始化 AgentHost
    agent_host.{h,cpp}   宿主：会话、工具执行、快照、process_frame 驱动
    llm/                 模型请求循环（LlmAgent / LlmStream / ChatPresentation）
    ui/                  工作台界面（包结构：shared / widgets / dock / chat / workbench / panels / tools）
    tools/ tests/ docs/  Python 检查脚本 / 探针 / 设计与验收文档
  core/ editor/ scene/   引擎本体（Godot 4.8）
  bin/                   构建产物
```

- `modules/agent/ui/` 保存界面构建与渲染，通过 `agent_host.h` 访问宿主状态（适用：`modules/agent/ui/**`）。
- 模块入口只在 `modules/agent/register_types.cpp` 注册；`modules/agent/tools/check.py` 的 `ROOT_DIRS` / `ROOT_FILES` 是 `modules/agent/` 根目录的白名单，不得在 `modules/agent/` 根新建未登记的文件或目录（适用：`modules/agent/**`）。
- 界面共享资源固定四处，都在 `ui/shared/` 包：节点名常量 `ui/shared/ui_names.h`、颜色 token `ui/shared/ui_tokens.h`、主题变体 `ui/shared/ui_theme_variants.h`、自由函数与样式预设 `ui/shared/ui_detail.h`。包依赖单向：`shared` → `widgets` → `dock` → `chat` / `workbench` / `panels`，`tools` 只放工具适配且只依赖 `shared`（适用：`modules/agent/ui/**`）。
- 改 `modules/agent/` 前先读 `modules/agent/AGENTS.md`（适用：`modules/agent/**`）。

## 3. 硬规则（每条都能判定做到 / 没做到）

1. 每次改动后必须运行 `.\build.ps1 -Jobs 6` 并跑与该改动相关的 `modules/agent/tests/g*.py` 探针；构建或相关探针非零时不得声称任务完成（适用：所有代码改动）。
2. 修改 `modules/agent/` 后必须运行 `modules/agent/tools/check.py`，非零时把 FAIL 行原文写入回报（适用：`modules/agent/**`）。
3. 新增 UI 节点名写成 `ui/shared/ui_names.h` 常量；颜色用 `ui/shared/ui_tokens.h` 的 token；字号/角色/间距变体用 `ui/shared/ui_theme_variants.h`；新增样式走 `ui/shared/ui_detail.h` 的命名预设（适用：`modules/agent/ui/**`）。
4. 核心用 C++，直接调用 Godot 4.8 编辑器 API；禁止引入 GDExtension 桥（适用：`modules/agent/**`）。
5. 内部工具调用直接传 `Variant`（`ToolCall` / `ToolResult`），不走 JSON；场景/资源改动必须走 `UndoRedo`（适用：`modules/agent/**`）。
6. 写工具必须声明能力位；新增/修改工具或能力位后同步 `modules/agent/specs/capabilities.toml`，并运行 `D:\Dev\Python315\python.exe modules/agent/tools/gen-tool-specs.py --check`（退出码须为 0）（适用：`modules/agent/**`）。
7. 命名约定：文件 `snake_case`，类 `PascalCase`，函数/成员 `snake_case`，私有方法以下划线开头 `_foo`（适用：全仓 C++ 代码）。
8. 回报测试失败必须结构化：哪个文件哪一行、哪个断言、错误日志原文；不得只说“测试失败”（适用：所有验证反馈）。

## 4. 安全与授权边界

- 永远禁止：把 API key、token、真实用户数据写进日志、提交信息或回复（适用：全仓）。
- 先问再做：修改 `build.ps1`、`SConstruct`、`.github/workflows/` 等构建与 CI 配置，或改动工具能力位与 schema 契约（适用：对应文件）。
- 先问再做：删除、覆盖、重写不是本轮自己创建的文件（适用：全仓）。

## 5. 契约与变更流程

- 设计与验收文档写在 `modules/agent/docs/`，登记到 `docs/INDEX.md`；新文档未登记时 `tools/check.py` 的 layout 门会失败。
- 能力位与工具契约在 `modules/agent/specs/capabilities.toml`，工具 schema 由 `modules/agent/tools/gen-tool-specs.py` 生成并随 `tools/check.py` 漂移检查校验。
- 契约确定后修改边界走变更流程；实现过程中不得自行扩大范围。

## 6. 验证与门禁

- 模块门禁：`tools/check.py`（目录布局、工具契约漂移、Python 字节码编译）+ `modules/agent/tests/g*.py` 探针；本机当前 check.py 退出码 0。
- 依赖真实 LLM 端点的探针（如 `g316`–`g328` 系列）在未配置网关时输出 `PROBE_SKIP`，视为跳过，不计为通过。
- 门禁对人和 AI 同一套：谁改都得过。

## 7. 各工具入口

| 工具 | 入口文件 | 做法 |
|---|---|---|
| 豆包（本项目唯一在用的 AI 工具） | `AGENTS.md` | 放本文件全部内容；不建其他工具适配文件 |
