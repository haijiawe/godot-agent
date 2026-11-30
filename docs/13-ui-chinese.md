# 13 · 编辑器界面中文化

> **结论先行**：编辑器自带**满覆盖**的简体中文包，切语言**不需要重新编译**。
> 唯一正确的拼写是 `zh_Hans`——写成 `zh` / `zh_CN` / `zh-Hans` 会**静默失效**（已实测，界面保持英文）。
> 真正的活是两件：把"切完还剩英文"解释清楚（§3），以及给我们自己模块的文案设计一条**不改上游 `.po`** 的入路（§5）。

本文所有 `D:\Godot\...:行号` 都指向本机 Godot 4.8 源码检出（`git rev-parse HEAD` = `4d0d43b`），即仓库里约定的 `engine/godot/`。

## 0. 三分钟结论

| 你关心的问题 | 答案 | 证据 |
|---|---|---|
| 切中文要重新编译引擎吗 | **不要**。官方二进制里已经编进了 zh_Hans | 实测 + `D:\Godot\editor\translations\editor_translations.gen.cpp:138129` |
| 人怎么切 | 编辑器设置 → 界面 → 编辑器 → 本地化 → 编辑器语言 → 选 `[zh_Hans] 中文（简体）` → 重启 | `D:\Godot\editor\settings\editor_settings.cpp:455-463` |
| 脚本/命令行怎么切 | `godot --language zh_Hans` | `D:\Godot\main\main.cpp:521`、`:1495-1503` + 实测 |
| 能写 `zh` 吗（帮助文本这么说） | **不能**。帮助文本是错的，写了不报错但没用 | `D:\Godot\main\main.cpp:521` 原文 "two-letter code" + 实测 |
| 中文包完整吗 | 四个域都是 100%，0 条空译、0 条 fuzzy | §2.3（自己解析 `.po` 统计） |
| 那为什么还有英文 | 331 条 TTR 串上游还没翻（≈5.5%）；另有 6 类**根本不是翻译问题** | §3 |
| 我们模块的文案怎么翻 | 自有 `TranslationDomain` + 构建期嵌入；**别改上游 `.po`** | §5 |

## 1. 怎么切

### 1.1 图形界面：没有拼写风险，推荐

编辑器设置 → **界面 / Interface** → **编辑器 / Editor** → **本地化 / Localization** → **编辑器语言 / Editor Language**，下拉里选 `[zh_Hans] 中文（简体）`，重启。

下拉项不是手写列表，而是构建期嵌进去的语言表生成的：`editor_settings.cpp:455-463` 用 `get_editor_locales()` 拼成 `;zh_Hans/[zh_Hans] 中文（简体）` 形式的 `PROPERTY_HINT_ENUM`。

| 事实 | 位置 |
|---|---|
| 设置键 | `interface/editor/localization/editor_language`（默认 `auto`） |
| 旧键自动迁移 | `editor_settings.cpp:1323`（`interface/editor/editor_language` → 新键） |
| 标记为"改了要重启" | `editor_settings.cpp:463` 的 `PROPERTY_USAGE_RESTART_IF_CHANGED` |
| 选项来源 | `D:\Godot\editor\translations\editor_translation.cpp:42-51`（`get_editor_locales()`） |

**走 GUI 就永远不会拼错**，因为选项值就是 `zh_Hans` 本身。命令行才需要记住拼写。

### 1.2 命令行：拼错不会报错，只会保持英文

实测（官方 `Godot_v4.8-beta1_win64.exe`，看项目管理器窗口标题）：

| 命令 | 窗口标题 | 结论 |
|---|---|---|
| `--language zh_Hans` | `Godot Engine - 项目管理器` | ✅ 生效 |
| `--language zh` | `Godot Engine - Project Manager` | ❌ 静默失效 |
| `--language zh_CN` | `Godot Engine - Project Manager` | ❌ 静默失效 |
| `--language zh-Hans` | `Godot Engine - Project Manager` | ❌ 静默失效 |

**为什么 `zh` 不行**（代码级原因）：

`editor_translation.cpp:53-76` 的 `_load()` 只做字符串精确匹配：

```cpp
String full_locale = p_locale;                                  // :59
String base_locale = p_locale.get_slicec('@', 0).split("_")[0]; // :60
...
if (etl->lang == full_locale || etl->lang == base_locale) {      // :62
```

表里 `_editor_translations[]` 的 `lang` 取值只有 `zh_Hans` 与 `zh_Hant`（`editor_translations.gen.cpp:138129-138130`），于是：

