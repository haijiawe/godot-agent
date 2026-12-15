# 329 请求体里的本地字段让"精确请求缓存"永远不命中

`g145_llm_cache` 一次红七条，全部指向同一件事：同一个问题问两遍，第二遍是 `misses` 而不是 `hits`，`stores=2`、`hits=0`。

## 现场

把两次请求体落盘对比，唯一的差异是：

```
"unix_time": 1797319108.354     ← 第一次
"unix_time": 1797319108.416     ← 第二次
```

`unix_time` 是 `LlmAgent` 写进消息字典的时间戳，给聊天记录里的时钟标签用（`agent_dock.cpp` 的 `_format_message_clock`）。发给 OpenAI 兼容端点的请求体是 `body["messages"] = p_messages` 直接整份塞进去的，于是这些**只在本地有意义**的字段一并上了线：

- `unix_time`：每个请求都不一样 → 缓存键（`endpoint + api_key + body` 的 sha256）永远不同，精确请求缓存等于没有；
- `runtime_context` / `runtime_hash`：编辑器快照提醒的内部标记；
- `images`：已经被展开成 `content` 里的多模态片段，原字段是冗余。

顺带还有两个后果：每次请求多传一份没人用的元数据，以及部分严格校验未知字段的网关会直接 400。

## 修法

`llm/llm_protocol.cpp` 的 OpenAI 兼容路径不再原样转发消息字典，改成按协议白名单重建：

```cpp
static const char *const keys[] = { "role", "content", "name", "tool_calls", "tool_call_id" };
```

`content` 整体保留（多模态的 `image_url` 片段就在里面），别的键一律不上线。Anthropic 路径本来就逐字段读取，不需要改。

## g133：把写死的"6 个资源"改成随现场算

`g133_resources` 红了四条，都是同一个数字：面板显示"8 个文件"，探针要 6。

原因是这轮 mock 除了直接读四个文件，还做了一次 `res://` 的 `mode=tree` 根目录列举；fixture 根目录后来多了 `g273_scene.png`、`g140_large.png` 两个文件，列举出来的资源自然从 6 变成 8。三个被直接读过的文件（`main.gd`、`main.tscn`、`g130_shot.png`）同时出现在列举里，`count` 因此是 2——这是"同一路径被触碰两次就累加"的正常行为，不是重复行（`plugin.gd` 在 `addons/` 下，depth=0 不递归，仍是 1）。

改成按现场算：`expected_count = resources.size()`，面板条目数、状态栏文案、切走再切回后的恢复数量全部对齐这个值；`resource_count` 只保留一个 ≥6 的下限，`script_count` 改成 ≥2。断言的不变量变成"面板与追踪集一一对应、同一路径去重后只占一行"，不再依赖 fixture 里恰好有几个文件。

## 验收

| 探针 | 结果 |
| --- | --- |
| `g145_llm_cache` | PASS（修复前 7 条红） |
| `g133_resources` | PASS 4.8s（修复前 4 条红） |
| `g128_vision_mode` / `g131_image_budget` | PASS 3.7s / 3.7s（多模态 content 未受影响） |

## 教训

- "缓存不命中"先对比两次请求体，别先怀疑缓存容器。这次缓存实现完全正确，是输入里混进了本地字段。
- 只要有一处 `body[...] = 内部字典`，这类问题就会反复出现。协议层应该是显式的：什么字段允许上线，写清楚。
- 探针里的魔法数字（6 个文件）迟早会和 fixture 打架；能算出来的期望值就别写死。