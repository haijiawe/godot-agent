/**************************************************************************/
/*  tool_executor.cpp                                                     */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

// ToolExecutor (C2): tool list building/search, tool dispatch, parallel read-only batch, append results, write revert/keep.
// C2 split from llm_agent.cpp: method definitions for LlmAgent live in sibling
// translation units; llm_agent.h remains the single class declaration.
#include "agent_host.h"
#include "goal/goal_model.h"
#include "llm/core_tools.inc"
#include "llm/llm_cache.h"
#include "llm/llm_providers.h"
#include "llm/message_content_util.h"
#include "llm_agent.h"
#include "project/acceptance.h"
#include "visual/execution_presentation.h"

#include "core/agent_metrics.h"
#include "core/agent_prompt.h"
#include "core/core_bind.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "core/math/math_funcs.h"
#include "core/object/callable_mp.h"
#include "core/object/worker_thread_pool.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/templates/hash_set.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_undo_redo_manager.h"
#endif

namespace agent {

static const char *kSystemPromptZh =
		"你正在 Godot 编辑器内通过工具工作。改已有文件前先检查；新建文件可以直接写。工具参数用 JSON，写完必须回读状态；没有证据不要声称成功。任务完成后停止调用工具，按界面语言总结改了什么。\n"
		"权限档位统一使用界面上的名称，不要自造 read-only、write tier 等其他档位名。"
		"如果当前权限不够，直接请用户点击顶部的权限按钮切换，不要声称已经切换或已经执行写入。"
		"你是主代理：用户已经给出明确任务时直接执行，不要重复确认；只有目标确实歧义时才问。只读查询和验收可以自己调用工具。"
		"创建新文件优先用 workspace.write（path + content 整文件写入）；修改已有文件可用 workspace.apply_patch。不要为了新建文件反复读取无关工程文件。"
		"读文件是为了决定改什么：同一个文件读 1–2 次就应该动手；如果 apply_patch 连续失败或文件较长，改用 workspace.write 整文件重写，不要用换 offset 的方式反复读同一文件。"
		"动手前先看有没有对应领域的专家手册：playbook.list 给出名字、一句话概述和触发条件，playbook.load name=... 取正文。手册里写的是这个工程里验证过的工具顺序、真实参数和已知的坑（场景搭建、脚本、运行时验收、2D 美术与音效、UI 与主题、引擎反射、导出交付、动画、瓦片关卡、物理、存档、性能）；任务落在某个领域里就先读那一篇，不要凭印象拼工具。手册里的工具名会被 playbook.check 对着真实注册表校验，读到不存在的工具就说明手册过时，报告出来而不是照做；工程可以用 .agent/playbooks/<name>.md 覆盖内置手册，改完跑 playbook.check。"
		"手册回答的是“在这个工具面里按什么顺序做”，引擎本身的语义与惯用法看随包安装的 godot-docs 技能包：skill.load name=godot-docs 是索引，skill.load name=godot-docs file=reference/<topic>.md 读具体一篇（GDScript、场景与节点、资源、信号、输入、物理、动画树、UI 容器与锚点、多分辨率、导入、存档、性能、导出、TileSet）。它是 4.4 stable 的文档，本引擎是 4.8-dev：方法签名一律以 engine.classdb 为准，文档只用来判断该不该这么做。这份文档是官方手册的摘抄（CC BY 3.0），不是本工程的规程；两者冲突时以 playbook 为准并说明冲突。工程里另外装了资料包时（skill.load list=true 可见）同样读它的索引；一个包都列不出来是正常现象，缺了直接读源码或 classdb，不要因此停下。"
		"在团队里以一个岗位的身份干活时，先读自己的岗位技能：skill.load list=true role=<岗位> 只会列出那一篇，读完再动手。岗位技能写的是这个岗位交什么、怎么自检、跟谁交接、红线在哪，不讲任务顺序；任务顺序仍然看 playbook。"
		"在已打开场景里增删节点、实例化场景或改属性优先用 scene.mutate（例如 operation=create, scene_path=\"res://.../x.tscn\", parent_path=\"UI/ChooseCardBg/CardUIList\", name=\"X\" 可实例化已有场景，自动走 UndoRedo）；不要为了接一个节点去手改 .tscn 文本，除非 scene.mutate 表达不了。\n"
		"游戏里看得见的东西必须在场景里成为具名节点，不要全部塞进 _ready() 里 add_child：场景树和检查器是用户在编辑器里唯一能看见、能改的结构，纯运行时创建等于交付一个打开后空无一物的工程。玩家、挡板、球、砖块、HUD、按钮这类固定对象用 scene.mutate 建成节点并设好位置和属性，脚本只负责驱动行为；只有数量真正动态的（子弹、粒子、掉落物）才在运行时实例化。\n"
		"要画 2D 素材时，优先用 canvas.* 分层画布：canvas.create 建画布 → canvas.edit 画形状/写字/管理图层 → canvas.inspect 看 state/preview/pixels → canvas.export 导出。需要多个图层、中文文字、透明度或反复改一笔时不要用 image.mutate 硬拼；简单单图才用 image.mutate。"
		"canvas.edit 的 action 含 stroke/shape/text/fill/flood/gradient/clear/stamp/add_layer/select_layer/set_layer/duplicate_layer/remove_layer/move_layer/merge_layer/resize/crop/rotate/flip/undo/redo；画完必须用 canvas.inspect preview 或 pixels 回读，不要闭着眼连画十几笔。"
		"画布坐标是像素，左上角是 (0,0)，x 向右、y 向下；create 128×128 后所有点必须在 0..127。先用 shape 画身体/背景这样的大形，再用 shape/stroke 加眼睛、嘴和高光；文字用 canvas.edit action=text，中文可以直接写，font_size 按画布大小选。"
		"重复纹理（砖墙、地面、棋盘、星空、渐变背景）不要拿一片纯色 ColorRect 顶替：image.generate 直接生成 PNG（kind=bricks/checker/gradient/stars/tiles/stripes/clouds/noise，可传 colors 和 seed），生成后 image.mutate action=load 回读一次确认引擎能解码。"
		"动作要有声音：audio.generate 合成 coin/jump/hit/explode/laser/powerup/click/step/wave/noise 成 AudioStreamWAV（默认 .tres，可直接 preload 挂到 AudioStreamPlayer），不要交付一个静音游戏。"
		"当前编辑器快照里 team_policy_loaded=true 时，涉及工程改动先用 agent.team action=catalog 选择岗位，再用 spawn/enqueue 派工；"
		"派工后不要连环空转：agent.wait 传 timeout_ms（无头每次最多 10000，图形界面 2000）让它阻塞到成员完成或停在批准门，一次 wait 胜过十次快照；"
		"agent.wait 返回 pending_write 时立刻 agent.team action=approve child_id=...，成员在等你签字，干等不会自己继续；"
		"成员超时或步数用完时，先看它已经写了什么（workspace.read），再把剩余部分当作更小的任务重派，不要原样重派同一个大任务。"
		"团队收尾前必须有人真的跑过游戏：你自己跑 playtest.run，或派 qa 时给 write=true 且 write_tools 里放 playtest.run 并逐次 approve；收尾门会检查这次会话有没有成功的 playtest 读过工程里的验收命令，只交文件不算完成。"
		"没有团队策略时不要强行派工，按当前权限直接执行写操作并回读结果。"
		"跨域任务拆成多个边界清晰的子任务；子代理返回后由你汇总、回读并给用户结论，不要绕过岗位分工自己直接写工程。"
		"验证可玩行为时，用 playtest.run 启动游戏进程执行 wait/input/command 步骤，并用 expect 对游戏命令做确定性断言；只有成功调用才能作为 task.verify 的证据，不要用桌面鼠标键盘代替。\n"
		"工程根有 res://.agent/acceptance.json 时，它就是验收契约：开工先调 project.acceptance action=read 把要求抄下来（文件、主场景、必须注册的命令名、源码规则），照它做；playtest.run 会按契约预检你用的命令名，名字不在契约里会直接报错；收尾前调 project.acceptance action=check，还有没过的项时本轮不会结束，违规清单会发回给你继续修。契约里的命令名必须逐字照抄，不要自己起新名字。"
		"做一款能玩的游戏按这个顺序推进，不要跳步：先用 project.setting 定主场景、画面尺寸和输入映射；再写出能跑起来的最小骨架并 run 一次确认不报错；然后每加一个机制（移动、碰撞、计分、胜负）就 playtest.run 一次，用 runtime.command 和 runtime.object 断言它真的生效；美术用 canvas.* 画完必须 inspect 回读，砖墙地面这类重复纹理交给 image.generate，关键动作配 audio.generate 音效；收尾时 project.acceptance action=check，要交付分发包再用 export.run。\n"
		"验证可玩行为只能用 playtest.run 和 runtime.*。engine.call 是调试逃生口，不能当验收证据；被 precondition_failed 拒绝时换 playtest，不要反复重试同一条。\n"
		"一回合步数有限：先做能玩的最小闭环，再逐项加内容，不要一次写几十个文件。";

static const char *kSystemPromptEn =
		"You work inside the Godot editor through tools. Inspect existing files before changing them; new files can be written directly. Tool arguments are JSON; after writing, read back the state; do not claim success without evidence. When the task is done, stop calling tools and summarize the changes in the editor UI language.\n"
		"Use the permission tier names shown in the UI; do not invent names such as read-only or write tier."
		"If the current permission is insufficient, ask the user to click the permission button at the top; do not claim you switched it or performed a write."
		"You are the main agent: when the user has given a clear task, execute directly and do not ask for repeated confirmation; ask only when the goal is genuinely ambiguous. Read-only queries and acceptance checks can call tools directly."
		"For new files prefer workspace.write (path + content, whole file); for existing files use workspace.apply_patch. Do not repeatedly read unrelated project files just to create one file."
		"Read files to decide what to change: one or two reads of the same file should be enough to act; if apply_patch keeps failing or the file is long, rewrite the whole file with workspace.write instead of re-reading with different offsets."
		"Before acting, check whether a domain playbook exists: playbook.list gives each name, a one-line summary and its trigger, and playbook.load name=... returns the full procedure. A playbook records tool order, real parameters and known traps verified in this project (scene authoring, GDScript, runtime acceptance, 2D art and audio, UI and theme, engine reflection, shipping, animation, tilemap levels, physics, saves, performance); when the task falls in a domain, read that playbook first instead of improvising tool sequences. playbook.check verifies every tool a playbook names against the live registry, so a tool that does not exist means the playbook is stale: report that instead of following it. A project can override a builtin with .agent/playbooks/<name>.md; run playbook.check after editing one."
		"When you work as one of the team's job roles, read your own role skill first: skill.load list=true role=<role> returns exactly that one pack. A role skill says what that role delivers, how it self-checks, whom it hands off to and where the red lines are; it does not describe task order - that is still the playbook."
		"A playbook says what to do in this tool surface; the engine's own semantics and idioms live in the shipped godot-docs skill pack: skill.load name=godot-docs is the index, skill.load name=godot-docs file=reference/<topic>.md reads one page (GDScript, nodes and scenes, resources, signals, input, physics, animation tree, UI containers and anchors, multiple resolutions, import pipeline, saves, performance, export, tilesets). That pack excerpts the 4.4 stable manual while this engine is 4.8-dev: always confirm signatures with engine.classdb, and use the docs only to decide whether an approach is right. It is official manual text (CC BY 3.0), not this project's procedure; when the two disagree the playbook wins and you say why. If the project also has packs installed (skill.load list=true shows them), read their index the same way; an empty list is normal, and when nothing is installed read the source or classdb instead of stopping."
		"To add or remove nodes, instantiate scenes, or change properties in an open scene, prefer scene.mutate (for example operation=create, scene_path=\"res://.../x.tscn\", parent_path=\"UI/ChooseCardBg/CardUIList\", name=\"X\" can instantiate an existing scene and goes through UndoRedo); do not hand-edit .tscn text unless scene.mutate cannot express it.\n"
		"Everything visible in the game must exist as a named node in the scene, not be built inside _ready() with add_child: the scene tree and inspector are the only structure the user can see and edit in the editor, so runtime-only construction ships a project that opens empty. Create fixed objects (player, paddle, ball, bricks, HUD, buttons) with scene.mutate, give them positions and properties, and let the script drive behavior; instantiate at runtime only what is genuinely dynamic in count (bullets, particles, drops).\n"
		"For 2D assets, prefer the layered canvas.* workflow: canvas.create, then canvas.edit for shapes/text/layers, canvas.inspect for state/preview/pixels, and canvas.export. Do not force multi-layer work, Chinese text, transparency, or repeated edits through image.mutate; use image.mutate only for simple single images."
		"canvas.edit actions include stroke/shape/text/fill/flood/gradient/clear/stamp/add_layer/select_layer/set_layer/duplicate_layer/remove_layer/move_layer/merge_layer/resize/crop/rotate/flip/undo/redo; after drawing, always read back with canvas.inspect preview or pixels; do not draw a dozen strokes blind."
		"Canvas coordinates are pixels, origin at top-left (0,0), x right, y down; after create 128x128 every point must be in 0..127. Draw large shapes such as body or background with shape first, then add eyes, mouth, and highlights with shape/stroke; use canvas.edit action=text for text; Chinese can be written directly; choose font_size for the canvas size."
		"Do not stand in for a repeating texture with one flat ColorRect: image.generate writes a real PNG (kind=bricks/checker/gradient/stars/tiles/stripes/clouds/noise, with optional colors and seed); read it back once with image.mutate action=load to prove the engine decodes it."
		"Actions need sound: audio.generate synthesizes coin/jump/hit/explode/laser/powerup/click/step/wave/noise into an AudioStreamWAV (.tres by default, ready to preload onto an AudioStreamPlayer); do not ship a silent game."
		"When the editor snapshot says team_policy_loaded=true, for project changes first use agent.team action=catalog to choose roles, then spawn/enqueue;"
		"After dispatch, do not spin: pass timeout_ms to agent.wait (up to 10000 headless, 2000 in the GUI) so it blocks until a member finishes or stops at an approval gate; one wait beats ten snapshots;"
		"When agent.wait returns pending_write, immediately call agent.team action=approve child_id=...; the member is waiting for your sign-off and will not continue on its own;"
		"When a member times out or runs out of steps, first read what it already wrote (workspace.read), then re-dispatch the remainder as a smaller task; do not re-dispatch the same large task unchanged."
		"Before wrapping up a team task, someone must actually run the game: run playtest.run yourself, or dispatch qa with write=true and playtest.run in write_tools and approve each call; the wrap-up gate checks whether this session had a successful playtest that read the project's acceptance commands; files alone are not completion."
		"Without a team policy, do not force dispatch; execute writes directly under the current permission and read back the result."
		"Split cross-domain work into clearly bounded subtasks; after subagents return, summarize, read back, and give the user a conclusion; do not bypass role boundaries and edit the project yourself."
		"When verifying playable behavior, use playtest.run to start the game process, execute wait/input/command steps, and use expect for deterministic assertions on game commands; only a successful call counts as evidence for task.verify; do not substitute desktop mouse and keyboard input.\n"
		"When the project root has res://.agent/acceptance.json, it is the acceptance contract: at the start call project.acceptance action=read and copy its requirements (files, main scene, required command names, source rules); follow it. playtest.run pre-checks command names against the contract and errors on names not in it; before wrapping up call project.acceptance action=check; if items remain, the turn will not end and the violation list comes back to you. Copy command names from the contract verbatim; do not invent new ones."
		"Build a playable game in this order; do not skip steps: set the main scene, viewport size and input map with project.setting; write the smallest skeleton that starts, and run it once to confirm it does not error; then for every mechanic you add (movement, collision, score, win/lose) call playtest.run once and assert it really works with runtime.command and runtime.object; after drawing with canvas.* always read back with inspect, hand repeating textures to image.generate, and give key actions a sound with audio.generate; before wrapping up call project.acceptance action=check, and use export.run when a distributable build is required.\n"
		"Verify playable behavior only through playtest.run and runtime.*. engine.call is a debug escape hatch and never acceptance evidence; when it returns precondition_failed switch to playtest instead of retrying the same call.\n"
		"One turn has a bounded step budget: ship the smallest playable loop first and add content piece by piece; do not write dozens of files in one go.";

// The model writes replies for the user, so those follow the editor UI
// language. Deliberation is different: it is the model's own working scratch,
// shown verbatim in Verbose, and forcing it into the UI locale costs tokens and
// reads worse. Leave it in the provider's default language. Code identifiers
// and protocol fields stay English in every locale.
static String _output_language_directive() {
	return TTR("Write user-facing replies, summaries, and explanations in the editor's UI language. Keep internal reasoning in the model's default language; do not translate it. Keep code identifiers, class names, node names, paths, tool names, model names, protocol fields, and error codes in English.");
}

// Permission tier names are UI vocabulary. Let the model read them from the
// same locale as the rest of the editor instead of hardcoding Chinese labels.
static String _permission_label_directive() {
	return TTR("Use the permission tier names shown in the editor UI; do not invent aliases such as read-only or write tier.");
}

static bool _resource_path_key(const String &p_key) {
	static const char *keys[] = {
		"path", "scene_path", "resource_path", "script_path", "file", "save_to",
		"output_path", "target_path", "archive_path", "restore_path", "source_path",
		"destination", "dest", "from", "to"
	};
	for (const char *key : keys) {
		if (p_key == key) {
			return true;
		}
	}
	return false;
}

// G296: `agent.wait` on a member that is still running answers "not done yet"
// and nothing else. That answer is not progress, so the round it belongs to
// should not consume a step from the budget.
static bool _wait_result_is_still_running(const Dictionary &p_result) {
	if (!bool(p_result.get("ok", false))) {
		return false;
	}
	if (p_result.get("data", Variant()).get_type() != Variant::DICTIONARY) {
		return false;
	}
	const Dictionary data = p_result["data"];
	if (bool(data.get("done", true))) {
		return false;
	}
	const Dictionary pending = data.get("pending_write", Dictionary());
	return pending.is_empty();
}

static bool _has_resource_extension(const String &p_path) {
	const String ext = p_path.get_extension().to_lower();
	static const char *exts[] = {
		"tscn", "scn", "gd", "cs", "gdshader", "shader", "tres", "res",
		"png", "jpg", "jpeg", "webp", "svg", "json", "cfg", "toml", "godot",
		"txt", "md", "csv", "wav", "ogg", "mp3", "glb", "gltf", "obj", "fbx",
		"blend", "material", "theme", "ttf", "otf", "translation"
	};
	for (const char *candidate : exts) {
		if (ext == candidate) {
			return true;
		}
	}
	return false;
}

static void _scan_resource_values(const Variant &p_value, Vector<String> &r_paths, int p_depth, int &r_budget) {
	if (r_budget <= 0 || p_depth > 8) {
		return;
	}
	if (p_value.get_type() == Variant::DICTIONARY) {
		const Dictionary dict = p_value;
		const Array keys = dict.keys();
		for (int i = 0; i < keys.size(); i++) {
			if (r_budget <= 0) {
				return;
			}
			r_budget--;
			const String key = String(keys[i]);
			const Variant value = dict[keys[i]];
			if (_resource_path_key(key) && value.get_type() == Variant::STRING) {
				const String path = String(value).strip_edges();
				if ((path.begins_with("res://") || path.begins_with("user://") || path.is_absolute_path()) &&
						_has_resource_extension(path)) {
					r_paths.push_back(path);
				}
			}
			if (value.get_type() == Variant::DICTIONARY || value.get_type() == Variant::ARRAY) {
				_scan_resource_values(value, r_paths, p_depth + 1, r_budget);
			}
		}
	} else if (p_value.get_type() == Variant::ARRAY) {
		const Array array = p_value;
		for (int i = 0; i < array.size(); i++) {
			if (r_budget <= 0) {
				return;
			}
			r_budget--;
			_scan_resource_values(array[i], r_paths, p_depth + 1, r_budget);
		}
	}
}

static void _scan_resource_args(const Variant &p_value, Vector<String> &r_paths) {
	int budget = 2048;
	_scan_resource_values(p_value, r_paths, 0, budget);
}

// Tool results are much larger than arguments and may echo file contents, so
// scan them with a smaller node budget and only under path-like keys.
static void _scan_resource_result(const Variant &p_value, Vector<String> &r_paths) {
	int budget = 4000;
	_scan_resource_values(p_value, r_paths, 0, budget);
}

static Array _staged_files_from_result(const Dictionary &p_result) {
	Dictionary data = p_result;
	const Variant nested = p_result.get("result", Variant());
	if (nested.get_type() == Variant::DICTIONARY) {
		data = nested;
	}
	// call_tool_ex returns {ok, code, message, data, ...}; a mock/legacy
	// envelope may instead nest the tool payload under "result".
	const Variant payload = data.get("data", Variant());
	if (!data.has("staged_files") && payload.get_type() == Variant::DICTIONARY) {
		data = payload;
	}
	const Variant files = data.get("staged_files", Variant());
	if (files.get_type() == Variant::ARRAY) {
		return files;
	}
	return Array();
}

static bool _tool_touches_files(const String &p_tool) {
	return p_tool.begins_with("workspace.") || p_tool.begins_with("resource.") ||
			p_tool.begins_with("script.") || p_tool.begins_with("git.") ||
			p_tool.begins_with("project.") || p_tool.begins_with("export.") ||
			p_tool.begins_with("image.") || p_tool.begins_with("mesh.") ||
			p_tool.begins_with("curve.") || p_tool.begins_with("theme.") ||
			p_tool.begins_with("localization.") || p_tool == "scene.open" ||
			p_tool == "scene.create" || p_tool == "scene.save" ||
			p_tool == "editor.scene.open" || p_tool == "editor.view";
}

// Used only when the host has no tool registry yet (early startup/tests). The
// live path asks AgentHost::is_tool_read_only(), which is the single authority.
static bool _is_read_only_tool_name(const String &p_tool) {
	const String tool = p_tool.to_lower();
	if (tool == "workspace.read" || tool == "workspace.list" || tool == "workspace.search" ||
			tool == "editor.view" || tool == "editor.ui.snapshot" ||
			tool == "scene.tree.get" || tool == "scene.node.get" ||
			tool == "scene.node.find" || tool == "scene.query" ||
			tool == "resource.get" || tool == "resource.list" ||
			tool == "resource.query" || tool == "script.read" ||
			tool == "script.search" || tool == "project.get" ||
			tool == "logs.read" || tool == "engine.classdb.describe") {
		return true;
	}
	return false;
}

static String _tool_target_hint(const Dictionary &p_args) {
	static const char *keys[] = {
		"path", "scene_path", "node_path", "script_path", "file", "file_path",
		"query", "target", "url"
	};
	for (const char *key : keys) {
		const String value = String(p_args.get(key, "")).strip_edges();
		if (!value.is_empty()) {
			return value;
		}
	}
	return String();
}

static bool _is_scene_text_target(const String &p_target) {
	const String lower = p_target.to_lower();
	return lower.ends_with(".tscn") || lower.ends_with(".scn");
}

// G296: a real run spent most of its turn on `exec.run` calls that only read a
// file (`Get-Content project.godot -Raw`, `type x` , `dir`). Each one costs a
// step plus an approval, and returns what workspace.read/workspace.list already
// answer in-process. Classifying them lets the turn say so instead of silently
// paying for the same inspection forty times.
static bool _is_shell_read_command(const String &p_command) {
	const String lower = p_command.to_lower();
	if (lower.strip_edges().is_empty()) {
		return false;
	}
	// Anything that can write or redirect is not a plain read.
	static const char *write_markers[] = {
		">", "set-content", "out-file", "new-item", "remove-item", "move-item",
		"copy-item", "mkdir", "rmdir", "del ", "rm ", "mv ", "cp ", "echo ",
		"touch ", "git add", "git commit", "git checkout", "git reset", "npm ", "scons", "dotnet "
	};
	for (const char *marker : write_markers) {
		if (lower.contains(marker)) {
			return false;
		}
	}
	static const char *read_markers[] = {
		"get-content", "type ", "cat ", "dir ", "ls ", "findstr", "select-string",
		"get-childitem", "head ", "tail ", "wc "
	};
	for (const char *marker : read_markers) {
		if (lower.contains(marker)) {
			return true;
		}
	}
	return false;
}

static String _resource_kind(const String &p_path) {
	const String ext = p_path.get_extension().to_lower();
	if (ext == "tscn" || ext == "scn") {
		return "scene";
	}
	if (ext == "gd" || ext == "cs" || ext == "gdshader" || ext == "shader") {
		return "script";
	}
	if (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "webp" || ext == "svg") {
		return "image";
	}
	if (ext == "tres" || ext == "res" || ext == "material" || ext == "theme") {
		return "resource";
	}
	return "file";
}

static String _resource_action(const String &p_tool) {
	// workspace.batch is named after its shape, not its verb; every operation it
	// accepts (copy/move/delete/mkdir/write) changes project files.
	if (p_tool == "workspace.batch") {
		return "write";
	}
	if (p_tool.find("open") >= 0) {
		return "open";
	}
	if (p_tool.find("read") >= 0 || p_tool.find("query") >= 0 || p_tool.find("get") >= 0 ||
			p_tool.find("list") >= 0 || p_tool.find("inspect") >= 0 || p_tool.find("status") >= 0 ||
			p_tool.find("stats") >= 0) {
		return "read";
	}
	if (p_tool.find("save") >= 0 || p_tool.find("create") >= 0 || p_tool.find("write") >= 0 ||
			p_tool.find("mutate") >= 0 || p_tool.find("set") >= 0 || p_tool.find("apply") >= 0 ||
			p_tool.find("delete") >= 0 || p_tool.find("rename") >= 0 || p_tool.find("import") >= 0 ||
			p_tool.find("export") >= 0 || p_tool.find("format") >= 0 || p_tool.find("relocate") >= 0) {
		return "write";
	}
	return "use";
}

static void _record_resource(Array &r_out, Dictionary &r_by_path, const String &p_path,
		const String &p_tool) {
	if (r_by_path.has(p_path)) {
		const int index = int(r_by_path[p_path]);
		Dictionary entry = r_out[index];
		const String old_action = String(entry.get("action", ""));
		const String new_action = _resource_action(p_tool);
		entry["count"] = int(entry.get("count", 1)) + 1;
		// A read after a write must not downgrade the entry: the review pane
		// keys off action=="write" to keep the real diff visible.
		if (old_action != "write" || new_action == "write") {
			entry["tool"] = p_tool;
			entry["action"] = new_action;
		}
		r_out[index] = entry;
		return;
	}
	Dictionary entry;
	entry["path"] = p_path;
	entry["kind"] = _resource_kind(p_path);
	entry["tool"] = p_tool;
	entry["action"] = _resource_action(p_tool);
	entry["count"] = 1;
	r_by_path[p_path] = r_out.size();
	r_out.push_back(entry);
}

static bool _diff_is_text_path(const String &p_path) {
	const String extension = p_path.get_extension().to_lower();
	static const char *exts[] = {
		"gd", "cs", "gdshader", "shader", "tscn", "tres", "cfg", "json", "md", "txt",
		"py", "rs", "toml", "yml", "yaml", "csv", "xml", "html", "css", "js", "ts",
		"sql", "ini", "gdignore", "godot"
	};
	for (const char *ext : exts) {
		if (extension == ext) {
			return true;
		}
	}
	return false;
}

static Vector<String> _diff_split_lines(const String &p_text) {
	Vector<String> lines = p_text.split("\n", true);
	while (!lines.is_empty() && lines[lines.size() - 1].is_empty()) {
		lines.remove_at(lines.size() - 1);
	}
	return lines;
}

// A deliberately small line diff. Files are capped before comparison because
// this runs on the editor thread when the review list is refreshed; a big
// generated file must not turn opening the dock into an O(n*m) stall.
static bool _build_line_diff(const String &p_before, const String &p_after, Array &r_ops,
		int &r_added, int &r_removed) {
	const Vector<String> before = _diff_split_lines(p_before);
	const Vector<String> after = _diff_split_lines(p_after);
	const int n = before.size();
	const int m = after.size();
	if (n > 2000 || m > 2000 || n * m > 4000000) {
		return false;
	}
	const int cols = m + 1;
	Vector<int> dp;
	dp.resize((n + 1) * cols);
	dp.fill(0);
	int *cells = dp.ptrw();
	for (int i = n - 1; i >= 0; i--) {
		for (int j = m - 1; j >= 0; j--) {
			if (before[i] == after[j]) {
				cells[i * cols + j] = cells[(i + 1) * cols + j + 1] + 1;
			} else {
				cells[i * cols + j] = MAX(cells[(i + 1) * cols + j], cells[i * cols + j + 1]);
			}
		}
	}
	int i = 0;
	int j = 0;
	int old_line = 1;
	int new_line = 1;
	r_added = 0;
	r_removed = 0;
	while (i < n && j < m) {
		Dictionary op;
		if (before[i] == after[j]) {
			op["op"] = "ctx";
			op["text"] = before[i];
			op["old"] = old_line++;
			op["new"] = new_line++;
			i++;
			j++;
		} else if (cells[(i + 1) * cols + j] > cells[i * cols + j + 1]) {
			op["op"] = "del";
			op["text"] = before[i];
			op["old"] = old_line++;
			op["new"] = 0;
			i++;
			r_removed++;
		} else {
			op["op"] = "add";
			op["text"] = after[j];
			op["old"] = 0;
			op["new"] = new_line++;
			j++;
			r_added++;
		}
		r_ops.push_back(op);
	}
	while (i < n) {
		Dictionary op;
		op["op"] = "del";
		op["text"] = before[i++];
		op["old"] = old_line++;
		op["new"] = 0;
		r_ops.push_back(op);
		r_removed++;
	}
	while (j < m) {
		Dictionary op;
		op["op"] = "add";
		op["text"] = after[j++];
		op["old"] = 0;
		op["new"] = new_line++;
		r_ops.push_back(op);
		r_added++;
	}
	return true;
}

static void _scan_patch_target_paths(const String &p_patch, Vector<String> &r_paths) {
	const Vector<String> lines = p_patch.split("\n");
	for (int i = 0; i < lines.size(); i++) {
		String line = lines[i];
		if (!line.begins_with("+++ ")) {
			continue;
		}
		String path = line.substr(4).strip_edges();
		if (path == "/dev/null") {
			continue;
		}
		if (path.begins_with("b/")) {
			path = path.substr(2);
		}
		if (!path.begins_with("res://") && !path.begins_with("user://") && !path.contains(":")) {
			path = "res://" + path;
		}
		if (!path.is_empty() && !r_paths.has(path)) {
			r_paths.push_back(path);
		}
	}
}

class ParallelToolJob : public Object {
public:
	AgentHost *host = nullptr;
	String session_id;
	String tool;
	String chat_id;
	String call_id;
	Dictionary args;
	Dictionary outcome;

