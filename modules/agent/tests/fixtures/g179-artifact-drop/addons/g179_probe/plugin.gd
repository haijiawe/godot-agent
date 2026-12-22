@tool
extends EditorPlugin

# G179 artifact drop probe: editor payloads (nodes, files, resources,
# inspector properties and generic editor data) must become readable context in
# the chat composer without being sent automatically.

var failures: Array = []
var base: Control
var dock: Control
var overlay: Control
var chat_input: TextEdit
var chat_status: Label
var composer_attachments: Control


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G179_PASS=", name)
	else:
		failures.append(name)
		print("G179_FAIL=", name, " ", JSON.stringify(detail))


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


func _pump(frames: int) -> void:
	for i in range(frames):
		await get_tree().process_frame


func _save_shot(prefix: String, check_name: String) -> void:
	var shot := _cmdline_value(prefix)
	if shot.is_empty():
		return
	var image := base.get_viewport().get_texture().get_image()
	var error := image.save_png(shot)
	_check(error == OK, check_name, error)


func _begin_drag(data: Variant) -> void:
	var preview := Label.new()
	preview.text = "拖动数据"
	dock.force_drag(data, preview)
	await _pump(3)


func _end_drag(at: Vector2) -> void:
	var vp := dock.get_viewport()
	var motion := InputEventMouseMotion.new()
	motion.position = at
	motion.global_position = at
	motion.button_mask = MOUSE_BUTTON_MASK_LEFT
	vp.push_input(motion, true)
	await _pump(2)
	var release := InputEventMouseButton.new()
	release.button_index = MOUSE_BUTTON_LEFT
	release.pressed = false
	release.position = at
	release.global_position = at
	vp.push_input(release, true)
	await _pump(6)


func _attachment_count() -> int:
	return composer_attachments.get_child_count() if composer_attachments != null else 0


func _last_attachment_text() -> String:
	if composer_attachments == null or composer_attachments.get_child_count() == 0:
		return ""
	var index := composer_attachments.get_child_count() - 1
	var chip := composer_attachments.get_child(index)
	var title := _find_control(chip, "ComposerAttachmentTitle" + str(index)) as Label
	var subtitle := _find_control(chip, "ComposerAttachmentSubtitle" + str(index)) as Label
	return "%s\n%s\n%s" % [
		title.text if title != null else "",
		subtitle.text if subtitle != null else "",
		chip.tooltip_text,
	]


func _last_attachment_icon() -> String:
	if composer_attachments == null or composer_attachments.get_child_count() == 0:
		return ""
	var chip := composer_attachments.get_child(composer_attachments.get_child_count() - 1)
	return String(chip.get_meta("artifact_icon", ""))


func _last_attachment_icon_rendered() -> bool:
	if composer_attachments == null or composer_attachments.get_child_count() == 0:
		return false
	var index := composer_attachments.get_child_count() - 1
	var chip := composer_attachments.get_child(index)
	var icon_rect := _find_control(chip, "ComposerAttachmentIcon" + str(index)) as TextureRect
	return icon_rect != null and icon_rect.texture != null


func _clear_attachments() -> void:
	if composer_attachments == null:
		return
	for guard in range(40):
		if composer_attachments.get_child_count() == 0:
			return
		var chip := composer_attachments.get_child(0)
		var close := _find_control(chip, "ComposerAttachmentClose0") as Button
		if close == null:
			chip.queue_free()
		else:
			close.emit_signal("pressed")
		await _pump(1)
	_check(composer_attachments.get_child_count() == 0, "attachment_clear_helper")


func _click_control(control: Control) -> void:
	var vp := control.get_viewport()
	var center := control.get_global_rect().get_center()
	Input.warp_mouse(center)
	var motion := InputEventMouseMotion.new()
	motion.position = center
	motion.global_position = center
	vp.push_input(motion, true)
	await _pump(1)
	var press := InputEventMouseButton.new()
	press.button_index = MOUSE_BUTTON_LEFT
	press.pressed = true
	press.position = center
	press.global_position = center
	vp.push_input(press, true)
	await _pump(1)
	var release := InputEventMouseButton.new()
	release.button_index = MOUSE_BUTTON_LEFT
	release.pressed = false
	release.position = center
	release.global_position = center
	vp.push_input(release, true)
	await _pump(4)


