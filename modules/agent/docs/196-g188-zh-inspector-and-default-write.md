# 196 — G188 中文检查器与交互式默认可写

## 问题

用户要求把语言包中文补完整，并指出“只读”默认不符合主流 Agent 的习惯：

- Godot 原生检查器的枚举/标志仍是英文：`Left`、`Top`、`Off`、
  `Trim Spaces After Break`、`Kashida Justification`、`Skip Last Line With Visible Characters`。
- 属性名已经走 `Localized`，但这些控件的显示文本来自属性 hint，且控件关闭了自动翻译。
- 交互式编辑器启动在 `read-only`，用户必须先去设置页或加命令行参数才能操作；
  无头自动化和导出游戏默认只读是合理的，但“人在编辑器里”不该是旁观者。

## 改动

### 1. 检查器枚举/标志中文

上游补丁 `engine/patches/g188-editor-zh-options.patch`：

- `editor/inspector/editor_properties.cpp` 新增 `_translate_editor_option_text()`，
  通过 `TranslationServer::get_editor_domain()` 查中文词条。
- `EditorPropertyEnum::setup()`：翻译下拉选项；多标签用中文顿号连接；
  `item_metadata` 仍保存原始值，写回不受影响。
- `EditorPropertyFlags::setup()`：翻译每个 CheckBox 文本；标志位值不变。
- `EditorPropertyTextEnum::{setup,update_property}()`：翻译选项显示名；
  `item_metadata` 仍是原始字符串，不把中文写进序列化数据。
- `editor/translations/editor/zh_Hans.po` 追加约 45 条常见枚举/标志词条，
  包括 `Off` 关闭、`Bottom` 底部、`Arbitrary` 按字符、`Word Smart` 智能按单词、
  `Trim Spaces After Break` 断行后修剪空格、`Kashida Justification` 卡西达对齐、
  `Justify Only After Last Tab` 仅在末个制表符后两端对齐、`Do Not Skip Single Line` 单行不跳过、
  `Skip Last Line With Visible Characters` 有可见字符时跳过末行；并补常见节点枚举
  `Static` 静态、`Kinematic` 运动学、`Rigid` 刚体、`Character` 角色、`Subtract` 减去、
  `Multiply` 相乘、`Clamp` 钳制、`Layer` 层、`Mask` 遮罩、`Visible` 可见、`Hidden` 隐藏、
  `Parent` 父级、`World` 世界、`Forward` 正向、`Backward` 反向等。

这部分只改检查器的可见文本，不改属性值、`.tscn`/`.tres` 序列化格式或运行时行为；
上游若以后让枚举控件走翻译域，可只保留词条、撤掉代码 hunk。

### 2. 交互式编辑器默认可写

`engine/modules/agent/agent_host.cpp::_read_cmdline()`：

- 交互式编辑器（`editor_mode && !headless_mode`）默认 `host_tier = "write"`。
- 无头自动化、导出游戏仍默认 `read-only`。
- `--agent-read-only` 是显式逃生口；`--agent-write` / `--agent-allow-danger` / `--agent-full`
  仍按原优先级抬高。
- `write` 不等于“无确认”：每个状态变更调用仍走确认门；要跳过确认仍需显式选“全权”。

Workbench 品牌行会直接显示 `可写 ▾`，工具面从 40 扩到 93；用户不再需要先找设置页。

### 3. 文档与测试

- `AGENTS.md` 的默认档位说明改为“交互式编辑器默认 `write`（仍需确认门），
  无头自动化和导出游戏仍默认只读”。
- `docs/170`、`docs/193` 增加 G188 后续注记，避免历史文档与新行为冲突。
- 新增 `tests/fixtures/g188-default-tier/` 与 `tests/g188_default_tier.py`：
  同一构建跑两次，默认断言 `write`、加 `--agent-read-only` 断言 `read-only`。

## 验证

- 构建：`uvx --from scons --with zstandard scons platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6`，`EXIT=0`，30.3s（补词条后的增量重建）。
- `tests/g188_default_tier.py`：`G188_WRITE_PASS`、`G188_READ-ONLY_PASS`；
  默认 `tier=write`、工具 93、能力位 10；显式只读 `tier=read-only`。
- `tests/g166_workbench_layout.py`：`G166_CHECKS=52`。
- `tests/g75_cards.py`：`G75_RESULT=PASS`。
- 核心矩阵：`passed=5 failed=0 wall=30.3s`（G166/G168/G171/G173/G179）。
- `tools/check.py`：`123 tools / 12 capabilities / 170 Python files`，`checks: OK`。

## 证据

- `docs/evidence/g188/tier-write.png`：真窗口默认 `可写 ▾`、工具 93。
- `docs/evidence/g188/inspector-zh.png`：`Label` 检查器的对齐、自动换行、
  修剪标志、调整标志全部中文，原始值仍可正常读写。