| 传入 | `full_locale` | `base_locale`（`get_slicec('@',0).split("_")[0]`） | 是否命中 |
|---|---|---|---|
| `zh_Hans` | `zh_Hans` | `zh` | ✅ 命中 `zh_Hans` |
| `zh_Hant` | `zh_Hant` | `zh` | ✅ 命中 `zh_Hant` |
| `zh` | `zh` | `zh` | ❌ 两个都不是 |
| `zh_CN` | `zh_CN` | `zh` | ❌ 两个都不是 |
| `zh-Hans` | `zh-Hans` | `zh-Hans` | ❌ 两个都不是 |

`base_locale` 的用处只是让 `en_US`、`pt_BR@x` 这类带国家/变体的写法回落到 `en`、`pt_BR`——它**不会**把 `zh_CN` 映射到 `zh_Hans`；脚本映射只发生在自动探测那套 `compare_locales` 里（§1.4），不在这条加载路径上。

**注意这里没有走 `compare_locales` 打分**——打分逻辑只用在自动探测（§1.4）和 `TranslationDomain` 翻译时（`translation_domain.cpp:352-358`）。所以"看起来像中文的写法"一律不认。

命令行参数本身很朴素：`main.cpp:1495-1503` 只是把下一个 token 存进 `locale`，`main.cpp:765-767` 与 `:3732-3735` 再 `translation_server->set_locale(locale)`。**没有任何校验、没有模糊匹配**，所以拼错不会报错。

不落盘：`--language` 只在初次 setup 时覆盖 `get_language()` 的结果（`editor_settings.cpp:1517-1522`），不写回编辑器设置文件。

### 1.3 为什么改完要重启

设置项标了 `PROPERTY_USAGE_RESTART_IF_CHANGED`，但代码其实是**会**重载翻译的：`editor_settings.cpp:2415-2417` 检测到该组设置变化就调 `setup_language(false)`。问题在于**已建好的控件文案不会重刷**——`TTR()` 是取值时翻译，不是订阅式。所以界面上会出现"一半新语言一半旧语言"。**结论：一律重启，不要相信热切换。**

### 1.4 `auto` 是怎么选到 `zh_Hans` 的

`editor_settings.cpp:2071-2111` `get_language()`：设置不是 `auto` 就直接返回；是 `auto` 则拿 `OS::get_preferred_locales()` 逐个用 `compare_locales` 打分选最高分。

`zh_CN` 之所以落到 `zh_Hans` 而不是 `zh_Hant`，靠的是 `D:\Godot\core\string\locales.h:72-73` 的这张表：

```cpp
{ "zh", "Hans", "CN", "CN,SG" },
{ "zh", "Hant", "TW", "HK,MO,TW" },
```

`zh_CN` 补出 `script=Hans`，于是 `compare_locales("zh_CN","zh_Hans")` = 6 > 对 `zh_Hant` 的 4。繁体用户（`zh_TW`/`zh_HK`）自动落 `zh_Hant`，是**另一套**翻译，不是同一份。

## 2. 中文包是怎么进二进制的

### 2.1 四个域，四份数据

