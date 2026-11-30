# 12 · 中英术语对照表

这份表解决一个具体问题：**同一个概念在 14 篇文档、6 份规格、4 篇 ADR 和代码里到处出现，人和 agent 各叫各的名字**。比如"句柄"有人写 handle、有人写"对象引用"；"能力位"有人写 capability、有人写"权限"。名字一漂移，agent 的搜索就失效，人的评审也失效。

表的用途是**查**，不是读：写文档时不确定用哪个中文名，先来这里；看到代码里的 `ObjectID`、`stale_handle`、`capability` 不知道对应中文是什么，也来这里。

---

## 三条约定

**约定 1：中文名优先，英文只在首次出现时括注。**
正文里第一次提到某个概念写「句柄（handle）」，之后一律只写"句柄"。表格的"英文原名"列是给检索用的——你在代码里看到的是英文标识符，需要靠这一列反查中文名。反过来也成立：给 agent 的检索不是靠英文全称，而是靠这张表的唯一性。

**约定 2：代码标识符永远不翻译。**
`ObjectID`、`get_edited_scene_root`、`capability`、`stale_handle`、`max_frame_bytes`、`snake_case`、`T1` 这些是**符号**，不是词。符号改了就对不上代码，所以它们在任何中文句子里都保持原样。判断标准：**能在代码里 grep 到的，不翻译；只在散文里出现的，翻译。**

**约定 3：一个英文词只允许一个中文名，一个中文名只允许一个英文词。**
这条是表能不能被信任的关键。如果出现一对多（一个英文词被迫对应两个中文名），必须在表里显式写出为什么，否则就是设计缺陷，应该改文档而不是加一行。

---

## A 引擎与架构（26 条）

