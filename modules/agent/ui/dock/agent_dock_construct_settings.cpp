/**************************************************************************/
/*  agent_dock_construct_settings.cpp                                     */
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

#include "ui/dock/agent_dock_construct_internal.h"

#ifdef TOOLS_ENABLED

namespace agent {

void AgentDock::_build_settings_shell(DockBuildCtx &ctx) {
	provider_ui.model_request = memnew(HTTPRequest);
	provider_ui.model_request->set_name(kLLMModelRequest);
	provider_ui.model_request->set_timeout(15.0);
	provider_ui.model_request->connect("request_completed", callable_mp(this, &AgentDock::_on_provider_models_fetched));
	add_child(provider_ui.model_request);

	provider_ui.chat_request = memnew(HTTPRequest);
	provider_ui.chat_request->set_name(kLLMChatTestRequest);
	provider_ui.chat_request->set_timeout(30.0);
	provider_ui.chat_request->connect("request_completed", callable_mp(this, &AgentDock::_on_provider_chat_tested));
	add_child(provider_ui.chat_request);

	HBoxContainer *settings_body = memnew(HBoxContainer);
	settings_body->set_name("LLMSettingsBody");
	settings_body->set_theme_type_variation(ui_theme_variants::gap_variation(12));
	chrome_ui.settings_dialog->add_child(settings_body);

	VBoxContainer *settings_nav = memnew(VBoxContainer);
	settings_nav->set_name("LLMSettingsNav");
	settings_nav->set_custom_minimum_size(Size2(140, 0));
	settings_nav->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	settings_body->add_child(settings_nav);

	Ref<ButtonGroup> settings_nav_group;
	settings_nav_group.instantiate();

	chrome_ui.settings_tabs = memnew(TabContainer);
	chrome_ui.settings_tabs->set_name(kLLMSettingsTabs);
	chrome_ui.settings_tabs->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chrome_ui.settings_tabs->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chrome_ui.settings_tabs->set_custom_minimum_size(Size2(0, 540));
	chrome_ui.settings_tabs->set_tabs_visible(false);
	settings_body->add_child(chrome_ui.settings_tabs);

	auto make_settings_page = [this, settings_nav, settings_nav_group](const String &p_title) -> VBoxContainer * {
		ScrollContainer *scroll = memnew(ScrollContainer);
		scroll->set_name(p_title + "Page");
		scroll->set_v_size_flags(Control::SIZE_EXPAND_FILL);
		chrome_ui.settings_tabs->add_child(scroll);
		VBoxContainer *page = memnew(VBoxContainer);
		page->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		page->set_theme_type_variation(ui_theme_variants::gap_variation(6));
		scroll->add_child(page);
		// TabContainer's content index includes its internal TabBar, so the
		// just-added page is always the last tab, not the child index.
		const int tab_index = chrome_ui.settings_tabs->get_tab_count() - 1;
		chrome_ui.settings_tabs->set_tab_title(tab_index, p_title);
		Button *nav_button = memnew(Button);
		nav_button->set_name("LLMSettingsNav" + itos(tab_index));
		nav_button->set_text(p_title);
		nav_button->set_toggle_mode(true);
		nav_button->set_button_group(settings_nav_group);
		nav_button->set_custom_minimum_size(Size2(0, kListRowMinHeight));
		nav_button->set_text_alignment(HORIZONTAL_ALIGNMENT_LEFT);
		nav_button->set_flat(true);
		nav_button->connect("pressed", callable_mp(chrome_ui.settings_tabs, &TabContainer::set_current_tab).bind(tab_index));
		if (tab_index == 0) {
			nav_button->set_pressed(true);
		}
		settings_nav->add_child(nav_button);
		return page;
	};

	ctx.model_page = make_settings_page(TTR("Model"));
	ctx.model_box = ctx.model_page;
	ctx.chat_box = make_settings_page(TTR("Chat"));
	ctx.advanced_box = make_settings_page(TTR("Mode & Cache"));
	ctx.mcp_box = make_settings_page(TTR("MCP"));
}

void AgentDock::_build_settings_mcp_page(DockBuildCtx &ctx) {
	Label *mcp_hint = memnew(Label);
	mcp_hint->set_text(TTR("MCP servers come from .agent/mcp.json in this project, or user://agent_mcp.json as a fallback. Edit the JSON here; Save & Reload validates it before writing and restarting the servers."));
	mcp_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	mcp_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 14));
	ctx.mcp_box->add_child(mcp_hint);

	mcp_ui.config_path_label = memnew(Label);
	mcp_ui.config_path_label->set_name(kMcpConfigPath);
	mcp_ui.config_path_label->set_autowrap_mode(TextServer::AUTOWRAP_ARBITRARY);
	mcp_ui.config_path_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	ctx.mcp_box->add_child(mcp_ui.config_path_label);

	mcp_ui.status_label = memnew(Label);
	mcp_ui.status_label->set_name(kMcpSettingsStatus);
	mcp_ui.status_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	mcp_ui.status_label->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	ctx.mcp_box->add_child(mcp_ui.status_label);

	HBoxContainer *mcp_actions = memnew(HBoxContainer);
	mcp_actions->set_theme_type_variation(ui_theme_variants::gap_variation(8));
	ctx.mcp_box->add_child(mcp_actions);
	Button *mcp_edit_button = memnew(Button);
	mcp_edit_button->set_name(kMcpConfigEditButton);
	mcp_edit_button->set_text(TTR("Edit config"));
	mcp_edit_button->connect("pressed", callable_mp(this, &AgentDock::_on_mcp_config_open));
	mcp_actions->add_child(mcp_edit_button);
	Button *mcp_reload_button = memnew(Button);
	mcp_reload_button->set_name(kMcpReloadButton);
	mcp_reload_button->set_text(TTR("Reload MCP servers"));
	mcp_reload_button->connect("pressed", callable_mp(this, &AgentDock::_on_mcp_reload));
	mcp_actions->add_child(mcp_reload_button);

	mcp_ui.server_list = memnew(VBoxContainer);
	mcp_ui.server_list->set_name(kMcpServerList);
	mcp_ui.server_list->add_theme_constant_override("separation", 4);
	ctx.mcp_box->add_child(mcp_ui.server_list);

	mcp_ui.config_dialog = memnew(AcceptDialog);
	mcp_ui.config_dialog->set_name(kMcpConfigDialog);
	mcp_ui.config_dialog->set_title(TTR("MCP configuration"));
	mcp_ui.config_dialog->set_hide_on_ok(false);
	mcp_ui.config_dialog->get_ok_button()->set_name(kMcpConfigSaveButton);
	mcp_ui.config_dialog->get_ok_button()->set_text(TTR("Save & Reload"));
	mcp_ui.config_dialog->add_cancel_button(TTR("Cancel"));
	mcp_ui.config_dialog->connect("confirmed", callable_mp(this, &AgentDock::_on_mcp_config_save));
	VBoxContainer *mcp_config_box = memnew(VBoxContainer);
	mcp_config_box->set_custom_minimum_size(Size2(680, 480));
	mcp_config_box->set_theme_type_variation(ui_theme_variants::gap_variation(8));
	mcp_ui.config_dialog->add_child(mcp_config_box);
	Label *mcp_config_hint = memnew(Label);
	mcp_config_hint->set_text(TTR("Either { \"servers\": [...] } or Claude Desktop's { \"mcpServers\": {...} } is accepted. Invalid JSON or missing names/commands are rejected without touching the file."));
	mcp_config_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	mcp_config_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 14));
	mcp_config_box->add_child(mcp_config_hint);
	mcp_ui.config_dialog_path = memnew(Label);
	mcp_ui.config_dialog_path->set_name(kMcpConfigDialogPath);
	mcp_ui.config_dialog_path->set_autowrap_mode(TextServer::AUTOWRAP_ARBITRARY);
	mcp_ui.config_dialog_path->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	mcp_config_box->add_child(mcp_ui.config_dialog_path);
	mcp_ui.config_edit = memnew(TextEdit);
	mcp_ui.config_edit->set_name(kMcpConfigText);
	mcp_ui.config_edit->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	mcp_ui.config_edit->set_custom_minimum_size(Size2(0, 360));
	mcp_ui.config_edit->set_line_wrapping_mode(TextEdit::LINE_WRAPPING_BOUNDARY);
	mcp_ui.config_edit->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	mcp_config_box->add_child(mcp_ui.config_edit);
	mcp_ui.config_error = memnew(Label);
	mcp_ui.config_error->set_name(kMcpConfigError);
	mcp_ui.config_error->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	mcp_ui.config_error->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	mcp_ui.config_error->add_theme_color_override("font_color", Color(0.92f, 0.42f, 0.38f));
	mcp_ui.config_error->set_visible(false);
	mcp_config_box->add_child(mcp_ui.config_error);
	// Parent the editor under the settings window: two sibling exclusive
	// dialogs under /root would fight over the same transient parent.
	chrome_ui.settings_dialog->add_child(mcp_ui.config_dialog);

	Label *model_page_title = memnew(Label);
	model_page_title->set_name(kLLMModelsPageTitle);
	model_page_title->set_text(TTR("Models"));
	model_page_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 23));
	ctx.model_page->add_child(model_page_title);

	Label *model_hint = memnew(Label);
	model_hint->set_text(TTR("Connect a provider once, then switch models and reasoning effort right above the composer."));
	model_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	model_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 14));
	ctx.model_page->add_child(model_hint);

	// DSH Models page: one provider card owns connection details. The model
	// catalog is a second surface, not another wall of labels on this page.
	ctx.provider_card = memnew(PanelContainer);
	ctx.provider_card->set_name(kLLMProviderCard);
}

