#pragma once

#ifdef TOOLS_ENABLED

#include "editor/docks/editor_dock.h"

#include "core/variant/dictionary.h"

class Button;
class Label;
class LineEdit;
class RichTextLabel;

namespace agent {

// Minimal G0 dock: status, one command input and the most recent call. It only
// reads AgentHost::get_snapshot() and forwards explicit user input through
// AgentHost::call_tool(); it never owns a tool registry or a runtime process.
class AgentDock : public EditorDock {
	GDCLASS(AgentDock, EditorDock);

	Label *status_label = nullptr;
	Label *tools_label = nullptr;
	LineEdit *command_edit = nullptr;
	Button *run_button = nullptr;
	RichTextLabel *result_view = nullptr;
	RichTextLabel *recent_view = nullptr;
	uint64_t shown_calls = 0;
	bool has_snapshot = false;

	void _submit_command();

protected:
	static void _bind_methods();

public:
	AgentDock();
	void refresh(const Dictionary &p_snapshot);
};

} // namespace agent

#endif // TOOLS_ENABLED
