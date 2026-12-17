#include "ui/dock/agent_dock.h"
#include "ui/shared/ui_names.h"
#include "ui/shared/ui_detail.h"
#include "ui/shared/ui_theme_variants.h"
#include "ui/shared/ui_tokens.h"
#include "ui/widgets/agent_composer_input.h"
#include "ui/widgets/agent_dock_resize_handle.h"
#include "ui/widgets/agent_atmosphere_control.h"

#ifdef TOOLS_ENABLED

#include "agent_host.h"
#include "llm/message_content_util.h"
#include "core/agent_prompt.h"
#include "llm/llm_providers.h"
#include "visual/execution_presentation.h"
#include "visual/preview_service.h"

#include "core/io/json.h"
#include "core/io/http_client.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/io/resource.h"
#include "core/io/resource_loader.h"
#include "core/input/input_event.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/string/translation_server.h"
#include "core/config/project_settings.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/message_queue.h"
#include "core/object/script_language.h"
#include "core/templates/hash_set.h"
#include "editor/docks/filesystem_dock.h"
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/export/editor_export.h"
#include "editor/gui/editor_bottom_panel.h"
#include "editor/inspector/editor_inspector.h"
#include "editor/inspector/editor_property_name_processor.h"
#include "editor/inspector/editor_resource_picker.h"
#include "editor/script/script_editor_base.h"
#include "editor/script/script_editor_plugin.h"
#include "editor/settings/editor_settings.h"
#include "editor/themes/editor_atmosphere.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/center_container.h"
#include "scene/gui/check_box.h"
#include "scene/gui/check_button.h"
#include "scene/gui/color_rect.h"
#include "scene/gui/dialogs.h"
#include "scene/gui/grid_container.h"
#include "scene/gui/item_list.h"
#include "scene/gui/label.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/margin_container.h"
#include "scene/gui/menu_button.h"
#include "scene/gui/option_button.h"
#include "scene/gui/panel.h"
#include "scene/gui/panel_container.h"
#include "scene/gui/popup.h"
#include "scene/gui/progress_bar.h"
#include "scene/gui/rich_text_label.h"
#include "scene/gui/scroll_container.h"
#include "scene/gui/separator.h"
#include "scene/gui/spin_box.h"
#include "scene/gui/split_container.h"
#include "scene/gui/tab_container.h"
#include "scene/gui/text_edit.h"
#include "scene/gui/texture_button.h"
#include "scene/gui/texture_rect.h"
#include "scene/resources/image_texture.h"
#include "scene/gui/tree.h"
#include "scene/main/window.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/http_request.h"
#include "scene/main/canvas_layer.h"
#include "scene/resources/animation.h"
#include "scene/resources/gradient.h"
#include "scene/resources/gradient_texture.h"
#include "scene/resources/image_texture.h"
#include "scene/resources/style_box_flat.h"
#include "scene/resources/theme.h"
#include "servers/audio/audio_server.h"
#include "servers/display/display_server.h"


