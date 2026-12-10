# G103：Agent 的试玩证据与引擎知识

G102 解决的是“项目有没有记忆、内容图是否闭合、像素有没有基线”。G103 解决另一半：**agent 能不能把一次试玩变成可复现的证据，能不能查到 Godot API 的语义，能不能在交付前发现 UI、资产和工程结构的问题。**

这五项都不是新工具，而是 `tools/` 下的侧车能力；工具面仍是 **117 个产品工具 / 12 个能力位**。它们由外部 agent、CI 或 `qa_gate` 调用，不改变引擎内工具的安全边界。

> G104 已补齐本篇末尾列出的具体缺口（资产 strict 零 warning、真实 1280×720 对比度、OS 级键鼠钩子、G101 背景音乐、真人采集入口）；细节与证据见 [docs/110-g104-agent-hardening.md](110-g104-agent-hardening.md)。本篇保留 G103 当时的边界记录。

## 1. 五项能力

| # | 能力 | 入口 | 解决什么 |
|---|---|---|---|
| 1 | 引擎 API 索引 | `tools/godot_docs.py` | 833 个类的签名/说明/成员/信号可查，不用猜 API |
| 2 | 输入轨迹录制/回放 | `tools/input_trace.py` | 一次点击流程可录制、重放、比较断言 |
| 3 | 玩法遥测报告 | `tools/playtest.py` | 把事件 JSON/JSONL 变成时长、胜率、DPS、命中率、波次指标 |
| 4 | UI 可读性审计 | `tools/ui_audit.py` | 字号、越界、溢出、重叠、HUD 覆盖的可机器检查版本 |
| 5 | 资产/工程审计 | `tools/asset_audit.py`、`tools/project_graph.py` | 账本对不上磁盘、场景引用断了、有循环依赖 |

## 2. 引擎 API 索引

`godot_docs.py` 读 Godot 源码的 `doc/classes/*.xml`，生成紧凑 JSON，不依赖网络或引擎进程。

```powershell
# 全量索引（833 类，约 4.3 MB）
D:\Dev\Python315\python.exe tools/godot_docs.py build `
  --classes D:\godot-master\godot-master\doc\classes `
  --out docs/reference/godot-api-index.json

# 查一个方法（签名 + 参数 + 说明）
D:\Dev\Python315\python.exe tools/godot_docs.py method --class Node --name add_child

# 只导出常用类的速查 Markdown，给 workspace.search / 人读
D:\Dev\Python315\python.exe tools/godot_docs.py export `
  --out docs/reference/godot-api.md --limit 59

# 语义搜索
D:\Dev\Python315\python.exe tools/godot_docs.py search --query "physics ray"
```

实测：

```text
Node.add_child(node: Node, force_readable_name: bool = false, internal: int = 0) -> void
classes=833 bytes=4286163
docs/reference/godot-api.md classes=59 bytes=288386
search "physics ray" -> PhysicsRayQueryParameters2D
```

边界：这是**文档索引**，不是引擎反射。运行时是否存在某个类/方法，仍以 `engine.classdb` 或真机调用为准；索引用于写代码前查语义，不能替代编译。

`docs/reference/godot-api-index.json` 是生成物，是否入库由发布策略决定；`tools/godot_docs.py` 和 `docs/reference/godot-api.md` 是应保留的入口。

## 3. 输入轨迹录制与回放

### 3.1 它录的是什么

录的是 **bridge 层请求**，不是 OS 原始按键。原因：远程客户端只能看到 `runtime.*` 调用，引擎没有把 OS 键盘事件暴露给外部。对自动试玩来说，这足够复现“点了哪个按钮、按了哪个动作、走了几帧”。

```powershell
# 代理：游戏在 4141，agent 连 4142，代理把 runtime 请求写进 trace
python tools/input_trace.py record --target-port 4141 --listen-port 4142 --trace trace.json

# 直接跑 trace；每步写 ok/data_digest/elapsed_ms
python tools/input_trace.py run --trace trace.json --port 4141 --token g101-token --out run-a.json