| 域（`TranslationDomain`） | 源文件目录 | zh_Hans 条数 | zh_Hans 字节 | 谁在用 |
|---|---|---|---|---|
| `editor` | `D:\Godot\editor\translations\editor\`（43 个 locale） | 6255 | 572,175 | 编辑器界面所有 `TTR()` |
| `extractable` | `D:\Godot\editor\translations\extractable\`（31 个） | 73 | 5,367 | 编辑器里出现、但导出项目也会遇到的可提取串 |
| `property` | `D:\Godot\editor\translations\properties\`（30 个） | 4299 | 214,441 | Inspector 属性名的显示名 |
| `doc` | `D:\Godot\doc\translations\`（15 个） | 23547 | 9,410,284 | 类参考正文（编辑器帮助面板） |

注意 `editor` 与 `extractable` **装进同一个域**：`editor_translation.cpp:83-84` 连调两次 `_load(editor_domain, ...)`；`property` 单独一个域（`:86-88`）；`doc` 单独（`:91-95`）。查询时 `get_editor_domain()` 是 `TOOLS_ENABLED` 才有的访问器（`translation_server.h:104-108`）。

### 2.2 构建期链路（三步）

| 步 | 做啥 | 位置 |
|---|---|---|
| 1 | 声明"哪些 `.po` 编进哪个数组" | `D:\Godot\editor\SCsub:59-64`（`translation_targets`） |
| 2 | 用 `env.CommandNoCache` + `env.Run(make_translations)` 生成 `.gen.cpp/.h` | `D:\Godot\editor\SCsub:65-71` |
| 3 | 把生成的 `.gen.cpp` 加进 `env.editor_sources`（所以编译进二进制） | `D:\Godot\editor\SCsub:73-75` |

生成器本体：`D:\Godot\editor\editor_builders.py:67-110`。要点：

- **不做完成率过滤**——目录里每个 `.po` 都原样嵌入（`:78-87`）；
- 按文件名排序（`:71`），保证产物可复现；
- 每个 `.po` 用 **zstd** 压一遍（`:90`），生成 `_editor_translations[]` 表（`lang`/`offset`/`size`）与 `_editor_translation_compressed[]` 大数组（`:95-110`）。

**完成率门槛不在生成器里，而在"哪些 `.po` 被提交进仓库"**：`editor/SCsub:53-57` 的注释原文——

> we only include translations with a high enough completion ratio (20% for the editor UI, 10% for the class reference). Generated with `make include-list` for each resource.

旁证（自己数出来的）：editor 域最小的 `ro.po` 1473 条 = 最大条目数的 23.5%（> 20%）；doc 域最小的 `de.po` 2519 条 = 10.7%（> 10%）。没有低于门槛的 `.po` 存在于仓库里。

### 2.3 运行时：解压 → 解析 PO → 塞进域

`editor_translation.cpp:53-76`：

1. `Compression::decompress(..., Compression::MODE_ZSTD)`（`:56`）；
2. 按 locale 精确匹配找条目（`:59-62`，见 §1.2）；
3. `FileAccessMemory::open_custom()` 指向该条目的字节区间（`:65-67`）；
4. `TranslationLoaderPO::load_translation(fa)`（`:69`）——PO 解析器，`D:\Godot\core\io\translation_loader_po.h:40`；
5. `tr->set_locale(etl->lang)` + `domain->add_translation(tr)`（`:71-72`）。

有一个容易忽略的坑：`translation_loader_po.cpp:260-266` 遇到注释行含 `fuzzy` 就把下一条**跳过**。zh_Hans 四个文件实测 **0 条 fuzzy**，所以没有"文件里有、界面不显示"的静默丢失。

### 2.4 覆盖率实测（结论：满覆盖）

用两个独立写法解析 `.po`（自己写的脚本，放 `%TEMP%`，不入仓库），结果一致：

| 域 | 条目数 | 空 `msgstr` | `fuzzy` | 译文里无 CJK 的条数（正常：专名/`OK`/`3D`） |
|---|---|---|---|---|
| `editor` | 6255 | 0 | 0 | 80 |
| `extractable` | 73 | 0 | 0 | 0 |
| `property` | 4299 | 0 | 0 | 113 |
| `doc` | 23547 | 0 | 0 | 11 |

**另一个反直觉事实：上游的 `.po` 是"裁剪过的"**——未翻译的条目根本不写进文件，所以各 locale 的条目数不同。zh_Hans 的条目数在四个域里都等于该域**最大值**（editor 还与 `cs/de/es/ga/ko/pl/pt_BR/ru/sv/uk/zh_Hant` 并列最大）。

**运维含义**：想确认某个串"有没有被翻译"，在 `zh_Hans.po` 里 `grep` **找不到**就是没翻译，不存在"空着等填"的状态。

### 2.5 想自己确认"这个二进制里到底有没有中文"

| 方法 | 命令 | 判据 |
|---|---|---|
| 看生成表（最直接） | `Select-String D:\Godot\editor\translations\editor_translations.gen.cpp -Pattern zh_Hans` | 命中 `{ "zh_Hans", 572175, 19938646 }`（实测在 `:138129`） |
| 跑起来看标题（最快） | `godot --language zh_Hans` | 项目管理器标题是中文 |
| 数字符串（最弱） | 在 exe 里搜 UTF-8 `zh_Hans` | 命中不代表可用（ICU 数据里也有），只能当辅助 |

⚠️ **不要用 `--doctool` 验证翻译有没有加载**。实测 `--headless --language zh_Hans --doctool <空目录>` 生成的 1109 个 XML 全部 description 为空、CJK 字符数 0——那是 `--doctool` 需要目标目录里已有 XML 才能合并，跟翻译无关。这条实验作废，别当证据用。

## 3. 切了还是英文：七个真实来源

按"你看到的症状"分诊：

| # | 症状 | 根因 | 证据 | 你该做什么 |
|---|---|---|---|---|
| 1 | 个别菜单项/按钮/提示仍是英文 | 上游翻译**滞后**：代码里已 `TTR()`，但 `zh_Hans.po` 里还没这条 | 实测 331 条（≈5.5%），样例见 §3.1 | grep 确认 → 补 `.po` 提上游（§3.2） |
| 2 | 类名、枚举项、方法名、信号名 | 这些**是标识符**，按设计不翻译 | `TTRC()` 宏就是恒等 `#define TTRC(m_value) (m_value)`（`D:\Godot\core\string\ustring.h:768`） | 不处理；要中文说明写在文档里 |
| 3 | Inspector 里个别属性名英文 | **域归属**：这条串在 `property` 域，你却在 `editor` 域里找 | `editor_property_name_processor.cpp:123,133` 走 `get_property_domain()` | 换域交叉检查（§3.2） |
| 4 | 第三方插件（addons）的界面 | 插件自己的字符串不在引擎 `.po` 里 | 结构性事实：`make include-list` 只收本仓库的 `TTR` 调用点 | 让插件自带翻译，或接受 |
| 5 | 导出的游戏界面英文 | 游戏走 `main` 域 + 项目自带的 `.translation`，与编辑器语言**无关** | `translation_server.h:103`（main 域）、`:170`（`load_project_translations`） | 在项目设置里配 `internationalization/locale/translations` |
| 6 | 文件对话框英文 | **只有**开了"用系统对话框"才会 | `editor_settings.cpp:529`：`interface/editor/appearance/use_native_file_dialogs` 默认 **false** | 默认就是引擎自绘（可翻译）；开了就跟随 Windows 语言 |
| 7 | 类参考正文英文 | 走 `doc` 域，只有 15 个 locale 有翻译，且需 XML 已翻译 | `editor_translation.cpp:91-95`、`DTR()`（`ustring.cpp:5757-5766`） | 界面本身的中文化不受影响 |

