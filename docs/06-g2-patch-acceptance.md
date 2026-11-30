# 06 · G2 工作区切片验收（patch + search + diagnostics）

> 状态：**G2 前三个切片（patch 边界、`workspace.search`、`workspace.diagnostics`）已实现并验收；
> G2 整体未完成**。本文记录 `workspace.apply_patch` 的 update/delete、`base_hashes`、批量原子性、
> dry-run、幂等重放、W6 回滚，`workspace.search` 的文本/正则/符号搜索、过滤、上下文与游标分页，
> 以及 `workspace.diagnostics` 的 10 项真机诊断。不把 CodeService / Git 检查点写成已完成。

## 1. 范围

### 1.1 patch 边界

本切片把 G0 已有的 `workspace.apply_patch` 从“能创建文件”补到
“能改、能删、能锁基线、能整批拒绝、能识别已应用”。

| 项 | 结果 |
|---|---|
| update | 已有文件按 unified diff 改内容 |
| delete | 删除已有文件；重复删除幂等 |
| `base_hashes` | 支持 `path`、`res://path` 两种键；不匹配整批 `conflict` |
| 多文件冲突 | 任一 hunk 失败 → 整批不写 |
| 多文件临时文件失败 | 任一临时文件写失败 → 整批不替换 |
| 多文件替换失败（W6） | 第一个文件已替换、第二个替换失败 → 回滚第一个，整批 `write_failed` |
| dry-run | 不改文件、不产生备份目录 |
| 幂等重放 | 目标已是新内容 → `already_applied=true`，不报 conflict |
| rename | 明确拒绝，不静默降级为 create+delete |

### 1.2 `workspace.search`

| 项 | 结果 |
|---|---|
| `mode=text` | `find` / `findn`；默认大小写不敏感 |
| `mode=regex` | `RegEx`；query 最长 256 字符；拒绝嵌套量词/反向引用/递归模式 |
| `mode=symbol` | query 必须是合法标识符；匹配 `func` / `class_name` / `signal` / `const` / `var` / `enum` 后的符号名 |
| `include` / `exclude` | 简单 `*` / `?` glob，同时匹配相对路径与文件名；支持 `**/` 前缀（剥离后匹配） |
| 默认排除 | `.git`、`.godot`、`dist`、`node_modules`、`__pycache__`、`.venv`；符号链接不跟随 |
| 结果 | `matches[]`（`path`、`line`、`column`、`preview`，可选 `before`/`after`）、`truncated`、`next_cursor`、扫描计数 |
| 分页 | `cursor` 是已跳过的匹配数；`next_cursor = cursor + matches.size()`；`truncated` 时返回 |
| 上下文 | `context_lines` 0–3；`before`/`after` 按匹配行切片 |
| 上限 | 单文件 1 MiB；最多扫描 4000 个文件；`max_results` 1–500 |
| 取消/超时 | 每处理一个文件检查 `is_cancelled()` / `is_past_deadline()`，返回 `cancelled` / `timeout` 并带部分结果 |

### 1.3 `workspace.diagnostics`

| 项 | 结果 |
|---|---|
| 输入 | `paths[]`；空数组表示当前编辑场景相关脚本 |
| 路径安全 | 走 `PathSandbox::resolve`；`user://`、`res://../` 均 `path_denied` |
| 单文件上限 | 4 MiB；超限 `too_large` |
| 编码 | 非 UTF-8 返回 `decode_failed` |
| 语法 | `GDScriptParser`；错误项 `severity=error`、`code=parse_error`，行列 1-based |
| 语义/警告 | 语法通过后跑 `GDScriptAnalyzer`；未使用局部变量等进入 `severity=warning`，`code` 用 `GDScriptWarning` 稳定名 |
| 计数 | `error_count` / `warning_count` 与 `diagnostics[]` 一致 |
| 缺失/无场景 | 不存在的路径 `not_found`；空 paths 且无编辑场景返回空数组 + `reason="no_active_scene"` |
| 截断 | `truncated` 字段保留，当前恒 `false`（无文件数/诊断数上限） |

## 2. 代码改动

### 2.1 `workspace.apply_patch` 只认信封 `dry_run`

`engine/modules/agent/workspace/patch_tool.cpp` 之前从 `p_ctx.args["dry_run"]` 取值，
而 `call_tool_ex` 的权威值是 `options.dry_run`。调用方只传 options 时，工具会误判为
dry-run，出现“确认门按写路径签票、工具按读路径不落盘”的分裂。

改为只读 `p_ctx.dry_run`。`args.dry_run` 保留为 G0 兼容参数，但不再决定行为。

### 2.2 幂等重放：反向复原 + 正向校验

