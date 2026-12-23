@tool
extends EditorPlugin

var failures: Array = []

const PAD_EN := "The quick brown fox jumps over the lazy dog while the editor scans the project tree for scripts, scenes and resources; "
const PAD_ZH := "编辑器正在扫描项目目录里的脚本、场景和资源，并把结果写入上下文缓存；"


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G422_PASS=", name)
	else:
		failures.append(name)
		print("G422_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _enter_tree() -> void:
	call_deferred("_run")


func _prompts() -> Array:
	var out: Array = []
	for i in range(10):
		var zh := PAD_ZH.repeat(6 + i)
		out.append("请阅读这段中文并回复 ok：%s（样本 %d）" % [zh, i])
	for i in range(10):
		var en := PAD_EN.repeat(5 + i)
		out.append("Summarize this sample and reply ok: %s (sample %d)" % [en, i])
	return out


func _run() -> void:
	for i in range(30):
		await get_tree().process_frame
	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return
	var endpoint := _cmdline_value("--g422-endpoint=")
	var config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g422-test-key",
		"model": "g422-mock",
		"max_steps": 2,
		"context_tokens": 120000,
		"max_tokens": 64,
		"timeout_sec": 20.0,
		"auto_continue": false,
	})
	_check(bool(config.get("configured", false)), "configured", config)
	if not bool(config.get("configured", false)):
		_finish(2)
		return

	var prompts := _prompts()
	for index in range(prompts.size()):
		var asked: Dictionary = host.llm_ask(prompts[index], "")
		if not bool(asked.get("ok", false)):
			_check(false, "ask_%d" % index, asked)
			continue
		var state: Dictionary = {}
		for frame in range(2400):
			await get_tree().process_frame
			state = host.llm_state()
			var phase := String(state.get("phase", ""))
			if phase == "done" or phase == "failed":
				break
		_check(String(state.get("phase", "")) == "done", "turn_%d_done" % index, state)
		var ctx: Dictionary = host.llm_context()
		print("G422_TURN ", index, " estimated=", int(ctx.get("estimated_tokens", -1)))
	_finish(0)


func _finish(code: int) -> void:
	print("G422_FAILURES=", failures.size())
	print("G422_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)
