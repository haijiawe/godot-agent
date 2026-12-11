# Git 路线

这个仓库从 2026-12-10 起是**独立产品线**：Godot + Agent v2 单仓库。
不再把 `E:\GitHub\我的项目\godot-agent-v2-wt` 当作上游，也不做双仓库同步。

> 2026-12-11：已按差异同步到 Godot `4.8-stable`，提交 `c2ace0e6`。
> 本地 hook、历史补丁和未同步项见根目录 `LOCAL_PATCHES.md`；主题移植包在
> `..\theme-port\`，升级时作为 overlay 使用。

## 基线

```text
branch: main
commit: 8d834b38  baseline: Godot 4.8 beta + agent v2 single-repo
tag:    baseline-4.8-beta-agent-v2
```

`main` 是产品基线，不是 Godot 官方 `master`。第一次提交包含 16,728 个文件，
`bin/`、`.sconsign*.dblite`、`*.log`、`__pycache__`、`*.obj` 由 Godot 自带
`.gitignore` 排除；`modules/agent/tests/fixtures` 和 `modules/agent/docs/evidence`
保留在仓库里（测试和验收需要），所以仓库体积比纯源码大。

## 分支约定

| 分支 | 用途 |
| --- | --- |
| `main` | 可构建的产品基线；不直接堆实验代码 |
| `feature/<topic>` | 单个功能/修复，从 `main` 切出，合回 `main` |
| `release/4.8` | 需要长期维护 4.8 产品线时再建；从对应 tag 切出 |
| `vendor/upstream-<version>` | 可选：手工导入新版 Godot 源码时用，禁止直接 merge 进 `main` |

当前只有 `main`；需要并行开发时：

```powershell
git switch -c feature/agent-i18n
```

## 上游 Godot 升级

跟随 `stable` tag 做差异同步，不做 `git merge upstream/master`：

1. 新开 `vendor/upstream-4.9`，导入官方源码；
2. 按根目录 `LOCAL_PATCHES.md` 的 hook 清单和历史补丁状态逐条合并；
3. 把 `modules/agent` 作为整体目录覆盖/对比，不拆散模块；
4. 主题用 `..\theme-port\` 的 overlay，不把旧 `editor_node.cpp` 整文件复制过去；
5. 跑 `build.ps1`、`verify.ps1`、`verify.ps1 -Full`、G166/G157/G161；
6. 通过后把 `vendor/upstream-4.9` 的差异 cherry-pick/合并到 `main`，并更新
   `modules/agent/VERSION`、`LOCAL_PATCHES.md` 和 `PATCHES.md`。

不要在 `main` 上直接改 `editor/`、`core/`、`modules/mbedtls/` 等上游文件；
所有引擎侧改动必须能对应到 `PATCHES.md` 的一条补丁。

## 提交约定

- 一个提交只做一件事：模块功能、补丁重放、翻译、打包分开。
- 提交信息用 `area: summary`，例如：
  - `agent: add i18n audit and migrate dock shell`
  - `packaging: rewrite installer for single-repo layout`
  - `patches: replay g194 translation fallback`
- 改完至少跑：
  - `python modules/agent/tools/check.py`
  - `.\build.ps1 -Jobs 12`
  - `.\verify.ps1`（涉及 UI/宿主时再加 `-Full`）
- 翻译改动额外跑 `python modules/agent/tools/i18n_audit.py --check`。

## 发布

```powershell
# 便携编辑器包
python modules/agent/tools/installer.py --out dist/godot-agent-v2-setup.zip

# 源码快照
python modules/agent/tools/package.py --out dist/godot-agent-v2-source.zip
```

发布前在 `main` 上打 tag，例如 `v2.1.0-4.8beta`；不要把 `dist/` 提交进仓库。

## 增量更新

`update.ps1` 负责引擎/Agent 两条更新通道的打包、校验、备份、安装和回滚；
`UPDATES.md` 说明边界：当前 Agent 仍编译在 exe 里，更新需要重启，C++ 代码
不能运行时热替换。发 Agent 修复走 `-Component agent`，发引擎同步走
`-Component engine`，两边各自记录版本和回滚点。