| 中文名 | 英文原名 | 一句话解释 | 首次出现 |
|---|---|---|---|
| 场景树 | SceneTree | 引擎里节点活在其中的那棵树，运行时的根；`get_tree()` 拿到的就是它 | docs/03-tech-stack.md |
| 节点 | Node | 场景树的一个格子，有父有子、有属性有信号；场景文件里每一行本质都是一个节点 | docs/01-engine-assessment.md |
| 资源 | Resource | 磁盘上可复用、可共享的数据对象（材质、网格、脚本），有 `res://` 路径 | docs/01-engine-assessment.md |
| 类数据库 | ClassDB | 引擎的运行时反射表，能列出所有类、方法、属性、信号、整数常量——工具 schema 的原料 | docs/01-engine-assessment.md |
| 对象标识 | ObjectID | 引擎自带的 64 位对象句柄（slot 索引 + 校验位打包），`get_instance_id()` 拿到的就是它 | docs/01-engine-assessment.md |
| 引用计数对象 | RefCounted | 靠引用计数自动释放的基类；句柄/租约机制要区分它和普通 Object 的存活判定 | specs/capabilities.toml |
| 主线程 | main thread | 唯一能安全碰场景树和编辑器的线程；`Thread::is_main_thread()` 是唯一判断手段 | docs/01-engine-assessment.md |
| 消息队列 | MessageQueue | 跨线程投递到主线程执行的队列，每帧在固定点 flush；我们的"从 IO 线程回到主线程"靠它 | docs/01-engine-assessment.md |
| 引擎单例 | Singleton | 挂在 `Engine` 上、GDScript 里全局可见的对象；`AgentHost` 就是按这个方式挂的 | docs/02-strategy.md |
| 引擎模块 | module | 放在引擎源码 `modules/<名字>/` 下、和引擎一起编译的 C++ 单元；我们选的就是这条路 | docs/01-engine-assessment.md |
| GDExtension 扩展 | GDExtension | 引擎的动态库扩展机制，不用重编引擎，但**够不到编辑器内部**（拿不到撤销权） | docs/01-engine-assessment.md |
| 撤销重做管理器 | UndoRedo | 引擎的撤销栈实现，一次 action 一次 Ctrl+Z；"一次工具调用 = 一个 action"是核心保证 | docs/01-engine-assessment.md |
| 撤销历史归属 | undo history affinity | 一次 action 记到哪条历史（每个打开的场景各一条，另有全局历史）；必须显式传 `get_edited_scene_root()`，不能靠推断 | docs/07-safety-undo.md |
| 写时复制 | copy-on-write | 容器在被共享时"改之前先复制"的机制；Godot 的 `Array::clear()` **不**触发它，所以交出去的容器必须先 `duplicate()` | docs/06-tool-surface.md |
| 编辑器接口 | EditorInterface | 编辑器暴露给插件的操作面（打开场景、编辑节点、选文件、切主屏幕） | docs/03-tech-stack.md |
| 编辑器插件 | EditorPlugin | 编辑器加载的插件基类，有生命周期虚函数（`enter_tree`/`build`/`apply_changes`/`get_state`） | docs/01-engine-assessment.md |
| 视口 | Viewport | 渲染目标与输入的接收者；截图和输入注入都以它为单位 | docs/06-tool-surface.md |
| 主屏幕 | main screen | 编辑器顶部那排工作区按钮（2D/3D/Script/AssetLib）；切它就是切 `set_main_screen_editor` | docs/01-engine-assessment.md |
| 检视器 | Inspector | 右侧属性面板；`inspect_object` 能让它显示某个对象 | docs/06-tool-surface.md |
| 输入事件 | InputEvent | 键盘/鼠标/触摸事件的基类；注入它等于真的按键 | docs/06-tool-surface.md |
| 初始化级别 | initialization level | 模块注册的时机档位（`CORE`/`SERVERS`/`SCENE`/`EDITOR`）；选错级别会在依赖未就绪时执行 | docs/04-architecture.md |
| 线程亲和 | thread affinity | 一个工具允许在哪个线程跑（`main`/`any`/`worker`），默认 `main`；写错就是数据竞争 | docs/04-architecture.md |
| 变体 | Variant | 引擎的动态类型容器（GDScript 里的任意值在 C++ 侧都是它）；跨线程和跨进程都要过它 | docs/01-engine-assessment.md |
| 编组 | marshalling | 把 C++ 值转成线格式（或反过来）的过程；`Dictionary`↔JSON 就是编组 | docs/01-engine-assessment.md |
| 消息泵 | flush | 把消息队列里积压的调用一次性执行掉的动作；`on_frame` 每帧泵一次协议帧 | docs/04-architecture.md |
| 静态单例 | static singleton | 模块内部 `static AgentHost *singleton` 那种自持指针，配合 `Engine::add_singleton` 暴露给脚本 | docs/02-strategy.md |

## B 协议与传输（34 条）