同一 patch 第二次应用时，正向 hunk 对“已经是新内容”的文件必然匹配失败。
实现先反向应用 patch 得到旧基线，再正向应用并校验结果与当前字节完全一致；
只有闭环成立才记 `already_applied`，否则仍是 `conflict`。适用于 update 与 delete。

### 2.3 `sha256_hex` 的十六进制输出

原实现用 `String::num_int64(byte, 16).pad_zeros(2)`。`pad_zeros` 只数十进制数字，
遇到 `a`–`f` 开头的十六进制串会把字母当符号前缀，插入额外 `0`：32 字节摘要可能变成
74 个字符，`base_hashes` 永远匹配不上。

改为按半字节查表输出，固定 64 个小写十六进制字符。

### 2.4 `workspace.search` 实现

新增 `engine/modules/agent/workspace/search_tool.h` / `.cpp`，并在
`specs/tools/workspace.toml` 增加契约；`tools/gen-tool-specs.py` 重新生成
`engine/modules/agent/register_tools.cpp`，产品工具从 5 个变为 6 个。

搜索每次从项目根遍历，按目录名和扩展名跳过默认目录与二进制文件；
`include`/`exclude` 只做轻量 glob，不引入第三方依赖。正则先做保守的
灾难性回溯检查，再编译；编译失败返回 `invalid_params`。

### 2.5 诊断补分析器：警告不是解析器产出的

诊断最初只调 `GDScriptParser::parse()` 后读 `get_warnings()`，真机 `g2_diag_warning.gd`
始终 `warning_count=0`。根因不是 `#ifdef DEBUG_ENABLED`，也不是项目设置关闭了警告：

- `GDScriptParser::push_warning()` 只把警告放进 `pending_warnings`；
- 真正落盘到 `warnings` 列表的是 `apply_pending_warnings()`；
- 它只被 `GDScriptAnalyzer::resolve_body()` 和 `GDScriptLinter::lint()` 调用；
- 只解析、不分析时，`get_warnings()` 必然为空。

修复：语法通过后构造 `GDScriptAnalyzer` 并 `analyze()`，再统一收集
`parser.get_errors()` / `parser.get_warnings()`。这样未使用局部变量等语义警告可见，
语义错误也会以 `parse_error` 报出；仍然不执行 `_init` / `_ready`。

### 2.6 测试夹具

- 新增 `tests/fixtures/g2-project/`：4 个文本夹具 + 4 个诊断夹具 + `addons/g2_probe/plugin.gd`；
- 新增 `tests/g2_smoke.py`：复制夹具、起真实 headless 编辑器、解析 `G2_PASS/G2_FAIL/G2_FAILURES/G2_RESULT`；
- `tests/fixtures/g0-project/addons/g0_probe/plugin.gd`：1 MB patch 与 1000 节点场景
  改用 `PackedStringArray` + `join`，避免 2 万次 `+=` 的 O(n²) 字符串复制；
- `tests/fixtures/g2-project/addons/g2_probe/plugin.gd`：新增 `_has_tool` / `_tool_names` /
  `_search` / `_diag` helper；13 项搜索检查在 W6 之后执行，并创建 `dist/search_hidden.txt`
  验证默认排除；10 项诊断检查在 fixture 检查之后执行；
- 诊断夹具：`g2_diag_clean.gd`（0 诊断）、`g2_diag_warning.gd`（未使用局部变量，
  触发 `UNUSED_VARIABLE`）、`g2_diag_error.gd`（第 4 行缺表达式）、
  `g2_diag_invalid_utf8.bin`（`FF FE` 两字节，触发 `decode_failed`）；
- `tests/fixtures/g1-project/addons/g1_probe/plugin.gd`：按新工具面把探针计数改为
  默认 8 / 只读 4 / 写档 6 / 危险档 8。

## 3. 验收

### 3.1 G2 真机（67 项，连续 3 次）

```powershell
cd E:\GitHub\我的项目\godot-agent-v2-wt
D:\Dev\Python315\python.exe tests\g2_smoke.py --log %TEMP%\g2-smoke-diag-final-1.log
```

