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


String AgentDock::_selected_provider_id() const {
	if (provider_select == nullptr || provider_select->get_selected() < 0) {
		return String();
	}
	return String(provider_select->get_item_metadata(provider_select->get_selected()));
}

String AgentDock::_selected_provider_style() const {
	const LlmProviderInfo *provider = find_llm_provider(_selected_provider_id());
	if (provider != nullptr) {
		return provider->api_style;
	}
	if (provider_api_style_select != nullptr && provider_api_style_select->get_selected() == 1) {
		return String("anthropic");
	}
	return String("openai");
}

String AgentDock::_provider_base_url() const {
	if (provider_endpoint_edit == nullptr) {
		return String();
	}
	String base = provider_endpoint_edit->get_text().strip_edges();
	if (base.is_empty()) {
		const LlmProviderInfo *provider = find_llm_provider(_selected_provider_id());
		if (provider != nullptr) {
			base = provider->endpoint;
		}
	}
	return llm_endpoint_base(base);
}

void AgentDock::_on_provider_changed(int p_index) {
	if (syncing_provider_ui || p_index < 0 || provider_select == nullptr) {
		return;
	}
	const String provider_id = String(provider_select->get_item_metadata(p_index));
	const LlmProviderInfo *provider = find_llm_provider(provider_id);
	const bool custom = provider == nullptr || provider_id == "custom";
	provider_key_edit->set_text(String());
	if (provider_id != saved_provider_id) {
		saved_key_set = false;
	}
	saved_provider_id = provider_id;
	if (custom) {
		provider_api_style_select->set_disabled(false);
		provider_api_style_select->select(0);
		provider_endpoint_edit->set_text(String());
		provider_key_required_check->set_visible(true);
		provider_key_required_check->set_pressed(false);
		provider_env_hint->set_text(TTR("The key is stored only on this machine; local services can enable the option below."));
	} else {
		provider_api_style_select->set_disabled(true);
		provider_api_style_select->select(provider->api_style == "anthropic" ? 1 : 0);
		provider_endpoint_edit->set_text(llm_endpoint_base(provider->endpoint));
		provider_key_required_check->set_visible(false);
		provider_env_hint->set_text(provider->key_env.is_empty()
				? TTR("Local service; no API key needed.")
				: vformat(TTR("You can also provide it with the environment variable %s."), provider->key_env));
	}
	if (provider != nullptr) {
		provider_key_edit->set_placeholder(provider->key_env.is_empty()
				? TTR("Local service does not need a key")
				: vformat(TTR("Leave empty to use the environment variable %s"), provider->key_env));
	} else {
		provider_key_edit->set_placeholder(TTR("Paste the API key; local services can enable the option below"));
	}
	provider_model_list->clear();
	_load_provider_models(provider_id, String());
	_update_provider_endpoint_hint();
	_update_provider_key_status();
}

void AgentDock::_on_provider_key_changed(const String &p_text) {
	_update_provider_key_status();
}

void AgentDock::_on_provider_key_required_toggled(bool p_pressed) {
	provider_key_edit->set_editable(!p_pressed);
	_update_provider_key_status();
}

void AgentDock::_on_provider_endpoint_changed(const String &p_text) {
	_update_provider_endpoint_hint();
}

void AgentDock::_on_provider_style_changed(int p_index) {
	_update_provider_endpoint_hint();
	_update_provider_key_status();
}

void AgentDock::_on_provider_model_selected(int p_index) {
	if (provider_model_status == nullptr || provider_model_list == nullptr || p_index < 0) {
		return;
	}
	const String model = provider_model_list->get_item_text(p_index);
	if (provider_new_model_edit != nullptr) {
		provider_new_model_edit->set_text(model);
	}
	provider_model_status->set_text(vformat(TTR("Current model: %s"), model));
	if (default_model_label != nullptr) {
		default_model_label->set_text(model);
	}
	provider_model_list->select(p_index);
	_rebuild_provider_model_rows(model);
}

void AgentDock::_sync_provider_ui(const Dictionary &p_described) {
	String endpoint = String(p_described.get("endpoint", ""));
	String model = String(p_described.get("model", ""));
	String provider_id = String(p_described.get("provider", "")).strip_edges();
	bool api_key_set = bool(p_described.get("api_key_set", false));
	// A dock can be built before the host has applied EditorSettings. Never
	// present blank placeholder fields (or a “missing key” warning) when a
	// saved endpoint/model/key is still on disk; saving that blank form is how
	// a user's model access used to disappear.
	EditorSettings *saved_settings = EditorSettings::get_singleton();
	if (saved_settings != nullptr) {
		if (endpoint.is_empty() && saved_settings->has_setting("agent/llm/endpoint")) {
			endpoint = String(saved_settings->get_setting("agent/llm/endpoint"));
		}
		if (model.is_empty() && saved_settings->has_setting("agent/llm/model")) {
			model = String(saved_settings->get_setting("agent/llm/model"));
		}
		if (provider_id.is_empty() && saved_settings->has_setting("agent/llm/provider")) {
			provider_id = String(saved_settings->get_setting("agent/llm/provider")).strip_edges();
		}
		if (!api_key_set && saved_settings->has_setting("agent/llm/api_key")) {
			api_key_set = !String(saved_settings->get_setting("agent/llm/api_key")).strip_edges().is_empty();
		}
	}

	if (provider_id.is_empty()) {
		provider_id = infer_llm_provider_id(endpoint);
	}
	const LlmProviderInfo *provider = find_llm_provider(provider_id);
	const bool custom = provider == nullptr || provider_id == "custom";
	if (custom) {
		provider_id = "custom";
	}
	saved_key_set = api_key_set;
	saved_provider_id = provider_id;

	syncing_provider_ui = true;
	int provider_index = provider_select->get_item_count() - 1;
	for (int i = 0; i < provider_select->get_item_count(); i++) {
		if (String(provider_select->get_item_metadata(i)) == provider_id) {
			provider_index = i;
			break;
		}
	}
	provider_select->select(provider_index);
	provider_key_edit->set_text(String());

	const String base = llm_endpoint_base(endpoint).is_empty() && provider != nullptr
			? llm_endpoint_base(provider->endpoint)
			: llm_endpoint_base(endpoint);
	provider_endpoint_edit->set_text(base);

	if (custom) {
		const String style = String(p_described.get("api_style", "openai"));
		provider_api_style_select->set_disabled(false);
		provider_api_style_select->select(style == "anthropic" ? 1 : 0);
		provider_key_required_check->set_visible(true);
		provider_key_required_check->set_pressed(!bool(p_described.get("api_key_required", true)));
		provider_key_edit->set_editable(bool(p_described.get("api_key_required", true)));
		provider_key_edit->set_placeholder(TTR("Paste the API key; local services can enable the option below"));
		provider_env_hint->set_text(TTR("The key is stored only on this machine; local services can enable the option below."));
	} else {
		provider_api_style_select->set_disabled(true);
		provider_api_style_select->select(provider->api_style == "anthropic" ? 1 : 0);
		provider_key_required_check->set_visible(false);
		provider_key_required_check->set_pressed(false);
		provider_key_edit->set_editable(true);
		provider_key_edit->set_placeholder(provider->key_env.is_empty()
				? TTR("Local service does not need a key")
				: vformat(TTR("Leave empty to use the environment variable %s"), provider->key_env));
		provider_env_hint->set_text(provider->key_env.is_empty()
				? TTR("Local service; no API key needed.")
				: vformat(TTR("You can also provide it with the environment variable %s."), provider->key_env));
	}

	if (fallback_edit != nullptr) {
		fallback_edit->set_text(String(p_described.get("fallback_model", "")));
	}
	const String retry_policy = String(p_described.get("retry_policy", "default"));
	if (retry_policy == "never") {
		retry_policy_select->select(2);
	} else if (retry_policy == "always") {
		retry_policy_select->select(1);
	} else {
		retry_policy_select->select(0);
	}
	const bool advanced = (fallback_edit != nullptr && !fallback_edit->get_text().strip_edges().is_empty()) ||
			retry_policy != "default";
	provider_advanced_toggle->set_pressed(advanced);
	provider_advanced_box->set_visible(advanced);
	_load_provider_models(provider_id, model);
	if (default_model_label != nullptr) {
		default_model_label->set_text(model.is_empty() ? TTR("Not configured") : model);
		default_model_label->set_tooltip_text(model.is_empty()
				? TTR("No default model yet; open Manage Models to choose or enter an id")
				: vformat(TTR("Default model: %s\nChats can switch models per conversation"), model));
	}
	_update_provider_endpoint_hint();
	_update_provider_key_status();
	syncing_provider_ui = false;
}

