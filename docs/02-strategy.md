# 02 · 换法：四条路线与选择

"重写"有四种理解。先摆开，再决定。

## 路线对比

| | A. 从零重写引擎 | B. fork 引擎直接改 | **C. workspace + 模块（选定）** | D. GDExtension 外部扩展 |
|---|---|---|---|---|
| 具体做法 | 新语言重写全部 | 在 `D:\Godot` 里到处改 | submodule 钉引擎 + 自有模块 + patch 集 | 不碰引擎，写 `.gdextension` 插件 |
| 首版可用时间 | 5–10 人年 | 2–4 周 | **2–3 周** | 1–2 周 |
| 性能上限 | 未知（要重做渲染） | 最高 | **最高** | 中（179 个函数指针 + Variant 编组） |
| 能否碰编辑器内部 | — | 能 | **能**（模块在引擎内） | **不能**（`EditorNode`/`UndoRedo` 内部不可达） |
| 能否碰 `core/` 内部 | 能 | 能 | **能**（走 patch） | 不能 |
| 上游可跟进 | 无关 | **几乎不能**（diff 全乱） | **能**（冲突面 = 1 模块 + 小 patch 集） | **能**（完全解耦） |
| 撤销/事务集成 | 要重做 | 直接可用 | **直接可用** | 部分可用（要自己桥） |
| 维护负担 | 全量 | 极高 | **低** | 最低 |
| 失败模式 | 永远做不完 | 上游一次大改就废 | patch 冲突（可控） | 碰不到关键 API，功能天花板低 |

### 为什么不是 A
131 万行引擎 + 144 万行第三方，`shader_language.cpp` 单文件 10,859 行，
三个图形后端 + 五个平台层。而 agent 通道占引擎不到 1%。
**投入 100 倍成本换 1% 的需求，不成立。**

### 为什么不是 B
不是"不能"，是"不该"。在 submodule 工作树里到处改，第一次 `git submodule update`
就是地狱：你没有任何机制区分"上游的改动"和"我的改动"。
把改动显式化成 `patches/*.patch` + `SERIES`，成本几乎为零，收益是 rebase 可自动化。

### 为什么不是 D
这是最容易踩的坑，看起来最优雅。三个硬伤：

1. **碰不到编辑器内部**。`EditorUndoRedoManager::create_action` 不在 GDExtension 导出面里
   （导出面是 179 个 C 函数 + `ClassDB` 上的类；编辑器单例的内部方法不在其中）。
   没有 `create_action` 就没有事务化撤销 → 07 的核心保证直接没了。
2. **每次调用有编组成本**。`object_method_bind_call` 要过 `Variant` 数组，
   对"批量创建 1000 个节点"这种操作，编组开销会超过实际工作。
3. **进程边界固定**：GDExtension 是 DLL，加载在引擎进程内，但 ABI 版本绑死；
   我们要同时支持 editor 和 headless 两种构建，扩展要分别编。

**但 D 有一个正当用途**：给第三方（或 agent 自己）写"用户级扩展"。所以架构里保留
GDExtension 作为**第二扩展面**，M7 之后再做。见 [ADR 0002](../adr/0002-gdextension-vs-module.md)。

### 为什么是 C

```
D:\GodotAgent\                      ← 新 workspace，你的新文件夹
├── engine/
│   ├── godot/                      ← git submodule，钉 commit 4d0d43b
│   ├── modules/agenthost/          ← 我们的 C++ 模块（编译进引擎，零 ABI 开销）
│   └── patches/                    ← 少量针对于 core/ 的补丁 + SERIES 清单
├── control-plane/                  ← Rust 侧车（MCP / LLM / 策略）
├── docs/ specs/ tools/             ← 规范与校验
```

关键点：**你的"重写"发生在 `modules/agenthost/` 和 `control-plane/` 里，
而不是在引擎里。** 引擎是"继承的、可升级的依赖"，不是"我改的代码"。

