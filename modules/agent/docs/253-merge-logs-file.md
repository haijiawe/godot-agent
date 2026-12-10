# 253 · 合并 logs.file

> `logs.file` 并入 `logs.query source=file`。工具面 127 → 126；T1 41 → 40；团队包 60 → 59（53 shared / 6 exclusive）；8 个岗位各少 1 个重复入口，其余 15 岗不变。

## 1. 为什么删

`logs.query` 和 `logs.file` 都是只读日志入口，只是数据源不同：

- `logs.query` 读进程内 `AgentLog` 的 2000 行环，支持 `level` / `since_seq`；
- `logs.file` 读 `user://logs` 下的日志文件，支持 `paths` / `scan` / `contains` / `lines`。

游戏团队里引用 `logs.file` 的 8 个岗位都同时拥有 `logs.query`（`read.logs`），合并不会丢能力，只少一份 schema。非游戏预设的 `viewer`、`orchestrator`、`patch_docs` 同样两者都有；`engine-core` 用 `logs.*` 通配，不受影响。

## 2. 合并方式

- `logs.query` 新增 `source`（`memory` 默认 / `file`）、`contains`、`paths`、`scan`、`directory`；`source=file` 时转到原 `logs.file` 实现，返回字段保持不变。
- 删除 `logs.file` 的 spec、头文件声明与注册；原 `tool_logs_file` 改为内部 `_logs_file_query`，不再导出。
- `level` / `since_seq` 只对 `source=memory` 生效；`source=file` 继续按行数、子串、路径和目录扫描过滤。
- `team_policy.cpp` 删除非游戏预设和游戏岗位的全部 `logs.file` 引用；游戏 bundle 表删除 `logs.file` 包。
- G250 快照重写：`orchestrator`、`qa`、`performance`、`release`、`program-lead`、`godot`、`engine-dev`、`server` 各少 1 个工具。

调用变化：

```text
旧：logs.file { "scan": true, "lines": 20 }
新：logs.query { "source": "file", "scan": true, "lines": 20 }
```

## 3. 影响面

| 项 | 旧 | 新 |
|---|---:|---:|
| 工具总数 | 127 | 126 |
| T1 / T2 / T3 | 41 / 57 / 29 | 40 / 57 / 29 |
| 默认只读 | 41 | 40 |
| 团队包数 | 60（54 shared / 6 exclusive） | 59（53 shared / 6 exclusive） |
| `orchestrator` | 27 | 26 |
| `qa` | 41 | 40 |
| `performance` | 42 | 41 |
| `release` | 28 | 27 |
| `program-lead` | 45 | 44 |
| `godot` | 66 | 65 |
| `engine-dev` | 46 | 45 |
| `server` | 54 | 53 |

其余 15 个游戏岗位的工具集逐项不变。

## 4. 验证

- 构建：`BUILD_EXIT=0`，22.63 s。
- `g19_script.py`：40 项 PASS，覆盖文件尾部、子串、行数上限、未知 `source` 与脚本执行。
- `g18_logs.py`：31 项 PASS，内存日志行为未变。
- `g64_fourteen_capabilities.py`：53 项 PASS，多文件聚合与扫描通过新入口。
- `g150_subagents.py`：PASS，父工具面 126、子只读子集 36、23 次 mock 请求。
- `g161_game_team.py`：250 项 PASS，23 次 mock 请求。
- `g167_team_writes.py`：190 项 PASS，47 次 mock 请求。
- `g168_tool_gaps.py`：63 项 PASS。
- `tools/check.py`：四步 OK；`23 roles, 126 tools, 126 reachable, 59 bundles (53 shared / 6 exclusive)`，快照一致。
- 证据：`docs/evidence/g253/merge-logs-file.txt`。

## 5. 还剩

同效入口还剩 5 组：`resource.import`、`scene.batch`、`project.create`、`runtime.stats`/`runtime.profile`、`audio.layout`。

其中 `audio.layout` 合并会把 `audio.mutate` 暴露给 `level` 岗位，需要先决定是否接受权限扩大；`scene.batch` 需要给 `scene.mutate` 增加多场景和原子开关，属于大改。
