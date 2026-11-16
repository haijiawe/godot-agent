#include "ui/agent_dock.h"

#ifdef TOOLS_ENABLED

#include "core/string/ustring.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/label.h"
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
}

#endif // TOOLS_ENABLED