| 阶段 | 轮次 | 编辑器退出 | checks | failed | 结果 | 日志 |
|---|---|---|---|---|---|---|
| W6 前 | 1–3 | 0（约 2.8 s） | 38 | 0 | PASS | `%TEMP%\g2-smoke-final-1..3.log` |
| W6 后 | 1–3 | 0（2.9–3.3 s） | 44 | 0 | PASS | `%TEMP%\g2-smoke-w6-1..3.log` |
| search 后（56 项） | 1 | 0（7.4 s） | 56 | 0 | PASS | `%TEMP%\g2-smoke-search-2.log` |
| search 后（56 项） | 2 | 0（7.2 s） | 56 | 0 | PASS | `%TEMP%\g2-smoke-search-3.log` |
| search 后（56 项） | 3 | 0（7.3 s） | 56 | 0 | PASS | `%TEMP%\g2-smoke-search-4.log` |
| 加 case_sensitive（57 项） | 1 | 0（4.9 s） | 57 | 0 | PASS | `%TEMP%\g2-smoke-search-6.log` |
| 加 case_sensitive（57 项） | 2 | 0（3.5 s） | 57 | 0 | PASS | `%TEMP%\g2-smoke-search-7.log` |
| 加 case_sensitive（57 项） | 3 | 0（3.6 s） | 57 | 0 | PASS | `%TEMP%\g2-smoke-search-8.log` |
| 加 diagnostics（67 项） | 1 | 0（4.0 s） | 67 | 0 | PASS | `%TEMP%\g2-smoke-diag-final-1.log` |
| 加 diagnostics（67 项） | 2 | 0（3.7 s） | 67 | 0 | PASS | `%TEMP%\g2-smoke-diag-final-2.log` |
| 加 diagnostics（67 项） | 3 | 0（3.6 s） | 67 | 0 | PASS | `%TEMP%\g2-smoke-diag-final-3.log` |

诊断第一次运行（`g2-smoke-diag-1.log`）是 **66 passed / 1 failed**：
`diag_warning_detected` 收到 `warning_count=0`、`diagnostics=[]`。按 §2.5 定位到
“解析器只排队、分析器才落盘”，接入 `GDScriptAnalyzer` 后 67/0。
期间 `g2-smoke-diag-4.log` 出现过一次启动阶段退出（exit `4294967295`、0 checks，
无 `G2_` 输出），同一二进制紧接着重跑 67/0；这与 §3.3 的启动抖动同类，不是诊断断言失败。

search 第一次运行（`search-1.log`）是 **50 passed / 6 failed**，原因不是产品代码：
探针夹具自身含有 `beta3`、`right changed` 等查询词，导致默认全项目搜索把
`plugin.gd` 也算进结果；`search_default_excludes` 的测试词也直接出现在夹具里。
修正方式是给文本/正则/上下文断言加 `include: ["g2_update.txt"]`，给排除断言加
`include: ["g2_multi_*.txt"]`，并用运行时拼接的 token 验证 `dist/` 默认排除。

关键 patch 断言：`update_applies`、`update_idempotent`、`base_hash_mismatch_conflict`、
`base_hash_match_applies`、`delete_applies`、`delete_idempotent`、`multi_conflict_atomic`、
`multi_applies`、`rename_rejected`、`batch_failure_atomic`、`dry_create_no_backup`、
`w6_replace_failed`、`w6_rolled_back`、`w6_first_restored`、`w6_second_untouched`。

关键 search 断言：`search_visible`、`search_text_finds`、`search_case_insensitive`、
`search_case_sensitive`、`search_context_lines`、`search_include_filter`、`search_exclude_filter`、`search_regex`、
`search_symbol`、`search_pagination`、`search_invalid_regex`、
`search_catastrophic_rejected`、`search_default_excludes`。

关键 diagnostics 断言：`diag_clean_zero`、`diag_clean_no_reason`、`diag_error_detected`、
`diag_error_location`、`diag_warning_detected`、`diag_missing_not_found`、`diag_user_path_denied`、
`diag_traversal_denied`、`diag_invalid_utf8`、`diag_no_active_scene`。

W6 的注入方式：把第二个目标文件设为 Windows 只读属性，使第一次 `rename`
成功后、第二次 `rename` 返回失败；探针随后读回两个文件，确认第一个被事务备份
恢复、第二个未被改写，最后清除只读属性。这是真实的替换失败，不是测试桩分支。

### 3.2 G1 回归

```powershell
D:\Dev\Python315\python.exe tests\g1_contract.py        # G1 L2 PASS: 32 checks
D:\Dev\Python315\python.exe tests\g1_smoke.py           # 79 passed / 0 failed
```

新工具面下 G1 探针计数为默认 8 / 只读 4 / 写档 6 / 危险档 8；诊断切片后重跑
L2 32/0、L3 79/0，日志 `%TEMP%\g1-smoke-diag-1.log`。
早前 search 切片曾出现一次启动在 `AGENT_DOCK_READY` 前退出（`editor exit=4294967295`，
0 checks），重启后 79/0；这是与 G0 同类的启动抖动，不是工具面断言失败
（`%TEMP%\g1-smoke-search-1.log` 启动失败、`%TEMP%\g1-smoke-search-2.log` 79/0）。

### 3.3 G0 回归

`tests/g0_smoke.py --runs 1` 累计 3 轮完整通过（10/10），原始日志：