# 重放并与基线比较（默认只比较 assert 的实际值）
python tools/input_trace.py replay --trace trace.json --expect run-a.json --port 4141 --token g101-token
```

trace schema=1，支持：

| op | 作用 |
|---|---|
| `call` | 调任意 `runtime.*` 方法 |
| `input` | `runtime.input`（动作/键鼠/拖拽） |
| `step` | `runtime.step` 指定帧数 |
| `wait` | 轮询某路径直到 equals/min |
| `sleep` | 墙钟等待 |
| `capture` | `runtime.capture` 截图 |
| `assert` | 读路径并校验 equals/min/max |

### 3.2 为什么比较默认不比 digest

`runtime.ready`、`runtime.step`、`runtime.ui` 的回包带 frame/time 等动态字段。若默认比较回包 digest，同一流程两次一定红。

因此默认规则是：

- **assert 步**比较 `actual` 值，这是回归契约；
- `call/input/step/capture` 只要求执行成功；
- 需要严格比对回包时显式加 `--digests`，并接受动态字段会漂移。

### 3.3 真机证据

G101 headless，seed=42，从标题点 START 到 playing：

```text
RECORD_THREAD_ALIVE=False STEPS=5
TRACE_STEPS=5 ['runtime.ready','runtime.command','runtime.ui','step','runtime.command']
RUN_REPLAY-A_OK=True COMPLETED=4
RUN_REPLAY-B_OK=True COMPLETED=4
COMPARE_OK=True DIFFS=[]
```

证据：

- `docs/evidence/g103/g101-recorded-trace.json`：真实录制的 5 步；
- `docs/evidence/g103/g101-title-to-play-trace.json`：可重复的标题→playing 断言 trace；
- `docs/evidence/g103/g101-trace-run-a.json` / `-b.json`：两次独立进程的回放结果；
- `docs/evidence/g103/g101-title-ui.json`：同一轮抓的 16 个控件。

边界：

- 录制器一次只接受一个客户端；
- `--seconds` 是录制窗口；客户端关闭后以窗口到期收尾；
- G103 当时没有真实键盘钩子；G104 已补 `WindowsInputRecorder` / `os-record`（见 `docs/110`），bridge 级 trace 与 OS 级 session 是两种证据，不能混用。

## 4. 玩法遥测报告

`playtest.py` 接受 JSON 对象 `{"events":[...]}` 或 JSONL，事件至少要有 `t` 和 `type`；推荐从 `run_start` 开始。

```powershell
# 单份报告
python tools/playtest.py analyze --events user://g101_telemetry.jsonl --out playtest.json

# 两份报告对比（难度/seed/版本）
python tools/playtest.py compare --a normal.json --b hard.json

# 把 G101 autoplay 的结果转成统一报告
python tools/playtest.py from-autoplay --input autoplay.json --out playtest.json

