<!--
dir
purpose: 引擎侧：我们写的模块 + 对上游的最小补丁 + 上游源码的挂载点
owner: engine
layer: 4
depends: [specs]
forbidden: [control-plane]
-->
# engine/ — 引擎侧

这一层只做一件事：**把 agent 的能力做进引擎内部**，用最小的侵入面。

## 三个子目录，三种权限

| 目录 | 是什么 | 我们能改吗 |
|---|---|---|
| `modules/agenthost/` | 我们写的 C++ 模块 | ✅ 全部是我们的 |
| `patches/` | 对上游 Godot 的最小补丁 | ✅ 但每加一个都要 ADR |
| `godot/` | 上游源码的挂载点（git submodule 或目录联接） | ❌ **只读** |

`godot/` 在 `.gitignore` 里，不在我们的版本控制内。这样上游更新不会产生
merge 冲突，只有 `patches/` 里的东西需要重放。

## 挂载上游源码（二选一）

```powershell
# 方式 A：git submodule（可复现，推荐给要长期维护的情况）
git submodule add https://github.com/godotengine/godot.git engine/godot
git -C engine/godot checkout 4d0d43b77dd2ffbd7dc867c08bcc3dd9962fd7e7

# 方式 B：目录联接（复用已经克隆好的源码，省 700MB 和一次下载）
cmd /c mklink /J engine\godot <已有的上游源码目录>
```

**两种方式都必须钉死 commit。** 上游 master 每天都在动，我们的 patch 只保证
在记录的那个 commit 上能打上。升级流程见 [../docs/09](../docs/09-build-and-verify.md)。

## 构建入口

在 `engine/godot/` 里执行 SCons。我们的模块会被 `modules/` 的自动发现机制
扫到，**不需要改上游的 `SConstruct`**——这是选择"模块"而不是"打补丁进 core"的
主要理由之一（见 [../adr/0002](../adr/0002-gdextension-vs-module.md)）。

```powershell
cd engine\godot
python -m SCons platform=windows target=editor dev_build=yes -j12
```

## 硬约束

- **C++17，不能 C++20。** 上游 `SConstruct:916` 明确要求 C++17，`:928` 强制 `/std:c++17`。
  模块会被这个 flag 编译，用 `std::format` 之类会直接编不过。
- **不能改 `godot/` 里的任何文件**，除非同时在 `patches/` 里留一个 patch 文件 + ADR。
- **`modules/agenthost/` 之外的模块不要动。** 包括 `modules/jsonrpc`、`modules/websocket`——
  我们只**使用**它们，不修改它们。
- **不新增第三方依赖。** 需要的东西先看 `thirdparty/` 里有没有（已有 doctest、zstd、wslay）。

## 常见任务 → 去哪

| 任务 | 位置 |
|---|---|
| 加一个工具 | `modules/agenthost/tools/builtin/` |
| 改协议编解码 | `modules/agenthost/protocol/` |
| 改 WS 监听 | `modules/agenthost/io/` |
| 改撤销包装 | `modules/agenthost/undo/` |
| 改生命周期挂载 | `modules/agenthost/runtime/` |
| 修上游 bug | `patches/`（并且写 ADR） |

## 验证

```powershell
# 模块能否被 SCons 发现并编译（最快的一级证据）
python -m SCons platform=windows target=editor -j12
# 产物里应包含 agenthost 的 .obj
Get-ChildItem bin\obj -Recurse -Filter "*agenthost*"
```