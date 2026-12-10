# G174 补丁：模型配置不再被空表单覆盖

## 现象

- 打开真实编辑器后，`AgentDock` 的“模型配置”对话框显示 `https://api.openai.com/v1`、空密钥、默认模型 `auto/deepseek-v4.1-flash`，但磁盘里的 `editor_settings-4.8.tres` 仍是 `http://127.0.0.1:3425/v1/chat/completions` 且 `api_key` 非空。
- 如果用户在这个空表单上点保存，就会把真实 endpoint 或密钥覆盖成提供商默认值/空值。
- 同时用户反馈“老闪退”；Windows 应用日志没有 Godot 崩溃事件，已确认此前手工执行过 `Get-Process godot.windows.editor* | Stop-Process -Force`，会连用户自己的编辑器一起杀掉。

## 根因

`AgentHost::initialize()` 里 `_ensure_active_llm()` 早于 `_load_llm_settings()`，而 `_load_llm_settings()` 开头有：

```cpp
if (llm == nullptr) {
    return;
}
```

当宿主在 `EditorSettings` 就绪前初始化时，active `LlmAgent` 可能还没建立，设置加载直接返回；之后 `_llm_for_chat()` 新建 agent 时 `llm_config_cache` 为空，只从 `ChatStore` 恢复了会话模型，endpoint/key 都是默认空值。设置对话框再读 `llm_describe()` 就只看到模型，endpoint 为空，UI 回退显示提供商默认地址，密钥状态为“未保存”。

## 改动

- `AgentHost::_load_llm_settings()` 不再要求 `llm != nullptr`：先填 `llm_config_cache`，有 active agent 时再 `configure`。
- `_llm_for_chat()` 在新建 agent 前，如果缓存为空则重试加载设置；`_ensure_active_llm()` 在首轮对话前再次兜底。
- 新增 `AgentHost::llm_reload_settings()` 并绑定到 GDScript；`AgentDock::_open_settings()` 打开设置前强制从 `EditorSettings` 重载。
- `AgentDock::_sync_provider_ui()` 在 `llm_describe()` 缺字段时回读 `EditorSettings` 的 endpoint/model/provider/api_key，避免把“宿主还没加载”误显示成“没有配置”。
- 保存时用 `effective_key`：输入框为空但磁盘已有密钥时保留原密钥；只有切换提供商、无需密钥或显式清空才写空。
- `tests/g171_provider_settings.py` 启动编辑器时把 `APPDATA`/`LOCALAPPDATA` 指到临时目录，测试不再写用户真实 `editor_settings-4.8.tres`。

## 验收

- 构建：`BUILD_EXIT=0`（`platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6`）。
- 真机探针（隔离临时工程，不写仓库）：编辑器启动后先调用 `llm_ask("", "")` 触发首轮兜底，再读 `llm_describe()`：
  - `endpoint=http://127.0.0.1:3425/v1/chat/completions`
  - `model=auto/deepseek-v4.1-flash`
  - `api_key_set=true`
  - `configured=true`
  - 进程退出码 0。
- `python tools/check.py`：123 tools / 12 capabilities、Python 语法 OK。
- 验收前后 `editor_settings-4.8.tres` 的长度、mtime、endpoint/model/provider/api_key 均未变化。

## 已知边界

- 本次修复防止再次覆盖，但不能恢复已经被旧测试写成 `g171-test-key`/mock endpoint 的历史密钥；现有 `.bak-g173`、`.bak-before-demo`、`.bak-before-chat-ui` 都是 mock 或当前 Magpie 配置，没有发现用户其他真实密钥的备份。
- “闪退”没有 Godot 崩溃栈可归因；已确认的高概率原因是手工全局杀进程，以及 g171 夹具写全局 `EditorSettings`。本补丁先切断了后者，前者需要后续操作只杀自己启动的 PID。
