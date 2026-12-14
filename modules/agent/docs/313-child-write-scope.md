# 313 子代理写入范围：单文件授权与内容里的路径

## 现场

`g296_team_game` 的真模型团队跑里，主代理把「写 `res://.agent/acceptance.json`」派给了
`program-lead`，`spawn` 带了 `write=true` / `write_tools=["workspace.write"]` /
`write_paths=["res://.agent/acceptance.json"]`。子代理的汇报原文：

> **结论：本任务因写入路径守卫拦截而未能写入文件，`res://.agent/acceptance.json`
> 没有被写入磁盘（写入被拒绝，未执行）。** 原因不在我使用的工具，而在守卫会扫描
> **写入内容里**的 `res://` 路径。

工具记录证实了这一点：`CHILD_TOOLS` 的最后一次调用是
`workspace.write` → `policy_denied`，`message` 为
`tool arguments are outside the child write-path scope`。工程目录最终只剩 `project.godot`
（596 B），`breakout/` 一个文件都没有。

## 两个真 bug

**一、文件级授权永远匹配不上自己。** `_normalize_write_prefix()` 给每个 scope 条目补尾斜杠，
于是 `write_paths=["res://.agent/acceptance.json"]` 被当成目录前缀
`res://.agent/acceptance.json/`，而目标路径 `res://.agent/acceptance.json` 不以它开头 ——
**授权了这个文件，却写不了这个文件**。路径前缀检查本身没错，缺的是「条目就是一个文件」这一种。

**二、内容里的 `res://` 被当成第二个写入目标。** `_args_inside_write_scope()` 递归遍历**整个**
参数字典，对每个字符串做 `res://` / `user://` token 扫描，命中就必须落在 scope 内。于是

```
workspace.write(path="res://.agent/acceptance.json",
                content="{ \"main_scene\": \"res://breakout/main.tscn\" }")
```

被判为「写了 `res://breakout/main.tscn`」而拒绝。任何引用工程自身资源的脚本、场景、
JSON 契约都会被拦 —— 子代理实际上什么活都干不了。这不是「某个工具的参数写错了」，
而是判据把**引用**当成了**目标**。

## 修法

`agent_host.cpp`：

- `_path_inside_write_scope()`：先做精确相等，再做前缀匹配。`..` 段仍然直接拒绝。
- 删掉 `_args_inside_write_scope()`（全书扫描），换成按**参数名**认目标：
  - `_is_write_target_arg()`：`path` / `paths` / `file` / `files` / `dir` / `directory` /
    `folder` / `from` / `to` / `target` / `output` / `save_to`，以及 `*_path` / `*_paths` /
    `*_file` / `*_dir` 后缀。
  - `_collect_write_targets()`：只在这些键上取值；`operations` / `properties` /
    `scenes` 这类载荷按**键名**递归下钻，命中 `path` 才收，不再扫字符串内容。
  - `_collect_patch_targets()`：`workspace.apply_patch` 的目标写在 diff 头里
    （`*** Update File:` / `*** Add File:` / `*** Delete File:` / `+++` / `---`），
    单独从载荷里解析，避免「内容不是目标」的误判又不放过 patch 越界。
  - `_path_tokens_inside_write_scope()` / `_targets_inside_write_scope()`：token 化逻辑保留，
    但只跑在目标参数上；没有 `res://` / `user://` token 的目标交给工程沙箱管。

`write_paths` 的语义因此固定为：**约束这次调用要写哪个文件**，不约束文件内容提到了谁。

## 证据（A/B）

`tests/fixtures/g159-write-team` 新增两段场景，`tests/g159_write_team.py` 新增两个 mock 分支：

| 场景 | 授权 | 子代理实际动作 | 期望 |
| --- | --- | --- | --- |
| `G159_TEAM_FILE_SCOPE` | `res://g159_out/only.txt` | `workspace.write(only.txt, content 里含 res://forbidden/mention.txt)` | 进审批、批准后落盘，内容原样保留该路径 |
| `G159_TEAM_FILE_ESCAPE` | `res://g159_out/only.txt` | `workspace.write(other.txt)` | `policy_denied`，不进审批，文件不存在 |

同一份探针在回退补丁后的二进制上跑：

```
G159_FAIL=filescope_pending_present  →  recent_tools: workspace.write policy_denied
                                        "tool arguments are outside the child write-path scope"
G159_FAIL=filescope_pending_args_content
G159_FAIL=filescope_file_content
G159_FAILURES=3
```

补丁回来后：

```
RUN_PASS=g159_write_team 11.8s
G159_CHECKS=102
```

`G159_CHECKS` 从 91 涨到 102（新增 11 条断言）；`fileescape_*` 在两边都是绿的 —— 越界仍然被拒，
说明修复没有把范围检查降级成「只要有一个参数提到授权文件就放行」。

## 回归

| 探针 | 结果 |
| --- | --- |
| `g159_write_team` | PASS 11.8s（102 检查） |
| `g269_team_task` | PASS 12.2s |
| `g270_team_edge` | PASS 13.8s |
| `g292_changes_tools` | PASS 5.3s |
| `g94_scene_create_wait` | PASS 12.2s |

`modules/agent/tools/check.py`：7 步全 OK（173 工具 / 25 岗 / 13 playbook / 49 skill / 277 py）。

## 仍开着

`g296` 的模型段还没用「修好之后的写入链路」重跑一遍团队从零做打砖块；
`g296` 的两条派工提示（只读子代理 system prompt、`write_hint`）本轮一起提交，
但只有「主代理把只读派工改成 `respawning with write=true`」这一条正向证据。