# G191：只读引擎诊断 API

> 目标：让 Agent 不靠 `engine.object` 猜单例、也不用脚本绕路，直接读 Engine/OS/显示/音频/渲染/时间，以及 Performance 监视器。
> 两个工具都是 **T1 / read-only / editor-only / parallel-safe**，不写设置、不碰原始服务对象。

## 1. 新增工具

### `engine.info`

```text
engine.info(section=all|engine|system|display|audio|render|time)
```

返回六组只读快照：

| section | 内容 |
|---|---|
| `engine` | `Engine` 版本字典、`editor_hint`、`frames_drawn`、`fps`、`time_scale`、物理 tick、`max_fps` |
| `system` | `OS` 名称/版本、CPU 核数/型号、locale、内存信息、静态内存与峰值 |
| `display` | `DisplayServer` 驱动名、屏幕数、主屏、主屏尺寸、主窗口尺寸 |
| `audio` | `AudioServer` 驱动、混音率、输入混音率、输出延迟、总线数、扬声器模式 |
| `render` | `RenderingServer` 显卡名/厂商/API 版本、设备类型、当前渲染驱动与方法 |
| `time` | `Time` 系统 Unix 时间、UTC/本地日期字典、时区、`ticks_msec/usec` |

`all` 返回六组；`section` 非法时在参数校验层返回 `invalid_params`。headless 下显示/渲染值可能为空或 0，但结构仍存在，并带 `available`。

### `engine.monitor`

```text
engine.monitor(action=list|get, names=[...], limit=1..128)
```

- `list`：返回 `Performance::MONITOR_MAX` 内全部可用监视器，含 `name` 和 `type`（`quantity/memory/time/percentage`）。
- `get`：按精确名称读取数值；`names` 为空时读全部，受 `limit` 截断，回包带 `requested/returned/truncated`。
- 未知名称返回 `not_found`，并提示先 `action=list` 读准确名称。
- 常用名称：`time/fps`、`time/process`、`time/physics_process`、`memory/static`、`object/nodes`、`object/resources`、`raster/total_draw_calls`、`physics_3d/active_objects`。

## 2. 为什么不做成“任意单例调用”

`engine.object` 已经能借入少量 editor-only 单例，但把 `DisplayServer`、`AudioServer`、`RenderingServer` 直接交给模型会变成写窗口/改音频/改渲染的逃逸口。本轮只固化**只读 getter**，不给 `set_*`、不给原始服务对象、不给 `RenderingDevice`。

## 3. 实现与契约

- 实现：`modules/agent/engine/engine_tools.{h,cpp}` 的 `tool_engine_info` / `tool_engine_monitor`
- 契约：`modules/agent/specs/tools/engine.toml`
- 注册：`register_tools.cpp` 由 `gen-tool-specs.py` 生成
- 团队范围：两个工具挂在共享 `engine.classdb` bundle，23 个角色均可达

## 4. 验收

- 构建：editor `4.8.stable.custom_build.6a4c1b342`，EXIT=0
- `tests/g191_engine_info.py`：真实 headless 编辑器，**48 / 0 PASS**
- 覆盖：工具可见、六组 section、section 选择与非法参数、监视器列表、精确读取、未知名称、默认全量、limit 截断、非法 limit
- `tools/check.py`：契约 150 tools / 12 capabilities，团队 23 角色 150/150 可达，Python 语法 OK