void AgentDock::_load_provider_models(const String &p_provider_id, const String &p_selected_model) {
	if (provider_model_list == nullptr) {
		return;
	}
	const LlmProviderInfo *provider = find_llm_provider(p_provider_id);
	provider_model_list->clear();
	Array seen;
	auto add_model = [&](const String &p_model) {
		const String model = p_model.strip_edges();
		if (model.is_empty() || seen.has(model)) {
			return;
		}
		seen.push_back(model);
		const int index = provider_model_list->add_item(model);
		provider_model_list->set_item_tooltip(index, model);
	};
	Array base_models;
	if (provider_fetched_models.has(p_provider_id) && provider_fetched_models[p_provider_id].get_type() == Variant::ARRAY) {
		base_models = provider_fetched_models[p_provider_id];
	} else if (provider != nullptr) {
		for (int i = 0; i < provider->models.size(); i++) {
			base_models.push_back(provider->models[i]);
		}
	}
	for (int i = 0; i < base_models.size(); i++) {
		add_model(String(base_models[i]));
	}
	if (provider_model_lists.has(p_provider_id) && provider_model_lists[p_provider_id].get_type() == Variant::ARRAY) {
		const Array saved = provider_model_lists[p_provider_id];
		for (int i = 0; i < saved.size(); i++) {
			add_model(String(saved[i]));
		}
	}
	add_model(p_selected_model);
	String selected = p_selected_model.strip_edges();
	if (selected.is_empty() && provider != nullptr) {
		selected = provider->default_model;
		add_model(selected);
	}

	int selected_index = -1;
	for (int i = 0; i < provider_model_list->get_item_count(); i++) {
		if (provider_model_list->get_item_text(i) == selected) {
			selected_index = i;
			break;
		}
	}
	if (selected_index >= 0) {
		provider_model_list->select(selected_index);
		if (provider_new_model_edit != nullptr) {
			provider_new_model_edit->set_text(selected);
		}
		if (provider_model_status != nullptr) {
			provider_model_status->set_text(vformat(TTR("Current model: %s"), selected));
		}
	} else {
		provider_model_list->deselect_all();
		if (provider_new_model_edit != nullptr) {
			provider_new_model_edit->set_text(String());
		}
		if (provider_model_status != nullptr) {
			provider_model_status->set_text(provider != nullptr
					? vformat(TTR("Default model: %s; you can also enter an id outside the catalog."), provider->default_model)
					: TTR("Custom endpoint: enter a model id directly, or fetch models first."));
		}
	}
	_rebuild_provider_model_rows(selected);
}

void AgentDock::_rebuild_provider_model_rows(const String &p_selected) {
	if (provider_model_rows_box == nullptr || provider_model_list == nullptr) {
		return;
	}
	while (provider_model_rows_box->get_child_count() > 0) {
		Node *child = provider_model_rows_box->get_child(0);
		provider_model_rows_box->remove_child(child);
		child->queue_free();
	}
	int visible_rows = 0;
	for (int i = 0; i < provider_model_list->get_item_count(); i++) {
		const String model = provider_model_list->get_item_text(i);
		if (!provider_model_filter.is_empty() && model.to_lower().find(provider_model_filter) < 0) {
			continue;
		}
		const bool selected = model == p_selected;
		Button *row = _make_agent_menu_model_row(model, selected);
		row->set_name("LLMModelRow" + itos(i));
		row->connect("pressed", callable_mp(this, &AgentDock::_on_provider_model_selected).bind(i));
		provider_model_rows_box->add_child(row);
		visible_rows++;
	}
	if (visible_rows == 0 && provider_model_list->get_item_count() > 0) {
		Label *empty = memnew(Label);
		empty->set_name("LLMModelEmpty");
		empty->set_text(TTR("No models match your search."));
		empty->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
		empty->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
		empty->add_theme_color_override("font_color", kAgentMuted);
		provider_model_rows_box->add_child(empty);
	}
}

void AgentDock::_on_provider_model_filter_changed(const String &p_text) {
	provider_model_filter = p_text.strip_edges().to_lower();
	String selected;
	if (provider_model_list != nullptr && provider_model_list->is_anything_selected()) {
		const PackedInt32Array selected_items = provider_model_list->get_selected_items();
		if (!selected_items.is_empty()) {
			selected = provider_model_list->get_item_text(selected_items[0]);
		}
	}
	_rebuild_provider_model_rows(selected);
}

void AgentDock::_rebuild_profile_rows() {
	if (profiles_rows_box == nullptr) {
		return;
	}
	while (profiles_rows_box->get_child_count() > 0) {
		Node *child = profiles_rows_box->get_child(0);
		profiles_rows_box->remove_child(child);
		child->queue_free();
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary info = host->llm_providers();
	const Array routes = info.get("routes", Array());
	const String active = String(info.get("active", String())).strip_edges();
	if (routes.is_empty()) {
		Label *empty = memnew(Label);
		empty->set_name(kLLMProfilesEmpty);
		empty->set_text(TTR("No providers saved yet; add one below or keep using the form underneath."));
		empty->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
		profiles_rows_box->add_child(empty);
		return;
	}
	for (int i = 0; i < routes.size(); i++) {
		if (routes[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary route = routes[i];
		const String route_id = String(route.get("route", "")).strip_edges();
		if (route_id.is_empty()) {
			continue;
		}
		const bool routable = bool(route.get("routable", false));
		const bool is_active = route_id == active;
		Button *row = memnew(Button);
		row->set_name("LLMProfileRow" + itos(i));
		row->set_flat(false);
		// A narrow-string "·" would render as Â·; keep the separator UTF-8.
		const String marker = is_active ? String::utf8("● ") : String();
		const String separator = String::utf8("  ·  ");
		row->set_text(marker + String(route.get("display_name", route_id)) + separator + route_id);
		row->set_tooltip_text(routable ? String(route.get("endpoint", "")) : String(route.get("reason", "")));
		row->add_theme_style_override("normal", _agent_menu_row_style(is_active ? kWashA04 : kTransparent));
		row->add_theme_style_override("hover", _agent_menu_row_style(kWashA065));
		row->add_theme_style_override("pressed", _agent_menu_row_style(kWashA10));
		row->set_custom_minimum_size(Size2(0, kListRowMinHeight));
		row->set_clip_text(true);
		row->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		row->set_text_alignment(HORIZONTAL_ALIGNMENT_LEFT);
		if (!routable) {
			row->add_theme_color_override("font_color", kWarnAmberLight);
		}
		row->connect("pressed", callable_mp(this, &AgentDock::_on_profile_row_pressed).bind(route_id));
		profiles_rows_box->add_child(row);
	}
}

void AgentDock::_fill_profile_form(const String &p_route) {
	profile_editing_route = p_route;
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	if (p_route.is_empty()) {
		if (profile_route_edit != nullptr) {
			profile_route_edit->set_text(String());
			profile_route_edit->set_editable(true);
		}
		if (profile_name_edit != nullptr) {
			profile_name_edit->set_text(String());
		}
		if (profile_endpoint_edit != nullptr) {
			profile_endpoint_edit->set_text(String());
		}
		if (profile_style_select != nullptr) {
			profile_style_select->select(0);
		}
		if (profile_key_edit != nullptr) {
			profile_key_edit->set_text(String());
		}
		if (profile_model_edit != nullptr) {
			profile_model_edit->set_text(String());
		}
		if (profile_delete_button != nullptr) {
			profile_delete_button->set_visible(false);
		}
		return;
	}
	const Dictionary status = host->llm_route_status(p_route);
	if (!bool(status.get("ok", false))) {
		return;
	}
	if (profile_route_edit != nullptr) {
		profile_route_edit->set_text(p_route);
		// Route is the identity of a saved profile; renaming it would fork the
		// conversation pins that point at it, so it stays read-only once saved.
		profile_route_edit->set_editable(false);
	}
	if (profile_name_edit != nullptr) {
		profile_name_edit->set_text(String(status.get("display_name", p_route)));
	}
	if (profile_endpoint_edit != nullptr) {
		profile_endpoint_edit->set_text(String(status.get("endpoint", String())));
	}
	if (profile_style_select != nullptr) {
		profile_style_select->select(String(status.get("api_style", "openai")) == "anthropic" ? 1 : 0);
	}
	if (profile_key_edit != nullptr) {
		profile_key_edit->set_text(String());
		profile_key_edit->set_placeholder(bool(status.get("has_key", false))
				? TTR("Key already saved; leave empty to keep it")
				: TTR("API key"));
	}
	if (profile_model_edit != nullptr) {
		profile_model_edit->set_text(String(status.get("model", String())));
	}
	if (profile_delete_button != nullptr) {
		profile_delete_button->set_visible(true);
	}
}

void AgentDock::_on_profile_row_pressed(const String &p_route) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary applied = host->llm_set_active_route(p_route);
	if (profile_status_label != nullptr) {
		profile_status_label->set_text(bool(applied.get("ok", false))
				? vformat(TTR("Current provider: %s"), p_route)
				: String(applied.get("message", TTR("Could not switch provider"))));
	}
	if (profile_form != nullptr) {
		profile_form->set_visible(true);
	}
	_fill_profile_form(p_route);
	_rebuild_profile_rows();
	_sync_provider_ui(host->llm_describe());
}

void AgentDock::_on_profile_new_pressed() {
	profile_editing_route = String();
	_fill_profile_form(String());
	if (profile_form != nullptr) {
		profile_form->set_visible(true);
	}
	if (profile_status_label != nullptr) {
		profile_status_label->set_text(TTR("Fill in the route and endpoint, then save."));
	}
	if (profile_route_edit != nullptr) {
		profile_route_edit->grab_focus();
	}
}

void AgentDock::_on_profile_save_pressed() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || profile_status_label == nullptr) {
		return;
	}
	Dictionary profile;
	profile["route"] = profile_route_edit != nullptr ? profile_route_edit->get_text().strip_edges().to_lower() : profile_editing_route;
	profile["display_name"] = profile_name_edit != nullptr ? profile_name_edit->get_text().strip_edges() : String();
	profile["endpoint"] = profile_endpoint_edit != nullptr ? profile_endpoint_edit->get_text().strip_edges() : String();
	profile["api_style"] = profile_style_select != nullptr && profile_style_select->get_selected() == 1 ? String("anthropic") : String("openai");
	if (profile_key_edit != nullptr && !profile_key_edit->get_text().strip_edges().is_empty()) {
		profile["api_key"] = profile_key_edit->get_text().strip_edges();
	}
	profile["model"] = profile_model_edit != nullptr ? profile_model_edit->get_text().strip_edges() : String();
	profile["activate"] = true;
	const Dictionary saved = host->llm_upsert_provider(profile);
	if (!bool(saved.get("ok", false))) {
		profile_status_label->set_text(String(saved.get("message", TTR("Could not save this provider."))));
		return;
	}
	const String route = String(saved.get("route", profile["route"]));
	profile_editing_route = route;
	profile_status_label->set_text(bool(saved.get("routable", false))
			? vformat(TTR("Saved %s"), route)
			: vformat(TTR("Saved %s, but it cannot route yet: %s"), route, String(saved.get("reason", ""))));
	_fill_profile_form(route);
	_rebuild_profile_rows();
	provider_model_lists = _load_provider_model_lists();
	_sync_provider_ui(host->llm_describe());
}

