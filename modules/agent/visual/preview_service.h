#pragma once

// Automatic before/after evidence for the execution stage. This is deliberately
// not a tool: it never changes the scene, never calls the model and never asks
// for approval. It only snapshots the editor viewport that is already rendered.
//
// The caller (AgentHost) captures a "before" frame immediately before a visual
// write and schedules the "after" frame a few process frames later, once the
// editor has redrawn the mutation and no nested Main::iteration() is running.

#include "core/io/image.h"
#include "core/variant/dictionary.h"

namespace agent {

class PreviewService {
public:
	// p_chat_id and p_call_id are only used to build a safe relative file name.
	// Returns {status: ok|unavailable, path, absolute_path, width, height, reason}.
	static Dictionary capture_editor(const String &p_chat_id, const String &p_call_id, const String &p_kind);
	// In-memory viewport frame for the live theater. No disk write, no tool call.
	// Returns a null image and fills r_reason on failure.
	static Ref<Image> capture_editor_image(int p_max_width = 480, String *r_reason = nullptr);
	// Project node paths to normalized rectangles on the current editor 2D/3D
	// viewport. Returns [{label, path, rect: Rect2}] with 0..1 coordinates; an
	// empty array means "no 2D/3D view / no resolvable nodes". Read-only.
	static Array project_editor_nodes(const Array &p_node_paths);
	// Draw the projected node outlines onto a copy of an editor viewport image.
	// Used when a screenshot is sent to a vision model, so the model sees the
	// same blue boxes as the execution stage. The source image is not modified;
	// r_boxes receives the number of drawn boxes and r_box_info (when provided)
	// receives compact {label, path, rect} diagnostics in 0..1 coordinates.
	// Returns p_image when there is nothing to draw.
	static Ref<Image> decorate_image_with_nodes(const Ref<Image> &p_image,
			const Array &p_node_paths, int *r_boxes = nullptr, Array *r_box_info = nullptr);
	// Select the resolvable nodes in the editor's scene tree. This is an explicit
	// user action from the theater, not part of live capture; it never mutates the
	// scene or the undo stack. Returns the number of selected nodes and fills
	// r_reason when nothing could be selected.
	static int select_editor_nodes(const Array &p_node_paths, String *r_reason = nullptr);
	// Select the nodes and, when the current main screen is 2D/3D, ask the
	// editor camera to frame the selection. This is still an explicit user
	// action: it never mutates the scene or the undo stack. Returns the number
	// of selected nodes; r_reason is filled only when framing was unavailable.
	static int focus_editor_nodes(const Array &p_node_paths, String *r_reason = nullptr);
	// Persist the read-only execution history for one chat under
	// `user://agent/visual/<project-key>/<chat>/execution.json`. Only metadata
	// and relative preview paths are stored; image bytes stay in the existing
	// PNG files. The project key keeps two projects that both use `chat_1`
	// from reading or overwriting each other's evidence.
	static void set_project_root(const String &p_project_root);
	static String visual_chat_dir(const String &p_chat_id);
	static void save_execution_history(const String &p_chat_id, const Dictionary &p_state, const Array &p_history);
	// Restore the same payload. Returns {state: Dictionary, history: Array};
	// stale entries whose preview file no longer exists are dropped.
	static Dictionary load_execution_history(const String &p_chat_id);
	// Best-effort housekeeping for this project's preview/evidence tree. Only
	// files under its `user://agent/visual/<project-key>/` are touched.
	static void cleanup_old_previews(int p_days = 7);

private:
	static String project_key;
	static String _visual_root();
};

} // namespace agent
