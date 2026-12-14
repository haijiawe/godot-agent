# tests 目录规则

`tests/` 是**直接可执行的测试入口面**，不是按功能再套一层包的源码树。

## 1. 为什么保持平铺

测试命令就是文件名，例如 `python tests/g166_workbench_layout.py`。平铺让
`AGENTS.md`、`docs/`、历史提交和 CI 里的命令保持稳定；按 UI/工具/引擎再分目录会让
上百条命令同时失效，收益只有“看起来整齐”。

## 2. 命名

- 里程碑测试：`gMMM_<slug>.py`，例如 `g166_workbench_layout.py`。
- 同里程碑的字母子阶段：`gMMM<letter>_<slug>.py`，例如 `g3b_smoke.py`。
- 发布/特殊入口：`g78r_release.py`、`c6_game.py`、`real_model_e2e.py`。
- 共享基座：`harness.py`；不要再新增第二套同名 harness。
- 夹具：`tests/fixtures/gMMM-<slug>/`，一个里程碑一个工程目录；需要 TLS/导出等
  变体时用 `gMMM-<variant>/`。

## 3. 禁止

- 不在 `tests/` 根新增 `utils/`、`helpers/`、`misc/` 这类含糊目录。
- 不把测试输出写进 `tests/`；临时产物写 `%TEMP%`，要留证据的写
  `docs/evidence/gMMM/`。
- 不把 `qa/` 的配置或产物混进 `tests/`；两者职责不同。

## 4. 检查

`python tools/check.py` 会检查根目录 Python 文件名和 fixtures 目录名；新增测试如果
确实需要例外，先在本文档登记，再改检查器。

## 5. 跑法与两种“没跑”

聚合入口是 `tests/run_all.py`，默认单进程、默认隔离用户目录：

```
python tests/run_all.py -j 1 --timeout 180
python tests/run_all.py --filter g157 --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe
```

- `-j` 默认 1。每个探针都是一整个引擎进程，并发会抢 CPU 和显卡，也会让日志难以归因。
- `--exe` 传相对路径也可以，runner 会先解析成绝对路径（否则隔离环境里换 cwd 会报
  `FileNotFoundError`）。
- 隔离开启时会重写 `APPDATA` / `LOCALAPPDATA` / `XDG_*` 到临时目录。**直接
  `python tests/gXXX.py` 不隔离**，会读到真实用户配置（比如已经配好的模型），
  于是“没配模型就该失败”这类断言会在本机误红。要判绿判红，走 runner。

环境不满足的探针不该判红，也不该装绿。约定两个标记：

| 标记 | 含义 | runner 记法 |
|---|---|---|
| `PROBE_SKIP=<why>` + 退出码 0 | 这台机器上根本验证不了（无模型、无窗口） | 单列 `SKIPPED`，`RUN_SUMMARY` 里算 `skipped=`，不算 pass |
| `SKIP <check>` 或插件里的 `G168_SKIP=` | 单个断言跳过，其余照跑 | 随探针结果输出，不改计数 |

已经按此改造的：`g236_playtest_model` / `g236_real_image` / `g236_real_media`（未配
模型）、`g303_editor_visibility`（无头没有帧缓冲）、`g168_chat_context` 的截图断言
（无头跳、有窗口照跑）。

## 6. 断言不要写死工具面

工具面每个里程碑都在长（39 → 173 个工具、23 → 25 个岗位），写死数量或名单的断言会
在功能没坏的情况下变红，然后被当成“反正早红了”。写断言时用下面这些结构关系：

- 集合自洽：`reported_count == 列表.size()`、名字唯一且非空。
- 分层包含：`read ⊆ write ⊆ danger`，跨层的计数用严格小于/等于表达。
- 跨来源一致：`list_tools_for_session()` 与 `snapshot.tools` 必须同集合。
- 相对策略文件：`mode.role_count == team_policy().roles.size()`。
- 名单关系用包含，不用相等；确实要“某工具必须存在”就逐个点名（`scene.mutate` 等）。
