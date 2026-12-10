# G131 Workbench 每步图片预算

> 后续：G141 已补“每轮所有步骤合计”的图片总预算 `max_images_per_turn`，并在 G99 用两轮截图真机验证第 2 张被丢弃；见 [147-g141-image-turn-budget.md](147-g141-image-turn-budget.md)。

> 状态：**完成（本机真机验收）**。设置面板补上 `max_images_per_step`：0–8，默认 4；改完立即作用于所有 `LlmAgent`，并写入 `EditorSettings` 启动恢复。视觉开关决定“是否发图”，这个值决定“一步最多发几张”。

## 1. 问题

后端早就有 `max_images_per_step`：

- `LlmAgentConfig::max_images_per_step` 默认 4；
- `llm_configure()` 用 `CLAMP(..., 0, 8)` 收敛；
- 视觉组装时 `mode=="never" || max_images_per_step<=0` 直接跳过图片；
- `llm_describe()` 已回传该字段。

但 Workbench 设置只有 endpoint/model/key、max steps、上下文预算和 `vision_mode`；用户无法在不改配置文件的情况下控制每步图片数量，G128 的边界里也记着“`max_images_per_step` 仍未暴露”。

## 2. 实现

- `AgentDock` 新增 `images_spin`（`SpinBox`，name `LLMMaxImages`），范围 0–8、步长 1、默认 4，tooltip 说明“0 表示不发送图片，不改视觉开关”。
- `_open_settings()` 从 `llm_describe().max_images_per_step` 回读。
- `_save_settings()` 把值放进 `llm_configure(options)`，并写 `EditorSettings` 的 `agent/llm/max_images_per_step`。
- `AgentHost::_load_llm_settings()` 启动时恢复该键，再 `llm->configure()`。
- 设置弹窗高度从 560 调到 640，容纳新增控件。

## 3. 验收

`tests/g131_image_budget.py` 起真实编辑器（headless）和 G126 fixture：

1. 配置 `max_images_per_step=4`，断言 `llm_describe()` 为 4；
2. 打开设置，断言 `LLMMaxImages` 存在且初始为 4；
3. 依次设 2、0、4，每次保存；
4. 每次断言 live 值、`EditorSettings` 持久值、重新打开后的控件值一致。

结果：

```text
G131_PASS=mode
G131_PASS=endpoint
G131_PASS=configured
G131_PASS=initial_budget
G131_PASS=settings_controls
G131_PASS=images_control
G131_PASS=images_initial
G131_PASS=saved_2
G131_PASS=persisted_2
G131_PASS=reopened_2
G131_PASS=saved_0
G131_PASS=persisted_0
G131_PASS=reopened_0
G131_PASS=saved_4
G131_PASS=persisted_4
G131_PASS=reopened_4
G131_FAILURES=0
G131_RESULT=PASS
```

回归：G128 视觉开关、G130 截图预览、G129 上下文面板、G75 卡片、G6 Workbench 全部 PASS；`tools/check.py` 为 117 tools / 12 capabilities / 139 Python files。

日志：`docs/evidence/g131/`。

## 4. 边界

- 全局设置，不是逐会话；保存后所有 `LlmAgent` 一起生效。
- 只做 0–8 的整数收敛；不按模型能力表自动降级，也不根据上下文预算动态调整。
- `0` 与 `vision_mode=never` 都会让图片不发送；前者是“预算为零”，后者是“策略关闭”，UI 不强制二选一。
- 设置弹窗高度改成 640；更小的屏幕/缩放比例下仍可能拥挤，没有做滚动容器。
- 测试只验证配置/持久化/回读；“第 N+1 张被丢弃”的运行时行为由 G99 第三阶段覆盖，累计跨步骤预算由 G141 覆盖。
