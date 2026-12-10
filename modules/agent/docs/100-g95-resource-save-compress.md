# 100 · G95：二进制资源压缩保存

> 状态：已实现并真机验收。`resource.save` 增加 `compress` 参数，不新增产品工具。工具面仍 117 个，Python 测试 105 个文件。
> 测试：`tests/g95_resource_save_compress.py` headless **15/0**。

## 1. 为什么补这一刀

`docs/14` 的剩余差距里，`resource` 自身的压缩/加密/跨进程写锁一直没有入口。压缩是三者中唯一能在不改变 Godot 加载语义的前提下补齐的一项：`ResourceSaver::FLAG_COMPRESS` 写出的 `.res` 仍是标准资源，`ResourceLoader` 可直接读回；加密会改变文件格式，跨进程锁涉及编辑器会话协调，二者不在本刀混做。

G95 只扩展现有 `resource.save`，不新增低层工具，保持“语义工具 + 通用导轨 + 窄口”的产品方向。

## 2. 契约

`specs/tools/resource.toml` 的 `resource.save` 新增：

| 参数 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `compress` | bool | false | 写压缩二进制资源；只对 `.res` 有意义，文本 `.tres` 会忽略 |

`resource.save` 仍是 T2、`resource.write`、main 线程、`dry_run=true`、`requires_confirmation=true`。dry-run 回包带 `compress`、`would_write`，不写文件；真写回包带 `compress`、`overwrite`、`bytes`。

## 3. 实现

`engine/modules/agent/resource/resource_tools.cpp`：

- 解析 `compress`，dry-run 回显；
- 真写时 `save_flags = FLAG_CHANGE_PATH | (compress ? FLAG_COMPRESS : 0)`；
- 仍复用原有路径沙箱、已存在文件守卫、确认门、`ResourceStore.assign_path` 与 revision 递增；
- `.tres` 文本格式会忽略 `FLAG_COMPRESS`，工具不额外改写扩展名，也不把文本资源伪装成压缩二进制。

## 4. 验收

`tests/g95_resource_save_compress.py` 复用 `tests/fixtures/g68-project`，15 项全过：

- dry-run 回显 `compress=true` 且不落盘；
- 普通 `.res` 保存成功、文件头为 `RSRC`、`compress=false`；
- 压缩 `.res` 保存成功、文件头为 `RSCC`、`compress=true`；
- 压缩资源用 `resource.query` 按路径加载回 `Environment`；
- 已存在文件仍先被确认门拦下，确认后无 `overwrite` 仍回 `precondition_failed`；
- `overwrite=true` + 确认可替换，替换后仍是 `RSCC`；
- 同一参数保存 `.tres` 仍写文本，文件不是 `RSCC`。

## 5. 边界

- 只覆盖 `ResourceSaver` 支持的压缩二进制资源；`.tres` 文本格式忽略压缩标志。
- 不覆盖加密资源、跨进程写锁；这两项仍列在 `docs/14` 的剩余差距里。
- 压缩收益取决于资源内容；测试只断言格式与可加载性，不承诺固定压缩率。
