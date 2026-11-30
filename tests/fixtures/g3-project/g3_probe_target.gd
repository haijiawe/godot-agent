@tool
extends Node2D

signal probe_signal(value: int)
signal runtime_signal(value: int)

var probe_value := 0
var runtime_value := 0

func on_probe_signal(value: int) -> void:
	probe_value = value

func on_runtime_signal(value: int) -> void:
	runtime_value = value
