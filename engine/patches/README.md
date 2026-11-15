<!--
dir
purpose: 对上游 Godot 的最小补丁，一文件一 patch，附打/退/重做流程
owner: engine
layer: 4
depends: []
forbidden: []
-->
# engine/patches/ — 对上游的补丁

**这里应该是空的，或者只有一两个文件。** 一旦超过 5 个 patch，说明选错了方案：
该做的事应该能用模块做完（见 [../../adr/0002](../../adr/0002-gdextension-vs-module.md)）。

## 什么样的改动才配一个 patch

只有满足**全部**条件才允许：

1. 用模块做不到（模块拿不到那个符号，或者必须改上游的私有实现）
2. 不改就不能编译/不能启动/会崩
3. 改动面 ≤ 30 行

不满足就用模块做，或者写 ADR 说明为什么这个约束不成立。

## 命名

```
NNNN-短横线描述.patch      # NNNN 是顺序号，与 ADR 编号一一对应
0001-allow-module-access-editor-undo.patch
```

## 每个 patch 必须带的三个东西

1. **patch 文件本身**（`git format-patch` 产出，可 `git am` 直接应用）
2. **同名的 `.md`**（30 行以内）：为什么必须改上游、改了哪几行、上游修复后怎么撤
3. **一条 ADR**（`adr/NNNN-*.md`）

## 打 / 退 / 重做

```powershell
# 打到上游源码（在 engine/godot 里）
git -C engine/godot apply --check ..\patches\0001-*.patch   # 先检查
git -C engine/godot apply ..\patches\0001-*.patch

# 撤销
git -C engine/godot apply -R ..\patches\0001-*.patch

# 全部重置干净（上游源码不进我们的版本控制，所以可以粗暴）
git -C engine/godot checkout -- .
git -C engine/godot clean -fd
```

## 上游更新后重放

```powershell
git -C engine/godot fetch origin
git -C engine/godot checkout <新 commit>
# 逐个重放；失败的用 3-way 合并
git -C engine/godot apply -3 ..\patches\*.patch
```

**重放失败不是意外，是信号**：说明上游改动了同一片代码。
这时先看上游为什么改，再决定是调整我们的 patch 还是改用模块实现。

## 反模式

- ❌ 把整个上游文件复制过来再改（这就是分叉了，回到 [0001](../../adr/0001-fork-not-rewrite.md) 的问题）
- ❌ 用 sed/正则脚本改上游（不可复查、不可回退）
- ❌ 一个 patch 里混多个不相关的改动
- ❌ patch 没有对应的 ADR