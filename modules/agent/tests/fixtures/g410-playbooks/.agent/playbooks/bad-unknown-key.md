---
name: bad-unknown-key
title: 拼错键名的手册
summary: tools 拼成 tool 会丢掉工具限制，所以必须被拒绝而不是被忽略
when: 永远不会，因为这份文件会被扫描器拒绝
tool: [scene.query]
---
正文写得再完整也没有用：`tool` 不是合法键，一份被悄悄削掉工具限制的手册会改变模型能做什么。