void AgentDock::_build_settings_provider_card(DockBuildCtx &ctx) {
	Ref<StyleBoxFlat> provider_card_style = _agent_stylebox_unique(
			Color(0.070f, 0.082f, 0.104f, 0.94f), Color(1, 1, 1, 0.075f), 12, 12, 1);
	provider_card_style->set_corner_radius_all(12);
	ctx.provider_card->add_theme_style_override("panel", provider_card_style);
	ctx.model_page->add_child(ctx.provider_card);

	VBoxContainer *provider_card_box = memnew(VBoxContainer);
	provider_card_box->set_name(kLLMProviderCardBody);
	provider_card_box->set_theme_type_variation(ui_theme_variants::gap_variation(7));
	ctx.provider_card->add_child(provider_card_box);

	HBoxContainer *provider_card_head = memnew(HBoxContainer);
	provider_card_head->set_theme_type_variation(ui_theme_variants::gap_variation(8));
	provider_card_box->add_child(provider_card_head);

	Label *provider_card_title = memnew(Label);
	provider_card_title->set_text(TTR("Connection"));
	provider_card_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	provider_card_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 15));
	provider_card_head->add_child(provider_card_title);

	Label *provider_card_badge = memnew(Label);
	provider_card_badge->set_text(TTR("ACTIVE PROVIDER"));
	provider_card_badge->set_theme_type_variation(ui_theme_variants::font_size_variation(12));
	provider_card_badge->add_theme_color_override("font_color", kInfoBlueSoft);
	provider_card_head->add_child(provider_card_badge);

	ctx.model_box = provider_card_box;

	// G-DSH2: the dsh CustomProviderCard surface. Saved routes are rows above a
	// single shared form; editing a row loads it, saving writes a fresh profile.
	Label *profiles_title = memnew(Label);
	profiles_title->set_text(TTR("Saved providers"));
	profiles_title->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	ctx.model_box->add_child(profiles_title);

	provider_ui.profiles_rows_box = memnew(VBoxContainer);
	provider_ui.profiles_rows_box->set_name(kLLMProfiles);
	provider_ui.profiles_rows_box->add_theme_constant_override("separation", 2);
	ctx.model_box->add_child(provider_ui.profiles_rows_box);

	HBoxContainer *profiles_actions = memnew(HBoxContainer);
	profiles_actions->set_theme_type_variation(ui_theme_variants::gap_variation(8));
	Button *profiles_new_button = memnew(Button);
	profiles_new_button->set_name(kLLMProfileNew);
	profiles_new_button->set_text(TTR("Add provider"));
	profiles_new_button->connect("pressed", callable_mp(this, &AgentDock::_on_profile_new_pressed));
	profiles_actions->add_child(profiles_new_button);
	ctx.model_box->add_child(profiles_actions);

	profile_ui.form = memnew(VBoxContainer);
	profile_ui.form->set_name(kLLMProfileForm);
	profile_ui.form->set_visible(false);
	profile_ui.form->add_theme_constant_override("separation", 6);
	ctx.model_box->add_child(profile_ui.form);

	auto add_profile_row = [&](const String &p_label, Control *p_field) {
		HBoxContainer *row = memnew(HBoxContainer);
		row->set_theme_type_variation(ui_theme_variants::gap_variation(8));
		Label *label = memnew(Label);
		label->set_text(p_label);
		label->set_custom_minimum_size(Size2(76, 0));
		row->add_child(label);
		p_field->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		row->add_child(p_field);
		profile_ui.form->add_child(row);
	};

	profile_ui.route_edit = memnew(LineEdit);
	profile_ui.route_edit->set_name(kLLMProfileRoute);
	profile_ui.route_edit->set_placeholder("my-gateway");
	profile_ui.route_edit->set_tooltip_text(TTR("Lowercase letters, digits and single dashes: ^[a-z][a-z0-9]*(-[a-z0-9]+)*$"));
	add_profile_row(TTR("Route"), profile_ui.route_edit);

	profile_ui.name_edit = memnew(LineEdit);
	profile_ui.name_edit->set_name(kLLMProfileName);
	profile_ui.name_edit->set_placeholder(TTR("Display name"));
	add_profile_row(TTR("Name"), profile_ui.name_edit);

	profile_ui.endpoint_edit = memnew(LineEdit);
	profile_ui.endpoint_edit->set_name(kLLMProfileEndpoint);
	profile_ui.endpoint_edit->set_placeholder("https://api.example.com/v1");
	add_profile_row(TTR("Endpoint"), profile_ui.endpoint_edit);

	profile_ui.style_select = memnew(OptionButton);
	profile_ui.style_select->set_name(kLLMProfileStyle);
	profile_ui.style_select->add_item(TTR("OpenAI Compatible"));
	profile_ui.style_select->add_item(TTR("Anthropic Messages"));
	add_profile_row(TTR("Protocol"), profile_ui.style_select);

	profile_ui.key_edit = memnew(LineEdit);
	profile_ui.key_edit->set_name(kLLMProfileKey);
	profile_ui.key_edit->set_secret(true);
	profile_ui.key_edit->set_placeholder(TTR("API key (or leave empty to inherit the key env var)"));
	add_profile_row(TTR("API key"), profile_ui.key_edit);

	profile_ui.model_edit = memnew(LineEdit);
	profile_ui.model_edit->set_name(kLLMProfileModel);
	profile_ui.model_edit->set_placeholder(TTR("Default model id"));
	add_profile_row(TTR("Model"), profile_ui.model_edit);

	HBoxContainer *profile_buttons = memnew(HBoxContainer);
	profile_buttons->set_theme_type_variation(ui_theme_variants::gap_variation(8));
	profile_ui.save_button = memnew(Button);
	profile_ui.save_button->set_name(kLLMProfileSave);
	profile_ui.save_button->set_text(TTR("Save provider"));
	profile_ui.save_button->connect("pressed", callable_mp(this, &AgentDock::_on_profile_save_pressed));
	profile_buttons->add_child(profile_ui.save_button);
	profile_ui.delete_button = memnew(Button);
	profile_ui.delete_button->set_name(kLLMProfileDelete);
	profile_ui.delete_button->set_text(TTR("Delete"));
	profile_ui.delete_button->connect("pressed", callable_mp(this, &AgentDock::_on_profile_delete_pressed));
	profile_buttons->add_child(profile_ui.delete_button);
	profile_ui.status_label = memnew(Label);
	profile_ui.status_label->set_name(kLLMProfileStatus);
	profile_ui.status_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	profile_ui.status_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	profile_ui.status_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	profile_buttons->add_child(profile_ui.status_label);
	profile_ui.form->add_child(profile_buttons);

	HBoxContainer *provider_row = memnew(HBoxContainer);
	provider_row->set_name(kLLMProviderRow);
	provider_row->set_theme_type_variation(ui_theme_variants::gap_variation(8));
	Label *provider_label = memnew(Label);
	provider_label->set_text(TTR("Provider"));
	provider_label->set_custom_minimum_size(Size2(48, 0));
	provider_row->add_child(provider_label);

	provider_ui.select = memnew(OptionButton);
	provider_ui.select->set_name(kLLMProvider);
	provider_ui.select->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	const Vector<LlmProviderInfo> &providers = llm_provider_catalog();
	for (int i = 0; i < providers.size(); i++) {
		provider_ui.select->add_item(providers[i].label);
		provider_ui.select->set_item_metadata(i, providers[i].id);
	}
	provider_ui.select->add_item(TTR("Custom Endpoint"));
	provider_ui.select->set_item_metadata(provider_ui.select->get_item_count() - 1, "custom");
	provider_ui.select->connect("item_selected", callable_mp(this, &AgentDock::_on_provider_changed));
	provider_row->add_child(provider_ui.select);

	Label *style_label = memnew(Label);
	style_label->set_text(TTR("Protocol"));
	style_label->set_custom_minimum_size(Size2(40, 0));
	provider_row->add_child(style_label);
	provider_ui.api_style_select = memnew(OptionButton);
	provider_ui.api_style_select->set_name(kLLMProviderApiStyle);
	provider_ui.api_style_select->add_item(TTR("OpenAI Compatible"));
	provider_ui.api_style_select->add_item(TTR("Anthropic Messages"));
	provider_ui.api_style_select->set_custom_minimum_size(Size2(180, 0));
	provider_ui.api_style_select->set_tooltip_text(TTR("The protocol is fixed for built-in providers; Custom Endpoint can use OpenAI-compatible or Anthropic Messages."));
	provider_ui.api_style_select->connect("item_selected", callable_mp(this, &AgentDock::_on_provider_style_changed));
	provider_row->add_child(provider_ui.api_style_select);
	ctx.model_box->add_child(provider_row);

	Label *provider_endpoint_label = memnew(Label);
	provider_endpoint_label->set_text(TTR("Endpoint (base URL or full URL)"));
	provider_endpoint_label->set_tooltip_text(TTR("A base URL ending at /v1 is enough; pasting a full /chat/completions or /messages URL is normalized on save."));
	ctx.model_box->add_child(provider_endpoint_label);

	provider_ui.endpoint_edit = memnew(LineEdit);
	provider_ui.endpoint_edit->set_name(kLLMProviderEndpoint);
	provider_ui.endpoint_edit->set_placeholder("https://api.openai.com/v1");
	provider_ui.endpoint_edit->set_tooltip_text(TTR("The editor appends the chat and model-catalog paths automatically; pasting a full chat URL is normalized back to the base URL."));
	provider_ui.endpoint_edit->connect("text_changed", callable_mp(this, &AgentDock::_on_provider_endpoint_changed));
	ctx.model_box->add_child(provider_ui.endpoint_edit);
}

