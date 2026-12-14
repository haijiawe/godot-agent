# 运行时断言的写法（QA）

`playtest.run` 的 `steps` 是一个有序数组，每步有 `type`。写得对的断言有三个特征：**有明确的等待条件、有超时、失败时能说清是哪一步**。

## 五种 step

| type | 用途 | 关键字段 |
| --- | --- | --- |
| `wait` | 等条件成立再往下走 | `mode`：`frames` / `milliseconds` / `signal`；`timeout_ms` |
| `input` | 模拟玩家输入 | `kind`：`action` / `key` / `mouse`；`action`、`keycode`、`pressed`、`position` |
| `command` | 在游戏里执行一条命令并比对返回值 | `command`、`args`、`expect` |
| `capture` | 截图存盘 | `save_to`，必须是 `user://agent/` 下的 `.png` |
| `step` | 推进若干帧 | `frames` |

## 三条硬规矩

1. **每次都写 `timeout_ms`**。不写的话，条件永不成立时你会等满整个场景 `timeout_ms`，然后只拿到一句“超时”，不知道卡在哪一步。
2. **别用固定帧数代替条件**。`wait mode=frames frames=60` 在慢机器上等于“等半秒”，在快机器上等于“等一秒”；要等状态就用 `mode=signal` 或 `command` + `expect`。
3. **`capture` 只能写 `user://agent/`**。`res://` 会被拒绝，因为运行时写资源目录会把工程弄脏。

## 判定“玩法生效”的固定套路

```
steps = [
  {type: "wait", mode: "signal", timeout_ms: 5000},          # 主场景就绪
  {type: "command", command: "<读玩家状态>", expect: <初值>},   # 基线
  {type: "input", kind: "action", action: "ui_accept", pressed: true},
  {type: "step", frames: 2},
  {type: "input", kind: "action", action: "ui_accept", pressed: false},
  {type: "wait", mode: "frames", frames: 10, timeout_ms: 2000},
  {type: "command", command: "<读玩家状态>", expect: <变化后的值>},
  {type: "capture", save_to: "user://agent/<用途>.png"},
]
```

`command` 的 `expect` 是“游戏里真实返回的值”，不是你在测试脚本里算出来的值——两者不一样时，先怀疑自己对规则的理解。

## 常见误用

- **拿 `engine.call` 当证据**：它从编辑器侧读状态，绕过游戏进程，读到的不是玩家看到的结果。
- **断言写在截图里**：截图只证明“长这样”，不证明“逻辑对”。两张都要有。
- **跑前不清日志**：`logs.clear` 再跑，否则 `logs.query` 里混着上一轮的错误。
- **同一用例跑两次结论不同就当没事**：那是时序问题，写进缺陷，不要重跑到绿。
- **只测顺路径**：边界（0、上限、重复触发）和失败路径（资源不足、按键无效）各要一条。

## 失败怎么记

一条缺陷至少包含：场景与入口、操作序列、期望、实际、日志里对应的行、复现命令。少一项，下一个接手的人就得从头再猜一遍。