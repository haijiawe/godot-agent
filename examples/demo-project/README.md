<!--
dir
purpose: 最小可跑示例：起引擎后用三条新手任务走完读/写/建节点
owner: root
layer: 5
depends: []
forbidden: []
-->
# demo-project — 三条新手任务

一个 3 个节点、零外部资源的最小 3D 场景。目的是让第一次接触仓库的人，
**在几分钟内看到 agent 真的读到了场景、真的改了东西**，而不是先啃文档。

场景结构（`main.tscn`，网格与材质都是内联 `sub_resource`，clone 下来零导入）：

```
Main (Node3D)
├── Floor (MeshInstance3D)   8×0.2×8 地板，y = -0.1
├── Ball  (MeshInstance3D)   球，position = (0, 1.6, 0)
├── Sun   (DirectionalLight3D)
└── Cam   (Camera3D)
```

## 一、起引擎

`--exe` 换成你自己机器上的引擎二进制（构建产物在 `<引擎源码>/bin/`，
本机是 `D:\Godot\bin\godot.windows.editor.x86_64.console.exe`；
用 `.console.exe` 是因为它把日志打到标准输出，出问题看得见）。

```powershell
# 1) 先杀掉残留进程：链接/端口都会被它们占住，症状伪装成"引擎起不来"
Get-Process godot.windows.editor* -ErrorAction SilentlyContinue | Stop-Process -Force

# 2) 起引擎（headless：没有窗口，适合脚本与 CI）
& $exe --headless --editor `
  --path <本仓库>\examples\demo-project `
  --agent-port 4311 --agent-token dev --agent-write `
  <本仓库>\examples\demo-project\main.tscn
```

不要 headless 就把 `--headless` 去掉（截图需要真窗口，见任务三）。

三个启动档：

| 参数 | 授予什么 | 可见工具数 | 用来做什么 |
|---|---|---|---|
| （不传） | 只读能力位 | 28 | 读场景树、读资源、读引擎状态 |
| `--agent-write` | 加写能力位 | 60 | 改场景、写文件、撤销 |
| `--agent-allow-danger` | 加危险能力位（含 T3） | 72 | 输入注入、对话框签字、反射实例化、删目录、改设置 |

`--agent-write` 是**启动档**，不是会话参数：会话能申请的能力位必须是启动档的子集，
申请超了会回 `-32003`（文案里报各档实得数）。工具能不能被看见由能力位决定，
能力位不足的工具**连 `tools.list` 都不出现**。

## 二、连上并握手

WebSocket，路径 `/agent`（不是 `/`），握手后第一件事必须是 `agent.hello`：

```json
{"jsonrpc":"2.0","id":100,"method":"agent.hello","params":{
  "protocol_version":1,
  "client_name":"my-agent",
  "client_version":"0.1.0",
  "requested_capabilities":["scene.read","scene.write","render.read","editor.undo"],
  "token":"dev"
}}
```

回的 `tool_count` 就是"你现在能用多少个工具"。`requested_capabilities` 省略 =
拿启动档全集；传空数组 = 一个能力位都不要（什么都看不见）。

下面三条任务的请求体都是 **`tools.call` 信封**。信封形状：

```json
{"jsonrpc":"2.0","id":101,"method":"tools.call","params":{
  "name":"<工具名>",
  "args":{ ...工具自己的参数... },
  "dry_run": true,
  "confirm": "<确认令牌，只有回 -32012 时才需要>",
  "timeout_ms": 30000
}}
```

**`dry_run` / `confirm` / `timeout_ms` 永远在 `args` 外面**。塞进 `args` 会被
`validate_args` 当未知参数拒成 `-32602`（这不是 bug，是这一层唯一的防线）。

## 三、任务 A：读场景树

```json
{"jsonrpc":"2.0","id":101,"method":"tools.call","params":{
  "name":"scene.tree.get","args":{"depth":2,"limit":100}
}}
```

实测回包（真跑出来的，`handle` 是整数句柄，后续操作用它）：

```json
{"ok":true,"ms":0,"undo_seq":null,"result":{
  "nodes":[
    {"handle":1,"path":"/root/Main","name":"Main","type":"Node3D","children_count":4},
    {"handle":2,"path":"/root/Main/Floor","name":"Floor","type":"MeshInstance3D","children_count":0},
    {"handle":3,"path":"/root/Main/Ball","name":"Ball","type":"MeshInstance3D","children_count":0},
    {"handle":4,"path":"/root/Main/Sun","name":"Sun","type":"DirectionalLight3D","children_count":0},
    {"handle":5,"path":"/root/Main/Cam","name":"Cam","type":"Camera3D","children_count":0}
  ],
  "root_path":"/root/Main","total_matched":5,"truncated":false}}
