# 单仓库接入说明

从 2026-12-10 起，这个引擎树就是 Godot + Agent 的唯一产品仓库，不再依赖 `E:\GitHub\我的项目\godot-agent-v2-wt` 的 junction。

## 放在哪

```text
modules/agent/                     # 模块本体 + 研发资产，全部在这里
├─ config.py  SCsub  register_types.*  agent_host.*  register_tools.*
├─ core/ workspace/ scene/ animation/ audio/ material/ logs/
├─ engine/ tilemap/ resource/ project/ asset/ world/ theme/ visual/
├─ localization/ debug/ runtime/ llm/ external/ ui/
├─ tests/                          # C++ 单测 + Python 驱动 + fixtures
├─ specs/  tools/  benchmarks/  docs/  qa/  patches/
├─ README.md  AGENTS.md  HANDOFF.md  PATCHES.md  VERSION
```

`modules/agent` 是 Godot 模块系统唯一认的位置：`modules/SCsub` 会自动遍历 `modules/*/config.py`，生成 `MODULE_AGENT_ENABLED`、`initialize_agent_module()` 和 `module_agent_enabled` 开关。放到 `addons/`、`editor/plugins/` 或顶层目录都不会被编译进引擎。

## 构建

```powershell
cd D:\godot-master\godot-master
.\build.ps1              # 正式编辑器
.\build.ps1 -Tests       # tests=yes，随后跑 --test-case="*[Agent]*"
```

## 验证

```powershell
.\verify.ps1             # check.py + G1 83 项 + G7 外部桥
.\verify.ps1 -Full       # 追加 G6 Workbench
```

## 迁移时改了什么

- `modules/agent` 由 junction 改为真实目录，170 个 C++ 文件、3.4 MB。
- 移除 `modules/agenthost`（v1）junction，构建不再需要 `module_agenthost_enabled=no`。
- `specs/tools/tests/benchmarks/docs/qa/patches` 收进 `modules/agent`；174 个 Python 测试的 `ROOT = parents[1]` 正好指向 `modules/agent`，测试路径不用改。
- 已改路径的 3 个工具：`tools/gen-tool-specs.py`、`tools/check-team-scopes.py`、`tools/check.py` 的布局门。
- 14 个引擎补丁已落地，清单见 `PATCHES.md`；`g193` 被 `g194` 取代。

## 还没迁的

- `tools/package.py`、`tools/installer.py` 仍按旧双仓布局找 `engine/modules/agent`，打包前需要改一版。
- `editor/` 下还留着 11 个 `.bak` 手工备份，可清理。
- `AGENTS.md`、`HANDOFF.md` 里的 E: 路径是历史记录，不再作为实际路径使用。

## 规则

- 引擎改动只允许落在 `modules/agent/**` 和 `PATCHES.md` 记录的补丁文件里，不再散改 `editor/`。
- `E:\GitHub\我的项目\godot-agent-v2-wt` 冻结为历史来源，不再从那里同步。
