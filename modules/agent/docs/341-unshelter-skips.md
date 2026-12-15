# 341 把 SKIP 池往外扒：隔离环境、npx 缓存与聊天探针截图路径

接 docs/340。这轮不再只清点，直接去跑被跳过的探针，把“跳过其实是探针/隔离环境写错”的修掉，把真问题记下来。

## 一、隔离环境把外部只读资源也藏了

`run_all.isolated_env()` 原来把 `APPDATA/LOCALAPPDATA/XDG_*` 全指到临时目录，连机器上已装好的 `%APPDATA%\Godot\export_templates` 也看不见，于是 `g101_export` 在没有模板的假象里 skip。现在隔离时会为 `export_templates` 建目录链接（symlink，失败退回 `mklink /J`），只把这份只读模板引进来。

- 单跑 `g101_export`：`G101_EXPORT_CHECKS=16 FAILED=0`、`G101_EXPORT_RESULT=PASS`，并在夹具里产出 68 MB 的 `NullSignal.exe`。
- 隔离跑 `run_all --filter 'g101_export|g401_mcp_real|g402_mcp_ui'`：**3/3 PASS，skipped=0**（5.5s / 4.5s / 6.5s）。

## 二、g401 / g402：npx 缓存本来不在隔离路径里

`npx -y @modelcontextprotocol/server-filesystem --help` 把官方 filesystem server 装进了 `npm_config_cache` 下的 `_npx`（约 1 个包）。两个探针原来只认 `LOCALAPPDATA\Doubao\...\_npx` 这个写死路径，隔离一换 `LOCALAPPDATA` 就找不到。`find_server_entry()` 改为先看 `npm_config_cache/_npx`，再看原来的 `LOCALAPPDATA` 路径。两者单跑和隔离跑都 **PASS**（g401 14 项全过，g402 全过）。

## 三、g316–g328：给隔离 appdata 递一份模型设置

新增 `AGENT_PROBE_LLM_SETTINGS=<editor_settings-*.tres>`：`isolated_env()` 在设置了这个环境变量时把文件复制成隔离 appdata 的 `Godot/editor_settings-4.8.tres`。本机网关 `127.0.0.1:3425` 在线时用它就能让 headful 聊天探针真正读到模型，而不是因为“隔离目录没有 settings”跳过。

顺带修掉一个被 SKIP 遮住的探针 bug：g316–g328 里 12 个文件把截图路径写死成 `app_userdata/G314 Ecology/agent/<name>`，而共用的 `%TEMP%/g314_ecology/project` 来自 `benchmarks/fixtures/g11-project`，工程名是 `G11 Native Benchmark`，所以即使跑起来也会报 `missing screenshot`。改为 `_app_file(name)`：先看旧路径，不存在就在 `app_userdata/*/agent/<name>` 里按修改时间找最新的。

带种子设置隔离跑 13 条的结果（`-j 1 --timeout 240`）：

| 结果 | 探针 |
| --- | --- |
| PASS | `g316_chat_live`、`g317_chat_tools`、`g318_chat_editor_receipt`、`g322_retry2` |
| FAIL | `g319_chat_think`（模型流式无思考增量，`preview moved while streaming`/`live state shown`/`folded away` 红）、`g320_chat_chrome`（详情模式循环后状态未恢复）、`g321_retry`（第一轮等待超时）、`g323_chat_fold`（第一轮 240s 超时） |
| 未跑完（手动停止） | `g324_chat_polish`（240s 超时）、`g325`–`g328`（被后续超时拖住，未得出结果） |

这些失败依赖真实模型是否产出思考/重试事件与本机网关的时延，属于下一轮要逐条看的 UI/模型交互问题，没有在本轮改产品代码。

## 四、g101_autoplay：跳过消掉后暴露真实平衡问题

无作弊自动游玩在隔离 APPDATA（默认 `NORMAL`）下打到第 8 波 Boss，355.5 s 阵亡（`waves_cleared=7`、`kills=97`、`score=71120`），12 项检查 4 项红；在真实 APPDATA 的存档难度 `HARD` 下第 4 波 151 s 阵亡。这是“发布版可被无作弊机器人打通 5–8 分钟”的门禁第一次真正被跑到，结论是当前 `g101-project` 夹具的 Bot/数值还过不了，不是探针假红。

## 五、g303 与仍是 SKIP 的条目

- `g303_editor_visibility --headful`：**6/6 PASS**；run_all 仍按 headless 跳过（默认回归不开窗口）。
- `g236_real_image` 10/10 PASS、`g236_real_media` REPORT `transport=3/3 understanding=0/3`（docs/340）。
- 仍属真实外部/设计缺口：`g81_export_agent`（`bin\godot.windows.template_debug.x86_64.exe` 早于 agent 桥，需要 `scons target=template_debug` 重编）、`g101_playthrough`（浸泡测试，需显式 `--seconds`）、`g291_agent_game`/`g296_team_game`（`--manual` 的 20–40 分钟真模型长跑）、`real_model_e2e`（需 `REAL_MODEL_API_KEY`）、`g316`–`g328` 默认无种子时仍 SKIP。

## 六、证据与边界

- 改动校验：`tools/check.py` 七步 OK（278 py）。
- 这轮没有改引擎 C++、没有重编二进制；`run_all` 隔离改动只增加环境准备，不改变探针判定。
- 没有重跑全量 252 条；上面所有 PASS/FAIL 都是隔离单跑或 `--filter` 子集结果。
