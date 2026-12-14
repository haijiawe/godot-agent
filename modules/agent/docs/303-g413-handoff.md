# G413 交接带上下文（handoff）与岗位深版页

岗位技能只有一页纸，装不下“怎么判”的细节；派活时又不该让子代理从零猜上游改了什么。这一层解决两件事：**深版页按需加载**，**派工单自动带上本会话的产物路径**。

## 1. 深版页（`reference/`）

- 位置：`skills/role-<岗位>/reference/<name>.md`，与 `SKILL.md` 同包，随包一起编进二进制、一起装到 `user://agent_skills/`。
- 不进上下文：`SKILL.md` 只在正文里写一行“要 <做什么> 就读 `reference/<name>.md`”，真正需要时用 `skill.load name=role-x file=reference/<name>.md` 取。
- 为什么这样切：`SKILL.md` 是**规则**（每次开工都要），深版页是**配方**（遇到具体问题才要）。全塞进主文件会让每轮都付一遍 token。
- 现有四篇：`role-qa/reference/assertion-cookbook.md`（断言怎么写）、`role-godot/reference/patterns.md`（节点组织八种模式）、`role-engine-dev/reference/query-recipes.md`（classdb/object/call/expression 的边界与判定顺序）、`role-tech-art/reference/pipeline-rules.md`（导入族、材质、合批、措辞）。

## 2. 交接块（handoff）

子代理最大的浪费是“重新找文件”。宿主现在记着本会话碰过的路径：

- 记录点：`_call_tool_in_session` 在工具**成功且非 dry-run** 之后调 `_record_touched_from_args`。
- 收什么：只收 `res://` / `user://`；参数键白名单 `path / scene_path / resource_path / file / output_path / to_path / from_path`。
- 怎么排：按最近使用、去重、上限 24 条。
- 派工时：`tool_agent_spawn` 取 `session_handoff()`，非空就在 task 后面拼

```
[handoff / 上游产物]
written, not yet applied: <本会话写过、还没验收的>
paths this session used: <本会话读/写过的>
Read these first. Stay inside your role's scope; ask before editing anything else.
```

- 回包：`handoff.changed` / `handoff.touched` 加 `changed_count` / `touched_count`；dry-run 预览带 `task_chars_with_handoff`，能看出交接块把任务撑大了多少字。

## 3. 边界

- 交接块只是**线索**，不是授权：子代理仍受自己的岗位作用域与工具白名单约束。
- 不猜内容：宿主只写路径，不复述改了什么——内容由子代理自己读。
- 不跨会话：`session_touched` 按会话存在内存里，重启即清空，不落盘、不进日志。

## 4. 校验

- `tools/check.py` 第 6 步扩到深版页：`reference/*.md` 少于 20 行即 FAIL，里面的工具族标识符同样必须是注册表真实工具。
- `tests/g413_handoff.py` 七项：空 handoff 不出现、写入后出现且只出现一次、任务文本变长、只含项目空间路径、重复写不重复计、读过的路径也不重复。
- `tests/g411_skill_packs.py` 补两项：`role-godot` 的文件树里能看到 `reference/patterns.md`，且能真的读出来（正文 > 800 字符）。

## 5. 数字

- 随包：24 包 / 47 文件 / 388456 字节。
- g411 44/0（`G411_SHIPPED=24`）、g413 7/0、`tools/check.py` OK。