补充两条易踩的：

- **数字格式**：中文用千分位/小数点的习惯与英文不同，直接 `String::num()` 拼进界面会"看着对、其实不对"。编辑器自己的做法是 `TranslationServer::format_number()`（`D:\Godot\core\string\translation_server.cpp:257-278`），用例 `editor/debugger/editor_visual_profiler.cpp:136-138`、`editor/gui/editor_spin_slider.cpp:74-76`。
- **占位符**：`%s` / `%d` 必须留在译文里，且 `TTR("...%s...")` 的 msgid 是**逐字节**精确匹配（PO 的 msgid 就是源码字符串）。所以源码里不许用字符串拼接造 msgid。

### 3.1 那 331 条长什么样

全仓 `TTR`/`TTRC`/`TTRN` 调用点 8566 处、去重后 6031 条 msgid，其中 331 条不在 `editor/translations/editor/zh_Hans.po` 里。样例（都是"看得见的英文"）：

| 串 | 位置 |
|---|---|
| `Play Scene` | `D:\Godot\editor\docks\filesystem_dock.cpp:3519` |
| `New Resource` | `D:\Godot\editor\docks\inspector_dock.cpp:810` |
| `Clear Project Cache...` | `D:\Godot\editor\editor_node.cpp:9202` |
| `Setup Android SDK?` | `D:\Godot\editor\export\android_sdk_manager.cpp:187` |
| `Important:` | `D:\Godot\editor\doc\editor_help.cpp:2872` |
| `Play/Travel to %s.` | `D:\Godot\editor\animation\animation_state_machine_editor.cpp:806` |

⚠️ **331 不是"滞后"的精确数字**：其中一部分其实属于 `property` 或 `extractable` 域（例如 `Thumbnail Size` 在 `properties/bg.po` 里）。真实滞后串少于此数。所以流程必须是"`editor` 域找不到 → 再查另外三个域 → 都没有才算滞后"。

### 3.2 怎么定位一条英文串

```powershell
# 1) 在 editor 域里找（找不到 ≠ 没翻译，可能是别的域）
Select-String -Path D:\Godot\editor\translations\editor\zh_Hans.po -Pattern 'Clear Project Cache' -SimpleMatch
# 2) 没有就换域
Select-String -Path D:\Godot\editor\translations\properties\zh_Hans.po -Pattern 'Thumbnail Size' -SimpleMatch
Select-String -Path D:\Godot\editor\translations\extractable\zh_Hans.po -Pattern 'Thumbnail Size' -SimpleMatch
# 3) 都没有 → 是滞后串，去源码里确认它是 TTR 还是 TTRC（TTRC 是标识符，不该翻）
Select-String -Path D:\Godot\editor -Pattern 'Clear Project Cache' -Recurse | Select-Object Path,LineNumber
```

## 4. agenthost 的文案铁律

前提：`engine/modules/agenthost/` 是 layer 2 模块，`README.md:7` 明写 `forbidden: [core, scene, servers, editor]`、`README.md:63` 明写"❌ `#include` 任何 `editor/` 头文件（除 `undo/`）"。所以**上游那套"TTR + editor 域"不能直接照搬**。

