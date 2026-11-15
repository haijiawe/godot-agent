# 01 · Godot 4.8 代码体检

全部数据来自 `D:\Godot` 工作树的真实统计（`*.cpp/*.h`，含注释和空行），
版本 `version.py: major=4 minor=8 patch=0 status="beta"`，
HEAD `4d0d43b77dd2ffbd7dc867c08bcc3dd9962fd7e7`。

## 1. 体量

| 目录 | 文件数 | 行数 | 占引擎 |
|---|---:|---:|---:|
| `scene/` | 690 | 275,504 | 21.1% |
| `modules/` | 975 | 296,854 | 22.7% |
| `editor/` | 633 | 269,993 | 20.7% |
| `servers/` | 390 | 151,953 | 11.6% |
| `core/` | 422 | 147,040 | 11.3% |
| `platform/` | 285 | 82,570 | 6.3% |
| `drivers/` | 167 | 76,359 | 5.8% |
| `main/` | 8 | 6,256 | 0.5% |
| **引擎本体** | **3,570** | **1,306,529** | **100%** |
| `thirdparty/` | 3,076 | 1,444,707 | （另计） |
| `tests/` | 187 | 63,991 | （另计） |

读法：**引擎 ≈ 131 万行，第三方 ≈ 144 万行。**

## 2. 单文件规模（耦合度信号）

| 文件 | 行数 | 说明 |
|---|---:|---|
| `servers/rendering/shader_language.cpp` | 10,859 | 自研着色器语言编译器 |
| `servers/rendering/rendering_device.cpp` | 8,607 | RD 抽象层，跨 Vulkan/D3D12/Metal |
| `scene/gui/text_edit.cpp` | 8,606 | 文本编辑器控件 |
| `editor/animation/animation_track_editor.cpp` | 8,545 | 动画轨编辑 |
| `editor/editor_node.cpp` | 8,401 | **编辑器主控**——上帝对象 |
| `modules/visual_shader/.../visual_shader_editor_plugin.cpp` | 8,252 | |
| `platform/windows/display_server_windows.cpp` | 7,424 | Windows 平台层 |
| `drivers/vulkan/rendering_device_driver_vulkan.cpp` | 6,550 | |

结论：**"重写"意味着重写 `shader_language.cpp` 这种 1 万行的编译器**。
这是我不建议从零重写引擎的第一条硬证据。

## 3. 可复用性（本项目的关键发现）

### 3.1 反射层已经完备——工具 schema 白送

`core/object/class_db.h`：

```cpp
static void get_class_list(LocalVector<StringName> &p_classes);        // :317
static void get_method_list(const StringName &p_class, List<MethodInfo>*, bool p_no_inheritance=false); // :477
static void get_property_list(const StringName &p_class, List<PropertyInfo>*, ...);                     // :463
static void get_signal_list(const StringName &p_class, List<MethodInfo>*, ...);                         // :454
static APIType get_api_type(const StringName &p_class);                // :342
```

文档统计（`doc/classes/*.xml`，833 个类）：

| 项 | 数量 |
|---|---:|
| 已文档化类 | **833** |
| 方法 | **9,838** |
| 属性/成员 | **5,682** |
| 信号 | **457** |

也就是说：只要我们能调到 `ClassDB`，**近万个方法立刻变成 agent 可调的工具**，
schema 可以从 `MethodInfo`（含参数名、类型、默认值）**自动生成**，不用手写。

### 3.2 传输层积木已经存在

| 能力 | 现成实现 | 位置 |
|---|---|---|
| TCP 监听 | `TCPServer::listen(port, bind)` / `take_connection()` | `core/io/tcp_server.h:44,46` |
| 服务端 WebSocket | `WebSocketPeer::accept_stream(Ref<StreamPeer>)` | `modules/websocket/websocket_peer.h:84` |
| HTTP 客户端 | `HTTPClient` | `core/io/http_client.h` |
| JSON-RPC 类 | `class JSONRPC : public Object`，`set_method(name, Callable)` | `modules/jsonrpc/jsonrpc.h:37,74` |
| JSON 解析 | `JSON::parse_string` → `Variant` | `core/io/json.h:36` |

**注意**：没有 `websocket_server.h`。服务端 WS 需要 `TCPServer` + `WebSocketPeer::accept_stream` 手搓，
约 80 行胶水。这是 M1 的工作量，不是风险。

### 3.3 线程与句柄原语齐全——这是"不崩"的前提

```cpp
// 跨线程投递到主线程（网络线程 → 主线程的唯一正确姿势）
MessageQueue::push_callablep(const Callable&, const Variant**, int);  // core/object/message_queue.h:118
MessageQueue::push_set(ObjectID, const StringName&, const Variant&);  // :119
MessageQueue::push_callp(ObjectID, const StringName&, ...);           // :107

// 安全对象句柄（对象可能在你手里被释放）
ObjectID Object::get_instance_id() const;                             // core/object/object.h:637
static Object *Object::get_instance(ObjectID);                        // :916
```

**这两组 API 决定了架构**：socket 必须在独立线程（否则阻塞主线程 = 掉帧），
但一切碰引擎状态的调用必须 marshal 回主线程；工具返回给 agent 的对象不能是裸指针，
必须是 `ObjectID` + 代际计数器，否则 agent 拿着已释放的节点继续操作 → use-after-free。

### 3.4 撤销系统已经是事务化的

