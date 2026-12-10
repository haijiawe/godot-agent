extends Node2D

const PLAYER_SPEED := 200.0

var coins := 0

@onready var player: ColorRect = $Player
@onready var coin: ColorRect = $Coin
@onready var hud: Label = $HUD
@onready var title: Label = $Title

func _ready() -> void:
	if Engine.has_singleton("AgentHost"):
		var host = Engine.get_singleton("AgentHost")
		host.register_command("mini_collect", {"args": {}}, Callable(self, "_cmd_collect"))
		host.register_command("mini_state", {"args": {}}, Callable(self, "_cmd_state"))
	print("MINI_READY")

func _process(delta: float) -> void:
	var dir := Input.get_vector("ui_left", "ui_right", "ui_up", "ui_down")
	player.position += dir * PLAYER_SPEED * delta
	player.position.x = clampf(player.position.x, 0.0, 640.0 - player.size.x)
	player.position.y = clampf(player.position.y, 0.0, 360.0 - player.size.y)
	if coin.visible and _center_distance() < 30.0:
		_collect()

func _center_distance() -> float:
	var p: Vector2 = player.position + player.size * 0.5
	var c: Vector2 = coin.position + coin.size * 0.5
	return p.distance_to(c)

func _collect() -> void:
	if not coin.visible:
		return
	coin.visible = false
	coins += 1
	hud.text = "Coins: %d" % coins
	title.text = "YOU WIN!"

func _state() -> Dictionary:
	return {"coins": coins, "hud": hud.text, "coin_alive": coin.visible}

func _cmd_collect(_args = null) -> Dictionary:
	_collect()
	return _state()

func _cmd_state(_args = null) -> Dictionary:
	return _state()
