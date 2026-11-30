# 20 — 上手流程：从零到看到 agent 改场景

> 这篇是**可执行**的上手说明，不是"欢迎阅读"。每一步都有命令、预期输出和观察点。
> 对应的自动回放：`python tools/onboarding-check.py`。
> 真人盲测需要外部参与者，**本文不伪造盲测结果**（见 §6）。

## 1. 五分钟路径

前提：Windows、已构建带 `agenthost` 模块的引擎（见 `docs/09`），
`$exe` 指向 `bin\godot.windows.editor.x86_64.console.exe`。

```powershell
# 1) 清残留（链接/端口会被幽灵进程占住）
Get-Process godot.windows.editor* -ErrorAction SilentlyContinue | Stop-Process -Force

# 2) 起引擎（另一个终端；headless 即可，截图除外）
& $exe --headless --editor `
  --path examples\demo-project `
  --agent-port 4341 --agent-token dev --agent-write `
  examples\demo-project\main.tscn

# 3) 回放 README 的三条任务（第三个终端）
python tools\onboarding-check.py --exe $exe --port 4341
```

预期最后几行：

```text
ONBOARDING：通过 18  失败 0  警告 1
结论：PASS
=== ONBOARDING 退出码 0 ===
onboarding-check：PASS，耗时 7.6s
```

2026-11-30 本机实测：引擎启动 2.3 s，回放 0.1 s，含收尸端到端 **7.6–8.0 s**。
唯一的 WARN 是 headless 截图 `-32011`（没有渲染输出），真窗口下才会返回 base64；
这条是预期行为，不是失败。

## 2. 三步分别看什么

| 步 | 请求 | 观察点 |
|---|---|---|
| A 读 | `scene.tree.get {depth:2,limit:100}` | `root_path=/root/Main`、`total_matched=5`；`Ball` 有整数 `handle` |
| B 改 | `scene.node.set` 先 `dry_run:true` 再真发 | 预演回 `dry_run=true`、`undo_seq=null`、`steps` 含 do/undo；真发后 `undo_seq>0`，回读要 `include_defaults:true` 才看得到 `position` |
| C 建/撤 | `scene.node.create` 后 `editor.undo` | 新节点路径是逻辑路径 `/root/Main/Marker`；撤销后 `scene.node.find` 的 `count=0`；再撤一步 Ball 回 1.6 |

两个容易误判的点：

- `scene.node.get` 默认只回非默认值；不传 `include_defaults:true` 会以为位置没写进去。
- `dry_run` / `confirm` / `timeout_ms` 永远在 `tools.call` 的**信封**层。塞进 `args`
  会回 `-32602`，这不是 bug，是这一层唯一的防线（回放里的 D1 就是断言这个）。

## 3. 工具面随启动档变化

`agent.hello` 的 `tool_count` 是"**本次会话请求的能力位**下可见的工具数"，
不是引擎的全部工具。所以同一个引擎会出现不同的数：

| 会话请求 | 实得能力位 | 可见工具 |
|---|---|---|
| 省略 `requested_capabilities`（拿启动档全集） | 只读 7 | 28 |
| 只读启动档 + 显式申请 6 个（onboarding 脚本） | 6 | 28 |
| `--agent-write` + 全集 | 15 | 60 |
| `--agent-allow-danger` + 全集 | 23 | 72 |

工具**看不见**比"调用时报错"更合理：agent 不会反复重试一个它注定做不成的操作。
完整的分档与计数见 `docs/06` 与 `docs/14`。

## 4. 失败怎么查（按概率排序）

| 症状 | 先查 |
|---|---|
| `连不上 127.0.0.1:4341` | 引擎是否在跑；`--agent-port` 是否被别的进程占；日志里有没有 `listening on` |
| 引擎起不来 / `Unknown argument` | 二进制是否包含模块（`modules_enabled.gen.h` 的 `MODULE_AGENTHOST_ENABLED`） |
| `tool_count` 比预期少 | 启动档（`--agent-write`）和 `requested_capabilities`；能力位不足的工具不会出现在 `tools.list` |
| `-32007 not_found` / `-32006 stale_handle` | 句柄跨会话记了，或节点已被删；先 `scene.node.find` / `scene.tree.get` 重取 |
| B 组 dry_run 后位置变了 | 这是真 bug（预演改了状态）；不是"缓存"——回读用 `include_defaults:true` 再确认 |
| 收尸后端口仍被占 | `.console.exe` 派生了子进程；必须 `taskkill /PID <pid> /T /F`，不要只杀包装进程 |

## 5. 自动回放覆盖了什么

`tools/onboarding-check.py` 不复制断言，它调用
`tests/integration/run_engine.py --tests onboarding`，后者起引擎、收尸，
再跑 `tests/integration/test_onboarding.py`。18 条断言覆盖：

- 能力位不静默裁剪、工具面非空；
- A 组 4 条、B 组 7 条、C 组 4 条、信封保护 1 条；
- headless 截图预期失败记 WARN。

它**不**覆盖：真窗口截图、UI 面板操作、MCP/SSE 客户端、游戏进程。那些各有专门套件。

## 6. 真人盲测（包已就绪，结果未伪造）

可执行包在 [`examples/blind-test-kit/`](../examples/blind-test-kit/)：里面有独立的三节点
工程、最小 `rpc.py`、`start-engine.ps1`、`verify.py` 和评分表。参与者只读包内
`README.md` 与 `demo-project/README.md`，不读本仓库 `docs/`。

这一节只写方法，不写结果。需要一位**没读过本仓库**的参与者：

1. 只给 `README.md` 与 `examples/demo-project/README.md`，不给 `docs/09`、不给本文；
2. 记录：找到引擎路径的时间、起引擎失败次数、第一次看到 `scene.tree.get` 回包的时间；
3. 观察卡点：是"不知道 exe 在哪"、"不知道要 `--agent-write`"、还是"看不懂回包"；
4. 把卡点回填到本文 §4 或 demo README，而不是加一段"更详细的介绍"。

`verify.py` 按 `session.jsonl`（请求/回包）+ 当前场景独立判 A/B/C，不采信参与者自述。
当前状态：**未执行真人盲测**。包已能独立起引擎、跑三条任务并自动判分（用模拟 transcript
做过端到端自测），但自动回放不能证明"陌生人能独立跑通"；后者需要外部参与者，由用户安排。
没有真实参与者时，任何"盲测通过"的写法都是伪造。

