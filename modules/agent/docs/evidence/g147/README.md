# G147 审批超时自动拒绝：证据

| 文件 | 内容 | 结果 |
|---|---|---|
| `g72.txt` | `tests/g72_approval.py` 驱动输出 | `G72_RESULT=PASS` |
| `g72-inner.txt` | G72 探针内部日志 | 48 条 `G72_PASS`，`G72_FAILURES=0` |
| `g5.txt` | G5 引擎内 LLM 回归 | `G5_RESULT=PASS` |
| `g6.txt` | G6 Workbench 回归 | `G6_RESULT=PASS` |
| `g7.txt` | G7 路由/预算/外部桥回归 | `G7_RESULT=PASS`，G77 两项 marker |
| `build.txt` | 编辑器构建日志 | `BUILD_EXIT=0`，`Time elapsed: 00:01:27.35` |
| `check.txt` | `tools/check.py` | `117 tools / 12 capabilities / 150 Python files`，OK |

关键 G72 marker：

```text
G72_PASS=expire_config
G72_PASS=expire_config_state
G72_PASS=expire_waiting
G72_PASS=expire_pending_tool
G72_PASS=expire_pending_timeout
G72_PASS=expire_inbox_timeout
G72_PASS=expire_no_write_before
G72_PASS=expire_done
G72_PASS=expire_no_file
G72_PASS=expire_text
G72_PASS=expire_count
G72_PASS=expire_error
G72_PASS=expire_tool_closed
G72_PASS=expire_history
G72_PASS=expire_card
G72_PASS=expire_late_approve
G72_PASS=expire_late_no_file
G72_FAILURES=0
G72_RESULT=PASS
```

