# G101 专业下限：Null Signal

> 状态：**自动门槛全部通过（73/79 floor、导出 16/0、`g101_autoplay.py` 12/0 与发布包 421.8 s 无作弊通关）；真人试玩仍待真实人类完成**。
> G100 是“能玩通”的垂直切片；G101 把同一套规则扩到 5–8 分钟、真实资产、Windows 导出与平台级 QA，并把“专业下限”拆成可执行的门槛，而不是一句形容词。

## 1. 目标与非目标

G101 要回答三个问题：

1. **内容量**：一个没玩过的人，从标题页到通关，是否真的有 5–8 分钟可玩内容，而不是靠拖时间。
2. **交付形态**：是否能导出一个不依赖编辑器、不依赖源码目录的 Windows 可执行文件，并在干净目录跑完自检。
3. **质量下限**：输入、碰撞、暂停、存档、音频、焦点丢失、窗口缩放、退出清理是否有可重复的自动判据；真人试玩是否愿意再玩。

非目标：商业级美术、联网、关卡编辑器、多平台主机认证。G101 不拿“工具数量”或“代码行数”冒充专业度。

## 2. 内容与节奏

| 项 | 值 |
|---|---|
| 波次 | 8 波，固定顺序，NORMAL / HARD 两档 |
| 敌人 | chaser / spitter / brute / sentinel（mini-boss）/ warden（final boss） |
| 总生命 | 约 46,880（NORMAL 基准） |
| 目标时长 | 5–8 分钟（发布包 bot 421.8 s 通关，见第 9 节） |
| 玩家 | HP 200、移速 285、伤害 27、射速 0.22 s、冲刺 0.16 s / CD 1.15 s、受击无敌 0.72 s |
| 掉落 | 普通敌人 22% 掉落；repair +55 HP；overdrive 7 秒 |
| 波次治疗 | NORMAL +30 / HARD +15 |

波次表：

| 波 | 组成 | 设计意图 |
|---|---|---|
| 1 | 8 chaser | 教会移动、自动瞄准、拾取 |
| 2 | 10 chaser + 3 spitter | 引入远程压力 |
| 3 | 6 chaser + 3 brute + 3 spitter | 首次要求目标优先级 |
| 4 | sentinel + 4 chaser + 2 spitter | mini-boss，弹幕与杂兵同时存在 |
| 5 | 10 chaser + 4 spitter + 2 brute | 密度峰值前的喘息 |
| 6 | 8 chaser + 4 spitter + 4 brute | 资源与走位同时吃紧 |
| 7 | sentinel + 8 chaser + 4 spitter | 第二次 mini-boss，不允许站桩 |
| 8 | warden + 8 chaser + 4 spitter | final boss，二阶段 12 发弹幕 |

生成规则：`INITIAL_SPAWNS=6`、`SPAWN_INTERVAL=2.0`、`SPAWN_BATCH=2`、`MAX_ACTIVE=7`；第一波特殊一次生成 8 个，保证自检的 `wave_one_enemies >= 8`。Boss 立即生成，其余进 `spawn_queue`，场上活敌达到 7 时暂停补充。

## 3. 玩家与反馈

- 自动瞄准最近敌人；射击、受击、冲刺、拾取、波次、boss 阶段、胜负都有独立音效。
- 冲刺有无敌帧；受击有 0.72 秒 i-frames 与屏幕抖动；低血时 HUD 变红。
- 标题页可选 NORMAL / HARD；设置含音量、屏幕抖动、失焦自动暂停；有 Continue 时优先读档。
- 暂停、胜负、重试、返回标题都是真实状态，不是弹窗占位。
- 存档 `user://g101_save.json`，写 `.tmp` → 轮换 `.bak`；损坏存档隔离为 `.corrupt` 后继续启动。
- 遥测 `user://g101_telemetry.jsonl`：run_start / wave_start / wave_clear / player_hit / boss_phase / run_victory / run_defeat / focus_pause；用于复盘，不替代真人表单。

## 4. 真实资产管线

`tools/generate_assets.py` 是纯标准库 Python（无 PIL / numpy / scipy / ffmpeg），自带 PNG 编码器与 `wave` WAV 合成器；所有资产可由一条命令重建：

```powershell
D:\Dev\Python315\python.exe tools\generate_assets.py
```

产出：

