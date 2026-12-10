# G36 `engine.settings`

> 状态：已完成。真机 `tests/g36_engine_settings.py` 27 项 0 失败（`%TEMP%\g36-test-1.out`，构建 `%TEMP%\g36-build-2.log`）。

## 1. 工具

`engine.settings`：`editor.control` / T3 / `editor_only=true` / `dry_run=true` /
`requires_confirmation=true`（真实 `set`）。

| 参数 | 类型 | 说明 |
|---|---|---|
| `action` | string | `get` / `list` / `set`，默认 `get` |
| `key` | string | `get`/`set` 的项目设置键，如 `application/config/name` |
| `value` | any | `set` 的新值 |
| `value_type` | string | `string` / `int` / `float` / `bool` / `json`，默认按 `value` 推断 |
| `save` | bool | `set` 后是否 `ProjectSettings::save()`，默认 true |
| `prefix` | string | `list` 前缀过滤 |
| `limit` | int | `list` 上限 1..512，默认 200 |
| `include_values` | bool | `list` 是否回读当前值 |

`list` 只返回 `PROPERTY_USAGE_EDITOR` 或 `PROPERTY_USAGE_STORAGE` 的可见设置，
跳过分组/子分组/分类键；`set` 真实写 `ProjectSettings`，可选立即保存，返回
`set` / `readback` / `saved` / `save_error`。dry-run 返回 `would_set` / `would_save`，
未确认返回 `confirmation_required`，`confirm_request = "engine.settings set <key>"`。

## 2. 边界

- 只改 `ProjectSettings`，不改变当前进程的启动参数（渲染驱动、窗口、音频驱动等）。
- `save=true` 会写项目 `project.godot`；测试在临时副本上执行并恢复。
- `value_type=json` 走 JSON 解析后再按目标属性类型收敛；类型不匹配返回 `invalid_params`。
