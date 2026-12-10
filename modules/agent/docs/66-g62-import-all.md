# G62 `resource.import all=true` 全工程重导入

> 状态：已完成。真机 `tests/g62_import_all.py` 23 项 0 失败（headless `%TEMP%\g62-test-headless-6.out`，真窗口 `%TEMP%\g62-test-headful-6.out`，构建 `%TEMP%\g62-build-6.log`）。

## 1. 缺口

v2 的 `resource.import` 只接受显式 `paths`。v1 有 `resource.reimport_all`：不给路径，自己走资源树，一次把全工程可导入源文件排队重导入。大工程里改完一批 `.import` 或外部工具批量写入贴图/音频后，没有这个入口就只能由调用方自己枚举路径，容易漏文件或超过单任务 256 条上限。

G62 不新增第 60 个工具，把能力放进现有 `resource.import`：

| 参数 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `paths` | array_string | 无 | 显式路径；从 G62 起改为可选 |
| `all` | bool | false | true 时扫描全工程，不能同时给 `paths` |
| `limit` | int | 2000 | `all=true` 时最多收集多少个文件，范围 1..20000 |
| `async` | bool | true | `all=true` 时只能是 true；显式路径仍可 `async=false` |

## 2. 扫描与过滤

- `EditorFileSystem::get_filesystem()` 拿资源树根，递归 `get_subdir_count()/get_subdir()`。
- 每个目录遍历 `get_file_count()/get_file_path()`，用
  `ResourceFormatImporter::get_importer_by_file(path)` 判断是否有真正的导入器。
- **不**用 `get_file_import_is_valid(i)` 作为主过滤：G40 之前已确认它对 `.tscn`/`.log`
  也会返回 true；G62 的真窗口测试又发现它在编辑器重新扫描期间会短暂变成 false，
  导致全工程扫描偶发返回 0 个文件。`ResourceFormatImporter` 才是稳定判据。
- 达到 `limit` 后继续扫到下一个候选再置 `limit_reached=true`，因此“正好等于 limit
  且没有更多文件”不会被误报为截断。

## 3. 返回与任务

`all=true` 时 `dry_run` 不登记任务，返回：

```json
{"count": 2, "limit": 10, "limit_reached": false,
 "would_reimport": ["res://icon.svg", "res://art/blue.svg"],
 "truncated_preview": false, "applied": false, "dry_run": true, "async": true}
```

live 总是异步：

- 扫描中（`EditorFileSystem::is_scanning()`）返回 `precondition_failed`，`data.scanning=true`
  与 `progress`，不返回“0 个文件”的假成功；调用方等扫描结束重试。
- `count==0` 直接返回 `{count:0, queued:false, note}`，不占队列。
- `count>=8` 仍走动态确认门，`confirm_request` 为
  `reimport <n> file(s) in the project`。
- 队列满返回 `busy` + `active/max/count/fix`。
- 成功返回 `{task_id, status:"queued", queued:true, count, limit, limit_reached,
  preview(前 20 条), truncated_preview, async:true}`。
- 进度仍用 `resource.import_status`；`Task` 增加 `compact_paths`，大任务的状态只回
  前 20 条路径并给 `truncated_preview=true`，避免每次轮询把 20000 条路径重新序列化。
- `ResourceImportQueue::submit` 增加 `max_paths`/`compact` 两个可选参数：显式路径仍是
  单任务 256 条，`all=true` 允许单任务最多 20000 条；每帧仍只推进 2 ms、每个任务每帧
  最多一个文件。

## 4. 验收

夹具 `tests/fixtures/g62-project`：

- `icon.svg` + `icon.svg.import`（根目录）；
- `art/blue.svg` + `art/blue.svg.import`（子目录，验证递归）；
- `notes.txt`（无导入器，必须跳过）；
- `project.godot`。

`tests/g62_import_all.py` 覆盖：

1. 工具面仍是 59 个；`resource.import` 在列表里。
2. `all + paths`、`all + async=false`、`limit=0`、`limit="2"` 均拒绝。
3. dry-run 找到两个 SVG、不包含 `notes.txt`、`applied=false`、`async=true`。
4. `limit=1` 只收 1 个并报 `limit_reached=true`。
5. live 返回 `task_id/queued/count=2/preview`，轮询到 `done` 且 `done==total==2`。
6. 显式 `paths + async=false` 仍同步导入成功，确认 G62 没破坏 G3b 路径。
7. 真窗口首次打开时资源树可能还在扫描；测试对 `precondition_failed` 重试，最多 10 秒。

结果：headless 23/0、真窗口 23/0。

回归：G40 24/0（导入选项）、G3b 102/0（资源生命周期与批量导入确认门）、
G2 103/0（工作区/契约）、G1 L2 32/0（能力位与工具面）、G11 44/0（50 节点工作流）。

## 5. 边界

- 只处理**当前 `EditorFileSystem` 资源树里**的源文件；刚写入但尚未被编辑器扫描到的
  文件不会出现在结果里，需要先让编辑器扫描（或后续显式刷新）。
- 不递归项目外路径，不跟随符号链接；`all=true` 不接受 `paths`。
- 不修改导入选项；选项矩阵仍用 `resource.import_settings`（G40）。
- 不做压缩/加密、跨进程并发写保护；这些仍属于任务域的未覆盖项。
- `limit` 是“收集上限”，不是“每帧处理上限”；20000 个文件仍会按每任务每帧一个
  的节奏排队，耗时由文件数与导入器决定。