void AgentDock::_build_settings_provider_options(DockBuildCtx &ctx) {
	provider_ui.endpoint_hint = memnew(Label);
	provider_ui.endpoint_hint->set_name(kLLMEndpointHint);
	provider_ui.endpoint_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	provider_ui.endpoint_hint->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	provider_ui.endpoint_hint->set_modulate(Color(0.6f, 0.78f, 1.0f, 0.85f));
	ctx.model_box->add_child(provider_ui.endpoint_hint);

	Label *provider_key_label = memnew(Label);
	provider_key_label->set_text(TTR("API Key"));
	ctx.model_box->add_child(provider_key_label);

	provider_ui.key_edit = memnew(LineEdit);
	provider_ui.key_edit->set_name(kLLMProviderKey);
	provider_ui.key_edit->set_secret(true);
	provider_ui.key_edit->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	provider_ui.key_edit->connect("text_changed", callable_mp(this, &AgentDock::_on_provider_key_changed));
	ctx.model_box->add_child(provider_ui.key_edit);

	provider_ui.key_status = memnew(Label);
	provider_ui.key_status->set_name(kLLMProviderKeyStatus);
	provider_ui.key_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	provider_ui.key_status->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	provider_ui.key_status->set_modulate(kWarnAmberSoft);
	ctx.model_box->add_child(provider_ui.key_status);

	provider_ui.key_required_check = memnew(CheckButton);
	provider_ui.key_required_check->set_name(kLLMKeyRequired);
	provider_ui.key_required_check->set_text(TTR("This endpoint does not require an API key (local service)"));
	provider_ui.key_required_check->set_tooltip_text(TTR("Only shown for Custom Endpoint; built-in provider key requirements come from the catalog."));
	provider_ui.key_required_check->set_visible(false);
	provider_ui.key_required_check->connect("toggled", callable_mp(this, &AgentDock::_on_provider_key_required_toggled));
	ctx.model_box->add_child(provider_ui.key_required_check);

	provider_ui.env_hint = memnew(Label);
	provider_ui.env_hint->set_name(kLLMProviderEnvHint);
	provider_ui.env_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	provider_ui.env_hint->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	provider_ui.env_hint->set_modulate(Color(1, 1, 1, 0.55f));
	ctx.model_box->add_child(provider_ui.env_hint);

	provider_ui.advanced_toggle = memnew(CheckButton);
	provider_ui.advanced_toggle->set_name(kLLMProviderAdvancedToggle);
	provider_ui.advanced_toggle->set_text(TTR("Advanced Settings"));
	provider_ui.advanced_toggle->set_tooltip_text(TTR("Fallback model and retry policy; most users can keep the defaults"));
	provider_ui.advanced_toggle->connect("toggled", callable_mp(this, &AgentDock::_toggle_provider_advanced));
	ctx.model_box->add_child(provider_ui.advanced_toggle);

	provider_ui.advanced_box = memnew(VBoxContainer);
	provider_ui.advanced_box->set_name(kLLMProviderAdvanced);
	provider_ui.advanced_box->add_theme_constant_override("separation", 6);
	provider_ui.advanced_box->set_visible(false);
	ctx.model_box->add_child(provider_ui.advanced_box);

	Label *fallback_label = memnew(Label);
	fallback_label->set_text(TTR("Fallback Model (optional)"));
	provider_ui.advanced_box->add_child(fallback_label);
	provider_ui.fallback_edit = memnew(LineEdit);
	provider_ui.fallback_edit->set_name(kLLMFallbackModel);
	provider_ui.fallback_edit->set_placeholder(TTR("Retry once if the primary model connection/request fails"));
	provider_ui.fallback_edit->set_tooltip_text(TTR("Fallback model name under the same endpoint; leave empty to disable fallback"));
	provider_ui.advanced_box->add_child(provider_ui.fallback_edit);

	Label *retry_label = memnew(Label);
	retry_label->set_text(TTR("Retry Policy"));
	provider_ui.advanced_box->add_child(retry_label);

	flow_ui.retry_policy_select = memnew(OptionButton);
	flow_ui.retry_policy_select->set_name(kLLMRetryPolicy);
	flow_ui.retry_policy_select->add_item(TTR("Default (transient errors only)"), 0);
	flow_ui.retry_policy_select->add_item(TTR("Always (retry same or fallback model)"), 1);
	flow_ui.retry_policy_select->add_item(TTR("Off (no retry on failure)"), 2);
	flow_ui.retry_policy_select->set_tooltip_text(TTR("Only affects connection/streaming failures before the first chunk; requests are not replayed after content arrives"));
	provider_ui.advanced_box->add_child(flow_ui.retry_policy_select);

	HSeparator *provider_separator = memnew(HSeparator);
	ctx.model_page->add_child(provider_separator);
	ctx.model_box = ctx.model_page;

	HBoxContainer *model_summary = memnew(HBoxContainer);
	model_summary->set_name(kLLMModelSummary);
	model_summary->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	Label *default_model_caption = memnew(Label);
	default_model_caption->set_text(TTR("Default Model"));
	model_summary->add_child(default_model_caption);
	provider_ui.default_model_label = memnew(Label);
	provider_ui.default_model_label->set_name(kLLMDefaultModel);
	provider_ui.default_model_label->set_text(TTR("Not configured"));
	provider_ui.default_model_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	provider_ui.default_model_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	provider_ui.default_model_label->set_tooltip_text(TTR("Chat view can switch models per session from the current provider's catalog."));
	provider_ui.default_model_label->set_theme_type_variation(ui_theme_variants::kMutedText);
	model_summary->add_child(provider_ui.default_model_label);
	provider_ui.manage_models_button = memnew(Button);
	provider_ui.manage_models_button->set_name(kLLMManageModels);
	provider_ui.manage_models_button->set_text(TTR("Manage Models..."));
	provider_ui.manage_models_button->set_tooltip_text(TTR("Fetch server models, add model IDs manually, test chat"));
	provider_ui.manage_models_button->connect("pressed", callable_mp(this, &AgentDock::_open_models_dialog));
	model_summary->add_child(provider_ui.manage_models_button);
	ctx.model_box->add_child(model_summary);

	Label *model_summary_hint = memnew(Label);
	model_summary_hint->set_text(TTR("Settings only handle connectivity; switch models per chat above the composer."));
	model_summary_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	model_summary_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	ctx.model_box->add_child(model_summary_hint);

	provider_ui.models_dialog = memnew(AcceptDialog);
	provider_ui.models_dialog->set_name(kLLMModelsDialog);
	provider_ui.models_dialog->set_title(TTR("Model Catalog"));
	provider_ui.models_dialog->set_wrap_controls(false);
	provider_ui.models_dialog->get_ok_button()->set_text(TTR("Close"));
	provider_ui.models_dialog->set_min_size(Size2i(680, 620));
	add_child(provider_ui.models_dialog);

	MarginContainer *models_margin = memnew(MarginContainer);
	models_margin->set_name(kLLMModelsMargin);
	models_margin->add_theme_constant_override("margin_left", 18);
	models_margin->add_theme_constant_override("margin_right", 18);
	models_margin->add_theme_constant_override("margin_top", 16);
	models_margin->add_theme_constant_override("margin_bottom", 14);
	provider_ui.models_dialog->add_child(models_margin);

	VBoxContainer *models_box = memnew(VBoxContainer);
	models_box->set_custom_minimum_size(Size2(640, 520));
	models_box->set_theme_type_variation(ui_theme_variants::gap_variation(8));
	models_margin->add_child(models_box);

	Label *models_page_title = memnew(Label);
	models_page_title->set_name(kLLMModelsPageTitle);
	models_page_title->set_text(TTR("Model Catalog"));
	models_page_title->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 21));
	models_box->add_child(models_page_title);

	Label *models_hint = memnew(Label);
	models_hint->set_text(TTR("A catalog belongs to the current provider. Fetching replaces server entries and keeps ids you added by hand."));
	models_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	models_hint->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	models_box->add_child(models_hint);

	ctx.models_body = memnew(HBoxContainer);
	ctx.models_body->set_name("LLMModelsBody");
	ctx.models_body->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.models_body->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	ctx.models_body->set_theme_type_variation(ui_theme_variants::gap_variation(12));
	models_box->add_child(ctx.models_body);

	VBoxContainer *models_providers = memnew(VBoxContainer);
	models_providers->set_name("LLMModelProviderList");
	models_providers->set_custom_minimum_size(Size2(150, 0));
	models_providers->set_theme_type_variation(ui_theme_variants::gap_variation(4));
	ctx.models_body->add_child(models_providers);

	Label *models_providers_title = memnew(Label);
	models_providers_title->set_name("LLMModelProviderListTitle");
	models_providers_title->set_text(TTR("Providers"));
	models_providers_title->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 12));
	models_providers->add_child(models_providers_title);

	VBoxContainer *models_provider_rows = memnew(VBoxContainer);
	models_provider_rows->set_name("LLMModelProviderRows");
	models_provider_rows->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	models_provider_rows->add_theme_constant_override("separation", 2);
	models_providers->add_child(models_provider_rows);
}

