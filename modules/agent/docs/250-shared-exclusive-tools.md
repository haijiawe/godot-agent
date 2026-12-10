# 250 共享、域包与专属工具

> G253–G258 后续变更：`logs.file` 并入 `logs.query source=file`；`resource.import`、`scene.batch`、`project.create`、`runtime.profile`、`audio.layout` 分别并入 `import_settings`、`scene.mutate`、`project.setting`、`runtime.stats`、`audio.query`。当前工具面 121（T1 38 / T2 54 / T3 29），57 个包（51 shared / 6 exclusive），`orchestrator` 27→26；G252 已把 `agent.list` 并入 `agent.team status`（128→127，`orchestrator` 28→27）；本文其余矩阵是 G250 当时的快照。

## 0. 一句话

团队策略从“23 份扁平 allow 列表”改成三层组合：**9 个共享基线 + 60 个域包 + 6 个专属包**；每个工具只声明一次，每个岗位只引用包名。23 个岗位 × 128 个工具的有效集合与改造前逐项相等（快照 diff 0）。

## 1. 为什么改

G249 审计后，23 个岗位的 allow 仍有大量重复：

- 9 个共享读/计划工具在 23 份列表里各写一遍（约 207 条重复字符串）；
- 同一域包（如 `resource.query/references`）在 22 个岗位里重复；
- 没有“这个工具只属于谁”的显式约束，复制 allow 时容易把专属工具漏给别的岗位；
- G249 的闸门主要查同岗重复与通配符覆盖，查不出“跨岗位重复”和“专属泄漏”。

## 2. 三层模型

| 层 | 数量 | 工具数 | 含义 |
|---|---:|---:|---|
| 共享基线 `shared` | 1 组 | 9 | 每个游戏团队岗位自动获得 |
| 共享域包 `bundle` | 54 个 | 99 | 被 2–22 个岗位引用，按域命名 |
| 专属包 `exclusive` | 6 个 | 20 | 有 owner，只有 owner 可引用 |
| 合计 | 60 包 + 1 基线 | 128 | 每个工具恰好在一个位置 |

共享基线 9 个：

`workspace.read`、`workspace.search`、`workspace.symbols`、`workspace.diagnostics`、`project.query`、`editor.view`、`task.plan`、`task.status`、`task.verify`。

专属 6 组（owner → 工具）：

| 包 | owner | 工具 |
|---|---|---|
| `exclusive.agent` | `orchestrator` | `agent.cancel/list/spawn/team/wait`、`task.cleanup` |
| `exclusive.animation` | `animation` | `animation.mutate/tree/tree_graph/tree_query` |
| `exclusive.audio` | `audio` | `audio.mutate/playback/query` |
| `exclusive.editor.ui` | `engine-dev` | `editor.ui_act/ui_edit/ui_query`、`engine.quit` |
| `exclusive.export` | `release` | `export.preset/run` |
| `exclusive.gi` | `tech-art` | `gi.bake` |

其余 54 个共享域包按职责命名，例如 `read.git`、`read.asset`、`write.asset`、`write.scene`、`runtime.control`、`asset.visual`、`tilemap`、`localization`、`debug`。

## 3. 岗位有效集

每个岗位的 `allow` = 共享基线 + 所引用域包的工具。下表是 23 个岗位的展开结果（与改造前快照完全一致）：

| 岗位 | 共享 | 域包引用 | 有效工具 |
|---|---:|---:|---:|
| `orchestrator` | 9 | 11 | 28 |
| `qa` | 9 | 17 | 41 |
| `performance` | 9 | 18 | 42 |
| `release` | 9 | 12 | 28 |
| `localization` | 9 | 9 | 25 |
| `designer` | 9 | 12 | 28 |
| `combat` | 9 | 28 | 60 |
| `numeric` | 9 | 21 | 40 |
| `level` | 9 | 19 | 43 |
| `narrative` | 9 | 11 | 28 |
| `art` | 9 | 23 | 46 |
| `concept` | 9 | 11 | 25 |
| `model-3d` | 9 | 18 | 37 |
| `environment` | 9 | 24 | 54 |
| `ui` | 9 | 21 | 43 |
| `animation` | 9 | 14 | 29 |
| `vfx` | 9 | 16 | 35 |
| `tech-art` | 9 | 21 | 42 |
| `audio` | 9 | 18 | 36 |
| `program-lead` | 9 | 24 | 45 |
| `godot` | 9 | 32 | 66 |
| `engine-dev` | 9 | 23 | 46 |
| `server` | 9 | 24 | 54 |

