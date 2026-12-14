---
name: odd-role
title: 引用了本预设没有的角色
summary: 角色属于某个预设，换预设后名字可能不存在；这条只算提醒，不让整份手册失效
when: 测试角色提醒时
roles: [no-such-role]
tools: [workspace.read]
---
角色名是预设的一部分，和工具名不是一回事：工具名属于这个构建，角色名属于某个团队预设。
所以角色对不上只提醒，工具对不上才报错。