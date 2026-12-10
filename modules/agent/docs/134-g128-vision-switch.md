# G128 Workbench 视觉开关

> 状态：**完成（本机真机验收）**。`vision_mode` 后端在 G109 已存在，但 Workbench 没有入口；G128 把“设置”里的视觉开关补齐，补上路线图 3.1 的最后一个 P0 设置项。

## 1. 问题

`LlmAgent` 支持 `vision_mode=auto|always|never`，也支持 `max_images_per_step`，但 Workbench 设置对话框只有 endpoint/model/key、max steps、上下文预算和权限，用户无法在不改配置文件的情况下关闭截图发送或强制开启视觉。

路线图 3.1 的“设置”一行要求 endpoint/model/key、max steps、权限、视觉开关，G128 前最后一项没有 UI。

## 2. 实现

- `AgentDock` 新增 `vision_select`（`OptionButton`，name=`LLMVision`），三项：

  | 选项 | 值 | 行为 |
  |---|---|---|
  | 自动 | `auto` | 模型能力表声明支持视觉时发送工具截图；未知模型保持旧行为 |
  | 总是 | `always` | 即使能力表声明 `vision=false` 也发送工具截图 |
  | 关闭 | `never` | 不向模型发送图片内容 |

- `_open_settings()` 从 `llm_describe().vision_mode` 回读并选中对应项。
- `_save_settings()` 把 `vision_mode` 放进 `llm_configure(options)`，并写入 `EditorSettings` 的 `agent/llm/vision_mode`；`_load_llm_settings()` 启动时恢复。
- 设置是全局的：`AgentHost::llm_configure` 会把合并后的配置应用到所有 `LlmAgent`，不是只改当前会话。

## 3. 验收

构建：

```text
EXIT=0  SECONDS=34.96
Linking Program bin\godot.windows.editor.x86_64.exe ...
Linking Program bin\godot.windows.editor.x86_64.console.exe ...
scons: done building targets.
INFO: Time elapsed: 00:00:20.91
```

`tests/g128_vision_mode.py` 起真实编辑器（headless）和 G126 fixture，不使用 LLM 请求：

1. 配置 dummy endpoint，初始 `vision_mode=auto`；
2. 找到 `ChatSettings` 与 `LLMSettings`，打开对话框；
3. 依次选 `always` → `never` → `auto`，每次按“保存”；
4. 断言 `llm_describe().vision_mode`、`EditorSettings` 的 `agent/llm/vision_mode`；
5. 每次重新打开设置，断言选项回读正确。

结果：

```text
G128_PASS=initial_configured
G128_PASS=initial_vision_mode
G128_PASS=settings_dialog_present
G128_PASS=settings_button_present
G128_PASS=vision_control_present
G128_PASS=vision_initial_auto
G128_PASS=saved_always
G128_PASS=persisted_always
G128_PASS=reopened_always
G128_PASS=saved_never
G128_PASS=persisted_never
G128_PASS=reopened_never
G128_PASS=saved_auto
G128_PASS=persisted_auto
G128_PASS=reopened_auto
G128_FAILURES=0
G128_RESULT=PASS
```

回归：

| 检查 | 结果 |
|---|---|
| G127 停止卡重试 | PASS |
| G126 计划修复/预算停止 | PASS |
| G75 Workbench 卡片 | PASS |
| G6 Workbench | PASS |
| `tools/check.py` | 117 tools / 12 capabilities / 136 Python files，OK |

日志：`docs/evidence/g128/`。

## 4. 边界

- “自动”只决定是否允许发送；是否真的有图取决于工具是否返回截图（例如 `editor.view` / `editor.screenshot`），不是每步凭空附图。
- “总是”会绕过能力表的 `vision=false`；如果服务端确实不支持图片，请求可能被拒绝，开关不负责兜底。
- `max_images_per_step` 仍未暴露到 Workbench；G128 只补 `vision_mode`。
- 设置是全局的（所有会话），不是逐会话覆盖。
- 测试只验证设置写入 `EditorSettings` 对象；没有重启编辑器验证磁盘持久化，也没有发真实图片请求。
- 首次 G128 运行超时是因为 GDScript `EditorSettings.get_setting` 不接受默认值参数，已改为 `EditorInterface.get_editor_settings().get_setting(path)`；不是二进制问题。