| 中文名 | 英文原名 | 一句话解释 | 首次出现 |
|---|---|---|---|
| JSON-RPC | JSON-RPC 2.0 | 我们的线协议格式：`{jsonrpc, id, method, params}` / `{result}` / `{error}` 三件套 | docs/01-engine-assessment.md |
| WebSocket | WebSocket | 选定的传输层（有握手、有帧、天然双向）；引擎自带 `modules/websocket`，服务端靠 `accept_stream` | docs/01-engine-assessment.md |
| 握手 | handshake | 连接建立后第一条 `agent.hello`，交换协议版本、能力、会话身份；超时 5s | docs/05-protocol.md |
| 帧 | frame | 一个完整的协议消息单元；**不是**渲染帧，注意别和"每帧预算"混 | docs/01-engine-assessment.md |
| 文本帧 | text frame | 承载 JSON 的 WebSocket 帧；所有请求/响应/通知都走它 | docs/05-protocol.md |
| 二进制帧 | binary frame | 承载大块数据的帧（截图、大文件），超过阈值才启用，正文用 `__bin__` 引用 | docs/03-tech-stack.md |
| 批量 | batch | 一个数组里放多个请求一起发、一起回；削减往返次数的主要手段 | docs/02-strategy.md |
| 通知 | notification | 没有 `id` 的请求（服务端不回包），或服务端主动推的消息；两者靠上下文区分 | docs/04-architecture.md |
| 事件 | event | 服务端主动推的状态变化（`scene.changed`、`editor.selection_changed`），要走订阅 | docs/03-tech-stack.md |
| 命名空间 | namespace | 工具名的第一段（`scene.`、`resource.`、`engine.`），和能力组机械对应 | docs/05-protocol.md |
| 方法 | method | 协议里的 `method` 字段；`tools.call` 是方法，`scene.node.create` 是工具（辨析见文末） | docs/01-engine-assessment.md |
| 错误码 | error code | 整数错误标识；`-32700..-32603` 是 JSON-RPC 标准区，`-32001..-32014` 是业务区 | docs/04-architecture.md |
| 心跳 | heartbeat | 连接存活探测，60s 一次（`heartbeat_ms`）；超时判定靠它而不是靠"有没有请求" | docs/05-protocol.md |
| 空闲超时 | idle_timeout | 多久没动静就断开（120s）；和心跳是两件事，心跳有动静但没业务请求仍算空闲 | docs/05-protocol.md |
| 超时 | timeout | 单次请求的等待上限（默认 30s）；到点回错误码而不是无限挂 | docs/02-strategy.md |
| 会话 | session | 一次握手建立的逻辑身份，带能力位集合、配额、租约表；断线重连不换会话 | docs/03-tech-stack.md |
| 令牌 | token | 握手时声明的能力凭证；不带令牌 = `read-only` 档 | docs/05-protocol.md |
| 鉴权 | authentication | 判断"你是谁、你能干什么"的过程；**纯本地回环也要求鉴权**，因为进程边界不等于信任边界 | docs/04-architecture.md |
| 重连 | reconnect | 连接断了重新握手的路径；要求租约表可恢复、未完成请求明确失败而不是静默丢 | docs/04-architecture.md |
| 环形缓冲 | ring buffer | 固定容量、覆盖最旧数据的缓冲区；用来放最近 N 条事件，避免无界增长 | docs/04-architecture.md |
| 序号 | seq | 事件/帧的单调递增编号，用来发现丢帧和去重 | docs/04-architecture.md |
| 服务端 | server | 引擎这一侧（`AgentHost` 监听 4141）；**引擎是服务端，agent 是客户端**，别弄反 | docs/01-engine-assessment.md |
| 客户端 | client | 连进来的那一侧（控制面/agent CLI）；一个引擎最多 4 个 | docs/01-engine-assessment.md |
| 背压 | backpressure | 客户端读得慢时的处理策略：队列满就丢事件或断开，绝不无界堆内存 | docs/04-architecture.md |
| 二进制旁路 | binary side channel | 大块数据不走 JSON、走独立二进制帧的通道；文本帧里只留一个引用 | adr/0003-jsonrpc-over-websocket.md |
| 最大连接数 | max_peers | 同时允许的客户端数，规格里是 4；超了直接拒绝而不是排队 | specs/protocol.toml |
| 帧大小上限 | max_frame_bytes | 单帧字节上限；超了就是错误，防止一个 2GB 消息把引擎打死 | docs/05-protocol.md |
| 二进制阈值 | binary_threshold | 超过多少字节改走二进制帧（65536）；低于就走 JSON 省一次分配 | docs/05-protocol.md |
| 引用字段 | `__bin__` | 文本帧里指向二进制旁路的字段名；两边必须同名，否则数据丢失且不报错 | docs/05-protocol.md |
| 缓存 | cache | 反射信息、schema、场景树的短时缓存；有失效点，写操作必须打掉相关项 | docs/05-protocol.md |
| 详细度 | detail | `tools.list` 的完整度档位：`names` / `params`（默认）/ `schema`；默认给 params 是为了省掉一次往返 | docs/05-protocol.md |
| 集合指纹 | etag | 当前可见工具集合的指纹（FNV-1a 32 位）；工具名顺序稳定是它稳定的前提 | docs/05-protocol.md |
| 未变响应 | unchanged | 带相同 `etag` 调 `tools.list` 时只回 `{unchanged:true, etag}`，**不带 `tools`/`count`**；语义是"沿用你手里那份" | docs/05-protocol.md |
| 数字归一化 | number normalization | 引擎把所有 JSON 数字解析成 FLOAT（`core/io/json.cpp:391-396`），分类前把"恰好整数且 `|v| ≤ 2^53`"的归一化成 INT；这是实现细节泄漏进协议的地方 | docs/05-protocol.md |

