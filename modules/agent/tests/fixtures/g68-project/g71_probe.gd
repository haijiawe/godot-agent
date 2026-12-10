extends Node

var key_events: Array[String] = []
var key_releases: Array[String] = []
var joy_buttons: Array[int] = []
var joy_releases: Array[int] = []
var joy_axes := {}
var mouse_buttons: Array = []
var mouse_motions: Array = []


func _input(event: InputEvent) -> void:
	if event is InputEventKey:
		if event.echo:
			return
		if event.pressed:
			key_events.append(OS.get_keycode_string(event.keycode))
		else:
			key_releases.append(OS.get_keycode_string(event.keycode))
	elif event is InputEventJoypadButton:
		if event.pressed:
			joy_buttons.append(event.button_index)
		else:
			joy_releases.append(event.button_index)
	elif event is InputEventJoypadMotion:
		joy_axes[str(event.axis)] = event.axis_value
	elif event is InputEventMouseButton:
		mouse_buttons.append([event.button_index, event.pressed, event.position.x, event.position.y])
	elif event is InputEventMouseMotion:
		mouse_motions.append([event.position.x, event.position.y, event.relative.x, event.relative.y])


func get_state() -> Dictionary:
	return {
		"key_events": key_events,
		"key_releases": key_releases,
		"joy_buttons": joy_buttons,
		"joy_releases": joy_releases,
		"joy_axes": joy_axes,
		"mouse_buttons": mouse_buttons,
		"mouse_motions": mouse_motions,
	}


func reset() -> void:
	key_events.clear()
	key_releases.clear()
	joy_buttons.clear()
	joy_releases.clear()
	joy_axes.clear()
	mouse_buttons.clear()
	mouse_motions.clear()