func _drop_artifact(data: Variant, shot_prefix := "") -> Dictionary:
	await _clear_attachments()
	chat_input.text = ""
	chat_status.text = ""
	get_window().move_to_foreground()
	get_window().grab_focus()
	await _pump(2)
	var dock_rect := dock.get_global_rect()
	# Keep the OS cursor over the dock so the real viewport drag path stays
	# armed even when the editor window opens behind another window.
	Input.warp_mouse(dock_rect.get_center())
	await _pump(2)
	await _begin_drag(data)
	var visible := overlay.visible
	var overlay_rect := overlay.get_global_rect()
	if not shot_prefix.is_empty():
		_save_shot(shot_prefix, "shot_drop_saved")
	await _end_drag(dock_rect.get_center())
	return {
		"visible": visible,
		"overlay_rect": overlay_rect,
		"dock_rect": dock_rect,
		"text": _last_attachment_text(),
		"icon": _last_attachment_icon(),
		"input": chat_input.text,
		"attachment_count": _attachment_count(),
		"status": chat_status.text,
		"hidden_after": not overlay.visible,
	}


func _check_editor_icons() -> void:
	var theme := EditorInterface.get_editor_theme()
	var names := [
		"File", "Folder", "Node3D", "Node", "Edit", "AudioEffect",
		"AudioBusLayout", "Animation", "Skeleton3D", "Script", "Keyboard",
		"Translation", "GodotFile", "Add", "Shader", "FileList",
	]
	for icon_name in names:
		_check(theme != null and theme.get_icon(icon_name, "EditorIcons") != null,
				"editor_icon_" + icon_name)


