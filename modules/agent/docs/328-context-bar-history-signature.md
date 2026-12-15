# 328 上下文条永远只显示用户那句、错误卡的重试按钮换了位置

两条红都不是探针眼花，一条是真产品 bug，一条是断言追不上界面。

## 1. "最近对话"永远缺智能体那句话

`g168_chat_context`：`context_bar_has_exchange` / `context_bar_keeps_assistant_conclusion` 两条红，实际文本只有

```
最近对话 · 用户：帮我看一下玩家移动脚本，哪里会导致卡顿？
```

但同一帧里 `host.llm_history()` 已经是 3 条（system / user / assistant(len=73)），卡片、结论都在。临时在 `_recent_chat_summary()` 里打点，看到的顺序是：

```
AGENT_CTX_DEBUG hist=2 user=20 agent=0     ← 流式期间的刷新
AGENT_CTX_DEBUG hist=2 user=20 agent=0
AGENT_CTX_DEBUG hist=2 user=20 agent=0
（助手消息落盘）
AGENT_CTX_DEBUG hist=3 user=20 agent=73    ← 隔一段时间才来
```

根因在 `_refresh_chat_view()` 的**刷新签名**：它由 `phase` / `step_count` / `tool_call_count` / `assistant_text` 长度 / `messages` 数 / 卡片指纹等拼成，**没有任何一项记录"历史里多了一条消息"**。助手消息是在整轮跑完、`phase` 已经翻回 idle 之后才追加进历史的；那一刻签名与上一帧完全相同，于是整个刷新被 `return` 掉，"最近对话"永远停在与用户目标那一版。

修法（`ui/agent_dock.cpp`）：签名追加一项 `history_signature = "<history.size()>|<末尾消息字符数>"`。不哈希整段历史（system prompt 有 9k 字符），只用一个长度即可发现追加。

探针侧同时把提交后的等待从 60 帧放到 300 帧：刷新是 100 ms 级别的 tick，助手消息落在历史里往往还要再等一个 tick。

## 2. 死轮的重试按钮改名了

`g127_retry` 唯一的红 `retry_button_present`：错误卡 `kind=error, retryable=true` 在树里找不到 `CardRetry`。

现在死轮走的是一条独立渲染分支（`ErrorCard<i>` 面板 + `ErrorTitle` / `ErrorBody` / `ErrorRetry<i>`），点的是 `_retry_last_turn()`；而 `CardRetry` / `CardRetryFailedSteps` 只留在旧的卡片头分支里。两条路径都落到 `LlmAgent::retry()`，语义一致。

探针改成先找 `CardRetry`，找不到再找 `ErrorRetry*`；后续断言（`phase==streaming`、`step_count==0`、`tool_call_count==0`、错误卡消失、可取消）一条没动。

顺带把 `tests/fixtures/**/.agent/` 加进 `.gitignore`：探针把 fixture 当项目打开时，编辑器会在里面写一份 `project_id`。

## 验收

| 探针 | 结果 |
| --- | --- |
| `g168_chat_context` | PASS 6.1s（修复前 2 条红） |
| `g127_retry` | PASS 4.8s（修复前 1 条红） |
| `g126_plan_repair` | PASS 12.2s |
| `g75_cards` | PASS 4.5s |
| `g201_tool_group` | PASS 4.1s |

## 教训

- "界面不刷新"这类 bug 先看刷新门，再看渲染。这次渲染函数本身完全正确，是签名漏了一个维度；把签名里每一项对应到"用户能看见的哪一处变化"就能发现缺口。
- 断言绑到具体节点名（`CardRetry`）就等于绑到某一次布局重构；按钮语义没变、位置变了，断言应该按语义找（两种入口都接受）。