- `%TEMP%\g0-g2-attempt-1.log`
- `%TEMP%\g0-g2-attempt-2.log`
- `%TEMP%\g0-g2-attempt-6.log`

三轮性能：

| 轮次 | patch p50/p99 ms | scene p50/p99 ms | 空闲帧 p50/max µs |
|---|---|---|---|
| 1 | 24.072 / 31.998 | 2.186 / 3.295 | 0 / 30 |
| 2 | 26.846 / 36.286 | 1.892 / 2.649 | 0 / 2 |
| 3 | 25.392 / 27.186 | 1.721 / 2.130 | 0 / 13 |

patch p50 均在 30 ms 内；p99 只记录，不是 G0 门槛。

**G0 窗口态启动抖动**：6 次尝试中 3 次完整通过，其余 3 次中 1 次在主契约
`AGENT_DOCK_READY` 前退出、2 次在 frame smoke 启动阶段退出；同一夹具手工启动可正常完成。
这是窗口态编辑器启动的环境抖动，不是本切片代码路径；headless 的 G1/G2 在完成启动后的
断言稳定，但 headless 也偶发启动阶段退出（见 §3.2 的一次 0-check 启动）。
G0 的“3 轮通过”按 3 次完整通过计，不按 6 次尝试全绿计。

## 4. 已知边界

1. **W6 已用真实替换失败覆盖**：只读目标让第二个 `rename` 失败，验证第一个文件回滚；
   不是代码注入的假分支，但仍是 Windows 文件属性相关的用例，Linux/macOS 未跑。
2. **rename 不支持**：`old_path != new_path` 返回 `invalid_patch`，不自动拆成 create+delete。
3. **`base_hashes` 只在变更文件上校验**：已 `already_applied` 的文件不校验基线。
4. **搜索没有索引缓存**：每页都从项目根重新遍历并重新读文件；`cursor` 只跳过匹配数，
   不保存文件游标。超过 4000 个文件时 `truncated=true`，但继续翻页仍会从同一批文件开始，
   无法越过文件上限。
5. **搜索的 glob 是轻量实现**：只支持 `*` / `?`，`**/` 前缀会被剥离；没有完整的
   `**` 跨目录语义，也没有 `.gitignore` 解析。
6. **`symbol` 只覆盖 GDScript 声明关键字**：不覆盖 C++、C#、JSON、`.tscn` 引用等跨语言符号。
7. **正则防护是保守启发式**：拒绝嵌套量词、反向引用和递归模式，但不能证明所有正则
   都不会回溯爆炸；单文件 1 MiB 上限是第二道约束。
8. **L1 原生单测已补（2026-11-30）**：`engine/modules/agent/tests/test_agent.h` 5 组 / 99 断言，
   覆盖参数收敛、能力位/可见性、token 参数摘要、tier 截断、patch 文本与解析；证据见 [05-g1-acceptance.md](05-g1-acceptance.md) §2.1。
9. **诊断已覆盖 10 项真机，但上限未做**：语法通过后跑 `GDScriptAnalyzer`，
   语义错误也统一 `code=parse_error`，没有更细的稳定错误码；`truncated` 当前恒 `false`，
   没有文件数/诊断数上限。分析器会解析依赖以完成类型与继承解析，但不执行 `_init` / `_ready`。
10. **G2 其余项未做**：CodeService、Git checkpoint/restore；
    `specs/` 工具契约生成器已完成，见 [specs/README.md](../specs/README.md)。
11. **G0 窗口态启动抖动**：见 §3.3；后续若要用 G0 做门，需先把启动稳定性单独归因。

## 5. 复现命令

```powershell
# 构建（必须显式关闭 v1 agenthost）
cd D:\godot-master\godot-master
$env:PYTHONPATH="$env:TEMP\scons_pkg"
D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor accesskit=no d3d12=no `
  module_agenthost_enabled=no module_agent_enabled=yes -j6

# 无引擎契约门
cd E:\GitHub\我的项目\godot-agent-v2-wt
D:\Dev\Python315\python.exe tools\check.py
D:\Dev\Python315\python.exe tools\gen-tool-specs.py --check

# G2
D:\Dev\Python315\python.exe tests\g2_smoke.py

# G1
D:\Dev\Python315\python.exe tests\g1_contract.py
D:\Dev\Python315\python.exe tests\g1_smoke.py
```

编译日志：`%TEMP%\agent-build-g2-3.log`（W6 前）、`%TEMP%\agent-build-specs-1.log`
（契约生成器后）、`%TEMP%\agent-build-search-2.log`（搜索切片后）与
`%TEMP%\agent-build-diag-final.log`（诊断分析器后），末尾均为
`scons: done building targets.`。