## C 工具与安全（28 条）

| 中文名 | 英文原名 | 一句话解释 | 首次出现 |
|---|---|---|---|
| 能力位 | capability | 一个可以单独授予/收回的最小权限单元（`scene.read`、`fs.write`），共 23 个分四组 | docs/04-architecture.md |
| 只读档 | read-only profile | 不带令牌时的默认档：只给 6 个读位，看不见也调不动任何写工具 | docs/01-engine-assessment.md |
| 工具 | tool | agent 能调的一个具体动作（`scene.node.create`），带 schema、能力位、层级、是否可撤销 | docs/01-engine-assessment.md |
| 工具面 | tool surface | 所有工具的整体（T1+T2+T3），是要设计的对象而不是自然长出来的集合 | docs/01-engine-assessment.md |
| 反射桥 | reflection bridge | `engine.classdb.call/set/create` 三个万能入口，等于把整个引擎暴露出去，必须单独授权 | docs/04-architecture.md |
| 脚本执行档 | script.eval | T3 档：跑任意 GDScript；**不可撤销**，所以是危险位而非写位 | docs/04-architecture.md |
| 层级 | tier | T1 策展工具 / T2 反射桥 / T3 脚本执行，三档按"好用→完整→兜底"排 | docs/04-architecture.md |
| 能力位组 | group | 能力位的四个分组：读、写、危险、反射桥；组决定档位默认值 | docs/06-tool-surface.md |
| 干跑 | dry-run | 只算不改：返回"如果执行会发生什么"（要删几个节点、要写哪个文件），零副作用 | docs/06-tool-surface.md |
| 确认令牌 | confirmation token | 危险操作先拿一次性令牌再带着它重发；30s 过期，防止"重放一次就删库" | docs/05-protocol.md |
| 确认门 | confirmation gate | 触发确认的判定点（删 >10 节点、覆盖文件、改 ProjectSettings、退出引擎等 5 条） | docs/07-safety-undo.md |
| 租约 | lease | 句柄表里的一格，记着"这个句柄现在指向哪个对象、还有效吗"；上限 4096，LRU 淘汰 | docs/03-tech-stack.md |
| 句柄 | handle | 给 agent 用的间接引用（本质是 ObjectID + 租约），用完必须能安全失效 | docs/01-engine-assessment.md |
| 失效句柄 | stale handle | 句柄指向的对象已经被删了；`resolve` 返回 `nullptr` 并回 `stale_handle` 错误，**不崩** | docs/04-architecture.md |
| 撤销事务 | undo transaction | 一次工具调用包成的 `UndoRedo` action；成功即入栈，失败必须回滚干净 | docs/04-architecture.md |
| 逆操作 | inverse operation | 撤销时执行的补偿动作（创建的反面是删除、设置的反面是设回旧值）；必须显式写出来 | docs/07-safety-undo.md |
| 撤销栈 | undo stack | 编辑器那摞 Ctrl+Z 历史；我们复用它的语义，不另建一套 | docs/06-tool-surface.md |
| 审计日志 | audit log | 每次工具调用落一条（谁、何时、什么参数、结果如何），出问题能倒查 | docs/07-safety-undo.md |
| 配额 | quota | 每会话的资源上限（待处理请求、超时、批量大小、租约数），防止一个客户端拖垮引擎 | docs/05-protocol.md |
| 路径沙箱 | path sandbox | 所有路径必须落在 `res://` 或 `user://` 内，绝对路径和 `..` 越界一律拒绝 | docs/05-protocol.md |
| 三次校验 | three-layer check | 能力位在 `tools.list`（看不见）、`tools.call`（猜名字也没用）、工具实现内（防内部绕过）各校验一次 | docs/07-safety-undo.md |
| 危险操作 | dangerous operation | 需要 danger 组能力位的动作（跑脚本、写文件、改设置、注入输入、退出引擎、启停运行） | docs/04-architecture.md |
| 截断 | truncated | 结果超长时的标记（比如 200000 字符）；截断必须显式告诉调用方，不能静默 | docs/07-safety-undo.md |
| 快照 | snapshot | 执行前保存的最小状态，用来失败回滚或重放；不是整棵树的深拷贝 | docs/07-safety-undo.md |
| 标记未保存 | mark_unsaved | `create_action` 的参数：这个动作要不要让场景变成"有未保存改动"，影响用户被弹窗打断 | docs/01-engine-assessment.md |
| 合并模式 | merge mode | `create_action` 的参数：相邻同类动作能不能合并成一次 Ctrl+Z（拖动就是靠它） | docs/04-architecture.md |
| 危险位 | danger capability | 危险组里的单个能力位（`engine.script`、`fs.write`、`input`…），默认不授予 | docs/04-architecture.md |
| 只读工具 | read tool | 不改变任何状态、不需要撤销的工具；`tools.list` 先给它们，agent 90% 的时间在这里 | docs/06-tool-surface.md |

