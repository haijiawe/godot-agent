class_name G2Symbols
extends Node

signal ready_changed(value: int)

enum State {
	IDLE,
	RUNNING,
}

const MAX_SPEED := 10

@export var speed: int = 1
var _private := 0

class Inner:
	var inner_value := 2

	func inner_ping() -> void:
		pass

func ping() -> void:
	pass

func _ready() -> void:
	pass