```cpp
// editor/editor_undo_redo_manager.h
void create_action(const String &p_name="", UndoRedo::MergeMode p_mode=MERGE_DISABLE,
                   Object *p_custom_context=nullptr, bool p_backward_undo_ops=false,
                   bool p_mark_unsaved=true);
void add_do_methodp(Object*, const StringName&, const Variant**, int);
void add_undo_methodp(Object*, const StringName&, const Variant**, int);
void commit_action(bool p_execute=true);
```

意味着：**一次工具调用 = 一个 `create_action` + N 个 do/undo 对 + `commit_action`，
用户按一次 Ctrl+Z 就整体回滚。** 这是"agent 改不坏项目"的核心保证，不需要我们发明。

### 3.5 编辑器自动化面完备

`editor/editor_interface.h` 已暴露：`open_scene_from_path`、`reload_scene_from_path`、
`edit_node`、`edit_resource`、`edit_script`、`get_open_scenes`、`get_unsaved_scenes`、
`select_file`、`inspect_object`、`get_selection`、`get_editor_undo_redo`、
`get_resource_filesystem`、`get_command_palette`、`set_main_screen_editor` 等。

`editor/plugins/editor_plugin.h` 提供的虚函数覆盖插件全生命周期：
`get_plugin_name/version`、`has_main_screen`、`make_visible`、`edit(Object*)`、
`handles`、`get_state/set_state`、`apply_changes`、`build`、`run_scene`。

### 3.6 模块机制成熟——我们的落点

范本一：`modules/jsonrpc/`（纯协议类模块，7 个文件）
```python
# modules/jsonrpc/config.py
def can_build(env, platform): return True
def configure(env): pass
```
```python
# modules/jsonrpc/SCsub
env_jsonrpc = env_modules.Clone()
env_jsonrpc.add_source_files(env.modules_sources, "*.cpp")
```

范本二：`modules/gltf/`（带编辑器插件的模块）
```cpp
// modules/gltf/register_types.cpp
EditorPlugins::add_by_type<SceneExporterGLTFPlugin>();   // :151
EditorNode::add_init_callback(_editor_init);             // :160
```

19 个模块自带 `editor/` 子目录（csg, fbx, gdscript, gltf, gridmap, interactive_music,
mono, mp3, multiplayer, navigation_2d/3d, noise, objectdb_profiler, openxr, theora,
tilemap, visual_shader, vorbis, websocket）——**"模块里挂编辑器插件"是被验证过的常规做法**，
不是 hack。

## 4. 缺口（我们要补的）

### 4.1 零 AI/agent 挂钩

在 `core/`、`editor/`、`scene/`、`main/` 内 grep `anthropic|openai|\bllm\b|\bmcp\b|agent`，
命中 63 处，**全部是误命中**：`User-Agent`（HTTP 头）、`magenta`（颜色名）、
`NavigationAgent2D/3D`（寻路体）、`renames_map_3_to_4.cpp`（重命名表里的旧方法名）。

**结论：引擎里没有任何 LLM/MCP 概念，我们的插入是干净的，没有命名冲突和历史包袱。**

### 4.2 文本场景格式不是给程序改的

`scene/resources/resource_format_text.cpp` 有 **67,413 字节**解析逻辑。
`.tscn` 虽然可读，但手工改一处属性要全文件重解析、丢 UID 语义、无事务、
无法表达"改完这个节点我还要连那个信号"。

**结论：agent 必须走对象模型（`Node`/`Resource` + `set`），不能走文件 diff。**

### 4.3 GDExtension 在 4.8 变重了

`core/extension/gdextension_interface.json` **328KB**，含 **179 个 interface 函数**、**147 个类型**，
取代了旧的 `gdextension_interface.h` 手写头。同时新增 `core/extension/libgodot.h`：

```c
LIBGODOT_API GDExtensionObjectPtr libgodot_create_godot_instance(int argc, char *argv[],
                                       GDExtensionInitializationFunction p_init_func);
```

即：**Godot 现在可以被当成库嵌进宿主进程**（libgodot，since 4.6）。

这两个变化对我们的意义：
- 好消息：`gdextension_interface.json` 是**机器可读的 ABI 描述**，可以做工具 schema 的第二来源。
- 坏消息：GDExtension 是"外部扩展"，**访问不到编辑器内部**（`EditorNode`、`UndoRedo` 的
  `create_action` 等编辑器级 API 不在扩展 API 里），而且每次调用要走 179 个函数指针 + `Variant` 编组。
- libgodot 给了第三条路：把引擎嵌进我们自己的宿主。但编辑器构建下这条路径局限大
  （编辑器不是"实例化再运行"的模型），M0–M6 不采用。见 [ADR 0002](../adr/0002-gdextension-vs-module.md)。

## 5. 结论

| 问题 | 答案 |
|---|---|
| 这项目底子怎么样？ | **很好**。反射/撤销/编辑器/传输/线程原语全部现成，缺的只是一条通道。 |
| 能重写吗？ | 引擎**不能**（131 万行 + 144 万行第三方，5–10 人年）；**我们那一层能**，而且应该。 |
| 最大的技术风险？ | 不是引擎，是**线程安全**和**句柄失效**——agent 会在你两次调用之间把对象删了。 |
| 最大的设计风险？ | 把工具面做太薄（只是 `set_position` 换名字）→ 没人用；做太厚（什么都开）→ 改坏项目。 |
| 最好的切入点？ | `ClassDB` 反射 + `UndoRedo` 事务 + `TCPServer`/`WebSocketPeer` 通道。三样都是现成的。 |