| # | 铁律 | 怎么做 | 依据 / 后果 |
|---|---|---|---|
| 1 | 所有用户可见字符串必须过翻译函数，不许裸字面量进 UI/错误信息 | 加 `AHTR("...")` 包装 | 否则永远不可能被翻译 |
| 2 | **不要用 `TTR()`** | 用自建的 `AHTR()`（走自有域） | `TTR` 只在 `#ifdef TOOLS_ENABLED` 里声明（`ustring.h:760-766`）、定义也在同一守卫内（`ustring.cpp:5707-5788`）→ **template 构建根本不存在这个符号**，模块用了必然链接失败 |
| 3 | 首版直接写中文也要包 `AHTR()` | 中文当"译文"，英文当 msgid | 现在不包，将来要改 200 处；包了只是换一份 `.po` |
| 4 | msgid 不许拼接、不许运行期生成 | `vformat(AHTR("Open %s failed"), path)` | PO 的 msgid 是逐字节匹配的字面量 |
| 5 | 有数量概念的用复数接口 | `AHTRN("%d tool", "%d tools", n)` | 中文无复数，但英文/俄语需要；一旦只写单数，将来补不回来 |
| 6 | 数字/百分比用 `format_number` | `TranslationServer::format_number(String::num(v, 2), lang)` | `translation_server.cpp:257-278` |
| 7 | 错误信息 = **稳定错误码** + 可翻译文案 | 错误码走 `specs/protocol.toml`，文案走 `AHTR` | AGENTS.md 规则 5（错误码字面量只许出现在生成代码里）；agent 消费者认码不认文案 |
| 8 | 术语以 `docs/12-glossary.md` 为准 | 同一英文词全项目同一中文名 | 该文件尚在编写中；在它落盘前，新术语先登记再使用 |
| 9 | 日志（`print_verbose`/`ERR_PRINT`）不进翻译 | 保持英文 | 面向开发者，翻译只会让 grep 失效 |
| 10 | 面向**导出项目运行时**的文案用 `RTR()`，不用 `AHTR()` | `RTR` 在所有构建里都有（`ustring.h:784`） | 游戏内容归 `main` 域 + 项目自带翻译，不归模块 |

`AHTR` 的实现骨架（放 `engine/modules/agenthost/i18n/`，见 §5.3）：

```cpp
// i18n/agenthost_i18n.h
#pragma once
#include "core/string/ustring.h"

// AHTR = "AgentHost TRanslate"。
// 故意做成宏：将来 POT 提取器只认调用点字面量，宏能让 msgid 留在源码里。
String AHTR(const String &p_text, const String &p_context = "");
String AHTRN(const String &p_text, const String &p_text_plural, int p_n, const String &p_context = "");

#define AHTR(m_text) AHTR(m_text)                 // 允许 AHTR("x") 写成普通调用
#define AHTRC(m_value) (m_value)                  // 标识符专用：恒等，进不了 .po，也就不会被错翻
```

```cpp
// i18n/agenthost_i18n.cpp
#include "agenthost_i18n.h"
#include "core/string/translation_server.h"

static Ref<TranslationDomain> _domain() {
	// 空名会落到 main 域，所以域名必须写死且带前缀，避免和项目自定义域撞名。
	return TranslationServer::get_singleton()->get_or_add_domain(StringName("agenthost"));
}

String AHTR(const String &p_text, const String &p_context) {
	if (!TranslationServer::get_singleton()) {
		return p_text;
	}
	return _domain()->translate(p_text, p_context);
}
```

## 5. 模块自带译文怎么接（不改上游 `.po`）

### 5.1 先否掉一个显然的想法：往 editor 域里塞

看起来很自然：`get_editor_domain()->add_translation(我们自己造的 Translation)`。**它会丢**。因为每次切语言，上游都会先把域清空：

| 位置 | 动作 |
|---|---|
| `editor_translation.cpp:82` | `domain->clear()`（editor 域，在加载新语言前） |
| `editor_translation.cpp:87` | `domain->clear()`（property 域） |
| `editor_translation.cpp:93` | `domain->clear()`（doc 域） |
| `editor_settings.cpp:1527-1529` | 切到 `en` 时把三个域全 `clear()` |

`TranslationDomain::clear()` 就是清 `HashSet<Ref<Translation>> translations`（`translation_domain.h:55, 86`）。所以只要用户动一次语言设置，我们塞进去的东西就没了——而且**不会有人报错**，只是界面回到英文。

**结论：必须用自有域。**

### 5.2 三个方案

