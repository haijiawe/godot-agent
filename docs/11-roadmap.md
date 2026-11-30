# 11 · 路线图

不是甘特图。是**每阶段有一个能亲手验证的产出，验证不过就不进下一阶段**。

时间按"一个人 + agent 辅助、每天 3–5 小时"估算。全职会快 2.5 倍左右。

> **状态注（2026-11-30）**：本文件保留原始里程碑计划，不是当前状态表。
> 当前工具面/测试数看 [README](../README.md) 与 [AGENTS §8](../AGENTS.md)；
> 遗留项看 [HANDOFF §4](../HANDOFF.md)。下面只回填“阶段级”现状，避免把旧勾选框当验收。

| 阶段 | 当前状态 |
|---|---|
| M0–M3 | ✅ 已落地：引擎模块、WS 协议、读工具、写工具 + UndoRedo |
| M4 | ✅ 批量/取消/事件/任务队列/直方图已落地；✅ `b1_idle` / `b4_undo_cycle` 已跑真机；⬜ Tracy 集成 |
| M5 | ✅ stdio MCP、schema 生成、agentctl、SSE、事件转发、`resources/*` 全部已落地 |
| M6 | ✅ 文档/CI/示例/pre-commit/自动上手回放已落地；⬜ 真人陌生人盲测（需外部参与者） |

## 总览

| 阶段 | 目标 | 产出 | 出口标准（必须亲手验） | 估时 |
|---|---|---|---|---|
| **M0** | 地基：能编、能链 | 空模块编进引擎，启动日志有一行 | 引擎能启动且日志有 `agenthost` | 1–2 天 |
| **M1** | 能说话 | WS 服务端 + ping/pong | `agentctl ping` 拿到引擎版本 | 3–5 天 |
| **M2** | 能读 | 协议全量 + `tools.list` + 8 个读工具 | agent 能列出并读到真实场景树 | 1–1.5 周 |
| **M3** | 能写能撤 | 写工具 + 撤销事务 + 能力位 | 建节点→Ctrl+Z→消失 | 1.5–2 周 |
| **M4** | 能扛 | 批量、取消、事件、分片、性能达标 | 基准全绿 + 空闲 ≤20µs | 1–1.5 周 |
| **M5** | 能接 LLM | MCP 适配 + schema 生成 | Claude/Cursor 里看到工具并调用成功 | 1 周 |
| **M6** | 能交付 | 文档、CI、示例项目、错误信息打磨 | 陌生人按 README 能跑通 | 1 周 |

**到 M3 就有实际价值了**（agent 能改场景且可撤销）。
M0–M3 是 4–6 周。别指望更快——引擎构建 + 协议细节 + 撤销边界情况全是硬骨头。

---

## M0 · 地基（1–2 天）

### 目标
证明"我们的代码能进引擎，且不污染上游"。

### 做什么

1. `engine/modules/agenthost/config.py`：
   ```python
   def can_build(env, platform):
       return platform in ("windows", "linuxbsd", "macos")

   def configure(env):
       pass
   ```

2. `SCsub`（照 `modules/jsonrpc/SCsub` 的形状）：
   ```python
   Import("env")
   env_agenthost = env_modules.Clone()
   env_agenthost.add_source_files(env.modules_sources, "*.cpp")
   # 子目录逐个加，别用通配递归——SCons 的 Glob 递归在 Windows 上有坑
   env_agenthost.add_source_files(env.modules_sources, "runtime/*.cpp")
   ```

3. `register_types.cpp`：只打一行日志，不做别的。
   ```cpp
   void initialize_agenthost_module(ModuleInitializationLevel p_level) {
       if (p_level != MODULE_INITIALIZATION_LEVEL_SCENE) return;
       print_line(vformat("agenthost: loaded (build %s)", __DATE__));
   }
   ```

4. 编译、启动、`Select-String agenthost`。

### 出口标准
- [ ] `scons platform=windows target=editor dev_build=yes -j12` 成功
- [ ] 启动日志出现 `agenthost: loaded`
- [ ] `git status` 干净（说明没改上游文件）
- [ ] `attach-engine.ps1` 能重建链接

### 风险与对策
| 风险 | 对策 |
|---|---|
| SCons 找不到模块 | 确认 `config.py` 有 `can_build`，`SCsub` 有 `Import("env")` |
| 模块被编但没注册 | `register_types.cpp` 里函数名拼写（`initialize_xxx_module`）必须完全匹配 |
| 链接报重复符号 | `SCsub` 里通配把子目录重复加了 |

---

## M1 · 能说话（3–5 天）

### 目标
一条 WebSocket 连上，能收发一帧 JSON。

### 做什么

1. `io/server.cpp`：`TCPServer::listen(port, bind)` + 每帧 `take_connection()`
2. 手搓 WebSocket 服务端握手（**约 80 行**）：
   - 读 HTTP 请求头 → 校验 `Upgrade: websocket` + `Sec-WebSocket-Key`
   - `SHA1(key + GUID)` → base64 → 回 `101 Switching Protocols`
   - **注意**：Godot 有 `wslay`（thirdparty），也支持 `WebSocketPeer::accept_stream`
     —— 先试 `accept_stream`，能省掉整个握手实现。这是 M1 的第一件事。