void AgentDock::_build_settings_models_pane(DockBuildCtx &ctx) {
	VBoxContainer *models_right = memnew(VBoxContainer);
	models_right->set_name("LLMModelsDetail");
	models_right->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	models_right->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	models_right->set_theme_type_variation(ui_theme_variants::gap_variation(8));
	ctx.models_body->add_child(models_right);

	HBoxContainer *model_header = memnew(HBoxContainer);
	model_header->set_name(kLLMModelHeader);
	model_header->set_theme_type_variation(ui_theme_variants::gap_variation(6));
	Label *model_catalog_label = memnew(Label);
	model_catalog_label->set_text(TTR("Available Models"));
	model_catalog_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	model_catalog_label->set_theme_type_variation(ui_theme_variants::role_font_variation(false, 15));
	model_header->add_child(model_catalog_label);
	provider_ui.fetch_models = memnew(Button);
	provider_ui.fetch_models->set_name(kLLMFetchModels);
	provider_ui.fetch_models->set_text(TTR("Fetch Models"));
	provider_ui.fetch_models->set_tooltip_text(TTR("Request /models with the current base URL and key; on success, replace the catalog with server models"));
	provider_ui.fetch_models->set_flat(true);
	provider_ui.fetch_models->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
	provider_ui.fetch_models->connect("pressed", callable_mp(this, &AgentDock::_fetch_provider_models));
	model_header->add_child(provider_ui.fetch_models);
	provider_ui.test_chat = memnew(Button);
	provider_ui.test_chat->set_name(kLLMTestChat);
	provider_ui.test_chat->set_text(TTR("Test Chat"));
	provider_ui.test_chat->set_tooltip_text(TTR("Send a minimal request to the current chat endpoint to verify the URL, key, and model"));
	provider_ui.test_chat->set_flat(true);
	provider_ui.test_chat->set_theme_type_variation(ui_theme_variants::font_size_variation(13));
	provider_ui.test_chat->connect("pressed", callable_mp(this, &AgentDock::_test_provider_chat));
	model_header->add_child(provider_ui.test_chat);
	models_right->add_child(model_header);

	provider_ui.model_search = memnew(LineEdit);
	provider_ui.model_search->set_name("LLMModelSearch");
	provider_ui.model_search->set_placeholder(TTR("Search models..."));
	provider_ui.model_search->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	provider_ui.model_search->set_custom_minimum_size(Size2(0, 32));
	provider_ui.model_search->set_clear_button_enabled(true);
	provider_ui.model_search->set_tooltip_text(TTR("Filter the model list by id or name"));
	provider_ui.model_search->connect("text_changed", callable_mp(this, &AgentDock::_on_provider_model_filter_changed));
	models_right->add_child(provider_ui.model_search);

	provider_ui.model_status = memnew(Label);
	provider_ui.model_status->set_name(kLLMModelStatus);
	provider_ui.model_status->set_text(TTR("Select a model, or enter a model ID"));
	provider_ui.model_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	provider_ui.model_status->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	models_right->add_child(provider_ui.model_status);

	PanelContainer *model_panel = memnew(PanelContainer);
	model_panel->set_name(kLLMModelPanel);
	Ref<StyleBoxFlat> model_panel_style;
	model_panel_style.instantiate();
	model_panel_style->set_bg_color(kTransparent);
	model_panel_style->set_border_width_all(0);
	model_panel_style->set_content_margin_all(0);
	model_panel->add_theme_style_override("panel", model_panel_style);
	models_right->add_child(model_panel);

	provider_ui.model_list = memnew(ItemList);
	provider_ui.model_list->set_name(kLLMModelList);
	provider_ui.model_list->set_custom_minimum_size(Size2(0, 268));
	provider_ui.model_list->set_select_mode(ItemList::SELECT_SINGLE);
	provider_ui.model_list->set_allow_reselect(true);
	provider_ui.model_list->set_theme_type_variation(ui_theme_variants::font_size_variation(15));
	provider_ui.model_list->add_theme_constant_override("v_separation", 8);
	provider_ui.model_list->add_theme_constant_override("item_margin", 12);
	Ref<StyleBoxFlat> model_list_style = _agent_stylebox_unique(
			Color(0.045f, 0.054f, 0.070f, 0.92f), kWashA10, 9, 5, 1);
	model_list_style->set_corner_radius_all(9);
	provider_ui.model_list->add_theme_style_override("panel", model_list_style);
	Ref<StyleBoxFlat> model_selected_style = _agent_stylebox_unique(kWashA07, kTransparent, 6, 6, 0);
	model_selected_style->set_corner_radius_all(6);
	model_selected_style->set_border_width(SIDE_LEFT, 2);
	model_selected_style->set_border_color(kAgentAccent);
	provider_ui.model_list->add_theme_style_override("selected", model_selected_style);
	provider_ui.model_list->add_theme_style_override("selected_focus", model_selected_style);
	provider_ui.model_list->add_theme_color_override("font_selected_color", Color(0.96f, 0.97f, 1.0f));
	provider_ui.model_list->set_tooltip_text(TTR("Select a model; when none is selected, the model ID below is used"));
	provider_ui.model_list->connect("item_selected", callable_mp(this, &AgentDock::_on_provider_model_selected));
	provider_ui.model_list->set_visible(false);
	model_panel->add_child(provider_ui.model_list);

	// DSH's catalog surface: borderless rows inside the card, a 10px hover wash
	// and an 18px check for the current entry. The native ItemList above is kept
	// hidden only as the index-addressable model the tests and dialogs drive.
	PanelContainer *model_rows_panel = memnew(PanelContainer);
	model_rows_panel->set_name(kLLMModelRowsPanel);
	Ref<StyleBoxFlat> rows_panel_style = _agent_stylebox_unique(
			Color(0.045f, 0.054f, 0.070f, 0.92f), kWashA10, 9, 5, 1);
	rows_panel_style->set_corner_radius_all(9);
	model_rows_panel->add_theme_style_override("panel", rows_panel_style);
	model_panel->add_child(model_rows_panel);

	provider_ui.model_rows = memnew(ScrollContainer);
	provider_ui.model_rows->set_name(kLLMModelRows);
	provider_ui.model_rows->set_custom_minimum_size(Size2(0, 268));
	provider_ui.model_rows->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	model_rows_panel->add_child(provider_ui.model_rows);

	provider_ui.model_rows_box = memnew(VBoxContainer);
	provider_ui.model_rows_box->set_name(kLLMModelRowsBox);
	provider_ui.model_rows_box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	provider_ui.model_rows_box->add_theme_constant_override("separation", 0);
	provider_ui.model_rows->add_child(provider_ui.model_rows_box);

	HBoxContainer *add_model_row = memnew(HBoxContainer);
	add_model_row->set_name(kLLMAddModelRow);
	add_model_row->set_theme_type_variation(ui_theme_variants::gap_variation(8));
	Label *model_id_label = memnew(Label);
	model_id_label->set_text(TTR("Model ID"));
	model_id_label->set_theme_type_variation(ui_theme_variants::role_font_variation(true, 13));
	add_model_row->add_child(model_id_label);
	provider_ui.new_model_edit = memnew(LineEdit);
	provider_ui.new_model_edit->set_name(kLLMNewModel);
	provider_ui.new_model_edit->set_placeholder(TTR("Select from the list, or enter e.g. gpt-4o"));
	provider_ui.new_model_edit->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	provider_ui.new_model_edit->set_custom_minimum_size(Size2(0, 34));
	add_model_row->add_child(provider_ui.new_model_edit);
	provider_ui.add_model_confirm = memnew(Button);
	provider_ui.add_model_confirm->set_name(kLLMAddModelConfirm);
	provider_ui.add_model_confirm->set_text(TTR("Add"));
	provider_ui.add_model_confirm->set_custom_minimum_size(Size2(52, 34));
	provider_ui.add_model_confirm->set_tooltip_text(TTR("Add the entered model ID to the catalog and select it"));
	provider_ui.add_model_confirm->connect("pressed", callable_mp(this, &AgentDock::_add_provider_model));
	add_model_row->add_child(provider_ui.add_model_confirm);
	models_right->add_child(add_model_row);
}