| 方案 | 做法 | 优点 | 代价 | 建议 |
|---|---|---|---|---|
| **A 自有域 + 构建期嵌入** | `get_or_add_domain("agenthost")`，把 `.po` 在构建期转成 `.gen.cpp` 编进二进制 | 不动上游文件；单文件分发；随编辑器语言自动切 | 多一个 builder 脚本；新增一个目录要在 `specs/layout.toml` 登记 | ✅ **推荐** |
| B 改上游 `.po`（用 patch） | 把我们的串加进 `editor/translations/editor/zh_Hans.po` | 零代码 | 违反 AGENTS.md 规则 1（改上游要走 `engine/patches/`）；每次上游更新 `zh_Hans.po` 都冲突；我们的串会跟着上游翻译审核流程走 | ❌ 只在"这串本来就该上游翻译"时用 patch |
| C 运行时读 `.translation` 文件 | 把 `agenthost.zh_Hans.translation` 放 `res://` 或跟随二进制，`TranslationServer::load_project_translations()` 加载 | 不用编译期脚本 | **多一个外部文件**，而我们的交付形态是"一个 exe"；路径解析在不同平台/不同工作目录下会翻车 | ❌ |

方案 A 的关键可行性依据：

| 事实 | 位置 |
|---|---|
| `get_or_add_domain()` **不在** `TOOLS_ENABLED` 守卫内 → template 构建也能用 | `D:\Godot\core\string\translation_server.h:163`（对比 `:104-108` 的 editor/property/doc 访问器在守卫内） |
| 空名会落到 main 域，所以域名必须非空且有前缀 | `translation_server.cpp:573-587` |
| 内建域名是 `godot.editor` / `godot.properties` / `godot.documentation` | `translation_server.cpp:781-783`（我们**复用**这个前缀就等着被上游 `clear()`，所以自己的域叫 `agenthost`） |
| `TranslationDomain::add_translation()` / `translate()` 是公开 API | `translation_domain.h:84, 93-94` |
| `Translation::add_message()` 可以纯代码构造（不需要 PO 解析器） | `translation.h:84`（`add_message(src, xlated, ctx)`） |
| 域名解析用 `locale_override`，为空则用 `TranslationServer::get_locale()` | `translation_domain.cpp:352-358` |
| 模块 SCsub 里能用 `env.CommandNoCache` 与 `env.Run` | `D:\Godot\SConstruct:134-135` 把它们挂在 env 类上；`methods.py:600-609` 是定义 |

**第 5 条是方案 A 最省事的地方**：因为 `translate()` 是在**查询时**才去比对当前 locale（不是加载时绑定），所以启动时把**所有** locale 的 `Translation` 一次性加进域即可，**切语言不需要重载、也不需要监听任何信号**。

### 5.3 方案 A 落地步骤

| 步 | 做什么 | 产物 |
|---|---|---|
| 1 | 建目录 `engine/modules/agenthost/i18n/` | 需要三件套，见下 |
| 2 | 写提取/转换脚本（PO → C++） | `i18n/build_i18n.py` |
| 3 | SCsub 里加一行 builder + 一行 `add_source_files` | `engine/modules/agenthost/SCsub` |
| 4 | 写 `AHTR`/`AHTRN` 与"把所有 locale 加进域"的初始化 | `i18n/agenthost_i18n.{h,cpp}` |
| 5 | 在 `register_types.cpp` 里调一次初始化（引擎起来时） | 幂等，可重复调用 |
| 6 | 把我们自己的串做成 `i18n/po/zh_Hans.po`（和英文源串） | 一份 `.po` 起步即可 |

**第 1 步不是随便 `mkdir`**：本仓库每个目录都要在 `specs/layout.toml` 登记，且目录里要有带机器可读头部块的 `README.md`，否则 `python tools/check-layout.py` 直接 **error**：

| 检查 | 位置 | 不做的后果 |
|---|---|---|
| 目录未登记 → error | `tools/check-layout.py:191-195` | 校验失败 |
| 缺 `<!-- dir ... -->` 头部块 → error | `tools/check-layout.py:222-233` | 校验失败 |
| 头部块与 `layout.toml` 的 `purpose/owner/layer/depends/forbidden` 不一致 → error | `tools/check-layout.py:349-377` | 校验失败 |
| 单文件 > 1500 行 → warn | `tools/check-layout.py:262-267` | CI `--strict` 会拦 |
| **绝对路径**：`engine/` 在检查范围内 | `specs/layout.toml:41` | 写入 `D:\...` 就 error（docs/ 不在范围内，本文允许写） |

`i18n` 条目的字段形状照抄 `metrics` 那条（`specs/layout.toml:135-144`）即可：

