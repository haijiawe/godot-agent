# G184 拖入附件卡片与空态动作卡修复

## 目标

G183 之前，编辑器产物拖进 AgentDock 后会被拼成一段 `（拖入数据：…）` 文本塞进输入框。语义虽然完整，但输入框会被长路径和属性值占满，用户还要自己删；这和“把产物交给 Agent”的心智不一致。

G184 把拖入结果改成输入框上方的附件卡片：

- 一行一个附件，带类型图标、标题、路径/类型副标题和右上角 `×`。
- 拖入不再改输入框正文，只更新附件列表和状态行。
- 发送时把附件上下文追加到用户输入后面；输入框只保留用户自己写的要求。
- 发送成功、切会话、新建会话时清空附件；发送失败或模型未配置时保留，避免用户重拖。

同时修复空状态四个动作卡“点了没反应”。

## 附件卡片

### 数据结构

`AgentDock` 新增：

```cpp
VBoxContainer *composer_attachments = nullptr;
Array composer_attachment_data;
```

每个附件是一个字典：

| 键 | 含义 |
|---|---|
| `title` | 卡片主标题，如 `project.godot`、`Player`、`生命值` |
| `subtitle` | 副标题，如 `res://project.godot`、`Node2D`、`玩家/背包[2]` |
| `icon` | 编辑器图标名，取不到时退化为纯文本卡片 |
| `context` | 发送时真正交给 Agent 的完整中文上下文（最长 1400 字符） |

完整上下文同时挂在卡片 `tooltip_text` 上，鼠标悬停可看原文；测试也用它核对语义没有丢。

### 标题映射

`_artifact_attachment_info()` 按 payload 类型生成标题，覆盖 G183 盘点的来源：

- 节点：节点名 / `N 个节点`，副标题是节点路径。
- 文件、目录、收藏、本机文件：文件名 / `N 项`，副标题是 `res://` 或本机原路径。
- 资源、精灵帧、资源选择器：资源文件名 + 资源类型；精灵帧追加“第 N 帧”“动画 run”。
- 检查器属性、数组元素：属性名 / `前缀[index]`，副标题是对象引用。
- 音频总线/效果、动画轨道、骨骼、脚本、自动加载、输入映射、本地化、导出预设/补丁。
- 创建节点收藏、可视化着色器、远程场景节点、场景根、通用 `type` 字典、对象/数组兜底。

取不到编辑器图标时只跳过图标，不阻塞附件生成。

### 交互链路

```text
拖入 payload
  → _artifact_context_text() 生成完整中文上下文
  → _add_composer_attachment() 去重、生成标题/副标题
  → _rebuild_composer_attachments() 重建卡片
  → 输入框保持为空，状态行显示“已加入 N 个附件”
```

`×` 调 `_remove_composer_attachment(index)`，删除数据后重建列表，状态行显示“已移除附件”。

发送：

```text
typed_prompt = chat_input.text.strip_edges()
attachment_context = 所有附件 context 换行拼接
prompt = typed_prompt + "\n\n" + attachment_context
```

只有 `llm_ask` 返回 `ok=true` 才清空输入框和附件；模型未配置或启动失败时附件原样保留。

### 为什么不做成纯文本

纯文本无法表达“这是一份附件、可以单独移除”，也无法在发送前把用户要求和产物上下文分开。附件卡片把两者分层：输入框是意图，附件是证据。

## 空态动作卡修复

旧实现是 `PanelContainer` 里再叠一个 `Button`，按钮 `PRESET_FULL_RECT` 透明铺满。实际点击时事件没有稳定落到按钮上，四个卡看起来“点了没反应”。

G184 改为：

- `PanelContainer` 自己 `mouse_filter = STOP`，接 `gui_input`。
- 标题/副标题/内部 `VBoxContainer` 全部 `mouse_filter = IGNORE`，不再抢事件。
- 左键按下调用 `_on_game_action(index)`，把带当前工程上下文的请求填入输入框，并把状态行改为“已把动作填入输入框；补充要求后按回车发送。”
- 增加 `mouse_entered` / `mouse_exited` 边框高亮，点击前有可见反馈。

## 乱码修复

首版附件卡片的标题显示为 `æ‹–å…¥æ•°æ®`，路径行正常。原因是给局部变量 `title` 改名时，批量替换把字典键 `"title"` 一起改成了 `"attachment_title"`：

```cpp
info["attachment_title"] = attachment_title; // UI 读的是 info["title"]
```

UI 取不到键，落到 `String(info.get("title", "拖入数据"))` 的裸字面量默认值；该字面量没有经过 `String::utf8()`，UTF-8 字节被按 Latin-1 解释，于是显示成乱码。路径副标题是 ASCII，所以看起来只有标题坏。

修复：

- 键恢复为 `info["title"]`。
- 所有中文默认值统一 `String::utf8(...)`。
- G179 新增 `file_drop_title`、`file_drop_subtitle`、`os_file_drop_title`、`os_file_drop_subtitle`，直接读 `Label.text`，不再只靠 tooltip 验证语义。

## 文件与文件夹区分

