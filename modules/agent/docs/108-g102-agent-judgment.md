# G102 Agent judgment layer

> 状态：**五项能力已实现并通过 10/10 无引擎验收；引擎已重新构建，`.agent/` 记忆在真机探针中可读并注入 ambient。**
> 这五项不是“让 G101 变成 3A”的魔法，而是让 agent 在下一轮迭代里能**记住约束、批量验证玩法、比较截图、检查内容流程、用一条命令守门**。

## 1. 为什么做这一层

G0–G101 解决了“agent 能不能操作引擎”：117 个产品工具、12 个能力位、真机回归、导出链都已存在。瓶颈已经不在工具数量，而在判断：

| 缺的能力 | 后果 | G102 的答案 |
|---|---|---|
| 项目记忆 | 每次从零开始，改完又违背既定风格/范围 | `.agent/` + 引擎 ambient 注入 |
| 玩法仿真 | 只验证“能通关”，不知道 8 个 seed 的方差 | `tools/sim_sweep.py` |
| 视觉基线 | 改完只看一张截图，回归靠肉眼 | `tools/visual_diff.py` |
| 高层内容图 | 只会摆节点，不会检查任务/波次流程是否断 | `tools/gameplay_graph.py` |
| QA 门禁 | 测试散在多个脚本，交付靠记忆 | `tools/qa_gate.py` |

## 2. 项目记忆（引擎侧）

项目根下的 `.agent/` 是**可信、只读的设计约束**：

```text
.agent/
├── design.md       # 核心循环、目标时长、不可违反的规则
├── style.md        # 调色板、形状语言、HUD/动效/禁用项
├── assets.toml     # 资产来源与许可证账本
└── decisions.log   # 关键决策，一行一条，带日期
```

`AgentHost::design_memory()` 读取这四个文件；`llm_context_ambient()` 把截断后的摘要放进 system prompt 的 ambient JSON。agent 不再需要先问“这个项目的风格是什么”，也不会在没读约束时改坏核心规则。

CLI（人类/CI/外部 agent）：

```powershell
python tools/agent_memory.py show --root tests/fixtures/g101-project
python tools/agent_memory.py check --root tests/fixtures/g101-project
python tools/agent_memory.py context --root tests/fixtures/g101-project --out .agent/context.md
```

`check` 只强制 `design.md` 存在；`assets.toml` 存在时必须是合法 TOML。缺失 `style.md`/`decisions.log` 是 warning，不是失败——不伪造“已经写了”。

G101 的 `.agent/` 已落地，里面明确写了：5–8 分钟、1280×720、单冲刺、音乐因引擎长 WAV 崩溃而关闭、下一轮优先可读性而不是加波次。

## 3. 玩法仿真与批量调参

```powershell
python tools/sim_sweep.py --config sim.json
```

配置格式：

```json
{
  "seeds": [1, 2, 3],
  "cmd": ["game.exe", "--seed", "{seed}"],
  "result": "out/result-{seed}.json",
  "metrics": ["run_time", "hp", "victory", "wave"],
  "out": "reports/sim"
}
```

要扫参数时用 `grid`，每个条目的 `params` 会在 `cmd`/`result` 里替换：

```json
{
  "grid": [
    {"id": "low",  "params": {"spawn_interval": 1.8}},
    {"id": "high", "params": {"spawn_interval": 2.4}}
  ],
  "cmd": ["game.exe", "--spawn-interval", "{spawn_interval}"],
  "result": "out/{spawn_interval}.json",
  "metrics": ["run_time", "hp", "victory"]
}
```

每次运行：

- 固定 `cwd`、固定环境、显式 `timeout`；
- 进程退出码非 0 / 超时 / 没有结果 JSON / 缺指标，分别标记 `failed`、`timeout`、`no_result`、`missing_metric`；
- 读结果文件（或 stdout 最后一行 JSON），提取 `metrics`；
- 输出 `runs.json`、`summary.json`、`summary.csv` 和每条运行的 stdout/stderr 日志；
- 汇总 min / max / mean。布尔指标不冒充数值，留给人工看比例。

边界：它**不修改游戏参数**。被扫的参数必须由游戏自己通过 CLI/env 接收；不要指望脚本去重写 GDScript 常量。G101 的 autoplay 目前没有 seed 参数，所以先用 `runs` 逐条列出真实命令，等游戏提供 seed/参数入口后再做网格扫描。

