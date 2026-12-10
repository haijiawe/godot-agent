# G110：Workbench 展示模型能力表

## 目标

G109 已经把 `capabilities` 放进 `llm_describe()` 和外部桥，但原生 Workbench 的设置对话框仍只显示 endpoint/model/key，用户看不到“这个模型会不会用工具、能不能看图、上下文多大”。G110 把能力表接到设置面板，形成前端闭环：

- 设置对话框新增只读 `LLMCapabilities` 标签；
- 每次打开设置都按当前 `llm_describe()` 刷新；
- 保存配置后按 `llm_configure()` 的返回再刷新一次；
- 不新增工具，不改变 `tools.list` 或模型请求路径。

## 展示契约

标签文本：

```text
模型能力：工具支持 · 视觉支持 · 上下文128k · 来源：内置（gpt-4o）
```

字段来源与 G109 的 `capabilities` 一致：

| 能力表值 | 展示 |
| --- | --- |
| `tools=true/false` | `工具支持` / `工具不支持` |
| `vision=true/false` | `视觉支持` / `视觉不支持` |
| `context_window=0` | `上下文未知` |
| `context_window=64000` | `上下文64k` |
| `context_window=1047576` | `上下文1.0M` |
| `source=builtin` | `来源：内置（匹配模式）` |
| `source=override` | `来源：手动覆盖` |
| `source=assumed` | `来源：未收录（按兼容处理）` |

标签是只读说明，不是第二套配置入口；`tools=false` 仍不会裁剪工具面，`context_window` 仍不会自动修改 `context_tokens`。

## 实现

- `engine/modules/agent/ui/agent_dock.h`：新增 `Label *capability_status`。
- `engine/modules/agent/ui/agent_dock.cpp`：
  - 新增 `_format_context_window()` 与 `_capability_summary()`，只做展示格式化；
  - 设置对话框在上下文预算之后创建 `LLMCapabilities` 标签，11px、自动换行、带 tooltip；
  - `_open_settings()` 读取 `host->llm_describe()["capabilities"]` 刷新标签；
  - `_save_settings()` 在 `llm_configure()` 返回后刷新标签，再按原逻辑保存 EditorSettings。
- 工具面仍 **117 tools / 12 capabilities**。

## 验证

构建：`module_agent` 增量编译 + editor 链接通过。

`tests/g6_workbench.py` / `g6_probe` 新增 5 项 UI 断言：

- `settings_capabilities_control`：设置对话框和 `LLMCapabilities` 标签存在；
- `settings_capabilities_assumed`：`g6-mock` 显示“工具支持 / 上下文未知 / 未收录”；
- `settings_capabilities_configured`：`llm_configure` 覆盖后返回 `source=override`；
- `settings_capabilities_override`：标签显示“视觉不支持 / 上下文64k / 手动覆盖”；
- `settings_capabilities_restored`：恢复 `g6-mock` 并清空覆盖后仍可配置。

真实运行结果：

```text
G6_RESULT=PASS
G6_FAILURES=0
```

回归：

```text
tools/check.py: 117 tools / 12 capabilities, 128 Python files, checks OK
```

证据：

- `docs/evidence/g110/build.log`
- `docs/evidence/g110/check.txt`
- `docs/evidence/g110/g6-workbench.log`

## 边界

- 这是只读展示；Workbench 仍不能编辑能力覆盖，覆盖入口仍是 `llm_configure` / `agent/ui_command.configure.capabilities`。
- G110 不改变 `vision_mode` 语义，也不替用户把 `context_window` 映射成请求预算。
- 图标/颜色不是验收依据；验收以 `LLMCapabilities` 的实际文本为准。
