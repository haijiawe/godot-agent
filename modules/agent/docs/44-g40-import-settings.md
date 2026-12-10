# G40 `resource.import_settings`

> 状态：已完成。真机 `tests/g40_import_settings.py` 24 项 0 失败（`%TEMP%\g40-test-4.out`，构建 `%TEMP%\g40-build2.log`）。

## 1. 工具

`resource.import_settings`：`resource.write` / T2 / `editor_only=true` / `dry_run=true`。

| 参数 | 类型 | 说明 |
|---|---|---|
| `action` | string | `get` / `set`，默认 `get` |
| `path` | string | 源文件逻辑路径，如 `res://icon.svg` |
| `params` | object | `set` 时要改的导入选项 |
| `reimport` | bool | `set` 后是否立即重导入，默认 true |

`get` 读源文件旁的 `.import`，返回 `importer`、`params`、`param_count`、`available` 与
`import_file`。`set` 先按导入器的 `get_import_options()` 校验选项名与类型，再读出现有
全部参数、合并新值；`reimport=true` 走
`EditorFileSystem::reimport_file_with_custom_parameters()`，由导入器写回完整 `.import`
并重导入；`reimport=false` 只写 `.import`，不刷新导入产物。返回 `requested`、`changed`、
`params_after` 与 `not_applied`；任一新值没有原样回读则 `process_failed`。

`dry_run` 返回 `would_set` / `would_reimport` / `params_after`，不写 `.import`、不重导入。

## 2. 覆盖

- 任意已由可配置导入器（texture、audio、font 等）导入的源文件；
- 典型用途：纹理压缩模式、mipmap、SVG scale、音频 loop/压缩、字体抗锯齿；
- 类型校验拒绝把字符串塞进 FLOAT/BOOL/INT 等选项。

## 3. 边界

- 只改导入选项，不做材质预览、贴图内容编辑或资源重新生成；
- `importer=keep/skip` 的文件返回 `unsupported`；
- `reimport=true` 是同步调用，大资源会阻塞主线程；整工程批量重导入用 G62 的 `resource.import all=true` 异步任务（见 `docs/66`）；
- 没有 `requires_confirmation`；改 `.import` 前可先用 `dry_run` 查看 `params_after`。
