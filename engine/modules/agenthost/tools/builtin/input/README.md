<!--
dir
purpose: L3 输入注入工具：视口指针与 gizmo 拖拽，含事件计划与坐标换算 helper
owner: engine
layer: 3
depends: [protocol, handle, undo, event, metrics, dispatch]
forbidden: [io]
-->
# engine/modules/agenthost/tools/builtin/input/ — L3 输入注入

把真实鼠标事件投进编辑器视口。四个工具是 `editor_ui.viewport.click_at`、
`editor_ui.viewport.drag`、`editor_ui.viewport.gizmo_drag`、`editor_ui.viewport.box_select`，
全部属于危险档（`T3`，能力位 `editor.ui.input`），只在 `--agent-allow-danger` 启动档可见。

这些工具**不是**"改数据"，是"操作编辑器"——失败方式也完全不同：留下悬挂的按下态、
点到了别的地方、谎报点中了。所以实现里有三条不变量，改这个目录的代码前请先确认它们还成立。

## 三条不变量

1. **按下必须成对收尾。** 任何中途 `return` 都要补发释放，由 `_InpPairGuard` 的析构保证
   （`hold()` 记账、`disarm()` 表示已经正常配对）。唯一主动不配对的路径是 `pressed_only`，
   它会带一条 warning 明说"还需要再调一次补上释放"。
2. **坐标必须落在目标视口矩形内。** 越界一律 `invalid_params` 并回 `data.viewport_rect` 与
   `data.got`，绝不静默夹取——夹取会让 agent 以为它点到了某个位置，而实际点到别处。
3. **真执行后必须回读真实状态**（选中集 / 节点 `Transform3D` / 相机）再判 `applied`。
   事件发出去了不等于有人接，所以回读是唯一的证据；没变就回 `applied=false` 加一条 warning，
   而不是谎报成功。（2026-11-17 之前这里写的是"headless 一定 `applied=false`"——那是坐标
   转换 bug 造成的误判，见 `docs/16-gotchas.md` §7.37：计划里的坐标是 `Array`，
   读取点用 `Vector2(plan[key])` 会被静默转成 `(0,0)`，事件全落在窗口左上角。）

`dry_run` 走的是同一条"事件计划"（`Array` of `Dictionary`）：dry_run 原样返回计划、一个事件
都不发；非 dry_run 逐条把计划翻译成 `InputEvent` 再投递。**计划与实发不可能不一致**，这是
dry_run 可被信任的全部理由。

## 文件

| 文件 | 内容 |
|---|---|
| `input_internal.h` | 共享 helper：修饰键、事件计划、目标视口解析、坐标换算、成对收尾、选中集与变换差分、gizmo 几何 |
| `viewport_pointer_tools.cpp` | `click_at`（含 `pressed_only`）与 `drag`（含把折线展开成 motion 计划） |
| `viewport_gizmo_tools.cpp` | `gizmo_drag`（手柄坐标系、视平面换算）与 `box_select`（框选矩形与选中集差分） |

工具声明在 `../editor_ui_internal.h`，工具表与 `ParamSpec` 在 `../editor_ui_tools.cpp`。

## 为什么在子目录里

这四个工具原先与全部 helper 挤在同一个约 2088 行的 TU（`../editor_ui_input_tools.cpp`），
超过单文件 1500 行上限；而 `tools/builtin` 的直接子项已经顶到布局规则 3 的宽度上限 15，
不能再在那里平铺新文件。按"分组"收进本目录后：父目录少一个文件、多一个目录，宽度不变，
三个文件都在 800 行以内。规则 3 给的正解就是这个，不是把文件拆成更碎的碎片。

## 坐标约定

`coordinate_space` 默认 `screen`（主窗口坐标）。在 headless 下 3D 视口只有 279×73 且主窗口
还有偏移，**必须显式传 `coordinate_space="viewport"`** 才能按视口内坐标命中。
`gizmo_drag` 的 `from`/`to` 同理。

## 已知边界

- `duration_ms` 只回显，不产生真实时长（主线程里不能 sleep）；控制时长用 `steps`。
- 手柄只在对应 `tool_mode` 下存在；模式不符回 `precondition_failed` 并给出切模式的快捷键，
  不会退化成"拖到别的东西上"。
- `gizmo_drag` 在 headless 下没有 gizmo 可拖，回 `precondition_failed`——这是预期行为，
  集成测试里记为已知 WARN。