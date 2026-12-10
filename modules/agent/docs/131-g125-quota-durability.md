# G125 配额账本崩溃一致性与损坏 fail-closed

> 状态：**完成（本机真机验收）**。G123 的持久化配额账本从不原子覆盖写、损坏后按空账本启动，改为“写 `.tmp` → rename → 启动可恢复 `.tmp`”，并把损坏/非法账本改成拒绝启动。配额是安全边界，不能因为文件读不出来就悄悄清零。

## 1. 问题

G123 的账本保存是 `FileAccess::open(quota_file, WRITE)` 直接覆盖：

- 进程在写一半时被杀，主文件可能只剩半段 JSON；下次启动解析失败后按空账本继续，已经用掉的配额被清零。
- 没有临时文件，崩溃时无法区分“首次启动没有账本”和“账本写坏了”。
- 版本/字段类型不合法时只打日志，不阻止桥启动。

这些都不是配额该有的失败模式。G125 只改持久化层，不改固定窗口与每连接配额的语义。

## 2. 实现

### 2.1 保存

`_save_quota()` 现在：

1. 序列化到 `<quota_file>.tmp`；
2. `flush()` + `close()`，确保 rename 前句柄已释放；
3. `DirAccess::rename_absolute(tmp, quota_file)` 替换主文件；
4. 只有 rename 成功才清 `quota_dirty` 并更新时间戳；失败保留 dirty，下一秒重试。

Windows 上 Godot 的 rename 在目标存在时会先删目标再移动，所以它不是 POSIX 意义上的单系统调用原子替换；但配合启动恢复，崩溃窗口内的账本仍可从 `.tmp` 取回。

### 2.2 启动恢复与校验

`_load_quota()` 改为返回 `bool`，`_read_quota_file()` 做严格校验：

- `version` 必须精确为 `1`；
- `buckets` 必须是对象；每个条目必须是对象；
- `window_start_us` / `count` 必须是数字，非负、有限；`window_start_us` 不超过 `uint64` 上限；`count` 必须是整数且不超过 `INT32_MAX`；
- 任何一条不合法都视为损坏，不再“跳过继续”。

启动决策：

| 主文件 | `.tmp` | 行为 |
|---|---|---|
| 不存在 | 不存在 | 首次启动，空账本 |
| 不存在 | 合法 | 从 `.tmp` 恢复，并 rename 回主文件 |
| 存在且合法 | 不存在/不合法/更旧 | 用主文件 |
| 存在且合法 | 合法且 mtime 更新 | 用 `.tmp`（崩溃在 rename 前），并 rename 回主文件 |
| 存在但损坏 | 任意 | **fail-closed**：打印 `AGENT_EXTERNAL_QUOTA_LOAD_ERROR`，`start()` 返回 false，桥不监听 |

`agent/stats.external` 新增 `quota_recovered`：本进程是否从 `.tmp` 恢复过账本。它不随之后的保存复位，表示“这次启动发生过恢复”。

### 2.3 启动失败口径

账本损坏时 `AgentHost` 打印：

```text
AGENT_EXTERNAL_QUOTA_LOAD_ERROR corrupt ledger; refusing to start <path>
AGENT_EXTERNAL_QUOTA_LOAD_ERROR refusing to start with a corrupt quota ledger
AGENT_EXTERNAL_LISTEN_FAILED port=<n>
```

桥端口不监听，引擎继续运行；调用方需要修复/移走账本后重启。这是刻意选择：宁可不可用，不可把已消耗配额清零。

## 3. 验收

构建（增量重编 `external_server.cpp`；最后一轮补了 `window_start_us` 的 `uint64` 上限校验）：

```text
EXIT=0  SECONDS=27.54
Compiling modules\agent\external\external_server.cpp ...
Linking Program bin\godot.windows.editor.x86_64.exe ...
```

`tests/g125_quota_durability.py` 真机跑五段：

| 阶段 | 断言 |
|---|---|
| 正常保存 | 3 次成功、第 4 次 `-32000`；主文件 JSON 合法、`version=1`、bucket count=3；**没有残留 `.tmp`** |
| 重启 | 同一 token 第一次调用直接被持久化配额拒绝；`quota_recovered=false`、`quota_buckets=1` |
| 主文件缺失 + `.tmp` | 从 `.tmp` 恢复；第一次调用被拒；`quota_recovered=true`；`.tmp` 被 rename 回主文件 |
| 主文件合法但更旧 + `.tmp` 更新 | 选 `.tmp`；第一次调用被拒；`quota_recovered=true` |
| 主文件损坏 + `.tmp` 合法 | fail-closed：日志含 `AGENT_EXTERNAL_QUOTA_LOAD_ERROR` / `AGENT_EXTERNAL_LISTEN_FAILED`，无 `AGENT_EXTERNAL_LISTENING`，端口不可连 |

结果：`G125_QUOTA_DURABILITY=PASS`、`G125_RESULT=PASS`。

回归（同一二进制）：

| 检查 | 结果 |
|---|---|
| G123 持久化配额 | PASS |
| G121 单向 TLS | PASS |
| G7 外部桥 | PASS |
| G115 多客户端 | 25/0 PASS |
| G43 事件流 | 15/0 PASS |
| G13 稳健性 | 14/0 PASS |
| G6 Workbench（headless） | PASS |
| `tools/check.py` | 117 tools / 12 capabilities / 133 Python files，OK |

日志：`docs/evidence/g125/`。

## 4. 边界

- 没有 `fsync`：进程崩溃/被 taskkill 可由 `.tmp` 恢复；**突然断电**仍可能丢失最后一次 rename 之前的写入。需要断电级保证时要换带 fsync 的落盘层。
- 没有跨进程文件锁：同一个 quota 文件只能由一个引擎进程写；并发启动两个进程会互相覆盖。要支持多进程需加锁或把配额移到外部存储。
- 损坏主文件不会自动备份/重建；这是 fail-closed 的代价。运维需保留原文件、修复后重启，或显式删除后从空账本开始。
- 固定窗口在边界处仍允许双倍突发；本里程碑不改令牌桶/滑动窗口。
- 仍没有按工具/方法的差异化配额；所有 `tools/call` 共用一个桶。
- `.tmp` 恢复优先按 mtime 判断；依赖文件系统 mtime 的基本可靠性，不做内容版本号/序列号。
- 主文件合法但 `.tmp` 损坏时，`.tmp` 视为未完成写入而忽略；这可能少计最后一次未提交的调用，与无 `fsync` 的丢失窗口同量级。