附件卡片的图标必须跟真实类型走：

- 文件夹：`Folder` 图标，标题为文件夹名。
- 文件：`File` 图标，标题为文件名。

判断不只依赖路径末尾的 `/`，还通过 `DirAccess::dir_exists_absolute(ProjectSettings::globalize_path(...))` 实际检查 `res://`、`user://` 和本机暂存路径。本机文件此前被统一标成 `Folder`，已修复。

## 图标审计

所有附件图标都取自运行中编辑器的 `EditorIcons`，不使用自绘图标：

| 类型 | 图标 |
|---|---|
| 项目文件 / 文件夹 | `File` / `Folder`，按实际路径类型 |
| 本机文件 / 文件夹 | `File` / `Folder`，按暂存路径类型 |
| 场景节点 | 节点类图标；取不到时回退 `Node3D` |
| 资源 | 资源类图标；取不到时回退 `File` |
| 创建节点收藏 | 类图标；取不到时回退 `Add` |
| 检查器属性 / 数组元素 | `Edit` |
| 音频效果 / 音频总线 | `AudioEffect` / `AudioBusLayout` |
| 动画轨道 / 骨骼 / 脚本 | `Animation` / `Skeleton3D` / `Script` |
| 输入映射 / 翻译 | `Keyboard` / `Translation` |
| 导出预设 / 补丁 | `GodotFile` |
| 数据数组 | `FileList` |

`_editor_icon()` 对不存在的图标名统一回退到 `File`，避免卡片左侧出现空白。之前 `Export` 不是 4.8 的图标名，导出卡片没有图标，现已改为 `GodotFile`。

## 节点属性名

拖入检查器属性时，卡片标题走 `EditorPropertyNameProcessor::STYLE_LOCALIZED`：中文编辑器下 `name` 显示为“名称”，`position` 显示为“位置”。卡片 context 仍保留原始属性路径，Agent 工具调用不受影响；没有翻译时回退英文。

Godot 自带 Inspector 的属性名默认样式是 `Capitalized`，所以全局检查器里仍显示 `Position` / `Rotation`。要全局切换，把 `interface/inspector/default_property_name_style` 设为 `Localized` 即可，内部字段名不变。

## 验证

### 构建

```powershell
cd D:\godot-master\godot-master
uvx --from scons --with zstandard scons platform=windows target=editor `
  accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6
```

结果：`EXIT=0`，链接成功。

### G179 真窗口

```powershell
D:\Dev\Python315\python.exe tests\g179_artifact_drop.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe `
  --timeout 240 --evidence-dir docs\evidence\g184 `
  --shot-drop docs\evidence\g184\artifact-drop-overlay.png `
  --shot-filled docs\evidence\g184\artifact-drop-filled.png `
  --shot-os docs\evidence\g184\os-file-drop.png
```

结果：`G179_CHECKS=87`，`G179_FAILURES=0`，`PASS`。新增断言：

- 空态动作卡真实鼠标点击后输入框非空，状态行正确。
- 文件拖入后输入框为空、附件数为 1、标题/路径/完整上下文正确。
- 附件 `×` 真实点击后卡片消失、状态行正确。
- 本机文件拖入后同样生成附件，不复制进项目。
- 空 payload、dock tab 拖拽不产生附件。

G179 探针每次拖拽前把编辑器窗口置前并重设鼠标位置。并行矩阵里两个编辑器窗口会互相抢焦点，只在启动时置前会导致后半段拖拽全部落空；这是测试稳定性修复，不改变产品逻辑。

### 回归

```powershell
D:\Dev\Python315\python.exe tools\test_matrix.py --jobs 2 `
  --evidence-root docs\evidence\g184\matrix --report docs\evidence\g184\matrix\report.json
```

结果：`passed=5 failed=0 wall=47.0s`（G166/G168/G171/G173/G179）。

```powershell
D:\Dev\Python315\python.exe tools\check.py
```

结果：`123 tools / 12 capabilities / 169 Python files`，`checks: OK`。

## 证据

- `docs/evidence/g184/artifact-drop-filled.png`：拖入文件后的附件卡片（图标 + `project.godot` + `res://project.godot` + `×`），输入框为空。
- `docs/evidence/g184/artifact-drop-overlay.png`：拖拽中的全 Dock 投放层。
- `docs/evidence/g184/os-file-drop.png`：本机文件拖入后的附件卡片。
- `docs/evidence/g184/matrix/report.json`：核心矩阵 5/5。
- `docs/evidence/g184/matrix/logs/g179-drop.log`：G179 并行矩阵日志。

## 边界

- 附件只存在于当前编辑器进程内，不跨重启保存。
- 同一上下文重复拖入会去重，不会堆多张相同卡片。
- 发送时附件上下文追加在用户输入之后，不替换、不改写用户原话。
- 卡片副标题是短路径/类型；完整上下文在 tooltip 和发送内容里。
- 顺手修了顶部“场景”行不随编辑器场景/选择刷新的问题：`AgentDock` 构造时连接 `EditorNode.scene_changed` 与 `EditorSelection.selection_changed`，打开场景或改选择后立即重读。
