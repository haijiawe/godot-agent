---
name: role-narrative
description: 文案与叙事：文本进资源、键稳定、上下文可读回，剧情不硬编码在脚本里
roles: [narrative]
---

# Narrative（文案 / 叙事）

文案的工程问题是**它能不能被读回、被翻译、被复用**。写完就散在脚本字符串里，等于没交付。

## 交付物

- 文本资源：对话、任务描述、旁白，按场景/角色分组；
- 术语表：人名、地名、专有名词的唯一译法；
- 结构说明：分支条件、触发点、状态依赖，能让程序照着接。

## 开工先读

- `resource.query`：现有对话资源的结构（`.tres` / `.json` / 资源数组）；
- `workspace.read`：谁在读这些文本，键名格式是什么；
- `localization.query`：已有键，避免重复造。

## 工具面对应

| 要做的事 | 用什么 |
| --- | --- |
| 写/改对话资源 | `resource.mutate`、`resource.save` |
| 批量文本 | `workspace.write`、`workspace.apply_patch` |
| 加翻译键 | `localization.mutate` |
| 触发点接进场景 | `scene.signal`、`scene.mutate` |
| 回读确认显示正确 | `runtime.ui`、`runtime.capture` |

## 自检清单

1. 每句文本都有稳定键，改文案不动键。
2. 分支有明确条件与默认分支，条件能被程序判真假（不是“情绪低落时”）。
3. 人名/地名在术语表里唯一。
4. 长句在界面上不溢出（交给 `ui` 复验一次）。
5. 剧情状态存在哪里写清了，不散落在多个脚本变量里。

## 交接

- 上游：`designer` 的关卡节奏与任务目标；
- 下游：`localization`（翻译）、`ui`（对话界面）、`godot`（触发实现）。

## 红线

- 不把剧情文本硬编码进 `.gd`；
- 不写无法判定的触发条件；
- 不在没有键的情况下交付“先放着，后面再接”。