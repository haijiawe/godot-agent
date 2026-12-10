# G280 雾港余烬（中文 2D 文字 RPG）

真实模型生成的最小可玩文字 RPG，Godot 4.8，960×540。

## 文件

- 游戏工程：`tests/fixtures/g280-text-rpg/`
- 场景：`tests/fixtures/g280-text-rpg/text_rpg/main.tscn`
- 脚本：`tests/fixtures/g280-text-rpg/text_rpg/main.gd`
- 截图：本目录 `g280-text-rpg-start.png`、`g280-text-rpg-choice.png`、`g280-text-rpg-victory.png`
- 聊天恢复证据：本目录 `g278-chat-restored.png`（强杀重启后的 G278“你好”会话）

## 运行

```powershell
& D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.exe `
  --path E:\GitHub\我的项目\godot-agent-v2-wt\tests\fixtures\g280-text-rpg
```

## 真机验收

`addons/g280_probe` 在生成完成后执行了以下检查，全部 PASS：

- 脚本可解析、场景可加载，根节点为 `Control` / `Main`
- `TEXT_RPG_READY` 启动标记出现
- 点击 `ChoiceA` 进入“第一场遭遇 · 雾中人影”
- 连续三次攻击后出现“胜利结局 · 雾散”，银币 +5
- 运行截图非空，中文正常渲染
- 无头 smoke（`tests/smoke.gd`）：序章、行囊、旧信、面包、火把、观察、战斗、胜利、重开、撤退、失败，全部 PASS

## 生成方式说明

这次先用编辑器内 AgentHost 工具链生成，模型在“先检查工程”阶段反复读取文件，16k token 被截断，未落到 `workspace.apply_patch`；随后改用同一个真实模型直连生成两份文件，再由 Godot 真机跑通上面的验收。也就是说，**游戏内容由真实模型生成，但本次没有走通 AgentHost 的完整工具循环**。聊天持久化另见 `docs/279-chat-store-recovery.md`。
