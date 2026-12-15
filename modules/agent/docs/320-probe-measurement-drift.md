# 320 — 两个"红在测量方法上"的探针：g72 点不到按钮、g7 把压缩请求算进降级链

这两条在 `bd1d55df`（319）之前就已经是红的，把 319 的改动 stash 掉重编再跑仍然是红，所以不是新引入的。它们的共同点是：**产品行为没坏，是探针的测量假设过期了**。但也各有一处值得记下来的真事实。

## g72：带形的按钮在 64×64 视口里点不到

失败五条：`ui_allow_done` / `ui_allow_text` / `ui_allow_file_exists` / `ui_reject_done` / `ui_reject_text`。同一轮里 `llm_approve()` / `llm_reject()` 的 API 路径全绿，所以审批本身、落盘、`keep_writes` 都正常，红的是"用鼠标点 dock 上的按钮"这一段。

`_click_button()` 里有一句老注释："headless editor 的根视口是 2×2，合成鼠标事件打不到控件，所以小于 16 就改成 `pressed.emit()`"。实测这个 build 的 headless 根视口是 **64×64**，正好躲过 16 的阈值，于是走了真鼠标分支，而按钮的 `get_global_rect().get_center()` 是 `(547, 273.5)` —— 坐标在 64×64 视口外，点下去什么也没碰到：

```
G72_CLICK_DEBUG name=ChatApprovalAllow viewport=(64.0, 64.0) size=(68.0, 35.0) rect=[P: (513.0, 256.0), S: (68.0, 35.0)] ...
G72_CLICK_DEBUG hovered=<Object#null>
```

修法是不再猜"视口够不够大"，而是问"这个按钮在不在视口里"：

```gdscript
var visible_rect := get_viewport().get_visible_rect()
var center := button.get_global_rect().get_center()
var clickable := visible_rect.size.x >= 16.0 and visible_rect.size.y >= 16.0 and visible_rect.has_point(center)
```

`clickable` 为假才退回 `pressed.emit()`，为真仍然走真鼠标（窗口模式下这条路径照旧被测到）。每次点击都会打印一行 `G72_CLICK=<name> viewport=… center=… clickable=…`，所以"这次到底测的是哪条路"在日志里是可见的，不用靠注释推断。

改完 `G72_FAILURES=0`，耗时从 31–33 s 掉到 6.1 s（原来每次点不中都要等满 `_wait_for_phase` 的 1800 帧）。

## g7：上下文压缩请求混进了降级链的模型序列断言

`G7_RESULT=FAIL: ['g7-chain-1', 'g7-chain-2', 'g7-mock', 'g7-chain-1']` —— 断言要的是三跳，实际多了一条回到主模型的请求。

多出来的那条不是降级链，是**上下文压缩器**：`ContextBuilder` 判定要丢消息后会起一个 `summary_agent`，用同一个 provider 发一次"把对话压成摘要"的请求（`llm_agent.cpp` 里 `summary_agent->system_prompt` 那段固定中文提示，`max_tokens = CLAMP(max_tokens*4, 2048, 4096)`，无工具面）。它落在同一个 mock 上，被 `requests` 一起收下，于是"模型序列"里凭空多一跳。

这不是产品 bug：mock 模型的 `context_window` 是 0（`assumed` 能力），预算按默认 12288 算，而这套工具面光 system + schema 就占 ~8.8k token，聊几轮就要压缩一次。真实模型 128k 窗口下不会这么早触发。但探针必须把两件事分开记账，否则以后每次预算抖动都会红在这。

修法：mock 按请求形态分流（`_is_compressor_request()`）—— 没有 `tools`，且首条消息是压缩器的固定系统提示或 `Conversation transcript:` 包裹 —— 压缩请求进 `compressor_requests`，主对话进 `requests`；降级链、路由、预算各条断言只看后者。跑完打印 `G7_COMPRESSOR_REQUESTS=n`，这次是 `1`。

**为什么不用"关掉压缩"来修**：关掉就等于把压缩路径从这条探针里摘出去，预算相关的断言会变得更不真实；分开记账既保住断言精度，又保留"压缩确实发生过"的可见性。

## 证据

| 探针 | 改前 | 改后 |
|---|---|---|
| `g72_approval` | `G72_FAILURES=5`（ui_allow/ui_reject 五条），31.4 s | `G72_FAILURES=0`，6.1 s |
| `g7_external` | `G7_RESULT=FAIL`，`chain_models` 多一条 `g7-chain-1` | `G7_RESULT=PASS` 9.5 s，`G7_COMPRESSOR_REQUESTS=1` |

同批（`-j 1` 串行）：`g332_shell_read_loop` 4.9 s、`g72_approval` 6.1 s、`g7_external` 9.5 s，`3/3 failed=0`。

## 顺带记住的两件事

- headless 编辑器的根视口尺寸不是常量（这里 64×64，注释里记的 2×2 已经不准），任何"按几何判断能不能点到"的地方都该用 `has_point()` 而不是魔数阈值。
- `_wait_for_phase()` 默认等 1800 帧，点不中时会把一次探针拖到 30 s 以上 —— 探针跑得慢，往往是"有个动作根本没生效"的第一信号。