## D 工程与流程（31 条）

| 中文名 | 英文原名 | 一句话解释 | 首次出现 |
|---|---|---|---|
| 目录规则 | directory rules | 这套"人能懂、agent 也能懂"的目录约定，机器版在 `specs/layout.toml` | docs/10-directory-rules.md |
| 分层 | layer | 目录的 0–5 层编号；数字小的不能依赖数字大的，靠这个把依赖方向钉死 | docs/01-engine-assessment.md |
| 依赖方向 | dependency direction | "只能单向依赖"的具体含义：`undo/` 不许 include `tools/`，检查器会报错 | docs/04-architecture.md |
| 机器可读头部 | header block | 每个 README 顶部那段 `<!-- dir ... -->` HTML 注释，渲染看不见但脚本能抓 | docs/01-engine-assessment.md |
| 生成的文件 | generated artifact | 由脚本从规格生成、不许手改的文件（`errors.gen.h`）；改它等于下次生成就被覆盖 | docs/01-engine-assessment.md |
| 幂等 | idempotent | 跑一次和跑十次结果一样；生成器靠"内容不变就不写文件"做到，连 mtime 都不动 | tools/README.md |
| 阶梯验证 | L1–L5 | 五级证据阶梯：编得进去→单例可见→行为正确→性能达标→人能验收，缺一级不算完成 | docs/09-build-and-verify.md |
| 里程碑 | milestone | M0–M6 七个阶段，每个都有出口标准（checklist），没打勾不算过 | docs/01-engine-assessment.md |
| 决策记录 | ADR | Architecture Decision Record，记"选了什么、为什么、什么条件下重选"的短文 | docs/01-engine-assessment.md |
| 预算 | budget | 每帧给 agent 的时间上限（IO 200µs / 主线程 250µs / 长任务 4ms）；超了必须让路 | docs/04-architecture.md |
| 预算表 | budget table | `docs/08-performance.md` 里那张逐项列出的时间/内存额度表，是回归对比的基准 | docs/08-performance.md |
| 直方图 | histogram | 固定桶的耗时分布统计（64 桶指数分桶 + 溢出桶），比平均值有用得多 | docs/04-architecture.md |
| 百分位 | percentile | p50 / p99：一半请求多快、最慢的那 1% 多慢；性能承诺只认百分位 | docs/03-tech-stack.md |
| 基准测试 | benchmark | 可重复跑、有门槛的测量（回归超过 20% 就红），不是"我感觉快了" | docs/08-performance.md |
| 三段时间 | three-segment time | 一次调用的时间拆成"排队 / 执行 / 回传"三段，慢在哪一段要能分开看 | docs/08-performance.md |
| 契约 | contract | 两侧都必须遵守的接口约定（字段名、错误码、语义）；改契约要升版本号 | docs/03-tech-stack.md |
| 事实来源 | source of truth | 同一信息只允许有一个权威来源（能力位在 `capabilities.toml`，目录在 `layout.toml`） | docs/05-protocol.md |
| 唯一真相 | single source of truth | 同"事实来源"，强调"别的地方只能是镜像，不能自己再定义一遍" | docs/10-directory-rules.md |
| 镜像 | mirror | 从事实来源派生出来的副本（README 头部块、文档里的数字），必须能被检查出漂移 | docs/02-strategy.md |
| 上游 | upstream | 官方 godotengine/godot；我们的改动必须能和它同步，所以 `engine/godot` 只读 | docs/02-strategy.md |
| 补丁 | patch | 对上游代码的改动，落成可复现的 patch 文件而不是散在提交里，方便 rebase 和丢弃 | docs/01-engine-assessment.md |
| 挂载 | mount | 把我们的模块目录接进引擎（`mklink /J` 或 submodule），让 SCons 能发现它 | docs/02-strategy.md |
| 目录登记 | entry | `specs/layout.toml` 里的一条 `[[dir]]`；没登记 = 未声明用途 = 检查器报错 | docs/04-architecture.md |
| 工作区 | workspace | `D:\GodotAgent` 这个目录——我们的代码、文档、规格都住这里，引擎源码不在这里 | docs/02-strategy.md |
| 控制面 | control-plane | 引擎外的那个进程（Rust）：接 LLM、做 MCP 适配、管重连，不碰引擎内部 | docs/02-strategy.md |
| 命令行 | agentctl | 控制面的命令行入口（`agentctl connect/stats/replay`），人和脚本都用它 | docs/09-build-and-verify.md |
| 工具名风格 | snake_case | 工具名用小写下划线（`scene.node.create` 用点分层、段内用下划线），MCP 侧也这样 | docs/10-directory-rules.md |
| 全量构建 | full build | 从零编整个引擎（约 12.5 分钟 / -j14）；改 `core/` 头文件时会退化成接近全量 | docs/09-build-and-verify.md |
| 构建目标 | target | `target=editor` / `template_debug` / `template_release`；编辑器功能只在 `editor` 里有 | docs/03-tech-stack.md |
| 开发构建 | dev_build | 带断言和调试信息的构建开关；性能数字必须用非 dev 构建测 | docs/03-tech-stack.md |
| 翻译单元 | translation unit (TU) | 一个 `.cpp` 加它 include 到的头，独立编译成一个 `.obj`；"单 TU 验证"就是只编它、不链接 | docs/09-build-and-verify.md |

