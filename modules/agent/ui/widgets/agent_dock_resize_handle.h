/**************************************************************************/
/*  agent_dock_resize_handle.h                                            */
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

#pragma once

#include "ui/shared/ui_detail.h"
#include "ui/shared/ui_names.h"

#include "scene/gui/control.h"

namespace agent {

using namespace ui_detail;
using namespace ui_names;

// Drawn on the dock's left edge. The editor's native split dragger also works,
// but this handle gives a predictable hit target plus double-click reset.
class AgentDockResizeHandle : public Control {
public:
	bool hovered = false;
	bool dragging = false;
	Color idle_color = Color(kAgentBorder.r, kAgentBorder.g, kAgentBorder.b, 0.72f);
	Color accent_color = kAgentAccent;

	void set_palette(const Color &p_idle, const Color &p_accent) {
		idle_color = p_idle;
		accent_color = p_accent;
		queue_redraw();
	}

	void _notification(int p_what) {
		if (p_what == NOTIFICATION_DRAW) {
			const Color line = dragging ? accent_color
										: (hovered ? Color(accent_color.r, accent_color.g, accent_color.b, 0.82f) : idle_color);
			const float width = dragging ? 3.0f : (hovered ? 2.0f : 1.0f);
			draw_rect(Rect2(0, 0, width, get_size().y), line);
			if (hovered || dragging) {
				const float cy = get_size().y * 0.5f;
				draw_rect(Rect2(1, cy - 18, width, 36), Color(accent_color.r, accent_color.g, accent_color.b, 0.28f));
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
