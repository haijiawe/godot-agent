# 03 · 技术栈选型

先给结论，再给理由。所有约束都来自对 `D:\Godot` 的真实检查。

## 0. 三条硬约束（不可协商）

| 约束 | 证据 | 后果 |
|---|---|---|
| 引擎内代码必须是 **C++17** | `SConstruct:916` "C++17 is required as we need guaranteed copy elision as per GH-36436"；`SConstruct:928` `env.Prepend(CXXFLAGS=["/std:c++17"])` | 模块**不能**用 C++20/23 特性（concepts、ranges、`std::span` 等），否则要么改全局标准（污染上游）要么编译不过 |
| 引擎内代码必须能看见 `Variant`/`StringName`/`Object`/`Ref<T>`/`ClassDB` | 全部是引擎 ABI 类型 | 用任何非 C++ 语言写"引擎内"部分 = 每次调用过 FFI 边界 → 与"性能优先"直接矛盾 |
| 构建系统是 **SCons**（不是 CMake） | `SConstruct` 53KB + `methods.py` 65KB | 引入 CMake 会与模块/builders 体系冲突；不折腾，沿用 SCons |

另外两个现成优势，别浪费：

- `.clangd` / `.clang-tidy` / `.clang-format` 已就位 → clangd 索引 + 静态检查现成，**agent 也可用**（clangd 能给 LSP 级的跳转/诊断）
- `thirdparty/doctest` 已内置，`tests/` 有 187 文件 / 63,991 行 → 单元测试不用引入新框架

## 1. 分层 × 语言

```
┌─────────────────────────────────────────────────────────┐
│ control-plane/           Rust                            │
│  MCP server · LLM 编排 · 策略 · schema 编译 · 录制回放    │
└──────────────────────┬──────────────────────────────────┘
                       │  JSON-RPC 2.0 over WebSocket
┌──────────────────────▼──────────────────────────────────┐
│ engine/modules/agenthost/   C++17                        │
│  transport · dispatch · tool registry · undo · 权限       │
└──────────────────────┬──────────────────────────────────┘
                       │  进程内直接调用（零编组）
┌──────────────────────▼──────────────────────────────────┐
│ engine/godot/            C++17（上游，只读）              │
│  ClassDB · SceneTree · EditorInterface · UndoRedo · RD    │
└─────────────────────────────────────────────────────────┘
```

| 层 | 语言 | 能不能换 |
|---|---|---|
| 引擎内核 | C++17 | **不能**（131 万行，见 01） |
| 引擎内模块 | **C++17** | 不能（ABI 约束） |
| 控制面 | **Rust** | **能**（协议隔离，见 §3 的换法） |
| 构建/校验脚本 | **Python 3（仅标准库）** | 能 |
| 测试 | doctest（C++）+ cargo test（Rust） | 能 |

## 2. 为什么控制面是 Rust，而不是 Go / TS / Python

先纠正一个常见混淆：**控制面不在性能热路径上。**

引擎内分发目标 p50 ≤ 50 µs；而控制面每次工具调用的真实瓶颈是 **LLM 往返 300–3000 ms**。
控制面里 100 µs 和 3 ms 的差别，在端到端时间上完全不可观测。
所以**选控制面语言时，性能不是主要理由**——谁拿性能当理由，谁就在骗自己。

那真正的理由是什么？三个工程属性：

| 维度 | Rust | Go | TypeScript/Node | Python |
|---|---|---|---|---|
| 常驻内存 | **2–5 MB** | 20–40 MB | 120–200 MB | 40–80 MB |
| 分发形态 | **单静态二进制 ~5MB** | 单二进制 ~15MB | 需要 node 运行时 | 需要解释器 + venv |
| p99 延迟抖动 | **无 GC 停顿** | GC 亚毫秒 | GC 数毫秒 | GIL + GC |
| 长连接并发模型 | tokio task（**极省**） | goroutine（省） | event loop（够） | asyncio（够） |
| MCP 生态 | `rmcp`（可用） | 社区实现 | **官方 SDK（最全）** | 官方 SDK |
| **agent 写这个代码的难度** | **高**（借用检查） | **低** | **最低** | 最低 |
| 跨平台交叉编译 | 好 | **最好** | 中 | 差 |

选 **Rust** 的理由（按权重）：

1. **单静态二进制 + 无运行时**。用户机器上不该出现 "先装个运行时"。
   引擎是双击就开的 `.exe`，控制面也应该是双击就开的 `.exe`。
2. **无 GC = 无监管复杂度**。控制面要 7×24 挂着、要能 attach/detach 到多个引擎实例、
   要处理 LLM 流式响应和取消。没有 GC 就没有"暂停导致的连接超时"这类幽灵 bug。
3. **协议即契约**。`serde` + 枚举 + `#[non_exhaustive]` 让"协议字段改了但一端没跟上"
   变成**编译错误**而不是运行时惊喜。这对一个会有两种语言的系统很关键。
4. **策略引擎要正确性**。权限判定写错的后果是"agent 把项目改坏了"。
   Rust 的类型系统在这类布尔逻辑上比动态语言可靠。

代价，必须承认：

- **agent 写 Rust 比写 Go/TS 慢**。借用检查会让 agent 多绕两圈。
  **缓解**：控制面目标 **≤ 8,000 行**，只做编排不做业务；接口窄、类型少；
  每个模块配一份"改这里会怎样"的注释。把 Rust 限制在"薄而正确"的形态。
- **迭代速度**比 TS 慢。缓解：`cargo watch` + 热重载配置（不重载二进制）。

