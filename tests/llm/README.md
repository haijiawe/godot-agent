<!--
dir
purpose: 真实大模型驱动的端到端测试：让 LLM 自己决定调哪个工具，验证 agent 可用
owner: root
layer: 5
depends: [engine, control-plane]
forbidden: []
-->
# tests/llm/ — 真模型驱动

前面两层测的是"协议对不对"和"工具实现对不对"，**都不证明模型能不能用**。
这一层把真的大模型接进来，让它自己看工具清单、自己决定调哪个、我们只负责执行和验收。

## 为什么单独一层

| | `integration/` | `llm/` |
|---|---|---|
| 谁决定调什么 | 测试脚本写死 | **大模型决定** |
| 依赖 | 零（纯标准库） | 需要一个能说话的模型接口 |
| 是否可进 CI | 能（确定性） | 默认不进（模型有随机性、要花钱） |
| 抓什么 bug | 协议/实现 | **工具描述是否够模型看懂、参数是否反直觉、错误信息是否可自纠** |

真正会暴露的问题：工具描述写得太抽象模型选错工具、参数名反直觉模型填错、
错误返回没有可执行提示模型重复犯同一个错。这些用写死的脚本永远测不出来。

## 跑法

```powershell
$env:LLM_API_KEY  = '...'                  # 也可以用 --key 传入
$env:LLM_BASE_URL = 'https://z1rry.cyou'   # 默认值，Anthropic Messages 契约
python tests\llm\agent_driver.py --scenario all --json .\llm-report.json
```

| 参数 | 作用 |
|---|---|
| `--scenario` | `all` 或编号（`1`…`5`），默认 `all` |
| `--exe` | 编辑器可执行文件；默认从 `GODOT_EXE` 取，再回落到 `bin\` 下的约定名 |
| `--port` | 引擎监听端口，默认 4171（避开手工调试常用的 4141） |
| `--model` | 默认 `deepseek-v4.1-flash-1017` |
| `--max-turns` | 单个任务最多几次"模型→工具"往返，默认 10 |
| `--write` | 授予写能力（默认开；写场景才有的任务需要它） |
| `--keep-engine` | 调试用：跑完不杀引擎 |

退出码：`0` 全过，`1` 有失败，`2` 环境没准备好（引擎起不来/没有密钥）。

## 五个场景各自证明什么

| # | 任务（给模型的原话） | 验收（我们自己调工具查，不问模型） |
|---|---|---|
| 1 | 在场景根下创建一个 MeshInstance3D 叫 Cube | 节点存在、类型对 |
| 2 | 把 Box 移到 (2.5, 1, 0) | 读回 position 与目标一致 |
| 3 | 创建 Node3D 叫 Player，其下再建 Camera3D 叫 Eye | 层级对（父子关系） |
| 4 | 先建一个节点，再把它删掉 | 创建后存在、删除后不存在 |
| 5 | 做一次改动，然后撤销 | 撤销后场景节点数与初始一致 |

场景 5 是**最关键**的一条：它同时验证模型知道"我刚才做了什么"和引擎的撤销真的能撤。

## 两个环境坑（都踩过，写下来）

**1. Windows 信任库里有一张过期的 ISRG Root X2。**
Python 默认 SSL 上下文（用系统信任库）连 `z1rry.cyou` 会报
`CERTIFICATE_VERIFY_FAILED: certificate has expired`，而 PowerShell/Schannel 一切正常
（它会自己走 AIA 重新补链）。服务器发来的链其实是完整且未过期的
（叶子 2027-01、YE2 到 2028、Root YE/X2 到 2032）。

解法：显式只信 `ISRG Root X1`。第一次跑会自动把它下载到
`%TEMP%\llm-certs\isrgrootx1.pem` 并复用。**不要**用 `verify_mode=CERT_NONE` 绕过——
那等于把 API key 明文送到一个不校验身份的通道上。

**2. 工具调用只在流式返回里出现。**
`/v1/messages` 非流式时，带 `tools` 的请求会返回 `content:[{type:text,text:""}]`、
`output_tokens: 0`，**tool_use 块整个消失**。`stream: true` 就正常：
`content_block_start` 给 `tool_use`（含 id/name），随后一串 `input_json_delta` 的
`partial_json` 拼成参数。本驱动器因此**强制流式**，非流式是死路。

## 与 `ws_client.py` 的关系

工具调用与结果校验复用 `tests/integration/ws_client.py`（`WSClient` + `JsonRpcClient`），
不重复实现协议。这也意味着 `integration/` 坏掉时这一层会先报"连不上"，
先修下层，别在这层找 bug。