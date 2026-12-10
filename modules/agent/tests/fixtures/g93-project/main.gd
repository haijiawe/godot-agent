@tool
extends Node

signal ping(value)

@export var hits: int = 0

func on_ping(value):
	hits += 1
