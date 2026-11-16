#include "ui/agent_dock.h"

#ifdef TOOLS_ENABLED

#include "core/string/ustring.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/check_box.h"
#include "scene/gui/label.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/rich_text_label.h"
#include "scene/gui/separator.h"
#include "core/object/callable_mp.h"
#include "scene/gui/tree.h"
#include "servers/display/display_server.h"

// 面板里最多回显多少条。与后端环形缓冲（Dispatcher::kMaxRecentCalls=64、
// EventHub::kMaxRecentEvents=64）不同：面板只画得下几十行，再多就是让人往回
// 滚动——那不是"看得见"，那是又一个日志窗口。
static constexpr int kDockMaxRows = 24;

// 时间列：从引擎启动算起的 mm:ss。选它而不是墙钟，是因为这份面板的用途是
// "刚才发生了什么"——相对时间能直接和引擎日志（同样从 0 开始）对齐。
static String _dock_clock(uint64_t p_msec) {
	const uint64_t total_s = p_msec / 1000;
	return vformat("%02d:%02d", int((total_s / 60) % 100), int(total_s % 60));
}

// 压成一行：日志正文可能带换行，多行会把这棵树撑成一场灾难。
static String _dock_oneline(const String &p_text, int p_max = 120) {
	String s = p_text;
	s = s.replace("\n", " ");
	s = s.replace("\r", " ");
	s = s.replace("\t", " ");
	if (s.length() > p_max) {
		s = s.substr(0, p_max) + String::utf8("…");
	}
	return s;
}

void AgentDock::_bind_methods() {
	ADD_SIGNAL(MethodInfo("llm_submit",
			PropertyInfo(Variant::STRING, "prompt"),
			PropertyInfo(Variant::BOOL, "allow_danger")));
}

void AgentDock::_notification(int p_what) {
	// 主题变更时让树重画：颜色是"从主题取，取不到再兜底"，换主题后必须重取，
	// 否则会留着上一个主题的绿/红。
	if (p_what == NOTIFICATION_THEME_CHANGED && calls_tree != nullptr) {
		calls_tree->queue_redraw();
	}
}

void AgentDock::_copy_endpoint() {
	if (shown_port <= 0) {
		return;
	}
	DisplayServer::get_singleton()->clipboard_set(vformat("127.0.0.1:%d", shown_port));
	if (copy_button != nullptr) {
		// 点完立刻给反馈：剪贴板是不可见的，没有这行字用户不知道按到没有。
		copy_button->set_text(String::utf8("已复制"));
	}
}

void AgentDock::_submit_prompt() {
	if (prompt_edit == nullptr) {
		return;
	}
	const String text = prompt_edit->get_text().strip_edges();
	if (text.is_empty()) {
		return;
	}
	const bool danger = (danger_check != nullptr) && danger_check->is_pressed();
	// 清空输入框而不是留着：一轮任务往往要接着追问，留着上一次的长句
	// 会让用户先删一遍才能写新的。
	prompt_edit->set_text(String());
	emit_signal(SNAME("llm_submit"), text, danger);
}

