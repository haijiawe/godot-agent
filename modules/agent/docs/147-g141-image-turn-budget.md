# G141 每轮图片总预算

## 目标

G131 只限制了“每步最多几张图”。一个 10 步的截图循环仍可能把 4×10 张图送进模型，视觉成本没有上界。G141 给一次提问加累计图片预算：从 `ask()` 开始到本轮结束，所有步骤发送的截图合计不能超过 `max_images_per_turn`。

## 后端

`LlmConfig` 新增 `max_images_per_turn`，范围 0–64，默认 0 表示不限；`llm_describe()` 回传。

`LlmAgent`：

- 新增 `images_sent_turn`（本轮已发送）与 `images_dropped_budget`（被总预算丢弃）。
- 工具结果入队时检查 `images_sent_turn + pending_images.size() >= max_images_per_turn`：达到上限的图片不再进 `pending_images`，只增加 `images_dropped_budget`，工具结果文本仍照常写回。
- `_start_request()` 发图前再按 `max_images_per_turn - images_sent_turn` 修剪一次，防止中途改配置后超发；被修剪的图片同样计入 `images_dropped_budget`。
- 真正进入请求的图片同时增加 `images_sent` 与 `images_sent_turn`；每步的 `images_sent_last` 语义不变。
- `ask()` 与 `_clear_state()` 重置本轮计数；`retry` 走 `ask()`，因此重试上一条 user 会重新获得一整轮预算。
- `llm_state()` 新增 `max_images_per_step`、`max_images_per_turn`、`images_sent_turn`、`images_dropped_budget`、`images_budget_remaining`（不限时为 -1）。

`AgentHost::_load_llm_settings()` 启动恢复 `agent/llm/max_images_per_turn`。

## Workbench

设置弹窗新增 `LLMImagesPerTurn`（`SpinBox` 0–64，步长 1）：

- 打开时从 `llm_describe()` 回填；保存时写进 `llm_configure` 和 `EditorSettings` 的 `agent/llm/max_images_per_turn`。
- tooltip 明确“一次提问的所有步骤合计；0 表示不限，只受每步上限约束”。
- 弹窗高度 720→780，容纳新增的标签与输入行。

## 验收

1. `tests/g99_llm_vision.py` 增加第四阶段：
   - `max_images_per_step=2`、`max_images_per_turn=1`，模型连续两轮各要一张截图。
   - 第一张进入下一请求；第二张在入队时被总预算丢弃。
   - 断言 `images_sent=1`、`images_sent_turn=1`、`images_dropped_budget=1`、`images_budget_remaining=0`、`images_pending=0`，两张 PNG 都写盘，最终回答 `vision_ok_turn`。
   - mock 在第二次工具结果后的请求里必须看不到 `image_url`，否则回 `vision_bad_turn`。
2. `tests/g131_image_budget.py` 扩测设置面：
   - 配置 `max_images_per_turn=6`，打开设置断言 `LLMImagesPerTurn` 初值 6。
   - 改成 2 保存，`llm_describe`、`EditorSettings`、重新打开都一致。

结果：

- `G99_RESULT=PASS`，`G99_REQUESTS=9 MAX_IMAGES=2 PHASES=budget,multi,never,turn`；新增 `turn_*` 11 个 marker 全过。
- `G131_RESULT=PASS`；新增 `initial_turn_budget`、`turn_images_*` 6 个 marker 全过。
- G5 引擎内 LLM `G5_RESULT=PASS`；G6 Workbench `G6_RESULT=PASS`；G7 外部入口 `G7_RESULT=PASS`（含 G137/G138）。
- 构建 `EXIT=0`，118.17s；`tools/check.py` 为 117 tools / 12 capabilities / 143 Python files。

## 边界

- 预算是“每次 `ask()`”而不是整个会话或进程；用户再发一条消息就重新计算。
- `0` 表示不限，只受 `max_images_per_step` 和模型上下文约束。
- 计数按“进入请求”算；请求发出后失败、降级重试仍会占用本轮额度，属于保守计数。
- 被总预算丢掉的图片只影响视觉输入，工具本身仍执行并写文件，模型仍能看到工具结果文本。
- 只覆盖工具结果里的截图/图片，不覆盖用户消息中的附件（当前 Workbench 没有附件入口）。
- 设置弹窗仍是固定高度 780，没有滚动容器；更小屏幕/缩放比例下可能拥挤。
