/**************************************************************************/
/*  ui_keyed_list.h                                                       */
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

// Keyed row reconciliation for list-like Containers.
//
// Historically every list in the dock (cards, roster, workbench rows, chat
// history) was rebuilt from scratch: remove_child + queue_free on every change.
// That threw away scroll position, hover and focus state and re-created hundreds
// of controls on each refresh. reconcile_keyed_rows() keeps rows alive across
// refreshes: rows are matched by a stable string key, updated in place, created
// only when new and freed only when gone; order fixes use move_child().
//
// Rows are identified through Node metadata "ui_list_key", so callers do not
// need to keep a parallel map in sync with the tree.

#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/templates/vector.h"
#include "scene/gui/container.h"
#ifdef TOOLS_ENABLED
#include "editor/settings/editor_settings.h"
#endif
#include "scene/main/node.h"

namespace agent {
namespace ui_detail {

// Reconciles p_parent's children against p_items.
//   p_key_of(item) -> String  : stable, unique key for the row.
//   p_create(item) -> Node *  : builds a fresh row (must NOT add_child it).
//   p_update(node, item)      : refreshes an existing row in place.
// Returns the number of rows created. Duplicate keys in p_items are not
// supported (the second occurrence reuses the first row).
// Hidden rollback switch: agent/ui/keyed_lists=false rebuilds every row from scratch
// (the pre-keyed-list behavior) without touching callers.
inline bool keyed_lists_enabled() {
#ifdef TOOLS_ENABLED
	const EditorSettings *settings = EditorSettings::get_singleton();
	if (settings != nullptr && settings->has_setting("agent/ui/keyed_lists")) {
		return bool(settings->get_setting("agent/ui/keyed_lists"));
	}
#endif
	return true;
}

template <typename T, typename KeyFn, typename CreateFn, typename UpdateFn>
int reconcile_keyed_rows(Container *p_parent, const Vector<T> &p_items, KeyFn p_key_of, CreateFn p_create, UpdateFn p_update) {
	if (p_parent == nullptr) {
		return 0;
	}
	const StringName meta_key = "ui_list_key";
	if (!keyed_lists_enabled()) {
		for (int i = p_parent->get_child_count() - 1; i >= 0; i--) {
			Node *child = p_parent->get_child(i);
			p_parent->remove_child(child);
			child->queue_free();
		}
		int rebuilt = 0;
		for (int i = 0; i < p_items.size(); i++) {
			Node *node = p_create(p_items[i]);
			if (node == nullptr) {
				continue;
			}
			node->set_meta(meta_key, p_key_of(p_items[i]));
			p_parent->add_child(node);
			rebuilt++;
		}
		return rebuilt;
	}
	Vector<String> keys;
	keys.resize(p_items.size());
	HashSet<String> wanted;
	wanted.reserve(p_items.size());
	for (int i = 0; i < p_items.size(); i++) {
		keys.write[i] = p_key_of(p_items[i]);
		wanted.insert(keys[i]);
	}

	// Drop rows whose key vanished (or legacy un-keyed children) before any
	// reordering so the remaining indices stay coherent.
	for (int i = p_parent->get_child_count() - 1; i >= 0; i--) {
		Node *child = p_parent->get_child(i);
		const Variant meta = child->get_meta(meta_key, Variant());
		if (meta.get_type() != Variant::STRING || !wanted.has(String(meta))) {
			p_parent->remove_child(child);
			child->queue_free();
		}
	}

	HashMap<String, Node *> existing;
	for (int i = 0; i < p_parent->get_child_count(); i++) {
		Node *child = p_parent->get_child(i);
		const Variant meta = child->get_meta(meta_key, Variant());
		if (meta.get_type() == Variant::STRING) {
			existing[String(meta)] = child;
		}
	}

	int created = 0;
	for (int i = 0; i < p_items.size(); i++) {
		const String &key = keys[i];
		Node *node = nullptr;
		if (existing.has(key)) {
			node = existing[key];
			p_update(node, p_items[i]);
		} else {
			node = p_create(p_items[i]);
			if (node == nullptr) {
				continue;
			}
			node->set_meta(meta_key, key);
			p_parent->add_child(node);
			created++;
		}
		if (node->get_index() != i) {
			p_parent->move_child(node, i);
		}
	}
	return created;
}

} // namespace ui_detail
} // namespace agent