func _run() -> void:
	get_window().move_to_foreground()
	get_window().grab_focus()
	var fs = EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	await _pump(30)

	base = EditorInterface.get_base_control()
	dock = _find_control(base, "Agent")
	_check(dock != null, "dock_present")
	if dock == null:
		_finish(2)
		return
	overlay = _find_control(dock, "ArtifactDropOverlay")
	chat_input = _find_control(dock, "ChatInput") as TextEdit
	chat_status = _find_control(dock, "ChatStatus") as Label
	composer_attachments = _find_control(dock, "ComposerAttachments")
	_check(overlay != null, "overlay_present")
	_check(chat_input != null, "chat_input_present")
	_check(chat_status != null, "chat_status_present")
	_check(composer_attachments != null, "composer_attachments_present")
	_check_editor_icons()
	if overlay == null or chat_input == null or chat_status == null or composer_attachments == null:
		_finish(2)
		return
	# The placeholder advertises the attachment entry point; dropping is proven
	# by the real drag payloads below. Require a non-empty hint that still names
	# @ so a copy edit cannot silently empty the composer.
	_check(not chat_input.placeholder_text.strip_edges().is_empty()
			and chat_input.placeholder_text.find("@") >= 0, "composer_placeholder_hint",
			chat_input.placeholder_text)

	# 0. Empty-state starters must react to a real click. The SHIFT shell renders
	# ShiftStarterButton rows; the legacy ChatEmpty cards live in the hidden
	# classic body, so accept either surface depending on the active shell.
	var shift_starter := _find_control(dock, "ShiftStarterButton") as Button
	if shift_starter != null and shift_starter.is_visible_in_tree():
		_check(true, "empty_chip_present")
		chat_input.text = ""
		chat_status.text = ""
		# Hide Send while pressing the starter: SHIFT starts a turn when Send is
		# visible, which would race the drag-and-drop status checks below. With
		# Send hidden the starter exercises its fill path.
		var send_button := _find_control(dock, "ChatSend") as Button
		var send_was_visible := send_button != null and send_button.visible
		if send_button != null:
			send_button.visible = false
		shift_starter.pressed.emit()
		await _pump(2)
		if send_button != null:
			send_button.visible = send_was_visible
		_check(not chat_input.text.strip_edges().is_empty(),
				"empty_chip_click_fills_input", [chat_input.text, chat_status.text])
		_check(chat_input.text.find("场景") >= 0,
				"empty_chip_click_status", [chat_input.text, chat_status.text])
		chat_input.text = ""
	else:
		var empty_chip := _find_control(dock, "ChatEmptyChip0") as Control
		_check(empty_chip != null and empty_chip.is_visible_in_tree(), "empty_chip_present")
		if empty_chip != null:
			chat_input.text = ""
			await _click_control(empty_chip)
			_check(not chat_input.text.strip_edges().is_empty(), "empty_chip_click_fills_input", chat_input.text)
			_check(chat_status.text.find("已把动作填入输入框") >= 0, "empty_chip_click_status", chat_status.text)

	# 1. Filesystem payload.
	var file_result := await _drop_artifact(
			{"type": "files", "files": ["res://project.godot"]},
			"--g179-shot-drop=")
	_check(file_result.visible, "file_drag_overlay_visible")
	var dock_rect = file_result.dock_rect
	var overlay_rect = file_result.overlay_rect
	_check(overlay_rect.position.distance_to(dock_rect.position) < 2.0
			and absf(overlay_rect.size.x - dock_rect.size.x) < 2.0
			and absf(overlay_rect.size.y - dock_rect.size.y) < 2.0,
			"file_drag_overlay_covers_dock", {"overlay": overlay_rect, "dock": dock_rect})
	_check(file_result.text.find("（拖入数据：") >= 0
			and file_result.text.find("res://project.godot") >= 0,
			"file_drop_attachment", file_result.text)
	_check(file_result.input.is_empty(), "file_drop_input_empty", file_result.input)
	_check(file_result.attachment_count == 1, "file_drop_one_attachment", file_result.attachment_count)
	var file_chip := composer_attachments.get_child(0)
	var file_title := _find_control(file_chip, "ComposerAttachmentTitle0") as Label
	var file_subtitle := _find_control(file_chip, "ComposerAttachmentSubtitle0") as Label
	_check(file_title != null and file_title.text == "project.godot",
			"file_drop_title", file_title.text if file_title != null else "<null>")
	_check(file_subtitle != null
			and (file_subtitle.text == "res://project.godot" or file_subtitle.text.find("不支持") >= 0),
			"file_drop_subtitle", file_subtitle.text if file_subtitle != null else "<null>")
	_check(file_result.icon == "File", "file_drop_icon", file_result.icon)
	_check(_last_attachment_icon_rendered(), "file_drop_icon_rendered")
	_check(file_result.status.find("已加入") >= 0, "file_drop_status", file_result.status)
	_check(file_result.hidden_after, "file_drop_overlay_hidden")
	_save_shot("--g179-shot-filled=", "shot_filled_saved")

	# 2. Directory payload: folders must stay folders, not files.
	var dir_result := await _drop_artifact({
		"type": "files",
		"files": ["res://addons/g179_probe/"],
	})
	_check(dir_result.text.find("（拖入数据：") >= 0
			and dir_result.text.find("g179_probe") >= 0,
			"dir_drop_text", dir_result.text)
	_check(dir_result.icon == "Folder", "dir_drop_icon", dir_result.icon)
	_check(_last_attachment_icon_rendered(), "dir_drop_icon_rendered")

	# 3. Resource payload.
	var resource := Resource.new()
	resource.resource_name = "ProbeResource"
	var resource_result := await _drop_artifact({"type": "resource", "resource": resource})
	_check(resource_result.text.find("（拖入数据：") >= 0
			and resource_result.text.find("资源") >= 0
			and resource_result.text.find("ProbeResource") >= 0,
			"resource_drop_text", resource_result.text)
	_check(_last_attachment_icon_rendered(), "resource_drop_icon_rendered")

	# 3. Inspector property payload.
	var property_result := await _drop_artifact({
		"type": "obj_property",
		"object": dock,
		"property": "name",
		"value": dock.name,
	})
	_check(property_result.text.find("（拖入数据：") >= 0
			and property_result.text.find("属性") >= 0
			and property_result.text.find("name") >= 0,
			"property_drop_text", property_result.text)
	var property_chip := composer_attachments.get_child(0)
	var property_title := _find_control(property_chip, "ComposerAttachmentTitle0") as Label
	_check(property_title != null
			and (property_title.text == "名称" or property_title.text == "Name"),
			"property_drop_title", property_title.text if property_title != null else "<null>")

	# 4. Inspector array element.
	var array_result := await _drop_artifact({
		"type": "property_array_element",
		"object": dock,
		"property_array_prefix": "玩家/背包",
		"index": 2,
	})
	_check(array_result.text.find("数组元素") >= 0
			and array_result.text.find("玩家/背包[2]") >= 0
			and array_result.text.find("：玩家/背包[2]") >= 0,
			"array_element_drop_text", array_result.text)

	# 5. Audio bus and effect.
	var audio_result := await _drop_artifact({"type": "audio_bus_effect", "bus": 0, "effect": 0})
	_check(audio_result.text.find("音频效果") >= 0
			and audio_result.text.find("Master") >= 0,
			"audio_effect_drop_text", audio_result.text)
	var bus_result := await _drop_artifact({"type": "move_audio_bus", "index": 0})
	_check(bus_result.text.find("音频总线") >= 0 and bus_result.text.find("Master") >= 0,
			"audio_bus_drop_text", bus_result.text)

	# 6. Animation track.
	var animation := Animation.new()
	animation.resource_name = "G179Anim"
	animation.add_track(Animation.TYPE_VALUE)
	animation.add_track(Animation.TYPE_VALUE)
	animation.add_track(Animation.TYPE_VALUE)
	animation.track_set_path(2, "角色:position")
	var animation_result := await _drop_artifact({
		"type": "animation_track",
		"animation": animation,
		"track_path": "角色:position",
		"track_type": Animation.TYPE_VALUE,
		"group": "角色/跑步",
		"index": 2,
	})
	_check(animation_result.text.find("动画轨道") >= 0
			and animation_result.text.find("G179Anim") >= 0
			and animation_result.text.find("角色:position") >= 0
			and animation_result.text.find("属性值") >= 0,
			"animation_track_drop_text", animation_result.text)

	# 7. TreeItem-backed editor payloads.
	var tree := Tree.new()
	tree.name = "G179Tree"
	dock.add_child(tree)
	var tree_root := tree.create_item()
	var bone_item := tree.create_item(tree_root)
	bone_item.set_text(0, "Hips")
	bone_item.set_metadata(0, "bones/3")
	var bone_result := await _drop_artifact({"type": "skeleton_bone", "source": bone_item})
	_check(bone_result.text.find("骨骼") >= 0 and bone_result.text.find("Hips") >= 0
			and bone_result.text.find("bones/3") >= 0,
			"skeleton_bone_drop_text", bone_result.text)

	var action_item := tree.create_item(tree_root)
	action_item.set_text(0, "跳跃")
	action_item.set_meta("__action", {"events": [{}, {}]})
	var action_result := await _drop_artifact({"input_type": "action", "source": action_item})
	_check(action_result.text.find("输入映射") >= 0
			and action_result.text.find("动作 跳跃") >= 0
			and action_result.text.find("2 个事件") >= 0,
			"input_action_drop_text", action_result.text)

	var translation_item := tree.create_item(tree_root)
	translation_item.set_text(0, "菜单/开始游戏")
	translation_item.set_metadata(0, 3)
	var translation_result := await _drop_artifact({
		"type": "localization_editor_translation_item",
		"item": translation_item,
	})
	_check(translation_result.text.find("翻译") >= 0
			and translation_result.text.find("菜单/开始游戏") >= 0
			and translation_result.text.find("第 3 项") >= 0,
			"localization_drop_text", translation_result.text)
	tree.queue_free()

	# 8. Scripts, autoloads, export presets and remote scene nodes.
	var script_result := await _drop_artifact({
		"type": "script_list_element",
		"script_list_element": dock,
	})
	_check(script_result.text.find("脚本") >= 0, "script_drop_text", script_result.text)
	var autoload_result := await _drop_artifact({
		"type": "autoload",
		"autoloads": PackedStringArray(["G179Auto"]),
	})
	_check(autoload_result.text.find("自动加载") >= 0
			and autoload_result.text.find("G179Auto") >= 0,
			"autoload_drop_text", autoload_result.text)
	var preset_result := await _drop_artifact({"type": "export_preset", "preset": 0})
	_check(preset_result.text.find("导出预设") >= 0, "export_preset_drop_text", preset_result.text)
	var patch_result := await _drop_artifact({"type": "export_patch", "patch": 0})
	_check(patch_result.text.find("导出补丁") >= 0, "export_patch_drop_text", patch_result.text)
	var remote_result := await _drop_artifact("\"Root/Player\"")
	_check(remote_result.text.find("远程场景节点") >= 0
			and remote_result.text.find("Root/Player") >= 0,
			"remote_node_drop_text", remote_result.text)

	# 9. Scene-tree node payload.
	var scene_root := Node2D.new()
	scene_root.name = "DropRoot"
	var player := Node2D.new()
	player.name = "Player"
	scene_root.add_child(player)
	dock.add_child(scene_root)
	var node_result := await _drop_artifact({
		"type": "nodes",
		"nodes": [NodePath("Player")],
		"scene_root": scene_root,
	})
	_check(node_result.text.find("（拖入数据：") >= 0
			and node_result.text.find("Player") >= 0
			and node_result.text.find("Node2D") >= 0,
			"node_drop_text", node_result.text)
	scene_root.queue_free()

	# 10. Resource picker keeps the inspector property and sprite-frame index.
	var editor_property := EditorProperty.new()
	editor_property.name = "G179EditorProperty"
	editor_property.set_object_and_property(dock, "name")
	var picker := EditorResourcePicker.new()
	picker.name = "G179ResourcePicker"
	editor_property.add_child(picker)
	dock.add_child(editor_property)
	var picker_resource := Resource.new()
	picker_resource.resource_name = "PickerResource"
	var picker_result := await _drop_artifact({
		"type": "resource",
		"resource": picker_resource,
		"source_picker": picker.get_instance_id(),
	})
	_check(picker_result.text.find("资源") >= 0
			and picker_result.text.find("name = PickerResource") >= 0,
			"resource_picker_property_text", picker_result.text)
	editor_property.queue_free()

	var frame_resource := Resource.new()
	frame_resource.resource_name = "FrameResource"
	var frame_result := await _drop_artifact({
		"type": "resource",
		"resource": frame_resource,
		"frame": 4,
		"animation": "run",
	})
	_check(frame_result.text.find("精灵帧") >= 0
			and frame_result.text.find("FrameResource") >= 0
			and frame_result.text.find("第 5 帧") >= 0
			and frame_result.text.find("动画 run") >= 0,
			"sprite_frame_drop_text", frame_result.text)

	# 11. Remaining editor payloads: favorites, create-dialog favorites and
	# visual-shader add options.
	var favorite_result := await _drop_artifact({
		"type": "files",
		"files": ["res://project.godot"],
		"favorite": "all",
	})
	_check(favorite_result.text.find("收藏") >= 0
			and favorite_result.text.find("res://project.godot") >= 0,
			"favorite_file_drop_text", favorite_result.text)
	var create_result := await _drop_artifact({
		"type": "create_favorite_drag",
		"class": "CharacterBody2D",
	})
	_check(create_result.text.find("创建节点") >= 0
			and create_result.text.find("CharacterBody2D") >= 0,
			"create_favorite_drop_text", create_result.text)
	var shader_result := await _drop_artifact({
		"id": 12,
		"name": "UV",
		"category": "Input",
	})
	_check(shader_result.text.find("可视化着色器节点") >= 0
			and shader_result.text.find("Input/UV") >= 0
			and shader_result.text.find("编号 12") >= 0,
			"visual_shader_drop_text", shader_result.text)
	var remote_root_result := await _drop_artifact("\".\"")
	_check(remote_root_result.text.find("远程场景节点") >= 0
			and remote_root_result.text.find("场景根") >= 0,
			"remote_root_drop_text", remote_root_result.text)

	# 12. Empty editor payloads (shortcut reorder) are not context.
	var empty_result := await _drop_artifact({})
	_check(empty_result.text.is_empty(), "empty_payload_ignored", empty_result.text)

	# 13. Unknown editor payloads still become key/value context.
	var generic_result := await _drop_artifact({
		"type": "g179_custom_payload",
		"label": "自定义数据",
		"count": 7,
	})
	_check(generic_result.text.find("（拖入数据：") >= 0
			and generic_result.text.find("label=") >= 0
			and generic_result.text.find("自定义数据") >= 0
			and generic_result.text.find("count=7") >= 0,
			"generic_drop_text", generic_result.text)

	# 14. The attachment chip can be removed with its own close button.
	var close_button := _find_control(composer_attachments.get_child(0), "ComposerAttachmentClose0") as Button
	_check(close_button != null, "attachment_close_present")
	if close_button != null:
		await _click_control(close_button)
		_check(_attachment_count() == 0, "attachment_close_removes_chip", _attachment_count())
		_check(chat_status.text.find("已移除附件") >= 0, "attachment_close_status", chat_status.text)

	# 15. A file dropped from the OS over the Agent dock is context, not a
	# request to copy it into the project.
	await _clear_attachments()
	var os_file := OS.get_temp_dir().path_join("g179-os-drop.txt")
	var os_write := FileAccess.open(os_file, FileAccess.WRITE)
	if os_write != null:
		os_write.store_string("dropped from the desktop")
		os_write.close()
	var project_copy := ProjectSettings.globalize_path("res://").path_join("g179-os-drop.txt")
	if FileAccess.file_exists(project_copy):
		DirAccess.remove_absolute(project_copy)
	chat_input.text = ""
	chat_status.text = ""
	get_window().move_to_foreground()
	get_window().grab_focus()
	await _pump(2)
	Input.warp_mouse(dock.get_global_rect().get_center())
	await _pump(6)
	get_window().emit_signal("files_dropped", PackedStringArray([os_file]))
	await _pump(8)
	var staged_path := "user://agent/drops/g179-os-drop.txt"
	var staged_abs := ProjectSettings.globalize_path(staged_path)
	var os_attachment := _last_attachment_text()
	var os_chip := composer_attachments.get_child(composer_attachments.get_child_count() - 1)
	var os_title := _find_control(os_chip, "ComposerAttachmentTitle0") as Label
	var os_subtitle := _find_control(os_chip, "ComposerAttachmentSubtitle0") as Label
	_check(os_title != null and os_title.text == "g179-os-drop.txt",
			"os_file_drop_title", os_title.text if os_title != null else "<null>")
	_check(os_subtitle != null
			and (os_subtitle.text == os_file or os_subtitle.text.find("不支持") >= 0),
			"os_file_drop_subtitle", os_subtitle.text if os_subtitle != null else "<null>")
	_check(_last_attachment_icon() == "File", "os_file_drop_icon", _last_attachment_icon())
	_check(_last_attachment_icon_rendered(), "os_file_drop_icon_rendered")
	_check(os_attachment.find("本机文件") >= 0
			and os_attachment.find(staged_path) >= 0
			and os_attachment.find(os_file) >= 0,
			"os_file_drop_attachment", os_attachment)
	_check(chat_input.text.is_empty(), "os_file_drop_input_empty", chat_input.text)
	_check(_attachment_count() == 1, "os_file_drop_one_attachment", _attachment_count())
	_check(FileAccess.file_exists(staged_abs), "os_file_staged", staged_abs)
	_check(not FileAccess.file_exists(project_copy), "os_file_not_copied", project_copy)
	chat_input.set_caret_column(0)
	await _pump(2)
	_save_shot("--g179-shot-os=", "os_shot_saved")
	DirAccess.remove_absolute(staged_abs)
	DirAccess.remove_absolute(os_file)

	# 16. OS directory payload: the same drop path must keep the folder type.
	var os_folder := OS.get_temp_dir().path_join("g179-os-folder")
	DirAccess.make_dir_recursive_absolute(os_folder)
	var staged_folder := "user://agent/drops/g179-os-folder"
	DirAccess.remove_absolute(ProjectSettings.globalize_path(staged_folder))
	await _clear_attachments()
	Input.warp_mouse(dock.get_global_rect().get_center())
	await _pump(6)
	get_window().emit_signal("files_dropped", PackedStringArray([os_folder]))
	await _pump(8)
	var folder_attachment := _last_attachment_text()
	var folder_chip := composer_attachments.get_child(composer_attachments.get_child_count() - 1)
	var folder_title := _find_control(folder_chip, "ComposerAttachmentTitle0") as Label
	_check(folder_title != null and folder_title.text == "g179-os-folder",
			"os_dir_drop_title", folder_title.text if folder_title != null else "<null>")
	_check(_last_attachment_icon() == "Folder", "os_dir_drop_icon", _last_attachment_icon())
	_check(_last_attachment_icon_rendered(), "os_dir_drop_icon_rendered")
	_check(folder_attachment.find("本机目录") >= 0 and folder_attachment.find(os_folder) >= 0,
			"os_dir_drop_attachment", folder_attachment)
	_check(DirAccess.dir_exists_absolute(ProjectSettings.globalize_path(staged_folder)),
			"os_dir_staged", staged_folder)
	DirAccess.remove_absolute(ProjectSettings.globalize_path(staged_folder))
	DirAccess.remove_absolute(os_folder)

	# 17. Dock layout tabs are not data and must not trigger the drop surface.
	await _clear_attachments()
	chat_input.text = ""
	await _begin_drag({
		"type": "tab",
		"tab_type": "tab_container_tab",
		"from_path": String(dock.get_path()),
		"tab_index": 0,
	})
	_check(not overlay.visible, "tab_drag_ignored")
	await _end_drag(dock.get_global_rect().get_center())
	_check(chat_input.text.is_empty(), "tab_drag_leaves_composer_empty", chat_input.text)
	_check(_attachment_count() == 0, "tab_drag_leaves_no_attachment", _attachment_count())

	_finish(0)


func _finish(code: int) -> void:
	print("G179_FAILURES=", failures.size())
	print("G179_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)


func _enter_tree() -> void:
	call_deferred("_run")