void AgentDock::_on_profile_delete_pressed() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || profile_status_label == nullptr) {
		return;
	}
	if (profile_editing_route.is_empty()) {
		profile_status_label->set_text(TTR("Select a saved provider first."));
		return;
	}
	const Dictionary removed = host->llm_delete_provider(profile_editing_route);
	profile_status_label->set_text(bool(removed.get("ok", false))
			? vformat(TTR("Deleted %s"), profile_editing_route)
			: String(removed.get("message", TTR("Could not delete this provider"))));
	profile_editing_route = String();
	_fill_profile_form(String());
	if (profile_form != nullptr) {
		profile_form->set_visible(false);
	}
	_rebuild_profile_rows();
	provider_model_lists = _load_provider_model_lists();
	_sync_provider_ui(host->llm_describe());
}

void AgentDock::_update_provider_endpoint_hint() {
	if (provider_endpoint_hint == nullptr) {
		return;
	}
	const String base = _provider_base_url();
	if (base.is_empty()) {
		provider_endpoint_hint->set_text(TTR("After you enter a base URL, the actual chat and model catalog URLs appear here."));
		return;
	}
	const String style = _selected_provider_style();
	provider_endpoint_hint->set_text(vformat(
			TTR("Chat request: %s\nModel catalog: %s"),
			llm_chat_endpoint(base, style), llm_models_endpoint(base)));
}

void AgentDock::_update_provider_key_status() {
	if (provider_key_status == nullptr || provider_key_edit == nullptr) {
		return;
	}
	const LlmProviderInfo *provider = find_llm_provider(_selected_provider_id());
	if (provider == nullptr) {
		if (provider_key_required_check != nullptr && provider_key_required_check->is_pressed()) {
			provider_key_status->set_text(TTR("Marked as not requiring an API key."));
			provider_key_status->set_modulate(kOkGreenAlt);
			return;
		}
		const String typed = provider_key_edit->get_text().strip_edges();
		if (!typed.is_empty()) {
			provider_key_status->set_text(TTR("The API key entered here will be used."));
			provider_key_status->set_modulate(kOkGreenAlt);
			return;
		}
		if (saved_key_set && saved_provider_id == "custom") {
			provider_key_status->set_text(TTR("A key is saved; leave empty to reuse it."));
			provider_key_status->set_modulate(kOkGreenAlt);
			return;
		}
		provider_key_status->set_text(TTR("Enter an API key; local services can enable No API Key."));
		provider_key_status->set_modulate(kWarnAmberSoft);
		return;
	}
	const String typed = provider_key_edit->get_text().strip_edges();
	if (!typed.is_empty()) {
		provider_key_status->set_text(TTR("The API key entered here will be used."));
		provider_key_status->set_modulate(kOkGreenAlt);
		return;
	}
	if (saved_key_set && saved_provider_id == provider->id) {
		provider_key_status->set_text(TTR("A key is saved; leave empty to reuse it."));
		provider_key_status->set_modulate(kOkGreenAlt);
		return;
	}
	if (!provider->key_env.is_empty() && OS::get_singleton() != nullptr &&
			!OS::get_singleton()->get_environment(provider->key_env).is_empty()) {
		provider_key_status->set_text(vformat(TTR("Detected the environment variable %s."), provider->key_env));
		provider_key_status->set_modulate(kOkGreenAlt);
		return;
	}
	if (!provider->requires_key) {
		provider_key_status->set_text(TTR("Local service does not need an API key."));
		provider_key_status->set_modulate(kOkGreenAlt);
		return;
	}
	provider_key_status->set_text(vformat(
			TTR("Environment variable not found. Enter an API key or set %s."), provider->key_env));
	provider_key_status->set_modulate(kWarnAmberSoft);
}

void AgentDock::_toggle_provider_advanced(bool p_enabled) {
	if (provider_advanced_box != nullptr) {
		provider_advanced_box->set_visible(p_enabled);
	}
}

String AgentDock::_provider_request_key(const LlmProviderInfo *p_provider) const {
	const String typed = provider_key_edit != nullptr ? provider_key_edit->get_text().strip_edges() : String();
	if (!typed.is_empty()) {
		return typed;
	}
	if (p_provider == nullptr) {
		if (saved_key_set && saved_provider_id == "custom") {
			EditorSettings *settings = EditorSettings::get_singleton();
			if (settings != nullptr && settings->has_setting("agent/llm/api_key")) {
				const String saved = String(settings->get_setting("agent/llm/api_key")).strip_edges();
				if (!saved.is_empty()) {
					return saved;
				}
			}
		}
		return String();
	}
	if (saved_key_set && saved_provider_id == p_provider->id) {
		EditorSettings *settings = EditorSettings::get_singleton();
		if (settings != nullptr && settings->has_setting("agent/llm/api_key")) {
			const String saved = String(settings->get_setting("agent/llm/api_key")).strip_edges();
			if (!saved.is_empty()) {
				return saved;
			}
		}
	}
	if (!p_provider->key_env.is_empty() && OS::get_singleton() != nullptr) {
		return OS::get_singleton()->get_environment(p_provider->key_env).strip_edges();
	}
	return String();
}

void AgentDock::_update_provider_request_buttons() {
	const bool busy = provider_model_request_busy || provider_chat_request_busy;
	if (provider_fetch_models != nullptr) {
		provider_fetch_models->set_disabled(busy);
	}
	if (provider_test_chat != nullptr) {
		provider_test_chat->set_disabled(busy);
	}
}

void AgentDock::_fetch_provider_models() {
	const String provider_id = _selected_provider_id();
	const LlmProviderInfo *provider = find_llm_provider(provider_id);
	if (provider_model_request == nullptr) {
		return;
	}
	if (provider_model_request_busy) {
		provider_model_status->set_text(TTR("Fetching models..."));
		return;
	}
	const String base = _provider_base_url();
	if (base.is_empty() || (!base.begins_with("http://") && !base.begins_with("https://"))) {
		provider_model_status->set_text(TTR("Enter the API base URL first (http:// or https://)."));
		return;
	}
	const String key = _provider_request_key(provider);
	const bool needs_key = provider != nullptr
			? provider->requires_key
			: (provider_key_required_check == nullptr || !provider_key_required_check->is_pressed());
	if (needs_key && key.is_empty()) {
		provider_model_status->set_text(provider != nullptr
				? vformat(TTR("Fetching models requires an API key: enter one or set %s."), provider->key_env)
				: TTR("Fetching models requires an API key; local services can enable No API Key."));
		return;
	}
	const String url = llm_models_endpoint(base);
	PackedStringArray headers;
	headers.push_back(String::utf8("Accept: application/json"));
	if (_selected_provider_style() == "anthropic") {
		headers.push_back(String::utf8("x-api-key: ") + key);
		headers.push_back(String::utf8("anthropic-version: 2023-06-01"));
	} else if (!key.is_empty()) {
		headers.push_back(String::utf8("Authorization: Bearer ") + key);
	}
	const Error error = provider_model_request->request(url, headers, HTTPClient::METHOD_GET);
	if (error != OK) {
		provider_model_status->set_text(vformat(TTR("Could not start the model request (error %d)."), int(error)));
		return;
	}
	provider_model_request_busy = true;
	_update_provider_request_buttons();
	provider_model_status->set_text(vformat(TTR("Fetching models from %s..."), url));
}

