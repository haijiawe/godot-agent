---
name: 2d-art-audio
title: 2D 美术与音效的正确工具
summary: 分层画布、程序纹理、合成音效各自解决什么，以及画完必须回读
when: 需要给游戏出精灵图、图标、UI 图、平铺纹理或动作音效时
roles: [art, tech-art, audio, concept]
tools: [canvas.create, canvas.edit, canvas.inspect, canvas.export, image.generate, image.mutate, audio.generate, audio.query, resource.import_settings, scene.mutate]
see: [scene-authoring, ui-layout-and-theme]
---

## 先选工具，再动手

三种做法解决三类问题，混用是最常见的返工来源：

| 要什么 | 用什么 | 理由 |
| --- | --- | --- |
| 角色、图标、UI 图（要改、要分层、要写字） | `canvas.*` | 分层、可撤销、能逐像素回读 |
| 砖墙、地面、棋盘、星空、渐变背景 | `image.generate` | 程序纹理，天然可平铺 |
| 简单单图微调（裁一刀、换色、缩一下） | `image.mutate` | 一步到位，不要为这个建画布 |
| 动作音效（金币、跳跃、撞击） | `audio.generate` | 合成 AudioStreamWAV，直接能挂 |

## 画布：先大形，后细节

```
canvas.create width=128 height=128 background="#00000000" layer_name="body"
canvas.edit handle=1 action=shape shape=ellipse rect={"x":24,"y":16,"w":80,"h":80} color="#ffcc33" fill=true
canvas.edit handle=1 action=shape shape=ellipse rect={"x":44,"y":44,"w":12,"h":16} color="#202020" fill=true
canvas.edit handle=1 action=shape shape=ellipse rect={"x":72,"y":44,"w":12,"h":16} color="#202020" fill=true
canvas.inspect handle=1 action=preview max_size=256
canvas.export handle=1 path="res://art/player.png" overwrite=true
```

- 坐标是像素，左上角 `(0,0)`，x 向右、y 向下。建 `128×128` 后所有点必须落在 `0..127`，越界会被拒。
- 先 `shape` 画身体/背景这样的大形，再叠眼睛、嘴、高光。`stroke` 是描边，`fill` 决定是否填充。
- 中文文字用 `action=text`，`font_size` 按画布大小选：128 宽的图用 16–24，512 宽用 48–64。
- 需要透明底：`background="#00000000"`，导出 PNG，别导出 JPG（会丢 alpha）。

**每画 2–3 笔就 `canvas.inspect action=preview` 一次**。闭眼连画十几笔的后果是每笔都在错误的位置上，回看不出来还得重画。要精确确认某个点，用 `action=pixels region={...}` 读真实像素。

## 分层不是装饰

角色需要"身体 + 表情 + 武器"独立可改时，图层才有意义：

```
canvas.edit handle=1 action=add_layer name="weapon"
canvas.edit handle=1 action=select_layer name="weapon"
canvas.edit handle=1 action=shape ...
canvas.inspect handle=1 action=state
```

`move_layer` / `duplicate_layer` / `merge_layer` 调整顺序与合并；`opacity` 做半透明；`blend` 只在需要叠加高光时用。图层错了不要重建整张图，用 `remove_layer` + `add_layer`。

## 程序纹理

```
image.generate kind=bricks width=256 height=256 cell=32 colors=["#8b4513","#a0522d"] path="res://art/bricks.png" include_preview=true
```

`kind` 支持 bricks / checker / gradient / stars / tiles / stripes / clouds / noise。生成后用 `image.mutate action=load path=...` 回读一次，证明引擎能解码——生成器成功不等于导入成功。

平铺用的图必须**四边可拼接**：`cell` 要整除宽高（256/32=8），否则接缝上会出现半块砖。

## 音效

```
audio.generate kind=coin duration_ms=180 pitch=1.0 volume=-6.0 format=tres path="res://audio/coin.tres"
```

- `kind` 支持 coin / jump / hit / explode / laser / powerup / click / step / wave / noise。
- 默认输出 `.tres`（`AudioStreamWAV`），可以直接 `preload` 挂到 `AudioStreamPlayer.stream`，不用等导入。
- 需要真实 `.wav` 文件（给外部工具用）才传 `format=wav`。
- 长度：动作音效 80–300ms 最自然；`loop=true` 只给环境音用。
- 挂上去要走场景：`scene.mutate` `create` 一个 `AudioStreamPlayer`，`properties={"stream":"res://audio/coin.tres","volume_db":-6.0}`。

**不要交付静音游戏**：跳跃、撞击、得分这三个动作至少要各有声音，这是"做完"的一部分。

## 导入设置

导出的 PNG 默认按 2D 纹理导入，多数情况不用动。需要改的时候：

```
resource.import_settings action=read path="res://art/player.png"
resource.import_settings action=set path="res://art/player.png" params={"compress/mode":0,"mipmaps/generate":false} reimport=true
```

像素风一定要关 mipmap 并把过滤设成 nearest，否则放大后糊成一团——这一步忘了，画得再准也没用。

## 验收

- 图：`canvas.inspect action=pixels` 读到非透明像素；或 `image.mutate action=load` 成功。
- 场景里看得见：`playtest.run` + `runtime.capture save_to=...`，截图里真的出现了。
- 声音：`runtime.audio action=state` 能看到 player 在播，`audio.query include_players=true` 能看到挂载。

只回读文件存在不算验收：文件存在但没挂到场景上，游戏里就是没有。