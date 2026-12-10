# G104：把证据链补到可交付

G103 给了 agent 取证工具，但有五个洞会让“证据”停留在演示层：资产账本仍有 warning、UI 审计不评对比度、输入只到 bridge 层、G101 背景音乐关闭、真人试玩为空。G104 把前四项做成可复现的机器证据，第五项交付采集入口但**不伪造真人数据**。

工具面仍是 **117 个产品工具 / 12 个能力位**；G104 改的是 `tools/` 侧车和 G101 夹具，不新增引擎产品工具。

## 1. 资产账本零警告

`tests/fixtures/g101-project/.agent/assets.toml`：

- 三个字体条目补 `source = "google-fonts/ofl"`；
- 新增 `fonts.orbitron_license`、`fonts.rajdhani_license`，指向 `assets/fonts/OFL-Orbitron.txt`、`OFL-Rajdhani.txt`；
- `tools/asset_audit.py` 先收集所有条目的 `license` 路径，许可文件不再报 `unreferenced`；`.txt/.md` 许可不再报 `unexpected_type`。

```powershell
D:\Dev\Python315\python.exe tools/asset_audit.py audit `
  --root tests/fixtures/g101-project --strict
```

```text
actual_assets=36 ledger_paths=25 errors=[] warnings=[] ok=true
```

单测：`AssetAuditTests.test_license_file_is_not_unreferenced`，断言字体 + 许可条目在 strict 下 `warnings=[]`。

## 2. UI 对比度：真实 1280×720 证据

`tools/ui_audit.py` 增加 WCAG 2.x 对比度：

- 前景 alpha 先与背景合成，再算相对亮度与 `(L1+0.05)/(L2+0.05)`；
- 背景从文本 ink 盒外扩 3px 的环带取中位数，避免把字形本身当背景；控件贴边时回退到内部稀疏网格；
- 字号 ≥24 按大文本 3.0，其余 4.5；报告新增 `contrast_checked`、`contrast_failures`，issue kind=`contrast`；
- CLI 新增 `--min-contrast`、`--large-min-contrast`，`--image` 同时用于取色与红框标注。

真窗口抓取（同一 `1280×720` 视口，`runtime.capture` + `runtime.ui`）：

```text
docs/evidence/g104/g101-title.png       245,553 B
docs/evidence/g104/g101-title-ui.json   17 controls, viewport 1280×720
```

第一次审计发现真实问题：

```text
Version  #4f6479 on #050c19  11px  ratio=3.2  required=4.5
```

`scripts/hud.gd` 把 muted 文本从 `#4f6479` 提到 `#7089a3`（对同一背景 5.4）。重抓后：

```text
contrast_checked=9 contrast_failures=0 issues=[] ok=true
```

证据：`docs/evidence/g104/g101-title-audit.json`、`g101-title-audit.png`（红框版，0 issue 时为空标注）。

## 3. OS 级输入录制

`tools/input_trace.py` 增加 Windows 低级键鼠钩子：

- `WH_KEYBOARD_LL=13` / `WH_MOUSE_LL=14`，独立线程 `GetMessageW`，`SetWindowsHookExW` 安装，`PostThreadMessageW(WM_QUIT)` 停止；
- 键盘 down/up（`vk/scan/flags/injected`）、鼠标移动/左右中键/滚轮（`x/y/button/delta`）；
- `--window-title` 按前台窗口标题 casefold 子串过滤；`--max-os-events` 上限；
- `record --os-input` 把 OS 事件并进 bridge trace；`os-report` 单独汇总；
- 新增 `os-record`：可独立录制，也可 `--launch NullSignal.exe` 直接拉起发布包，窗口关闭或 `--seconds` 到期即停，输出 `os_events` + `os_input`。

```powershell
D:\Dev\Python315\python.exe tools/input_trace.py os-record `
  --launch tests\fixtures\g101-project\build\windows\NullSignal.exe `
  --window-title "Null Signal" --seconds 600 `
  --trace docs\playtests\g101-H1-os.json
