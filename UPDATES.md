# 独立更新与热更新

这个仓库现在是单仓结构：Godot 引擎、Agent 模块、中文翻译都一起编译进
`bin/godot.windows.editor.x86_64.exe`。因此更新分成两层：

- **二进制更新**：引擎和 Agent 各自有版本号、更新包和回滚点，但都通过替换
  exe 生效，必须重启编辑器。
- **数据热更新**：Agent 的团队策略、LLM 设置等运行期数据可以在不重启的情况下
  重新加载；C++ 工具和 UI 不能运行时替换。

真正的“Agent 独立进程热替换”需要把 Agent 拆成侧车进程或 GDExtension，见文末
的第二阶段；当前不做，避免为了热更新把稳定的编辑器主路径拆坏。

## 快速使用

```powershell
# 查看本地已安装版本
.\update.ps1 -Action status

# 读取 updates/manifest.json，比较远端版本
.\update.ps1 -Action check

# 按清单更新引擎（会要求先关闭编辑器）
.\update.ps1 -Action apply -Component engine

# 按清单更新 Agent（当前同样是替换 exe，但走 Agent 版本通道）
.\update.ps1 -Action apply -Component agent

# 更新离线包
.\update.ps1 -Action apply -Component engine -Package D:\pkg\godot-engine.zip

# 回滚最近一次更新
.\update.ps1 -Action rollback -Component engine
```

`-Manifest` 可以是本地路径，也可以是 https 地址。清单里的相对包路径按清单所在
位置解析，所以可以把清单和 zip 放在同一个静态目录、NAS 或 GitHub Release 镜像里。

## 发布一个更新包

```powershell
# 引擎包：当前 bin 下的两个 exe
.\update.ps1 -Action pack -Component engine `
  -Version 4.8.stable.custom_build.7b5bd4405 `
  -Out updates\godot-engine-7b5bd4405.zip

# Agent 包：当前 exe + modules/agent/VERSION
.\update.ps1 -Action pack -Component agent `
  -Version agent-1aa462b-7b5bd4405 `
  -Out updates\godot-agent-1aa462b-7b5bd4405.zip
```

命令会输出 SHA-256，把它和包文件名写进 `updates/manifest.json`。可以从
`updates/manifest.example.json` 复制一份作为起点。更新包内自带 `update.json`，
包含组件、版本、每个文件的 SHA-256，安装时会逐个校验。

## 更新包格式

```text
update.json
bin/godot.windows.editor.x86_64.exe
bin/godot.windows.editor.x86_64.console.exe
```

`update.json`：

```json
{
  "schema": 1,
  "component": "engine",
  "version": "4.8.stable.custom_build.7b5bd4405",
  "delivery": "binary",
  "restart_required": true,
  "files": [
    { "path": "bin/godot.windows.editor.x86_64.exe", "sha256": "..." }
  ]
}
```

安装流程是：校验包 SHA-256 → 解压到 `updates/staging` → 逐文件校验 →
备份旧文件到 `updates/backups/<组件>-<时间>` → 新文件先写 `.new` 再替换 →
写入 `updates/state.json`。任何一步失败都会保留原文件并给出错误；已经替换成功
的文件可以用 `-Action rollback` 还原。

## 为什么 Agent 还不能真正热替换

Agent 的工具注册、编辑器 UI、LLM 循环都是 C++，和引擎在同一个进程、同一份
二进制里。运行时替换这些代码会破坏 ABI、对象生命周期和 `UndoRedo` 状态，
风险远高于收益。当前可行的边界是：

| 内容 | 更新方式 | 是否需要重启 |
|---|---|---|
| 引擎 C++ / Agent C++ / Agent UI | 替换 exe | 是 |
| 团队策略 `.agent/team_policy.json` | 面板“重新加载项目策略” | 否 |
| LLM provider/model/步数等设置 | 设置面板保存后 `llm_reload_settings()` | 否 |
| 翻译 `.po` | 重新编译进二进制 | 是 |

所以现在说“引擎和 Agent 可以独立更新”，准确含义是：**两条独立的发布通道、
两套版本记录和回滚点**，而不是两个进程各自热替换。日常发 Agent 修复时走
`-Component agent`，只替换带 Agent 的编辑器 exe；发引擎同步时走
`-Component engine`。两边不会互相覆盖版本记录。

## 第二阶段：Agent 侧车

如果以后要求 Agent 不发版也能更新，建议按这个顺序做：

1. 把工具注册表、prompt、团队策略、模型配置抽成带 schema 的数据包，放到
   `user://agent/runtime/<version>/`，启动时加载并保留上一版。
2. Agent 只通过这些数据描述工具，C++ 侧保留稳定的通用执行器；数据包换版本
   时重新加载，不碰已编译代码。
3. 需要改执行器时，再把 Agent 拆成独立进程，通过本机 JSON-RPC 调用编辑器
   （现有 `external_server` 已经是这条路的路由基础）。
4. 侧车进程可以独立替换 exe 并重启，编辑器只重连，不退出。

在这之前，更新器已经能把“下载、校验、备份、替换、回滚”做成一条命令，后续
接侧车时只需要把 `agent` 组件的安装目标从 `bin/` 换成侧车目录。

## 安全约束

- 清单和包必须走 HTTPS；生产环境建议再加 Ed25519 签名，当前只做 SHA-256
  完整性校验，能防损坏和误替换，不能防清单源被攻破。
- 更新器拒绝绝对路径和 `..` 路径，避免 zip 解压越界。
- 更新前检测编辑器进程；`-Force` 只跳过检测，不绕过 Windows 文件锁。
- 回滚只回滚 `state.json` 里记录的最近一次安装，长期保留备份目录以便手工恢复。
