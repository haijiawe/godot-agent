#include "ui/agent_dock.h"

#ifdef TOOLS_ENABLED

#include "agent_host.h"

#include "core/io/json.h"
#include "core/object/callable_mp.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/label.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/rich_text_label.h"
#include "scene/gui/separator.h"

namespace agent {

void AgentDock::_bind_methods() {
}

AgentDock::AgentDock() {
	set_name("Agent");
	set_title(String::utf8("Agent"));
	set_icon_name("Terminal");
	set_default_slot(EditorDock::DOCK_SLOT_RIGHT_BL);
	set_closable(true);
	set_custom_minimum_size(Size2(340, 220));

	VBoxContainer *box = memnew(VBoxContainer);
	box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	box->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	box->add_theme_constant_override("separation", 4);
	add_child(box);

	status_label = memnew(Label);
	status_label->set_text(String::utf8("AgentHost 初始化中…"));
	status_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	box->add_child(status_label);

	tools_label = memnew(Label);
	tools_label->set_text("—");
	tools_label->add_theme_font_size_override("font_size", 11);
	tools_label->set_modulate(Color(1, 1, 1, 0.72f));
	tools_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	box->add_child(tools_label);

	box->add_child(memnew(HSeparator));

	Label *input_title = memnew(Label);
	input_title->set_text(String::utf8("命令（tool.name {json}）"));
	input_title->add_theme_font_size_override("font_size", 11);
	input_title->set_modulate(Color(1, 1, 1, 0.75f));
	box->add_child(input_title);

	HBoxContainer *row = memnew(HBoxContainer);
	row->add_theme_constant_override("separation", 6);
	box->add_child(row);

	command_edit = memnew(LineEdit);
	command_edit->set_name("CommandInput");
	command_edit->set_placeholder(String::utf8("例：scene.query {\"scene_path\":\"res://player.tscn\"}"));
	command_edit->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	command_edit->connect("text_submitted", callable_mp(this, &AgentDock::_submit_command).unbind(1));
	row->add_child(command_edit);

	run_button = memnew(Button);
	run_button->set_name("RunButton");
	run_button->set_text(String::utf8("运行"));
	run_button->set_focus_mode(Control::FOCUS_NONE);
	run_button->connect("pressed", callable_mp(this, &AgentDock::_submit_command));
	row->add_child(run_button);

	result_view = memnew(RichTextLabel);
	result_view->set_custom_minimum_size(Size2(0, 90));
	result_view->set_selection_enabled(true);
	box->add_child(result_view);

	box->add_child(memnew(HSeparator));

	Label *recent_title = memnew(Label);
	recent_title->set_text(String::utf8("最近调用"));
	recent_title->add_theme_font_size_override("font_size", 11);
	recent_title->set_modulate(Color(1, 1, 1, 0.75f));
	box->add_child(recent_title);

	recent_view = memnew(RichTextLabel);
	recent_view->set_scroll_follow(true);
	recent_view->set_selection_enabled(true);
	recent_view->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	box->add_child(recent_view);
}

void AgentDock::_submit_command() {
	if (command_edit == nullptr) {
		return;
	}
	const String text = command_edit->get_text().strip_edges();
	if (text.is_empty()) {
		return;
	}
	const int space = text.find(" ");
	const String tool = space < 0 ? text : text.substr(0, space);
	String args_text = space < 0 ? String() : text.substr(space + 1).strip_edges();
	Dictionary args;
	if (!args_text.is_empty()) {
		const Variant parsed = JSON::parse_string(args_text);
		if (parsed.get_type() != Variant::DICTIONARY) {
			if (result_view != nullptr) {
				result_view->clear();
				result_view->append_text(String::utf8("[color=#ff8080]args 必须是 JSON 对象[/color]"));
			}
			return;
		}
		args = parsed;
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const ToolResult result = host->call_tool(StringName(tool), args, false, true);
	if (result_view != nullptr) {
		result_view->clear();
		result_view->append_text(JSON::stringify(result.to_dictionary()));
	}
	command_edit->set_text(String());
	refresh(host->get_snapshot());
}

void AgentDock::refresh(const Dictionary &p_snapshot) {
	if (status_label == nullptr) {
		return;
	}
	const uint64_t calls = uint64_t(int64_t(p_snapshot.get("call_count", 0)));
	if (has_snapshot && calls == shown_calls) {
		return;
	}
	has_snapshot = true;
	shown_calls = calls;
	const String mode = p_snapshot.get("mode", "unknown");
	const String root = p_snapshot.get("project_root", "");
	status_label->set_text(vformat(String::utf8("模式 %s · 工程 %s"), mode, root));
	const Variant tools_value = p_snapshot.get("tools", Variant());
	if (tools_value.get_type() == Variant::ARRAY) {
		const Array tools = tools_value;
		String names;
		for (int i = 0; i < tools.size(); i++) {
			if (i > 0) {
				names += ", ";
			}
			names += String(Dictionary(tools[i]).get("name", "?"));
		}
		tools_label->set_text(vformat(String::utf8("可见工具 %d：%s"), tools.size(), names));
	}
	if (recent_view == nullptr) {
		return;
	}
	recent_view->clear();
	const Variant last_value = p_snapshot.get("last_call", Variant());
	if (last_value.get_type() == Variant::DICTIONARY) {
		const Dictionary last = last_value;
		recent_view->append_text(vformat("%s · %s · %s · %d ms\n",
				String(last.get("name", "?")),
				bool(last.get("ok", false)) ? String("ok") : String("failed"),
				String(last.get("code", "")),
				int64_t(last.get("elapsed_ms", 0))));
		const Variant args = last.get("args", Variant());
		if (args.get_type() == Variant::DICTIONARY) {
			recent_view->append_text(JSON::stringify(args));
		}
	}
	const Variant runtime_value = p_snapshot.get("runtime", Variant());
	if (runtime_value.get_type() == Variant::DICTIONARY) {
		const Dictionary runtime = runtime_value;
		const Variant runs_value = runtime.get("runs", Variant());
		if (runs_value.get_type() == Variant::ARRAY) {
			const Array runs = runs_value;
			for (int i = 0; i < runs.size(); i++) {
				const Dictionary run = runs[i];
				recent_view->append_text(vformat("\nrun %s · %s",
						String(run.get("run_id", "?")),
						String(run.get("status", "?"))));
			}
		}
	}
}

} // namespace agent

#endif // TOOLS_ENABLED
