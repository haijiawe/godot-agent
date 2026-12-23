/**************************************************************************/
/*  view_projector.cpp                                                    */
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

// ViewProjector (C2): state/cards/resources projections and journal restore.
// C2 split from llm_agent.cpp: method definitions for LlmAgent live in sibling
// translation units; llm_agent.h remains the single class declaration.
#include "agent_host.h"
#include "goal/goal_model.h"
#include "llm/core_tools.inc"
#include "llm/llm_agent.h"
#include "llm/llm_cache.h"
#include "llm/llm_providers.h"
#include "llm/message_content_util.h"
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
Dictionary LlmAgent::describe() const {
	Dictionary out = config.describe();
	out["capabilities"] = capabilities();
	out["phase"] = phase_name();
	out["busy"] = is_busy();
	out["status"] = status;
	return out;
}

Dictionary LlmAgent::configure(const Dictionary &p_options) {
	if (p_options.has("endpoint")) {
		config.endpoint = String(p_options["endpoint"]).strip_edges();
	}
	if (p_options.has("api_key")) {
		config.api_key = String(p_options["api_key"]);
	}
	if (p_options.has("model")) {
		config.model = String(p_options["model"]).strip_edges();
	}
	if (p_options.has("fallback_model")) {
		config.fallback_model = String(p_options["fallback_model"]).strip_edges();
	}
	if (p_options.has("provider")) {
		config.provider = String(p_options["provider"]).strip_edges();
		const LlmProviderInfo *provider = find_llm_provider(config.provider);
		if (provider != nullptr) {
			if (!p_options.has("api_style")) {
				config.api_style = provider->api_style;
			}
			if (!p_options.has("api_key_env")) {
				config.api_key_env = provider->key_env;
			}
			if (!p_options.has("api_key_required")) {
				config.api_key_required = provider->requires_key;
			}
		} else if (config.provider == "custom") {
			if (!p_options.has("api_style")) {
				config.api_style = "openai";
			}
			if (!p_options.has("api_key_env")) {
				config.api_key_env = String();
			}
			if (!p_options.has("api_key_required")) {
				config.api_key_required = true;
			}
		}
	}
	if (p_options.has("api_style")) {
		const String style = String(p_options["api_style"]).strip_edges().to_lower();
		config.api_style = style == "anthropic" ? "anthropic" : "openai";
	}
	if (p_options.has("api_key_env")) {
		config.api_key_env = String(p_options["api_key_env"]).strip_edges();
	}
	if (p_options.has("retry_policy")) {
		const String policy = String(p_options["retry_policy"]).strip_edges().to_lower();
		config.retry_policy = (policy == "never" || policy == "always") ? policy : String("default");
	}
	if (p_options.has("reasoning_effort")) {
		// Pass the provider's own level token through (auto/low/medium/high/
		// xhigh/max/…). Coercing anything outside low|medium|high silently
		// downgraded the levels the upstream advertises.
		config.reasoning_effort = String(p_options["reasoning_effort"]).strip_edges().to_lower();
		if (config.reasoning_effort.is_empty()) {
			config.reasoning_effort = String("auto");
		}
	}
	if (p_options.has("api_key_required")) {
		config.api_key_required = bool(p_options["api_key_required"]);
	}
	if (p_options.has("fallback_models")) {
		const Variant raw_chain = p_options["fallback_models"];
		config.fallback_models.clear();
		if (raw_chain.get_type() == Variant::ARRAY) {
			const Array chain = raw_chain;
			for (int i = 0; i < chain.size() && config.fallback_models.size() < 4; i++) {
				const String candidate = String(chain[i]).strip_edges();
				if (candidate.is_empty() || candidate == config.model || config.fallback_models.has(candidate)) {
					continue;
				}
				config.fallback_models.push_back(candidate);
			}
		}
	}
	if (p_options.has("model_routes")) {
		const Variant raw_routes = p_options["model_routes"];
		if (raw_routes.get_type() == Variant::DICTIONARY) {
			const Dictionary routes = raw_routes;
			config.model_routes.clear();
			const char *route_keys[] = { "plan", "execute", "vision" };
			for (int i = 0; i < 3; i++) {
				if (!routes.has(route_keys[i])) {
					continue;
				}
				const String route_model = String(routes[route_keys[i]]).strip_edges();
				if (!route_model.is_empty()) {
					config.model_routes[route_keys[i]] = route_model;
				}
			}
		}
	}
	if (p_options.has("max_steps")) {
		// G296: a team lead spends steps on spawn/approve/poll before it gets to
		// verify; 64 was the point where the G296 run2 lead ran out mid-repair.
		config.max_steps = CLAMP(int(p_options["max_steps"]), 1, 192);
	}
	if (p_options.has("max_tokens")) {
		config.max_tokens = CLAMP(int(p_options["max_tokens"]), 64, 65536);
	}
	if (p_options.has("context_tokens")) {
		config.context_tokens = CLAMP(int(p_options["context_tokens"]), 256, 128000);
	}
	if (p_options.has("max_parallel_tool_calls")) {
		config.max_parallel_tool_calls = CLAMP(int(p_options["max_parallel_tool_calls"]), 1, 8);
	}
	if (p_options.has("max_requests_per_minute")) {
		const int next_limit = CLAMP(int(p_options["max_requests_per_minute"]), 0, 120);
		if (next_limit != config.max_requests_per_minute) {
			rate_window_start_ms = 0;
			rate_window_count = 0;
		}
		config.max_requests_per_minute = next_limit;
	}
	if (p_options.has("timeout_sec")) {
		config.timeout_sec = CLAMP(double(p_options["timeout_sec"]), 5.0, 600.0);
	}
	if (p_options.has("vision_mode")) {
		const String mode = String(p_options["vision_mode"]).strip_edges().to_lower();
		config.vision_mode = (mode == "never" || mode == "always") ? mode : String("auto");
	}
	if (p_options.has("max_images_per_step")) {
		config.max_images_per_step = CLAMP(int(p_options["max_images_per_step"]), 0, 8);
	}
	if (p_options.has("max_images_per_turn")) {
		config.max_images_per_turn = CLAMP(int(p_options["max_images_per_turn"]), 0, 64);
	}
	if (p_options.has("cache_enabled")) {
		config.cache_enabled = bool(p_options["cache_enabled"]);
	}
	if (p_options.has("cache_ttl_sec")) {
		config.cache_ttl_sec = CLAMP(int(p_options["cache_ttl_sec"]), 0, 86400);
	}
	if (p_options.has("cache_max_entries")) {
		config.cache_max_entries = CLAMP(int(p_options["cache_max_entries"]), 0, 256);
		if (cache != nullptr) {
			cache->trim(config.cache_max_entries);
		}
	}
	if (p_options.has("auto_continue")) {
		config.auto_continue = bool(p_options["auto_continue"]);
	}
	if (p_options.has("plan_auto")) {
		config.plan_auto = bool(p_options["plan_auto"]);
	}
	if (p_options.has("wind_down_steps")) {
		config.wind_down_steps = CLAMP(int(p_options["wind_down_steps"]), 0, 8);
	}
	if (p_options.has("summary_turn")) {
		config.summary_turn = bool(p_options["summary_turn"]);
	}
	if (p_options.has("model_summarizer")) {
		config.model_summarizer = bool(p_options["model_summarizer"]);
	}
	if (p_options.has("max_truncation_retries")) {
		config.max_truncation_retries = CLAMP(int(p_options["max_truncation_retries"]), 0, 8);
	}
	if (p_options.has("acceptance_gate")) {
		config.acceptance_gate = bool(p_options["acceptance_gate"]);
	}
	if (p_options.has("max_acceptance_retries")) {
		config.max_acceptance_retries = CLAMP(int(p_options["max_acceptance_retries"]), 0, 8);
	}
	if (p_options.has("max_repair_rounds")) {
		config.max_repair_rounds = CLAMP(int(p_options["max_repair_rounds"]), 0, 12);
	}
	if (p_options.has("input_usd_per_mtok")) {
		config.input_usd_per_mtok = CLAMP(double(p_options["input_usd_per_mtok"]), 0.0, 100000.0);
	}
	if (p_options.has("output_usd_per_mtok")) {
		config.output_usd_per_mtok = CLAMP(double(p_options["output_usd_per_mtok"]), 0.0, 100000.0);
	}
	if (p_options.has("max_turn_cost_usd")) {
		config.max_turn_cost_usd = CLAMP(double(p_options["max_turn_cost_usd"]), 0.0, 1000000.0);
	}
	if (p_options.has("max_session_cost_usd")) {
		config.max_session_cost_usd = CLAMP(double(p_options["max_session_cost_usd"]), 0.0, 1000000.0);
	}
	if (p_options.has("max_turn_tokens")) {
		config.max_turn_tokens = CLAMP(int(p_options["max_turn_tokens"]), 0, 100000000);
	}
	if (p_options.has("max_session_tokens")) {
		config.max_session_tokens = CLAMP(int(p_options["max_session_tokens"]), 0, 100000000);
	}
	if (p_options.has("approval_timeout_ms")) {
		config.approval_timeout_ms = CLAMP(int(p_options["approval_timeout_ms"]), 0, 3600000);
	}
	if (p_options.has("capabilities")) {
		const Variant raw_capabilities = p_options["capabilities"];
		if (raw_capabilities.get_type() == Variant::DICTIONARY) {
			const Dictionary input = raw_capabilities;
			capability_override.clear();
			if (input.has("tools") && input["tools"].get_type() == Variant::BOOL) {
				capability_override["tools"] = input["tools"];
			}
			if (input.has("vision") && input["vision"].get_type() == Variant::BOOL) {
				capability_override["vision"] = input["vision"];
			}
			if (input.has("context_window")) {
				const Variant window = input["context_window"];
				if (window.get_type() == Variant::INT || window.get_type() == Variant::FLOAT) {
					capability_override["context_window"] = CLAMP(int(window), 256, 2000000);
				}
			}
			if (!capability_override.is_empty()) {
				capability_override["source"] = "override";
				capability_override["matched"] = "configure";
			}
		}
	}
	if (config.api_key.is_empty() && !config.api_key_env.is_empty() && OS::get_singleton() != nullptr) {
		const String env_key = OS::get_singleton()->get_environment(config.api_key_env);
		if (!env_key.is_empty()) {
			config.api_key = env_key;
		}
	}
	// Accept a base URL from either the UI or an API caller. This keeps old
	// settings that stopped at `/v1` working after the settings refactor.
	config.endpoint = llm_chat_endpoint(config.endpoint, config.api_style);
	plan_runner.configure(config.plan_auto, config.max_repair_rounds);
	request_model = String();
	routed_model = String();
	fallback_used = false;
	status = config.is_configured() ? "configured" : "not_configured";
	revision++;
	return describe();
}

