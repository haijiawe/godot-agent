extends Node

var marker := "g259"

func _ready() -> void:
	print("G259_READY")
	get_tree().create_timer(0.5).timeout.connect(_break_here)

func _break_here() -> void:
	var local_alpha := 7
	var local_beta := "hello"
	var local_sum := local_alpha + 35
	marker = "after_break"
	print("G259_AFTER_BREAK sum=", local_sum)
