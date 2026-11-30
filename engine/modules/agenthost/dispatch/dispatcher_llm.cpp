// 引擎内 LLM 循环：把"模型 → 工具 → 模型"跑在编辑器进程里。
//
// 为什么这件事值得在引擎里做（而不是外面挂一个脚本）：
//   1. 引擎自带 TLS（modules_enabled.gen.h 的 MODULE_MBEDTLS_ENABLED），发
//      https 请求一个新依赖都不用加；外面用 Python/Rust 都得额外解决 TLS。
//   2. 工具表、能力位、确认门、撤销栈都在这一个进程里。外面每调一次工具都要
//      走一遍 WebSocket 序列化，而这里是一次函数调用。
//   3. 能打包进 dist/ 发给别人用；脚本只有我们自己能跑。
//
// 为什么是"每帧推一步"而不是阻塞一次跑完：
//   一次模型调用几秒到几十秒，在主线程阻塞会把编辑器冻住（本模块从 io/ 到
//   event/task_queue 一直是这个口径）。所以 llm_start() 只负责把状态置好并
//   立刻返回，真正的推进在 llm_tick()（由 Dispatcher::on_frame 每帧调用）。
//
// 线程模型：全部主线程。工具执行也必须在主线程（要碰 Node*、编辑器单例）。

#include "dispatcher.h"
#include "dispatcher_internal.h"
#include "llm_protocol.h"
#include "llm_stream.h"

#include "core/io/json.h"
#include "core/os/os.h"

