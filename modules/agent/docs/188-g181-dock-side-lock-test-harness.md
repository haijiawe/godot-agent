# G181 右栏锁定、拖拽语义补全与测试基座

## 背景

G180 把 Agent 收回编辑器右栏，但仍留了两个缺口：

- Godot 的 `EditorDock` 只有垂直、水平、浮动、主屏四种布局位，左右两侧都属于垂直，手动把 Agent 页签拖到左侧仍然能成功。
- 检查器数组元素只有前缀和索引，动画轨道只有组名和索引，脱离原对象后无法定位。

同时，`tests/` 下 152 个 Python 探针各自复制一套 fixture、启动编辑器、清理用户目录的代码，跑一轮核心回归只能串行。这一轮把右栏锁、拖拽语义和测试基座一起收口。

## 右栏绝对锁定

在 Godot 核心 `EditorDock` 增加：

```cpp
bool side_locked = false;
void set_side_locked(bool p_locked);
bool is_side_locked() const;
bool is_dock_slot_allowed(DockSlot p_slot) const;
```

判定按 `default_slot` 所在分组：

- `LEFT_UL..LEFT_BR` 只允许左侧四个 slot。
- `RIGHT_UL..RIGHT_BR` 只允许右侧四个 slot。
- `BOTTOM..BOTTOM_R` 只允许底部三个 slot。
- 其他情况只允许 `default_slot` 本身。

`AgentDock` 构造器调用 `set_side_locked(true)`，默认 slot 是 `RIGHT_UL`。拦截点有三处：

- `EditorDockManager::_move_dock()`：目标 `DockTabContainer` 的 slot 不被允许时直接返回，不移动页签。
- `DockSlotGrid` 的可用性绘制和命中测试：不允许的 slot 不再显示为可投放。
- `EditorDockDragHint` 的边缘投放判断：拖到左/底边缘时不显示可投放提示，避免“看起来能放、松手没反应”。

右栏内部四个 slot 仍然可以互换；锁的是“不能去左侧、底部、主屏或浮动”，不是把页签钉死在 `RIGHT_UL` 一个格子里。

## 拖拽语义补全

### 检查器数组元素

`EditorInspectorArray::get_drag_data_fw()` 的 payload 增加 `object`：

```json
{
  "type": "property_array_element",
  "object": "<Object>",
  "property_array_prefix": "玩家/背包",
  "index": 2
}
```

`AgentDock` 现在填入：

```text
数组元素：Player：玩家/背包[2]
```

对象引用由 `_artifact_object_reference()` 生成，场景内节点优先给 `res://` 场景路径。

### 动画轨道

`AnimationTrackEdit::get_drag_data()` 的 payload 增加 `animation`、`track_path`、`track_type`：

```json
{
  "type": "animation_track",
  "animation": "<Animation>",
  "track_path": "角色:position",
  "track_type": 0,
  "group": "角色/跑步",
  "index": 2
}
```

`AgentDock` 优先显示 `track_path`，并附带索引、轨道类型和 `Animation` 资源引用：

```text
动画轨道：G179Anim：角色:position（索引 2，类型 属性值）
```

轨道类型映射为中文：属性值、位置 3D、旋转 3D、缩放 3D、混合形状、方法、贝塞尔、音频、动画。

## Python 测试基座

新增 `tests/harness.py`：

- `ROOT` / `DEFAULT_EXE` / `DEFAULT_TIMEOUT`。
- `ProjectSandbox`：复制 fixture 到临时目录，创建私有 `APPDATA` 用户目录，退出时清理；`keep=True` 时保留现场。
- `run_editor()`：统一 `--editor --path` 启动、日志落盘、按 PID 杀自己的进程树，超时抛 `EditorTimeout`。
- `parse_markers()` / `require_markers()`：解析 `Gxxx_PASS=` / `Gxxx_FAIL=`，缺项和失败项都给出日志尾部。
- `copy_evidence()`：把探针日志复制到 `docs/evidence/...`。

`tests/g179_artifact_drop.py` 已迁移到该基座，行为不变，仍然跑真实 viewport 拖拽。

新增 `tools/test_matrix.py`：

- 核心集：`g166-layout`、`g168-context`、`g171-provider`、`g173-picker`、`g179-drop`。
- `--jobs N` 并行，默认 2；`--serial` 等价于 `--jobs 1`。
- 每个 case 独立日志、独立证据目录；超时返回码 124。
- 输出 `MATRIX_SUMMARY`、`MATRIX_REPORT`，并写 JSON 报告。

```powershell
D:\Dev\Python315\python.exe tools\test_matrix.py --jobs 2
```

## 验证

构建：

```powershell
cd D:\godot-master\godot-master
uvx --from scons --with zstandard scons platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6
```

结果：构建通过，`git diff --stat` 六个核心文件共 25 + 5 + 10 + 3 + 1 + 4 行改动。

矩阵：

| 测试 | 结果 |
| --- | --- |
| `g166-layout` | 41 项必需检查全过（日志 46 个 PASS），含 `dock_side_locked`、`dock_left_slot_blocked`、`dock_right_slot_allowed` |
| `g168-context` | 17 项通过 |
| `g171-provider` | 100 项通过 |
| `g173-picker` | 41 项通过 |
| `g179-drop` | 28 项通过，0 失败 |
| `tools/check.py` | 123 tools / 12 capabilities / 169 Python 文件，`checks: OK` |

矩阵汇总：

```text
MATRIX_SUMMARY passed=5 failed=0 wall=28.3s sum=47.0s jobs=2
```

串行总耗时 47.0 秒，2 路并行实际 28.3 秒，约 1.66 倍。

G166 真机日志确认：

```text
G166_DOCK class=AgentDock side=true slot=4
G166_PASS=dock_side_locked
G166_PASS=dock_left_slot_blocked
G166_PASS=dock_right_slot_allowed
```

## 证据

- `docs/evidence/g181/layout.log`：G166 右栏锁定日志。
- `docs/evidence/g181/matrix/logs/g179-drop.log`：G179 驱动输出。
- `docs/evidence/g181/matrix/g179/artifact-drop.log`：28 项拖入验收明细。
- `docs/evidence/g181/matrix/report.json`：5 个 case 的耗时、命令和结果。
- `docs/evidence/g181/matrix/logs/*.log`：各 case 完整输出。

## 边界

- 右栏锁定依赖 `EditorDock::default_slot`。如果未来 Godot 改变侧边分组枚举或新增 slot，需要同步 `is_dock_slot_allowed()`。
- `EditorDockManager::_move_dock()` 的拦截是“拒绝移动”，不会弹出原因提示；拖拽 UI 已经提前隐藏不允许的投放位。
- 动画轨道的 `track_type` 是 Godot `Animation::TrackType` 的整数；如果轨道类型继续扩展，需要补 `_artifact_animation_track_type()`。
- 目前只迁移了 G179 到 `harness.py`；其余 151 个探针仍保留各自的启动代码。矩阵 runner 不要求迁移也能跑。
- 默认并行度 2 是保守值。多个 Godot 编辑器窗口同时跑拖拽测试会争抢前台焦点；如果 CI 机器更慢，使用 `--serial` 或 `--jobs 1`。
- OS 桌面文件直接拖入已在 G182 补上：拖到 Agent 时暂存到 `user://agent/drops/`，不再复制进工程；详见 `189-g182-os-file-drop.md`。
- 真人试玩 3 人仍未完成，不能由自动探针替代。