| 类别 | 内容 |
|---|---|
| sprites | player、chaser、spitter、brute、sentinel、warden、双方子弹、repair / overdrive 拾取 |
| backgrounds | arena 1280×720、title 1280×720 |
| ui | 9-patch 面板、按钮 normal / hover / pressed、血条底 / 填充 |
| audio/sfx | shoot / hit / hurt / dash / pickup / wave / ui / boss_phase / victory / defeat，共 10 个 |
| audio/music | title 40.0 s、combat 30.97 s、boss 19.46 s，三条循环 |
| fonts | Orbitron、Rajdhani Medium / SemiBold，附 OFL 许可原文 |

运行时加载 PNG / WAV / TTF，构建 `Theme` 与 `StyleBoxTexture`；HUD 使用真实字体和 9-patch，不再用 `draw_*` 画 UI。背景音乐当前**默认关闭**：本机 4.8.beta custom build 在长 WAV 音乐的播放/循环/切轨路径上会原生崩溃（exit `-1`，无脚本错误、无引擎日志、无 WER 事件）；原生 loop、手动 `seek()` seam、`stop()+play()` seam、每轨独立 `AudioStreamPlayer` 四种方案均在 50–100 s 内复现。音乐 WAV 与生成器仍保留在资产管线中，可由未来引擎版本重新启用；当前交付只播放 SFX，不把“音乐已完美”写成事实。

## 5. Windows 导出

`export_presets.cfg` 的 `Windows Desktop` preset：

- 输出 `build/windows/NullSignal.exe`
- `binary_format/embed_pck=true`（单文件，无独立 `.pck`）
- `debug/export_console_wrapper=1`
- icon `res://icon.svg`

导出命令：

```powershell
D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.exe --headless --verbose --path tests\fixtures\g101-project --export-release "Windows Desktop" build\windows\NullSignal.exe
```

本轮导出稳定性实测：不加 `--verbose` 时 headless 导出多次在 banner 后 exit `-1`；加 `--verbose` 后 `g101_export.py` 连续通过。这是 harness 的已知规避，不是“引擎导出已完全稳定”。

包内自检：

```powershell
.\NullSignal.exe --headless -- --g101-selftest
```

判据：退出码 0、stdout 含 `G101_SELFTEST_PASS`、`G101_GAME_READY commands=0`、无 `SCRIPT ERROR` / `ERROR:` / `leaked at exit`、报告里的 `exe` 等于被复制的干净目录路径、`checks >= 24`、单文件且文件尾为 `GDPC`。

## 6. 自动验收矩阵

| 层 | 脚本 | 覆盖 | 通过判据 |
|---|---|---|---|
| 规则/UI/存档 | `tests/g101_professional_floor.py` | 标题点击、移动、自动射击、冲刺、i-frames、暂停、难度、8 波、双 boss、胜负、重试、存档轮换/损坏恢复、遥测、失焦暂停、窗口缩放、metrics、干净退出、无脚本错误 | 全部 PASS，0 FAIL |
| 真窗口 | 同上 `--headful` | 真实窗口标题页与 gameplay 截图 | PNG 1280×720、>30 KB、非纯色 |
| 无作弊通关 | `tests/g101_playthrough.py --policy kiter` | 只发 `runtime.input`，不调用任何 `g101_*` 作弊命令；强制 victory / wave 8 / hp>0 / score>0 / run_time>=300 | 真实击杀通关，不是脚本改状态（编辑器构建长跑见 §8） |
| 发布包通关 | `tests/g101_autoplay.py`（默认跑导出包） | 游戏内 bot 读取真实场景，驱动同一套玩家移动/冲刺/自动瞄准，无 runtime、无 `g101_*` 作弊命令；判据同 kiter | **12/0；421.8 s、wave 8、HP 90、score 94,320、kills 103、victory** |
| 导出包 | `tests/g101_export.py` | 导出、复制到干净目录、包内 selftest、单文件/尾部 GDPC/大小 | 见第 5 节 |
| 资源重建 | `tools/generate_assets.py` | 从零重建全部 PNG/WAV | 输出 `G101_ASSETS_OK`，游戏可加载 |

## 7. 平台级 QA 清单

自动与人工共同覆盖：

