extends Node

## Autoload used by the release fixture. The project.query task must see it.

var score: int = 0
var wave: int = 1


func add_score(value: int) -> void:
	score += value
