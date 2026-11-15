<!--
dir
purpose: 端到端：真起引擎、真说话、真改场景再撤销
owner: root
layer: 5
depends: [engine, control-plane]
forbidden: []
-->
# tests/integration/ — 端到端测试

真起一个引擎进程，真连 WebSocket，真调工具。这一层是**唯一**能证明"agent 真的能操作引擎"的东西；
单测证明的是"逻辑对"，不是"能跑"。

## 文件

| 文件 | 作用 |
|---|---|
| `ws_client.py` | 最小 WebSocket 客户端（RFC 6455，纯标准库）+ JSON-RPC 2.0 封装 + 契约型假服务端 `FakeServer`。 |
| `test_m1.py` | M1 契约断言。一套断言**两种跑法**：真引擎 / `--self-test` 连假服务端。 |
| `run_engine.py` | 预检（清残留 + 端口 + 文件锁）→ 起引擎 → 等端口 → 跑测试 → 收尸（杀整棵进程树并轮询确认）。 |
| `run_all.py` | 总入口：先跑便宜的自测，再跑贵的引擎测试。 |
| `README.md` | 本文件。 |

## 怎么跑

```powershell
# 1. 不需要引擎、不需要编译：同一套断言连假服务端 + 负向对照（唯一的无引擎证据）
python tests\integration\test_m1.py --self-test

# 2. 只做预检：清残留进程、查端口、查 exe 是否被锁（构建前跑这个最安全）
python tests\integration\run_engine.py --check-only

# 3. 真引擎（需要先编出带 agenthost 模块的编辑器）
$env:GODOT_EXE = '<引擎目录>\bin\godot.windows.editor.x86_64.console.exe'
python tests\integration\run_engine.py --port 4141

# 4. 一步到底
python tests\integration\run_all.py --strict
```

**为什么引擎路径要用环境变量/参数传，而不是写死：** 仓库目录规则禁止在
`tests/` 下出现绝对路径 —— 项目目录是可以整体挪走的，写死路径等于埋一个
"换台机器就全废"的地雷。引擎在哪是"这台机器的事实"，用 `--exe` / `GODOT_EXE` /
`GODOT_CONSOLE_EXE` / PATH 传入（查找顺序见 `run_engine.find_exe`）。

**构建期间不要跑真引擎测试。** 引擎进程活着就锁住 `bin\*.exe`，scons 链接会
`拒绝访问`，而且 SCons 会把这个真因掩盖成 `AttributeError: 'list' object has no attribute 'path'`。
构建前先 `run_engine.py --cleanup`。

## 为什么 `--self-test` 跑的是**同一套**断言

如果给假服务端另写一套宽松断言，那套断言会慢慢漂移，最后什么也证明不了。
所以 `run_contract_suite()` 只有一个：真引擎模式证明"引擎对"，`--self-test` 模式
证明"断言本身对"，而且**不需要二进制**——客户端编解码、握手、分片、批量、
契约形状、错误码、`id` 归一化都能在这里验。

再加一层**负向对照**（`NEGATIVE_CONTROL_CASES`）：每台假服务端只开一个故意违约的
缺陷（默认 detail 换 `names`、漏 `tier`、`engine` 少 `string`、`id` 回成 `42.0`、
`depth=9` 静默夹取、未知工具回 `-32601`），然后要求**指定的那条断言确实变红**。
一条永远 PASS 的断言等于没有断言。缺陷必须一个一个单独开：叠在一起会互相遮盖
（"默认档回 names"一打开，逐项字段断言根本不会被执行）。

## M1 断言（按冻结契约 + M1 验收裁决，不按当前实现）

1. **握手 + `agent.hello`**：`session_id` 非空；`engine.string` 是非空版本串；
   `mode == "editor"`；`capabilities` 含 `scene.read` 与 `engine.read`；`tool_count == 4`；
   `tools_etag` 非空；`limits` 含 `max_batch_size`/`max_frame_bytes`/`max_request_timeout_ms`。
   `engine` 是 `Engine::get_version_info()` 的**原样透传**（`major/minor/patch/hex/status/
   build/hash/timestamp/string`），**没有** `version` 别名——不加别名是刻意的，
   免得出现第二个"版本号真相源"。
2. **`tools.list` 三档 + etag**：
   - 默认档 = `params`：`tools` 是对象数组，每项含 `name/summary/capability/tier`
     （`tier ∈ {T1,T2,T3}`）与 `params`（每项含 `name/type/required/description`）；
     `count == len(tools)`。
   - `names`：字符串数组。
   - `schema`：与 `params` 同形，**不夹带** `schema` 字段（懒加载档）。
   - 带上次 `etag` 再请求 → `{"unchanged": true}`，且**没有** `tools`/`count`。
3. **可见工具恰好 4 个**（只读双能力位）：`scene.tree.get`、`scene.node.get`、
   `scene.node.find`（前三个要 `scene.read`）、`engine.classdb.describe`（要 `engine.read`）。
   不申请 `engine.read` 就看不到最后一个——这是能力位过滤，不是 bug。
4. **params 的可选字段**（契约补丁）：`values` 只出现在 enum 参数（`engine.classdb.describe.detail`
   → 5 个值）；`clamp` 只出现在"超上限夹取"的参数（当前只有 `scene.tree.get.limit`，值为 `true`）；
   `scene.tree.get.depth` **不该**有 `clamp`；缺省字段**不出现**（不许 `"clamp": false`、`"values": null`）。
