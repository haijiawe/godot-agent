# qa 目录规则

`qa/` 只放 **QA gate 的输入配置**，不放测试源码、截图或临时结果。

- 配置名：`gMMM-<slug>.json`，例如 `g103-smoke.json`。
- 配置里的相对路径按配置文件所在目录解析；需要引用工程夹具时用
  `../tests/fixtures/...`，需要引用证据时用 `../docs/evidence/...`。
- 运行输出不要写回 `qa/`。需要留证的输出写 `docs/evidence/gMMM/`，临时输出写
  `%TEMP%`。
- 当前只有 G103 一份 smoke 配置是历史现状；新增前先确认不能放进
  `tests/fixtures/gMMM-*/qa/`，避免把 `qa/` 变成第二个杂物间。
