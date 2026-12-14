# 306 · Agent 探针套件审查（2026-12-14）

只读审查。对象是 `modules/agent/tests/` 下的 251 个探针与 102 个 fixture，范围不含上游 Godot 自带测试。方法：静态扫全量源码 → 查 CI 与工具入口 → 抽 6 个探针实跑 → 查真实存储残留。没有改动任何被测代码。

## 现状基线

抽跑结果（exe = `bin\godot.windows.editor.x86_64.console.exe`）：

| 探针 | 退出码 | 结果 |
| --- | --- | --- |
| `c6_game` | 0 | 3/3，41/88/105 三层嵌套 |
| `g168_tool_gaps` | 0 | 66 项全过 |
| `g303_editor_visibility` | 0 | 过 |
| `g312_backend_visible` | 0 | 过 |
| `g161_game_team` | 0 | 过（`G161_RESULT=PASS`） |
| `g400_agent_kernel` | **1** | 1 项失败：`fork_chat_count 100` |
| `g0_smoke` | **1** | 1 项失败：`1 MB patch p50 exceeds 30 ms` |
| `g103_tools` | **2** | `unrecognized arguments: --exe`，一个用例都没跑 |

结论口径：**这套探针里既有可靠的，也有已经红了的；而当前没有任何机制能告诉你哪些是红的。**

## 发现

### P1-1 没有聚合入口，CI 也不跑探针

- 位置：`modules/agent/tests/`（251 个 `.py`、47,774 行）、`.github/workflows/`、`tools/check.py`。
- 事实：`tests/run_all.py`、`tools/run-tests.py` 都不存在；9 个 workflow 里没有任何一处引用 `modules/agent` 或 `tests/`；`tools/check.py` 的 7 步全是静态检查（layout / tool contracts / team scopes / playbooks / bundled skills / role skills / python syntax）。
- 影响：探针只能靠人记得跑、靠人读输出。这正是 `c6` 的 23/42/53 与 `g168` 的 10/24/50 能漂几个月的机制——不是没人写过断言，是没人运行过它们。
- 证据：目录清单；`Select-String -Path .github/workflows/*.yml -Pattern 'modules/agent|tests/'` 零命中。

### P1-2 套件当前实际是红的（抽样 6 个，3 个不绿）

- `g400_agent_kernel`：`G400_FAIL=fork_chat_count 100`、`G400_FAILURES=1`、进程 exit 2。
- `g0_smoke`：`G0 FAIL: 1 MB patch p50 exceeds 30 ms`。
- `g103_tools`：`unittest.main()` 直接吃掉未知参数，`--exe` 让 argparse 报错并 exit 2，**零用例执行**——如果将来加的 runner 统一传 `--exe`，这个探针会永远"绿"或永远"红"，取决于它怎么处理退出码。
- 影响：任何"跑过测试了"的口头结论都不成立。抽样比例 50% 红，说明这不是边缘个例。

### P1-3 探针不隔离，直接写在真实用户目录里

