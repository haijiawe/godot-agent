#include "llm_agent.h"

#include "agent_host.h"
#include "llm/message_content_util.h"
#include "core/agent_prompt.h"
#include "core/agent_metrics.h"
#include "core/core_bind.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "core/templates/hash_set.h"
#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/object/worker_thread_pool.h"
#include "llm/llm_cache.h"
#include "llm/llm_providers.h"
#include "core/math/math_funcs.h"
#include "llm/core_tools.inc"
#include "goal/goal_model.h"
#include "project/acceptance.h"
#include "visual/execution_presentation.h"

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
		"Verify playable behaviour only through playtest.run and runtime.*. engine.call is a debug escape hatch and never acceptance evidence; when it returns precondition_failed switch to playtest instead of retrying the same call.\n"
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

Dictionary LlmAgent::describe() const {
	Dictionary out = config.describe();
	out["capabilities"] = capabilities();
	out["phase"] = phase_name();
	out["busy"] = is_busy();
	out["status"] = status;
	return out;
}

String LlmAgent::_function_name(const String &p_tool_name) {
	return p_tool_name.replace(".", "_");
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
	return out;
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
		effective_system += "\n" + vformat(
				agent_prompt("你已经连续 %d 次只读调用，本回合还没有成功写入。%s不要再换 offset 重读同一文件：信息够就立刻调用写工具。修改已有文件优先 workspace.write（path + content 整文件重写，overwrite=true），失败再 apply_patch；已打开场景里增删节点优先 scene.mutate（operation=create, scene_path, parent_path, name 即可实例化场景）。信息不够就用一句话说明缺什么并停止。",
						"You have made %d consecutive read-only calls and no successful write this turn. %sDo not re-read the same file with a different offset: if you have enough information, call a write tool now. For existing files prefer workspace.write (path + content, whole-file rewrite, overwrite=true); if that fails, use apply_patch. For adding or removing nodes in an open scene prefer scene.mutate (operation=create, scene_path, parent_path, name can instantiate a scene). If information is insufficient, state what is missing in one sentence and stop."),
				read_only_streak, attempts);
	}
	// G293: the step budget doubles as a reply budget. Without this a real run
	// burns every step on probing tools and ends at `max_steps` with no answer
	// for the user. The warning rides on the system prompt instead of the
	// transcript, so it never pollutes the saved chat history.
	if (summary_only) {
		effective_system += "\n" + agent_prompt("本轮是收尾轮：工具已经关闭，再请求工具也不会执行。直接输出最终答复（纯文本，不要调用工具，使用当前界面语言）：做了什么、文件路径、如何验证、当前状态，以及没做完的部分。不要再描述下一步打算。",
				"This is the wrap-up turn: tools are closed and further tool requests will not run. Output the final answer directly (plain text, no tool calls, in the current UI language): what was done, file paths, how it was verified, current state, and what remains. Do not describe next steps.");
	} else if (config.auto_continue && config.wind_down_steps > 0 &&
			config.max_steps - step_count <= config.wind_down_steps) {
		effective_system += "\n" + vformat(agent_prompt("步数预算只剩 %d 步（上限 %d，已用 %d）。立刻停止探索和反复调试：先把已有改动保存好（staged 就调 changes.keep），然后把本轮结果写成最终答复（做了什么、文件路径、如何验证、当前状态、没做完的部分）。不要再开新的排查或打磨。",
												 "Only %d steps remain (limit %d, used %d). Stop exploring and repeated debugging now: save existing changes (call changes.keep if staged), then write the result as a final answer (what was done, file paths, how it was verified, current state, what remains). Do not start new investigation or polishing."),
				MAX(0, config.max_steps - step_count), config.max_steps, step_count);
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

Dictionary LlmAgent::retry_failed_tools(const String &p_session_id) {	Dictionary out;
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
		result["message"] = vformat(
				TTR("exec.run has only been reading files for the last %d calls. Each one costs a step and an approval, and returns what the in-process tools already answer: use workspace.read (path) for one file, workspace.list (path) for a directory, workspace.search (query) to locate a symbol or string, project.setting to inspect project.godot. Keep exec.run for builds, tests, and git; if a shell read is genuinely required, say why in one line."),
				shell_read_streak);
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
			result["message"] = vformat(
					TTR("The scene file was read %d times without a successful write. Stop reading the .tscn in offset chunks: use scene.query (scene_path, include_properties=false) to inspect the node structure, or write directly with scene.mutate; use workspace.search to locate a node/property. If information is truly missing, say what is missing and stop."),
					read_seen);
		} else {
			result["message"] = vformat(
					TTR("The same target was read %d times without a successful write. Stop reading. The next step must call a write tool: for existing files prefer workspace.write (path + content whole-file rewrite, overwrite=true); for open scenes prefer scene.mutate (operation=create, scene_path, parent_path, name). If information is truly missing, say what is missing and stop."),
					read_seen);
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

String LlmAgent::_tool_preference(const String &p_tool) const {
	if (host == nullptr || chat_id.is_empty()) {
		return String();
	}
	const Dictionary preferences = host->chat_tool_preferences(chat_id);
	const String mode = String(preferences.get(p_tool, "")).strip_edges().to_lower();
	return (mode == "allow" || mode == "deny") ? mode : String();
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
		out["message"] = vformat(
				TTR("The model called an unresolvable tool name \"%s\"; the function name must be the tool name with dots replaced by underscores (for example workspace.write -> workspace_write)."),
				function_name);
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
			? vformat(TTR("Approved by %s"), actor_label)
			: (p_reason.is_empty() ? vformat(TTR("%s rejected this tool call"), actor_label) : p_reason);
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
		rejected["message"] = p_reason.is_empty() ? vformat(TTR("%s rejected this tool call"), actor_label) : p_reason;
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
		notice["content"] = vformat(TTR("The model hit the output limit %d times in a row (max_tokens=%d), and the last response produced no usable tool call or text. This turn ends here. Ask me to \"continue\", or split the task into smaller pieces."), truncation_streak, config.max_tokens);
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
	return vformat(TTR("You cannot wrap up yet: the project acceptance contract (res://.agent/acceptance.json) still has %d failing item(s) (plus %d warning(s)).%s\n\nFix the code according to the fix for each item, then call project.acceptance action=check, run playtest.run to self-test (use the contract command names verbatim, do not invent names), and only then summarize."),
			errors, warnings, lines);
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

String LlmAgent::_stop_summary_text() const {
	if (status != "max_steps" && status != "done:summary") {
		return String();
	}
	String text = vformat(
			TTR("[Step budget exhausted] This turn made %d tool calls: %d reads, %d write attempts (%d succeeded); the last was %s."),
			tool_call_count, read_tool_calls, write_tool_calls, write_ok_calls,
			last_tool_name.is_empty() ? TTR("none") : last_tool_name);
	if (!summary_requested_tools.is_empty()) {
		String names;
		for (int i = 0; i < summary_requested_tools.size() && i < 4; i++) {
			if (!names.is_empty()) {
				names += ", ";
			}
			names += summary_requested_tools[i];
		}
		text += vformat(TTR("The model wanted to call %s next, but the budget rejected it."), names);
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
			text += vformat(TTR("%d file(s) are still in the session staging layer and not on disk (%s): call changes.keep to apply them, or changes.revert to discard them."),
					staged.size(), names);
		}
	}
	return text;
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
		bool hook_retry = false;		if (host != nullptr && !ephemeral && host->has_hooks("request-error")) {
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

Dictionary LlmAgent::context_state() const {
	Dictionary out = context_info.duplicate(true);
	out["messages"] = messages.size();
	out["budget_tokens"] = config.context_tokens;
	out["configured"] = config.is_configured();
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
		// The diff tail stats written files on disk; fold modification time so an
		// out-of-band edit invalidates the cached projection.
		_projection_mix(sig, FileAccess::get_modified_time(E.key));
		_projection_mix(sig, uint64_t(FileAccess::get_size(E.key)));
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

String LlmAgent::_resolve_tool_name_cached(const String &p_function_name, const HashMap<String, String> &p_map) const {
	if (p_function_name == "tool_search") {
		return "tool_search";
	}
	if (p_map.has(p_function_name)) {
		return p_map.get(p_function_name);
	}
	return String();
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
		bool after_exists = false;
		String after_text;
		if (text_supported) {
			after_text = _read_text_for_diff(path, after_exists);
		} else {
			after_exists = _file_exists_for_diff(path);
		}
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

void LlmAgent::_clear_state() {
	stream.cancel();
	_stop_summarizer();
	repeat_guard.reset();
	loaded_tool_names.clear();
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

