#pragma once

// 整个面板只在编辑器构建里存在（template 构建没有 editor/，也不该有编辑器 dock）。
// 这个 guard 必须放在 #include 之前：editor/docks/editor_dock.h 本身在 template
// 构建里根本不存在，先 include 再 guard 等于白 guard。
#ifdef TOOLS_ENABLED

#include "editor/docks/editor_dock.h"

#include "core/variant/dictionary.h"

class Button;
class Label;
class RichTextLabel;
class Tree;

// 编辑器内的 AgentHost 面板。
//
// 为什么要有它：在这之前 agent 的全部存在感都在一个 WebSocket 端口后面——
// 用户在编辑器里看不到任何迹象，只能开命令行 `agentctl` 才知道"它还在不在、
// 刚才那三次调用为什么失败"。面板把三件事搬进界面：端点与档位、最近调用、
// 事件流。
//
// 它读数据的方式是**被动接收快照**（refresh(Dictionary)），自己不认识
// Dispatcher / EventHub：
//
// - ui/ 是 layer 4，但它一行业务逻辑都没有，也就不需要知道 dispatch/ 与 event/
//   的内部结构；让它 include 那两个头会把"界面改动逼着后端跟着改"变成常态。
// - 快照由 runtime/ 每 N 帧组装一次（它本来就知道帧）。这样面板的刷新频率与
//   后端的采集频率解耦，UI 再慢也拖不慢 agent。
//
// 线程：本类只在主线程存活与刷新。它不订阅事件（订阅是给外部 peer 的，要过
// 合流/限流），读的是 EventHub::get_recent_events() 那份**合并前**的原始投递记录。
class AgentDock : public EditorDock {
	GDCLASS(AgentDock, EditorDock);

	Label *status_label = nullptr;
	Label *counters_label = nullptr;
	Label *traffic_label = nullptr;
	Tree *calls_tree = nullptr;
	RichTextLabel *events_view = nullptr;
	Button *copy_button = nullptr;

	// 上一次渲染时的序号：序号没变就整块跳过重建（面板 2 Hz 刷新，但接口
	// 可能被调得更频繁；没变还重建会造成可见的闪烁）。
	uint64_t shown_call_seq = 0;
	uint64_t shown_event_seq = 0;

	int shown_port = 0;

	void _copy_endpoint();

protected:
	static void _bind_methods();
	void _notification(int p_what);

public:
	// p_snapshot 的键见 runtime/agent_runtime.cpp 的 _build_dock_snapshot()：
	// listening / port / tier / caps / tools / peers / requests / errors /
	// events_sent / events_dropped / call_seq / event_seq / calls / events。
	void refresh(const Dictionary &p_snapshot);

	AgentDock();
};

#endif // TOOLS_ENABLED