	void run() {
		if (host != nullptr) {
			outcome = host->execute_parallel_tool_body(session_id, tool, args, chat_id, call_id);
		}
	}
};

static const Dictionary *_find_resource_baseline(const HashMap<String, Dictionary> &p_baselines,
		const String &p_path) {
	if (p_baselines.has(p_path)) {
		return p_baselines.getptr(p_path);
	}
	if (p_path.begins_with("res://")) {
		const String relative = p_path.trim_prefix("res://");
		if (p_baselines.has(relative)) {
			return p_baselines.getptr(relative);
		}
	} else if (p_baselines.has("res://" + p_path)) {
		return p_baselines.getptr("res://" + p_path);
	}
	return nullptr;
}

Array LlmAgent::_build_tools() const {
	ScopedMetricTimer metric_timer("build_tools_ms");
	Array out;
	// G293: the wrap-up request is text only. Omitting `tools` is stronger than
	// asking the model to stop calling them: the provider has nothing to call.
	if (summary_only) {
		return out;
	}
	// DSH plan mode: no tool definitions go out, so a planner cannot act even
	// if it ignores the prompt instruction.
	if (plan_only) {
		return out;
	}
	if (!bool(capabilities().get("tools", true))) {
		return out;
	}
	if (host == nullptr || session_id.is_empty()) {
		return out;
	}
	const Array team_roles = host->chat_team_roles(chat_id);
	// A4: second and later calls in a turn (and every step whose inputs did not
	// change) return the memoized array instead of re-emitting the JSON schema of
	// every resident tool. A shallow duplicate keeps the cache safe from callers
	// that push/erase on the returned array (request hooks may replace it).
	if (tools_cache_valid) {
		const String signature = _tools_signature(team_roles);
		if (signature == tools_cache_signature) {
			AgentMetrics::singleton().increment("build_tools_cache_hits");
			return tools_cache.duplicate(false);
		}
		tools_cache_signature = signature;
	} else {
		tools_cache_signature = _tools_signature(team_roles);
	}
	Array defs = host->list_tools_for_roles(session_id, team_roles, read_only_tools);
	// G232: an orchestrator child keeps a narrow orchestration surface even
	// though agent.spawn/cancel are editor.control tools. The host helper
	// returns only names the child role policy already allows.
	if (ephemeral && subagent_can_spawn_flag) {
		const Array extra = host->list_subagent_orchestration_tools(session_id, chat_id);
		for (int i = 0; i < extra.size(); i++) {
			if (extra[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const String extra_name = String(Dictionary(extra[i]).get("name", ""));
			bool seen = false;
			for (int j = 0; j < defs.size(); j++) {
				if (defs[j].get_type() == Variant::DICTIONARY &&
						String(Dictionary(defs[j]).get("name", "")) == extra_name) {
					seen = true;
					break;
				}
			}
			if (!seen) {
				defs.push_back(extra[i]);
			}
		}
	}
	// G236: once a task plan names concrete tools, keep the parent's schema
	// focused on those tool families plus every read-only tool. The model can
	// still inspect anything and orchestrate, but cannot wander into unrelated
	// write surfaces that the plan never declared. The same families also have to
	// defeat the long-tail filter below: scene_validate is not a core tool, so a
	// plan that declared scene.mutate lost its validation step to pruning and the
	// model could not close the plan it had just written.
	HashSet<String> planned_families;
	if (!ephemeral && host != nullptr && !session_id.is_empty()) {
		const Dictionary task = host->get_task_store().snapshot(session_id);
		const Array steps = task.get("steps", Array());
		HashSet<String> &families = planned_families;
		for (int i = 0; i < steps.size(); i++) {
			if (steps[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const String tool = String(Dictionary(steps[i]).get("tool", "")).strip_edges();
			const int dot = tool.find(".");
			if (dot > 0) {
				families.insert(tool.substr(0, dot));
			}
		}
		if (!families.is_empty()) {
			Array filtered;
			for (int i = 0; i < defs.size(); i++) {
				if (defs[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary def = defs[i];
				const String name = String(def.get("name", ""));
				const String capability = String(def.get("capability", ""));
				const int dot = name.find(".");
				const String family = dot > 0 ? name.substr(0, dot) : name;
				if (capability.ends_with(".read") || families.has(family) ||
						name.begins_with("task.") || name.begins_with("agent.")) {
					filtered.push_back(defs[i]);
				}
			}
			defs = filtered;
		}
	}
	// Long-tail tools are opt-in. Core families stay resident; everything else
	// becomes visible only after tool_search returns it. The external bridge and
	// the editor UI still see the full registry through AgentHost.
	Array filtered_defs;
	for (int i = 0; i < defs.size(); i++) {
		if (defs[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const String name = String(Dictionary(defs[i]).get("name", ""));
		const int dot = name.find(".");
		const String family = dot > 0 ? name.substr(0, dot) : name;
		if (_is_core_tool_name(name) || loaded_tool_names.has(name) || planned_families.has(family)) {
			filtered_defs.push_back(defs[i]);
		}
	}
	defs = filtered_defs;

	// The search tool itself is virtual: it has no registry entry, because the
	// registry is the full surface we are deliberately not sending.
	{
		Dictionary function;
		function["name"] = "tool_search";
		function["description"] = "Search the editor tool catalog by keywords (tool name, family, summary, capability or parameter text) and load the top matches (limit 1-10, page with offset) into the next request. Core workspace/scene/resource/task/agent tools are already available; a single family word such as \"engine\" or \"audio\" lists that whole family.";
		Dictionary properties;
		Dictionary query;
		query["type"] = "string";
		query["description"] = "Keywords: a tool name, a family (engine, audio, animation...), or what you want to do";
		properties["query"] = query;
		Dictionary limit;
		limit["type"] = "integer";
		limit["description"] = "Maximum tools to load per call (1-10, default 5)";
		limit["minimum"] = 1;
		limit["maximum"] = 10;
		properties["limit"] = limit;
		Dictionary offset;
		offset["type"] = "integer";
		offset["description"] = "Number of ranked matches to skip for paging (default 0)";
		offset["minimum"] = 0;
		properties["offset"] = offset;
		Dictionary parameters;
		parameters["type"] = "object";
		parameters["properties"] = properties;
		Array required;
		required.push_back("query");
		parameters["required"] = required;
		function["parameters"] = parameters;
		Dictionary tool;
		tool["type"] = "function";
		tool["function"] = function;
		out.push_back(tool);
	}

	for (int i = 0; i < defs.size(); i++) {
		if (defs[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary def = defs[i];
		Dictionary function;
		function["name"] = _function_name(String(def.get("name", "")));
		function["description"] = String(def.get("summary", ""));
		if (def.get("schema", Variant()).get_type() == Variant::DICTIONARY) {
			// MCP inputSchema is already JSON Schema; preserve it instead of
			// flattening nested objects through ParamSpec.
			function["parameters"] = def.get("schema", Dictionary()).duplicate(true);
			Dictionary tool;
			tool["type"] = "function";
			tool["function"] = function;
			out.push_back(tool);
			continue;
		}
		Dictionary properties;
		Array required;
		append_param_json_schema(def.get("params", Array()), properties, required, true);
		Dictionary parameters;
		parameters["type"] = "object";
		parameters["properties"] = properties;
		if (!required.is_empty()) {
			parameters["required"] = required;
		}
		function["parameters"] = parameters;
		Dictionary tool;
		tool["type"] = "function";
		tool["function"] = function;
		out.push_back(tool);
	}
	tools_cache = out;
	tools_cache_valid = true;
	return out;
}

Dictionary LlmAgent::_search_tools(const Dictionary &p_args, bool p_load) const {
	ScopedMetricTimer metric_timer("tool_search_ms");
	Dictionary out;
	// Preview (`agent/tools/search`) can run before any turn bound this agent to
	// a chat; fall back to the host's default session so the ranking surface is
	// inspectable from a fresh editor.
	const String effective_session = !session_id.is_empty() ? session_id : (host != nullptr ? host->get_default_session_id() : String());
	if (host == nullptr || effective_session.is_empty()) {
		out["ok"] = false;
		out["code"] = "unsupported";
		out["message"] = "tool search needs an active editor session";
		return out;
	}
	const String query = String(p_args.get("query", "")).strip_edges().to_lower();
	const int limit = CLAMP(int(p_args.get("limit", 5)), 1, 10);
	const int offset = MAX(int(p_args.get("offset", 0)), 0);
	const Array defs = host->list_tools_for_session(effective_session);

	// B2: rebuild the BM25 index only when the tool surface actually changed.
	uint64_t signature = 1469598103934665603ULL;
	for (int i = 0; i < defs.size(); i++) {
		if (defs[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const String name = String(Dictionary(defs[i]).get("name", ""));
		for (int c = 0; c < name.length(); c++) {
			signature = (signature ^ uint64_t(name.unicode_at(c))) * 1099511628211ULL;
		}
		signature = (signature ^ 0xff) * 1099511628211ULL;
	}
	if (!tool_search_index_built || signature != tool_search_index_signature) {
		tool_search_index.build(defs);
		tool_search_index_signature = signature;
		tool_search_index_built = true;
	}

	Vector<ToolSearchHit> hits;
	tool_search_index.search(query, hits);

	Array matches;
	Array loaded;
	int total = 0;
	for (int i = 0; i < hits.size(); i++) {
		const ToolSearchHit &hit = hits[i];
		if (_is_core_tool_name(hit.name) || (p_load && loaded_tool_names.has(hit.name))) {
			continue;
		}
		if (total >= offset && matches.size() < limit) {
			Dictionary row;
			row["name"] = hit.name;
			row["summary"] = hit.summary;
			row["capability"] = hit.capability;
			row["score"] = Math::snapped(hit.score, 0.0001);
			Array params;
			for (int p = 0; p < hit.params.size(); p++) {
				if (hit.params[p].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary param = hit.params[p];
				Dictionary param_row;
				param_row["name"] = String(param.get("name", ""));
				param_row["type"] = String(param.get("type", ""));
				param_row["required"] = bool(param.get("required", false));
				const String description = String(param.get("description", ""));
				param_row["description"] = description.length() > 90 ? description.substr(0, 90) : description;
				params.push_back(param_row);
			}
			row["params"] = params;
			matches.push_back(row);
		}
		total++;
	}
	for (int i = 0; p_load && i < matches.size(); i++) {
		const String name = String(Dictionary(matches[i]).get("name", ""));
		if (!name.is_empty()) {
			loaded_tool_names[name] = true;
			loaded.push_back(name);
		}
	}
	if (!loaded.is_empty()) {
		loaded_tools_revision++;
	}
	const bool has_more = offset + matches.size() < total;
	out["ok"] = true;
	out["code"] = "ok";
	if (matches.is_empty()) {
		if (total > 0 && offset > 0) {
			out["message"] = vformat("offset %d is past the last match (total %d)", offset, total);
		} else {
			out["message"] = query.is_empty() ? "no long-tail tools remain" : "no tool matched; try a broader name such as scene, audio, animation or resource";
		}
	} else if (p_load) {
		out["message"] = vformat("loaded %d tool definition(s) for the next request%s", loaded.size(), has_more ? vformat("; %d more match(es), pass offset=%d", total - offset - matches.size(), offset + matches.size()) : String());
	} else {
		out["message"] = vformat("found %d match(es) for \"%s\"%s", total, query, has_more ? vformat("; next offset=%d", offset + matches.size()) : String());
	}
	out["query"] = query;
	out["tools"] = matches;
	out["loaded"] = loaded;
	out["count"] = loaded.size();
	out["total"] = total;
	out["offset"] = offset;
	out["limit"] = limit;
	out["has_more"] = has_more;
	return out;
}

Dictionary LlmAgent::_call_tool_unguarded(const Dictionary &p_call, const String &p_confirm_token) {
	const String function_name = String(p_call.get("name", ""));
	if (function_name == "tool_search") {
		Dictionary args;
		if (p_call.get("arguments", Variant()).get_type() == Variant::DICTIONARY) {
			args = p_call["arguments"];
		}
		args = normalize_json_value(args);
		return _tool_search(args);
	}
	const String tool_name = _resolve_tool_name(function_name);
	if (tool_name.is_empty()) {
		Dictionary error;
		error["ok"] = false;
		error["code"] = "not_found";
		error["message"] = "unknown tool " + function_name;
		return error;
	}
	Dictionary args;
	if (p_call.get("arguments", Variant()).get_type() == Variant::DICTIONARY) {
		args = p_call["arguments"];
	}
	args = normalize_json_value(args);
	// A model should not have to know the transport-only `include_image`
	// switch. When vision is enabled, a screenshot requested by the LLM is
	// assumed to be visual evidence unless the model explicitly opts out.
	const bool screenshot = tool_name == "editor.view" &&
			String(args.get("action", "")).to_lower() == "screenshot";
	if (_vision_enabled() && screenshot) {
		if (!args.has("include_image")) {
			args["include_image"] = true;
		}
		// Show the same stage boxes the user sees, but only when we know which
		// nodes the last successful scene write touched. The raw PNG on disk
		// stays clean for evidence; the overlay is only on the model's copy.
		if (!last_visual_node_paths.is_empty()) {
			if (!args.has("agent_stage")) {
				args["agent_stage"] = true;
			}
			if (!args.has("node_paths")) {
				args["node_paths"] = last_visual_node_paths.duplicate(true);
			}
		}
	}
	_capture_write_baselines(tool_name, args);
	Dictionary options;
	options["dry_run"] = false;
	options["timeout_ms"] = 600000;
	options["external_call_id"] = String(p_call.get("id", ""));
	options["chat_id"] = chat_id;
	// The user-facing chat writes through the review overlay. Team/subagent
	// writes are already gated by the parent's explicit approval and synthetic
	// chats have no review surface, so they land directly.
	options["stage_writes"] = !ephemeral;
	if (!p_confirm_token.is_empty()) {
		options["confirm_token"] = p_confirm_token;
	}
	tool_call_count++;
	const bool read_only = host != nullptr ? host->is_tool_read_only(tool_name)
										   : _is_read_only_tool_name(tool_name);
	const String read_target = _tool_target_hint(args);
	const String read_key = read_target.is_empty() ? String() : tool_name + "|" + read_target;
	const int *read_seen_ptr = read_key.is_empty() ? nullptr : read_target_counts.getptr(read_key);
	const int read_seen = read_seen_ptr != nullptr ? *read_seen_ptr : 0;
	const bool scene_text_read = (tool_name == "workspace.read" || tool_name == "workspace_read") &&
			_is_scene_text_target(read_target);
	// A .tscn is a scene graph, not a prose file. Let the model read it once for
	// exact text; a second offset read is almost always "read 60 KB in chunks"
	// churn. Point it at scene.query/scene.mutate instead.
	const int repeat_limit = scene_text_read ? 1 : 2;
	const bool block_repeat_read = read_only && write_ok_calls == 0 && read_seen >= repeat_limit;
	// g296: shell reads are a separate loop. `exec.run` with `type x` costs a step
	// and an approval per file and answers nothing workspace.read cannot. After
	// three in a row the next one is refused with the in-process alternative.
	const bool shell_read = tool_name == "exec.run" && _is_shell_read_command(String(args.get("command", "")));
	if (OS::get_singleton() != nullptr && OS::get_singleton()->has_environment("AGENT_DEBUG_SHELL")) {
		print_line(vformat("AGENT_SHELL_CHECK tool=%s cmd=%s read=%s streak=%d",
				tool_name, String(args.get("command", "")).substr(0, 60), shell_read ? "1" : "0", shell_read_streak));
	}
	if (!shell_read) {
		shell_read_streak = 0;
	}
	const bool block_shell_read = shell_read && shell_read_streak >= 3;
	Dictionary result;
	if (block_shell_read) {
		result["ok"] = false;
		result["code"] = "precondition_failed";
		result["message"] = TTR("exec.run has only been reading files for the last {shell_read_streak} calls. Each one costs a step and an approval, and returns what the in-process tools already answer: use workspace.read (path) for one file, workspace.list (path) for a directory, workspace.search (query) to locate a symbol or string, project.setting to inspect project.godot. Keep exec.run for builds, tests, and git; if a shell read is genuinely required, say why in one line.").format(Dictionary({ { "shell_read_streak", shell_read_streak } }));
		Dictionary data;
		data["blocked"] = true;
		data["reason"] = "shell_read_loop";
		data["shell_read_streak"] = shell_read_streak;
		data["next_tools"] = "workspace.read, workspace.list, workspace.search, project.setting";
		result["data"] = data;
	} else if (block_repeat_read) {
		result["ok"] = false;
		result["code"] = "precondition_failed";
		if (scene_text_read) {
			result["message"] = TTR("The scene file was read {read_seen} times without a successful write. Stop reading the .tscn in offset chunks: use scene.query (scene_path, include_properties=false) to inspect the node structure, or write directly with scene.mutate; use workspace.search to locate a node/property. If information is truly missing, say what is missing and stop.").format(Dictionary({ { "read_seen", read_seen } }));
		} else {
			result["message"] = TTR("The same target was read {read_seen} times without a successful write. Stop reading. The next step must call a write tool: for existing files prefer workspace.write (path + content whole-file rewrite, overwrite=true); for open scenes prefer scene.mutate (operation=create, scene_path, parent_path, name). If information is truly missing, say what is missing and stop.").format(Dictionary({ { "read_seen", read_seen } }));
		}
		Dictionary data;
		data["blocked"] = true;
		data["target"] = read_target;
		data["read_count"] = read_seen;
		if (scene_text_read) {
			data["reason"] = "scene_read_budget";
			data["next_tools"] = "scene.query, scene.mutate, workspace.search";
		}
		result["data"] = data;
	} else {
		result = host != nullptr ? host->call_tool_ex(session_id, tool_name, args, options) : Dictionary();
	}
	Dictionary recent_call;
	recent_call["name"] = tool_name;
	recent_call["ok"] = bool(result.get("ok", false));
	recent_call["code"] = String(result.get("code", ""));
	recent_call["message"] = String(result.get("message", ""));
	recent_call["ms"] = int(result.get("elapsed_ms", 0));
	recent_tool_calls.push_back(recent_call);
	if (recent_tool_calls.size() > 24) {
		recent_tool_calls.remove_at(0);
	}
	last_tool_name = tool_name;
	last_tool_ok = bool(result.get("ok", false));
	last_tool_target = read_target;
	if (shell_read && last_tool_ok) {
		shell_read_streak++;
	}
	if (read_only) {
		read_tool_calls++;
		if (last_tool_ok) {
			read_only_streak++;
			if (!read_key.is_empty()) {
				read_target_counts[read_key] = read_seen + 1;
			}
		}
	} else {
		write_tool_calls++;
		if (last_tool_ok) {
			write_ok_calls++;
			read_only_streak = 0;
			// A shell read runs through a write-capable tool, so it must not be the
			// thing that clears its own streak.
			if (!shell_read) {
				shell_read_streak = 0;
			}
			read_target_counts.clear();
		}
	}
	if (bool(result.get("ok", false))) {
		_capture_staged_result(tool_name, result);
		_capture_written_state(tool_name, args, result);
		if (host != nullptr && tool_name.begins_with("scene.") && !host->is_tool_read_only(tool_name)) {
			const Array written_nodes = ExecutionPresentation::node_paths_for_args(args);
			if (!written_nodes.is_empty()) {
				last_visual_node_paths = written_nodes;
			}
		}
	}
	return result;
}

void LlmAgent::_append_tool_result(const Dictionary &p_call, const Dictionary &p_result) {
	Dictionary result = p_result;
	if (host != nullptr && !ephemeral && host->has_hooks("post-tool")) {
		const String code = String(result.get("code", ""));
		// Hooks only see calls that actually reached the runner. Rejections
		// produced before dispatch keep their original, more specific code.
		const bool ran = code != "unknown_tool" && code != "policy_denied" &&
				code != "rejected_by_preference" && code != "confirmation_required" &&
				code != "hook_denied" && code != "hook_failed" && code != "repeat_refused";
		if (ran) {
			Dictionary context;
			context["turn"] = turn_sequence;
			context["step"] = step_count;
			Dictionary call_info;
			call_info["id"] = String(p_call.get("id", ""));
			call_info["name"] = _resolve_tool_name(String(p_call.get("name", "")));
			if (String(call_info["name"]).is_empty()) {
				call_info["name"] = String(p_call.get("name", ""));
			}
			call_info["arguments"] = p_call.get("arguments", Dictionary());
			context["call"] = call_info;
			context["result"] = result;
			const Dictionary hook = host->run_hook_phase("post-tool", context);
			if (!bool(hook.get("ok", false))) {
				ToolResult failed = ToolResult::failure("hook_failed", String(hook.get("message", "post-tool hook failed")));
				result = failed.to_dictionary();
			} else if (bool(hook.get("changed", false))) {
				const Dictionary hook_context = hook.get("context", Dictionary());
				if (hook_context.get("result", Variant()).get_type() == Variant::DICTIONARY) {
					result = hook_context["result"];
				}
				Dictionary rewrite;
				rewrite["phase"] = "post-tool";
				rewrite["hooks"] = hook.get("hooks", Array());
				rewrite["tool"] = call_info["name"];
				rewrite["call_id"] = call_info["id"];
				rewrite["action"] = "replace_result";
				_journal("hook/rewrite", rewrite);
			}
		}
	}
	String tool_output = tool_result_text(result);
	if (result.has("repeat_advisory")) {
		tool_output += "\n\n" + String(result["repeat_advisory"]);
	}
	{
		Dictionary event;
		event["call_id"] = String(p_call.get("id", ""));
		event["tool"] = _resolve_tool_name(String(p_call.get("name", "")));
		if (String(event["tool"]).is_empty()) {
			event["tool"] = String(p_call.get("name", ""));
		}
		event["ok"] = bool(result.get("ok", false));
		event["code"] = String(result.get("code", ""));
		event["message"] = String(result.get("message", "")).substr(0, 180);
		event["output"] = tool_output;
		event["recovered"] = bool(result.get("recovered", false));
		event["elapsed_ms"] = int64_t(result.get("elapsed_ms", 0));
		event["undo_seq"] = int64_t(result.get("undo_seq", 0));
		if (result.get("data", Variant()).get_type() == Variant::DICTIONARY) {
			event["data_keys"] = Dictionary(result["data"]).keys();
		}
		const String result_code = String(event["code"]);
		const bool denied = result_code.ends_with("_denied") || result_code == "unknown_tool" ||
				result_code == "policy_denied" || result_code == "rejected_by_preference" ||
				result_code == "repeat_refused" || result_code == "rejected_by_user" ||
				result_code == "rejected_by_parent" || result_code == "approval_expired";
		if (denied) {
			Dictionary denied_event = event.duplicate(true);
			denied_event["reason"] = String(result.get("message", "")).substr(0, 240);
			_journal("tool/denied", denied_event);
		}
		_journal("tool/result", event);
	}
	if (_vision_enabled() && bool(result.get("ok", false))) {
		Dictionary image = extract_tool_image(result);
		if (bool(image.get("ok", false))) {
			image["tool"] = _resolve_tool_name(String(p_call.get("name", "")));
			if (String(image["tool"]).is_empty()) {
				image["tool"] = String(p_call.get("name", "tool"));
			}
			image["call_id"] = String(p_call.get("id", ""));
			const String base64 = String(image.get("base64", ""));
			if (!base64.is_empty() && journal.is_open()) {
				CoreBind::Marshalls *marshalls = CoreBind::Marshalls::get_singleton();
				if (marshalls != nullptr) {
					const PackedByteArray bytes = marshalls->base64_to_raw(base64);
					const String blob_id = journal.put_blob(bytes);
					if (!blob_id.is_empty()) {
						Dictionary image_event;
						image_event["call_id"] = image["call_id"];
						image_event["tool"] = image["tool"];
						image_event["blobId"] = blob_id;
						image_event["mime"] = String(image.get("mime", "image/png"));
						image_event["width"] = int(image.get("width", 0));
						image_event["height"] = int(image.get("height", 0));
						image_event["bytes"] = bytes.size();
						_journal("tool/image", image_event);
					}
				}
			}
			if (config.max_images_per_turn > 0 && images_sent_turn + pending_images.size() >= config.max_images_per_turn) {
				// The per-turn budget is shared by every step of this ask, so a
				// long screenshot loop cannot keep paying for new images.
				images_dropped_budget++;
			} else {
				if (pending_images.size() >= config.max_images_per_step) {
					// Keep the newest images: a later tool call is usually the
					// evidence the model just asked for. The oldest is reported as
					// dropped so tests can observe the budget being enforced.
					pending_images.remove_at(0);
					images_dropped++;
				}
				pending_images.push_back(image);
			}
		} else if (String(image.get("reason", "")) == "too_large") {
			images_dropped++;
		}
	}
	Dictionary tool_message;
	tool_message["role"] = "tool";
	tool_message["tool_call_id"] = String(p_call.get("id", String()));
	tool_message["content"] = tool_output;
	const String call_id = String(tool_message["tool_call_id"]);
	if (retry_result_slots.has(call_id)) {
		const int slot = retry_result_slots[call_id];
		if (slot >= 0 && slot < messages.size()) {
			messages[slot] = tool_message;
			_journal_snapshot("tool_retry_result");
		}
		if (OS::get_singleton() != nullptr && OS::get_singleton()->has_environment("AGENT_DEBUG_RETRY")) {
			print_line(vformat("AGENT_RETRY slot_replace call=%s slot=%d msgs=%d", call_id, slot, messages.size()));
		}
		retry_result_slots.erase(call_id);
		return;
	}
	_append_message(tool_message);
}

bool LlmAgent::_run_parallel_tool_batch() {
	if (host != nullptr && !ephemeral && host->has_hooks("pre-tool")) {
		// A pre-tool hook may veto an individual call; run the round serially so
		// the durable tool/call -> hook -> tool/result order stays one-by-one.
		Dictionary event;
		event["reason"] = "pre_tool_hook";
		event["count"] = pending_tool_calls.size();
		_journal("tool/parallel_skipped", event);
		return false;
	}
	if (!_can_run_parallel_batch()) {
		return false;
	}
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	if (pool == nullptr) {
		Dictionary event;
		event["reason"] = "no_worker_pool";
		event["count"] = pending_tool_calls.size();
		_journal("tool/parallel_skipped", event);
		return false;
	}
	{
		Dictionary event;
		event["count"] = MIN(config.max_parallel_tool_calls, pending_tool_calls.size());
		_journal("tool/parallel_ready", event);
	}
	const int count = MIN(config.max_parallel_tool_calls, pending_tool_calls.size());
	Array calls;
	for (int i = 0; i < count; i++) {
		calls.push_back(pending_tool_calls[i]);
	}
	{
		Dictionary event;
		event["count"] = count;
		Array names;
		for (int i = 0; i < calls.size(); i++) {
			const String tool_name = _resolve_tool_name(String(Dictionary(calls[i]).get("name", "")));
			names.push_back(tool_name);
			Dictionary call_event;
			call_event["call_id"] = String(Dictionary(calls[i]).get("id", ""));
			call_event["name"] = tool_name;
			call_event["parallel"] = true;
			Dictionary args;
			if (Dictionary(calls[i]).get("arguments", Variant()).get_type() == Variant::DICTIONARY) {
				args = Dictionary(calls[i])["arguments"];
			}
			args = normalize_json_value(args);
			call_event["args_sha256"] = args_digest(args);
			call_event["args_preview"] = JSON::stringify(args, "", false).substr(0, 260);
			_journal("tool/call", call_event);
			Dictionary decision;
			decision["call_id"] = String(Dictionary(calls[i]).get("id", ""));
			decision["tool"] = tool_name;
			decision["action"] = "run";
			decision["source"] = "parallel_read_only";
			decision["code"] = "ok";
			_journal("tool/decision", decision);
		}
		event["tools"] = names;
		_journal("tool/batch", event);
	}

	Vector<ParallelToolJob *> jobs;
	Vector<int64_t> task_ids;
	for (int i = 0; i < calls.size(); i++) {
		const Dictionary call = calls[i];
		ParallelToolJob *job = memnew(ParallelToolJob);
		job->host = host;
		job->session_id = session_id;
		job->tool = _resolve_tool_name(String(call.get("name", "")));
		job->chat_id = chat_id;
		job->call_id = String(call.get("id", ""));
		Dictionary args;
		if (call.get("arguments", Variant()).get_type() == Variant::DICTIONARY) {
			args = call["arguments"];
		}
		job->args = normalize_json_value(args);
		jobs.push_back(job);
		const int64_t task_id = pool->add_task(callable_mp(job, &ParallelToolJob::run), false, "agent_parallel_tool");
		if (task_id < 0) {
			Dictionary failed;
			failed["prepared"] = false;
			failed["result"] = ToolResult::failure("thread_pool_unavailable", "the worker pool refused the parallel tool task").to_dictionary();
			job->outcome = failed;
			task_ids.push_back(-1);
		} else {
			task_ids.push_back(task_id);
		}
	}
	for (int i = 0; i < task_ids.size(); i++) {
		if (task_ids[i] >= 0) {
			pool->wait_for_task_completion(task_ids[i]);
		}
	}
	for (int i = 0; i < jobs.size(); i++) {
		const Dictionary call = calls[i];
		const Dictionary final_result = host->finalize_parallel_tool_body(session_id, jobs[i]->tool,
				jobs[i]->args, jobs[i]->outcome, chat_id);
		// G296: the serial path counts every executed call in _execute_tool(), the
		// parallel path did not count at all, so a read-only batch left
		// tool_call_count behind the real work. A team member that made 30 rounds
		// reported "4 tools" and the report read as if it had been thinking for 26
		// rounds doing nothing.
		tool_call_count++;
		// ...and the same gap hid those calls from every report: recent_tool_calls is
		// what agent.team status and the dock show, so a member whose whole run was
		// parallel reads looked like it had barely touched a tool.
		Dictionary recent_call;
		recent_call["name"] = jobs[i]->tool;
		recent_call["ok"] = bool(final_result.get("ok", false));
		recent_call["code"] = String(final_result.get("code", ""));
		recent_call["message"] = String(final_result.get("message", ""));
		recent_call["ms"] = int(final_result.get("elapsed_ms", 0));
		recent_tool_calls.push_back(recent_call);
		if (recent_tool_calls.size() > 24) {
			recent_tool_calls.remove_at(0);
		}
		_append_tool_result(call, final_result);
		_observe_plan(call, final_result);
		if (!(jobs[i]->tool == "agent.wait" && _wait_result_is_still_running(final_result))) {
			round_progressed = true;
		}
		memdelete(jobs[i]);
	}
	pending_tool_index = count;
	if (pending_tool_index < pending_tool_calls.size()) {
		// The rest of the batch can only contain calls that failed the safety
		// predicate. Run them serially on the main thread.
		_run_pending_tool_calls();
		return true;
	}
	pending_approval.clear();
	pending_confirm_token = String();
	approval_deadline_ms = 0;
	approval_timeout_window_ms = 0;
	_finish_tool_round();
	return true;
}

void LlmAgent::_run_pending_tool_calls() {
	if (_run_parallel_tool_batch()) {
		return;
	}
	while (pending_tool_index < pending_tool_calls.size()) {
		const Variant call_value = pending_tool_calls[pending_tool_index];
		if (call_value.get_type() != Variant::DICTIONARY) {
			pending_tool_index++;
			continue;
		}
		const Dictionary call = call_value;
		const String tool_name = _resolve_tool_name(String(call.get("name", "")));
		{
			Dictionary event;
			event["call_id"] = String(call.get("id", ""));
			event["name"] = tool_name.is_empty() ? String(call.get("name", "")) : tool_name;
			event["resolved"] = !tool_name.is_empty();
			Dictionary args;
			if (call.get("arguments", Variant()).get_type() == Variant::DICTIONARY) {
				args = call["arguments"];
			}
			args = normalize_json_value(args);
			event["args_sha256"] = args_digest(args);
			event["args_preview"] = JSON::stringify(args, "", false).substr(0, 260);
			_journal("tool/call", event);
		}
		const Dictionary classification = _classify_tool_call(call);
		{
			Dictionary event;
			event["call_id"] = String(call.get("id", ""));
			event["tool"] = tool_name;
			event["action"] = bool(classification.get("ok", false)) ? String("run") : String("deny");
			event["source"] = String(classification.get("source", "policy"));
			event["code"] = String(classification.get("code", "ok"));
			_journal("tool/decision", event);
		}
		if (!bool(classification.get("ok", false))) {
			Dictionary rejected;
			rejected["ok"] = false;
			rejected["code"] = String(classification.get("code", "policy_denied"));
			rejected["message"] = String(classification.get("message", "tool call was rejected"));
			if (classification.has("roles")) {
				rejected["roles"] = classification["roles"];
			}
			_append_tool_result(call, rejected);
			_observe_plan(call, rejected);
			pending_tool_index++;
			continue;
		}
		const String preference = _tool_preference(tool_name);
		const bool child_write = ephemeral && !read_only_tools && host != nullptr && !host->is_tool_read_only(tool_name);
		String auto_token;
		if (!pending_confirm_token.is_empty()) {
			// The user (or the per-chat allow preference) already approved this
			// exact pending call. Reuse that issued token for the retry.
			auto_token = pending_confirm_token;
		} else if (preference == "allow" && !child_write) {
			_auto_approve(call, auto_token);
		}
		if (host != nullptr && !ephemeral && host->has_hooks("pre-tool")) {
			Dictionary context;
			context["turn"] = turn_sequence;
			context["step"] = step_count;
			Dictionary call_info;
			call_info["id"] = String(call.get("id", ""));
			call_info["name"] = tool_name;
			Dictionary args;
			if (call.get("arguments", Variant()).get_type() == Variant::DICTIONARY) {
				args = call["arguments"];
			}
			call_info["arguments"] = normalize_json_value(args);
			context["call"] = call_info;
			const Dictionary hook = host->run_hook_phase("pre-tool", context);
			const Dictionary hook_context = hook.get("context", Dictionary());
			if (!bool(hook.get("ok", false)) || bool(hook_context.get("deny", false))) {
				Dictionary denied;
				denied["ok"] = false;
				denied["code"] = !bool(hook.get("ok", false)) ? String("hook_failed") : String(hook_context.get("code", "hook_denied"));
				denied["message"] = !bool(hook.get("ok", false)) ? String(hook.get("message", "pre-tool hook failed")) : String(hook_context.get("message", "the hook denied this call"));
				Dictionary rewrite;
				rewrite["phase"] = "pre-tool";
				rewrite["hooks"] = hook.get("hooks", Array());
				rewrite["tool"] = tool_name;
				rewrite["call_id"] = String(call.get("id", ""));
				rewrite["action"] = "deny";
				_journal("hook/rewrite", rewrite);
				pending_confirm_token = String();
				_append_tool_result(call, denied);
				_observe_plan(call, denied);
				pending_tool_index++;
				continue;
			}
		}
		const Dictionary result = _call_tool(call, auto_token);
		pending_confirm_token = String();

		if (String(result.get("code", "")) == "confirmation_required") {
			Dictionary data;
			if (result.get("data", Variant()).get_type() == Variant::DICTIONARY) {
				data = result["data"];
			}
			String token = String(data.get("confirm_token", ""));
			if (token.is_empty() && host != nullptr && !tool_name.is_empty()) {
				Dictionary args;
				if (call.get("arguments", Variant()).get_type() == Variant::DICTIONARY) {
					args = call["arguments"];
				}
				args = normalize_json_value(args);
				const Dictionary request = host->request_confirmation(session_id, tool_name, args, false);
				if (bool(request.get("ok", false)) && request.get("data", Variant()).get_type() == Variant::DICTIONARY) {
					data = request["data"];
					token = String(data.get("token", ""));
				}
			}
			if (token.is_empty()) {
				// Without a token the model cannot retry; report the failure instead
				// of leaving the loop waiting forever.
				_append_tool_result(call, result);
				_observe_plan(call, result);
				// A wait that could not even be attempted is a failure the model
				// has to see and act on; count it instead of letting it loop.
				round_progressed = true;
				pending_tool_index++;
				continue;
			}
			pending_confirm_token = token;
			pending_approval.clear();
			pending_approval["tool"] = tool_name.is_empty() ? String(call.get("name", "")) : tool_name;
			pending_approval["args"] = call.get("arguments", Dictionary());
			pending_approval["call_id"] = String(call.get("id", ""));
			pending_approval["message"] = String(result.get("message", "this tool requires confirmation"));
			pending_approval["reason"] = String(data.get("action", "write"));
			if (child_write) {
				pending_approval["parent_approval"] = true;
				pending_approval["actor"] = "team_lead";
				pending_approval["child_id"] = chat_id;
				pending_approval["scope_tools"] = host->subagent_write_tools(chat_id);
				pending_approval["scope_paths"] = host->subagent_write_paths(chat_id);
			}
			int64_t expires_in_ms = MAX(1, int64_t(data.get("expires_in_ms", 60000)));
			if (config.approval_timeout_ms > 0) {
				expires_in_ms = MIN(expires_in_ms, int64_t(config.approval_timeout_ms));
			}
			approval_timeout_window_ms = int(expires_in_ms);
			pending_approval["expires_in_ms"] = expires_in_ms;
			approval_deadline_ms = (OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0) +
					uint64_t(expires_in_ms);
			phase = PHASE_WAITING_APPROVAL;
			status = "waiting_approval";
			{
				Dictionary event;
				event["call_id"] = String(pending_approval.get("call_id", ""));
				event["tool"] = String(pending_approval.get("tool", ""));
				event["action"] = String(pending_approval.get("reason", ""));
				event["expires_in_ms"] = expires_in_ms;
				event["parent_approval"] = bool(pending_approval.get("parent_approval", false));
				_journal("approval/asked", event);
			}
			revision++;
			return;
		}

		_append_tool_result(call, result);
		_observe_plan(call, result);
		if (!(tool_name == "agent.wait" && _wait_result_is_still_running(result))) {
			round_progressed = true;
		}
		pending_tool_index++;
	}

	pending_approval.clear();
	pending_confirm_token = String();
	approval_deadline_ms = 0;
	approval_timeout_window_ms = 0;
	_finish_tool_round();
}

void LlmAgent::_finish_tool_round() {
	if (OS::get_singleton() != nullptr && OS::get_singleton()->has_environment("AGENT_DEBUG_RETRY")) {
		print_line(vformat("AGENT_RETRY finish_tool_round index=%d total=%d steps=%d slots=%d",
				pending_tool_index, pending_tool_calls.size(), step_count, retry_result_slots.size()));
	}
	if (OS::get_singleton() != nullptr && OS::get_singleton()->has_environment("AGENT_DEBUG_STEPS")) {
		// Profiling hook for "N steps, M tools" reports: shows whether a round paid
		// for a real tool, a rejected call, or nothing at all.
		print_line(vformat("AGENT_STEP_ROUND progress=%s wait_rounds=%d index=%d total=%d calls=%d",
				round_progressed ? "yes" : "no", wait_rounds, pending_tool_index,
				pending_tool_calls.size(), tool_call_count));
	}
	if (round_progressed) {
		step_count++;
		wait_rounds = 0;
	} else {
		// G296: a round that only observed "the child is still running" is not a
		// tool round the budget should pay for. The cap keeps a child that never
		// finishes from holding the turn open forever.
		static constexpr int kMaxFreeWaitRounds = 40;
		wait_rounds++;
		if (wait_rounds >= kMaxFreeWaitRounds) {
			step_count++;
			wait_rounds = 0;
		}
	}
	round_progressed = false;
	// A completed tool round is real progress; the truncation retry budget is
	// per stuck streak, not per session.
	truncation_streak = 0;
	if (!config.auto_continue) {
		phase = PHASE_DONE;
		status = "paused";
		revision++;
		return;
	}
	if (step_count >= config.max_steps) {
		// G293: one extra request with tools omitted. The step budget bounds
		// tool rounds, not the user's right to read what happened. The turn is
		// not counted as a step, so `max_steps` keeps meaning "tool rounds".
		if (config.summary_turn && !summary_turn_used) {
			summary_turn_used = true;
			summary_only = true;
			revision++;
			_start_request();
			return;
		}
		phase = PHASE_DONE;
		status = "max_steps";
		revision++;
		return;
	}
	if (config.plan_auto && host != nullptr) {
		const Dictionary task = host->get_task_store().snapshot(session_id);
		const Dictionary decision = plan_runner.before_continue(task);
		const String action = String(decision.get("action", "continue"));
		if (action == "stop") {
			phase = PHASE_DONE;
			status = String(decision.get("reason", "plan_stopped"));
			revision++;
			return;
		}
		if (action == "nudge") {
			Dictionary message;
			message["role"] = "system";
			message["content"] = String(decision.get("message", ""));
			_append_message(message);
		}
	}
	if (pause_requested) {
		// Stop between steps, never in the middle of a streamed response or a
		// partially executed tool round. The transcript is already consistent;
		// resume can send the next request exactly where this one stopped.
		pause_requested = false;
		paused = true;
		paused_at_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
		phase = PHASE_DONE;
		status = "paused_by_user";
		revision++;
		return;
	}
	if (step_count < config.max_steps) {
		_claim_next_step_input();
	}
	_start_request();
}

void LlmAgent::_capture_written_state(const String &p_tool_name, const Dictionary &p_args,
		const Dictionary &p_result) {
	if (!_tool_touches_files(p_tool_name) || _resource_action(p_tool_name) != "write") {
		return;
	}
	Vector<String> paths;
	if (p_tool_name == "workspace.apply_patch" &&
			p_args.get("patch", Variant()).get_type() == Variant::STRING) {
		_scan_patch_target_paths(String(p_args["patch"]), paths);
	} else {
		_scan_resource_args(p_args, paths);
	}
	_scan_resource_result(p_result, paths);
	HashMap<String, bool> seen;
#ifdef TOOLS_ENABLED
	EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
	bool action_open = false;
#endif
	for (int i = 0; i < paths.size(); i++) {
		const String path = paths[i];
		if (path.is_empty() || seen.has(path)) {
			continue;
		}
		seen[path] = true;
		// The immediate "before" state is the previous write's after-image when
		// this chat wrote the same file twice; the original baseline is only the
		// first write's before-image. Editor undo needs the former.
		Dictionary before;
		const Dictionary *previous = _find_resource_baseline(resource_after, path);
		if (previous == nullptr) {
			previous = _find_resource_baseline(resource_baselines, path);
		}
		if (previous != nullptr) {
			before = previous->duplicate(true);
		}
		Dictionary state;
		bool exists = false;
		String text;
		const bool text_supported = _diff_is_text_path(path);
		if (text_supported) {
			text = _read_text_for_diff(path, exists);
		} else {
			exists = _file_exists_for_diff(path);
		}
		state["exists"] = exists;
		state["text"] = text;
		state["text_supported"] = text_supported;
		resource_after[path] = state;

#ifdef TOOLS_ENABLED
		const bool staged = host != nullptr && host->has_staged_file(session_id, path);
		if (undo_redo != nullptr && host != nullptr && text_supported && !staged && !before.is_empty() &&
				(bool(before.get("exists", false)) != exists ||
						String(before.get("text", "")) != text)) {
			if (!action_open) {
				undo_redo->create_action(TTR("Agent write: ") + p_tool_name,
						UndoRedo::MERGE_DISABLE, nullptr, false, true);
				action_open = true;
			}
			undo_redo->add_do_method(host, "apply_file_state_for_undo", path, exists, text);
			undo_redo->add_undo_method(host, "apply_file_state_for_undo", path,
					bool(before.get("exists", false)), String(before.get("text", "")));
		}
#endif
	}
#ifdef TOOLS_ENABLED
	if (action_open) {
		// The tool already wrote the file, so commit the action without executing
		// its do-method again. Ctrl+Z now has a real editor transaction to undo.
		undo_redo->commit_action(false);
	}
#endif
}

Dictionary LlmAgent::revert_writes() {
	Array files;
	int reverted = 0;
	int skipped = 0;
	int failed = 0;
	Vector<String> paths;
	for (const KeyValue<String, Dictionary> &entry : resource_baselines) {
		paths.push_back(entry.key);
	}
	for (int i = 0; i < paths.size(); i++) {
		const String path = paths[i];
		const Dictionary *baseline = _find_resource_baseline(resource_baselines, path);
		Dictionary item;
		item["path"] = path;
		if (baseline == nullptr) {
			item["ok"] = false;
			item["reason"] = "no_baseline";
			files.push_back(item);
			skipped++;
			continue;
		}
		if (host != nullptr && host->has_staged_file(session_id, path)) {
			// Staged content never touched the project. Dropping the overlay is
			// the whole revert; do not compare against or rewrite the disk.
			host->discard_staged_files(session_id, path);
			item["ok"] = true;
			item["reason"] = "staged_discarded";
			files.push_back(item);
			reverted++;
			resource_reverted[path] = true;
			resource_baselines.erase(path);
			resource_after.erase(path);
			continue;
		}
		if (!bool(baseline->get("text_supported", false))) {
			item["ok"] = false;
			item["reason"] = "binary";
			files.push_back(item);
			skipped++;
			continue;
		}
		const Dictionary *after = _find_resource_baseline(resource_after, path);
		if (after == nullptr) {
			item["ok"] = false;
			item["reason"] = "no_written_state";
			files.push_back(item);
			skipped++;
			continue;
		}
		bool current_exists = false;
		const String current_text = _read_text_for_diff(path, current_exists);
		if (current_exists != bool(after->get("exists", false)) ||
				current_text != String(after->get("text", ""))) {
			// Do not clobber a file the user or another tool changed after the
			// agent's write. The bar remains so the user can decide manually.
			item["ok"] = false;
			item["reason"] = "changed_after_write";
			files.push_back(item);
			skipped++;
			continue;
		}
		bool write_ok = true;
		if (bool(baseline->get("exists", false))) {
			Ref<FileAccess> file = FileAccess::open(path, FileAccess::WRITE);
			if (file.is_valid()) {
				file->store_string(String(baseline->get("text", "")));
			} else {
				write_ok = false;
			}
		} else if (current_exists) {
			write_ok = DirAccess::remove_absolute(path) == OK;
		}
		if (!write_ok) {
			item["ok"] = false;
			item["reason"] = "write_failed";
			files.push_back(item);
			failed++;
			continue;
		}
		item["ok"] = true;
		files.push_back(item);
		reverted++;
		resource_reverted[path] = true;
		resource_baselines.erase(path);
		resource_after.erase(path);
	}
	Dictionary out;
	out["ok"] = failed == 0 && skipped == 0;
	out["reverted"] = reverted;
	out["skipped"] = skipped;
	out["failed"] = failed;
	out["files"] = files;
	revision++;
	return out;
}

Dictionary LlmAgent::keep_writes() {
	Array files;
	int applied = 0;

	HashMap<String, bool> staged_paths;
	if (host != nullptr && !session_id.is_empty()) {
		const Array staged = host->list_staged_files(session_id);
		for (int i = 0; i < staged.size(); i++) {
			staged_paths[String(staged[i])] = true;
		}
	}

	if (!staged_paths.is_empty()) {
		const Dictionary stage_result = host->apply_staged_files(session_id);
		if (!bool(stage_result.get("ok", false))) {
			Dictionary out = stage_result;
			out["ok"] = false;
			out["applied"] = 0;
			out["files"] = files;
			return out;
		}
#ifdef TOOLS_ENABLED
		EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
		bool action_open = false;
		if (undo_redo != nullptr) {
			for (const KeyValue<String, bool> &staged_entry : staged_paths) {
				const String path = staged_entry.key;
				const Dictionary *before = _find_resource_baseline(resource_baselines, path);
				const Dictionary *after = _find_resource_baseline(resource_after, path);
				if (before == nullptr || after == nullptr || !bool(before->get("text_supported", false))) {
					continue;
				}
				const bool before_exists = bool(before->get("exists", false));
				const bool after_exists = bool(after->get("exists", false));
				const String before_text = String(before->get("text", ""));
				const String after_text = String(after->get("text", ""));
				if (before_exists == after_exists && before_text == after_text) {
					continue;
				}
				if (!action_open) {
					undo_redo->create_action(TTR("Agent write: staged changes"),
							UndoRedo::MERGE_DISABLE, nullptr, false, true);
					action_open = true;
				}
				undo_redo->add_do_method(host, "apply_file_state_for_undo", path, after_exists, after_text);
				undo_redo->add_undo_method(host, "apply_file_state_for_undo", path, before_exists, before_text);
			}
		}
		if (action_open) {
			// The staged files were written by apply_staged_files above. Commit
			// without running the do-method a second time.
			undo_redo->commit_action(false);
		}
#endif
	}

	Vector<String> paths;
	for (const KeyValue<String, Dictionary> &entry : resource_baselines) {
		paths.push_back(entry.key);
	}
	for (int i = 0; i < paths.size(); i++) {
		const String path = paths[i];
		Dictionary item;
		item["path"] = path;
		item["ok"] = true;
		item["staged"] = staged_paths.has(path);
		files.push_back(item);
		resource_applied[path] = true;
		resource_baselines.erase(path);
		applied++;
	}
	Dictionary out;
	out["ok"] = true;
	out["applied"] = applied;
	out["files"] = files;
	revision++;
	return out;
}

void LlmAgent::_execute_tool_calls(const Array &p_calls) {
	Dictionary assistant;
	assistant["role"] = "assistant";
	if (!assistant_text.is_empty()) {
		assistant["content"] = assistant_text;
	}
	Array tool_calls;
	for (int i = 0; i < p_calls.size(); i++) {
		if (p_calls[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary call = p_calls[i];
		Dictionary entry;
		entry["id"] = String(call.get("id", String("call_") + itos(i)));
		entry["type"] = "function";
		Dictionary function;
		function["name"] = String(call.get("name", ""));
		const String raw = String(call.get("raw", ""));
		function["arguments"] = raw.is_empty() ? JSON::stringify(call.get("arguments", Dictionary())) : raw;
		entry["function"] = function;
		tool_calls.push_back(entry);
	}
	if (!tool_calls.is_empty()) {
		assistant["tool_calls"] = tool_calls;
	}
	_append_message(assistant);

	// Images from the previous round were already sent in the request that
	// produced this assistant message. Start a fresh visual batch.
	pending_images.clear();
	pending_user_attachments.clear();
	pending_tool_calls = p_calls;
	pending_tool_index = 0;
	retry_result_slots.clear();
	pending_approval.clear();
	pending_confirm_token = String();
	approval_deadline_ms = 0;
	approval_timeout_window_ms = 0;
	phase = PHASE_STREAMING;
	status = "executing";
	revision++;
	_run_pending_tool_calls();
}

void LlmAgent::_capture_write_baselines(const String &p_tool_name, const Dictionary &p_args) {
	if (!_tool_touches_files(p_tool_name) || _resource_action(p_tool_name) != "write") {
		return;
	}
	Vector<String> paths;
	if (p_tool_name == "workspace.apply_patch" &&
			p_args.get("patch", Variant()).get_type() == Variant::STRING) {
		_scan_patch_target_paths(String(p_args["patch"]), paths);
	} else {
		_scan_resource_args(p_args, paths);
	}
	for (int i = 0; i < paths.size(); i++) {
		const String path = paths[i];
		if (path.is_empty()) {
			continue;
		}
		// A new write makes an earlier revert obsolete: the path is again part
		// of the current pending change set. It also has to leave the applied
		// set, otherwise the review bar would hide the fresh change.
		resource_reverted.erase(path);
		resource_applied.erase(path);
		if (resource_baselines.has(path)) {
			continue;
		}
		Dictionary baseline;
		bool exists = false;
		String text;
		if (_diff_is_text_path(path)) {
			text = _read_text_for_diff(path, exists);
		} else {
			exists = _file_exists_for_diff(path);
		}
		baseline["exists"] = exists;
		baseline["text"] = text;
		baseline["text_supported"] = _diff_is_text_path(path);
		resource_baselines[path] = baseline;
	}
}

void LlmAgent::_capture_staged_result(const String &p_tool_name, const Dictionary &p_result) {
	if (!_tool_touches_files(p_tool_name) || _resource_action(p_tool_name) != "write") {
		return;
	}
	const Array staged_files = _staged_files_from_result(p_result);
	for (int i = 0; i < staged_files.size(); i++) {
		if (staged_files[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary staged = staged_files[i];
		const String path = String(staged.get("path", "")).strip_edges();
		if (path.is_empty()) {
			continue;
		}
		resource_reverted.erase(path);
		resource_applied.erase(path);
		if (resource_baselines.has(path)) {
			continue;
		}
		Dictionary baseline;
		baseline["exists"] = bool(staged.get("before_exists", false));
		baseline["text"] = String(staged.get("before_text", ""));
		baseline["text_supported"] = _diff_is_text_path(path);
		resource_baselines[path] = baseline;
	}
}

Dictionary LlmAgent::_call_tool(const Dictionary &p_call, const String &p_confirm_token) {
	const String function_name = String(p_call.get("name", ""));
	const String tool_name = _resolve_tool_name(function_name);
	if (tool_name.is_empty()) {
		return _call_tool_unguarded(p_call, p_confirm_token);
	}
	const Variant args_value = p_call.get("arguments", Variant());
	const RepeatGuard::Observation observation = repeat_guard.observe(tool_name, args_value);
	if (observation.decision == RepeatGuard::Decision::Refuse) {
		Dictionary refused = ToolResult::failure("repeat_refused", observation.note).to_dictionary();
		refused["repeat_refused"] = true;
		refused["repeat_count"] = observation.count;
		return refused;
	}
	Dictionary result = _call_tool_unguarded(p_call, p_confirm_token);
	if (observation.decision == RepeatGuard::Decision::Advisory) {
		result["repeat_advisory"] = observation.note;
		result["repeat_count"] = observation.count;
	}
	return result;
}

Dictionary LlmAgent::_classify_tool_call(const Dictionary &p_call) const {
	// One pre-flight classifier shared by the serial and parallel paths, so a
	// tool is rejected for the same reason regardless of how it was scheduled.
	Dictionary out;
	const String function_name = String(p_call.get("name", ""));
	const String tool_name = _resolve_tool_name(function_name);
	out["tool"] = tool_name;
	out["ok"] = true;
	out["code"] = "ok";
	out["source"] = "policy";
	if (tool_name.is_empty()) {
		out["ok"] = false;
		out["code"] = "unknown_tool";
		out["source"] = "resolve";
		out["message"] = TTR("The model called an unresolvable tool name \"{function_name}\"; the function name must be the tool name with dots replaced by underscores (for example workspace.write -> workspace_write).").format(Dictionary({ { "function_name", function_name } }));
		out["fix"] = "Use the tool name from the request schema; replace dots with underscores in the function name.";
		return out;
	}
	// tool_search is a kernel meta-tool, not a registry entry: it must remain
	// callable even when the current role policy would hide the tools it finds.
	if (tool_name == "tool_search") {
		out["source"] = "kernel";
		return out;
	}
	if (!_team_allows(tool_name)) {
		out["ok"] = false;
		out["code"] = "policy_denied";
		out["source"] = "team";
		out["message"] = "tool is not allowed by the project team policy for the current role set";
		if (host != nullptr) {
			out["roles"] = host->chat_team_roles(chat_id);
		}
		return out;
	}
	if (_tool_preference(tool_name) == "deny") {
		out["ok"] = false;
		out["code"] = "rejected_by_preference";
		out["source"] = "preference";
		out["message"] = "tool rejected by the saved per-chat preference";
		return out;
	}
	return out;
}

bool LlmAgent::_auto_approve(const Dictionary &p_call, String &r_token) {
	r_token = String();
	if (host == nullptr) {
		return false;
	}
	const String tool_name = _resolve_tool_name(String(p_call.get("name", "")));
	if (tool_name.is_empty()) {
		return false;
	}
	Dictionary args;
	if (p_call.get("arguments", Variant()).get_type() == Variant::DICTIONARY) {
		args = p_call["arguments"];
	}
	args = normalize_json_value(args);
	const Dictionary request = host->request_confirmation(session_id, tool_name, args, false);
	if (!bool(request.get("ok", false))) {
		return false;
	}
	const Dictionary data = request.get("data", Dictionary());
	r_token = String(data.get("token", ""));
	return true;
}

bool LlmAgent::_can_run_parallel_batch() {
	if (config.max_parallel_tool_calls <= 1 || pending_tool_index != 0 || pending_tool_calls.size() < 2 ||
			host == nullptr || session_id.is_empty() || !pending_confirm_token.is_empty()) {
		Dictionary event;
		event["count"] = pending_tool_calls.size();
		event["index"] = pending_tool_index;
		event["max"] = config.max_parallel_tool_calls;
		event["session"] = session_id;
		event["confirm"] = !pending_confirm_token.is_empty();
		if (pending_tool_calls.size() >= 2) {
			_journal("tool/parallel_skipped", event);
		}
		return false;
	}
	const int limit = MIN(config.max_parallel_tool_calls, pending_tool_calls.size());
	for (int i = 0; i < limit; i++) {
		if (pending_tool_calls[i].get_type() != Variant::DICTIONARY) {
			return false;
		}
		const Dictionary call = pending_tool_calls[i];
		const Dictionary classification = _classify_tool_call(call);
		if (!bool(classification.get("ok", false))) {
			return false;
		}
		const String tool_name = String(classification.get("tool", ""));
		Dictionary args;
		if (call.get("arguments", Variant()).get_type() == Variant::DICTIONARY) {
			args = call["arguments"];
		}
		args = normalize_json_value(args);
		if (repeat_guard.peek(tool_name, args).decision != RepeatGuard::Decision::Silent) {
			return false;
		}
		if (ephemeral && !read_only_tools && !host->is_tool_read_only(tool_name)) {
			return false;
		}
		const Dictionary policy = host->tool_policy(session_id, tool_name);
		if (!bool(policy.get("visible", false)) || !bool(policy.get("read_only", false)) ||
				!bool(policy.get("parallel_safe", false)) ||
				String(policy.get("thread", "main")) != "worker" ||
				bool(policy.get("requires_confirmation", false))) {
			Dictionary event;
			event["tool"] = tool_name;
			event["policy"] = policy;
			event["ephemeral"] = ephemeral;
			event["read_only"] = read_only_tools;
			_journal("tool/parallel_skipped", event);
			return false;
		}
	}
	return true;
}

bool LlmAgent::_team_allows(const String &p_tool) const {
	if (host == nullptr) {
		return true;
	}
	if (read_only_tools && !host->is_tool_read_only(p_tool) &&
			!host->is_subagent_orchestration_tool(chat_id, p_tool)) {
		return false;
	}
	return host->team_policy_allows_roles(host->chat_team_roles(chat_id), p_tool);
}

String LlmAgent::_tool_preference(const String &p_tool) const {
	if (host == nullptr || chat_id.is_empty()) {
		return String();
	}
	const Dictionary preferences = host->chat_tool_preferences(chat_id);
	const String mode = String(preferences.get(p_tool, "")).strip_edges().to_lower();
	return (mode == "allow" || mode == "deny") ? mode : String();
}

} // namespace agent
