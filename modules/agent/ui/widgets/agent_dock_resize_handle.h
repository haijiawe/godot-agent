#pragma once

#include "scene/gui/control.h"
#include "ui/shared/ui_detail.h"
#include "ui/shared/ui_names.h"

namespace agent {

using namespace ui_detail;
using namespace ui_names;

// Drawn on the dock's left edge. The editor's native split dragger also works,
// but this handle gives a predictable hit target plus double-click reset.
class AgentDockResizeHandle : public Control {
public:
	bool hovered = false;
	bool dragging = false;

	void _notification(int p_what) {
		if (p_what == NOTIFICATION_DRAW) {
			const Color line = dragging ? kAgentAccent
					: (hovered ? Color(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 0.82f)
							: Color(kAgentBorder.r, kAgentBorder.g, kAgentBorder.b, 0.72f));
			const float width = dragging ? 3.0f : (hovered ? 2.0f : 1.0f);
			draw_rect(Rect2(0, 0, width, get_size().y), line);
			if (hovered || dragging) {
				const float cy = get_size().y * 0.5f;
				draw_rect(Rect2(1, cy - 18, width, 36), Color(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 0.28f));
			}
		} else if (p_what == NOTIFICATION_MOUSE_ENTER) {
			hovered = true;
			queue_redraw();
		} else if (p_what == NOTIFICATION_MOUSE_EXIT) {
			if (!dragging) {
				hovered = false;
				queue_redraw();
			}
		}
	}
};

} // namespace agent
