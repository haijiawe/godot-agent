extends CharacterBody3D
class_name NorthstarPlayer

## Release fixture player. The exported speed and signal are intentionally
## simple so the release gate can verify code search and scene wiring.

signal damaged(amount: int)

@export var speed: float = 6.0
@export var max_health: int = 100

var health: int = 100


func take_damage(amount: int) -> void:
	health = maxi(0, health - amount)
	damaged.emit(amount)


func reset_player() -> void:
	health = max_health
	velocity = Vector3.ZERO
