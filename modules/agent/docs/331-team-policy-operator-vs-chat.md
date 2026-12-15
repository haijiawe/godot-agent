# 331 团队策略不约束"人"，g148 的拒绝路径要带 chat

`g148_team_policy` 只红一条：`default_session_denied`。

探针调的是

```gdscript
host.call_tool_ex("", "workspace.apply_patch", {"patch": DENY_PATCH}, {"dry_run": false})
```

没有 `chat_id`，期望 `policy_denied`，实际拿到 `confirmation_required`。

这不是回归，而是 `agent_host.cpp` 里一条有明确理由的设计：

```
// G296: the team policy scopes *agent chats*, not the human operator. An
// external MCP/bridge call carries no chat id; treating it as the default
// role made scene.open/playtest.run come back policy_denied for every
// project that shipped a team preset, so nobody could audit the team's work
```

也就是说，不带 `chat_id` 的桥调用按"操作者本人"处理，只受档位可见性约束，不受团队预设里的角色白名单约束。探针把"默认角色被拒"和"无 chat 调用"混成了一件事，而后者已经被有意改成放行。

修法：拒绝路径换成真实的 viewer 会话——先 `llm_new_chat("g148 viewer chat")` 拿一个新会话（默认角色 viewer），再用这个 `chat_id` 调同一个写工具，仍然断言 `policy_denied`。这样测的还是"默认角色不许写"，只是把"谁的默认"说清楚了。

## 验收

`g148_team_policy` PASS 4.6s；同批团队探针 `g157` / `g159` / `g161` / `g164` / `g165` / `g167` / `g150` / `g162` 全 PASS（4.7s / 8.4s / 8.0s / 13.1s / 20.7s / 12.1s / 10.3s / 4.7s）。

## 教训

- 一条断言失败时，先看它测的对象和产品当前"按谁的身份执行"是否还一致。这里的差异不是 bug，是产品后来选择让外部审计不被团队预设挡住。
- 反过来，如果只是删掉这条断言，"默认角色不能写"就没人守了。带一个 viewer 会话进去，语义仍然成立。