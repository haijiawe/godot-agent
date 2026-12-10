# G155 引擎研发角色包与受控构建闭环

> 目标：让 Agent 不只“在游戏项目里生产内容”，也能像引擎工程师一样工作：读 C++ / 模块源码、改实现、跑受控构建与测试、读日志和退出码，再按结果继续修。角色仍然只负责工具可见性与执行许可，不是多开 LLM 进程。

## 1. 为什么单独做 `godot-engine-team`

G154 的 `godot-team` 面向游戏生产：场景、脚本、资源、UI、QA。它的角色里没有 `engine.build`，也没有 `engine-core`、`renderer`、`physics`、`patch-docs` 这类引擎研发分工；`script` 虽然能改文件，但不会主动跑编译，也没有“构建/测试输出怎么回读”的契约。

G155 补的是这条缺口：

```text
读引擎源码 / 符号 / 日志
  -> 改 C++ 或模块
  -> 按项目配置启动构建或测试
  -> 轮询状态、读日志尾部和退出码
  -> 失败继续修，成功再跑回归
```

`engine.build` 是配置驱动的受控 runner，不是通用终端。这样既能闭环，又不把“任意 shell”塞进编辑器主线程。

## 2. 九个引擎角色

项目根 `.agent/team_policy.json`：

```json
{
  "version": 1,
  "preset": "godot-engine-team",
  "default_role": "viewer"
}
```

| 角色 | 职能 | 主要可见工具 |
|---|---|---|
| `viewer` | 只读巡检：读源码、符号、日志、ClassDB 与 Git 状态 | `workspace.read/search/symbols/diagnostics`、`engine.classdb`、`logs.*`、`project.query`、`git.status/diff/log`、`editor.open/view` |
| `orchestrator` | 编排：拆任务、派子代理、跑构建/测试并验收，不改源码 | `agent.*`、`task.*`、`engine.build`、`test.run` 加 viewer 只读面 |
| `engine-core` | 引擎核心：改 core/object/scene/servers 与模块 C++，编译并跑回归 | `workspace.*`、`git.*`、`logs.*`、`editor.open/undo/selection/view`、`engine.classdb`、`engine.build`、`test.run`、`project.query`、`resource.query`、`task.*`、`debug.*` |
| `renderer` | 渲染：改渲染后端 / Shader / 视觉参数，用截图和帧分析做视觉回归 | `workspace.*`、`git.*`、`logs.*`、`editor.*`、`engine.classdb`、`engine.build`、`engine.render`、`runtime.capture/wait/profile/stats`、`scene.query`、`resource.query/references`、`test.run`、`task.*` |
| `physics` | 物理：改物理服务器 / 节点行为，做确定性、性能与游戏内回归 | `workspace.*`、`git.*`、`logs.*`、`editor.*`、`engine.classdb`、`engine.build`、`physics.*`、`scene.query`、`runtime.*`、`debug.*`、`test.run`、`task.*` |
| `build` | 构建与测试：按配置起编译/测试进程，读日志和退出码，不改源码 | `engine.build`、`engine.relaunch`、`test.run`、只读检查面、`task.plan/status/verify/cleanup` |
| `module` | 模块与编辑器插件：改模块注册 / 编辑器扩展，处理 EditorSettings 与插件生命周期 | `workspace.*`、`script.*`、`project.*`、`engine.classdb`、`engine.build`、`engine.settings`、`editor.*`、`test.run`、`logs.*`、`git.*`、`resource.query/import_status`、`task.*` |
| `patch-docs` | 补丁与文档：维护 `engine/patches`、同名说明和 ADR，补齐 rebase 依据 | `workspace.read/search/symbols/diagnostics`、`workspace.apply_patch`、`workspace.batch`、`git.status/diff/log`、`project.query`、`logs.query/file`、`editor.open`、`task.*`；**没有 `engine.build`** |
| `admin` | 完整引擎权限：所有工具；仅用于管理员或受信会话 | `*` |

“只读检查面”指 `workspace.read/search/symbols/diagnostics`、`engine.classdb`、`logs.query/file`、`project.query`、`git.status/diff/log`、`editor.open/view`。

角色的 `deny` 仍优先于 `allow`；未列出的工具默认拒绝。角色不是路径沙箱，也不替代能力位、T3 危险档、确认门和 UndoRedo。

## 3. 加载、覆盖与默认角色

- `TeamPolicy::_load_preset` 先识别 `godot-engine-team`，再走原来的 `godot-team` / 未知预设 fail closed。
- 预设角色顺序是 `viewer, orchestrator, engine-core, renderer, physics, build, module, patch-docs, admin`。
- `default_role` 缺省时取合并后第一个角色，所以默认是 `viewer`。
- 本地 `roles` 与预设可同时存在：同名角色整条替换，新角色追加。
- 子代理仍只拿 `.read` 能力位的工具子集；角色只决定“可见集合里还剩哪些”，不会让子代理拿到写工具。

删除了一项历史脏数据：G154 角色包里写了不存在的 `editor.save`，G155 统一清掉并用真实的 `editor.undo` 做断言。G154 重跑仍 PASS。

## 4. `engine.build`：受控构建 / 测试 runner

### 4.1 配置

> 后续扩展见 [263](263-csharp-gdextension-build.md)：`action=detect` 与 `pipeline=dotnet|gdextension` 可以在没有 `.agent/engine.json` 时自动发现并构建 C# / GDExtension 项目；本节描述的是配置型 `build/test` 的原始行为。

项目根 `.agent/engine.json`：