```toml
[[dir]]
path        = "engine/modules/agenthost/i18n"
purpose     = "模块自带译文的源串与构建期嵌入：AHTR 走的自有 TranslationDomain"
owner       = "engine"
layer       = 1
depends     = []
forbidden   = ["tools", "dispatch", "undo", "editor"]
file_types  = [".cpp", ".h", ".py", ".po", ".md"]
max_files   = 12
status      = "planned"
```

> ⚠️ **一个需要人拍板的点**：`agenthost` 根条目写的 `forbidden` 里含 `core`（`specs/layout.toml:156`），但 `AHTR` 必然要用 `core/string/translation_server.h`。目前 `check-layout.py` 只检查 `agenthost/<子目录>/` 之间的 include（`:401-425`），不检查对 `core/` 的依赖，所以不会报错；但**规则文本与实现有缝**。落地时请把它显式化（改 `forbidden` 语义，或写一条 ADR 说明"core 指'不许改、不许依赖内部实现'，公开 API 可用"）。本文不改 `specs/`。

SCsub 增量（放到 `engine/modules/agenthost/SCsub` 里现有三行 `add_source_files` 之后，风格一致——该文件刻意逐行列出，见 `:10-21`）：

```python
# i18n：把我们自己的 .po 在构建期转成 C++，编进二进制（不产生外部数据文件）
i18n_gen = ["#engine/modules/agenthost/i18n/agenthost_i18n.gen.cpp"]
env_agenthost.CommandNoCache(
	i18n_gen,
	Glob("#engine/modules/agenthost/i18n/po/*.po"),
	env_agenthost.Run(make_i18n_sources),
)
env_agenthost.add_source_files(env.modules_sources, "i18n/*.cpp")
env_agenthost.add_source_files(env.modules_sources, i18n_gen)  # 生成文件必须显式传，不能 glob
```

⚠️ **两个必须知道的构建坑**（都在上游代码里写明了）：

| 坑 | 依据 | 症状 |
|---|---|---|
| `.gen.cpp` **不能靠 glob 加**——`add_source_files` 会**主动排除** glob 到的 `.gen.cpp` | `D:\Godot\methods.py:37-42`（注释原文："Exclude .gen.cpp files from globbing, to avoid including obsolete ones. They should instead be added manually."） | 编译静默跳过生成文件 → `AHTR` 链接失败，或改了 `.po` 没反应 |
| 生成文件的 target 要用 `#` 前缀的仓库相对路径，且与 `CommandNoCache` 里**完全同一串** | 上游同款写法：`editor/SCsub:59-64` 定义、`:73-75` 用 `.keys()` 原样传入 | SCons 报"找不到源文件" |

转换脚本可以做得比上游简单得多——**不需要 zstd，也不需要运行时 PO 解析器**，直接生成 `add_message()` 调用。上游之所以要压缩+解析，是因为它要塞 40 多个 locale、9 MB 的 `doc` 域；我们几十条串，直接编成数组更省事、更好调试：

```python
# i18n/build_i18n.py — 极简 PO → C++（几十条串的量级够用）
def make_i18n_sources(target, source, env):
	# 输出形如：
	#   Ref<Translation> tr; tr.instantiate(); tr->set_locale("zh_Hans");
	#   tr->add_message("Open %s failed", "打开 %s 失败");
	#   TranslationServer::get_singleton()->get_or_add_domain("agenthost")->add_translation(tr);
	...
open(target[0].abspath, "w", encoding="utf-8").write(out)
```

初始化（`register_types.cpp` 里调一次，**在编辑器语言加载之后**调用也行——因为查询期才比对 locale）：

```cpp
#include "modules/agenthost/i18n/agenthost_i18n.h"

void agenthost_i18n_setup() {
	TranslationServer *ts = TranslationServer::get_singleton();
	if (!ts) {
		return;
	}
	Ref<TranslationDomain> domain = ts->get_or_add_domain(StringName("agenthost"));
	domain->clear(); // 幂等：初始化只跑一次，重复调用也不叠加
	// 由生成文件提供：把所有 locale 的 Translation 加进来
	_agenthost_register_translations(domain);
}
```

### 5.4 体积与分发

| 项 | 量级 | 说明 |
|---|---|---|
| 一条译文 | 20–60 字节（C++ 源码里的 UTF-8 + 引号） | 中文 UTF-8 每字 3 字节 |
| 100 条串 + 2 个 locale | ≈ 15–25 KB 源码，编进 exe 后几 KB | 与 9.4 MB 的 `doc` 域相比可忽略 |
| 新增外部文件 | **0** | 这就是不选方案 C 的主因：交付形态是"一个 exe" |
| 新增第三方依赖 | **0** | AGENTS.md 规则 7；本方案只用引擎自带 `Translation`/`TranslationDomain` |

## 6. 验收清单

