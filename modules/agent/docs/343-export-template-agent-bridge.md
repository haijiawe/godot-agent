# 343 导出模板编入 agent 运行时桥（g81 解阻）

`g81_export_agent` 之前一直 SKIP：`modules/agent/config.py` 的 `can_build()` 直接返回 `env.editor_build`，模板构建根本不编译 agent 模块，导出的游戏不监听 Agent 桥。本轮把模块接进模板并跑通验收。

## 一、改动

- `modules/agent/config.py`：`can_build()` 返回 `True`；编辑器专属面板/场景与资源改写/供应商配置仍由源码内的 `TOOLS_ENABLED` 守卫隔离，模板只编出运行时桥与运行时工具面。
- `core/string/ustring.h`：非 `TOOLS_ENABLED` 构建提供 `TTR` / `TTRN` 的透传内联回退（导出模板没有编辑器翻译域），共享源码不再因缺 `TTR` 编不过。
- `modules/agent/agent_host.h/.cpp`：`_ensure_dock()` / `_refresh_dock()` 在模板构建下为空实现；provider profile 匿名命名空间辅助函数加上 `TOOLS_ENABLED` 守卫。
- `modules/agent/tilemap/tilemap_tools.cpp`：`tool_tileset_mutate` / `tool_mesh_library_mutate` 在非编辑器构建返回 `unsupported`（依赖编辑器守卫内的 helper）。

## 二、证据

- `scons platform=windows target=template_debug ... module_agent_enabled=yes`：链接成功，`bin\godot.windows.template_debug.x86_64.exe` 含 `AGENT_EXTERNAL_LISTENING`、`godot-agent-v2`、`runtime.run`、`engine.quit` 标记。
- `scons platform=windows target=template_release ... module_agent_enabled=yes`：链接成功。
- `scons target=editor`（`build.ps1 -Jobs 8`）：编辑器重建成功，未破坏编辑器路径。
- `run_all.py --filter g81_export_agent --exe bin\godot.windows.editor.x86_64.console.exe`：**PASS 5.4s，14/14 检查通过、skipped=0**。覆盖导出预设/导出产物、导出游戏启动本地 Agent 桥、`initialize`、`runtime.run`/`engine.quit` 可用、编辑器专属 `scene.save/open/mutate` 与 `export.run` 不出现在游戏工具列表、`tools/batch`、`engine.quit` 干净退出。

## 三、边界

- 导出游戏仍只暴露运行时工具；`scene.*`、`export.run` 等编辑器专属能力在模板里保持隐藏或返回 `unsupported`。
- `%APPDATA%\Godot\export_templates\4.8.stable` 的隔离模板目录由探针 `install_export_templates()` 自行播种；用户机器上原有的 `windows_release_x86_64.exe` 未自动覆盖，需要发布时重新构建/复制。
