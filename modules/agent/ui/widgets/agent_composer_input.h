/**************************************************************************/
/*  agent_composer_input.h                                                */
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

#include "ui/shared/ui_names.h"

#include "core/object/object.h"
#include "scene/gui/text_edit.h"

namespace agent {

using namespace ui_names;

// The composer is a real multiline editor, but Enter still sends the message.
// A plain TextEdit would insert a newline before the dock ever sees the key, so
// the small subclass owns that one policy and leaves Shift+Enter to the base
// control.
class AgentComposerInput : public TextEdit {
	static constexpr int MIN_HEIGHT = 46;
	static constexpr int MAX_HEIGHT = 180;

	Callable submit_callable;
	// The slash menu owns Arrow/Enter/Escape while it is open. The composer
	// still owns plain typing, so the dock only sees keys it asked to intercept.
	Callable command_callable;

public:
	void set_command_callable(const Callable &p_callable) {
		command_callable = p_callable;
	}

	// Grow with the draft up to a comfortable ceiling, then let TextEdit own the
	// overflow scroll. Without this the composer stayed at one line and the top
	// of a long prompt disappeared as soon as it wrapped.
	Size2 get_minimum_size() const override {
		Size2 ms = TextEdit::get_minimum_size();
		ms.y = CLAMP(ms.y, real_t(MIN_HEIGHT), real_t(MAX_HEIGHT));
		return ms;
	}

	void set_submit_callable(const Callable &p_callable) {
		submit_callable = p_callable;
	}

	void gui_input(const Ref<InputEvent> &p_event) override {
		if (command_callable.is_valid() && bool(command_callable.call(p_event))) {
			accept_event();
			return;
		}
		const Ref<InputEventKey> key = p_event;
		if (key.is_valid() && key->is_pressed() && !key->is_echo() &&
				key->get_keycode() == Key::ENTER && !key->is_shift_pressed()) {
			if (submit_callable.is_valid()) {
				submit_callable.call_deferred();
			}
			accept_event();
			return;
		}
		TextEdit::gui_input(p_event);
	}
};

} // namespace agent
