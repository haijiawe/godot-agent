/**************************************************************************/
/*  dock_view_state.cpp                                                   */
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

#include "ui/dock/dock_view_state.h"

#include "core/string/translation_server.h"

namespace agent {

DockViewState build_dock_view_state(const Dictionary &p_snapshot, const Dictionary &p_llm_state, const Array &p_cards) {
	DockViewState view;
	view.ui_revision = uint64_t(int64_t(p_snapshot.get("ui_revision", 0)));
	view.tier_signature = String(p_snapshot.get("tier", "read-only"));
	view.llm_state = p_llm_state;
	view.cards = p_cards;
	view.streaming = String(p_llm_state.get("phase", "")) == "streaming";
	view.task_value = p_snapshot.get("task", Variant());
	view.mode = String(p_snapshot.get("mode", "unknown"));
	view.mode_label = view.mode == "editor" ? TTR("Editor") : view.mode == "game" ? TTR("Game")
																				  : TTR("Unknown Mode");
	view.work_mode_value = p_snapshot.get("work_mode", Variant());
	view.work_mode_label = TTR("Project Policy");
	if (view.work_mode_value.get_type() == Variant::DICTIONARY) {
		view.work_mode_label = String(Dictionary(view.work_mode_value).get("label", view.work_mode_label));
	}
	view.tools_value = p_snapshot.get("tools", Variant());
	return view;
}

} // namespace agent