| # | 验什么 | 命令 / 操作 | 通过标准 |
|---|---|---|---|
| 1 | 二进制里有中文包 | `godot --language zh_Hans` | 项目管理器标题显示中文 |
| 2 | 设置项拼写对 | GUI 打开设置，搜 `language` | 选项显示 `[zh_Hans] 中文（简体）` |
| 3 | 界面主体已中文化 | 打开 3–5 个常用面板（文件系统、Inspector、输出、设置） | 菜单/分组名/按钮为中文 |
| 4 | 残留英文可归因 | 截图 + §3 分诊表 | 每条能落到 7 类中的一类，说不出类别就是 bug |
| 5 | 残留是滞后串 | §3.2 的三步 grep | 四个域都查过才判定"滞后" |
| 6 | 我们模块的串生效 | 改 `i18n/po/zh_Hans.po` 的一条译文 → 重编 → 重启编辑器 | 界面跟着变（不变=域没接上或串没包 `AHTR`） |
| 7 | 切语言不残留 | 中文 → 英文 → 中文，每次**重启** | 每轮都干净；若第二轮丢译文 → 又回到 §5.1 的 `clear()` 陷阱 |
| 8 | 目录规则没破 | `python tools/check-layout.py` | `0 error`（新增 `i18n/` 后重跑） |
| 9 | 没引入英文硬编码 | 附录 A 脚本 | 新增文件里没有裸字面量进 UI |

## 附录 A · 缺串扫描脚本（骨架）

用途：判断"某条英文到底是不是滞后串"。**落盘到 `tools/` 前必须把绝对路径改成相对路径**（`specs/layout.toml:41` 把 `tools/` 列入绝对路径检查，规则见 `check-layout.py:272-291`）。

```python
# 扫描 TTR/TTRC/TTRN 调用点，找出 editorial 域里没有的 msgid
import re, pathlib

ROOT = pathlib.Path(r"D:\Godot")            # 落盘到 tools/ 时改成相对路径
PO_FILES = [ROOT / p for p in (
    "editor/translations/editor/zh_Hans.po",
    "editor/translations/properties/zh_Hans.po",
    "editor/translations/extractable/zh_Hans.po",
)]

CALL = re.compile(r'\b(TTR|TTRN|TTRC)\(\s*"((?:[^"\\]|\\.)*)"')
MSGID = re.compile(r'^msgid\s+"((?:[^"\\]|\\.)*)"', re.M)

known = set()
for po in PO_FILES:
    known |= set(MSGID.findall(po.read_text(encoding="utf-8", errors="replace")))

missing = {}
for path in ROOT.glob("editor/**/*.cpp"):
    text = path.read_text(encoding="utf-8", errors="replace")
    for m in CALL.finditer(text):
        s = m.group(2)
        if len(s) > 1 and s not in known:
            missing.setdefault(s, path.relative_to(ROOT).as_posix())

print(f"missing: {len(missing)}")
for s, where in sorted(missing.items()):
    print(f"  {s!r}  <- {where}")
```

已知基线：全仓 8566 个调用点 / 6031 条去重 msgid，其中 331 条不在三个 UI 域的 `zh_Hans.po` 里（含域归属误判，见 §3.1）。

## 附录 B · 本文的核实边界

| 已实测 | 未实测 / 需注意 |
|---|---|
| 4 种 `--language` 写法的真实效果（看窗口标题） | macOS / Linux 上的同一行为（理论上同代码路径） |
| 四个 `.po` 的条目数、空译数、fuzzy 数（两种写法交叉验证） | 上游 4.7.x 与 4.8 的中文包是否有差异 |
| `.gen.cpp` 里确有 `zh_Hans` 条目（`editor_translations.gen.cpp:138129`） | 官方发布二进制是否与 master 的 `.po` 逐字一致（版本可能不同步） |
| `fuzzy` 会被跳过（`translation_loader_po.cpp:260-266`） | `fuzzy` 在真实上游工作流里的出现频率（当前 zh_Hans 为 0） |
| 切语言会 `clear()` 三个内建域（`editor_translation.cpp:82,87,93`、`editor_settings.cpp:1527-1529`） | 方案 A 的 builder 尚未在本仓库落地（本文只给设计，未写代码） |
| `get_or_add_domain` 不在 `TOOLS_ENABLED` 守卫内（`translation_server.h:163`） | — |
| SCsub 里可用 `env.CommandNoCache`/`env.Run`（`SConstruct:134-135`） | 我们模块的 `env_agenthost` 是 `env_modules.Clone()`，类属性继承可用；生成文件**必须显式**传给 `add_source_files`（`methods.py:37-42` 会排除 glob 到的 `.gen.cpp`） |