- 启动：标题页可点击、Continue 只在有存档时出现、难度按钮不重叠。
- 输入：键盘 WASD / 方向键、Space/Shift 冲刺、Esc/P 暂停、手柄 D-pad / 左摇杆 / A/右肩 / Start。
- 窗口：1280×720 基准、拉伸到非 16:9 不裁 HUD、失焦自动暂停、焦点回来不跳帧。
- 音频：SFX（射击/命中/受伤/冲刺/拾取/波次/boss 阶段/胜负）不爆音、静音设置立即生效、退出无残留流；背景音乐默认关闭（见 §8）。
- 存档：首次写、覆盖写、`.bak` 回滚、`.corrupt` 隔离、Continue 读取正确波次与分数。
- 退出：标题退出、暂停退出、胜负退出、窗口关闭都走 `_exit_tree()` 清理，进程 0 退出。
- 性能：60 tick、1280×720、场上 7 敌 + 双方子弹，编辑器与导出包都不出现持续掉帧。
- 包体：单文件、无外部 `.pck`、干净目录可运行。

## 8. 已知边界与诚实声明

- **真人试玩未完成**：`docs/107-g101-playtest-kit.md` 的表单仍为空，agent 不冒充真人，也不写“3 名玩家已通过”。
- **背景音乐默认关闭**：本机 4.8.beta custom build 在长 WAV 音乐的播放/循环/切轨路径上会原生崩溃（exit `-1`，无 `SCRIPT ERROR`、无引擎日志、无 WER 事件）。已实测：原生 loop、手动 `seek()` seam、`stop()+play()` seam、每轨独立 `AudioStreamPlayer` 四种方案都会在 50–100 s 内复现。因此 `game.gd` 的 `MUSIC_ENABLED=false`，只保留 SFX；音乐 WAV 仍在资产管线里（可被未来引擎版本重新启用），但当前交付不播放。这是已知引擎边界，不是“音频已完美”。
- **编辑器构建不适合长跑**：带头带 AgentHost/编辑器停靠的 editor `.exe` 在当前 4.8.beta custom build 上会在 20–130 s 内随机 exit `-1`（无日志、无 WER；G100 同样复现），因此不再拿 editor 构建的 kiter 长跑当最终证据。**最终 5–8 分钟通关证据改用导出的 release 包**（`build/windows/NullSignal.exe`），同一份 `game.gd` 规则、无 runtime、无作弊；editor 构建只用于 73/79 项短时规则/UI 验收。
- **kiter 423.4 s 历史记录仍有效**：那是 editor 构建在 HUD 最终润色前跑出的真实 headful victory（`docs/evidence/g101/kiter-423s-history.txt`，wave 8 / HP 128 / score 94,320 / 10 项 0 失败）；它证明规则可通关，但不作为最终发布包稳定性证据。发布包 421.8 s 通关见 §9.5。
- **RPC 端点长跑**：AgentHost `runtime` 的 peer 在部分长跑中会被重置；验收驱动已改为持久 TCP + 自动重连（最多 20 次，间隔 0.25 s），游戏状态不丢。根因在 `runtime_server.cpp` 的 peer 状态处理，修复需要重编引擎；本轮以“游戏逻辑零崩溃 + 驱动可恢复”为交付边界，不把驱动重连说成游戏崩溃。
- **`.console.exe` 退出码不可作为崩溃判据**：Windows 控制台包装器会在正常退出时返回 `-1`，所有长跑改用 GUI `.exe`。
- **导出包在 `%TEMP%` 下的 embedded pck 检测**：同一文件在普通目录可运行，在部分 `%TEMP%` 子目录会报找不到 pck；干净目录验收使用临时目录（`tests/fixtures/g101-project/build/clean-test/`，验收后已清理），不把 `%TEMP%` 当唯一判据。
- **音乐循环**：已放弃运行时循环/切轨（四种实现均在本机 4.8.beta 上复现原生崩溃），当前 `MUSIC_ENABLED=false`；详见上一条。SFX 路径稳定。

## 9. 最终验收记录

> 本节只写实际跑过的结果；未跑或未通过的项目明确写“未完成”。

### 9.1 规则 / UI / 存档 / 平台钩子

| 命令 | 结果 | 证据 |
|---|---|---|
| `python tests/g101_professional_floor.py --exe ...x86_64.exe` | **73 PASS / 0 FAIL** | `docs/evidence/g101/floor-headless.txt` |
| 同上 `--headful --keep` | **79 PASS / 0 FAIL**，实机 60 fps | `docs/evidence/g101/floor-headful.txt` |
| headless metrics | p95 **24.2 ms**，122 帧，内存 **63.4 MB** | `G101_METRICS` |
| headful metrics | p95 **39.2 ms**，60 fps，内存 **62.0 MB** | `G101_METRICS` |