5. **`scene.tree.get`**：`depth=2` 恰好 6 个节点（`Main/Box/Cam/Group/ChildA/ChildB`，不含 `Deep`）、
   `truncated == false`、`total_matched == 6`、`root_path` 非空；
   `limit=2` → 2 个节点 + `truncated == true` + `total_matched` 仍是 6；
   `limit=999999` 不报错（唯一夹取例外）但 `truncated == true`（夹取相对请求意图就是截断）。
   注意 `tools.call` 的外壳是 `{ok, result, undo_seq, ms, dry_run}`，工具输出在 `result.result` 里。
6. **错误路径**：工具名猜错 / 能力位不足 → `-32005 tool_not_visible`；**只有**"JSON-RPC
   方法不存在"才是 `-32601 method_not_found`（两条成对断言，错误码不能混用：不区分
   "不存在"与"不可见"是有意的，免得把工具清单泄露给没能力的会话）。`depth=9`（上限 8）
   → `-32602` 且**不夹取**；`depth=-1` → `-32602`；`detail` 取值非法 → `-32602`；
   未握手直接调 `tools.list` → `-32003` 且服务端按 `reply_then_close` 断开。
7. **数字归一化**：请求带 `"id": 42`，回包 `id` 必须是 INT `42`，
   且**原始 JSON 文本**里是 `42` 而不是 `42.0`（`json.loads` 之后 `42 == 42.0` 为真，
   只有看原文才能区分）。
8. 收尾 `agent.bye` → `{closed: true}`。

## 进程收尸：为什么不是 `terminate()`

`.console.exe` 只是个 300KB 的包装器，它**再派生**真正干活的
`godot.windows.editor.x86_64.exe`。只 kill 包装进程 PID，子进程会活下来：

- 继续占着 4141 → 下一次测试连到**旧二进制**，结论完全错
  （症状：`ERROR: agenthost: cannot listen on 127.0.0.1:4141 (error 22).`）；
- 锁住 `bin\*.exe` → 下一次 scons 链接失败，并引发上面那个误导性 `AttributeError`。

所以收尸逻辑是：

1. `taskkill /PID <pid> /T /F`（`/T` 杀整棵进程树）；
2. **轮询**到目标 PID 与"属于本测试项目"的 godot 进程都消失（不固定 sleep 赌）；
3. 验证端口归还（能 bind，且 `netstat` 没有 LISTENING）；
4. 用 `CreateFileW(dwShareMode=0)` 独占打开 `bin\*.exe`，能打开 = 没人锁着；
   并且**先自检检测器**（自己占住文件，检测器必须报"被占用"），避免它永远返回"没锁"。

启动前同样做一遍：清残留 godot 进程 → 端口被占则打印占用 PID + 命令行并**直接报错退出**
（不盲等 25s 超时）→ 检查 exe 没被锁。

## 真引擎模式的当前状态

已用真实二进制验证通过的：`mode == "editor"`、`capabilities` 双能力位、
`tools.list` 默认档出对象且含 `tier`/参数 `description`、etag 短路、`tool_count == len(tools)`、
`depth=9 → -32602`、`id=42 → 42`（JSON 原文就是 `42`）、`agent.bye`、
`scene.tree.get depth=2` 六节点与 `truncated/total_matched/root_path`、`limit` 夹取、
未握手 `-32003`、`values`/`clamp` 两个可选字段。

**四条判据在 M1 验收时被修订过**（不是放宽断言，是原来写错了判据）：

| 条目 | 原判据（错） | 现判据 | 理由 |
|---|---|---|---|
| 版本串 | `hello.engine.version` | `hello.engine.string` | `engine` 是 `Engine::get_version_info()` 原样透传；加 `version` 别名会制造第二个版本号真相源 |
| 可见工具数 | 3 个 | **4 个** | `scene.node.find` 已落地且有 `specs/tools/scene.toml` 规范；不该为凑 3 去改实现 |
| 未知工具 | `-32601` | `-32005 tool_not_visible` | `tools.call` 的 `name` 是工具名不是 RPC 方法名；`-32601` 只给"方法不存在"。不区分"不存在/不可见"是刻意的，免得泄露工具清单 |
| `detail="names"` 工具名集合 | 3 个 | 4 个 | 同上 |

这些修订**已验证**：真引擎跑过全量 M1 后只剩这 4 类判据差异，改成上面判据后本地
`--self-test` 全绿；真引擎复验由构建方在重编后统一跑。

## 硬约束

- **不引第三方依赖。** 一个测试工具如果需要先 `pip install` 三个包，它就不会被跑。
- **不许为了让测试变绿而放宽断言。** 断言是按 `specs/` 与冻结契约写的，不是按引擎当前行为写的。
  引擎行为与规范不一致时，要么改引擎，要么改规范（并留下理由），不许改测试。
- **断言失败必须给"期望 vs 实际"**，不许只打印一个 `False`。
- **测试不要求用户先打开某个项目**：自己拉 `../fixtures/`，并把 `main.tscn` 作为位置参数
  传给编辑器——编辑器只在收到 scene 位置参数时才 `open_scene`，否则
  `scene.tree.get` 的根会退回窗口根节点，拿不到 fixtures 里那棵树。
- **不留孤儿进程。** `run_engine.py` 在 `finally` 里收尸；引擎日志默认只保留尾部 40 行。