#include "editor/editor_ui_tools.h"

#include "agent_host.h"
#include "core/string/ustring.h"
#include "core/templates/hash_set.h"
#include "core/templates/local_vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "scene/gui/button.h"
#include "scene/gui/control.h"
#include "scene/gui/item_list.h"
#include "scene/gui/label.h"
#include "scene/gui/line_edit.h"
#include "core/input/input_enums.h"
#include "core/input/input_event.h"
#include "core/os/keyboard.h"
#include "core/os/os.h"
#include "scene/gui/menu_bar.h"
#include "scene/gui/menu_button.h"
#include "scene/gui/option_button.h"
#include "scene/gui/popup_menu.h"
#include "scene/gui/rich_text_label.h"
#include "scene/gui/scroll_bar.h"
#include "scene/gui/scroll_container.h"
#include "scene/gui/tab_bar.h"
#include "scene/gui/text_edit.h"
#include "scene/gui/tree.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_node.h"
#include "editor/editor_interface.h"
#include "scene/gui/dialogs.h"
#include "scene/gui/file_dialog.h"
#endif

namespace agent {

namespace {

#ifdef TOOLS_ENABLED

constexpr int UI_SCAN_LIMIT = 20000;

bool _is_ui_node(Node *p_node) {
	return Object::cast_to<Control>(p_node) != nullptr || Object::cast_to<Window>(p_node) != nullptr;
}

void _collect_ui_nodes(Node *p_node, LocalVector<Node *> &r_out, HashSet<Node *> &r_seen, int &r_visited) {
	if (p_node == nullptr || r_visited >= UI_SCAN_LIMIT) {
		return;
	}
	r_visited++;
	if (_is_ui_node(p_node) && !r_seen.has(p_node)) {
		r_seen.insert(p_node);
		r_out.push_back(p_node);
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_collect_ui_nodes(p_node->get_child(i), r_out, r_seen, r_visited);
	}
}

void _collect_controls(Node *p_node, LocalVector<Control *> &r_out, HashSet<Node *> &r_seen, int &r_visited) {
	if (p_node == nullptr || r_visited >= UI_SCAN_LIMIT) {
		return;
	}
	r_visited++;
	if (Control *control = Object::cast_to<Control>(p_node)) {
		if (!r_seen.has(control)) {
			r_seen.insert(control);
			r_out.push_back(control);
		}
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_collect_controls(p_node->get_child(i), r_out, r_seen, r_visited);
	}
}

void _collect_windows(Node *p_node, LocalVector<Window *> &r_out, HashSet<Node *> &r_seen, int &r_visited) {
	if (p_node == nullptr || r_visited >= UI_SCAN_LIMIT) {
		return;
	}
	r_visited++;
	if (Window *window = Object::cast_to<Window>(p_node)) {
		if (!r_seen.has(window)) {
			r_seen.insert(window);
			r_out.push_back(window);
		}
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_collect_windows(p_node->get_child(i), r_out, r_seen, r_visited);
	}
}

Control *_editor_gui_base() {
	EditorNode *editor = EditorNode::get_singleton();
	return editor != nullptr ? editor->get_gui_base() : nullptr;
}

void _collect_all_windows(LocalVector<Window *> &r_out) {
	SceneTree *tree = SceneTree::get_singleton();
	if (tree == nullptr) {
		return;
	}
	Window *root = tree->get_root();
	if (root == nullptr) {
		return;
	}
	HashSet<Node *> seen;
	int visited = 0;
	for (int i = 0; i < root->get_child_count(); i++) {
		_collect_windows(root->get_child(i), r_out, seen, visited);
	}
}

void _collect_all_ui_nodes(LocalVector<Node *> &r_out) {
	HashSet<Node *> seen;
	int visited = 0;
	Control *gui_base = _editor_gui_base();
	if (gui_base != nullptr) {
		_collect_ui_nodes(gui_base, r_out, seen, visited);
	}
	LocalVector<Window *> windows;
	_collect_all_windows(windows);
	for (Window *window : windows) {
		_collect_ui_nodes(window, r_out, seen, visited);
	}
}

void _collect_all_controls(LocalVector<Control *> &r_out) {
	HashSet<Node *> seen;
	int visited = 0;
	Control *gui_base = _editor_gui_base();
	if (gui_base != nullptr) {
		_collect_controls(gui_base, r_out, seen, visited);
	}
	LocalVector<Window *> windows;
	_collect_all_windows(windows);
	for (Window *window : windows) {
		_collect_controls(window, r_out, seen, visited);
	}
}

void _collect_visible_popups(LocalVector<PopupMenu *> &r_out) {
	// PopupMenu derives from Window, not Control, so it is reached through the
	// window pass rather than the control pass.
	LocalVector<Node *> nodes;
	_collect_all_ui_nodes(nodes);
	for (Node *node : nodes) {
		PopupMenu *popup = Object::cast_to<PopupMenu>(node);
		if (popup != nullptr && popup->is_visible()) {
			r_out.push_back(popup);
		}
	}
}

String _node_text(Node *p_node) {
	if (p_node == nullptr) {
		return String();
	}	if (Button *button = Object::cast_to<Button>(p_node)) {
		const String text = button->get_text().strip_edges();
		if (!text.is_empty()) {
			return text;
		}
	}
	if (Label *label = Object::cast_to<Label>(p_node)) {
		return label->get_text();
	}
	if (RichTextLabel *rich = Object::cast_to<RichTextLabel>(p_node)) {
		// The chat renders assistant prose through RichTextLabel. Probes and the
		// agent itself need the readable sentence, not the BBCode source.
		return rich->get_parsed_text();
	}
	if (LineEdit *line_edit = Object::cast_to<LineEdit>(p_node)) {
		return line_edit->get_text();
	}
	if (TextEdit *text_edit = Object::cast_to<TextEdit>(p_node)) {
		return text_edit->get_text();
	}
	if (OptionButton *option = Object::cast_to<OptionButton>(p_node)) {
		const int selected = option->get_selected();
		if (selected >= 0) {
			return option->get_item_text(selected);
		}
	}
	if (PopupMenu *popup = Object::cast_to<PopupMenu>(p_node)) {
		return String(popup->get_name());
	}
	if (Window *window = Object::cast_to<Window>(p_node)) {
		return window->get_title();
	}
	if (Control *control = Object::cast_to<Control>(p_node)) {
		return control->get_tooltip_text();
	}
	return String();
}

String _kind_of(Node *p_node) {
	if (p_node == nullptr) {
		return String();
	}
	if (Object::cast_to<PopupMenu>(p_node) != nullptr) {
		return "popup_menu";
	}
	if (Object::cast_to<AcceptDialog>(p_node) != nullptr) {
		return "dialog";
	}
	if (Object::cast_to<Window>(p_node) != nullptr) {
		return "window";
	}
	if (Object::cast_to<OptionButton>(p_node) != nullptr) {
		return "option_button";
	}
	if (Object::cast_to<ItemList>(p_node) != nullptr) {
		return "item_list";
	}
	if (Object::cast_to<TabBar>(p_node) != nullptr) {
		return "tab_bar";
	}
	if (Object::cast_to<Tree>(p_node) != nullptr) {
		return "tree";
	}
	if (Object::cast_to<MenuBar>(p_node) != nullptr) {
		return "menu_bar";
	}
	if (Object::cast_to<LineEdit>(p_node) != nullptr) {
		return "line_edit";
	}
	if (Object::cast_to<TextEdit>(p_node) != nullptr) {
		return "text_edit";
	}
	if (Object::cast_to<Button>(p_node) != nullptr) {
		return "button";
	}
	if (Object::cast_to<Control>(p_node) != nullptr) {
		return "control";
	}
	return "unknown";
}

bool _node_visible(Node *p_node) {
	if (Control *control = Object::cast_to<Control>(p_node)) {
		return control->is_visible_in_tree();
	}
	if (Window *window = Object::cast_to<Window>(p_node)) {
		return window->is_visible();
	}
	return false;
}

Array _rect_array(const Rect2 &p_rect) {
	Array out;
	out.push_back(p_rect.position.x);
	out.push_back(p_rect.position.y);
	out.push_back(p_rect.size.x);
	out.push_back(p_rect.size.y);
	return out;
}

Array _popup_items(PopupMenu *p_popup) {
	Array out;
	if (p_popup == nullptr) {
		return out;
	}
	const int count = MIN(p_popup->get_item_count(), 200);
	for (int i = 0; i < count; i++) {
		Dictionary item;
		item["index"] = i;
		item["id"] = p_popup->get_item_id(i);
		item["text"] = p_popup->get_item_text(i);
		item["separator"] = p_popup->is_item_separator(i);
		item["disabled"] = p_popup->is_item_disabled(i);
		if (p_popup->is_item_checkable(i) || p_popup->is_item_radio_checkable(i)) {
			item["checked"] = p_popup->is_item_checked(i);
		}
		const String submenu = p_popup->get_item_submenu(i);
		if (!submenu.is_empty()) {
			item["submenu"] = submenu;
		}
		out.push_back(item);
	}
	return out;
}

Dictionary _dialog_entry(AcceptDialog *p_dialog) {
	Dictionary out;
	out["title"] = p_dialog->get_title();
	Label *label = p_dialog->get_label();
	out["text"] = label != nullptr ? label->get_text() : String();
	out["ok_text"] = p_dialog->get_ok_button_text();
	if (ConfirmationDialog *confirmation = Object::cast_to<ConfirmationDialog>(p_dialog)) {
		out["cancel_text"] = confirmation->get_cancel_button_text();
	}
	if (FileDialog *file_dialog = Object::cast_to<FileDialog>(p_dialog)) {
		out["file"] = true;
		out["current_path"] = file_dialog->get_current_path();
		out["current_dir"] = file_dialog->get_current_dir();
		out["file_mode"] = int(file_dialog->get_file_mode());
	}
	return out;
}

Dictionary _node_entry(Node *p_node, bool p_include_menu_items) {
	Dictionary entry;
	entry["path"] = String(p_node->get_path());
	entry["name"] = String(p_node->get_name());
	entry["type"] = p_node->get_class();
	entry["kind"] = _kind_of(p_node);
	entry["text"] = _node_text(p_node);
	entry["visible"] = _node_visible(p_node);

	if (Control *control = Object::cast_to<Control>(p_node)) {
		entry["focused"] = control->has_focus();
		entry["rect"] = _rect_array(control->get_global_rect());
	}
	if (Window *window = Object::cast_to<Window>(p_node)) {
		entry["title"] = window->get_title();
		entry["rect"] = _rect_array(Rect2(window->get_position(), window->get_size()));
	}
	if (BaseButton *button = Object::cast_to<BaseButton>(p_node)) {
		entry["disabled"] = button->is_disabled();
		entry["pressed"] = button->is_pressed();
		entry["toggle_mode"] = button->is_toggle_mode();
	}
	if (LineEdit *line_edit = Object::cast_to<LineEdit>(p_node)) {
		entry["editable"] = line_edit->is_editable();
		entry["placeholder"] = line_edit->get_placeholder();
	}
	if (TextEdit *text_edit = Object::cast_to<TextEdit>(p_node)) {
		entry["editable"] = text_edit->is_editable();
	}
	if (OptionButton *option = Object::cast_to<OptionButton>(p_node)) {
		entry["selected"] = option->get_selected();
		Array items;
		const int count = MIN(option->get_item_count(), 200);
		for (int i = 0; i < count; i++) {
			Dictionary item;
			item["index"] = i;
			item["text"] = option->get_item_text(i);
			item["id"] = option->get_item_id(i);
			items.push_back(item);
		}
		entry["items"] = items;
	}
	if (Range *range = Object::cast_to<Range>(p_node)) {
		entry["value"] = range->get_value();
		entry["min"] = range->get_min();
		entry["max"] = range->get_max();
	}
	if (Tree *tree = Object::cast_to<Tree>(p_node)) {
		TreeItem *selected = tree->get_selected();
		entry["selected_text"] = selected != nullptr ? selected->get_text(0) : String();
	}
	if (ItemList *item_list = Object::cast_to<ItemList>(p_node)) {
		entry["item_count"] = item_list->get_item_count();
		const Vector<int> selected = item_list->get_selected_items();
		Array selected_array;
		for (int index : selected) {
			selected_array.push_back(index);
		}
		entry["selected"] = selected_array;
	}
	if (TabBar *tab_bar = Object::cast_to<TabBar>(p_node)) {
		entry["tab_count"] = tab_bar->get_tab_count();
		entry["current_tab"] = tab_bar->get_current_tab();
		Array tabs;
		const int count = MIN(tab_bar->get_tab_count(), 200);
		for (int i = 0; i < count; i++) {
			tabs.push_back(tab_bar->get_tab_title(i));
		}
		entry["tabs"] = tabs;
	}
	if (PopupMenu *popup = Object::cast_to<PopupMenu>(p_node)) {
		entry["item_count"] = popup->get_item_count();
		if (p_include_menu_items) {
			entry["items"] = _popup_items(popup);
		}
	}
	if (MenuButton *menu_button = Object::cast_to<MenuButton>(p_node)) {
		PopupMenu *popup = menu_button->get_popup();
		if (popup != nullptr) {
			entry["item_count"] = popup->get_item_count();
			if (p_include_menu_items) {
				entry["items"] = _popup_items(popup);
			}
		}
	}
	if (AcceptDialog *dialog = Object::cast_to<AcceptDialog>(p_node)) {
		entry["dialog"] = _dialog_entry(dialog);
	}
	return entry;
}

bool _matches_query(const Dictionary &p_entry, const String &p_query) {
	if (p_query.is_empty()) {
		return true;
	}
	const String needle = p_query.to_lower();
	static const char *const fields[] = { "path", "name", "type", "kind", "text", "title" };
	for (const char *field : fields) {
		if (p_entry.has(field) && String(p_entry[field]).to_lower().contains(needle)) {
			return true;
		}
	}
	// Panel and document tabs are single TabBar nodes whose titles are data, not
	// child nodes. Without this the bottom dock ("输出/调试器/音频...") and the
	// main screen tabs were invisible to ui_query even though the user sees them.
	if (p_entry.has("tabs") && p_entry["tabs"].get_type() == Variant::ARRAY) {
		const Array tabs = p_entry["tabs"];
		for (int i = 0; i < tabs.size(); i++) {
			if (String(tabs[i]).to_lower().contains(needle)) {
				return true;
			}
		}
	}
	if (p_entry.has("items") && p_entry["items"].get_type() == Variant::ARRAY) {
		const Array items = p_entry["items"];
		for (int i = 0; i < items.size(); i++) {
			if (items[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary item = items[i];
			if (item.has("text") && String(item["text"]).to_lower().contains(needle)) {
				return true;
			}
		}
	}
	return false;
}

bool _matches_kind(const Dictionary &p_entry, const String &p_kind) {
	if (p_kind.is_empty()) {
		return true;
	}
	const String wanted = p_kind.to_lower();
	if (String(p_entry["kind"]).to_lower() == wanted) {
		return true;
	}
	if (String(p_entry["type"]).to_lower() == wanted) {
		return true;
	}
	return false;
}

String _label_for(Node *p_node) {
	const String text = _node_text(p_node).strip_edges();
	if (!text.is_empty()) {
		return text;
	}
	return String(p_node->get_name());
}

bool _target_exact(Node *p_node, const String &p_target) {
	const String path = String(p_node->get_path());
	if (path == p_target) {
		return true;
	}
	if (String(p_node->get_name()) == p_target) {
		return true;
	}
	return _label_for(p_node) == p_target;
}

bool _target_contains(Node *p_node, const String &p_target) {
	const String needle = p_target.to_lower();
	if (String(p_node->get_path()).to_lower().contains(needle)) {
		return true;
	}
	if (String(p_node->get_name()).to_lower().contains(needle)) {
		return true;
	}
	return _label_for(p_node).to_lower().contains(needle);
}

struct UiTarget {
	Node *node = nullptr;
	bool ambiguous = false;
	int matches = 0;
	int tab_index = -1;
	Array candidates;
};

void _add_candidate(UiTarget &r_target, Node *p_node) {
	if (int(r_target.candidates.size()) < 20) {
		r_target.candidates.push_back(vformat("%s (%s)", _label_for(p_node), String(p_node->get_path())));
	}
}

TreeItem *_find_tree_item(TreeItem *p_root, const String &p_text, int p_limit) {
	if (p_root == nullptr) {
		return nullptr;
	}
	// The edited scene's root row is the TreeItem returned by get_root() itself,
	// not one of its children, so it has to be matched before descending.
	if (p_root->get_text(0) == p_text) {
		return p_root;
	}
	TreeItem *item = p_root->get_first_child();
	int visited = 0;
	while (item != nullptr) {
		if (visited++ > p_limit) {
			return nullptr;
		}
		if (item->get_text(0) == p_text) {
			return item;
		}
		if (TreeItem *nested = _find_tree_item(item, p_text, p_limit)) {
			return nested;
		}
		item = item->get_next();
	}
	return nullptr;
}

TreeItem *_tree_item_at(Tree *p_tree, int p_index) {
	if (p_tree == nullptr || p_tree->get_root() == nullptr || p_index < 0) {
		return nullptr;
	}
	TreeItem *item = p_tree->get_root()->get_first_child();
	int index = 0;
	while (item != nullptr) {
		if (index++ == p_index) {
			return item;
		}
		item = item->get_next();
	}
	return nullptr;
}

UiTarget _find_node(const LocalVector<Node *> &p_nodes, const String &p_target) {
	UiTarget result;
	if (p_target.strip_edges().is_empty()) {
		return result;
	}
	const String target = p_target.strip_edges();
	// A tab is a title owned by a TabBar, not a node of its own. Matching it here
	// lets "editor.ui_edit select target=Debugger" work in one call, and remembers
	// the index so the caller never has to re-query for it.
	for (Node *node : p_nodes) {
		TabBar *tab_bar = Object::cast_to<TabBar>(node);
		if (tab_bar == nullptr) {
			continue;
		}
		for (int i = 0; i < tab_bar->get_tab_count(); i++) {
			if (tab_bar->get_tab_title(i) == target) {
				if (result.node == nullptr) {
					result.node = node;
					result.tab_index = i;
				}
				result.matches++;
				_add_candidate(result, node);
				break;
			}
		}
	}
	if (result.matches == 1) {
		return result;
	}
	if (result.matches > 1) {
		// More than one bar owns that title; fall through to the ordinary node
		// match so a uniquely labelled button can still be addressed by name.
		result = UiTarget();
	}
	for (Node *node : p_nodes) {
		if (_target_exact(node, target)) {
			result.matches++;
			if (result.node == nullptr) {
				result.node = node;
			}
			_add_candidate(result, node);
		}
	}
	if (result.matches == 0) {
		for (Node *node : p_nodes) {
			if (_target_contains(node, target)) {
				result.matches++;
				if (result.node == nullptr) {
					result.node = node;
				}
				_add_candidate(result, node);
			}
		}
	}
	result.ambiguous = result.matches > 1;
	return result;
}

ToolResult _target_failure(const UiTarget &p_target, const String &p_action) {
	if (p_target.ambiguous) {
		Dictionary data;
		data["candidates"] = p_target.candidates;
		data["fix"] = "use an exact path from editor.ui_query instead of an ambiguous label";
		return ToolResult::failure("conflict", "the target matches more than one editor UI node", data);
	}
	Dictionary data;
	data["target"] = p_action;
	data["fix"] = "call editor.ui_query and copy a node path or a unique visible label";
	return ToolResult::failure("not_found", "no editor UI node matches the target", data);
}

UiTarget _find_control_target(const String &p_target) {
	LocalVector<Control *> controls;
	_collect_all_controls(controls);
	LocalVector<Node *> nodes;
	for (Control *control : controls) {
		nodes.push_back(control);
	}
	return _find_node(nodes, p_target);
}

UiTarget _find_window_target(const String &p_target) {
	LocalVector<Window *> windows;
	_collect_all_windows(windows);
	LocalVector<Node *> nodes;
	for (Window *window : windows) {
		nodes.push_back(window);
	}
	return _find_node(nodes, p_target);
}

int _option_index(OptionButton *p_option, const String &p_value) {
	if (p_value.strip_edges().is_valid_int()) {
		const int index = p_value.to_int();
		if (index >= 0 && index < p_option->get_item_count()) {
			return index;
		}
		return -1;
	}
	const String wanted = p_value.strip_edges();
	for (int i = 0; i < p_option->get_item_count(); i++) {
		if (p_option->get_item_text(i) == wanted) {
			return i;
		}
	}
	return -1;
}

int _item_list_index(ItemList *p_list, const String &p_value) {
	if (p_value.strip_edges().is_valid_int()) {
		const int index = p_value.to_int();
		if (index >= 0 && index < p_list->get_item_count()) {
			return index;
		}
		return -1;
	}
	const String wanted = p_value.strip_edges();
	for (int i = 0; i < p_list->get_item_count(); i++) {
		if (p_list->get_item_text(i) == wanted) {
			return i;
		}
	}
	return -1;
}

int _tab_index(TabBar *p_tabs, const String &p_value) {
	if (p_value.strip_edges().is_valid_int()) {
		const int index = p_value.to_int();
		if (index >= 0 && index < p_tabs->get_tab_count()) {
			return index;
		}
		return -1;
	}
	const String wanted = p_value.strip_edges();
	for (int i = 0; i < p_tabs->get_tab_count(); i++) {
		if (p_tabs->get_tab_title(i) == wanted) {
			return i;
		}
	}
	return -1;
}

int _popup_index(PopupMenu *p_popup, const String &p_value) {
	if (p_value.strip_edges().is_valid_int()) {
		const int index = p_value.to_int();
		if (index >= 0 && index < p_popup->get_item_count()) {
			return index;
		}
		return -1;
	}
	const String wanted = p_value.strip_edges();
	for (int i = 0; i < p_popup->get_item_count(); i++) {
		if (p_popup->get_item_text(i) == wanted) {
			return i;
		}
	}
	return -1;
}

PopupMenu *_popup_for_target(const String &p_target) {
	UiTarget window_target = _find_window_target(p_target);
	if (window_target.node != nullptr && window_target.matches == 1) {
		if (PopupMenu *popup = Object::cast_to<PopupMenu>(window_target.node)) {
			return popup;
		}
	}
	UiTarget control_target = _find_control_target(p_target);
	if (control_target.node != nullptr && control_target.matches == 1) {
		if (MenuButton *menu_button = Object::cast_to<MenuButton>(control_target.node)) {
			return menu_button->get_popup();
		}
		if (PopupMenu *popup = Object::cast_to<PopupMenu>(control_target.node)) {
			return popup;
		}
	}
	return nullptr;
}

PopupMenu *_popup_for_menu_item(MenuBar *p_bar, const String &p_item) {
	if (p_bar == nullptr) {
		return nullptr;
	}
	// A menu bar owns its popups lazily: they only exist as children once the bar
	// has been laid out, so the item has to be looked up through the bar itself.
	for (int i = 0; i < p_bar->get_menu_count(); i++) {
		PopupMenu *popup = p_bar->get_menu_popup(i);
		if (popup == nullptr) {
			continue;
		}
		for (int j = 0; j < popup->get_item_count(); j++) {
			if (popup->is_item_separator(j)) {
				continue;
			}
			if (popup->get_item_text(j) == p_item) {
				return popup;
			}
		}
	}
	return nullptr;
}

ToolResult _invalid(const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure("invalid_params", p_message, p_data);
}

#endif // TOOLS_ENABLED

} // namespace

ToolResult tool_editor_ui_query(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (!p_ctx.host->is_editor()) {
		return ToolResult::failure("unsupported", "editor.ui_query is only available in the editor process");
	}
	Control *gui_base = _editor_gui_base();
	if (gui_base == nullptr) {
		return ToolResult::failure("precondition_failed", "the editor interface is not ready");
	}

	const String action = String(p_ctx.args.get("action", "query")).strip_edges();
	if (action != "query" && action != "dialogs") {
		Dictionary data;
		Array supported;
		supported.push_back("query");
		supported.push_back("dialogs");
		data["supported"] = supported;
		return _invalid("unknown editor.ui_query action", data);
	}
	const String query = String(p_ctx.args.get("query", "")).strip_edges();
	const String kind = String(p_ctx.args.get("kind", "")).strip_edges();
	const bool visible_only = bool(p_ctx.args.get("visible_only", true));
	const bool include_menu_items = bool(p_ctx.args.get("include_menu_items", false));
	const int limit = int(p_ctx.args.get("limit", 200));
	if (limit < 1 || limit > 1000) {
		Dictionary data;
		data["param"] = "limit";
		data["expected"] = "1..1000";
		data["got"] = limit;
		return _invalid("limit is out of range", data);
	}

	LocalVector<Node *> nodes;
	_collect_all_ui_nodes(nodes);

	Array result_nodes;
	int matched = 0;
	bool truncated = false;
	for (Node *node : nodes) {
		if (action == "dialogs" && Object::cast_to<AcceptDialog>(node) == nullptr && Object::cast_to<PopupMenu>(node) == nullptr) {
			continue;
		}
		if (visible_only && !_node_visible(node)) {
			continue;
		}
		Dictionary entry = _node_entry(node, include_menu_items);
		if (!_matches_kind(entry, kind) || !_matches_query(entry, query)) {
			continue;
		}
		matched++;
		if (int(result_nodes.size()) < limit) {
			result_nodes.push_back(entry);
		} else {
			truncated = true;
		}
	}

	Dictionary data;
	data["action"] = action;
	data["nodes"] = result_nodes;
	data["returned"] = int(result_nodes.size());
	data["matched"] = matched;
	data["truncated"] = truncated;
	data["scanned"] = int(nodes.size());
	return ToolResult::success(data);
#else
	return ToolResult::failure("unsupported", "editor.ui_query is only available in an editor build");
#endif
}

ToolResult tool_editor_ui_edit(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (!p_ctx.host->is_editor()) {
		return ToolResult::failure("unsupported", "editor.ui_edit is only available in the editor process");
	}
	const String action = String(p_ctx.args.get("action", "set_text")).strip_edges();
	const String target_text = String(p_ctx.args.get("target", "")).strip_edges();
	const String value = String(p_ctx.args.get("value", ""));
	if (action != "set_text" && action != "set_value" && action != "select" && action != "focus") {
		Dictionary data;
		Array supported;
		supported.push_back("set_text");
		supported.push_back("set_value");
		supported.push_back("select");
		supported.push_back("focus");
		data["supported"] = supported;
		return _invalid("unknown editor.ui_edit action", data);
	}
	if (target_text.is_empty()) {
		Dictionary data;
		data["param"] = "target";
		data["expected"] = "a node path, control name or unique visible label from editor.ui_query";
		return _invalid("editor.ui_edit needs a target", data);
	}
	UiTarget target = _find_control_target(target_text);
	if (target.node == nullptr || target.ambiguous) {
		return _target_failure(target, action);
	}
	Control *control = Object::cast_to<Control>(target.node);
	if (control == nullptr) {
		Dictionary data;
		data["target"] = target_text;
		data["type"] = target.node->get_class();
		return ToolResult::failure("unsupported", "the target is not a Control", data);
	}

	Dictionary data;
	data["action"] = action;
	data["target"] = String(control->get_path());
	data["type"] = control->get_class();
	if (p_ctx.dry_run) {
		data["dry_run"] = true;
		data["applied"] = false;
		return ToolResult::success(data);
	}

	if (action == "set_text") {
		if (LineEdit *line_edit = Object::cast_to<LineEdit>(control)) {
			line_edit->set_text(value);
			line_edit->emit_signal(SNAME("text_changed"), value);
			data["text"] = line_edit->get_text();
		} else if (TextEdit *text_edit = Object::cast_to<TextEdit>(control)) {
			text_edit->set_text(value);
			text_edit->emit_signal(SNAME("text_changed"));
			data["text"] = text_edit->get_text();
		} else {
			Dictionary error;
			error["target"] = target_text;
			error["type"] = control->get_class();
			error["supported"] = "LineEdit, TextEdit";
			return ToolResult::failure("unsupported", "set_text only accepts LineEdit or TextEdit", error);
		}
	} else if (action == "set_value") {
		// Numeric and boolean editor controls: spin sliders, sliders, check boxes
		// and toggle buttons. This is what the inspector and project settings are
		// mostly made of, so it is the difference between "can open a panel" and
		// "can use the panel".
		if (Range *range = Object::cast_to<Range>(control)) {
			if (!value.strip_edges().is_valid_float()) {
				Dictionary error;
				error["target"] = target_text;
				error["value"] = value;
				error["fix"] = "pass a number for a spin slider or slider";
				return _invalid("set_value needs a numeric value", error);
			}
			const double wanted = CLAMP(value.to_float(), range->get_min(), range->get_max());
			range->set_value(wanted);
			range->emit_signal(SNAME("value_changed"), wanted);
			data["value"] = range->get_value();
			data["min"] = range->get_min();
			data["max"] = range->get_max();
		} else if (BaseButton *button = Object::cast_to<BaseButton>(control)) {
			const String lower = value.strip_edges().to_lower();
			if (lower != "true" && lower != "false" && lower != "on" && lower != "off" &&
					lower != "1" && lower != "0") {
				Dictionary error;
				error["target"] = target_text;
				error["value"] = value;
				error["fix"] = "pass true/false for a toggle button";
				return _invalid("set_value needs a boolean for this control", error);
			}
			const bool wanted = lower == "true" || lower == "on" || lower == "1";
			if (!button->is_toggle_mode()) {
				Dictionary error;
				error["target"] = target_text;
				error["fix"] = "this button is not a toggle; use editor.ui_act press instead";
				return ToolResult::failure("unsupported", "set_value needs a toggle button", error);
			}
			button->set_pressed(wanted);
			button->emit_signal(SNAME("toggled"), wanted);
			data["pressed"] = button->is_pressed();
		} else {
			Dictionary error;
			error["target"] = target_text;
			error["type"] = control->get_class();
			error["supported"] = "Range, toggle BaseButton";
			return ToolResult::failure("unsupported", "set_value does not support this control type", error);
		}
	} else if (action == "select") {
		if (OptionButton *option = Object::cast_to<OptionButton>(control)) {
			const int index = _option_index(option, value);
			if (index < 0) {
				Dictionary error;
				error["target"] = target_text;
				error["value"] = value;
				error["fix"] = "use an item index or an exact item text from editor.ui_query";
				return ToolResult::failure("not_found", "no matching OptionButton item", error);
			}
			option->select(index);
			option->emit_signal(SNAME("item_selected"), index);
			data["selected"] = option->get_selected();
			data["selected_text"] = option->get_item_text(index);
		} else if (ItemList *item_list = Object::cast_to<ItemList>(control)) {
			const int index = _item_list_index(item_list, value);
			if (index < 0) {
				Dictionary error;
				error["target"] = target_text;
				error["value"] = value;
				error["fix"] = "use an item index or an exact item text from editor.ui_query";
				return ToolResult::failure("not_found", "no matching ItemList item", error);
			}
			item_list->select(index);
			item_list->emit_signal(SNAME("item_selected"), index);
			data["selected"] = index;
			data["selected_text"] = item_list->get_item_text(index);
		} else if (TabBar *tab_bar = Object::cast_to<TabBar>(control)) {
			int index = target.tab_index;
			if (index < 0) {
				index = _tab_index(tab_bar, value);
			}
			if (index < 0) {
				Dictionary error;
				error["target"] = target_text;
				error["value"] = value;
				error["fix"] = "use a tab index or an exact tab title from editor.ui_query";
				return ToolResult::failure("not_found", "no matching TabBar tab", error);
			}
			tab_bar->set_current_tab(index);
			data["current_tab"] = tab_bar->get_current_tab();
			data["selected_text"] = tab_bar->get_tab_title(index);
		} else if (Tree *tree = Object::cast_to<Tree>(control)) {
			// The scene tree and the file system are Trees: the row the user clicks
			// is not a node, so selection has to be resolved through the item text.
			const String wanted = value.strip_edges();
			TreeItem *found = _find_tree_item(tree->get_root(), wanted, 5000);
			if (found == nullptr && wanted.is_valid_int()) {
				found = _tree_item_at(tree, wanted.to_int());
			}
			if (found == nullptr) {
				Array visible;
				for (TreeItem *item = tree->get_root() != nullptr ? tree->get_root()->get_first_child() : nullptr;
						item != nullptr && visible.size() < 40; item = item->get_next()) {
					visible.push_back(item->get_text(0));
				}
				Dictionary error;
				error["target"] = target_text;
				error["value"] = value;
				error["visible_items"] = visible;
				error["fix"] = "pass an exact item text or its top-level index";
				return ToolResult::failure("not_found", "no matching Tree item", error);
			}
			tree->set_selected(found, 0);
			tree->scroll_to_item(found);
			tree->emit_signal(SNAME("item_selected"));
			// Picking a row in the scene tree has to mean "this node is now the
			// edited node". The row itself is only a TreeItem whose metadata holds a
			// NodePath relative to the edited scene root, so the selection is
			// resolved through that instead of trusting the signal alone.
			const Variant meta = found->get_metadata(0);
			if (meta.get_type() == Variant::NODE_PATH) {
				Node *scene_root = EditorInterface::get_singleton() != nullptr
						? EditorInterface::get_singleton()->get_edited_scene_root()
						: nullptr;
				const NodePath relative = meta;
				Node *node = scene_root != nullptr
						? (relative.is_empty() ? scene_root : scene_root->get_node_or_null(relative))
						: nullptr;
				if (node != nullptr) {
					EditorInterface::get_singleton()->edit_node(node);
					// edit_node drives the inspector; the scene tree and the rest of
					// the editor follow EditorSelection, so update it explicitly.
					EditorSelection *selection = EditorInterface::get_singleton()->get_selection();
					if (selection != nullptr) {
						selection->clear();
						selection->add_node(node);
					}
					data["edited_node"] = relative.is_empty() ? String(".") : String(relative);
				}
			}
			data["selected_text"] = found->get_text(0);
			data["selected_path"] = found->get_text(0);
		} else {
			Dictionary error;
			error["target"] = target_text;
			error["type"] = control->get_class();
			error["supported"] = "OptionButton, ItemList, TabBar";
			return ToolResult::failure("unsupported", "select does not support this control type", error);
		}
	} else {
		control->grab_focus();
		data["focused"] = control->has_focus();
	}
	data["applied"] = true;
	return ToolResult::success(data);
#else
	return ToolResult::failure("unsupported", "editor.ui_edit is only available in an editor build");
#endif
}

ToolResult tool_editor_ui_act(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (!p_ctx.host->is_editor()) {
		return ToolResult::failure("unsupported", "editor.ui_act is only available in the editor process");
	}
	const String action = String(p_ctx.args.get("action", "press")).strip_edges();
	const String target_text = String(p_ctx.args.get("target", "")).strip_edges();
	const String value = String(p_ctx.args.get("value", "")).strip_edges();
	if (action != "press" && action != "menu" && action != "menubar" && action != "dialog" &&
			action != "context" && action != "key" && action != "scroll") {
		Dictionary data;
		Array supported;
		supported.push_back("press");
		supported.push_back("menu");
		supported.push_back("menubar");
		supported.push_back("dialog");
		supported.push_back("context");
		supported.push_back("key");
		supported.push_back("scroll");
		data["supported"] = supported;
		return _invalid("unknown editor.ui_act action", data);
	}

	if (action == "key") {
		// Typed input: editor shortcuts are only reachable through real key events.
		// The value is a Godot key name, optionally with Ctrl/Shift/Alt/Meta prefixes.
		if (value.is_empty()) {
			Dictionary data;
			data["param"] = "value";
			data["expected"] = "Return, Escape, Delete, F5, A, Ctrl+S ...";
			return _invalid("editor.ui_act key needs a value", data);
		}
		bool ctrl = false;
		bool shift = false;
		bool alt = false;
		bool meta = false;
		Key keycode = Key::NONE;
		const PackedStringArray parts = value.split("+");
		for (int i = 0; i < parts.size(); i++) {
			const String part = parts[i].strip_edges();
			const String lower = part.to_lower();
			if (lower == "ctrl" || lower == "control") {
				ctrl = true;
				continue;
			}
			if (lower == "shift") {
				shift = true;
				continue;
			}
			if (lower == "alt") {
				alt = true;
				continue;
			}
			if (lower == "meta" || lower == "cmd" || lower == "command") {
				meta = true;
				continue;
			}
			keycode = find_keycode(part);
		}
		if (keycode == Key::NONE && parts.size() == 1 && parts[0].length() == 1) {
			keycode = (Key)parts[0].to_upper().unicode_at(0);
		}
		if (keycode == Key::NONE) {
			Dictionary data;
			data["value"] = value;
			data["fix"] = "use a Godot key name such as Return, Escape, Delete, F1 or a single character";
			return ToolResult::failure("not_found", "the key spec contains no key", data);
		}
		Control *focus = nullptr;
		if (!target_text.is_empty()) {
			UiTarget target = _find_control_target(target_text);
			if (target.node != nullptr && !target.ambiguous) {
				focus = Object::cast_to<Control>(target.node);
			}
		}
		Dictionary data;
		data["action"] = action;
		data["value"] = value;
		data["keycode"] = int64_t(keycode);
		if (focus != nullptr) {
			focus->grab_focus();
			data["target"] = String(focus->get_path());
		}
		if (p_ctx.dry_run) {
			data["dry_run"] = true;
			data["would_press"] = true;
			return ToolResult::success(data);
		}
		Viewport *viewport = focus != nullptr ? focus->get_viewport() : EditorNode::get_singleton()->get_tree()->get_root();
		// A popup menu is its own Window: Escape only reaches it through that window,
		// not through the editor's root viewport. Other keys must still go to the
		// focused control, otherwise a lingering visible menu silently swallows
		// Enter and typing into the composer appears dead.
		LocalVector<PopupMenu *> open_popups;
		_collect_visible_popups(open_popups);
		const bool popup_takes_key = keycode == Key::ESCAPE && !open_popups.is_empty();
		if (popup_takes_key) {
			viewport = open_popups[0];
		}
		Ref<InputEventKey> event;
		event.instantiate();
		event->set_keycode(keycode);
		event->set_physical_keycode(keycode);
		event->set_ctrl_pressed(ctrl);
		event->set_shift_pressed(shift);
		event->set_alt_pressed(alt);
		event->set_meta_pressed(meta);
		event->set_pressed(true);
		if (keycode > Key::NONE && keycode < (Key)128) {
			event->set_unicode((char32_t)keycode);
		}
		if (focus != nullptr && !popup_takes_key) {
			// A named target is an explicit instruction: deliver the key straight
			// to that control. Viewport input routing only reaches whatever holds
			// gui_focus, and the editor focus can sit elsewhere after a card click,
			// which is exactly how Enter used to vanish while the composer looked
			// focused.
			focus->grab_focus();
			focus->gui_input(event);
			event->set_pressed(false);
			focus->gui_input(event);
		} else {
			viewport->push_input(event);
			event->set_pressed(false);
			viewport->push_input(event);
		}
		// Popups consume Escape inside their own window input path, which
		// Viewport::push_input does not reach, so they are closed explicitly:
		// Escape has to keep meaning "close the open menu".
		if (keycode == Key::ESCAPE) {
			for (PopupMenu *popup : open_popups) {
				popup->hide();
			}
			data["closed_popups"] = int(open_popups.size());
		}
		data["applied"] = true;
		return ToolResult::success(data);
	}

	if (target_text.is_empty()) {
		Dictionary data;
		data["param"] = "target";
		data["expected"] = "a node path, control name or unique visible label from editor.ui_query";
		return _invalid("editor.ui_act needs a target", data);
	}

	if (action == "context") {
		// A real right click: the editor builds its context menu from the click
		// itself, so the menu that opens is exactly the one a user would see.
		UiTarget target = _find_control_target(target_text);
		if (target.node == nullptr || target.ambiguous) {
			return _target_failure(target, action);
		}
		Control *control = Object::cast_to<Control>(target.node);
		if (control == nullptr) {
			Dictionary data;
			data["target"] = target_text;
			data["type"] = target.node->get_class();
			return ToolResult::failure("unsupported", "context needs a Control target", data);
		}
		if (Tree *tree = Object::cast_to<Tree>(control)) {
			if (!value.is_empty()) {
				TreeItem *item = _find_tree_item(tree->get_root(), value, 5000);
				if (item == nullptr) {
					Dictionary error;
					error["value"] = value;
					error["fix"] = "pass an exact row text or its index from editor.ui_query";
					return ToolResult::failure("not_found", "no tree row matches the value", error);
				}
				tree->set_selected(item, 0);
			}
		} else if (ItemList *list = Object::cast_to<ItemList>(control)) {
			if (!value.is_empty()) {
				const int index = _item_list_index(list, value);
				if (index >= 0) {
					list->select(index);
				}
			}
		}
		Dictionary data;
		data["action"] = action;
		data["target"] = String(control->get_path());
		data["value"] = value;
		if (p_ctx.dry_run) {
			data["dry_run"] = true;
			data["would_right_click"] = true;
			return ToolResult::success(data);
		}
		LocalVector<PopupMenu *> before;
		_collect_visible_popups(before);
		const Point2 point = control->get_global_rect().get_center();
		Viewport *viewport = control->get_viewport();
		Ref<InputEventMouseButton> press;
		press.instantiate();
		press->set_button_index(MouseButton::RIGHT);
		press->set_pressed(true);
		press->set_position(point);
		press->set_global_position(point);
		viewport->push_input(press);
		Ref<InputEventMouseButton> release;
		release.instantiate();
		release->set_button_index(MouseButton::RIGHT);
		release->set_pressed(false);
		release->set_position(point);
		release->set_global_position(point);
		viewport->push_input(release);
		LocalVector<PopupMenu *> after;
		_collect_visible_popups(after);
		Array opened;
		for (PopupMenu *popup : after) {
			bool existed = false;
			for (PopupMenu *previous : before) {
				if (previous == popup) {
					existed = true;
					break;
				}
			}
			if (existed) {
				continue;
			}
			Dictionary entry;
			entry["path"] = String(popup->get_path());
			entry["item_count"] = popup->get_item_count();
			entry["items"] = _popup_items(popup);
			opened.push_back(entry);
		}
		data["menus"] = opened;
		data["applied"] = true;
		return ToolResult::success(data);
	}

	if (action == "scroll") {
		UiTarget target = _find_control_target(target_text);
		if (target.node == nullptr || target.ambiguous) {
			return _target_failure(target, action);
		}
		Control *control = Object::cast_to<Control>(target.node);
		ScrollContainer *container = Object::cast_to<ScrollContainer>(control);
		VScrollBar *scroll_bar = nullptr;
		if (container != nullptr) {
			scroll_bar = container->get_v_scroll_bar();
		} else if (ItemList *list = Object::cast_to<ItemList>(control)) {
			scroll_bar = list->get_v_scroll_bar();
		}
		if (scroll_bar == nullptr) {
			// A Tree has no scrollbar object to write to; scrolling it means bringing
			// the next row into view, which is what the wheel does for the user.
			Tree *tree = Object::cast_to<Tree>(control);
			if (tree != nullptr) {
				TreeItem *selected = tree->get_selected();
				TreeItem *next = selected != nullptr ? selected->get_next() : nullptr;
				if (next == nullptr && selected != nullptr) {
					next = selected->get_first_child();
				}
				if (next == nullptr && tree->get_root() != nullptr) {
					next = tree->get_root()->get_first_child();
				}
				if (next == nullptr) {
					Dictionary error;
					error["target"] = target_text;
					error["fix"] = "the tree has no rows to scroll through";
					return ToolResult::failure("precondition_failed", "the tree is empty", error);
				}
				Dictionary data;
				data["action"] = action;
				data["target"] = String(control->get_path());
				data["direction"] = value.is_empty() ? String("down") : value;
				if (p_ctx.dry_run) {
					data["dry_run"] = true;
					data["would_scroll_to"] = next->get_text(0);
					return ToolResult::success(data);
				}
				tree->scroll_to_item(next);
				data["scrolled_to"] = next->get_text(0);
				data["applied"] = true;
				return ToolResult::success(data);
			}
			Dictionary error;
			error["target"] = target_text;
			error["type"] = control != nullptr ? control->get_class() : String();
			error["supported"] = "ScrollContainer, ItemList";
			return ToolResult::failure("unsupported", "scroll does not support this control type", error);
		}
		const String direction = value.is_empty() ? String("down") : value.strip_edges().to_lower();
		double page = MAX(1.0, scroll_bar->get_page());
		double target_value = scroll_bar->get_value();
		if (direction == "up") {
			target_value -= page / 4.0;
		} else if (direction == "down") {
			target_value += page / 4.0;
		} else if (direction == "top") {
			target_value = 0.0;
		} else if (direction == "bottom") {
			target_value = scroll_bar->get_max() - page;
		} else if (direction.is_valid_float()) {
			target_value += direction.to_float();
		} else {
			Dictionary error;
			error["value"] = value;
			error["fix"] = "use up, down, top, bottom or a pixel delta";
			return _invalid("unknown scroll direction", error);
		}
		target_value = CLAMP(target_value, scroll_bar->get_min(), scroll_bar->get_max() - page);
		Dictionary data;
		data["action"] = action;
		data["target"] = String(control->get_path());
		data["direction"] = direction;
		data["before"] = scroll_bar->get_value();
		if (p_ctx.dry_run) {
			data["dry_run"] = true;
			data["would_set"] = target_value;
			return ToolResult::success(data);
		}
		scroll_bar->set_value(target_value);
		scroll_bar->emit_signal(SNAME("value_changed"), target_value);
		data["after"] = scroll_bar->get_value();
		data["applied"] = true;
		return ToolResult::success(data);
	}

	if (action == "press") {
		UiTarget target = _find_control_target(target_text);
		if (target.node == nullptr || target.ambiguous) {
			return _target_failure(target, action);
		}
		BaseButton *button = Object::cast_to<BaseButton>(target.node);
		if (button == nullptr) {
			Dictionary data;
			data["target"] = target_text;
			data["type"] = target.node->get_class();
			return ToolResult::failure("unsupported", "press only accepts a BaseButton", data);
		}
		if (button->is_disabled()) {
			Dictionary data;
			data["target"] = String(button->get_path());
			data["text"] = _label_for(button);
			return ToolResult::failure("precondition_failed", "the button is disabled", data);
		}
		Dictionary data;
		data["action"] = action;
		data["target"] = String(button->get_path());
		data["text"] = _label_for(button);
		if (p_ctx.dry_run) {
			data["dry_run"] = true;
			data["would_press"] = true;
			return ToolResult::success(data);
		}
		button->emit_signal(SNAME("pressed"));
		data["pressed"] = true;
		data["applied"] = true;
		return ToolResult::success(data);
	}

	if (action == "menu") {
		PopupMenu *popup = _popup_for_target(target_text);
		if (popup == nullptr) {
			// The editor's top menu bar is a MenuBar, not a MenuButton: its popups
			// are reachable only through the bar, and the item text says which one.
			UiTarget bar_target = _find_control_target(target_text);
			if (bar_target.node != nullptr && !bar_target.ambiguous) {
				if (MenuBar *menu_bar = Object::cast_to<MenuBar>(bar_target.node)) {
					popup = _popup_for_menu_item(menu_bar, value);
				}
			}
		}
		if (popup == nullptr) {
			Dictionary data;
			data["target"] = target_text;
			data["fix"] = "target a MenuButton or PopupMenu from editor.ui_query";
			return ToolResult::failure("not_found", "no PopupMenu matches the target", data);
		}
		const int index = _popup_index(popup, value);
		if (index < 0) {
			Dictionary data;
			data["target"] = target_text;
			data["value"] = value;
			data["fix"] = "use an item index or exact item text; set include_menu_items=true in editor.ui_query";
			return ToolResult::failure("not_found", "no matching PopupMenu item", data);
		}
		if (popup->is_item_disabled(index) || popup->is_item_separator(index)) {
			Dictionary data;
			data["target"] = target_text;
			data["index"] = index;
			data["text"] = popup->get_item_text(index);
			return ToolResult::failure("precondition_failed", "the menu item is disabled or a separator", data);
		}
		Dictionary data;
		data["action"] = action;
		data["target"] = String(popup->get_path());
		data["index"] = index;
		data["text"] = popup->get_item_text(index);
		data["id"] = popup->get_item_id(index);
		if (p_ctx.dry_run) {
			data["dry_run"] = true;
			data["would_activate"] = true;
			return ToolResult::success(data);
		}
		popup->activate_item(index);
		data["applied"] = true;
		return ToolResult::success(data);
	}

	if (action == "menubar") {
		// The title bar menu owns popups that are not tree nodes, so they cannot be
		// reached by path. The menu title ("场景", "项目", "编辑器") is the handle the
		// user actually clicks, and that is what the caller passes here.
		LocalVector<Control *> controls;
		_collect_all_controls(controls);
		PopupMenu *popup = nullptr;
		Array menus;
		for (Control *control : controls) {
			MenuBar *bar = Object::cast_to<MenuBar>(control);
			if (bar == nullptr) {
				continue;
			}
			for (int i = 0; i < bar->get_menu_count(); i++) {
				const String title = bar->get_menu_title(i);
				menus.push_back(title);
				if (popup == nullptr && title == target_text) {
					popup = bar->get_menu_popup(i);
				}
			}
		}
		if (popup == nullptr) {
			Dictionary data;
			data["target"] = target_text;
			data["menus"] = menus;
			data["fix"] = "pass one of the menu titles above as target";
			return ToolResult::failure("not_found", "no menu bar has that menu title", data);
		}
		const int index = _popup_index(popup, value);
		if (index < 0) {
			Dictionary data;
			data["target"] = target_text;
			data["value"] = value;
			data["items"] = _popup_items(popup);
			return ToolResult::failure("not_found", "no menu item with that text", data);
		}
		if (popup->is_item_disabled(index) || popup->is_item_separator(index)) {
			Dictionary data;
			data["target"] = target_text;
			data["index"] = index;
			data["text"] = popup->get_item_text(index);
			return ToolResult::failure("precondition_failed", "the menu item is disabled or a separator", data);
		}
		Dictionary data;
		data["action"] = action;
		data["target"] = target_text;
		data["index"] = index;
		data["text"] = popup->get_item_text(index);
		data["id"] = popup->get_item_id(index);
		if (p_ctx.dry_run) {
			data["dry_run"] = true;
			data["would_activate"] = true;
			return ToolResult::success(data);
		}
		popup->activate_item(index);
		data["applied"] = true;
		return ToolResult::success(data);
	}

	UiTarget target = _find_window_target(target_text);
	if (target.node == nullptr || target.ambiguous) {
		UiTarget control_target = _find_control_target(target_text);
		if (!target.ambiguous && control_target.node != nullptr && control_target.matches == 1) {
			Dictionary data;
			data["target"] = target_text;
			data["type"] = control_target.node->get_class();
			return ToolResult::failure("unsupported", "dialog requires an AcceptDialog window, not a Control", data);
		}
		return _target_failure(target, action);
	}
	AcceptDialog *dialog = Object::cast_to<AcceptDialog>(target.node);
	if (dialog == nullptr) {
		Dictionary data;
		data["target"] = target_text;
		data["type"] = target.node->get_class();
		return ToolResult::failure("unsupported", "dialog only accepts AcceptDialog or ConfirmationDialog", data);
	}
	const String choice = value.is_empty() ? "accept" : value.to_lower();
	if (choice != "accept" && choice != "ok" && choice != "cancel") {
		Dictionary data;
		data["value"] = value;
		Array supported;
		supported.push_back("accept");
		supported.push_back("cancel");
		data["supported"] = supported;
		return _invalid("unknown dialog choice", data);
	}
	Button *button = nullptr;
	if (choice == "cancel") {
		ConfirmationDialog *confirmation = Object::cast_to<ConfirmationDialog>(dialog);
		button = confirmation != nullptr ? confirmation->get_cancel_button() : nullptr;
	} else {
		if (Object::cast_to<FileDialog>(dialog) != nullptr) {
			Dictionary data;
			data["target"] = target_text;
			data["fix"] = "file dialogs are not accepted by this high-level tool; cancel it or use the dedicated file operation tools";
			return ToolResult::failure("unsupported", "accepting a FileDialog is blocked", data);
		}
		button = dialog->get_ok_button();
	}
	if (button == nullptr && choice != "cancel") {
		Dictionary data;
		data["target"] = target_text;
		data["choice"] = choice;
		return ToolResult::failure("precondition_failed", "the dialog has no such button", data);
	}
	Dictionary data;
	data["action"] = action;
	data["target"] = String(dialog->get_path());
	data["title"] = dialog->get_title();
	data["choice"] = choice;
	data["button"] = button != nullptr ? button->get_text() : String();
	if (p_ctx.dry_run) {
		data["dry_run"] = true;
		data["would_press"] = true;
		return ToolResult::success(data);
	}
	if (button != nullptr) {
		button->emit_signal(SNAME("pressed"));
	} else {
		dialog->hide();
		dialog->emit_signal(SNAME("canceled"));
	}
	data["applied"] = true;
	data["visible_after"] = dialog->is_visible();
	return ToolResult::success(data);
#else
	return ToolResult::failure("unsupported", "editor.ui_act is only available in an editor build");
#endif
}

} // namespace agent