- 事实：探针以 `--editor --path <临时工程>` 启动引擎，用户数据目录由工程名决定，落在 `%APPDATA%\Godot\app_userdata\`。该目录现在有 100+ 个探针专用目录（`Agent G1 Fixture`、`G168 Tool Gaps`、`G310 Shot` …），`agent_chats*.json` 共 **2655** 份；`Null Signal G101 Test g101-game-*` 残留 11 份（每个都是 `mkdtemp` 名字，说明临时工程被删了、用户目录没删）。
- 两处 chat 存储已经顶到 `chat_store.cpp` 的 `kMaxChats = 100`（`G314 Ecology`、`g73-chat`）。
- 与 P1-2 的关联：`g400` 的 `fork_chat_count` 断言是 `chats_after.size() == chats_before.size() + 1`，而 chat 存储有条数上限；一旦这个 phase 用到的存储已满，**无论产品对不对，这条断言必红**。
- 缺的证据：还没确认 g400 那次 100 是"该 phase 自己累积"还是"外部残留"。两种成因指向同一个修法（隔离），不影响定级。
- 影响：探针会随机器历史变成红/绿，同一份代码在不同机器上结论不同；同时它们在你真实使用的数据目录里留垃圾。

### P1-4 19 个工具从没被任何探针碰过

从 `specs/tools/*.toml` 取出全部 173 个工具名，在 `tests/**/*.py` 全文里检索，**零命中**的有：

```
agent.cancel              git.restore               goal.start
goal.end                  market.install            market.list
market.search             market.uninstall          playbook.list
schedule.add              schedule.due              schedule.list
schedule.mark_run         schedule.pause            schedule.remove
schedule.run_now          engine.expression         engine.static
font.variant
```

按风险排：`agent.cancel`（取消/中断路径，最容易在重构中悄悄坏掉）、`git.restore`（破坏性写入，权限与审批链必须验证）、`schedule.*` 七个（定时任务，涉及时间计算与持久化）、`market.*` 五个（外部安装，涉及下载与校验）。
口径说明：这里只证明"名字没出现过"，不等于这些工具完全没被间接覆盖；但连名字都没有的，必然是没被直接验收的。

### P2-1 探针的 CLI 契约不统一

- 100 个探针把 `D:\godot-master\godot-master\bin\...` 写死成 DEFAULT_EXE，换机器、换路径就得改代码。
- 82 个自己拼 `subprocess.run`，只有 4 个（`g166`/`g179`/`g188`/`g211`）用共享的 `harness.py`。
- `g103_tools` 是 `unittest.main()`，不接受 `--exe`，与其他探针的调用方式不兼容。
- 影响：这正是"写不出一个统一 runner"的直接原因——25 种调用姿势，没法用一条命令覆盖。

### P2-2 `c6_game` 单跑时跳过关键检查（本轮自己引入的洞）

- 位置：`tests/c6_game.py:148`。
- 事实：`check_tiers()` 只在 `len(seen) == len(CASES)` 时执行。用 `--case read_only` 迭代时，嵌套关系（`read_only ⊆ write ⊆ danger`）根本不检查，仍然打印 `C6_SUMMARY=1/1` 并 exit 0。
- 另有死代码：`:82` 的 `if "--editor" in cmd` 在 `cmd` 刚构造完、必然不含 `--editor` 时恒假；`:173` 的 `write - read_only - danger` 在前一行已断言 `write <= danger` 后恒为空集。
- 影响：日常迭代最常用的单跑模式，恰好跳过了这条探针存在的理由。

### P2-3 绝对阈值型断言不可复核

- `g0_smoke`：`1 MB patch p50 exceeds 30 ms`。没有基线口径（哪台机器、什么负载、几次采样、是否含首次 JIT/文件缓存）。
- 按"性能"取证据的要求，这类断言要么固定口径两次数对比，要么降级为观察项；否则它只能在作者那台机器当时绿。

### P2-4 `g400` 每轮刷 40+ 条 JSON 解析错误，却仍可能判 PASS

- 现象：`ERROR: Parse JSON failed. Error at line 2: Expected 'EOF'`（`core/io/json.cpp:601`）在 kernel phase 反复出现，其余检查照常 PASS。
- 这是假绿清单里的第 8 条："结果对，但日志里有未处理异常"。要么是 mock 侧塞了多行 JSON，要么是产品侧把多行文本当单个 JSON 解析——两者后果不同，必须分清。
- 缺的证据：尚未定位到具体调用点（候选：`llm_protocol.cpp:264` 的工具参数解析、`agent_host.cpp:1634`）。

## 已排除的怀疑（不是问题，避免下轮重复怀疑）

- `g161_game_team`、`g167_team_writes`、`g168_tool_gaps` 虽然 `main()` 返回 0，但内部靠 `raise RuntimeError` 表达失败，退出码会变成 1。不是"只打印不失败"。
- 本轮改写的 `c6` 与 `g168` 断言不是"放宽到能过"：`c6` 从"等于固定数"改成"三层严格包含 + 每层真的新增 + 高危工具只在对应层"，比原断言更严；`g168` 从"等于旧数字"改成"shared ⊆ allow、tool_count == allow_count > shared_count"，仍会拦住政策表错位。

## 已实施（P1-1 / P1-3 / P2-1 / P2-2 / P2-3 部分）

**runner**：新增 `tests/run_all.py`。它不靠注册表——每个探针先被问一次 `--help`，探针自己声明了 `--exe` 才传，所以 `g103_tools` 这类 unittest 入口不会再被参数打死（该文件也补了接受并忽略 `--exe`）。

```
python tests/run_all.py                       # 全量，-j 默认 min(8, CPU)
python tests/run_all.py --filter '^g4'        # 按名字正则
python tests/run_all.py --shard 1/4           # 分片，CI 可以并行
python tests/run_all.py --fast                # 便宜档：有 timings.json 时按实测时长，否则退化为"不启动引擎"
python tests/run_all.py --no-isolate          # 复现"共享用户目录"下的行为
```

输出 `RUN_PASS=` / `RUN_FAIL=名字 code=.. :: 第一条错误`，末尾 `RUN_SUMMARY=<通过>/<总数> failed=<n>` 与按名排序的红名单，`--report` 出 JSON，`--record-timings` 写 `tests/timings.json` 供 `--fast` 用。

**隔离**：runner 默认给每个探针一份临时 `APPDATA` / `LOCALAPPDATA` / `XDG_*`，跑完删掉。实测一轮 `c6_game` + `g168_tool_gaps` 前后，真实 `app_userdata` 目录数 149 → 149，没有新增。`g400_agent_kernel` 在隔离下从"必红"变为 `RUN_PASS`（100 s）。

**c6 单跑**：`--case` 少于三个时打印 `C6_TIERS=unchecked partial=n/3`，默认 exit 1，只有显式 `--allow-partial` 才接受；顺带删掉 `if "--editor" in cmd` 与恒空的 `write - read_only - danger` 两处死代码。实测：`--case read_only` → `C6_SUMMARY=0/1` exit 1；加 `--allow-partial` → `1/1` exit 0；全量仍 `3/3`。

**g400 fork**：断言改成 cap 语义（`chats_before >= 100` 时期望 100，否则 `+1`），并新增 `fork_chat_listed` 确认新 chat 真的进了列表。此前它是"存储满了就永远红"，与产品对错无关。

**g0 p50**：阈值改为 `G0_PATCH_P50_CAP_MS`（默认 30），失败文案里同时给出实测值、上限和"受机器负载影响"的说明，红的时候能复核是什么口径。

## 仍待处理

- **全量基线没跑完**：第一次全量扫描在 250 个探针里跑到 136 个时被叫停（并发太高，机器受不了），其中 84 过 / 52 红。抽验两个红项（`g148_team_policy`、`g145_llm_cache`）在共享目录下同样红，**是真红不是隔离副作用**；`g148` 的失败项是 `default_session_denied` 现在返回 `confirmation_required`——审批语义早就变了，探针还在按旧语义断言。
- runner 的 `-j` 默认已改成 1：每个探针都是一个完整的编辑器进程，并发 6 个会把正在用的机器拖死。要并行请显式 `-j 2`。
- `app_userdata` 下的历史残骸（11 个 `Null Signal G101 Test g101-game-*` 等）没删——删除属于不可逆操作，要单独确认。
- P1-4 的 19 个工具仍未覆盖。
- `g400` 的 40+ 条 `Parse JSON failed` 噪音未定位。
- CI 还没有 job 跑这个 runner（需要先有可用的构建产物）。

## 建议的修复顺序

1. **先能看见**：写 `tests/run_all.py`（`--exe`、`--filter`、`-j`、`--fast`），统一按探针自报的 `*_RESULT=PASS` / `*_FAILURES=0` / `*_PASS=<name>` 判定，聚合退出码，输出一份"红名单"。这是后面所有工作的前提。
2. **再能重复**：runner 里给子进程注入临时 `APPDATA`，把用户数据隔离到临时目录；同时清掉 `app_userdata` 下的探针残骸（删除属于不可逆操作，需单独确认）。
3. **补盲区**：按 P1-4 的顺序补探针，先 `agent.cancel`，再 `git.restore` 与 `schedule.*`。
4. **收口假绿**：`c6 --case` 单跑时打印"tiers unchecked"并让退出码标记为 partial；`g103` 接受并忽略 `--exe`；`g400` 的 fork 断言改成 cap 语义（`min(before+1, kMaxChats)`）；`g0_smoke` 的 p50 阈值补口径或降级为观察。
5. **查清 JSON 噪音**：分清 mock 与产品两条路径，产品侧吞异常要修。

## 盲点

- 只实跑了 6 个探针，其余 245 个的真实红绿未知；结论里的"红"只覆盖抽到的三个。
- 未评估探针的**运行时长**分布，`--fast` 档怎么切分缺数据。
- 未评估 fixture 与真实工程的差异（例如 fixture 是否绕过了某些真实入口）。
- 覆盖度用"工具名是否出现"近似，未做调用链级别的覆盖分析。