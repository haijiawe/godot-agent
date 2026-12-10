# G234 团队路径级参数规则：显式声明，执行前拒绝

> 结论：团队策略不再只回答“这个角色能不能用这个工具”。角色可以给某个工具声明路径参数和路径白名单/黑名单；宿主在参数校验前检查，越界返回 `policy_denied`，文件不会被读写。

## 1. 策略格式

```json
{
  "version": 1,
  "default_role": "viewer",
  "roles": {
    "path_guard": {
      "allow": ["workspace.read", "workspace.search"],
      "rules": [
        {
          "tool": "workspace.read",
          "path_args": ["path"],
          "allow_paths": ["res://project.godot"],
          "deny_paths": ["res://secrets/*"]
        }
      ]
    }
  }
}
```

| 字段 | 含义 |
|---|---|
| `tool` | 工具名或模式：精确、`prefix*`、`*` |
| `path_args` | 该工具的哪些参数是路径；字符串或字符串数组；只检查显式声明的参数 |
| `allow_paths` | 路径白名单；为空表示不限制 |
| `deny_paths` | 路径黑名单；命中即拒绝，跨角色也优先 |

## 2. 判定顺序

1. 先按 G148/G149 判工具是否允许；不允许直接 `policy_denied`。
2. 再收集所有选中角色中匹配该工具的 `rules`。
3. 取 `path_args` 里的字符串/字符串数组，统一 `\` 为 `/`。
4. 任一 `deny_paths` 命中 → 拒绝；有 `allow_paths` 且没有任何一条命中 → 拒绝。
5. 拒绝发生在 `validate_args` 与工具实现之前；回包带 `tool`、`roles`、`path`、`policy_path`。

没有声明 `rules` 的角色完全保持旧行为；策略文件无 `rules` 时行为不变。无效规则（缺 `path_args`、路径不以 `res://`/`user://` 开头、含 `..` 等）使整份策略 `valid=false`，按 G148 的 fail-closed 规则拒绝所有工具。

## 3. 验收

- `tests/g150_subagents.py` 新增 `path_guard` 角色：
  - `path_rule_denied`：`workspace.read` 读 `res://not-allowed.txt` 返回 `policy_denied`，`data.path` 回显越界路径；
  - `path_rule_allowed`：同一工具读 `res://project.godot` 成功。
- G150 总计 **68 PASS / 0 FAIL**；G148 PASS、G149 PASS、G159 91 checks、G1 83/0、`tools/check.py` OK。
- `role_summary` / `team_policy()` 的每个角色新增 `rules` 与 `rule_count`，Workbench 不需要解析原始 JSON 就能展示规则数量。

## 4. 边界

- 只检查 `path_args` 声明的参数；没有声明的参数不会被猜测成路径。
- `workspace.apply_patch` 的 diff 正文、`scene.*` 的节点逻辑路径目前不是一等路径参数，仍由工具自身的路径校验/子代理 `write_paths` 负责。
- 规则是角色级，不是单次调用级；单次审批仍由确认门与子代理写作用域负责。