void AgentDock::_on_provider_models_fetched(int p_result, int p_code, const PackedStringArray &p_headers, const PackedByteArray &p_body) {
	provider_model_request_busy = false;
	_update_provider_request_buttons();
	if (provider_model_status == nullptr) {
		return;
	}
	if (p_result != HTTPRequest::RESULT_SUCCESS) {
		provider_model_status->set_text(vformat(TTR("Failed to fetch models: network error (%d)."), p_result));
		return;
	}
	if (p_code < 200 || p_code >= 300) {
		String detail = p_body.is_empty() ? String() : String::utf8((const char *)p_body.ptr(), p_body.size());
		detail = detail.strip_edges();
		if (detail.length() > 160) {
			detail = detail.substr(0, 160) + TTR("...");
		}
		provider_model_status->set_text(vformat(TTR("Failed to fetch models: request returned %d %s"), p_code, detail));
		return;
	}
	const String body_text = p_body.is_empty() ? String() : String::utf8((const char *)p_body.ptr(), p_body.size());
	const Variant parsed = JSON::parse_string(body_text);
	if (parsed.get_type() != Variant::DICTIONARY) {
		provider_model_status->set_text(TTR("Failed to fetch models: the server returned an invalid object."));
		return;
	}
	const Dictionary root = parsed;
	Array items;
	if (root.has("data") && root["data"].get_type() == Variant::ARRAY) {
		items = root["data"];
	} else if (root.has("models") && root["models"].get_type() == Variant::ARRAY) {
		items = root["models"];
	}
	const String provider_id = _selected_provider_id();
	Array fetched;
	Array seen;
	Dictionary learned_reasoning;
	for (int i = 0; i < items.size(); i++) {
		String id;
		if (items[i].get_type() == Variant::DICTIONARY) {
			const Dictionary item = items[i];
			if (item.has("id")) {
				id = String(item["id"]);
			} else if (item.has("name")) {
				id = String(item["name"]);
			}
			// Non-standard, but some gateways do publish reasoning levels on
			// /v1/models. Accept the shapes seen in the wild instead of assuming
			// every provider hides it.
			Array efforts;
			String default_effort;
			auto read_efforts = [&](const Variant &p_value) {
				if (p_value.get_type() == Variant::ARRAY) {
					const Array levels = p_value;
					for (int level = 0; level < levels.size(); level++) {
						String effort;
						if (levels[level].get_type() == Variant::DICTIONARY) {
							const Dictionary entry = levels[level];
							effort = String(entry.get("id", entry.get("name", String()))).strip_edges();
						} else {
							effort = String(levels[level]).strip_edges();
						}
						if (!effort.is_empty() && !efforts.has(effort)) {
							efforts.push_back(effort);
						}
					}
				} else if (p_value.get_type() == Variant::STRING) {
					const String packed = String(p_value);
					for (const String &part : packed.split(",")) {
						const String trimmed = part.strip_edges();
						if (!trimmed.is_empty() && !efforts.has(trimmed)) {
							efforts.push_back(trimmed);
						}
					}
				}
			};
			read_efforts(item.get("reasoning_efforts", Variant()));
			read_efforts(item.get("reasoningEfforts", Variant()));
			if (item.has("reasoning") && item["reasoning"].get_type() == Variant::DICTIONARY) {
				const Dictionary reasoning = item["reasoning"];
				read_efforts(reasoning.get("efforts", Variant()));
				default_effort = String(reasoning.get("defaultEffort", reasoning.get("default_effort", String()))).strip_edges();
			}
			if (item.has("capabilities") && item["capabilities"].get_type() == Variant::DICTIONARY) {
				const Dictionary capabilities = item["capabilities"];
				if (capabilities.has("reasoning") && capabilities["reasoning"].get_type() == Variant::DICTIONARY) {
					const Dictionary reasoning = capabilities["reasoning"];
					read_efforts(reasoning.get("efforts", Variant()));
					if (default_effort.is_empty()) {
						default_effort = String(reasoning.get("defaultEffort", reasoning.get("default_effort", String()))).strip_edges();
					}
				}
			}
			if (default_effort.is_empty()) {
				default_effort = String(item.get("default_reasoning_effort", item.get("defaultReasoningEffort", String()))).strip_edges();
			}
			if (!efforts.is_empty()) {
				Dictionary reasoning_entry;
				reasoning_entry["efforts"] = efforts;
				reasoning_entry["default"] = default_effort;
				const String catalog_key = provider_id.is_empty() ? id : provider_id + String::utf8("/") + id;
				model_reasoning_catalog[catalog_key] = reasoning_entry;
				learned_reasoning[catalog_key] = reasoning_entry;
			}
		} else if (items[i].get_type() == Variant::STRING) {
			id = String(items[i]);
		}
		id = id.strip_edges();
		if (id.is_empty() || seen.has(id)) {
			continue;
		}
		seen.push_back(id);
		fetched.push_back(id);
	}
	if (!learned_reasoning.is_empty()) {
		EditorSettings *reasoning_settings = EditorSettings::get_singleton();
		if (reasoning_settings != nullptr) {
			Dictionary stored = reasoning_settings->has_setting("agent/llm/model_reasoning")
					? Dictionary(reasoning_settings->get_setting("agent/llm/model_reasoning"))
					: Dictionary();
			for (const KeyValue<Variant, Variant> &entry : learned_reasoning) {
				stored[entry.key] = entry.value;
			}
			reasoning_settings->set_setting("agent/llm/model_reasoning", stored);
		}
	}
	const LlmProviderInfo *provider = find_llm_provider(provider_id);
	if (fetched.is_empty() || provider_id.is_empty()) {
		provider_model_status->set_text(TTR("The server returned no models; check the URL, key, and permissions."));
		return;
	}
	String selected;
	if (provider_new_model_edit != nullptr) {
		selected = provider_new_model_edit->get_text().strip_edges();
	}
	if (selected.is_empty()) {
		const Vector<int> selected_items = provider_model_list->get_selected_items();
		if (!selected_items.is_empty()) {
			selected = provider_model_list->get_item_text(selected_items[0]);
		}
	}
	Array merged = fetched.duplicate();
	for (int i = 0; i < provider_model_list->get_item_count(); i++) {
		const String current = provider_model_list->get_item_text(i);
		if (!seen.has(current) && (provider == nullptr || !provider->models.has(current))) {
			seen.push_back(current);
			merged.push_back(current);
		}
	}
	provider_fetched_models[provider_id] = fetched.duplicate();
	provider_model_lists[provider_id] = merged;
	_load_provider_models(provider_id, selected);
	provider_model_status->set_text(vformat(
			TTR("Fetched %d models; save to write them to the configuration."), fetched.size()));
}

void AgentDock::_show_add_model_row() {
	if (provider_new_model_edit == nullptr) {
		return;
	}
	provider_new_model_edit->set_visible(true);
	provider_add_model_confirm->set_visible(true);
	provider_new_model_edit->grab_focus();
}

void AgentDock::_add_provider_model() {
	const String model = provider_new_model_edit->get_text().strip_edges();
	if (model.is_empty()) {
		provider_model_status->set_text(TTR("Enter a model id first, or choose a model from the list above."));
		return;
	}
	int index = -1;
	for (int i = 0; i < provider_model_list->get_item_count(); i++) {
		if (provider_model_list->get_item_text(i) == model) {
			index = i;
			break;
		}
	}
	if (index < 0) {
		index = provider_model_list->add_item(model);
		provider_model_list->set_item_tooltip(index, model);
	}
	provider_model_list->select(index);
	provider_model_status->set_text(vformat(TTR("Current model: %s"), model));
	const String provider_id = _selected_provider_id();
	if (!provider_id.is_empty()) {
		Array models;
		for (int i = 0; i < provider_model_list->get_item_count(); i++) {
			models.push_back(provider_model_list->get_item_text(i));
		}
		provider_model_lists[provider_id] = models;
	}
}

void AgentDock::_test_provider_chat() {
	if (provider_chat_request == nullptr || provider_model_status == nullptr) {
		return;
	}
	if (provider_chat_request_busy) {
		provider_model_status->set_text(TTR("Testing the chat..."));
		return;
	}
	const String base = _provider_base_url();
	if (base.is_empty() || (!base.begins_with("http://") && !base.begins_with("https://"))) {
		provider_model_status->set_text(TTR("Enter the API base URL first (http:// or https://)."));
		return;
	}
	const LlmProviderInfo *provider = find_llm_provider(_selected_provider_id());
	const String style = _selected_provider_style();
	String model = provider_new_model_edit != nullptr ? provider_new_model_edit->get_text().strip_edges() : String();
	if (model.is_empty() && provider_model_list != nullptr) {
		const Vector<int> selected_items = provider_model_list->get_selected_items();
		if (!selected_items.is_empty()) {
			model = provider_model_list->get_item_text(selected_items[0]);
		}
	}
	if (model.is_empty() && provider != nullptr) {
		model = provider->default_model;
	}
	if (model.is_empty()) {
		provider_model_status->set_text(TTR("Choose or enter a model id before testing the chat."));
		return;
	}
	const String key = _provider_request_key(provider);
	const bool needs_key = provider != nullptr
			? provider->requires_key
			: (provider_key_required_check == nullptr || !provider_key_required_check->is_pressed());
	if (needs_key && key.is_empty()) {
		provider_model_status->set_text(TTR("Testing the chat requires an API key; local services can enable No API Key."));
		return;
	}

	Dictionary body;
	body["model"] = model;
	Array messages;
	Dictionary message;
	message["role"] = "user";
	message["content"] = "ping";
	messages.push_back(message);
	body["messages"] = messages;
	if (style == "anthropic") {
		body["max_tokens"] = 16;
	} else {
		body["max_tokens"] = 16;
		body["stream"] = false;
	}
	const String url = llm_chat_endpoint(base, style);
	PackedStringArray headers;
	headers.push_back(String::utf8("Content-Type: application/json"));
	headers.push_back(String::utf8("Accept: application/json"));
	if (style == "anthropic") {
		headers.push_back(String::utf8("x-api-key: ") + key);
		headers.push_back(String::utf8("anthropic-version: 2023-06-01"));
	} else if (!key.is_empty()) {
		headers.push_back(String::utf8("Authorization: Bearer ") + key);
	}
	const Error error = provider_chat_request->request(url, headers, HTTPClient::METHOD_POST, JSON::stringify(body));
	if (error != OK) {
		provider_model_status->set_text(vformat(TTR("Could not start the test request (error %d)."), int(error)));
		return;
	}
	provider_chat_request_busy = true;
	_update_provider_request_buttons();
	provider_model_status->set_text(vformat(TTR("Testing %s (model %s)..."), url, model));
}

