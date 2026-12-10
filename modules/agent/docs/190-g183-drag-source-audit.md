# G183 编辑器拖拽来源盘点与补齐

> 目标：Agent 固定在右栏后，编辑器里任何“有问题的产物”都能直接拖进输入框，
> 让 Agent 看到对象、属性、资源、轨道或节点类型，而不是一段看不懂的原始 `id=...`。

## 1. 结论

- 审计了 Godot 4.8 `editor/` 与 `modules/visual_shader/` 下全部
  `get_drag_data*`、`set_drag_preview`、`force_drag` 来源。
- 编辑器内部 payload 共 25 类：22 类有专门的中文语义，1 类走通用键值兜底，
  2 类明确忽略（dock 页签布局 `tab`、设置页快捷键重排的空字典）。
- 本轮补了 7 个缺口：资源选择器带属性名、精灵帧带帧号和动画名、收藏文件、
  创建节点收藏、可视化着色器节点名称、远程场景根、空 payload 忽略。
- 插件自定义 payload 继续走通用键值兜底：Agent 仍能看到数据，只是不知道
  业务语义；这是第三方插件的边界，不是编辑器拖拽的缺口。

## 2. 来源清单

| 来源 | payload | 输入框里的文本 | 状态 |
|---|---|---|---|
| 场景树节点 | `nodes` | `节点：Player（CharacterBody2D，脚本 res://player.gd）` | G179 |
| FileSystem 文件/目录 | `files` / `files_and_dirs` | `文件 res://...（Texture2D）`、`目录 res://...` | G179 |
| FileSystem 收藏 | `files` + `favorite` | `收藏：文件 res://...` | G183 |
| 检查器属性 | `obj_property` | `属性：Player:position = (0, 0)（Vector2）` | G179 |
| 检查器数组元素 | `property_array_element` | `数组元素：Player.背包[2]` | G180 |
| 资源选择器 | `resource` + `source_picker` | `Player.texture = res://...（Texture2D）` | G183 补属性名 |
| 精灵帧 | `resource` + `frame` + `animation` | `精灵帧：res://...（Texture2D），第 5 帧，动画 run` | G183 补帧号/动画名 |
| 资源预加载器 | `resource` | `资源：res://...（PackedScene）` | G179 |
| 音频总线 | `move_audio_bus` | `音频总线：Master（总线 0）` | G180 |
| 音频效果 | `audio_bus_effect` | `音频效果：Master（总线 0）第 1 个效果：AudioEffectReverb` | G180 |
| 动画轨道 | `animation_track` | `动画轨道：res://run.res（Animation）：角色:position（索引 2，属性值）` | G180/G181 |
| 骨骼 | `skeleton_bone` | `骨骼：Hips（bones/3）` | G180 |
| 脚本列表 | `script_list_element` | `脚本：res://player.gd` | G180 |
| 自动加载 | `autoload` | `自动加载：GameState（res://game_state.gd）` | G180 |
| 输入映射动作/事件 | `input_type` | `输入映射：动作 跳跃（2 个事件）` | G180 |
| 本地化翻译/模板 | `localization_editor_*` | `翻译：菜单/开始游戏（第 3 项）` | G180 |
| 导出预设 | `export_preset` | `导出预设：Windows Desktop（Windows Desktop）` | G180 |
| 导出补丁 | `export_patch` | `导出补丁：第 1 个补丁` | G180 |
| 远程场景树节点 | 带引号的 `String` | `远程场景节点：Root/Player`、根节点为 `场景根` | G180/G183 |
| 创建对话框收藏 | `create_favorite_drag` | `创建节点：CharacterBody2D` | G183 |
| 可视化着色器添加项 | `id` + `name` + `category` | `可视化着色器节点：Input/UV（编号 12）` | G183 |
| 本机文件/目录 | `os_files` | `本机文件 user://agent/drops/...（来自 C:/...）` | G182 |
| 第三方插件自定义数据 | 任意 `type` 字典 | `数据 custom_type：key=value，...` | G179 兜底 |
| Dock 页签布局 | `tab` | 不填输入框 | 明确忽略 |
| 设置页快捷键重排 | 空字典 | 不填输入框 | G183 忽略 |

## 3. 本轮实现

### 3.1 资源选择器带属性名

`EditorResourcePicker` 的拖拽 payload 原本只有 `resource` 和 `source_picker`，
只能显示“资源 res://...”。现在从 `source_picker` 向上找 `EditorProperty`，
读出被编辑对象和属性名，显示为：

```text
Player.texture = res://sprites/player.png（Texture2D）
```

这样 Agent 能直接知道是哪个节点的哪个槽位出了问题，而不是只看到一个资源路径。

### 3.2 精灵帧带帧号和动画名

`SpriteFramesEditor` 的 payload 带 `frame` 索引，核心补丁再补 `animation`。
现在资源分支识别这两个字段，显示
`精灵帧：res://...（Texture2D），第 N 帧，动画 run`，便于定位动画里
具体哪一帧。

### 3.3 收藏、创建节点和可视化着色器

- FileSystem 收藏：payload 带 `favorite` 时前缀改“收藏：”。
- 创建对话框收藏：`create_favorite_drag` 的 `class` 显示为“创建节点：类名”。
- 可视化着色器：核心补丁在 payload 里补 `name` 与 `category`，Agent 显示
  `Input/UV（编号 12）`；只有旧 payload 时退化为 `编号 12`。

### 3.4 空 payload 与远程根节点

- 设置页快捷键重排返回空字典，原逻辑会填“（拖入数据：数据）”；现在直接忽略。
- 远程场景树根节点路径是 `"."`，现在显示“场景根”，不再是一个点。

## 4. 验证

```powershell
# 构建
cd D:\godot-master\godot-master
uvx --from scons --with zstandard scons platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6

# G179 拖拽探针（含 7 项新检查）
D:\Dev\Python315\python.exe tests\g179_artifact_drop.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe `
  --timeout 240 --evidence-dir docs\evidence\g183 `
  --shot-drop docs\evidence\g183\artifact-drop-overlay.png `
  --shot-filled docs\evidence\g183\artifact-drop-filled.png `
  --shot-os docs\evidence\g183\os-file-drop.png
```

结果：构建通过（增量 1 分 47 秒）；G179 `41` 项检查、`G179_FAILURES=0`、
`G179_RESULT=PASS`；新增的 7 项全部 PASS。核心矩阵 5/5（2 路并行 39.2 秒），
`tools/check.py` 123 tools / 12 capabilities / 169 Python 文件通过。
证据在 `docs/evidence/g183/`。

## 5. 边界

- 跨 `Window` 的拖拽仍然不可用（G180 已确定），因此设置页快捷键、独立对话框
  内部的排序拖拽不会进入 Agent；这是 Godot 拖拽数据不跨窗口的限制。
- `tab` 是 dock 布局拖拽，不是产物；继续交给 `EditorDockManager`。
- 第三方插件 payload 没有统一语义，只能按键值兜底；要更好支持需要插件自己
  在 payload 里加 `type` 与可读字段。
- 本机文件只暂存到 `user://agent/drops/`，不会自动导入为 `res://` 资源。
- 可视化着色器的名称/分类和精灵帧动画名各有一个核心补丁：
  `engine/patches/g183-visual-shader-drag.patch`、
  `engine/patches/g183-sprite-frame-animation.patch`；补丁未应用时仍能拖入，
  可视化着色器只显示编号，精灵帧只显示帧号。
- 自动验收仍用 `force_drag` 走真实 viewport 路径，不等同于资源管理器里
  真实鼠标按住拖动；后者需要窗口坐标和图标定位，稳定性不足。