namespace agenthost {

using dispatcher_detail::kConfirmTtlMs;

namespace {

// 一轮任务最多留多少条对话记录（面板要滚动的那些）。超过就丢最早的：
// 这是给人看的记录，不是审计日志，无限增长只会把内存吃光。
constexpr int kMaxTranscript = 200;

// 允许发起 LLM 任务的能力位：**任一个**在会话里就够。
//
// 为什么要设这道门：跑一轮任务会消耗用户自己的 API 配额。只读会话（例如 CI
// 里跑断言的那些）本来就不该有"花用户的钱"的能力；而能改工程的会话，用户
// 早就授权它动项目了，多花点 token 属于同一类授权。
const char *const kMayRunCapabilities[] = {
	"scene.write",
	"resource.write",
	"fs.write",
	"editor.scene",
	"editor.select",
	"editor.undo",
	"undo.inspect",
	"editor.ui.write",
	"engine.script",
	"engine.control",
	"engine.settings.write",
	"input",
	"editor.run",
	"editor.ui.input",
	"editor.ui.dialog",
};

constexpr int kMayRunCapabilityCount = int(sizeof(kMayRunCapabilities) / sizeof(kMayRunCapabilities[0]));

// 工具名 → 模型可用的函数名。
//
// 为什么必须转：OpenAI 的 function.name 只允许 [a-zA-Z0-9_-]，而我们的工具名
// 是点号分隔（scene.tree.get）。control-plane 的 MCP 桥也是这么转的
// （control-plane/crates/mcp/src/names.rs 的 to_mcp），两边保持一致，模型
// 看到的名字才只有一套。
String _fn_name(const String &p_tool) {
	return p_tool.replace(".", "_");
}

// 模型回包里的函数名 → 工具名。**先按原样找**（有些模型会照着点号回），
// 找不到再把下划线还原成点号。不能只做单向转换：名字里本来就有下划线的
// 工具（editor_ui.*）反推回去会变成 editor.ui.*，那是另一个工具。
String _tool_name_from_fn(const String &p_fn, const ToolRegistry &p_registry) {
	if (!p_fn.is_empty() && p_registry.find(StringName(p_fn)) != nullptr) {
		return p_fn;
	}
	return p_fn.replace("_", ".");
}

String _json_type_of(const String &p_spec_type) {
	if (p_spec_type == "bool") {
		return "boolean";
	}
	if (p_spec_type == "int" || p_spec_type == "handle") {
		// handle 不给 format 之类扩展：模型只要知道"这是整数句柄"就够了，
		// 具体的取值来自 scene.tree.get 的回包。
		return "integer";
	}
	if (p_spec_type == "float") {
		return "number";
	}
	if (p_spec_type == "object") {
		return "object";
	}
	if (p_spec_type == "array") {
		return "array";
	}
	return "string"; // string / path / enum
}

// 一个工具 → OpenAI function 定义。
Dictionary _function_schema(const ToolDef &p_def) {
	Dictionary fn;
	fn["name"] = _fn_name(String::utf8(p_def.name));
	// 描述里带上层级与可撤销性：模型据此判断"这一步要不要先 dry_run"。
	// 光有 summary 的话，模型会把 save_scene 和 get_scene 当成同一类操作。
	String description = String::utf8(p_def.summary != nullptr ? p_def.summary : "");
	const String tier = String::utf8(p_def.tier != nullptr ? p_def.tier : "");
	if (!tier.is_empty()) {
		description += String::utf8("（层级 ") + tier;
		description += p_def.undo ? String::utf8("，可撤销") : String::utf8("，不可撤销");
		description += String::utf8("）");
	}
	if (p_def.dry_run) {
		description += String::utf8(" 支持 dry_run：只校验不执行。");
	}
	fn["description"] = description;

	Dictionary parameters;
	parameters["type"] = "object";
	Dictionary properties;
	Array required;

	for (int i = 0; i < p_def.param_count; i++) {
		const ParamSpec &ps = p_def.params[i];
		const String spec_name = String::utf8(ps.name != nullptr ? ps.name : "");
		if (spec_name.is_empty()) {
			continue;
		}
		const String spec_type = String::utf8(ps.type != nullptr ? ps.type : "string");

		Dictionary prop;
		prop["type"] = _json_type_of(spec_type);
		if (spec_type == "enum") {
			Array values;
			const PackedStringArray parts = String::utf8(ps.enum_values != nullptr ? ps.enum_values : "").split("|");
			for (int v = 0; v < parts.size(); v++) {
				if (!parts[v].is_empty()) {
					values.push_back(parts[v]);
				}
			}
			if (!values.is_empty()) {
				prop["enum"] = values;
			}
		}
		if (ps.description != nullptr) {
			prop["description"] = String::utf8(ps.description);
		}
		properties[spec_name] = prop;
		if (ps.required) {
			required.push_back(spec_name);
		}
	}

	parameters["properties"] = properties;
	if (!required.is_empty()) {
		parameters["required"] = required;
	}
	fn["parameters"] = parameters;

	Dictionary out;
	out["type"] = "function";
	out["function"] = fn;
	return out;
}

// 系统提示词。写成中文是因为用户与这套工具的文档都是中文；模型换成别的
// 语言也照样读得懂中文提示（这四个验收任务在 deepseek 上就是中文提示跑通的）。
//
// 内容刻意只讲"这个环境里什么算真的"：
//   - 句柄必须来自工具回包（编一个只会拿到 -32007）
//   - 改之前先读（不读就写等于猜）
//   - dry_run 是免费的验证
// 不讲"你是一个乐于助人的助手"这类废话——那对完成率没有帮助，只吃 token。
String _system_prompt(bool p_allow_danger) {
	String text;
	text += String::utf8("你在 Godot 4.8 编辑器进程内部运行。你的工具就是导出给你的那些函数，");
	text += String::utf8("每个函数名里的下划线对应工具名的点号（scene_tree_get 就是 scene.tree.get）。\n\n");
	text += String::utf8("工作方式：\n");
	text += String::utf8("1. 先读再写。任何改动之前先读一眼当前状态（scene.tree.get / scene.node.get / fs.read）。\n");
	text += String::utf8("2. 节点句柄只能从工具回包里拿（scene.tree.get / scene.node.find 的结果里有 handle）。");
	text += vformat(String::utf8("不要自己编数字，编出来会回 %d。\n"), int(rpc::ErrorCode::NotFound));
	text += String::utf8("3. 有 dry_run 的写工具，参数不确定时先 dry_run=true 试一次，再真执行。\n");
	text += String::utf8("4. 工具失败时回包里是结构化错误（code/message/data.fix）。按 fix 改参数重试，");
	text += String::utf8("同一个错误不要原样重试第三次。\n");
	text += String::utf8("5. 完成后用一两句话说明你改了什么、还剩什么没做。不要复述工具回包。\n");
	text += String::utf8("6. 截图工具（render_screenshot / editor_ui_screenshot）返回的图片会直接附在对话里，你能看到画面；");
	text += String::utf8("文本回包里的 base64 已被摘掉，不要去找它。图片只在紧接着的一轮可见，需要再看就重新截图。\n");
	if (!p_allow_danger) {
		text += String::utf8("\n注意：本轮**没有**危险操作授权。危险工具（输入注入、对话框点击）不会出现在工具列表里；");
		text += String::utf8("返回确认要求的工具（例如整场景保存）需要用户同意，你无法自己批准——遇到时就停下来告诉用户。\n");
	}
	return text;
}

} // namespace

// ---------------------------------------------------------------------------
// 配置
// ---------------------------------------------------------------------------

void Dispatcher::set_llm_config(const LlmConfig &p_config) {
	llm_config_ = p_config;
}

bool Dispatcher::_llm_may_run(const HashSet<String> &p_caps) const {
	if (p_caps.has("*")) {
		return true; // 全通档（只给测服用）
	}
	for (int i = 0; i < kMayRunCapabilityCount; i++) {
		if (p_caps.has(String::utf8(kMayRunCapabilities[i]))) {
			return true;
		}
	}
	return false;
}

Array Dispatcher::_llm_tool_schemas(const HashSet<String> &p_caps, bool p_allow_danger) {
	// 用一个临时 Session 走 _is_visible()：工具可见性只有这一份实现
	// （能力位 + 撤销栈可用性两道门槛），复制一份判断迟早会与 tools.list 漂移。
	Session probe;
	probe.peer_id = kPanelPeerId;
	probe.handshaked = true;
	probe.session_id = "llm";
	probe.capabilities = p_caps;

	LocalVector<const ToolDef *> defs;
	registry_.list_sorted(defs);

	Array out;
	llm_fn_map_.clear();
	for (int i = 0; i < int(defs.size()); i++) {
		const ToolDef &def = *defs[i];
		if (!_is_visible(probe, def)) {
			continue;
		}
		// T3 工具只在危险授权下出现。它们不会"失败"，而是**根本不在列表里**：
		// 模型看不见的能力，比"看得见但一调就报错"更不容易诱导它去试。
		if (String::utf8(def.tier != nullptr ? def.tier : "") == "T3" && !p_allow_danger) {
			continue;
		}
		// 同时维护反向映射：模型回包里的名字只能靠这张表还原。
		llm_fn_map_.insert(_fn_name(String::utf8(def.name)), String::utf8(def.name));
		out.push_back(_function_schema(def));
	}
	return out;
}

// ---------------------------------------------------------------------------
// 生命周期
// ---------------------------------------------------------------------------

void Dispatcher::_llm_close_stream() {
	if (llm_stream_ != nullptr) {
		llm_stream_->cancel();
		memdelete(llm_stream_);
		llm_stream_ = nullptr;
	}
	llm_calls_.clear();
}

void Dispatcher::_llm_log(const String &p_kind, const String &p_text) {
	Dictionary entry;
	entry["kind"] = p_kind;
	entry["text"] = p_text;
	entry["ms"] = OS::get_singleton()->get_ticks_msec();
	llm_transcript_.push_back(entry);
	while (int(llm_transcript_.size()) > kMaxTranscript) {
		llm_transcript_.remove_at(0);
	}
}

Dictionary Dispatcher::llm_start(const String &p_prompt, int p_peer_id, bool p_allow_danger, int p_max_steps) {
	Dictionary out;

	if (llm_running_) {
		out["ok"] = false;
		out["code"] = int(rpc::ErrorCode::PreconditionFailed);
		out["message"] = String::utf8("已经有一轮任务在跑，先等它结束或调 agent.llm.cancel");
		return out;
	}
	if (!llm_config_.is_configured()) {
		out["ok"] = false;
		out["code"] = int(rpc::ErrorCode::PreconditionFailed);
		out["message"] = String::utf8("引擎内 LLM 还没配置：endpoint / model / api_key 三者都要有");
		Dictionary data;
		data["fix"] = String::utf8("在「编辑器设置」里填 agenthost/llm/{endpoint,model,api_key}，或调 agent.llm.config 带 endpoint+model+api_key");
		data["configured"] = llm_config_.describe();
		out["data"] = data;
		return out;
	}
	if (p_prompt.strip_edges().is_empty()) {
		out["ok"] = false;
		out["code"] = int(rpc::ErrorCode::InvalidParams);
		out["message"] = String::utf8("prompt 不能是空字符串");
		return out;
	}

	// 能力位快照。
	if (p_peer_id == kPanelPeerId) {
		// 面板：操作者本人，按启动档给全套（危险工具另由 p_allow_danger 控制）。
		llm_session_.peer_id = kPanelPeerId;
		llm_session_.session_id = "panel";
		llm_session_.handshaked = true;
		llm_session_.capabilities = launch_capabilities_;
	} else {
		const Session *found = sessions_.getptr(p_peer_id);
		if (found == nullptr) {
			out["ok"] = false;
			out["code"] = int(rpc::ErrorCode::PreconditionFailed);
			out["message"] = String::utf8("发起者的会话已经不在了");
			return out;
		}
		if (!_llm_may_run(found->capabilities)) {
			out["ok"] = false;
			out["code"] = int(rpc::ErrorCode::CapabilityDenied);
			out["message"] = String::utf8("这个会话没有可写能力位，不能发起引擎内的模型任务（会消耗你的 API 配额）");
			Dictionary data;
			data["need_any_of"] = PackedStringArray();
			Array need;
			for (int i = 0; i < kMayRunCapabilityCount; i++) {
				need.push_back(String::utf8(kMayRunCapabilities[i]));
			}
			data["need_any_of"] = need;
			out["data"] = data;
			return out;
		}
		// 拷贝而不是存引用：一轮任务可能比这条连接活得久（客户端断开不该让
		// 正在改场景的循环中途失去权限判断依据）。
		llm_session_ = *found;
	}

	if (!_llm_may_run(llm_session_.capabilities)) {
		out["ok"] = false;
		out["code"] = int(rpc::ErrorCode::CapabilityDenied);
		out["message"] = String::utf8("当前启动档没有可写能力位（用 --agent-write 或 --agent-allow-danger 启动）");
		return out;
	}

	llm_run_seq_++;
	llm_run_id_ = String("run-") + itos(llm_run_seq_);
	llm_allow_danger_ = p_allow_danger;
	llm_step_ = 0;
	llm_max_steps_ = (p_max_steps > 0) ? p_max_steps : llm_config_.max_steps;
	llm_partial_text_ = String();
	llm_final_text_ = String();
	llm_error_ = String();
	llm_prompt_tokens_ = 0;
	llm_completion_tokens_ = 0;
	llm_images_sent_ = 0;
	llm_images_this_turn_ = 0;
	llm_messages_ = Array();
	llm_transcript_ = Array();
	_llm_close_stream();

	Dictionary system_message;
	system_message["role"] = "system";
	system_message["content"] = _system_prompt(p_allow_danger);
	llm_messages_.push_back(system_message);

	Dictionary user_message;
	user_message["role"] = "user";
	user_message["content"] = p_prompt;
	llm_messages_.push_back(user_message);

	_llm_log("user", p_prompt);

	llm_running_ = true;
	_llm_begin_turn();

	out["ok"] = true;
	out["run_id"] = llm_run_id_;
	out["steps"] = llm_max_steps_;
	out["allow_danger"] = p_allow_danger;
	return out;
}

void Dispatcher::llm_cancel() {
	if (!llm_running_) {
		return;
	}
	_llm_log("error", String::utf8("已取消"));
	_llm_finish(String::utf8("被调用方取消"));
}

void Dispatcher::_llm_begin_turn() {
	llm_images_this_turn_ = 0;
	const Array tools = _llm_tool_schemas(llm_session_.capabilities, llm_allow_danger_);
	const String body = build_chat_request(llm_config_, llm_messages_, tools);

	llm_partial_text_ = String();
	llm_calls_.clear();
	_llm_close_stream();
	llm_stream_ = memnew(LlmStream);

	PackedStringArray headers;
	headers.push_back("Content-Type: application/json");
	headers.push_back("Accept: text/event-stream");
	headers.push_back(String("Authorization: Bearer ") + llm_config_.api_key);

	const Error err = llm_stream_->begin(llm_config_.endpoint, headers, body, llm_config_.timeout_sec);
	if (err != OK) {
		_llm_finish(llm_stream_->get_error());
	}
}

void Dispatcher::_llm_finish(const String &p_error) {
	const bool failed = !p_error.is_empty();
	if (failed) {
		llm_error_ = p_error;
		_llm_log("error", p_error);
	}
	llm_running_ = false;
	_llm_close_stream();
}

void Dispatcher::llm_tick() {
	if (!llm_running_ || llm_stream_ == nullptr) {
		return;
	}

	llm_stream_->poll();

	// 正文增量实时进 transcript 的最后一条（面板就能看到"正在写"）。
	const Vector<LlmStreamDelta> deltas = llm_stream_->take_deltas();
	for (int i = 0; i < deltas.size(); i++) {
		const LlmStreamDelta &delta = deltas[i];
		if (delta.has_usage) {
			llm_prompt_tokens_ = delta.prompt_tokens;
			llm_completion_tokens_ = delta.completion_tokens;
		}
		if (!delta.text.is_empty()) {
			llm_partial_text_ += delta.text;
		}
		if (!delta.tool_calls.is_empty()) {
			llm_calls_.ingest(delta.tool_calls);
		}
	}

	if (llm_stream_->get_phase() == LlmStream::PHASE_FAILED) {
		_llm_finish(llm_stream_->get_error());
		return;
	}
	if (llm_stream_->get_phase() != LlmStream::PHASE_DONE) {
		return;
	}

	_llm_handle_turn_end(String());
}

void Dispatcher::_llm_handle_turn_end(const String &p_finish_reason) {
	// 这一轮的图已经看过了：立刻从历史里摘掉 image_url，只留一行"已省略"。
	// 不摘的话每一步都会把整张 base64 再发一遍，几轮就把上下文与钱包烧穿。
	_llm_forget_images();

	const String text = llm_partial_text_.strip_edges();
	const Array calls = llm_calls_.finish();

	// 把这一轮的助手消息写回历史。**即使没有正文也要写**：tool_calls 必须挂在
	// 助手消息上，模型下一轮才知道"这些结果是给哪几个调用回的"。
	Dictionary assistant;
	assistant["role"] = "assistant";
	assistant["content"] = text;
	if (!calls.is_empty()) {
		Array wire_calls;
		for (int i = 0; i < calls.size(); i++) {
			const Dictionary call = calls[i];
			Dictionary wire;
			wire["id"] = call.get("id", String());
			wire["type"] = "function";
			Dictionary fn;
			fn["name"] = _fn_name(String(call.get("name", String())));
			fn["arguments"] = call.get("raw", String("{}"));
			wire["function"] = fn;
			wire_calls.push_back(wire);
		}
		assistant["tool_calls"] = wire_calls;
	}
	llm_messages_.push_back(assistant);
	if (!text.is_empty()) {
		_llm_log("assistant", text);
	}
	llm_final_text_ = text;

	if (calls.is_empty()) {
		// 没有工具调用 = 这一轮就是最终回答。
		if (text.is_empty()) {
			_llm_finish(String::utf8("模型返回了空回复（既没有正文也没有工具调用）"));
			return;
		}
		_llm_finish(String());
		return;
	}

	llm_step_++;
	if (llm_step_ > llm_max_steps_) {
		_llm_finish(String::utf8("步数用尽（") + itos(llm_max_steps_) + String::utf8(" 轮）仍未完成；可调 agent.llm.config 的 max_steps 或把任务拆小"));
		return;
	}

	// 顺序执行本轮的每个工具调用。**不做并行**：工具会改同一个场景，
	// 并行执行等于让"两个都成功"变成不确定的行为。
	Array images;
	for (int i = 0; i < calls.size(); i++) {
		const Dictionary call = calls[i];
		const Dictionary outcome = _llm_execute_tool(call);

		Dictionary tool_message;
		tool_message["role"] = "tool";
		tool_message["tool_call_id"] = call.get("id", String());
		tool_message["content"] = outcome.get("content", String());
		llm_messages_.push_back(tool_message);

		if (outcome.has("image")) {
			images.push_back(outcome["image"]);
		}
		_llm_log("tool", String(outcome.get("line", String())));
	}

	// 截图必须走独立 user 消息里的 image_url 内容块：OpenAI 的 role=tool
	// 只收文本。多张截图合成一条消息，避免每张都造一个 user 轮。
	if (!images.is_empty()) {
		_llm_append_images(images);
	}

	// 给历史瘦身：太长的工具结果会把上下文吃光，而模型只需要最近几轮。
	// 系统提示 + 用户任务 + 最近 12 条消息，够它接上话。
	constexpr int kKeepRecent = 12;
	if (llm_messages_.size() > kKeepRecent + 2) {
		Array trimmed;
		trimmed.push_back(llm_messages_[0]); // system
		trimmed.push_back(llm_messages_[1]); // 原始任务
		const int from = llm_messages_.size() - kKeepRecent;
		for (int i = from; i < llm_messages_.size(); i++) {
			trimmed.push_back(llm_messages_[i]);
		}
		llm_messages_ = trimmed;
	}

	_llm_begin_turn();
}

Dictionary Dispatcher::_llm_execute_tool(const Dictionary &p_call) {
	const String fn_name = String(p_call.get("name", String()));
	const Dictionary args = p_call.get("arguments", Dictionary());
	// 先查表（精确），查不到才退回字符串反推——反推只对 scene.* / fs.*
	// 这类不含下划线的工具名可靠。
	String tool_name;
	const String *mapped = llm_fn_map_.getptr(fn_name);
	if (mapped != nullptr) {
		tool_name = *mapped;
	} else {
		tool_name = _tool_name_from_fn(fn_name, registry_);
	}

	Dictionary out;
	out["name"] = tool_name;

	Dictionary params;
	params["name"] = tool_name;
	params["args"] = args;
	params["dry_run"] = false;

	CallResult cr = _method_tools_call(llm_session_, params, Variant(), false);

	// 确认门：危险档下由**我们自己**替用户签字。
	//
	// 为什么不是直接给 ctx.confirmed 一个旁路开关：那等于在确认门上开一个后门，
	// 而这个后门的适用条件会随时间漂移。这里的做法是完整走一遍门：先拿到
	// "需要确认"的回包，再按同一套 _issue_confirm 签发 token，然后带 token
	// 重试。少一次签字动作，但语义、记账、过期都还是同一个实现。
	if (!cr.ok && cr.error == rpc::ErrorCode::ConfirmationRequired && llm_allow_danger_) {
		const String action = String(cr.data.get("action", tool_name));
		const String token = _issue_confirm(llm_session_.peer_id, tool_name, args, action);
		params["confirm"] = token;
		cr = _method_tools_call(llm_session_, params, Variant(), false);
	}

	const ToolResultContent content = [&]() {
		const String mode = llm_config_.vision_mode;
		const bool explicit_screenshot = tool_name == "render.screenshot" || tool_name == "editor_ui.screenshot";
		bool allow_image = true;
		String omit_reason;
		if (mode == "never") {
			allow_image = false;
			omit_reason = String::utf8("vision_mode=never");
		} else if (mode == "auto" && !explicit_screenshot) {
			allow_image = false;
			omit_reason = String::utf8("vision_mode=auto 只发送截图工具的结果");
		} else if (llm_images_this_turn_ >= llm_config_.max_images_per_step) {
			allow_image = false;
			omit_reason = String::utf8("本步图片预算已用完（max_images_per_step=") +
					itos(llm_config_.max_images_per_step) + String::utf8("）");
		}
		return tool_result_to_content(cr.ok, cr.value, int(cr.error), cr.message, cr.data,
				tool_name, allow_image, omit_reason);
	}();
	out["content"] = content.text;
	out["ok"] = cr.ok;
	if (content.has_image) {
		llm_images_this_turn_++;
		Dictionary image;
		image["mime"] = content.mime;
		image["base64"] = content.base64;
		image["width"] = content.width;
		image["height"] = content.height;
		out["image"] = image;
	}

	String line = tool_name;
	line += "  ";
	line += _fn_name(tool_name);
	line += cr.ok ? String::utf8("  ok") : (String::utf8("  失败 ") + itos(int(cr.error)));
	out["line"] = line;
	return out;
}

void Dispatcher::_llm_append_images(const Array &p_images) {
	Array parts;
	Dictionary note;
	note["type"] = "text";
	note["text"] = String::utf8("（上面工具返回的图片，共 ") + itos(p_images.size()) + String::utf8(" 张，已直接呈现给你。请观察画面回答；base64 已从文本回包里摘掉，不要再去找它。）");
	parts.push_back(note);

	for (int i = 0; i < p_images.size(); i++) {
		const Dictionary image = p_images[i];
		const String mime = String(image.get("mime", "image/png"));
		const String payload = String(image.get("base64", String()));
		if (payload.is_empty()) {
			continue;
		}
		Dictionary part;
		part["type"] = "image_url";
		Dictionary url;
		url["url"] = String("data:") + mime + ";base64," + payload;
		part["image_url"] = url;
		parts.push_back(part);
		llm_images_sent_++;
	}

	Dictionary message;
	message["role"] = "user";
	message["content"] = parts;
	llm_messages_.push_back(message);
	_llm_log("tool", String::utf8("已附 ") + itos(p_images.size()) + String::utf8(" 张工具截图（仅下一轮可见）"));
}

void Dispatcher::_llm_forget_images() {
	for (int i = 0; i < llm_messages_.size(); i++) {
		Dictionary message = llm_messages_[i];
		const Variant content = message.get("content", Variant());
		if (content.get_type() != Variant::ARRAY) {
			continue;
		}
		const Array parts = content;
		bool had_image = false;
		Array kept;
		for (int j = 0; j < parts.size(); j++) {
			if (parts[j].get_type() != Variant::DICTIONARY) {
				kept.push_back(parts[j]);
				continue;
			}
			const Dictionary part = parts[j];
			if (String(part.get("type", "")) == "image_url") {
				had_image = true;
				continue;
			}
			kept.push_back(parts[j]);
		}
		if (!had_image) {
			continue;
		}
		Dictionary note;
		note["type"] = "text";
		note["text"] = String::utf8("（上一轮的截图已从上下文移除；需要再看请重新截图）");
		kept.push_back(note);
		message["content"] = kept;
		llm_messages_[i] = message;
	}
}

Dictionary Dispatcher::llm_snapshot(int p_limit) const {
	Dictionary out;
	out["running"] = llm_running_;
	out["run_id"] = llm_run_id_;
	out["step"] = llm_step_;
	out["max_steps"] = llm_max_steps_;
	out["allow_danger"] = llm_allow_danger_;
	out["partial_text"] = llm_partial_text_;
	out["final_text"] = llm_final_text_;
	out["error"] = llm_error_;
	out["config"] = llm_config_.describe();
	// 本轮真正发给模型的图片张数。测"模型看得到截图"时不能只看模型自述，
	// 这个计数是独立判据。
	out["images_sent"] = llm_images_sent_;

	Dictionary usage;
	usage["prompt_tokens"] = llm_prompt_tokens_;
	usage["completion_tokens"] = llm_completion_tokens_;
	out["usage"] = usage;

	// transcript 只回最后 p_limit 条：它可能有两百条，全回一次就是几百 KB。
	Array transcript;
	const int total = int(llm_transcript_.size());
	const int from = (p_limit > 0 && total > p_limit) ? (total - p_limit) : 0;
	for (int i = from; i < total; i++) {
		transcript.push_back(llm_transcript_[i]);
	}
	out["transcript"] = transcript;
	out["transcript_total"] = total;
	return out;
}

bool Dispatcher::take_llm_config_save(LlmConfig &r_out) {
	if (!llm_config_dirty_) {
		return false;
	}
	r_out = llm_config_;
	llm_config_dirty_ = false;
	llm_config_key_dirty_ = false;
	return true;
}

// ---------------------------------------------------------------------------
// RPC 方法
// ---------------------------------------------------------------------------

Dispatcher::CallResult Dispatcher::_method_llm_config(Session &r_session, const Dictionary &p_params) {
	CallResult cr;
	if (!_llm_may_run(r_session.capabilities)) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::CapabilityDenied;
		cr.message = String::utf8("这个会话没有可写能力位，不能读写引擎内的 LLM 配置");
		return cr;
	}