void AgentDock::_on_provider_chat_tested(int p_result, int p_code, const PackedStringArray &p_headers, const PackedByteArray &p_body) {
	provider_chat_request_busy = false;
	_update_provider_request_buttons();
	if (provider_model_status == nullptr) {
		return;
	}
	if (p_result != HTTPRequest::RESULT_SUCCESS) {
		provider_model_status->set_text(vformat(TTR("Chat test failed: network error (%d)."), p_result));
		return;
	}
	const String body_text = p_body.is_empty() ? String() : String::utf8((const char *)p_body.ptr(), p_body.size());
	if (p_code < 200 || p_code >= 300) {
		String detail = body_text.strip_edges();
		if (detail.length() > 240) {
			detail = detail.substr(0, 240) + TTR("...");
		}
		provider_model_status->set_text(vformat(
				TTR("Test failed: request returned %d; URL %s; %s"),
				p_code, llm_chat_endpoint(_provider_base_url(), _selected_provider_style()), detail));
		return;
	}
	const String trimmed_body = body_text.strip_edges();
	const bool looks_stream = trimmed_body.begins_with("event:") || trimmed_body.begins_with("data:");
	Variant parsed;
	if (!looks_stream) {
		parsed = JSON::parse_string(body_text);
	}
	String reply;
	if (looks_stream) {
		reply = TTR("(server returned a streaming response)");
	} else if (parsed.get_type() == Variant::DICTIONARY) {
		const Dictionary root = parsed;
		if (root.has("choices") && root["choices"].get_type() == Variant::ARRAY) {
			const Array choices = root["choices"];
			if (!choices.is_empty() && choices[0].get_type() == Variant::DICTIONARY) {
				const Dictionary choice = choices[0];
				const Dictionary msg = choice.get("message", Dictionary());
				reply = String(msg.get("content", ""));
			}
		} else if (root.has("content") && root["content"].get_type() == Variant::ARRAY) {
			const Array blocks = root["content"];
			for (int i = 0; i < blocks.size(); i++) {
				if (blocks[i].get_type() == Variant::DICTIONARY) {
					const Dictionary block = blocks[i];
					reply += String(block.get("text", ""));
				}
			}
		}
	}
	reply = reply.strip_edges();
	if (reply.is_empty()) {
		reply = TTR("(the model returned an empty body)");
	}
	if (reply.length() > 80) {
		reply = reply.substr(0, 80) + TTR("...");
	}
	provider_model_status->set_text(vformat(
			TTR("Connected: returned %d; model reply: %s"), p_code, reply));
}

Dictionary AgentDock::_load_provider_model_lists() const {
	Dictionary out;
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		const Dictionary info = host->llm_providers();
		const Array groups = info.get("groups", Array());
		for (int i = 0; i < groups.size(); i++) {
			if (groups[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary group = groups[i];
			const String route = String(group.get("route", "")).strip_edges();
			if (route.is_empty()) {
				continue;
			}
			out[route] = Array(group.get("models", Array())).duplicate(true);
		}
		if (!out.is_empty()) {
			return out;
		}
	}
	// Pre-migration fallback: the legacy provider_models dictionary.
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings != nullptr && settings->has_setting("agent/llm/provider_models")) {
		const Variant value = settings->get_setting("agent/llm/provider_models");
		if (value.get_type() == Variant::DICTIONARY) {
			out = value;
		}
	}
	return out;
}

void AgentDock::_save_provider_model_lists() {
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings == nullptr || provider_model_list == nullptr) {
		return;
	}
	const String provider_id = _selected_provider_id();
	if (provider_id.is_empty()) {
		return;
	}
	Array models;
	for (int i = 0; i < provider_model_list->get_item_count(); i++) {
		models.push_back(provider_model_list->get_item_text(i));
	}
	provider_model_lists[provider_id] = models;
	settings->set_setting("agent/llm/provider_models", provider_model_lists);
	// G-DSH2: keep the profile store in sync so the cross-provider picker sees
	// the same catalog the manager dialog just saved.
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		Dictionary profile;
		profile["route"] = provider_id;
		profile["models"] = models;
		profile["activate"] = false;
		host->llm_upsert_provider(profile);
	}
}

