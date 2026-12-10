# G101 真人试玩套件（未由 agent 冒充）

> 状态：**套件已就绪，真人记录为空**。`Null Signal` 的自动门槛由机器人完成；本文件只规定怎么让真人玩、记录什么、怎么判定，不包含任何虚构的真人数据。

## 1. 为什么单独做这一步

自动机器人只能证明“规则闭合、输入链路通、没有脚本错误”，不能证明“人愿意玩、看得懂、难度不劝退”。G101 把真人试玩列成独立交付，至少需要 3 名未参与实现的试玩者、每人 1 次完整流程；没有记录就明确写“未完成”，不拿 `human_verified=false` 的遥测冒充。

## 2. 构建与运行

使用导出包，不要用编辑器：

```text
tests/fixtures/g101-project/build/windows/NullSignal.exe
```

当前交付包：**68,091,568 B**，SHA-256 `5C06382D375A4BC852EB22839C09524ADCA2336483FF7EBD28D5B12FDA7737FB`。把这个单文件复制到一台**没有 Godot、没有本项目源码**的 Windows 机器或干净目录，双击运行。首次启动会创建：

```text
%APPDATA%\Godot\app_userdata\Null Signal G101\
  g101_save.json
  g101_save.json.bak
  g101_telemetry.jsonl
  g101_selftest.json   # 仅 --g101-selftest 时写
```

G104 起包内背景音乐为 WAV 原生循环（title/combat/boss 三轨切换）。**长音频验收只认发布包**：`NullSignal.exe --g101-autoplay` 已跑 152.8 秒到 defeat，音乐 + 全部 SFX 全程存活；4.8.beta 编辑器二进制在多路 WAV 下仍可能随机原生退出，不要用编辑器跑长测。

如果只想验证包能启动，不进入试玩：

```powershell
.\NullSignal.exe --headless -- --g101-selftest
```

退出码 0 且 `g101_selftest.json` 的 `ok=true` 才算包完整。

## 3. 盲测协议

1. 不提前讲解操作。只告诉试玩者“这是俯视角射击，目标是在 8 波里活下来”，让他自己看标题页与设置。
2. 第一次进入游戏时开始计时；标题页停留不计入通关时长，但记录是否找到开始按钮。
3. 允许死亡后重试；记录**第一次通关/第一次死亡**两个时间点，不要只记最好成绩。
4. 观察者只记录，不提示敌人机制、不代打、不调难度。试玩者主动问操作时可以回答键位，但要标注“被提示过”。
5. 结束后按第 4 节表单逐项填写；能录屏就录屏，不能就记录死亡波次与最后画面。

## 4. 反馈表

每位试玩者一份，复制到新的 Markdown 或表格里填写。

| 字段 | 记录 |
|---|---|
| 试玩编号 | H1 / H2 / H3 |
| 日期与机器 | 例：2026-12-04 / Win11 / 核显 |
| 输入设备 | 键盘 / 手柄 / 键鼠 |
| 是否玩过双摇杆/弹幕游戏 | 从没 / 偶尔 / 经常 |
| 是否被提示操作 | 否 / 是（哪一步） |
| 首次找到开始按钮 | 是 / 否，耗时 __ 秒 |
| 第一次死亡 | 波次 __，时间 __ |
| 第一次通关 | 是 / 否，时间 __ |
| 通关难度 | NORMAL / HARD |
| 帧率体感 | 流畅 / 偶尔卡 / 明显卡 |
| 画面可读性 1–5 | __（1=看不清自己和子弹，5=一眼分清） |
| 难度曲线 1–5 | __（1=突然劝退，5=每波都能感到进步） |
| 音效/音乐 1–5 | __ |
| 是否愿意再玩一局 | 是 / 否 / 看情况 |
| 最劝退的一波 | 波次 __，原因 __ |
| 最爽的一刻 | __ |
| 阻塞性 bug | 无 / 有（复现步骤） |
| 其他意见 | __ |

## 5. 判定标准

专业下限不是“所有人都通关”，而是：

- 3 人中至少 2 人能在 **不死档重试 ≤ 2 次** 的前提下通关 NORMAL；
- 首次通关时长落在 **5–8 分钟**；低于 3 分钟说明内容量不足，高于 10 分钟说明普通玩家被卡住；
- 没人因为“看不清自己/子弹/敌人”而死亡；可读性评分 ≥ 4；
- 没人遇到阻塞性 bug（卡死、存档丢失、窗口失焦不暂停、退出残留进程）；
- 至少 1 人愿意再玩一局；难度曲线评分 ≥ 3.5。

任一项不达标，G101 只能算“自动验收通过”，不能对外说“达到专业下限”。

## 6. 记录归档

试玩结束后把表单放到 `docs/playtests/`（不存在就新建），文件名 `g101-H1-YYYYMMDD.md`；同时保留该次 `g101_telemetry.jsonl` 与录屏。遥测里有 `run_start / wave_start / wave_clear / player_hit / run_victory / run_defeat`，可用于核对试玩者填写的波次与时长，但**不能替代**表单。

如果想让机器同时留下 OS 级键鼠证据，用 `os-record` 拉起发布包（由真人实际按键，agent 不代打）：

```powershell
D:\Dev\Python315\python.exe tools\input_trace.py os-record `
  --launch tests\fixtures\g101-project\build\windows\NullSignal.exe `
  --window-title "Null Signal" --seconds 900 `
  --trace docs\playtests\g101-H1-YYYYMMDD-os.json
```

`os_events` 是真实键鼠（`injected=false`）；如果文件里出现 `injected_events>0`，说明有工具注入，**不能当真人证据**。G104 的 `docs/evidence/g104/os-input-smoke.json` 就是注入冒烟，只证明钩子链路通。

当前记录：

| 编号 | 日期 | 结果 | 备注 |
|---|---|---|---|
| — | — | **未进行** | 需要真实人类；agent 不冒充 |

## 7. 自动预检（不等同真人）

同一交付包已经通过自动门槛，作为真人试玩前的入场检查，不替代本文件任何一项：

- `g101_professional_floor.py` headless **73/0**、headful **79/0**；
- `g101_export.py` **16/0**，干净目录自检 **24/24**；
- 导出包无作弊 autoplay **421.8 秒真实通关**（wave 8、HP 90/200、score 94,320、kills 103，`g101_autoplay.py` 12/0），日志见 `docs/evidence/g101/`；
- G104 发布包音乐 + SFX 152.8 秒到 defeat，125 秒带截图运行存活；见 `docs/110`；
- G104 真窗口 UI 对比度 9 项文本 `contrast_failures=0`，见 `docs/evidence/g104/g101-title-audit.json`。

真人试玩仍必须按第 3–5 节执行，记录为空就写“未完成”。
