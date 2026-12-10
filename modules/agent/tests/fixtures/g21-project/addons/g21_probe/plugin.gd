@tool
extends EditorPlugin

var panel: VBoxContainer
var status: Label
var dialog: AcceptDialog


func _ready() -> void:
	panel = VBoxContainer.new()
	panel.name = "G21Panel"
	panel.custom_minimum_size = Vector2(280, 240)
	panel.visible = true

	status = Label.new()
	status.name = "G21Status"
	status.text = "idle"
	panel.add_child(status)

	var press := Button.new()
	press.name = "G21PressButton"
	press.text = "G21 Press"
	press.pressed.connect(_on_press)
	panel.add_child(press)

	var duplicate_a := Button.new()
	duplicate_a.name = "G21DuplicateA"
	duplicate_a.text = "G21 Duplicate"
	duplicate_a.pressed.connect(_on_duplicate_a)
	panel.add_child(duplicate_a)

	var duplicate_b := Button.new()
	duplicate_b.name = "G21DuplicateB"
	duplicate_b.text = "G21 Duplicate"
	duplicate_b.pressed.connect(_on_duplicate_b)
	panel.add_child(duplicate_b)

	var disabled := Button.new()
	disabled.name = "G21DisabledButton"
	disabled.text = "G21 Disabled"
	disabled.disabled = true
	panel.add_child(disabled)

	var line := LineEdit.new()
	line.name = "G21Line"
	line.placeholder_text = "G21 Line"
	line.text_changed.connect(_on_text_changed)
	panel.add_child(line)

	var option := OptionButton.new()
	option.name = "G21Option"
	option.add_item("Alpha", 0)
	option.add_item("Beta", 1)
	option.select(0)
	option.item_selected.connect(_on_option_selected)
	panel.add_child(option)

	var menu := MenuButton.new()
	menu.name = "G21Menu"
	menu.text = "G21 Menu"
	menu.get_popup().add_item("One", 0)
	menu.get_popup().add_item("Two", 1)
	menu.get_popup().id_pressed.connect(_on_menu_pressed)
	panel.add_child(menu)

	var open_dialog := Button.new()
	open_dialog.name = "G21OpenDialog"
	open_dialog.text = "G21 Open Dialog"
	open_dialog.pressed.connect(_open_dialog)
	panel.add_child(open_dialog)

	dialog = AcceptDialog.new()
	dialog.name = "G21Dialog"
	dialog.title = "G21 Dialog"
	dialog.dialog_text = "G21 dialog body"
	dialog.ok_button_text = "Apply"
	dialog.confirmed.connect(_on_dialog_confirmed)
	dialog.canceled.connect(_on_dialog_canceled)
	panel.add_child(dialog)

	add_control_to_dock(DOCK_SLOT_RIGHT_UL, panel)
	print("G21_UI_FIXTURE_READY")


func _on_press() -> void:
	status.text = "pressed"


func _on_duplicate_a() -> void:
	status.text = "duplicate-a"


func _on_duplicate_b() -> void:
	status.text = "duplicate-b"


func _on_text_changed(new_text: String) -> void:
	status.text = "text:" + new_text


func _on_option_selected(index: int) -> void:
	var option := panel.get_node("G21Option") as OptionButton
	status.text = "option:" + option.get_item_text(index)


func _on_menu_pressed(id: int) -> void:
	var menu := panel.get_node("G21Menu") as MenuButton
	status.text = "menu:" + menu.get_popup().get_item_text(id)


func _on_dialog_confirmed() -> void:
	status.text = "dialog:accepted"


func _on_dialog_canceled() -> void:
	status.text = "dialog:cancelled"


func _open_dialog() -> void:
	status.text = "dialog:opened"
	dialog.popup_centered()


func _exit_tree() -> void:
	if panel != null:
		remove_control_from_docks(panel)
