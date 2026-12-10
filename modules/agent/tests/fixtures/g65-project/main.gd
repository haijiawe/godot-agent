@tool
extends Node

@export var counter: int = 0

func bump(amount: int) -> int:
	counter += amount
	return counter

func get_counter() -> int:
	return counter
