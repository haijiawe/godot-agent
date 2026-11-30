# 0007. 引擎内允许一条写死的 LLM 循环，只服务编辑器面板

- 状态：已采纳
- 日期：2026-11-29
- 影响面：`dispatch/dispatcher_llm.cpp`、`dispatch/llm_stream.cpp`、`dispatch/llm_protocol.cpp`、
  `ui/agent_dock.cpp`、`runtime/`（EditorSettings 落盘）；口径变更涉及 `docs/00` §不做什么、
  `AGENTS.md` §2.3、`docs/04` §10、`docs/05` §6.1。

## 背景

`docs/00` 原来把"不在引擎里跑 LLM"列为硬性非目标，理由是引擎不联网、不持密钥、
不解析模型输出，模型编排全在 `control-plane`。这条在 M1 成立。

后来编辑器面板要做成对话入口（docs/04 §10）：人在编辑器里选中节点、直接说一句话，
agent 就调工具干活。控制面是独立进程——要在面板里对话，就得先起 `agentctl` 或自写客户端。
于是 `dispatch/` 里长出了一条 1,155 行的循环（`dispatcher_llm` 665 + `llm_stream` 360 +
`llm_protocol` 130）：HTTP/SSE 用引擎自带的 `HTTPClient` + `TLSOptions`，零新增依赖；
模型点名的工具走和外部客户端**完全同一条** `_method_tools_call`（能力位、dry_run、
确认门、撤销栈一项不少）。

## 决定

**允许，但只有这一条，写死在两个文件里**：`dispatch/dispatcher_llm.cpp` +
`dispatch/llm_stream.cpp`（`llm_protocol.cpp` 是它们的纯函数部分）。

边界：

- key 只许住 `EditorSettings` 的 `agenthost/llm/*`，不许从环境变量读、不许回显；
- 不许引入第三方 HTTP / SSE 库；
- 不做多 provider、不做服务端密钥管理、不做工具策略——这些仍然只在 `control-plane`；
- 除这两个文件外，`agenthost` 里出现第二处 HTTP/LLM/密钥逻辑 = 拒绝合并（AGENTS §2.3）。

## 理由

**否决 A：面板只做展示，对话走外部客户端。** 这正是面板要解决的问题——要求用户
先起另一个进程、装一个 CLI，编辑器单独启动时不可用。

**否决 B：面板把请求转给本地控制面代理。** 要求控制面常驻，多一个故障点，
且把"编辑器能不能用"和控制面进程绑在一起，耦合比现在更差。

**否决 C：用 GDExtension 插件做 LLM。** 导出面里没有 `EditorUndoRedoManager` 与
`EditorInterface`（ADR 0002），工具调用无法走同一条撤销栈与确认门——等于把
"agent 改场景可撤销"这条核心保证丢掉。

**保留原非目标的实质**：不让引擎承担**编排**（多模型、策略、密钥管理、跨会话记忆）。
它只承担"面板这一条会话"，而且是最短路径。

## 代价

- `api_key` 明文进用户级 `editor_settings-4.8.tres`：不进仓库、不进 dist，但本机其他程序读得到。
- 引擎进程多了一条出站网络；离线/内网环境需要端点可达，否则面板只能显示"未配置"。
- 模型侧的 SSE / `tool_calls` 格式变化要引擎侧跟，出问题只能发新二进制——控制面方案本可以只换一个进程。
- 边界由 `check-layout.py` 的 HTTP 白名单检查兜底：除 `dispatch/llm_stream.*` 外，
  任何文件 include `http_client.h` / `http_request.h` / `tls_options.h` / `stream_peer_tls.h`
  都直接 error。自己写 socket 绕过仍需 review。

## 复核触发条件

1. 需要多 provider、额度管理或服务端密钥：回到 `control-plane`，面板退化为只读视图。
2. 面板循环超过 2,000 行，或出现第二种传输（WebSocket、gRPC）：说明它开始长成第二个控制面，抽出去。
3. 上游提供官方 AI 接入层（例如引擎级 LLM 接口）：改用它，删这条循环。