AgentDock::AgentDock() {
	set_name("Agent");
	set_title(String::utf8("Agent"));
	// Terminal 图标是现成的编辑器图标里最贴切的一个（这个面板本质上是一个
	// 看得到端口的控制台）。不去新增 svg：面板图标要走编辑器图标编译流程，
	// 为一个 dock 加一种资产不划算。
	set_icon_name("Terminal");
	// 默认停在右下：与历史/文件系统同一列，找得到，又不会挤掉检查器
	// （右上的默认主人）。
	set_default_slot(EditorDock::DOCK_SLOT_RIGHT_BL);
	set_closable(true);

	set_custom_minimum_size(Size2(340, 260));

	VBoxContainer *box = memnew(VBoxContainer);
	box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	box->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	box->add_theme_constant_override("separation", 4);
	add_child(box);

	status_label = memnew(Label);
	status_label->set_text(String::utf8("等待引擎就绪…"));
	status_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	box->add_child(status_label);

	counters_label = memnew(Label);
	counters_label->set_text("—");
	counters_label->add_theme_font_size_override("font_size", 11);
	counters_label->set_modulate(Color(1, 1, 1, 0.75f));
	box->add_child(counters_label);

	// 流量与事件单独一行：六个数字挤一行时，dock 一窄就会折成两截，
	// "错误 2" 和 "请求 6" 分到两行去读，等于白写。
	traffic_label = memnew(Label);
	traffic_label->set_text("—");
	traffic_label->add_theme_font_size_override("font_size", 11);
	traffic_label->set_modulate(Color(1, 1, 1, 0.6f));
	box->add_child(traffic_label);

	HBoxContainer *row = memnew(HBoxContainer);
	row->add_theme_constant_override("separation", 6);
	box->add_child(row);

	copy_button = memnew(Button);
	copy_button->set_text(String::utf8("复制地址"));
	copy_button->set_tooltip_text(String::utf8("把 127.0.0.1:<端口> 复制到剪贴板，方便贴进 MCP 客户端或 agentctl"));
	copy_button->set_focus_mode(Control::FOCUS_NONE);
	copy_button->connect(SceneStringName(pressed), callable_mp(this, &AgentDock::_copy_endpoint));
	row->add_child(copy_button);

	box->add_child(memnew(HSeparator));

	// ---- 引擎内 LLM ----
	//
	// 位置放在调用记录之上：这是唯一一块"用户主动做事"的区域，其余都是观察。
	Label *llm_title = memnew(Label);
	llm_title->set_text(String::utf8("任务（模型在引擎进程内跑）"));
	llm_title->add_theme_font_size_override("font_size", 11);
	llm_title->set_modulate(Color(1, 1, 1, 0.75f));
	box->add_child(llm_title);

	HBoxContainer *input_row = memnew(HBoxContainer);
	input_row->add_theme_constant_override("separation", 6);
	box->add_child(input_row);

	prompt_edit = memnew(LineEdit);
	// 固定节点名：editor_ui.control.press 要靠它定位（默认名 "LineEdit" 在整棵树里不唯一）。
	prompt_edit->set_name("PromptInput");
	prompt_edit->set_placeholder(String::utf8("让它做点什么… 例如：在 Main 下加一个名叫 Crate 的盒子"));
	prompt_edit->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	// 回车即发送：这是命令行式的输入框，不是多行文本区。
	prompt_edit->connect(SceneStringName(text_submitted), callable_mp(this, &AgentDock::_submit_prompt).unbind(1));
	input_row->add_child(prompt_edit);

	send_button = memnew(Button);
	// 同上：名字给控制按用；中文标题只在界面上显示。
	send_button->set_name("SendButton");
	send_button->set_text(String::utf8("发送"));
	send_button->set_tooltip_text(String::utf8("把这句话交给引擎内的模型，它会自己调用工具完成"));
	send_button->set_focus_mode(Control::FOCUS_NONE);
	send_button->connect(SceneStringName(pressed), callable_mp(this, &AgentDock::_submit_prompt));
	input_row->add_child(send_button);

	// 危险授权：勾上之后 T3 工具（输入注入、对话框点击）才会进工具表，
	// 确认门也会由循环自己签字。默认不勾——它放宽的是"模型能自己动你的工程"。
	danger_check = memnew(CheckBox);
	danger_check->set_name("DangerCheck");
	danger_check->set_text(String::utf8("危险授权"));
	danger_check->set_tooltip_text(String::utf8("允许模型使用 T3 工具（模拟鼠标键盘、点对话框），并由它自己通过确认门"));
	danger_check->set_focus_mode(Control::FOCUS_NONE);
	box->add_child(danger_check);

	llm_status_label = memnew(Label);
	llm_status_label->set_text(String::utf8("空闲"));
	llm_status_label->add_theme_font_size_override("font_size", 11);
	llm_status_label->set_modulate(Color(1, 1, 1, 0.7f));
	llm_status_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	box->add_child(llm_status_label);

	llm_view = memnew(RichTextLabel);
	llm_view->set_scroll_follow(true);
	llm_view->set_selection_enabled(true);
	llm_view->set_custom_minimum_size(Size2(0, 140));
	llm_view->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	box->add_child(llm_view);

	box->add_child(memnew(HSeparator));

	Label *calls_title = memnew(Label);
	calls_title->set_text(String::utf8("最近调用"));
	calls_title->add_theme_font_size_override("font_size", 11);
	calls_title->set_modulate(Color(1, 1, 1, 0.75f));
	box->add_child(calls_title);

	calls_tree = memnew(Tree);
	calls_tree->set_columns(3);
	calls_tree->set_column_titles_visible(true);
	calls_tree->set_column_title(0, String::utf8("时间"));
	calls_tree->set_column_title(1, String::utf8("工具"));
	calls_tree->set_column_title(2, String::utf8("结果"));
	// 三列而不是两列：把 "工具 · 结果" 合成一列时，长工具名会先把结果挤掉，
	// 而结果恰恰是这一行最该看清的部分。时间列定宽（mm:ss 固定 5 字符），
	// 结果列给一个下限，剩下的宽度全给工具名。
	calls_tree->set_column_expand(0, false);
	calls_tree->set_column_custom_minimum_width(0, 62);
	calls_tree->set_column_custom_minimum_width(2, 56);
	calls_tree->set_column_clip_content(1, true);
	calls_tree->set_hide_root(true);
	calls_tree->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	calls_tree->set_custom_minimum_size(Size2(0, 132));
	box->add_child(calls_tree);

	Label *events_title = memnew(Label);
	events_title->set_text(String::utf8("事件流（合并前）"));
	events_title->add_theme_font_size_override("font_size", 11);
	events_title->set_modulate(Color(1, 1, 1, 0.75f));
	box->add_child(events_title);

	events_view = memnew(RichTextLabel);
	events_view->set_scroll_follow(true);
	events_view->set_selection_enabled(true);
	events_view->set_custom_minimum_size(Size2(0, 108));
	events_view->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	box->add_child(events_view);
}

