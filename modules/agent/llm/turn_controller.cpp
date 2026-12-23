/**************************************************************************/
/*  turn_controller.cpp                                                   */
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

// TurnController (C2): LLM turn state machine, request start, retry, stream finish, poll/cancel.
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

Array LlmAgent::_snapshot_messages() {
	if (compaction_message_offset <= 0) {
		Array plain = messages.duplicate(true);
		for (int i = 0; i < plain.size(); i++) {
			if (plain[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			Dictionary message = plain[i];
			const Variant images = message.get("images", Variant());
			if (images.get_type() == Variant::ARRAY && !Array(images).is_empty()) {
				message["images"] = _persist_attachments(images);
				plain[i] = message;
			}
		}
		return plain;
	}
	// A compacted session must not snapshot the full transcript back into the
	// baseline: that would resurrect the turns the summary already replaces.
	// Drop exactly the non-runtime prefix that ContextBuilder folded, then pin
	// the original request so a restart still knows the session objective.
	Array out;
	int remaining = compaction_message_offset;
	Dictionary pinned;
	bool has_pinned = false;
	for (int i = 0; i < messages.size(); i++) {
		if (messages[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		Dictionary message = messages[i];
		const String role = String(message.get("role", ""));
		if (ContextBuilder::is_runtime_context(message)) {
			continue;
		}
		if (i == 0 && role == "system") {
			out.push_back(message);
			continue;
		}
		if (remaining > 0) {
			if (!has_pinned && role == "user") {
				pinned = message.duplicate(true);
				has_pinned = true;
			}
			remaining--;
			continue;
		}
		const Variant images = message.get("images", Variant());
		if (images.get_type() == Variant::ARRAY && !Array(images).is_empty()) {
			message["images"] = _persist_attachments(images);
		}
		out.push_back(message);
	}
	if (has_pinned) {
		if (out.size() > 0 && out[0].get_type() == Variant::DICTIONARY && String(Dictionary(out[0]).get("role", "")) == "system") {
			pinned["pinned"] = true;
			pinned["pinned_reason"] = "original_request";
			out.insert(1, pinned);
		} else {
			pinned["pinned"] = true;
			pinned["pinned_reason"] = "original_request";
			out.insert(0, pinned);
		}
	}
	return out;
}

void LlmAgent::_start_summarizer(const Array &p_history) {
	if (!_summarizer_enabled() || summary_agent != nullptr) {
		return;
	}
	const int MAX_TRANSCRIPT_CHARS = 24000;
	String transcript;
	int included = 0;
	for (int i = 0; i < p_history.size(); i++) {
		if (p_history[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = p_history[i];
		const String role = String(message.get("role", ""));
		if (role == "system" || bool(message.get("runtime_context", false))) {
			continue;
		}
		String text = String(message.get("content", ""));
		if (text.length() > 4000) {
			text = text.substr(0, 4000) + "…";
		}
		if (role == "assistant") {
			const Array calls = message.get("tool_calls", Array());
			Vector<String> names;
			for (int j = 0; j < calls.size(); j++) {
				if (calls[j].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary call = Dictionary(calls[j]).get("function", Dictionary());
				const String name = String(Dictionary(call).get("name", ""));
				if (!name.is_empty()) {
					names.push_back(name);
				}
			}
			if (!names.is_empty()) {
				text += "\n[tool calls: " + String(", ").join(names) + "]";
			}
		}
		const String line = "[" + role + "]\n" + text + "\n\n";
		if (transcript.length() + line.length() > MAX_TRANSCRIPT_CHARS) {
			transcript += "[transcript truncated]\n";
			break;
		}
		transcript += line;
		included++;
	}
	if (transcript.strip_edges().is_empty()) {
		return;
	}
	summary_agent = new LlmAgent(nullptr, nullptr);
	summary_agent->config = config;
	summary_agent->config.max_steps = 1;
	// Reasoning models spend part of the completion budget on hidden thinking
	// before writing the summary; a 512-token cap can leave the body empty.
	summary_agent->config.max_tokens = CLAMP(config.max_tokens * 4, 2048, 4096);
	summary_agent->config.context_tokens = MAX(4096, MIN(config.context_tokens, 16000));
	summary_agent->config.max_parallel_tool_calls = 1;
	summary_agent->config.auto_continue = false;
	summary_agent->config.plan_auto = false;
	summary_agent->config.summary_turn = false;
	summary_agent->config.acceptance_gate = false;
	summary_agent->config.model_summarizer = false;
	summary_agent->ephemeral = true;
	// Do not inherit the main agent prompt: tool rules and turn-completion
	// instructions make a summarizer answer the transcript or describe budgets
	// instead of compressing it.
	summary_agent->system_prompt = String::utf8(
			"你是上下文压缩器，只做信息压缩，不执行任务、不回复对话。"
			"把给定对话压缩成供另一个 Agent 继续工作的摘要，使用对话本身的语言。"
			"保留：用户目标、已确认决策、改过的文件与路径、工具结果的关键事实、失败与报错、未完成事项、下一步。"
			"不要编造，不要寒暄，不要 Markdown 标题，不要解释你在做什么，只输出摘要正文。");
	Array seed;
	Dictionary transcript_message;
	transcript_message["role"] = "user";
	transcript_message["content"] = "Conversation transcript:\n\n" + transcript;
	seed.push_back(transcript_message);
	summary_agent->load_messages(seed, Array(), chat_id + "#summary");
	// load_messages() clears transient state, so text-only mode is set after it.
	summary_agent->summary_only = true;
	summary_inflight = true;
	summary_started = false;
	summary_start_at_ms = (OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0) + 800;
	summary_deadline_ms = 0;
	summary_target_seq = journal.compacted_through();
	Dictionary event;
	event["messages"] = included;
	event["chars"] = transcript.length();
	event["target_seq"] = summary_target_seq;
	_journal("compaction/model_started", event);
}

void LlmAgent::_poll_summarizer() {
	if (summary_agent == nullptr) {
		return;
	}
	// One provider request at a time: the compact summary waits for the main
	// turn to be idle rather than competing for quota and rate limits.
	if (is_busy()) {
		return;
	}
	const uint64_t now = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
	if (!summary_started) {
		// Do not compete with the main request for the same provider quota.
		if (is_busy() || now < summary_start_at_ms) {
			return;
		}
		summary_agent->session_id = session_id + "#summary";
		Dictionary started = summary_agent->ask(agent_prompt("压缩上面的对话。", "Compress the conversation above."), session_id + "#summary");
		// ask() resets per-turn state, including text-only mode. Re-assert it so
		// the summarizer cannot fall back into an agent turn or tool calls.
		summary_agent->summary_only = true;
		if (!bool(started.get("ok", false))) {
			Dictionary failed;
			failed["reason"] = String(started.get("message", "summarizer did not start"));
			_journal("compaction/model_failed", failed);
			_stop_summarizer();
			return;
		}
		summary_started = true;
		const double timeout = MAX(30.0, config.timeout_sec);
		summary_deadline_ms = now + uint64_t(timeout * 1000.0);
	}
	summary_agent->poll();
	if (summary_agent->phase == PHASE_DONE) {
		String summary = summary_agent->assistant_text.strip_edges();
		if (summary.is_empty()) {
			const Array history = summary_agent->history();
			for (int i = history.size() - 1; i >= 0; i--) {
				if (history[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary message = history[i];
				if (String(message.get("role", "")) == "assistant") {
					summary = String(message.get("content", "")).strip_edges();
					if (!summary.is_empty()) {
						break;
					}
				}
			}
		}
		if (!summary.is_empty() && summary_target_seq > 0 && summary_target_seq == journal.compacted_through()) {
			journal.replace_compaction(summary);
			Dictionary event;
			event["chars"] = summary.length();
			event["target_seq"] = summary_target_seq;
			_journal("compaction/model", event);
		}
		_stop_summarizer();
		return;
	}
	if (summary_agent->phase == PHASE_FAILED || (summary_deadline_ms > 0 && now > summary_deadline_ms)) {
		Dictionary failed;
		failed["reason"] = summary_agent->phase == PHASE_FAILED ? summary_agent->last_error : String("summarizer timeout");
		_journal("compaction/model_failed", failed);
		_stop_summarizer();
	}
}

Array LlmAgent::_build_request_messages() {
	const Dictionary ambient = host != nullptr ? host->llm_context_ambient(chat_id) : Dictionary();
	_sync_runtime_context(ambient);
	String effective_system = system_prompt;
	if (!ephemeral && host != nullptr) {
		const String mode_prompt = host->work_mode_prompt();
		if (!mode_prompt.is_empty()) {
			effective_system += "\n" + mode_prompt;
		}
	}
	if (read_only_streak >= 4 && write_ok_calls == 0) {
		const String attempts = write_tool_calls > 0
				? vformat(agent_prompt("已有 %d 次写入尝试但都没有成功。", "There have been %d write attempts but none succeeded."), write_tool_calls)
				: String();
		effective_system += "\n" + vformat(agent_prompt("你已经连续 %d 次只读调用，本回合还没有成功写入。%s不要再换 offset 重读同一文件：信息够就立刻调用写工具。修改已有文件优先 workspace.write（path + content 整文件重写，overwrite=true），失败再 apply_patch；已打开场景里增删节点优先 scene.mutate（operation=create, scene_path, parent_path, name 即可实例化场景）。信息不够就用一句话说明缺什么并停止。", "You have made %d consecutive read-only calls and no successful write this turn. %sDo not re-read the same file with a different offset: if you have enough information, call a write tool now. For existing files prefer workspace.write (path + content, whole-file rewrite, overwrite=true); if that fails, use apply_patch. For adding or removing nodes in an open scene prefer scene.mutate (operation=create, scene_path, parent_path, name can instantiate a scene). If information is insufficient, state what is missing in one sentence and stop."), read_only_streak, attempts);
	}
	// G293: the step budget doubles as a reply budget. Without this a real run
	// burns every step on probing tools and ends at `max_steps` with no answer
	// for the user. The warning rides on the system prompt instead of the
	// transcript, so it never pollutes the saved chat history.
	if (summary_only) {
		effective_system += "\n" + agent_prompt("本轮是收尾轮：工具已经关闭，再请求工具也不会执行。直接输出最终答复（纯文本，不要调用工具，使用当前界面语言）：做了什么、文件路径、如何验证、当前状态，以及没做完的部分。不要再描述下一步打算。", "This is the wrap-up turn: tools are closed and further tool requests will not run. Output the final answer directly (plain text, no tool calls, in the current UI language): what was done, file paths, how it was verified, current state, and what remains. Do not describe next steps.");
	} else if (config.auto_continue && config.wind_down_steps > 0 &&
			config.max_steps - step_count <= config.wind_down_steps) {
		effective_system += "\n" + vformat(agent_prompt("步数预算只剩 %d 步（上限 %d，已用 %d）。立刻停止探索和反复调试：先把已有改动保存好（staged 就调 changes.keep），然后把本轮结果写成最终答复（做了什么、文件路径、如何验证、当前状态、没做完的部分）。不要再开新的排查或打磨。", "Only %d steps remain (limit %d, used %d). Stop exploring and repeated debugging now: save existing changes (call changes.keep if staged), then write the result as a final answer (what was done, file paths, how it was verified, current state, what remains). Do not start new investigation or polishing."), MAX(0, config.max_steps - step_count), config.max_steps, step_count);
	}
	ContextBuilder builder;
	const Array request_tools = _build_tools();
	const ContextBuilder::Result built = builder.build(messages, effective_system, config.context_tokens, request_tools);
	context_info = built.info;
	context_info["ambient"] = ambient.duplicate(true);
	{
		const int dropped = int(context_info.get("dropped_messages", 0));
		const int pruned = int(context_info.get("pruned_tools", 0));
		const int pinned = int(context_info.get("pinned_messages", 0));
		const int digest_chars = int(context_info.get("digest_chars", 0));
		if (dropped > 0 || pruned > 0) {
			const String signature = itos(dropped) + ":" + itos(pruned) + ":" + itos(digest_chars) + ":" + itos(pinned);
			if (signature != last_compaction_signature) {
				Dictionary event;
				event["dropped_messages"] = dropped;
				event["dropped_tokens"] = int(context_info.get("dropped_tokens", 0));
				event["pruned_tools"] = pruned;
				event["pinned_messages"] = pinned;
				event["digest_chars"] = digest_chars;
				event["budget_tokens"] = int(context_info.get("budget_tokens", 0));
				_journal("context/compacted", event);
				last_compaction_signature = signature;
			}
		} else {
			last_compaction_signature = String();
		}
	}
	// Persist the same summary as an event. ContextBuilder still shapes the
	// current request, but the journal now has a durable replacement range at a
	// complete turn boundary, so a restart can fold it without re-summarizing.
	const String compaction_summary = String(context_info.get("compaction_summary", ""));
	if (!compaction_summary.is_empty() && !ephemeral) {
		const bool folded = journal.compact_to(compaction_summary, 1);
		// The digest is the immediate, deterministic fallback. A detached model
		// request upgrades the same range once the main turn is idle; if it
		// fails, the digest remains valid. Start it only after a real boundary
		// exists, otherwise the summary has no range to replace.
		if (summary_agent != nullptr && summary_target_seq > 0 && summary_target_seq != journal.compacted_through()) {
			_stop_summarizer();
		}
		if (folded) {
			// Record the compacted view as a fresh baseline. Without it, a later
			// retry snapshot would restore the pre-compaction transcript and the
			// summary row would be hidden by the snapshot rule.
			compaction_message_offset = MAX(compaction_message_offset, int(context_info.get("dropped_messages", 0)));
			_journal_snapshot("compaction_checkpoint");
			_start_summarizer(messages);
		}
	}
	Array out = built.messages;
	context_info["runtime_context"] = Dictionary();
	if (!last_runtime_context_text.is_empty()) {
		Dictionary runtime;
		runtime["role"] = "user";
		runtime["content"] = last_runtime_context_text;
		runtime["runtime_context"] = true;
		runtime["runtime_hash"] = last_runtime_context_hash;
		// Keep the actual user prompt last. Providers and test mocks commonly
		// treat the final user message as the request, so the runtime reminder
		// sits immediately before it instead of becoming the last "user" turn.
		int insert_at = out.size();
		for (int i = out.size() - 1; i >= 0; i--) {
			if (out[i].get_type() == Variant::DICTIONARY && String(Dictionary(out[i]).get("role", "")) == "user" &&
					!ContextBuilder::is_runtime_context(Dictionary(out[i]))) {
				insert_at = i;
				break;
			}
		}
		out.insert(insert_at, runtime);
		Dictionary runtime_info;
		runtime_info["hash"] = last_runtime_context_hash;
		runtime_info["chars"] = last_runtime_context_text.length();
		runtime_info["injected"] = true;
		context_info["runtime_context"] = runtime_info;
	}
	// G293: a system prompt alone is not enough here. The transcript ends with a
	// tool result, so the model's strongest prior is "keep working" and it answers
	// with its next action instead of a wrap-up (observed: "我直接整文件重写这两个
	// 文件…"). Appending a synthetic user turn puts the instruction at the exact
	// position the model reads last. It is never written to the ChatStore.
	if (summary_only) {
		Dictionary wrap_up;
		wrap_up["role"] = "user";
		wrap_up["content"] = agent_prompt("（系统）工具已关闭，本次任务到此为止，不要再写下一步计划。请现在按当前界面语言给用户写最终答复，分段写清楚：① 已经完成什么（具体到文件路径或场景节点）；② 怎么验证（命令、按钮或运行方式来一句话）；③ 哪些没做完、卡在哪里；④ 用户接下来该做什么。直接写答复正文，不要调用工具，不要写“我将要…”。",
				"(System) Tools are closed and this task ends here; do not write a next-step plan. Write the final answer to the user now in the current UI language, in paragraphs: (1) what is done (specific file paths or scene nodes); (2) how to verify it (one sentence with a command, button, or run method); (3) what is unfinished and where it is blocked; (4) what the user should do next. Write the answer body directly, do not call tools, and do not write \"I will...\".");
		out.push_back(wrap_up);
	}
	return out;
}

Dictionary LlmAgent::_build_user_attachment_message(const Array &p_attachments) {
	Dictionary message;
	message["role"] = "user";
	Array content;
	Dictionary text_part;
	text_part["type"] = "text";
	String text = "The user attached the following file(s) to this request. Treat them as user-provided context; do not claim to see or hear anything else.";
	for (int i = 0; i < p_attachments.size(); i++) {
		if (p_attachments[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary attachment = p_attachments[i];
		const String path = String(attachment.get("path", ""));
		if (!path.is_empty()) {
			text += "\n- " + path;
		}
		if (attachment.has("width") && attachment.has("height")) {
			text += " " + itos(int(attachment["width"])) + "x" + itos(int(attachment["height"]));
		}
		const String kind = String(attachment.get("kind", "image"));
		const String mime = String(attachment.get("mime", ""));
		if (!kind.is_empty()) {
			text += " (" + kind + (mime.is_empty() ? String() : ", " + mime) + ")";
		}
	}
	text_part["text"] = text;
	content.push_back(text_part);
	for (int i = 0; i < p_attachments.size(); i++) {
		if (p_attachments[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary attachment = p_attachments[i];
		const String base64 = String(attachment.get("base64", ""));
		if (base64.is_empty()) {
			continue;
		}
		const String kind = String(attachment.get("kind", "image"));
		const String mime = String(attachment.get("mime", "image/png"));
		const String filename = String(attachment.get("filename", String(attachment.get("path", "attachment")))).get_file();
		if (kind == "image") {
			Dictionary image_part;
			image_part["type"] = "image_url";
			Dictionary image_url;
			image_url["url"] = "data:" + mime + ";base64," + base64;
			image_part["image_url"] = image_url;
			content.push_back(image_part);
		} else if (kind == "audio") {
			Dictionary audio_part;
			audio_part["type"] = "input_audio";
			Dictionary input_audio;
			input_audio["data"] = base64;
			input_audio["format"] = String(attachment.get("format", "wav"));
			audio_part["input_audio"] = input_audio;
			content.push_back(audio_part);
		} else if (kind == "pdf") {
			Dictionary file_part;
			file_part["type"] = "file";
			Dictionary file;
			file["filename"] = filename.is_empty() ? "attachment.pdf" : filename;
			file["file_data"] = "data:application/pdf;base64," + base64;
			file_part["file"] = file;
			content.push_back(file_part);
		} else if (kind == "video") {
			// OpenAI-compatible gateways differ here; Qwen/GLM style gateways use
			// video_url, so keep it explicit instead of pretending it is an image.
			Dictionary video_part;
			video_part["type"] = "video_url";
			Dictionary video_url;
			video_url["url"] = "data:" + mime + ";base64," + base64;
			video_part["video_url"] = video_url;
			content.push_back(video_part);
		}
	}
	message["content"] = content;
	return message;
}

Dictionary LlmAgent::_start_request() {
	Dictionary out;
	if (OS::get_singleton() != nullptr && OS::get_singleton()->has_environment("AGENT_DEBUG_RETRY")) {
		String last_role;
		String last_head;
		if (!messages.is_empty() && messages[messages.size() - 1].get_type() == Variant::DICTIONARY) {
			const Dictionary last = messages[messages.size() - 1];
			last_role = String(last.get("role", ""));
			last_head = String(last.get("content", "")).left(24);
		}
		print_line(vformat("AGENT_RETRY start_request msgs=%d last_role=%s last_head=%s slots=%d pending=%d",
				messages.size(), last_role, last_head, retry_result_slots.size(), pending_tool_calls.size()));
	}
	if (!config.is_configured()) {
		phase = PHASE_FAILED;
		last_error = "LLM is not configured";
		status = last_error;
		out["ok"] = false;
		out["code"] = "not_configured";
		out["message"] = last_error;
		return out;
	}
	String effective_system = system_prompt;
	if (!ephemeral && host != nullptr) {
		const String mode_prompt = host->work_mode_prompt();
		if (!mode_prompt.is_empty()) {
			effective_system += "\n" + mode_prompt;
		}
	}
	if (messages.is_empty() || String(Dictionary(messages[0]).get("role", "")) != "system") {
		Dictionary system;
		system["role"] = "system";
		system["content"] = effective_system;
		messages.push_front(system);
	} else if (!ephemeral) {
		// The parent chat may switch work modes without being reset; keep the
		// first system message aligned with the live mode.
		Dictionary system = messages[0];
		system["content"] = effective_system;
		messages[0] = system;
	}
	if (config.max_requests_per_minute > 0) {
		const uint64_t now_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
		if (rate_window_start_ms == 0 || now_ms < rate_window_start_ms || now_ms - rate_window_start_ms >= 60000) {
			rate_window_start_ms = now_ms;
			rate_window_count = 0;
		}
	}
	Array request_messages = _build_request_messages();
	if (host != nullptr && !ephemeral && host->has_hooks("pre-step")) {
		Dictionary context;
		context["turn"] = turn_sequence;
		context["step"] = step_count;
		context["messages"] = request_messages;
		const Dictionary hook = host->run_hook_phase("pre-step", context);
		if (!bool(hook.get("ok", false))) {
			phase = PHASE_FAILED;
			last_error = String(hook.get("message", "pre-step hook failed"));
			status = last_error;
			Dictionary failed_event;
			failed_event["phase"] = "pre-step";
			failed_event["message"] = last_error;
			_journal("hook/failed", failed_event);
			out["ok"] = false;
			out["code"] = "hook_failed";
			out["message"] = last_error;
			return out;
		}
		if (bool(hook.get("changed", false))) {
			const Dictionary hook_context = hook.get("context", Dictionary());
			if (hook_context.get("messages", Variant()).get_type() == Variant::ARRAY) {
				request_messages = hook_context["messages"];
			}
			Dictionary rewrite;
			rewrite["phase"] = "pre-step";
			rewrite["hooks"] = hook.get("hooks", Array());
			rewrite["action"] = "replace_messages";
			_journal("hook/rewrite", rewrite);
		}
	}
	request_has_tool_result = false;
	for (int i = 0; i < request_messages.size(); i++) {
		if (request_messages[i].get_type() == Variant::DICTIONARY &&
				String(Dictionary(request_messages[i]).get("role", "")) == "tool") {
			request_has_tool_result = true;
			break;
		}
	}
	images_sent_last = 0;
	attachments_sent_last = 0;
	if (!pending_user_attachments.is_empty()) {
		Array chosen_user;
		int image_slots = config.max_images_per_step > 0 ? config.max_images_per_step : 8;
		if (config.max_images_per_turn > 0) {
			image_slots = MIN(image_slots, MAX(0, config.max_images_per_turn - images_sent_turn));
		}
		for (int i = 0; i < pending_user_attachments.size(); i++) {
			if (pending_user_attachments[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary attachment = pending_user_attachments[i];
			if (String(attachment.get("kind", "image")) == "image") {
				if (!_vision_enabled()) {
					images_dropped++;
					continue;
				}
				if (images_sent_last >= image_slots) {
					images_dropped_budget++;
					continue;
				}
				images_sent_last++;
				images_sent++;
				images_sent_turn++;
			}
			chosen_user.push_back(attachment);
			attachments_sent_last++;
		}
		if (!chosen_user.is_empty()) {
			request_messages.push_back(_build_user_attachment_message(chosen_user));
			attachments_sent += attachments_sent_last;
		}
		pending_user_attachments.clear();
		user_attachments_sent = true;
	}
	if (_vision_enabled() && !pending_images.is_empty()) {
		// pending_images is capped when each tool result arrives, so a retry
		// of this request cannot count the same overflow twice.
		Array chosen;
		for (int i = 0; i < pending_images.size(); i++) {
			chosen.push_back(pending_images[i]);
		}
		if (config.max_images_per_turn > 0) {
			const int turn_remaining = MAX(0, config.max_images_per_turn - images_sent_turn);
			if (chosen.size() > turn_remaining) {
				images_dropped_budget += chosen.size() - turn_remaining;
				chosen.resize(turn_remaining);
			}
		}
		if (!chosen.is_empty()) {
			request_messages.push_back(_build_vision_message(chosen));
			images_sent_last = chosen.size();
			images_sent += chosen.size();
			images_sent_turn += chosen.size();
		}
	}
	Array tools = _build_tools();
	if (host != nullptr && !ephemeral && host->has_hooks("request")) {
		Dictionary context;
		context["turn"] = turn_sequence;
		context["step"] = step_count;
		context["messages"] = request_messages;
		context["tools"] = tools;
		const Dictionary hook = host->run_hook_phase("request", context);
		if (!bool(hook.get("ok", false))) {
			phase = PHASE_FAILED;
			last_error = String(hook.get("message", "request hook failed"));
			status = last_error;
			Dictionary failed_event;
			failed_event["phase"] = "request";
			failed_event["message"] = last_error;
			_journal("hook/failed", failed_event);
			out["ok"] = false;
			out["code"] = "hook_failed";
			out["message"] = last_error;
			return out;
		}
		if (bool(hook.get("changed", false))) {
			const Dictionary hook_context = hook.get("context", Dictionary());
			if (hook_context.get("messages", Variant()).get_type() == Variant::ARRAY) {
				request_messages = hook_context["messages"];
			}
			if (hook_context.get("tools", Variant()).get_type() == Variant::ARRAY) {
				tools = hook_context["tools"];
			}
			request_has_tool_result = false;
			for (int i = 0; i < request_messages.size(); i++) {
				if (request_messages[i].get_type() == Variant::DICTIONARY &&
						String(Dictionary(request_messages[i]).get("role", "")) == "tool") {
					request_has_tool_result = true;
					break;
				}
			}
			Dictionary rewrite;
			rewrite["phase"] = "request";
			rewrite["hooks"] = hook.get("hooks", Array());
			rewrite["action"] = "replace_request";
			_journal("hook/rewrite", rewrite);
		}
	}
	tool_schema_count = tools.size();
	LlmConfig request_config = config;
	routed_model = _route_model(images_sent_last > 0);
	request_config.model = routed_model;
	const String body = build_chat_request(request_config, request_messages, tools);
	{
		Dictionary header;
		header["model"] = routed_model;
		header["api_style"] = config.api_style;
		header["endpoint"] = config.endpoint;
		header["stream"] = true;
		header["body_bytes"] = int(body.to_utf8_buffer().size());
		header["messages"] = request_messages.size();
		header["tools"] = tools.size();
		_journal("request/header", header);
	}
	{
		Dictionary request_event;
		request_event["model"] = routed_model;
		request_event["messages"] = request_messages.size();
		request_event["tools"] = tools.size();
		request_event["has_tool_result"] = request_has_tool_result;
		request_event["images"] = images_sent_last;
		request_event["context"] = context_info.duplicate(true);
		_journal("request/start", request_event);
	}
	const uint64_t now_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;

	auto reset_request_state = [&]() {
		phase = PHASE_STREAMING;
		assistant_text = String();
		assistant_reasoning = String();
		finish_reason = String();
		pending_tool_calls.clear();
		pending_tool_index = 0;
		stream_done_handled = false;
		pending_approval.clear();
		pending_confirm_token = String();
		approval_deadline_ms = 0;
		approval_timeout_window_ms = 0;
		accumulator.clear();
		active_cache_key = String();
		cache_hit_pending = false;
		cache_hit_last = false;
		cache_saved_prompt_tokens = 0;
		cache_saved_completion_tokens = 0;
		prompt_usage_pending = false;
		status = "requesting";
	};

	String cache_key;
	if (cache != nullptr && config.cache_enabled && config.cache_max_entries > 0 && images_sent_last == 0 &&
			!request_has_tool_result) {
		cache_key = (config.endpoint + "\n" + config.api_key.sha256_text() + "\n" + body).sha256_text();
		LlmResponseCache::Entry cached;
		if (cache->get(cache_key, now_ms, config.cache_ttl_sec, cached)) {
			reset_request_state();
			assistant_text = cached.text;
			finish_reason = cached.finish_reason;
			cache_hit_pending = true;
			cache_hit_last = true;
			cache_saved_prompt_tokens = cached.prompt_tokens;
			cache_saved_completion_tokens = cached.completion_tokens;
			status = "cache_hit";
			_trace_begin();
			if (!turn_trace.is_empty()) {
				Dictionary entry = turn_trace[turn_trace.size() - 1];
				entry["cache_hit"] = true;
				entry["saved_prompt_tokens"] = cache_saved_prompt_tokens;
				entry["saved_completion_tokens"] = cache_saved_completion_tokens;
				turn_trace[turn_trace.size() - 1] = entry;
			}
			revision++;
			out["ok"] = true;
			out["code"] = "cache_hit";
			out["message"] = String();
			out["tools"] = tools.size();
			out["cached"] = true;
			out["saved_tokens"] = cache_saved_prompt_tokens + cache_saved_completion_tokens;
			return out;
		}
	}

	if (_budget_exceeded()) {
		const double turn_cost = _turn_cost_usd();
		const int turn_tokens = prompt_tokens + completion_tokens;
		const int session_tokens = session_prompt_tokens + session_completion_tokens + turn_tokens;
		last_error = "LLM budget exhausted (turn: $" + String::num(turn_cost, 6) + " / " +
				itos(turn_tokens) + " tokens; session: $" + String::num(session_cost_usd + turn_cost, 6) +
				" / " + itos(session_tokens) + " tokens)";
		phase = PHASE_FAILED;
		status = "budget_exceeded";
		revision++;
		out["ok"] = false;
		out["code"] = "budget_exceeded";
		out["message"] = last_error;
		out["budget"] = _cost_summary();
		return out;
	}

	if (config.max_requests_per_minute > 0 && rate_window_count >= config.max_requests_per_minute) {
		const uint64_t retry_after_ms = 60000 - (now_ms - rate_window_start_ms);
		phase = PHASE_FAILED;
		last_error = "LLM request rate limit reached";
		status = "rate_limited";
		revision++;
		out["ok"] = false;
		out["code"] = "rate_limited";
		out["message"] = last_error;
		out["retry_after_ms"] = int64_t(retry_after_ms);
		return out;
	}
	if (config.max_requests_per_minute > 0) {
		rate_window_count++;
	}

	reset_request_state();
	_trace_begin();
	active_cache_key = cache_key;
	// A7: break the exact payload being sent (after hooks, runtime context,
	// attachments and tool pruning) into ASCII chars, non-ASCII chars and fixed
	// overhead. The provider's usage.prompt_tokens for this request calibrates
	// ContextBuilder's ASCII chars-per-token in poll().
	{
		const ContextBuilder::TokenCounts counts = ContextBuilder::count_request(request_messages, tools);
		request_ascii_chars = counts.ascii_chars;
		request_non_ascii_chars = counts.non_ascii_chars;
		request_overhead_tokens = counts.overhead_tokens;
		prompt_usage_pending = true;
	}
	PackedStringArray headers;
	headers.push_back("Content-Type: application/json");
	headers.push_back("Accept: text/event-stream");
	LlmStream::Protocol protocol = LlmStream::PROTOCOL_OPENAI;
	if (config.api_style == "anthropic") {
		protocol = LlmStream::PROTOCOL_ANTHROPIC;
		if (!config.api_key.is_empty()) {
			headers.push_back("x-api-key: " + config.api_key);
		}
		headers.push_back("anthropic-version: 2023-06-01");
	} else if (!config.api_key.is_empty()) {
		headers.push_back("Authorization: Bearer " + config.api_key);
	}
	// Test hook: G321_DEAD_ENDPOINT forces a refused connection so the UI retry
	// row and error card can be observed without editing the user's settings.
	const String effective_endpoint =
			(OS::get_singleton() != nullptr && OS::get_singleton()->has_environment("G321_DEAD_ENDPOINT"))
			? "http://127.0.0.1:1/v1/chat/completions"
			: config.endpoint;
	if (effective_endpoint != config.endpoint) {
		print_line("G322 dead endpoint armed");
	}
	{
		Dictionary call_event;
		call_event["attempt"] = retry_count + 1;
		call_event["model"] = routed_model;
		call_event["endpoint"] = effective_endpoint;
		call_event["protocol"] = protocol == LlmStream::PROTOCOL_ANTHROPIC ? "anthropic" : "openai";
		call_event["messages"] = request_messages.size();
		call_event["tools"] = tools.size();
		call_event["body_bytes"] = int(body.to_utf8_buffer().size());
		_journal("llm/call", call_event);
	}
	const Error err = stream.begin(effective_endpoint, headers, body, config.timeout_sec, protocol);
	revision++;
	out["ok"] = err == OK;
	out["code"] = err == OK ? "ok" : "stream_begin_failed";
	out["message"] = err == OK ? String() : String("cannot start HTTP request");
	out["tools"] = tools.size();
	return out;
}

Dictionary LlmAgent::ask(const String &p_prompt, const String &p_session_id, bool p_allow_non_active, const Array &p_images) {
	Dictionary out;
	if (is_busy()) {
		out["ok"] = false;
		out["code"] = "busy";
		out["message"] = "an LLM request is already running or waiting for approval";
		return out;
	}
	if (p_prompt.strip_edges().is_empty()) {
		out["ok"] = false;
		out["code"] = "invalid_params";
		out["message"] = "prompt is empty";
		return out;
	}
	session_id = p_session_id;
	if (session_id.is_empty() && host != nullptr) {
		const Dictionary snapshot = host->get_snapshot();
		session_id = String(snapshot.get("session_id", ""));
	}
	if (session_id.is_empty()) {
		out["ok"] = false;
		out["code"] = "not_found";
		out["message"] = "no AgentHost session";
		return out;
	}
	if (host != nullptr && !ephemeral) {
		const String active_chat = host->chat_active_id();
		if (!p_allow_non_active && !chat_id.is_empty() && chat_id != active_chat) {
			out["ok"] = false;
			out["code"] = "precondition_failed";
			out["message"] = "this chat is no longer the active Workbench conversation";
			return out;
		}
		chat_id = active_chat;
	}
	if (messages.is_empty() && host != nullptr && !ephemeral) {
		const Array stored = host->chat_messages(chat_id);
		if (!stored.is_empty()) {
			messages = stored;
		}
	}
	if (messages.is_empty()) {
		Dictionary system;
		system["role"] = "system";
		system["content"] = system_prompt;
		_append_message(system);
	}
	// DSH plan mode is folded into the request, not nannied after the fact: the
	// tools array is empty and the prompt states the contract, so the planner
	// answers with steps instead of starting any work.
	plan_only = host != nullptr && !chat_id.is_empty() && host->chat_plan_mode(chat_id);
	if (!ephemeral) {
		_initialize_journal();
		if (!messages.is_empty() && String(Dictionary(messages[0]).get("role", "")) == "system" && !journal.has_event("session/system") && !journal.has_event("session/import") && !journal.has_event("session/snapshot")) {
			Dictionary system_event;
			system_event["text"] = String(Dictionary(messages[0]).get("content", ""));
			journal.append("session/system", system_event, 0, 0);
		}
		turn_sequence++;
		Dictionary turn_start;
		turn_start["prompt_chars"] = p_prompt.length();
		turn_start["images"] = p_images.size();
		turn_start["plan_only"] = plan_only;
		_journal("turn/start", turn_start);
	}
	Dictionary user;
	user["role"] = "user";
	user["content"] = plan_only
			? String::utf8("（计划模式已开启。只输出一份可以照着执行的计划：分步骤、点明要改的文件与验证方式；不要调用任何工具，也不要假装已经执行。）\n\n") + p_prompt
			: p_prompt;
	user["unix_time"] = Time::get_singleton() != nullptr ? Time::get_singleton()->get_unix_time_from_system() : 0.0;
	_append_message(user);
	// Fold the completed turn into session totals before resetting the
	// per-turn counters. Budget checks compare session + current turn.
	session_cost_usd += _turn_cost_usd();
	session_prompt_tokens += prompt_tokens;
	session_completion_tokens += completion_tokens;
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
	_reset_turn_tool_state();
	pending_images.clear();
	pending_user_attachments = p_images.duplicate(true);
	user_attachments_sent = false;
	prompt_tokens = 0;
	completion_tokens = 0;
	turn_trace.clear();
	last_error = String();
	plan_runner.reset();
	cache_hit_last = false;
	cache_saved_prompt_tokens = 0;
	cache_saved_completion_tokens = 0;
	revision++;
	Dictionary started = _start_request();
	out["ok"] = started.get("ok", false);
	out["code"] = started.get("code", "ok");
	out["message"] = started.get("message", String());
	out["phase"] = bool(started.get("ok", false)) ? String("streaming") : phase_name();
	out["cached"] = bool(started.get("cached", false));
	out["tool_surface"] = started.get("tools", -1);
	return out;
}

Dictionary LlmAgent::fork(int p_message_index, const String &p_prompt, const String &p_session_id, const Array &p_images) {
	Dictionary out;
	if (is_busy()) {
		out["ok"] = false;
		out["code"] = "busy";
		out["message"] = "an LLM request is already running or waiting for approval";
		return out;
	}
	// The UI cards are built from history(), which hides runtime snapshots.
	// Map that visible index back to the raw messages array before trimming.
	int raw_index = -1;
	int visible_index = 0;
	for (int i = 0; i < messages.size(); i++) {
		if (messages[i].get_type() == Variant::DICTIONARY && ContextBuilder::is_runtime_context(Dictionary(messages[i]))) {
			continue;
		}
		if (visible_index == p_message_index) {
			raw_index = i;
			break;
		}
		visible_index++;
	}
	if (raw_index < 0 || messages[raw_index].get_type() != Variant::DICTIONARY) {
		out["ok"] = false;
		out["code"] = "invalid_params";
		out["message"] = "message_index does not point to a message";
		return out;
	}
	const Dictionary source = messages[raw_index];
	if (String(source.get("role", "")) != "user") {
		out["ok"] = false;
		out["code"] = "invalid_params";
		out["message"] = "message_index must point to a user message";
		return out;
	}
	String prompt = p_prompt;
	if (prompt.strip_edges().is_empty()) {
		prompt = message_content_text(source.get("content", Variant()));
	}
	if (prompt.strip_edges().is_empty()) {
		out["ok"] = false;
		out["code"] = "invalid_params";
		out["message"] = "prompt is empty";
		return out;
	}

	const Array backup = messages.duplicate(true);
	messages.resize(raw_index);
	if (messages.is_empty()) {
		Dictionary system;
		system["role"] = "system";
		system["content"] = system_prompt;
		messages.push_back(system);
	}
	_journal_snapshot("fork_rewind");
	Dictionary started = ask(prompt, p_session_id, host != nullptr && !chat_id.is_empty() && chat_id != host->chat_active_id(), p_images);
	if (!bool(started.get("ok", false))) {
		messages = backup;
		_journal_snapshot("fork_rollback");
	}
	return started;
}

Dictionary LlmAgent::retry_failed_tools(const String &p_session_id) {
	Dictionary out;
	if (is_busy()) {
		out["ok"] = false;
		out["code"] = "busy";
		out["message"] = "an LLM request is already running or waiting for approval";
		return out;
	}
	int assistant_index = -1;
	for (int i = messages.size() - 1; i >= 0; i--) {
		if (messages[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = messages[i];
		if (String(message.get("role", "")) == "assistant" &&
				message.get("tool_calls", Variant()).get_type() == Variant::ARRAY) {
			assistant_index = i;
			break;
		}
	}
	if (assistant_index < 0) {
		out["ok"] = false;
		out["code"] = "not_retryable";
		out["message"] = "no assistant tool round found";
		return out;
	}
	const Array calls = Dictionary(messages[assistant_index]).get("tool_calls", Array());
	Array failed_calls;
	HashMap<String, int> slots;
	for (int c = 0; c < calls.size(); c++) {
		if (calls[c].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary entry = calls[c];
		const String call_id = String(entry.get("id", ""));
		if (call_id.is_empty()) {
			continue;
		}
		int result_index = -1;
		Dictionary result;
		for (int i = assistant_index + 1; i < messages.size(); i++) {
			if (messages[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary message = messages[i];
			const String role = String(message.get("role", ""));
			if (role == "assistant") {
				break;
			}
			if (role != "tool" || String(message.get("tool_call_id", "")) != call_id) {
				continue;
			}
			const String raw = String(message.get("content", ""));
			JSON json;
			if (json.parse(raw) != OK || json.get_data().get_type() != Variant::DICTIONARY) {
				break;
			}
			result = json.get_data();
			result_index = i;
			break;
		}
		if (result_index < 0) {
			continue;
		}
		const String code = String(result.get("code", ""));
		if (bool(result.get("ok", false)) || code == "rejected_by_user" || code == "cancelled") {
			continue;
		}
		Dictionary function = entry.get("function", Dictionary());
		Dictionary invoke;
		invoke["id"] = call_id;
		invoke["name"] = String(function.get("name", ""));
		Dictionary args;
		const String args_raw = String(function.get("arguments", ""));
		if (!args_raw.strip_edges().is_empty()) {
			JSON args_json;
			if (args_json.parse(args_raw) == OK && args_json.get_data().get_type() == Variant::DICTIONARY) {
				args = args_json.get_data();
			}
		}
		invoke["arguments"] = normalize_json_value(args);
		failed_calls.push_back(invoke);
		slots[call_id] = result_index;
	}
	if (failed_calls.is_empty()) {
		out["ok"] = false;
		out["code"] = "not_retryable";
		out["message"] = "the latest tool round has no retryable failures";
		return out;
	}
	// The retried result is written back into its original slot, so anything the
	// previous turn appended after that slot - most often the concluding answer -
	// would sit *behind* the fresh result. The follow-up request then ends on an
	// assistant message that repeats the old conclusion and the model never looks
	// at the retried output. Drop the stale tail: the retried result must be the
	// last message before the next request.
	int last_slot = -1;
	for (const KeyValue<String, int> &E : slots) {
		last_slot = MAX(last_slot, E.value);
	}
	if (last_slot >= 0 && last_slot + 1 < messages.size()) {
		const int dropped = messages.size() - (last_slot + 1);
		messages.resize(last_slot + 1);
		if (OS::get_singleton() != nullptr && OS::get_singleton()->has_environment("AGENT_DEBUG_RETRY")) {
			print_line(vformat("AGENT_RETRY dropped_stale_tail count=%d msgs=%d", dropped, messages.size()));
		}
	}

	const int retry_total = failed_calls.size();
	if (OS::get_singleton() != nullptr && OS::get_singleton()->has_environment("AGENT_DEBUG_RETRY")) {
		String roles;
		for (int i = 0; i < messages.size(); i++) {
			if (messages[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary m = messages[i];
			roles += vformat("[%d %s %s]", i, String(m.get("role", "")), String(m.get("tool_call_id", "")));
		}
		print_line(vformat("AGENT_RETRY retry_failed_tools found=%d index=%d msg_count=%d roles=%s", retry_total, pending_tool_index, messages.size(), roles));
	}
	retry_result_slots = slots;
	pending_tool_calls = failed_calls;
	pending_tool_index = 0;
	pending_confirm_token = String();
	pending_approval.clear();
	approval_deadline_ms = 0;
	approval_timeout_window_ms = 0;
	phase = PHASE_STREAMING;
	status = "retrying_plan";
	revision++;
	_run_pending_tool_calls();

	out["ok"] = true;
	out["code"] = "ok";
	out["retried"] = retry_total;
	out["phase"] = phase_name();
	out["status"] = status;
	return out;
}

Dictionary LlmAgent::retry_tool(const String &p_call_id, const Dictionary &p_args, bool p_override_args) {
	Dictionary out;
	const String call_id = p_call_id.strip_edges();
	if (call_id.is_empty()) {
		out["ok"] = false;
		out["code"] = "invalid_params";
		out["message"] = "call_id is required";
		return out;
	}
	if (is_busy()) {
		out["ok"] = false;
		out["code"] = "busy";
		out["message"] = "an LLM request is already running or waiting for approval";
		return out;
	}
	int call_index = -1;
	Dictionary call;
	for (int i = messages.size() - 1; i >= 0 && call_index < 0; i--) {
		if (messages[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = messages[i];
		if (String(message.get("role", "")) != "assistant") {
			continue;
		}
		if (message.get("tool_calls", Variant()).get_type() != Variant::ARRAY) {
			continue;
		}
		const Array calls = message["tool_calls"];
		for (int c = 0; c < calls.size(); c++) {
			if (calls[c].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary candidate = calls[c];
			if (String(candidate.get("id", "")) != call_id) {
				continue;
			}
			call = candidate;
			call_index = i;
			break;
		}
	}
	if (call_index < 0) {
		out["ok"] = false;
		out["code"] = "not_found";
		out["message"] = "tool call not found in this chat";
		return out;
	}
	int result_index = -1;
	for (int i = call_index + 1; i < messages.size(); i++) {
		if (messages[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = messages[i];
		if (String(message.get("role", "")) == "tool" && String(message.get("tool_call_id", "")) == call_id) {
			result_index = i;
			break;
		}
	}
	if (result_index < 0) {
		out["ok"] = false;
		out["code"] = "not_found";
		out["message"] = "tool result not found in this chat";
		return out;
	}
	const String result_raw = String(Dictionary(messages[result_index]).get("content", ""));
	JSON json;
	if (json.parse(result_raw) != OK) {
		out["ok"] = false;
		out["code"] = "not_retryable";
		out["message"] = "tool result is not a JSON object";
		return out;
	}
	const Variant parsed = json.get_data();
	if (parsed.get_type() != Variant::DICTIONARY) {
		out["ok"] = false;
		out["code"] = "not_retryable";
		out["message"] = "tool result is not a JSON object";
		return out;
	}
	const Dictionary result = parsed;
	const String code = String(result.get("code", ""));
	if (bool(result.get("ok", false)) || code == "rejected_by_user" || code == "cancelled") {
		out["ok"] = false;
		out["code"] = "not_retryable";
		out["message"] = "only failed tool calls can be retried";
		return out;
	}

	// Remove the old tool message, keep the assistant tool_calls entry, and run
	// that single call again. The model then continues from the fresh result.
	// Anything the previous turn appended after the result (typically its
	// concluding answer) has to go too, otherwise the fresh result lands behind a
	// stale assistant message and the follow-up request carries the old answer as
	// the model's own last word.
	if (result_index + 1 < messages.size()) {
		messages.resize(result_index + 1);
	}
	messages.remove_at(result_index);
	Dictionary invoke;
	invoke["id"] = call_id;
	Dictionary function = call.get("function", Dictionary());
	invoke["name"] = String(function.get("name", ""));
	Dictionary invoke_args;
	if (p_override_args) {
		// The caller edited the arguments. Rewrite the assistant tool_calls entry
		// first so chat history, the activity card and a later retry all see the
		// same payload that was actually executed. An explicitly empty object is
		// meaningful here: it clears the previous arguments.
		invoke_args = p_args;
		Dictionary assistant = messages[call_index];
		Array calls = assistant.get("tool_calls", Array());
		for (int c = 0; c < calls.size(); c++) {
			if (calls[c].get_type() != Variant::DICTIONARY) {
				continue;
			}
			Dictionary entry = calls[c];
			if (String(entry.get("id", "")) != call_id) {
				continue;
			}
			function = entry.get("function", Dictionary());
			function["arguments"] = JSON::stringify(normalize_json_value(invoke_args));
			entry["function"] = function;
			calls[c] = entry;
			break;
		}
		assistant["tool_calls"] = calls;
		messages[call_index] = assistant;
	} else {
		const String args_raw = String(function.get("arguments", ""));
		if (!args_raw.strip_edges().is_empty()) {
			JSON args_json;
			if (args_json.parse(args_raw) == OK && args_json.get_data().get_type() == Variant::DICTIONARY) {
				invoke_args = args_json.get_data();
			}
		}
	}
	invoke["arguments"] = normalize_json_value(invoke_args);
	_journal_snapshot("tool_retry");
	pending_tool_calls.clear();
	pending_tool_calls.push_back(invoke);
	pending_tool_index = 0;
	retry_result_slots.clear();
	pending_confirm_token = String();
	pending_approval.clear();
	approval_deadline_ms = 0;
	approval_timeout_window_ms = 0;
	phase = PHASE_STREAMING;
	status = "retrying_tool";
	revision++;
	_run_pending_tool_calls();

	out["ok"] = true;
	out["code"] = "ok";
	out["call_id"] = call_id;
	out["args_edited"] = p_override_args;
	out["phase"] = phase_name();
	out["status"] = status;
	return out;
}

Dictionary LlmAgent::approve(bool p_approve, const String &p_reason, bool p_remember, const String &p_preference, const String &p_actor) {
	Dictionary out;
	const String actor = p_actor.strip_edges().is_empty() ? String("user") : p_actor.strip_edges();
	const String actor_label = actor == "team_lead" ? TTR("Lead") : TTR("User");
	if (_approval_expired()) {
		const bool expired = _expire_pending_approval();
		out = state();
		out["ok"] = false;
		out["code"] = "approval_expired";
		out["approved"] = false;
		out["expired"] = expired;
		out["message"] = expired ? String("approval expired before decision")
								 : String("no tool call is waiting for approval");
		return out;
	}
	if (phase != PHASE_WAITING_APPROVAL || pending_tool_index >= pending_tool_calls.size()) {
		out["ok"] = false;
		out["code"] = "precondition_failed";
		out["message"] = "no tool call is waiting for approval";
		return out;
	}
	const Dictionary call = pending_tool_calls[pending_tool_index];
	const String tool_name = String(pending_approval.get("tool", ""));
	Dictionary approval_record;
	approval_record["tool"] = tool_name;
	approval_record["args"] = pending_approval.get("args", Dictionary()).duplicate(true);
	approval_record["call_id"] = String(call.get("id", ""));
	approval_record["approved"] = p_approve;
	approval_record["actor"] = actor;
	approval_record["reason"] = p_approve
			? TTR("Approved by {actor_label}").format(Dictionary({ { "actor_label", actor_label } }))
			: (p_reason.is_empty() ? TTR("{actor_label} rejected this tool call").format(Dictionary({ { "actor_label", actor_label } })) : p_reason);
	approval_record["at_ms"] = int64_t(OS::get_singleton()->get_ticks_msec());
	const Time *time = Time::get_singleton();
	approval_record["at_unix_ms"] = time == nullptr ? int64_t(0) : int64_t(time->get_unix_time_from_system() * 1000.0);
	{
		Dictionary event;
		event["call_id"] = String(approval_record.get("call_id", ""));
		event["tool"] = tool_name;
		event["approved"] = p_approve;
		event["actor"] = actor;
		event["reason"] = String(approval_record.get("reason", ""));
		event["remember"] = p_remember;
		_journal("approval/decided", event);
	}
	approvals.push_back(approval_record);
	if (host != nullptr && !ephemeral) {
		host->chat_store_approvals(chat_id, approvals);
		if (p_remember && !tool_name.is_empty()) {
			const String mode = (p_preference == "allow" || p_preference == "deny")
					? p_preference
					: (p_approve ? String("allow") : String("deny"));
			Dictionary preferences = host->chat_tool_preferences(chat_id);
			preferences[tool_name] = mode;
			host->chat_store_tool_preferences(chat_id, preferences);
			approval_record["preference"] = mode;
			approvals[approvals.size() - 1] = approval_record;
			host->chat_store_approvals(chat_id, approvals);
		}
	}
	if (!p_approve) {
		Dictionary rejected;
		rejected["ok"] = false;
		rejected["code"] = actor == "user" ? String("rejected_by_user") : String("rejected_by_parent");
		rejected["message"] = p_reason.is_empty() ? TTR("{actor_label} rejected this tool call").format(Dictionary({ { "actor_label", actor_label } })) : p_reason;
		_append_tool_result(call, rejected);
		pending_tool_index++;
		pending_approval.clear();
		pending_confirm_token = String();
		approval_deadline_ms = 0;
		approval_timeout_window_ms = 0;
		phase = PHASE_STREAMING;
		status = "executing";
		revision++;
		_run_pending_tool_calls();
		out = state();
		out["ok"] = true;
		out["approved"] = false;
		out["remembered"] = p_remember;
		return out;
	}

	if (actor == "team_lead") {
		// The approval arrives inside agent.team, which itself holds the session
		// write transaction. Defer the actual child write to the next frame so
		// workspace.batch does not collide with that transaction.
		team_write_ready = true;
		phase = PHASE_STREAMING;
		status = "executing";
		pending_approval.clear();
		approval_deadline_ms = 0;
		approval_timeout_window_ms = 0;
		revision++;
		out = state();
		out["ok"] = true;
		out["approved"] = true;
		out["remembered"] = p_remember;
		out["deferred"] = true;
		return out;
	}

	phase = PHASE_STREAMING;
	status = "executing";
	approval_deadline_ms = 0;
	approval_timeout_window_ms = 0;
	revision++;
	_run_pending_tool_calls();
	out = state();
	out["ok"] = true;
	out["approved"] = true;
	out["remembered"] = p_remember;
	return out;
}

void LlmAgent::_finish_stream() {
	// The SSE phase can remain DONE for more than one poll() while a confirmation
	// is pending. Without this guard the same tool-call batch is appended again
	// after approval, which makes OpenAI-compatible providers reject the history.
	if (stream_done_handled) {
		return;
	}
	stream_done_handled = true;
	const bool served_from_cache = cache_hit_pending;
	cache_hit_pending = false;
	const Array calls = accumulator.finish();
	{
		Dictionary attempt;
		attempt["attempt"] = retry_count + 1;
		attempt["model"] = _route_model(images_sent_last > 0);
		attempt["status"] = "completed";
		attempt["finish_reason"] = finish_reason;
		attempt["text_chars"] = assistant_text.length();
		attempt["think_chars"] = assistant_reasoning.length();
		attempt["tool_calls"] = calls.size();
		attempt["cached"] = served_from_cache;
		_journal("assistant/attempt", attempt);
	}
	if (!calls.is_empty()) {
		if (summary_only) {
			// G293: tools were not offered, yet the provider still emitted calls.
			// Executing them would start another round after the budget check.
			_finish_wrap_up(calls);
			return;
		}
		if (!turn_trace.is_empty()) {
			Dictionary entry = turn_trace[turn_trace.size() - 1];
			entry["tool_calls"] = calls.size();
			turn_trace[turn_trace.size() - 1] = entry;
		}
		_trace_finish("tools");
		active_cache_key = String();
		_execute_tool_calls(calls);
		return;
	}
	if (summary_only) {
		// G293: the wrap-up answer gets its own finish path: strip tool-call
		// markup, always attach the deterministic budget line, and never let the
		// transcript end without a message.
		_finish_wrap_up(Array());
		return;
	}
	if (!served_from_cache && finish_reason == "length") {
		// G294: `length` means the provider cut the answer at max_tokens. A
		// reasoning model can spend the entire budget on hidden thinking and
		// return neither text nor a tool call; ending the turn here persists an
		// empty assistant message and tells the user the task is done. Retry
		// with a short "stop thinking, call one tool" nudge instead.
		truncation_streak++;
		const String partial = assistant_text.strip_edges();
		if (!partial.is_empty()) {
			Dictionary cut;
			cut["role"] = "assistant";
			cut["content"] = partial;
			_append_message(cut);
			assistant_text = String();
		}
		if (truncation_streak <= config.max_truncation_retries) {
			Dictionary nudge;
			nudge["role"] = "user";
			nudge["content"] = _truncation_nudge(partial.is_empty());
			_append_message(nudge);
			status = "retrying_truncated";
			revision++;
			_start_request();
			return;
		}
		Dictionary notice;
		notice["role"] = "assistant";
		notice["content"] = TTR("The model hit the output limit {truncation_streak} times in a row (max_tokens={v1}), and the last response produced no usable tool call or text. This turn ends here. Ask me to \"continue\", or split the task into smaller pieces.").format(Dictionary({ { "truncation_streak", truncation_streak }, { "v1", config.max_tokens } }));
		_append_message(notice);
		assistant_text = String(notice["content"]);
		phase = PHASE_DONE;
		status = "done:length";
		revision++;
		_trace_finish("truncated");
		return;
	}
	String acceptance_tail;
	if (!served_from_cache && config.acceptance_gate && host != nullptr && !ephemeral) {
		// G295: the project's acceptance contract decides whether this answer may
		// end the turn. The G293 run invented `breakout_state`, self-tested with
		// it, and never learned the harness wanted `playtest_state`; its own
		// checks passed and the task ended "green". Feeding the static violations
		// back before the turn closes removes that blind spot for any model.
		const Dictionary report = host->acceptance_report_for_chat(chat_id);
		// G296: a team chat can be gated by the execution clause even when the
		// project ships no contract, so `present` alone is not the trigger.
		if (bool(report.get("present", false)) || report.has("playtest_required")) {
			const bool passed = bool(report.get("ok", true));
			acceptance_ok = passed ? 1 : 0;
			if (!passed) {
				if (acceptance_retries < config.max_acceptance_retries) {
					acceptance_retries++;
					if (!assistant_text.strip_edges().is_empty()) {
						Dictionary partial;
						partial["role"] = "assistant";
						partial["content"] = assistant_text;
						_append_message(partial);
					}
					Dictionary nudge;
					nudge["role"] = "user";
					nudge["content"] = _acceptance_nudge(report);
					_append_message(nudge);
					assistant_text = String();
					status = "retrying_acceptance";
					revision++;
					_start_request();
					return;
				}
				acceptance_unmet = true;
				const Array violations = report.get("violations", Array());
				acceptance_tail = TTR("\n\n(I am not presenting unfinished work as done: the acceptance contract still fails at the end of this turn, and the items below are still red.)");
				int shown = 0;
				for (int i = 0; i < violations.size() && shown < 8; i++) {
					if (violations[i].get_type() != Variant::DICTIONARY) {
						continue;
					}
					const Dictionary violation = violations[i];
					if (String(violation.get("severity", "error")) != "error") {
						continue;
					}
					shown++;
					acceptance_tail += vformat("\n%d. %s", shown, acceptance_violation_line(violation));
				}
			}
		}
	}
	Dictionary assistant;
	assistant["role"] = "assistant";
	assistant["content"] = assistant_text;
	if (OS::get_singleton() != nullptr && OS::get_singleton()->has_environment("AGENT_DEBUG_RETRY")) {
		print_line(vformat("AGENT_RETRY finish_stream append head=%s len=%d", assistant_text.left(24), assistant_text.length()));
	}
	// Keep the reasoning channel on the message so ChatPresentation can emit the
	// Think row; providers that do not stream reasoning simply omit the key.
	if (!assistant_reasoning.strip_edges().is_empty()) {
		assistant["reasoning"] = assistant_reasoning;
	}
	// dsh shows the token cost of each reply in the message chrome and stamps
	// the clock next to it; both facts belong to the message, not the turn, so
	// a turn with several requests reports each step's own spend.
	if (prompt_tokens > 0 || completion_tokens > 0) {
		Dictionary usage;
		usage["prompt"] = prompt_tokens;
		usage["completion"] = completion_tokens;
		usage["total"] = prompt_tokens + completion_tokens;
		assistant["usage"] = usage;
	}
	assistant["unix_time"] = Time::get_singleton() != nullptr ? Time::get_singleton()->get_unix_time_from_system() : 0.0;
	const bool empty_answer = assistant_text.strip_edges().is_empty();
	if (empty_answer) {
		// G294: an empty assistant message breaks the next request on most
		// OpenAI-compatible providers, and it also lies to the user. Record a
		// deterministic note instead; the turn still ends, but it says why.
		assistant["content"] = TTR("The model returned no content this time. Ask it to \"continue\", or make the task more specific.");
		assistant_text = String(assistant["content"]);
	}
	if (!acceptance_tail.is_empty()) {
		assistant["content"] = String(assistant["content"]) + acceptance_tail;
		assistant_text = String(assistant["content"]);
	}
	_append_message(assistant);
	if (!served_from_cache && cache != nullptr && config.cache_enabled && config.cache_max_entries > 0 &&
			!request_has_tool_result && !active_cache_key.is_empty() && images_sent_last == 0 &&
			!empty_answer && !assistant_text.strip_edges().is_empty() &&
			(finish_reason.is_empty() || finish_reason == "stop")) {
		int cached_prompt_tokens = 0;
		int cached_completion_tokens = 0;
		if (!turn_trace.is_empty()) {
			const Dictionary trace_entry = turn_trace[turn_trace.size() - 1];
			cached_prompt_tokens = int(trace_entry.get("prompt_tokens", 0));
			cached_completion_tokens = int(trace_entry.get("completion_tokens", 0));
		}
		LlmResponseCache::Entry entry;
		entry.text = assistant_text;
		entry.finish_reason = finish_reason;
		entry.prompt_tokens = cached_prompt_tokens;
		entry.completion_tokens = cached_completion_tokens;
		entry.created_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
		cache->put(active_cache_key, entry, config.cache_max_entries);
	}
	active_cache_key = String();
	pending_images.clear();
	pending_user_attachments.clear();
	phase = PHASE_DONE;
	status = served_from_cache ? "done:cache" : "done";
	if (!served_from_cache && !finish_reason.is_empty()) {
		status = "done:" + finish_reason;
	}
	if (empty_answer) {
		status = "done:empty";
	}
	if (acceptance_unmet) {
		status = "done:acceptance_unmet";
	}
	{
		Dictionary event;
		event["status"] = status;
		event["steps"] = step_count;
		event["tool_calls"] = tool_call_count;
		event["prompt_tokens"] = prompt_tokens;
		event["completion_tokens"] = completion_tokens;
		event["acceptance"] = acceptance_ok;
		_journal("turn/end", event);
	}
	// G293: the wrap-up request is a different outcome from a normal answer;
	// the caller can tell "the model stopped on its own" from "we asked it to
	// stop because the budget ran out".
	_trace_finish(served_from_cache ? "cache_hit" : "done");
	// A goal is the operator saying "keep going until this is done", so the turn
	// end is where the next round is opened. The driver re-folds the log it just
	// wrote, so a restart between two rounds resumes at the same count.
	_goal_after_turn(served_from_cache);
}

String LlmAgent::_strip_pseudo_tool_markup(const String &p_text, Vector<String> &r_requested) const {
	// DeepSeek-style gateways fall back to plain-text tool-call markup when the
	// request carries no `tools` array, e.g. `<|DSML| calls><|DSML| invoke
	// name="playtest_run">…`. That is not an answer: it must never reach the
	// transcript as prose, but the requested tool name is worth reporting.
	// Only obvious tool-call shapes are rewritten, so a stray `<` in normal
	// Chinese prose is never chopped off.
	const bool marked = p_text.find("DSML") >= 0 || p_text.find("invoke name=") >= 0 ||
			p_text.find("<tool_call>") >= 0 || p_text.find("<function=") >= 0 ||
			p_text.find("\n+++ ") >= 0 || p_text.find("@@ -") >= 0;
	if (!marked) {
		return p_text.strip_edges();
	}
	String text = p_text;
	// Collect the requested tool names first: they live inside the markup that
	// is about to be deleted, and the budget line reports them.
	int scan = 0;
	while (scan < text.length()) {
		const int invoke = text.find("invoke name=\"", scan);
		if (invoke < 0) {
			break;
		}
		const int quote = text.find("\"", invoke + 13);
		if (quote < 0) {
			break;
		}
		const String name = text.substr(invoke + 13, quote - (invoke + 13));
		if (!name.is_empty() && r_requested.find(name) < 0) {
			r_requested.push_back(name);
		}
		scan = quote + 1;
	}
	// Line based: a line that is a markup tag or mentions the marker is dropped
	// whole; anything inline between `<` and `>` is cut out of kept prose. A
	// model denied tools also likes to print the patch it wanted to apply; from
	// the first diff header on, nothing is an answer.
	const PackedStringArray lines = text.split("\n");
	PackedStringArray kept;
	bool in_diff = false;
	for (int i = 0; i < lines.size(); i++) {
		String line = lines[i];
		const String stripped = line.strip_edges();
		if (stripped.begins_with("+++ ") || stripped.begins_with("--- ") ||
				stripped.begins_with("@@ ") || stripped.begins_with("@@ -")) {
			in_diff = true;
		}
		if (in_diff) {
			continue;
		}
		if (line.find("DSML") >= 0) {
			continue;
		}
		if (stripped.begins_with("<") && stripped.ends_with(">")) {
			continue;
		}
		for (int guard = 0; guard < 16; guard++) {
			const int open = line.find("<");
			if (open < 0) {
				break;
			}
			const int close = line.find(">", open + 1);
			if (close < 0) {
				line = line.substr(0, open);
				break;
			}
			line = line.substr(0, open) + line.substr(close + 1);
		}
		if (!line.strip_edges().is_empty()) {
			kept.push_back(line);
		}
	}
	return String("\n").join(kept).strip_edges();
}

void LlmAgent::_finish_wrap_up(const Array &p_calls) {
	// One place decides what the user sees when the budget runs out: stripped
	// model text if any, then a deterministic budget line. Nothing here invents
	// model prose.
	Vector<String> requested;
	const String cleaned = _strip_pseudo_tool_markup(assistant_text, requested);
	for (int i = 0; i < requested.size(); i++) {
		summary_requested_tools.push_back(requested[i]);
		if (summary_requested_tools.size() >= 8) {
			break;
		}
	}
	if (!p_calls.is_empty()) {
		dropped_summary_tool_calls += p_calls.size();
		for (int i = 0; i < p_calls.size() && summary_requested_tools.size() < 8; i++) {
			if (p_calls[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const String name = String(Dictionary(p_calls[i]).get("name", ""));
			if (!name.is_empty()) {
				summary_requested_tools.push_back(name);
			}
		}
	}
	const bool has_text = !cleaned.is_empty();
	status = has_text ? "done:summary" : "max_steps";
	const String budget_line = _stop_summary_text();
	String content = has_text ? cleaned : TTR("(The step budget is exhausted and the model gave no text summary.)");
	if (!ephemeral && !budget_line.is_empty()) {
		content += String("\n\n") + budget_line;
	}
	// G296: the budget wrap-up is still an ending. A team that ran out of steps
	// without ever executing its build must not read as done: record the verdict
	// and say it in the answer instead of letting `done:summary` imply success.
	if (config.acceptance_gate && host != nullptr && !ephemeral) {
		const Dictionary report = host->acceptance_report_for_chat(chat_id);
		if (bool(report.get("present", false)) || report.has("playtest_required")) {
			const bool passed = bool(report.get("ok", true));
			acceptance_ok = passed ? 1 : 0;
			if (!passed) {
				acceptance_unmet = true;
				content += TTR("\n\n(The step budget is exhausted and acceptance still fails: ");
				const Array violations = report.get("violations", Array());
				int shown = 0;
				for (int i = 0; i < violations.size() && shown < 3; i++) {
					if (violations[i].get_type() != Variant::DICTIONARY) {
						continue;
					}
					const Dictionary violation = violations[i];
					if (String(violation.get("severity", "error")) != "error") {
						continue;
					}
					if (shown > 0) {
						content += TTR("; ");
					}
					content += String(violation.get("message", ""));
					shown++;
				}
				content += TTR(". Give me more steps and I will finish it.)");
			}
		}
	}
	assistant_text = content;
	Dictionary assistant;
	assistant["role"] = "assistant";
	assistant["content"] = content;
	_append_message(assistant);
	pending_images.clear();
	pending_user_attachments.clear();
	phase = PHASE_DONE;
	summary_only = false;
	{
		Dictionary event;
		event["status"] = status;
		event["steps"] = step_count;
		event["tool_calls"] = tool_call_count;
		event["summary"] = true;
		_journal("turn/end", event);
	}
	_trace_finish(has_text ? "summary" : "summary_empty");
}

void LlmAgent::poll() {
	if (paused) {
		return;
	}
	_poll_summarizer();
	// dsh schedules the retry instead of hammering the provider: the row shows
	// the attempt, the remaining delay and the failure while the agent waits.
	if (retry_pending) {
		const uint64_t now_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
		if (now_ms < retry_at_ms) {
			revision++;
			return;
		}
		retry_pending = false;
		{
			Dictionary event;
			event["attempt"] = retry_count;
			event["model"] = _route_model(false);
			_journal("retry/started", event);
		}
		_start_request();
		return;
	}
	if (phase == PHASE_WAITING_APPROVAL) {
		if (_approval_expired()) {
			_expire_pending_approval();
		}
		return;
	}
	if (phase != PHASE_STREAMING) {
		return;
	}
	revision++;
	if (cache_hit_pending) {
		// The cache already produced the complete answer. Run the normal
		// finish path on the next frame so UI, trace and message bookkeeping
		// see exactly one completed request.
		_finish_stream();
		return;
	}
	stream.poll();
	const Vector<LlmStreamDelta> deltas = stream.take_deltas();
	for (int i = 0; i < deltas.size(); i++) {
		const LlmStreamDelta &delta = deltas[i];
		if (!delta.text.is_empty()) {
			assistant_text += delta.text;
		}
		if (!delta.thinking.is_empty()) {
			assistant_reasoning += delta.thinking;
		}
		if (!delta.tool_calls.is_empty()) {
			accumulator.ingest(delta.tool_calls);
		}
		if (!delta.finish_reason.is_empty()) {
			finish_reason = delta.finish_reason;
		}
		if (delta.has_usage) {
			// A7: fold the provider's own prompt count into ContextBuilder once per
			// request, so the next build/compaction trims against real tokens.
			if (prompt_usage_pending && delta.prompt_tokens > 0 && request_ascii_chars > 0) {
				ContextBuilder::TokenCounts counts;
				counts.ascii_chars = request_ascii_chars;
				counts.non_ascii_chars = request_non_ascii_chars;
				counts.overhead_tokens = request_overhead_tokens;
				ContextBuilder::observe_prompt_usage(counts, delta.prompt_tokens);
				prompt_usage_pending = false;
			}
			prompt_tokens += delta.prompt_tokens;
			completion_tokens += delta.completion_tokens;
			if (!turn_trace.is_empty()) {
				Dictionary entry = turn_trace[turn_trace.size() - 1];
				entry["prompt_tokens"] = int(entry.get("prompt_tokens", 0)) + delta.prompt_tokens;
				entry["completion_tokens"] = int(entry.get("completion_tokens", 0)) + delta.completion_tokens;
				entry["total_tokens"] = int(entry.get("prompt_tokens", 0)) + int(entry.get("completion_tokens", 0));
				turn_trace[turn_trace.size() - 1] = entry;
			}
		}
	}
	const LlmStream::Phase stream_phase = stream.get_phase();
	if (stream_phase == LlmStream::PHASE_DONE) {
		_finish_stream();
		return;
	}
	if (stream_phase == LlmStream::PHASE_FAILED) {
		// A transient connect/SSE failure before any token is safe to retry:
		// no assistant message and no tool call has been committed yet. The
		// default policy only retries network errors, 408, 429 and 5xx; an
		// explicit always policy retries auth/parameter failures too. With no
		// configured fallback a retry still reuses the same model once.
		const Array fallback_chain = _fallback_chain();
		const int http_status = stream.get_http_status();
		bool hook_retry = false;
		if (host != nullptr && !ephemeral && host->has_hooks("request-error")) {
			Dictionary context;
			context["turn"] = turn_sequence;
			context["step"] = step_count;
			context["attempt"] = retry_count + 1;
			context["message"] = stream.get_error();
			context["http_status"] = http_status;
			const Dictionary hook = host->run_hook_phase("request-error", context);
			if (!bool(hook.get("ok", false))) {
				Dictionary failed_event;
				failed_event["phase"] = "request-error";
				failed_event["message"] = String(hook.get("message", "request-error hook failed"));
				_journal("hook/failed", failed_event);
			} else if (bool(hook.get("changed", false))) {
				const Dictionary hook_context = hook.get("context", Dictionary());
				hook_retry = bool(hook_context.get("retry", false));
				Dictionary rewrite;
				rewrite["phase"] = "request-error";
				rewrite["hooks"] = hook.get("hooks", Array());
				rewrite["action"] = "retry";
				_journal("hook/rewrite", rewrite);
			}
		}
		const Dictionary decision = _retry_decision(http_status, stream.get_error(), hook_retry);
		int retry_budget = int(decision.get("budget", 0));
		{
			Dictionary decision_event = decision.duplicate(true);
			decision_event["attempt"] = retry_count + 1;
			decision_event["reason"] = stream.get_error().substr(0, 240);
			decision_event["hook"] = hook_retry;
			_journal("retry/decision", decision_event);
		}
		if (assistant_text.is_empty() && accumulator.is_empty() && retry_count < retry_budget) {
			retry_count++;
			if (retry_count <= fallback_chain.size()) {
				const String next_model = String(fallback_chain[retry_count - 1]).strip_edges();
				if (!next_model.is_empty() && next_model != _route_model(false)) {
					request_model = next_model;
					fallback_used = true;
					status = "retrying_fallback";
				} else {
					status = "retrying";
				}
			} else {
				status = "retrying";
			}
			phase = PHASE_STREAMING;
			// Wait one beat before retrying so the panel can show what failed
			// instead of the stream restarting inside the same frame.
			retry_pending = true;
			retry_at_ms = (OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0) +
					uint64_t(1000 * retry_count);
			retry_max = retry_budget;
			retry_reason = stream.get_error();
			{
				Dictionary event;
				event["attempt"] = retry_count;
				event["max"] = retry_budget;
				event["delay_ms"] = 1000 * retry_count;
				event["reason"] = retry_reason.substr(0, 240);
				event["fallback"] = fallback_used;
				_journal("retry/scheduled", event);
			}
			revision++;
			return;
		}
		phase = PHASE_FAILED;
		last_error = stream.get_error();
		status = "failed";
		{
			Dictionary attempt;
			attempt["attempt"] = retry_count + 1;
			attempt["model"] = _route_model(false);
			attempt["status"] = "failed";
			attempt["finish_reason"] = finish_reason;
			attempt["http_status"] = http_status;
			attempt["error"] = last_error;
			_journal("assistant/attempt", attempt);
			Dictionary failure;
			failure["code"] = http_status > 0 ? "http_error" : "transport_error";
			failure["message"] = last_error;
			failure["http_status"] = http_status;
			failure["attempt"] = retry_count + 1;
			_journal("error", failure);
		}
		_trace_finish("failed");
	}
}

Dictionary LlmAgent::cancel() {
	Dictionary out;
	const bool was_busy = is_busy();
	stream.cancel();
	if (phase == PHASE_STREAMING && !assistant_text.strip_edges().is_empty()) {
		// dsh keeps the half-written answer when the reader stops a run: dropping
		// it makes the stop look like the model never replied. Mark it so the
		// transcript can say it was cut short instead of presenting it as whole.
		Dictionary partial;
		partial["role"] = "assistant";
		partial["content"] = assistant_text;
		if (!assistant_reasoning.strip_edges().is_empty()) {
			partial["reasoning"] = assistant_reasoning;
		}
		partial["interrupted"] = true;
		partial["unix_time"] = Time::get_singleton() != nullptr ? Time::get_singleton()->get_unix_time_from_system() : 0.0;
		_append_message(partial);
		assistant_text = String();
		assistant_reasoning = String();
	}
	if (phase == PHASE_WAITING_APPROVAL) {
		// The assistant message already contains every tool_call. Keep the
		// transcript valid for the next request by closing the unexecuted calls.
		for (int i = pending_tool_index; i < pending_tool_calls.size(); i++) {
			if (pending_tool_calls[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			Dictionary cancelled;
			cancelled["ok"] = false;
			cancelled["code"] = "cancelled";
			cancelled["message"] = "cancelled before approval";
			_append_tool_result(pending_tool_calls[i], cancelled);
		}
	}
	phase = PHASE_IDLE;
	status = "cancelled";
	{
		Dictionary event;
		event["status"] = "cancelled";
		event["steps"] = step_count;
		event["tool_calls"] = tool_call_count;
		event["partial_text"] = bool(was_busy);
		_journal("turn/end", event);
	}
	pause_requested = false;
	paused = false;
	paused_at_ms = 0;
	_trace_finish("cancelled");
	pending_tool_calls.clear();
	pending_tool_index = 0;
	pending_approval.clear();
	pending_confirm_token = String();
	team_write_ready = false;
	approval_deadline_ms = 0;
	approval_timeout_window_ms = 0;
	pending_images.clear();
	pending_user_attachments.clear();
	cache_hit_pending = false;
	revision++;
	out["ok"] = true;
	out["cancelled"] = was_busy;
	return out;
}

} // namespace agent
