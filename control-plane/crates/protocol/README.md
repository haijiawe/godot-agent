<!-- dir
purpose: 协议镜像：生成物 + 最小 JSON 错误响应（无业务逻辑）
owner: control-plane
layer: 1
depends: []
forbidden: [client, mcp, schema, agentctl]
file_types: [.rs, .toml, .md]
max_files: 10
-->
# protocol/ — 线协议的 Rust 投影

一句话：**把 `specs/protocol.toml` 变成 Rust 能编译的常量，并且一个依赖都不引入。**

同一份 spec 有两个投影，必须一起改、一起校验：

| 投影 | 文件 | 谁生成 |
|---|---|---|
| C++ / 引擎侧 | `engine/modules/agenthost/protocol/errors.gen.h` | `tools/gen-protocol.py` |
| Rust / 控制面 | `crates/protocol/src/generated.rs` | `tools/gen-protocol.py --rust` |

» 校验两边是否最新：`python tools/gen-protocol.py --check`

## 这里有什么

| 文件 | 是生成的吗 | 干什么 |
|---|---|---|
| `src/generated.rs` | ✅ **不能手改** | `ErrorCode`（19 个变体，含 `wire_code/name/message/hint/retry/from_wire`）、10 个 `METHOD_*`、9 个 `EVENT_*`、`PROTOCOL_VERSION` |
| `src/lib.rs` | ❌ 手写 | `ALL_ERRORS` 数组、`escape_json`、`error_response`，以及把上面"必须成立"写成测试 |
| `Cargo.toml` | ❌ 手写 | 依赖表**故意为空**（理由见下） |

## 为什么零依赖

1. **构建机可能没网。** 本项目的构建环境要过代理（见 [../../adr/0004-rust-control-plane.md](../../adr/0004-rust-control-plane.md)），`cargo` 拉 crates.io 是最容易在别人机器上卡住的一步；
2. **失败原因要可分辨。** 这个 crate 同时受"生成物过期"和"依赖漂移"两种影响，两者混在一起时构建失败的原因很难判断；
3. **与引擎侧对称。** 引擎侧是 C++17 + 极少外部依赖，两侧策略一致才好对照。

代价是错误响应要手写 JSON 转义（`escape_json` 约 25 行）。等真需要解析**任意** JSON 响应时
再引 `serde_json`——那时把 `escape_json` 换掉、调用点不用动，并在 ADR 里记一笔。

## 测试守的是什么

`cargo test -p agenthost-protocol` 跑 12 条断言，每条对应 `specs/protocol.toml` 里的一句话：

| 测试 | 守的规则 |
|---|---|
| `all_codes_are_listed` | 新增错误码时 `ALL_ERRORS` 不能漏 |
| `wire_codes_are_in_the_documented_ranges` | 标准错误在 -32700..-32603，业务错误在 -32099..-32001 |
| `names_are_unique_snake_case` | `name()` 唯一且 snake_case（日志与 `data.error_name` 依赖它） |
| `business_errors_must_have_hint` | 业务错误必须有 hint，标准错误不能有 |
| `retry_policy_is_a_known_verb` | `retry()` 只能取约定的 8 个值 |
| `error_response_shape` | 响应结构与 `docs/05-protocol.md` 一致 |
| `escape_json_*` | 引号/换行/控制字符转义，中文**不**转义 |
| `methods_and_events_are_namespaced` | `$/` 前缀是 JSON-RPC 保留命名空间 |

`business_errors_must_have_hint` 这条不是形式主义：它挡的是"生成器给标准错误也编了个 hint"
这种看起来很贴心、实际会误导 LLM 的错误——"你的 JSON 坏了"没有可执行的下一步。

## 改协议的流程

```bash
# 1. 只改 spec
vim specs/protocol.toml

# 2. 重新生成两边
python tools/gen-protocol.py --rust

# 3. 校验两边都是最新的
python tools/gen-protocol.py --check

# 4. 跑测试（会抓住生成物与手写逻辑不一致的情况）
cargo test -p agenthost-protocol
```