### 什么时候该换成 Go（明确的触发条件）

如果出现下面**任意两条**，就换 Go，别犹豫：

- 控制面代码量超过 15,000 行（说明它在膨胀，不再是"薄编排"）
- agent 改控制面时反复卡在借用检查、单次改动 > 30 分钟
- 需要大量平台特定集成（系统托盘、注册表、COM、多平台安装器）

**换的成本**：约 2 周（协议不变，只重写客户端 + MCP 适配层）。
这正是把协议单独抽成 `docs/05` + `specs/protocol.toml` 的目的——**为将来留换语言的自由**。

### 为什么不是 TypeScript 控制面

MCP 官方 SDK 确实在 TS。但：
- 常驻 120–200 MB 内存，对一个"辅助工具"来说太重
- 需要用户装 Node（或打包 SEA，体积反而更大）
- 动态类型 + 协议契约 = 我们最不想要的那种组合

**但**：如果将来要做 Web UI（工具面板、会话回放可视化），那部分用 TS，只做前端，
不进控制面核心。这是我唯一会给 TS 的位置。

## 3. Rust 依赖清单（保持最少）

```toml
[dependencies]
tokio = { version = "1", features = ["rt-multi-thread", "net", "io-util", "sync", "time", "macros"] }
serde = { version = "1", features = ["derive"] }
serde_json = "1"
tokio-tungstenite = "0.24"      # WS 客户端
clap = { version = "4", features = ["derive"] }
tracing = "0.1"
tracing-subscriber = { version = "0.3", features = ["env-filter"] }
thiserror = "2"
```

**不带**：`reqwest`（LLM 调用用 `tokio` + 手写 HTTP/1.1 或 `hyper`，视 M5 需要）、
`rmcp`（M5 评估后再决定，先手写 stdio JSON-RPC，代码量 < 300 行）。
原则：**每个依赖都要能说清"为什么不用标准库"**。

## 4. 序列化：JSON 为主，二进制为辅

| 用途 | 格式 | 理由 |
|---|---|---|
| 控制消息（工具调用/结果/事件） | **JSON 文本** | MCP 原生、agent 可读可调试、人也能看 |
| 大块二进制（截图、网格、音频） | **二进制帧**（`0x01` + u32 len + payload） | 避免 base64 的 33% 膨胀 + 编解码开销 |
| 批量工具调用 | **JSON 数组 envelope**（`batch`） | 一次往返做 N 件事，摊薄 RTT |
| 引擎内部对象序列化 | `Variant` 直传，不转 JSON | 零拷贝；只在出进程时序列化 |

**关于 Godot 的 JSON**：`JSON::parse_string` 返回 `Variant`（`core/io/json.h:36`），
内部走 `char32_t` + `Dictionary`/`Array`，对大文档偏慢，且分配多。
所以：**控制消息小（< 8KB）无所谓；批量操作一律走 `batch` + 二进制，不要拼巨型 JSON。**
M2 加一个基准测量它，M4 若超标再评估替换为 msgpack 或自写解析器（见 08 的阈值）。

## 5. 工具链

| 用途 | 工具 | 说明 |
|---|---|---|
| 编译引擎 | **SCons** + MSVC 14.51（`D:\Visual Studio`） | `python -m SCons platform=windows target=editor dev_build=yes -j20` |
| 编译控制面 | **Cargo**（rustup stable） | `cargo build --release` |
| 格式化 C++ | `clang-format`（沿用引擎 `.clang-format`） | **不要自定义风格**，否则 patch 冲突 |
| 静态检查 C++ | `clang-tidy`（沿用 `.clang-tidy`） | |
| LSP / 索引 | `clangd`（`.clangd` 已配） | agent 可用它做跳转 |
| 性能剖析 | **Tracy**（引擎内置支持！） | `profiler=tracy profiler_path=<tracy>` |
| 脚本 | **Python 3，仅标准库** | 保证任何机器 `python xxx.py` 就能跑 |
| 任务编排 | PowerShell 脚本（`tools/*.ps1`）+ Python | 不引入 `just`/`make`，少一个依赖 |

### Tracy 是白送的性能武器

`SConstruct:216`：
```python
"profiler", "Specify the profiler to use", "none", ["none", "tracy", "perfetto", "instruments"]
```

`core/profiling/profiling.h:53` 直接 `#include <tracy/Tracy.hpp>`，
并提供了 `GodotProfileZone(m_zone_name)` 宏（`:63`）。

意义：**我们可以在工具分发路径上打 `GodotProfileZone`，
然后在 Tracy 里看到"agent 调用 → 引擎执行"落在同一帧的同一时间轴上**，
和渲染、物理、脚本的耗时直接对比。这是排查"agent 让帧掉了"的最强工具，
而且不需要自己造。

## 6. 一句话总结

| 问题 | 答案 |
|---|---|
| 引擎用什么 | **C++17 + SCons + MSVC**（不是选择，是约束） |
| 我们的代码用什么 | **C++17（模块）+ Rust（控制面）+ Python（脚本）** |
| 性能最好的是什么 | 引擎内 C++ 直调（零编组）；这才是性能所在 |
| agent 好写吗 | 引擎内 C++ 是**最难的**，所以模块要小、要规矩（见 10）；控制面 Rust 中等；脚本 Python 容易 |
| 最容易被忽悠的选择 | "用 Rust 重写引擎"——性能不一定更好，但一定做不完 |
| 最容易被低估的选择 | "用 GDExtension 就行"——碰不到编辑器内部，功能天花板低（见 ADR 0002） |