---

## 易混术语辨析

**1. 句柄（handle）vs 对象标识（ObjectID）**
`ObjectID` 是引擎自带的、把 slot 索引和校验位打包成 64 位的整数，`get_instance_id()` 直接给。它已经能防"删了再建、地址复用"的误判。句柄是**我们在它之上再加一层租约**：多存了"这是什么时候发给哪个会话的、允不允许写"。所以句柄 ≠ ObjectID，句柄 = ObjectID + 租约 + 权限上下文。给 agent 的返回值里只出现句柄，永远不要让它看到裸 ObjectID——裸 ID 无法回收、无法吊销。

**2. 能力位（capability）vs 层级（tier）vs 只读档（profile）**
三者是三个维度，经常被混成"权限"。**能力位**是"能不能做这类事"（`scene.write`），24 个，可以单独授予；**层级**是"这个工具有多底层"（T1 策展 / T2 反射桥 / T3 脚本），是工具的属性不是会话的属性；**只读档**是"一次会话默认拿到哪些能力位"的预设（read-only 7 个 / editor 16 个 / danger 24 个 / full 全部 / ci 6 个）。一句话：能力位是原子，档是预设组合，层级是工具的危险程度。

**3. 通知（notification）vs 事件（event）**
二者都是"没有请求也有消息"，区别在**方向和归属**。通知是 JSON-RPC 层面的概念（没有 `id` 的消息，服务端不回包），是**协议机制**；事件是业务层面的概念（`scene.changed`、`editor.selection_changed`），是**内容类型**，走订阅制（`agent.subscribe`），而且**事件本身通常以通知的形式发出去**。所以可以有"不是事件的业务通知"，也可以有"不走事件订阅的通道通知"。