3. IO 线程：`Thread` + `while(running)` + `WebSocketPeer::poll()`
4. 主线程编组：`MessageQueue::push_callablep`
5. `agent.ping` → 返回版本、启动模式、工具数（0）

### 出口标准
- [ ] `cargo run --bin agentctl -- ping` 得到合法 JSON
- [ ] 引擎关闭时端口释放，无僵尸连接
- [ ] 断开重连正常
- [ ] 未握手时乱发字节不会崩

### 风险与对策
| 风险 | 对策 |
|---|---|
| 自制握手有 bug | **优先用 `accept_stream`**；自制只作 fallback，并写单测（固定 key → 固定 response） |
| IO 线程里碰 Object | 纪律：IO 线程只碰 `Ref<WebSocketPeer>` 和 `PackedByteArray`，其他全投递 |
| 关引擎时线程不退出 | `stop()` 里 `running=false` + `wait_to_finish()`；析构顺序写进注释 |

---

## M2 · 能读（1–1.5 周）

### 目标
协议完整、工具可发现、能读真实场景。

### 做什么

1. `specs/protocol.toml` → `tools/gen-protocol.py` → C++ 错误码表 + Rust 枚举
2. `protocol/codec.cpp`：请求/响应/通知三种帧；批量数组顶层
3. `dispatch/`：工具注册表、`tools.list`（含 etag）、按名分发
4. `handle/`：`ObjectID` ↔ 整数句柄映射（**其实可以直接用 `ObjectID` 的 64 位值**，
   省一张表；先直接透传，M4 再评估）
5. 8 个读工具：
   | 工具 | 说明 |
   |---|---|
   | `engine.info` | 版本、模式、平台、启动参数 |
   | `scene.tree.get` | 场景树，`depth`/`limit` |
   | `scene.node.get` | 单节点属性（`non_default` 过滤） |
   | `scene.node.find` | 按名/类型/路径查 |
   | `resource.info` | 资源元信息（类型、依赖、大小） |
   | `fs.list` | 项目目录列举（沙箱内） |
   | `engine.classdb.describe` | **从 ClassDB 自动生成**，不手写 |
   | `engine.stats` | 帧时间、内存、对象数 |
6. `engine.classdb.describe` 是重点：它让 agent 能自己发现 833 个类的能力，
   而不是我们预先写死 90 个工具的边界。

### 出口标准
- [ ] `tools.list` 返回 8 工具，schema 合法（用 `jsonschema` 校验一遍自己）
- [ ] agent 能通过 `describe` 找到 `Node3D.position` 并读它
- [ ] 1000 节点场景 `tree.get {depth:2}` ≤ 8 ms
- [ ] 路径穿越 `res://../../x` 被拒
- [ ] 所有返回都有 `hint` 字段（出错时）

### 风险与对策
| 风险 | 对策 |
|---|---|
| schema 手写与实现漂移 | **从 `MethodInfo`/`PropertyInfo` 生成**，不手写 |
| 属性默认值没写进 schema | 逐个类补；宁可少给默认值也不给错的 |
| `tree.get` 大场景爆掉 | `depth` 上限 8、`limit` 5000、超了 `truncated:true` |

---

## M3 · 能写能撤（1.5–2 周）★ 关键里程碑

### 目标
agent 改场景，用户按一次 Ctrl+Z 全部回退。

### 做什么

1. `undo/transaction.cpp`：包装 `EditorUndoRedoManager`
2. **逆操作表**（`docs/07` 第 2 节）逐条实现 + 单测
3. 能力位：`capabilities.toml` → 生成 C++ 校验；`tools.list` 过滤 + `call` 二次校验
4. 6 个写工具：
   `scene.node.create` / `delete` / `set_property` / `reparent` / `connect_signal` /
   `editor.undo` `editor.redo`
5. `dry_run`（所有写工具必须支持）
6. 审计日志（`user://agent-audit.jsonl`）

### 出口标准（全部 8 条，来自 docs/07）
- [ ] 建 20 节点 → 一次 undo → 全消失
- [ ] 删节点 → undo → 回来且 `owner`/`index` 正确
- [ ] 旧句柄 → `-32006` + hint，不崩
- [ ] `dry_run` 零副作用（前后 `tree.get` 一致）
- [ ] 只读会话猜写工具名 → `-32005`
- [ ] 路径穿越 → `-32008`
- [ ] 批量第 3 个失败 → 前 2 个回滚
- [ ] 审计日志 7 条

### 风险与对策
| 风险 | 对策 |
|---|---|
| 删节点后 undo 恢复不了（对象被释放） | 事务内持有强引用；用 `add_undo_method` 带对象参数（`UndoRedo` 会保引用） |
| 多步操作 undo 顺序反了 | `UndoRedo` 自动逆序执行 undo，别自己排 |
| 编辑器未开场景 | 前置检查返回 `-32011`，不静默 |
| 撤销栈被 agent 塞满 | 给 agent 的 action 打前缀 `[agent]`，提供"清空 agent 历史"命令 |