# 只校验 trace 开头
python tools/playtest.py validate --events ... --require-start
```

指标包括：duration、victory、score、kills、damage_taken/dealt、DPS/DTPS、kills/min、pickups、pickup rate、shots/hits/accuracy、waves_cleared、每波时长、每波死亡、idle、TTK mean/p95。

边界：这是**从事件算指标**，不验证事件是否真实。事件由游戏写、agent 读；如果游戏不上报，报告里就没有。它不能替代人工观察“好不好玩”。

## 5. UI 可读性审计

### 5.1 引擎侧补字段

`runtime.ui` 的 `_control_info()` 增加：

- `font_size`：`get_theme_font_size("font_size")`，>0 时输出；
- `font_color`：`get_theme_color("font_color")`，输出 `[r,g,b,a]`。

没有这两个字段，外部审计只能猜字号，无法判断 8px 文本。C++ 改动在 `engine/modules/agent/runtime/runtime_server.cpp`，已增量构建并通过。

### 5.2 审计规则

`ui_audit.py` 读取 `runtime.ui` 的 `data.controls`（或控件数组），检查：

- `zero_size`：宽或高 <= 0；
- `offscreen`：完全/部分在 viewport 外；
- `margin`：文本 ink 距边小于 `margin`（默认 8px；全宽 Label 容器豁免）；
- `tiny_font`：字号 < `min_font`（默认 12）；
- `text_overflow`：按字符宽度估算文本超过控件宽 5%；
- `overlap`：两个文本控件的 ink 区域重叠超过较小者 30%；
- `hud_coverage`：所有文本 ink 并集占 viewport 比例 > `max_hud_ratio`（默认 0.30）。

`font_color` 随控件输出。G103 还没有背景色，因此**不评论文本对比度**；G104 已用截图取色补 WCAG 对比度，真实 1280×720 证据见 `docs/110`。

文本检查用的是**估算 ink 盒**，不是字体 shaping：全宽 VBox 里的 Label 不再被当成“贴边”，标题也不会因为容器宽而误报。真实字形仍可能和估算不同。

headless 的 Godot 会报 `viewport_width=2 / height=2`，但控件坐标仍是设计坐标；工具在 viewport <64 时回退到控件包围盒，避免把 520×447 的 UI 判成 2×2。

### 5.3 G101 实测

G103 当时的 headless：

```text
viewport=[520.0,447.0] controls=16 visible=16 text=8 hud_ratio=0.2404 issues=[] ok=true
```

G104 真窗口同帧证据（1280×720）：

```text
controls=17 text=9 contrast_checked=9 contrast_failures=0 hud_ratio=0.0651 ok=true
```

证据：`docs/evidence/g104/g101-title-ui.json`、`g101-title.png`、`g101-title-audit.json`。G103 的 `docs/evidence/g103/ui-audit-g101.json` 是 520×447 headless 设计视口，不能直接配 1280×720 截图；G104 重新抓了同一视口。

可选 `--image shot.png --out-png marked.png` 会在原图上画红框；红框只标有 `rect` 的问题，不替代人眼审美。

## 6. 资产账本与工程依赖

### 6.1 asset_audit

读 `.agent/assets.toml`，递归找带 `path` 的条目，检查：

- 文件/目录是否存在；
- 文件大小、SHA-256；
- 后缀是否和声明类型一致；
- `source` 是否缺失；
- license 文件是否存在；
- 目录 `count` 是否和实际文件数一致；
- 项目文本（`.tscn/.tres/.gd/.godot`）是否引用了未登记资产；
- 账本条目是否出现在项目文本中。

G101 实测（G104 后 strict）：

```text
actual_assets=36 ledger_paths=25 errors=[] warnings=[] ok=true
```

G103 当时还有字体 `missing_source` ×3 和两个 OFL `.txt` 未登记；G104 补了 source 与许可条目，并让 `asset_audit` 识别许可文件，strict 已清零。见 `docs/110`。

### 6.2 project_graph

解析文本 `.tscn/.tres` 的 `ext_resource`、`.gd` 的 `preload/load`、`project.godot` 的 main_scene/autoload、`[connection]` 信号，输出：

- 节点/边；
- 缺失引用；
- 循环依赖；
- 孤立场景（没有被 main/其他场景引用）。

```powershell
python tools/project_graph.py audit --root . --out graph.json
python tools/project_graph.py mermaid --root . --out graph.mmd
```

G101 实测：`missing=[] cycles=[] orphan_scenes=[] ok=true`。

边界：只解析**文本**资源；二进制 `.scn/.res` 不覆盖。孤立场景是提示，不是错误（工具脚本/测试场景可能故意不挂主场景）。

## 7. qa_gate 的八类检查

`qa_gate.py` 新增四种内置类型，和原有四种一起构成八类：

```json
{
  "checks": [
    {"name": "assets", "type": "asset_audit", "root": "."},
    {"name": "graph", "type": "project_graph", "root": ".", "forbid_orphans": true},
    {"name": "hud", "type": "ui_audit", "ui": "artifacts/ui.json", "min_font": 10},
    {"name": "play", "type": "telemetry", "events": "artifacts/play.jsonl",
     "metrics": {"duration": {"min": 60}, "victory": {"equals": true}}},
    {"name": "trace", "type": "cmd",
     "cmd": ["python", "tools/input_trace.py", "replay", "--trace", "qatrace.json",
             "--expect", "baseline.json", "--port", "4141", "--token", "g101-token"]}
  ]
}
```

快速验证：

```text
[PASS] assets  asset_audit  43.0 ms
[PASS] graph   project_graph 7.4 ms
[PASS] hud     ui_audit      0.5 ms
QA gate PASS
```

证据：`docs/evidence/g103/qa-g103-smoke/qa-gate.json`。

`--out` 现在按**当前工作目录**解析（之前误按配置文件目录解析，会把结果写进 `qa/docs/...`）；配置里的相对路径仍按配置文件目录解析。

## 8. G101 的回归

G103 给 G101 加了两个命令行参数：

```text
--g101-seed=N
--g101-difficulty=NORMAL|HARD
```

CLI difficulty 在 `_load_meta()` 之后应用，避免被存档覆盖；`get_state()`、autoplay 结果、`run_start` 遥测都带 seed/difficulty。

导入后的项目，headless：

```text
G101_GAME_READY commands=22 wave_cap=8 difficulty=HARD seed=42
G101_SELFTEST_PASS {24 checks, errors:[]}
```

证据：`docs/evidence/g103/g101-selftest-seed42.txt`。此前在未 import 的仓库 fixture 上跑会失败 9 项，其中 8 项是缺 `.godot` 导入缓存，不是代码回归；`difficulty_cycle` 已改为“切换后与切换前不同且合法”。

同一构建的完整 floor 回归：

```text
G101_CHECKS=73 FAILED=0
G101_RESULT=PASS
```

证据：`docs/evidence/g103/g101-floor.txt`（含 load/focus/resize/settings/telemetry/victory/defeat/retry/quit/leak 等检查）。

## 9. 验收命令

```powershell
D:\Dev\Python315\python.exe tests\g103_tools.py
# G104 后：Ran 10 tests ... OK

