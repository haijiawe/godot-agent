# 0001 — 编辑器简体中文缺失串（zh_Hans.po 追加）

先读 [README.md](README.md) 的三条要求；决策理由与豁免见 [adr/0006](../../adr/0006-zh-hans-translation-patch.md)。

## 为什么必须改上游

编辑器译文在构建期由 `editor/SCsub` 的 `make_translations` 编进
`editor_translations.gen.cpp`，运行时按 locale 查表。模块拿不到这张表，也没有
运行期追加译文的官方接缝；不改 `.po`，这 163 条界面永远显示英文。

## 改了什么

只追加、不修改：`editor/translations/editor/zh_Hans.po` 末尾 +163 条 msgid
（其中 8 条带 msgid_plural），按 msgid 字节序排列，0 删除；基线 `4d0d43b77`。
应用与验证命令在补丁文件头（用 `$GODOT_SRC`，不写盘符）。上游 `zh_Hans.po`
是 Weblate 裁剪版：未翻译条目根本不进文件，所以"grep 不到"就等于"显示英文"。

## 上游修复后怎么撤

1. 以上游新 `zh_Hans.po` 为基线重跑生成脚本（扫描 → 比对 → 生成），已进上游的条目自动消失。
2. 163 条全部进上游后：删 patch 与本文，ADR 0006 的状态改成"被上游取代"。
3. 每次上游更新、每次发版前跑 `python tools/rebase-check.py`，别等发版当天才发现漂移。

## 为什么 637 行不算违反 30 行限制

30 行是给**逻辑补丁**定的（改上游行为才需要读懂代码）。这条是纯数据追加、
无逻辑、可逐条 diff；豁免理由与复核条件见 ADR 0006。