	LlmConfig next = llm_config_;
	bool changed = false;
	if (p_params.has("endpoint")) {
		next.endpoint = String(p_params["endpoint"]).strip_edges();
		changed = true;
	}
	if (p_params.has("model")) {
		next.model = String(p_params["model"]).strip_edges();
		changed = true;
	}
	if (p_params.has("api_key")) {
		// 只写不读：回包里永远只有 api_key_set。传空串 = 清除。
		next.api_key = String(p_params["api_key"]).strip_edges();
		changed = true;
	}
	if (p_params.has("max_steps")) {
		const int steps = int(p_params["max_steps"]);
		if (steps < 1 || steps > 50) {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.message = String::utf8("max_steps 必须在 1..50 之间");
			return cr;
		}
		next.max_steps = steps;
		changed = true;
	}
	if (p_params.has("max_tokens")) {
		const int tokens = int(p_params["max_tokens"]);
		if (tokens < 64 || tokens > 65536) {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.message = String::utf8("max_tokens 必须在 64..65536 之间");
			return cr;
		}
		next.max_tokens = tokens;
		changed = true;
	}
	if (p_params.has("timeout_sec")) {
		const double sec = double(p_params["timeout_sec"]);
		if (sec < 5.0 || sec > 600.0) {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.message = String::utf8("timeout_sec 必须在 5..600 之间");
			return cr;
		}
		next.timeout_sec = sec;
		changed = true;
	}
	if (p_params.has("vision_mode")) {
		const String mode = String(p_params["vision_mode"]).strip_edges().to_lower();
		if (mode != "auto" && mode != "always" && mode != "never") {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.message = String::utf8("vision_mode 必须是 auto / always / never");
			return cr;
		}
		next.vision_mode = mode;
		changed = true;
	}
	if (p_params.has("max_images_per_step")) {
		const int max_images = int(p_params["max_images_per_step"]);
		if (max_images < 1 || max_images > 16) {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.message = String::utf8("max_images_per_step 必须在 1..16 之间");
			return cr;
		}
		next.max_images_per_step = max_images;
		changed = true;
	}