void AgentDock::refresh(const Dictionary &p_snapshot) {
	const bool listening = bool(p_snapshot.get("listening", false));
	const int port = int(p_snapshot.get("port", 0));
	shown_port = port;
	const String tier = p_snapshot.get("tier", String());

	// 状态行：有没有在听、听哪、哪一档。这三条就是"agent 到底还在不在"的全部答案。
	if (listening) {
		status_label->set_text(vformat(String::utf8("● 监听 127.0.0.1:%d · %s档"), port, tier));
		status_label->set_modulate(Color(0.55f, 0.85f, 0.55f));
	} else {
		status_label->set_text(vformat(String::utf8("○ 未监听（启动时没带 --agent-port）· %s档"), tier));
		status_label->set_modulate(Color(1, 1, 1, 0.6f));
	}

	counters_label->set_text(vformat(String::utf8("能力位 %d · 工具 %d · 连接 %d"),
			int(p_snapshot.get("caps", 0)), int(p_snapshot.get("tools", 0)),
			int(p_snapshot.get("peers", 0))));
	traffic_label->set_text(vformat(String::utf8("请求 %d · 错误 %d · 事件发出 %d · 丢弃 %d"),
			int(p_snapshot.get("requests", 0)), int(p_snapshot.get("errors", 0)),
			int(p_snapshot.get("events_sent", 0)), int(p_snapshot.get("events_dropped", 0))));

	if (copy_button != nullptr && listening && copy_button->get_text() != String::utf8("复制地址")) {
		// 上一轮点过"已复制"，刷新时复位。
		copy_button->set_text(String::utf8("复制地址"));
	}

	// ---- 最近调用 ----
	const uint64_t call_seq = p_snapshot.get("call_seq", 0);
	if (call_seq != shown_call_seq) {
		shown_call_seq = call_seq;
		calls_tree->clear();
		TreeItem *root = calls_tree->create_item();
		const Array calls = p_snapshot.get("calls", Array());
		const int total = calls.size();
		const int begin = total > kDockMaxRows ? total - kDockMaxRows : 0;
		// 不用主题色：编辑器主题里没有稳定的 success/error 语义色，
		// get_theme_color 取不到时会返回透明色，透明文字等于"这一列消失了"。
		const Color ok_color = Color(0.55f, 0.85f, 0.55f);
		const Color err_color = Color(0.95f, 0.5f, 0.45f);
		for (int i = begin; i < total; i++) {
			const Dictionary c = calls[i];
			TreeItem *item = calls_tree->create_item(root);
			item->set_text(0, _dock_clock(uint64_t(c.get("msec", 0))));
			const String tool = c.get("tool", String());
			const String method = c.get("method", String());
			const String label = tool.is_empty() ? method : tool;
			item->set_text(1, label);
			const bool ok = bool(c.get("ok", false));
			if (ok) {
				item->set_text(2, "ok");
				item->set_custom_color(2, ok_color);
			} else {
				item->set_text(2, vformat(String::utf8("错误 %d"), int(c.get("code", 0))));
				item->set_custom_color(2, err_color);
			}
			const String tip = vformat(String::utf8("%s\n耗时 %.2f ms\n%s"), label,
					double(c.get("ms", 0.0)), _dock_oneline(c.get("message", String()), 200));
			item->set_tooltip_text(0, tip);
			item->set_tooltip_text(1, tip);
		}
	}

	// ---- 事件流 ----
	const uint64_t event_seq = p_snapshot.get("event_seq", 0);
	if (event_seq != shown_event_seq) {
		shown_event_seq = event_seq;
		events_view->clear();
		const Array events = p_snapshot.get("events", Array());
		const int total = events.size();
		const int begin = total > kDockMaxRows ? total - kDockMaxRows : 0;
		const Color time_color = Color(1, 1, 1, 0.45f);
		const Color name_color = Color(0.55f, 0.75f, 0.95f);
		for (int i = begin; i < total; i++) {
			const Dictionary e = events[i];
			events_view->push_color(time_color);
			events_view->add_text(_dock_clock(uint64_t(e.get("msec", 0))) + "  ");
			events_view->pop();
			events_view->push_color(name_color);
			events_view->add_text(String(e.get("name", String())) + "  ");
			events_view->pop();
			events_view->add_text(_dock_oneline(e.get("brief", String()), 100));
			events_view->add_text("\n");
		}
	}

	// ---- 引擎内 LLM ----
	const Dictionary llm = p_snapshot.get("llm", Dictionary());
	const bool running = bool(llm.get("running", false));
	const String run_id = llm.get("run_id", String());
	const String error = llm.get("error", String());
	const String partial = llm.get("partial_text", String());
	const String final_text = llm.get("final_text", String());
	const int step = int(llm.get("step", 0));
	const int max_steps = int(llm.get("max_steps", 0));
	const Dictionary usage = llm.get("usage", Dictionary());
	const Dictionary config = llm.get("config", Dictionary());

	const bool configured = bool(config.get("api_key_set", false)) && !String(config.get("model", String())).is_empty();
	const String model = String(config.get("model", String()));

	// 状态行把"该做什么"直接写出来：没有端点/密钥时提示去哪儿填，
	// 而不是只说一句"未配置"让人猜。
	if (running) {
		llm_status_label->set_text(vformat(String::utf8("● 运行中 %s · 第 %d/%d 步 · in %d / out %d tok"),
				run_id, step, max_steps,
				int(usage.get("prompt_tokens", 0)), int(usage.get("completion_tokens", 0))));
		llm_status_label->set_modulate(Color(0.55f, 0.85f, 0.55f));
	} else if (!error.is_empty()) {
		llm_status_label->set_text(String::utf8("✕ ") + _dock_oneline(error, 160));
		llm_status_label->set_modulate(Color(0.95f, 0.5f, 0.45f));
	} else if (!configured) {
		llm_status_label->set_text(String::utf8("○ 未配置：在「编辑器设置」里填 agenthost/llm/{endpoint,model,api_key}"));
		llm_status_label->set_modulate(Color(1, 1, 1, 0.6f));
	} else if (!final_text.is_empty()) {
		llm_status_label->set_text(vformat(String::utf8("○ 空闲 · %s · 上一轮 %d 步"), model, step));
		llm_status_label->set_modulate(Color(1, 1, 1, 0.7f));
	} else {
		llm_status_label->set_text(vformat(String::utf8("○ 空闲 · %s"), model));
		llm_status_label->set_modulate(Color(1, 1, 1, 0.7f));
	}

	// 重建判据：运行号 + 记录条数 + 是否在跑 + 流式正文长度。前三个覆盖
	// "新一轮开始/结束"，最后一个让"模型正在写"这件事也能滚出来。
	const Array transcript = llm.get("transcript", Array());
	const int lines = transcript.size();
	const String llm_key = run_id + "|" + itos(lines) + "|" + (running ? "1" : "0") + "|" + itos(partial.length());
	if (llm_key != shown_llm_run) {
		shown_llm_run = llm_key;
		shown_llm_lines = lines;
		shown_llm_running = running;
		llm_view->clear();

		const Color user_color = Color(0.55f, 0.75f, 0.95f);
		const Color tool_color = Color(1, 1, 1, 0.55f);
		const Color err_color = Color(0.95f, 0.5f, 0.45f);
		const Color time_color = Color(1, 1, 1, 0.35f);

		const int begin = lines > kDockMaxRows ? lines - kDockMaxRows : 0;
		for (int i = begin; i < lines; i++) {
			const Dictionary entry = transcript[i];
			const String kind = entry.get("kind", String());
			const String text = entry.get("text", String());

			llm_view->push_color(time_color);
			llm_view->add_text(_dock_clock(uint64_t(entry.get("ms", 0))) + "  ");
			llm_view->pop();

			if (kind == "user") {
				llm_view->push_color(user_color);
				llm_view->add_text(String::utf8("你  "));
				llm_view->pop();
			} else if (kind == "tool") {
				llm_view->push_color(tool_color);
				llm_view->add_text(String::utf8("工具 "));
				llm_view->pop();
			} else if (kind == "error") {
				llm_view->push_color(err_color);
				llm_view->add_text(String::utf8("错误 "));
				llm_view->pop();
			} else {
				llm_view->push_color(Color(0.75f, 0.9f, 0.75f));
				llm_view->add_text(String::utf8("模型 "));
				llm_view->pop();
			}

			// 正文保留换行（模型的回答是给人读的段落），但压掉连续空行。
			String body = text;
			body = body.replace("\r", "");
			llm_view->add_text(body);
			llm_view->add_text("\n");
		}

		if (running && !partial.is_empty()) {
			llm_view->push_color(Color(0.75f, 0.9f, 0.75f));
			llm_view->add_text(String::utf8("模型 "));
			llm_view->pop();
			llm_view->add_text(partial);
			llm_view->add_text("\n");
		}
	}

	// 运行时禁用发送按钮：重复提交只会拿到一句"已经有一轮在跑"。
	if (send_button != nullptr) {
		send_button->set_disabled(running);
	}
}

#endif // TOOLS_ENABLED