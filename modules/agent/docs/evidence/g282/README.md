# G282 真实工程二改：PvZ 双发射手

日期：2026-12-10  
工程：`E:\GitHub\我的项目\pvz-godot-test`（源 `01821/godot-pvz`，Godot 4.3 GDScript，Godot 4.8 打开）  
测试目标：让真实模型在现成工程里新增第四张卡“双发射手”，一次攻击连发两颗豌豆，阳光 200、冷却 3 秒、生命 100，原有三张卡行为不变。

## 结果

- 最终真机验证：`PVZ_RESULT=PASS`，36 项检查全过，0 失败。
- 关卡 1 卡片栏出现第 4 张卡；阳光从 250 扣到 50（200 消耗）。
- 点击卡片、点击格子后种下 `PeaShooter` 实例，`shots_per_volley=2`。
- 同一攻击帧生成 2 颗豌豆，位置 x=32 和 x=48，水平错开 16 px。
- 截图：`pvz-repeater-cards.png`、`pvz-repeater-planted.png`、`pvz-repeater-fire.png`。

## 模型轨迹

模型：`trae-cn/deepseek-v4.1-flash-max`，OpenAI 兼容网关 `127.0.0.1:3425`。  
会话：`chat_3`，54 条消息，32 次工具调用：

| 工具 | 次数 |
|---|---:|
| `workspace_apply_patch` | 10 |
| `workspace_write` | 4 |
| `workspace_read` | 8 |
| `workspace_search` | 10 |

模型成功落盘 6 个既有文件/新资源：

- `Globals/CardTypeManager.gd`：新增 `Repeater` 枚举。
- `resource/Cards/cardRes.gd`：新增 `shots_per_volley: int = 1`。
- `Scenes/Plants/plant_template.gd`：新增 `shots_per_volley`。
- `Scenes/Manager/hand_manager.gd`：实例化时复制 `card_res.shots_per_volley`。
- `Scenes/Plants/pea_shooter.gd`：按 `shots_per_volley` 循环生成豌豆，偏移 `i * 16`。
- 新建 `resource/Cards/card_repeater.tres` 与 `Scenes/Cards/Repeater/repeater.tscn`。

唯一没完成的是 `Scenes/levels/level_1.tscn`：模型连续提交的 unified diff 都被 `invalid_patch` 或 `expected hunk header` 拒绝。模型之后反复 `workspace_search`/`workspace_read` 试图定位行号，32 次调用耗尽，没有给出最终总结。

关卡的三处改动最后由 Agent 的 `workspace.write` 整文件写入完成：

1. `load_steps=24` → `25`；
2. 增加 `Repeater` 卡片的 `ext_resource`；
3. `UI.card_list` 追加 `Repeater`，并在 `CardUIList` 下实例化 `Repeater` 节点。

这不是模型补丁成功，记录在此，作为 `workspace.apply_patch` 对 `.tscn` 过于敏感的实证。

**补充（G283 纠正）**：上一轮 prompt 明确写了“level_1.tscn 很大，不要整文件重写，只用 `workspace.apply_patch` 做三处最小补丁”。所以上一轮模型不用 `workspace.write` 有提示诱导成分。G283 把这句删掉、明确允许整文件重写后重跑，模型仍然 0 次写操作；干净重跑见 `docs/evidence/g283/`。

## 视觉

模型原样复用了豌豆卡贴图，第四张卡在画面上仍是“100 + 单头豌豆”。验证后用参考图生成了新的双头豌豆卡面，并做了冷却暗色版：

- `textures/Images/Card/card_repeater.png`
- `textures/Images/Card/card_repeater2.png`

卡面文字为 200，图案为两个并排豌豆头；原三张卡贴图未改。

## 验证命令

```powershell
Get-Process godot.windows.editor* -ErrorAction SilentlyContinue | Stop-Process -Force
& 'D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe' `
  --path 'E:\GitHub\我的项目\pvz-godot-test' --editor --agent-allow-danger `
  --log-file "$env:TEMP\pvz-verify.log"
```

验证脚本在 `addons/pvz_verify/plugin.gd`，设置 `PVZ_VERIFY_RUN=1` 后自动执行；它不调用模型，只做静态检查和真机操作。

## 聊天历史

同一存档 `agent_chats_e0bf4025a854.json` 当前包含 3 个会话、127 条 tool 消息，坏 JSON 0 条（见 `chat-history-check.txt`）。`chat_store` 的截断修复后，重开编辑器不再出现 `Unterminated string`，旧会话可继续加载。
