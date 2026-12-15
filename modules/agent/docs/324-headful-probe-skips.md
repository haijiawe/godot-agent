# 324 十二条"卡死"探针：不是坏，是这里跑不了

`docs/307` 的红名单里有一组探针每次都跑到超时（`g316_chat_live` … `g328_verbose`、`g101_autoplay`、`g101_playthrough`、`g101_export`）。一条条跑下来，原因分成三类，但没有一条是产品坏。

## 一、g316–g328：headful 聊天探针，没有模型可说话

这批探针驱动真实 dock（`V2Engine(headless=False)`，`editor.ui_edit` 设字、`editor.ui_act key=Enter` 发送），然后等气泡、流式、卡片。它们自己不 host 模型，靠用户 `editor_settings-4.8.tres` 里的 `agenthost/llm/endpoint`。

`run_all --isolate` 给每条探针一份私有 APPDATA，里面没有 settings 文件；即使有，这台机器上的 endpoint 指向 `127.0.0.1:58622`、`63101` 这类早已退出的 mock 端口。`_send_chat()` 在这种情况下会走"还没配置模型"的分支：输入框上方写一行提示、保留草稿、不发请求。于是探针等到超时，看起来像界面坏了。

实测 `g316` 的输出就是教科书式的这一种：

```
[3] press Enter inside the composer
[4] inspect cards
    ChatCards nodes: []
    composer after send: [('ChatInput', '用一句话说明你能在这个项目里帮我做什么')]
```

文本还在 → 没发出去 → 不是卡死。

**改法**：`harness.live_endpoint_problem()` 读 endpoint 并做 2 秒 TCP 探活，探针在 `main()` 第一行调用；有问题就 `PROBE_SKIP=<原因>` 退出 0。`run_all` 会把 skips 单列在 "SKIPPED (not evidence of anything)" 下面 —— 跳过不算通过，这一点是它自己的约定。

覆盖：`g316` `g317` `g318` `g319` `g320` `g321` `g322` `g324` `g325` `g326` `g327` `g328`。结果全部 0.1–0.4 s 跳过，红名单少 12 条超时。

## 二、g101_autoplay：要的是导出产物

它的默认目标是 `tests/fixtures/g101-project/build/windows/NullSignal.exe`（发布版游戏），而 `run_all` 会给每条探针传编辑器 exe。以前它就把编辑器当成"发布版"跑，再等 600 s 模拟。

**改法**：`--exe` 名字里带 `editor` 或文件不存在时 `PROBE_SKIP=needs the exported release build`。

## 三、g101_export / g101_playthrough：一条缺模板，一条本来就是浸泡测试

- `g101_export`：导 Windows 版要 `%APPDATA%/Godot/export_templates` 里对应的模板，这台机器没有。现在先查模板，缺了直接 `PROBE_SKIP`，不再挂在一个永远写不出 exe 的进程上。
- `g101_playthrough`：默认 `--seconds 480`，是每策略 8 分钟的浸泡测试，怎么都塞不进 CI 超时。现在 `--seconds` 没有默认值：不给就 `PROBE_SKIP=soak probe; pass --seconds N`。用 `--seconds 20` 手跑过一次，9 项检查里 3 项红（20 秒还没打完 8 波），符合"这是浸泡、不是回归"的判断。

## 验收

| 探针 | 结果 |
|---|---|
| g316 g317 g318 g319 g320 g324 g325 g326 g328 | SKIP 0.1–0.4 s（无模型端点） |
| g321 g322 g327 | SKIP 0.1–0.4 s（同上） |
| g101_autoplay | SKIP 0.1 s（无发布产物） |
| g101_export | SKIP 0.2 s（无导出模板） |
| g101_playthrough | SKIP 0.1 s（浸泡测试需显式 `--seconds`） |
| `python tools/check.py` | 7 步全 OK |

## 还剩什么

`g291_agent_game`、`g296_team_game` 要真模型长跑（`--endpoint http://127.0.0.1:3425/v1/chat/completions`），没起中继就跑不了；`g81_export_agent` 一直是 SKIP；`g330_exec_bridge` 批量里偶发 `G330_OK_SAMPLES=0`，单跑 5/5 绿，根因未定。这三类是下一个话题。