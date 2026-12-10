# 293 — 步数预算也是答复预算：用尽时必须给用户一段可读总结

> 前两篇（291/292）把“从零做游戏”跑通了 12/12，但三轮全部 `STATUS=max_steps`：
> 外部验收通过、用户在界面上却只看到一句“（步数预算已用尽）”甚至什么都没有。
> 模型自己从不收尾。这篇记录这个缺陷、四次真实模型对照，以及补法。

## 1. 现象：验收 12/12，用户却读不到一句话

`g291_agent_game.py` 的 56 步跑里，12 条外部判据全绿，游戏可玩、截图有内容，
但 ChatStore 最后一条 assistant 消息只有 21 个字符的占位符：

| 轮次 | 预算 | 状态 | assistant 文本 |
|---|---|---|---|
| run1 | 36 步 | `max_steps` | 21 字符占位（`docs/evidence/g293/agent-chats-g293-budget.json`） |
| run2 | 40 步 | `max_steps` | 同上 |
| run3 | 56 步 | `max_steps` | 同上 |

原因很直接：`_finish_tool_round()` 在 `step_count >= max_steps` 时直接把
`status` 置成 `max_steps` 并结束，**没有给模型任何一次说话的机会**。步数上限
同时被当成了答复上限，等于“工具预算花完 = 用户什么都看不到”。

## 2. 设计：限额前留一段风控，限额后补一次纯文本轮

三件事，都在 `engine/modules/agent/llm/`：

| 位置 | 做法 |
|---|---|
| `LlmConfig` | 新增 `wind_down_steps`（默认 2，0 关闭）与 `summary_turn`（默认 true） |
| `_build_request_messages()` | 剩余步数 ≤ `wind_down_steps` 时，往**系统提示**追加“立刻停止探索、先 `changes.keep`、把结果写成最终答复”。走系统提示而不是 transcript，避免污染 ChatStore |
| `_finish_tool_round()` | 步数用尽时不再直接结束：置 `summary_only=true`，发**一次**不带 `tools` 的纯文本请求（不计步数），由 `_finish_wrap_up()` 统一收尾 |
| `_build_tools()` | `summary_only` 时返回空数组；`build_chat_request` 见 `tools` 为空就整段省略该字段 |
| `_strip_pseudo_tool_markup()` | 模型被剥夺工具后会**把工具调用写成正文**（见 §3），先按行清洗 `DSML`/`invoke name=`/纯标签行，遇到 `+++ `/`@@ ` 起丢弃其后的补丁文本 |
| `_stop_summary_text()` | 生成确定性预算行：调用次数、读/写拆分、最后一次工具、被拒的工具名、以及“还有 N 个文件停在暂存层，调 `changes.keep` 应用 / `changes.revert` 丢弃” |

**不自动 `changes.keep`**：它是 T2 确认工具，绕过 dispatcher 的确认门违反
docs/07 的规则；预算行只把选择权交回用户。

## 3. 四次真实模型对照（同一夹具、同一任务、`auto/deepseek-v4.1-flash`）

| # | 代码状态 | 预算 | `STATUS` | assistant 长度 | 内容 |
|---|---|---|---|---|---|
| A | 原始 | 36 | `max_steps` | 21 | 只有占位符（`-budget.json`） |
| B | 加收尾轮、未清洗 | 10 | `done:summary` | 603 | **裸 diff**：`+++ b/breakout/main.gd` + `@@ -258,10 +258,15 @@`（`-bound.json`） |
| C | 加清洗 | 10 | `done:summary` | 144 | “我直接整文件重写这两个文件…”——**下一步计划**，不是总结（`-bound3.json`、`dialogue-bound3.md`） |
| D | 收尾指令放到请求末尾 | 10 | `done:summary` | 2537 | ① 已完成（带文件路径与规格）② 怎么验证 ③ 没做完/卡在哪 ④ 用户下一步（`-bound4.json`、`dialogue-bound4.md`） |
| E | 同上 | 40 | `done:summary` | 2732 | **外部验收 12/12 PASS**，收尾同时报“还剩哪些打磨”（`-full.json`、`dialogue-full.md`） |

C→D 这一步是这轮最有价值的一课：**只加系统提示不够**。transcript 最后一条是
工具结果，模型的先验是“继续干活”，系统提示被读成了背景音；把同一段要求作为
一条**合成 user 消息放在请求最末**（只在请求里，不写 ChatStore），它才开始真的总结。
这类“指令位置比措辞更重要”的坑，写进 `docs/16-gotchas.md` 的 7.x 更合适，
但编号留给后续统一增补。

## 4. 同时补的两个工具缺口（D 轮真实暴露）

D 轮里模型把 `main.gd` 写好了、场景也建了，却**卡在挂脚本**上：

```
scene.mutate operations=[{op:create, type:Node2D, properties:{script:"res://breakout/main.gd"}}]
→ invalid_params: set property is invalid, expected="Script", got=STRING
```

它只能改用 handle 流程（`resource.query` 拿句柄）——而它并不知道有这条路，于是
把场景留成了空的 `Main`，验收 4/7。两处补法：