**4. 工具（tool）vs 方法（method）**
`method` 是线协议字段，取值只有十来个（`agent.hello`、`tools.call`、`tools.list`…），是**信封上的字**；`tool` 是被 `tools.call` 调用的那个东西（`scene.node.create`），是**信封里装的内容**。写协议扩展时你会加 method，写功能时你会加 tool。把两者混起来最典型的后果：给每个工具都开一个 method，等于自己造了 114 个私有 RPC 方法，schema 和鉴权全部失控。

**5. 撤销事务（undo transaction）vs 撤销栈（undo stack）**
撤销栈是编辑器里那摞已经提交的历史，用户按 Ctrl+Z 一层层退。撤销事务是**我们新建一个 action 的那个过程**：`create_action` 打开、把所有 do/undo 方法塞进去、`commit_action` 关上，才变成栈上的一格。关键差别在失败路径：事务可能**中途失败并回滚**（此时栈上什么都不该留），而栈上的一格永远是已经成功提交的。所以"进 undo"这句话要精确到"提交成功后才进栈"。

**6. 生成的文件（generated artifact）vs 手写代码**
两者的区别不是内容而是**所有权**：生成的文件由脚本从规格产出，人改了下次生成就没了，所以 `errors.gen.h` 顶部写着"不要手改"；手写代码是人负责的，可以随便重构。判断标准：**能不能被一条命令重新生成**。能，就是生成物，任何手改都是 bug；不能，就是源码。中间态（手写包装 `errors.h` 套生成物 `errors.gen.h`）是允许的，但包装层不许自己定义错误码常量，否则两份真相。

**7. 上游（upstream）vs 工作区（workspace）**
`D:\Godot` 是上游源码的镜像（浅克隆、只读、打了 patch），`D:\GodotAgent` 是我们的工作区（模块、控制面、文档、规格）。这条边界不是洁癖：一旦在 `D:\Godot` 里写业务代码，`git pull` 就变成冲突地狱，patch 也无法丢弃重来。所以"改哪里"这个问题的答案永远是工作区，引擎侧唯一的例外是 `engine/patches/` 里登记的 patch。

---

## 附：尚未定成术语的词

下表这些词在文档里**已经出现过，但还没有定成正式术语**（因此没进上面的分组表），列出来是为了避免以后被当成"已有约定"引用。它们要么只有交互描述、没有协议级定义，要么是实现期才会引入的概念。

| 词 | 现在的处境 |
|---|---|
| 命令面板（CommandPalette） | 已在 `docs/14-ux-operations.md` 使用，工具侧对应 `editor_ui.command.list` / `editor_ui.command.run`（`specs/tools/editor_ui.toml`）；术语未定稿 |
| 工具模式 / 模式（mode） | 已在 `docs/14-ux-operations.md` 使用，工具侧对应 `editor_ui.tool_mode.set`；编辑器**没有统一的"模式"概念**，各工作区自己管状态，故不收敛成术语 |
| 停靠面板（dock） | 已在 `docs/14-ux-operations.md` 使用，工具侧对应 `editor_ui.dock.list` / `editor_ui.dock.toggle`；是否要让 agent 控制布局仍未定 |
| gizmo / 吸附 / 缩放 | 已在 `docs/14-ux-operations.md` 使用，工具侧对应 `editor_ui.viewport.gizmo_drag` / `editor_ui.snap.set` / `editor_ui.viewport.zoom`；属 3D 视口交互，术语留给 UX 篇定 |
| 合并模式（merge_mode） | 中文散文里只用"合并"，英文标识符 `merge_mode` 见 `UndoRedo` API |
| 增量构建 | 未作为固定短语出现；文中讲的是"改一个 .cpp 后的耗时"，语义相同 |
| 窄口 / 验证级别 | 未出现；"验证"统一用"阶梯验证 L1–L5" |

**维护规则**：新增术语时先改这张表，再改文档。反过来（先写文档、事后补表）一定会出现同义词，而要清理同义词的成本远高于一开始就定住。