void AgentDock::_open_models_dialog() {
	if (models_dialog == nullptr) {
		return;
	}
	if (provider_model_lists.is_empty()) {
		provider_model_lists = _load_provider_model_lists();
	}
	VBoxContainer *provider_rows = Object::cast_to<VBoxContainer>(models_dialog->find_child("LLMModelProviderRows", true, false));
	if (provider_rows != nullptr) {
		while (provider_rows->get_child_count() > 0) {
			Node *child = provider_rows->get_child(0);
			provider_rows->remove_child(child);
			child->queue_free();
		}
		AgentHost *host = AgentHost::get_singleton();
		if (host != nullptr) {
			const Dictionary info = host->llm_providers();
			const Array routes = info.get("routes", Array());
			const String active = String(info.get("active", String())).strip_edges();
			for (int i = 0; i < routes.size(); i++) {
				if (routes[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary route = routes[i];
				const String route_id = String(route.get("route", "")).strip_edges();
				if (route_id.is_empty()) {
					continue;
				}
				const String label = String(route.get("display_name", route_id));
				Button *row = _make_agent_menu_model_row(label.is_empty() ? route_id : label, route_id == active);
				row->set_name("LLMModelProviderRow" + itos(i));
				row->set_tooltip_text(route_id);
				row->connect("pressed", callable_mp(this, &AgentDock::_on_profile_row_pressed).bind(route_id));
				provider_rows->add_child(row);
			}
			if (provider_rows->get_child_count() == 0) {
				Label *empty = memnew(Label);
				empty->set_name("LLMModelProviderEmpty");
				empty->set_text(TTR("No providers saved yet."));
				empty->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
				empty->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
				empty->add_theme_color_override("font_color", kAgentMuted);
				provider_rows->add_child(empty);
			}
		}
	}
	models_dialog->popup_centered(Size2i(700, 600));
}

void AgentDock::_sync_theme_from_settings() {
	const String theme_id = EditorAtmosphere::current_style();
	_apply_ui_theme(_agent_theme_index(theme_id), false);
}

void AgentDock::_apply_ui_theme(int p_theme, bool p_persist) {
	const int next_theme = CLAMP(p_theme, 0, kAgentThemeCount - 1);
	const bool style_changed = next_theme != ui_theme_id;
	ui_theme_id = next_theme;
	const String style_id = _agent_theme_id(ui_theme_id);
	const bool token_theme = EditorAtmosphere::has_editor_spec(style_id);
	EditorAtmosphere::EditorSpec spec;
	if (token_theme) {
		spec = EditorAtmosphere::get_editor_spec(style_id);
	}
	const bool custom = ui_theme_id != 0 && !token_theme;
	const EditorAtmosphere::Palette palette = EditorAtmosphere::get_palette(style_id);
	const Color accent = token_theme ? spec.accent :
			(custom ? (style_id == "sakura" ? palette.glow : palette.accent) : kAgentAccent);
	const Color surface = token_theme ? spec.surface_mantle : (custom ? palette.surface : kAgentPanel);
	const Color surface_alt = token_theme ? spec.surface_raised : (custom ? palette.surface_alt : kAgentPanel2);

	// Rebuild the dock theme so every inherited surface, not only the header
	// and composer, follows the same palette as the rest of the editor.
	set_theme(_make_agent_theme(style_id));

	if (atmosphere != nullptr) {
		atmosphere->set_mode(ui_theme_id);
	}
	if (ui_theme_select != nullptr && ui_theme_select->get_selected() != ui_theme_id) {
		ui_theme_select->select(ui_theme_id);
	}
	if (theme_preview_atmosphere != nullptr) {
		theme_preview_atmosphere->set_mode(ui_theme_id);
	}
	if (theme_preview_panel != nullptr) {
		Ref<StyleBoxFlat> preview_style = _agent_stylebox(
				(custom || token_theme) ? surface_alt : kAgentPanel2,
				(custom || token_theme) ? Color(accent.r, accent.g, accent.b, 0.62f) : kAgentBorder,
				10, 0, 1);
		theme_preview_panel->add_theme_style_override("panel", preview_style);
	}
	if (theme_preview_title != nullptr) {
		theme_preview_title->set_text(EditorAtmosphere::display_name(style_id));
	}
	if (theme_preview_desc != nullptr) {
		switch (ui_theme_id) {
			case 1:
				theme_preview_desc->set_text(TTR("Quiet midnight chrome, a sparse star field and one cool accent. Opaque docks keep every label readable."));
				break;
			case 2:
				theme_preview_desc->set_text(TTR("Deep-water slate with a soft surface line, faint caustics and sparse bubbles. Opaque docks keep labels readable."));
				break;
			case 3:
				theme_preview_desc->set_text(TTR("Ink-black manga paper with a hot-magenta accent, a hard panel edge, sparse screentone and drifting petals."));
				break;
			case 4:
				theme_preview_desc->set_text(TTR("Tokyo Night navy: calm slate surfaces, cyan selection and violet syntax, with one quiet horizon glow."));
				break;
			case 5:
				theme_preview_desc->set_text(TTR("Rosé Pine warmth: charcoal-plum surfaces, copper and rose accents, muted syntax colours and a soft hearth wash."));
				break;
			case 6:
				theme_preview_desc->set_text(TTR("Nord polar slate: blue-grey surfaces, frost-cyan selection, sage syntax and a slow aurora veil."));
				break;
			case 7:
				theme_preview_desc->set_text(TTR("Kanagawa sumi ink: deep indigo paper, wave-gold accents, vermilion highlights and raked-garden ripples."));
				break;
			default:
				theme_preview_desc->set_text(TTR("Static surfaces for long editing sessions; the action accent stays blue."));
				break;
		}
	}

	if (header_panel != nullptr) {
		if (token_theme) {
			Ref<StyleBoxFlat> header_style = _agent_stylebox(spec.surface_mantle, spec.border, 0, 0, 0);
			header_style->set_border_width(SIDE_BOTTOM, 1);
			header_style->set_border_color(spec.border);
			header_style->set_content_margin(SIDE_LEFT, 10);
			header_style->set_content_margin(SIDE_RIGHT, 8);
			header_style->set_content_margin(SIDE_TOP, 0);
			header_style->set_content_margin(SIDE_BOTTOM, 0);
			header_panel->add_theme_style_override("panel", header_style);
		} else {
			Color header_bg = custom ? surface : kAgentPanel;
			header_bg.a = 1.0f;
			Ref<StyleBoxFlat> header_style = _agent_stylebox(
					header_bg,
					custom ? Color(accent.r, accent.g, accent.b, 0.36f) : kAgentBorder, 0, 2, 0);
			header_style->set_border_width(SIDE_BOTTOM, 1);
			header_style->set_border_color(custom
					? Color(accent.r, accent.g, accent.b, 0.58f) : kAgentBorder);
			header_panel->add_theme_style_override("panel", header_style);
		}
	}

	if (dock_resize_handle != nullptr) {
		AgentDockResizeHandle *handle = static_cast<AgentDockResizeHandle *>(dock_resize_handle);
		if (handle != nullptr) {
			if (token_theme) {
				handle->set_palette(Color(spec.border.r, spec.border.g, spec.border.b, 0.80f), spec.accent);
			} else if (custom) {
				handle->set_palette(Color(accent.r, accent.g, accent.b, 0.72f), accent);
			} else {
				handle->set_palette(Color(kAgentBorder.r, kAgentBorder.g, kAgentBorder.b, 0.72f), kAgentAccent);
			}
		}
	}

	if (chat_composer != nullptr) {
		if (token_theme) {
			Ref<StyleBoxFlat> composer_style = _agent_stylebox(
					spec.surface_base, spec.border, kRadiusLg, 10, 1);
			composer_style->set_shadow_color(kScrimSoft);
			composer_style->set_shadow_size(4);
			composer_style->set_shadow_offset(Vector2(0, 2));
			chat_composer->add_theme_style_override("panel", composer_style);
		} else {
			Color composer_bg = custom ? surface_alt : kAgentPanel;
			composer_bg.a = 1.0f;
			Ref<StyleBoxFlat> composer_style = _agent_stylebox(
					composer_bg,
					custom ? Color(accent.r, accent.g, accent.b, 0.42f) : kAgentBorder,
					14, 10, 1);
			composer_style->set_shadow_color(custom
					? Color(accent.r, accent.g, accent.b, 0.12f) : kScrimSoft);
			composer_style->set_shadow_size(custom ? 6 : 3);
			composer_style->set_shadow_offset(Vector2(0, 2));
			chat_composer->add_theme_style_override("panel", composer_style);
		}
	}

	if (chat_send != nullptr) {
		if (token_theme) {
			Ref<StyleBoxFlat> send_normal = _agent_stylebox(accent, accent, 17, 0, 0);
			send_normal->set_corner_radius_all(17);
			send_normal->set_shadow_color(Color(accent.r, accent.g, accent.b, 0.18f));
			send_normal->set_shadow_size(3);
			Ref<StyleBoxFlat> send_hover = _agent_stylebox(spec.accent_hover, spec.accent_hover, 17, 0, 0);
			send_hover->set_corner_radius_all(17);
			send_hover->set_shadow_color(Color(accent.r, accent.g, accent.b, 0.26f));
			send_hover->set_shadow_size(4);
			Ref<StyleBoxFlat> send_pressed = _agent_stylebox(spec.accent_pressed, spec.accent_pressed, 17, 0, 0);
			send_pressed->set_corner_radius_all(17);
			Ref<StyleBoxFlat> send_disabled = _agent_stylebox(spec.surface_hover, spec.border, 17, 0, 0);
			send_disabled->set_corner_radius_all(17);
			chat_send->add_theme_style_override("normal", send_normal);
			chat_send->add_theme_style_override("hover", send_hover);
			chat_send->add_theme_style_override("pressed", send_pressed);
			chat_send->add_theme_style_override("disabled", send_disabled);
			const Color send_fg = accent.get_luminance() > 0.52f ? spec.surface_sunken : kWhite;
			chat_send->add_theme_color_override("font_color", send_fg);
			chat_send->add_theme_color_override("font_hover_color", send_fg);
			chat_send->add_theme_color_override("font_pressed_color", send_fg);
			chat_send->add_theme_color_override("font_disabled_color", spec.text_disabled);
		} else {
			const Color send_bg = custom ? accent.darkened(0.52f) : kAccentDeep;
			const Color send_bg_hover = custom ? accent.darkened(0.34f) : kAccentMid;
			const Color send_bg_pressed = custom ? accent.darkened(0.64f) : kAccentDark;
			const Color send_border = custom ? accent.lightened(0.12f) : Color(0.4157f, 0.6000f, 0.9647f, 0.55f);
			Ref<StyleBoxFlat> send_normal = _agent_stylebox(send_bg, send_border, 17, 0, 1);
			send_normal->set_shadow_color(Color(accent.r, accent.g, accent.b, 0.16f));
			send_normal->set_shadow_size(3);
			Ref<StyleBoxFlat> send_hover = _agent_stylebox(send_bg_hover, send_border.lightened(0.15f), 17, 0, 1);
			send_hover->set_shadow_color(Color(accent.r, accent.g, accent.b, 0.24f));
			send_hover->set_shadow_size(4);
			Ref<StyleBoxFlat> send_pressed = _agent_stylebox(send_bg_pressed, send_border.darkened(0.12f), 17, 0, 1);
			Ref<StyleBoxFlat> send_disabled = _agent_stylebox(
					Color(0.20f, 0.22f, 0.26f), Color(0.24f, 0.26f, 0.31f), 17, 0, 1);
			send_normal->set_corner_radius_all(17);
			send_hover->set_corner_radius_all(17);
			send_pressed->set_corner_radius_all(17);
			send_disabled->set_corner_radius_all(17);
			chat_send->add_theme_style_override("normal", send_normal);
			chat_send->add_theme_style_override("hover", send_hover);
			chat_send->add_theme_style_override("pressed", send_pressed);
			chat_send->add_theme_style_override("disabled", send_disabled);
		}
	}

	if (chat_team_badge != nullptr) {
		chat_team_badge->add_theme_color_override("font_color",
				token_theme ? spec.info : (custom ? accent.lightened(0.42f) : kInfoBlueSoft));
	}

	if (p_persist) {
		EditorSettings *settings = EditorSettings::get_singleton();
		if (settings != nullptr) {
			// The global key is authoritative; publish it first so the settings
			// notification sees a consistent style before the legacy key follows.
			settings->set_setting("interface/theme/atmosphere", EditorAtmosphere::display_name(style_id));
			settings->set_setting("agent/ui/theme", style_id);
		}
	}

	if (style_changed) {
		// Cards carry per-instance styleboxes, so they must be rebuilt after the
		// new palette is fully published, not while the old theme is still current.
		callable_mp(this, &AgentDock::_refresh_cards_after_theme).call_deferred();
	}
}

void AgentDock::_refresh_cards_after_theme() {
	AgentHost *host = AgentHost::get_singleton();
	if (chat_cards != nullptr) {
		last_cards_signature = String();
		if (host != nullptr) {
			_render_chat(host);
		}
	}
	if (chat_empty != nullptr) {
		const bool custom_atmosphere = EditorAtmosphere::current_style() != "graphite";
		const float chip_tint = custom_atmosphere ? 0.03f : 0.22f;
		const float chip_border = custom_atmosphere ? 0.16f : 0.34f;
		for (int i = 0; i < 4; i++) {
			Node *chip_node = chat_empty->find_child("ChatEmptyChip" + itos(i), true, false);
			PanelContainer *chip = Object::cast_to<PanelContainer>(chip_node);
			if (chip == nullptr) {
				continue;
			}
			const Color accent = _agent_chip_accent(i);
			chip->add_theme_style_override("panel",
					_agent_stylebox(_agent_tinted_surface(accent, chip_tint),
							_agent_tinted_border(accent, chip_border), 8, 10, 1));
		}
		Node *badge_node = chat_empty->find_child("ChatEmptyBadge", true, false);
		PanelContainer *badge = Object::cast_to<PanelContainer>(badge_node);
		if (badge != nullptr) {
			const Color badge_accent = _agent_chip_accent(0);
			badge->add_theme_style_override("panel",
					_agent_stylebox(_agent_tinted_surface(badge_accent, custom_atmosphere ? 0.06f : 0.18f),
							_agent_tinted_border(badge_accent, custom_atmosphere ? 0.22f : 0.42f), 28, 0, 1));
			if (badge->get_child_count() > 0) {
				Label *badge_text = Object::cast_to<Label>(badge->get_child(0));
				if (badge_text != nullptr) {
					badge_text->add_theme_color_override("font_color", badge_accent.lightened(0.42f));
				}
			}
		}
	}
}

void AgentDock::_on_ui_theme_selected(int p_index) {
	_apply_ui_theme(p_index, true);
}

void AgentDock::_refresh_mcp_page() {
	if (mcp_status_label == nullptr || mcp_server_list == nullptr) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		mcp_status_label->set_text(TTR("Agent host is not available."));
		return;
	}
	const Dictionary config = host->mcp_config_text();
	if (mcp_config_path_label != nullptr) {
		const String path = String(config.get("path", ""));
		mcp_config_path_label->set_text(bool(config.get("exists", false))
				? vformat(TTR("Config: %s"), path)
				: vformat(TTR("Config: %s (not created yet)"), path));
	}
	const Dictionary status = host->mcp_status();
	const Array servers = status.get("servers", Array());
	const bool loaded = bool(status.get("loaded", false));
	int running = 0;
	int tool_count = 0;
	for (int i = 0; i < servers.size(); i++) {
		if (servers[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary server = servers[i];
		if (bool(server.get("running", false))) {
			running += 1;
		}
		tool_count += int(server.get("tools", 0));
	}
	mcp_status_label->set_text(loaded ? vformat(TTR("Loaded: %d server(s), %d remote tool(s)."), running, tool_count) : TTR("Not loaded yet. The first agent turn loads MCP servers."));
	for (int i = mcp_server_list->get_child_count() - 1; i >= 0; i--) {
		Node *child = mcp_server_list->get_child(i);
		mcp_server_list->remove_child(child);
		child->queue_free();
	}
	for (int i = 0; i < servers.size(); i++) {
		if (servers[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary server = servers[i];
		const String server_name = String(server.get("name", "mcp"));
		const String transport = String(server.get("transport", "stdio"));
		const int tools = int(server.get("tools", 0));
		const String error = String(server.get("error", ""));
		const bool is_running = bool(server.get("running", false));
		Label *row = memnew(Label);
		row->set_name(kMcpServerRow);
		row->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
		row->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
		if (is_running && error.is_empty()) {
			row->set_text(vformat(TTR("%s · %s · %d tool(s) · running"), server_name, transport, tools));
			row->add_theme_color_override("font_color", kAgentText);
		} else {
			row->set_text(vformat(TTR("%s · %s · %d tool(s) · %s"), server_name, transport, tools, error.is_empty() ? TTR("stopped") : error));
			row->add_theme_color_override("font_color", kAgentMuted);
		}
		mcp_server_list->add_child(row);
	}
}

void AgentDock::_on_mcp_reload() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	host->mcp_reload();
	_refresh_mcp_page();
}

void AgentDock::_on_mcp_config_open() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || mcp_config_dialog == nullptr || mcp_config_edit == nullptr) {
		return;
	}
	const Dictionary config = host->mcp_config_text();
	mcp_config_edit->set_text(String(config.get("text", "")));
	if (mcp_config_dialog_path != nullptr) {
		mcp_config_dialog_path->set_text(String(config.get("path", "")));
	}
	if (mcp_config_error != nullptr) {
		mcp_config_error->set_text(String());
		mcp_config_error->set_visible(false);
	}
	mcp_config_dialog->popup_centered(Vector2i(720, 600));
	mcp_config_edit->grab_focus();
}

void AgentDock::_on_mcp_config_save() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || mcp_config_edit == nullptr || mcp_config_dialog == nullptr) {
		return;
	}
	const Dictionary saved = host->mcp_save_config(mcp_config_edit->get_text());
	if (!bool(saved.get("ok", false))) {
		if (mcp_config_error != nullptr) {
			mcp_config_error->set_text(String(saved.get("message", TTR("Could not save the MCP config."))));
			mcp_config_error->set_visible(true);
		}
		mcp_config_dialog->popup_centered(Vector2i(720, 600));
		return;
	}
	if (mcp_config_error != nullptr) {
		mcp_config_error->set_text(String());
		mcp_config_error->set_visible(false);
	}
	mcp_config_dialog->hide();
	_refresh_mcp_page();
}