覆盖：标题点击、难度切换、移动、自动射击、击杀计分、冲刺与 CD、受击 i-frames、八波全部生成、Sentinel/Warden 追踪、两个 boss 的半血阶段与 phase2 杂兵、存档/备份/损坏恢复、失焦暂停、窗口缩放、设置、遥测、metrics、胜利/失败/重试、干净退出、无脚本/引擎错误、无对象泄漏。

### 9.2 真窗口截图

| 文件 | 内容 | 大小 |
|---|---|---|
| `docs/evidence/g101/g101-title.png` | 真实窗口标题页：Orbitron 标题、难度、设置、无存档时 Continue 隐藏 | 243,431 B |
| `docs/evidence/g101/g101-gameplay.png` | 发布包 wave 3 实战：HUD、血条、分数、敌我 sprite、掉落与粒子 | 162,828 B |
| `docs/evidence/g101/g101-boss-sentinel.png` | wave 4 Sentinel：金色 mini-boss 条、WAVE 4/8 banner、场内杂兵 | 167,869 B |
| `docs/evidence/g101/g101-boss-warden.png` | wave 8 Warden：红色 final boss 条、弹幕、杂兵、objective “break the boss” | 175,824 B |
| `docs/evidence/g101/g101-wave8.png` | wave 8 开场：满血/分数与 boss 入场 | 172,681 B |
| `docs/evidence/g101/g101-victory.png` | **发布包真实通关（`g101_autoplay.py` 产出）**：SIGNAL SECURED、SCORE 94320、TIME 07:01.8、WAVE 8/8、HULL 90/200 | 92,138 B |

### 9.3 Windows 导出与干净目录自检

| 检查 | 结果 |
|---|---|
| `python tests/g101_export.py --exe ...x86_64.exe --keep` | **16 PASS / 0 FAIL** |
| 导出 | `NullSignal.exe`，**68,088,208 B**，单文件、尾部 `GDPC`、无外部 `.pck` |
| 干净目录 selftest | 退出码 0，`G101_SELFTEST_PASS`，24 项检查全过 |
| 包内依赖 | `G101_GAME_READY commands=0`；无 `AgentHost` 单例错误 |
| 清理 | 无 `ERROR:`、无 `SCRIPT ERROR`、无 `leaked at exit` |
| 报告归属 | `g101_selftest.json` 的 `exe` 等于被复制的 staged 路径 |

### 9.4 资源重建

`D:\Dev\Python315\python.exe tools\generate_assets.py` → `G101_ASSETS_OK`，全部 PNG / WAV / 字体许可可重建。

### 9.5 无作弊通关（游戏内 bot，不是真人）

**`g101_autoplay.py` 实测（最终交付包）：12 PASS / 0 FAIL，421.8 秒 victory，wave 8，HP 90/200，score 94,320，kills 103，damage taken 823，exit 0。**

- 目标：`tests/fixtures/g101-project/build/windows/NullSignal.exe`（**导出的 release 包，不是 editor 构建**），启动参数 `-- --g101-autoplay`，无 `runtime` 端点、无 `g101_*` 作弊命令。
- bot 在 `game.gd` 内读取真实 `enemies/projectiles/pickups/boss`，把移动与冲刺意图交给同一个 `player.gd`；射击仍是玩家自动瞄准、同一伤害/射速/冷却，碰撞、掉落、波次、boss 阶段全部走正式逻辑。
- 判据由 `tests/g101_autoplay.py` 解析 `user://g101_autoplay.json`：victory=true、phase=victory、wave=8、hp>0、score>0、300≤run_time≤480、exit 0、无脚本/引擎错误、截图存在；本轮 12 项全过。
- 证据：日志 `docs/evidence/g101/autoplay-victory.txt`，结果 `"run_time":421.8,"wave":8,"hp":90.0,"score":94320,"kills":103,"damage_taken":823.0,"victory":true`；截图 `docs/images/g101-victory.png`（1280×720，TIME 07:01.8、HULL 90/200）。
- 早前同一 exe 的手动直跑 427.5 秒 / HP 175 记录保留在 `docs/evidence/g101/autoplay-427.5-history.txt`；交付以本轮 harness 的 421.8 秒为准。
- 早前 editor 构建的 kiter 423.4 秒通关记录保留在 `docs/evidence/g101/kiter-423s-history.txt`（wave 8、HP 128、score 94,320、10/0 检查），作为规则可通关的历史证据；不作为发布包稳定性证据。

### 9.6 真人试玩

**未完成。** 需要真实人类按 `docs/107-g101-playtest-kit.md` 填写；agent 不冒充、不伪造 3 人记录。当前只能对外说“自动门槛通过，真人待测”。