Dictionary LlmAgent::capabilities() const {
	Dictionary out;
	out["tools"] = true;
	out["vision"] = true;
	out["context_window"] = 0;
	out["source"] = "assumed";
	out["matched"] = "";

	struct Preset {
		const char *needle;
		bool tools;
		bool vision;
		int context_window;
	};
	// Conservative presets, matched by substring against the lowercased model
	// id. They are hints for the UI and for auto-vision; they do not change the
	// request shape beyond vision gating. Unknown models keep the pre-G109
	// behavior (assume tools + vision) so custom gateways do not silently lose
	// screenshots.
	static const Preset presets[] = {
		{ "gpt-4o", true, true, 128000 },
		{ "gpt-4.1", true, true, 1047576 },
		{ "gpt-4-vision", true, true, 128000 },
		{ "gpt-4-turbo", true, true, 128000 },
		{ "gpt-4", true, false, 8192 },
		{ "gpt-3.5", true, false, 16385 },
		{ "claude", true, true, 200000 },
		{ "gemini", true, true, 1048576 },
		{ "qwen2.5-vl", true, true, 131072 },
		{ "qwen3-vl", true, true, 131072 },
		{ "qwen2-vl", true, true, 131072 },
		{ "qwen-vl", true, true, 131072 },
		{ "qwen", true, false, 131072 },
		{ "deepseek", true, false, 131072 },
		{ "glm-4v", true, true, 131072 },
		{ "glm", true, false, 131072 },
		{ "llava", true, true, 32768 },
		{ "internvl", true, true, 32768 },
		{ "minicpm-v", true, true, 32768 },
		{ "vision", true, true, 131072 },
		{ "doubao", true, false, 131072 },
	};

	const String model = config.model.to_lower();
	for (const Preset &preset : presets) {
		if (model.find(preset.needle) < 0) {
			continue;
		}
		out["tools"] = preset.tools;
		out["vision"] = preset.vision;
		out["context_window"] = preset.context_window;
		out["source"] = "builtin";
		out["matched"] = preset.needle;
		break;
	}

	if (!capability_override.is_empty()) {
		if (capability_override.has("tools")) {
			out["tools"] = capability_override["tools"];
		}
		if (capability_override.has("vision")) {
			out["vision"] = capability_override["vision"];
		}
		if (capability_override.has("context_window")) {
			out["context_window"] = capability_override["context_window"];
		}
		out["source"] = "override";
		out["matched"] = "configure";
	}
	return out;
}

