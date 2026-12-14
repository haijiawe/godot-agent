#include "team_policy.h"

#include "core/agent_prompt.h"
#include "core/error/error_macros.h"
#include "core/io/file_access.h"
#include "core/io/json.h"

namespace agent {

String TeamPolicy::_label_for(const String &p_name) {
	// Role ids stay stable for policy files and tool calls; the UI shows these
	// Chinese labels instead of exposing the English ids.
	if (p_name == "viewer") {
		return TTR("Inspector Role");
	}
	if (p_name == "orchestrator") {
		return TTR("Orchestrator");
	}
	if (p_name == "engine-core") {
		return TTR("Engine Core");
	}
	if (p_name == "renderer") {
		return TTR("Rendering");
	}
	if (p_name == "physics") {
		return TTR("Physics");
	}
	if (p_name == "build") {
		return TTR("Build");
	}
	if (p_name == "module") {
		return TTR("Modules");
	}
	if (p_name == "patch-docs") {
		return TTR("Patch Docs");
	}
	if (p_name == "designer") {
		return TTR("Lead Designer");
	}
	if (p_name == "level") {
		return TTR("Level Designer");
	}
	if (p_name == "narrative") {
		return TTR("Narrative Designer");
	}
	if (p_name == "art") {
		return TTR("Art Lead");
	}
	if (p_name == "audio") {
		return TTR("Audio Designer");
	}
	if (p_name == "engineer") {
		return TTR("Lead Programmer");
	}
	if (p_name == "scene") {
		return TTR("Scene");
	}
	if (p_name == "script") {
		return TTR("Script");
	}
	if (p_name == "resource") {
		return TTR("Resource");
	}
	if (p_name == "ui") {
		return TTR("UI and UX Design");
	}
	if (p_name == "qa") {
		return TTR("QA");
	}
	if (p_name == "docs") {
		return TTR("Docs");
	}
	if (p_name == "combat") {
		return TTR("Combat Designer");
	}
	if (p_name == "numeric") {
		return TTR("Numeric Designer");
	}
	if (p_name == "concept") {
		return TTR("Concept Art");
	}
	if (p_name == "model-3d") {
		return TTR("3D Character");
	}
	if (p_name == "environment") {
		return TTR("3D Environment");
	}
	if (p_name == "animation") {
		return TTR("Animation");
	}
	if (p_name == "vfx") {
		return TTR("VFX");
	}
	if (p_name == "tech-art") {
		return TTR("Technical Art (TA)");
	}
	if (p_name == "performance") {
		return TTR("Performance and Compatibility QA");
	}
	if (p_name == "release") {
		return TTR("Build and Release");
	}
	if (p_name == "localization") {
		return TTR("Localization");
	}
	if (p_name == "program-lead") {
		return TTR("Lead Programmer");
	}
	if (p_name == "godot") {
		return TTR("Godot Game Development");
	}
	if (p_name == "engine-dev") {
		return TTR("Engine and Graphics Development");
	}
	if (p_name == "server") {
		return TTR("Server Development");
	}
	if (p_name == "admin") {
		return TTR("Admin");
	}
	return p_name;
}

void TeamPolicy::clear() {
	loaded = false;
	valid = true;
	path = String();
	preset = String();
	default_role = String();
	error = String();
	roles.clear();
}

const TeamPolicy::Role *TeamPolicy::_find_role(const String &p_name) const {
	for (int i = 0; i < roles.size(); i++) {
		if (roles[i].name == p_name) {
			return &roles[i];
		}
	}
	return nullptr;
}

bool TeamPolicy::_matches(const String &p_pattern, const String &p_tool) {
	if (p_pattern == "*") {
		return true;
	}
	if (p_pattern.ends_with("*")) {
		return p_tool.begins_with(p_pattern.substr(0, p_pattern.length() - 1));
	}
	return p_pattern == p_tool;
}

bool TeamPolicy::_read_patterns(const Variant &p_value, Vector<String> &r_out, String &r_error) {
	if (p_value.get_type() != Variant::ARRAY) {
		r_error = "allow/deny must be an array of tool-name patterns";
		return false;
	}
	const Array patterns = p_value;
	for (int i = 0; i < patterns.size(); i++) {
		if (patterns[i].get_type() != Variant::STRING) {
			r_error = "allow/deny entries must be strings";
			return false;
		}
		const String pattern = String(patterns[i]).strip_edges();
		if (pattern.is_empty()) {
			r_error = "allow/deny entries must not be empty";
			return false;
		}
		if (pattern.find(" ") >= 0 || pattern.find("\t") >= 0) {
			r_error = "allow/deny patterns must not contain whitespace";
			return false;
		}
		r_out.push_back(pattern);
	}
	return true;
}

bool TeamPolicy::_read_rules(const Variant &p_value, Vector<Rule> &r_out, String &r_error) {
	if (p_value.get_type() != Variant::ARRAY) {
		r_error = "rules must be an array";
		return false;
	}
	const Array rules = p_value;
	for (int i = 0; i < rules.size(); i++) {
		if (rules[i].get_type() != Variant::DICTIONARY) {
			r_error = "rule entries must be objects";
			return false;
		}
		const Dictionary rule_dict = rules[i];
		Rule rule;
		const Variant tool_value = rule_dict.get("tool", Variant());
		if (tool_value.get_type() != Variant::STRING) {
			r_error = "rule tool must be a string";
			return false;
		}
		rule.tool = String(tool_value).strip_edges();
		if (rule.tool.is_empty() || rule.tool.find(" ") >= 0 || rule.tool.find("\t") >= 0) {
			r_error = "rule tool must be a non-empty pattern without whitespace";
			return false;
		}

		const Variant path_args_value = rule_dict.get("path_args", Variant());
		if (path_args_value.get_type() != Variant::ARRAY) {
			r_error = "rule path_args must be an array of argument names";
			return false;
		}
		const Array path_args = path_args_value;
		for (int a = 0; a < path_args.size(); a++) {
			if (path_args[a].get_type() != Variant::STRING) {
				r_error = "rule path_args entries must be strings";
				return false;
			}
			const String arg = String(path_args[a]).strip_edges();
			if (arg.is_empty() || arg.find(" ") >= 0 || arg.find("\t") >= 0) {
				r_error = "rule path_args entries must be non-empty without whitespace";
				return false;
			}
			rule.path_args.push_back(arg);
		}
		if (rule.path_args.is_empty()) {
			r_error = "rule path_args must not be empty";
			return false;
		}

		const char *path_keys[2] = { "allow_paths", "deny_paths" };
		Vector<String> *path_lists[2] = { &rule.allow_paths, &rule.deny_paths };
		for (int k = 0; k < 2; k++) {
			const Variant paths_value = rule_dict.get(path_keys[k], Variant());
			if (paths_value.get_type() == Variant::NIL) {
				continue;
			}
			if (paths_value.get_type() != Variant::ARRAY) {
				r_error = String("rule ") + path_keys[k] + " must be an array";
				return false;
			}
			const Array paths = paths_value;
			for (int p = 0; p < paths.size(); p++) {
				if (paths[p].get_type() != Variant::STRING) {
					r_error = String("rule ") + path_keys[k] + " entries must be strings";
					return false;
				}
				String path = String(paths[p]).strip_edges().replace("\\", "/");
				if (path.is_empty() || path.find(" ") >= 0 || path.find("\t") >= 0) {
					r_error = String("rule ") + path_keys[k] + " entries must be non-empty without whitespace";
					return false;
				}
				if (path != "*" && !path.begins_with("res://") && !path.begins_with("user://")) {
					r_error = String("rule ") + path_keys[k] + " entries must start with res:// or user:// (or be *)";
					return false;
				}
				if (path.contains("..")) {
					r_error = String("rule ") + path_keys[k] + " entries must not contain '..'";
					return false;
				}
				path_lists[k]->push_back(path);
			}
		}
		if (rule.allow_paths.is_empty() && rule.deny_paths.is_empty()) {
			r_error = "rule must declare allow_paths or deny_paths";
			return false;
		}
		r_out.push_back(rule);
	}
	return true;
}

void TeamPolicy::_upsert_role(Vector<Role> &r_roles, const Role &p_role) {
	for (int i = 0; i < r_roles.size(); i++) {
		if (r_roles[i].name == p_role.name) {
			r_roles.write[i] = p_role;
			return;
		}
	}
	r_roles.push_back(p_role);
}

bool TeamPolicy::_load_preset(const String &p_name, Vector<Role> &r_out, String &r_error) {
	if (p_name == "godot-engine-team") {
		if (!_load_engine_preset(r_out)) {
			r_error = "could not load preset 'godot-engine-team'";
			return false;
		}
		return true;
	}
	if (p_name == "godot-game-team") {
		if (!_load_game_preset(r_out)) {
			r_error = "could not load preset 'godot-game-team'";
			return false;
		}
		return true;
	}
	if (p_name != "godot-team") {
		r_error = "unknown preset '" + p_name + "'";
		return false;
	}
	r_out.clear();

	Role viewer;
	viewer.name = "viewer";
	viewer.description = TTR("Read-only inspection: inspect scenes, resources, logs, and project state without changing anything.");
	viewer.allow.push_back("scene.query");
	viewer.allow.push_back("workspace.read");
	viewer.allow.push_back("workspace.search");
	viewer.allow.push_back("workspace.symbols");
	viewer.allow.push_back("workspace.diagnostics");
	viewer.allow.push_back("resource.query");
	viewer.allow.push_back("resource.references");
	viewer.allow.push_back("resource.import_status");
	viewer.allow.push_back("logs.query");
	viewer.allow.push_back("editor.view");
	viewer.allow.push_back("project.query");
	viewer.allow.push_back("git.status");
	viewer.allow.push_back("git.diff");
	viewer.allow.push_back("git.log");
	r_out.push_back(viewer);

	Role orchestrator;
	orchestrator.name = "orchestrator";
	orchestrator.description = TTR("Orchestration: split tasks, dispatch subagents, summarize and accept; read-only checks, no direct project edits.");
	orchestrator.allow.push_back("agent.*");
	orchestrator.allow.push_back("task.*");
	orchestrator.allow.push_back("scene.query");
	orchestrator.allow.push_back("workspace.read");
	orchestrator.allow.push_back("workspace.search");
	orchestrator.allow.push_back("workspace.symbols");
	orchestrator.allow.push_back("workspace.diagnostics");
	orchestrator.allow.push_back("resource.query");
	orchestrator.allow.push_back("resource.references");
	orchestrator.allow.push_back("resource.import_status");
	orchestrator.allow.push_back("logs.query");
	orchestrator.allow.push_back("editor.open");
	orchestrator.allow.push_back("editor.view");
	orchestrator.allow.push_back("project.query");
	orchestrator.allow.push_back("git.status");
	orchestrator.allow.push_back("git.diff");
	orchestrator.allow.push_back("git.log");
	r_out.push_back(orchestrator);

	Role scene;
	scene.name = "scene";
	scene.description = TTR("Scenes and levels: node tree, scene saving, animation, tiles, navigation, physics, and environment.");
	scene.allow.push_back("scene.*");
	scene.allow.push_back("editor.open");
	scene.allow.push_back("editor.undo");
	scene.allow.push_back("editor.selection");
	scene.allow.push_back("editor.view");
	scene.allow.push_back("animation.*");
	scene.allow.push_back("curve.mutate");
	scene.allow.push_back("tilemap.*");
	scene.allow.push_back("gridmap.*");
	scene.allow.push_back("navigation.*");
	scene.allow.push_back("physics.*");
	scene.allow.push_back("particles.*");
	scene.allow.push_back("world.*");
	scene.allow.push_back("audio.query");
	scene.allow.push_back("material.query");
	scene.allow.push_back("resource.query");
	scene.allow.push_back("resource.references");
	scene.allow.push_back("resource.import_status");
	scene.allow.push_back("workspace.read");
	scene.allow.push_back("workspace.search");
	scene.allow.push_back("workspace.symbols");
	scene.allow.push_back("workspace.diagnostics");
	scene.allow.push_back("logs.query");
	r_out.push_back(scene);

	Role script;
	script.name = "script";
	script.description = TTR("Scripts and project code: read/write patches, run/format/rename scripts, project settings, and tests.");
	script.allow.push_back("workspace.*");
	script.allow.push_back("script.*");
	script.allow.push_back("editor.open");
	script.allow.push_back("editor.undo");
	script.allow.push_back("editor.selection");
	script.allow.push_back("editor.view");
	script.allow.push_back("project.*");
	script.allow.push_back("test.run");
	script.allow.push_back("logs.*");
	script.allow.push_back("git.*");
	script.allow.push_back("engine.classdb");
	script.allow.push_back("task.*");
	script.allow.push_back("resource.query");
	script.allow.push_back("resource.import_status");
	r_out.push_back(script);

	Role resource;
	resource.name = "resource";
	resource.description = TTR("Resources and assets: import/save/migrate, images, meshes, materials, themes, audio, and localization.");
	resource.allow.push_back("resource.*");
	resource.allow.push_back("image.*");
	resource.allow.push_back("mesh.*");
	resource.allow.push_back("mesh_library.mutate");
	resource.allow.push_back("multimesh.mutate");
	resource.allow.push_back("material.*");
	resource.allow.push_back("theme.*");
	resource.allow.push_back("localization.*");
	resource.allow.push_back("audio.*");
	resource.allow.push_back("animation.*");
	resource.allow.push_back("curve.mutate");
	resource.allow.push_back("skeleton.mutate");
	resource.allow.push_back("particles.*");
	resource.allow.push_back("workspace.read");
	resource.allow.push_back("workspace.search");
	resource.allow.push_back("editor.open");
	resource.allow.push_back("editor.undo");
	resource.allow.push_back("editor.selection");
	resource.allow.push_back("editor.view");
	resource.allow.push_back("project.query");
	resource.allow.push_back("logs.query");
	r_out.push_back(resource);

	Role ui;
	ui.name = "ui";
	ui.description = TTR("UI and interaction: editor UI query/actions, themes, Control scene construction, and localization.");
	ui.allow.push_back("editor.ui_query");
	ui.allow.push_back("editor.ui_edit");
	ui.allow.push_back("editor.ui_act");
	ui.allow.push_back("editor.open");
	ui.allow.push_back("editor.undo");
	ui.allow.push_back("editor.selection");
	ui.allow.push_back("editor.view");
	ui.allow.push_back("theme.*");
	ui.allow.push_back("localization.*");
	ui.allow.push_back("scene.create");
	ui.allow.push_back("scene.mutate");
	ui.allow.push_back("scene.query");
	ui.allow.push_back("scene.save");
	ui.allow.push_back("scene.open");
	ui.allow.push_back("resource.query");
	ui.allow.push_back("resource.references");
	ui.allow.push_back("resource.import_status");
	ui.allow.push_back("workspace.read");
	ui.allow.push_back("workspace.search");
	ui.allow.push_back("workspace.symbols");
	ui.allow.push_back("workspace.diagnostics");
	ui.allow.push_back("logs.query");
	r_out.push_back(ui);

	Role qa;
	qa.name = "qa";
	qa.description = TTR("Quality and runtime: tests, logs, runtime control/capture, debugging, and read-only verification.");
	qa.allow.push_back("test.run");
	qa.allow.push_back("logs.*");
	qa.allow.push_back("runtime.*");
	qa.allow.push_back("debug.*");
	qa.allow.push_back("scene.query");
	qa.allow.push_back("resource.query");
	qa.allow.push_back("resource.import_status");
	qa.allow.push_back("workspace.read");
	qa.allow.push_back("workspace.search");
	qa.allow.push_back("workspace.symbols");
	qa.allow.push_back("workspace.diagnostics");
	qa.allow.push_back("editor.view");
	qa.allow.push_back("project.query");
	qa.allow.push_back("task.plan");
	qa.allow.push_back("task.status");
	qa.allow.push_back("task.verify");
	qa.allow.push_back("task.cleanup");
	qa.allow.push_back("git.status");
	qa.allow.push_back("git.diff");
	qa.allow.push_back("git.log");
	r_out.push_back(qa);

	Role admin;
	admin.name = "admin";
	admin.description = TTR("Full project access: all tools; for administrators or trusted sessions only.");
	admin.allow.push_back("*");
	r_out.push_back(admin);

	return true;
}


static String _builtin_role_standard(const String &p_name) {
	if (p_name == "tools") {
		return agent_prompt("交付一条能重复跑的命令：入口、参数、退出码、超时和日志位置都写清；管线改动先在干净工程复现一次；验收看命令输出和产物，不看描述。", "Deliver a command that can be run repeatedly: entry point, arguments, exit code, timeout, and log location are all explicit; reproduce a pipeline change on a clean project first; accept with command output and artifacts, not descriptions.");
	}
	if (p_name == "security") {
		return agent_prompt("先说清影响面：谁能触发、能拿到什么、能改什么、怎么退回去；每条结论配复现命令和修复后的输出；许可与来源要原文证据，不用“应该没问题”结案。", "State the blast radius first: who can trigger it, what they can read, what they can change, and how to roll back; pair every conclusion with a repro command and post-fix output; licence and provenance need primary evidence, never a should-be-fine verdict.");
	}
	if (p_name == "orchestrator") {
		return agent_prompt("派工单写清目标、输入、工具边界、交付物和验收命令；自己不越权改工程；最终用回读、构建或测试证据验收，不把成员自述当完成。", "Write the work order with goal, inputs, tool boundaries, deliverables, and acceptance commands; do not exceed your own authority to edit the project; accept only with read-back, build, or test evidence, not member self-reports.");
	}
	if (p_name == "qa") {
		return agent_prompt("每条结论带环境、复现步骤、日志/截图或工具证据；覆盖正常、边界和失败路径；不以“用例跑过”代替可复现证据。", "Every conclusion carries environment, repro steps, logs/screenshots, or tool evidence; cover normal, boundary, and failure paths; a passing test case is not a substitute for reproducible evidence.");
	}
	if (p_name == "performance") {
		return agent_prompt("先定预算和基线，固定场景、分辨率、设备采样；报告 p50/p95、峰值、瓶颈证据和回归对比，不凭感觉优化。", "Set the budget and baseline first; fix scene, resolution, and device sampling; report p50/p95, peaks, bottleneck evidence, and regression comparisons; do not optimize by feel.");
	}
	if (p_name == "release") {
		return agent_prompt("导出预设、版本号、包体、签名/权限和平台限制逐项核对；用真实导出产物、安装/启动结果验收。", "Check export preset, version, package size, signing/permissions, and platform limits item by item; accept with the real export artifact and install/launch results.");
	}
	if (p_name == "localization") {
		return agent_prompt("术语表先定，翻译键与上下文一致；导入后回读，检查缺键、占位符和换行；不硬编码剧情逻辑。", "Define the glossary first; keep translation keys and context consistent; read back after import and check missing keys, placeholders, and line breaks; do not hardcode story logic.");
	}
	if (p_name == "designer") {
		return agent_prompt("规则写成可执行状态、公式和验收；范围、优先级、失败态与平衡目标明确；拆分给战斗/数值/关卡/文案时不越权。", "Write rules as executable states, formulas, and acceptance; make scope, priority, failure states, and balance goals explicit; when delegating to combat/numeric/level/narrative, do not overstep.");
	}
	if (p_name == "combat") {
		return agent_prompt("技能、命中、伤害、状态有公式和边界；手感用帧数/时序描述；用运行时战斗用例验证，不只看配置。", "Skills, hits, damage, and states have formulas and boundaries; describe feel with frames/timing; verify with runtime combat cases, not configuration alone.");
	}
	if (p_name == "numeric") {
		return agent_prompt("公式、单位、取整、上下限、曲线和产出消耗闭环；用脚本复算并给敏感性和极端值；不改表现层。", "Formulas, units, rounding, caps, curves, and resource loops are closed; recompute with scripts and cover sensitivity and extremes; do not change presentation.");
	}
	if (p_name == "level") {
		return agent_prompt("白盒先通再美化；动线、视线、掩体和节奏有截图/路径证据；导航与碰撞真实烘焙后再验收。", "Blockout first, then beautify; provide screenshot/path evidence for flow, sightlines, cover, and pacing; accept only after navigation and collision are really baked.");
	}
	if (p_name == "narrative") {
		return agent_prompt("人物动机、冲突、信息释放和分支后果一致；文本进资源可回读；术语和语气统一，不写无法实现的剧情。", "Character motivation, conflict, information release, and branch consequences stay consistent; text goes into resources and is read back; keep terminology and tone consistent; do not write unshippable story.");
	}
	if (p_name == "art") {
		return agent_prompt("先定风格板、资源规范和预算；命名、尺寸、材质、LOD 与导入设置可回读；截图对比验收，不写玩法脚本。", "Set the style board, asset spec, and budget first; names, dimensions, materials, LODs, and import settings are readable; accept with screenshot comparisons; do not write gameplay scripts.");
	}
	if (p_name == "concept") {
		return agent_prompt("概念图服务玩法与镜头，不只好看；给出色板、轮廓、材质和关键道具说明；按游戏内视角验收。", "Concept art serves gameplay and camera, not just beauty; provide palette, silhouette, material, and key prop notes; accept from the in-game viewpoint.");
	}
	if (p_name == "model-3d") {
		return agent_prompt("拓扑、UV、材质、骨骼、蒙皮、碰撞和 LOD 规格明确；导入后检查缩放、朝向、材质槽和面数。", "Topology, UVs, materials, skeleton, skinning, collision, and LOD specs are explicit; after import check scale, orientation, material slots, and triangle counts.");
	}
	if (p_name == "environment") {
		return agent_prompt("布局服务动线与战斗；资产密度、光照、雾效和性能预算受控；用游戏内截图和帧数据验收。", "Layout serves flow and combat; asset density, lighting, fog, and performance budgets are controlled; accept with in-game screenshots and frame data.");
	}
	if (p_name == "ui") {
		return agent_prompt("信息层级、焦点顺序、键鼠/手柄可达、缩放和本地化长度都验证；用运行时截图和输入路径验收。", "Verify information hierarchy, focus order, mouse/keyboard/gamepad reachability, scaling, and localization length; accept with runtime screenshots and input paths.");
	}
	if (p_name == "animation") {
		return agent_prompt("时间轴、循环、过渡、根运动和事件标记清楚；在引擎里看混合、打断和结束态，不只看曲线。", "Timeline, looping, transitions, root motion, and event markers are clear; check blending, interruption, and end states in the engine, not curves alone.");
	}
	if (p_name == "vfx") {
		return agent_prompt("先定节奏、层级、颜色和性能预算；粒子数量、过绘制和材质可查；用游戏内截图和帧时间验收。", "Set rhythm, hierarchy, color, and performance budget first; particle counts, overdraw, and materials are inspectable; accept with in-game screenshots and frame time.");
	}
	if (p_name == "tech-art") {
		return agent_prompt("Shader、材质、粒子、LOD 有性能预算和平台约束；给出截图、帧时间、变体/编译成本；不写玩法逻辑。", "Shaders, materials, particles, and LODs have performance budgets and platform constraints; provide screenshots, frame time, and variant/compile cost; do not write gameplay logic.");
	}
	if (p_name == "audio") {
		return agent_prompt("总线、效果器、衰减、优先级和触发时序明确；用峰值、总线状态和实际播放验证，不只看资源属性。", "Bus, effects, attenuation, priority, and trigger timing are explicit; verify with peaks, bus state, and actual playback, not resource properties alone.");
	}
	if (p_name == "program-lead") {
		return agent_prompt("先定接口、数据流、失败态和回滚；最小 diff 实现并跑构建、测试和真实运行；Code Review 指出风险而不是重写。", "Define interfaces, data flow, failure states, and rollback first; implement the smallest diff and run build, tests, and real execution; Code Review points out risks rather than rewriting.");
	}
	if (p_name == "godot") {
		return agent_prompt("按 Godot 场景/节点/资源习惯实现；改动可运行、可回读、可回滚；用 playtest 或构建验证，不留半成品。", "Follow Godot scene/node/resource conventions; changes are runnable, readable, and reversible; verify with playtest or build; leave no half-finished work.");
	}
	if (p_name == "engine-dev") {
		return agent_prompt("先复现并定位到模块/调用链；补丁最小可回退，编译 0 错误并跑相关回归；不把游戏内容工作混进来。", "Reproduce and locate the module/call chain first; keep the patch minimal and reversible; compile with 0 errors and run relevant regressions; do not mix in game content work.");
	}
	if (p_name == "server") {
		return agent_prompt("协议、权威状态、幂等/重试、延迟和断线重连说清楚；用多客户端或运行时用例验证，不假设网络可靠。", "Explain protocol, authoritative state, idempotency/retry, latency, and reconnect; verify with multiple clients or runtime cases; do not assume the network is reliable.");
	}
	if (p_name == "viewer") {
		return agent_prompt("只读；结论必须能落到文件、符号、日志或工具结果，禁止声称执行了写操作。", "Read-only; conclusions must land on files, symbols, logs, or tool results; never claim a write was performed.");
	}
	if (p_name == "engine-core") {
		return agent_prompt("先复现并定位调用链；补丁最小可回退；编译 0 错误，跑相关引擎回归并报告未覆盖项。", "Reproduce and locate the call chain first; keep the patch minimal and reversible; compile with 0 errors, run relevant engine regressions, and report uncovered areas.");
	}
	if (p_name == "renderer") {
		return agent_prompt("固定场景、分辨率、驱动和采样；用截图、帧时间与视觉回归对比，不凭肉眼单帧下结论。", "Fix scene, resolution, driver, and sampling; compare screenshots, frame time, and visual regressions; do not judge from a single frame by eye.");
	}
	if (p_name == "physics") {
		return agent_prompt("先定确定性/性能口径；用固定步长、边界场景和游戏内回归验证，不只看单元测试。", "Set determinism/performance criteria first; verify with fixed steps, edge scenes, and in-game regressions, not unit tests alone.");
	}
	if (p_name == "build") {
		return agent_prompt("构建/测试命令、退出码、耗时和日志齐全；失败要定位到第一处真实错误，不把环境问题当代码问题。", "Build/test commands, exit codes, duration, and logs are complete; on failure, locate the first real error; do not mistake environment issues for code issues.");
	}
	if (p_name == "module") {
		return agent_prompt("模块注册、插件生命周期和 EditorSettings 变更可回读；编译并验证编辑器启动/关闭，不留下悬挂单例。", "Module registration, plugin lifecycle, and EditorSettings changes are readable; compile and verify editor startup/shutdown; leave no dangling singleton.");
	}
	if (p_name == "patch-docs") {
		return agent_prompt("补丁与说明同名同源，记录基线、冲突点和 rebase 依据；文档命令可复现。", "Patch and notes share the same name and source; record baseline, conflict points, and rebase basis; document commands that can be reproduced.");
	}
	return String();
}

bool TeamPolicy::_load_engine_preset(Vector<Role> &r_out) {
	r_out.clear();

	Role viewer;
	viewer.name = "viewer";
	viewer.description = TTR("Engine read-only inspection: read C++/module source, symbols, logs, ClassDB, and Git state without changing files.");
	viewer.allow.push_back("workspace.read");
	viewer.allow.push_back("workspace.search");
	viewer.allow.push_back("workspace.symbols");
	viewer.allow.push_back("workspace.diagnostics");
	viewer.allow.push_back("engine.classdb");
	viewer.allow.push_back("logs.query");
	viewer.allow.push_back("project.query");
	viewer.allow.push_back("git.status");
	viewer.allow.push_back("git.diff");
	viewer.allow.push_back("git.log");
	viewer.allow.push_back("editor.open");
	viewer.allow.push_back("editor.view");
	r_out.push_back(viewer);

	Role orchestrator;
	orchestrator.name = "orchestrator";
	orchestrator.description = TTR("Engine orchestration: split tasks, dispatch subagents, run builds/tests and accept; no direct engine source edits.");
	orchestrator.allow.push_back("agent.*");
	orchestrator.allow.push_back("task.*");
	orchestrator.allow.push_back("engine.build");
	orchestrator.allow.push_back("test.run");
	orchestrator.allow.push_back("workspace.read");
	orchestrator.allow.push_back("workspace.search");
	orchestrator.allow.push_back("workspace.symbols");
	orchestrator.allow.push_back("workspace.diagnostics");
	orchestrator.allow.push_back("engine.classdb");
	orchestrator.allow.push_back("logs.query");
	orchestrator.allow.push_back("project.query");
	orchestrator.allow.push_back("git.status");
	orchestrator.allow.push_back("git.diff");
	orchestrator.allow.push_back("git.log");
	orchestrator.allow.push_back("editor.open");
	orchestrator.allow.push_back("editor.view");
	r_out.push_back(orchestrator);

	Role engine_core;
	engine_core.name = "engine-core";
	engine_core.description = TTR("Engine core: change core/object/scene/servers and module C++, compile and run regressions.");
	engine_core.allow.push_back("workspace.*");
	engine_core.allow.push_back("git.*");
	engine_core.allow.push_back("logs.*");
	engine_core.allow.push_back("editor.open");
	engine_core.allow.push_back("editor.undo");
	engine_core.allow.push_back("editor.selection");
	engine_core.allow.push_back("editor.view");
	engine_core.allow.push_back("engine.classdb");
	engine_core.allow.push_back("engine.build");
	engine_core.allow.push_back("test.run");
	engine_core.allow.push_back("project.query");
	engine_core.allow.push_back("resource.query");
	engine_core.allow.push_back("task.*");
	engine_core.allow.push_back("debug.*");
	r_out.push_back(engine_core);

	Role renderer;
	renderer.name = "renderer";
	renderer.description = TTR("Rendering: change render backends/shaders/visual parameters; use screenshots and frame analysis for visual regressions.");
	renderer.allow.push_back("workspace.*");
	renderer.allow.push_back("git.*");
	renderer.allow.push_back("logs.*");
	renderer.allow.push_back("editor.open");
	renderer.allow.push_back("editor.undo");
	renderer.allow.push_back("editor.selection");
	renderer.allow.push_back("editor.view");
	renderer.allow.push_back("engine.classdb");
	renderer.allow.push_back("engine.build");
	renderer.allow.push_back("engine.render");
	renderer.allow.push_back("runtime.capture");
	renderer.allow.push_back("runtime.wait");
	renderer.allow.push_back("runtime.stats");
	renderer.allow.push_back("scene.query");
	renderer.allow.push_back("resource.query");
	renderer.allow.push_back("resource.references");
	renderer.allow.push_back("test.run");
	renderer.allow.push_back("task.*");
	r_out.push_back(renderer);

	Role physics;
	physics.name = "physics";
	physics.description = TTR("Physics: change physics servers/node behavior; run determinism, performance, and in-game regressions.");
	physics.allow.push_back("workspace.*");
	physics.allow.push_back("git.*");
	physics.allow.push_back("logs.*");
	physics.allow.push_back("editor.open");
	physics.allow.push_back("editor.undo");
	physics.allow.push_back("editor.selection");
	physics.allow.push_back("editor.view");
	physics.allow.push_back("engine.classdb");
	physics.allow.push_back("engine.build");
	physics.allow.push_back("physics.*");
	physics.allow.push_back("scene.query");
	physics.allow.push_back("runtime.*");
	physics.allow.push_back("debug.*");
	physics.allow.push_back("test.run");
	physics.allow.push_back("task.*");
	r_out.push_back(physics);

	Role build;
	build.name = "build";
	build.description = TTR("Build and test: start controlled compile/test processes from .agent/engine.json; read logs and exit codes.");
	build.allow.push_back("engine.build");
	build.allow.push_back("engine.relaunch");
	build.allow.push_back("test.run");
	build.allow.push_back("workspace.read");
	build.allow.push_back("workspace.search");
	build.allow.push_back("workspace.symbols");
	build.allow.push_back("workspace.diagnostics");
	build.allow.push_back("logs.*");
	build.allow.push_back("project.query");
	build.allow.push_back("git.status");
	build.allow.push_back("git.diff");
	build.allow.push_back("git.log");
	build.allow.push_back("task.plan");
	build.allow.push_back("task.status");
	build.allow.push_back("task.verify");
	build.allow.push_back("task.cleanup");
	r_out.push_back(build);

	Role module;
	module.name = "module";
	module.description = TTR("Modules and editor plugins: change module registration/editor extensions; handle EditorSettings and plugin lifecycle.");
	module.allow.push_back("workspace.*");
	module.allow.push_back("script.*");
	module.allow.push_back("project.*");
	module.allow.push_back("engine.classdb");
	module.allow.push_back("engine.build");
	module.allow.push_back("engine.settings");
	module.allow.push_back("editor.open");
	module.allow.push_back("editor.undo");
	module.allow.push_back("editor.selection");
	module.allow.push_back("editor.view");
	module.allow.push_back("test.run");
	module.allow.push_back("logs.*");
	module.allow.push_back("git.*");
	module.allow.push_back("resource.query");
	module.allow.push_back("resource.import_status");
	module.allow.push_back("task.*");
	r_out.push_back(module);

	Role patch_docs;
	patch_docs.name = "patch-docs";
	patch_docs.description = TTR("Patches and docs: maintain engine/patches, same-name notes, and ADRs; provide rebase evidence.");
	patch_docs.allow.push_back("workspace.read");
	patch_docs.allow.push_back("workspace.search");
	patch_docs.allow.push_back("workspace.symbols");
	patch_docs.allow.push_back("workspace.diagnostics");
	patch_docs.allow.push_back("workspace.apply_patch");
	patch_docs.allow.push_back("workspace.batch");
	patch_docs.allow.push_back("git.status");
	patch_docs.allow.push_back("git.diff");
	patch_docs.allow.push_back("git.log");
	patch_docs.allow.push_back("project.query");
	patch_docs.allow.push_back("logs.query");
	patch_docs.allow.push_back("editor.open");
	patch_docs.allow.push_back("task.plan");
	patch_docs.allow.push_back("task.status");
	patch_docs.allow.push_back("task.verify");
	patch_docs.allow.push_back("task.cleanup");
	r_out.push_back(patch_docs);

	Role admin;
	admin.name = "admin";
	admin.description = TTR("Full engine access: all tools; for administrators or trusted sessions only.");
	admin.allow.push_back("*");
	r_out.push_back(admin);

	for (int i = 0; i < r_out.size(); i++) {
		r_out.write[i].builtin = true;
		r_out.write[i].standard = _builtin_role_standard(r_out.write[i].name);
	}
	return true;
}

bool TeamPolicy::_load_game_preset(Vector<Role> &r_out) {
	r_out.clear();
	bool ok = true;

	// Shared baseline: every game-team job gets these eyes and planning
	// tools. They are composed here, once, instead of being copied into
	// all 23 role lists.
	static const char *const shared_tools[] = {
		"editor.view",
		"project.query",
		"project.acceptance",
		"exec.run",
		"net.fetch",
		"skill.load",
		"goal.status",
		"goal.start",
		"goal.end",
		"schedule.list",
		"schedule.due",
		"schedule.add",
		"schedule.mark_run",
		"schedule.run_now",
		"schedule.pause",
		"schedule.remove",
		"market.search",
		"market.install",
		"market.list",
		"market.uninstall",
		"playbook.list",
		"playbook.load",
		"playbook.check",
		"task.plan",
		"task.status",
		"task.verify",
		"workspace.diagnostics",
		"workspace.read",
		"workspace.search",
		"workspace.symbols"
	};
	const int shared_count = int(sizeof(shared_tools) / sizeof(shared_tools[0]));

	// Named bundles are the only place a tool is declared. A bundle with
	// an owner is exclusive: no other job may reference it.
	struct BundleDef {
		const char *name;
		const char *owner;
		const char *tools;
	};
	static const BundleDef bundles[] = {
		{ "read.git", "", "git.diff,git.log,git.status" },
		{ "read.logs", "", "logs.query" },
		{ "font", "", "font.mutate,font.query,font.variant" },
		{ "video", "", "video.mutate,video.query" },
		{ "sandbox", "", "sandbox.probe,sandbox.status" },
		{ "read.asset", "", "resource.query,resource.references" },
		{ "read.asset.import", "", "resource.import_status" },
		{ "read.scene", "", "scene.query,scene.list" },
		{ "read.animation", "", "animation.query" },
		{ "editor.open", "", "editor.open" },
		{ "editor.context", "", "editor.scene_tabs,editor.script_state,editor.run_state,resource.import_queue" },
		{ "editor.selection", "", "editor.selection" },
		{ "editor.undo", "", "editor.undo" },
		{ "write.asset", "", "resource.mutate,resource.save" },
		{ "write.workspace", "", "workspace.apply_patch,workspace.batch,workspace.write,changes.keep,changes.revert" },
		{ "write.git", "", "git.checkpoint,git.commit,git.restore" },
		{ "write.script", "", "script.format,script.rename_symbol,script.run" },
		{ "write.project", "", "project.input,project.setting" },
		{ "write.scene", "", "scene.create,scene.open,scene.save" },
		{ "runtime.control", "", "runtime.command,runtime.multiplayer,runtime.object,runtime.pick,runtime.run,runtime.scene,runtime.script,runtime.step,runtime.time,runtime.xr" },
		{ "runtime.capture", "", "runtime.capture,runtime.wait" },
		{ "runtime.stats", "", "runtime.stats" },
		{ "runtime.animation", "", "runtime.animation" },
		{ "runtime.audio", "", "runtime.audio" },
		{ "runtime.input", "", "runtime.input,runtime.ui" },
		{ "test.run", "", "test.run,project.acceptance_scaffold" },
		{ "playtest", "", "playtest.run" },
		{ "engine.build", "", "engine.build" },
		{ "engine.render", "", "engine.render" },
		{ "engine.classdb", "", "engine.classdb,engine.info,engine.monitor" },
		{ "engine.call", "", "engine.call,engine.expression,engine.object,engine.relaunch,engine.static" },
		{ "engine.settings", "", "engine.settings" },
		{ "asset.visual", "", "material.mutate,material.query,mesh.mutate" },
		{ "asset.import", "", "resource.import_settings" },
		{ "asset.release", "", "resource.release" },
		{ "asset.delete", "", "resource.delete,resource.relocate" },
		{ "particles", "", "particles.mutate,particles.query" },
		{ "mesh", "", "mesh_library.mutate,multimesh.mutate" },
		{ "shader", "", "shader.mutate,shader.query,shader.validate" },
		{ "skeleton", "", "skeleton.mutate" },
		{ "image.mutate", "", "image.mutate,image.generate" },
		{ "canvas", "", "canvas.create,canvas.edit,canvas.export,canvas.inspect" },
		{ "theme", "", "theme.mutate,theme.query,ui.layout" },
		{ "tilemap", "", "gridmap.mutate,gridmap.query,navigation.bake,navigation.query,physics.query,tilemap.mutate,tilemap.query,tileset.mutate" },
		{ "localization", "", "localization.mutate,localization.query" },
		{ "world", "", "world.mutate,world.query" },
		{ "physics", "", "physics.mutate" },
		{ "scene.mutate", "", "scene.mutate" },
		{ "scene.signal", "", "scene.signal" },
		{ "animation.playback", "", "animation.playback" },
		{ "curve", "", "curve.mutate" },
		{ "project.autoload", "", "project.autoload" },
		{ "project.plugin", "", "project.plugin" },
		{ "verify", "", "image.compare,scene.validate" },
		{ "memory", "", "memory.append" },
		{ "logs.clear", "", "logs.clear" },
		{ "debug", "", "debug.control,debug.state" },
		{ "exclusive.agent", "orchestrator", "agent.cancel,agent.spawn,agent.team,agent.wait,task.cleanup" },
		{ "exclusive.animation", "animation", "animation.mutate,animation.tree,animation.tree_graph,animation.tree_query,sprite_frames.mutate" },
		{ "audio", "", "audio.query" },
		{ "exclusive.audio", "audio", "audio.generate,audio.mutate,audio.playback" },
		{ "exclusive.editor.ui", "engine-dev", "editor.ui_act,editor.ui_edit,editor.ui_query,engine.quit" },
		{ "exclusive.export", "release", "export.preset,export.run" },
		{ "exclusive.gi", "tech-art", "gi.bake" },
	};
	const int bundle_count = int(sizeof(bundles) / sizeof(bundles[0]));

	auto find_bundle = [&](const String &p_name) -> const BundleDef * {
		for (int i = 0; i < bundle_count; i++) {
			if (p_name == bundles[i].name) {
				return &bundles[i];
			}
		}
		return nullptr;
	};
	auto append_unique = [](Vector<String> &r_list, const String &p_value) {
		for (int i = 0; i < r_list.size(); i++) {
			if (r_list[i] == p_value) {
				return;
			}
		}
		r_list.push_back(p_value);
	};

	auto add_job = [&](const char *p_name, const String &p_label, const String &p_description, const Vector<String> &p_bundles) {
		Role role;
		role.name = p_name;
		role.label = p_label;
		role.description = p_description;
		role.builtin = true;
		role.standard = _builtin_role_standard(role.name);
		for (int i = 0; i < shared_count; i++) {
			role.shared.push_back(shared_tools[i]);
			append_unique(role.allow, shared_tools[i]);
		}
		for (int b = 0; b < p_bundles.size(); b++) {
			const BundleDef *bundle = find_bundle(p_bundles[b]);
			if (bundle == nullptr) {
				ERR_PRINT(String("team policy: unknown bundle ") + p_bundles[b] + " in role " + role.name);
				ok = false;
				continue;
			}
			const String owner = String(bundle->owner);
			if (!owner.is_empty() && owner != role.name) {
				ERR_PRINT(String("team policy: bundle ") + p_bundles[b] + " is exclusive to " + owner);
				ok = false;
				continue;
			}
			role.bundles.push_back(p_bundles[b]);
			const Vector<String> bundle_tools = String(bundle->tools).split(",");
			for (int t = 0; t < bundle_tools.size(); t++) {
				const String tool = bundle_tools[t].strip_edges();
				if (tool.is_empty()) {
					continue;
				}
				append_unique(role.allow, tool);
				if (!owner.is_empty()) {
					append_unique(role.exclusive, tool);
				}
			}
		}
		r_out.push_back(role);
	};

	// Four reporting lines, 23 delivery jobs. Each job names shared
	// bundles plus its exclusive bundles; no tool is repeated by hand.
	add_job("orchestrator", TTR("Project Lead"), TTR("Project lead/BOSS: owns the user and delivery. Clarify goals, split scope, assign by role, approve writes, and do final acceptance; do simple read-only checks yourself and do not edit the project directly."), { "read.git",
		"read.logs", "read.asset", "read.asset.import", "read.scene", "editor.open", "editor.context", "test.run", "playtest", "engine.build",
		"exclusive.agent", "verify", "memory" });
	add_job("qa", TTR("QA"), TTR("QA: design and run functional/regression/gameplay cases, read logs and runtime state, reproduce issues with evidence; do not edit the project directly."), { "read.git", "read.logs", "read.asset",
		"read.asset.import", "read.scene", "editor.context", "runtime.control", "runtime.capture", "runtime.stats",
		"runtime.animation", "runtime.audio", "runtime.input", "test.run", "playtest", "logs.clear", "debug", "verify" });
	add_job("performance", TTR("Performance & Compatibility"), TTR("Performance and compatibility: locate frame rate, CPU/GPU, memory, loading, and target-device bottlenecks; provide budgets, repro steps, and acceptance commands; read-only, no direct project edits."), { "read.git",
		"read.logs", "read.asset", "read.scene", "editor.open", "runtime.control", "runtime.capture", "runtime.stats",
		"runtime.animation", "runtime.audio", "runtime.input", "test.run", "playtest", "engine.classdb",
		"logs.clear", "debug" });
	add_job("release", TTR("Build & Release"), TTR("Build and release: handle Godot export presets, package size/version/signing, platform requirements, and build logs; accept with real exports and project checks."), { "read.git", "read.logs",
		"editor.open", "write.workspace", "write.git", "write.project", "test.run", "engine.build", "project.plugin",
		"sandbox", "logs.clear", "exclusive.export" });
	add_job("localization", TTR("Localization"), TTR("Localization: maintain translation tables, terminology, import/export, and readback; do not write story logic or build scenes; accept with imported text and resources."), { "read.git", "read.asset",
		"read.asset.import", "editor.open", "write.asset", "write.workspace", "asset.import", "asset.release",
		"localization" });
	add_job("designer", TTR("Lead Designer"), TTR("Lead designer: owns system framework, gameplay rules, version scope, and design acceptance; split work to combat/numeric/level/narrative and maintain design data. System and mission design are folded into this role."), { "read.git",
		"read.logs", "read.asset", "read.asset.import", "read.scene", "editor.open", "editor.selection", "editor.undo",
		"write.asset", "write.workspace", "write.git", "playtest", "memory" });
	add_job("combat", TTR("Combat Designer"), TTR("Combat designer: skills, hit detection, damage, states, enemy/player behavior, and combat pacing; accept with runtime playtests and scripts; no art/UI."), { "read.git", "read.logs", "read.asset",
		"read.asset.import", "read.scene", "read.animation", "editor.open", "editor.selection", "editor.undo",
		"write.asset", "write.workspace", "write.git", "write.script", "write.scene", "runtime.control", "runtime.capture",
		"runtime.stats", "runtime.animation", "runtime.audio", "runtime.input", "test.run", "playtest",
		"engine.classdb", "physics", "scene.mutate", "scene.signal", "debug" });
	add_job("numeric", TTR("Numeric Designer"), TTR("Numeric designer: progression curves, drops, resource sinks/sources, balance simulation, and numeric acceptance; verify with scripts/resource readback; no UI or combat presentation."), { "read.git", "read.logs",
		"read.asset", "read.asset.import", "read.scene", "read.animation", "editor.open", "editor.selection", "editor.undo",
		"write.asset", "write.workspace", "write.git", "write.script", "runtime.stats", "test.run",
		"playtest", "engine.classdb", "asset.release", "curve", "debug" });
	add_job("level", TTR("Level Designer"), TTR("Level designer: build scenes, blockouts, tile/grid maps, navigation, and lighting mood; verify walkability and pacing with runtime screenshots."), { "read.git", "read.logs", "read.asset",
		"read.asset.import", "read.scene", "read.animation", "editor.open", "editor.selection", "editor.undo",
		"write.scene", "runtime.capture", "playtest", "engine.render", "tilemap", "world", "physics", "scene.mutate",
		"scene.signal", "audio" });
	add_job("narrative", TTR("Narrative Designer"), TTR("Narrative designer: write main/side quests, dialogue, worldbuilding, and localized text; maintain dialogue resources and terminology so text can be read back."), { "read.git", "read.logs", "read.asset",
		"read.asset.import", "read.scene", "editor.open", "editor.selection", "write.asset", "write.workspace", "write.git",
		"localization" });
	add_job("art", TTR("Art Lead"), TTR("Art lead: guard visual style, asset specs, and art acceptance; coordinate images, materials, shaders, meshes, skeletons, particles, and themes; accept with screenshots; no gameplay scripts."), { "read.git", "read.logs",
		"read.asset", "read.asset.import", "read.scene", "read.animation", "editor.open", "editor.selection", "editor.undo",
		"write.asset", "runtime.capture", "engine.render", "asset.visual", "asset.import", "asset.release", "asset.delete",
		"particles", "mesh", "shader", "skeleton", "image.mutate", "canvas", "theme", "font", "video", "animation.playback" });
	add_job("concept", TTR("Concept Artist"), TTR("Concept artist: turn text requirements into executable visual plans, producing concept art, color keys, and asset specs; accept with image readback; no scenes or scripts."), { "read.git", "read.logs",
		"read.asset", "read.asset.import", "read.scene", "editor.open", "editor.selection", "write.asset",
		"write.workspace", "asset.release", "image.mutate", "canvas" });
	add_job("model-3d", TTR("3D Character Artist"), TTR("3D character artist: high/low-poly characters, UVs, materials, skeletons, and skinning; import into the engine and check asset specs; accept with screenshots and resource readback."), { "read.git", "read.logs",
		"read.asset", "read.asset.import", "read.scene", "read.animation", "editor.open", "editor.selection", "editor.undo",
		"write.asset", "runtime.capture", "asset.visual", "asset.import", "asset.release", "asset.delete", "mesh",
		"skeleton", "image.mutate", "canvas" });
	add_job("environment", TTR("3D Environment Artist"), TTR("3D environment artist: create environment assets, build/light/compose in Godot, and check performance; no gameplay scripts or UI."), { "read.git", "read.logs",
		"read.asset", "read.asset.import", "read.scene", "read.animation", "editor.open", "editor.selection", "editor.undo",
		"write.asset", "write.scene", "runtime.capture", "playtest", "engine.render", "asset.visual", "asset.import",
		"asset.release", "asset.delete", "particles", "tilemap", "world", "physics", "scene.mutate", "scene.signal", "canvas" });
	add_job("ui", TTR("UI/UX Designer"), TTR("UI/UX: HUD, menus, control layout, focus, input mapping, and accessibility; implement in Godot and accept with runtime screenshots; no 3D levels."), { "read.git",
		"read.logs", "read.asset", "read.asset.import", "read.scene", "editor.open", "editor.selection", "editor.undo",
		"write.asset", "write.workspace", "write.script", "write.project", "write.scene", "runtime.capture",
		"runtime.input", "playtest", "image.mutate", "canvas", "theme", "font", "scene.mutate", "scene.signal", "project.autoload" });
	add_job("animation", TTR("Animator"), TTR("Animator: animation assets, playback/blending, AnimationTree, skeletons, and timelines; accept with runtime state and screenshots; no gameplay scripts."), { "read.logs", "read.asset",
		"read.asset.import", "read.scene", "read.animation", "editor.open", "write.asset", "runtime.capture",
		"runtime.animation", "skeleton", "scene.mutate", "animation.playback", "curve", "video", "exclusive.animation" });
	add_job("vfx", TTR("VFX Artist"), TTR("VFX artist: particles, materials, shaders, mesh effects, post-processing, and scene atmosphere; accept with screenshots and runtime state; no gameplay logic."), { "read.git", "read.logs",
		"read.asset", "read.asset.import", "read.scene", "read.animation", "editor.open", "editor.selection", "editor.undo",
		"write.asset", "runtime.capture", "engine.render", "asset.visual", "particles", "shader", "image.mutate", "canvas", "video" });
	add_job("tech-art", TTR("Technical Artist"), TTR("Technical artist (TA): shaders, materials, particles, LOD, post-processing, and rendering budgets; accept with screenshots and performance data; no gameplay logic."), { "read.git", "read.logs",
		"read.asset", "read.asset.import", "read.animation", "editor.open", "editor.selection", "editor.undo",
		"write.asset", "runtime.capture", "runtime.stats", "engine.render", "asset.visual", "particles",
		"mesh", "shader", "skeleton", "image.mutate", "canvas", "world", "exclusive.gi", "verify" });
	add_job("audio", TTR("Audio Designer"), TTR("Audio designer: audio buses, players, effects, and interaction triggers; verify mixing and triggers with runtime audio state; no arrangement logic."), { "read.git", "read.logs", "read.asset",
		"read.asset.import", "read.scene", "read.animation", "editor.open", "editor.selection", "editor.undo",
		"write.asset", "runtime.capture", "runtime.stats", "runtime.audio", "asset.import", "asset.release", "asset.delete",
		"audio", "exclusive.audio" });
	add_job("program-lead", TTR("Lead Programmer"), TTR("Lead programmer: technical plans, program schedule, architecture, and code review; implement gameplay scripts, project config, builds, and tests; read ClassDB and fix low-level issues."), { "read.git",
		"read.logs", "read.asset", "read.asset.import", "read.scene", "editor.open", "editor.selection", "editor.undo", "editor.context",
		"write.workspace", "write.git", "write.script", "write.project", "test.run", "playtest", "engine.build",
		"engine.classdb", "engine.call", "engine.settings", "project.autoload", "project.plugin",
		"logs.clear", "debug" });
	add_job("godot", TTR("Godot Game Developer"), TTR("Godot game development: from scenes/scripts to a runnable build; implement gameplay, UI integration, input, resources, and project config; accept with playtests and builds."), { "read.git",
		"read.logs", "read.asset", "read.asset.import", "read.scene", "editor.open", "editor.context", "editor.selection", "editor.undo",
		"write.workspace", "write.git", "write.script", "write.project", "write.scene", "runtime.control",
		"runtime.capture", "runtime.stats", "runtime.animation", "runtime.audio", "runtime.input",
		"test.run", "playtest", "engine.build", "engine.classdb", "engine.call", "scene.mutate", "project.autoload",
		"project.plugin", "logs.clear", "debug", "verify", "memory" });
	add_job("engine-dev", TTR("Engine & Graphics Developer"), TTR("Engine and graphics development: ClassDB, render pipeline, editor extensions, project config, build/reload, and low-level issues; no gameplay content."), { "read.git", "read.logs",
		"read.asset", "read.scene", "editor.open", "editor.context", "editor.selection", "editor.undo", "write.workspace", "write.git",
		"write.script", "write.project", "test.run", "engine.build", "engine.render", "engine.classdb", "engine.call",
		"engine.settings", "project.autoload", "project.plugin", "sandbox", "logs.clear",
		"exclusive.editor.ui" });
	add_job("server", TTR("Server Developer"), TTR("Server development: RPC, state sync, authoritative servers, latency/reconnect, and multiplayer tests; currently accept mainly with scripts/project/runtime checks; no art changes."), { "read.git", "read.logs",
		"read.asset", "read.scene", "editor.open", "write.workspace", "write.git", "write.script", "write.project",
		"runtime.control", "runtime.capture", "runtime.stats", "runtime.animation", "runtime.audio",
		"runtime.input", "test.run", "engine.classdb", "project.autoload", "project.plugin", "logs.clear",
		"debug" });
	add_job("tools", TTR("Tools & Pipeline Engineer"), TTR("Tools and pipeline engineer: editor plugins, import/build pipelines, asset validation, and the automation the rest of the team runs on; accept with a runnable command and its log, not a description."), { "read.git", "read.logs",
		"read.asset", "read.asset.import", "read.scene", "editor.open", "editor.context", "editor.selection", "editor.undo",
		"write.workspace", "write.git", "write.script", "write.project", "test.run", "engine.build",
		"engine.classdb", "engine.call", "engine.settings", "project.autoload", "project.plugin",
		"asset.import", "sandbox", "logs.clear", "debug", "verify", "memory" });
	add_job("security", TTR("Security & Compliance Engineer"), TTR("Security and compliance engineer: secrets, permissions, sandbox boundaries, licence and asset provenance, and what may leave the machine; accept with evidence and a written blast radius, never with a promise."), { "read.git",
		"read.logs", "read.asset", "read.asset.import", "read.scene", "editor.open", "editor.context",
		"write.workspace", "write.script", "runtime.control", "runtime.stats", "test.run",
		"engine.settings", "project.plugin", "sandbox", "logs.clear", "debug", "verify", "memory" });

	return ok;
}

bool TeamPolicy::apply_builtin_preset(const String &p_name, String &r_error) {
	Vector<Role> parsed;
	if (!_load_preset(p_name, parsed, r_error)) {
		return false;
	}
	loaded = true;
	valid = true;
	path = String();
	preset = p_name;
	default_role = (p_name == "godot-game-team" || p_name == "godot-engine-team")
			? String("orchestrator")
			: String("viewer");
	roles = parsed;
	error = String();
	return true;
}

Error TeamPolicy::load_from_file(const String &p_path) {
	clear();
	path = p_path;
	if (path.is_empty() || !FileAccess::exists(path)) {
		return OK;
	}
	loaded = true;
	const String text = FileAccess::get_file_as_string(path);
	if (text.strip_edges().is_empty()) {
		valid = false;
		error = "policy file is empty";
		return ERR_PARSE_ERROR;
	}
	JSON json;
	if (json.parse(text) != OK) {
		valid = false;
		error = "invalid JSON: " + json.get_error_message();
		return ERR_PARSE_ERROR;
	}
	const Variant data = json.get_data();
	if (data.get_type() != Variant::DICTIONARY) {
		valid = false;
		error = "policy root must be an object";
		return ERR_PARSE_ERROR;
	}
	const Dictionary root = data;

	const Variant version_value = root.get("version", 1);
	if (version_value.get_type() != Variant::INT && version_value.get_type() != Variant::FLOAT) {
		valid = false;
		error = "version must be a number";
		return ERR_PARSE_ERROR;
	}
	const int version = int(version_value);
	if (version != 1) {
		valid = false;
		error = vformat("unsupported policy version %d (expected 1)", version);
		return ERR_PARSE_ERROR;
	}

	Vector<Role> parsed_roles;

	const Variant preset_value = root.get("preset", Variant());
	if (preset_value.get_type() == Variant::STRING) {
		preset = String(preset_value).strip_edges();
		if (preset.is_empty()) {
			valid = false;
			error = "preset must not be empty";
			return ERR_PARSE_ERROR;
		}
	} else if (preset_value.get_type() != Variant::NIL) {
		valid = false;
		error = "preset must be a string";
		return ERR_PARSE_ERROR;
	}
	if (!preset.is_empty()) {
		String preset_error;
		if (!_load_preset(preset, parsed_roles, preset_error)) {
			valid = false;
			error = preset_error;
			return ERR_PARSE_ERROR;
		}
	}

	const Variant roles_value = root.get("roles", Variant());
	if (roles_value.get_type() == Variant::DICTIONARY) {
		const Dictionary roles_dict = roles_value;
		if (roles_dict.is_empty() && parsed_roles.is_empty()) {
			valid = false;
			error = "roles must not be empty";
			return ERR_PARSE_ERROR;
		}
		for (const KeyValue<Variant, Variant> &E : roles_dict) {
			const String role_name = String(E.key).strip_edges();
			if (role_name.is_empty()) {
				valid = false;
				error = "role names must not be empty";
				return ERR_PARSE_ERROR;
			}
			if (role_name.find(" ") >= 0 || role_name.find("\t") >= 0) {
				valid = false;
				error = "role names must not contain whitespace";
				return ERR_PARSE_ERROR;
			}
			Role role;
			role.name = role_name;
			role.label = _label_for(role_name);
			const Variant role_value = E.value;
			if (role_value.get_type() == Variant::ARRAY) {
				// Shorthand: a bare array is the allow list.
				String patterns_error;
				if (!_read_patterns(role_value, role.allow, patterns_error)) {
					valid = false;
					error = "role '" + role_name + "': " + patterns_error;
					return ERR_PARSE_ERROR;
				}
			} else if (role_value.get_type() == Variant::DICTIONARY) {
				const Dictionary role_dict = role_value;
				if (role_dict.has("label")) {
					if (role_dict["label"].get_type() != Variant::STRING) {
						valid = false;
						error = "role '" + role_name + "': label must be a string";
						return ERR_PARSE_ERROR;
					}
					const String label = String(role_dict["label"]).strip_edges();
					if (!label.is_empty()) {
						role.label = label;
					}
				}
				if (role_dict.has("description")) {
					if (role_dict["description"].get_type() != Variant::STRING) {
						valid = false;
						error = "role '" + role_name + "': description must be a string";
						return ERR_PARSE_ERROR;
					}
					role.description = String(role_dict["description"]).strip_edges();
				}
				if (role_dict.has("standard")) {
					if (role_dict["standard"].get_type() != Variant::STRING) {
						valid = false;
						error = "role '" + role_name + "': standard must be a string";
						return ERR_PARSE_ERROR;
					}
					role.standard = String(role_dict["standard"]).strip_edges();
				}
				if (role_dict.has("allow")) {
					String patterns_error;
					if (!_read_patterns(role_dict["allow"], role.allow, patterns_error)) {
						valid = false;
						error = "role '" + role_name + "': " + patterns_error;
						return ERR_PARSE_ERROR;
					}
				}
				if (role_dict.has("deny")) {
					String patterns_error;
					if (!_read_patterns(role_dict["deny"], role.deny, patterns_error)) {
						valid = false;
						error = "role '" + role_name + "': " + patterns_error;
						return ERR_PARSE_ERROR;
					}
				}
				if (role_dict.has("rules")) {
					String rules_error;
					if (!_read_rules(role_dict["rules"], role.rules, rules_error)) {
						valid = false;
						error = "role '" + role_name + "': " + rules_error;
						return ERR_PARSE_ERROR;
					}
				}
			} else {
				valid = false;
				error = "role '" + role_name + "' must be an array or an object";
				return ERR_PARSE_ERROR;
			}
			_upsert_role(parsed_roles, role);
		}
	} else if (roles_value.get_type() != Variant::NIL) {
		valid = false;
		error = "roles must be an object";
		return ERR_PARSE_ERROR;
	}

	if (parsed_roles.is_empty()) {
		valid = false;
		error = preset.is_empty() ? "roles must be an object" : "roles must not be empty";
		return ERR_PARSE_ERROR;
	}
	roles = parsed_roles;

	const Variant default_value = root.get("default_role", Variant());
	if (default_value.get_type() == Variant::STRING) {
		default_role = String(default_value).strip_edges();
	} else if (default_value.get_type() != Variant::NIL) {
		valid = false;
		error = "default_role must be a string";
		return ERR_PARSE_ERROR;
	}
	if (default_role.is_empty()) {
		default_role = roles[0].name;
	} else if (_find_role(default_role) == nullptr) {
		valid = false;
		error = "default_role '" + default_role + "' is not defined";
		return ERR_PARSE_ERROR;
	}

	valid = true;
	return OK;
}

Dictionary TeamPolicy::describe() const {
	Dictionary out;
	out["loaded"] = loaded;
	out["valid"] = valid;
	out["path"] = path;
	out["preset"] = preset;
	out["error"] = error;
	out["default_role"] = default_role;
	out["role_count"] = roles.size();
	Array role_list;
	for (int i = 0; i < roles.size(); i++) {
		role_list.push_back(role_summary(roles[i].name));
	}
	out["roles"] = role_list;
	return out;
}

Dictionary TeamPolicy::role_summary(const String &p_role) const {
	Dictionary out;
	const Role *role = _find_role(p_role);
	if (role == nullptr) {
		out["name"] = p_role;
		out["label"] = _label_for(p_role);
		out["found"] = false;
		out["allow"] = Array();
		out["shared"] = Array();
		out["bundles"] = Array();
		out["exclusive"] = Array();
		out["deny"] = Array();
		out["standard"] = String();
		out["allow_count"] = 0;
		out["tool_count"] = 0;
		out["shared_count"] = 0;
		out["bundle_count"] = 0;
		out["exclusive_count"] = 0;
		out["deny_count"] = 0;
		out["rules"] = Array();
		return out;
	}
	Array allow;
	for (int i = 0; i < role->allow.size(); i++) {
		allow.push_back(role->allow[i]);
	}
	Array shared;
	for (int i = 0; i < role->shared.size(); i++) {
		shared.push_back(role->shared[i]);
	}
	Array bundles;
	for (int i = 0; i < role->bundles.size(); i++) {
		bundles.push_back(role->bundles[i]);
	}
	Array exclusive;
	for (int i = 0; i < role->exclusive.size(); i++) {
		exclusive.push_back(role->exclusive[i]);
	}
	Array deny;
	for (int i = 0; i < role->deny.size(); i++) {
		deny.push_back(role->deny[i]);
	}
	out["name"] = role->name;
	out["label"] = TTR(role->label.is_empty() ? _label_for(role->name) : role->label);
	out["found"] = true;
	out["description"] = TTR(role->description);
	out["standard"] = role->builtin ? _builtin_role_standard(role->name) : role->standard;
	out["allow"] = allow;
	out["shared"] = shared;
	out["bundles"] = bundles;
	out["exclusive"] = exclusive;
	out["deny"] = deny;
	out["allow_count"] = role->allow.size();
	out["tool_count"] = role->allow.size();
	out["shared_count"] = role->shared.size();
	out["bundle_count"] = role->bundles.size();
	out["exclusive_count"] = role->exclusive.size();
	out["deny_count"] = role->deny.size();
	Array rules;
	for (int i = 0; i < role->rules.size(); i++) {
		Dictionary rule;
		rule["tool"] = role->rules[i].tool;
		Array path_args;
		for (int a = 0; a < role->rules[i].path_args.size(); a++) {
			path_args.push_back(role->rules[i].path_args[a]);
		}
		Array allow_paths;
		for (int a = 0; a < role->rules[i].allow_paths.size(); a++) {
			allow_paths.push_back(role->rules[i].allow_paths[a]);
		}
		Array deny_paths;
		for (int a = 0; a < role->rules[i].deny_paths.size(); a++) {
			deny_paths.push_back(role->rules[i].deny_paths[a]);
		}
		rule["path_args"] = path_args;
		rule["allow_paths"] = allow_paths;
		rule["deny_paths"] = deny_paths;
		rules.push_back(rule);
	}
	out["rules"] = rules;
	out["rule_count"] = rules.size();
	out["is_default"] = role->name == default_role;
	return out;
}

String TeamPolicy::resolve_role(const String &p_role) const {
	if (!loaded) {
		return String();
	}
	if (_find_role(p_role) != nullptr) {
		return p_role;
	}
	return default_role;
}

Array TeamPolicy::resolve_roles(const Array &p_roles) const {
	Array out;
	if (!loaded) {
		return out;
	}
	for (int i = 0; i < p_roles.size(); i++) {
		if (p_roles[i].get_type() != Variant::STRING) {
			continue;
		}
		const String role_name = String(p_roles[i]).strip_edges();
		if (role_name.is_empty() || _find_role(role_name) == nullptr) {
			continue;
		}
		bool duplicate = false;
		for (int r = 0; r < out.size(); r++) {
			if (String(out[r]) == role_name) {
				duplicate = true;
				break;
			}
		}
		if (!duplicate) {
			out.push_back(role_name);
		}
	}
	if (out.is_empty() && !default_role.is_empty()) {
		out.push_back(default_role);
	}
	return out;
}

bool TeamPolicy::has_role(const String &p_role) const {
	return loaded && _find_role(p_role) != nullptr;
}

String TeamPolicy::role_label(const String &p_role) const {
	const Role *role = _find_role(p_role);
	if (role == nullptr) {
		return _label_for(p_role);
	}
	return TTR(role->label.is_empty() ? _label_for(role->name) : role->label);
}

String TeamPolicy::role_standard(const String &p_role) const {
	const Role *role = _find_role(p_role);
	if (role == nullptr) {
		return String();
	}
	return (role->builtin ? _builtin_role_standard(role->name) : role->standard).strip_edges();
}

bool TeamPolicy::allows(const Array &p_roles, const String &p_tool) const {
	if (!loaded) {
		return true;
	}
	if (!valid) {
		return false;
	}
	const Array resolved = resolve_roles(p_roles);
	if (resolved.is_empty()) {
		return false;
	}
	// A deny from any selected role wins, even if another role allows the tool.
	for (int i = 0; i < resolved.size(); i++) {
		const Role *role = _find_role(String(resolved[i]));
		if (role == nullptr) {
			continue;
		}
		for (int d = 0; d < role->deny.size(); d++) {
			if (_matches(role->deny[d], p_tool)) {
				return false;
			}
		}
	}
	for (int i = 0; i < resolved.size(); i++) {
		const Role *role = _find_role(String(resolved[i]));
		if (role == nullptr) {
			continue;
		}
		for (int a = 0; a < role->allow.size(); a++) {
			if (_matches(role->allow[a], p_tool)) {
				return true;
			}
		}
	}
	return false;
}

bool TeamPolicy::allows(const String &p_role, const String &p_tool) const {
	Array selected;
	if (!p_role.is_empty()) {
		selected.push_back(p_role);
	}
	return allows(selected, p_tool);
}

bool TeamPolicy::allows_args(const Array &p_roles, const String &p_tool, const Dictionary &p_args, String &r_bad_path) const {
	r_bad_path = String();
	if (!loaded || !valid) {
		return loaded ? false : true;
	}
	const Array resolved = resolve_roles(p_roles);
	if (resolved.is_empty()) {
		return false;
	}
	Vector<const Rule *> matching;
	bool has_allow_rule = false;
	for (int i = 0; i < resolved.size(); i++) {
		const Role *role = _find_role(String(resolved[i]));
		if (role == nullptr) {
			continue;
		}
		for (int r = 0; r < role->rules.size(); r++) {
			const Rule &rule = role->rules[r];
			if (!_matches(rule.tool, p_tool)) {
				continue;
			}
			matching.push_back(&rule);
			if (!rule.allow_paths.is_empty()) {
				has_allow_rule = true;
			}
		}
	}
	if (matching.is_empty()) {
		return true;
	}

	Vector<String> paths;
	for (int i = 0; i < matching.size(); i++) {
		const Rule *rule = matching[i];
		for (int a = 0; a < rule->path_args.size(); a++) {
			const Variant value = p_args.get(rule->path_args[a], Variant());
			if (value.get_type() == Variant::STRING) {
				paths.push_back(String(value).replace("\\", "/"));
			} else if (value.get_type() == Variant::ARRAY) {
				const Array values = value;
				for (int v = 0; v < values.size(); v++) {
					if (values[v].get_type() == Variant::STRING) {
						paths.push_back(String(values[v]).replace("\\", "/"));
					}
				}
			}
		}
	}
	if (paths.is_empty()) {
		// Missing path arguments are a tool-schema problem, not a path-policy
		// violation; validate_args will reject them with a precise field name.
		return true;
	}

	for (int p = 0; p < paths.size(); p++) {
		const String &path = paths[p];
		bool denied = false;
		bool allowed = !has_allow_rule;
		for (int i = 0; i < matching.size(); i++) {
			const Rule *rule = matching[i];
			for (int d = 0; d < rule->deny_paths.size(); d++) {
				if (_matches(rule->deny_paths[d], path)) {
					denied = true;
					break;
				}
			}
			if (denied) {
				break;
			}
			for (int a = 0; a < rule->allow_paths.size(); a++) {
				if (_matches(rule->allow_paths[a], path)) {
					allowed = true;
					break;
				}
			}
		}
		if (denied || !allowed) {
			r_bad_path = path;
			return false;
		}
	}
	return true;
}


} // namespace agent
