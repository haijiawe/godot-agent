# G140 结果区缩略图缓存与像素上限

## 目标

G130 的结果区预览每次重建卡片、每次打开详情都会重新 `Image::load_from_file` 并创建全尺寸 `ImageTexture`：同一张 4K 截图在聊天流里出现多次时，主线程会反复解码、显存会同时保留多份大图。G140 给预览加两层保护：

- 同一路径在文件未变时复用已解码纹理，卡片缩略图与详情大图共享缓存。
- 超过 1024 像素的图片先缩到最长边 1024，再创建纹理，避免预览把整张原图塞进显存。

## 后端

`engine/modules/agent/ui/agent_dock.cpp`：

- `kPreviewMaxDimension = 1024`、`kPreviewCacheMaxEntries = 24`。
- `_load_preview_texture_cached(path)` 的缓存键是 `path|mtime|size`；文件修改时间或大小变化会自动 miss，不会返回旧图。
- 命中直接返回缓存的 `Texture2D`，`hits++`，并更新 `last_width/last_height`。
- 未命中时读取并解码：只接受 `png/jpg/jpeg/webp`；`res://` 走 `ResourceLoader::load`，其它路径走 `FileAccess` + `Image::load_from_file`；文件读取保留 G130 的 16 MiB 上限。
- 宽或高超过 1024 时按最长边缩到 1024，`Image::INTERPOLATE_BILINEAR`，`resized++`。
- 加载失败、格式不支持或超过 16 MiB 时返回空纹理，`skipped++`，卡片不显示预览而不是报错。
- 缓存条目达到 24 时整体 `clear()` 后重建，`evictions++`；这是有界缓存，不是 LRU。
- 卡片缩略图与详情大图两个调用点都改为走 `_load_preview_texture_cached`。

`engine/modules/agent/agent_host.cpp`：

- 新增 `AgentHost::preview_cache_stats()` 并绑定到 GDScript，返回 `entries/hits/misses/evictions/resized/skipped/last_width/last_height/max_entries/max_dimension`。
- `TOOLS_ENABLED` 且 `dock != nullptr` 时返回真实统计；其它构建返回默认值，字段形状保持一致。

## 验收

新增 `tests/g140_preview_cache.py`，复用 `tests/g126_plan_repair.py` 的 mock 与探针：

- 夹具新增 `tests/fixtures/g126-project/g140_large.png`，1600×900，101,841 bytes。
- mock 对 `g140-preview-cache` 先调 `workspace.read res://g140_large.png mode=bytes`，再返回最终文本。
- 探针找到 `image_path` 以 `g140_large.png` 结尾的工具卡，等 `CardImage*` 出现后断言纹理为 **1024×576**（1600×900 按 0.64 缩放）。
- 首次读统计：`entries>=1`、`misses>=1`、`resized>=1`、`last_width/last_height<=1024`、`max_dimension=1024`。
- 按 `call_id` 点开 `CardDetails*`，同一路径再次加载，统计 `hits>=1` 且 `entries` 不变，证明详情大图命中了同一份缓存。

结果：

- `G140_RESULT=PASS`、`G140_FAILURES=0`；统计原文：
  - 首次 `{"entries":1,"hits":0,"misses":1,"resized":1,"last_width":1024,"last_height":576,...}`
  - 详情后 `{"entries":1,"hits":1,"misses":1,"resized":1,...}`
- G130 截图预览 `G130_RESULT=PASS`；G133 资源面板 `G133_RESULT=PASS`（新增 `g140_large.png` 后基线从 5 条改为 6 条，新增 `resource_large_fixture` marker）；G6 Workbench `G6_RESULT=PASS`。
- 构建 `EXIT=0`，102.05s；`tools/check.py` 为 117 tools / 12 capabilities / 143 Python files。

## 边界

- 缓存只活在当前 `AgentDock` 进程内，不持久化，重启后第一次预览仍会 miss。
- 缓存按条目数限 24，不按字节限；24 张 1024×1024 纹理仍可能占用数十 MB 显存。
- 淘汰是整体清空，不是 LRU；第 25 张图会让前 24 张全部失效。
- `mtime` 只到秒级；同秒内改写且大小不变的图片可能命中旧纹理。
- `res://` 图片仍先由 `ResourceLoader` 完整加载再缩放，峰值内存没有下降，只是缓存里的纹理变小。
- 预览解码仍在主线程；大图首次出现在聊天流时会有一次可见的加载停顿。
- 仍只对工具卡 `image_path` 指向的 png/jpg/jpeg/webp 生效；GIF/动画 WebP 只取静态帧，不支持播放。
