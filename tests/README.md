<!--
dir
purpose: 测试根：镜像上层结构，不放生产代码
owner: root
layer: 5
depends: [engine, control-plane]
forbidden: []
-->
# tests/ — 测试

## 三层，越往下越贵

| 目录 | 层级 | 跑多久 | 证明什么 |
|---|---|---|---|
| `unit/` | 纯 Python 单测（不启动引擎） | 秒级 | 路径规则、帧编码、schema 生成、JSON 数字类型 |
| `integration/` | 端到端（真起引擎） | 十秒~分钟 | 真能说话、真能改场景、真能撤销 |
| `fixtures/` | 测试用 Godot 项目与场景 | — | 给上面两层提供最小输入 |

## 路径镜像规则（将来加 C++ doctest 时）

C++ doctest 目前**没有**接进构建；`tests/unit/` 现在只收 Python。
将来加 C++ 单测时，目录结构镜像 `engine/modules/agenthost/`：

```
engine/modules/agenthost/handle/handle_table.cpp
tests/unit/handle/test_handle_table.cpp          ← 对应关系一目了然
```

这样"这个文件有没有测试"是看一眼就能回答的问题，不需要搜索。

## 每一层的最小充分证据

| 改动 | 必须补的证据 |
|---|---|
| `protocol/` 编解码 | 单测：正常帧、分片帧、超长帧、非法 UTF-8、深度嵌套 |
| `handle/` 句柄 | 单测：有效/失效/重复释放/ObjectID 回收后重号 |
| `undo/` 逆操作 | 单测：每种工具一条，do→undo→状态等于初始 |
| `tools/builtin/` | 单测（参数校验）+ integration（真改一次场景） |
| `io/` 监听 | integration：真的连上、握手、断开重连 |
| 性能预算 | `benchmarks/`，不是这里 |

## 硬约束

- **不放生产代码。** 需要共享的测试辅助放到 `tests/unit/support/`，且不参与引擎构建。
- **fixtures 要最小。** 一个 `.tscn` 只包含验证该行为必需的节点；
  需要 50 个节点的场景用脚本生成，不要提交一个大文件。
- **integration 必须能独立跑。** 不依赖用户已经打开某个项目；自己拉 fixtures。
- **测试不能要求网络。** 引擎和控制面都在本机拉起。

## 命令

```powershell
# 纯 Python 单测（不启动引擎、不编译）
python tests\unit\run.py

# 端到端
python tests\integration\run_all.py

# 全绿门槛
python tests\integration\run_all.py --strict
```

## 状态

| 目录 | 状态 |
|---|---|
| `unit/` | ✅ 纯 Python 单测 23 条（路径/帧/schema/JSON 数字），`python tests\unit\run.py` 秒级 |
| `integration/` | ✅ 十三套端到端可用：M1/M3/UI/T3/P1/M4/game/runtime/batch/logs/script/P5/onboarding；`run_engine.py` 管起引擎/收尸 |
| `fixtures/` | ✅ 最小 Godot 项目（`project.godot` + `main.tscn`，6 节点三层） |
| C++ doctest | ⬜ 尚未接进构建（`tests=yes` 分支未启用） |

## 先跑不需要引擎的那一半

`integration/test_m1.py` 的断言**一套两用**：真连引擎，或连自带的假服务端。

```powershell
# 不需要引擎、不需要编译：假服务端跑同一套断言 + 负向对照（证明断言真的会红）
python tests\integration\test_m1.py --self-test

# 全绿门槛（含真引擎步骤；引擎需先编好）
python tests\integration\run_all.py --strict
```

`--self-test` 是**无引擎环境下的回归网**：客户端编解码、握手、分片、批量、
契约形状（`tools.list` 三档、`scene.tree.get` 的 `nodes/truncated/root_path`、
错误码、`id` 数字归一化）都能在这里验证，不需要二进制。

## 跑真引擎之前，先确认没有残留进程

引擎被 `.console.exe` 包了一层：`taskkill /PID <包装进程>` **不会**杀掉真正干活的
`godot.windows.editor.x86_64.exe`。残留进程会干两件坏事：

1. 继续占着 4141 —— 下一次测试连到的是**旧二进制**，结论完全错；
2. 锁住 `bin\*.exe` —— 下一次 scons 链接 `拒绝访问`，还被 SCons 掩盖成
   `AttributeError: 'list' object has no attribute 'path'`。

所以 `run_engine.py` 在启动前会：清残留 godot 进程 → 检查端口空闲（被占用就打印占用
PID 并**直接报错退出**，不盲等超时）→ 检查 `bin\*.exe` 没被独占锁。收尸时用
`taskkill /PID <pid> /T /F` 杀整棵树，**轮询到进程真的消失**，再验证端口归还、exe 解锁。

```powershell
# 只做预检，不起引擎（构建前跑这个最安全）
python tests\integration\run_engine.py --check-only

# 只清残留进程
python tests\integration\run_engine.py --cleanup
```

> ⚠️ **构建期间不要跑真引擎测试。** 引擎进程活着就会锁住 `bin\*.exe`，
> 链接必然失败。构建前先 `--cleanup`。