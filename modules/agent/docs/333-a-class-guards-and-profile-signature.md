# 333 — A 类七条收口：缺外部服务的探针改成显式 SKIP，外加一个真 bug（profiler 无名）

全量基线（docs/332）的 31 条红里，A 类七条的成因都不是代码坏了，而是这台机器上没有探针要的外部服务：
真模型中继、真模型 API key、npx 缓存里的官方 MCP server、PATH 里的 git。这一轮把七条全部按"缺什么就说什么"
收口，并且在这一过程中挖出一个真产品 bug：`runtime.stats action=script_start/script_stop` 采样出来的每个函数
都没有名字。

## A 类：缺外部服务就说出来，别装成红

| 探针 | 原来的表现 | 现在的处理 |
| --- | --- | --- |
| `g323_chat_fold` | 编辑器里打字 → 等 `Done`，没有模型端点就一路等到 run_all 的 180s 超时 | `live_endpoint_problem()` 守卫，无端点时 `PROBE_SKIP` |
| `g291_agent_game` | 同上，且自带 `--endpoint` 默认值（`127.0.0.1:3425`），端口不通也照样跑满 900s | main 开头 TCP 探活 `--endpoint`，不通则 `PROBE_SKIP`（`--skip-model` 时不探） |
| `g296_team_game` | 已有探活守卫，但这台机器上 3425 端口真的有人监听，于是它按设计的 40 分钟跑，撞上 180s 超时 | 与 g291 一起进 `run_all.MANUAL_PROBES`：默认扫描不跑，`--manual` 才跑，跳过原因写在汇总里 |
| `g401_mcp_real` | npx 缓存里没有 `@modelcontextprotocol/server-filesystem` → `RuntimeError` | `find_node()` / `find_server_entry()` 抛错改 `PROBE_SKIP`，并把安装命令带在原因里 |
| `g402_mcp_ui` | 同上 | 同上 |
| `real_model_e2e` | 缺 key 打 `REAL_ERROR` 返回 2（红） | 缺 key 打 `PROBE_SKIP` 返回 0；其它参数互斥关系（如 `--vision` 需要 `--headful`）仍是红，因为那是用法错误 |
| `g76_tools` | `git.status: git executable is not available` | 见下（不是跳过，是真的修好了） |

`run_all.py` 里新增的是分层而不是白名单：`MANUAL_PROBES` 是一张"名字 → 跳过原因"表，`--manual` 时整表失效。
被排除的探针照样进 `results`（`code=0`、`skip=<原因>`），所以 `RUN_SUMMARY` 的 `skipped` 里能看见它们，
不会悄悄少两条。

## g76：git 不在 PATH，但引擎支持 GIT_EXECUTABLE

`workspace/git_service.cpp` 早就读 `GIT_EXECUTABLE`，只是没人喂过它：`run_git()` 拿到的空字符串就退化成裸
`git`，而编辑器子进程的 PATH 里没 git，于是工具返回"git executable is not available"。

探针侧新增 `find_git()`（`GIT_EXECUTABLE` → `shutil.which("git")` / `git.exe` → 本机 `D:\Dev\Git\cmd\git.exe`
→ `bin\git.exe`），找到就把路径写进 `os.environ["GIT_EXECUTABLE"]` 再起引擎（子进程继承环境），交给引擎的
git 工具用；探针自己起 `git init/config/commit` 也改用同一个路径，不再写死盘符。一个都找不到时整条
`PROBE_SKIP`，因为这时 `git.*` 五个工具确实无从验证。

## 真 bug：profiler 行没有名字

修好 git 后 g76 剩两条红，其中一条是真 bug：

```
FAIL runtime.stats names the profiled function
  functions: [{"signature": "", "call_count": 28.0, ...}, {"signature": "", ...}]
```

`function_count` 有值、`call_count` 有值、`self_time` 有值，唯独 `signature` 是空串——也就是说
`runtime.stats` 能告诉你"有热点"，但永远说不出热点在哪个函数、哪一行。

根因在 GDScript 编译器：`modules/gdscript/gdscript_compiler.cpp` 只在 `EngineDebugger::is_active()` 时才把
`"<script path>::<line>::<class>.<func>"` 写进 `GDScriptFunction::Profile::signature`，而
`runtime_manager.cpp` 起游戏进程时只传 `--path/--agent-runtime-port/...`，不带 `--remote-debug`，
所以被采样的进程里 debugger 从来没激活过 → 签名一律为空。

修法：把那两处 `if (EngineDebugger::is_active())` 的门去掉（仍然整块在 `#ifdef DEBUG_ENABLED` 里），
签名字符串照原格式生成。对调试器没有行为变化——调试器只对自己收到的 `profiling_get_frame_data` 做
`signature.split("::")` 反查，格式没动。

## 探针侧：一条写死数字的假绿

`tool count is 130` 是上一轮工具数还是 130 时写下的；现在 175 个工具，这条一直是红的，但红得没有意义
（加工具不是回归）。改成下限断言 `tool count is at least 130`，与 `all G76 tools are registered`
那条点名断言配合：具名工具必须全在，总数只看有没有塌。

## 验收

`python tests\g76_tools.py --exe ...` → `RESULT passed=196 failed=0`（含 git 五项、profiler 五项）。
`python tests\run_all.py --filter 'g291_agent_game|g323_chat_fold|g401_mcp_real|g402_mcp_ui|real_model_e2e' -j 1 --timeout 300`
→ `RUN_SUMMARY=0/5 failed=0 skipped=5`，五条原因分别是手动长跑（g291）、无编辑器设置里的模型端点（g323）、
npx 缓存缺官方 server（g401/g402）、缺 API key（real_model_e2e）。
`python tools\check.py` → `checks: OK`（173 工具 / 25 岗 / 13 playbook / 49 skill / 278 py）。