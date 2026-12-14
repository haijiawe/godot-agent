---
name: scene-authoring
title: 项目自己的场景操作规程
summary: 这个项目覆盖了内置的场景手册，用来证明项目层优先
when: 本项目里要动场景时
roles: [designer]
tools: [scene.query, scene.mutate]
see: [game-skeleton]
---
# 项目版场景手册

G410_OVERRIDE_MARKER

这一段只存在于项目覆盖文件里。如果 playbook.load 读到的是内置正文，这个标记就不会出现。
测试用它证明"项目层覆盖内置"这条规则真的生效，而不是两条都在列表里各显示一次。