D:\Dev\Python315\python.exe tools\qa_gate.py --config qa\g103-smoke.json --out docs\evidence\g103\qa-g103-smoke

D:\Dev\Python315\python.exe tools\ui_audit.py audit --ui docs\evidence\g103\g101-title-ui.json --min-font 10
D:\Dev\Python315\python.exe tools\asset_audit.py audit --root tests\fixtures\g101-project
D:\Dev\Python315\python.exe tools\project_graph.py audit --root tests\fixtures\g101-project
```

## 10. 边界与未完成

- `input_trace` 仍有 bridge 级 trace；G104 另加 OS 级 `WindowsInputRecorder` / `os-record`，两者证据不能混用。
- `ui_audit` 的溢出/覆盖是启发式，不判断“好看”，也不读真实字体 shaping；对比度依赖截图取色，控件贴边时是近似背景。
- `asset_audit` 的非 strict 模式允许 warning；G101 已通过 `--strict`（`warnings=[]`）。
- `project_graph` 不解析二进制场景/资源。
- `godot_docs` 是文档索引，不是运行时反射。
- `qa_gate` 的 `telemetry` 只校验指标，不校验事件真实性。
- G101 真人试玩仍为空；`docs/107` 不能填“已通过”。
- G101 背景音乐已在发布包恢复并通过 152.8s 战斗 soak；4.8.beta **编辑器二进制**仍可能随机原生退出，见 `docs/110`。
- 这些能力提升的是 **agent 的取证与自检**，不是把 G101 变成专业游戏。专业度仍取决于内容、美术、音频、关卡和真人验证。

## 11. 文件

| 文件 | 作用 |
|---|---|
| `tools/godot_docs.py` | Godot XML → JSON 索引 / 查询 / 导出 |
| `tools/input_trace.py` | 轨迹录制、回放、比较、OS 键鼠录制 |
| `tools/playtest.py` | 遥测指标与报告对比 |
| `tools/ui_audit.py` | UI 可读性 / WCAG 对比度审计与红框标注 |
| `tools/asset_audit.py` | 资产账本审计（含许可文件豁免） |
| `tools/project_graph.py` | 场景/资源依赖图 |
| `tools/qa_gate.py` | 八类 QA 检查编排 |
| `tests/g103_tools.py` | 10 个无引擎单测 |
| `engine/modules/agent/runtime/runtime_server.cpp` | `runtime.ui` 补 `font_size/font_color` |
| `docs/evidence/g103/*` | G103 真机证据 |
| `docs/evidence/g104/*` | G104 UI 对比度 / OS 钩子证据 |