1. `scene_mutate.cpp` 的 `coerce_scene_value()` 新增 STRING 分支：`res://` 路径
   直接 `ResourceLoader::load(..., CACHE_MODE_IGNORE)`（脚本刚写完时不能吃旧缓存），
   再按 `PROPERTY_HINT_RESOURCE_TYPE` 做 `is_class()` 校验；不在磁盘 / 类型不符
   各给一句中文 `expected`，直接告诉模型下一步做什么。
2. `specs/tools/scene.toml` 的 `operations` 描述补一句：资源类属性（`script` /
   `texture` / `font` / `theme`）**接受 `res://` 路径字符串**。

顺手修一个归错因：`_resolve_tool_name()` 返回空时原本落到 `_team_allows("")`
报成 `policy_denied`，现在报 `unknown_tool` 并提示“function name 是工具名把点换成
下划线（`workspace.write` → `workspace_write`）”。假服务端测试里传点号形式
（`workspace.write`）原本是被静默放行的，现在会如实报错——`tests/g293_step_budget.py`
的假 tool call 名字也随之改成下划线形式。

## 5. 验证

| 套件 | 结果 | 说明 |
|---|---|---|
| `tests/g293_step_budget.py` | 47/0 | 假 SSE 服务端，9 个场景：summary / drop / nosummary / dsml / dsml_mixed / diff / diff_tail / staged / off；含“暂存文件在预算行里被点名”与“`summary_turn=false` 时不发收尾请求” |
| `tests/g293_scene_script_path.py` | 9/0 | 真引擎：`script:"res://..."` 能挂上、挂不上时给中文提示、类型不符被拒、失败的创建不留残节点 |
| `tests/g292_changes_tools.py` | 16/0 | 暂存层回归 |
| 真实模型 E 轮 | 12/12 | 40 步预算下模型独立做出可玩打砖块，并写出 2732 字收尾 |

E 轮仍未在 40 步内自己停手（`STATUS=done:summary` 是收尾分支给的），说明
“模型何时认为做完”是另一个问题（`wind_down_steps` 默认 2 没有数据支撑更优值）；
本轮只保证**预算耗尽时用户一定有话可读**。

## 6. 边界

- 收尾轮不重试：模型这一次回空就落占位符 + 预算行，不做第二次请求（避免无限续命）。
- 清洗只处理可识别的标记形态；模型用别的方式描述补丁仍会漏进正文，属已知边界。
- `images_sent` 在收尾轮为 0（纯文本轮不带图），刻意如此。

## 7. 对照跑：允许素材之后，画面为什么还是空的

用户质疑"纯色方块看不出啥，是引擎问题还是模型问题"，于是加了 `--brief art`
（玩法规格一字不改，只把"禁用素材"换成"要求好看、允许 canvas.* / image.mutate /
SVG"）。结果：

| 指标 | spec 版（禁素材） | art 版（允许素材） |
|---|---|---|
| 步数 / 工具调用 | 40 / 71 | 40 / 80 |
| 验收 | 12/12 | **12/12** |
| 素材 | 无（ColorRect） | `breakout/art/` 下 10 张 PNG（背景 137 KB、四色砖、挡板、光晕、球、拖尾、火花）+ 11.6 KB 的 `tools/artgen.gd` |
| 画面 | 四色方块 | **空白**（只有 HUD 与中央提示） |

**画面空白的根因**：PNG 写进 `res://` 之后没有任何人触发导入。编辑器扫描没看到
刚写的文件（AGENTS 7.49），游戏进程里 `load("res://breakout/art/ball.png")` 拿不到
渲染资源 → 所有 `Sprite2D` 没有纹理。逻辑节点仍在跑，所以 `playtest_state` 一路正常。

模型**试过**导入，而且只错了一步：

```
resource.import_settings {action:"import", paths:"res://breakout/art"}
→ not_found: import source file does not exist
   fix: "write the source file first, then call resource.import_settings action=import"
```

文件明明在，只是传的是**目录**。这条 error 给的是相反的诊断，模型随后
`engine.relaunch`（重启编辑器并不会导入新资源）并继续往下做。

**修法**（本轮已落地）：

- `read_import_paths()` 遇到目录时递归展开成可导入的源文件（用 `DirAccess` 走真实
  磁盘，而不是 `EditorFileSystemDirectory`——扫描还没看见这些文件），超过单任务上限
  时明确报 `too_large` 并给出"分批或 all=true"的指引；
- 错误信息改成两种真相：路径既非文件也非目录 / 目录里没有可导入的源文件，都给中文 `fix`；
- `specs/tools/resource.toml` 的 `paths` 描述写明"接受目录"。

`tests/g293_import_dir.py` 9/0 覆盖：开机后才写的 10 张 PNG、一次目录导入 `ok`、
`count=10`、`.import` 侧车全部生成、缺失路径与空目录各自的提示。

**更值得记的一条**：12 条验收**没有一条看像素**。游戏渲染全空也能 12/12，因为
`bricks_in_range`、`score_matches_bricks` 全是读 `playtest_state` 的逻辑值，
`capture_written` 只断言 PNG 有字节。判据缺一层"画面里真的画了东西"，这是下一轮
要补的（至少要断言项目里每个 `png/svg` 都有 `.import` 侧车）。

导入之后同一份产物长这样，可见素材本身并不差：

`docs/evidence/g293/g293-art-after-import.png`（导入前对照：
`g293-art-before-import.png`）。
