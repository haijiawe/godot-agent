extends Node

var score := 0
var jump_frames := 0
var commands_registered := false

@export var hp: int = 10
var last_key := ""
var last_mouse_button := 0
var last_mouse_position := Vector2.ZERO
var last_wheel_factor := 0.0
var mouse_clicks := 0
var mouse_motion_count := 0
var touch_presses := 0
var touch_releases := 0
var touch_drag_count := 0
var last_touch_position := Vector2.ZERO
var last_touch_index := -1
var last_touch_canceled := false
var ui_clicks := 0
var last_ui_action := ""
var last_submitted := ""

@onready var start_button: Button = $UI/Root/StartButton
@onready var name_edit: LineEdit = $UI/Root/NameEdit


func _enter_tree() -> void:
	if not InputMap.has_action("jump"):
		InputMap.add_action("jump")


func _ready() -> void:
	var host = Engine.get_singleton("AgentHost")
	if host != null:
		commands_registered = host.register_command(
			"set_score",
			{"args": {"value": "int"}},
			Callable(self, "_set_score")
		)
		host.register_command(
			"get_state",
			{"args": {}},
			Callable(self, "_get_state")
		)
		host.register_command(
			"echo",
			{"args": {"text": "string"}},
			Callable(self, "_echo")
		)
	if start_button != null:
		start_button.pressed.connect(_on_start_pressed)
	if name_edit != null:
		name_edit.text_submitted.connect(_on_name_submitted)
	print("G4_GAME_READY commands=", commands_registered)


func _process(_delta: float) -> void:
	if Input.is_action_pressed("jump"):
		jump_frames += 1


func _input(event: InputEvent) -> void:
	if event is InputEventKey and event.pressed and not event.echo:
		last_key = OS.get_keycode_string(event.keycode)
	elif event is InputEventMouseButton:
		last_mouse_button = event.button_index
		last_mouse_position = event.position
		if event.pressed:
			mouse_clicks += 1
			if event.button_index == MOUSE_BUTTON_WHEEL_UP or event.button_index == MOUSE_BUTTON_WHEEL_DOWN:
				last_wheel_factor = event.factor
	elif event is InputEventMouseMotion:
		mouse_motion_count += 1
		last_mouse_position = event.position
	elif event is InputEventScreenTouch:
		last_touch_index = event.index
		last_touch_position = event.position
		last_touch_canceled = event.canceled
		if event.pressed:
			touch_presses += 1
		else:
			touch_releases += 1
	elif event is InputEventScreenDrag:
		touch_drag_count += 1
		last_touch_index = event.index
		last_touch_position = event.position


func _on_start_pressed() -> void:
	ui_clicks += 1
	last_ui_action = "start"


func _on_name_submitted(text: String) -> void:
	last_submitted = text
	last_ui_action = "name_submit"


func _set_score(args: Dictionary) -> Dictionary:
	score = int(args.get("value", 0))
	return {"score": score}


func _get_state(_args: Dictionary) -> Dictionary:
	return {
		"score": score,
		"jump_frames": jump_frames,
		"hp": hp,
		"last_key": last_key,
		"last_mouse_button": last_mouse_button,
		"last_mouse_position": [last_mouse_position.x, last_mouse_position.y],
		"last_wheel_factor": last_wheel_factor,
		"mouse_clicks": mouse_clicks,
		"mouse_motion_count": mouse_motion_count,
		"touch_presses": touch_presses,
		"touch_releases": touch_releases,
		"touch_drag_count": touch_drag_count,
		"last_touch_position": [last_touch_position.x, last_touch_position.y],
		"last_touch_index": last_touch_index,
		"last_touch_canceled": last_touch_canceled,
		"ui_clicks": ui_clicks,
		"last_ui_action": last_ui_action,
		"last_submitted": last_submitted,
	}


func _echo(args: Dictionary) -> String:
	return String(args.get("text", ""))


func get_player() -> Node:
	return $Player


func take_damage(amount: int) -> int:
	hp -= amount
	return hp


func get_hp() -> int:
	return hp
