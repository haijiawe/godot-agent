extends Node3D

# 运行时闭环测试的被测体：三个可观察量，各有用途。
#   frame_count —— 每帧 +1，冻结时钟时**继续**增长（进程还在跑）
#   elapsed     —— 每帧加 delta，冻结时钟时**停止**增长（时间被冻住）
#   press_count —— 每帧轮询 Input.is_action_pressed("jump")，注入动作时增长
#
# 为什么用轮询而不是 _input()：runtime.action.press 只改 Input 的动作状态，
# 不伪造 InputEvent，所以事件回调收不到——这不是缺陷，是不伪造输入的代价。

var frame_count: int = 0
var press_count: int = 0
var elapsed: float = 0.0


func _process(delta: float) -> void:
	frame_count += 1
	elapsed += delta
	if Input.is_action_pressed("jump"):
		press_count += 1
