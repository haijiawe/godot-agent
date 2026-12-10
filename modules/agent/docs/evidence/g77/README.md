# G77 证据索引

| 文件 | 内容 | 关键结果 |
|---|---|---|
| `g7.txt` | G7 外部入口，含 G136/G137/G138/G77 | `G77_MODEL_ROUTING=PASS`、`G77_BUDGET_POLICY=PASS`、`G7_RESULT=PASS` |
| `g131.txt` | G131 Workbench 设置探针 | `session_budget_*` 5 项 PASS、`G131_FAILURES=0` |
| `real-model.txt` | 真实模型 e2e，base 模型故意无效、三条 route 指向有效模型 | `REAL_FAILURES=0`、`REAL_RESULT=PASS` |
| `check.txt` | `tools/check.py` | 117 tools / 12 capabilities / 150 Python files，OK |
| `build.txt` | 引擎构建 | `BUILD_EXIT=0`，`Time elapsed: 00:02:11.78` |
| `g145.txt` | 响应缓存回归 | PASS，11 次 HTTP |
| `g126.txt` | 计划修复/预算回归 | PASS |
| `g5.txt` | 引擎内 LLM 回归 | PASS |
| `g6.txt` | Workbench 回归 | PASS |

构建必须带 `module_agenthost_enabled=no`，原因见 `docs/154-g77-routing-budget.md`“构建注意”。
