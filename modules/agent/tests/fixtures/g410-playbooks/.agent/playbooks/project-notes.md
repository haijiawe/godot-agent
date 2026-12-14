---
name: project-notes
title: 项目自带的补充手册
summary: 项目层新增一篇内置里没有的手册，用来证明新 slug 会出现在索引里
when: 需要看这个项目自己加的约定时
roles: [qa, orchestrator]
tools: [playbook.list, workspace.read]
---
# 项目约定

G410_PROJECT_MARKER

- 主场景是 res://main.tscn
- 验收命令叫 report_state
- 跑测试前先跑 resource.import_queue action=scan