void AgentDock::_build_settings_chat_page(DockBuildCtx &ctx) {
	ctx.settings_box = ctx.chat_box;

	Label *steps_label = memnew(Label);
	steps_label->set_text(TTR("Max Steps"));
	ctx.settings_box->add_child(steps_label);
	provider_ui.steps_spin = memnew(SpinBox);
	provider_ui.steps_spin->set_name(kLLMSteps);
	provider_ui.steps_spin->set_min(1);
	provider_ui.steps_spin->set_max(64);
	provider_ui.steps_spin->set_step(1);
	provider_ui.steps_spin->set_value(8);
	ctx.settings_box->add_child(provider_ui.steps_spin);

	Label *context_label = memnew(Label);
	context_label->set_text(TTR("Context Budget (tokens)"));
	ctx.settings_box->add_child(context_label);
	game_ui.context_spin = memnew(SpinBox);
	game_ui.context_spin->set_name(kLLMContextBudget);
	game_ui.context_spin->set_min(1024);
	game_ui.context_spin->set_max(128000);
	game_ui.context_spin->set_step(1024);
	game_ui.context_spin->set_value(12000);
	ctx.settings_box->add_child(game_ui.context_spin);

	Label *vision_label = memnew(Label);
	vision_label->set_text(TTR("Visual Evidence"));
	ctx.settings_box->add_child(vision_label);

	provider_ui.vision_select = memnew(OptionButton);
	provider_ui.vision_select->set_name(kLLMVision);
	provider_ui.vision_select->add_item(TTR("Auto (send tool screenshots per model capabilities)"), 0);
	provider_ui.vision_select->add_item(TTR("Always (send even if capabilities do not declare vision)"), 1);
	provider_ui.vision_select->add_item(TTR("Off (do not send images to the model)"), 2);
	provider_ui.vision_select->set_tooltip_text(TTR("Controls whether tool screenshots are sent as image content; off saves tokens but the model cannot see the screen"));
	ctx.settings_box->add_child(provider_ui.vision_select);

	Label *vision_hint = memnew(Label);
	vision_hint->set_text(TTR("Auto follows the model capability table; Always ignores the vision flag; this switch only controls the send policy."));
	vision_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	vision_hint->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	vision_hint->set_modulate(kWashA65);
	ctx.settings_box->add_child(vision_hint);

	Label *images_label = memnew(Label);
	images_label->set_text(TTR("Max Images per Step"));
	ctx.settings_box->add_child(images_label);
	provider_ui.images_spin = memnew(SpinBox);
	provider_ui.images_spin->set_name(kLLMMaxImages);
	provider_ui.images_spin->set_min(0);
	provider_ui.images_spin->set_max(8);
	provider_ui.images_spin->set_step(1);
	provider_ui.images_spin->set_value(4);
	provider_ui.images_spin->set_tooltip_text(TTR("Maximum tool screenshots attached to one step; 0 disables images without changing the vision switch"));
	ctx.settings_box->add_child(provider_ui.images_spin);

	Label *turn_images_label = memnew(Label);
	turn_images_label->set_text(TTR("Max Images per Turn"));
	ctx.settings_box->add_child(turn_images_label);
	provider_ui.turn_images_spin = memnew(SpinBox);
	provider_ui.turn_images_spin->set_name(kLLMImagesPerTurn);
	provider_ui.turn_images_spin->set_min(0);
	provider_ui.turn_images_spin->set_max(64);
	provider_ui.turn_images_spin->set_step(1);
	provider_ui.turn_images_spin->set_value(0);
	provider_ui.turn_images_spin->set_tooltip_text(TTR("Maximum tool screenshots across all steps of one prompt; 0 means unlimited, bounded only by the per-step limit"));
	ctx.settings_box->add_child(provider_ui.turn_images_spin);

	Label *rate_label = memnew(Label);
	rate_label->set_text(TTR("Max Requests per Minute"));
	ctx.settings_box->add_child(rate_label);
	provider_ui.rate_spin = memnew(SpinBox);
	provider_ui.rate_spin->set_name(kLLMMaxRequests);
	provider_ui.rate_spin->set_min(0);
	provider_ui.rate_spin->set_max(120);
	provider_ui.rate_spin->set_step(1);
	provider_ui.rate_spin->set_value(0);
	provider_ui.rate_spin->set_tooltip_text(TTR("Maximum model requests per session per minute; 0 means unlimited; over the limit the request waits in a rate-limited state"));
	ctx.settings_box->add_child(provider_ui.rate_spin);

	Label *budget_label = memnew(Label);
	budget_label->set_text(TTR("Session Cost Budget (USD, 0 = unlimited)"));
	ctx.settings_box->add_child(budget_label);
	chrome_ui.session_budget_spin = memnew(SpinBox);
	chrome_ui.session_budget_spin->set_name(kLLMSessionBudget);
	chrome_ui.session_budget_spin->set_min(0);
	chrome_ui.session_budget_spin->set_max(1000);
	chrome_ui.session_budget_spin->set_step(0.01);
	chrome_ui.session_budget_spin->set_value(0);
	chrome_ui.session_budget_spin->set_tooltip_text(TTR("Estimates cost from input/output prices; once the limit is reached, the next request is blocked without discarding received answers"));
	ctx.settings_box->add_child(chrome_ui.session_budget_spin);

	ctx.settings_box = ctx.advanced_box;

	Label *cache_label = memnew(Label);
	cache_label->set_text(TTR("Model Response Cache"));
	ctx.settings_box->add_child(cache_label);

	preview_ui.cache_check = memnew(CheckBox);
	preview_ui.cache_check->set_name(kLLMCacheEnabled);
	preview_ui.cache_check->set_text(TTR("Enable exact-request cache"));
	preview_ui.cache_check->set_tooltip_text(TTR("Only caches final answers with no tool calls and no images; hits require the same endpoint, key, and request body"));
	ctx.settings_box->add_child(preview_ui.cache_check);
}