```

两个坑（都是真踩过的）：

- `root` 是**整数句柄**，传 `"/root/Main"` 会回 `-32602 root 应为整数`；
- 用默认根时**起点节点自身也参与 filter 匹配**，所以带 `name_contains` 过滤会多算根自己。

句柄不要跨轮次硬记：M3 之后所有写操作都以 `handle` 为准，节点被删掉后旧句柄
会稳定报 `-32007 stale_handle`（不是"随机失效"，所以你可以放心地用它判断"是不是被删了"）。

## 四、任务 B：改节点位置（先预演，再真改）

先按名字定位，别猜句柄：

```json
{"jsonrpc":"2.0","id":102,"method":"tools.call","params":{
  "name":"scene.node.find","args":{"name":"Ball"}
}}
```

回 `{"result":{"matches":[{"handle":3,"path":"/root/Main/Ball","type":"MeshInstance3D"}],"count":1,"truncated":false}}`。

预演（`dry_run` 在信封层）。这一步**不写任何东西**，只把将要执行的反向操作也告诉你：

```json
{"jsonrpc":"2.0","id":103,"method":"tools.call","params":{
  "name":"scene.node.set",
  "args":{"handle":3,"properties":{"position":[0,2.4,0]}},
  "dry_run":true
}}
```

```json
{"ok":true,"dry_run":true,"undo_seq":null,"result":{
  "action_name":"[agent] 修改 Ball 属性","dry_run":true,"step_count":2,"undo_available":true,
  "steps":[
    {"side":"do","op":"set_properties","target":"/root/Main/Ball","property":"position","properties":1,"value":"(0.0, 2.4, 0.0)"},
    {"side":"undo","op":"set_property","target":"/root/Main/Ball","property":"position","value":"(0.0, 1.6, 0.0)"}
  ]}}
```

真改（去掉 `dry_run`），`undo_seq` 从 `null` 变成 `1` —— 这就是"有一个可撤销的 action 进栈了"：

```json
{"jsonrpc":"2.0","id":104,"method":"tools.call","params":{
  "name":"scene.node.set","args":{"handle":3,"properties":{"position":[0,2.4,0]}}
}}
```
```json
{"ok":true,"dry_run":false,"undo_seq":1,"result":{
  "changed":["position"],
  "old_values":{"position":{"x":0.0,"y":1.60000002384186,"z":0.0}}}}
```

回读核对（**必须显式 `include_defaults`**，否则默认值会被省掉，你会误以为没写进去）：

```json
{"jsonrpc":"2.0","id":105,"method":"tools.call","params":{
  "name":"scene.node.get",
  "args":{"handle":3,"properties":["position"],"include_defaults":true}
}}
```

后悔了就撤销：

```json
{"jsonrpc":"2.0","id":106,"method":"tools.call","params":{"name":"editor.undo"}}
```

注意 `editor.undo` 是**另一个能力位**（`editor.undo`），上面 hello 里已经申请了。
如果漏申请它，`editor.undo` 与所有会进撤销栈的写工具会**直接从 `tools.list` 里消失**
（不是"调用时报错"——看不见才合理，否则 agent 会反复重试一个它注定做不成的操作）。
真漏了会回 `-32005 工具在当前会话不可见`。

## 五、任务 C：建节点 + 截图

```json
{"jsonrpc":"2.0","id":107,"method":"tools.call","params":{
  "name":"scene.node.create",
  "args":{"type":"Node3D","name":"Marker","properties":{"position":[2,0.5,-2]}}
}}
```
```json
{"ok":true,"undo_seq":2,"result":{"handles":[6],"paths":["/root/Main/Marker"],"warnings":[]}}
```

截图（要**真窗口**，headless 下没有渲染输出）：

```json
{"jsonrpc":"2.0","id":108,"method":"tools.call","params":{
  "name":"render.screenshot","args":{"max_width":640}
}}
```

headless 下实测会如实报错——这是**正确行为**，不是 bug：

```json
{"code":-32011,"message":"视口纹理是空的：可能还没画过第一帧"}
```

真窗口下 `result` 里有 `base64`（PNG 字节串）、`width`、`height`、`bytes`、`downscaled`。
`tools.call` 加 `"blob": true` 时大图走二进制旁路：结果是 `{"__bin__": <stream_id>, "bytes": …}`，
随后按 64 KiB 收 `blob_start/chunk/end` 帧（`docs/05 §12`）。base64 旧路径保留。
图太大时会自动缩到 `max_width`，缩到下限仍然超限才报 `-32009 quota_exceeded`。

## 六、两个"看起来像 bug 其实是对的"的回包

| 你做的事 | 回包 | 为什么是对的 |
|---|---|---|
| 把 `dry_run` 塞进 `args` | `-32602 … 的 dry_run 未知参数` | 信封参数不在工具参数里，且 `data.schema` 会把整个 schema 给你 |
| 覆盖一个已存在的文件（`fs.write`） | `-32012` + `data.confirm_request` | 覆盖要签字；把 `data.confirm_request` 里的令牌放进信封层 `confirm` 重发即可（工具侧不再有 `confirm` 参数） |

`-32012` 的正确处理姿势：

1. 收到 `-32012`，从 **`data.confirm_request`**（不是 `data.confirm_token`）里取令牌；
2. 原样重发同一个请求，**别名参数一个都不能改**（改了会回 `reason:"args_changed"`）；
3. 令牌一次性、默认 30 秒过作废；复用同一张票会回 `reason:"unknown"`。

## 七、自己改这个工程

场景随你改。改完重启引擎（`--editor` 下改 `.tscn` 不会自动重载当前场景），
或者用 `editor.scene.open` 重开。改坏了不要紧：`git checkout examples/` 就回来了。

`--editor` 第一次跑会生成 `.godot/` 缓存目录（已被 `.gitignore` 忽略），
删掉不影响任何东西。