namespace agent {

using namespace ui_names;
using namespace ui_tokens;
using namespace ui_detail;


Array AgentDock::_chat_model_catalog(const Dictionary &p_described) const {
	Array out;
	Array seen;
	auto add_model = [&](const String &p_model) {
		const String model = p_model.strip_edges();
		if (model.is_empty() || seen.has(model)) {
			return;
		}
		seen.push_back(model);
		out.push_back(model);
	};
	const String provider_id = String(p_described.get("provider", "")).strip_edges();
	const LlmProviderInfo *provider = find_llm_provider(provider_id);
	if (provider != nullptr) {
		for (int i = 0; i < provider->models.size(); i++) {
			add_model(provider->models[i]);
		}
		add_model(provider->default_model);
	}
	if (provider_model_lists.has(provider_id) && provider_model_lists[provider_id].get_type() == Variant::ARRAY) {
		const Array saved = provider_model_lists[provider_id];
		for (int i = 0; i < saved.size(); i++) {
			add_model(String(saved[i]));
		}
	}
	if (provider_fetched_models.has(provider_id) && provider_fetched_models[provider_id].get_type() == Variant::ARRAY) {
		const Array fetched = provider_fetched_models[provider_id];
		for (int i = 0; i < fetched.size(); i++) {
			add_model(String(fetched[i]));
		}
	}
	add_model(String(p_described.get("model", "")));
	return out;
}

void AgentDock::_populate_chat_model_list(const String &p_filter) {
	if (chat_model_list == nullptr || chat_model_status == nullptr) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	chat_model_list->clear();
	const Dictionary described = host->llm_describe();
	const Dictionary state = host->llm_state_chat(host->chat_active_id());
	const String current = String(state.get("model", described.get("model", ""))).strip_edges();
	const String provider = String(state.get("provider", described.get("provider", ""))).strip_edges();
	const String filter = p_filter.strip_edges().to_lower();
	int selected_index = -1;
	// G-DSH2: dsh's ModelDirectory is cross-provider: it renders every route's
	// models in one list, each entry carrying its provider. Doing the same here
	// makes one click a complete {provider, model} choice.
	const Dictionary providers_info = host->llm_providers();
	Array provider_groups = providers_info.get("groups", Array());
	int group_count = 0;
	Array counted_routes;
	if (!provider_groups.is_empty()) {
		for (int g = 0; g < provider_groups.size(); g++) {
			if (provider_groups[g].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary group = provider_groups[g];
			const String route = String(group.get("route", "")).strip_edges();
			if (route.is_empty()) {
				continue;
			}
			const Array models = group.get("models", Array());
			for (int i = 0; i < models.size(); i++) {
				if (models[i].get_type() != Variant::STRING) {
					continue;
				}
				const String model = String(models[i]).strip_edges();
				if (model.is_empty() || (!filter.is_empty() && !model.to_lower().contains(filter))) {
					continue;
				}
				// Only providers that actually contribute a visible model count,
				// so an empty migrated profile does not inflate the header.
				if (!counted_routes.has(route)) {
					counted_routes.push_back(route);
					group_count++;
				}
				Dictionary meta;
				meta["provider"] = route;
				meta["model"] = model;
				const int index = chat_model_list->add_item(model);
				chat_model_list->set_item_tooltip(index, vformat("%s | %s", String(group.get("display_name", route)), model));
				chat_model_list->set_item_metadata(index, meta);
				if (model == current && route == provider) {
					selected_index = index;
				}
			}
		}
	} else {
		// No saved profiles yet (first run before migration): fall back to the
		// single active provider's catalog so the picker never comes up empty.
		Array models = _chat_model_catalog(described);
		if (!current.is_empty() && !models.has(current)) {
			models.push_back(current);
		}
		for (int i = 0; i < models.size(); i++) {
			const String model = String(models[i]);
			if (!filter.is_empty() && !model.to_lower().contains(filter)) {
				continue;
			}
			Dictionary meta;
			meta["provider"] = provider;
			meta["model"] = model;
			const int index = chat_model_list->add_item(model);
			chat_model_list->set_item_tooltip(index, model);
			chat_model_list->set_item_metadata(index, meta);
			if (model == current) {
				selected_index = index;
			}
		}
	}
	if (selected_index >= 0) {
		chat_model_list->select(selected_index);
		chat_model_list->ensure_current_is_visible();
	}
	if (chat_model_list->get_item_count() == 0) {
		chat_model_status->set_text(filter.is_empty()
				? TTR("This provider has no model catalog yet; open Manage Models... to fetch or enter one.")
				: TTR("No matching models."));
	} else if (filter.is_empty()) {
		chat_model_status->set_text(group_count > 1
				? vformat(TTR("%d models across %d providers"), chat_model_list->get_item_count(), group_count)
				: vformat("%s | %s", _provider_display_label(provider), vformat(TTR("%d models"), chat_model_list->get_item_count())));
	} else {
		chat_model_status->set_text(vformat(TTR("%d matching models"), chat_model_list->get_item_count()));
	}
	// G-DSH: the composer menu shows the conversation's own effort first and
	// only falls back to the saved global default for chats that never picked.
	EditorSettings *settings = EditorSettings::get_singleton();
	String effort = settings != nullptr && settings->has_setting("agent/llm/reasoning_effort")
			? String(settings->get_setting("agent/llm/reasoning_effort"))
			: String("auto");
	AgentHost *effort_host = AgentHost::get_singleton();
	if (effort_host != nullptr) {
		const Dictionary chat_state = effort_host->llm_state_chat(effort_host->chat_active_id());
		const String chat_effort = String(chat_state.get("reasoning_effort", String())).strip_edges();
		if (!chat_effort.is_empty()) {
			effort = chat_effort;
		}
	}
	if (chat_reasoning_select != nullptr) {
		for (int i = 0; i < chat_reasoning_select->get_item_count(); i++) {
			if (String(chat_reasoning_select->get_item_metadata(i)) == effort) {
				chat_reasoning_select->select(i);
				break;
			}
		}
	}
	_rebuild_chat_model_menu();
	_rebuild_chat_model_effort_menu();
}

void AgentDock::_rebuild_chat_model_menu() {
	if (chat_model_group_list == nullptr || chat_model_list == nullptr) {
		return;
	}
	while (chat_model_group_list->get_child_count() > 0) {
		Node *child = chat_model_group_list->get_child(0);
		chat_model_group_list->remove_child(child);
		child->queue_free();
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary described = host->llm_describe();
	const Dictionary state = host->llm_state_chat(host->chat_active_id());
	const String current = String(state.get("model", described.get("model", ""))).strip_edges();
	const String provider = String(state.get("provider", described.get("provider", ""))).strip_edges();

	Dictionary route_meta;
	const Array routes = host->llm_providers().get("routes", Array());
	for (int i = 0; i < routes.size(); i++) {
		if (routes[i].get_type() == Variant::DICTIONARY) {
			const Dictionary route = routes[i];
			route_meta[String(route.get("route", ""))] = route;
		}
	}

	String last_provider = String();
	for (int i = 0; i < chat_model_list->get_item_count(); i++) {
		const Variant meta = chat_model_list->get_item_metadata(i);
		String item_provider = provider;
		String model = String(meta);
		if (meta.get_type() == Variant::DICTIONARY) {
			const Dictionary dict = meta;
			item_provider = String(dict.get("provider", provider)).strip_edges();
			model = String(dict.get("model", "")).strip_edges();
		}
		if (i == 0 || item_provider != last_provider) {
			MarginContainer *group_head = memnew(MarginContainer);
			group_head->set_custom_minimum_size(Size2(0, 26));
			group_head->add_theme_constant_override("margin_left", 8);
			group_head->add_theme_constant_override("margin_right", 8);
			group_head->add_theme_constant_override("margin_top", 5);
			chat_model_group_list->add_child(group_head);

			Label *group_title = memnew(Label);
			group_title->set_name("ChatModelGroupTitle" + itos(i));
			group_title->set_text(_provider_display_label(item_provider).to_upper());
			group_title->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
			group_title->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
			group_head->add_child(group_title);

			// dsh blocks a conversation whose route is not routable instead of
			// letting the picker pretend the entry works.
			const Dictionary route = route_meta.get(item_provider, Dictionary());
			if (!route.is_empty() && !bool(route.get("routable", true))) {
				Label *blocked = memnew(Label);
				blocked->set_name("ChatModelGroupBlocked" + itos(i));
				blocked->set_text(String(route.get("reason", TTR("This provider is not routable."))));
				blocked->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
				blocked->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
				blocked->add_theme_color_override("font_color", kWarnAmberLight);
				chat_model_group_list->add_child(blocked);
			}
			last_provider = item_provider;
		}
		Button *row = _make_agent_menu_model_row(model, model == current && (!last_provider.is_empty() ? last_provider == provider : true));
		row->set_name("ChatModelMenuItem" + itos(i));
		row->connect("pressed", callable_mp(this, &AgentDock::_on_chat_model_selected).bind(i));
		chat_model_group_list->add_child(row);
	}
	if (chat_model_list->get_item_count() == 0) {
		Label *empty = memnew(Label);
		empty->set_text(TTR("No models to show"));
		empty->set_custom_minimum_size(Size2(0, 48));
		empty->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
		empty->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
		empty->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
		chat_model_group_list->add_child(empty);
	}

	if (chat_model_menu_model_value != nullptr) {
		chat_model_menu_model_value->set_text(current.is_empty() ? TTR("Select model") : current);
	}
}

void AgentDock::_load_model_reasoning_metadata() {
	if (model_reasoning_catalog_loaded) {
		return;
	}
	model_reasoning_catalog_loaded = true;
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings != nullptr && settings->has_setting("agent/llm/model_reasoning")) {
		const Variant configured = settings->get_setting("agent/llm/model_reasoning");
		if (configured.get_type() == Variant::DICTIONARY) {
			const Dictionary entries = configured;
			for (const KeyValue<Variant, Variant> &entry : entries) {
				if (entry.value.get_type() != Variant::DICTIONARY) {
					continue;
				}
				model_reasoning_catalog[String(entry.key)] = entry.value;
			}
		}
	}
	// Optional import from a DeepSeek Harness install: its per-provider
	// catalogs carry the exact reasoningEfforts/defaultReasoningEffort the
	// upstream exposes, which /v1/models does not return. Missing installs
	// simply fall back to the generic levels below.
	String home = OS::get_singleton() != nullptr ? OS::get_singleton()->get_environment("USERPROFILE").strip_edges() : String();
	if (home.is_empty() && OS::get_singleton() != nullptr) {
		home = OS::get_singleton()->get_environment("HOME").strip_edges();
	}
	if (home.is_empty()) {
		return;
	}
	const String catalog_dir = home.path_join(".dsh").path_join("storages");
	Ref<DirAccess> dir = DirAccess::open(catalog_dir);
	if (dir.is_null()) {
		return;
	}
	for (const String &file : dir->get_files()) {
		if (!file.ends_with("-catalog.json")) {
			continue;
		}
		const String text = FileAccess::get_file_as_string(catalog_dir.path_join(file));
		if (text.is_empty()) {
			continue;
		}
		const Variant parsed = JSON::parse_string(text);
		if (parsed.get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Array models = Dictionary(parsed).get("models", Array());
		for (int i = 0; i < models.size(); i++) {
			if (models[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary model = models[i];
			const String id = String(model.get("id", "")).strip_edges();
			if (id.is_empty() || model_reasoning_catalog.has(id)) {
				continue;
			}
			Dictionary entry;
			entry["efforts"] = model.get("reasoningEfforts", Array());
			entry["default"] = String(model.get("defaultReasoningEffort", String())).strip_edges();
			model_reasoning_catalog[id] = entry;
		}
	}
}

Dictionary AgentDock::_reasoning_metadata_for_model(const String &p_model, const String &p_provider) const {
	const String model = p_model.strip_edges();
	const String bare = model.get_slice("/", model.get_slice_count("/") - 1);
	const String provider = p_provider.strip_edges();
	if (!provider.is_empty() && model_reasoning_catalog.has(provider + String::utf8("/") + bare)) {
		return model_reasoning_catalog[provider + String::utf8("/") + bare];
	}
	if (model_reasoning_catalog.has(bare)) {
		return model_reasoning_catalog[bare];
	}
	if (model_reasoning_catalog.has(model)) {
		return model_reasoning_catalog[model];
	}
	if (model_reasoning_catalog.has(String("*"))) {
		return model_reasoning_catalog[String("*")];
	}
	if (bare.to_lower().contains("mock")) {
		// Test doubles answer verbatim and have no reasoning channel; dsh also
		// hides the effort seat for models whose catalog advertises none.
		Dictionary empty;
		empty["efforts"] = Array();
		empty["default"] = String();
		return empty;
	}
	Dictionary generic;
	generic["efforts"] = Array({ "low", "medium", "high" });
	generic["default"] = String();
	return generic;
}

void AgentDock::_sync_chat_reasoning_for_model(const String &p_model, const String &p_effort, const String &p_provider) {
	if (chat_reasoning_select == nullptr) {
		return;
	}
	_load_model_reasoning_metadata();
	const Dictionary meta = _reasoning_metadata_for_model(p_model, p_provider);
	Array efforts = meta.get("efforts", Array());
	const String provider_default = String(meta.get("default", String())).strip_edges();
	const String signature = p_provider + String::utf8("|") + p_model + String::utf8("|") + JSON::stringify(efforts) + String::utf8("|") + provider_default;
	const bool rebuild = signature != chat_reasoning_signature;
	const bool has_efforts = efforts.size() > 0;
	if (rebuild) {
		chat_reasoning_select->clear();
		if (has_efforts && provider_default.is_empty()) {
			chat_reasoning_select->add_item(TTR("Default"), 0);
			chat_reasoning_select->set_item_metadata(0, "auto");
		}
		for (int i = 0; has_efforts && i < efforts.size(); i++) {
			const String effort = String(efforts[i]).strip_edges();
			if (effort.is_empty()) {
				continue;
			}
			const int index = chat_reasoning_select->get_item_count();
			chat_reasoning_select->add_item(_reasoning_label(effort), index);
			chat_reasoning_select->set_item_metadata(index, effort);
		}
		chat_reasoning_signature = signature;
	}
	if (chat_model_menu_effort_row != nullptr) {
		chat_model_menu_effort_row->set_visible(has_efforts);
	}
	if (!has_efforts) {
		chat_reasoning_select->select(-1);
		return;
	}
	EditorSettings *settings = EditorSettings::get_singleton();
	String stored = p_effort.strip_edges();
	if (stored.is_empty() || stored == "auto") {
		stored = settings != nullptr && settings->has_setting("agent/llm/reasoning_effort")
				? String(settings->get_setting("agent/llm/reasoning_effort")).strip_edges()
				: String();
	}
	int selected = 0;
	bool matched_stored = false;
	for (int i = 0; i < chat_reasoning_select->get_item_count(); i++) {
		if (!stored.is_empty() && String(chat_reasoning_select->get_item_metadata(i)) == stored) {
			selected = i;
			matched_stored = true;
			break;
		}
	}
	if (!matched_stored) {
		const String fallback = provider_default.is_empty() ? String("auto") : provider_default;
		for (int i = 0; i < chat_reasoning_select->get_item_count(); i++) {
			if (String(chat_reasoning_select->get_item_metadata(i)) == fallback) {
				selected = i;
				break;
			}
		}
	}
	chat_reasoning_select->select(selected);
	if (chat_model_menu_effort_value != nullptr) {
		chat_model_menu_effort_value->set_text(_reasoning_label(String(chat_reasoning_select->get_item_metadata(selected))));
	}
	if (rebuild) {
		_rebuild_chat_model_effort_menu();
	}
}

void AgentDock::_rebuild_chat_model_effort_menu() {
	if (chat_model_effort_list == nullptr || chat_reasoning_select == nullptr) {
		return;
	}
	while (chat_model_effort_list->get_child_count() > 0) {
		Node *child = chat_model_effort_list->get_child(0);
		chat_model_effort_list->remove_child(child);
		child->queue_free();
	}
	const String current = chat_reasoning_select->get_item_count() > 0
			? String(chat_reasoning_select->get_item_metadata(MAX(0, chat_reasoning_select->get_selected()))).strip_edges()
			: String();
	for (int i = 0; i < chat_reasoning_select->get_item_count(); i++) {
		const String effort = String(chat_reasoning_select->get_item_metadata(i)).strip_edges();
		const bool selected = effort == current;
		Button *row = _make_agent_menu_button(Size2(0, kListRowMinHeight),
				selected ? kWashA04 : kTransparent,
				kWashA065, kWashA10);
		row->set_name("ChatEffortMenuItem" + itos(i));
		HBoxContainer *line = _make_agent_menu_row_line(row);

		Label *option_title = memnew(Label);
		option_title->set_text(_reasoning_label(effort));
		option_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		option_title->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
		option_title->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		option_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 14));
		line->add_child(option_title);

		Label *check = memnew(Label);
		check->set_text(selected ? String::utf8("✓") : String());
		check->set_custom_minimum_size(Size2(16, 0));
		check->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
		check->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
		check->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		check->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
		check->add_theme_color_override("font_color", kInfoBlueSoft);
		line->add_child(check);

		row->connect("pressed", callable_mp(this, &AgentDock::_on_chat_reasoning_selected).bind(i));
		chat_model_effort_list->add_child(row);
	}
	if (chat_model_menu_effort_value != nullptr) {
		chat_model_menu_effort_value->set_text(_reasoning_label(current));
	}
}

void AgentDock::_open_chat_model_popup() {
	if (chat_model_popup == nullptr || chat_model_button == nullptr) {
		return;
	}
	if (provider_model_lists.is_empty()) {
		provider_model_lists = _load_provider_model_lists();
	}
	if (chat_model_search != nullptr) {
		chat_model_search->set_text(String());
	}
	_populate_chat_model_list(String());
	_set_chat_model_menu_pane(0);
	chat_model_popup->set_visible(true);
	chat_model_popup->move_to_front();
	_place_chat_model_popup();
	callable_mp(this, &AgentDock::_place_chat_model_popup).call_deferred();
}

void AgentDock::_set_chat_model_menu_pane(int p_pane) {
	if (chat_model_menu_root == nullptr || chat_model_menu_models == nullptr || chat_model_menu_efforts == nullptr) {
		return;
	}
	chat_model_menu_root->set_visible(p_pane == 0);
	chat_model_menu_models->set_visible(p_pane == 1);
	chat_model_menu_efforts->set_visible(p_pane == 2);
	if (p_pane == 1 && chat_model_search != nullptr) {
		chat_model_search->grab_focus();
	}
	callable_mp(this, &AgentDock::_place_chat_model_popup).call_deferred();
}

void AgentDock::_place_chat_model_popup() {
	if (chat_model_popup == nullptr || chat_model_button == nullptr) {
		return;
	}
	const Rect2 viewport_rect = get_viewport_rect();
	// DSH sizes the menu at min(240px, 100vw-32px) with a 360px ceiling. Godot's
	// editor font and the gateway's `route/model` ids both run wider than the
	// browser's plain model names, so the card is laid out at 320px and still
	// keeps DSH's 8px gap above the trigger.
	int width = 320;
	int height = 136;
	if (chat_model_menu_models != nullptr && chat_model_menu_models->is_visible()) {
		height = 344;
	} else if (chat_model_menu_efforts != nullptr && chat_model_menu_efforts->is_visible()) {
		height = 268;
	}
	height = MIN(height, MAX(120, int(viewport_rect.size.y) - 24));
	const Vector2 button_pos = chat_model_button->get_global_transform().get_origin();
	const Size2 button_size = chat_model_button->get_size();
	Vector2 popup_pos(button_pos.x + button_size.x - width, button_pos.y - height - 8);
		const Rect2 dock_rect = get_global_rect();
		float min_x = 8.0f;
		float max_x = MAX(min_x, viewport_rect.size.x - width - 8.0f);
		if (dock_rect.size.x >= width + 16) {
			min_x = dock_rect.position.x + 8.0f;
			max_x = dock_rect.position.x + dock_rect.size.x - width - 8.0f;
		}
		popup_pos.x = CLAMP(popup_pos.x, min_x, max_x);
	if (popup_pos.y < 8) {
		popup_pos.y = button_pos.y + button_size.y + 8;
	}
	chat_model_popup->set_position(popup_pos);
	chat_model_popup->set_size(Size2(width, height));
}

void AgentDock::_refresh_chat_plan_chip() {
	if (chat_plan_chip == nullptr) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	const bool active = host != nullptr && bool(host->llm_plan_state(host->chat_active_id()).get("active", false));
	chat_plan_chip->set_visible(active);
	chat_plan_chip->set_text(active ? String::utf8("Plan  ✕") : String("Plan"));
}

void AgentDock::_on_chat_plan_chip_pressed() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_set_chat_plan_mode(host->chat_active_id(), false);
	if (!bool(out.get("ok", false)) && chat_status != nullptr) {
		chat_status->set_text(vformat(TTR("Could not exit plan mode: %s"), _error_message_label(String(out.get("message", "")))));
		return;
	}
	_refresh_chat_plan_chip();
	if (chat_status != nullptr) {
		chat_status->set_text(TTR("Plan mode off. The next message executes."));
	}
}

void AgentDock::_refresh_chat_jobs(AgentHost *p_host) {
	if (chat_jobs_button == nullptr || p_host == nullptr) {
		return;
	}
	const Array items = p_host->llm_subagents(p_host->chat_active_id());
	chat_jobs_items.clear();
	for (int i = 0; i < items.size(); i++) {
		if (items[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = items[i];
		const String status = String(item.get("status", ""));
		// dsh counts running and stopping as live; local subagents settle
		// straight to a terminal status, so 'running' is the live set.
		if (status != "running") {
			continue;
		}
		Dictionary entry = item.duplicate(true);
		entry["group"] = "running";
		chat_jobs_items.push_back(entry);
	}
	const int running = chat_jobs_items.size();
	// dsh ui-schedule reads a durable catalog in the header; the local durable
	// catalog is the team dispatch queue, so it rides the same panel instead of
	// inventing a scheduler the editor cannot honour while closed.
	const Dictionary roster = p_host->llm_team_roster(p_host->chat_active_id());
	const Array queue = roster.get("queue", Array());
	for (int i = 0; i < queue.size(); i++) {
		if (queue[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		Dictionary entry = Dictionary(queue[i]).duplicate(true);
		entry["group"] = "queued";
		if (!entry.has("status") || String(entry.get("status", "")).is_empty()) {
			entry["status"] = "queued";
		}
		// The chip reports the real backlog; the popup still lists the first
		// rows only, otherwise a long queue would grow past the screen.
		chat_jobs_items.push_back(entry);
	}
	const int queued = chat_jobs_items.size() - running;
	chat_jobs_button->set_visible(!chat_jobs_items.is_empty());
	if (!chat_jobs_items.is_empty()) {
		if (running > 0 && queued > 0) {
			chat_jobs_button->set_text(vformat(TTR("%d running, %d queued"), running, queued));
		} else if (running > 0) {
			chat_jobs_button->set_text(vformat(TTR("%d running"), running));
		} else {
			chat_jobs_button->set_text(vformat(TTR("%d queued"), queued));
		}
	} else if (chat_jobs_popup != nullptr) {
		chat_jobs_popup->hide();
	}
	_rebuild_chat_jobs_rows();
}

void AgentDock::_rebuild_chat_jobs_rows() {
	if (chat_jobs_rows == nullptr) {
		return;
	}
	// Polled once per refresh tick: skip the rebuild when neither the backlog
	// nor the locale changed.
	const String rows_sig = JSON::stringify(chat_jobs_items) + "|" + String(TranslationServer::get_singleton()->get_locale());
	if (String(chat_jobs_rows->get_meta("jobs_rows_sig", String())) == rows_sig &&
			(chat_jobs_rows->get_child_count() > 0 || chat_jobs_items.is_empty())) {
		return;
	}
	chat_jobs_rows->set_meta("jobs_rows_sig", rows_sig);
	while (chat_jobs_rows->get_child_count() > 0) {
		Node *child = chat_jobs_rows->get_child(0);
		chat_jobs_rows->remove_child(child);
		child->queue_free();
	}
	// The chip carries the true backlog; the popup keeps a readable height.
	const int shown_limit = 12;
	for (int i = 0; i < MIN(chat_jobs_items.size(), shown_limit); i++) {
		const Dictionary item = chat_jobs_items[i];
		const String group = String(item.get("group", "running"));
		const String previous_group = i == 0 ? String() : String(Dictionary(chat_jobs_items[i - 1]).get("group", "running"));
		if (group != previous_group) {
			Label *divider = memnew(Label);
			divider->set_name(vformat("ChatJobsGroup%d", i));
			divider->set_text(group == "queued" ? TTR("Queued") : TTR("Running"));
			divider->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
			chat_jobs_rows->add_child(divider);
		}
		HBoxContainer *line = memnew(HBoxContainer);
		line->set_name(vformat("ChatJobRow%d", i));
		line->add_theme_constant_override("separation", 7);
		chat_jobs_rows->add_child(line);

		Label *dot = memnew(Label);
		dot->set_text(String::utf8("●"));
		dot->set_custom_minimum_size(Size2(10, 0));
		dot->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
		dot->add_theme_color_override("font_color",
				String(item.get("group", "running")) == "queued"
						? kInfoBlue
						: Color(0.42f, 0.86f, 0.62f));
		dot->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		line->add_child(dot);

		Label *label = memnew(Label);
		const String child_id = String(item.get("child_id", ""));
		label->set_text(vformat(TTR("Member %d"), i + 1));
		label->set_tooltip_text(child_id);
		label->set_custom_minimum_size(Size2(72, 0));
		label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 13));
		label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		line->add_child(label);

		Label *status = memnew(Label);
		status->set_text(_status_label(String(item.get("status", ""))));
		status->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
		status->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		line->add_child(status);

		Label *progress = memnew(Label);
		if (String(item.get("group", "running")) == "queued") {
			progress->set_text(String(item.get("task", String(item.get("key", "")))).strip_edges().replace("\n", " "));
			progress->set_tooltip_text(progress->get_text());
		} else {
			progress->set_text(vformat(TTR("%d/%d steps"), int(item.get("steps", 0)), int(item.get("max_steps", 0))));
		}
		progress->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		progress->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
		progress->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
		progress->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		line->add_child(progress);
	}
	if (chat_jobs_items.size() > shown_limit) {
		Label *more = memnew(Label);
		more->set_name(kChatJobsMore);
		more->set_text(vformat(TTR("+%d more"), chat_jobs_items.size() - shown_limit));
		more->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
		more->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		chat_jobs_rows->add_child(more);
	}
}

void AgentDock::_toggle_chat_jobs_popup() {
	if (chat_jobs_popup == nullptr) {
		return;
	}
	if (chat_jobs_popup->is_visible()) {
		chat_jobs_popup->hide();
		return;
	}
	_rebuild_chat_jobs_rows();
	chat_jobs_popup->set_visible(true);
	chat_jobs_popup->move_to_front();
	_place_chat_jobs_popup();
	callable_mp(this, &AgentDock::_place_chat_jobs_popup).call_deferred();
}

void AgentDock::_place_chat_jobs_popup() {
	if (chat_jobs_popup == nullptr || chat_jobs_button == nullptr) {
		return;
	}
	const Rect2 viewport_rect = get_viewport_rect();
	const int rows = MAX(1, MIN(chat_jobs_items.size(), 12));
	int width = 300;
	int height = 30 + rows * 24 + 14;
	height = MIN(height, MAX(90, int(viewport_rect.size.y) - 24));
	const Vector2 button_pos = chat_jobs_button->get_global_transform().get_origin();
	const Size2 button_size = chat_jobs_button->get_size();
	Vector2 popup_pos(button_pos.x + button_size.x - width, button_pos.y + button_size.y + 6);
	popup_pos.x = CLAMP(popup_pos.x, 8.0f, MAX(8.0f, viewport_rect.size.x - width - 8));
	// The chip sits in the composer toolbar at the bottom of the dock, so a panel
	// that always opens downward would be cut off by the window edge. Flip above
	// the chip when the space below is too small.
	if (popup_pos.y + height > viewport_rect.size.y - 8.0f) {
		popup_pos.y = MAX(8.0f, button_pos.y - height - 6.0f);
	}
	chat_jobs_popup->set_position(popup_pos);
	chat_jobs_popup->set_size(Size2(width, height));
}

void AgentDock::_on_chat_model_search_gui_input(const Ref<InputEvent> &p_event) {
	const Ref<InputEventKey> key = p_event;
	if (key.is_valid() && key->is_pressed() && !key->is_echo() && key->get_keycode() == Key::ESCAPE) {
		_close_chat_model_popup();
	}
}

void AgentDock::_close_chat_model_popup() {
	if (chat_model_popup != nullptr) {
		chat_model_popup->hide();
	}
}

void AgentDock::_on_chat_input_changed() {
	if (chat_input == nullptr) {
		return;
	}
	// dsh inputTriggers work on the token under the caret, not the whole draft:
	// a leading '/' is a command, a leading '@' is a reference, and the first
	// whitespace ends either candidate.
	const String text = chat_input->get_text();
	int cut = MAX(text.rfind(" "), MAX(text.rfind("\t"), text.rfind("\n")));
	const String tail = cut >= 0 ? text.substr(cut + 1) : text;
	const int tail_start = cut + 1;
	if (tail.begins_with("/")) {
		_close_chat_reference_popup();
		_open_chat_command_popup(tail.substr(1));
		return;
	}
	if (tail.begins_with("@")) {
		_close_chat_command_popup();
		_open_chat_reference_popup(tail.substr(1), tail_start);
		return;
	}
	_close_chat_command_popup();
	_close_chat_reference_popup();
}

String AgentDock::_chat_reference_mention(const String &p_path, bool p_directory) const {
	// dsh formatFileMention: a plain '@path', quoted only when the path holds
	// whitespace; a quoted folder keeps the quote open for deeper completion.
	const String path = p_directory ? p_path + "/" : p_path;
	if (!path.contains(" ") && !path.contains("\t")) {
		return p_directory ? "@" + path : "@" + path;
	}
	return p_directory ? "@\"" + path : "@\"" + path + "\"";
}

Array AgentDock::_chat_reference_candidates() {
	Array candidates;
	// Workspace files: the editor grammar is a path, so res:// is the root.
	// Depth and count are capped because a popup must open in one frame.
	Vector<String> pending;
	pending.push_back("res://");
	int files = 0;
	while (!pending.is_empty() && files < 400) {
		const String dir_path = pending[pending.size() - 1];
		pending.remove_at(pending.size() - 1);
		const int depth = dir_path.count("/") - 1;
		if (depth > 4) {
			continue;
		}
		Ref<DirAccess> dir = DirAccess::open(dir_path);
		if (dir.is_null()) {
			continue;
		}
		dir->list_dir_begin();
		Vector<String> entries;
		String entry = dir->get_next();
		while (entry != "") {
			if (!entry.begins_with(".")) {
				entries.push_back(entry);
			}
			entry = dir->get_next();
		}
		dir->list_dir_end();
		entries.sort();
		for (int e = 0; e < entries.size(); e++) {
			const String path = dir_path.path_join(entries[e]);
			if (dir->dir_exists(path)) {
				Dictionary folder;
				folder["kind"] = "folder";
				folder["path"] = path;
				folder["label"] = String(path).get_file();
				candidates.push_back(folder);
				pending.push_back(path);
			} else if (files < 400) {
				Dictionary file;
				file["kind"] = "file";
				file["path"] = path;
				file["label"] = String(path).get_file();
				candidates.push_back(file);
				files++;
			}
		}
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		const Dictionary chats = host->llm_chats();
		const Array list = chats.get("chats", Array());
		for (int i = 0; i < list.size() && i < 60; i++) {
			if (list[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary chat = list[i];
			const String id = String(chat.get("id", ""));
			if (id.is_empty()) {
				continue;
			}
			Dictionary session;
			session["kind"] = "session";
			session["path"] = "@session:" + id;
			session["label"] = String(chat.get("title", id));
			candidates.push_back(session);
		}
	}
	return candidates;
}

void AgentDock::_open_chat_reference_popup(const String &p_query, int p_anchor) {
	if (chat_reference_popup == nullptr || chat_reference_rows == nullptr) {
		return;
	}
	chat_reference_query = p_query;
	chat_reference_anchor = p_anchor;
	chat_reference_selected = 0;
	if (chat_reference_catalog.is_empty()) {
		chat_reference_catalog = _chat_reference_candidates();
	}
	_filter_chat_references(p_query);
	chat_reference_popup->set_visible(true);
	chat_reference_popup->move_to_front();
	_place_chat_reference_popup();
	callable_mp(this, &AgentDock::_place_chat_reference_popup).call_deferred();
}

void AgentDock::_close_chat_reference_popup() {
	if (chat_reference_popup != nullptr) {
		chat_reference_popup->hide();
	}
}

void AgentDock::_place_chat_reference_popup() {
	if (chat_reference_popup == nullptr || chat_input == nullptr) {
		return;
	}
	const Rect2 viewport_rect = get_viewport_rect();
	const int rows = MIN(8, MAX(1, chat_reference_filtered.size()));
	int width = 400;
	int height = 34 + rows * 33 + 20;
	height = MIN(height, MAX(120, int(viewport_rect.size.y) - 24));
	const Vector2 input_pos = chat_input->get_global_transform().get_origin();
	const Size2 input_size = chat_input->get_size();
	Vector2 popup_pos(input_pos.x, input_pos.y - height - 8);
	popup_pos.x = CLAMP(popup_pos.x, 8.0f, MAX(8.0f, viewport_rect.size.x - width - 8));
	if (popup_pos.y < 8) {
		popup_pos.y = input_pos.y + input_size.y + 8;
	}
	chat_reference_popup->set_position(popup_pos);
	chat_reference_popup->set_size(Size2(width, height));
}

void AgentDock::_filter_chat_references(const String &p_query) {
	if (chat_reference_rows == nullptr) {
		return;
	}
	while (chat_reference_rows->get_child_count() > 0) {
		Node *child = chat_reference_rows->get_child(0);
		chat_reference_rows->remove_child(child);
		child->queue_free();
	}
	chat_reference_filtered.clear();
	const String query = p_query.strip_edges().to_lower();
	// dsh concatenates the file candidates then the session candidates, so the
	// two sections keep their order and only the query narrows them.
	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < chat_reference_catalog.size(); i++) {
			if (chat_reference_catalog[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary candidate = chat_reference_catalog[i];
			const String kind = String(candidate.get("kind", ""));
			const bool wants_session = kind == "session";
			if (wants_session != (pass == 1)) {
				continue;
			}
			const String path = String(candidate.get("path", ""));
			const String label = String(candidate.get("label", ""));
			if (!query.is_empty() && !path.to_lower().contains(query) && !label.to_lower().contains(query)) {
				continue;
			}
			chat_reference_filtered.push_back(candidate);
			if (chat_reference_filtered.size() >= 8) {
				break;
			}
		}
		if (chat_reference_filtered.size() >= 8) {
			break;
		}
	}
	chat_reference_selected = CLAMP(chat_reference_selected, 0, MAX(0, chat_reference_filtered.size() - 1));

	for (int i = 0; i < chat_reference_filtered.size(); i++) {
		const Dictionary candidate = chat_reference_filtered[i];
		const String kind = String(candidate.get("kind", "file"));
		PanelContainer *row = memnew(PanelContainer);
		row->set_name(vformat("ChatReferenceRow%d", i));
		HBoxContainer *line = memnew(HBoxContainer);
		line->add_theme_constant_override("separation", 8);
		row->add_child(line);

		Label *kind_label = memnew(Label);
		kind_label->set_text(kind == "folder" ? TTR("Folder") : (kind == "session" ? TTR("Session") : TTR("File")));
		kind_label->set_custom_minimum_size(Size2(44, 0));
		kind_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
		kind_label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		line->add_child(kind_label);

		Label *name_label = memnew(Label);
		const String label = String(candidate.get("label", ""));
		name_label->set_text(kind == "folder" ? label + "/" : label);
		name_label->set_custom_minimum_size(Size2(110, 0));
		name_label->set_clip_text(true);
		name_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		name_label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 14));
		name_label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		line->add_child(name_label);

		Label *path_label = memnew(Label);
		path_label->set_text(String(candidate.get("path", "")));
		path_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		path_label->set_clip_text(true);
		path_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		path_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
		path_label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		line->add_child(path_label);

		row->set_mouse_filter(Control::MOUSE_FILTER_STOP);
		row->connect("gui_input", callable_mp(this, &AgentDock::_on_chat_reference_row_input).bind(i));
		row->connect("mouse_entered", callable_mp(this, &AgentDock::_hover_chat_reference).bind(i));
		chat_reference_rows->add_child(row);
	}
	_apply_chat_reference_selection();
	if (chat_reference_popup != nullptr && chat_reference_popup->is_visible()) {
		_place_chat_reference_popup();
	}
}

void AgentDock::_apply_chat_reference_selection() {
	if (chat_reference_rows == nullptr) {
		return;
	}
	for (int i = 0; i < chat_reference_rows->get_child_count(); i++) {
		PanelContainer *row = Object::cast_to<PanelContainer>(chat_reference_rows->get_child(i));
		if (row == nullptr) {
			continue;
		}
		const bool selected = i == chat_reference_selected;
		Ref<StyleBoxFlat> style = _agent_stylebox(
				selected ? Color(0.14f, 0.22f, 0.34f, 0.72f) : kTransparent,
				selected ? Color(0.42f, 0.62f, 0.9f, 0.5f) : kTransparent,
				8, 7, selected ? 1 : 0);
		row->add_theme_style_override("panel", style);
	}
}

void AgentDock::_move_chat_reference(int p_step) {
	if (chat_reference_filtered.is_empty()) {
		return;
	}
	const int count = chat_reference_filtered.size();
	chat_reference_selected = (chat_reference_selected + p_step + count) % count;
	_apply_chat_reference_selection();
}

void AgentDock::_hover_chat_reference(int p_index) {
	if (p_index < 0 || p_index >= chat_reference_filtered.size() || p_index == chat_reference_selected) {
		return;
	}
	chat_reference_selected = p_index;
	_apply_chat_reference_selection();
}

void AgentDock::_on_chat_reference_row_input(const Ref<InputEvent> &p_event, int p_index) {
	const Ref<InputEventMouseButton> button = p_event;
	if (button.is_valid() && button->is_pressed() && button->get_button_index() == MouseButton::LEFT) {
		_run_chat_reference(p_index);
	}
}

void AgentDock::_run_chat_reference(int p_index) {
	if (p_index < 0 || p_index >= chat_reference_filtered.size() || chat_input == nullptr) {
		return;
	}
	const Dictionary candidate = chat_reference_filtered[p_index];
	const String kind = String(candidate.get("kind", "file"));
	const String path = String(candidate.get("path", ""));
	const bool directory = kind == "folder";
	const String mention = kind == "session" ? path : _chat_reference_mention(path, directory);
	const String text = chat_input->get_text();
	const int anchor = chat_reference_anchor >= 0 ? chat_reference_anchor : text.rfind("@");
	// Replace the in-progress '@query' token with the mention; a folder keeps
	// the popup open so the next level can be picked.
	const String replaced = anchor >= 0 ? text.substr(0, anchor) + mention : text + mention;
	chat_input->set_text(replaced);
	chat_input->set_caret_column(replaced.length());
	chat_input->grab_focus();
	if (directory) {
		_close_chat_reference_popup();
		_open_chat_reference_popup(String(), replaced.length());
		return;
	}
	_close_chat_reference_popup();
}

void AgentDock::_open_chat_command_popup(const String &p_query) {
	if (chat_command_popup == nullptr || chat_command_rows == nullptr) {
		return;
	}
	if (chat_command_catalog.is_empty()) {
		Dictionary model_command;
		model_command["name"] = "model";
		model_command["detail"] = TTR("Choose model and reasoning effort");
		chat_command_catalog.push_back(model_command);

		Dictionary models_command;
		models_command["name"] = "models";
		models_command["detail"] = TTR("Manage the provider model catalog");
		chat_command_catalog.push_back(models_command);

		Dictionary settings_command;
		settings_command["name"] = "settings";
		settings_command["detail"] = TTR("Open provider connection settings");
		chat_command_catalog.push_back(settings_command);

		Dictionary new_command;
		new_command["name"] = "new";
		new_command["detail"] = TTR("Start a new conversation");
		chat_command_catalog.push_back(new_command);

		Dictionary plan_command;
		plan_command["name"] = "plan";
		plan_command["detail"] = TTR("Toggle plan mode: plan first, execute after");
		chat_command_catalog.push_back(plan_command);

		Dictionary view_command;
		view_command["name"] = "view";
		view_command["detail"] = TTR("Transcript detail: compact, standard, detailed, verbose");
		chat_command_catalog.push_back(view_command);
	}
	chat_command_query = p_query;
	chat_command_selected = 0;
	_filter_chat_commands(p_query);
	chat_command_popup->set_visible(true);
	chat_command_popup->move_to_front();
	_place_chat_command_popup();
	callable_mp(this, &AgentDock::_place_chat_command_popup).call_deferred();
}

void AgentDock::_close_chat_command_popup() {
	if (chat_command_popup != nullptr) {
		chat_command_popup->hide();
	}
}

void AgentDock::_place_chat_command_popup() {
	if (chat_command_popup == nullptr || chat_input == nullptr) {
		return;
	}
	const Rect2 viewport_rect = get_viewport_rect();
	const int rows = MAX(1, chat_command_filtered.size());
	int width = 360;
	int height = 34 + rows * 33 + 20;
	height = MIN(height, MAX(120, int(viewport_rect.size.y) - 24));
	const Vector2 input_pos = chat_input->get_global_transform().get_origin();
	const Size2 input_size = chat_input->get_size();
	Vector2 popup_pos(input_pos.x, input_pos.y - height - 8);
	popup_pos.x = CLAMP(popup_pos.x, 8.0f, MAX(8.0f, viewport_rect.size.x - width - 8));
	if (popup_pos.y < 8) {
		popup_pos.y = input_pos.y + input_size.y + 8;
	}
	chat_command_popup->set_position(popup_pos);
	chat_command_popup->set_size(Size2(width, height));
}

void AgentDock::_filter_chat_commands(const String &p_query) {
	if (chat_command_rows == nullptr) {
		return;
	}
	while (chat_command_rows->get_child_count() > 0) {
		// Detach first so the row count tracks the filtered list immediately;
		// queue_free alone leaves the old rows in the tree until the next frame.
		// Always take index 0: removing a child shifts later indices down, so a
		// forward counting loop would leave half of the stale rows behind.
		Node *child = chat_command_rows->get_child(0);
		chat_command_rows->remove_child(child);
		child->queue_free();
	}
	chat_command_filtered.clear();

	const String query = p_query.strip_edges().to_lower();
	// dsh filterOptions matches on label and detail with a case-insensitive
	// substring test; fuzzyCandidates then ranks plain prefix hits first and
	// keeps equal scores in catalogue order.
	Array prefix_hits;
	Array other_hits;
	for (int i = 0; i < chat_command_catalog.size(); i++) {
		if (chat_command_catalog[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary command = chat_command_catalog[i];
		const String name = String(command.get("name", "")).to_lower();
		const String detail = String(command.get("detail", "")).to_lower();
		if (!query.is_empty() && !name.contains(query) && !detail.contains(query)) {
			continue;
		}
		if (!query.is_empty() && name.begins_with(query)) {
			prefix_hits.push_back(chat_command_catalog[i]);
		} else {
			other_hits.push_back(chat_command_catalog[i]);
		}
	}
	for (int i = 0; i < prefix_hits.size(); i++) {
		chat_command_filtered.push_back(prefix_hits[i]);
	}
	for (int i = 0; i < other_hits.size(); i++) {
		chat_command_filtered.push_back(other_hits[i]);
	}

	if (chat_command_selected >= chat_command_filtered.size()) {
		chat_command_selected = 0;
	}
	if (chat_command_hint != nullptr) {
		chat_command_hint->set_visible(!chat_command_filtered.is_empty());
	}

	for (int i = 0; i < chat_command_filtered.size(); i++) {
		const Dictionary command = chat_command_filtered[i];
		// A flat button keeps the row clickable by a mouse and drivable by the
		// agent's press action, which a bare PanelContainer is not.
		Button *row = memnew(Button);
		row->set_name(vformat("ChatCommandRow%d", i));
		row->set_flat(true);
		row->set_focus_mode(Control::FOCUS_NONE);
		row->set_clip_text(true);
		row->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		row->set_text(vformat("/%s   %s", String(command.get("name", "")), String(command.get("detail", ""))));
		row->set_mouse_filter(Control::MOUSE_FILTER_STOP);
		row->connect("pressed", callable_mp(this, &AgentDock::_run_chat_command).bind(i));
		row->connect("gui_input", callable_mp(this, &AgentDock::_on_chat_command_row_input).bind(i));
		row->connect("mouse_entered", callable_mp(this, &AgentDock::_hover_chat_command).bind(i));
		chat_command_rows->add_child(row);
	}
	_apply_chat_command_selection();
	if (chat_command_popup != nullptr && chat_command_popup->is_visible()) {
		_place_chat_command_popup();
	}
}

void AgentDock::_apply_chat_command_selection() {
	if (chat_command_rows == nullptr) {
		return;
	}
	for (int i = 0; i < chat_command_rows->get_child_count(); i++) {
		BaseButton *row = Object::cast_to<BaseButton>(chat_command_rows->get_child(i));
		if (row == nullptr) {
			continue;
		}
		const bool selected = i == chat_command_selected;
		Ref<StyleBoxFlat> style = _agent_stylebox(
				selected ? Color(0.14f, 0.22f, 0.34f, 0.72f) : kTransparent,
				selected ? Color(0.42f, 0.62f, 0.9f, 0.5f) : kTransparent,
				8, 7, selected ? 1 : 0);
		row->add_theme_style_override("normal", style);
		row->add_theme_style_override("hover", style);
		row->add_theme_style_override("pressed", style);
		row->add_theme_style_override("focus", memnew(StyleBoxEmpty));
	}
}

void AgentDock::_move_chat_command(int p_step) {
	if (chat_command_filtered.is_empty()) {
		return;
	}
	const int count = chat_command_filtered.size();
	chat_command_selected = (chat_command_selected + p_step + count) % count;
	_apply_chat_command_selection();
}

void AgentDock::_hover_chat_command(int p_index) {
	if (p_index < 0 || p_index >= chat_command_filtered.size() || p_index == chat_command_selected) {
		return;
	}
	chat_command_selected = p_index;
	_apply_chat_command_selection();
}

void AgentDock::_on_chat_command_row_input(const Ref<InputEvent> &p_event, int p_index) {
	const Ref<InputEventMouseButton> button = p_event;
	if (button.is_valid() && button->is_pressed() && button->get_button_index() == MouseButton::LEFT) {
		_run_chat_command(p_index);
	}
}

bool AgentDock::_handle_composer_popup_key(const Ref<InputEvent> &p_event) {
	// Reference wins when both are somehow up: it was opened last by typing.
	if (chat_reference_popup != nullptr && chat_reference_popup->is_visible()) {
		const Ref<InputEventKey> key = p_event;
		if (!key.is_valid() || !key->is_pressed() || key->is_echo()) {
			return false;
		}
		switch (key->get_keycode()) {
			case Key::UP:
				_move_chat_reference(-1);
				return true;
			case Key::DOWN:
				_move_chat_reference(1);
				return true;
			case Key::ESCAPE:
				_close_chat_reference_popup();
				return true;
			case Key::ENTER:
			case Key::KP_ENTER:
			case Key::TAB:
				_run_chat_reference(chat_reference_selected);
				return true;
			default:
				return false;
		}
	}
	return _handle_chat_command_key(p_event);
}

bool AgentDock::_handle_chat_command_key(const Ref<InputEvent> &p_event) {
	if (chat_command_popup == nullptr || !chat_command_popup->is_visible()) {
		return false;
	}
	const Ref<InputEventKey> key = p_event;
	if (!key.is_valid() || !key->is_pressed() || key->is_echo()) {
		return false;
	}
	switch (key->get_keycode()) {
		case Key::UP:
			_move_chat_command(-1);
			return true;
		case Key::DOWN:
			_move_chat_command(1);
			return true;
		case Key::ESCAPE:
			_close_chat_command_popup();
			return true;
		case Key::ENTER:
		case Key::KP_ENTER:
		case Key::TAB:
			_run_chat_command(chat_command_selected);
			return true;
		default:
			return false;
	}
}

void AgentDock::_cycle_chat_view_mode() {
	const char *modes[] = { "compact", "standard", "detailed", "verbose" };
	int next = 0;
	for (int i = 0; i < 4; i++) {
		if (chat_view_mode == String(modes[i])) {
			next = (i + 1) % 4;
			break;
		}
	}
	chat_view_mode = String(modes[next]);
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings != nullptr) {
		settings->set_setting("agent/llm/view_mode", chat_view_mode);
	}
	// Fold state belongs to the previous mode; keeping stale turn/step
	// expansions would show rows the new mode says are closed.
	expanded_cards.clear();
	last_cards_signature = String();
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		_render_chat(host);
	}
	if (chat_status != nullptr) {
		status_hold_ms = OS::get_singleton()->get_ticks_msec() + 2000;
		chat_status->set_text(vformat("Transcript view: %s", chat_view_mode));
	}
}

void AgentDock::_run_chat_command(int p_index) {
	if (p_index < 0 || p_index >= chat_command_filtered.size()) {
		return;
	}
	const Dictionary command = chat_command_filtered[p_index];
	const String name = String(command.get("name", ""));
	if (chat_input != nullptr) {
		chat_input->set_text(String());
	}
	_close_chat_command_popup();
	if (name == "model") {
		_open_chat_model_popup();
	} else if (name == "models") {
		_open_models_dialog();
	} else if (name == "settings") {
		_open_settings();
	} else if (name == "new") {
		_reset_chat();
	} else if (name == "plan") {
		AgentHost *host = AgentHost::get_singleton();
		if (host != nullptr) {
			const bool active = bool(host->llm_plan_state(host->chat_active_id()).get("active", false));
			const Dictionary out = host->llm_set_chat_plan_mode(host->chat_active_id(), !active);
			if (bool(out.get("ok", false))) {
				_refresh_chat_plan_chip();
				if (chat_status != nullptr) {
					chat_status->set_text(active ? TTR("Plan mode off. The next message executes.")
												 : TTR("Plan mode on. The next message only plans."));
				}
			} else if (chat_status != nullptr) {
				chat_status->set_text(vformat(TTR("Could not toggle plan mode: %s"), _error_message_label(String(out.get("message", "")))));
			}
		}
	} else if (name == "view") {
		_cycle_chat_view_mode();
	}
}

void AgentDock::_on_chat_model_search_changed(const String &p_text) {
	_populate_chat_model_list(p_text);
}

void AgentDock::_on_chat_reasoning_selected(int p_index) {
	if (chat_reasoning_select == nullptr || p_index < 0) {
		return;
	}
	const String effort = String(chat_reasoning_select->get_item_metadata(p_index)).strip_edges();
	if (effort.is_empty()) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	// G-DSH: pick effort the way dsh does it — as part of one conversation's
	// model selection. Other chats keep their own choice instead of being
	// silently reconfigured.
	const Dictionary applied = host->llm_set_chat_effort(host->chat_active_id(), effort);
	if (!bool(applied.get("ok", false))) {
		if (chat_status != nullptr) {
			chat_status->set_text(String(applied.get("message", TTR("Could not change reasoning effort"))));
		}
		return;
	}
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings != nullptr) {
		// Remember the last pick so fresh conversations start from it; the
		// conversation itself already owns the value applied above.
		settings->set_setting("agent/llm/reasoning_effort", effort);
	}
	if (chat_status != nullptr) {
		chat_status->set_text(vformat(TTR("Effort: %s"), _reasoning_label(effort)));
	}
	_rebuild_chat_model_effort_menu();
	if (chat_model_menu_effort_value != nullptr) {
		chat_model_menu_effort_value->set_text(_reasoning_label(effort));
	}
	_close_chat_model_popup();
	_render_chat_model(host);
}

void AgentDock::_on_chat_model_selected(int p_index) {
	if (p_index < 0 || chat_model_list == nullptr || chat_model_status == nullptr) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	String model = String(chat_model_list->get_item_metadata(p_index)).strip_edges();
	String route;
	const Variant raw_meta = chat_model_list->get_item_metadata(p_index);
	if (raw_meta.get_type() == Variant::DICTIONARY) {
		const Dictionary meta = raw_meta;
		route = String(meta.get("provider", "")).strip_edges();
		model = String(meta.get("model", "")).strip_edges();
	}
	if (model.is_empty()) {
		return;
	}
	// One commit per click: provider + model (+ the conversation's effort), the
	// way dsh's select({provider, model, reasoningEffort}) behaves.
	Dictionary selection;
	selection["model"] = model;
	if (!route.is_empty()) {
		selection["provider"] = route;
	}
	// A model switch carries the effort too: if the target model does not offer
	// the conversation's previous level, fall back to its own default instead of
	// sending an unsupported value upstream.
	_load_model_reasoning_metadata();
	const String target_route = route.is_empty()
			? String(host->llm_state_chat(host->chat_active_id()).get("provider", String())).strip_edges()
			: route;
	const Dictionary target_reasoning = _reasoning_metadata_for_model(model, target_route);
	const Array target_efforts = target_reasoning.get("efforts", Array());
	String target_effort = String(host->llm_state_chat(host->chat_active_id()).get("reasoning_effort", String())).strip_edges();
	bool target_effort_known = false;
	for (int i = 0; i < target_efforts.size(); i++) {
		if (String(target_efforts[i]) == target_effort) {
			target_effort_known = true;
			break;
		}
	}
	if (!target_efforts.is_empty() && !target_effort_known) {
		target_effort = String(target_reasoning.get("default", String())).strip_edges();
		if (target_effort.is_empty()) {
			target_effort = String(target_efforts[0]);
		}
	}
	if (!target_effort.is_empty() && !target_efforts.is_empty()) {
		selection["reasoning_effort"] = target_effort;
	}
	const Dictionary reply = host->llm_select_chat_selection(host->chat_active_id(), selection);
	if (!bool(reply.get("ok", false))) {
		chat_model_status->set_text(TTR("Switch failed: ") + _error_message_label(String(reply.get("message", "unknown error"))));
		return;
	}
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings != nullptr) {
		settings->set_setting("agent/llm/model", model);
	}
	if (default_model_label != nullptr) {
		default_model_label->set_text(model);
	}
	_close_chat_model_popup();
	_rebuild_chat_model_menu();
	if (chat_model_menu_model_value != nullptr) {
		chat_model_menu_model_value->set_text(model);
	}
	chat_status->set_text(vformat(TTR("Switched this chat to %s"), model));
	_render_chat_model(host);
}

void AgentDock::_open_models_from_chat() {
	if (chat_model_popup != nullptr) {
		chat_model_popup->hide();
	}
	_open_settings();
	_open_models_dialog();
}

void AgentDock::_render_chat_model(AgentHost *p_host) {
	_refresh_chat_plan_chip();
	if (p_host == nullptr || chat_model_button == nullptr) {
		return;
	}
	const Dictionary described = p_host->llm_describe();
	const Dictionary state = p_host->llm_state_chat(p_host->chat_active_id());
	String model = String(state.get("model", described.get("model", ""))).strip_edges();
	if (model.is_empty()) {
		model = String(described.get("model", "")).strip_edges();
	}
	// G-DSH: effort is per conversation, so the live chat state wins over the
	// global default and only the latter is used as a fallback.
	const String effort = String(state.get("reasoning_effort", described.get("reasoning_effort", "auto"))).strip_edges();
	const String active_route = String(state.get("provider", described.get("provider", ""))).strip_edges();
	_sync_chat_reasoning_for_model(model, effort, active_route);
	const Dictionary reasoning_meta = _reasoning_metadata_for_model(model, active_route);
	const Array reasoning_efforts = reasoning_meta.get("efforts", Array());
	const String reasoning_default = String(reasoning_meta.get("default", String())).strip_edges();
	String effective_effort = effort;
	bool effort_known = false;
	for (int i = 0; i < reasoning_efforts.size(); i++) {
		if (String(reasoning_efforts[i]) == effective_effort) {
			effort_known = true;
			break;
		}
	}
	if (!effort_known) {
		effective_effort = reasoning_default.is_empty() ? String("auto") : reasoning_default;
	}
	const bool has_reasoning_efforts = reasoning_efforts.size() > 0;
	const String effort_label = has_reasoning_efforts ? _reasoning_label(effective_effort) : String();
	String chip_model = model;
	const int chip_slash = chip_model.rfind("/");
	if (chip_slash >= 0 && chip_slash + 1 < chip_model.length()) {
		chip_model = chip_model.substr(chip_slash + 1);
	}
	const String model_label = chip_model.is_empty() ? TTR("Select model") : _shorten(chip_model, 22);
	// The chip's visible text lives in its child labels; letting the Button keep
	// its own text too drew a second copy underneath and made the name and the
	// effort caption look superimposed.
	chat_model_button->set_text(String());
	if (chat_model_chip_name != nullptr) {
		chat_model_chip_name->set_text(model_label);
	}
	if (chat_model_chip_effort != nullptr) {
		chat_model_chip_effort->set_text(effort_label);
		chat_model_chip_effort->set_visible(has_reasoning_efforts);
	}
	String model_tooltip = model.is_empty()
			? TTR("No default model yet; click to choose or open Manage Models to add a provider")
			: vformat(TTR("Current chat model: %s\nClick to switch; new chats reuse the last choice"), model);
	if (has_reasoning_efforts) {
		model_tooltip = model.is_empty()
				? TTR("No default model yet; click to choose or open Manage Models to add a provider")
				: vformat(TTR("Current chat model: %s | thinking %s\nClick to switch; new chats reuse the last choice"), model, effort_label);
	}
	chat_model_button->set_tooltip_text(model_tooltip);
	if (chat_model_menu_model_value != nullptr) {
		chat_model_menu_model_value->set_text(model.is_empty() ? TTR("Select model") : model);
	}
	if (chat_model_menu_effort_value != nullptr && has_reasoning_efforts) {
		chat_model_menu_effort_value->set_text(effort_label);
	}
	const String phase = String(state.get("phase", "idle"));
	chat_model_button->set_disabled(phase == "streaming" || phase == "waiting_approval");
	// dsh surfaces an unroutable route right where the user would read it, and
	// keeps the seat clickable so the fix is one click away.
	const Dictionary route_state = p_host->llm_route_status(active_route);
	if (bool(route_state.get("ok", false)) && !bool(route_state.get("routable", true)) && chat_status != nullptr) {
		chat_status->set_text(vformat(TTR("Provider %s is not routable: %s"),
				String(route_state.get("display_name", active_route)), String(route_state.get("reason", ""))));
	}
}

} // namespace agent

#endif // TOOLS_ENABLED
