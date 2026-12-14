---
name: bad-tool
title: 引用了不存在工具的手册
summary: 结构合法但工具名是编的，用来证明 playbook.check 会对着真实注册表抓住它
when: 测试运行时校验时
tools: [scene.query, scene.nonexistent_tool]
---
这份文件本身能被扫描器接受：frontmatter 合法、正文完整。但它声称存在 `scene.nonexistent_tool`，
所以 `playbook.check` 必须报 unknown_tool。手写手册最容易出的错就是凭印象写工具名。