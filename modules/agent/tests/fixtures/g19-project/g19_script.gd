extends RefCounted


func run(a: int = 0, b: int = 0) -> Dictionary:
	print("G19_SCRIPT_MARKER a=%d b=%d" % [a, b])
	return {"sum": a + b, "tag": "G19"}


func ping() -> String:
	print("G19_SCRIPT_PING")
	return "pong"