void AgentDock::_open_settings() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || settings_dialog == nullptr) {
		return;
	}
	host->llm_reload_settings();
	const Dictionary described = host->llm_describe();
	provider_model_lists = _load_provider_model_lists();
	_sync_provider_ui(described);
	_rebuild_profile_rows();
	steps_spin->set_value(int(described.get("max_steps", 8)));
	if (context_spin != nullptr) {
		context_spin->set_value(int(described.get("context_tokens", 12000)));
	}
	if (vision_select != nullptr) {
		const String vision_mode = String(described.get("vision_mode", "auto"));
		vision_select->select(vision_mode == "always" ? 1 : (vision_mode == "never" ? 2 : 0));
	}
	if (images_spin != nullptr) {
		images_spin->set_value(int(described.get("max_images_per_step", 4)));
	}
	if (turn_images_spin != nullptr) {
		turn_images_spin->set_value(int(described.get("max_images_per_turn", 0)));
	}
	if (rate_spin != nullptr) {
		rate_spin->set_value(int(described.get("max_requests_per_minute", 0)));
	}
	if (session_budget_spin != nullptr) {
		session_budget_spin->set_value(double(described.get("max_session_cost_usd", 0.0)));
	}
	if (cache_check != nullptr) {
		cache_check->set_pressed(bool(described.get("cache_enabled", false)));
	}
	if (cache_ttl_spin != nullptr) {
		cache_ttl_spin->set_value(int(described.get("cache_ttl_sec", 300)));
	}
	if (cache_entries_spin != nullptr) {
		cache_entries_spin->set_value(int(described.get("cache_max_entries", 32)));
	}
	if (cache_status != nullptr) {
		const Dictionary cache_reply = host->llm_cache_stats();
		const Dictionary cache_stats = cache_reply.get("cache", Dictionary());
		cache_status->set_text(vformat(
				TTR("Cache entries %d, hits %d, misses %d, stores %d, evictions %d, expired %d"),
				int(cache_stats.get("entries", 0)), int(cache_stats.get("hits", 0)),
				int(cache_stats.get("misses", 0)), int(cache_stats.get("stores", 0)),
				int(cache_stats.get("evictions", 0)), int(cache_stats.get("expired", 0))));
	}
	const Dictionary snapshot = host->get_snapshot();
	if (work_mode_select != nullptr) {
		const Dictionary work_mode = snapshot.get("work_mode", Dictionary());
		const String mode = String(work_mode.get("mode", "project"));
		work_mode_select->select(mode == "game" ? 0 : (mode == "engine" ? 1 : 2));
	}
	const String tier = String(snapshot.get("tier", "read-only"));
	int tier_index = 0;
	if (tier == "write") {
		tier_index = 1;
	} else if (tier == "danger") {
		tier_index = 2;
	} else if (tier == "full") {
		tier_index = 3;
	}
	if (tier_select != nullptr) {
		tier_select->select(tier_index);
	}
	if (capability_status != nullptr) {
		capability_status->set_text(_capability_summary(described));
	}
	if (settings_tabs != nullptr) {
		settings_tabs->set_current_tab(0);
	}
	if (ui_theme_select != nullptr) {
		ui_theme_select->select(ui_theme_id);
	}
	_refresh_mcp_page();
	settings_dialog->popup_centered(Vector2i(760, 760));
}

void AgentDock::_refresh_tier_button(const String &p_tier) {
	if (tier_button == nullptr) {
		return;
	}
	const String label = _tier_label(p_tier);
	// MenuButton's flat style draws no arrow on its own, so restore the explicit
	// affordance the tier used to carry. The glyph is decoration outside the
	// translated label; the popup itself is still the menu.
	const String display = label + "  " + String::utf8("⌄");
	if (tier_button->get_text() != display) {
		tier_button->set_text(display);
	}
	tier_button->add_theme_color_override("font_color", _tier_color(p_tier));
	tier_button->set_tooltip_text(vformat(
			TTR("Current agent permission: %s. Reads run automatically; writes follow the selected policy."), label));
	if (tier_select != nullptr) {
		int tier_index = 0;
		if (p_tier == "write") {
			tier_index = 1;
		} else if (p_tier == "danger") {
			tier_index = 2;
		} else if (p_tier == "full") {
			tier_index = 3;
		}
		tier_select->select(tier_index);
	}
}

void AgentDock::_select_tier(int p_id) {
	if (p_id < 0 || p_id > 3) {
		return;
	}
	if (p_id == 3) {
		if (full_tier_dialog != nullptr) {
			full_tier_dialog->popup_centered(Size2i(460, 180));
		}
		return;
	}
	_apply_tier(p_id);
}

void AgentDock::_confirm_full_tier() {
	if (full_tier_dialog != nullptr) {
		full_tier_dialog->hide();
	}
	_apply_tier(3);
}

void AgentDock::_apply_tier(int p_id) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || p_id < 0 || p_id > 3) {
		return;
	}
	const char *tier_names[] = { "read-only", "write", "danger", "full" };
	const Dictionary result = host->set_host_tier(tier_names[p_id]);
	if (!bool(result.get("ok", false))) {
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(TTR("Failed to change permission: %s"),
					_error_message_label(String(result.get("message", "")))));
		}
		return;
	}
	const String applied = String(result.get("tier", tier_names[p_id]));
	_refresh_tier_button(applied);
	if (chat_status != nullptr) {
		chat_status->set_text(vformat(TTR("Switched to %s permission."), _tier_label(applied)));
	}
	refresh(host->get_snapshot());
}