22 名成员仍是 25–66 个 schema；这次重构不改变运行时 schema 数量，省额度仍然靠“岗位不引用不需要的包”。

## 4. 不变量（闸门强制）

`tools/check-team-scopes.py` 解析 `team_policy.cpp` 的三张表，逐项检查：

1. **唯一归属**：每个工具恰好属于共享基线、一个共享包或一个专属包；重叠、漏项都失败。
2. **专属不泄漏**：有 owner 的包只能被 owner 引用；其他岗位引用即失败。
3. **共享包至少 2 个引用**：只被 1 个岗位引用的包必须标 owner 或合并，避免“假共享”。
4. **包名有效**：角色引用的包必须存在；包内工具必须在 `specs/tools/*.toml` 里。
5. **全可达**：128 个工具至少被一个岗位引用；没有无人引用的包。
6. **快照等价**：23 个岗位的有效工具矩阵与 `tests/fixtures/g250-team-scopes/team_scopes_game.json` 完全一致；改策略必须显式 `--write-snapshot`。

快照在重构前从旧策略生成，重构后逐岗位 diff 为 0，这是“没有多一个、没有少一个”的硬证据。

## 5. 代码形态

`team_policy.cpp` 的 `_load_game_preset` 内：

```cpp
static const char *const shared_tools[] = { ... };          // 9 个
static const BundleDef bundles[] = {                       // 60 个
    { "read.git", "", "git.diff,git.log,git.status" },
    { "write.asset", "", "resource.mutate,resource.save" },
    { "exclusive.export", "release", "export.preset,export.run" },
    ...
};
add_job("art", "主美术", "...", { "read.git", "read.asset", "write.asset", ... });
```

`add_job` 只做三件事：加共享基线、展开包、校验 owner；不再接受工具字面量。未知包或越权专属包会 `ERR_PRINT` 并让预设加载失败（fail-closed）。

`Role` 新增三个只读元数据字段：`shared`、`bundles`、`exclusive`；`allow` 仍是组合后的运行时白名单，`TeamPolicy::allows()` 不变。

## 6. UI 与 API

`team.roles` 的每个角色摘要新增：

- `shared` / `shared_count`
- `bundles` / `bundle_count`
- `exclusive` / `exclusive_count`
- `tool_count`（展开后的工具数；`allow_count` 保留兼容）

Workbench 角色下拉从“允许 N / 拒绝 M”改为：

```
主美术 · 共享 9 · 域包 23 · 专属 0
```

自定义 JSON 策略没有共享/包字段，仍显示旧的“允许/拒绝”格式，不破坏兼容。

## 7. 怎么加东西

- **加一个工具**：先在 `specs/tools/*.toml` 定契约；再判断归属：
  - 所有岗位都要 → 加进 `shared_tools`；
  - 2 个以上岗位要 → 新建/扩展一个共享包，并在相关岗位引用；
  - 只有 1 个岗位要 → 新建专属包并写 owner。
- **加一个岗位**：只写包名，不写工具；跑闸门，快照会提示新增岗位的矩阵，确认后 `--write-snapshot`。
- **改包内容**：跑 `python tools/check-team-scopes.py`；任何岗位的有效集变化都会被快照拦下。

## 8. 验证

- 构建：`platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6`，退出 0。
- `python tools/check.py`：layout / 128 tools 12 caps / 23 roles 128 reachable / 182 Python files，全 OK。
- 闸门：`23 roles, 128 tools, 128 reachable, 60 bundles (54 shared / 6 exclusive)`，快照 OK。
- G168 探针 `G168_RESULT=PASS`、`G168_FAILURES=0`、required 63；G161 250 项、G167 190 项、G6 Workbench PASS，0 失败。
- 证据：`docs/evidence/g250/team-scopes.txt`。


