@tool
extends Node2D

signal probe_signal(value: int)
signal runtime_signal(value: int)
signal probe_object_signal(node: Node)

var probe_value := 0
var runtime_value := 0
var probe_extra := 0

func on_probe_signal(value: int) -> void:
	probe_value = value

func on_probe_signal_wrong_type(value: String) -> void:
	pass

func on_probe_signal_no_args() -> void:
	pass

func on_probe_signal_extra_required(value: int, extra: int) -> void:
	pass

func on_probe_signal_extra_default(value: int, extra: int = 5) -> void:
	probe_value = value
	probe_extra = extra

func on_probe_object_node(node: Node) -> void:
	pass

func on_probe_object_node2d(node: Node2D) -> void:
	pass

func on_runtime_signal(value: int) -> void:
	runtime_value = value