```json
{
  "version": 1,
  "build": {
    "cwd": "D:/godot-master/godot-master",
    "command": [
      "D:/Dev/Python315/python.exe",
      "-c",
      "import sys; from SCons.Script import main; sys.exit(main())",
      "platform=windows",
      "target=editor",
      "accesskit=no",
      "d3d12=no",
      "module_agenthost_enabled=no",
      "-j6"
    ]
  },
  "test": {
    "cwd": ".",
    "command": ["D:/Dev/Python315/python.exe", "-c", "print('TESTS_OK')"]
  }
}
```

约束：

- `version` 必须是 1；
- `build` / `test` 各是一个对象，`command` 必须是 1..64 个字符串，单参数 ≤4096 字符，禁止内嵌双引号与换行；
- `command[0]` 走可执行 allowlist：`python/python3/python.exe/py/py.exe/scons/scons.py/scons.bat/scons.exe/cmd/cmd.exe/sh/bash/powershell/pwsh/ninja/make/cmake/cl/cl.exe/link/msbuild/msbuild.exe`；
- `cwd` 相对项目根解析，必须存在；
- `env` 最多 32 项，key 必须是合法环境变量名，value 拒绝双引号与换行。

### 4.2 动作

一个工具入口 `engine.build`，`action` 五选一：

| action | 作用 |
|---|---|
| `config` | 同时检查 `build` / `test` 两段配置，回 `config_path/cwd/command/command_preview/env_keys/executable`；坏配置逐段回 `error` |
| `start` | 真正创建作业目录并启动子进程；`dry_run=true` 只回 `would_start`，不建目录、不起进程 |
| `status` | 回 `job_id/pid/cwd/command/status/running/exit_code/elapsed_ms/log_tail/log_lines/log_truncated`；`job_id=0` 表示本进程最新作业 |
| `log` | 只读 `build.log` 尾部，`max_lines` 1..300，回 `line_count/truncated/log_path/status` |
| `cancel` | Windows 走 `taskkill /PID <pid> /T /F`，Unix 走 `OS::kill`；回 `cancelled` 与最新状态 |

作业目录固定在 `user://agent_builds/job-<id>`：

```text
job-1/
  run.cmd        # Windows；Unix 为 run.sh
  build.log      # stdout + stderr
  exit.txt       # 子进程退出码
```

`start` 用 `OS::create_process` 启动脱离的子进程，不阻塞编辑器主线程。工具返回后由调用方轮询 `status` / `log`。`status=ok` 只在 `exit.txt` 存在且为 0 时出现；`failed` 是退出码非 0；`exited` 是进程已不在但没有退出码文件（异常中断）。

### 4.3 工具契约

`specs/tools/engine.toml` 里 `engine.build`：

- capability `editor.control`，tier `T3`，editor-only；
- `dry_run=true`，不要求确认门；
- 参数：`action`、`pipeline`（`build|test`）、`job_id`、`max_lines`；
- 复用现有能力位，不新增第 13 个能力位。

工具面从 121 变为 **122 tools / 12 capabilities**。

## 5. 真机上踩到的竞态

第一次 G155 跑出 `G155_FAIL=test_log_marker`：作业 `status=ok`、`exit_code=0`，但 `log` 为空。磁盘上 `build.log` 实际有 14 字节 `G155_TEST_OK`。

根因是 Windows 在子进程退出后仍会短暂锁住重定向日志，旧实现遇到 `FileAccess::open()` 返回空就 `break`，后续重试根本没发生。修法：

- 最多重试 10 次，每次 20 ms；
- 打开失败也继续重试，不再提前退出；
- 读到非空内容才结束。

这条不是测试放宽，而是生产代码修复；修复后 G155 和 headful 截图运行都通过。

## 6. 验收

`tests/g155_engine_team.py` + `tests/fixtures/g155-engine`，headless 真机：

- 角色：9 个角色、默认 viewer、每个角色的可见/隐藏工具、`engine-core + patch-docs` 并集、Workbench 角色选择器；
- UI 契约：`ChatPhase`、`ChatSidebar`、`ChatComposer` 节点在场；
- 构建：`config` 两段、`dry_run` 不建作业、`start` 有 `job_id`、`status=ok`、`exit_code=0`、日志 marker、未截断；
- 取消：长 sleep 命令取消后 `status=cancelled`。

结果：

```text
G155_CHECKS=45
G155_PASS lines=129
G155_FAIL=0
G155_RESULT=PASS
```

回归：G6 PASS；G154 pack 83 / merge 88；G148、G149、G150（17 请求、父 122、子只读 36）全 PASS。`tools/check.py`：122 tools / 12 capabilities / 155 Python 文件；`tools/gen-tool-specs.py --check` 退出 0。

构建：增量 `EXIT=0`，`Time elapsed: 00:00:22.95`；`--quit-after 2` 正常退出码 0（静态作业表在模块反初始化前释放，见 `docs/evidence/g155/exit.txt`）。

## 7. 边界

- 作业表是编辑器进程内 `HashMap`，重启后 job 丢失；日志和退出码文件仍在磁盘。
- 没有并发 job 上限；当前以单项目、单构建为主。
- 非 Windows 的 `/bin/sh` 路径只做了代码分支，未在本机真机验证。
- `engine.build` 不能替代 CI：它只跑项目配置里写死的命令，不解析任意 shell 语法。
- 角色只控制工具可见性和执行许可，不是目录级沙箱；真正的边界仍是能力位、危险档、确认门与 UndoRedo。