## 4. 视觉基线与审美反馈

```powershell
python tools/visual_diff.py --baseline baseline.png --candidate candidate.png --out diff.png --max-changed-ratio 0.01
```

实现是纯标准库 PNG 解码/编码，支持 8-bit 灰度、灰度+alpha、RGB、RGBA、调色板；不支持 16-bit/交错 PNG（遇到会明确报错）。输出：

- `changed_pixels` / `changed_ratio`；
- `mean_max_channel_delta` / `max_channel_delta`；
- 变化区域的 `bbox`；
- 红色 overlay diff PNG。

边界：**像素 diff 只能抓回归，不能判断“好不好看”**。审美仍要靠 `style.md` 的书面约束 + 真人评审。G102 不把“像素没变”写成“美术合格”。

## 5. 高层内容图

```powershell
python tools/gameplay_graph.py validate --graph content/g101-flow.json
python tools/gameplay_graph.py mermaid  --graph content/g101-flow.json --out flow.md
```

图是 JSON，节点类型为 `quest / dialogue / encounter / state / checkpoint`，边是 `next`。校验：

- schema=1、entry 存在；
- id 唯一、type 合法、next 不悬空、不自环；
- 至少一个 terminal；
- 从 entry 可达性；
- 环会被报告；穿过 quest/dialogue 的环额外警告；
- 输出节点/边/类型计数、最大深度、terminal 列表。

G101 的 `content/g101-flow.json` 已通过：11 节点、10 条边、最大深度 10、唯一 terminal 是 `victory`。它描述的是**成功路径流程**，不是运行时任务系统。

## 6. QA 门禁

```powershell
python tools/qa_gate.py --config qa.json
```

支持八类检查：

| type | 作用 |
|---|---|
| `cmd` | 运行 JSON 数组命令，检查 exit code、stdout/stderr 包含 |
| `visual_diff` | 调 `visual_diff`，检查 `max_changed_ratio` |
| `json_threshold` | 读 JSON 点路径，检查 min/max（如 p95 帧时间） |
| `json_keys` | 检查 JSON 必备键（存档迁移/报告形状） |
| `telemetry` | 调 `playtest`，检查 duration/victory/score/kills 等指标 |
| `ui_audit` | 调 `ui_audit`，检查零尺寸/越界/字号/溢出/重叠/HUD 覆盖 |
| `asset_audit` | 调 `asset_audit`，检查 `.agent/assets.toml` 与磁盘/引用一致性 |
| `project_graph` | 调 `project_graph`，检查缺失引用、循环依赖与孤立场景 |

所有检查按顺序执行，结果写 `qa-gate.json`；任一 required 检查失败则退出 1。它把“录 input → 回放 → 截图 diff → 性能预算 → 资产/UI/工程审计 → 导出 selftest”串成一条可重复命令：录制/回放和导出 selftest 由 `cmd` 调用 `input_trace`/导出脚本，其余检查由内置类型执行；**不替代**真实引擎回归和真人试玩。

G101 的轻量门禁示例在 `tests/fixtures/g101-project/qa/g101-light.json`，只跑记忆和内容图两项，秒级，适合每次提交前跑。

## 7. 验收

```powershell
D:\Dev\Python315\python.exe tests\g102_judgment.py
# Ran 10 tests ... OK
# G102_PASS=10/10
```

真机探针（G101 项目，headless）：

```text
G102_MEM_AVAILABLE=true
G102_MEM_KEYS=["design.md", "style.md", "assets.toml", "decisions.log"]
G102_MEM_DESIGN_PRESENT=true
G102_MEM_DESIGN_HAS_DASH=true
G102_MEM_STYLE_HAS_PALETTE=true
```

引擎构建：`scons ... module_agenthost_enabled=no -j6` 通过，耗时约 2 分钟；只改 `agent_host.cpp/.h`，没有新增产品工具，工具面仍是 **117 个 / 12 能力位**。

## 8. 仍未解决

- G101 真人试玩仍为空，`docs/107` 不能填“已通过”。
- 视觉 diff 不是美学模型；它只能守住“别改坏”。
- sim_sweep 不会自动改游戏参数，参数入口要游戏自己提供。
- 内容图是设计期校验，不生成运行时任务/对话系统。
- E 盘回收站残留仍需管理员权限清理，与 G102 无关。

