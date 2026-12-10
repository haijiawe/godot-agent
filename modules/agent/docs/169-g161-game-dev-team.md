# G161：专业游戏研发团队

> G160 之前，团队预设只有“引擎研发团队”和通用“游戏制作团队”。前者面向 C++/模块开发，后者是场景/脚本/资源/界面/测试的通用生产角色；策划、关卡、叙事、美术、音频这些专业游戏开发职能一直没有独立角色。G161 新增 `godot-game-team` 预设，把制作人 + 7 名专业子代理做成一个 4×2 的中文团队。
>
> 后续：[248](248-job-agents.md) 曾扩成 22 个岗位，现按真实游戏岗位合并/重排为 4 条汇报线 23 个岗位（主代理 + 22 名成员）；本页保留 G161 最初的 8 角色验收记录。

## 1. 团队构成

| 角色 id | 中文 | 主要职责 | 核心工具面 |
|---|---|---|---|
| `orchestrator` | 制作人 | 拆玩法与里程碑、派子代理、跑构建/测试、汇总验收；不直接改工程 | `agent.*`、`task.*`、`engine.build`、`test.run`、只读检查 |
| `designer` | 系统策划 | 玩法规则、系统拆解、数值表、验收标准、设计数据 | `workspace.*`、`resource.mutate/save`、只读查询 |
| `level` | 关卡策划 | 场景、白盒、瓦片/网格地图、导航、光照氛围、可走性截图 | `scene.*`、`tilemap.*`、`gridmap.*`、`navigation.*`、`world.*`、`runtime.capture` |
| `narrative` | 叙事策划 | 主线/支线、对白、世界观、本地化文本、对话资源 | `workspace.*`、`localization.*`、`resource.mutate/save` |
| `art` | 美术 | 图像、材质、网格、骨骼、粒子、主题、视觉验收 | `image.*`、`material.*`、`mesh.*`、`particles.*`、`theme.*`、`resource.*`、`engine.render` |
| `audio` | 音频 | 音频总线、播放器、效果器、交互触发、混音验证 | `audio.*`、`resource.*`、`runtime.audio`、`runtime.stats` |
| `engineer` | 程序 | 玩法脚本、工程配置、构建与回归、ClassDB 查询 | `workspace.*`、`script.*`、`project.*`、`engine.build`、`test.run` |
| `qa` | 测试 | 玩法/回归用例、日志与运行时状态、复现证据 | `test.run`、`runtime.*`、`debug.*`、`logs.*`、只读诊断 |

角色 id 保持英文，便于策略文件、工具调用和审计；Workbench、提示词、报告全部显示中文。

## 2. 使用方式

项目根 `.agent/team_policy.json`：

```json
{
  "version": 1,
  "preset": "godot-game-team",
  "default_role": "orchestrator"
}
```

`default_role` 设为 `orchestrator`，打开项目就是制作人视角，可以直接用 `agent.team` 派成员。成员默认只读；需要写入时，制作人按任务授予 `write: true`、`write_tools` 和 `write_paths`，每次写入仍走 G159/G160 的逐次批准。

需要注意：`test.run`、`runtime.run`、`runtime.capture` 这类工具的能力位是 `editor.control`/`runtime.control`，不属于只读工具。测试或美术成员要真正执行测试/截图时，制作人需要把它们放进该任务的写工具白名单；它们不会改工程文件，但仍会按受控工具逐次批准。

## 3. 角色提示词

G161 在 `llm_team_spawn` 的任务提示里加入角色职责：

```text
你是“游戏研发团队”的系统策划。
职责：写玩法规则、系统拆解、数值表与验收标准……
这是一次只读专项任务：不要修改文件，不要执行写工具。
请独立调查，给出结论、证据……和给负责人（制作人）的下一步建议。
```

同时把只读子代理的系统提示从英文改为中文：

```text
你是负责人派出的只读子代理。只处理父代理给出的任务，不能扩大范围。
只使用本会话中的只读工具；不得声称执行了写入或产生副作用。
返回简洁、可核验的结果，并列出你实际观察到的工具证据。
```

这样成员不仅“有角色帽子”，还会拿到自己的职责、工具边界和中文工作约束。

## 4. 验收

新增 `tests/g161_game_team.py` 和 `tests/fixtures/g161-game-team`：

- 策略包 8 个角色、中文标签、非空职责、`orchestrator` 默认。
- 制作人 + 7 名成员的 roster、工具白名单和越权拒绝。
- 7 名成员分两批真实启动（单批上限 4），每个成员完成并返回独立报告。
- 7 个 mock 请求的系统/任务提示都包含对应中文角色职责；只读系统提示为中文。
- Workbench 团队页 8 张卡片（4×2）、制作人卡片、系统策划卡片、角色选择器全中文且不暴露英文 id。
- 团队汇总报告包含 7 名成员报告。

结果：

```text
G161_CHECKS=106
G161_MOCK_REQUESTS=7
G161_FAILURES=0
G161_RESULT=PASS
```

G161 全量构建 `BUILD_EXIT=0`（3 分 06 秒）；最后一轮提示词修正后增量构建 `BUILD_EXIT=0`（45 秒）。G6、G148、G149、G150、G154、G155、G157、G159 全部 PASS。静态检查 123 个产品工具 / 12 个能力位 / 158 个 Python 文件。

截图（真编辑器窗口，v2-only 构建）：

![游戏研发团队](evidence/g161/workbench-game-team.png)

![团队汇总报告](evidence/g161/workbench-game-report.png)

## 5. 边界

- 这是角色包 + 工具白名单 + 职责提示，不是 8 个不同模型；所有成员仍共用当前配置的模型。
- 预设通过 `.agent/team_policy.json` 选择，Workbench 暂无“切换团队预设”的下拉框。
- 成员默认只读；制作人必须按任务授权写入或 `editor.control` 工具，不能靠角色名自动获得写权限。
- 没有新增产品工具，工具面仍 123 / 能力位 12。
