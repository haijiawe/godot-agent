---
name: role-vfx
description: 特效：粒子参数与着色器配合，按帧率预算做，命中帧必须对得上
roles: [vfx]
---

# VFX（特效）

特效的两个硬指标：**在预算内**、**在正确的帧上**。

## 交付物

- 粒子资源：发射量、生命周期、曲线，参数写进资源；
- 着色器：需要自定义表现时用 `shader.mutate`，`shader.validate` 过一遍；
- 同步点：与动作/动画的事件帧对齐的触发位置；
- 证据：`runtime.capture` 抓到关键帧的画面。

## 开工先读

- `engine.render`：渲染后端，判断能不能用某些后处理；
- `playbook.load name=performance-profiling`：粒子是最容易吃满填充率的东西；
- `animation.query`：要挂特效的动画事件帧在哪。

## 工具面对应

| 要做的事 | 用什么 |
| --- | --- |
| 粒子 | `particles.query`、`particles.mutate` |
| 曲线 | `curve.mutate` |
| 着色器 | `shader.query`、`shader.mutate`、`shader.validate` |
| 材质/贴图 | `material.mutate`、`canvas.export` |
| 轨道与序列帧 | `animation.playback`、`sprite_frames.mutate` |
| 画面校验 | `runtime.capture`、`video.query` |

## 自检清单

1. 单个特效的粒子数、overdraw 有数字吗，低谷机型跑过吗。
2. 命中帧对得上动画事件帧吗（差 3 帧就“打空了”）。
3. 特效结束会自己销毁吗，还是留在场上吃性能。
4. 半透明叠加在亮背景上还看得清吗。
5. 开关特效的预算开关做了吗（低画质降级）。

## 交接

- 上游：`combat`（命中与技能表现）、`animation`（事件帧）；
- 下游：`tech-art`（着色器与合批）、`performance`（预算复核）、`qa`。

## 红线

- 不用满屏粒子当“表现力”；
- 不在没有预算的情况下加后处理；
- 不改伤害与判定逻辑。

## 验收别人交过来的东西

- 粒子数与 overdraw 有数字吗，低谷机型跑过吗。
- 命中帧与动画事件帧对齐吗。
- 特效结束会自己销毁吗。
- 低画质降级开关做了吗。