Dictionary LlmAgent::state() const {
	Dictionary out = describe();
	out["session_id"] = session_id;
	out["step_count"] = step_count;
	out["retry_count"] = retry_count;
	if (retry_pending) {
		Dictionary retry;
		retry["active"] = true;
		retry["attempt"] = retry_count;
		retry["max"] = retry_max;
		retry["reason"] = retry_reason;
		const uint64_t now_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
		retry["delay_ms"] = retry_at_ms > now_ms ? int(retry_at_ms - now_ms) : 0;
		out["retry"] = retry;
	}
	out["fallback_model"] = config.fallback_model;
	out["fallback_models"] = _fallback_chain();
	out["request_model"] = !request_model.is_empty() ? request_model
													 : (!routed_model.is_empty() ? routed_model : config.model);
	out["fallback_used"] = fallback_used;
	out["model_routes"] = config.model_routes.duplicate();
	out["max_steps"] = config.max_steps;
	out["max_parallel_tool_calls"] = config.max_parallel_tool_calls;
	out["steer_pending"] = pending_steer_count();
	out["steer_pending_items"] = pending_steer_items();
	out["steps_left"] = MAX(0, config.max_steps - step_count);
	out["wind_down_steps"] = config.wind_down_steps;
	out["summary_turn"] = config.summary_turn;
	out["max_truncation_retries"] = config.max_truncation_retries;
	out["truncation_streak"] = truncation_streak;
	out["acceptance_gate"] = config.acceptance_gate;
	out["acceptance_ok"] = acceptance_ok;
	out["acceptance_retries"] = acceptance_retries;
	out["max_acceptance_retries"] = config.max_acceptance_retries;
	out["acceptance_unmet"] = acceptance_unmet;
	out["summary_only"] = summary_only;
	out["dropped_summary_tool_calls"] = dropped_summary_tool_calls;
	out["max_requests_per_minute"] = config.max_requests_per_minute;
	if (config.max_requests_per_minute <= 0) {
		out["rate_limit_remaining"] = -1;
	} else {
		const uint64_t now_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
		const bool fresh = rate_window_start_ms == 0 || now_ms < rate_window_start_ms ||
				now_ms - rate_window_start_ms >= 60000;
		out["rate_limit_remaining"] = MAX(0, config.max_requests_per_minute - (fresh ? 0 : rate_window_count));
	}
	out["tool_call_count"] = tool_call_count;
	out["read_tool_calls"] = read_tool_calls;
	out["write_tool_calls"] = write_tool_calls;
	out["write_ok_calls"] = write_ok_calls;
	out["read_only_streak"] = read_only_streak;
	out["shell_read_streak"] = shell_read_streak;
	out["last_tool_name"] = last_tool_name;
	out["last_tool_target"] = last_tool_target;
	out["last_tool_ok"] = last_tool_ok;
	if (status == "max_steps" || status == "done:summary") {
		out["stop_summary"] = _stop_summary_text();
		out["summary_requested_tools"] = Array();
		Array requested;
		for (int i = 0; i < summary_requested_tools.size(); i++) {
			requested.push_back(summary_requested_tools[i]);
		}
		out["summary_requested_tools"] = requested;
	}
	out["tool_schema_count"] = tool_schema_count;
	out["recent_tool_calls"] = recent_tool_calls.duplicate(true);
	out["max_images_per_step"] = config.max_images_per_step;
	out["max_images_per_turn"] = config.max_images_per_turn;
	out["images_sent"] = images_sent;
	out["images_sent_last"] = images_sent_last;
	out["attachments_sent"] = attachments_sent;
	out["attachments_sent_last"] = attachments_sent_last;
	out["images_sent_turn"] = images_sent_turn;
	out["images_dropped"] = images_dropped;
	out["images_dropped_budget"] = images_dropped_budget;
	out["images_pending"] = pending_images.size();
	out["visual_node_paths"] = last_visual_node_paths.duplicate(true);
	out["images_budget_remaining"] = config.max_images_per_turn > 0
			? MAX(0, config.max_images_per_turn - images_sent_turn - pending_images.size())
			: -1;
	out["vision_enabled"] = _vision_enabled();
	out["prompt_tokens"] = prompt_tokens;
	out["completion_tokens"] = completion_tokens;
	out["session_prompt_tokens"] = session_prompt_tokens + prompt_tokens;
	out["session_completion_tokens"] = session_completion_tokens + completion_tokens;
	out["session_cost_usd"] = session_cost_usd + _turn_cost_usd();
	out["subagent_prompt_tokens"] = subagent_prompt_tokens;
	out["subagent_completion_tokens"] = subagent_completion_tokens;
	out["subagent_total_tokens"] = subagent_prompt_tokens + subagent_completion_tokens;
	out["subagent_cost_usd"] = subagent_cost_usd;
	out["budget_exceeded"] = _budget_exceeded();
	out["max_turn_cost_usd"] = config.max_turn_cost_usd;
	out["max_session_cost_usd"] = config.max_session_cost_usd;
	out["max_turn_tokens"] = config.max_turn_tokens;
	out["max_session_tokens"] = config.max_session_tokens;
	out["approval_timeout_ms"] = config.approval_timeout_ms;
	out["approval_expired_count"] = approval_expired_count;
	out["paused"] = paused;
	out["pausing"] = pause_requested;
	const Array team_roles = host != nullptr ? host->chat_team_roles(chat_id) : Array();
	out["team_roles"] = team_roles;
	out["team_role"] = team_roles.is_empty() ? String() : String(team_roles[0]);
	if (host != nullptr) {
		const Dictionary policy = host->team_policy_state();
		out["team_policy_loaded"] = bool(policy.get("loaded", false));
		out["team_policy_valid"] = bool(policy.get("valid", true));
		out["team_default_role"] = String(policy.get("default_role", ""));
	}
	out["cache_hit_last"] = cache_hit_last;
	out["cache_saved_prompt_tokens"] = cache_saved_prompt_tokens;
	out["cache_saved_completion_tokens"] = cache_saved_completion_tokens;
	if (cache != nullptr) {
		out["cache"] = cache->stats();
	}
	out["finish_reason"] = finish_reason;
	out["last_error"] = last_error;
	out["assistant_text"] = assistant_text;
	out["messages"] = messages.size();
	out["pending_approval"] = pending_approval.duplicate();
	if (!pending_approval.is_empty()) {
		Dictionary pending = out["pending_approval"];
		pending["timeout_ms"] = approval_timeout_window_ms;
		pending["expires_in_ms"] = approval_timeout_window_ms;
		pending["deadline_ms"] = int64_t(approval_deadline_ms);
		out["pending_approval"] = pending;
	}
	out["approvals"] = approvals.duplicate(true);
	out["trace"] = turn_trace.duplicate(true);
	out["cost"] = _cost_summary();
	out["context"] = context_info.duplicate(true);
	out["resources"] = resources();
	Dictionary task;
	if (host != nullptr) {
		task = host->get_task_store().snapshot(session_id);
	}
	out["plan"] = plan_runner.status(task);
	if (host != nullptr) {
		out["chat_id"] = chat_id;
		out["chat_title"] = chat_id.is_empty() ? host->chat_active_title() : host->chat_title(chat_id);
		out["tool_preferences"] = host->chat_tool_preferences(chat_id);
	}
	return out;
}