	if (changed) {
		// endpoint / model / max_steps 立刻生效（下一轮请求就用新值）；api_key
		// 改动的持久化由 runtime 负责——dispatch/ 不认识 EditorSettings，
		// 这里只留下"需要落盘"的标记。
		const bool key_changed = (next.api_key != llm_config_.api_key);
		llm_config_ = next;
		llm_config_dirty_ = true;
		llm_config_key_dirty_ = llm_config_key_dirty_ || key_changed;
	}

	cr.ok = true;
	Dictionary result;
	result["config"] = llm_config_.describe();
	cr.value = result;
	return cr;
}

Dispatcher::CallResult Dispatcher::_method_llm_start(Session &r_session, const Dictionary &p_params) {
	CallResult cr;
	if (!p_params.has("prompt")) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::InvalidParams;
		cr.message = String::utf8("缺少 prompt");
		cr.data["param"] = "prompt";
		return cr;
	}
	const int max_steps = p_params.has("max_steps") ? int(p_params["max_steps"]) : 0;
	const bool allow_danger = bool(p_params.get("allow_danger", false));

	const Dictionary started = llm_start(String(p_params["prompt"]), r_session.peer_id, allow_danger, max_steps);
	if (!bool(started.get("ok", false))) {
		cr.ok = false;
		cr.error = rpc::ErrorCode(int(started.get("code", int(rpc::ErrorCode::InternalError))));
		cr.message = String(started.get("message", String::utf8("启动失败")));
		const Variant data = started.get("data", Variant());
		if (data.get_type() == Variant::DICTIONARY) {
			cr.data = Dictionary(data);
		}
		return cr;
	}
	cr.ok = true;
	Dictionary result;
	result["run_id"] = started.get("run_id", String());
	result["steps"] = started.get("steps", 0);
	cr.value = result;
	return cr;
}

Dispatcher::CallResult Dispatcher::_method_llm_state(Session &r_session, const Dictionary &p_params) const {
	CallResult cr;
	// 读状态不设能力位门槛之外的限制：能看到这条连接就已经付过 token 了。
	// 但快照里**不会有 api_key**（describe() 只报 api_key_set）。
	const int limit = p_params.has("limit") ? CLAMP(int(p_params["limit"]), 1, kMaxTranscript) : 40;
	cr.ok = true;
	cr.value = llm_snapshot(limit);
	return cr;
}

Dispatcher::CallResult Dispatcher::_method_llm_cancel(Session &r_session, const Dictionary &p_params) {
	(void)p_params;
	CallResult cr;
	cr.ok = true;
	Dictionary result;
	result["cancelled"] = llm_running_;
	if (llm_running_) {
		llm_cancel();
	}
	cr.value = result;
	return cr;
}

} // namespace agenthost