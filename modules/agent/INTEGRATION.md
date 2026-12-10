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
├─ README.md  AGENTS.md  HANDOFF.md  PATCHES.md  VERSION  I18N.md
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
.\verify.ps1             # check.py + i18n_audit + G1 83 项 + G7 外部桥
.\verify.ps1 -Full       # 追加 G6 Workbench
```

## 迁移时改了什么

- `modules/agent` 由 junction 改为真实目录，171 个 C++ 文件、3.4 MB。
- 移除 `modules/agenthost`（v1）junction，构建不再需要 `module_agenthost_enabled=no`。
- `specs/tools/tests/benchmarks/docs/qa/patches` 收进 `modules/agent`；174 个 Python 测试的 `ROOT = parents[1]` 正好指向 `modules/agent`，测试路径不用改。
- 已改路径的 3 个工具：`tools/gen-tool-specs.py`、`tools/check-team-scopes.py`、`tools/check.py` 的布局门。
- 15 个引擎补丁已落地，清单见 `PATCHES.md`；`g193` 被 `g194` 取代。`g197` 把 Agent 的全部用户可见词条写进 `zh_Hans.po`（1,800 条静态 `TTR` / 0 条中文 UI 字面量 / 覆盖率 100.0%）。

## Git 路线

仓库已经 `git init`，基线是 `main` 上的 `8d834b38`，tag 为
`baseline-4.8-beta-agent-v2`。不再跟 Godot 上游合并；以后手动升级按
仓库根目录 `BRANCHING.md` 的“供应商导入”流程走。

## 打包

单仓库后，两个脚本的职责分开：

```powershell
cd D:\godot-master\godot-master\modules\agent

# 便携编辑器：exe + 文档 + G78R 发布测试 + install/uninstall，不含模块源码
python tools\installer.py --check
python tools\installer.py --out dist\godot-agent-v2-setup.zip

# 源码快照：modules/agent/ + specs/tools/tests/benchmarks/docs，不含 docs/evidence
python tools\package.py --check
python tools\package.py --out dist\godot-agent-v2-source.zip
```

`installer.py` 的包根是 `godot-agent-v2/`，里面是 `bin/`、`docs/`、`tests/`、
`benchmarks/`、`install.ps1`、`uninstall.ps1`、`manifest.json`。`package.py` 的
包根也是 `godot-agent-v2/`，但内容在 `modules/agent/` 下，是给引擎树用的源码
快照。两者都不再引用 `engine/modules/agent` 或 `.github/workflows/ci.yml`。

## 翻译

编辑器 UI 文案走 Godot 标准链路：英文 msgid + `TTR()` +
`editor/translations/editor/zh_Hans.po`。用户可见 UI、团队报告、角色目录、
验收反馈和工具提示已完成迁移，当前静态 `TTR` 1,800 处、中文 UI 字面量 0 条、
覆盖率 100.0%。模型侧系统提示与工作方法不进入编辑器 PO，统一用
`core/agent_prompt.h` 的 `agent_prompt(zh, en)` 双语对，按界面语言选择。
详细规范、覆盖率和迁移顺序见 `I18N.md`。

```powershell
python tools\i18n_audit.py --report
python tools\i18n_audit.py --check
```

## 还没迁的

- `editor/` 下还留着 11 个 `.bak` 手工备份，可清理。
- `AGENTS.md`、`HANDOFF.md` 里的 E: 路径是历史记录，不再作为实际路径使用。
- 翻译已收口：`editor/` 下没有待迁的中文 UI 文案；模型侧提示已改为
  `agent_prompt(zh, en)` 双语对，不再留在 `String::utf8("中文")` 形态，
  也不要改成 `TTR`。

## 规则

- 引擎改动只允许落在 `modules/agent/**` 和 `PATCHES.md` 记录的补丁文件里，不再散改 `editor/`。
- 编辑器 UI 新文案必须用英文 msgid + `TTR()`，并补 `editor/translations/editor/zh_Hans.po`；不要新增中文 `String::utf8` UI 文案。
- `E:\GitHub\我的项目\godot-agent-v2-wt` 冻结为历史来源，不再从那里同步。