void AgentDock::_save_settings() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const String provider_id = _selected_provider_id();
	const LlmProviderInfo *provider = find_llm_provider(provider_id);
	const String api_style = _selected_provider_style();
	String base = _provider_base_url();
	if (base.is_empty() || (!base.begins_with("http://") && !base.begins_with("https://"))) {
		chat_status->set_text(TTR("The API base URL cannot be empty and must start with http:// or https://."));
		return;
	}
	const String endpoint = llm_chat_endpoint(base, api_style);
	String model = provider_new_model_edit != nullptr ? provider_new_model_edit->get_text().strip_edges() : String();
	if (model.is_empty() && provider_model_list != nullptr) {
		const Vector<int> selected_items = provider_model_list->get_selected_items();
		if (!selected_items.is_empty()) {
			model = provider_model_list->get_item_text(selected_items[0]).strip_edges();
		}
	}
	if (model.is_empty() && provider != nullptr) {
		model = provider->default_model;
	}
	if (model.is_empty()) {
		chat_status->set_text(TTR("Model ID cannot be empty; select one from the list or enter it."));
		return;
	}
	const String fallback_model = fallback_edit != nullptr ? fallback_edit->get_text().strip_edges() : String();
	const String key = provider_key_edit != nullptr ? provider_key_edit->get_text().strip_edges() : String();
	const String effective_key = key.is_empty() ? _provider_request_key(provider) : key;
	const String api_key_env = provider != nullptr ? provider->key_env : String();
	const bool api_key_required = provider != nullptr
			? provider->requires_key
			: (provider_key_required_check == nullptr || !provider_key_required_check->is_pressed());
	const int retry_index = retry_policy_select != nullptr ? retry_policy_select->get_selected() : 0;
	const String retry_policy = retry_index == 2 ? "never" : (retry_index == 1 ? "always" : "default");
	const bool provider_changed = saved_provider_id != provider_id;
	provider_endpoint_edit->set_text(base);

	Dictionary options;
	options["endpoint"] = endpoint;
	options["model"] = model;
	options["fallback_model"] = fallback_model;
	options["provider"] = provider_id;
	options["api_style"] = api_style;
	options["api_key_env"] = api_key_env;
	options["retry_policy"] = retry_policy;
	options["api_key_required"] = api_key_required;
	options["max_steps"] = int(steps_spin->get_value());
	if (context_spin != nullptr) {
		options["context_tokens"] = int(context_spin->get_value());
	}
	if (vision_select != nullptr) {
		const char *vision_modes[] = { "auto", "always", "never" };
		options["vision_mode"] = vision_modes[CLAMP(vision_select->get_selected(), 0, 2)];
	}
	if (images_spin != nullptr) {
		options["max_images_per_step"] = int(images_spin->get_value());
	}
	if (turn_images_spin != nullptr) {
		options["max_images_per_turn"] = int(turn_images_spin->get_value());
	}
	if (rate_spin != nullptr) {
		options["max_requests_per_minute"] = int(rate_spin->get_value());
	}
	if (session_budget_spin != nullptr) {
		options["max_session_cost_usd"] = double(session_budget_spin->get_value());
	}
	if (cache_check != nullptr) {
		options["cache_enabled"] = cache_check->is_pressed();
	}
	if (cache_ttl_spin != nullptr) {
		options["cache_ttl_sec"] = int(cache_ttl_spin->get_value());
	}
	if (cache_entries_spin != nullptr) {
		options["cache_max_entries"] = int(cache_entries_spin->get_value());
	}
	if (!effective_key.is_empty()) {
		options["api_key"] = effective_key;
	} else if (provider_changed || !api_key_required || (!saved_key_set && !api_key_env.is_empty())) {
		// Switching provider must not silently reuse the previous provider's key.
		// Local providers and env-backed keys explicitly clear the stored key.
		options["api_key"] = String();
	}
	const Dictionary result = host->llm_configure(options);
	if (capability_status != nullptr) {
		capability_status->set_text(_capability_summary(result));
	}
	if (work_mode_select != nullptr) {
		const char *work_modes[] = { "game", "engine", "project" };
		const String mode = work_modes[CLAMP(work_mode_select->get_selected(), 0, 2)];
		const Dictionary before = host->work_mode_state();
		if (String(before.get("mode", "project")) != mode) {
			const Dictionary mode_result = host->set_work_mode(mode);
			if (!bool(mode_result.get("ok", false))) {
				chat_status->set_text(vformat(TTR("Failed to switch work mode: %s"), _error_message_label(String(mode_result.get("message", "")))));
			}
		}
	}
	const int tier_index = tier_select != nullptr ? tier_select->get_selected() : 0;
	const char *tier_names[] = { "read-only", "write", "danger", "full" };
	const String tier = tier_names[CLAMP(tier_index, 0, 3)];
	const Dictionary tier_result = host->set_host_tier(tier);
	if (!bool(tier_result.get("ok", false))) {
		chat_status->set_text(vformat(TTR("Failed to change permission: %s"), _error_message_label(String(tier_result.get("message", "")))));
	} else {
		_refresh_tier_button(String(tier_result.get("tier", tier)));
	}
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings != nullptr) {
		settings->set_setting("agent/llm/endpoint", endpoint);
		settings->set_setting("agent/llm/model", model);
		settings->set_setting("agent/llm/fallback_model", fallback_model);
		settings->set_setting("agent/llm/provider", provider_id);
		settings->set_setting("agent/llm/api_style", api_style);
		settings->set_setting("agent/llm/api_key_env", api_key_env);
		settings->set_setting("agent/llm/retry_policy", retry_policy);
		settings->set_setting("agent/llm/api_key_required", api_key_required);
		settings->set_setting("agent/llm/max_steps", int(steps_spin->get_value()));
		if (context_spin != nullptr) {
			settings->set_setting("agent/llm/context_tokens", int(context_spin->get_value()));
		}
		if (vision_select != nullptr) {
			const char *vision_modes[] = { "auto", "always", "never" };
			settings->set_setting("agent/llm/vision_mode", String(vision_modes[CLAMP(vision_select->get_selected(), 0, 2)]));
		}
		if (images_spin != nullptr) {
			settings->set_setting("agent/llm/max_images_per_step", int(images_spin->get_value()));
		}
		if (turn_images_spin != nullptr) {
			settings->set_setting("agent/llm/max_images_per_turn", int(turn_images_spin->get_value()));
		}
		if (rate_spin != nullptr) {
			settings->set_setting("agent/llm/max_requests_per_minute", int(rate_spin->get_value()));
		}
		if (session_budget_spin != nullptr) {
			settings->set_setting("agent/llm/max_session_cost_usd", double(session_budget_spin->get_value()));
		}
		if (cache_check != nullptr) {
			settings->set_setting("agent/llm/cache_enabled", cache_check->is_pressed());
		}
		if (cache_ttl_spin != nullptr) {
			settings->set_setting("agent/llm/cache_ttl_sec", int(cache_ttl_spin->get_value()));
		}
		if (cache_entries_spin != nullptr) {
			settings->set_setting("agent/llm/cache_max_entries", int(cache_entries_spin->get_value()));
		}
		if (!key.is_empty()) {
			// Plain text on disk, same local-only trust boundary as the editor's
			// other credentials; never written to the project or repository.
			settings->set_setting("agent/llm/api_key", key);
		} else if (provider_changed || !api_key_required) {
			// Do not keep a key that belongs to the previous provider.
			settings->set_setting("agent/llm/api_key", String());
		}
		_save_provider_model_lists();
	}
	const bool configured = bool(result.get("configured", false));
	if (default_model_label != nullptr) {
		default_model_label->set_text(model);
	}
	if (configured) {
		chat_status->set_text(vformat(TTR("Model configured: %s / %s."), _provider_display_label(provider_id), model));
	} else {
		chat_status->set_text(TTR("Configuration saved, but an API key or model is still missing; complete it to start chatting."));
	}
	if (models_dialog != nullptr) {
		models_dialog->hide();
	}
	settings_dialog->hide();
	_render_chat(host);
}

void AgentDock::_reload_team_policy() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary mode_result = host->set_work_mode("project");
	Dictionary out = host->team_policy_state();
	if (!bool(mode_result.get("ok", false))) {
		out["ok"] = false;
		out["message"] = _error_message_label(String(mode_result.get("message", TTR("Failed to switch work mode"))));
	} else if (bool(out.get("policy_loaded", false)) && !bool(out.get("policy_valid", false))) {
		out["ok"] = false;
		out["message"] = _error_message_label(String(out.get("error", TTR("Team policy is invalid"))));
	}
	last_role_signature = String();
	if (chat_status != nullptr) {
		if (bool(out.get("ok", false))) {
			chat_status->set_text(vformat(TTR("Team policy reloaded: %d roles, default %s."),
					int(out.get("role_count", 0)), _role_label(String(out.get("default_role", "")))));
		} else {
			chat_status->set_text(vformat(TTR("Team policy reload failed: %s"), _error_message_label(String(out.get("message", out.get("error", ""))))));
		}
	}
	if (settings_dialog != nullptr) {
		settings_dialog->hide();
	}
	last_chat_list_signature = String();
}

void AgentDock::_clear_llm_cache() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary reply = host->llm_cache_clear();
	const Dictionary stats = reply.get("cache", Dictionary());
	if (cache_status != nullptr) {
		cache_status->set_text(vformat(TTR("Cache cleared: %d entries, %d hits, %d misses"),
				int(stats.get("entries", 0)), int(stats.get("hits", 0)), int(stats.get("misses", 0))));
	}
}

} // namespace agent

#endif // TOOLS_ENABLED