**M3 之后这个项目就有用了。** 前面的都是投资。

---

## M4 · 能扛（1–1.5 周）

### 目标
性能达标，长任务不卡，事件代替轮询。

### 做什么
1. 批量（≤64）
2. `$/cancel` + `$/progress`
3. 异步任务 + 每帧预算（4 ms 分片）
4. 事件流：`scene.changed` / `editor.selection_changed` / `log` / `task.progress`
5. `metrics/` 直方图 + `engine.stats` 暴露 p50/p99
6. Tracy 集成（`GodotProfileZone`）
7. 跑 `benchmarks/`，对照 `docs/08` 预算表

### 出口标准
- [ ] 8 项预算指标全绿（`dispatch ≤50µs p50`、`idle ≤20µs` 等）
- [ ] 一次批量 64 条 vs 64 次单发，耗时比 ≥ 10×
- [ ] 取消一个 10000 节点的任务，主线程无 >16ms 停顿
- [ ] 空闲 CPU 增量 < 1%

---

## M5 · 能接 LLM（1 周）

### 目标
在 Claude Desktop / Cursor / 任意 MCP 客户端里看到并使用这些工具。

### 做什么
1. `control-plane/crates/mcp/`：MCP server（stdio + SSE）
2. `crates/schema/`：工具 schema → function-calling JSON
3. 命名转换：`scene.node.create` → `scene_node_create`（LLM 更稳）
4. 描述打磨（**这一步质检价值最高**：描述写得差，agent 就用错工具）
5. `agentctl` 补齐：`list` / `call` / `watch` / `batch`

### 出口标准
- [ ] MCP 客户端 `tools/list` 看到全部工具
- [ ] 一句自然语言 → 客户端选中正确工具 → 场景真的变了
- [ ] 工具描述里无歧义（找 3 个人/agent 盲测：给描述猜用途）

---

## M6 · 能交付（1 周）

- 陌生人按 README 从零跑通（找个人真试）
- `check-layout.py` 进 pre-commit，CI 跑
- 一个 `examples/demo-project/` 最小 Godot 项目
- 错误信息全量打磨（每条都有 hint + 下一步）
- 一页"agent 使用指南"给最终用户

---

## 明确不做（v1 范围外）

| 不做 | 为什么 |
|---|---|
| 运行时（游戏内）agent | 没有撤销栈，语义完全不同。M7+ 再说 |
| 多人/多租户 | 单机单会话先做对 |
| 云端服务 | 本地够用，加云端是另一个产品 |
| 自己的 LLM 客户端 | 用现成的（Claude/Cursor/Cline） |
| 自定义二进制协议 | JSON-RPC 够；二进制只用于大载荷旁路 |
| 图形化 agent 编排 | 那是 UI 产品，不是引擎能力 |
| 支持 Godot 3.x | 代码差异太大 |
| 跨平台优先 | 先把 Windows 做对（用户环境），Linux 是加 `platform` 分支的事 |

---

## 第一天做什么（具体到文件）

```powershell
# 1. 建结构（规则 7：只用相对路径）
cd D:\GodotAgent
New-Item -ItemType Directory -Force engine\modules\agenthost\runtime | Out-Null

# 2. 写四个文件
#    engine/modules/agenthost/config.py
#    engine/modules/agenthost/SCsub
#    engine/modules/agenthost/register_types.h
#    engine/modules/agenthost/register_types.cpp

# 3. 接引擎
.\tools\attach-engine.ps1 -Godot D:\Godot -Mode junction

# 4. 编（第一次 20–45 分钟，去泡咖啡）
cd D:\Godot
& $PY -m SCons platform=windows target=editor dev_build=yes -j12

# 5. 验
.\bin\godot.windows.editor.x86_64.console.exe --headless --quit 2>&1 | Select-String agenthost
```

第 5 步打印出 `agenthost: loaded` 的那一刻，M0 就过了。

---

## 里程碑之间的依赖（别跳）

```
M0 ──▶ M1 ──▶ M2 ──▶ M3 ──▶ M4
                      │       │
                      └───────┴──▶ M5 ──▶ M6
```

- **M5 不能在 M3 之前**：没有撤销的工具给 LLM 用是危险的
- **M4 不能跳过**：性能预算在后补时会推翻架构决策
- **M2 的 `describe` 不能省**：否则你要手写 833 个类的描述，且必然过期

---

## 如果时间被打断

进度会丢，但**知识不该丢**。所以每完成一个阶段：

1. 在 `docs/11-roadmap.md` 勾掉出口标准
2. 在 `adr/` 补一条"这个阶段遇到了什么、为什么这么选"
3. `AGENTS.md` 的"当前状态"更新一行

这三件事 10 分钟，但能让任何人（包括未来的你、包括 agent）在 3 个月内接上。