# G288 真实模型画史莱姆对话

模型：`trae-cn/deepseek-v4.1-flash-max`  
端点：`http://127.0.0.1:3425/v1/chat/completions`  
项目：临时拷贝的 `g76-project`，新增 `art/`  
结果：8 步、11 次工具调用、2 张预览进入模型、1 次保存确认，最终 `done:stop`

## 消息序列

| # | 角色 | 内容 |
|---|---|---|
| 1 | user | 用 `image.mutate` 画 64×64 绿色史莱姆，保存到 `res://art/slime_agent.png` |
| 2 | assistant | `image.mutate create` 64×64 rgba8 |
| 3 | tool | 返回 `handle=1` |
| 4 | assistant | `shape ellipse` 身体 `#67c95a`，描边 `#1f5a24` 3px，`include_preview=true` |
| 5 | tool | `undo_depth=1`，64×64 PNG 预览 |
| 6 | assistant | 文字：“身体画好了。现在画两只白眼球。” 同时发两个 `shape` 白眼，`include_preview=false` |
| 7 | tool | 左眼白成功，`undo_depth=2` |
| 8 | tool | 右眼白成功，`undo_depth=3` |
| 9 | assistant | 文字：“白眼球画好了。现在画两个黑瞳孔。” 同时发两个 `shape` 瞳孔 |
| 10 | tool | 左瞳孔成功，`undo_depth=4` |
| 11 | tool | 右瞳孔参数缺失，`invalid_params`（模型把 `"rect":` 写坏了） |
| 12 | assistant | 文字：“第一个瞳孔画好了，第二个调用的参数没带上，重新画第二个瞳孔。” |
| 13 | tool | 右瞳孔成功，`undo_depth=5` |
| 14 | assistant | `stroke` 微笑，5 个点，`#1f5a24`，2px，`include_preview=true` |
| 15 | tool | 成功，`undo_depth=6`，64×64 PNG 预览 |
| 16 | assistant | 文字：“预览看起来不错，绿色椭圆身体、白眼球、黑瞳孔和微笑都在正确位置。现在保存文件。” |
| 17 | tool | `save` 成功，1782 字节 |
| 18 | assistant | `image.mutate get` 回读画布尺寸与 `used_rect` |
| 19 | tool | `64×64`，`used_rect={4,8,56,52}` |
| 20 | assistant | 中文总结“画好了”，列出 5 步和文件路径 |

## 观察到的事实

- 模型连续调用 `create → shape ×5 → stroke → save → get`，不是写死脚本。
- 身体和微笑带 `include_preview=true`，模型确实看到过 2 张 PNG；白眼和瞳孔它选择 `false`，属于模型的省 token 行为，工具允许。
- 模型在第 9 条同时发两个瞳孔调用，第二个 JSON 写坏；工具返回 `invalid_params`，模型下一轮自己补画，没有整轮失败。
- 保存后模型主动 `image.mutate get` 回读 `used_rect`，不是只说“保存成功”。
- 最终图是 64×64 像素史莱姆：绿色椭圆身体、深绿描边、两只白眼、两个黑瞳孔、深绿微笑；中心像素 `#67c95aff`，已由 `tests/g288_real_canvas.py` 独立回读。
- 这不是“AI 生图”，是引擎 `Image` 像素光栅，所有笔迹都来自 `image.mutate`。

## 文件

- 原始 64×64：`g288-agent-slime.png`
- 8 倍最近邻放大：`g288-agent-slime-8x.png`
- 完整 chat 存档：`agent-chats-g288.json`
- 运行日志：`g288-real-canvas.log`
