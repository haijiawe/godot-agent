---
name: performance-profiling
title: 性能：先量再改
summary: 用 runtime.stats 的帧聚合与脚本采样定位瓶颈，按"批次 → CPU → 脚本"的顺序改，每次只改一个变量
when: 掉帧、卡顿、发烫、加载慢，或者要判断某个改动到底有没有变快时
roles: [performance, engine-dev, godot, tech-art, qa]
tools: [runtime.run, runtime.stats, runtime.capture, engine.monitor, engine.info, debug.state, logs.query, project.setting, scene.query, playtest.run, engine.classdb]
see: [runtime-verification, ship-and-export, gdscript-authoring]
---

## 没有基线就不要改

性能工作的唯一硬要求：**改之前有一组数字，改之后有同一组数字**。否则你改的是感觉。

三条基线各管一段：

| 场景 | 用什么 | 得到什么 |
| --- | --- | --- |
| 编辑器里粗看 | `engine.monitor` | `Performance` 单例里的值（fps、`time/process`、`object/nodes`、`raster/total_draw_calls`、内存） |
| 游戏进程实时 | `runtime.stats action="snapshot"` | 帧、内存、节点、draw call、物理、导航、显示、音频计数 |
| 最近 N 帧聚合 | `runtime.stats action="snapshot" frames=120` | 每帧样本的聚合，能看出尖峰还是持续高 |

`frames` 上限 240，0 表示只要当前值。尖峰看 p99 而不是平均——平均 16 ms 但每 30 帧卡一次，玩家感受是"卡"。

## 分工：先看谁在吃时间

1. **`time/fps` 低、`time/process` 也低**：不是 CPU 主循环，去查 GPU（draw call、填充率、分辨率）。
2. **`raster/total_draw_calls` 高**：画的东西太多或没合批。2D 看 `Sprite2D`/`TileMapLayer` 的层数，3D 看材质是否各自独立、有没有把同材质拆成多 mesh。
3. **`object/nodes` 一直涨**：泄漏。生成物没 `queue_free`、信号没断开导致节点被引用。
4. **`memory/static` 一直涨**：同上，加上资源没有 `release`。
5. **物理计数高但 draw call 正常**：碰撞体太多，静态体可以合并，远处的刚体应 `sleep`。

## 脚本热点：让引擎告诉你哪个函数慢

`runtime.stats` 的脚本采样开关比猜函数快得多：

```
runtime.stats run_id=<id> action="script_start"
（跑 30 秒真实操作）
runtime.stats run_id=<id> action="script"
runtime.stats run_id=<id> action="script_stop"
```

`action="script"` 返回按 self/total 时间排序的函数表。判断标准：**self 时间高的才是你自己的开销**，total 高但 self 低的只是调用链上游。找到之后：

- 每帧都在做的字符串拼接、`Dictionary` 深拷贝、`get_node()` 反复解析路径，优先换成缓存与 `@onready`。
- `_process` 里遍历全体敌人，改成事件驱动或分批（每帧处理 1/N）。
- 频繁 `instantiate()` 的小物件，用对象池。
- 排序/搜索交给 `Array.sort_custom` 与 `Dictionary` 索引，不要手写 O(n²)。

## 改的顺序（省力到费力）

1. **减数量**：少于一个屏幕外的节点不需要每帧更新（`VisibleOnScreenNotifier`）。
2. **合批**：同图集的 2D 精灵、同材质的 3D 物件；TileMapLayer 一个节点一层而不是每格一个节点。
3. **降精度**：阴影、MSAA、后处理、分辨率缩放（`engine.render` 能改渲染参数），先确认是不是 GPU 受限。
4. **改代码**：最后才动脚本，因为前面三步通常已经够。

一次只改一个变量，改完立刻重新采同一组指标。两个改动一起上，你永远不知道是哪个起的作用。

## 加载慢是另一件事

- 首屏慢先看 `logs.query` 里资源加载的耗时行，再看是不是在 `_ready` 里同步 `load()` 大资源。
- `ResourceLoader.load_threaded_request()` 能把主线程让出来；进度用 `load_threaded_get_status` 轮询。
- 大贴图/音频的导入设置（`resource.import_settings`）会直接决定包体与加载时间：压缩格式选错，加载时间可能翻倍。

## 验收怎么写

性能结论要能复现，所以基线测试本身要固定：

```
playtest.run scene="res://scenes/stress.tscn" ready_marker="BOOT_OK" steps=[
  {"type":"wait","mode":"frames","frames":30},
  {"type":"command","command":"spawn_wave","args":{"count":200},"expect":{"alive":200}},
  {"type":"wait","mode":"milliseconds","milliseconds":5000}
]
```

跑完用 `runtime.stats frames=240` 拿聚合。同一台机器、同一个场景、同一批数量才算可比；换机器或换驱动，数字不能直接对照。

`runtime.capture` 存一帧截图，能顺手确认"变快了"不是"画面被删掉了"。

## 三条纪律

- **别在 headless 下采性能数**：没有渲染线程，draw call 与 GPU 时间没有意义。
- **别用 debug 构建下结论**：编辑器里的 GDScript 是调试态，导出后才接近真实；结论要在导出包里复核一次。
- **别把偶然当因果**：只跑一次的数字不算数，至少三次取中位；差异小于 10% 视作噪声。