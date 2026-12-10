extends Node

var calls := 0

func _ready() -> void:
	set_process(true)

func _process(_delta: float) -> void:
	tick()

func tick() -> void:
	calls += 1
