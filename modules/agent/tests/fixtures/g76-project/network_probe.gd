extends Node

var rpc_value: String = ""
var rpc_count: int = 0
var peer_joined: int = 0

func _ready() -> void:
	print("NETWORK_READY")

func _enter_tree() -> void:
	multiplayer.peer_connected.connect(_on_peer_connected)

func _on_peer_connected(id: int) -> void:
	peer_joined += 1
	print("NETWORK_PEER_JOINED=", id)

@rpc("any_peer", "call_local", "reliable")
func echo(payload: Variant) -> void:
	rpc_value = str(payload)
	rpc_count += 1
	print("NET_RPC_RECEIVED=", rpc_value)
