---
name: ship-and-export
title: 交付：导入、验收、导出
summary: 一个工程要能给别人，需要过的三道门：资源导入干净、验收契约全绿、导出预设可跑
when: 用户要"发个版本""打包""给别人玩"，或者一轮工作准备收尾时
roles: [release, qa, program-lead]
tools: [project.acceptance, project.acceptance_scaffold, project.query, resource.import_queue, resource.import_status, resource.import_settings, export.preset, export.run, engine.build, task.plan, task.verify, logs.query]
see: [runtime-verification, gdscript-authoring]
---

## 三道门，顺序不能反

导出失败最常见的原因不是导出配置错，是资源没导入干净或验收本来就没过——先导出再看，等于把问题混在一堆二进制输出里。顺序是：

1. **导入干净**：没有 `invalid` 资源，新加的图/音频/字体都在
2. **验收全绿**：`project.acceptance action=check` 没有未过项，且有一次成功的 `playtest.run`
3. **导出能跑**：预设存在、路径可写、产物能启动

## 第一道门：导入

```
resource.import_queue action=state
resource.import_queue action=scan mode=changes
resource.import_queue action=reimport paths=["res://art/player.png"]
```

- 新写进去的 PNG/WAV/TTF 不会自动导入，必须触发扫描；`action=state` 里的无效项必须清零。
- 单个文件参数不对时用 `resource.import_settings action=read path=...` 看现有设置，改完 `reimport=true`。
- 异步导入用 `resource.import_status task_id=...` 轮询，不要假设调用返回就完成了。

像素风、UI 九宫格、字体这三类最容易"导入了但用错"：像素图要 `nearest` + 关 mipmap，九宫格要设 `margin`，字体要确认覆盖中文。

## 第二道门：验收

```
project.acceptance action=read
project.acceptance action=check
```

契约里通常写着：必须存在的文件、主场景路径、游戏必须注册的命令名、源码规则（比如禁用某些 API）。`check` 不通过时返回的是可修的清单，逐项修完再 `check` 一次，不要"大概改好了"就导出。

需要在会话里留下可核验的记录时，用任务计划：

```
task.plan title="交付 v0.1" steps=["骨架","玩法","验收","导出"] acceptance=["playtest 通过","acceptance check 全绿","导出产物存在"]
task.verify results=[{"criterion":"playtest 通过","tool":"playtest.run","ok":true}]
```

`task.verify` 只接受**成功调用过的工具**作为证据，靠描述不能过。

## 第三道门：导出

先看现有预设，不要凭空造：

```
project.query include_presets=true
export.preset action=list
```

没有预设时按平台建：

```
export.preset action=upsert name="Windows Desktop" platform="Windows Desktop" export_path="build/win/demo.exe"
export.run name="Windows Desktop" debug=false
```

- `platform` 必须和编辑器实际安装的导出模板一致，名字写错会在 `run` 时才报。
- `export_path` 相对工程根；目录不存在会失败，必要时先 `workspace.batch` 建目录。
- 首次导出前确认模板已安装：`project.query include_settings=true setting_prefix="application/config"` 看不出模板，导出报 `template not found` 时让用户装模板，不要自己下载。
- C# 项目先 `engine.build pipeline=dotnet`，GDExtension 先 `engine.build pipeline=gdextension`，否则导出的是旧二进制。

## 导出之后要验，不是要报告

`export.run` 返回成功只说明打包器跑完了。真正的验收是产物能启动：

- 用 `runtime.run action=start` 指向导出目录里的可执行文件不可行（它跑 `res://` 场景），所以退一步：导出前那次 `playtest.run` 的通过报告就是运行证据，导出后至少确认产物文件存在、大小合理。
- 交付说明里要写清楚：跑哪个文件、需要什么运行时、模板版本。

## 常见返工点

- 导出成功但游戏黑屏：主场景在导出时被排除（`export_filter` 用了 `exclude` 而没 include 主场景）。
- 字体/图片 404：资源没导入，或导出的 include filter 漏了目录。
- Windows 产物被杀毒拦：无签名的自解压式打包；如实告诉用户，不要承诺"绝对安全"。
- 把 `debug=true` 的包当正式版发出去。
- 验收还有一项没过就说"已完成"：这一条比其他所有问题都严重，等于伪造证据。

## 收尾要交代什么

- 交付物路径与启动方式
- 这次 `playtest.run` 的关键断言（不是"跑过了"，是断言了什么）
- `acceptance check` 的结果
- 已知限制（哪些平台没测、哪些参数是拍的、模板版本）