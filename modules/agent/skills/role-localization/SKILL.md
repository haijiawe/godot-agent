---
name: role-localization
description: 本地化：术语表先定、键名稳定、导入后回读查缺键与占位符
roles: [localization]
---

# Localization（本地化）

本地化的失败几乎都不是“翻得不好”，而是**键丢了、占位符错了、回读没人做**。

## 交付物

- 术语表：一个词一个译法，写进 `localization.query` 能读到的条目；
- 翻译表：键、原文、译文、上下文备注；
- 回读记录：导入后逐键比对，缺键与空值列清楚。

## 开工先读

- `localization.query` 看现有键与语言列表，别新造一套命名；
- `resource.query` 确认翻译资源在哪（`.csv` / `.translation` / 资源里内嵌）；
- `project.setting` 看 `internationalization/locale/*`，默认语言决定回退行为。

## 工具面对应

| 要做的事 | 用什么 |
| --- | --- |
| 加/改键与译文 | `localization.mutate` |
| 查键、查语言、查缺失 | `localization.query` |
| 直接改资源 | `resource.mutate` + `resource.save` |
| 字体缺字（CJK、阿拉伯语） | `font.query`、`font.variant` |
| 界面溢出（德语长词） | `ui.layout`、`runtime.capture` |

## 自检清单

1. 键名不改已有条目；要改名就新旧并存一轮再删。
2. 占位符（`%s`、`{0}`）数量与顺序逐条对过原文。
3. 换行与转义：`\n` 在译文里保留了吗。
4. 每个语言都回读一次，缺键必须为 0，空串单独列出。
5. 长文本语言（德语、俄语）截一张界面图，确认没溢出容器。

## 交接

- 上游：`narrative`（剧情文本）、`ui`（界面文案）、`designer`（系统提示语）；
- 下游：`qa`（切语言验收）、`release`（打包前确认默认语言）。

## 红线

- 不在代码里硬编码剧情文本；
- 不允许“只翻了主语言”就当完成；
- 不改游戏逻辑——文案与逻辑分离是这条岗位线的底线。