这样你获得：
- 全新目录、全新命名、全新规范（满足"我在新文件夹开始工作"）
- 引擎内部全权限（满足"性能最好"）
- 上游可跟进（满足长期不失控）
- 改动面积可审计：`git diff` 里只有我们的目录 + patch 清单

## 迁移步骤（怎么从现在的 D:\Godot 换过来）

### 第 0 步：把 D:\Godot 变成"上游镜像"
```powershell
cd D:\Godot
git remote -v                 # 确认 origin = godotengine/godot
git fetch origin master --depth 1
git rev-parse HEAD             # 记下 4d0d43b77dd2ffbd7dc867c08bcc3dd9962fd7e7
```

### 第 1 步：在新 workspace 挂 submodule
```powershell
cd D:\GodotAgent
git init
git submodule add https://github.com/godotengine/godot.git engine/godot
cd engine/godot
git checkout 4d0d43b77dd2ffbd7dc867c08bcc3dd9962fd7e7
git config http.proxy http://127.0.0.1:7897    # 仅本仓库；直连 443 会超时
git config https.proxy http://127.0.0.1:7897
git submodule absorbgitdirs
```

> 代理说明：本机系统代理是 `127.0.0.1:7897`（Clash 类），git 不自动继承，
> 必须 repo-local 配置。**不要改全局 git config。**

### 第 2 步：接管本地已有的 686MB
不想重新下载 686MB 的话，直接把 `D:\Godot` 的 `.git` 挂过去：
```powershell
cd D:\GodotAgent
git submodule add D:\Godot engine/godot    # 先加本地路径
cd engine/godot
git remote set-url origin https://github.com/godotengine/godot.git
```
或者更省事：**M0 阶段先不建 submodule，直接让 `engine/godot` 指向 `D:\Godot`**
（用 `mklink /J` 目录联接），等 M2 稳定了再正式收编。

```powershell
# 方案：目录联接（零拷贝，1 秒完成）
cmd /c mklink /J D:\GodotAgent\engine\godot D:\Godot
```

**推荐先用联接起步**，验证整条链路后再决定是否正式 submodule 化。
理由：你现在还不确定模块接口会不会变，过早钉 submodule 只会增加摩擦。

### 第 3 步：模块落位
把 `engine/modules/agenthost/` 放进引擎的 `modules/` 下——两种方式：

```powershell
# 方式一：符号/联接（推荐开发期，改一处两边同步）
cmd /c mklink /J D:\Godot\modules\agenthost D:\GodotAgent\engine\modules\agenthost
```

```python
# 方式二：环境变量挂载（不改引擎树，适合 CI）
# 在 SConstruct 里加 modules 搜索路径：读 DSH_EXTRA_MODULES
```

方式一在开发期更简单：编辑 `D:\GodotAgent\engine\modules\agenthost\foo.cpp`
立刻反映到 `D:\Godot\modules\agenthost\foo.cpp`，编译直接生效。
**M0 采用方式一。** 收编时再换成 `custom.py: module_...` 或 patch。

### 第 4 步：patch 纪律（一旦需要改 core/）
```powershell
cd D:\Godot
git format-patch -1 --stdout <commit> > D:\GodotAgent\engine\patches\0001-xxx.patch
```
`engine/patches/SERIES` 按顺序列文件名，`tools/apply-patches.py` 顺序 `git apply`。
**任何对 `engine/godot/` 的手改都必须落成 patch**，否则校验器报错。

### 第 5 步：上游跟进演练（M7 验收项）
```powershell
cd D:\GodotAgent\engine\godot
git fetch origin master
git checkout -b rebase-test FETCH_HEAD
git -C ..\.. apply-patches --series ..\patches\SERIES
```
目标：冲突 ≤ 3 个文件，处理时间 ≤ 30 分钟。做不到就说明改动面积失控，要回收。

## 一句话总结

> **引擎当依赖，模块当产品。** 你在新文件夹里重写的是"agent 的那一层"，
> 而不是引擎。这样既拿到了引擎内部的全部能力，又不会把自己锁死在一个不可维护的 fork 上。