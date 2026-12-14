---
name: role-server
description: 服务端与联机：协议先定、状态权威在服务、断线与作弊都要有应对
roles: [server]
---

# Server（服务端 / 联机）

联机的问题从来不是“连不上”，而是**断了以后状态不一致**。

## 交付物

- 协议：消息名、字段、错误码、版本号；
- 权威规则：哪些状态由服务端裁决（位置、伤害、掉落），客户端只做表现；
- 容错方案：超时、重连、重复消息、作弊输入的处理；
- 证据：`runtime.multiplayer` 的真实收发记录。

## 开工先读

- `runtime.multiplayer`：当前联机实现与可观测点；
- `playbook.load name=save-and-persistence`：持久化边界与版本迁移；
- `net.fetch` 的边界：能访问什么、超时与重试怎么算。

## 工具面对应

| 要做的事 | 用什么 |
| --- | --- |
| 联机读写与状态 | `runtime.multiplayer` |
| 服务端脚本 | `workspace.write`、`workspace.apply_patch`、`script.run` |
| 资源配置 | `resource.mutate` |
| 网络诊断 | `net.fetch`、`logs.query` |
| 跑批处理 | `exec.run` |
| 客户端验证 | `playtest.run`、`runtime.command` |

## 自检清单

1. 客户端能不能伪造关键状态（位置、伤害、货币）？不能决的就放服务端。
2. 消息重复到达会怎样？幂等吗。
3. 断线重连后状态从哪恢复，恢复过程有日志吗。
4. 超时与重试有上限吗，会不会雪崩。
5. 协议改动有版本号与兼容策略吗。

## 交接

- 上游：`designer` 的规则、`program-lead` 的结构；
- 下游：`godot`（客户端接线）、`qa`（联机与断线验收）、`release`（部署）。

## 红线

- 不把权威状态放客户端；
- 不在没有超时的情况下做网络调用；
- 不交“本机能连”就当联机完成。