static inline void _projection_mix(uint64_t &r_sig, uint64_t p_value) {
	r_sig ^= p_value + 0x9e3779b97f4a7c15ULL + (r_sig << 6) + (r_sig >> 2);
}

uint64_t LlmAgent::_resources_signature(uint64_t &r_host_generation) const {
	// A1: O(messages) scalar fingerprint over everything resources() reads. Tool
	// result contents are folded by length plus their first/middle/last
	// characters, so a 2 MB result does not get hashed on every dock refresh.
	uint64_t sig = 1469598103934665603ULL;
	r_host_generation = host != nullptr ? host->get_tool_cache_generation() : 0;
	_projection_mix(sig, r_host_generation);
	_projection_mix(sig, uint64_t(messages.size()));
	for (int i = 0; i < messages.size(); i++) {
		if (messages[i].get_type() != Variant::DICTIONARY) {
			_projection_mix(sig, 0x51ed270b);
			continue;
		}
		const Dictionary message = messages[i];
		const String role = String(message.get("role", ""));
		_projection_mix(sig, (uint64_t(role.length()) << 32) ^ uint64_t(role.length() > 0 ? role.unicode_at(0) : 0));
		const Variant content_val = message.get("content", Variant());
		const String content = content_val.get_type() == Variant::STRING ? String(content_val) : String();
		uint64_t content_sig = uint64_t(content.length());
		if (!content.is_empty()) {
			content_sig ^= uint64_t(content.unicode_at(0)) << 20;
			content_sig ^= uint64_t(content.unicode_at(content.length() >> 1)) << 40;
			content_sig ^= uint64_t(content.unicode_at(content.length() - 1)) << 56;
		} else if (content_val.get_type() == Variant::ARRAY) {
			content_sig ^= uint64_t(Array(content_val).size()) << 16 | 0xa77;
		}
		_projection_mix(sig, content_sig);
		_projection_mix(sig, uint64_t(String(message.get("tool_call_id", "")).hash()));
		const Variant calls_val = message.get("tool_calls", Variant());
		if (calls_val.get_type() == Variant::ARRAY) {
			const Array calls = calls_val;
			_projection_mix(sig, uint64_t(calls.size()));
			for (int c = 0; c < calls.size(); c++) {
				if (calls[c].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary call = calls[c];
				const Dictionary function = call.get("function", Dictionary());
				_projection_mix(sig, uint64_t(String(call.get("id", "")).hash()));
				_projection_mix(sig, uint64_t(String(function.get("name", "")).hash()));
				const Variant raw_args = function.get("arguments", Variant());
				const uint64_t args_sig = raw_args.get_type() == Variant::STRING ? uint64_t(String(raw_args).length()) + 0x10000 : uint64_t(raw_args.get_type());
				_projection_mix(sig, args_sig);
			}
		}
	}
	_projection_mix(sig, uint64_t(resource_baselines.size()));
	_projection_mix(sig, uint64_t(resource_applied.size()));
	_projection_mix(sig, uint64_t(resource_reverted.size()));
	for (const KeyValue<String, Dictionary> &E : resource_baselines) {
		_projection_mix(sig, uint64_t(E.key.hash()));
		_projection_mix(sig, uint64_t(E.value.get("text", String()).hash()));
	}
	// C2: the signature is pure memory. After-images captured when a write landed
	// replace the old per-entry mtime/size stat calls, so `state()` never touches
	// the filesystem.
	for (const KeyValue<String, Dictionary> &E : resource_after) {
		_projection_mix(sig, uint64_t(E.key.hash()));
		_projection_mix(sig, uint64_t(E.value.get("exists", false)));
		_projection_mix(sig, uint64_t(E.value.get("text", String()).hash()));
	}
	for (const KeyValue<String, bool> &E : resource_applied) {
		_projection_mix(sig, uint64_t(E.key.hash()));
	}
	for (const KeyValue<String, bool> &E : resource_reverted) {
		_projection_mix(sig, uint64_t(E.key.hash()));
	}
	if (host != nullptr && !session_id.is_empty()) {
		const Array staged = host->list_staged_files(session_id);
		_projection_mix(sig, uint64_t(staged.size()));
		for (int i = 0; i < staged.size(); i++) {
			_projection_mix(sig, uint64_t(String(staged[i]).hash()));
		}
	}
	return sig;
}

Array LlmAgent::resources() const {
	ScopedMetricTimer metric_timer("llm_resources_ms");
	uint64_t host_generation = 0;
	const uint64_t signature = _resources_signature(host_generation);
	if (resources_cache_valid && signature == resources_cache_signature && host_generation == resources_cache_host_generation) {
		return resources_cache;
	}
	// Provider function name -> canonical tool name, built once per rebuild
	// instead of one O(tool list) scan per tool call.
	HashMap<String, String> tool_name_map;
	if (host != nullptr && !session_id.is_empty()) {
		const Array defs = host->list_tools_for_session(session_id);
		for (int i = 0; i < defs.size(); i++) {
			if (defs[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const String name = String(Dictionary(defs[i]).get("name", ""));
			if (!name.is_empty()) {
				tool_name_map.insert(_function_name(name), name);
			}
		}
	}
	Array out;
	Dictionary by_path;
	Dictionary call_tools;
	Dictionary call_paths;
	for (int i = 0; i < messages.size(); i++) {
		if (messages[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = messages[i];
		const String role = String(message.get("role", ""));
		if (role == "assistant") {
			if (message.get("tool_calls", Variant()).get_type() != Variant::ARRAY) {
				continue;
			}
			const Array calls = message["tool_calls"];
			for (int c = 0; c < calls.size(); c++) {
				if (calls[c].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary call = calls[c];
				const String call_id = String(call.get("id", ""));
				const Dictionary function = call.get("function", Dictionary());
				const String function_name = String(function.get("name", ""));
				String tool_name = _resolve_tool_name_cached(function_name, tool_name_map);
				if (tool_name.is_empty()) {
					tool_name = function_name;
				}
				if (!call_id.is_empty()) {
					call_tools[call_id] = tool_name;
				}
				if (!_tool_touches_files(tool_name)) {
					continue;
				}
				Dictionary args;
				const Variant raw_args = function.get("arguments", Variant());
				if (raw_args.get_type() == Variant::DICTIONARY) {
					args = raw_args;
				} else if (raw_args.get_type() == Variant::STRING) {
					JSON json;
					if (json.parse(String(raw_args)) == OK && json.get_data().get_type() == Variant::DICTIONARY) {
						args = json.get_data();
					}
				}
				Vector<String> paths;
				_scan_resource_args(args, paths);
				Dictionary seen;
				for (int p = 0; p < paths.size(); p++) {
					const String path = paths[p];
					if (seen.has(path)) {
						continue;
					}
					seen[path] = true;
					_record_resource(out, by_path, path, tool_name);
				}
				if (!call_id.is_empty()) {
					call_paths[call_id] = seen;
				}
			}
			continue;
		}
		if (role != "tool") {
			continue;
		}
		const String call_id = String(message.get("tool_call_id", ""));
		if (call_id.is_empty() || !call_tools.has(call_id)) {
			continue;
		}
		const String tool_name = String(call_tools[call_id]);
		if (!_tool_touches_files(tool_name)) {
			continue;
		}
		const String content = String(message.get("content", ""));
		// A result can echo an entire source file; cap what we parse so a large
		// tool payload never turns a panel refresh into a full-document walk.
		if (content.is_empty() || content.length() > 2 * 1024 * 1024) {
			continue;
		}
		JSON json;
		if (json.parse(content) != OK) {
			continue;
		}
		Vector<String> paths;
		_scan_resource_result(json.get_data(), paths);
		Dictionary seen;
		if (call_paths.has(call_id)) {
			seen = call_paths[call_id];
		}
		for (int p = 0; p < paths.size(); p++) {
			const String path = paths[p];
			if (seen.has(path)) {
				continue;
			}
			seen[path] = true;
			_record_resource(out, by_path, path, tool_name);
		}
		call_paths[call_id] = seen;
	}
	// Attach a real before/after diff to write entries. The baseline was
	// captured immediately before dispatch, so this is evidence, not a
	// reconstruction from the current file after the fact.
	for (int i = 0; i < out.size(); i++) {
		if (out[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		Dictionary entry = out[i];
		if (String(entry.get("action", "")) != "write") {
			continue;
		}
		const String path = String(entry.get("path", ""));
		if (resource_applied.has(path)) {
			entry["applied"] = true;
			out[i] = entry;
			continue;
		}
		if (resource_reverted.has(path)) {
			entry["reverted"] = true;
			out[i] = entry;
			continue;
		}
		const Dictionary *baseline = _find_resource_baseline(resource_baselines, path);
		if (baseline == nullptr) {
			entry["diff_available"] = false;
			out[i] = entry;
			continue;
		}
		const bool text_supported = bool(baseline->get("text_supported", false));
		// C2: projections never touch the filesystem. The after-image was captured
		// in memory when the write landed (`_capture_written_state` -> resource_after),
		// so the line diff is computed from that snapshot instead of re-reading the
		// file on every `state()`/`resources()` rebuild. Paths restored from an
		// older session without an after-image stay undiffed.
		const Dictionary *after = _find_resource_baseline(resource_after, path);
		if (after == nullptr) {
			entry["diff_available"] = false;
			out[i] = entry;
			continue;
		}
		const bool after_exists = bool(after->get("exists", false));
		const String after_text = String(after->get("text", ""));
		entry["diff_available"] = true;
		entry["before_exists"] = bool(baseline->get("exists", false));
		entry["after_exists"] = after_exists;
		entry["staged"] = host != nullptr && host->has_staged_file(session_id, path);
		entry["diff_supported"] = false;
		if (text_supported) {
			Array ops;
			int added = 0;
			int removed = 0;
			const String before_text = String(baseline->get("text", ""));
			if (_build_line_diff(before_text, after_text, ops, added, removed)) {
				entry["diff_supported"] = true;
				entry["diff"] = ops;
				entry["added"] = added;
				entry["removed"] = removed;
			} else {
				entry["diff_reason"] = "too_large";
			}
		} else {
			entry["diff_reason"] = "binary";
		}
		out[i] = entry;
	}
	// Most recently touched first; the panel is a working set, not a log.
	for (int i = 0, j = out.size() - 1; i < j; i++, j--) {
		const Variant tmp = out[i];
		out[i] = out[j];
		out[j] = tmp;
	}
	if (out.size() > 50) {
		out.resize(50);
	}
	resources_cache = out;
	resources_cache_signature = signature;
	resources_cache_host_generation = host_generation;
	resources_cache_valid = true;
	return out;
}

Array LlmAgent::cards() const {
	Dictionary aliases;
	HashMap<String, String> tool_name_map;
	if (host != nullptr && !session_id.is_empty()) {
		const Array defs = host->list_tools_for_session(session_id);
		for (int i = 0; i < defs.size(); i++) {
			if (defs[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const String name = String(Dictionary(defs[i]).get("name", ""));
			if (!name.is_empty()) {
				tool_name_map.insert(_function_name(name), name);
			}
		}
	}
	for (int i = 0; i < messages.size(); i++) {
		if (messages[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = messages[i];
		if (message.get("tool_calls", Variant()).get_type() != Variant::ARRAY) {
			continue;
		}
		const Array calls = message["tool_calls"];
		for (int c = 0; c < calls.size(); c++) {
			if (calls[c].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary function = Dictionary(calls[c]).get("function", Dictionary());
			const String function_name = String(function.get("name", ""));
			if (function_name.is_empty()) {
				continue;
			}
			const String tool_name = _resolve_tool_name_cached(function_name, tool_name_map);
			if (!tool_name.is_empty()) {
				aliases[function_name] = tool_name;
			}
		}
	}
	Dictionary task;
	Dictionary tool_capabilities;
	if (host != nullptr) {
		task = host->get_task_store().snapshot(session_id);
		tool_capabilities = host->tool_capabilities();
	}
	Array cards = ChatPresentation::build(messages, state(), task, approvals, aliases, tool_capabilities);
	// A turn in flight has no assistant message yet, so the transcript would sit
	// still until the stream settles. dsh renders the partial answer and the
	// reasoning while they arrive; mirror that with two live cards that the
	// stored message replaces once the turn completes.
	if (phase == PHASE_STREAMING) {
		if (!assistant_reasoning.strip_edges().is_empty()) {
			Dictionary think;
			think["kind"] = "reasoning";
			think["role"] = "assistant";
			think["title"] = String::utf8("Think");
			think["content"] = assistant_reasoning;
			think["status"] = "streaming";
			think["collapsed"] = true;
			think["live"] = true;
			cards.push_back(think);
		} else if (assistant_text.is_empty()) {
			// Before the first token nothing used to appear: the reader sent a
			// message and watched an empty transcript until the turn settled.
			// dsh keeps a running row in place from the moment the stream starts,
			// so show the same seat with a placeholder until reasoning or text
			// replaces it.
			Dictionary think;
			think["kind"] = "reasoning";
			think["role"] = "assistant";
			think["title"] = String::utf8("Think");
			think["content"] = String();
			think["placeholder"] = TTR("Waiting for the model to respond...");
			think["status"] = "streaming";
			think["collapsed"] = true;
			think["live"] = true;
			cards.push_back(think);
		}
		if (!assistant_text.is_empty()) {
			Dictionary draft;
			draft["kind"] = "message";
			draft["role"] = "assistant";
			draft["title"] = "Agent";
			draft["content"] = assistant_text;
			draft["status"] = "streaming";
			draft["live"] = true;
			cards.push_back(draft);
		}
	}
	if (retry_pending) {
		// dsh schedules retries and shows them: attempt, delay and the failure
		// that caused it, in the transcript instead of a silent wait.
		const uint64_t now_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
		const int delay_left = retry_at_ms > now_ms ? int((retry_at_ms - now_ms + 999) / 1000) : 0;
		Dictionary retry;
		retry["kind"] = "retry";
		retry["role"] = "system";
		retry["title"] = String::utf8("Retrying");
		retry["content"] = vformat("%d/%d", retry_count, retry_max) + String::utf8(" · ") +
				itos(delay_left) + String::utf8("s · ") +
				(retry_reason.is_empty() ? String("stream failed") : retry_reason);
		retry["status"] = "retrying";
		retry["attempt"] = retry_count;
		retry["delay_left"] = delay_left;
		cards.push_back(retry);
	}
	if (phase == PHASE_FAILED && !last_error.is_empty()) {
		// dsh keeps the failure in the transcript, not only in a status line: a
		// turn that dies mid-run has to say so where the reader is looking.
		// ChatPresentation may already have rendered this turn's failure from
		// history; appending a second card would show the same red box twice.
		bool has_error_card = false;
		for (int i = 0; i < cards.size(); i++) {
			if (cards[i].get_type() == Variant::DICTIONARY &&
					String(Dictionary(cards[i]).get("kind", "")) == "error") {
				has_error_card = true;
				break;
			}
		}
		if (!has_error_card) {
			Dictionary err;
			err["kind"] = "error";
			err["role"] = "system";
			err["title"] = "Turn failed";
			err["content"] = last_error;
			err["status"] = "error";
			cards.push_back(err);
		}
	}
	return cards;
}

void LlmAgent::_clear_state() {
	stream.cancel();
	_stop_summarizer();
	repeat_guard.reset();
	if (!loaded_tool_names.is_empty()) {
		loaded_tool_names.clear();
		loaded_tools_revision++;
	}
	phase = PHASE_IDLE;
	status = "reset";
	revision++;
	last_error = String();
	assistant_text = String();
	finish_reason = String();
	retry_pending = false;
	retry_at_ms = 0;
	retry_max = 0;
	retry_reason = String();
	retry_count = 0;
	messages.clear();
	approvals.clear();
	context_info.clear();
	last_runtime_context_hash = String();
	last_runtime_context_text = String();
	last_compaction_signature = String();
	journal.close();
	turn_sequence = 0;
	resource_baselines.clear();
	resource_after.clear();
	resource_reverted.clear();
	resource_applied.clear();
	pending_tool_calls.clear();
	pending_tool_index = 0;
	pending_approval.clear();
	pending_confirm_token = String();
	team_write_ready = false;
	approval_deadline_ms = 0;
	approval_timeout_window_ms = 0;
	approval_expired_count = 0;
	pause_requested = false;
	paused = false;
	paused_at_ms = 0;
	pending_images.clear();
	pending_user_attachments.clear();
	last_visual_node_paths.clear();
	accumulator.clear();
	step_count = 0;
	summary_only = false;
	summary_turn_used = false;
	dropped_summary_tool_calls = 0;
	summary_requested_tools.clear();
	acceptance_retries = 0;
	acceptance_ok = -1;
	acceptance_unmet = false;
	retry_count = 0;
	request_model = String();
	routed_model = String();
	fallback_used = false;
	rate_window_start_ms = 0;
	rate_window_count = 0;
	prompt_tokens = 0;
	completion_tokens = 0;
	session_prompt_tokens = 0;
	session_completion_tokens = 0;
	session_cost_usd = 0.0;
	subagent_prompt_tokens = 0;
	subagent_completion_tokens = 0;
	subagent_cost_usd = 0.0;
	turn_trace.clear();
	_reset_turn_tool_state();
	chat_id = String();
	cache_hit_pending = false;
	cache_hit_last = false;
	cache_saved_prompt_tokens = 0;
	cache_saved_completion_tokens = 0;
	active_cache_key = String();
	plan_runner.reset();
}

void LlmAgent::_restore_inbox_from_journal() {
	std::lock_guard<std::mutex> lock(next_step_mutex);
	next_step_queue.clear();
	if (!journal.is_open()) {
		return;
	}
	const Array records = journal.events(4000, 0);
	for (int i = 0; i < records.size(); i++) {
		if (records[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary record = records[i];
		if (String(record.get("type", "")) != "agent/inbox") {
			continue;
		}
		const Variant payload_value = record.get("data", Variant());
		if (payload_value.get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary payload = payload_value;
		// Unknown targets are skipped rather than guessed: putting a message in
		// the wrong queue changes when the model sees it.
		if (String(payload.get("target", "")) != "next-step") {
			continue;
		}
		const int start = CLAMP(int(payload.get("start", 0)), 0, next_step_queue.size());
		const int removed = MAX(0, int(payload.get("removed", 0)));
		for (int r = 0; r < removed && start < next_step_queue.size(); r++) {
			next_step_queue.remove_at(start);
		}
		const Variant inserted_value = payload.get("inserted", Variant());
		if (inserted_value.get_type() != Variant::ARRAY) {
			continue;
		}
		const Array inserted = inserted_value;
		for (int row = 0; row < inserted.size(); row++) {
			if (inserted[row].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary entry = inserted[row];
			Dictionary message;
			message["role"] = "user";
			message["content"] = String(entry.get("text", ""));
			message["steering"] = true;
			message["inbox_id"] = String(entry.get("id", ""));
			if (entry.has("source")) {
				message["source"] = entry["source"];
			}
			if (entry.has("at")) {
				message["inbox_at"] = entry["at"];
			}
			if (entry.get("attachments", Variant()).get_type() == Variant::ARRAY) {
				const Array attachments = entry["attachments"];
				message["images"] = journal.resolve_attachments(attachments);
			}
			next_step_queue.insert(start + row, message);
		}
	}
}

void LlmAgent::load_messages(const Array &p_messages, const Array &p_approvals, const String &p_chat_id) {
	_clear_state();
	chat_id = p_chat_id.is_empty() && host != nullptr ? host->chat_active_id() : p_chat_id;
	messages = p_messages.duplicate(true);
	approvals = p_approvals.duplicate(true);
	status = messages.is_empty() ? "reset" : "restored";
	_initialize_journal();
	// An empty cache is an explicit state, not a crash: the user cleared this
	// conversation, or a reset handed us the same chat id with nothing in it. If
	// the event log still holds the old turns the projection below would bring
	// them back, so the stale log is dropped instead of resurrecting messages the
	// user deleted. A store that failed to load arrives here with a fresh chat id,
	// which never matches an old journal, so crash recovery is unaffected.
	if (messages.is_empty() && journal.is_open() && journal.has_user_message()) {
		journal.clear();
		_initialize_journal();
		revision++;
		return;
	}
	if (journal.is_open() && journal.has_user_message()) {
		Array projected = journal.project_messages();
		if (!projected.is_empty()) {
			// The projection carries model content; the cache still carries
			// crash-repair flags for tool rows written before the event log was
			// complete. Merge those flags and record them as events so the next
			// projection does not need the cache again.
			for (int i = 0; i < projected.size(); i++) {
				if (projected[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				Dictionary message = projected[i];
				if (String(message.get("role", "")) != "tool" || bool(message.get("recovered", false))) {
					continue;
				}
				const String call_id = String(message.get("tool_call_id", ""));
				for (int j = 0; j < p_messages.size(); j++) {
					if (p_messages[j].get_type() != Variant::DICTIONARY) {
						continue;
					}
					const Dictionary cached = p_messages[j];
					if (String(cached.get("role", "")) == "tool" && String(cached.get("tool_call_id", "")) == call_id && bool(cached.get("recovered", false))) {
						message["recovered"] = true;
						projected[i] = message;
						Dictionary event;
						event["callId"] = call_id;
						event["reason"] = "cache_repair";
						journal.append("tool/recovered", event, 0, 0);
						break;
					}
				}
			}
			messages = projected;
			status = "restored";
		}
	} else if (journal.is_open() && !messages.is_empty()) {
		// One-time bridge for chats that predate the full event log. After this
		// row the journal is the projection source; ChatStore stays the UI cache.
		Dictionary payload;
		payload["messages"] = messages.duplicate(true);
		payload["source"] = "chat_store";
		journal.append("session/import", payload, 0, 0);
	}
	_journal_repair_notice();
	revision++;
}

} // namespace agent
