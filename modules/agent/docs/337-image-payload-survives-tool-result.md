# 337 — 截图 base64 被文本化顺手删掉，以及四条探针收口

日期：2026-12-15
前置：`docs/336`（快路径会话与任务行刷新），HEAD `c58dcfa6`

## 现场

`g99_llm_vision` 连续 11 条红：`multi_images` / `multi_last` / `multi_answer` /
`budget_*` / `turn_*`。全部呈现同一个形状 —— 模型收到了工具结果文本，但请求里没有
任何 `image_url`。

打点顺序读下来，链条很短：

```
ARGTRACE tool=editor.view action=screenshot include=1 vision=1
SHOTTRACE inc=1 b64=1 keys=16 bytes=160433     # 工具确实生成了 base64
HOSTTRACE b64=1 keys=16 ok=1                   # host 返回时 base64 还在
VISTRACE ... b64=0 keys=17 reason=no_base64    # 视觉取图时已经没了
```

工具写完、宿主返回都还在，进了 `LlmAgent::_append_tool_result` 之后消失，且键数
16 → 17（少一个 `base64`、多两个标记键）。

## 一、真 bug：`tool_result_text()` 就地改了调用方的结果

`llm/llm_protocol.cpp:570` 的职责是把工具结果转成给模型看的文本，图片载荷不该进去
（几十上百 KB，纯噪音）。它先复制一份再删：

```cpp
Dictionary result = p_tool_result.duplicate();   // 浅拷贝
...
Dictionary data = result["data"];                // 仍然是调用方那个内层字典
data.erase("base64");                            // 于是删的是真结果
data["image_base64_removed"] = true;
```

`Dictionary::duplicate()` 默认**浅拷贝**，内层 `data` 与原结果共享同一个引用。这一刀
下去，调用方手里的工具结果也失去了 `base64` —— 而 `_append_tool_result` 之后还要用
这份结果喂 `extract_tool_image()`。视觉管线从设计上永远拿不到图，注释里写的
“extract_tool_image() reads the original dictionary before this function is called”
在实现上是错的：这个函数比取图先跑。

**修法**：`duplicate()` → `duplicate(true)`，并注明原因。深拷贝对字符串是引用复制，
160 KB 的 base64 不会真被搬一次。

## 二、真 bug：计划族被“长尾工具过滤”二次裁掉

`g236_llm` 的 `planned family survives pruning` 报 `missing: ['scene_validate']`。
`_build_tools()` 里有两道过滤：先按计划声明过的族收窄，再按“core 或已加载”保留长尾。
第二道不知道第一道放过谁，于是 `scene.mutate`（core）留下、`scene_validate`（非 core）
被丢。计划自己写了校验步，模型却没有校验工具。

**修法**：计划族集合提到函数级 `HashSet<String> planned_families;`，长尾过滤条件加
`|| planned_families.has(family)`（族名按第一个 `.` 切）。

## 三、探针口径

- `g236_llm` 的 `fork truncates earlier user turns`：运行上下文快照也是 `role=user`
  的消息，且引用了当前请求文本，mock 把它数成了用户轮次。改为跳过以
  `<system-reminder>` 开头的 user 文本（HTTP payload 里没有单独的 `runtime_context` 键，
  只能靠前缀）。
- `g60_editor_additive_select`：headless 下 2D 视口塌成 `[611, 31]`，框选没有可点的
  像素；`--headful` 下是 `[1227, 479]`，36/36 全过。驱动读 `editor.view state` 的
  `viewport_size`，高度 < 64 时打印 `SKIP 2D box selection: headless 2D viewport
  collapses to ...; rerun with --headful` 并跳过那 5 条检查（不是假绿：其余 29 条照跑）。
- `g173_chat_model_picker`：composer 的模型座位已经是 chip，按钮自身文本被清空，模型名
  在子 Label `ChatModelChipName`、effort 在 `ChatModelChipEffort`，文案是
  `Low/Medium/High/...`（中文 `低/中/高`）而不是 `Fast/Deep`。探针加 `_chip_model_text()`
  助手并改断言。
- `g100_vertical_slice` / `g100_playthrough`：首次启动打一条引擎 ERROR
  `Can't get file as string from path 'user://agent_tasks.json'`（任务库不存在时无条件读）。
  `TaskStore::_load()` 先 `FileAccess::exists()` 再读，读失败才 `ERR_PRINT`。

## 证据

| 探针 | 修前 | 修后 |
| --- | --- | --- |
| `g99_llm_vision` | FAIL 11 条 | PASS `REQUESTS=9 MAX_IMAGES=2 PHASES=budget,multi,never,turn` |
| `g236_llm` | FAIL 2/25 | PASS 25/25 |
| `g100_vertical_slice` | FAIL `no_engine_errors` | PASS 8.2s |
| `g100_playthrough` | FAIL `no_engine_errors` | PASS 36.6s |
| `g60_editor_additive_select` | FAIL 3 条框选 | PASS 29/0 + 1 SKIP（headless） |
| `g173_chat_model_picker` | FAIL 3 条 | PASS |

`g8` / `g9` / `g10` / `g3b` 的修复见 `docs/336`。

## 边界

- `tool_result_text()` 现在不会改动入参，但历史里存的仍是去掉载荷的文本 —— 这是有意
  的：图片只在当轮请求里作为 `image_url` 出现，日志不重复存。
- `g99` 需要真实窗口（headless 没有渲染输出），`run_all` 目前统一 headless 跑，
  所以这条要靠单跑或 `--headful` 类驱动确认；不给 `run_all` 加 headful 是有意的，
  并行/无桌面环境会假红。
- `g266_build_chain` / `g267_gdextension_build` 的 `engine build pipeline could not be
  resolved {'config_path': ''}` 仍按外部依赖缺口记账，未在本轮处理。