```

真实窗口冒烟（用 F24 注入验证钩子链路，**不是人类数据**）：

```text
count=2  types={key_down:1,key_up:1}  keys={F24:2}
injected_events=2  hold_mean_ms=133.7  dropped=0
```

证据：`docs/evidence/g104/os-input-smoke.json`（`injected_events=2` 是诚实标记，不能当真人证据）。

## 4. G101 背景音乐恢复

### 4.1 根因

4.8.beta 自定义编辑器二进制在**多路 WAV 同时活跃**时会原生退出 `-1`（无 GDScript 错误）。隔离实验：

| 场景 | 结果 |
|---|---|
| 1 个 `AudioStreamGenerator`，无 WAV | 60s 稳定 |
| 生成器 + 任意 WAV SFX 播放 | 数秒内 `-1` |
| 1 个 WAV 音乐循环 + 10 个互异 WAV SFX | 60–90s 内 `-1`（随机） |
| 同一批 WAV 只做 1 个音乐 + 1–2 个 SFX | 60s 稳定 |
| WAV 音乐原生 `LOOP_FORWARD` + 同一 SFX 播放器加 `if not playing` 防重入 | 90s 稳定 |
| 发布包（非编辑器）音乐 + 全部 SFX | **152.8s 到 defeat，RC=1** |

结论：编辑器 debug 二进制的音频线程不稳；**发布包是稳定目标**。之前把“长 WAV 边界崩溃”归因于 WAV 本身是误判，真正触发是同一 `AudioStreamPlayer` 高频 `play()` 重启叠加多路活跃流。

### 4.2 修法

`tests/fixtures/g101-project/scripts/game.gd`：

- `MUSIC_ENABLED := true`；恢复 `title/combat/boss.wav` 加载；
- 三条音乐都设 `AudioStreamWAV.LOOP_FORWARD`、`loop_begin/loop_end`，`_setup_audio()` 一次性全部 `play()`；
- `_play_music(track)` 不再 `stop()+play()`，只切三条的 `volume_db`（-12 / -80），避免流边界和重启；
- `_play_sfx(name)` 在 `node.playing` 时不重复 `play()`，避免同一播放器高频重启；
- 自动截图 `_autoplay_capture` / 结算截图改为 `await RenderingServer.frame_post_draw` 后再 `get_image()`；
- 调试开关：`G101_NO_MUSIC=1`、`G101_NO_SFX=1`、`G101_NO_AUDIO=1`、`G101_NO_SHOTS=1`、`G101_ONE_MUSIC=1`。

### 4.3 验收

```text
G101_SELFTEST_PASS 24/24  errors=[]  music_stream=true
release NullSignal.exe --g101-autoplay  152.8s  phase=defeat  RC=1
release NullSignal.exe --g101-autoplay  125s  ALIVE  wave4  three screenshots
```

发布包 152.8s 是“音乐 + 全部 SFX + 真实战斗到死亡”，不是静音。证据：

```text
docs/evidence/g104/g101-selftest.txt       G101_SELFTEST_PASS 24/24, music_stream ok
docs/evidence/g104/g101-release-soak.txt   152.8s phase=defeat RC=1
docs/evidence/g104/g101-release-shots.txt  125s ALIVE, wave3/wave4/boss_sentinel 三张截图
```

边界：编辑器二进制仍可能在 20–120s 随机 `-1`；所有音视频证据以发布包为准，不能用编辑器跑长测。

## 5. 真人试玩：工具就绪，数据为空

真人数据不能由 agent 生成。G104 只补采集入口和文档：

- `os-record` 一条命令拉起发布包并录 OS 键鼠；
- `docs/107` 保留 3 人盲测协议、反馈表、判定标准；
- 当前记录仍是 **未进行**；任何 `injected_events>0` 的 session 都不能算真人。

## 6. 验收命令

```powershell
D:\Dev\Python315\python.exe tests\g103_tools.py
# Ran 10 tests ... OK

D:\Dev\Python315\python.exe tools\asset_audit.py audit --root tests/fixtures/g101-project --strict
# actual_assets=36 ledger_paths=25 errors=[] warnings=[] ok=true

D:\Dev\Python315\python.exe tools\ui_audit.py audit `
  --ui docs/evidence/g104/g101-title-ui.json `
  --image docs/evidence/g104/g101-title.png --min-font 10
# contrast_checked=9 contrast_failures=0 ok=true
```

## 7. 文件

| 文件 | 作用 |
|---|---|
| `tools/asset_audit.py` | 许可文件豁免，strict 零 warning |
| `tools/ui_audit.py` | WCAG 对比度、截图取色、红框 |
| `tools/input_trace.py` | Windows 低级钩子、`os-record`、`--launch` |
| `tests/g103_tools.py` | 10 个无引擎单测（资产许可 + OS 摘要） |
| `tests/fixtures/g101-project/scripts/game.gd` | WAV 原生循环、音量切轨、SFX 防重入、截图 await |
| `tests/fixtures/g101-project/scripts/hud.gd` | muted 文本对比度 3.2→5.4 |
| `docs/evidence/g104/*` | 1280×720 UI 截图/审计、OS 钩子冒烟 |
