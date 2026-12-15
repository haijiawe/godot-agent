# 340 跳过池清点：真实模型探针的 `--settings-file` 不再被陈旧配置顶掉

第六轮全量 `226/252 failed=0 skipped=26` 之后，红已经清零，剩下的 26 条 SKIP 是下一步要交代清楚的部分。这轮没重跑 252 条（约 90 分钟），先静态清点 `tests/*.py` 里全部 29 处 `PROBE_SKIP`，再挑本机网关能覆盖的几条单跑。

## 一、跳过条件的静态台账

29 处 `PROBE_SKIP` 分布在 27 条探针里（`g401` 2 处、`g402` 2 处、`g81` 3 处各算一条），按原因分五类：

| 原因 | 探针 | 性质 |
| --- | --- | --- |
| 导出模板/发布产物 | `g101_autoplay`、`g101_export`、`g81_export_agent` | 真外部缺件（`export_templates` 未安装） |
| 需显式参数 / headful / 浸泡 | `g101_playthrough`、`g303_editor_visibility`、`g60_editor_additive_select`（运行时） | 不进默认回归是设计 |
| 需本机模型网关 | `g236_playtest_model`、`g236_real_image`、`g236_real_media`、`g291_agent_game`、`g296_team_game`、`real_model_e2e`、`g316`–`g328` | 隔离 APPDATA 无 settings 或缺 key 时跳过 |
| npx 缓存缺包 | `g401_mcp_real`、`g402_mcp_ui` | 真外部缺件（`@modelcontextprotocol/server-filesystem`） |
| PATH 无 git | `g76_tools` | 已能自己找到 `D:\Dev\Git\cmd\git.exe`，单跑 196/0 PASS |

没有发现"跳过是因为产品坏了"的条目。`g76_tools` 本机现在单跑直接通过（`G76_GIT=D:\Dev\Git\cmd\git.exe`，`RESULT passed=196 failed=0`）。

## 二、`--settings-file` 被陈旧配置顶掉（探针缺陷）

`g236_real_image.py` / `g236_real_media.py` / `g236_playtest_model.py` 原来是：

```python
if not state.get("configured", False) and args.settings_file:
```

只要编辑器里已经有一份配置（本机 `%APPDATA%` 里那份指向早已退出的 mock 端口），显式传入的 `--settings-file` 就被整段忽略：探针拿旧端点去请求，超时后把失败算到真实模型头上。改成 `if args.settings_file:` 后，显式设置文件总是通过 `agent/ui_command configure` 应用（只在内存里，不写回 EditorSettings）。

## 三、`attachments_sent_last` 读错了字段

`g236_real_media.py` 用 `attachments_sent_last` 判断附件有没有送出去。这个字段是**最后一个请求**的计数：模型第一步收到 PDF/音频后选择去调工具，后续步骤 `attachments_sent_last` 就回到 0，于是报 `FAIL attachments_sent_last=0`。附件实际已在第一请求送出，引擎提供的是整回合累计的 `attachments_sent`。改为优先读 `attachments_sent`，只有旧状态里没有该键时才退回 `attachments_sent_last`。

## 四、证据

本机网关 `http://127.0.0.1:3425/v1/chat/completions` 在线，模型 `trae-cn/deepseek-v4.1-flash-max`，临时设置文件放在 `%TEMP%\probe-live-settings.tres`（不入库）。

| 命令 | 结果 |
| --- | --- |
| `g236_real_image.py --headless --settings-file ...` | `G236_REAL_RESULT=PASS checks=10 failed=0` |
| `g236_real_media.py --headless --settings-file ...` | `G236_REAL_MEDIA_RESULT=REPORT transport=3/3 understanding=0/3 unsupported=3`，exit 0 |
| `g236_playtest_model.py --headless --settings-file ...` | 两次都 `FAIL checks=22`：第一次模型完成 `playtest.run`（5 步全过）但 8 步预算内没调 `task.verify`，任务停在 `verifying`；第二次 8 步都花在勘察，没碰 `playtest.run`。模型行为波动，不是引擎回归；隔离跑里它仍按 `PROBE_SKIP` 计 |
| `g76_tools.py` | `RESULT passed=196 failed=0` |

## 五、边界

- `--settings-file` 只在显式传入时覆盖；不传时保持原行为（已配置则用编辑器当前配置）。
- `attachments_sent` 缺失时退回 `attachments_sent_last`，旧状态结构不炸。
- 这轮没有改引擎 C++，没有重编二进制，没有重跑全量 252 条；26 条 SKIP 的权威名单仍以隔离全量跑的日志为准。
- `g236_playtest_model` 的两次 FAIL 依赖模型是否在 8 步内调用 `task.verify`，不作为产品回归结论。
