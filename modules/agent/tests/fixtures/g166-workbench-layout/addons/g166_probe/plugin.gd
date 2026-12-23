@tool
extends EditorPlugin

# G166 layout probe: the Workbench must read as an agent workspace, not a stack
# of form rows. The TabContainer stays as the stable node contract, but its tab
# bar is hidden and a two-row workspace switcher drives it.

var failures: Array = []
var base: Control

const EXPECTED_TITLES := ["对话", "审阅"]
const PAGE_KEYS := ["Approvals", "Resources", "Activity", "Problems", "Diff", "Team"]


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G166_PASS=", name)
	else:
		failures.append(name)
		print("G166_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _find_control(root: Node, name: String) -> Control:
	if root == null:
		return null
	var control := root as Control
	if control != null and String(control.name) == name:
		return control
	for child in root.get_children():
		var found := _find_control(child, name)
		if found != null:
			return found
	return null


func _find_class_owner(root: Node, type_name: String) -> Node:
	if root == null:
		return null
	if root.get_class() == type_name:
		return root
	for child in root.get_children():
		var found := _find_class_owner(child, type_name)
		if found != null:
			return found
	return null


func _finish(code: int) -> void:
	print("G166_FAILURES=", failures.size())
	print("G166_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)


func _save_shot(prefix: String, check_name: String) -> void:
	var shot := _cmdline_value(prefix)
	if shot.is_empty():
		return
	var image := base.get_viewport().get_texture().get_image()
	var error := image.save_png(shot)
	_check(error == OK, check_name, error)


func _save_window_shot(prefix: String, check_name: String, window: Window) -> void:
	var shot := _cmdline_value(prefix)
	if shot.is_empty() or window == null:
		return
	var image := window.get_texture().get_image()
	var error := image.save_png(shot)
	_check(error == OK, check_name, error)


func _enter_tree() -> void:
	call_deferred("_run")


func _run() -> void:
	var fs = EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for i in range(30):
		await get_tree().process_frame

	base = EditorInterface.get_base_control()
	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return
	var mode: Dictionary = host.set_work_mode("engine")
	_check(bool(mode.get("ok", false)), "engine_mode_set", mode)
	for i in range(40):
		await get_tree().process_frame

	var brand := _find_control(base, "AgentBrand") as Label
	_check(brand != null and brand.text == "智能体", "brand_chinese", brand.text if brand != null else "missing")
	var float_button := _find_control(base, "WorkbenchFloat") as Button
	_check(float_button == null, "float_button_removed", float_button.text if float_button != null else "removed")

	var tabs := _find_control(base, "WorkbenchTabs")
	_check(tabs == null, "tabs_present")
	var nav := _find_control(base, "WorkbenchNav")
	_check(nav == null, "nav_present")
	var chat_page := _find_control(base, "Chat") as Control
	_check(chat_page != null and chat_page.visible, "tabs_chinese_titles")

	var context_bar := _find_control(base, "WorkbenchContextBar")
	var context_text := _find_control(base, "WorkbenchContextText") as Label
	var team_badge := _find_control(base, "ChatTeamBadge") as Button
	_check(team_badge != null, "team_badge_present")
	_check(context_bar != null and not context_bar.visible, "team_context_bar_visible")
	if team_badge != null:
		team_badge.emit_signal("pressed")
	for i in range(4):
		await get_tree().process_frame
	_check(context_bar != null and context_bar.visible, "team_context_bar_visible")
	if context_bar != null:
		_check(context_bar.size.x > 300.0, "team_context_bar_full_width", context_bar.size)
	if context_text != null:
		_check(context_text.text.find("最近对话") >= 0, "team_context_text_present", context_text.text)
		_check(context_text.size.x > 200.0, "team_context_text_width", context_text.size)

	# G232 single right-dock scheme: no visible workspace tab strip or layout rail.
	# The Agent dock is one conversation surface; secondary team data opens as
	# an overlay drawer, and editor-owned panels stay in the editor.
	var dock_bar := _find_control(base, "AgentDockTabBar") as Control
	_check(dock_bar == null, "single_scheme_no_dock_tab_bar")
	var dock_rail := _find_control(base, "AgentDockRail") as Control
	_check(dock_rail == null, "single_scheme_no_dock_rail")
	var dock_pages := _find_control(base, "AgentDockPageColumn") as Control
	_check(dock_pages != null and dock_pages.visible, "single_scheme_page_column_visible")
	var workbench_back_first := _find_control(base, "WorkbenchBack") as Button
	if workbench_back_first != null:
		workbench_back_first.emit_signal("pressed")
	for i in range(4):
		await get_tree().process_frame
	_check(chat_page != null and chat_page.visible and (context_bar == null or not context_bar.visible), "single_scheme_returns_chat")

	var sidebar := _find_control(base, "ChatSidebar") as Control
	_check(sidebar != null, "chat_sidebar_present")
	_check(_find_control(base, "ChatComposer") != null, "chat_composer_present")
	var header_panel := _find_control(base, "AgentHeader") as Control
	# The SHIFT header is slightly taller than the old 54px bar; both stay compact.
	_check(header_panel != null and header_panel.size.y >= 40.0 and header_panel.size.y <= 64.0,
			"g199_header_compact", header_panel.size if header_panel != null else "missing")
	var session_title := _find_control(base, "ChatSessionTitle") as Label
	print("G166_TITLE size=", session_title.size if session_title != null else "missing",
			" text=[", session_title.text if session_title != null else "missing", "]")
	_check(session_title != null and not session_title.text.strip_edges().is_empty(),
			"g199_session_title", session_title.text if session_title != null else "missing")
	# A shrunken Label with ellipsis can collapse to an empty glyph run; a real
	# column is what keeps the session title actually painted in the header.
	_check(session_title != null and session_title.size.x >= 80.0,
			"g210_session_title_visible", session_title.size if session_title != null else "missing")
	var header_more := _find_control(base, "AgentHeaderMore") as MenuButton
	var preference_item := false
	if header_more != null:
		var more_popup := header_more.get_popup()
		for i in range(more_popup.item_count):
			if more_popup.get_item_text(i) == "审批偏好":
				preference_item = true
				break
	_check(preference_item, "g205_preference_menu_item")
	# G232: the header More menu is the single-scheme action list. It keeps
	# history, team, approvals, lock, context, source and settings; workspace
	# pages and layout trials are gone from the visible menu.
	var header_more_items := {}
	if header_more != null:
		var more_popup_probe := header_more.get_popup()
		for i in range(more_popup_probe.item_count):
			var item_text := more_popup_probe.get_item_text(i)
			if item_text.is_empty():
				continue
			header_more_items[more_popup_probe.get_item_id(i)] = item_text
	_check(not header_more_items.has(20) and not header_more_items.has(21) and
			not header_more_items.has(22) and not header_more_items.has(23),
			"single_scheme_menu_no_layout_trials", header_more_items)
	_check(not header_more_items.has(3) and not header_more_items.has(4) and
			not header_more_items.has(9),
			"single_scheme_menu_no_workspace_tabs", header_more_items)
	_check(header_more_items.has(2) and header_more_items.has(8) and
			header_more_items.has(10) and header_more_items.has(6) and
			header_more_items.has(5),
			"single_scheme_header_actions", header_more_items)
	if header_more != null:
		header_more.get_popup().id_pressed.emit(21)
		for i in range(4):
			await get_tree().process_frame
		_check(_find_control(base, "AgentDockTabBar") == null and
				_find_control(base, "AgentDockRail") == null,
				"layout_trials_removed")
	# G218: the preference entry must produce a real, sized popup, not only a
	# menu label. Close it before the workbench menu assertion below.
	if header_more != null:
		header_more.get_popup().id_pressed.emit(8)
		for i in range(3):
			await get_tree().process_frame
		var preference_popup := base.find_child("PreferencePopup", true, false) as PopupPanel
		_check(preference_popup != null and preference_popup.visible,
				"g218_preference_popup_visible")
		if preference_popup != null:
			print("G218_PREF_SIZE=", preference_popup.size)
			var headless := DisplayServer.get_name() == "headless"
			_check(headless or (preference_popup.size.x >= 380.0 and preference_popup.size.y >= 240.0),
					"g218_preference_popup_sized", preference_popup.size)
			var preference_body := preference_popup.find_child("PreferencePopupBody", true, false) as Control
			if preference_body != null:
				print("G218_PREF_BODY size=", preference_body.size, " min=", preference_body.get_combined_minimum_size())
				for child in preference_body.get_children():
					print("G218_PREF_CHILD ", child.name, " min=", child.get_combined_minimum_size(), " size=", child.size)
			_check(preference_body != null and preference_body.size.x >= 340.0,
					"g218_preference_popup_body", preference_body.size if preference_body != null else "missing")
			_save_window_shot("--g166-shot-preference=", "g218_preference_shot_saved", preference_popup)
			preference_popup.hide()
			for i in range(2):
				await get_tree().process_frame
	# G208 / G232: team is a drawer over the right-dock conversation, not a page
	# swap. The chat tabs stay mounted underneath while the drawer is open.
	var workbench_surface := _find_control(base, "WorkbenchSurface") as Control
	_check(workbench_surface != null and not workbench_surface.visible, "g208_workbench_surface_present")
	var workbench_auto := _find_control(base, "WorkbenchAutoResume") as CheckButton
	_check(workbench_auto != null and workbench_auto.button_pressed, "g208_workbench_auto_resume")
	_check(_find_control(base, "WorkbenchTaskProgress") != null, "g209_workbench_progress_present")
	_check(_find_control(base, "WorkbenchQueueCardAction") != null, "g209_workbench_queue_action")
	_check(_find_control(base, "WorkbenchTeamRows") != null, "g212_team_rows_present")
	var workbench_next := _find_control(base, "WorkbenchNextAction") as Button
	_check(workbench_next != null and workbench_next.visible and workbench_next.text == "运行",
			"g209_workbench_next_present")
	var team_overlay := _find_control(base, "TeamOverlay") as Control
	var team_scrim := _find_control(base, "TeamOverlayScrim") as ColorRect
	var team_drawer := _find_control(base, "TeamDrawer") as PanelContainer
	_check(team_overlay != null and not team_overlay.visible and team_scrim != null and team_drawer != null,
			"g232_team_overlay_present")
	if header_more != null and workbench_surface != null and team_overlay != null:
		header_more.get_popup().id_pressed.emit(2)
		for i in range(4):
			await get_tree().process_frame
		_check(team_overlay.visible and workbench_surface.visible, "g208_workbench_opens_as_drawer")
		_check(team_drawer != null and team_drawer.size.x > 280.0 and team_drawer.size.y > 320.0,
				"g232_team_drawer_size", team_drawer.size if team_drawer != null else "missing")
		_check(chat_page != null and chat_page.visible, "g232_team_drawer_keeps_chat",
				{"chat": chat_page != null and chat_page.visible})
		_check(team_drawer != null and team_scrim != null and
				team_drawer.get_global_rect().position.x >= team_scrim.get_global_rect().position.x - 1.0 and
				team_drawer.get_global_rect().size.x <= team_scrim.get_global_rect().size.x + 1.0,
				"g232_team_drawer_inside_dock",
				{"drawer": team_drawer.get_global_rect() if team_drawer != null else "missing",
				"scrim": team_scrim.get_global_rect() if team_scrim != null else "missing",
				"min": team_drawer.get_combined_minimum_size() if team_drawer != null else "missing"})
		var team_title := _find_control(workbench_surface, "WorkbenchTitle") as Label
		_check(team_title != null and team_title.text == "工作台", "g232_team_drawer_title",
				team_title.text if team_title != null else "missing")
		_save_shot("--g166-shot-workbench=", "g208_workbench_shot_saved")
		var hub_home := _find_control(workbench_surface, "WorkbenchHome") as Control
		var hub_rows_ok := hub_home != null and hub_home.visible
		for hub_name in ["WorkbenchHubTasks", "WorkbenchHubTeam", "WorkbenchHubActivity",
				"WorkbenchHubProblems", "WorkbenchHubResources", "WorkbenchHubApprovals", "WorkbenchHubReview"]:
			var hub_entry := _find_control(workbench_surface, hub_name) as Button
			if hub_entry == null or not hub_entry.visible or hub_entry.size.y < 43.5:
				hub_rows_ok = false
		_check(hub_rows_ok, "g240_hub_rows_44")
		var hub_tasks_meta := _find_control(workbench_surface, "WorkbenchHubTasksMeta") as Label
		_check(hub_tasks_meta != null and hub_tasks_meta.visible and hub_tasks_meta.text == "无"
				and hub_tasks_meta.size.x > 1.0, "g240_hub_empty_meta",
				{"text": hub_tasks_meta.text if hub_tasks_meta != null else "missing",
				"size": hub_tasks_meta.size if hub_tasks_meta != null else Vector2.ZERO})
		var scope_hint := _find_control(workbench_surface, "WorkbenchScopeHint") as Label
		_check(scope_hint != null and scope_hint.text.find("总览") >= 0, "g240_hub_breadcrumb",
				scope_hint.text if scope_hint != null else "missing")
		var hub_tasks_entry := _find_control(workbench_surface, "WorkbenchHubTasks") as Button
		if hub_tasks_entry != null:
			hub_tasks_entry.pressed.emit()
			for i in range(4):
				await get_tree().process_frame
			var tasks_page := _find_control(workbench_surface, "WorkbenchPageTasks") as Control
			var stable_title := _find_control(workbench_surface, "WorkbenchTitle") as Label
			_check(tasks_page != null and tasks_page.visible and hub_home != null and not hub_home.visible,
					"g240_hub_entry_opens_page")
			_check(stable_title != null and stable_title.text == "工作台", "g240_workbench_title_stable",
					stable_title.text if stable_title != null else "missing")
			_check(scope_hint != null and scope_hint.text.find("任务") >= 0, "g240_page_breadcrumb",
					scope_hint.text if scope_hint != null else "missing")
			_save_shot("--g166-shot-page=", "shot_page_saved")
			var page_back := _find_control(workbench_surface, "WorkbenchPageTasksBack") as Button
			_check(page_back != null and page_back.size.x >= 27.5 and page_back.size.y >= 27.5,
					"g240_panel_back_hit_target",
					{"size": page_back.size if page_back != null else "missing"})
			if page_back != null:
				page_back.pressed.emit()
				for i in range(4):
					await get_tree().process_frame
			_check(hub_home != null and hub_home.visible and tasks_page != null and not tasks_page.visible,
					"g240_panel_back_returns_hub")
		var workbench_back := _find_control(workbench_surface, "WorkbenchBack") as Button
		_check(workbench_back != null, "g208_workbench_back_present")
		if workbench_back != null:
			workbench_back.pressed.emit()
			for i in range(2):
				await get_tree().process_frame
			_check(not team_overlay.visible and not workbench_surface.visible and
					chat_page != null and chat_page.visible,
					"g208_workbench_back_returns_to_chat")
		header_more.get_popup().id_pressed.emit(2)
		for i in range(4):
			await get_tree().process_frame
		_check(team_overlay.visible and workbench_surface.visible, "g232_team_drawer_reopens")
		if team_scrim != null:
			var scrim_click := InputEventMouseButton.new()
			scrim_click.button_index = MOUSE_BUTTON_LEFT
			scrim_click.pressed = true
			team_scrim.emit_signal("gui_input", scrim_click)
		for i in range(4):
			await get_tree().process_frame
		_check(not team_overlay.visible and not workbench_surface.visible and chat_page != null and chat_page.visible,
				"g232_team_scrim_closes")
	_check(_find_control(base, "WorkbenchNavPanel") == null and nav == null, "g199_nav_visual_hidden")
	var sidebar_probe := _find_control(base, "ChatSidebar") as Control
	_check(sidebar_probe != null and not sidebar_probe.visible, "g199_history_starts_hidden")
	var history_overlay := _find_control(base, "ChatHistoryOverlay") as Control
	var history_drawer := _find_control(base, "ChatHistoryDrawer") as Control
	_check(history_overlay != null and not history_overlay.visible, "g199_history_overlay_hidden")
	_check(_find_control(base, "ChatHistoryScrim") != null, "g199_history_scrim_present")
	var history_probe := _find_control(base, "ChatHistoryButton") as Button
	_check(history_probe != null, "g199_history_button_present")
	if history_probe != null and sidebar_probe != null:
		history_probe.emit_signal("pressed")
		for i in range(4):
			await get_tree().process_frame
		_check(sidebar_probe.visible, "g199_history_toggle_shows")
		_check(history_drawer != null and history_drawer.size.x > 300.0
				and history_drawer.size.y > 400.0, "g199_history_drawer_size",
				history_drawer.size if history_drawer != null else "missing")
		var history_items := _find_control(base, "ChatHistoryList") as Control
		_check(history_items != null and history_items.get_child_count() > 0,
				"g199_history_list_items",
				history_items.get_child_count() if history_items != null else "missing")
		_save_shot("--g166-shot-history=", "shot_history_saved")
		history_probe.emit_signal("pressed")
		for i in range(4):
			await get_tree().process_frame
		_check(not sidebar_probe.visible, "g199_history_toggle_hides")
	var model_probe := _find_control(base, "ChatModelButton") as Button
	var toolbar_probe := _find_control(base, "ChatComposerToolbar") as HBoxContainer
	var tier_probe := _find_control(base, "AgentTierButton") as MenuButton
	_check(toolbar_probe != null, "g199_composer_toolbar_present")
	var pending_probe := _find_control(base, "PendingChangesBar") as Control
	_check(pending_probe != null and not pending_probe.visible, "g199_pending_bar_hidden")
	var changes_probe := _find_control(base, "ChatChangesBar") as Control
	_check(changes_probe != null and not changes_probe.visible, "g199_changes_bar_hidden")
	if toolbar_probe != null:
		_check(tier_probe != null and tier_probe.get_parent() == toolbar_probe,
				"g199_tier_in_composer")
		var model_in_composer := false
		if model_probe != null:
			if model_probe.get_parent() == toolbar_probe:
				model_in_composer = true
			else:
				var composer_owner := _find_control(base, "ChatComposer") as Control
				model_in_composer = composer_owner != null and composer_owner.is_ancestor_of(model_probe)
		_check(model_in_composer, "g199_model_in_composer",
				model_probe.get_parent().get_name() if model_probe != null and model_probe.get_parent() != null else "missing")
		_check(model_probe != null and model_probe.visible and model_probe.size.x > 60.0,
				"g199_model_visible", model_probe.size if model_probe != null else "missing")
	print("G166_MODEL vis=", model_probe.visible if model_probe != null else "missing",
			" text=", model_probe.text if model_probe != null else "missing",
			" rect=", model_probe.get_global_rect() if model_probe != null else "missing",
			" toolbar_children=", toolbar_probe.get_child_count() if toolbar_probe != null else "missing")
	var shift_shell := _find_control(base, "ShiftFeedScroll") as Control
	var shift_active := shift_shell != null
	var game_context := _find_control(base, "GameContextBar") as Control
	# The SHIFT shell intentionally hides the legacy game context bar (its scene
	# state is folded into the SHIFT header/feed); require the shell instead.
	_check(game_context != null and ((game_context.visible and game_context.size.x > 300.0) or shift_active),
			"game_context_bar_present", {"size": game_context.size if game_context != null else "missing",
			"shift": shift_active})
	var game_scene := _find_control(base, "GameContextScene") as Label
	var game_selection := _find_control(base, "GameContextSelection") as Label
	var game_script := _find_control(base, "GameContextScript") as Label
	_check(game_scene != null and not game_scene.text.strip_edges().is_empty()
			and game_selection != null and not game_selection.text.strip_edges().is_empty()
			and game_script != null and not game_script.text.strip_edges().is_empty(),
			"game_context_labels", [game_scene.text if game_scene != null else "missing",
			game_selection.text if game_selection != null else "missing",
			game_script.text if game_script != null else "missing"])
	var context_chips := 0
	for chip_name in ["GameContextSceneChip", "GameContextSelectionChip", "GameContextScriptChip"]:
		if _find_control(base, chip_name) != null:
			context_chips += 1
	_check(context_chips == 3, "game_context_chip_count", context_chips)
	var action_menu := _find_control(base, "ChatActionMenu") as MenuButton
	_check(action_menu != null and action_menu.get_popup().item_count == 6,
			"game_action_count", action_menu.get_popup().item_count if action_menu != null else "missing")
	var chat_input := _find_control(base, "ChatInput") as TextEdit
	_check(chat_input != null and chat_input.custom_minimum_size.y >= 44,
			"g199_chat_input_multiline", chat_input.custom_minimum_size.y if chat_input != null else "missing")
	if chat_input != null:
		print("G231_INPUT_RECT=", chat_input.get_global_rect(), " visible=", chat_input.is_visible_in_tree())
		# G231: a long draft grows the composer instead of hiding its first lines,
		# but stops at a ceiling so the transcript keeps usable height.
		var draft := ""
		for i in range(8):
			draft += "line %d\n" % i
		chat_input.text = draft
		for i in range(4):
			await get_tree().process_frame
		var grown := chat_input.size.y
		_check(grown > 60.0 and grown <= 181.0, "g231_composer_grows", grown)
		draft = ""
		for i in range(40):
			draft += "line %d\n" % i
		chat_input.text = draft
		for i in range(4):
			await get_tree().process_frame
		var capped := chat_input.size.y
		_check(capped <= 181.0 and capped >= 140.0, "g231_composer_capped", capped)
		chat_input.text = ""
		for i in range(2):
			await get_tree().process_frame
	var session_meta := _find_control(base, "ChatSessionMeta") as Label
	_check(session_meta != null and not session_meta.text.strip_edges().is_empty(),
			"g199_session_meta_present", session_meta.text if session_meta != null else "missing")
	_check(action_menu != null and action_menu.get_popup().item_count == 6,
			"g199_action_menu_present", action_menu.get_popup().item_count if action_menu != null else "missing")
	var composer_hint := _find_control(base, "ComposerHint") as Label
	_check(composer_hint != null and composer_hint.text.find("Enter") >= 0,
			"g199_composer_hint_present", composer_hint.text if composer_hint != null else "missing")
	var changes_detail := _find_control(base, "ChatChangesDetail") as Label
	_check(changes_detail != null, "g199_changes_detail_present",
			"present" if changes_detail != null else "missing")
	var revert_all := _find_control(base, "ChatChangesRevertAll") as Button
	_check(revert_all != null and revert_all.text == "全部撤销", "g207_revert_button_present")
	var team_strip := _find_control(base, "ChatTeamStrip") as PanelContainer
	_check(team_strip != null and not team_strip.visible,
			"g199_team_strip_present", "hidden" if team_strip != null else "missing")
	var approval_card := _find_control(base, "ApprovalCard") as PanelContainer
	_check(approval_card != null and not approval_card.visible,
			"g199_approval_card_present", "hidden" if approval_card != null else "missing")
	var chat_main_box := _find_control(base, "ChatMain") as Control
	_check(approval_card != null and chat_main_box != null and approval_card.get_parent() == chat_main_box,
			"g207_approval_pinned")
	var action_two := action_menu.get_popup() if action_menu != null else null
	if chat_input != null and action_two != null:
		chat_input.text = ""
		action_two.emit_signal("id_pressed", 2)
		_check(chat_input.text.find("工程上下文") >= 0 and chat_input.text.find("可玩") >= 0,
				"game_action_prompt", chat_input.text)
		chat_input.text = ""
	var chat_status := _find_control(base, "ChatStatus") as Label
	if chat_status != null:
		chat_status.text = ""
	var attach := _find_control(base, "GameContextAttach") as Button
	if chat_input != null and attach != null:
		chat_input.text = ""
		attach.emit_signal("pressed")
		_check(chat_input.text.find("工程上下文") >= 0, "game_context_attach", chat_input.text)
		chat_input.text = ""
	# G232: context chips are interactive editor anchors. Clicking a chip asks
	# the editor to locate that context; × removes it; + toggles it back.
	var scene_chip := _find_control(base, "GameContextSceneChip") as Control
	var selection_chip := _find_control(base, "GameContextSelectionChip") as Control
	var script_chip := _find_control(base, "GameContextScriptChip") as Control
	_check(scene_chip != null and selection_chip != null and script_chip != null and
			scene_chip.has_connections("gui_input") and
			selection_chip.has_connections("gui_input") and
			script_chip.has_connections("gui_input"),
			"game_context_chips_clickable")
	var context_add := _find_control(base, "GameContextAdd") as MenuButton
	_check(context_add != null and context_add.get_popup().item_count == 3,
			"game_context_add_present", context_add.get_popup().item_count if context_add != null else "missing")
	if context_add != null and scene_chip != null:
		var context_add_popup := context_add.get_popup()
		context_add_popup.id_pressed.emit(0)
		for i in range(2):
			await get_tree().process_frame
		_check(not scene_chip.visible, "game_context_toggle_hide")
		context_add_popup.id_pressed.emit(0)
		for i in range(2):
			await get_tree().process_frame
		_check(scene_chip.visible, "game_context_toggle_restores")
		var scene_remove := _find_control(base, "GameContextSceneRemove") as Button
		_check(scene_remove != null, "game_context_remove_button")
		if scene_remove != null:
			scene_remove.pressed.emit()
			for i in range(2):
				await get_tree().process_frame
			_check(not scene_chip.visible, "game_context_remove_hides")
		context_add_popup.id_pressed.emit(0)
		for i in range(2):
			await get_tree().process_frame
		_check(scene_chip.visible, "game_context_toggle_restores_after_remove")
	if scene_chip != null and chat_status != null:
		chat_status.text = ""
		var chip_click := InputEventMouseButton.new()
		chip_click.button_index = MOUSE_BUTTON_LEFT
		chip_click.pressed = true
		scene_chip.emit_signal("gui_input", chip_click)
		for i in range(2):
			await get_tree().process_frame
		_check(not chat_status.text.strip_edges().is_empty(), "game_context_chip_click_status", chat_status.text)
	var changes_review := _find_control(base, "ChatChangesReview") as Button
	_check(changes_review != null and changes_review.text == "查看改动",
			"g232_changes_review_present",
			changes_review.text if changes_review != null else "missing")
	if changes_review != null and chat_status != null:
		chat_status.text = ""
		changes_review.pressed.emit()
		for i in range(2):
			await get_tree().process_frame
		_check(chat_page != null and chat_page.visible and not chat_status.text.strip_edges().is_empty(),
				"g232_changes_review_keeps_chat", {"status": chat_status.text})
	var empty_grid := _find_control(base, "ChatEmptyGrid") as GridContainer
	_check(empty_grid != null and empty_grid.get_child_count() == 4, "chat_empty_capability_cards",
			empty_grid.get_child_count() if empty_grid != null else "missing")
	var chat_main_size := _find_control(base, "ChatMain") as Control
	var chat_empty_size := _find_control(base, "ChatEmpty") as Control
	var composer_control := _find_control(base, "ChatComposer") as Control
	if chat_main_size != null and chat_empty_size != null and composer_control != null:
		print("G166_SIZE chat_main=", chat_main_size.size, " empty=", chat_empty_size.size,
				" composer=", composer_control.size, " pos=", composer_control.position)

	var headers_ok := true
	for key in PAGE_KEYS:
		var title := _find_control(base, "PageTitle_" + key) as Label
		if title == null or title.text.strip_edges().is_empty():
			headers_ok = false
			print("G166_HEADER_MISSING=", key)
	_check(headers_ok, "page_headers_present", PAGE_KEYS)

	var team_open_probe := _find_control(base, "ChatTeamBadge") as Button
	if team_open_probe != null:
		team_open_probe.emit_signal("pressed")
	for i in range(8):
		await get_tree().process_frame
	var team_hub_entry := _find_control(base, "WorkbenchHubTeam") as Button
	if team_hub_entry != null:
		team_hub_entry.pressed.emit()
	for i in range(16):
		await get_tree().process_frame
	var cards := _find_control(base, "AgentsRosterCards") as GridContainer
	_check(cards != null, "team_cards_present")
	if cards != null:
		# Two columns need 348px; narrower scroll viewports (360px dock or the
		# headless fixture) collapse the roster to a single column.
		var team_scroll_probe := _find_control(base, "TeamScroll") as Control
		var expected_columns := 1 if team_scroll_probe != null and team_scroll_probe.size.x < 348.0 else 2
		_check(cards.columns == expected_columns, "team_cards_columns_fit",
				{"columns": cards.columns, "expected": expected_columns,
				"scroll": team_scroll_probe.size.x if team_scroll_probe != null else -1.0})
		_check(cards.get_child_count() >= 6, "team_cards_roster", cards.get_child_count())
		print("G166_SIZE cards=", cards.size, " first=", (cards.get_child(0) as Control).size)
		var engine_card: Control = null
		for card in cards.get_children():
			if String(card.get_meta("role", "")) == "engine-core":
				engine_card = card as Control
				break
		_check(engine_card != null, "team_engine_core_card")
		if engine_card != null:
			var role_name := engine_card.get_node_or_null("CardBody/RoleName") as Label
			var role_task := engine_card.get_node_or_null("CardBody/RoleTask") as Label
			_check(role_name != null and role_name.text == "引擎核心", "team_card_role_chinese",
					role_name.text if role_name != null else "missing")
			_check(role_task != null and not role_task.text.is_empty(), "team_card_task_line",
					role_task.text if role_task != null else "missing")

	# Screenshots are taken only in headful runs. Chat first; team second so the
	# evidence has both the conversation empty state and the roster layout.
	var team_close_probe := _find_control(base, "WorkbenchBack") as Button
	if team_close_probe != null:
		team_close_probe.emit_signal("pressed")
	for i in range(26):
		await get_tree().process_frame
	var body_scroll := _find_control(base, "ChatBodyScroll") as ScrollContainer
	var body_box := _find_control(base, "ChatBody") as Control
	var cards_box := _find_control(base, "ChatCards") as Control
	var cards_host := cards_box.get_parent() if cards_box != null else null
	var cards_under_body := body_box != null and (cards_host == body_box or
			(cards_host != null and cards_host.get_name() == "ChatCardsMargin" and cards_host.get_parent() == body_box))
	_check(cards_box != null and body_box != null and cards_under_body,
			"g206_single_scroll")
	var empty_box := _find_control(base, "ChatEmpty") as Control
	var status_label := _find_control(base, "ChatStatus") as Control
	var status_bar := _find_control(base, "ChatStatusBar") as Control
	var composer_box := _find_control(base, "ChatComposer") as Control
	var shell_box := _find_control(base, "ChatShell") as Control
	var tab_box := _find_control(base, "Chat") as Control
	var main_box := _find_control(base, "ChatMain") as Control
	print("G166_CHATBOX tabs=", dock_pages.size if dock_pages != null else "missing", " tab=", tab_box.size if tab_box != null else "missing",
			" shell=", shell_box.size if shell_box != null else "missing",
			" main=", main_box.size if main_box != null else "missing",
			" sidebar=", sidebar.size if sidebar != null else "missing")
	print("G166_CHATBODY scroll=", body_scroll.size if body_scroll != null else "missing",
			" pos=", body_scroll.position if body_scroll != null else "missing",
			" body=", body_box.size if body_box != null else "missing",
			" empty_vis=", empty_box.visible if empty_box != null else "missing",
			" empty=", empty_box.size if empty_box != null else "missing",
			" status_vis=", status_label.visible if status_label != null else "missing",
			" status_pos=", status_label.position if status_label != null else "missing",
			" composer_pos=", composer_box.position if composer_box != null else "missing")

	if body_scroll != null and composer_box != null:
		var chat_bar := body_scroll.get_v_scroll_bar()
		var chat_content := body_scroll.get_child(0) as Control
		var chat_overflow := chat_content != null and chat_content.size.y > body_scroll.size.y + 1.0
		_check(not chat_overflow or chat_bar.max_value > chat_bar.page + 1.0, "chat_body_scrolls",
				{"max": chat_bar.max_value, "page": chat_bar.page, "overflow": chat_overflow})
		var visible_rect := (dock_pages if dock_pages != null else base).get_global_rect()
		var composer_rect := composer_box.get_global_rect()
		_check(composer_rect.position.y >= visible_rect.position.y - 1.0
				and composer_rect.end.y <= visible_rect.end.y + 2.0,
				"chat_composer_visible", {"composer": composer_rect, "viewport": visible_rect})
		var shift_status := _find_control(base, "ShiftHeaderStatusPill") as Control
		_check(status_bar != null and (status_bar.visible or (shift_active and shift_status != null and shift_status.is_visible_in_tree())),
				"chat_statusbar_present", {"legacy": status_bar.visible if status_bar != null else "missing",
				"shift": shift_active})
		var status_meta := _find_control(base, "ChatStatusMeta") as Label
		_check(status_meta != null and status_meta.visible and status_meta.text.find("上下文") >= 0
				and status_meta.text.find("个文件") >= 0, "chat_status_meta_present",
				status_meta.text if status_meta != null else "missing")
		var view_output := _find_control(base, "ChatViewOutput") as Button
		_check(view_output != null and view_output.text == "查看输出"
				and view_output.get_parent() != null and view_output.get_parent().get_name() == "ChatStatusRow"
				and (view_output.is_visible_in_tree() or shift_active),
				"g233_view_output_button", {"text": view_output.text if view_output != null else "missing",
				"visible": view_output.is_visible_in_tree() if view_output != null else false, "shift": shift_active})
		if view_output != null and chat_status != null:
			chat_status.text = ""
			view_output.pressed.emit()
			for i in range(3):
				await get_tree().process_frame
			_check(chat_page != null and chat_page.visible and not chat_status.text.strip_edges().is_empty(),
					"g233_view_output_opens_editor", {"status": chat_status.text})
		if status_bar != null:
			var status_rect := status_bar.get_global_rect()
			_check((not status_bar.visible and shift_active) or status_rect.position.y >= composer_rect.end.y - 1.0,
					"chat_status_below_composer", {"status": status_rect, "composer": composer_rect,
					"visible": status_bar.visible, "shift": shift_active})

	_save_shot("--g166-shot-chat=", "shot_chat_saved")

	var review_open_probe := _find_control(base, "ChatTeamBadge") as Button
	if review_open_probe != null:
		review_open_probe.emit_signal("pressed")
	for i in range(6):
		await get_tree().process_frame
	var review_hub_entry := _find_control(base, "WorkbenchHubReview") as Button
	if review_hub_entry != null:
		review_hub_entry.pressed.emit()
	for i in range(8):
		await get_tree().process_frame
	var review_list := _find_control(base, "ReviewFiles") as ItemList
	_check(review_list != null, "g199_review_files_present")
	_check(_find_control(base, "ReviewStatus") != null, "g199_review_status_present")
	var review_split := _find_control(base, "ReviewSplit") as HSplitContainer
	_check(review_split != null and review_split.get_child_count() == 2,
			"g199_review_split_present", review_split.get_child_count() if review_split != null else "missing")
	var review_selected := _find_control(base, "ReviewSelected") as Label
	_check(review_selected != null and not review_selected.text.strip_edges().is_empty(),
			"g199_review_selected_present", review_selected.text if review_selected != null else "missing")
	var review_keep := _find_control(base, "ReviewKeep") as Button
	_check(review_keep != null and review_keep.text.begins_with("应用") and review_keep.disabled,
			"g220_review_apply_state",
			{"text": review_keep.text if review_keep != null else "missing",
			"disabled": review_keep.disabled if review_keep != null else "missing"})
	var review_ask := _find_control(base, "ReviewAsk") as Button
	_check(review_ask != null and review_ask.text == "对差异提问" and review_ask.disabled,
			"g221_review_ask_state",
			{"text": review_ask.text if review_ask != null else "missing",
			"disabled": review_ask.disabled if review_ask != null else "missing"})
	_save_shot("--g166-shot-review=", "shot_review_saved")

	# Team roster now lives in the visible Team drawer; open it for layout/scroll checks.
	var team_open := _find_control(base, "ChatTeamBadge") as Button
	if team_open != null:
		team_open.pressed.emit()
	for i in range(6):
		await get_tree().process_frame
	var team_hub_reopen := _find_control(base, "WorkbenchHubTeam") as Button
	if team_hub_reopen != null:
		team_hub_reopen.pressed.emit()
	for i in range(22):
		await get_tree().process_frame
	var team_scroll := _find_control(base, "TeamScroll") as ScrollContainer
	var team_log := _find_control(base, "AgentsLog") as Control
	var team_active := _find_control(base, "AgentsActive") as Control
	var team_log_toggle := _find_control(base, "AgentsLogToggle") as Button
	_check(team_active != null and not team_active.is_visible_in_tree(), "team_empty_activity_hidden")
	_check(team_log_toggle != null and team_log_toggle.is_visible_in_tree(), "team_log_toggle_present",
			team_log_toggle.text if team_log_toggle != null else "missing")
	_check(team_log != null and not team_log.is_visible_in_tree(), "team_log_collapsed_default")
	if team_log_toggle != null:
		team_log_toggle.pressed.emit()
		for i in range(3):
			await get_tree().process_frame
		_check(team_log != null and team_log.is_visible_in_tree() and team_log.size.y >= 100.0,
				"team_log_expands", team_log.size if team_log != null else "missing")
	if team_scroll != null and team_log != null:
		var team_bar := team_scroll.get_v_scroll_bar()
		var team_content := team_scroll.get_child(0) as Control
		var team_overflow := team_content != null and team_content.size.y > team_scroll.size.y + 1.0
		if team_overflow:
			team_scroll.scroll_vertical = int(team_bar.max_value - team_bar.page)
			for i in range(4):
				await get_tree().process_frame
		_check(not team_overflow or team_scroll.scroll_vertical > 0, "team_scrolls",
				{"max": team_bar.max_value, "page": team_bar.page, "scroll": team_scroll.scroll_vertical, "overflow": team_overflow})
		var team_rect := team_scroll.get_global_rect()
		var log_rect := team_log.get_global_rect()
		_check(log_rect.position.y < team_rect.end.y and log_rect.end.y > team_rect.position.y,
				"team_log_reachable", {"log": log_rect, "viewport": team_rect})
		team_scroll.scroll_vertical = 0
		for i in range(2):
			await get_tree().process_frame
	if team_log_toggle != null:
		team_log_toggle.pressed.emit()
		for i in range(2):
			await get_tree().process_frame
	_save_shot("--g166-shot-team=", "shot_team_saved")
	var team_back := _find_control(base, "WorkbenchBack") as Button
	if team_back != null:
		team_back.pressed.emit()
		for i in range(4):
			await get_tree().process_frame
	# WorkbenchBack in a sub page returns to the Hub; close the Hub too so the
	# dock can be resized to its narrow width without the Hub's minimum size.
	for close_i in range(2):
		var close_surface := _find_control(base, "WorkbenchSurface") as Control
		var close_back := _find_control(base, "WorkbenchBack") as Button
		if close_surface == null or not close_surface.visible or close_back == null:
			break
		close_back.pressed.emit()
		for i in range(4):
			await get_tree().process_frame

	# G180: the workbench is part of the editor dock, not a floating window.
	_check(_find_control(base, "WorkbenchSidecar") == null, "sidecar_removed")
	var dock := _find_class_owner(base, "AgentDock")
	print("G166_DOCK class=", dock.get_class() if dock != null else "missing",
			" side=", dock.call("is_side_locked") if dock != null else "missing",
			" slot=", dock.get("default_slot") if dock != null else "missing")
	_check(dock != null and dock.get("side_locked") == true, "dock_side_locked")
	_check(dock != null and dock.call("is_dock_slot_allowed", 1) == false, "dock_left_slot_blocked")
	_check(dock != null and dock.call("is_dock_slot_allowed", 4) == true, "dock_right_slot_allowed")
	_check(chat_page != null and base.get_window() == chat_page.get_window(), "dock_same_window")
	var base_rect := base.get_global_rect()
	var chat_rect := chat_page.get_global_rect() if chat_page != null else base_rect
	_check(chat_rect.get_center().x > base_rect.get_center().x, "dock_on_right_side",
			{"dock_center": chat_rect.get_center().x, "editor_center": base_rect.get_center().x})
	var headless := DisplayServer.get_name() == "headless"
	var dock_handle := _find_control(base, "AgentDockResizeHandle") as Control
	_check(dock_handle != null and dock_handle.is_visible_in_tree() and dock_handle.size.x >= 4.0,
			"dock_resize_handle_present", dock_handle.size if dock_handle != null else "missing")
	var dock_start_width := float(dock.size.x)
	_check(dock_start_width >= 359.0 and dock_start_width <= 521.0, "dock_width_in_range", dock_start_width)
	if dock_handle != null and dock != null:
		var press_pos := dock_handle.global_position + Vector2(3, 120)
		var press := InputEventMouseButton.new()
		press.button_index = MOUSE_BUTTON_LEFT
		press.pressed = true
		press.position = Vector2(3, 12)
		press.global_position = press_pos
		dock_handle.emit_signal("gui_input", press)
		var motion := InputEventMouseMotion.new()
		motion.button_mask = MOUSE_BUTTON_MASK_LEFT
		motion.position = Vector2(3, 12)
		motion.global_position = press_pos - Vector2(140, 0)
		dock_handle.emit_signal("gui_input", motion)
		var release := InputEventMouseButton.new()
		release.button_index = MOUSE_BUTTON_LEFT
		release.pressed = false
		release.position = Vector2(3, 12)
		release.global_position = press_pos - Vector2(140, 0)
		dock_handle.emit_signal("gui_input", release)
		for i in range(5):
			await get_tree().process_frame
		var dragged_width := float(dock.size.x)
		var drag_ok: bool = dragged_width >= 359.0 and dragged_width <= 521.0
		if not headless:
			drag_ok = drag_ok and dragged_width > dock_start_width + 20.0
		_check(drag_ok, "dock_width_drag_resizes_or_clamps",
				{"start": dock_start_width, "dragged": dragged_width, "headless": headless})
		var dbl := InputEventMouseButton.new()
		dbl.button_index = MOUSE_BUTTON_LEFT
		dbl.pressed = true
		dbl.double_click = true
		dbl.position = Vector2(3, 12)
		dbl.global_position = press_pos
		dock_handle.emit_signal("gui_input", dbl)
		for i in range(5):
			await get_tree().process_frame
		var reset_width := float(dock.size.x)
		var reset_ok: bool = reset_width >= 359.0 and reset_width <= 521.0
		if not headless:
			reset_ok = reset_ok and abs(reset_width - 424.0) <= 2.0
		_check(reset_ok, "dock_width_double_click_reset",
				{"width": reset_width, "headless": headless})
	var labels_toggle := _find_control(base, "RegionLabelsToggle") as Button
	# The SHIFT shell hides the legacy status row that hosts this toggle; the
	# control contract stays (the overlay checks below still exercise it).
	_check(labels_toggle != null and (labels_toggle.is_visible_in_tree() or shift_active),
			"region_labels_toggle_present", labels_toggle.text if labels_toggle != null else "missing")
	if labels_toggle != null:
		labels_toggle.pressed.emit()
		for i in range(8):
			await get_tree().process_frame
		var labels_overlay := _find_control(base, "AgentRegionLabelsOverlay") as Control
		var labels_right := _find_control(base, "RegionLabelAgentRight") as Control
		var labels_right_text := _find_control(base, "RegionLabelTextAgentRight") as Label
		_check(labels_overlay != null and labels_overlay.visible and labels_right != null and
				labels_right.visible and labels_right.size.x > 40.0 and labels_right_text != null and
				labels_right_text.text.find("Agent") >= 0,
				"region_labels_show", labels_right_text.text if labels_right_text != null else "missing")
		_save_shot("--g166-shot-regions=", "shot_regions_saved")
		labels_toggle.pressed.emit()
		for i in range(6):
			await get_tree().process_frame
		_check(labels_overlay != null and not labels_overlay.visible,
				"region_labels_hide", labels_overlay.visible if labels_overlay != null else "missing")

	# G199: permission uses outcome language in the composer toolbar. Three
	# primary choices stay on the menu; read-only is an advanced footer item.
	var tier_button := _find_control(base, "AgentTierButton") as MenuButton
	_check(tier_button != null, "tier_button_present")
	if tier_button != null:
		var tier_popup := tier_button.get_popup()
		var tier_labels: Array = []
		for i in range(tier_popup.get_item_count()):
			tier_labels.append(tier_popup.get_item_text(i))
		_check(tier_popup.get_item_count() == 3 and tier_labels == [
			"始终询问", "自动审批", "全部允许"
		], "tier_chinese_menu", tier_labels)
		var initial_tier := String(host.get_snapshot().get("tier", ""))
		_check(initial_tier == "danger", "tier_initial_danger", initial_tier)
		_check(tier_button.text.begins_with("自动审批"), "tier_badge_danger", tier_button.text)

		header_more.get_popup().id_pressed.emit(10)
		for i in range(6):
			await get_tree().process_frame
		var read_tier := String(host.get_snapshot().get("tier", ""))
		var read_tools := (host.get_snapshot().get("tools", []) as Array).size()
		_check(read_tier == "read-only", "tier_switch_readonly", read_tier)
		_check(tier_button.text.begins_with("只读"), "tier_badge_readonly", tier_button.text)

		tier_popup.emit_signal("id_pressed", 1)
		for i in range(6):
			await get_tree().process_frame
		var write_tier := String(host.get_snapshot().get("tier", ""))
		var write_tools := (host.get_snapshot().get("tools", []) as Array).size()
		_check(write_tier == "write", "tier_switch_write", write_tier)
		_check(tier_button.text.begins_with("始终询问"), "tier_badge_write", tier_button.text)
		_check(write_tools > read_tools, "tier_write_tools_expand",
				{"read_only": read_tools, "write": write_tools})

		var full_dialog := base.find_child("FullTierDialog", true, false) as ConfirmationDialog
		_check(full_dialog != null, "tier_full_confirm_present")
		if full_dialog != null:
			tier_popup.emit_signal("id_pressed", 3)
			for i in range(4):
				await get_tree().process_frame
			_check(String(host.get_snapshot().get("tier", "")) == "write",
					"tier_full_waits_for_confirm", host.get_snapshot().get("tier", ""))
			full_dialog.confirmed.emit()
			for i in range(4):
				await get_tree().process_frame
			_check(String(host.get_snapshot().get("tier", "")) == "full",
					"tier_full_confirmed", host.get_snapshot().get("tier", ""))
			full_dialog.hide()

		header_more.get_popup().id_pressed.emit(10)
		for i in range(6):
			await get_tree().process_frame
		_check(String(host.get_snapshot().get("tier", "")) == "read-only",
				"tier_switch_readonly_again", host.get_snapshot().get("tier", ""))
		_check(tier_button.text.begins_with("只读"), "tier_badge_readonly_again", tier_button.text)

	# G241: 360px narrow-width pass — panels must not overflow horizontally.
	if not headless and dock != null and dock_handle != null:
		var narrow_press_pos := dock_handle.global_position + Vector2(3, 120)
		var narrow_press := InputEventMouseButton.new()
		narrow_press.button_index = MOUSE_BUTTON_LEFT
		narrow_press.pressed = true
		narrow_press.position = Vector2(3, 12)
		narrow_press.global_position = narrow_press_pos
		dock_handle.emit_signal("gui_input", narrow_press)
		var narrow_motion := InputEventMouseMotion.new()
		narrow_motion.button_mask = MOUSE_BUTTON_MASK_LEFT
		narrow_motion.position = Vector2(3, 12)
		narrow_motion.global_position = narrow_press_pos + Vector2(260, 0)
		dock_handle.emit_signal("gui_input", narrow_motion)
		var narrow_release := InputEventMouseButton.new()
		narrow_release.button_index = MOUSE_BUTTON_LEFT
		narrow_release.pressed = false
		narrow_release.position = Vector2(3, 12)
		narrow_release.global_position = narrow_press_pos + Vector2(260, 0)
		dock_handle.emit_signal("gui_input", narrow_release)
		for i in range(8):
			await get_tree().process_frame
		var narrow_width := float(dock.size.x)
		_check(narrow_width >= 359.0 and narrow_width <= 365.0, "g241_narrow_width_360", narrow_width)
		var narrow_dock_rect: Rect2 = (dock as Control).get_global_rect()
		var narrow_header := _find_control(base, "AgentHeader") as Control
		var narrow_header_fit: bool = narrow_header != null and narrow_header.is_visible_in_tree() and narrow_header.get_global_rect().end.x <= narrow_dock_rect.end.x + 1.0
		if narrow_header != null:
			for header_child in narrow_header.get_children():
				var header_row_control := header_child as Control
				if header_row_control != null and header_row_control.is_visible_in_tree():
					for header_control in header_row_control.get_children():
						var header_item := header_control as Control
						if header_item != null and header_item.is_visible_in_tree() and header_item.get_global_rect().end.x > narrow_dock_rect.end.x + 1.0:
							narrow_header_fit = false
		_check(narrow_header_fit, "g241_narrow_header_fits", narrow_dock_rect)
		var narrow_context := _find_control(base, "GameContextBar") as Control
		var narrow_context_fit: bool = narrow_context != null and narrow_context.is_visible_in_tree() and narrow_context.get_global_rect().end.x <= narrow_dock_rect.end.x + 1.0
		var narrow_context_row := _find_control(base, "GameContextRow") as Control
		if narrow_context_row != null:
			var context_rect := narrow_context_row.get_global_rect()
			for context_child in narrow_context_row.get_children():
				var context_item := context_child as Control
				if context_item != null and context_item.is_visible_in_tree() and context_item.get_global_rect().end.x > context_rect.end.x + 1.0:
					narrow_context_fit = false
		_check(narrow_context_fit, "g241_narrow_context_fits", narrow_dock_rect)
		var narrow_composer_toolbar := _find_control(base, "ChatComposerToolbar") as Control
		var narrow_composer_fit: bool = narrow_composer_toolbar != null and narrow_composer_toolbar.is_visible_in_tree() and narrow_composer_toolbar.get_global_rect().end.x <= narrow_dock_rect.end.x + 1.0
		if narrow_composer_toolbar != null:
			for toolbar_child in narrow_composer_toolbar.get_children():
				var toolbar_item := toolbar_child as Control
				if toolbar_item != null and toolbar_item.is_visible_in_tree() and toolbar_item.get_global_rect().end.x > narrow_dock_rect.end.x + 1.0:
					narrow_composer_fit = false
		_check(narrow_composer_fit, "g241_narrow_composer_fits", narrow_dock_rect)
		var narrow_model_button := _find_control(base, "ChatModelButton") as Button
		_check(narrow_model_button != null and narrow_model_button.is_visible_in_tree(), "g241_narrow_model_button_present")
		if narrow_model_button != null:
			narrow_model_button.pressed.emit()
			for i in range(6):
				await get_tree().process_frame
			var narrow_model_popup := _find_control(base, "ChatModelPopup") as Control
			_check(narrow_model_popup != null and narrow_model_popup.visible, "g241_narrow_model_popup_opens")
			if narrow_model_popup != null and narrow_model_popup.visible:
				var popup_rect := narrow_model_popup.get_global_rect()
				_check(popup_rect.position.x >= narrow_dock_rect.position.x - 1.0 and popup_rect.end.x <= narrow_dock_rect.end.x + 1.0,
						"g241_narrow_model_popup_fits", {"popup": popup_rect, "dock": narrow_dock_rect})
				var model_entry := _find_control(base, "ChatModelMenuModel") as Button
				if model_entry != null:
					model_entry.pressed.emit()
					for i in range(6):
						await get_tree().process_frame
				var model_back := _find_control(base, "ChatModelMenuBack") as Button
				_check(model_back != null and model_back.is_visible_in_tree() and model_back.size.x >= 28.0 and model_back.size.y >= 28.0,
						"g241_narrow_model_back_hit", model_back.size if model_back != null else "missing")
				var model_search := _find_control(base, "ChatModelSearch") as LineEdit
				_check(model_search != null and model_search.is_visible_in_tree(), "g241_narrow_model_search_visible")
				var model_row := _find_control(base, "ChatModelMenuItem0") as Button
				_check(model_row != null and model_row.size.y >= 44.0, "g241_narrow_model_row_height",
						model_row.size if model_row != null else "missing")
				var esc_key := InputEventKey.new()
				esc_key.keycode = KEY_ESCAPE
				esc_key.pressed = true
				narrow_model_popup.get_viewport().push_input(esc_key)
				for i in range(4):
					await get_tree().process_frame
				_check(not narrow_model_popup.visible, "g241_narrow_model_popup_esc_closes")

		var narrow_badge := _find_control(base, "ChatTeamBadge") as Button
		if narrow_badge != null:
			narrow_badge.pressed.emit()
		for i in range(10):
			await get_tree().process_frame
		var narrow_surface := _find_control(base, "WorkbenchSurface") as Control
		_check(narrow_surface != null and narrow_surface.is_visible_in_tree(), "g241_narrow_hub_opens",
				narrow_surface.size if narrow_surface != null else "missing")
		if narrow_surface != null:
			var hub_rect := narrow_surface.get_global_rect()
			var hub_fit := true
			var hub_entries := ["WorkbenchHubTasks", "WorkbenchHubTeam", "WorkbenchHubActivity",
					"WorkbenchHubProblems", "WorkbenchHubResources", "WorkbenchHubApprovals", "WorkbenchHubReview"]
			for entry_name in hub_entries:
				var entry := _find_control(narrow_surface, entry_name) as Button
				if entry == null or not entry.is_visible_in_tree() or entry.get_global_rect().size.x < 200.0 or entry.get_global_rect().end.x > hub_rect.end.x + 1.0:
					hub_fit = false
			_check(hub_fit, "g241_narrow_hub_rows_fit", {"width": narrow_width, "hub": hub_rect})
			var narrow_title := _find_control(narrow_surface, "WorkbenchTitle") as Label
			var narrow_more := _find_control(narrow_surface, "WorkbenchMore") as Button
			var narrow_auto := _find_control(narrow_surface, "WorkbenchAutoResume") as CheckBox
			var head_fit := narrow_title != null and narrow_title.is_visible_in_tree() and narrow_title.text.length() > 0
			if narrow_more != null:
				head_fit = head_fit and narrow_more.get_global_rect().end.x <= hub_rect.end.x + 1.0
			if narrow_auto != null:
				head_fit = head_fit and narrow_auto.get_global_rect().end.x <= hub_rect.end.x + 1.0
			_check(head_fit, "g241_narrow_hub_head_fits", {"title": narrow_title.size if narrow_title != null else "missing"})
			_save_shot("--g166-shot-narrow-hub=", "shot_narrow_hub_saved")

			var narrow_team_entry := _find_control(narrow_surface, "WorkbenchHubTeam") as Button
			if narrow_team_entry != null:
				narrow_team_entry.pressed.emit()
			for i in range(10):
				await get_tree().process_frame
			var narrow_team_page := _find_control(narrow_surface, "WorkbenchPageTeam") as Control
			_check(narrow_team_page != null and narrow_team_page.is_visible_in_tree(), "g241_narrow_team_opens")
			var narrow_team_scroll := _find_control(narrow_surface, "TeamScroll") as ScrollContainer
			if narrow_team_scroll != null:
				var scroll_rect := narrow_team_scroll.get_global_rect()
				var narrow_actions := _find_control(narrow_surface, "AgentsActions") as HFlowContainer
				var actions_fit := narrow_actions != null and narrow_actions.is_visible_in_tree()
				if narrow_actions != null:
					for child in narrow_actions.get_children():
						var action := child as Control
						if action != null and action.is_visible_in_tree() and action.get_global_rect().end.x > scroll_rect.end.x + 1.0:
							actions_fit = false
				_check(actions_fit, "g241_narrow_team_actions_fit", {"scroll": scroll_rect})
				var narrow_roster_toggle := _find_control(narrow_surface, "AgentsRosterToggle") as Button
				if narrow_roster_toggle != null:
					narrow_roster_toggle.button_pressed = true
					for i in range(8):
						await get_tree().process_frame
				var narrow_roster := _find_control(narrow_surface, "AgentsRosterCards") as GridContainer
				var narrow_one_column: bool = narrow_roster != null and narrow_roster.visible and narrow_roster.columns == 1
				_check(narrow_one_column, "g241_narrow_roster_one_column",
						narrow_roster.columns if narrow_roster != null else "missing")
				var cards_fit: bool = narrow_roster != null and narrow_roster.get_child_count() > 0
				if narrow_roster != null:
					for card in narrow_roster.get_children():
						var card_control := card as Control
						if card_control != null and card_control.get_global_rect().end.x > scroll_rect.end.x + 1.0:
							cards_fit = false
				_check(cards_fit, "g241_narrow_roster_cards_fit", {"scroll": scroll_rect})
				if narrow_roster_toggle != null:
					narrow_roster_toggle.button_pressed = false
					for i in range(4):
						await get_tree().process_frame
				_save_shot("--g166-shot-narrow-team=", "shot_narrow_team_saved")
		var narrow_back := _find_control(base, "WorkbenchBack") as Button
		if narrow_back != null:
			narrow_back.pressed.emit()
			for i in range(4):
				await get_tree().process_frame
		# Restore the persisted default width so later runs start at 424px.
		var reset_pos := dock_handle.global_position + Vector2(3, 120)
		var reset_click := InputEventMouseButton.new()
		reset_click.button_index = MOUSE_BUTTON_LEFT
		reset_click.pressed = true
		reset_click.double_click = true
		reset_click.position = Vector2(3, 12)
		reset_click.global_position = reset_pos
		dock_handle.emit_signal("gui_input", reset_click)
		for i in range(6):
			await get_tree().process_frame
		var restored_width := float(dock.size.x)
		_check(abs(restored_width - 424.0) <= 2.0, "g241_narrow_reset_width", restored_width)

	_finish(0)
