# G139 资源面板扫描工具结果

## 目标

G133 的资源面板只从工具调用参数里提取路径，工具结果里才出现的文件不会进入列表。G139 把同一份提取逻辑扩到工具结果：模型用 `workspace.read mode=tree` 列目录、用 `resource.references` 查引用、用 `resource.list` 列资源时，返回的文件也会出现在 Workbench `Resources` 页和 `llm_state.resources` 里。

## 后端

`LlmAgent::resources()` 现在分两段扫描：

1. assistant 的 `tool_calls`：沿用 G133 的参数键白名单，记录 `call_id → tool` 与本次调用已经看过的路径集合。
2. `role="tool"` 的结果消息：按 `tool_call_id` 找回工具名，只处理会碰文件的工具；把 `content` 当 JSON 解析后，用同一套路径键与扩展名白名单扫描。

新增约束：

- 结果内容超过 2 MiB 直接跳过，避免一次面板刷新把整份源码当 JSON 解析。
- 结果扫描的递归深度上限 8、节点预算 4000；参数扫描预算 2048。预算耗尽就停止，不报错。
- 同一次工具调用里，参数和结果都出现的同一路径只记一次；`count` 表示被多少个工具调用触碰，不是字符串出现次数。
- 结果里只有 `content` 这类非路径键，不会被当成路径；返回的源码文本不会产生误报。
- 工具名仍按 `tool_call_id` 映射回 `workspace.read` 这类真实工具名，`tool` / `action` 字段与参数侧一致。

## 验收

扩展 `tests/g133_resources.py` 的同一 chat 流程：

- 读 `res://main.gd`、`res://main.tscn`、`res://g130_shot.png`（参数路径，G133 原断言）。
- 读 `res://addons/g126_probe/plugin.gd`：该路径同时出现在参数和结果里，`count` 必须为 1，验证同调用去重。
- `workspace.read mode=tree path=res:// depth=0`：结果里只有 `res://project.godot` 是新路径，验证“只在结果里出现”的路径能进面板；该路径的 `tool` 必须是 `workspace.read`、`kind` 必须是 `file`。
- 树结果再次触碰 `main.gd`，其 `count` 变为 2，验证结果侧确实产生了触碰而不是被整体忽略。

新增 markers：`resource_result_path`、`resource_result_tool`、`resource_result_kind`、`resource_dedupe`、`resource_result_touch`；原 `resource_count` / `state_resources` / `ui_state_resources` / `resource_list_count` / `restored_*` 的期望从 3 改为 5。G140 又给同一 fixture 增加 1600×900 的 `g140_large.png`，tree 结果会多触碰一条图片，期望值随之为 6，并新增 `resource_large_fixture`；见 [146-g140-preview-cache.md](146-g140-preview-cache.md)。

结果：`G133_RESOURCES=PASS`、`G133_RESULT=PASS`；`tests/g126_plan_repair.py` 的 repair / budget 两模式 `G126_RESULT=PASS`；构建 `EXIT=0`，32.92s；`tools/check.py` 117 tools / 12 capabilities / 142 Python files。

## 边界

- 仍只认路径键白名单；结果里用 `files`、`items` 等键装纯字符串路径数组时，只有在元素字典里带 `path` 才会被收。
- 不扫描工具结果里的 `content` 文本；源码中出现的 `res://` 字符串不会进面板。
- 超过 2 MiB 的结果不扫描；被截断的前 4000 个节点之后的路径可能漏掉。
- 面板仍是每会话最近 50 条、最新优先；没有按类型过滤或手动移除。
- `resources()` 每次调用都会重扫历史；工具结果解析增加了 CPU 成本，但没有做缓存。

## 文件

- `engine/modules/agent/llm/llm_agent.cpp`：带预算的路径扫描、`call_id` 映射、结果 JSON 扫描、同调用去重。
- `tests/g126_plan_repair.py`：mock 增加 `plugin.gd` 读取与 `tree` 调用；`RESOURCE_MARKERS` 扩五项。
- `tests/fixtures/g126-project/addons/g126_probe/plugin.gd`：资源探针的新断言与 5 条期望。
- 证据：`docs/evidence/g139/`。
