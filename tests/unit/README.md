<!--
dir
purpose: 纯 Python 单测（不启动引擎）：路径规则、协议帧、schema 与 JSON 数字归一
owner: root
layer: 5
depends: [engine, tools, tests/integration]
forbidden: []
-->

# tests/unit — 不启动引擎的单测

这个目录放**纯 Python、秒级、不需要引擎**的断言。它补的是另一个极端：
集成测试全部依赖真引擎，跑一轮几十秒；改了路径规则、帧编码或 schema 生成器时，
先在这里红，比等引擎起来再发现快一个数量级。

C++ doctest 将来仍可放在本目录的 `agenthost/` 子目录（镜像模块结构），
但当前仓库没有接 doctest 构建，所以本目录先只收 Python。

## 跑

```powershell
python tests\unit\run.py
```

退出码：`0` 全过 / `1` 有失败。没有 pytest、没有第三方依赖。

## 覆盖什么

| 文件 | 断言 |
|---|---|
| `test_paths.py` | 引擎进程匹配用的路径归一（`/`→`\`、大小写、尾分隔符）、`check-layout` 的 README 头部解析与深度豁免 |
| `test_protocol_numbers.py` | JSON-RPC id 的 42/42.0 归一、`ws_client` 帧头编码（短/126/64K 分界、mask 位）、信封形状 |
| `test_schema.py` | `gen-schema` 的默认值字面量、整数边界（bool 不算 int）、重复工具名拒绝、`render_json` 的字段与数字类型 |
| `test_oai_schema.py` | 引擎 ParamSpec → OpenAI function schema：`float`→`number`、`handle` 最小值 0、enum/数组/默认值 |

**不覆盖**：引擎内 JSON→Variant 的递归归一（那是 C++，需要真引擎）。
这里能证明的是**客户端侧**不会把 `42` 写成 `42.0`、不会把帧头长度写错；
引擎侧的数字类型回归仍由 `tests/integration/test_m1.py` 的原始文本断言兜底。
