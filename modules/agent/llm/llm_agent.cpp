/**************************************************************************/
/*  llm_agent.cpp                                                         */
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

#include "llm_agent.h"

#include "agent_host.h"
#include "goal/goal_model.h"
#include "llm/core_tools.inc"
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

bool LlmAgent::_file_exists_for_diff(const String &p_path) const {
	if (host != nullptr && !session_id.is_empty()) {
		String staged;
		bool exists = false;
		bool bom = false;
		if (host->get_staged_text(session_id, p_path, staged, exists, &bom)) {
			return exists;
		}
	}
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::READ);
	return file.is_valid();
}

String LlmAgent::_read_text_for_diff(const String &p_path, bool &r_exists) const {
	if (host != nullptr && !session_id.is_empty()) {
		String staged;
		bool exists = false;
		bool bom = false;
		if (host->get_staged_text(session_id, p_path, staged, exists, &bom)) {
			r_exists = exists;
			return exists ? staged : String();
		}
	}
	r_exists = _file_exists_for_diff(p_path);
	if (!r_exists) {
		return String();
	}
	Error error = OK;
	const String text = FileAccess::get_file_as_string(p_path, &error);
	return error == OK ? text : String();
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

LlmAgent::LlmAgent(AgentHost *p_host, LlmResponseCache *p_cache) :
		host(p_host),
		cache(p_cache) {
	system_prompt = agent_prompt(kSystemPromptZh, kSystemPromptEn) + "\n" + _output_language_directive() + "\n" + _permission_label_directive();
}

LlmAgent::~LlmAgent() {
	stream.cancel();
	_stop_summarizer();
}

void LlmAgent::prepare_subagent(const String &p_chat_id, bool p_write_enabled, const Array &p_write_tools, const Array &p_write_paths, int p_depth, bool p_can_spawn) {
	_clear_state();
	ephemeral = true;
	read_only_tools = !p_write_enabled;
	subagent_depth = p_depth;
	subagent_can_spawn_flag = p_can_spawn;
	chat_id = p_chat_id;
	if (p_write_enabled) {
		String tools_text;
		for (int i = 0; i < p_write_tools.size(); i++) {
			if (!tools_text.is_empty()) {
				tools_text += agent_prompt("、", ", ");
			}
			tools_text += String(p_write_tools[i]);
		}
		String paths_text;
		for (int i = 0; i < p_write_paths.size(); i++) {
			if (!paths_text.is_empty()) {
				paths_text += agent_prompt("、", ", ");
			}
			paths_text += String(p_write_paths[i]);
		}
		if (host != nullptr && host->is_full_access()) {
			system_prompt = agent_prompt("你是负责人派出的全权开发子代理。只处理父代理给出的任务，但可以直接使用全部工具，不需要逐次批准，也没有角色工具白名单。\n"
										 "像项目开发者一样调查、修改、构建和验证；写完后回读真实结果，不能只声称成功。"
										 "\n只声明你真正执行并回读到的结果；没有执行的写入必须明确说未执行。",
					"You are a full-access development subagent dispatched by the lead. Handle only the task the parent gave you, but you may use all tools directly without per-call approval and without a role tool allowlist.\n"
					"Investigate, modify, build, and verify like a project developer; after writing, read back the real result and do not merely claim success."
					"\nState only results you actually executed and read back; explicitly say a write was not executed if you did not run it.");
		} else {
			const String tools_display = tools_text.is_empty() ? agent_prompt("角色策略允许的全部写工具", "all write tools allowed by the role policy") : tools_text;
			const String paths_display = paths_text.is_empty() ? agent_prompt("项目沙箱内全部路径", "all paths inside the project sandbox") : paths_text;
			system_prompt = vformat(agent_prompt("你是负责人派出的受控写入子代理。只处理父代理给出的任务，不能扩大范围。\n"
												 "写工具白名单：%s。\n写路径白名单：%s。\n每一次非只读调用都会暂停，等待负责人（编排者）显式批准；被拒绝就停止该动作并报告原因，不能换工具或换路径绕开。"
												 "\n只声明你真正执行并回读到的结果；没有执行的写入必须明确说未执行。",
											"You are a controlled-write subagent dispatched by the lead. Handle only the task the parent gave you and do not expand the scope.\n"
											"Write tool allowlist: %s.\nWrite path allowlist: %s.\nEvery non-read-only call pauses for explicit approval from the lead (orchestrator); if rejected, stop that action and report why; do not switch tools or paths to bypass it."
											"\nState only results you actually executed and read back; explicitly say a write was not executed if you did not run it."),
					tools_display, paths_display);
		}
	} else {
		system_prompt = agent_prompt("你是负责人派出的只读子代理。只处理父代理给出的任务，不能扩大范围。\n"
									 "只使用本会话中的只读工具；不得声称执行了写入或产生副作用。\n"
									 "如果任务实际需要改文件、跑构建或跑验收命令而你只有只读工具：不要用只读勘察冒充完成，明确回报“该任务需要写权限（write=true 与 write_tools）”，并列出你已经核实的现状与还差哪一步。\n"
									 "返回简洁、可核验的结果，并列出你实际观察到的工具证据。",
				"You are a read-only subagent dispatched by the lead. Handle only the task the parent gave you and do not expand the scope.\n"
				"Use only read-only tools in this session; never claim a write or side effect.\n"
				"If the task really needs file edits, a build, or an acceptance command and you only have read tools: do not pass inspection off as completion. Say the task needs write access (write=true plus write_tools), and list what you verified and what is still missing.\n"
				"Return concise, verifiable results and list the tool evidence you actually observed.");
	}
	if (subagent_can_spawn_flag) {
		system_prompt += agent_prompt("\n你是本层编排者：可以派只读子代理，但最多再下一层；每个子任务都要有边界和验收，汇总时说明证据来自哪个子代理。",
				"\nYou are the orchestrator at this level: you may dispatch read-only subagents, but at most one more level; every subtask needs boundaries and acceptance; when summarizing, say which subagent each piece of evidence came from.");
	}
	if (host != nullptr) {
		system_prompt += "\n" + host->work_mode_prompt();
	}
	system_prompt += "\n" + _output_language_directive() + "\n" + _permission_label_directive();
	status = "subagent_ready";
	revision++;
}

String LlmAgent::phase_name() const {
	if (phase == PHASE_STREAMING) {
		return "streaming";
	}
	if (phase == PHASE_WAITING_APPROVAL) {
		return "waiting_approval";
	}
	if (phase == PHASE_DONE) {
		return "done";
	}
	if (phase == PHASE_FAILED) {
		return "failed";
	}
	return "idle";
}

String LlmAgent::_function_name(const String &p_tool_name) {
	return p_tool_name.replace(".", "_");
}

String LlmAgent::_tools_signature(const Array &p_team_roles) const {
	// FNV-1a over every input `_build_tools()` reads before emitting the list.
	uint64_t h = 1469598103934665603ULL;
	auto mix_byte = [&h](uint64_t p_byte) {
		h = (h ^ p_byte) * 1099511628211ULL;
	};
	auto mix_num = [&mix_byte](uint64_t p_value) {
		for (int i = 0; i < 8; i++) {
			mix_byte((p_value >> (i * 8)) & 0xffULL);
		}
		mix_byte(0xffULL);
	};
	auto mix_text = [&mix_byte](const String &p_text) {
		const CharString utf8 = p_text.utf8();
		for (int i = 0; i < utf8.length(); i++) {
			mix_byte(uint64_t(uint8_t(utf8[i])));
		}
		mix_byte(0xffULL);
	};
	mix_num(summary_only ? 1 : 0);
	mix_num(plan_only ? 1 : 0);
	mix_num(read_only_tools ? 1 : 0);
	mix_num(ephemeral ? 1 : 0);
	mix_num(subagent_can_spawn_flag ? 1 : 0);
	mix_num(bool(capabilities().get("tools", true)) ? 1 : 0);
	mix_text(session_id);
	mix_text(chat_id);
	mix_num(host != nullptr ? host->get_tool_cache_generation() : 0);
	mix_num(loaded_tools_revision);
	mix_num(uint64_t(p_team_roles.size()));
	for (int i = 0; i < p_team_roles.size(); i++) {
		mix_text(String(p_team_roles[i]));
	}
	// Planned tool families come from the task store; only each step's tool name
	// matters to the filter.
	Array steps;
	if (!ephemeral && host != nullptr && !session_id.is_empty()) {
		steps = host->get_task_store().snapshot(session_id).get("steps", Array());
	}
	mix_num(uint64_t(steps.size()));
	for (int i = 0; i < steps.size(); i++) {
		if (steps[i].get_type() == Variant::DICTIONARY) {
			mix_text(String(Dictionary(steps[i]).get("tool", "")));
		}
	}
	return String::num_uint64(h);
}

bool LlmAgent::_is_core_tool_name(const String &p_name) const {
	// B1: the resident allowlist is generated from `core = true` in
	// specs/tools/*.toml into llm/core_tools.inc. There is no C++ copy to drift.
	static const HashSet<String> core = []() {
		HashSet<String> set;
		for (int i = 0; kCoreToolNames[i] != nullptr; i++) {
			set.insert(String(kCoreToolNames[i]));
		}
		return set;
	}();
	return core.has(p_name);
}

Dictionary LlmAgent::_tool_search(const Dictionary &p_args) {
	return _search_tools(p_args, true);
}

String LlmAgent::_resolve_tool_name(const String &p_function_name) const {
	if (p_function_name == "tool_search") {
		return "tool_search";
	}
	if (host == nullptr || session_id.is_empty()) {
		return String();
	}
	const Array defs = host->list_tools_for_session(session_id);
	for (int i = 0; i < defs.size(); i++) {
		if (defs[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const String name = String(Dictionary(defs[i]).get("name", ""));
		if (_function_name(name) == p_function_name) {
			return name;
		}
	}
	return String();
}

Array LlmAgent::_persist_attachments(const Array &p_images) {
	Array out;
	if (!journal.is_open()) {
		return p_images.duplicate(true);
	}
	CoreBind::Marshalls *marshalls = CoreBind::Marshalls::get_singleton();
	for (int i = 0; i < p_images.size(); i++) {
		if (p_images[i].get_type() != Variant::DICTIONARY) {
			out.push_back(p_images[i]);
			continue;
		}
		Dictionary attachment = p_images[i].duplicate(true);
		const String base64 = String(attachment.get("base64", ""));
		if (!base64.is_empty() && marshalls != nullptr) {
			const PackedByteArray bytes = marshalls->base64_to_raw(base64);
			const String blob_id = journal.put_blob(bytes);
			if (!blob_id.is_empty()) {
				attachment.erase("base64");
				attachment["blobId"] = blob_id;
				attachment["bytes"] = bytes.size();
				if (!attachment.has("mediaType")) {
					attachment["mediaType"] = String(attachment.get("mime", "application/octet-stream"));
				}
			}
		}
		out.push_back(attachment);
	}
	return out;
}

void LlmAgent::_journal_snapshot(const String &p_reason) {
	if (!journal.is_open()) {
		persist_cache();
		return;
	}
	Dictionary payload;
	payload["messages"] = _snapshot_messages();
	payload["reason"] = p_reason;
	if (journal.compacted_through() > 0 && !journal.compaction_summary().is_empty()) {
		Dictionary compacted;
		compacted["through"] = journal.compacted_through();
		compacted["summary"] = journal.compaction_summary();
		payload["compacted"] = compacted;
	}
	journal.append("session/snapshot", payload, turn_sequence, step_count);
}

void LlmAgent::persist_cache() {
	if (host == nullptr || ephemeral || chat_id.is_empty()) {
		return;
	}
	host->chat_store_messages(chat_id, messages);
}

void LlmAgent::_append_message(const Dictionary &p_message) {
	messages.push_back(p_message);
	if (!journal.is_open()) {
		// A conversation without a journal can only live in the old cache.
		if (host != nullptr && !ephemeral) {
			host->chat_store_messages(chat_id, messages);
		}
		return;
	}
	const String role = String(p_message.get("role", ""));
	if (role == "user" && !bool(p_message.get("runtime_context", false))) {
		repeat_guard.reset();
		Dictionary event;
		const Variant content = p_message.get("content", Variant());
		event["text"] = content.get_type() == Variant::STRING ? String(content) : String();
		// The event journal is authoritative and the ChatStore cache is only
		// materialized on switch/exit, so a brand-new chat would keep showing the
		// placeholder title for its whole first turn. Promote the first user
		// message into the title right away; the store only acts while the title
		// is still a placeholder, so a manual rename always wins.
		if (host != nullptr && !ephemeral && !chat_id.is_empty() &&
				!bool(p_message.get("runtime_context", false))) {
			host->chat_store_auto_title(chat_id, event["text"]);
		}
		if (bool(p_message.get("steering", false))) {
			event["steering"] = true;
		}
		if (plan_only) {
			event["plan"] = true;
		}
		const Variant images = p_message.get("images", Variant());
		if (images.get_type() == Variant::ARRAY && !Array(images).is_empty()) {
			event["attachmentCount"] = Array(images).size();
			event["attachments"] = _persist_attachments(images);
		}
		_journal("user/message", event);
	} else if (role == "assistant") {
		const String text = String(p_message.get("content", ""));
		const Array calls = p_message.get("tool_calls", Array());
		if (text.is_empty() && calls.is_empty()) {
			return;
		}
		Dictionary event;
		event["text"] = text;
		const String reasoning = String(p_message.get("reasoning_content", ""));
		if (!reasoning.is_empty()) {
			event["reasoning"] = reasoning;
		}
		if (!calls.is_empty()) {
			event["toolCalls"] = calls;
		}
		const String stop = String(p_message.get("finish_reason", finish_reason));
		if (!stop.is_empty()) {
			event["stopReason"] = stop;
		}
		_journal("assistant/message", event);
	}
}

void LlmAgent::_sync_runtime_context(const Dictionary &p_ambient) {
	if (p_ambient.is_empty()) {
		return;
	}
	const Dictionary snapshot = ContextBuilder::runtime_context(p_ambient);
	if (snapshot.is_empty()) {
		return;
	}
	const String hash = String(snapshot.get("hash", ""));
	const String text = String(snapshot.get("text", ""));
	if (hash == last_runtime_context_hash && !last_runtime_context_text.is_empty()) {
		return;
	}
	// One snapshot is enough. Replacing the previous runtime message keeps the
	// message sequence readable and prevents stale editor state from competing
	// with the current one.
	for (int i = messages.size() - 1; i >= 0; i--) {
		if (messages[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		if (ContextBuilder::is_runtime_context(Dictionary(messages[i]))) {
			messages.remove_at(i);
		}
	}
	Dictionary runtime;
	runtime["role"] = "user";
	runtime["content"] = text;
	runtime["runtime_context"] = true;
	runtime["runtime_hash"] = hash;
	runtime["runtime_sections"] = snapshot.get("sections", Array());
	_append_message(runtime);
	last_runtime_context_hash = hash;
	last_runtime_context_text = text;
	Dictionary event;
	event["hash"] = hash;
	event["chars"] = int(snapshot.get("chars", 0));
	event["sections"] = snapshot.get("sections", Array());
	_journal("context/runtime", event);
}

bool LlmAgent::_summarizer_enabled() const {
	return !ephemeral && config.model_summarizer && config.is_configured();
}

void LlmAgent::_stop_summarizer() {
	if (summary_agent != nullptr) {
		summary_agent->stream.cancel();
		delete summary_agent;
		summary_agent = nullptr;
	}
	summary_inflight = false;
	summary_started = false;
	summary_deadline_ms = 0;
	summary_target_seq = 0;
}

bool LlmAgent::_vision_enabled() const {
	const String mode = config.vision_mode.strip_edges().to_lower();
	if (mode == "never" || config.max_images_per_step <= 0) {
		return false;
	}
	if (mode == "always") {
		return true;
	}
	// An explicit vision route is a declaration that this model can see.
	// Without it, auto keeps following the capability table for config.model.
	if (!String(config.model_routes.get("vision", "")).strip_edges().is_empty()) {
		return true;
	}
	const Dictionary caps = capabilities();
	// Unknown models keep the legacy auto behavior. A known non-vision model
	// must not receive image blocks just because auto was left on.
	if (String(caps.get("source", "assumed")) != "assumed" && !bool(caps.get("vision", true))) {
		return false;
	}
	return true;
}

String LlmAgent::_route_model(bool p_vision) const {
	// A fallback choice wins until the next ask(); routes only choose the
	// first model of each request round.
	if (!request_model.is_empty()) {
		return request_model;
	}
	String route;
	if (p_vision) {
		route = String(config.model_routes.get("vision", "")).strip_edges();
	} else if (step_count == 0) {
		route = String(config.model_routes.get("plan", "")).strip_edges();
	} else {
		route = String(config.model_routes.get("execute", "")).strip_edges();
	}
	return route.is_empty() ? config.model : route;
}

String LlmAgent::_route_label() const {
	if (!request_model.is_empty()) {
		return "fallback";
	}
	if (images_sent_last > 0 && !String(config.model_routes.get("vision", "")).strip_edges().is_empty()) {
		return "vision";
	}
	if (step_count == 0 && !String(config.model_routes.get("plan", "")).strip_edges().is_empty()) {
		return "plan";
	}
	if (step_count > 0 && !String(config.model_routes.get("execute", "")).strip_edges().is_empty()) {
		return "execute";
	}
	return "default";
}

Array LlmAgent::_fallback_chain() const {
	Array chain;
	for (int i = 0; i < config.fallback_models.size(); i++) {
		const String candidate = config.fallback_models[i].strip_edges();
		if (candidate.is_empty() || candidate == config.model || chain.has(candidate)) {
			continue;
		}
		chain.push_back(candidate);
	}
	if (!config.fallback_model.is_empty() && config.fallback_model != config.model &&
			!chain.has(config.fallback_model)) {
		chain.push_back(config.fallback_model);
	}
	return chain;
}

Dictionary LlmAgent::_retry_decision(int p_http_status, const String &p_error, bool p_hook_retry) const {
	// One classification for every pre-content failure. The policy decides
	// whether the class is retryable; the fallback chain decides which model
	// gets the next attempt. Auth/parameter failures are never silently retried
	// under the default policy because repeating them just burns quota.
	Dictionary out;
	String klass = "client";
	bool transient = false;
	if (p_http_status == 0) {
		klass = "transport";
		transient = true;
	} else if (p_http_status == 408) {
		klass = "timeout";
		transient = true;
	} else if (p_http_status == 429) {
		klass = "rate_limit";
		transient = true;
	} else if (p_http_status >= 500 && p_http_status <= 599) {
		klass = "server";
		transient = true;
	} else if (p_http_status == 200 && !p_error.is_empty()) {
		klass = "stream";
		transient = true;
	} else if (p_http_status == 401 || p_http_status == 403) {
		klass = "auth";
	} else if (p_http_status == 404) {
		klass = "not_found";
	} else if (p_http_status == 400 || p_http_status == 409 || p_http_status == 422) {
		klass = "request";
	}
	const Array chain = _fallback_chain();
	const bool policy_retry = config.retry_policy == "always" ||
			(config.retry_policy == "default" && transient);
	const bool retry = policy_retry || p_hook_retry;
	int budget = retry ? MAX(1, chain.size()) : 0;
	if (p_hook_retry && retry_count >= budget) {
		// A hook may override the transport policy, but it only buys one attempt
		// beyond what the policy would already have allowed.
		budget = retry_count + 1;
	}
	out["class"] = klass;
	out["transient"] = transient;
	out["retry"] = retry;
	out["policy"] = config.retry_policy;
	out["budget"] = budget;
	out["http_status"] = p_http_status;
	if (retry && retry_count < chain.size()) {
		const String next_model = String(chain[retry_count]).strip_edges();
		if (!next_model.is_empty() && next_model != _route_model(false)) {
			out["fallback_model"] = next_model;
		}
	}
	return out;
}

double LlmAgent::_turn_cost_usd() const {
	double cost = 0.0;
	for (int i = 0; i < turn_trace.size(); i++) {
		if (turn_trace[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		cost += double(Dictionary(turn_trace[i]).get("cost_usd", 0.0));
	}
	return cost;
}

bool LlmAgent::_budget_exceeded() const {
	const double turn_cost = _turn_cost_usd();
	const int turn_tokens = prompt_tokens + completion_tokens;
	const int session_tokens = session_prompt_tokens + session_completion_tokens + turn_tokens;
	return (config.max_turn_cost_usd > 0.0 && turn_cost >= config.max_turn_cost_usd) ||
			(config.max_session_cost_usd > 0.0 && session_cost_usd + turn_cost >= config.max_session_cost_usd) ||
			(config.max_turn_tokens > 0 && turn_tokens >= config.max_turn_tokens) ||
			(config.max_session_tokens > 0 && session_tokens >= config.max_session_tokens);
}

Dictionary LlmAgent::usage_snapshot() const {
	Dictionary out;
	out["session_prompt_tokens"] = session_prompt_tokens;
	out["session_completion_tokens"] = session_completion_tokens;
	out["session_cost_usd"] = session_cost_usd;
	out["subagent_prompt_tokens"] = subagent_prompt_tokens;
	out["subagent_completion_tokens"] = subagent_completion_tokens;
	out["subagent_cost_usd"] = subagent_cost_usd;
	out["tool_call_count"] = tool_call_count;
	return out;
}

void LlmAgent::restore_usage(const Dictionary &p_usage) {
	if (p_usage.is_empty()) {
		return;
	}
	session_prompt_tokens = int(p_usage.get("session_prompt_tokens", 0));
	session_completion_tokens = int(p_usage.get("session_completion_tokens", 0));
	session_cost_usd = double(p_usage.get("session_cost_usd", 0.0));
	subagent_prompt_tokens = int(p_usage.get("subagent_prompt_tokens", 0));
	subagent_completion_tokens = int(p_usage.get("subagent_completion_tokens", 0));
	subagent_cost_usd = double(p_usage.get("subagent_cost_usd", 0.0));
	tool_call_count = int(p_usage.get("tool_call_count", 0));
	revision++;
}

void LlmAgent::absorb_external_usage(int p_prompt_tokens, int p_completion_tokens, double p_cost_usd) {
	const int prompt = MAX(0, p_prompt_tokens);
	const int completion = MAX(0, p_completion_tokens);
	const double cost = MAX(0.0, p_cost_usd);
	if (prompt == 0 && completion == 0 && cost <= 0.0) {
		return;
	}
	subagent_prompt_tokens += prompt;
	subagent_completion_tokens += completion;
	subagent_cost_usd += cost;
	session_prompt_tokens += prompt;
	session_completion_tokens += completion;
	session_cost_usd += cost;
}

Dictionary LlmAgent::remaining_budget() const {
	const double turn_cost = _turn_cost_usd();
	const int turn_tokens = prompt_tokens + completion_tokens;
	const int session_tokens = session_prompt_tokens + session_completion_tokens + turn_tokens;
	Dictionary out;
	out["turn_tokens_used"] = turn_tokens;
	out["session_tokens_used"] = session_tokens;
	out["session_cost_usd"] = session_cost_usd + turn_cost;
	out["max_turn_cost_usd"] = config.max_turn_cost_usd;
	out["max_session_cost_usd"] = config.max_session_cost_usd;
	out["max_turn_tokens"] = config.max_turn_tokens;
	out["max_session_tokens"] = config.max_session_tokens;
	out["turn_cost_remaining_usd"] = config.max_turn_cost_usd > 0.0
			? MAX(0.0, config.max_turn_cost_usd - turn_cost)
			: -1.0;
	out["session_cost_remaining_usd"] = config.max_session_cost_usd > 0.0
			? MAX(0.0, config.max_session_cost_usd - session_cost_usd - turn_cost)
			: -1.0;
	out["turn_tokens_remaining"] = config.max_turn_tokens > 0
			? MAX(0, config.max_turn_tokens - turn_tokens)
			: -1;
	out["session_tokens_remaining"] = config.max_session_tokens > 0
			? MAX(0, config.max_session_tokens - session_tokens)
			: -1;
	out["exhausted"] = _budget_exceeded();
	return out;
}

void LlmAgent::_trace_begin() {
	request_started_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
	if (!turn_trace.is_empty()) {
		Dictionary last = turn_trace[turn_trace.size() - 1];
		if (String(last.get("status", "")) == "streaming" &&
				int(last.get("prompt_tokens", 0)) == 0 && int(last.get("completion_tokens", 0)) == 0) {
			// A pre-token retry reuses the slot, but it may now be a different
			// model: keep the trace honest instead of freezing the first name.
			last["model"] = _route_model(images_sent_last > 0);
			last["route"] = _route_label();
			last["started_ms"] = int64_t(request_started_ms);
			turn_trace[turn_trace.size() - 1] = last;
			return;
		}
	}
	Dictionary entry;
	entry["round"] = step_count + 1;
	entry["model"] = _route_model(images_sent_last > 0);
	entry["route"] = _route_label();
	entry["started_ms"] = int64_t(request_started_ms);
	entry["prompt_tokens"] = 0;
	entry["completion_tokens"] = 0;
	entry["total_tokens"] = 0;
	entry["tool_calls"] = 0;
	entry["status"] = "streaming";
	entry["finish_reason"] = String();
	entry["latency_ms"] = 0;
	entry["cost_usd"] = 0.0;
	entry["cache_hit"] = false;
	entry["saved_prompt_tokens"] = 0;
	entry["saved_completion_tokens"] = 0;
	turn_trace.push_back(entry);
	{
		Dictionary event;
		event["turn"] = turn_sequence;
		event["step"] = entry["round"];
		event["model"] = entry["model"];
		event["route"] = entry["route"];
		_journal("step/start", event);
	}
}

void LlmAgent::_trace_finish(const String &p_status) {
	if (turn_trace.is_empty()) {
		return;
	}
	Dictionary entry = turn_trace[turn_trace.size() - 1];
	const uint64_t now = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
	entry["status"] = p_status;
	entry["finish_reason"] = finish_reason;
	entry["latency_ms"] = int64_t(now >= request_started_ms ? now - request_started_ms : 0);
	const double cost = (double(int(entry.get("prompt_tokens", 0))) * config.input_usd_per_mtok +
								double(int(entry.get("completion_tokens", 0))) * config.output_usd_per_mtok) /
			1000000.0;
	entry["cost_usd"] = cost;
	turn_trace[turn_trace.size() - 1] = entry;
	{
		Dictionary event;
		event["turn"] = turn_sequence;
		event["step"] = entry.get("round", step_count + 1);
		event["status"] = p_status;
		event["finish_reason"] = finish_reason;
		event["prompt_tokens"] = int(entry.get("prompt_tokens", 0));
		event["completion_tokens"] = int(entry.get("completion_tokens", 0));
		event["tool_calls"] = int(entry.get("tool_calls", 0));
		event["latency_ms"] = int64_t(entry.get("latency_ms", 0));
		event["cost_usd"] = cost;
		_journal("step/end", event);
	}
}

Dictionary LlmAgent::_cost_summary() const {
	Dictionary out;
	int prompt = 0;
	int completion = 0;
	double cost = 0.0;
	for (int i = 0; i < turn_trace.size(); i++) {
		if (turn_trace[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary entry = turn_trace[i];
		prompt += int(entry.get("prompt_tokens", 0));
		completion += int(entry.get("completion_tokens", 0));
		cost += double(entry.get("cost_usd", 0.0));
	}
	const int session_prompt = session_prompt_tokens + prompt;
	const int session_completion = session_completion_tokens + completion;
	const double session_cost = session_cost_usd + cost;
	out["prompt_tokens"] = prompt;
	out["completion_tokens"] = completion;
	out["total_tokens"] = prompt + completion;
	out["cost_usd"] = cost;
	out["turn_cost_usd"] = cost;
	out["session_prompt_tokens"] = session_prompt;
	out["session_completion_tokens"] = session_completion;
	out["session_total_tokens"] = session_prompt + session_completion;
	out["session_cost_usd"] = session_cost;
	out["subagent_prompt_tokens"] = subagent_prompt_tokens;
	out["subagent_completion_tokens"] = subagent_completion_tokens;
	out["subagent_total_tokens"] = subagent_prompt_tokens + subagent_completion_tokens;
	out["subagent_cost_usd"] = subagent_cost_usd;
	out["max_turn_cost_usd"] = config.max_turn_cost_usd;
	out["max_session_cost_usd"] = config.max_session_cost_usd;
	out["max_turn_tokens"] = config.max_turn_tokens;
	out["max_session_tokens"] = config.max_session_tokens;
	out["turn_cost_remaining_usd"] = config.max_turn_cost_usd > 0.0
			? MAX(0.0, config.max_turn_cost_usd - cost)
			: -1.0;
	out["session_cost_remaining_usd"] = config.max_session_cost_usd > 0.0
			? MAX(0.0, config.max_session_cost_usd - session_cost)
			: -1.0;
	out["turn_tokens_remaining"] = config.max_turn_tokens > 0
			? MAX(0, config.max_turn_tokens - prompt - completion)
			: -1;
	out["session_tokens_remaining"] = config.max_session_tokens > 0
			? MAX(0, config.max_session_tokens - session_prompt - session_completion)
			: -1;
	out["budget_exceeded"] = _budget_exceeded();
	out["priced"] = config.input_usd_per_mtok > 0.0 || config.output_usd_per_mtok > 0.0;
	out["input_usd_per_mtok"] = config.input_usd_per_mtok;
	out["output_usd_per_mtok"] = config.output_usd_per_mtok;
	return out;
}

Dictionary LlmAgent::_build_vision_message(const Array &p_images) {
	Dictionary message;
	message["role"] = "user";
	Array content;
	Dictionary text_part;
	text_part["type"] = "text";
	String text = "Visual evidence returned by tools in the previous step. Use the attached image(s) when answering; do not claim to see anything else.";
	for (int i = 0; i < p_images.size(); i++) {
		if (p_images[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary image = p_images[i];
		const String tool = String(image.get("tool", "tool"));
		const String call_id = String(image.get("call_id", ""));
		const String path = String(image.get("path", ""));
		text += "\n- " + tool;
		if (!call_id.is_empty()) {
			text += " (" + call_id + ")";
		}
		if (!path.is_empty()) {
			text += " " + path;
		}
		if (image.has("width") && image.has("height")) {
			text += " " + itos(int(image["width"])) + "x" + itos(int(image["height"]));
		}
	}
	text_part["text"] = text;
	content.push_back(text_part);
	for (int i = 0; i < p_images.size(); i++) {
		if (p_images[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary image = p_images[i];
		const String base64 = String(image.get("base64", ""));
		if (base64.is_empty()) {
			continue;
		}
		const String mime = String(image.get("mime", "image/png"));
		Dictionary image_part;
		image_part["type"] = "image_url";
		Dictionary image_url;
		image_url["url"] = "data:" + mime + ";base64," + base64;
		image_part["image_url"] = image_url;
		content.push_back(image_part);
	}
	message["content"] = content;
	return message;
}

Dictionary LlmAgent::retry(const String &p_session_id) {
	Dictionary out;
	if (is_busy()) {
		out["ok"] = false;
		out["code"] = "busy";
		out["message"] = "an LLM request is already running or waiting for approval";
		return out;
	}
	int last_user = -1;
	for (int i = messages.size() - 1; i >= 0; i--) {
		if (messages[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = messages[i];
		if (String(message.get("role", "")) != "user") {
			continue;
		}
		const Variant content = message.get("content", Variant());
		if (content.get_type() != Variant::STRING || String(content).strip_edges().is_empty()) {
			continue;
		}
		last_user = i;
		break;
	}
	if (last_user < 0) {
		out["ok"] = false;
		out["code"] = "not_found";
		out["message"] = "no user message to retry";
		return out;
	}
	const String prompt = String(Dictionary(messages[last_user]).get("content", ""));
	const Array backup = messages.duplicate(true);
	messages.resize(last_user);
	_journal_snapshot("retry_rewind");
	Dictionary started = ask(prompt, p_session_id);
	if (!bool(started.get("ok", false))) {
		messages = backup;
		_journal_snapshot("retry_rollback");
	}
	return started;
}

void LlmAgent::note_fork(const String &p_parent_chat, int p_message_index) {
	Dictionary event;
	event["parent_chat"] = p_parent_chat;
	event["fork_at_message"] = p_message_index;
	event["parent_session"] = session_id;
	_journal("session/fork", event);
}

namespace {

// The live goal folded out of this chat's journal.
Goal _fold_goal(const TurnJournal &p_journal, bool &r_found) {
	r_found = false;
	// 4000 is the journal's own record cap, so this reads every goal row a
	// session can hold without needing a second index.
	return goal_fold(p_journal.events(4000, 0), r_found);
}

Dictionary _goal_to_dict(const Goal &p_goal, bool p_present) {
	Dictionary out;
	out["present"] = p_present;
	if (!p_present) {
		return out;
	}
	const GoalDecision decision = goal_next_action(p_goal);
	out["id"] = p_goal.id;
	out["text"] = p_goal.text;
	out["status"] = goal_status_name(p_goal.status);
	out["max_rounds"] = p_goal.max_rounds;
	out["rounds"] = p_goal.rounds;
	out["turns_used"] = p_goal.rounds + 1;
	out["revision"] = int(p_goal.revision);
	out["summary"] = goal_describe(p_goal);
	out["decision"] = goal_decision_name(decision);
	if (decision.keep_going) {
		out["next_round"] = decision.round;
		out["prompt"] = goal_continuation_prompt(p_goal);
	} else {
		out["stop_reason"] = goal_stop_reason_name(decision.stop_reason);
	}
	return out;
}

} // namespace

Dictionary LlmAgent::goal_state() const {
	bool found = false;
	const Goal goal = _fold_goal(journal, found);
	return _goal_to_dict(goal, found);
}

Dictionary LlmAgent::goal_start(const String &p_text, int p_max_rounds) {
	Goal goal = goal_new(
			"g" + itos(int64_t(Time::get_singleton()->get_unix_time_from_system())) + "_" + itos(journal.size() + 1),
			p_text, p_max_rounds);
	String error;
	if (!goal_validate(goal, error)) {
		Dictionary out;
		out["ok"] = false;
		out["code"] = "goal_invalid";
		out["message"] = error;
		return out;
	}
	// A newer goal supersedes the old one: the fold takes the most recent
	// `goal/created`, so the previous goal simply stops being live.
	journal.append("goal/created", goal_created_payload(goal), 0, 0);
	Dictionary out = _goal_to_dict(goal, true);
	out["ok"] = true;
	revision++;
	return out;
}

Dictionary LlmAgent::goal_end(const String &p_reason, const String &p_note) {
	bool found = false;
	Goal goal = _fold_goal(journal, found);
	Dictionary out;
	if (!found) {
		out["ok"] = false;
		out["code"] = "goal_missing";
		out["message"] = "no goal exists in this chat";
		return out;
	}
	GoalStopReason reason = GoalStopReason::Complete;
	if (!goal_stop_reason_parse(p_reason, reason)) {
		out["ok"] = false;
		out["code"] = "goal_bad_reason";
		out["message"] = "reason must be complete, blocked or cancelled";
		return out;
	}
	journal.append("goal/ended", goal_ended_payload(goal, reason, p_note), 0, 0);
	goal.status = goal_status_of(reason);
	out = _goal_to_dict(goal, true);
	out["ok"] = true;
	revision++;
	return out;
}

bool LlmAgent::_goal_after_turn(bool p_served_from_cache) {
	// A subagent or a read-only agent has no goal of its own: the operator's
	// goal belongs to the chat they typed it into.
	if (ephemeral || is_read_only() || !config.auto_continue || p_served_from_cache) {
		return false;
	}
	bool found = false;
	const Goal goal = _fold_goal(journal, found);
	if (!found || !goal.is_open()) {
		return false;
	}
	const GoalDecision decision = goal_next_action(goal);
	if (!decision.keep_going) {
		// The budget is spent: write the row that says so instead of leaving an
		// active goal nobody will ever continue.
		journal.append("goal/ended", goal_ended_payload(goal, decision.stop_reason, String()), 0, 0);
		_journal("agent/goal", goal_ended_payload(goal, decision.stop_reason, String()));
		revision++;
		return false;
	}
	journal.append("goal/continued", goal_continued_payload(goal, decision.round), 0, 0);
	_journal("agent/goal", goal_continued_payload(goal, decision.round));

	{
		std::lock_guard<std::mutex> lock(next_step_mutex);
		Dictionary message;
		message["role"] = "user";
		message["content"] = goal_continuation_prompt(goal);
		message["goal_round"] = decision.round;
		message["created_at"] = Time::get_singleton()->get_datetime_string_from_system(true);
		next_step_queue.push_back(message);
	}
	_claim_next_step_input();
	revision++;
	_start_request();
	return true;
}

void LlmAgent::_observe_plan(const Dictionary &p_call, const Dictionary &p_result) {
	if (host == nullptr) {
		return;
	}
	const String tool_name = _resolve_tool_name(String(p_call.get("name", "")));
	if (tool_name.is_empty()) {
		return;
	}
	const Dictionary task = host->get_task_store().snapshot(session_id);
	plan_runner.observe(task, tool_name, p_result);
}

void LlmAgent::steer(const String &p_prompt, const Array &p_images) {
	const String prompt = p_prompt.strip_edges();
	if (prompt.is_empty()) {
		return;
	}
	Dictionary message;
	message["role"] = "user";
	message["content"] = prompt;
	if (!p_images.is_empty()) {
		message["images"] = p_images;
	}
	message["steering"] = true;
	message["created_at"] = Time::get_singleton()->get_datetime_string_from_system(true);
	std::lock_guard<std::mutex> lock(next_step_mutex);
	const int at = next_step_queue.size();
	const String inbox_id = "inbox_" + itos(int64_t(journal.size() + 1)) + "_" +
			itos(int64_t(Time::get_singleton()->get_ticks_usec()));
	message["inbox_id"] = inbox_id;
	next_step_queue.push_back(message);
	if (journal.is_open()) {
		Dictionary row;
		row["id"] = inbox_id;
		row["text"] = prompt;
		row["source"] = "user";
		row["at"] = int64_t(Time::get_singleton()->get_unix_time_from_system() * 1000.0);
		if (!p_images.is_empty()) {
			row["attachments"] = _persist_attachments(p_images);
		}
		Array inserted;
		inserted.push_back(row);
		Dictionary payload;
		payload["target"] = "next-step";
		payload["start"] = at;
		payload["removed"] = 0;
		payload["inserted"] = inserted;
		journal.append("agent/inbox", payload, 0, 0);
	}
	Dictionary event;
	event["chars"] = prompt.length();
	event["queued"] = next_step_queue.size();
	_journal("user/steer", event);
	revision++;
}

int LlmAgent::pending_steer_count() const {
	std::lock_guard<std::mutex> lock(next_step_mutex);
	return next_step_queue.size();
}

Array LlmAgent::pending_steer_items() const {
	Array out;
	std::lock_guard<std::mutex> lock(next_step_mutex);
	for (int i = 0; i < next_step_queue.size(); i++) {
		if (next_step_queue[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = next_step_queue[i];
		Dictionary row;
		row["prompt"] = String(item.get("content", ""));
		row["attachments"] = item.get("images", Array());
		row["created_at"] = item.get("created_at", String());
		out.push_back(row);
	}
	return out;
}

Dictionary LlmAgent::steer_remove(int p_index) {
	std::lock_guard<std::mutex> lock(next_step_mutex);
	if (p_index < 0 || p_index >= next_step_queue.size()) {
		return ToolResult::failure("invalid_params", "steering queue index is out of range").to_dictionary();
	}
	const Dictionary item = next_step_queue[p_index];
	next_step_queue.remove_at(p_index);
	if (journal.is_open()) {
		Dictionary payload;
		payload["target"] = "next-step";
		payload["start"] = p_index;
		payload["removed"] = 1;
		payload["inserted"] = Array();
		journal.append("agent/inbox", payload, 0, 0);
	}
	Dictionary out;
	out["ok"] = true;
	out["prompt"] = String(item.get("content", ""));
	out["attachments"] = item.get("images", Array());
	out["remaining"] = next_step_queue.size();
	return out;
}

bool LlmAgent::_claim_next_step_input() {
	Dictionary message;
	{
		std::lock_guard<std::mutex> lock(next_step_mutex);
		if (next_step_queue.is_empty()) {
			return false;
		}
		message = next_step_queue[0];
		next_step_queue.remove_at(0);
	}
	if (journal.is_open()) {
		Dictionary payload;
		payload["target"] = "next-step";
		payload["start"] = 0;
		payload["removed"] = 1;
		payload["inserted"] = Array();
		journal.append("agent/inbox", payload, 0, 0);
	}
	_append_message(message);
	Dictionary event;
	event["chars"] = String(message.get("content", "")).length();
	event["remaining"] = pending_steer_count();
	_journal("user/steer", event);
	revision++;
	return true;
}

bool LlmAgent::_approval_expired() const {
	if (phase != PHASE_WAITING_APPROVAL || approval_deadline_ms == 0) {
		return false;
	}
	const uint64_t now = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
	return now >= approval_deadline_ms;
}

bool LlmAgent::_expire_pending_approval() {
	if (phase != PHASE_WAITING_APPROVAL || pending_tool_index >= pending_tool_calls.size() ||
			pending_approval.is_empty()) {
		return false;
	}
	const Dictionary call = pending_tool_calls[pending_tool_index];
	const String tool_name = String(pending_approval.get("tool", ""));
	Dictionary approval_record;
	approval_record["tool"] = tool_name;
	approval_record["args"] = pending_approval.get("args", Dictionary()).duplicate(true);
	approval_record["call_id"] = String(call.get("id", ""));
	approval_record["approved"] = false;
	approval_record["expired"] = true;
	approval_record["reason"] = vformat("approval expired after %d ms", approval_timeout_window_ms);
	approval_record["at_ms"] = int64_t(OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0);
	const Time *time = Time::get_singleton();
	approval_record["at_unix_ms"] = time == nullptr ? int64_t(0) : int64_t(time->get_unix_time_from_system() * 1000.0);
	approvals.push_back(approval_record);
	if (host != nullptr && !ephemeral) {
		host->chat_store_approvals(chat_id, approvals);
	}
	{
		Dictionary event;
		event["call_id"] = String(approval_record.get("call_id", ""));
		event["tool"] = tool_name;
		event["expired"] = true;
		event["reason"] = String(approval_record.get("reason", ""));
		_journal("approval/expired", event);
	}

	Dictionary expired;
	expired["ok"] = false;
	expired["code"] = "approval_expired";
	expired["message"] = vformat("approval expired after %d ms; tool call rejected", approval_timeout_window_ms);
	_append_tool_result(call, expired);
	pending_tool_index++;
	pending_approval.clear();
	pending_confirm_token = String();
	approval_deadline_ms = 0;
	approval_timeout_window_ms = 0;
	approval_expired_count++;
	last_error = String(expired["message"]);
	phase = PHASE_STREAMING;
	status = "executing";
	revision++;
	_run_pending_tool_calls();
	return true;
}

void LlmAgent::resume_team_write() {
	if (!team_write_ready) {
		return;
	}
	team_write_ready = false;
	if (pending_tool_index >= pending_tool_calls.size()) {
		_finish_tool_round();
		return;
	}
	phase = PHASE_STREAMING;
	status = "executing";
	revision++;
	_run_pending_tool_calls();
}

String LlmAgent::_truncation_nudge(bool p_empty) const {
	// Deliberately short: the previous request already burned the output budget,
	// so the retry must not ask the model to re-plan. It asks for one small,
	// concrete action.
	if (p_empty) {
		return TTR("The previous response spent the entire output budget on reasoning and produced no tool call or text. Stop deliberating and call one tool now: do one thing at a time, write at most 200 lines per file, and split long scripts into multiple writes.");
	}
	return TTR("The previous response was truncated at the output limit and stopped midway. Continue with the remaining part without repeating what is already written; commit changes in small steps, one file and at most 200 lines at a time.");
}

String LlmAgent::_acceptance_nudge(const Dictionary &p_report) const {
	const Array violations = p_report.get("violations", Array());
	String lines;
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
		lines += vformat("\n%d. %s", shown, acceptance_violation_line(violation));
	}
	const int errors = int(p_report.get("errors", 0));
	const int warnings = int(p_report.get("warnings", 0));
	return TTR("You cannot wrap up yet: the project acceptance contract (res://.agent/acceptance.json) still has {errors} failing item(s) (plus {warnings} warning(s)).{lines}\n\nFix the code according to the fix for each item, then call project.acceptance action=check, run playtest.run to self-test (use the contract command names verbatim, do not invent names), and only then summarize.").format(Dictionary({ { "errors", errors }, { "warnings", warnings }, { "lines", lines } }));
}

String LlmAgent::_stop_summary_text() const {
	if (status != "max_steps" && status != "done:summary") {
		return String();
	}
	String text = TTR("[Step budget exhausted] This turn made {tool_call_count} tool calls: {read_tool_calls} reads, {write_tool_calls} write attempts ({write_ok_calls} succeeded); the last was {v4}.").format(Dictionary({ { "tool_call_count", tool_call_count }, { "read_tool_calls", read_tool_calls }, { "write_tool_calls", write_tool_calls }, { "write_ok_calls", write_ok_calls }, { "v4", last_tool_name.is_empty() ? TTR("none") : last_tool_name } }));
	if (!summary_requested_tools.is_empty()) {
		String names;
		for (int i = 0; i < summary_requested_tools.size() && i < 4; i++) {
			if (!names.is_empty()) {
				names += ", ";
			}
			names += summary_requested_tools[i];
		}
		text += TTR("The model wanted to call {names} next, but the budget rejected it.").format(Dictionary({ { "names", names } }));
	}
	// A step cut often lands between a staged write and its keep: say so, and
	// name the tool that resolves it. Applying them here would bypass the
	// dispatcher's confirmation gate, so this only reports.
	if (host != nullptr && !session_id.is_empty() && !ephemeral) {
		const Array staged = host->list_staged_files(session_id);
		if (!staged.is_empty()) {
			String names;
			for (int i = 0; i < staged.size() && i < 3; i++) {
				const String path = String(staged[i]);
				if (path.is_empty()) {
					continue;
				}
				if (!names.is_empty()) {
					names += ", ";
				}
				names += path;
			}
			text += TTR("{v} file(s) are still in the session staging layer and not on disk ({names}): call changes.keep to apply them, or changes.revert to discard them.").format(Dictionary({ { "v", staged.size() }, { "names", names } }));
		}
	}
	return text;
}

Dictionary LlmAgent::pause() {
	Dictionary out;
	if (paused || pause_requested) {
		out["ok"] = true;
		out["code"] = "ok";
		out["paused"] = paused;
		out["pausing"] = pause_requested;
		out["phase"] = phase_name();
		return out;
	}
	if (phase != PHASE_STREAMING) {
		out["ok"] = false;
		out["code"] = "precondition_failed";
		out["message"] = "agent has no running step to pause";
		out["phase"] = phase_name();
		return out;
	}
	pause_requested = true;
	status = "pausing";
	revision++;
	out["ok"] = true;
	out["code"] = "ok";
	out["paused"] = false;
	out["pausing"] = true;
	out["phase"] = phase_name();
	return out;
}

Dictionary LlmAgent::resume() {
	Dictionary out;
	if (!paused) {
		out["ok"] = false;
		out["code"] = "precondition_failed";
		out["message"] = "agent is not paused";
		out["phase"] = phase_name();
		return out;
	}
	paused = false;
	pause_requested = false;
	paused_at_ms = 0;
	phase = PHASE_STREAMING;
	status = "executing";
	revision++;
	_start_request();
	out["ok"] = true;
	out["code"] = "ok";
	out["paused"] = false;
	out["phase"] = phase_name();
	out["status"] = status;
	return out;
}

Dictionary LlmAgent::context_state() const {
	Dictionary out = context_info.duplicate(true);
	out["messages"] = messages.size();
	out["budget_tokens"] = config.context_tokens;
	out["configured"] = config.is_configured();
	return out;
}

String LlmAgent::_resolve_tool_name_cached(const String &p_function_name, const HashMap<String, String> &p_map) const {
	if (p_function_name == "tool_search") {
		return "tool_search";
	}
	if (p_map.has(p_function_name)) {
		return p_map.get(p_function_name);
	}
	return String();
}

Array LlmAgent::history() const {
	// Runtime snapshots are request-time context, not conversation. Hide them
	// from chat rendering, message editing, summaries and exported evidence;
	// the Context panel reads them through context_info instead.
	Array out;
	for (int i = 0; i < messages.size(); i++) {
		if (messages[i].get_type() == Variant::DICTIONARY && ContextBuilder::is_runtime_context(Dictionary(messages[i]))) {
			continue;
		}
		out.push_back(messages[i]);
	}
	return out;
}

void LlmAgent::_reset_turn_tool_state() {
	tool_call_count = 0;
	read_tool_calls = 0;
	write_tool_calls = 0;
	write_ok_calls = 0;
	read_only_streak = 0;
	shell_read_streak = 0;
	read_target_counts.clear();
	last_tool_name = String();
	last_tool_target = String();
	last_tool_ok = false;
	recent_tool_calls.clear();
	images_sent = 0;
	images_sent_last = 0;
	attachments_sent = 0;
	attachments_sent_last = 0;
	images_sent_turn = 0;
	images_dropped = 0;
	images_dropped_budget = 0;
}

void LlmAgent::reset() {
	const String old_chat = chat_id;
	_clear_state();
	if (host != nullptr && !old_chat.is_empty() && !ephemeral) {
		host->chat_clear_messages(old_chat);
	}
}

void LlmAgent::_initialize_journal() {
	if (ephemeral || host == nullptr || chat_id.is_empty()) {
		journal.close();
		turn_sequence = 0;
		return;
	}
	String safe_chat = chat_id;
	safe_chat = safe_chat.replace("/", "_").replace("\\", "_").replace(":", "_");
	const String project_key = host->project_root_path().is_empty()
			? String("global")
			: host->project_root_path().sha256_text().substr(0, 12);
	journal.initialize("user://agent_journal/" + project_key + "/" + safe_chat + ".jsonl", chat_id);
	journal.set_event_listener([this](const Dictionary &p_event) {
		if (host != nullptr) {
			host->emit_kernel_event(p_event);
		}
	});
	turn_sequence = journal.last_turn();
	_restore_inbox_from_journal();
}

void LlmAgent::_journal(const String &p_type, const Dictionary &p_data) {
	if (ephemeral || p_type.is_empty()) {
		return;
	}
	journal.append(p_type, p_data, turn_sequence, step_count);
}

void LlmAgent::_journal_repair_notice() {
	int repaired = 0;
	for (int i = 0; i < messages.size(); i++) {
		if (messages[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = messages[i];
		if (String(message.get("role", "")) != "tool") {
			continue;
		}
		if (bool(message.get("recovered", false))) {
			repaired++;
			Dictionary event;
			event["callId"] = String(message.get("tool_call_id", ""));
			event["reason"] = "interrupted";
			_journal("tool/recovered", event);
		}
	}
	if (repaired > 0) {
		Dictionary data;
		data["results"] = repaired;
		data["reason"] = "the previous editor session ended before these tools returned";
		_journal("session/repair", data);
	}
}

} // namespace agent
