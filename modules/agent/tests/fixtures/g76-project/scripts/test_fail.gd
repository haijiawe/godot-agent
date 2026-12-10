extends RefCounted

func run() -> Dictionary:
	return {
		"passed": false,
		"failed": 1,
		"total": 1,
		"failures": ["boom"],
	}
