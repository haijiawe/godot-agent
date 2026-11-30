<!--
dir
purpose: 架构决策记录：每个不可逆/难回退的决定一条，含否决理由
owner: root
layer: 0
depends: []
forbidden: []
-->
# adr/ — 架构决策记录

一条 ADR 只记一个**难回退**的决定。容易改的决定不需要 ADR，写在 commit message 里就够。

## 现有决策

| # | 决定 | 一句话理由 |
|---|---|---|
| [0001](0001-fork-not-rewrite.md) | 不重写引擎，fork 上游并在其中加模块 | 1.3M 行 / 5–10 人年，而目标只占 1% |
| [0002](0002-gdextension-vs-module.md) | 用引擎内 C++ 模块，不用 GDExtension | GDExtension 的导出面里**没有** UndoRedo / EditorInterface |
| [0003](0003-jsonrpc-over-websocket.md) | 对内 JSON-RPC 2.0 over WebSocket，对外 MCP | 批量、取消、双向、错误码分区都是一等公民 |
| [0004](0004-rust-control-plane.md) | 控制面用 Rust，引擎侧 C++17，脚本用 Python | 类型镜像 + 单二进制分发；**不是因为性能** |
| [0005](0005-event-stream-coalescing.md) | 事件只发"合并计数"，不发变更流 | 变更详情比变更本身大，且增量合并的负担会转嫁给每个客户端 |
| [0006](0006-zh-hans-translation-patch.md) | 中文界面缺失串用上游 `.po` 补丁补，不另建译文 | 保持唯一译文文件；模块方案会形成第二份来源，合并要人肉做 |
| [0007](0007-engine-internal-llm-loop.md) | 引擎内允许一条写死的 LLM 循环，只服务编辑器面板 | 面板要在编辑器里直接对话；编排仍归控制面 |
| [0008](0008-engine-frozen-time-scale-getter.md) | 用 5 行上游补丁补 `Engine::is_frozen_time_scale()` | 冻结与"缩放=0"在公开 API 上不可区分；影子状态会分叉 |

## 什么时候必须写 ADR

满足任意一条就写：

1. 改了 `specs/` 里的东西（协议版本、能力位、目录层级）
2. 引入或移除一个依赖（一个新的 crate、一个新的 thirdparty 库）
3. 定了不可逆的格式（线协议、句柄编码、patch 应用方式）
4. 否决了一个看起来更简单的方案——**否决理由比采纳理由更值钱**

## 格式

```markdown
# NNNN. 决定的一句话标题

- 状态：已采纳 / 已废弃 / 被 NNNN 取代
- 日期：YYYY-MM-DD
- 影响面：哪些目录、哪些文件

## 背景
当时面对什么约束，有哪些真实数据。

## 决定
具体选了什么，边界在哪。

## 理由
为什么是它。**必须包含被否决的方案和否决理由。**

## 代价
这个决定让我们失去了什么。

## 复核触发条件
什么情况下要重新考虑（不给这个就是耍流氓）。
```

## 纪律

- **ADR 不改历史。** 决定变了就新写一条，旧的在"状态"里标"被 NNNN 取代"。
- **ADR 不写实施细节。** 怎么实现去 [../docs/](../docs/README.md)，怎么走去看 [../docs/11-roadmap.md](../docs/11-roadmap.md)。
- **ADR 里的数字要能被复核。** 写"1,306,529 行"而不是"上百万行"。