void AgentDock::_build_settings_cache_page(DockBuildCtx &ctx) {
	Label *cache_ttl_label = memnew(Label);
	cache_ttl_label->set_text(TTR("Cache TTL (seconds, 0 = never expires)"));
	ctx.settings_box->add_child(cache_ttl_label);
	preview_ui.cache_ttl_spin = memnew(SpinBox);
	preview_ui.cache_ttl_spin->set_name(kLLMCacheTTL);
	preview_ui.cache_ttl_spin->set_min(0);
	preview_ui.cache_ttl_spin->set_max(86400);
	preview_ui.cache_ttl_spin->set_step(30);
	preview_ui.cache_ttl_spin->set_value(300);
	ctx.settings_box->add_child(preview_ui.cache_ttl_spin);

	Label *cache_entries_label = memnew(Label);
	cache_entries_label->set_text(TTR("Max Cache Entries"));
	ctx.settings_box->add_child(cache_entries_label);
	preview_ui.cache_entries_spin = memnew(SpinBox);
	preview_ui.cache_entries_spin->set_name(kLLMCacheEntries);
	preview_ui.cache_entries_spin->set_min(0);
	preview_ui.cache_entries_spin->set_max(256);
	preview_ui.cache_entries_spin->set_step(1);
	preview_ui.cache_entries_spin->set_value(32);
	ctx.settings_box->add_child(preview_ui.cache_entries_spin);

	preview_ui.cache_status = memnew(Label);
	preview_ui.cache_status->set_name(kLLMCacheStats);
	preview_ui.cache_status->set_text(TTR("Cache: disabled"));
	preview_ui.cache_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	preview_ui.cache_status->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	preview_ui.cache_status->set_modulate(kWashA72);
	ctx.settings_box->add_child(preview_ui.cache_status);

	Button *cache_clear = memnew(Button);
	cache_clear->set_name(kLLMCacheClear);
	cache_clear->set_text(TTR("Clear Response Cache"));
	cache_clear->set_tooltip_text(TTR("Discard all cached answers immediately; model settings are unchanged"));
	cache_clear->connect("pressed", callable_mp(this, &AgentDock::_clear_llm_cache));
	ctx.settings_box->add_child(cache_clear);

	provider_ui.capability_status = memnew(Label);
	provider_ui.capability_status->set_name(kLLMCapabilities);
	provider_ui.capability_status->set_text(TTR("Model capabilities: not declared"));
	provider_ui.capability_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	provider_ui.capability_status->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	provider_ui.capability_status->set_modulate(kWashA72);
	provider_ui.capability_status->set_tooltip_text(TTR("From the model capability table; when tool capability is off, requests omit tool descriptions"));
	ctx.settings_box->add_child(provider_ui.capability_status);

	Label *work_mode_label = memnew(Label);
	work_mode_label->set_text(TTR("Work Mode (team and roles)"));
	ctx.settings_box->add_child(work_mode_label);

	chrome_ui.work_mode_select = memnew(OptionButton);
	chrome_ui.work_mode_select->set_name(kWorkMode);
	chrome_ui.work_mode_select->add_item(TTR("Game Development (gameplay, levels, narrative, art, QA)"), 0);
	chrome_ui.work_mode_select->add_item(TTR("Engine Development (source, rendering, physics, build, patches)"), 1);
	chrome_ui.work_mode_select->add_item(TTR("Project Policy (follow .agent/team_policy.json)"), 2);
	ctx.settings_box->add_child(chrome_ui.work_mode_select);

	Label *work_mode_hint = memnew(Label);
	work_mode_hint->set_text(TTR("Mode determines team roles, responsibilities, and work prompts; the tier separately controls write access. Switching modes resets every session's current role to that mode's default lead."));
	work_mode_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	work_mode_hint->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	work_mode_hint->set_modulate(kWashA65);
	ctx.settings_box->add_child(work_mode_hint);

	Label *tier_label = memnew(Label);
	tier_label->set_text(TTR("Agent permissions for this editor session"));
	ctx.settings_box->add_child(tier_label);

	chrome_ui.tier_select = memnew(OptionButton);
	chrome_ui.tier_select->set_name(kLLMTier);
	chrome_ui.tier_select->add_item(TTR("Read-only"), 0);
	chrome_ui.tier_select->add_item(TTR("Writable (each tool write needs approval)"), 1);
	chrome_ui.tier_select->add_item(TTR("Dangerous (runtime control / input injection)"), 2);
	chrome_ui.tier_select->add_item(TTR("Full (no confirmation; subagents also full)"), 3);
	ctx.settings_box->add_child(chrome_ui.tier_select);

	Label *tier_hint = memnew(Label);
	tier_hint->set_text(TTR("Full mode skips write confirmation and team approval and gives subagents all tools; applies only to this editor process."));
	tier_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	tier_hint->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	tier_hint->set_modulate(kWashA65);
	ctx.settings_box->add_child(tier_hint);

	// F5: explicit switch for the same state as --agent-full. Checking it opens
	// the existing confirmation dialog; it is only shown checked once the tier
	// has actually switched to full.
	chrome_ui.full_access_toggle = memnew(CheckButton);
	chrome_ui.full_access_toggle->set_name("FullAccessToggle");
	chrome_ui.full_access_toggle->set_text(TTR("Full access (same as --agent-full): no confirmation, all tools, subagents full"));
	chrome_ui.full_access_toggle->set_tooltip_text(TTR("Turns off write confirmation and team approval for this editor process. Only enable it while you can watch every action."));
	chrome_ui.full_access_toggle->connect("toggled", callable_mp(this, &AgentDock::_on_full_access_toggled));
	ctx.settings_box->add_child(chrome_ui.full_access_toggle);

	Label *team_label = memnew(Label);
	team_label->set_text(TTR("Team Policy (project-level)"));
	ctx.settings_box->add_child(team_label);

	team_ui.policy_reload = memnew(Button);
	team_ui.policy_reload->set_name(kTeamPolicyReload);
	team_ui.policy_reload->set_text(TTR("Reload Project Policy (switch to Project Policy mode)"));
	team_ui.policy_reload->set_tooltip_text(TTR("Read .agent/team_policy.json and switch work mode to Project Policy; if the file is invalid, all tools are denied"));
	team_ui.policy_reload->connect("pressed", callable_mp(this, &AgentDock::_reload_team_policy));
	ctx.settings_box->add_child(team_ui.policy_reload);

	Label *team_hint = memnew(Label);
	team_hint->set_text(TTR("When Work Mode is Project Policy, roles decide which tools this session can see and run; deny overrides allow, and tools not matched by an allow rule are denied by default."));
	team_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	team_hint->set_theme_type_variation(ui_theme_variants::font_size_variation(14));
	team_hint->set_modulate(kWashA65);
	ctx.settings_box->add_child(team_hint);

	// Session rename dialog. Enter submits as well as the OK button, so the
	// Workbench stays usable from the keyboard.
}

} // namespace agent

#endif // TOOLS_ENABLED
