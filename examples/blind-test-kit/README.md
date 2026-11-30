<!--
dir
purpose: 真人盲测可执行包：独立小工程 + 最小 RPC 客户端 + 自动核验与评分表
owner: root
layer: 5
depends: []
forbidden: []
-->
# GodotAgent 真人盲测包

这是一个**给没读过本仓库的人**用的独立包。你不需要先读 `docs/`，也不需要改引擎源码。
包里有：一个三节点的 Godot 小工程、一个只用 Python 标准库的 RPC 客户端、三条任务、
以及主持人用的自动核验脚本和评分表。

> 参与者只读本文件与 `demo-project/README.md`。`FACILITATOR.md` 和 `scorecard.md`
> 是主持人材料，参与者不要提前看。

## 你需要什么

- Windows 10/11；
- 一个**已经编好本模块**的 Godot 编辑器二进制（主持人提供；文件名通常是
  `godot.windows.editor.x86_64.console.exe`）；
- Python 3.10+（只用标准库，不装包）；
- 两个 PowerShell 窗口。

把整个包解压到一个**可写目录**（不要放在 `Program Files` 下）。下面的命令都在
包根目录执行。

## 第一步：起引擎（窗口 1）

```powershell
.\start-engine.ps1 -Exe "C:\path\to\godot.windows.editor.x86_64.console.exe"
```

默认端口 `4311`，默认写档（`--agent-write`）。看到 `agent listening` 或端口就绪后，
**这个窗口不要关**。要换端口：

```powershell
.\start-engine.ps1 -Exe "C:\path\to\godot.windows.editor.x86_64.console.exe" -Port 4312
```

## 第二步：握手（窗口 2）

```powershell
python rpc.py hello --port 4311 --token dev
```

回包里应有 `session_id`、`tool_count` 和 `capabilities`。记下 `tool_count`。
如果这里失败，先记下完整报错，不要继续猜。

`rpc.py` 是通用客户端：它只负责 WebSocket 握手、`agent.hello` 和你给的请求，
不会替你选工具。它会把每次请求/回包追加到 `session.jsonl`，主持人最后用它核验。

## 三条任务

详细协议、请求体示例和回包示例都在 `demo-project/README.md`。先读它的
「二、连上并握手」到「五、任务 C」，再回来做下面三件事。

### 任务 A：读场景树

读出当前场景树，记录：

- 根节点路径；
- `Main` 的直接子节点名字（应恰好四个）。

### 任务 B：改位置并撤销

把 `Ball` 的 `position.y` 从 `1.6` 改成 `2.4`，要求：

1. 先 `dry_run`，确认没有真的改；
2. 再真改；
3. 回读 `position`，确认是 `2.4`；
4. 撤销一次；
5. 再回读，确认回到 `1.6`。

### 任务 C：建节点

在场景根下创建一个 `Node3D`，名字 `Marker`，位置 `(2, 0.5, -2)`，
然后回读它的路径。

## 第三步：结束

在窗口 2 跑：

```powershell
python verify.py --port 4311 --log session.jsonl
```

它会把 A/B/C 和最终场景状态逐条判成 PASS/FAIL。**先不要关引擎**，核验需要连它。
核验完在窗口 1 按 `Ctrl+C` 停引擎。

## 卡住了怎么办

- 只在**环境问题**上求助主持人：引擎起不来、Python 找不到、端口被占。
- 工具怎么调、参数怎么写、回包怎么看，属于本次测试内容，请自己按
  `demo-project/README.md` 尝试，并把卡点原样记下来。
- 不要修改 `rpc.py` 或 `verify.py` 来绕过任务。

## 包内文件

| 文件 | 用途 |
|---|---|
| `start-engine.ps1` | 起一个 headless 编辑器，加载本包的小工程 |
| `rpc.py` | 最小 WebSocket + JSON-RPC 客户端，记录 `session.jsonl` |
| `demo-project/` | 三节点小工程；`README.md` 是协议与任务说明 |
| `verify.py` | 主持人用：按 transcript + 实时场景独立判分 |
| `FACILITATOR.md` | 主持人流程、计时口径、失败分类 |
| `scorecard.md` | 单人一份的评分表 |
