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
