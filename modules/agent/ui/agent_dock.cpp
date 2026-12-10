#include "ui/agent_dock.h"

#ifdef TOOLS_ENABLED

#include "agent_host.h"
#include "llm/llm_providers.h"
#include "visual/execution_presentation.h"
#include "visual/preview_service.h"

#include "core/io/json.h"
#include "core/io/http_client.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/io/resource.h"
#include "core/io/resource_loader.h"
#include "core/input/input_event.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/config/project_settings.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/message_queue.h"
#include "core/object/script_language.h"
#include "core/templates/hash_set.h"
#include "editor/docks/filesystem_dock.h"
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/export/editor_export.h"
#include "editor/inspector/editor_inspector.h"
#include "editor/inspector/editor_property_name_processor.h"
#include "editor/inspector/editor_resource_picker.h"
#include "editor/script/script_editor_base.h"
#include "editor/script/script_editor_plugin.h"
#include "editor/settings/editor_settings.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/center_container.h"
#include "scene/gui/check_box.h"
#include "scene/gui/check_button.h"
#include "scene/gui/color_rect.h"
#include "scene/gui/dialogs.h"
#include "scene/gui/grid_container.h"
#include "scene/gui/item_list.h"
#include "scene/gui/label.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/menu_button.h"
#include "scene/gui/option_button.h"
#include "scene/gui/panel_container.h"
#include "scene/gui/popup.h"
#include "scene/gui/progress_bar.h"
#include "scene/gui/rich_text_label.h"
#include "scene/gui/scroll_container.h"
#include "scene/gui/separator.h"
#include "scene/gui/spin_box.h"
#include "scene/gui/split_container.h"
#include "scene/gui/tab_container.h"
#include "scene/gui/text_edit.h"
#include "scene/gui/texture_button.h"
#include "scene/gui/texture_rect.h"
#include "scene/resources/image_texture.h"
#include "scene/gui/tree.h"
#include "scene/main/window.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/http_request.h"
#include "scene/resources/animation.h"
#include "scene/resources/image_texture.h"
#include "scene/resources/style_box_flat.h"
#include "scene/resources/theme.h"
#include "servers/audio/audio_server.h"

namespace agent {

static bool _is_user_attachment_path(const String &p_path) {
	const String ext = p_path.get_extension().to_lower();
	return ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "webp" ||
			ext == "pdf" || ext == "wav" || ext == "mp3" ||
			ext == "mp4" || ext == "m4v" || ext == "webm" || ext == "mov";
}

// The composer is a real multiline editor, but Enter still sends the message.
// A plain TextEdit would insert a newline before the dock ever sees the key, so
// the small subclass owns that one policy and leaves Shift+Enter to the base
// control.
class AgentComposerInput : public TextEdit {
	static constexpr int MIN_HEIGHT = 46;
	static constexpr int MAX_HEIGHT = 180;

	Callable submit_callable;

public:
	// Grow with the draft up to a comfortable ceiling, then let TextEdit own the
	// overflow scroll. Without this the composer stayed at one line and the top
	// of a long prompt disappeared as soon as it wrapped.
	Size2 get_minimum_size() const override {
		Size2 ms = TextEdit::get_minimum_size();
		ms.y = CLAMP(ms.y, real_t(MIN_HEIGHT), real_t(MAX_HEIGHT));
		return ms;
	}

	void set_submit_callable(const Callable &p_callable) {
		submit_callable = p_callable;
	}

	void gui_input(const Ref<InputEvent> &p_event) override {
		const Ref<InputEventKey> key = p_event;
		if (key.is_valid() && key->is_pressed() && !key->is_echo() &&
				key->get_keycode() == Key::ENTER && !key->is_shift_pressed()) {
			if (submit_callable.is_valid()) {
				submit_callable.call_deferred();
			}
			accept_event();
			return;
		}
		TextEdit::gui_input(p_event);
	}
};

class AgentExecutionOverlay : public Control {
	// A rotated CanvasItem is a quadrilateral on screen, not an axis-aligned
	// rectangle. Draw the exact four corners and use the same polygon for mouse
	// hit testing; controls that are only axis-aligned still render as a box.
	class NodeBoxView : public Control {
		PackedVector2Array polygon;
		Label *label = nullptr;
		String path;
		Callable select_callable;
		Callable focus_callable;
		bool hovered = false;

		bool _contains(const Point2 &p_point) const {
			if (polygon.size() < 3) {
				return Rect2(Vector2(), get_size()).has_point(p_point);
			}
			bool inside = false;
			for (int i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
				const Vector2 &a = polygon[i];
				const Vector2 &b = polygon[j];
				if (((a.y > p_point.y) != (b.y > p_point.y)) &&
						p_point.x < (b.x - a.x) * (p_point.y - a.y) / (b.y - a.y) + a.x) {
					inside = !inside;
				}
			}
			return inside;
		}

		void _on_gui_input(const Ref<InputEvent> &p_event) {
			const Ref<InputEventMouseButton> button = p_event;
			if (button.is_null() || !button->is_pressed() || button->get_button_index() != MouseButton::LEFT) {
				return;
			}
			if (!_contains(button->get_position()) || path.is_empty()) {
				return;
			}
			if (button->is_double_click() && focus_callable.is_valid()) {
				focus_callable.call_deferred(path);
			} else if (select_callable.is_valid()) {
				select_callable.call_deferred(path);
			}
			accept_event();
		}

		void _on_mouse_entered() {
			hovered = true;
			queue_redraw();
		}

		void _on_mouse_exited() {
			hovered = false;
			queue_redraw();
		}

	public:
		NodeBoxView(const Callable &p_select, const Callable &p_focus) {
			select_callable = p_select;
			focus_callable = p_focus;
			set_mouse_filter(Control::MOUSE_FILTER_STOP);
			set_default_cursor_shape(Control::CURSOR_POINTING_HAND);
			set_clip_contents(false);
			label = memnew(Label);
			label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			label->set_clip_text(true);
			label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			label->add_theme_font_size_override("font_size", 9);
			label->add_theme_color_override("font_color", Color(0.86f, 0.96f, 1.0f));
			add_child(label);
			connect("gui_input", callable_mp(this, &NodeBoxView::_on_gui_input));
			connect("mouse_entered", callable_mp(this, &NodeBoxView::_on_mouse_entered));
			connect("mouse_exited", callable_mp(this, &NodeBoxView::_on_mouse_exited));
			connect("draw", callable_mp(this, &NodeBoxView::_on_draw));
		}

		Label *get_label() const { return label; }

		void set_path(const String &p_path) { path = p_path; }

		void set_polygon(const PackedVector2Array &p_polygon) {
			polygon = p_polygon;
			set_meta("handle_count", polygon.size() <= 12 ? polygon.size() : 0);
			queue_redraw();
		}

		bool has_point(const Point2 &p_point) const override {
			return _contains(p_point);
		}

		void _on_draw() {
			if (polygon.size() < 3) {
				return;
			}
			const Color fill = hovered ? Color(0.08f, 0.34f, 0.52f, 0.62f)
					: Color(0.04f, 0.12f, 0.18f, 0.48f);
			draw_colored_polygon(polygon, fill);
			PackedVector2Array outline = polygon;
			outline.push_back(polygon[0]);
			const Color stroke = hovered ? Color(0.62f, 0.92f, 1.0f, 1.0f)
					: Color(0.30f, 0.78f, 1.0f, 0.95f);
			draw_polyline(outline, stroke, hovered ? 2.4f : 1.5f, true);
			if (polygon.size() <= 12) {
				for (int i = 0; i < polygon.size(); i++) {
					draw_circle(polygon[i], hovered ? 3.2f : 2.6f, Color(0.02f, 0.10f, 0.16f, 0.9f));
					draw_circle(polygon[i], hovered ? 2.2f : 1.7f, Color(0.92f, 0.99f, 1.0f, 0.98f));
				}
			}
		}
	};

	struct NodeBox {
		NodeBoxView *box = nullptr;
		Label *label = nullptr;
		String path;
	};

	Array boxes;
	Size2 frame_size;
	Vector<NodeBox> node_boxes;
	Callable select_callable;
	Callable focus_callable;
	bool fit_contain = false;

	void _ensure_box(int p_index) {
		while (node_boxes.size() <= p_index) {
			const int box_index = node_boxes.size();
			NodeBoxView *box = memnew(NodeBoxView(select_callable, focus_callable));
			add_child(box);
			NodeBox entry;
			entry.box = box;
			entry.label = box->get_label();
			node_boxes.push_back(entry);
		}
	}

	void _layout_boxes() {
		const Size2 area = get_size();
		int visible_count = 0;
		if (area.x > 0 && area.y > 0 && frame_size.x > 0 && frame_size.y > 0) {
			const real_t scale = fit_contain
					? MIN(area.x / frame_size.x, area.y / frame_size.y)
					: MAX(area.x / frame_size.x, area.y / frame_size.y);
			const Vector2 offset = (area - frame_size * scale) * 0.5f;
			for (int i = 0; i < boxes.size(); i++) {
				if (boxes[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary item = boxes[i];
				const Rect2 normalized = item.get("rect", Rect2());
				Array point_values = item.get("points", Array());
				PackedVector2Array normalized_points;
				for (int p = 0; p < point_values.size(); p++) {
					if (point_values[p].get_type() == Variant::VECTOR2) {
						normalized_points.push_back(Vector2(point_values[p]));
					}
				}
				if (normalized_points.size() < 3) {
					if (normalized.size.x <= 0 || normalized.size.y <= 0) {
						continue;
					}
					normalized_points.push_back(normalized.position);
					normalized_points.push_back(normalized.position + Vector2(normalized.size.x, 0));
					normalized_points.push_back(normalized.position + normalized.size);
					normalized_points.push_back(normalized.position + Vector2(0, normalized.size.y));
				}
				Vector2 min_point = normalized_points[0];
				Vector2 max_point = normalized_points[0];
				for (int p = 1; p < normalized_points.size(); p++) {
					min_point = min_point.min(normalized_points[p]);
					max_point = max_point.max(normalized_points[p]);
				}
				_ensure_box(visible_count);
				NodeBox *box = &node_boxes.ptrw()[visible_count];
				const String box_path = String(item.get("path", ""));
				const Vector2 screen_size = (max_point - min_point) * frame_size * scale;
				const Vector2 box_size = screen_size.max(Vector2(26, 16));
				const Vector2 box_position = offset + min_point * frame_size * scale;
				box->box->set_position(box_position);
				box->box->set_size(box_size);
				PackedVector2Array local_polygon;
				const Vector2 padding = (box_size - screen_size) * 0.5f;
				for (int p = 0; p < normalized_points.size(); p++) {
					local_polygon.push_back(normalized_points[p] * frame_size * scale -
							min_point * frame_size * scale + padding);
				}
				box->box->set_polygon(local_polygon);
				box->box->set_meta("polygon_points", local_polygon);
				box->path = box_path;
				box->box->set_path(box_path);
				box->label->set_text(String(item.get("label", String())));
				box->label->set_position(Vector2(3, 2));
				box->label->set_size(Vector2(MAX(1.0f, box_size.x - 6), MAX(1.0f, box_size.y - 4)));
				box->box->set_tooltip_text(box_path.is_empty()
						? String()
						: String::utf8("单击在场景树中选中 ") + box->label->get_text() + String::utf8("；双击定位到视图"));
				box->box->set_visible(true);
				visible_count++;
			}
		}
		for (int i = visible_count; i < node_boxes.size(); i++) {
			node_boxes[i].box->set_visible(false);
		}
		set_visible(visible_count > 0);
	}

public:
	AgentExecutionOverlay() {
		set_name("ExecutionTheaterOverlay");
		set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		set_clip_contents(true);
		set_visible(false);
		connect("resized", callable_mp(this, &AgentExecutionOverlay::relayout));
	}

	void set_select_callable(const Callable &p_callable) {
		select_callable = p_callable;
	}

	void set_focus_callable(const Callable &p_callable) {
		focus_callable = p_callable;
	}

	void set_fit_contain(bool p_contain) {
		fit_contain = p_contain;
		_layout_boxes();
	}

	void relayout() {
		_layout_boxes();
	}

	void set_boxes(const Array &p_boxes, const Size2 &p_frame_size) {
		if (p_boxes.is_empty() || p_frame_size.x <= 0 || p_frame_size.y <= 0) {
			clear_boxes();
			return;
		}
		boxes = p_boxes.duplicate(true);
		frame_size = p_frame_size;
		_layout_boxes();
	}

	void clear_boxes() {
		boxes.clear();
		for (int i = 0; i < node_boxes.size(); i++) {
			node_boxes[i].box->set_visible(false);
		}
		set_visible(false);
	}
};

static String _shorten(const String &p_text, int p_limit) {
	if (p_text.length() <= p_limit) {
		return p_text;
	}
	return p_text.substr(0, p_limit) + String::utf8("…");
}

// Team members receive a long role brief followed by the actual delegated task.
// The dock should show the task/result, not the repeated role boilerplate.
static String _team_task_tail(const String &p_task) {
	const String marker = String::utf8("任务：\n");
	const int pos = p_task.find(marker);
	if (pos < 0) {
		return p_task.strip_edges();
	}
	return p_task.substr(pos + marker.length()).strip_edges();
}

static String _clock_label(int64_t p_seconds) {
	const int64_t seconds = MAX(0, p_seconds);
	if (seconds < 3600) {
		return vformat(String::utf8("%02d:%02d"), int(seconds / 60), int(seconds % 60));
	}
	return vformat(String::utf8("%d:%02d:%02d"), int(seconds / 3600),
			int((seconds % 3600) / 60), int(seconds % 60));
}

static String _elapsed_label(uint64_t p_then_ms) {
	const Time *time = Time::get_singleton();
	if (time == nullptr || p_then_ms == 0) {
		return String();
	}
	const uint64_t now_ms = uint64_t(time->get_unix_time_from_system() * 1000.0);
	const int64_t seconds = int64_t(now_ms > p_then_ms ? (now_ms - p_then_ms) / 1000 : 0);
	return _clock_label(seconds);
}

static String _ticks_ago_label(uint64_t p_then_ticks) {
	const OS *os = OS::get_singleton();
	if (os == nullptr || p_then_ticks == 0) {
		return String();
	}
	const uint64_t now_ms = os->get_ticks_msec();
	const int64_t seconds = int64_t(now_ms > p_then_ticks ? (now_ms - p_then_ticks) / 1000 : 0);
	return _clock_label(seconds);
}

// Borrow the running editor's own icon set. A hand-drawn icon would read as a
// plugin bolted onto Godot; these read as part of the editor.
static Ref<Texture2D> _editor_icon(const String &p_name) {
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor == nullptr) {
		return Ref<Texture2D>();
	}
	Ref<Theme> theme = editor->get_editor_theme();
	if (theme.is_null()) {
		return Ref<Texture2D>();
	}
	Ref<Texture2D> icon = theme->get_icon(p_name, "EditorIcons");
	if (icon.is_null() && p_name != "File") {
		icon = theme->get_icon("File", "EditorIcons");
	}
	return icon;
}

static Ref<Texture2D> _class_icon(const String &p_class, const String &p_fallback) {
	EditorNode *editor = EditorNode::get_singleton();
	if (editor == nullptr) {
		return Ref<Texture2D>();
	}
	return editor->get_class_icon(p_class, p_fallback);
}

static String _localized_property_name(const String &p_property, const String &p_class) {
	EditorPropertyNameProcessor *processor = EditorPropertyNameProcessor::get_singleton();
	if (processor == nullptr) {
		return p_property;
	}
	return processor->process_name(p_property, EditorPropertyNameProcessor::STYLE_LOCALIZED,
			p_property, p_class);
}

static const int kPreviewMaxDimension = 1024;
static const int kPreviewCacheMaxEntries = 24;

static Ref<Texture2D> _resize_preview(const Ref<Image> &p_image, bool &r_resized) {
	if (p_image.is_null() || p_image->is_empty()) {
		return Ref<Texture2D>();
	}
	const int width = p_image->get_width();
	const int height = p_image->get_height();
	if (width <= kPreviewMaxDimension && height <= kPreviewMaxDimension) {
		return ImageTexture::create_from_image(p_image);
	}
	const double scale = double(kPreviewMaxDimension) / double(MAX(width, height));
	const int target_width = MAX(1, int(width * scale));
	const int target_height = MAX(1, int(height * scale));
	p_image->resize(target_width, target_height, Image::INTERPOLATE_BILINEAR);
	r_resized = true;
	return ImageTexture::create_from_image(p_image);
}

static Ref<Texture2D> _read_preview_texture(const String &p_path, bool &r_resized) {
	const String extension = p_path.get_extension().to_lower();
	if (extension != "png" && extension != "jpg" && extension != "jpeg" && extension != "webp") {
		return Ref<Texture2D>();
	}
	if (p_path.begins_with("res://")) {
		const Ref<Texture2D> imported = ResourceLoader::load(p_path, "Texture2D");
		if (imported.is_valid() && imported->get_width() > 0) {
			if (imported->get_width() <= kPreviewMaxDimension && imported->get_height() <= kPreviewMaxDimension) {
				return imported;
			}
			const Ref<Image> image = imported->get_image();
			if (image.is_valid()) {
				return _resize_preview(image, r_resized);
			}
			return Ref<Texture2D>();
		}
	}
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::READ);
	if (file.is_null() || file->get_length() > 16 * 1024 * 1024) {
		return Ref<Texture2D>();
	}
	const Ref<Image> image = Image::load_from_file(p_path);
	return _resize_preview(image, r_resized);
}

Ref<Texture2D> AgentDock::_load_preview_texture_cached(const String &p_path) {
	const uint64_t mtime = FileAccess::get_modified_time(p_path);
	const int64_t size = FileAccess::get_size(p_path);
	const String key = p_path + "|" + itos(mtime) + "|" + itos(size);
	const Ref<Texture2D> *cached = preview_cache.getptr(key);
	if (cached != nullptr) {
		preview_cache_hits++;
		preview_last_width = (*cached)->get_width();
		preview_last_height = (*cached)->get_height();
		return *cached;
	}
	preview_cache_misses++;
	bool resized = false;
	const Ref<Texture2D> texture = _read_preview_texture(p_path, resized);
	if (texture.is_null()) {
		preview_skipped++;
		return Ref<Texture2D>();
	}
	if (resized) {
		preview_resized++;
	}
	preview_last_width = texture->get_width();
	preview_last_height = texture->get_height();
	if (preview_cache.size() >= kPreviewCacheMaxEntries) {
		preview_cache.clear();
		preview_cache_evictions++;
	}
	preview_cache[key] = texture;
	return texture;
}

Dictionary AgentDock::preview_cache_stats() const {
	Dictionary out;
	out["entries"] = preview_cache.size();
	out["hits"] = int64_t(preview_cache_hits);
	out["misses"] = int64_t(preview_cache_misses);
	out["evictions"] = int64_t(preview_cache_evictions);
	out["resized"] = int64_t(preview_resized);
	out["skipped"] = int64_t(preview_skipped);
	out["last_width"] = int64_t(preview_last_width);
	out["last_height"] = int64_t(preview_last_height);
	out["max_entries"] = kPreviewCacheMaxEntries;
	out["max_dimension"] = kPreviewMaxDimension;
	return out;
}

static String _session_display_label(const String &p_session_id) {
	const String id = p_session_id.strip_edges();
	if (id.begins_with("s") && id.substr(1).is_valid_int()) {
		return String::utf8("会话 ") + id.substr(1);
	}
	return id.is_empty() ? String::utf8("会话") : String::utf8("会话 ") + id;
}

static String _format_context_window(int p_tokens) {
	if (p_tokens <= 0) {
		return TTR("Unknown");
	}
	if (p_tokens >= 1000000) {
		return String::num(p_tokens / 1000000.0, 1) + "M";
	}
	if (p_tokens >= 1000) {
		return itos((p_tokens + 500) / 1000) + "k";
	}
	return itos(p_tokens);
}

static String _status_suffix(const String &p_status) {
	if (p_status == "repair_budget_exhausted") {
		return String::utf8("已停止：修复轮预算用尽");
	}
	if (p_status == "max_steps") {
		return String::utf8("已停止：达到步数上限");
	}
	return String();
}

String AgentDock::_role_label(const String &p_role) {
	if (p_role == "viewer") {
		return String::utf8("巡检员");
	}
	if (p_role == "orchestrator") {
		return String::utf8("编排者");
	}
	if (p_role == "engine-core") {
		return String::utf8("引擎核心");
	}
	if (p_role == "renderer") {
		return String::utf8("渲染");
	}
	if (p_role == "physics") {
		return String::utf8("物理");
	}
	if (p_role == "build") {
		return String::utf8("构建");
	}
	if (p_role == "module") {
		return String::utf8("模块");
	}
	if (p_role == "patch-docs") {
		return String::utf8("补丁文档");
	}
	if (p_role == "designer") {
		return String::utf8("主策划");
	}
	if (p_role == "level") {
		return String::utf8("关卡策划");
	}
	if (p_role == "narrative") {
		return String::utf8("文案策划");
	}
	if (p_role == "art") {
		return String::utf8("主美术");
	}
	if (p_role == "audio") {
		return String::utf8("音频设计");
	}
	if (p_role == "engineer") {
		return String::utf8("主程序");
	}
	if (p_role == "scene") {
		return String::utf8("场景");
	}
	if (p_role == "script") {
		return String::utf8("脚本");
	}
	if (p_role == "resource") {
		return String::utf8("资源");
	}
	if (p_role == "ui") {
		return String::utf8("UI 与 UX 设计");
	}
	if (p_role == "qa") {
		return String::utf8("测试（QA）");
	}
	if (p_role == "docs") {
		return String::utf8("文档");
	}
	if (p_role == "combat") {
		return String::utf8("战斗策划");
	}
	if (p_role == "numeric") {
		return String::utf8("数值策划");
	}
	if (p_role == "concept") {
		return String::utf8("原画（概念设计）");
	}
	if (p_role == "model-3d") {
		return String::utf8("3D 角色");
	}
	if (p_role == "environment") {
		return String::utf8("3D 场景与地编");
	}
	if (p_role == "animation") {
		return String::utf8("动画");
	}
	if (p_role == "vfx") {
		return String::utf8("特效（VFX）");
	}
	if (p_role == "tech-art") {
		return String::utf8("技术美术（TA）");
	}
	if (p_role == "performance") {
		return String::utf8("性能与兼容性测试");
	}
	if (p_role == "release") {
		return String::utf8("构建与发布");
	}
	if (p_role == "localization") {
		return String::utf8("本地化");
	}
	if (p_role == "program-lead") {
		return String::utf8("主程序");
	}
	if (p_role == "godot") {
		return String::utf8("Godot 游戏开发");
	}
	if (p_role == "engine-dev") {
		return String::utf8("引擎与图形渲染开发");
	}
	if (p_role == "server") {
		return String::utf8("服务端开发");
	}
	if (p_role == "admin") {
		return String::utf8("管理员");
	}
	if (p_role == "editor") {
		return String::utf8("编辑");
	}
	return p_role;
}

String AgentDock::_status_label(const String &p_status) {
	if (p_status == "queued") {
		return String::utf8("排队中");
	}
	if (p_status == "running") {
		return String::utf8("运行中");
	}
	if (p_status == "planning") {
		return String::utf8("规划中");
	}
	if (p_status == "executing") {
		return String::utf8("执行中");
	}
	if (p_status == "verifying") {
		return String::utf8("验收中");
	}
	if (p_status == "repairing") {
		return String::utf8("修复中");
	}
	if (p_status == "streaming") {
		return String::utf8("生成中");
	}
	if (p_status == "pausing") {
		return String::utf8("暂停中");
	}
	if (p_status == "paused") {
		return String::utf8("已暂停");
	}
	if (p_status == "retrying") {
		return String::utf8("重试中");
	}
	if (p_status == "rate_limited") {
		return String::utf8("已限流");
	}
	if (p_status == "starting") {
		return String::utf8("启动中");
	}
	if (p_status == "exited") {
		return String::utf8("已退出");
	}
	if (p_status == "stopped") {
		return String::utf8("已停止");
	}
	if (p_status == "done" || p_status == "ok" || p_status == "completed") {
		return String::utf8("完成");
	}
	if (p_status == "failed" || p_status == "error") {
		return String::utf8("失败");
	}
	if (p_status == "timeout") {
		return String::utf8("超时");
	}
	if (p_status == "cancelled") {
		return String::utf8("已取消");
	}
	if (p_status == "interrupted") {
		return String::utf8("已中断");
	}
	if (p_status == "waiting") {
		return String::utf8("等待中");
	}
	if (p_status == "waiting_approval") {
		return String::utf8("等待批准");
	}
	if (p_status == "idle") {
		return String::utf8("空闲");
	}
	if (p_status == "pending") {
		return String::utf8("待执行");
	}
	if (p_status == "approved") {
		return String::utf8("已批准");
	}
	if (p_status == "rejected") {
		return String::utf8("已拒绝");
	}
	if (p_status == "expired") {
		return String::utf8("已过期");
	}
	if (p_status == "skipped") {
		return String::utf8("已跳过");
	}
	if (p_status == "paused") {
		return String::utf8("已暂停");
	}
	if (p_status == "blocked") {
		return String::utf8("已阻塞");
	}
	if (p_status == "info") {
		return String::utf8("提示");
	}
	if (p_status == "unknown") {
		return String::utf8("未知");
	}
	return String::utf8("未知");
}

static String _tier_label(const String &p_tier) {
	if (p_tier == "write") {
		return TTR("Ask Every Time");
	}
	if (p_tier == "danger") {
		return TTR("Auto Approve");
	}
	if (p_tier == "full") {
		return TTR("Allow All");
	}
	return TTR("Read-only Lock");
}

static Color _tier_color(const String &p_tier) {
	if (p_tier == "write") {
		return Color(0.55f, 0.76f, 1.0f);
	}
	if (p_tier == "danger") {
		return Color(1.0f, 0.55f, 0.42f);
	}
	if (p_tier == "full") {
		return Color(0.78f, 0.62f, 1.0f);
	}
	return Color(0.92f, 0.72f, 0.38f);
}

static String _card_kind_label(const String &p_kind) {
	if (p_kind == "message") {
		return String::utf8("消息");
	}
	if (p_kind == "tool") {
		return String::utf8("工具");
	}
	if (p_kind == "approval") {
		return String::utf8("审批");
	}
	if (p_kind == "plan") {
		return String::utf8("计划");
	}
	if (p_kind == "error") {
		return String::utf8("错误");
	}
	if (p_kind == "note") {
		return String::utf8("提示");
	}
	return String::utf8("其他");
}

// Compact names for the tool-run rows. Unknown tools keep their wire name so
// the user can still copy it into a bug report.
static String _tool_row_label(const String &p_tool) {
	const String tool = p_tool.to_lower();
	if (tool == "workspace.read" || tool == "workspace_read") {
		return String::utf8("读取文件");
	}
	if (tool == "workspace.list" || tool == "workspace_list") {
		return String::utf8("浏览目录");
	}
	if (tool == "workspace.apply_patch" || tool == "workspace_apply_patch") {
		return String::utf8("写入补丁");
	}
	if (tool == "workspace.write" || tool == "workspace_write") {
		return String::utf8("写入文件");
	}
	if (tool == "scene.mutate" || tool == "scene_mutate") {
		return String::utf8("修改场景");
	}
	if (tool == "scene.query" || tool == "scene_query") {
		return String::utf8("查询场景");
	}
	if (tool == "scene.batch" || tool == "scene_batch") {
		return String::utf8("批量修改场景");
	}
	if (tool == "scene.tree.get" || tool == "scene_tree_get") {
		return String::utf8("读取场景");
	}
	if (tool == "scene.node.get" || tool == "scene_node_get") {
		return String::utf8("读取节点");
	}
	if (tool == "scene.node.find" || tool == "scene_node_find") {
		return String::utf8("查找节点");
	}
	if (tool == "task.plan" || tool == "task_plan") {
		return String::utf8("更新计划");
	}
	if (tool == "task.verify" || tool == "task_verify") {
		return String::utf8("验证任务");
	}
	if (tool == "runtime.play" || tool == "runtime_play") {
		return String::utf8("运行试玩");
	}
	if (tool == "editor.scene.open" || tool == "editor_scene_open") {
		return String::utf8("打开场景");
	}
	if (tool == "logs.read" || tool == "logs_read") {
		return String::utf8("读取日志");
	}
	return p_tool;
}

static String _tool_row_path(const Dictionary &p_args) {
	static const char *keys[] = {
		"path", "scene_path", "node_path", "script_path", "file", "file_path", "url", "target"
	};
	for (const char *key : keys) {
		const String value = String(p_args.get(key, "")).strip_edges();
		if (!value.is_empty()) {
			return value;
		}
	}
	return String();
}

// The group header must say whether the run changed anything. A green
// "全部完成" on a run of 33 reads is technically true but misleading: the task
// may have produced no change at all. Unknown tools count as writes so an
// unrecognized read-only tool never gets the stronger claim.
static bool _tool_row_is_read_only(const String &p_tool) {
	const String tool = p_tool.to_lower();
	if (tool == "workspace.read" || tool == "workspace_read" ||
			tool == "workspace.list" || tool == "workspace_list" ||
			tool == "workspace.search" || tool == "workspace_search" ||
			tool == "scene.tree.get" || tool == "scene_tree_get" ||
			tool == "scene.node.get" || tool == "scene_node_get" ||
			tool == "scene.node.find" || tool == "scene_node_find" ||
			tool == "scene.query" || tool == "scene_query" ||
			tool == "resource.get" || tool == "resource_get" ||
			tool == "resource.list" || tool == "resource_list" ||
			tool == "resource.query" || tool == "resource_query" ||
			tool == "script.read" || tool == "script_read" ||
			tool == "script.search" || tool == "script_search" ||
			tool == "project.get" || tool == "project_get" ||
			tool == "logs.read" || tool == "logs_read" ||
			tool == "editor.view" || tool == "editor_view" ||
			tool == "editor.ui.snapshot" || tool == "editor_ui_snapshot") {
		return true;
	}
	return false;
}

static String _tool_row_args_hint(const String &p_tool, const Dictionary &p_args) {
	const String tool = p_tool.to_lower();
	if (tool == "workspace.read" || tool == "workspace_read") {
		if (p_args.has("offset")) {
			return "offset " + itos(int(p_args.get("offset", 0)));
		}
	}
	if (tool == "workspace.search" || tool == "workspace_search") {
		const String query = String(p_args.get("query", "")).strip_edges();
		if (!query.is_empty()) {
			return String::utf8("“") + _shorten(query, 24) + String::utf8("”");
		}
	}
	if (p_args.has("node_path")) {
		return _shorten(String(p_args.get("node_path", "")), 42);
	}
	if (p_args.has("scene_path")) {
		return _shorten(String(p_args.get("scene_path", "")).trim_prefix("res://"), 42);
	}
	return String();
}

static String _tool_row_icon(const String &p_status) {
	if (p_status == "ok" || p_status == "done" || p_status == "approved") {
		return String::utf8("✓");
	}
	if (p_status == "failed" || p_status == "rejected" || p_status == "expired") {
		return String::utf8("✕");
	}
	if (p_status == "pending" || p_status == "running" || p_status == "streaming") {
		return String::utf8("…");
	}
	return String::utf8("·");
}

static String _provider_display_label(const String &p_provider) {
	if (p_provider.is_empty() || p_provider == "custom") {
		return String::utf8("自定义接口");
	}
	const LlmProviderInfo *provider = find_llm_provider(p_provider);
	if (provider != nullptr) {
		return provider->label;
	}
	return p_provider;
}

// The host and LLM loop keep English messages as their internal contract. The
// Workbench translates the messages a user can actually hit, and leaves tool
// names, paths, model ids and protocol codes untouched.
static bool _has_cjk(const String &p_text) {
	for (int i = 0; i < p_text.length(); i++) {
		const char32_t c = p_text[i];
		if ((c >= 0x3400 && c <= 0x4DBF) || (c >= 0x4E00 && c <= 0x9FFF) ||
				(c >= 0x3000 && c <= 0x303F) || (c >= 0xFF00 && c <= 0xFFEF)) {
			return true;
		}
	}
	return false;
}

static String _error_message_label(const String &p_message) {
	static const char *const kMessages[][2] = {
		{ "LLM loop is not initialized", "模型循环尚未初始化" },
		{ "LLM loop is disabled", "模型循环已禁用" },
		{ "LLM is not configured", "模型尚未配置" },
		{ "cannot start HTTP request", "无法发起模型请求" },
		{ "no AgentHost session", "没有可用的智能体会话" },
		{ "approval expired before decision", "批准在操作前已过期" },
		{ "subagent failed", "子代理失败" },
		{ "chat id was not found", "会话不存在" },
		{ "unknown chat", "会话不存在" },
		{ "no active chat", "没有活动会话" },
		{ "session does not exist", "会话不存在" },
		{ "parent chat was not found", "父会话不存在" },
		{ "team chat was not found", "团队会话不存在" },
		{ "parent session was not found", "父会话不存在" },
		{ "model id cannot be empty", "模型标识不能为空" },
		{ "chat is busy; cancel or wait before switching models", "当前会话正忙，请先取消或等待完成后再切换模型" },
		{ "an LLM request is already running or waiting for approval", "模型请求正在运行或等待批准" },
		{ "this chat is no longer the active Workbench conversation", "此会话已不是当前工作台会话" },
		{ "finish or cancel this chat before deleting it", "请先结束或取消此会话再删除" },
		{ "at least one chat must be kept", "至少保留一个会话" },
		{ "cannot close the default session", "不能关闭默认会话" },
		{ "chat deletion failed", "删除会话失败" },
		{ "unknown session tier", "未知的权限档位" },
		{ "could not create session", "无法创建会话" },
		{ "runtime tier changes are editor-only", "权限档位只能在编辑器内切换" },
		{ "cancel the current LLM run before changing the tier", "请先取消当前模型运行再切换权限档位" },
		{ "session has an active write", "会话仍有写入进行中" },
		{ "session already has an active write transaction", "会话已有进行中的写入事务" },
		{ "work modes are editor-only", "工作模式只能在编辑器内切换" },
		{ "unknown work mode", "未知的工作模式" },
		{ "cancel the current LLM run before changing the work mode", "请先取消当前模型运行再切换工作模式" },
		{ "cancel or wait for running team members before changing the work mode", "请先取消或等待团队成员完成再切换工作模式" },
		{ "could not apply the work-mode preset", "无法应用工作模式预设" },
		{ "no team policy is configured for this project", "项目未配置团队策略" },
		{ "team policy is invalid", "团队策略无效" },
		{ "team policy was not loaded", "团队策略尚未加载" },
		{ "only the orchestrator role can enqueue team tasks", "只有编排者可以加入团队任务" },
		{ "only the orchestrator role can assemble a team", "只有编排者可以组建团队" },
		{ "only the orchestrator can approve a child write", "只有编排者可以批准子代理写入" },
		{ "admin and orchestrator cannot be spawned as team members", "管理员和编排者不能作为团队成员派出" },
		{ "team enqueue needs 1..16 tasks", "团队队列需要 1 到 16 项任务" },
		{ "team spawn needs 1..4 tasks", "团队派出需要 1 到 4 项任务" },
		{ "the team queue can hold at most 32 tasks", "团队队列最多保留 32 项任务" },
		{ "the team can run at most 4 members at a time", "团队最多同时运行 4 名成员" },
		{ "each queued team task must be an object", "每项排队任务必须是对象" },
		{ "each queued team task needs role and task", "每项排队任务都需要角色和任务内容" },
		{ "each team task must be an object", "每项团队任务必须是对象" },
		{ "each team task needs role and task", "每项团队任务都需要角色和任务内容" },
		{ "unknown or reserved team role", "未知或保留的团队角色" },
		{ "unknown team role", "未知的团队角色" },
		{ "team task is longer than 8192 characters", "团队任务不能超过 8192 个字符" },
		{ "queued team task was not found", "找不到排队的团队任务" },
		{ "team member failed to start", "团队成员启动失败" },
		{ "subagent was not found for this parent chat", "此父会话下找不到子代理" },
		{ "subagent is not running", "子代理未在运行" },
		{ "subagent has no write waiting for team-lead approval", "子代理没有等待负责人批准的写入" },
		{ "subagent task is empty", "子代理任务为空" },
		{ "subagent task is longer than 8192 characters", "子代理任务不能超过 8192 个字符" },
		{ "at most 4 subagents may run for one parent chat", "一个父会话最多同时运行 4 个子代理" },
		{ "the host subagent limit is 32; cancel or wait for old children", "宿主最多保留 32 个子代理，请先取消或等待旧子代理" },
		{ "the host subagent limit is 32; cancel old members first", "宿主最多保留 32 个子代理，请先取消旧成员" },
		{ "parent role set cannot spawn subagents", "父角色集合不能派生子代理" },
		{ "unknown subagent role", "未知的子代理角色" },
		{ "subagent roles must be a subset of the parent chat roles", "子代理角色必须是父会话角色的子集" },
		{ "parent has no usable role for a subagent", "父会话没有可用于子代理的角色" },
		{ "write-enabled children require an orchestrator team lead", "可写子代理需要编排者作为负责人" },
		{ "write_tools must contain tool names", "write_tools 必须包含工具名" },
		{ "unknown write tool in child scope", "子代理范围内有未知写入工具" },
		{ "child scope only accepts write tools", "子代理范围只接受写入工具" },
		{ "child role policy does not allow this write tool", "子代理角色策略不允许此写入工具" },
		{ "write_paths must contain res:// or user:// prefixes", "write_paths 必须包含 res:// 或 user:// 前缀" },
		{ "write_paths must start with res:// or user://", "write_paths 必须以 res:// 或 user:// 开头" },
		{ "write_paths cannot contain '..'", "write_paths 不能包含 '..'" },
		{ "write_tools/write_paths require write=true", "write_tools/write_paths 需要 write=true" },
		{ "parent session budget is exhausted", "父会话预算已用尽" },
		{ "at least one role is required", "至少需要一个角色" },
		{ "a session may select at most 8 roles", "一个会话最多选择 8 个角色" },
		{ "role entries must be strings", "角色项必须是字符串" },
		{ "role names must be 1..64 characters", "角色名长度必须为 1 到 64 个字符" },
		{ "role is not defined by the project team policy", "项目团队策略没有定义此角色" },
		{ "tool is unknown or not visible in this session", "工具未知或在当前会话不可见" },
		{ "tool is not allowed by the project team policy", "项目团队策略不允许此工具" },
		{ "tool is outside the child write-tool scope", "工具不在子代理写入范围内" },
		{ "tool arguments are outside the child write-path scope", "工具参数超出子代理写入路径范围" },
		{ "subagent cannot call a non-read-only tool without a write grant", "子代理没有写入授权，不能调用非只读工具" },
		{ "child agents cannot call agent.* tools", "子代理不能调用 agent.* 工具" },
		{ "this call does not need confirmation", "此调用不需要确认" },
		{ "confirmation token is unknown, expired or already used", "确认令牌未知、过期或已使用" },
		{ "confirmation token does not match these arguments", "确认令牌与当前参数不匹配" },
		{ "a child write is waiting for the team lead's approval", "子代理写入正在等待负责人批准" },
		{ "this tool changes state and requires confirmation", "此工具会修改状态，需要确认" },
		{ "session is cancelled", "会话已取消" },
		{ "session was cancelled before execution", "会话在执行前已取消" },
		{ "session was cancelled while the tool was running", "会话在工具运行期间被取消" },
		{ "deadline expired before the tool started", "工具启动前已超时" },
		{ "deadline expired while the tool was running", "工具运行期间已超时" },
		{ "timeout_ms outside allowed range", "timeout_ms 超出允许范围" },
		{ "tool requested confirmation after it was already confirmed", "工具在确认后再次请求确认" },
		{ "tool returned confirmation_required without data.confirm_request", "工具返回确认要求但缺少确认请求数据" },
		{ "no tool call is waiting for approval", "没有等待批准的工具调用" },
		{ "no user message to retry", "没有可重试的用户消息" },
		{ "only failed tool calls can be retried", "只能重试失败的工具调用" },
		{ "prompt is empty", "提示词为空" },
		{ "call_id is required", "缺少调用标识" },
		{ "tool call not found in this chat", "本会话中找不到该工具调用" },
		{ "tool result is not a JSON object", "工具结果不是有效对象" },
		{ "tool result not found in this chat", "本会话中找不到该工具结果" },
		{ "invalid UI command parameter", "界面命令参数无效" },
		{ "action is required", "缺少操作类型" },
		{ "unknown UI action", "未知的界面操作" },
		{ "call id is not in the audit ring", "调用记录不在审计环中" },
		{ "LLM request rate limit reached", "模型请求触发限流" },
		{ "unknown", "未知错误" },
		{ "error", "未知错误" },
	};
	const int count = (int)(sizeof(kMessages) / sizeof(kMessages[0]));
	for (int i = 0; i < count; i++) {
		if (p_message == String::utf8(kMessages[i][0])) {
			return String::utf8(kMessages[i][1]);
		}
	}
	if (p_message.begins_with("LLM budget exhausted")) {
		return String::utf8("模型预算已用尽；请提高预算或新建会话");
	}
	if (_has_cjk(p_message)) {
		return p_message;
	}
	return String::utf8("操作失败，请查看运行日志");
}

static String _context_reason_label(const String &p_kind) {
	if (p_kind == "system_truncated") {
		return String::utf8("系统提示截断");
	}
	if (p_kind == "newest_turn_truncated") {
		return String::utf8("最新回合截断");
	}
	if (p_kind == "context_budget") {
		return String::utf8("上下文预算");
	}
	if (p_kind == "truncated_turn") {
		return String::utf8("回合截断");
	}
	return String::utf8("上下文调整");
}

static String _context_reason_detail(const String &p_kind, const String &p_detail) {
	if (p_kind == "system_truncated" && p_detail == "editor snapshot was shortened to fit the context budget") {
		return String::utf8("编辑器快照为适配上下文预算已缩短");
	}
	if (p_kind == "newest_turn_truncated" && p_detail == "the newest turn alone exceeded the budget and was shortened") {
		return String::utf8("最新回合本身超出预算，已被缩短");
	}
	if (p_kind == "context_budget" && p_detail == "oldest turns omitted") {
		return String::utf8("已省略最早的对话");
	}
	if (p_kind == "truncated_turn" && p_detail == "tool output or assistant text was shortened") {
		return String::utf8("工具输出或助手文本已缩短");
	}
	return String::utf8("上下文已自动调整");
}

static String _resource_kind_label(const String &p_kind) {
	if (p_kind == "scene") {
		return String::utf8("场景");
	}
	if (p_kind == "script") {
		return String::utf8("脚本");
	}
	if (p_kind == "image") {
		return String::utf8("图片");
	}
	if (p_kind == "resource") {
		return String::utf8("资源");
	}
	if (p_kind == "file") {
		return String::utf8("文件");
	}
	return String::utf8("资源");
}

static String _resource_action_label(const String &p_action) {
	if (p_action == "open") {
		return String::utf8("打开");
	}
	if (p_action == "read") {
		return String::utf8("读取");
	}
	if (p_action == "write") {
		return String::utf8("写入");
	}
	if (p_action == "use") {
		return String::utf8("使用");
	}
	return String::utf8("使用");
}

static String _severity_label(const String &p_severity) {
	if (p_severity == "error") {
		return String::utf8("错误");
	}
	if (p_severity == "warning") {
		return String::utf8("警告");
	}
	if (p_severity == "info") {
		return String::utf8("提示");
	}
	return String::utf8("提示");
}

String AgentDock::_team_name(const String &p_preset) {
	if (p_preset == "godot-engine-team") {
		return String::utf8("引擎研发团队");
	}
	if (p_preset == "godot-game-team") {
		return String::utf8("游戏研发团队");
	}
	if (p_preset == "godot-team") {
		return String::utf8("游戏制作团队");
	}
	return p_preset.is_empty() ? String::utf8("项目团队") : p_preset;
}

static String _capability_summary(const Dictionary &p_described) {
	const Variant caps_value = p_described.get("capabilities", Variant());
	if (caps_value.get_type() != Variant::DICTIONARY) {
		return TTR("Model capabilities: not declared");
	}
	const Dictionary caps = caps_value;
	const bool tools = bool(caps.get("tools", true));
	const bool vision = bool(caps.get("vision", true));
	const int context_window = int(caps.get("context_window", 0));
	const String source = String(caps.get("source", "assumed"));
	const String matched = String(caps.get("matched", ""));

	String origin;
	if (source == "builtin") {
		origin = TTR("Source: built-in");
		if (!matched.is_empty()) {
			origin += " (" + _provider_display_label(matched) + ")";
		}
	} else if (source == "override") {
		origin = TTR("Source: manual override");
	} else {
		origin = TTR("Source: not catalogued (treated as compatible)");
	}
	return vformat(TTR("Model capabilities: tools %s | vision %s | context %s | %s"),
			tools ? TTR("supported") : TTR("not supported"),
			vision ? TTR("supported") : TTR("not supported"),
			_format_context_window(context_window), origin);
}

static Color _role_color(const String &p_role) {
	if (p_role == "user") {
		return Color(0.56f, 0.78f, 1.0f);
	}
	if (p_role == "assistant") {
		return Color(0.65f, 0.88f, 0.65f);
	}
	return Color(0.78f, 0.78f, 0.78f);
}

static Color _task_state_color(const String &p_state) {
	if (p_state == "done" || p_state == "verifying") {
		return Color(0.55f, 0.88f, 0.6f);
	}
	if (p_state == "failed" || p_state == "repairing") {
		return Color(1.0f, 0.55f, 0.55f);
	}
	if (p_state == "executing" || p_state == "running") {
		return Color(0.55f, 0.78f, 1.0f);
	}
	return Color(0.8f, 0.8f, 0.8f);
}

static Color _card_color(const String &p_kind, const String &p_status) {
	if (p_status == "failed" || p_status == "rejected" || p_status == "expired" || p_kind == "error") {
		return Color(0.28f, 0.13f, 0.14f);
	}
	if (p_kind == "tool") {
		// Tool calls sit inline in the conversation; keep the surface neutral so
		// a long run of successful calls does not turn the thread green.
		return Color(0.115f, 0.135f, 0.165f);
	}
	if (p_status == "ok" || p_status == "approved" || p_status == "done") {
		return Color(0.13f, 0.23f, 0.17f);
	}
	if (p_kind == "approval") {
		return Color(0.28f, 0.24f, 0.12f);
	}
	if (p_kind == "plan") {
		return Color(0.15f, 0.21f, 0.28f);
	}
	if (p_kind == "tool") {
		return Color(0.15f, 0.17f, 0.23f);
	}
	if (p_kind == "note") {
		return Color(0.16f, 0.16f, 0.16f);
	}
	return Color(0.14f, 0.18f, 0.24f);
}

static const Color kAgentBg(0.055f, 0.066f, 0.082f);
static const Color kAgentPanel(0.082f, 0.098f, 0.125f);
static const Color kAgentPanel2(0.105f, 0.125f, 0.16f);
static const Color kAgentBorder(0.16f, 0.19f, 0.24f);
static const Color kAgentText(0.88f, 0.91f, 0.95f);
static const Color kAgentMuted(0.55f, 0.60f, 0.68f);
static const Color kAgentAccent(0.42f, 0.66f, 1.0f);
// Semantic colors from the cockpit mockup. The empty state and composer use
// them to break up the neutral editor chrome; they are deliberately brighter
// than the panel surfaces so a glance finds the next action.
static const Color kAgentAmber(0.93f, 0.66f, 0.22f);
static const Color kAgentGreen(0.30f, 0.78f, 0.44f);
static const Color kAgentPurple(0.72f, 0.50f, 1.0f);
static const Color kAgentRed(0.95f, 0.40f, 0.40f);

static Color _agent_tinted_surface(const Color &p_accent, float p_strength = 0.10f) {
	return Color(0.075f + p_accent.r * p_strength,
			0.090f + p_accent.g * p_strength,
			0.115f + p_accent.b * p_strength);
}

static Color _agent_tinted_border(const Color &p_accent, float p_alpha = 0.55f) {
	return Color(p_accent.r, p_accent.g, p_accent.b, p_alpha);
}

static Ref<StyleBoxFlat> _agent_stylebox(const Color &p_bg, const Color &p_border, int p_radius = 8,
		int p_margin = 10, int p_border_width = 1) {
	Ref<StyleBoxFlat> style;
	style.instantiate();
	style->set_bg_color(p_bg);
	style->set_border_width_all(p_border_width);
	style->set_border_color(p_border);
	style->set_corner_radius_all(p_radius);
	style->set_content_margin_all(p_margin);
	return style;
}

// Shared by the inline stage and the floating theater so effect pills keep the
// same visual language without rebuilding the same labels twice.
static void _fill_effect_pills(HBoxContainer *p_box, const Array &p_effects, const String &p_prefix) {
	if (p_box == nullptr) {
		return;
	}
	while (p_box->get_child_count() > 0) {
		Node *child = p_box->get_child(0);
		p_box->remove_child(child);
		child->queue_free();
	}
	for (int i = 0; i < p_effects.size(); i++) {
		if (p_effects[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary effect = p_effects[i];
		const String kind = String(effect.get("kind", "modified"));
		const Color color = kind == "added" ? kAgentGreen
				: kind == "removed" ? kAgentRed : Color(0.95f, 0.78f, 0.38f);
		PanelContainer *pill = memnew(PanelContainer);
		pill->set_name(p_prefix + itos(i));
		Ref<StyleBoxFlat> pill_style = _agent_stylebox(
				_agent_tinted_surface(color, 0.10f), color, 4, 5, 1);
		pill->add_theme_style_override("panel", pill_style);
		p_box->add_child(pill);
		Label *label = memnew(Label);
		label->set_text(String(effect.get("label", "")));
		label->add_theme_font_size_override("font_size", 8);
		label->add_theme_color_override("font_color", color);
		pill->add_child(label);
	}
}

// A small repeated page intro. It gives non-chat tabs the same hierarchy as the
// conversation and team surfaces without adding another widget to every tab.
static PanelContainer *_make_page_header(const String &p_title, const String &p_subtitle, const String &p_key) {
	PanelContainer *panel = memnew(PanelContainer);
	panel->set_name("PageHeader_" + p_key);
	Ref<StyleBoxFlat> style = _agent_stylebox(kAgentBg, kAgentAccent, 9, 9, 0);
	style->set_border_width(SIDE_LEFT, 3);
	panel->add_theme_style_override("panel", style);

	VBoxContainer *box = memnew(VBoxContainer);
	box->set_name("PageHeaderBody");
	box->add_theme_constant_override("separation", 1);
	panel->add_child(box);

	Label *title = memnew(Label);
	title->set_name("PageTitle_" + p_key);
	title->set_text(p_title);
	title->add_theme_font_size_override("font_size", 15);
	title->add_theme_color_override("font_color", kAgentText);
	box->add_child(title);

	Label *subtitle = memnew(Label);
	subtitle->set_name("PageSubtitle_" + p_key);
	subtitle->set_text(p_subtitle);
	subtitle->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	subtitle->add_theme_font_size_override("font_size", 10);
	subtitle->add_theme_color_override("font_color", kAgentMuted);
	box->add_child(subtitle);

	return panel;
}

// A single-line context chip: muted caption plus one truncating value. Three of
// these replace the old two-line context block so the conversation header stays
// as dense as the editor's own title bars.
static PanelContainer *_make_context_chip(const String &p_caption, const String &p_chip_name,
		const String &p_value_name, Label *&r_value, const String &p_icon = String(),
		const Color &p_accent = kAgentAccent) {
	PanelContainer *chip = memnew(PanelContainer);
	chip->set_name(p_chip_name);
	chip->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chip->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	Ref<StyleBoxFlat> style = _agent_stylebox(kAgentPanel2, kAgentBorder, 4, 4, 1);
	style->set_content_margin(SIDE_TOP, 2);
	style->set_content_margin(SIDE_BOTTOM, 2);
	chip->add_theme_style_override("panel", style);

	HBoxContainer *row = memnew(HBoxContainer);
	row->set_name(p_chip_name + "Row");
	row->add_theme_constant_override("separation", 4);
	chip->add_child(row);

	if (!p_icon.is_empty()) {
		Ref<Texture2D> chip_icon = _editor_icon(p_icon);
		if (chip_icon.is_valid()) {
			TextureRect *icon_rect = memnew(TextureRect);
			icon_rect->set_texture(chip_icon);
			icon_rect->set_custom_minimum_size(Size2(11, 11));
			icon_rect->set_stretch_mode(TextureRect::STRETCH_KEEP_ASPECT_CENTERED);
			icon_rect->set_modulate(p_accent);
			icon_rect->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
			row->add_child(icon_rect);
		}
	}

	Label *caption = memnew(Label);
	caption->set_name(p_chip_name + "Caption");
	caption->set_text(p_caption);
	caption->add_theme_font_size_override("font_size", 9);
	caption->add_theme_color_override("font_color",
			Color(p_accent.r, p_accent.g, p_accent.b, 0.92f));
	row->add_child(caption);

	Label *value = memnew(Label);
	value->set_name(p_value_name);
	value->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	value->set_clip_text(true);
	value->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	value->add_theme_font_size_override("font_size", 10);
	value->add_theme_color_override("font_color", kAgentText);
	row->add_child(value);
	r_value = value;
	return chip;
}

static Ref<Theme> _make_agent_theme() {
	Ref<Theme> theme;
	theme.instantiate();

	theme->set_color("font_color", "Label", kAgentText);
	theme->set_font_size("font_size", "Label", 12);
	theme->set_color("font_shadow_color", "Label", Color(0, 0, 0, 0));

	Ref<StyleBoxFlat> button_normal = _agent_stylebox(kAgentPanel2, kAgentBorder, 4, 6, 1);
	Ref<StyleBoxFlat> button_hover = _agent_stylebox(Color(0.14f, 0.17f, 0.22f), kAgentAccent, 4, 6, 1);
	Ref<StyleBoxFlat> button_pressed = _agent_stylebox(Color(0.11f, 0.14f, 0.19f), kAgentAccent, 4, 6, 1);
	Ref<StyleBoxFlat> button_disabled = _agent_stylebox(Color(0.09f, 0.10f, 0.13f), Color(0.13f, 0.15f, 0.18f), 4, 6, 1);
	Ref<StyleBoxFlat> button_focus = _agent_stylebox(Color(0, 0, 0, 0), kAgentAccent, 4, 6, 1);
	theme->set_stylebox("normal", "Button", button_normal);
	theme->set_stylebox("hover", "Button", button_hover);
	theme->set_stylebox("pressed", "Button", button_pressed);
	theme->set_stylebox("disabled", "Button", button_disabled);
	theme->set_stylebox("focus", "Button", button_focus);
	theme->set_color("font_color", "Button", kAgentText);
	theme->set_color("font_hover_color", "Button", Color(1, 1, 1));
	theme->set_color("font_pressed_color", "Button", Color(1, 1, 1));
	theme->set_color("font_disabled_color", "Button", kAgentMuted);
	theme->set_font_size("font_size", "Button", 12);

	Ref<StyleBoxFlat> input_normal = _agent_stylebox(kAgentPanel2, kAgentBorder, 4, 7, 1);
	Ref<StyleBoxFlat> input_focus = _agent_stylebox(Color(0.11f, 0.14f, 0.19f), kAgentAccent, 4, 7, 1);
	theme->set_stylebox("normal", "LineEdit", input_normal);
	theme->set_stylebox("focus", "LineEdit", input_focus);
	theme->set_stylebox("read_only", "LineEdit", input_normal);
	theme->set_color("font_color", "LineEdit", kAgentText);
	theme->set_color("font_placeholder_color", "LineEdit", kAgentMuted);
	theme->set_color("caret_color", "LineEdit", kAgentAccent);
	theme->set_font_size("font_size", "LineEdit", 13);

	theme->set_stylebox("normal", "TextEdit", input_normal);
	theme->set_stylebox("focus", "TextEdit", input_focus);
	theme->set_color("font_color", "TextEdit", kAgentText);
	theme->set_color("caret_color", "TextEdit", kAgentAccent);

	theme->set_stylebox("panel", "PanelContainer", _agent_stylebox(kAgentPanel, kAgentBorder, 5, 8, 1));

	Ref<StyleBoxFlat> tab_panel = _agent_stylebox(kAgentBg, kAgentBorder, 0, 0, 1);
	tab_panel->set_border_width(SIDE_TOP, 0);
	tab_panel->set_border_width(SIDE_LEFT, 0);
	tab_panel->set_border_width(SIDE_RIGHT, 0);
	theme->set_stylebox("panel", "TabContainer", tab_panel);

	Ref<StyleBoxFlat> tab_selected = _agent_stylebox(kAgentPanel2, kAgentBorder, 4, 6, 1);
	tab_selected->set_border_width(SIDE_BOTTOM, 2);
	tab_selected->set_border_color(kAgentAccent);
	Ref<StyleBoxFlat> tab_unselected = _agent_stylebox(Color(0, 0, 0, 0), Color(0, 0, 0, 0), 4, 6, 0);
	Ref<StyleBoxFlat> tab_hovered = _agent_stylebox(Color(0.10f, 0.12f, 0.16f), kAgentBorder, 4, 6, 1);
	theme->set_stylebox("tab_selected", "TabContainer", tab_selected);
	theme->set_stylebox("tab_unselected", "TabContainer", tab_unselected);
	theme->set_stylebox("tab_hovered", "TabContainer", tab_hovered);
	theme->set_stylebox("tabbar_background", "TabContainer", _agent_stylebox(Color(0, 0, 0, 0), Color(0, 0, 0, 0), 0, 0, 0));
	theme->set_color("font_selected_color", "TabContainer", Color(1, 1, 1));
	theme->set_color("font_unselected_color", "TabContainer", kAgentMuted);
	theme->set_color("font_hovered_color", "TabContainer", kAgentText);
	theme->set_font_size("font_size", "TabContainer", 12);

	theme->set_stylebox("panel", "ItemList", _agent_stylebox(kAgentPanel, kAgentBorder, 4, 4, 1));
	theme->set_stylebox("selected", "ItemList", _agent_stylebox(Color(0.16f, 0.25f, 0.38f), kAgentAccent, 3, 3, 1));
	theme->set_stylebox("selected_focus", "ItemList", _agent_stylebox(Color(0.16f, 0.25f, 0.38f), kAgentAccent, 3, 3, 1));
	theme->set_stylebox("hovered", "ItemList", _agent_stylebox(Color(0.12f, 0.15f, 0.20f), kAgentBorder, 3, 3, 1));
	theme->set_color("font_color", "ItemList", kAgentText);
	theme->set_color("font_selected_color", "ItemList", Color(1, 1, 1));
	theme->set_font_size("font_size", "ItemList", 12);

	theme->set_color("default_color", "RichTextLabel", kAgentText);
	theme->set_font_size("normal_font_size", "RichTextLabel", 12);
	theme->set_stylebox("normal", "RichTextLabel", _agent_stylebox(kAgentBg, kAgentBorder, 8, 6, 1));

	theme->set_color("font_color", "CheckBox", kAgentText);
	theme->set_color("font_disabled_color", "CheckBox", kAgentMuted);
	theme->set_stylebox("separator", "HSeparator", _agent_stylebox(kAgentBorder, kAgentBorder, 0, 0, 0));
	theme->set_constant("separation", "HSeparator", 1);

	theme->set_color("title_color", "Window", kAgentText);
	theme->set_stylebox("panel", "PopupPanel", _agent_stylebox(kAgentPanel, kAgentBorder, 10, 8, 1));
	theme->set_stylebox("panel", "AcceptDialog", _agent_stylebox(kAgentPanel, kAgentBorder, 10, 10, 1));
	theme->set_color("font_color", "AcceptDialog", kAgentText);
	return theme;
}

static void _collect_gd_files(const String &p_dir, const String &p_relative, Vector<String> &r_paths, int p_limit) {
	if (r_paths.size() >= p_limit) {
		return;
	}
	Ref<DirAccess> da = DirAccess::open(p_dir);
	if (da.is_null()) {
		return;
	}
	const PackedStringArray files = da->get_files();
	for (int i = 0; i < files.size() && r_paths.size() < p_limit; i++) {
		if (String(files[i]).ends_with(".gd")) {
			r_paths.push_back("res://" + (p_relative.is_empty() ? String() : p_relative + "/") + String(files[i]));
		}
	}
	const PackedStringArray dirs = da->get_directories();
	for (int i = 0; i < dirs.size() && r_paths.size() < p_limit; i++) {
		const String name = dirs[i];
		if (name.begins_with(".") || name == "addons") {
			continue;
		}
		_collect_gd_files(p_dir.path_join(name), p_relative.is_empty() ? name : p_relative + "/" + name, r_paths, p_limit);
	}
}

void AgentDock::_bind_methods() {
	ClassDB::bind_method(D_METHOD("refresh", "snapshot"), &AgentDock::refresh);
}

void AgentDock::_select_workbench_tab(int p_index) {
	if (tabs == nullptr || p_index < 0 || p_index >= tabs->get_tab_count()) {
		return;
	}
	tabs->set_current_tab(p_index);
}

void AgentDock::_on_workbench_tab_changed(int p_index) {
	for (int i = 0; i < workbench_nav_buttons.size(); i++) {
		Button *button = workbench_nav_buttons[i];
		if (button != nullptr) {
			button->set_pressed_no_signal(i == p_index);
		}
	}
	if (workbench_context_bar != nullptr) {
		workbench_context_bar->set_visible(p_index != 0);
		if (p_index != 0) {
			// The bar is hidden on the chat tab. Container layout skips hidden
			// children and does not re-sort on show, so force one sort pass;
			// otherwise the bar keeps its minimum width instead of filling the dock.
			Container *parent_container = Object::cast_to<Container>(workbench_context_bar->get_parent_control());
			if (parent_container != nullptr) {
				parent_container->notification(Container::NOTIFICATION_SORT_CHILDREN);
			}
		}
	}
	if (p_index == 0) {
		_refresh_game_context();
	}
}

void AgentDock::_toggle_chat_history() {
	if (history_overlay == nullptr || chat_sidebar_panel == nullptr) {
		return;
	}
	const bool show = !history_overlay->is_visible();
	if (show) {
		// History belongs to the conversation; reveal it where the user can see
		// it instead of toggling an invisible strip behind the team page.
		_select_workbench_tab(0);
	}
	history_overlay->set_visible(show);
	chat_sidebar_panel->set_visible(show);
}

void AgentDock::_close_chat_history() {
	if (history_overlay != nullptr) {
		history_overlay->set_visible(false);
	}
	if (chat_sidebar_panel != nullptr) {
		chat_sidebar_panel->set_visible(false);
	}
}

void AgentDock::_on_history_scrim_input(const Ref<InputEvent> &p_event) {
	Ref<InputEventMouseButton> mouse_button = p_event;
	if (mouse_button.is_valid() && mouse_button->is_pressed() &&
			mouse_button->get_button_index() == MouseButton::LEFT) {
		_close_chat_history();
	}
}

void AgentDock::unhandled_key_input(const Ref<InputEvent> &p_event) {
	Ref<InputEventKey> key = p_event;
	if (key.is_valid() && key->is_pressed() && !key->is_echo() &&
			key->get_keycode() == Key::ESCAPE &&
			history_overlay != nullptr && history_overlay->is_visible()) {
		_close_chat_history();
		get_viewport()->set_input_as_handled();
	}
}

void AgentDock::_on_header_more_pressed(int p_id) {
	switch (p_id) {
		case 0:
			_reset_chat();
			break;
		case 1:
			_toggle_chat_history();
			break;
		case 2:
			_select_workbench_tab(1);
			break;
		case 3:
			_select_workbench_tab(7);
			break;
		case 4:
			_select_workbench_tab(6);
			break;
		case 8:
			_open_preference_popup();
			break;
		case 9:
			_open_workbench();
			break;
		case 10:
			_select_tier(0);
			break;
		case 5:
			_open_settings();
			break;
		case 6:
			_toggle_context();
			break;
		case 7:
			_toggle_chat_raw();
			break;
		default:
			break;
	}
}

void AgentDock::_refresh_game_context() {
	if (game_context_scene == nullptr || game_context_selection == nullptr ||
			game_context_script == nullptr || game_context_detail == nullptr) {
		return;
	}
	String scene_path;
	String scene_label = String::utf8("未打开场景");
	String selection_short;
	String selection_full;
	String script_path;
	String script_label = String::utf8("—");

	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor != nullptr) {
		Node *root = editor->get_edited_scene_root();
		if (root != nullptr) {
			scene_path = root->get_scene_file_path();
			if (scene_path.is_empty()) {
				scene_label = root->get_name();
			} else {
				scene_label = scene_path.get_file();
			}
		}
		EditorSelection *selection = editor->get_selection();
		if (selection != nullptr) {
			const List<Node *> nodes = selection->get_full_selected_node_list();
			int shown = 0;
			for (Node *node : nodes) {
				if (node == nullptr) {
					continue;
				}
				const String node_path = root != nullptr ? String(root->get_path_to(node)) : String(node->get_name());
				if (shown < 2) {
					if (!selection_short.is_empty()) {
						selection_short += String::utf8("、");
					}
					selection_short += node->get_name();
				}
				if (!selection_full.is_empty()) {
					selection_full += String::utf8("；");
				}
				selection_full += vformat("%s (%s)", node_path, node->get_class());
				shown++;
			}
			if (shown > 2) {
				selection_short += vformat(String::utf8(" +%d"), shown - 2);
			}
		}
		ScriptEditor *script_editor = ScriptEditor::get_singleton();
		if (script_editor != nullptr) {
			ScriptEditorBase *current = script_editor->get_current_editor();
			if (current != nullptr) {
				const Ref<Resource> resource = current->get_edited_resource();
				if (resource.is_valid()) {
					script_path = resource->get_path();
					script_label = script_path.is_empty() ? resource->get_name() : script_path.get_file();
				}
			}
		}
	}

	game_context_scene->set_text(scene_label);
	if (scene_path.is_empty()) {
		game_context_scene->set_tooltip_text(scene_label == String::utf8("未打开场景")
				? String::utf8("当前没有打开的场景")
				: String::utf8("未保存场景：") + scene_label);
	} else {
		game_context_scene->set_tooltip_text(scene_path);
	}
	if (selection_short.is_empty()) {
		selection_short = String::utf8("—");
	}
	if (selection_full.is_empty()) {
		selection_full = String::utf8("没有选中节点");
	}
	game_context_selection->set_text(selection_short);
	game_context_selection->set_tooltip_text(selection_full);
	game_context_script->set_text(script_label);
	game_context_script->set_tooltip_text(script_path.is_empty()
			? String::utf8("未打开脚本")
			: script_path);
	game_context_detail->set_text(vformat(String::utf8("选中 %s · 脚本 %s"), selection_short, script_label));
	game_context_detail->set_tooltip_text(vformat(String::utf8("选中节点：%s\n当前脚本：%s"),
			selection_full, script_path.is_empty() ? String::utf8("未打开脚本") : script_path));
	_refresh_session_meta();
}

void AgentDock::_refresh_session_meta() {
	if (session_meta_label == nullptr) {
		return;
	}
	const String scene = game_context_scene != nullptr
			? game_context_scene->get_text()
			: String::utf8("未打开场景");
	String changes;
	if (changes_label != nullptr) {
		changes = changes_label->get_text().strip_edges();
	}
	if (changes.is_empty()) {
		changes = String::utf8("尚无改动");
	}
	session_meta_label->set_text(scene + String::utf8(" · ") + changes);
}

String AgentDock::_game_context_block() const {
	const String project_name = String(ProjectSettings::get_singleton()->get_setting("application/config/name", ""));
	String scene = game_context_scene != nullptr ? game_context_scene->get_text() : String::utf8("未打开场景");
	if (game_context_scene != nullptr) {
		const String scene_path = game_context_scene->get_tooltip_text();
		if (!scene_path.is_empty() && scene_path != String::utf8("当前没有打开的场景")) {
			scene = scene_path;
		}
	}
	const String detail = game_context_detail != nullptr ? game_context_detail->get_text() : String::utf8("选中 — · 脚本 —");
	String block = String::utf8("（工程上下文：");
	if (!project_name.is_empty()) {
		block += vformat(String::utf8("工程 %s；"), project_name);
	}
	block += vformat(String::utf8("场景 %s；%s）"), scene, detail);
	return block;
}

String AgentDock::_game_action_prompt(int p_index) const {
	String prompt;
	switch (p_index) {
		case 0:
			prompt = String::utf8("检查当前场景的节点树、脚本挂载、信号连接、碰撞/导航/材质引用。只报告会导致运行时报错、断引用或明显性能问题的点，并给出可直接执行的修复。");
			break;
		case 1:
			prompt = String::utf8("检查当前脚本与场景的编译/运行错误。先复现，再定位根因并修复，最后运行相关测试或启动游戏验证。");
			break;
		case 2:
			prompt = String::utf8("在当前场景做一个最小可玩切片：玩家控制、碰撞、目标、胜负条件、重开。直接修改场景和脚本，并在游戏进程里跑通。");
			break;
		case 3:
			prompt = String::utf8("运行主场景/当前场景，收集控制台错误、警告、帧时间和截图。先跑 10 秒，再给出问题清单和修复建议。");
			break;
		case 4:
			prompt = String::utf8("扫描项目资源：丢失引用、未使用资源、导入设置异常、循环依赖。按严重程度列出并给出修复操作。");
			break;
		case 5:
			prompt = String::utf8("检查导出预设，构建 Windows 可执行包。在干净目录启动一次，确认没有缺失资源、脚本错误或启动崩溃。");
			break;
		default:
			prompt = String::utf8("先读当前工程和场景，再告诉我最值得处理的三个问题。");
			break;
	}
	return prompt + " " + _game_context_block();
}

void AgentDock::_insert_composer_text(const String &p_text) {
	if (chat_input == nullptr) {
		return;
	}
	const String current = chat_input->get_text();
	if (current.strip_edges().is_empty()) {
		chat_input->set_text(p_text);
	} else {
		chat_input->set_text(current + " " + p_text);
	}
	chat_input->grab_focus();
	const int last_line = chat_input->get_line_count() - 1;
	chat_input->set_caret_line(last_line);
	chat_input->set_caret_column(chat_input->get_line(last_line).length());
}

static bool _artifact_path_is_dir(const String &p_path) {
	if (p_path.ends_with("/")) {
		return true;
	}
	String path = p_path;
	if (path.begins_with("res://") || path.begins_with("user://")) {
		path = ProjectSettings::get_singleton()->globalize_path(path);
	}
	return DirAccess::dir_exists_absolute(path);
}

Dictionary AgentDock::_artifact_attachment_info(const Variant &p_data) const {
	Dictionary info;
	String attachment_title = String::utf8("拖入数据");
	String subtitle;
	String icon = "File";
	Array attachment_paths;
	Array unsupported_paths;
	Ref<Texture2D> icon_texture;
	String clean = _artifact_context_text(p_data);
	const String context_prefix = String::utf8("（拖入数据：");
	if (clean.begins_with(context_prefix)) {
		clean = clean.substr(context_prefix.length());
	}
	if (clean.ends_with(String::utf8("）"))) {
		clean = clean.substr(0, clean.length() - 1);
	}
	subtitle = clean.strip_edges();

	if (p_data.get_type() == Variant::DICTIONARY) {
		const Dictionary payload = p_data;
		const String type = String(payload.get("type", ""));
		if (type == "nodes") {
			const Array nodes = payload.get("nodes", Array());
			if (!nodes.is_empty()) {
				const NodePath first_path = nodes[0];
				const String first = String(first_path);
				attachment_title = first.get_file();
				if (attachment_title.is_empty()) {
					attachment_title = String::utf8("场景节点");
				}
				if (nodes.size() > 1) {
					attachment_title = vformat(String::utf8("%d 个节点"), nodes.size());
				}
				subtitle = first;
				Node *first_node = nullptr;
				if (get_tree() != nullptr) {
					Node *scene_root = Object::cast_to<Node>(payload.get("scene_root", Variant()));
					if (scene_root == nullptr) {
						scene_root = get_tree()->get_edited_scene_root();
					}
					if (scene_root != nullptr) {
						first_node = scene_root->get_node_or_null(first_path);
					}
					if (first_node == nullptr && get_tree()->get_root() != nullptr) {
						first_node = get_tree()->get_root()->get_node_or_null(first_path);
					}
				}
				if (first_node != nullptr) {
					icon_texture = _class_icon(first_node->get_class(), "Node3D");
				}
			} else {
				attachment_title = String::utf8("场景节点");
			}
			icon = "Node3D";
		} else if (type == "files" || type == "files_and_dirs") {
			Vector<String> paths;
			const Variant paths_value = payload.get("files", Variant());
			if (paths_value.get_type() == Variant::PACKED_STRING_ARRAY) {
				const PackedStringArray packed = paths_value;
				for (int i = 0; i < packed.size(); i++) {
					paths.push_back(packed[i]);
				}
			} else if (paths_value.get_type() == Variant::ARRAY) {
				const Array array = paths_value;
				for (int i = 0; i < array.size(); i++) {
					paths.push_back(String(array[i]));
				}
			}
			if (!paths.is_empty()) {
				const bool first_is_dir = _artifact_path_is_dir(paths[0]);
				attachment_title = paths[0].get_file();
				if (attachment_title.is_empty()) {
					attachment_title = first_is_dir ? String::utf8("文件夹") : String::utf8("文件");
				}
				if (paths.size() > 1) {
					attachment_title = vformat(String::utf8("%s 等 %d 项"), attachment_title, paths.size());
				}
				subtitle = paths[0];
				icon = first_is_dir ? "Folder" : "File";
				if (!first_is_dir) {
					for (int i = 0; i < paths.size(); i++) {
						if (DirAccess::dir_exists_absolute(paths[i])) {
							continue;
						}
						if (_is_user_attachment_path(paths[i])) {
							attachment_paths.push_back(paths[i]);
						} else {
							unsupported_paths.push_back(paths[i]);
						}
					}
				}
			}
		} else if (type == "os_files") {
			const PackedStringArray paths = payload.get("os_files", PackedStringArray());
			const Array originals = payload.get("os_originals", Array());
			if (!paths.is_empty()) {
				const bool first_is_dir = _artifact_path_is_dir(paths[0]);
				attachment_title = paths[0].get_file();
				if (attachment_title.is_empty()) {
					attachment_title = first_is_dir ? String::utf8("本机文件夹") : String::utf8("本机文件");
				}
				if (paths.size() > 1) {
					attachment_title = vformat(String::utf8("%s 等 %d 项"), attachment_title, paths.size());
				}
				subtitle = !originals.is_empty() ? String(originals[0]) : paths[0];
				icon = first_is_dir ? "Folder" : "File";
				if (!first_is_dir) {
					for (int i = 0; i < paths.size(); i++) {
						if (DirAccess::dir_exists_absolute(paths[i])) {
							continue;
						}
						if (_is_user_attachment_path(paths[i])) {
							attachment_paths.push_back(paths[i]);
						} else {
							unsupported_paths.push_back(paths[i]);
						}
					}
				}
			}
		} else if (type == "resource") {
			Resource *resource = Object::cast_to<Resource>(payload.get("resource", Variant()));
			if (resource != nullptr) {
				const String reference = _artifact_object_reference(resource);
				attachment_title = reference.get_file();
				if (_is_user_attachment_path(reference)) {
					attachment_paths.push_back(reference);
				}
				if (attachment_title.is_empty()) {
					attachment_title = resource->get_name();
				}
				if (attachment_title.is_empty()) {
					attachment_title = resource->get_class();
				}
				subtitle = resource->get_class();
				icon_texture = _class_icon(resource->get_class(), "File");
				const int frame = int(payload.get("frame", -1));
				if (frame >= 0) {
					subtitle += vformat(String::utf8(" · 第 %d 帧"), frame + 1);
				}
				const String animation = String(payload.get("animation", ""));
				if (!animation.is_empty()) {
					subtitle += vformat(String::utf8(" · %s"), animation);
				}
			}
		} else if (type == "obj_property") {
			const String property = String(payload.get("property", ""));
			Object *object = payload.get("object", Variant());
			attachment_title = property.is_empty()
					? String::utf8("检查器属性")
					: _localized_property_name(property, object != nullptr ? object->get_class() : String());
			subtitle = _artifact_object_reference(object);
			icon = "Edit";
		} else if (type == "property_array_element") {
			const String array_prefix = String(payload.get("property_array_prefix", ""));
			const int index = int(payload.get("index", -1));
			attachment_title = array_prefix.is_empty()
					? vformat(String::utf8("第 %d 项"), index + 1)
					: vformat(String::utf8("%s[%d]"), array_prefix, index);
			subtitle = _artifact_object_reference(payload.get("object", Variant()));
			icon = "Edit";
		} else if (type == "audio_bus_effect" || type == "move_audio_bus") {
			attachment_title = _artifact_audio_bus_text(int(payload.get("bus", payload.get("index", -1))));
			subtitle = type == "audio_bus_effect" ? String::utf8("音频效果") : String::utf8("音频总线");
			icon = type == "audio_bus_effect" ? "AudioEffect" : "AudioBusLayout";
		} else if (type == "animation_track") {
			const String track_path = String(payload.get("track_path", ""));
			const String group = String(payload.get("group", ""));
			attachment_title = !track_path.is_empty() ? track_path : (!group.is_empty() ? group : String::utf8("动画轨道"));
			subtitle = String::utf8("动画轨道");
			icon = "Animation";
		} else if (type == "skeleton_bone") {
			const String bone = _artifact_tree_item_text(payload.get("source", Variant()));
			attachment_title = bone.is_empty() ? String::utf8("骨骼") : bone;
			subtitle = String::utf8("骨骼");
			icon = "Skeleton3D";
		} else if (type == "script_list_element") {
			attachment_title = _artifact_script_text(payload.get("script_list_element", Variant()));
			subtitle = String::utf8("脚本");
			icon = "Script";
		} else if (type == "autoload") {
			const Variant autoload_value = payload.get("autoloads", Variant());
			if (autoload_value.get_type() == Variant::PACKED_STRING_ARRAY) {
				const PackedStringArray autoloads = autoload_value;
				if (!autoloads.is_empty()) {
					attachment_title = autoloads[0];
				}
			} else if (autoload_value.get_type() == Variant::ARRAY) {
				const Array autoloads = autoload_value;
				if (!autoloads.is_empty()) {
					attachment_title = String(autoloads[0]);
				}
			}
			subtitle = String::utf8("自动加载");
			icon = "Node";
		} else if (type.is_empty() && payload.has("input_type")) {
			attachment_title = _artifact_action_text(payload);
			subtitle = String::utf8("输入映射");
			icon = "Keyboard";
		} else if (type == "localization_editor_translation_item" || type == "localization_editor_pot_item") {
			const String item = _artifact_tree_item_text(payload.get("item", Variant()));
			attachment_title = item.is_empty() ? String::utf8("翻译条目") : item;
			subtitle = type == "localization_editor_translation_item" ? String::utf8("翻译") : String::utf8("翻译模板");
			icon = "Translation";
		} else if (type == "export_preset") {
			const int index = int(payload.get("preset", -1));
			EditorExport *exporter = EditorExport::get_singleton();
			if (exporter != nullptr && index >= 0 && index < exporter->get_export_preset_count()) {
				const Ref<EditorExportPreset> preset = exporter->get_export_preset(index);
				if (preset.is_valid()) {
					attachment_title = preset->get_name();
				}
			}
			if (attachment_title == String::utf8("拖入数据")) {
				attachment_title = String::utf8("导出预设");
			}
			subtitle = String::utf8("导出预设");
			icon = "GodotFile";
		} else if (type == "export_patch") {
			attachment_title = vformat(String::utf8("补丁 %d"), int(payload.get("patch", 0)) + 1);
			subtitle = String::utf8("导出补丁");
			icon = "GodotFile";
		} else if (type == "create_favorite_drag") {
			const String class_name = String(payload.get("class", ""));
			attachment_title = class_name.is_empty() ? String::utf8("创建节点") : class_name;
			subtitle = String::utf8("创建节点");
			if (!class_name.is_empty()) {
				icon_texture = _class_icon(class_name, "Add");
			}
			icon = "Add";
		} else if (type.is_empty() && payload.has("id")) {
			const String name = String(payload.get("name", ""));
			attachment_title = name.is_empty() ? vformat(String::utf8("节点 %d"), int(payload.get("id", -1))) : name;
			subtitle = String::utf8("可视化着色器");
			icon = "Shader";
		}
	} else if (p_data.get_type() == Variant::STRING) {
		String path = p_data;
		if (path.begins_with("\"") && path.ends_with("\"") && path.length() > 1) {
			path = path.substr(1, path.length() - 2);
		}
		attachment_title = path == "." ? String::utf8("场景根") : path.get_file();
		if (attachment_title.is_empty()) {
			attachment_title = String::utf8("远程节点");
		}
		subtitle = String::utf8("远程场景节点");
		icon = "Node3D";
		if (get_tree() != nullptr) {
			const NodePath node_path = path;
			Node *scene_root = get_tree()->get_edited_scene_root();
			Node *node = scene_root != nullptr ? scene_root->get_node_or_null(node_path) : nullptr;
			if (node == nullptr && get_tree()->get_root() != nullptr) {
				node = get_tree()->get_root()->get_node_or_null(node_path);
			}
			if (node != nullptr) {
				icon_texture = _class_icon(node->get_class(), "Node3D");
			}
		}
	} else if (p_data.get_type() == Variant::OBJECT) {
		Object *object = p_data;
		if (object != nullptr) {
			attachment_title = _artifact_object_reference(object).get_file();
			if (attachment_title.is_empty()) {
				attachment_title = object->get_class();
			}
			subtitle = object->get_class();
			icon = Object::cast_to<Node>(object) != nullptr ? "Node3D" : "File";
			icon_texture = _class_icon(object->get_class(), icon);
		}
	} else if (p_data.get_type() == Variant::ARRAY) {
		const Array array = p_data;
		attachment_title = vformat(String::utf8("%d 项数据"), array.size());
		icon = "FileList";
	} else if (p_data.get_type() == Variant::PACKED_STRING_ARRAY) {
		const PackedStringArray paths = p_data;
		if (!paths.is_empty()) {
			const bool first_is_dir = _artifact_path_is_dir(paths[0]);
			attachment_title = paths[0].get_file();
			if (attachment_title.is_empty()) {
				attachment_title = first_is_dir ? String::utf8("文件夹") : String::utf8("文件");
			}
			if (paths.size() > 1) {
				attachment_title = vformat(String::utf8("%s 等 %d 项"), attachment_title, paths.size());
			}
			subtitle = paths[0];
			icon = first_is_dir ? "Folder" : "File";
		}
	}

	if (attachment_title.strip_edges().is_empty()) {
		attachment_title = String::utf8("拖入数据");
	}
	if (subtitle.strip_edges().is_empty()) {
		subtitle = clean;
	}
	info["title"] = attachment_title;
	info["subtitle"] = subtitle;
	info["icon"] = icon;
	if (!unsupported_paths.is_empty()) {
		info["attachment_rejected"] = unsupported_paths.size();
		info["attachment_note"] = vformat(
				String::utf8("不支持 %d 个文件；仅支持图片、PDF、WAV/MP3、MP4/WEBM/MOV"),
				unsupported_paths.size());
	}
	if (!attachment_paths.is_empty()) {
		info["attachment_paths"] = attachment_paths;
	}
	if (icon_texture.is_valid()) {
		info["icon_texture"] = icon_texture;
	}
	return info;
}

void AgentDock::_add_composer_attachment(const Variant &p_data, const String &p_context) {
	if (p_context.strip_edges().is_empty()) {
		return;
	}
	for (int i = 0; i < composer_attachment_data.size(); i++) {
		const Dictionary existing = composer_attachment_data[i];
		if (String(existing.get("context", "")) == p_context) {
			return;
		}
	}
	const Dictionary info = _artifact_attachment_info(p_data);
	Dictionary item;
	item["title"] = String(info.get("title", String::utf8("拖入数据")));
	item["subtitle"] = String(info.get("subtitle", ""));
	item["icon"] = String(info.get("icon", "File"));
	if (info.has("icon_texture")) {
		item["icon_texture"] = info["icon_texture"];
	}
	item["context"] = p_context;
	if (info.has("attachment_paths")) {
		item["attachment_paths"] = info["attachment_paths"];
	}
	item["attachment_rejected"] = info.get("attachment_rejected", 0);
	item["attachment_note"] = info.get("attachment_note", String());
	composer_attachment_data.push_back(item);
	_rebuild_composer_attachments();
	if (chat_input != nullptr) {
		chat_input->grab_focus();
	}
}

void AgentDock::_rebuild_composer_attachments() {
	if (composer_attachments == nullptr) {
		return;
	}
	while (composer_attachments->get_child_count() > 0) {
		Node *child = composer_attachments->get_child(0);
		composer_attachments->remove_child(child);
		child->queue_free();
	}
	composer_attachments->set_visible(!composer_attachment_data.is_empty());
	for (int i = 0; i < composer_attachment_data.size(); i++) {
		const Dictionary item = composer_attachment_data[i];
		const String attachment_note = String(item.get("attachment_note", String()));
		const bool has_rejected = int(item.get("attachment_rejected", 0)) > 0;
		PanelContainer *chip = memnew(PanelContainer);
		chip->set_name("ComposerAttachment" + itos(i));
		chip->set_meta("artifact_icon", String(item.get("icon", "File")));
		chip->add_theme_style_override("panel", _agent_stylebox(kAgentPanel2, kAgentBorder, 5, 6, 1));
		chip->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		chip->set_tooltip_text(has_rejected
				? String(item.get("context", "")) + "\n" + attachment_note
				: String(item.get("context", "")));
		composer_attachments->add_child(chip);

		HBoxContainer *row = memnew(HBoxContainer);
		row->add_theme_constant_override("separation", 6);
		chip->add_child(row);

		Ref<Texture2D> icon;
		if (item.has("icon_texture")) {
			icon = item["icon_texture"];
		}
		if (icon.is_null()) {
			icon = _editor_icon(String(item.get("icon", "File")));
		}
		if (icon.is_valid()) {
			TextureRect *icon_rect = memnew(TextureRect);
			icon_rect->set_name("ComposerAttachmentIcon" + itos(i));
			icon_rect->set_texture(icon);
			icon_rect->set_custom_minimum_size(Size2(20, 20));
			icon_rect->set_expand_mode(TextureRect::EXPAND_IGNORE_SIZE);
			icon_rect->set_stretch_mode(TextureRect::STRETCH_KEEP_ASPECT_CENTERED);
			row->add_child(icon_rect);
		}

		VBoxContainer *texts = memnew(VBoxContainer);
		texts->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		texts->add_theme_constant_override("separation", 0);
		row->add_child(texts);

		Label *title_label = memnew(Label);
		title_label->set_name("ComposerAttachmentTitle" + itos(i));
		title_label->set_text(String(item.get("title", String::utf8("拖入数据"))));
		title_label->set_clip_text(true);
		title_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		title_label->add_theme_font_size_override("font_size", 11);
		title_label->add_theme_color_override("font_color", kAgentText);
		texts->add_child(title_label);

		Label *subtitle_label = memnew(Label);
		subtitle_label->set_name("ComposerAttachmentSubtitle" + itos(i));
		subtitle_label->set_text(has_rejected ? attachment_note : String(item.get("subtitle", "")));
		subtitle_label->set_clip_text(true);
		subtitle_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		subtitle_label->add_theme_font_size_override("font_size", 9);
		subtitle_label->add_theme_color_override("font_color", has_rejected ? kAgentAmber : kAgentMuted);
		texts->add_child(subtitle_label);

		Button *remove = memnew(Button);
		remove->set_name("ComposerAttachmentClose" + itos(i));
		remove->set_text(String::utf8("×"));
		remove->set_flat(true);
		remove->set_tooltip_text(String::utf8("移除附件"));
		remove->set_focus_mode(Control::FOCUS_ALL);
		remove->add_theme_font_size_override("font_size", 14);
		remove->connect("pressed", callable_mp(this, &AgentDock::_remove_composer_attachment).bind(i));
		row->add_child(remove);
	}
}

void AgentDock::_remove_composer_attachment(int p_index) {
	if (p_index < 0 || p_index >= composer_attachment_data.size()) {
		return;
	}
	composer_attachment_data.remove_at(p_index);
	_rebuild_composer_attachments();
	if (chat_status != nullptr) {
		chat_status->set_text(String::utf8("已移除附件。"));
	}
}

String AgentDock::_composer_attachment_context() const {
	String block;
	for (int i = 0; i < composer_attachment_data.size(); i++) {
		const Dictionary item = composer_attachment_data[i];
		if (int(item.get("attachment_rejected", 0)) > 0 && !item.has("attachment_paths")) {
			continue;
		}
		const String context = String(item.get("context", "")).strip_edges();
		if (context.is_empty()) {
			continue;
		}
		if (!block.is_empty()) {
			block += "\n";
		}
		block += context;
	}
	return block;
}

Array AgentDock::_composer_attachment_files() const {
	Array files;
	HashSet<String> seen;
	for (int i = 0; i < composer_attachment_data.size(); i++) {
		const Dictionary item = composer_attachment_data[i];
		if (!item.has("attachment_paths")) {
			continue;
		}
		const Array paths = item["attachment_paths"];
		for (int p = 0; p < paths.size(); p++) {
			const String path = String(paths[p]).strip_edges();
			if (path.is_empty() || seen.has(path)) {
				continue;
			}
			seen.insert(path);
			files.push_back(path);
		}
	}
	return files;
}

int AgentDock::_composer_attachment_rejected_count() const {
	int count = 0;
	for (int i = 0; i < composer_attachment_data.size(); i++) {
		const Dictionary item = composer_attachment_data[i];
		count += int(item.get("attachment_rejected", 0));
	}
	return count;
}

bool AgentDock::_can_drop_artifact(const Point2 &p_at_position, const Variant &p_data) const {
	(void)p_at_position;
	if (p_data.get_type() == Variant::DICTIONARY) {
		const Dictionary payload = p_data;
		const String type = String(payload.get("type", ""));
		// Dock tabs are editor layout drags, not data. Let the dock manager keep them.
		if (type == "tab" || type == "tab_container_tab") {
			return false;
		}
		if (!type.is_empty()) {
			return true;
		}
		return payload.has("nodes") || payload.has("files") || payload.has("resource") ||
				payload.has("property") || payload.has("input_type") || payload.has("item") ||
				payload.has("autoloads") || payload.has("id");
	}
	if (p_data.get_type() == Variant::OBJECT) {
		Object *object = p_data;
		return Object::cast_to<Node>(object) != nullptr || Object::cast_to<Resource>(object) != nullptr;
	}
	if (p_data.get_type() == Variant::STRING) {
		// The remote scene tree drags a quoted NodePath. Do not hijack ordinary
		// text selection drags, which are plain strings without the quotes.
		const String text = p_data;
		return text.begins_with("\"") && text.ends_with("\"") && text.length() > 1;
	}
	return p_data.get_type() == Variant::ARRAY || p_data.get_type() == Variant::PACKED_STRING_ARRAY;
}

String AgentDock::_artifact_object_reference(Object *p_object) const {
	if (p_object == nullptr) {
		return String::utf8("未知对象");
	}
	Node *node = Object::cast_to<Node>(p_object);
	if (node != nullptr) {
		Node *scene_root = get_tree() != nullptr ? get_tree()->get_edited_scene_root() : nullptr;
		if (scene_root != nullptr) {
			if (node == scene_root) {
				return String(node->get_name());
			}
			if (scene_root->is_ancestor_of(node)) {
				return String(scene_root->get_path_to(node));
			}
		}
		return String(node->get_path());
	}
	Resource *resource = Object::cast_to<Resource>(p_object);
	if (resource != nullptr) {
		String path = resource->get_path();
		if (path.is_empty()) {
			path = resource->get_name();
		}
		if (path.is_empty()) {
			path = resource->get_class();
		}
		return path;
	}
	return p_object->get_class();
}

String AgentDock::_artifact_resource_text(const Dictionary &p_payload) const {
	Object *object = p_payload.get("resource", Variant());
	Resource *resource = Object::cast_to<Resource>(object);
	if (resource == nullptr) {
		return String::utf8("无法读取");
	}
	String text = vformat(String::utf8("%s（%s）"), _artifact_object_reference(resource), resource->get_class());
	const int frame = int(p_payload.get("frame", -1));
	if (frame >= 0) {
		text += vformat(String::utf8("，第 %d 帧"), frame + 1);
	}
	const String animation = String(p_payload.get("animation", ""));
	if (!animation.is_empty()) {
		text += vformat(String::utf8("，动画 %s"), animation);
	}
	Object *picker_object = nullptr;
	const Variant picker_value = p_payload.get("source_picker", Variant());
	if (picker_value.get_type() == Variant::OBJECT) {
		picker_object = picker_value;
	} else if (picker_value.get_type() == Variant::INT) {
		picker_object = ObjectDB::get_instance(ObjectID(uint64_t(int64_t(picker_value))));
	}
	EditorResourcePicker *picker = Object::cast_to<EditorResourcePicker>(picker_object);
	if (picker != nullptr) {
		Node *ancestor = picker->get_parent();
		while (ancestor != nullptr) {
			EditorProperty *property = Object::cast_to<EditorProperty>(ancestor);
			if (property != nullptr) {
				Object *edited = property->get_edited_object();
				const StringName property_name = property->get_edited_property();
				if (edited != nullptr && !property_name.is_empty()) {
					text = vformat(String::utf8("%s.%s = %s"),
							_artifact_object_reference(edited), property_name, text);
				}
				break;
			}
			ancestor = ancestor->get_parent();
		}
	}
	return text;
}

String AgentDock::_artifact_value_text(const Variant &p_value) const {
	if (p_value.get_type() == Variant::NIL) {
		return String::utf8("空");
	}
	if (p_value.get_type() == Variant::OBJECT) {
		Object *object = p_value;
		if (object == nullptr) {
			return String::utf8("空对象");
		}
		Node *node = Object::cast_to<Node>(object);
		if (node != nullptr) {
			return vformat(String::utf8("节点 %s（%s）"), _artifact_object_reference(node), node->get_class());
		}
		Resource *resource = Object::cast_to<Resource>(object);
		if (resource != nullptr) {
			return vformat(String::utf8("资源 %s（%s）"), _artifact_object_reference(resource), resource->get_class());
		}
		TreeItem *tree_item = Object::cast_to<TreeItem>(object);
		if (tree_item != nullptr) {
			const String text = tree_item->get_text(0);
			return text.is_empty() ? String::utf8("树项") : text;
		}
		return vformat(String::utf8("%s 对象"), object->get_class());
	}
	String text;
	if (p_value.get_type() == Variant::DICTIONARY || p_value.get_type() == Variant::ARRAY) {
		text = JSON::stringify(p_value, "", false);
	} else if (p_value.get_type() == Variant::STRING) {
		text = String(p_value).quote();
	} else {
		text = String(p_value);
	}
	text = text.replace("\n", " ").replace("\r", " ").strip_edges();
	if (text.length() > 220) {
		text = text.substr(0, 220) + String::utf8("…");
	}
	return text;
}

String AgentDock::_artifact_tree_item_text(const Variant &p_source) const {
	Object *object = nullptr;
	if (p_source.get_type() == Variant::INT) {
		object = ObjectDB::get_instance(ObjectID(uint64_t(int64_t(p_source))));
	} else if (p_source.get_type() == Variant::OBJECT) {
		object = p_source;
	}
	TreeItem *item = Object::cast_to<TreeItem>(object);
	if (item == nullptr) {
		return String();
	}
	String text = item->get_text(0);
	const Variant item_meta = item->get_metadata(0);
	if (item_meta.get_type() == Variant::STRING || item_meta.get_type() == Variant::NODE_PATH) {
		const String path = String(item_meta);
		if (!path.is_empty() && path != text) {
			text += String::utf8("（") + path + String::utf8("）");
		}
	}
	return text;
}

String AgentDock::_artifact_script_text(Object *p_object) const {
	if (p_object == nullptr) {
		return String::utf8("未知脚本");
	}
	ScriptEditorBase *editor = Object::cast_to<ScriptEditorBase>(p_object);
	if (editor != nullptr) {
		const String document = editor->get_document_name();
		if (!document.is_empty()) {
			return document;
		}
	}
	Node *node = Object::cast_to<Node>(p_object);
	if (node != nullptr) {
		Ref<Script> script = node->get_script();
		if (script.is_valid()) {
			const String path = script->get_path();
			if (!path.is_empty()) {
				return path;
			}
			if (!script->get_name().is_empty()) {
				return script->get_name();
			}
		}
	}
	return p_object->get_class();
}

String AgentDock::_artifact_audio_bus_text(int p_bus) const {
	AudioServer *server = AudioServer::get_singleton();
	if (server == nullptr || p_bus < 0 || p_bus >= server->get_bus_count()) {
		return vformat(String::utf8("总线 %d"), p_bus);
	}
	return vformat(String::utf8("%s（总线 %d）"), server->get_bus_name(p_bus), p_bus);
}

String AgentDock::_artifact_audio_effect_text(int p_bus, int p_effect) const {
	const String bus = _artifact_audio_bus_text(p_bus);
	AudioServer *server = AudioServer::get_singleton();
	if (server == nullptr || p_bus < 0 || p_bus >= server->get_bus_count() ||
			p_effect < 0 || p_effect >= server->get_bus_effect_count(p_bus)) {
		return vformat(String::utf8("%s 第 %d 个效果"), bus, p_effect + 1);
	}
	Ref<AudioEffect> effect = server->get_bus_effect(p_bus, p_effect);
	const String effect_class = effect.is_valid() ? effect->get_class() : String::utf8("未知效果");
	return vformat(String::utf8("%s 第 %d 个效果：%s"), bus, p_effect + 1, effect_class);
}

String AgentDock::_artifact_animation_track_type(int p_type) const {
	switch (p_type) {
		case Animation::TYPE_VALUE:
			return String::utf8("属性值");
		case Animation::TYPE_POSITION_3D:
			return String::utf8("位置 3D");
		case Animation::TYPE_ROTATION_3D:
			return String::utf8("旋转 3D");
		case Animation::TYPE_SCALE_3D:
			return String::utf8("缩放 3D");
		case Animation::TYPE_BLEND_SHAPE:
			return String::utf8("混合形状");
		case Animation::TYPE_METHOD:
			return String::utf8("方法");
		case Animation::TYPE_BEZIER:
			return String::utf8("贝塞尔");
		case Animation::TYPE_AUDIO:
			return String::utf8("音频");
		case Animation::TYPE_ANIMATION:
			return String::utf8("动画");
		default:
			return vformat(String::utf8("未知（%d）"), p_type);
	}
}

String AgentDock::_artifact_action_text(const Dictionary &p_payload) const {
	const String input_type = String(p_payload.get("input_type", ""));
	TreeItem *item = nullptr;
	const Variant source = p_payload.get("source", Variant());
	if (source.get_type() == Variant::INT) {
		item = ObjectDB::get_instance<TreeItem>(ObjectID(uint64_t(int64_t(source))));
	} else if (source.get_type() == Variant::OBJECT) {
		item = Object::cast_to<TreeItem>(source);
	}
	if (item == nullptr) {
		return input_type == "event" ? String::utf8("输入事件") : String::utf8("输入动作");
	}
	const String label = item->get_text(0);
	if (input_type == "event") {
		String action_name;
		if (item->get_parent() != nullptr) {
			action_name = String(item->get_parent()->get_meta("__name", ""));
		}
		return action_name.is_empty()
				? vformat(String::utf8("事件 %s"), label)
				: vformat(String::utf8("事件 %s（动作 %s）"), label, action_name);
	}
	String text = vformat(String::utf8("动作 %s"), label);
	const Variant action_value = item->get_meta("__action", Variant());
	if (action_value.get_type() == Variant::DICTIONARY) {
		const Array events = Dictionary(action_value).get("events", Array());
		text += vformat(String::utf8("（%d 个事件）"), events.size());
	}
	return text;
}

String AgentDock::_artifact_node_text(Node *p_node, Node *p_scene_root) const {
	if (p_node == nullptr) {
		return String::utf8("未知节点");
	}
	String path;
	if (p_scene_root != nullptr && p_node == p_scene_root) {
		path = String(p_node->get_name());
	} else if (p_scene_root != nullptr && p_scene_root->is_ancestor_of(p_node)) {
		path = String(p_scene_root->get_path_to(p_node));
	} else {
		path = String(p_node->get_path());
	}
	String text = path + String::utf8("（") + p_node->get_class();
	if (p_scene_root != nullptr && p_node == p_scene_root) {
		text += String::utf8("，场景根");
	}
	Ref<Script> script = p_node->get_script();
	if (script.is_valid()) {
		const String script_path = script->get_path();
		if (!script_path.is_empty()) {
			text += vformat(String::utf8("，脚本 %s"), script_path);
		}
	}
	text += String::utf8("）");
	return text;
}

String AgentDock::_artifact_context_text(const Variant &p_data) const {
	Vector<String> items;
	String prefix;
	if (p_data.get_type() == Variant::DICTIONARY) {
		const Dictionary payload = p_data;
		const String type = String(payload.get("type", ""));
		if (type.is_empty() && payload.is_empty()) {
			return String();
		}
		if (type == "nodes" || (type.is_empty() && payload.has("nodes"))) {
			Array nodes = payload.get("nodes", Array());
			Node *scene_root = Object::cast_to<Node>(payload.get("scene_root", Variant()));
			if (scene_root == nullptr && get_tree() != nullptr) {
				scene_root = get_tree()->get_edited_scene_root();
			}
			String scene_path;
			if (scene_root != nullptr) {
				scene_path = scene_root->get_scene_file_path();
				if (scene_path.is_empty()) {
					scene_path = String(scene_root->get_name());
				}
			}
			const int limit = MIN(nodes.size(), 12);
			for (int i = 0; i < limit; i++) {
				const NodePath path = nodes[i];
				Node *node = nullptr;
				if (scene_root != nullptr) {
					node = scene_root->get_node_or_null(path);
				}
				if (node == nullptr && get_tree() != nullptr && get_tree()->get_root() != nullptr) {
					node = get_tree()->get_root()->get_node_or_null(path);
				}
				if (node != nullptr) {
					items.push_back(_artifact_node_text(node, scene_root));
				} else {
					items.push_back(String::utf8("节点 ") + String(path));
				}
			}
			if (nodes.size() > limit) {
				items.push_back(vformat(String::utf8("另 %d 个节点"), nodes.size() - limit));
			}
			prefix = scene_path.is_empty()
					? String::utf8("节点：")
					: vformat(String::utf8("节点（场景 %s）："), scene_path);
		} else if (type == "os_files" || (type.is_empty() && payload.has("os_files"))) {
			const PackedStringArray paths = payload.get("os_files", PackedStringArray());
			const Array originals = payload.get("os_originals", Array());
			const int limit = MIN(paths.size(), 12);
			for (int i = 0; i < limit; i++) {
				const String path = paths[i];
				const bool is_dir = DirAccess::dir_exists_absolute(
						path.begins_with("user://") ? ProjectSettings::get_singleton()->globalize_path(path) : path);
				String text = (is_dir ? String::utf8("本机目录 ") : String::utf8("本机文件 ")) + path;
				if (i < originals.size()) {
					const String original = String(originals[i]);
					if (!original.is_empty() && original != path) {
						text += vformat(String::utf8("（来自 %s）"), original);
					}
				}
				items.push_back(text);
			}
			if (paths.size() > limit) {
				items.push_back(vformat(String::utf8("另 %d 个本机文件"), paths.size() - limit));
			}
			prefix.clear();
		} else if (type == "files" || type == "files_and_dirs" || (type.is_empty() && payload.has("files"))) {
			const Variant paths_value = payload.get("files", Variant());
			Vector<String> paths;
			if (paths_value.get_type() == Variant::PACKED_STRING_ARRAY) {
				const PackedStringArray packed = paths_value;
				for (int i = 0; i < packed.size(); i++) {
					paths.push_back(packed[i]);
				}
			} else if (paths_value.get_type() == Variant::ARRAY) {
				const Array array = paths_value;
				for (int i = 0; i < array.size(); i++) {
					paths.push_back(String(array[i]));
				}
			}
			const int limit = MIN(paths.size(), 12);
			for (int i = 0; i < limit; i++) {
				const String path = paths[i];
				const bool is_dir = path.ends_with("/");
				const String resource_type = is_dir ? String() : ResourceLoader::get_resource_type(path);
				String text = is_dir ? String::utf8("目录 ") : String::utf8("文件 ");
				text += path;
				if (!resource_type.is_empty()) {
					text += String::utf8("（") + resource_type + String::utf8("）");
				}
				items.push_back(text);
			}
			if (paths.size() > limit) {
				items.push_back(vformat(String::utf8("另 %d 个文件"), paths.size() - limit));
			}
			prefix = payload.has("favorite") ? String::utf8("收藏：") : String();
		} else if (type == "resource" || (type.is_empty() && payload.has("resource"))) {
			items.push_back(_artifact_resource_text(payload));
			prefix = payload.has("frame") ? String::utf8("精灵帧：") : String::utf8("资源：");
		} else if (type == "obj_property" || (type.is_empty() && payload.has("property"))) {
			Object *object = payload.get("object", Variant());
			const String property = String(payload.get("property", ""));
			const Variant value = payload.get("value", Variant());
			String scene_hint;
			Node *node = Object::cast_to<Node>(object);
			if (node != nullptr && get_tree() != nullptr && get_tree()->get_edited_scene_root() != nullptr) {
				const String scene_path = get_tree()->get_edited_scene_root()->get_scene_file_path();
				if (!scene_path.is_empty()) {
					scene_hint = vformat(String::utf8("（场景 %s）"), scene_path);
				}
			}
			items.push_back(vformat(String::utf8("%s%s:%s = %s（%s）"),
					scene_hint, _artifact_object_reference(object), property,
					_artifact_value_text(value), Variant::get_type_name(value.get_type())));
			prefix = String::utf8("属性：");
		} else if (type == "property_array_element") {
			const String array_prefix = String(payload.get("property_array_prefix", ""));
			const int index = int(payload.get("index", -1));
			String element = array_prefix.is_empty()
					? vformat(String::utf8("第 %d 项"), index + 1)
					: vformat(String::utf8("%s[%d]"), array_prefix, index);
			Object *object = payload.get("object", Variant());
			if (object != nullptr) {
				element = _artifact_object_reference(object) + String::utf8("：") + element;
			}
			items.push_back(element);
			prefix = String::utf8("数组元素：");
		} else if (type == "audio_bus_effect") {
			items.push_back(_artifact_audio_effect_text(
					int(payload.get("bus", -1)), int(payload.get("effect", -1))));
			prefix = String::utf8("音频效果：");
		} else if (type == "move_audio_bus") {
			items.push_back(_artifact_audio_bus_text(int(payload.get("index", -1))));
			prefix = String::utf8("音频总线：");
		} else if (type == "animation_track") {
			const String group = String(payload.get("group", ""));
			const int index = int(payload.get("index", -1));
			const int track_type = int(payload.get("track_type", -1));
			const String track_path = String(payload.get("track_path", ""));
			Ref<Animation> animation = payload.get("animation", Variant());
			String track = group.is_empty()
					? vformat(String::utf8("索引 %d"), index)
					: vformat(String::utf8("%s（索引 %d）"), group, index);
			if (!track_path.is_empty()) {
				track = track_path + String::utf8("（索引 ") + itos(index) + String::utf8("）");
			}
			String detail = track;
			if (track_type >= 0) {
				detail += vformat(String::utf8("，类型 %s"), _artifact_animation_track_type(track_type));
			}
			if (animation.is_valid()) {
				detail = _artifact_object_reference(animation.ptr()) + String::utf8("：") + detail;
			}
			items.push_back(detail);
			prefix = String::utf8("动画轨道：");
		} else if (type == "skeleton_bone") {
			const String bone = _artifact_tree_item_text(payload.get("source", Variant()));
			items.push_back(bone.is_empty() ? String::utf8("未知骨骼") : bone);
			prefix = String::utf8("骨骼：");
		} else if (type == "script_list_element") {
			items.push_back(_artifact_script_text(payload.get("script_list_element", Variant())));
			prefix = String::utf8("脚本：");
		} else if (type == "autoload") {
			PackedStringArray autoloads;
			const Variant autoload_value = payload.get("autoloads", Variant());
			if (autoload_value.get_type() == Variant::PACKED_STRING_ARRAY) {
				autoloads = autoload_value;
			} else if (autoload_value.get_type() == Variant::ARRAY) {
				const Array array = autoload_value;
				for (int i = 0; i < array.size(); i++) {
					autoloads.push_back(String(array[i]));
				}
			}
			const int limit = MIN(autoloads.size(), 12);
			for (int i = 0; i < limit; i++) {
				const String name = autoloads[i];
				String detail = name;
				const ProjectSettings *settings = ProjectSettings::get_singleton();
				const String setting_name = "autoload/" + name;
				if (settings != nullptr && settings->has_setting(setting_name)) {
					String target = String(settings->get_setting(setting_name));
					if (target.begins_with("*")) {
						target = target.substr(1);
					}
					if (!target.is_empty()) {
						detail = vformat(String::utf8("%s（%s）"), name, target);
					}
				}
				items.push_back(detail);
			}
			if (autoloads.size() > limit) {
				items.push_back(vformat(String::utf8("另 %d 个自动加载"), autoloads.size() - limit));
			}
			prefix = String::utf8("自动加载：");
		} else if (type == "localization_editor_translation_item" || type == "localization_editor_pot_item") {
			Object *item_object = payload.get("item", Variant());
			TreeItem *item = Object::cast_to<TreeItem>(item_object);
			String text = _artifact_tree_item_text(payload.get("item", Variant()));
			if (text.is_empty()) {
				text = String::utf8("未知条目");
			} else if (item != nullptr) {
				const int index = int(item->get_metadata(0));
				if (index >= 0) {
					text += vformat(String::utf8("（第 %d 项）"), index);
				}
			}
			items.push_back(text);
			prefix = type == "localization_editor_translation_item"
					? String::utf8("翻译：")
					: String::utf8("翻译模板：");
		} else if (type == "export_preset") {
			const int index = int(payload.get("preset", -1));
			EditorExport *exporter = EditorExport::get_singleton();
			Ref<EditorExportPreset> preset;
			if (exporter != nullptr && index >= 0 && index < exporter->get_export_preset_count()) {
				preset = exporter->get_export_preset(index);
			}
			if (preset.is_valid()) {
				const Ref<EditorExportPlatform> platform = preset->get_platform();
				items.push_back(platform.is_valid()
						? vformat(String::utf8("%s（%s）"), preset->get_name(), platform->get_name())
						: preset->get_name());
			} else {
				items.push_back(vformat(String::utf8("第 %d 个预设"), index + 1));
			}
			prefix = String::utf8("导出预设：");
		} else if (type == "export_patch") {
			items.push_back(vformat(String::utf8("第 %d 个补丁"), int(payload.get("patch", 0)) + 1));
			prefix = String::utf8("导出补丁：");
		} else if (type.is_empty() && payload.has("input_type")) {
			items.push_back(_artifact_action_text(payload));
			prefix = String::utf8("输入映射：");
		} else if (type == "create_favorite_drag") {
			const String class_name = String(payload.get("class", ""));
			items.push_back(class_name.is_empty() ? String::utf8("未知节点类型") : class_name);
			prefix = String::utf8("创建节点：");
		} else if (type.is_empty() && payload.has("id")) {
			const int id = int(payload.get("id", -1));
			const String name = String(payload.get("name", ""));
			const String category = String(payload.get("category", ""));
			String detail = name.is_empty() ? vformat(String::utf8("编号 %d"), id) : name;
			if (!category.is_empty() && !name.is_empty()) {
				detail = category + String::utf8("/") + name;
			}
			if (!name.is_empty()) {
				detail += vformat(String::utf8("（编号 %d）"), id);
			}
			items.push_back(detail);
			prefix = String::utf8("可视化着色器节点：");
		} else {
			const String label = type.is_empty() ? String::utf8("数据") : vformat(String::utf8("数据 %s"), type);
			String body;
			const LocalVector<Variant> keys = payload.get_key_list();
			int used = 0;
			for (const Variant &key : keys) {
				const String key_name = String(key);
				if (key_name == "type" || key_name == "from" || key_name == "scene_root" ||
						key_name == "source_picker" || key_name == "editor") {
					continue;
				}
				const String value = _artifact_value_text(payload.get(key, Variant()));
				if (value.is_empty()) {
					continue;
				}
				if (!body.is_empty()) {
					body += String::utf8("，");
				}
				body += key_name + String::utf8("=") + value;
				used++;
				if (used >= 12) {
					break;
				}
			}
			items.push_back(body.is_empty() ? label : label + String::utf8("：") + body);
			prefix.clear();
		}
	} else if (p_data.get_type() == Variant::STRING) {
		String path = p_data;
		if (path.begins_with("\"") && path.ends_with("\"") && path.length() > 1) {
			path = path.substr(1, path.length() - 2);
		}
		items.push_back(path == "." ? String::utf8("场景根") : path);
		prefix = String::utf8("远程场景节点：");
	} else if (p_data.get_type() == Variant::OBJECT) {
		Object *object = p_data;
		if (object == nullptr) {
			return String();
		}
		Node *node = Object::cast_to<Node>(object);
		if (node != nullptr) {
			Node *scene_root = get_tree() != nullptr ? get_tree()->get_edited_scene_root() : nullptr;
			items.push_back(_artifact_node_text(node, scene_root));
			prefix = String::utf8("节点：");
		} else {
			Resource *resource = Object::cast_to<Resource>(object);
			if (resource != nullptr) {
				items.push_back(vformat(String::utf8("%s（%s）"), _artifact_object_reference(resource), resource->get_class()));
				prefix = String::utf8("资源：");
			} else {
				items.push_back(vformat(String::utf8("%s 对象"), object->get_class()));
				prefix = String::utf8("对象：");
			}
		}
	} else if (p_data.get_type() == Variant::PACKED_STRING_ARRAY) {
		const PackedStringArray paths = p_data;
		const int limit = MIN(paths.size(), 12);
		for (int i = 0; i < limit; i++) {
			items.push_back(paths[i]);
		}
		if (paths.size() > limit) {
			items.push_back(vformat(String::utf8("另 %d 项"), paths.size() - limit));
		}
		prefix = String::utf8("文件：");
	} else if (p_data.get_type() == Variant::ARRAY) {
		const Array array = p_data;
		const int limit = MIN(array.size(), 12);
		for (int i = 0; i < limit; i++) {
			items.push_back(_artifact_value_text(array[i]));
		}
		if (array.size() > limit) {
			items.push_back(vformat(String::utf8("另 %d 项"), array.size() - limit));
		}
		prefix = String::utf8("数据：");
	}

	if (items.is_empty()) {
		return String();
	}
	String body;
	for (int i = 0; i < items.size(); i++) {
		if (i > 0) {
			body += String::utf8("；");
		}
		body += items[i];
	}
	String block = String::utf8("（拖入数据：") + prefix + body + String::utf8("）");
	if (block.length() > 1400) {
		block = block.substr(0, 1400) + String::utf8("…）");
	}
	return block;
}

void AgentDock::_update_artifact_drop_overlay() {
	if (artifact_drop_overlay == nullptr || !is_inside_tree()) {
		return;
	}
	const Rect2 rect = get_global_rect();
	artifact_drop_overlay->set_position(rect.position);
	artifact_drop_overlay->set_size(rect.size);
}

void AgentDock::_show_artifact_drop_overlay(bool p_show, const Variant &p_data) {
	if (artifact_drop_overlay == nullptr) {
		return;
	}
	if (p_show) {
		_update_artifact_drop_overlay();
		if (artifact_drop_preview != nullptr) {
			String preview = _artifact_context_text(p_data).strip_edges();
			if (preview.length() > 220) {
				preview = preview.substr(0, 220) + String::utf8("…");
			}
			artifact_drop_preview->set_text(preview);
			artifact_drop_preview->set_visible(!preview.is_empty());
		}
		artifact_drop_overlay->show();
		artifact_drop_overlay->move_to_front();
	} else {
		artifact_drop_overlay->hide();
		if (artifact_drop_preview != nullptr) {
			artifact_drop_preview->set_text(String());
			artifact_drop_preview->hide();
		}
	}
}

void AgentDock::_drop_artifact(const Point2 &p_at_position, const Variant &p_data) {
	(void)p_at_position;
	_show_artifact_drop_overlay(false);
	const String context = _artifact_context_text(p_data);
	if (context.is_empty()) {
		return;
	}
	_select_workbench_tab(0);
	_add_composer_attachment(p_data, context);
	if (chat_status != nullptr) {
		chat_status->set_text(vformat(String::utf8("已加入 %d 个附件；补充要求后按回车发送。"),
				composer_attachment_data.size()));
	}
}

bool AgentDock::can_accept_os_files(const Vector<String> &p_files) {
	return !p_files.is_empty();
}

String AgentDock::_stage_os_drop_path(const String &p_source) {
	if (p_source.strip_edges().is_empty()) {
		return String();
	}
	const String stage_dir = ProjectSettings::get_singleton()->globalize_path("user://agent/drops");
	if (DirAccess::make_dir_recursive_absolute(stage_dir) != OK) {
		return String();
	}
	const bool source_is_dir = DirAccess::dir_exists_absolute(p_source);
	const String base = p_source.replace("\\", "/").get_file();
	if (base.is_empty()) {
		return String();
	}
	String name = base;
	const String stem = base.get_basename();
	const String extension = base.get_extension();
	int suffix = 2;
	while (FileAccess::exists(stage_dir.path_join(name)) ||
			DirAccess::dir_exists_absolute(stage_dir.path_join(name))) {
		name = vformat("%s-%d%s", stem, suffix,
				extension.is_empty() ? String() : String(".") + extension);
		suffix++;
	}
	const String target = stage_dir.path_join(name);
	Error error = ERR_CANT_CREATE;
	if (source_is_dir) {
		Ref<DirAccess> dir = DirAccess::create(DirAccess::ACCESS_FILESYSTEM);
		if (dir.is_valid()) {
			error = dir->copy_dir(p_source, target);
		}
	} else {
		error = DirAccess::copy_absolute(p_source, target);
	}
	if (error != OK) {
		return String();
	}
	return String("user://agent/drops/") + name;
}

void AgentDock::accept_os_files(const Vector<String> &p_files) {
	PackedStringArray staged_paths;
	Array originals;
	for (const String &path : p_files) {
		if (path.strip_edges().is_empty()) {
			continue;
		}
		const String staged = _stage_os_drop_path(path);
		staged_paths.push_back(staged.is_empty() ? path : staged);
		originals.push_back(path);
	}
	if (staged_paths.is_empty()) {
		return;
	}
	Dictionary payload;
	payload["type"] = "os_files";
	payload["os_files"] = staged_paths;
	payload["os_originals"] = originals;
	_drop_artifact(Vector2(), payload);
}

void AgentDock::_on_game_action(int p_index) {
	_insert_composer_text(_game_action_prompt(p_index));
	if (chat_status != nullptr) {
		chat_status->set_text(String::utf8("已把动作填入输入框；补充要求后按回车发送。"));
	}
}

void AgentDock::_on_chat_empty_chip_input(const Ref<InputEvent> &p_event, int p_index) {
	const Ref<InputEventMouseButton> mouse_button = p_event;
	if (mouse_button.is_valid() && mouse_button->get_button_index() == MouseButton::LEFT && mouse_button->is_pressed()) {
		_on_game_action(p_index);
		if (get_viewport() != nullptr) {
			get_viewport()->set_input_as_handled();
		}
	}
}

void AgentDock::_set_chat_empty_chip_hover(Control *p_chip, bool p_hover, int p_index) {
	if (p_chip == nullptr) {
		return;
	}
	static const Color chip_accents[] = { kAgentAccent, kAgentAmber, kAgentGreen, kAgentPurple };
	const Color accent = chip_accents[CLAMP(p_index, 0, 3)];
	const Color bg = p_hover
			? Color(0.095f + accent.r * 0.16f, 0.110f + accent.g * 0.16f, 0.140f + accent.b * 0.16f)
			: _agent_tinted_surface(accent);
	const Color border = p_hover ? accent : _agent_tinted_border(accent);
	p_chip->add_theme_style_override("panel", _agent_stylebox(bg, border, 5, 7, 1));
}

void AgentDock::_attach_game_context() {
	_insert_composer_text(_game_context_block());
}

void AgentDock::_notification(int p_what) {
	EditorDock::_notification(p_what);
	if (p_what == NOTIFICATION_PROCESS) {
		// Relative queue/activity times are a live surface. Rebuild nothing;
		// only repaint the existing time labels once per second so scroll,
		// focus and open menus stay where the user left them.
		const uint64_t now_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
		if (workbench_surface != nullptr && workbench_surface->is_visible() &&
				(workbench_time_refresh_ms == 0 || now_ms >= workbench_time_refresh_ms + 1000)) {
			workbench_time_refresh_ms = now_ms;
			_refresh_workbench_relative_times();
		}
		_tick_theater_live(now_ms);
	}
	if (p_what == NOTIFICATION_RESIZED) {
		_update_execution_stage_layout();
		if (artifact_drop_overlay != nullptr && artifact_drop_overlay->is_visible()) {
			_update_artifact_drop_overlay();
		}
	}
	if (p_what == NOTIFICATION_DRAG_BEGIN) {
		const Variant drag_data = get_viewport() != nullptr ? get_viewport()->gui_get_drag_data() : Variant();
		_show_artifact_drop_overlay(_can_drop_artifact(Vector2(), drag_data), drag_data);
	}
	if (p_what == NOTIFICATION_DRAG_END) {
		_show_artifact_drop_overlay(false);
	}
}

void AgentDock::_update_team_columns() {
	if (agents_roster_cards == nullptr) {
		return;
	}
	// Two columns keep the dock readable; a large/free window has enough room
	// for four, otherwise every role card turns into a mostly empty strip.
	const int width = int(agents_roster_cards->get_size().x);
	const int columns = width >= 1000 ? 4 : (width >= 760 ? 3 : 2);
	if (agents_roster_cards->get_columns() != columns) {
		agents_roster_cards->set_columns(columns);
	}
}

AgentDock::AgentDock() {
	set_name("Agent");
	set_title(TTR("Agent"));
	set_icon_name("Node3D");
	// The agent is part of the editor, not a popup tool. Keep it in the
	// right-hand dock stack; no floating window, no auto-promoted sidecar.
	set_default_slot(EditorDock::DOCK_SLOT_RIGHT_UL);
	set_closable(false);
	set_side_locked(true);
	set_available_layouts(EditorDock::DOCK_LAYOUT_VERTICAL | EditorDock::DOCK_LAYOUT_HORIZONTAL);
	set_custom_minimum_size(Size2(560, 300));
	set_theme(_make_agent_theme());
	set_process_unhandled_key_input(true);
	set_process(true);

	VBoxContainer *box = memnew(VBoxContainer);
	box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	box->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	box->add_theme_constant_override("separation", 0);
	add_child(box);

	PanelContainer *header_panel = memnew(PanelContainer);
	header_panel->set_name("AgentHeader");
	Ref<StyleBoxFlat> header_style = _agent_stylebox(kAgentPanel, kAgentBorder, 0, 4, 0);
	header_style->set_border_width(SIDE_BOTTOM, 1);
	header_style->set_border_color(kAgentBorder);
	header_panel->add_theme_style_override("panel", header_style);
	header_panel->set_custom_minimum_size(Size2(0, 44));
	box->add_child(header_panel);

	HBoxContainer *header_row = memnew(HBoxContainer);
	header_row->add_theme_constant_override("separation", 4);
	header_panel->add_child(header_row);

	history_button = memnew(Button);
	history_button->set_name("ChatHistoryButton");
	history_button->set_text(String::utf8("☰"));
	history_button->set_flat(true);
	history_button->set_focus_mode(Control::FOCUS_ALL);
	history_button->set_tooltip_text(String::utf8("会话历史"));
	history_button->add_theme_font_size_override("font_size", 12);
	history_button->connect("pressed", callable_mp(this, &AgentDock::_toggle_chat_history));
	header_row->add_child(history_button);

	new_chat_button = memnew(Button);
	new_chat_button->set_name("ChatNewButton");
	new_chat_button->set_text(String::utf8("＋"));
	new_chat_button->set_flat(true);
	new_chat_button->set_focus_mode(Control::FOCUS_ALL);
	new_chat_button->set_tooltip_text(TTR("New Chat"));
	new_chat_button->add_theme_font_size_override("font_size", 13);
	new_chat_button->connect("pressed", callable_mp(this, &AgentDock::_reset_chat));
	header_row->add_child(new_chat_button);

	VBoxContainer *title_box = memnew(VBoxContainer);
	title_box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	title_box->add_theme_constant_override("separation", -2);
	header_row->add_child(title_box);

	HBoxContainer *title_line = memnew(HBoxContainer);
	title_line->add_theme_constant_override("separation", 4);
	title_box->add_child(title_line);

	session_title_label = memnew(Label);
	session_title_label->set_name("ChatSessionTitle");
	session_title_label->set_text(TTR("New Chat"));
	// A shrunken Label reports almost no minimum width once ellipsis is enabled,
	// so the title was allocated 21 px and the overrun trimmer erased the text.
	// Reserve a real column and clip at the end instead.
	session_title_label->set_custom_minimum_size(Size2(140, 0));
	session_title_label->set_h_size_flags(Control::SIZE_FILL);
	session_title_label->set_clip_text(true);
	session_title_label->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	session_title_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	session_title_label->add_theme_font_size_override("font_size", 11);
	session_title_label->add_theme_color_override("font_color", kAgentText);
	title_line->add_child(session_title_label);

	// A one-glance team status. It stays hidden until a team is active and
	// intentionally sits on the session title line instead of consuming a row.
	chat_team_badge = memnew(Button);
	chat_team_badge->set_name("ChatTeamBadge");
	chat_team_badge->set_text(TTR("Team -"));
	chat_team_badge->set_flat(true);
	chat_team_badge->set_focus_mode(Control::FOCUS_NONE);
	chat_team_badge->set_tooltip_text(String::utf8("当前团队的运行与排队状态；点击打开工作台"));
	chat_team_badge->add_theme_font_size_override("font_size", 9);
	chat_team_badge->add_theme_color_override("font_color", Color(0.55f, 0.76f, 1.0f));
	chat_team_badge->set_custom_minimum_size(Size2(0, 16));
	chat_team_badge->set_visible(false);
	chat_team_badge->connect("pressed", callable_mp(this, &AgentDock::_open_workbench));
	title_line->add_child(chat_team_badge);

	status_label = memnew(Label);
	status_label->set_name("AgentStatus");
	status_label->set_text(TTR("Agent host initializing..."));
	status_label->set_autowrap_mode(TextServer::AUTOWRAP_OFF);
	status_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	status_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	status_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
	status_label->add_theme_font_size_override("font_size", 8);
	status_label->add_theme_color_override("font_color", kAgentMuted);
	status_label->set_tooltip_text(TTR("Agent host status"));
	title_line->add_child(status_label);

	// The second line is the design's "where am I" line: current scene plus the
	// number of files this conversation has touched. It is deliberately quiet;
	// the title and the running state stay the primary scan targets.
	session_meta_label = memnew(Label);
	session_meta_label->set_name("ChatSessionMeta");
	session_meta_label->set_text(TTR("No scene open | No changes"));
	session_meta_label->set_clip_text(true);
	session_meta_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	session_meta_label->add_theme_font_size_override("font_size", 8);
	session_meta_label->add_theme_constant_override("line_spacing", -4);
	session_meta_label->add_theme_color_override("font_color", kAgentMuted);
	title_box->add_child(session_meta_label);

	// Keep the old brand/tool labels for compatibility with layout probes and
	// existing status refreshes, but do not spend header space on them.
	Label *brand = memnew(Label);
	brand->set_name("AgentBrand");
	brand->set_text(TTR("Agent"));
	brand->add_theme_font_size_override("font_size", 15);
	brand->add_theme_color_override("font_color", kAgentText);
	brand->set_visible(false);
	header_row->add_child(brand);

	Label *brand_kicker = memnew(Label);
	brand_kicker->set_name("AgentKicker");
	brand_kicker->set_text(String::utf8("游戏开发"));
	brand_kicker->set_visible(false);
	header_row->add_child(brand_kicker);

	tools_label = memnew(Label);
	tools_label->set_name("AgentTools");
	tools_label->set_text(String::utf8("—"));
	tools_label->set_visible(false);
	header_row->add_child(tools_label);

	HBoxContainer *header_meta = memnew(HBoxContainer);
	header_meta->set_alignment(BoxContainer::ALIGNMENT_CENTER);
	header_meta->add_theme_constant_override("separation", 2);
	header_row->add_child(header_meta);

	header_settings = memnew(Button);
	header_settings->set_name("AgentHeaderSettings");
	header_settings->set_text(String::utf8("⚙"));
	header_settings->set_flat(true);
	header_settings->set_focus_mode(Control::FOCUS_ALL);
	header_settings->set_tooltip_text(TTR("Settings"));
	header_settings->add_theme_font_size_override("font_size", 12);
	header_settings->connect("pressed", callable_mp(this, &AgentDock::_open_settings));
	header_meta->add_child(header_settings);

	header_more = memnew(MenuButton);
	header_more->set_name("AgentHeaderMore");
	header_more->set_text(String::utf8("⋯"));
	header_more->set_flat(true);
	header_more->set_focus_mode(Control::FOCUS_ALL);
	header_more->set_tooltip_text(TTR("More"));
	header_more->add_theme_font_size_override("font_size", 13);
	PopupMenu *header_popup = header_more->get_popup();
	header_popup->set_name("AgentHeaderMorePopup");
	header_popup->add_item(TTR("New Chat"), 0);
	header_popup->add_item(TTR("Session History"), 1);
	header_popup->add_separator();
	header_popup->add_item(TTR("Workbench"), 9);
	header_popup->add_item(TTR("Team"), 2);
	header_popup->add_item(TTR("Review Changes"), 3);
	header_popup->add_item(TTR("Approval Preferences"), 8);
	header_popup->add_item(TTR("Read-only Lock"), 10);
	header_popup->add_item(TTR("Problems"), 4);
	header_popup->add_separator();
	header_popup->add_item(TTR("Context"), 6);
	header_popup->add_item(TTR("Source Text"), 7);
	header_popup->add_separator();
	header_popup->add_item(TTR("Settings"), 5);
	header_popup->connect("id_pressed", callable_mp(this, &AgentDock::_on_header_more_pressed));
	header_meta->add_child(header_more);

	tabs = memnew(TabContainer);
	tabs->set_name("WorkbenchTabs");
	tabs->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	tabs->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	tabs->set_tabs_visible(false);
	tabs->connect("tab_changed", callable_mp(this, &AgentDock::_on_workbench_tab_changed));
	box->add_child(tabs);

	// The stock TabContainer bar is fine for settings dialogs, not for an agent
	// workspace. Keep the TabContainer as the stable node contract, hide its
	// bar, and drive it from a compact two-row workspace switcher.
	PanelContainer *nav_panel = memnew(PanelContainer);
	nav_panel->set_name("WorkbenchNavPanel");
	Ref<StyleBoxFlat> nav_style = _agent_stylebox(kAgentBg, kAgentBorder, 0, 4, 0);
	nav_style->set_border_width(SIDE_BOTTOM, 1);
	nav_panel->add_theme_style_override("panel", nav_style);
	box->add_child(nav_panel);
	box->move_child(nav_panel, 1);

	VBoxContainer *nav_box = memnew(VBoxContainer);
	nav_box->add_theme_constant_override("separation", 0);
	nav_panel->add_child(nav_box);

	workbench_nav = memnew(GridContainer);
	workbench_nav->set_name("WorkbenchNav");
	workbench_nav->set_columns(8);
	workbench_nav->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_nav->add_theme_constant_override("h_separation", 3);
	workbench_nav->add_theme_constant_override("v_separation", 0);
	nav_box->add_child(workbench_nav);

	const char *nav_titles[] = { "Chat", "Team", "Approvals", "Assets", "Tasks", "Activity", "Problems", "Diff" };
	const char *nav_icons[] = { "Output", "Groups", "StatusWarning", "Folder", "FileList", "History", "StatusError", "Edit" };
	Ref<ButtonGroup> nav_group;
	nav_group.instantiate();
	for (int i = 0; i < 8; i++) {
		Button *nav_button = memnew(Button);
		nav_button->set_name("WorkbenchNavButton" + itos(i));
		nav_button->set_text(TTR(nav_titles[i]));
		Ref<Texture2D> nav_icon = _editor_icon(nav_icons[i]);
		if (nav_icon.is_valid()) {
			nav_button->set_button_icon(nav_icon);
		}
		nav_button->set_toggle_mode(true);
		nav_button->set_button_group(nav_group);
		nav_button->set_focus_mode(Control::FOCUS_ALL);
		nav_button->set_custom_minimum_size(Size2(0, 24));
		nav_button->add_theme_font_size_override("font_size", 10);
		nav_button->connect("pressed", callable_mp(this, &AgentDock::_select_workbench_tab).bind(i));
		workbench_nav->add_child(nav_button);
		workbench_nav_buttons.push_back(nav_button);
	}
	// G199: the eight same-weight tabs read like a settings dialog. Keep the
	// stable node contract and hidden buttons for automation, but the visual
	// workspace is conversation-first; secondary views live in the ⋯ menu.
	nav_panel->set_visible(false);
	_on_workbench_tab_changed(0);

	// Non-chat pages get a one-line conversation ticker. The team page used to
	// replace the entire conversation with roster cards; this keeps the last
	// exchange visible without stealing the page from the team.
	workbench_context_bar = memnew(PanelContainer);
	workbench_context_bar->set_name("WorkbenchContextBar");
	Ref<StyleBoxFlat> context_style = _agent_stylebox(kAgentPanel2, kAgentBorder, 0, 4, 0);
	context_style->set_border_width(SIDE_BOTTOM, 1);
	workbench_context_bar->add_theme_style_override("panel", context_style);
	workbench_context_bar->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_context_bar->set_visible(false);
	box->add_child(workbench_context_bar);
	box->move_child(workbench_context_bar, 2);

	HBoxContainer *context_row = memnew(HBoxContainer);
	context_row->set_name("WorkbenchContextRow");
	context_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	context_row->add_theme_constant_override("separation", 4);
	workbench_context_bar->add_child(context_row);

	workbench_context_text = memnew(Label);
	workbench_context_text->set_name("WorkbenchContextText");
	workbench_context_text->set_text(TTR("Recent chat: no messages in this session yet."));
	workbench_context_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_context_text->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	workbench_context_text->set_max_lines_visible(3);
	workbench_context_text->set_clip_text(false);
	workbench_context_text->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_context_text->set_custom_minimum_size(Size2(0, 52));
	workbench_context_text->add_theme_font_size_override("font_size", 9);
	workbench_context_text->add_theme_color_override("font_color", kAgentMuted);
	context_row->add_child(workbench_context_text);

	Button *context_action = memnew(Button);
	context_action->set_name("WorkbenchContextAction");
	context_action->set_text(TTR("Chat"));
	context_action->set_focus_mode(Control::FOCUS_ALL);
	context_action->set_custom_minimum_size(Size2(34, 0));
	context_action->add_theme_font_size_override("font_size", 9);
	context_action->set_tooltip_text(TTR("Back to Chat to see the full context"));
	context_action->connect("pressed", callable_mp(this, &AgentDock::_select_workbench_tab).bind(0));
	context_row->add_child(context_action);

	// Chat tab: a compact session sidebar plus the conversation surface. The
	// agent window should read as a workspace, not as a stack of form rows.
	VBoxContainer *chat_tab = memnew(VBoxContainer);
	chat_tab->set_name("Chat");
	chat_tab->add_theme_constant_override("separation", 0);
	tabs->add_child(chat_tab);

	VBoxContainer *chat_shell = memnew(VBoxContainer);
	chat_shell->set_name("ChatShell");
	chat_shell->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_shell->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_shell->add_theme_constant_override("separation", 0);
	chat_tab->add_child(chat_shell);

	// The session strip lives above the conversation instead of taking a fixed
	// 150px column. The dock is usually narrow; the thread deserves the width.
	chat_sidebar_panel = memnew(PanelContainer);
	chat_sidebar_panel->set_name("ChatSidebar");
	chat_sidebar_panel->set_custom_minimum_size(Size2(0, 0));
	Ref<StyleBoxFlat> sidebar_style = _agent_stylebox(kAgentPanel, kAgentBorder, 0, 6, 0);
	sidebar_style->set_border_width(SIDE_BOTTOM, 1);
	sidebar_style->set_border_color(kAgentBorder);
	chat_sidebar_panel->add_theme_style_override("panel", sidebar_style);
	chat_shell->add_child(chat_sidebar_panel);
	// G199: history is a drawer, not a permanent strip. Keep the node contract
	// and all session controls; the ☰ button reveals it on demand.
	chat_sidebar_panel->set_visible(false);

	VBoxContainer *chat_sidebar = memnew(VBoxContainer);
	chat_sidebar->set_name("ChatSidebarBox");
	chat_sidebar->add_theme_constant_override("separation", 4);
	chat_sidebar_panel->add_child(chat_sidebar);

	HBoxContainer *chat_session_row = memnew(HBoxContainer);
	chat_session_row->set_name("ChatSessionTools");
	chat_session_row->add_theme_constant_override("separation", 4);
	chat_sidebar->add_child(chat_session_row);

	Label *sidebar_title = memnew(Label);
	sidebar_title->set_name("ChatSessionStripTitle");
	sidebar_title->set_text(TTR("Session History"));
	sidebar_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	sidebar_title->add_theme_font_size_override("font_size", 11);
	sidebar_title->add_theme_color_override("font_color", kAgentText);
	chat_session_row->add_child(sidebar_title);

	Button *history_new = memnew(Button);
	history_new->set_name("ChatHistoryNew");
	history_new->set_text(String::utf8("＋"));
	history_new->set_flat(true);
	history_new->set_focus_mode(Control::FOCUS_ALL);
	history_new->set_tooltip_text(TTR("New Chat"));
	history_new->add_theme_font_size_override("font_size", 12);
	history_new->connect("pressed", callable_mp(this, &AgentDock::_reset_chat));
	chat_session_row->add_child(history_new);

	chat_select = memnew(OptionButton);
	chat_select->set_name("ChatSelect");
	chat_select->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_select->set_fit_to_longest_item(false);
	chat_select->set_clip_text(true);
	chat_select->set_tooltip_text(String::utf8("切换历史会话；其他会话可在后台继续运行，当前会话忙碌时仍可切换"));
	chat_select->add_item(TTR("New Chat"));
	chat_select->connect("item_selected", callable_mp(this, &AgentDock::_select_chat));
	chat_session_row->add_child(chat_select);
	// The dropdown remains the data + signal bridge for existing flows, but the
	// drawer shows a real vertical list of conversations.
	chat_select->set_visible(false);

	chat_search = memnew(LineEdit);
	chat_search->set_name("ChatSearch");
	chat_search->set_placeholder(TTR("Search..."));
	chat_search->set_custom_minimum_size(Size2(92, 0));
	chat_search->set_tooltip_text(TTR("Filter sessions by title; the current session is always kept"));
	chat_search->connect("text_changed", callable_mp(this, &AgentDock::_on_chat_search_changed));
	chat_session_row->add_child(chat_search);

	chat_rename = memnew(Button);
	chat_rename->set_name("ChatRename");
	chat_rename->set_text(TTR("Rename"));
	chat_rename->set_focus_mode(Control::FOCUS_ALL);
	chat_rename->set_tooltip_text(TTR("Rename the current session"));
	chat_rename->connect("pressed", callable_mp(this, &AgentDock::_open_rename_chat));
	chat_session_row->add_child(chat_rename);

	chat_delete = memnew(Button);
	chat_delete->set_name("ChatDelete");
	chat_delete->set_text(TTR("Delete"));
	chat_delete->set_focus_mode(Control::FOCUS_ALL);
	chat_delete->set_tooltip_text(TTR("Delete the current session; at least one session must remain"));
	chat_delete->connect("pressed", callable_mp(this, &AgentDock::_open_delete_chat));
	chat_session_row->add_child(chat_delete);

	Button *history_close = memnew(Button);
	history_close->set_name("ChatHistoryClose");
	history_close->set_text(String::utf8("×"));
	history_close->set_flat(true);
	history_close->set_focus_mode(Control::FOCUS_ALL);
	history_close->set_tooltip_text(String::utf8("关闭会话历史"));
	history_close->add_theme_font_size_override("font_size", 12);
	history_close->connect("pressed", callable_mp(this, &AgentDock::_close_chat_history));
	chat_session_row->add_child(history_close);

	HBoxContainer *history_actions_row = memnew(HBoxContainer);
	history_actions_row->set_name("ChatHistoryActions");
	history_actions_row->add_theme_constant_override("separation", 4);
	chat_sidebar->add_child(history_actions_row);
	chat_search->reparent(history_actions_row);
	chat_search->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_search->set_custom_minimum_size(Size2(0, 0));
	chat_rename->reparent(history_actions_row);
	chat_delete->reparent(history_actions_row);

	HBoxContainer *role_row = memnew(HBoxContainer);
	role_row->set_name("ChatRoleRow");
	role_row->add_theme_constant_override("separation", 4);
	chat_sidebar->add_child(role_row);

	Label *role_label = memnew(Label);
	role_label->set_text(String::utf8("角色"));
	role_label->add_theme_font_size_override("font_size", 10);
	role_label->add_theme_color_override("font_color", kAgentMuted);
	role_row->add_child(role_label);

	role_select = memnew(OptionButton);
	role_select->set_name("ChatRoleSelect");
	role_select->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	role_select->set_fit_to_longest_item(false);
	role_select->set_clip_text(true);
	role_select->set_tooltip_text(String::utf8("项目团队策略分配给当前会话的角色；只影响工具可见性与执行许可"));
	role_select->connect("item_selected", callable_mp(this, &AgentDock::_select_role));
	role_row->add_child(role_select);

	roles_menu = memnew(MenuButton);
	roles_menu->set_name("ChatRolesMenu");
	roles_menu->set_text(String::utf8("多角色"));
	roles_menu->set_tooltip_text(String::utf8("为当前会话勾选多个项目角色；工具允许取并集，任一角色拒绝即拒绝"));
	roles_menu->get_popup()->set_hide_on_checkable_item_selection(false);
	roles_menu->get_popup()->connect("index_pressed", callable_mp(this, &AgentDock::_toggle_role));
	role_row->add_child(roles_menu);

	role_status = memnew(Label);
	role_status->set_name("ChatRoleStatus");
	role_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	role_status->add_theme_font_size_override("font_size", 9);
	role_status->add_theme_color_override("font_color", kAgentMuted);
	// The dropdown already names the active role; keep the node for probes and
	// tooltips but do not spend a whole line of the narrow dock on it.
	role_status->set_visible(false);
	chat_sidebar->add_child(role_status);

	history_scroll = memnew(ScrollContainer);
	history_scroll->set_name("ChatHistoryScroll");
	history_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	history_scroll->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_sidebar->add_child(history_scroll);

	history_list = memnew(VBoxContainer);
	history_list->set_name("ChatHistoryList");
	history_list->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	history_list->add_theme_constant_override("separation", 2);
	history_scroll->add_child(history_list);
	// Title, then search/actions, then the scrolling list; role picker at bottom.
	chat_sidebar->move_child(history_actions_row, 1);
	chat_sidebar->move_child(role_row, chat_sidebar->get_child_count() - 1);

	HBoxContainer *history_footer = memnew(HBoxContainer);
	history_footer->set_name("ChatHistoryFooter");
	history_footer->add_theme_constant_override("separation", 4);
	chat_sidebar->add_child(history_footer);

	history_clear_done = memnew(Button);
	history_clear_done->set_name("ChatHistoryClearDone");
	history_clear_done->set_text(String::utf8("清空已结束"));
	history_clear_done->set_flat(true);
	history_clear_done->set_focus_mode(Control::FOCUS_ALL);
	history_clear_done->set_tooltip_text(String::utf8("删除所有不在运行且非当前的会话；需确认"));
	history_clear_done->add_theme_font_size_override("font_size", 9);
	history_clear_done->connect("pressed", callable_mp(this, &AgentDock::_open_clear_finished_chats));
	history_footer->add_child(history_clear_done);
	chat_sidebar->move_child(history_footer, chat_sidebar->get_child_count() - 1);

	VBoxContainer *chat_main = memnew(VBoxContainer);
	chat_main->set_name("ChatMain");
	chat_main->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_main->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_main->add_theme_constant_override("separation", 6);
	chat_shell->add_child(chat_main);

	HBoxContainer *chat_header = memnew(HBoxContainer);
	chat_header->set_name("ChatHeader");
	chat_header->add_theme_constant_override("separation", 5);
	chat_main->add_child(chat_header);

	PanelContainer *phase_panel = memnew(PanelContainer);
	phase_panel->set_name("ChatPhaseBadge");
	Ref<StyleBoxFlat> phase_style = _agent_stylebox(Color(0.10f, 0.16f, 0.24f), Color(0.24f, 0.40f, 0.62f), 4, 4, 1);
	phase_panel->add_theme_style_override("panel", phase_style);
	chat_header->add_child(phase_panel);

	chat_phase = memnew(Label);
	chat_phase->set_name("ChatPhase");
	chat_phase->set_text(String::utf8("空闲"));
	chat_phase->add_theme_font_size_override("font_size", 10);
	chat_phase->add_theme_color_override("font_color", kAgentAccent);
	phase_panel->add_child(chat_phase);

	work_mode_badge = memnew(Label);
	work_mode_badge->set_name("WorkModeBadge");
	work_mode_badge->set_text(String::utf8("项目策略"));
	work_mode_badge->add_theme_font_size_override("font_size", 9);
	work_mode_badge->add_theme_color_override("font_color", kAgentMuted);
	work_mode_badge->set_tooltip_text(String::utf8("当前工作模式：决定团队角色、职责与工作提示；权限档位单独控制工具范围"));
	chat_header->add_child(work_mode_badge);

	Control *header_spacer = memnew(Control);
	header_spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_header->add_child(header_spacer);

	context_toggle = memnew(Button);
	context_toggle->set_name("ContextToggle");
	context_toggle->set_text(String::utf8("上下文"));
	context_toggle->set_focus_mode(Control::FOCUS_ALL);
	context_toggle->set_tooltip_text(String::utf8("查看本轮请求的词元预算、裁剪和工程快照"));
	context_toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_context));
	chat_header->add_child(context_toggle);

	chat_raw_toggle = memnew(Button);
	chat_raw_toggle->set_name("ChatRawToggle");
	chat_raw_toggle->set_text(String::utf8("原文"));
	chat_raw_toggle->set_focus_mode(Control::FOCUS_ALL);
	chat_raw_toggle->set_tooltip_text(String::utf8("在卡片视图和原始逐字记录之间切换"));
	chat_raw_toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_chat_raw));
	chat_header->add_child(chat_raw_toggle);
	// G199: phase, work mode, context and raw-log toggles are secondary
	// controls. They live in the ⋯ menu; the session header owns the top line.
	chat_header->set_visible(false);

	// Engine context beats prompt presets: show what the editor is actually
	// looking at, and let the developer pull it into the next request in one
	// click. One compact row, not a two-line form: scene, selection and script
	// are the three pieces a gameplay programmer checks before asking.
	game_context_bar = memnew(PanelContainer);
	game_context_bar->set_name("GameContextBar");
	game_context_bar->set_custom_minimum_size(Size2(0, 32));
	Ref<StyleBoxFlat> game_context_style = _agent_stylebox(kAgentBg, kAgentBorder, 0, 4, 0);
	game_context_style->set_border_width(SIDE_BOTTOM, 1);
	game_context_bar->add_theme_style_override("panel", game_context_style);
	chat_main->add_child(game_context_bar);

	HBoxContainer *game_context_row = memnew(HBoxContainer);
	game_context_row->set_name("GameContextRow");
	game_context_row->add_theme_constant_override("separation", 4);
	game_context_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	game_context_bar->add_child(game_context_row);

	PanelContainer *scene_chip = _make_context_chip(
			String::utf8("场景"), "GameContextSceneChip", "GameContextScene", game_context_scene,
			"PackedScene", kAgentAccent);
	scene_chip->set_tooltip_text(String::utf8("当前编辑场景"));
	game_context_row->add_child(scene_chip);

	PanelContainer *selection_chip = _make_context_chip(
			String::utf8("选中"), "GameContextSelectionChip", "GameContextSelection", game_context_selection,
			"Node3D", kAgentGreen);
	selection_chip->set_tooltip_text(String::utf8("场景树当前选中的节点"));
	game_context_row->add_child(selection_chip);

	PanelContainer *script_chip = _make_context_chip(
			String::utf8("脚本"), "GameContextScriptChip", "GameContextScript", game_context_script,
			"Script", kAgentPurple);
	script_chip->set_tooltip_text(String::utf8("脚本编辑器当前打开的文件"));
	game_context_row->add_child(script_chip);

	Button *context_add = memnew(Button);
	context_add->set_name("GameContextAdd");
	context_add->set_text(String::utf8("+"));
	context_add->set_flat(true);
	context_add->set_focus_mode(Control::FOCUS_ALL);
	context_add->set_custom_minimum_size(Size2(24, 24));
	context_add->set_tooltip_text(String::utf8("把当前场景、选中节点和脚本带入输入框"));
	context_add->connect("pressed", callable_mp(this, &AgentDock::_attach_game_context));
	game_context_row->add_child(context_add);

	game_context_refresh = memnew(Button);
	game_context_refresh->set_name("GameContextRefresh");
	game_context_refresh->set_button_icon(_editor_icon("Reload"));
	game_context_refresh->set_flat(true);
	game_context_refresh->set_focus_mode(Control::FOCUS_ALL);
	game_context_refresh->set_custom_minimum_size(Size2(24, 24));
	game_context_refresh->set_tooltip_text(String::utf8("重新读取当前场景、选中节点和打开的脚本"));
	game_context_refresh->connect("pressed", callable_mp(this, &AgentDock::_refresh_game_context));
	game_context_row->add_child(game_context_refresh);

	// Kept as a hidden backing label for the full context block copied into the
	// composer; the chip values above are the only visible part.
	game_context_detail = memnew(Label);
	game_context_detail->set_name("GameContextDetail");
	game_context_detail->set_text(String::utf8("选中 — · 脚本 —"));
	game_context_detail->set_visible(false);
	game_context_bar->add_child(game_context_detail);

	game_context_attach = memnew(Button);
	game_context_attach->set_name("GameContextAttach");
	game_context_attach->set_text(String::utf8("@ 上下文"));
	game_context_attach->set_button_icon(_editor_icon("Forward"));
	game_context_attach->set_custom_minimum_size(Size2(54, 0));
	game_context_attach->add_theme_font_size_override("font_size", 9);
	game_context_attach->set_tooltip_text(String::utf8("把当前场景、选中节点和脚本附加到输入框"));
	game_context_attach->connect("pressed", callable_mp(this, &AgentDock::_attach_game_context));
	chat_main->add_child(game_context_attach);

	// The execution stage is deliberately outside ChatBodyScroll: it is the
	// "边聊边看" surface, so it must stay visible while the conversation
	// scrolls underneath it. It hides itself when the chat has no activity.
	_build_execution_stage(chat_main);
	_build_execution_theater();

	// The thread and its status strips scroll as one page; the composer stays
	// pinned to the bottom. This keeps the primary input visible at any dock
	// height and avoids a second nested scroll area around the cards.
	chat_body_scroll = memnew(ScrollContainer);
	chat_body_scroll->set_name("ChatBodyScroll");
	chat_body_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_body_scroll->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_body_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	chat_main->add_child(chat_body_scroll);

	VBoxContainer *chat_body = memnew(VBoxContainer);
	chat_body->set_name("ChatBody");
	chat_body->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_body->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_body->add_theme_constant_override("separation", 6);
	chat_body_scroll->add_child(chat_body);

	context_panel = memnew(VBoxContainer);
	context_panel->set_name("ContextPanel");
	context_panel->add_theme_constant_override("separation", 2);
	context_panel->set_visible(false);
	chat_body->add_child(context_panel);

	context_status = memnew(Label);
	context_status->set_name("ContextStatus");
	context_status->set_text(String::utf8("上下文尚未构建。"));
	context_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	context_status->add_theme_font_size_override("font_size", 11);
	context_status->add_theme_color_override("font_color", Color(0.7f, 0.85f, 1.0f));
	context_panel->add_child(context_status);

	context_view = memnew(RichTextLabel);
	context_view->set_name("ContextLog");
	context_view->set_custom_minimum_size(Size2(0, 120));
	context_view->set_selection_enabled(true);
	context_view->set_fit_content(true);
	context_view->set_scroll_active(false);
	context_view->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	context_panel->add_child(context_view);

	chat_empty = memnew(VBoxContainer);
	chat_empty->set_name("ChatEmpty");
	chat_empty->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_empty->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_empty->set_alignment(BoxContainer::ALIGNMENT_CENTER);
	chat_empty->add_theme_constant_override("separation", 6);
	chat_body->add_child(chat_empty);

	// The mockup gives the first screen a focal point instead of another gray
	// paragraph. A rounded badge carries the product color; the four prompt
	// cards below each get their own semantic accent so the panel reads as a
	// cockpit rather than a settings list.
	PanelContainer *empty_badge = memnew(PanelContainer);
	empty_badge->set_name("ChatEmptyBadge");
	empty_badge->set_custom_minimum_size(Size2(46, 46));
	empty_badge->set_h_size_flags(Control::SIZE_SHRINK_CENTER);
	Ref<StyleBoxFlat> empty_badge_style = _agent_stylebox(
			Color(0.10f, 0.20f, 0.34f), Color(0.28f, 0.52f, 0.82f), 23, 0, 1);
	empty_badge->add_theme_style_override("panel", empty_badge_style);
	chat_empty->add_child(empty_badge);

	Label *empty_badge_text = memnew(Label);
	empty_badge_text->set_text("AI");
	empty_badge_text->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	empty_badge_text->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	empty_badge_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	empty_badge_text->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	empty_badge_text->add_theme_font_size_override("font_size", 15);
	empty_badge_text->add_theme_color_override("font_color", Color(0.74f, 0.88f, 1.0f));
	empty_badge->add_child(empty_badge_text);

	Label *empty_title = memnew(Label);
	empty_title->set_text(String::utf8("从当前工程开始"));
	empty_title->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	empty_title->add_theme_font_size_override("font_size", 18);
	empty_title->add_theme_color_override("font_color", kAgentText);
	chat_empty->add_child(empty_title);

	Label *empty_hint = memnew(Label);
	empty_hint->set_text(String::utf8("我会读场景、改脚本、跑游戏，并把改动和验证留成卡片。"));
	empty_hint->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	empty_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	empty_hint->add_theme_font_size_override("font_size", 11);
	empty_hint->add_theme_color_override("font_color", Color(0.68f, 0.74f, 0.82f));
	chat_empty->add_child(empty_hint);

	Label *empty_examples = memnew(Label);
	empty_examples->set_text(String::utf8("就绪 · 先选一个动作，或直接描述你要做的玩法。"));
	empty_examples->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	empty_examples->add_theme_font_size_override("font_size", 10);
	empty_examples->add_theme_color_override("font_color", Color(0.48f, 0.78f, 0.56f));
	chat_empty->add_child(empty_examples);

	GridContainer *empty_grid = memnew(GridContainer);
	empty_grid->set_name("ChatEmptyGrid");
	empty_grid->set_columns(2);
	empty_grid->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	empty_grid->add_theme_constant_override("h_separation", 6);
	empty_grid->add_theme_constant_override("v_separation", 6);
	chat_empty->add_child(empty_grid);

	const char *chip_titles[] = { "场景怎么了", "脚本报错", "加个玩法", "跑起来看" };
	const char *chip_hints[] = { "节点 / 信号 / 引用", "复现 / 定位 / 修复", "玩家 / 目标 / 胜负", "日志 / 帧率 / 截图" };
	const char *chip_icons[] = { "Node3D", "Script", "Play", "Camera3D" };
	const Color chip_accents[] = { kAgentAccent, kAgentAmber, kAgentGreen, kAgentPurple };
	for (int i = 0; i < 4; i++) {
		const Color accent = chip_accents[i];
		PanelContainer *chip = memnew(PanelContainer);
		chip->set_name("ChatEmptyChip" + itos(i));
		chip->set_custom_minimum_size(Size2(0, 46));
		chip->add_theme_style_override("panel",
				_agent_stylebox(_agent_tinted_surface(accent),
						_agent_tinted_border(accent), 5, 7, 1));
		chip->set_mouse_filter(Control::MOUSE_FILTER_STOP);
		chip->set_focus_mode(Control::FOCUS_ALL);
		chip->set_tooltip_text(String::utf8("填入一条带当前工程上下文的请求"));
		chip->connect("gui_input", callable_mp(this, &AgentDock::_on_chat_empty_chip_input).bind(i));
		chip->connect("mouse_entered", callable_mp(this, &AgentDock::_set_chat_empty_chip_hover).bind(chip, true, i));
		chip->connect("mouse_exited", callable_mp(this, &AgentDock::_set_chat_empty_chip_hover).bind(chip, false, i));
		empty_grid->add_child(chip);

		HBoxContainer *chip_row = memnew(HBoxContainer);
		chip_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		chip_row->add_theme_constant_override("separation", 7);
		chip_row->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		chip->add_child(chip_row);

		ColorRect *stripe = memnew(ColorRect);
		stripe->set_custom_minimum_size(Size2(3, 0));
		stripe->set_color(accent);
		stripe->set_v_size_flags(Control::SIZE_EXPAND_FILL);
		stripe->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		chip_row->add_child(stripe);

		Ref<Texture2D> chip_icon = _editor_icon(String::utf8(chip_icons[i]));
		if (chip_icon.is_valid()) {
			TextureRect *icon_rect = memnew(TextureRect);
			icon_rect->set_texture(chip_icon);
			icon_rect->set_custom_minimum_size(Size2(16, 16));
			icon_rect->set_stretch_mode(TextureRect::STRETCH_KEEP_ASPECT_CENTERED);
			icon_rect->set_modulate(accent);
			icon_rect->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
			icon_rect->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			chip_row->add_child(icon_rect);
		}

		VBoxContainer *chip_box = memnew(VBoxContainer);
		chip_box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		chip_box->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		chip_box->add_theme_constant_override("separation", 0);
		chip_box->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		chip_row->add_child(chip_box);

		Label *chip_title = memnew(Label);
		chip_title->set_text(String::utf8(chip_titles[i]));
		chip_title->add_theme_font_size_override("font_size", 11);
		chip_title->add_theme_color_override("font_color", kAgentText);
		chip_title->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		chip_box->add_child(chip_title);

		Label *chip_hint = memnew(Label);
		chip_hint->set_text(String::utf8(chip_hints[i]));
		chip_hint->add_theme_font_size_override("font_size", 9);
		chip_hint->add_theme_color_override("font_color", Color(0.62f, 0.68f, 0.76f));
		chip_hint->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		chip_box->add_child(chip_hint);
	}

	chat_cards_margin = memnew(MarginContainer);
	chat_cards_margin->set_name("ChatCardsMargin");
	chat_cards_margin->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_cards_margin->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_cards_margin->add_theme_constant_override("margin_left", 14);
	chat_cards_margin->add_theme_constant_override("margin_right", 14);
	chat_cards_margin->add_theme_constant_override("margin_top", 8);
	chat_cards_margin->add_theme_constant_override("margin_bottom", 0);
	chat_cards_margin->set_visible(false);
	chat_body->add_child(chat_cards_margin);

	chat_cards = memnew(VBoxContainer);
	chat_cards->set_name("ChatCards");
	chat_cards->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_cards->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_cards->add_theme_constant_override("separation", 6);
	chat_cards_margin->add_child(chat_cards);

	// G220: an approval is part of the conversation, not a pinned form below it.
	// Keep the legacy ApprovalCard node for compatibility, but render this card
	// in the transcript flow with outcome language and a human-readable summary.
	flow_approval_card = memnew(PanelContainer);
	flow_approval_card->set_name("ChatApprovalCard");
	Ref<StyleBoxFlat> flow_approval_style = _agent_stylebox(
			Color(0.24f, 0.19f, 0.10f), Color(0.65f, 0.48f, 0.20f), 8, 10, 1);
	flow_approval_style->set_border_width(SIDE_LEFT, 3);
	flow_approval_card->add_theme_style_override("panel", flow_approval_style);
	flow_approval_card->set_v_size_flags(Control::SIZE_SHRINK_BEGIN);
	flow_approval_card->set_visible(false);
	chat_cards_margin->add_child(flow_approval_card);

	VBoxContainer *flow_approval_box = memnew(VBoxContainer);
	flow_approval_box->set_name("ChatApprovalBox");
	flow_approval_box->add_theme_constant_override("separation", 5);
	flow_approval_card->add_child(flow_approval_box);

	HBoxContainer *flow_approval_head = memnew(HBoxContainer);
	flow_approval_head->add_theme_constant_override("separation", 6);
	flow_approval_box->add_child(flow_approval_head);

	flow_approval_title = memnew(Label);
	flow_approval_title->set_name("ChatApprovalTitle");
	flow_approval_title->set_text(String::utf8("等待你的批准"));
	flow_approval_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	flow_approval_title->add_theme_font_size_override("font_size", 12);
	flow_approval_title->add_theme_color_override("font_color", Color(1.0f, 0.84f, 0.45f));
	flow_approval_head->add_child(flow_approval_title);

	flow_approval_meta = memnew(Label);
	flow_approval_meta->set_name("ChatApprovalMeta");
	flow_approval_meta->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	flow_approval_meta->add_theme_font_size_override("font_size", 9);
	flow_approval_meta->add_theme_color_override("font_color", Color(0.86f, 0.76f, 0.55f));
	flow_approval_box->add_child(flow_approval_meta);

	Label *flow_detail_label = memnew(Label);
	flow_detail_label->set_name("ChatApprovalDetail");
	flow_detail_label->set_text(String::utf8("批准后执行；写入型工具会直接写入项目文件。"));
	flow_detail_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	flow_detail_label->add_theme_font_size_override("font_size", 10);
	flow_detail_label->add_theme_color_override("font_color", kAgentMuted);
	flow_approval_box->add_child(flow_detail_label);
	this->flow_approval_detail = flow_detail_label;

	HBoxContainer *flow_approval_buttons = memnew(HBoxContainer);
	flow_approval_buttons->set_name("ChatApprovalButtons");
	flow_approval_buttons->add_theme_constant_override("separation", 5);
	flow_approval_box->add_child(flow_approval_buttons);

	flow_approval_allow = memnew(Button);
	flow_approval_allow->set_name("ChatApprovalAllow");
	flow_approval_allow->set_text(String::utf8("允许一次"));
	flow_approval_allow->set_focus_mode(Control::FOCUS_ALL);
	flow_approval_allow->add_theme_color_override("font_color", kAgentGreen);
	flow_approval_allow->add_theme_style_override("normal",
			_agent_stylebox(Color(0.10f, 0.17f, 0.12f), Color(0.30f, 0.62f, 0.38f), 4, 7, 1));
	flow_approval_allow->add_theme_style_override("hover",
			_agent_stylebox(Color(0.14f, 0.26f, 0.17f), kAgentGreen, 4, 7, 1));
	flow_approval_allow->connect("pressed", callable_mp(this, &AgentDock::_approve_chat));
	flow_approval_buttons->add_child(flow_approval_allow);

	flow_approval_allow_always = memnew(Button);
	flow_approval_allow_always->set_name("ChatApprovalAllowAlways");
	flow_approval_allow_always->set_text(String::utf8("总是允许"));
	flow_approval_allow_always->set_focus_mode(Control::FOCUS_ALL);
	flow_approval_allow_always->add_theme_color_override("font_color", kAgentGreen);
	flow_approval_allow_always->add_theme_style_override("normal",
			_agent_stylebox(Color(0.10f, 0.17f, 0.12f), Color(0.30f, 0.62f, 0.38f), 4, 7, 1));
	flow_approval_allow_always->add_theme_style_override("hover",
			_agent_stylebox(Color(0.14f, 0.26f, 0.17f), kAgentGreen, 4, 7, 1));
	flow_approval_allow_always->set_tooltip_text(String::utf8("当前会话记住此工具，后续调用不再弹批准"));
	flow_approval_allow_always->connect("pressed", callable_mp(this, &AgentDock::_approve_chat_always));
	flow_approval_buttons->add_child(flow_approval_allow_always);

	flow_approval_reject = memnew(Button);
	flow_approval_reject->set_name("ChatApprovalReject");
	flow_approval_reject->set_text(String::utf8("拒绝"));
	flow_approval_reject->set_focus_mode(Control::FOCUS_ALL);
	flow_approval_reject->add_theme_color_override("font_color", kAgentRed);
	flow_approval_reject->add_theme_style_override("normal",
			_agent_stylebox(Color(0.17f, 0.10f, 0.10f), Color(0.62f, 0.28f, 0.28f), 4, 7, 1));
	flow_approval_reject->add_theme_style_override("hover",
			_agent_stylebox(Color(0.26f, 0.13f, 0.13f), kAgentRed, 4, 7, 1));
	flow_approval_reject->connect("pressed", callable_mp(this, &AgentDock::_reject_chat));
	flow_approval_buttons->add_child(flow_approval_reject);

	chat_view = memnew(RichTextLabel);
	chat_view->set_name("ChatLog");
	chat_view->set_selection_enabled(true);
	chat_view->set_fit_content(true);
	chat_view->set_scroll_active(false);
	chat_view->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	chat_view->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_view->set_visible(false);
	chat_body->add_child(chat_view);

	chat_status = memnew(Label);
	chat_status->set_name("ChatStatus");
	chat_status->set_text(String::utf8("未配置模型。点“设置”填写接口地址、模型名和接口密钥。"));
	chat_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	chat_status->add_theme_font_size_override("font_size", 11);
	chat_status->add_theme_color_override("font_color", kAgentMuted);
	chat_body->add_child(chat_status);

	PanelContainer *approval_card_panel = memnew(PanelContainer);
	approval_card_panel->set_name("ApprovalCard");
	Ref<StyleBoxFlat> approval_style = _agent_stylebox(
			Color(0.22f, 0.17f, 0.09f), Color(0.58f, 0.42f, 0.18f), 6, 8, 1);
	approval_card_panel->add_theme_style_override("panel", approval_style);
	approval_card_panel->set_visible(false);
	chat_main->add_child(approval_card_panel);
	approval_card = approval_card_panel;

	HBoxContainer *approval_box = memnew(HBoxContainer);
	approval_box->set_name("ApprovalRow");
	approval_box->add_theme_constant_override("separation", 4);
	approval_card_panel->add_child(approval_box);
	approval_row = approval_box;

	approval_label = memnew(Label);
	approval_label->set_name("ApprovalText");
	approval_label->set_text(String::utf8("等待批准"));
	approval_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	approval_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	approval_label->add_theme_font_size_override("font_size", 11);
	approval_label->set_modulate(Color(1, 0.85f, 0.4f));
	approval_row->add_child(approval_label);

	approval_approve = memnew(Button);
	approval_approve->set_name("ApprovalAllow");
	approval_approve->set_text(String::utf8("允许"));
	approval_approve->set_focus_mode(Control::FOCUS_ALL);
	approval_approve->connect("pressed", callable_mp(this, &AgentDock::_approve_chat));
	approval_row->add_child(approval_approve);

	approval_reject = memnew(Button);
	approval_reject->set_name("ApprovalReject");
	approval_reject->set_text(String::utf8("拒绝"));
	approval_reject->set_focus_mode(Control::FOCUS_ALL);
	approval_reject->connect("pressed", callable_mp(this, &AgentDock::_reject_chat));
	approval_row->add_child(approval_reject);

	approval_allow_always = memnew(Button);
	approval_allow_always->set_name("ApprovalAllowAlways");
	approval_allow_always->set_text(String::utf8("总是允许"));
	approval_allow_always->set_focus_mode(Control::FOCUS_ALL);
	approval_allow_always->set_tooltip_text(String::utf8("当前会话记住此工具，后续调用不再弹批准"));
	approval_allow_always->connect("pressed", callable_mp(this, &AgentDock::_approve_chat_always));
	approval_row->add_child(approval_allow_always);

	approval_reject_always = memnew(Button);
	approval_reject_always->set_name("ApprovalRejectAlways");
	approval_reject_always->set_text(String::utf8("总是拒绝"));
	approval_reject_always->set_focus_mode(Control::FOCUS_ALL);
	approval_reject_always->set_tooltip_text(String::utf8("当前会话记住此工具，后续调用直接拒绝"));
	approval_reject_always->connect("pressed", callable_mp(this, &AgentDock::_reject_chat_always));
	approval_row->add_child(approval_reject_always);

	approval_preferences = memnew(Label);
	approval_preferences->set_name("ApprovalPreferences");
	approval_preferences->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	approval_preferences->add_theme_font_size_override("font_size", 10);
	approval_preferences->add_theme_color_override("font_color", Color(0.65f, 0.75f, 0.85f));

	preference_panel = memnew(VBoxContainer);
	preference_panel->set_name("PreferencePanel");
	preference_panel->add_theme_constant_override("separation", 2);
	preference_panel->set_visible(true);

	preference_list = memnew(ItemList);
	preference_list->set_name("PreferenceList");
	preference_list->set_custom_minimum_size(Size2(0, 56));
	preference_list->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	preference_panel->add_child(preference_list);

	HBoxContainer *preference_actions = memnew(HBoxContainer);
	preference_actions->set_name("PreferenceActions");
	preference_actions->add_theme_constant_override("separation", 4);
	preference_panel->add_child(preference_actions);

	preference_remove = memnew(Button);
	preference_remove->set_name("PreferenceRemove");
	preference_remove->set_text(String::utf8("移除选中"));
	preference_remove->set_focus_mode(Control::FOCUS_ALL);
	preference_remove->set_tooltip_text(String::utf8("删除当前会话中该工具的允许/拒绝偏好"));
	preference_remove->connect("pressed", callable_mp(this, &AgentDock::_remove_preference));
	preference_actions->add_child(preference_remove);

	preference_clear = memnew(Button);
	preference_clear->set_name("PreferenceClear");
	preference_clear->set_text(String::utf8("清空偏好"));
	preference_clear->set_focus_mode(Control::FOCUS_ALL);
	preference_clear->set_tooltip_text(String::utf8("清空当前会话的所有工具偏好"));
	preference_clear->connect("pressed", callable_mp(this, &AgentDock::_clear_preferences));
	preference_actions->add_child(preference_clear);

	// Approval preferences are a settings surface, not a permanent transcript
	// row. Keep the controls in a popup opened from the header ⋯ menu.
	preference_popup = memnew(PopupPanel);
	preference_popup->set_name("PreferencePopup");
	// A fixed 400x260 settings popup: without this, the first popup_centered()
	// clamps to the hidden body's full-height cached minimum (820px).
	preference_popup->set_wrap_controls(false);
	chat_body->add_child(preference_popup);

	VBoxContainer *preference_popup_body = memnew(VBoxContainer);
	preference_popup_body->set_name("PreferencePopupBody");
	preference_popup_body->set_custom_minimum_size(Size2(360, 40));
	preference_popup_body->add_theme_constant_override("separation", 6);
	preference_popup->add_child(preference_popup_body);

	Label *preference_title = memnew(Label);
	preference_title->set_text(String::utf8("审批偏好"));
	preference_title->add_theme_font_size_override("font_size", 13);
	preference_title->add_theme_color_override("font_color", kAgentText);
	preference_popup_body->add_child(preference_title);

	Label *preference_hint = memnew(Label);
	preference_hint->set_text(String::utf8("当前会话记住的工具级允许 / 拒绝，不改变权限档位。"));
	preference_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	preference_hint->add_theme_font_size_override("font_size", 9);
	preference_hint->add_theme_color_override("font_color", kAgentMuted);
	preference_popup_body->add_child(preference_hint);

	preference_popup_body->add_child(approval_preferences);
	preference_popup_body->add_child(preference_panel);

	approval_batch_row = memnew(HBoxContainer);
	approval_batch_row->set_name("ApprovalBatchRow");
	approval_batch_row->add_theme_constant_override("separation", 4);
	approval_batch_row->set_visible(false);
	chat_main->add_child(approval_batch_row);

	approval_batch_label = memnew(Label);
	approval_batch_label->set_name("ApprovalBatchText");
	approval_batch_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	approval_batch_label->add_theme_font_size_override("font_size", 10);
	approval_batch_label->set_modulate(Color(1, 0.75f, 0.35f));
	approval_batch_row->add_child(approval_batch_label);

	approval_allow_all = memnew(Button);
	approval_allow_all->set_name("ApprovalAllowAll");
	approval_allow_all->set_text(String::utf8("全部允许"));
	approval_allow_all->set_focus_mode(Control::FOCUS_ALL);
	approval_allow_all->set_tooltip_text(String::utf8("批准所有会话当前等待中的工具调用"));
	approval_allow_all->connect("pressed", callable_mp(this, &AgentDock::_approve_all_chats));
	approval_batch_row->add_child(approval_allow_all);

	approval_reject_all = memnew(Button);
	approval_reject_all->set_name("ApprovalRejectAll");
	approval_reject_all->set_text(String::utf8("全部拒绝"));
	approval_reject_all->set_focus_mode(Control::FOCUS_ALL);
	approval_reject_all->set_tooltip_text(String::utf8("拒绝所有会话当前等待中的工具调用"));
	approval_reject_all->connect("pressed", callable_mp(this, &AgentDock::_reject_all_chats));
	approval_batch_row->add_child(approval_reject_all);

	approval_row->set_visible(false);

	HBoxContainer *chat_model_bar = memnew(HBoxContainer);
	chat_model_bar->set_name("ChatModelBar");
	chat_model_bar->add_theme_constant_override("separation", 4);
	chat_main->add_child(chat_model_bar);

	Label *chat_model_caption = memnew(Label);
	chat_model_caption->set_text(String::utf8("模型"));
	chat_model_caption->add_theme_font_size_override("font_size", 10);
	chat_model_caption->add_theme_color_override("font_color", kAgentMuted);
	chat_model_bar->add_child(chat_model_caption);

	chat_model_button = memnew(Button);
	chat_model_button->set_name("ChatModelButton");
	chat_model_button->set_text(String::utf8("模型：未配置"));
	chat_model_button->set_flat(true);
	chat_model_button->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_model_button->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_model_button->set_tooltip_text(String::utf8("为当前会话切换模型；新会话沿用最近一次选择"));
	chat_model_button->connect("pressed", callable_mp(this, &AgentDock::_open_chat_model_popup));
	chat_model_bar->add_child(chat_model_button);
	// G199: the model picker belongs in the composer toolbar, not on its own
	// row above the input. The row stays as a stable parent until the composer
	// exists, then the button is reparented and the row hidden.
	chat_model_bar->set_visible(false);

	chat_model_popup = memnew(PopupPanel);
	chat_model_popup->set_name("ChatModelPopup");
	chat_model_popup->set_wrap_controls(false);
	VBoxContainer *model_popup_box = memnew(VBoxContainer);
	model_popup_box->add_theme_constant_override("separation", 6);
	chat_model_popup->add_child(model_popup_box);

	Label *model_popup_title = memnew(Label);
	model_popup_title->set_text(String::utf8("切换当前会话模型"));
	model_popup_title->add_theme_font_size_override("font_size", 12);
	model_popup_box->add_child(model_popup_title);

	chat_model_status = memnew(Label);
	chat_model_status->set_name("ChatModelStatus");
	chat_model_status->set_text(String::utf8("从当前提供商的目录选择。"));
	chat_model_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	chat_model_status->add_theme_font_size_override("font_size", 10);
	chat_model_status->add_theme_color_override("font_color", kAgentMuted);
	model_popup_box->add_child(chat_model_status);

	chat_model_search = memnew(LineEdit);
	chat_model_search->set_name("ChatModelSearch");
	chat_model_search->set_placeholder(String::utf8("搜索模型…"));
	chat_model_search->set_clear_button_enabled(true);
	chat_model_search->connect("text_changed", callable_mp(this, &AgentDock::_on_chat_model_search_changed));
	model_popup_box->add_child(chat_model_search);

	chat_model_list = memnew(ItemList);
	chat_model_list->set_name("ChatModelList");
	chat_model_list->set_custom_minimum_size(Size2(320, 200));
	chat_model_list->set_select_mode(ItemList::SELECT_SINGLE);
	chat_model_list->set_allow_reselect(true);
	chat_model_list->connect("item_selected", callable_mp(this, &AgentDock::_on_chat_model_selected));
	model_popup_box->add_child(chat_model_list);

	chat_manage_models = memnew(Button);
	chat_manage_models->set_name("ChatManageModels");
	chat_manage_models->set_text(String::utf8("管理模型…"));
	chat_manage_models->set_tooltip_text(String::utf8("打开提供商设置，拉取模型目录或手动添加模型标识"));
	chat_manage_models->connect("pressed", callable_mp(this, &AgentDock::_open_models_from_chat));
	model_popup_box->add_child(chat_manage_models);
	chat_main->add_child(chat_model_popup);

	// G199 changes summary: files the model has actually written in this chat.
	// It points at the review view; it does not pretend to be a revertable
	// transaction, which is reserved for the explicit patch preview below.
	changes_bar = memnew(PanelContainer);
	changes_bar->set_name("ChatChangesBar");
	Ref<StyleBoxFlat> changes_style = _agent_stylebox(
			Color(0.09f, 0.13f, 0.18f), Color(0.22f, 0.38f, 0.56f), 4, 4, 1);
	changes_style->set_border_width(SIDE_TOP, 2);
	changes_bar->add_theme_style_override("panel", changes_style);
	changes_bar->set_custom_minimum_size(Size2(0, 32));
	changes_bar->set_visible(false);
	chat_main->add_child(changes_bar);

	HBoxContainer *changes_row = memnew(HBoxContainer);
	changes_row->set_name("ChatChangesRow");
	changes_row->add_theme_constant_override("separation", 6);
	changes_bar->add_child(changes_row);

	Label *changes_caption = memnew(Label);
	changes_caption->set_text(String::utf8("待审"));
	changes_caption->add_theme_font_size_override("font_size", 9);
	changes_caption->add_theme_color_override("font_color", kAgentAccent);
	changes_row->add_child(changes_caption);

	changes_label = memnew(Label);
	changes_label->set_name("ChatChangesLabel");
	changes_label->set_h_size_flags(Control::SIZE_SHRINK_BEGIN);
	changes_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	changes_label->add_theme_font_size_override("font_size", 9);
	changes_label->add_theme_color_override("font_color", kAgentText);
	changes_row->add_child(changes_label);

	changes_detail = memnew(Label);
	changes_detail->set_name("ChatChangesDetail");
	changes_detail->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	changes_detail->set_clip_text(true);
	changes_detail->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	changes_detail->add_theme_font_size_override("font_size", 9);
	changes_detail->add_theme_color_override("font_color", kAgentMuted);
	changes_row->add_child(changes_detail);

	changes_review = memnew(Button);
	changes_review->set_name("ChatChangesReview");
	changes_review->set_text(String::utf8("审阅"));
	changes_review->set_flat(true);
	changes_review->set_focus_mode(Control::FOCUS_ALL);
	changes_review->add_theme_font_size_override("font_size", 9);
	changes_review->add_theme_color_override("font_color", Color(0.58f, 0.78f, 1.0f));
	changes_review->set_tooltip_text(String::utf8("打开审阅页，查看本会话写入的文件"));
	changes_review->connect("pressed", callable_mp(this, &AgentDock::_select_workbench_tab).bind(7));
	changes_row->add_child(changes_review);

	changes_revert = memnew(Button);
	changes_revert->set_name("ChatChangesRevertAll");
	changes_revert->set_text(String::utf8("全部撤销"));
	changes_revert->set_flat(true);
	changes_revert->set_focus_mode(Control::FOCUS_ALL);
	changes_revert->add_theme_font_size_override("font_size", 9);
	changes_revert->add_theme_color_override("font_color", kAgentRed);
	changes_revert->set_tooltip_text(String::utf8("把本会话写入的文件恢复到写入前；写入后又改过的文件会跳过"));
	changes_revert->connect("pressed", callable_mp(this, &AgentDock::_revert_changes));
	changes_row->add_child(changes_revert);

	changes_keep = memnew(Button);
	changes_keep->set_name("ChatChangesKeepAll");
	changes_keep->set_text(String::utf8("全部保留"));
	changes_keep->set_flat(true);
	changes_keep->set_focus_mode(Control::FOCUS_ALL);
	changes_keep->add_theme_font_size_override("font_size", 9);
	changes_keep->add_theme_color_override("font_color", Color(0.56f, 0.84f, 0.60f));
	changes_keep->set_tooltip_text(String::utf8("确认本轮改动已经保留；之后仍可在审阅页查看"));
	changes_keep->connect("pressed", callable_mp(this, &AgentDock::_acknowledge_changes));
	changes_row->add_child(changes_keep);

	// G199 pending-changes bar. It is shown only when a diff preview is actually
	// waiting for a decision, so it is an action surface rather than decoration.
	pending_bar = memnew(PanelContainer);
	pending_bar->set_name("PendingChangesBar");
	Ref<StyleBoxFlat> pending_style = _agent_stylebox(
			Color(0.17f, 0.14f, 0.09f), Color(0.55f, 0.42f, 0.16f), 4, 4, 1);
	pending_style->set_border_width(SIDE_TOP, 2);
	pending_bar->add_theme_style_override("panel", pending_style);
	pending_bar->set_custom_minimum_size(Size2(0, 34));
	pending_bar->set_visible(false);
	chat_main->add_child(pending_bar);

	HBoxContainer *pending_row = memnew(HBoxContainer);
	pending_row->set_name("PendingChangesRow");
	pending_row->add_theme_constant_override("separation", 4);
	pending_bar->add_child(pending_row);

	Label *pending_caption = memnew(Label);
	pending_caption->set_text(String::utf8("待审"));
	pending_caption->add_theme_font_size_override("font_size", 9);
	pending_caption->add_theme_color_override("font_color", kAgentAmber);
	pending_row->add_child(pending_caption);

	pending_label = memnew(Label);
	pending_label->set_name("PendingChangesLabel");
	pending_label->set_text(String::utf8("1 个补丁待审"));
	pending_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	pending_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	pending_label->add_theme_font_size_override("font_size", 9);
	pending_label->add_theme_color_override("font_color", kAgentText);
	pending_row->add_child(pending_label);

	pending_revert = memnew(Button);
	pending_revert->set_name("PendingRevertAll");
	pending_revert->set_text(String::utf8("全部撤销"));
	pending_revert->set_flat(true);
	pending_revert->set_focus_mode(Control::FOCUS_ALL);
	pending_revert->add_theme_font_size_override("font_size", 9);
	pending_revert->add_theme_color_override("font_color", kAgentRed);
	pending_revert->set_tooltip_text(String::utf8("拒绝当前补丁，不写盘"));
	pending_revert->connect("pressed", callable_mp(this, &AgentDock::_reject_diff));
	pending_row->add_child(pending_revert);

	pending_keep = memnew(Button);
	pending_keep->set_name("PendingKeepAll");
	pending_keep->set_text(String::utf8("全部保留"));
	pending_keep->set_flat(true);
	pending_keep->set_focus_mode(Control::FOCUS_ALL);
	pending_keep->add_theme_font_size_override("font_size", 9);
	pending_keep->add_theme_color_override("font_color", Color(0.56f, 0.84f, 0.60f));
	pending_keep->set_tooltip_text(String::utf8("接受当前补丁并写盘"));
	pending_keep->connect("pressed", callable_mp(this, &AgentDock::_accept_diff));
	pending_row->add_child(pending_keep);

	// Team strip: the design's "several roles are working" line. It uses the
	// same roster data as the header badge but gets a full row so the running
	// and queued counts do not compete with the session title.
	chat_team_strip = memnew(PanelContainer);
	chat_team_strip->set_name("ChatTeamStrip");
	Ref<StyleBoxFlat> team_strip_style = _agent_stylebox(Color(0.16f, 0.13f, 0.25f), Color(0.42f, 0.34f, 0.62f), 5, 5, 1);
	team_strip_style->set_border_width(SIDE_TOP, 1);
	chat_team_strip->add_theme_style_override("panel", team_strip_style);
	chat_team_strip->set_custom_minimum_size(Size2(0, 32));
	chat_team_strip->set_visible(false);
	chat_main->add_child(chat_team_strip);

	HBoxContainer *team_strip_row = memnew(HBoxContainer);
	team_strip_row->set_name("ChatTeamStripRow");
	team_strip_row->add_theme_constant_override("separation", 6);
	chat_team_strip->add_child(team_strip_row);

	Label *team_strip_dot = memnew(Label);
	team_strip_dot->set_text(String::utf8("◆"));
	team_strip_dot->add_theme_font_size_override("font_size", 8);
	team_strip_dot->add_theme_color_override("font_color", Color(0.68f, 0.62f, 1.0f));
	team_strip_row->add_child(team_strip_dot);

	chat_team_strip_label = memnew(Label);
	chat_team_strip_label->set_name("ChatTeamStripLabel");
	chat_team_strip_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_team_strip_label->set_clip_text(true);
	chat_team_strip_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_team_strip_label->add_theme_font_size_override("font_size", 9);
	chat_team_strip_label->add_theme_color_override("font_color", Color(0.82f, 0.78f, 1.0f));
	team_strip_row->add_child(chat_team_strip_label);

	Button *team_strip_open = memnew(Button);
	team_strip_open->set_name("ChatTeamStripOpen");
	team_strip_open->set_text(String::utf8("工作台 ›"));
	team_strip_open->set_flat(true);
	team_strip_open->set_focus_mode(Control::FOCUS_ALL);
	team_strip_open->add_theme_font_size_override("font_size", 9);
	team_strip_open->add_theme_color_override("font_color", Color(0.72f, 0.66f, 1.0f));
	team_strip_open->connect("pressed", callable_mp(this, &AgentDock::_open_workbench));
	team_strip_row->add_child(team_strip_open);

	chat_composer = memnew(PanelContainer);
	chat_composer->set_name("ChatComposer");
	Ref<StyleBoxFlat> composer_style = _agent_stylebox(kAgentPanel, Color(0.20f, 0.30f, 0.44f), 6, 7, 1);
	composer_style->set_border_width(SIDE_TOP, 2);
	chat_composer->add_theme_style_override("panel", composer_style);
	chat_main->add_child(chat_composer);

	VBoxContainer *composer_box = memnew(VBoxContainer);
	composer_box->add_theme_constant_override("separation", 6);
	chat_composer->add_child(composer_box);

	composer_attachments = memnew(VBoxContainer);
	composer_attachments->set_name("ComposerAttachments");
	composer_attachments->add_theme_constant_override("separation", 4);
	composer_attachments->set_visible(false);
	composer_box->add_child(composer_attachments);

	HBoxContainer *chat_row = memnew(HBoxContainer);
	chat_row->add_theme_constant_override("separation", 6);
	composer_box->add_child(chat_row);

	AgentComposerInput *composer_input = memnew(AgentComposerInput);
	chat_input = composer_input;
	chat_input->set_name("ChatInput");
	chat_input->set_placeholder(String::utf8("描述要做的玩法，或把节点 / 文件 / 资源 / 参数拖进来…"));
	chat_input->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_input->set_custom_minimum_size(Size2(0, 46));
	chat_input->set_fit_content_height_enabled(true);
	chat_input->set_line_wrapping_mode(TextEdit::LINE_WRAPPING_BOUNDARY);
	composer_input->set_submit_callable(callable_mp(this, &AgentDock::_send_chat));
	chat_row->add_child(chat_input);

	chat_send = memnew(Button);
	chat_send->set_name("ChatSend");
	chat_send->set_text(TTR("Send"));
	chat_send->set_focus_mode(Control::FOCUS_ALL);
	chat_send->connect("pressed", callable_mp(this, &AgentDock::_send_chat));
	chat_row->add_child(chat_send);

	// G199 composer toolbar: context, permission and model sit on the same line
	// as send, so the top of the dock stays a conversation header rather than a
	// settings form. Read-only is an advanced item; the three main choices use
	// outcome language, not internal tier names.
	HBoxContainer *composer_toolbar = memnew(HBoxContainer);
	composer_toolbar->set_name("ChatComposerToolbar");
	composer_toolbar->add_theme_constant_override("separation", 3);
	composer_box->add_child(composer_toolbar);

	game_context_attach->set_text(String::utf8("@ 上下文"));
	game_context_attach->set_custom_minimum_size(Size2(54, 0));
	game_context_attach->reparent(composer_toolbar);

	MenuButton *action_menu = memnew(MenuButton);
	action_menu->set_name("ChatActionMenu");
	action_menu->set_text(String::utf8("/ 动作"));
	action_menu->set_flat(true);
	action_menu->set_focus_mode(Control::FOCUS_ALL);
	action_menu->set_tooltip_text(String::utf8("插入一个常用动作；发送前仍可修改"));
	action_menu->add_theme_font_size_override("font_size", 9);
	PopupMenu *action_popup = action_menu->get_popup();
	const char *action_titles[] = { "场景诊断", "修复脚本", "生成玩法", "运行试玩", "资源体检", "导出构建" };
	const char *action_tooltips[] = {
		"检查当前场景的节点树、脚本挂载、信号与资源引用",
		"复现脚本编译或运行错误，定位根因并修复",
		"在当前场景做一个可玩的最小切片",
		"运行游戏，收集日志、警告、帧时间与截图",
		"扫描丢失引用、未使用资源和导入设置",
		"检查导出预设并构建可执行包",
	};
	for (int i = 0; i < 6; i++) {
		action_popup->add_item(String::utf8(action_titles[i]), i);
		action_popup->set_item_tooltip(action_popup->get_item_index(i), String::utf8(action_tooltips[i]));
	}
	action_popup->connect("id_pressed", callable_mp(this, &AgentDock::_on_game_action));
	composer_toolbar->add_child(action_menu);

	tier_button = memnew(MenuButton);
	tier_button->set_name("AgentTierButton");
	tier_button->set_text(String::utf8("始终询问 ▾"));
	tier_button->set_flat(true);
	tier_button->set_focus_mode(Control::FOCUS_ALL);
	tier_button->set_tooltip_text(String::utf8("当前智能体权限；点击切换。读取自动执行，写入按所选策略确认。"));
	tier_button->add_theme_font_size_override("font_size", 9);
	tier_button->add_theme_color_override("font_color", Color(0.92f, 0.72f, 0.38f));
	PopupMenu *tier_popup = tier_button->get_popup();
	tier_popup->set_name("AgentTierPopup");
	tier_popup->add_item(String::utf8("始终询问"), 1);
	tier_popup->set_item_tooltip(tier_popup->get_item_index(1), String::utf8("改场景、写脚本、运行游戏前都会询问；读取自动执行。"));
	tier_popup->add_item(String::utf8("自动审批"), 2);
	tier_popup->set_item_tooltip(tier_popup->get_item_index(2), String::utf8("只对高风险操作询问；常规改动自动执行。"));
	tier_popup->add_item(String::utf8("全部允许"), 3);
	tier_popup->set_item_tooltip(tier_popup->get_item_index(3), String::utf8("不再弹确认；只建议用于受控的本地工程。"));
	tier_popup->connect("id_pressed", callable_mp(this, &AgentDock::_select_tier));
	composer_toolbar->add_child(tier_button);

	full_tier_dialog = memnew(ConfirmationDialog);
	full_tier_dialog->set_name("FullTierDialog");
	full_tier_dialog->set_title(String::utf8("全部允许？"));
	full_tier_dialog->set_text(String::utf8("智能体将不再为写场景、改脚本或运行游戏弹确认。\n只建议在受控的本地工程里使用。"));
	full_tier_dialog->get_ok_button()->set_text(String::utf8("全部允许"));
	full_tier_dialog->connect("confirmed", callable_mp(this, &AgentDock::_confirm_full_tier));
	add_child(full_tier_dialog);

	Control *composer_spacer = memnew(Control);
	composer_spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	composer_toolbar->add_child(composer_spacer);

	chat_model_button->reparent(composer_toolbar);
	chat_model_button->set_h_size_flags(Control::SIZE_SHRINK_END);
	chat_model_button->set_custom_minimum_size(Size2(128, 0));

	chat_cancel = memnew(Button);
	chat_cancel->set_name("ChatCancel");
	chat_cancel->set_text(TTR("Cancel"));
	chat_cancel->set_focus_mode(Control::FOCUS_ALL);
	chat_cancel->connect("pressed", callable_mp(this, &AgentDock::_cancel_chat));
	composer_toolbar->add_child(chat_cancel);

	chat_send->reparent(composer_toolbar);

	// Give the composer a readable hierarchy: context is blue, actions are
	// purple, permission is amber, and send is the only filled primary button.
	// Without this the toolbar collapsed into four identical gray words.
	game_context_attach->add_theme_color_override("font_color", Color(0.58f, 0.78f, 1.0f));
	game_context_attach->add_theme_color_override("icon_normal_color", Color(0.58f, 0.78f, 1.0f));
	action_menu->add_theme_color_override("font_color", Color(0.76f, 0.62f, 1.0f));
	action_menu->add_theme_color_override("icon_normal_color", Color(0.76f, 0.62f, 1.0f));
	tier_button->add_theme_color_override("font_color", Color(0.95f, 0.72f, 0.32f));
	chat_model_button->add_theme_color_override("font_color", Color(0.60f, 0.76f, 0.95f));
	chat_cancel->add_theme_color_override("font_color", Color(0.86f, 0.70f, 0.70f));

	Ref<StyleBoxFlat> send_normal = _agent_stylebox(
			Color(0.14f, 0.34f, 0.56f), Color(0.30f, 0.60f, 0.90f), 5, 8, 1);
	send_normal->set_shadow_color(Color(0.42f, 0.66f, 1.0f, 0.18f));
	send_normal->set_shadow_size(3);
	Ref<StyleBoxFlat> send_hover = _agent_stylebox(
			Color(0.18f, 0.43f, 0.70f), Color(0.46f, 0.74f, 1.0f), 5, 8, 1);
	send_hover->set_shadow_color(Color(0.42f, 0.66f, 1.0f, 0.28f));
	send_hover->set_shadow_size(4);
	Ref<StyleBoxFlat> send_pressed = _agent_stylebox(
			Color(0.11f, 0.28f, 0.47f), Color(0.30f, 0.60f, 0.90f), 5, 8, 1);
	Ref<StyleBoxFlat> send_disabled = _agent_stylebox(
			Color(0.12f, 0.16f, 0.21f), Color(0.20f, 0.25f, 0.31f), 5, 8, 1);
	chat_send->add_theme_style_override("normal", send_normal);
	chat_send->add_theme_style_override("hover", send_hover);
	chat_send->add_theme_style_override("pressed", send_pressed);
	chat_send->add_theme_style_override("disabled", send_disabled);
	chat_send->add_theme_color_override("font_color", Color(0.94f, 0.97f, 1.0f));
	chat_send->add_theme_color_override("font_hover_color", Color(1, 1, 1));
	chat_send->add_theme_color_override("font_pressed_color", Color(1, 1, 1));
	chat_send->add_theme_color_override("font_disabled_color", kAgentMuted);
	chat_send->set_custom_minimum_size(Size2(56, 28));

	HBoxContainer *chat_actions = memnew(HBoxContainer);
	chat_actions->set_name("ChatActions");
	chat_actions->add_theme_constant_override("separation", 4);
	composer_box->add_child(chat_actions);
	chat_actions->set_visible(false);

	chat_reset = memnew(Button);
	chat_reset->set_name("ChatReset");
	chat_reset->set_text(String::utf8("新会话"));
	chat_reset->set_focus_mode(Control::FOCUS_ALL);
	chat_reset->connect("pressed", callable_mp(this, &AgentDock::_reset_chat));
	chat_actions->add_child(chat_reset);

	chat_settings = memnew(Button);
	chat_settings->set_name("ChatSettings");
	chat_settings->set_text(TTR("Settings"));
	chat_settings->set_focus_mode(Control::FOCUS_ALL);
	chat_settings->connect("pressed", callable_mp(this, &AgentDock::_open_settings));
	chat_actions->add_child(chat_settings);

	Label *composer_hint = memnew(Label);
	composer_hint->set_name("ComposerHint");
	composer_hint->set_text(String::utf8("Enter 发送 · Shift+Enter 换行"));
	composer_hint->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
	composer_hint->add_theme_font_size_override("font_size", 9);
	composer_hint->add_theme_color_override("font_color", kAgentMuted);
	composer_box->add_child(composer_hint);

	// G202: the run state belongs below the composer, like a status bar in a
	// chat client. It used to sit inside the scrolling thread, where it competed
	// with the transcript and disappeared when the user scrolled back.
	PanelContainer *status_bar = memnew(PanelContainer);
	status_bar->set_name("ChatStatusBar");
	Ref<StyleBoxFlat> status_style = _agent_stylebox(kAgentBg, kAgentBorder, 0, 4, 0);
	status_style->set_border_width(SIDE_TOP, 1);
	status_bar->add_theme_style_override("panel", status_style);
	status_bar->set_custom_minimum_size(Size2(0, 22));
	chat_main->add_child(status_bar);

	HBoxContainer *status_row = memnew(HBoxContainer);
	status_row->set_name("ChatStatusRow");
	status_row->add_theme_constant_override("separation", 4);
	status_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	status_bar->add_child(status_row);

	chat_status->reparent(status_row);
	chat_status->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_status->set_autowrap_mode(TextServer::AUTOWRAP_OFF);
	chat_status->set_clip_text(true);
	chat_status->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_status->add_theme_font_size_override("font_size", 9);

	chat_status_meta = memnew(Label);
	chat_status_meta->set_name("ChatStatusMeta");
	chat_status_meta->set_text(String::utf8("上下文 0% · 0 个文件 · 无场景"));
	chat_status_meta->set_h_size_flags(Control::SIZE_SHRINK_END);
	chat_status_meta->set_custom_minimum_size(Size2(150, 0));
	chat_status_meta->set_clip_text(true);
	chat_status_meta->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_status_meta->add_theme_font_size_override("font_size", 8);
	chat_status_meta->add_theme_color_override("font_color", kAgentMuted);
	status_row->add_child(chat_status_meta);

	// Agents tab. This is a projection of AgentHost's parent/child registry:
	// children are ephemeral, so the UI must not try to open them as chats.
	VBoxContainer *agents_tab = memnew(VBoxContainer);
	agents_tab->set_name("Agents");
	agents_tab->add_theme_constant_override("separation", 6);
	tabs->add_child(agents_tab);

	// The team hero is the first thing the eye lands on: what team this is,
	// what the lead is doing, and how many members are busy. The cards below
	// are the roster, not the whole page.
	PanelContainer *team_hero = memnew(PanelContainer);
	team_hero->set_name("PageHeader_Team");
	Ref<StyleBoxFlat> team_hero_style = _agent_stylebox(kAgentPanel, kAgentAccent, 9, 7, 0);
	team_hero_style->set_border_width(SIDE_LEFT, 3);
	team_hero->add_theme_style_override("panel", team_hero_style);
	agents_tab->add_child(team_hero);

	VBoxContainer *team_hero_box = memnew(VBoxContainer);
	team_hero_box->set_name("PageHeaderBody");
	team_hero_box->add_theme_constant_override("separation", 2);
	team_hero->add_child(team_hero_box);

	Label *team_title = memnew(Label);
	team_title->set_name("PageTitle_Team");
	team_title->set_text(String::utf8("团队工作台"));
	team_title->add_theme_font_size_override("font_size", 16);
	team_title->add_theme_color_override("font_color", kAgentText);
	team_hero_box->add_child(team_title);

	Label *team_subtitle = memnew(Label);
	team_subtitle->set_name("PageSubtitle_Team");
	team_subtitle->set_text(String::utf8("负责人统一编排 · 成员独立上下文 · 写入逐次批准"));
	team_subtitle->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	team_subtitle->add_theme_font_size_override("font_size", 9);
	team_subtitle->add_theme_color_override("font_color", kAgentMuted);
	team_hero_box->add_child(team_subtitle);

	agents_status = memnew(Label);
	agents_status->set_name("AgentsStatus");
	agents_status->set_text(String::utf8("团队尚未就绪。"));
	agents_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	agents_status->add_theme_font_size_override("font_size", 10);
	agents_status->add_theme_color_override("font_color", Color(0.82f, 0.90f, 1.0f));
	team_hero_box->add_child(agents_status);

	agents_roster = memnew(Label);
	agents_roster->set_name("AgentsRoster");
	agents_roster->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	agents_roster->add_theme_font_size_override("font_size", 10);
	agents_roster->add_theme_color_override("font_color", kAgentMuted);
	team_hero_box->add_child(agents_roster);

	HBoxContainer *agents_actions = memnew(HBoxContainer);
	agents_actions->set_name("AgentsActions");
	agents_actions->add_theme_constant_override("separation", 5);
	agents_tab->add_child(agents_actions);

	agents_auto_resume = memnew(CheckBox);
	agents_auto_resume->set_name("AgentsAutoResume");
	agents_auto_resume->set_text(String::utf8("自动续跑"));
	agents_auto_resume->set_focus_mode(Control::FOCUS_ALL);
	agents_auto_resume->set_tooltip_text(String::utf8("开启后，成员空闲会自动领取待办队列；编辑器重启后，中断的任务会重新排队续跑。关闭只停止自动领取，已有队列不会丢。"));
	agents_auto_resume->connect("toggled", callable_mp(this, &AgentDock::_set_team_auto_resume));
	agents_actions->add_child(agents_auto_resume);

	agents_roster_toggle = memnew(Button);
	agents_roster_toggle->set_name("AgentsRosterToggle");
	agents_roster_toggle->set_text(String::utf8("岗位目录"));
	agents_roster_toggle->set_toggle_mode(true);
	agents_roster_toggle->set_focus_mode(Control::FOCUS_ALL);
	agents_roster_toggle->set_tooltip_text(String::utf8("默认只显示正在运行或最近完成的成员；展开后查看全部岗位角色"));
	agents_roster_toggle->connect("toggled", callable_mp(this, &AgentDock::_toggle_agents_roster));
	agents_actions->add_child(agents_roster_toggle);

	Control *agents_actions_spacer = memnew(Control);
	agents_actions_spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	agents_actions->add_child(agents_actions_spacer);

	agents_report = memnew(Button);
	agents_report->set_name("AgentsReport");
	agents_report->set_text(String::utf8("汇总报告"));
	agents_report->set_focus_mode(Control::FOCUS_ALL);
	agents_report->set_tooltip_text(String::utf8("汇总团队成员的结论、证据与错误；只读，不改任何文件"));
	agents_report->set_disabled(true);
	agents_report->connect("pressed", callable_mp(this, &AgentDock::_show_team_report));
	agents_actions->add_child(agents_report);

	agents_cancel = memnew(Button);
	agents_cancel->set_name("AgentsCancel");
	agents_cancel->set_text(String::utf8("取消选中"));
	agents_cancel->set_focus_mode(Control::FOCUS_ALL);
	agents_cancel->set_tooltip_text(String::utf8("取消选中的运行中团队成员；负责人和已结束的成员不受影响"));
	agents_cancel->set_disabled(true);
	agents_cancel->connect("pressed", callable_mp(this, &AgentDock::_cancel_selected_subagent));
	agents_actions->add_child(agents_cancel);

	// Human takeover for child writes. The team lead can still approve through
	// agent.team; this strip is the visible escape hatch for the person at the
	// keyboard when the lead is blocked waiting for a decision.
	team_approval_bar = memnew(VBoxContainer);
	team_approval_bar->set_name("TeamApprovalBar");
	team_approval_bar->add_theme_constant_override("separation", 3);
	team_approval_bar->set_visible(false);
	agents_tab->add_child(team_approval_bar);

	team_approval_status = memnew(Label);
	team_approval_status->set_name("TeamApprovalStatus");
	team_approval_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	team_approval_status->add_theme_font_size_override("font_size", 10);
	team_approval_status->add_theme_color_override("font_color", Color(1.0f, 0.72f, 0.32f));
	team_approval_bar->add_child(team_approval_status);

	HBoxContainer *team_approval_actions = memnew(HBoxContainer);
	team_approval_actions->set_name("TeamApprovalActions");
	team_approval_actions->add_theme_constant_override("separation", 4);
	team_approval_bar->add_child(team_approval_actions);

	team_approval_allow = memnew(Button);
	team_approval_allow->set_name("TeamWriteApprove");
	team_approval_allow->set_text(String::utf8("批准写入"));
	team_approval_allow->set_focus_mode(Control::FOCUS_ALL);
	team_approval_allow->set_tooltip_text(String::utf8("以当前用户身份批准这个成员的待办写入；只影响一条调用"));
	team_approval_allow->connect("pressed", callable_mp(this, &AgentDock::_decide_team_write).bind(true));
	team_approval_actions->add_child(team_approval_allow);

	team_approval_deny = memnew(Button);
	team_approval_deny->set_name("TeamWriteReject");
	team_approval_deny->set_text(String::utf8("拒绝写入"));
	team_approval_deny->set_focus_mode(Control::FOCUS_ALL);
	team_approval_deny->set_tooltip_text(String::utf8("以当前用户身份拒绝这个成员的待办写入；成员会继续完成任务，但不会落盘"));
	team_approval_deny->connect("pressed", callable_mp(this, &AgentDock::_decide_team_write).bind(false));
	team_approval_actions->add_child(team_approval_deny);

	ScrollContainer *team_scroll = memnew(ScrollContainer);
	team_scroll->set_name("TeamScroll");
	team_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	team_scroll->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	team_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	agents_tab->add_child(team_scroll);

	VBoxContainer *team_content = memnew(VBoxContainer);
	team_content->set_name("TeamContent");
	team_content->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	team_content->add_theme_constant_override("separation", 6);
	team_scroll->add_child(team_content);

	agents_active = memnew(VBoxContainer);
	agents_active->set_name("AgentsActive");
	agents_active->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	agents_active->add_theme_constant_override("separation", 2);
	team_content->add_child(agents_active);

	agents_roster_cards = memnew(GridContainer);
	agents_roster_cards->set_name("AgentsRosterCards");
	agents_roster_cards->set_columns(2);
	agents_roster_cards->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	agents_roster_cards->add_theme_constant_override("h_separation", 6);
	agents_roster_cards->add_theme_constant_override("v_separation", 6);
	agents_roster_cards->set_visible(false);
	agents_roster_cards->connect("resized", callable_mp(this, &AgentDock::_update_team_columns));
	team_content->add_child(agents_roster_cards);

	agents_list = memnew(ItemList);
	agents_list->set_name("AgentsList");
	agents_list->set_allow_reselect(true);
	agents_list->set_custom_minimum_size(Size2(0, 74));
	agents_list->connect("item_selected", callable_mp(this, &AgentDock::_on_subagent_selected));
	team_content->add_child(agents_list);

	agents_view = memnew(RichTextLabel);
	agents_view->set_name("AgentsLog");
	agents_view->set_selection_enabled(true);
	agents_view->set_scroll_follow(false);
	agents_view->set_custom_minimum_size(Size2(0, 160));
	team_content->add_child(agents_view);

	// Approvals tab. This is the cross-chat inbox: a background chat can ask
	// for a write without stealing the active conversation, and the user can
	// approve, reject or open it from one place.
	VBoxContainer *approvals_tab = memnew(VBoxContainer);
	approvals_tab->set_name("Approvals");
	approvals_tab->add_theme_constant_override("separation", 4);
	tabs->add_child(approvals_tab);

	approvals_tab->add_child(_make_page_header(
			String::utf8("审批收件箱"),
			String::utf8("后台会话的写入请求集中在这里处理，不必切回对话。"),
			"Approvals"));

	approval_tray_status = memnew(Label);
	approval_tray_status->set_name("ApprovalsStatus");
	approval_tray_status->set_text(String::utf8("没有等待批准的调用。"));
	approval_tray_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	approval_tray_status->add_theme_font_size_override("font_size", 11);
	approval_tray_status->set_modulate(Color(1, 1, 1, 0.76f));
	approvals_tab->add_child(approval_tray_status);

	approval_tray_list = memnew(ItemList);
	approval_tray_list->set_name("ApprovalsList");
	approval_tray_list->set_custom_minimum_size(Size2(0, 120));
	approval_tray_list->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	approval_tray_list->set_allow_reselect(true);
	approval_tray_list->connect("item_selected", callable_mp(this, &AgentDock::_on_approval_selected));
	approval_tray_list->connect("item_activated", callable_mp(this, &AgentDock::_on_approval_selected));
	approvals_tab->add_child(approval_tray_list);

	HBoxContainer *approval_tray_actions = memnew(HBoxContainer);
	approval_tray_actions->set_name("ApprovalsActions");
	approval_tray_actions->add_theme_constant_override("separation", 4);
	approvals_tab->add_child(approval_tray_actions);

	approval_tray_allow = memnew(Button);
	approval_tray_allow->set_name("ApprovalsAllow");
	approval_tray_allow->set_text(String::utf8("允许"));
	approval_tray_allow->set_focus_mode(Control::FOCUS_ALL);
	approval_tray_allow->set_tooltip_text(String::utf8("批准选中会话的等待调用，不切换当前会话"));
	approval_tray_allow->connect("pressed", callable_mp(this, &AgentDock::_approve_selected_approval));
	approval_tray_actions->add_child(approval_tray_allow);

	approval_tray_reject = memnew(Button);
	approval_tray_reject->set_name("ApprovalsReject");
	approval_tray_reject->set_text(String::utf8("拒绝"));
	approval_tray_reject->set_focus_mode(Control::FOCUS_ALL);
	approval_tray_reject->set_tooltip_text(String::utf8("拒绝选中会话的等待调用，不切换当前会话"));
	approval_tray_reject->connect("pressed", callable_mp(this, &AgentDock::_reject_selected_approval));
	approval_tray_actions->add_child(approval_tray_reject);

	approval_tray_open = memnew(Button);
	approval_tray_open->set_name("ApprovalsOpen");
	approval_tray_open->set_text(String::utf8("打开会话"));
	approval_tray_open->set_focus_mode(Control::FOCUS_ALL);
	approval_tray_open->set_tooltip_text(String::utf8("切换到选中会话并回到对话页"));
	approval_tray_open->connect("pressed", callable_mp(this, &AgentDock::_open_selected_approval));
	approval_tray_actions->add_child(approval_tray_open);
	_set_approval_tray_buttons_enabled(false);

	// Resources tab. Per-chat working set derived from tool call arguments:
	// files the model has read, written, opened or exported in this chat.
	VBoxContainer *resources_tab = memnew(VBoxContainer);
	resources_tab->set_name("Resources");
	resources_tab->add_theme_constant_override("separation", 4);
	tabs->add_child(resources_tab);

	resources_tab->add_child(_make_page_header(
			String::utf8("本会话资源"),
			String::utf8("工具读过、写过、打开或导出的文件，按最近使用排序。"),
			"Resources"));

	resources_status = memnew(Label);
	resources_status->set_name("ResourcesStatus");
	resources_status->set_text(String::utf8("这个会话还没有触碰文件。"));
	resources_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	resources_status->add_theme_font_size_override("font_size", 11);
	resources_status->set_modulate(Color(1, 1, 1, 0.75f));
	resources_tab->add_child(resources_status);

	resources_list = memnew(ItemList);
	resources_list->set_name("ResourcesList");
	resources_list->set_allow_reselect(true);
	resources_list->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	resources_list->connect("item_activated", callable_mp(this, &AgentDock::_open_resource));
	resources_tab->add_child(resources_list);

	// Tasks tab. The plan belongs to AgentHost's TaskStore; this tab is a read-only
	// projection so the model's steps and acceptance criteria stay visible.
	VBoxContainer *tasks_tab = memnew(VBoxContainer);
	tasks_tab->set_name("Tasks");
	tasks_tab->add_theme_constant_override("separation", 4);
	tabs->add_child(tasks_tab);

	tasks_tab->add_child(_make_page_header(
			String::utf8("任务计划"),
			String::utf8("计划、执行步骤与验收证据；只读投影，不替代对话。"),
			"Tasks"));

	task_status = memnew(Label);
	task_status->set_name("TaskStatus");
	task_status->set_text(String::utf8("还没有任务计划。"));
	task_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	task_status->add_theme_font_size_override("font_size", 11);
	task_status->set_modulate(Color(1, 1, 1, 0.75f));
	tasks_tab->add_child(task_status);

	task_view = memnew(RichTextLabel);
	task_view->set_name("TaskLog");
	task_view->set_selection_enabled(true);
	task_view->set_scroll_follow(true);
	task_view->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	tasks_tab->add_child(task_view);

	// Activity tab.
	VBoxContainer *activity_tab = memnew(VBoxContainer);
	activity_tab->set_name("Activity");
	activity_tab->add_theme_constant_override("separation", 4);
	tabs->add_child(activity_tab);

	activity_tab->add_child(_make_page_header(
			String::utf8("活动轨迹"),
			String::utf8("按时间回看工具调用、结果与关键状态变化。"),
			"Activity"));

	activity_view = memnew(RichTextLabel);
	activity_view->set_name("ActivityLog");
	activity_view->set_selection_enabled(true);
	activity_view->set_scroll_follow(true);
	activity_view->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	activity_tab->add_child(activity_view);

	// Problems tab.
	VBoxContainer *problems_tab = memnew(VBoxContainer);
	problems_tab->set_name("Problems");
	problems_tab->add_theme_constant_override("separation", 4);
	tabs->add_child(problems_tab);

	problems_tab->add_child(_make_page_header(
			String::utf8("工程体检"),
			String::utf8("扫描当前场景脚本的报错；点条目可直接定位。"),
			"Problems"));

	HBoxContainer *problems_row = memnew(HBoxContainer);
	problems_tab->add_child(problems_row);

	problems_scan = memnew(Button);
	problems_scan->set_name("ProblemsScan");
	problems_scan->set_text(String::utf8("扫描当前场景脚本"));
	problems_scan->set_focus_mode(Control::FOCUS_ALL);
	problems_scan->connect("pressed", callable_mp(this, &AgentDock::_scan_problems));
	problems_row->add_child(problems_scan);

	problems_status = memnew(Label);
	problems_status->set_name("ProblemsStatus");
	problems_status->set_text(String::utf8("—"));
	problems_status->add_theme_font_size_override("font_size", 11);
	problems_status->set_modulate(Color(1, 1, 1, 0.75f));
	problems_row->add_child(problems_status);

	problems_view = memnew(RichTextLabel);
	problems_view->set_name("ProblemsLog");
	problems_view->set_selection_enabled(true);
	problems_view->set_meta_underline(true);
	problems_view->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	problems_view->connect("meta_clicked", callable_mp(this, &AgentDock::_on_problem_clicked));
	problems_tab->add_child(problems_view);

	// Diff tab.
	VBoxContainer *diff_tab = memnew(VBoxContainer);
	diff_tab->set_name("Diff");
	diff_tab->add_theme_constant_override("separation", 4);
	tabs->add_child(diff_tab);

	diff_tab->add_child(_make_page_header(
			String::utf8("审阅变更"),
			String::utf8("先看本会话写入的文件；需要精确控制时再粘贴补丁。"),
			"Diff"));

	// Node names stay stable for tests and code, while user-visible titles go
	// through the editor translation domain (English msgid + zh_Hans.po).
	tabs->set_tab_title(0, TTR("Chat"));
	tabs->set_tab_title(1, TTR("Team"));
	tabs->set_tab_title(2, TTR("Approvals"));
	tabs->set_tab_title(3, TTR("Assets"));
	tabs->set_tab_title(4, TTR("Tasks"));
	tabs->set_tab_title(5, TTR("Activity"));
	tabs->set_tab_title(6, TTR("Problems"));
	tabs->set_tab_title(7, TTR("Review"));

	review_banner = memnew(PanelContainer);
	review_banner->set_name("ReviewBanner");
	Ref<StyleBoxFlat> review_banner_style = _agent_stylebox(
			Color(0.16f, 0.17f, 0.14f), Color(0.52f, 0.46f, 0.25f), 8, 8, 1);
	review_banner->add_theme_style_override("panel", review_banner_style);
	review_banner->set_custom_minimum_size(Size2(0, 54));
	diff_tab->add_child(review_banner);

	VBoxContainer *review_banner_box = memnew(VBoxContainer);
	review_banner_box->set_name("ReviewBannerBox");
	review_banner_box->add_theme_constant_override("separation", 1);
	review_banner->add_child(review_banner_box);

	review_banner_title = memnew(Label);
	review_banner_title->set_name("ReviewBannerTitle");
	review_banner_title->set_text(String::utf8("本会话改动"));
	review_banner_title->add_theme_font_size_override("font_size", 11);
	review_banner_title->add_theme_color_override("font_color", Color(1.0f, 0.84f, 0.45f));
	review_banner_box->add_child(review_banner_title);

	review_status = memnew(Label);
	review_status->set_name("ReviewStatus");
	review_status->set_text(String::utf8("本会话还没有写入文件。"));
	review_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	review_status->add_theme_font_size_override("font_size", 9);
	review_status->add_theme_color_override("font_color", kAgentMuted);
	review_banner_box->add_child(review_status);

	Label *review_files_title = memnew(Label);
	review_files_title->set_name("ReviewFileBarTitle");
	review_files_title->set_text(String::utf8("改动文件"));
	review_files_title->add_theme_font_size_override("font_size", 9);
	review_files_title->add_theme_color_override("font_color", kAgentMuted);
	diff_tab->add_child(review_files_title);

	ScrollContainer *review_file_scroll = memnew(ScrollContainer);
	review_file_scroll->set_name("ReviewFileScroll");
	review_file_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	review_file_scroll->set_custom_minimum_size(Size2(0, 34));
	review_file_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_AUTO);
	review_file_scroll->set_vertical_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	diff_tab->add_child(review_file_scroll);

	review_file_bar = memnew(HBoxContainer);
	review_file_bar->set_name("ReviewFileBar");
	review_file_bar->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	review_file_bar->add_theme_constant_override("separation", 4);
	review_file_scroll->add_child(review_file_bar);

	// Review view: one narrow column. The stable HSplit node remains for probes
	// and old callers, but the file pane is hidden and the diff gets the width.
	// Files are selected from the horizontal bar above, matching the cockpit
	// design; the hidden ItemList keeps the existing data contract.
	HSplitContainer *review_split = memnew(HSplitContainer);
	review_split->set_name("ReviewSplit");
	review_split->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	review_split->set_custom_minimum_size(Size2(0, 300));
	diff_tab->add_child(review_split);

	VBoxContainer *review_left = memnew(VBoxContainer);
	review_left->set_name("ReviewFilePane");
	review_left->set_custom_minimum_size(Size2(190, 0));
	review_left->add_theme_constant_override("separation", 4);
	review_left->set_visible(false);
	review_split->add_child(review_left);

	review_files = memnew(ItemList);
	review_files->set_name("ReviewFiles");
	review_files->set_allow_reselect(true);
	review_files->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	review_files->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	review_files->set_custom_minimum_size(Size2(180, 220));
	review_files->set_tooltip_text(String::utf8("本会话写入或修改的文件；双击在文件系统中定位"));
	review_files->connect("item_selected", callable_mp(this, &AgentDock::_select_review_file));
	review_files->connect("item_activated", callable_mp(this, &AgentDock::_open_review_file));
	review_left->add_child(review_files);

	review_selected = memnew(Label);
	review_selected->set_name("ReviewSelected");
	review_selected->set_text(String::utf8("选中文件后显示路径"));
	review_selected->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	review_selected->set_custom_minimum_size(Size2(0, 34));
	review_selected->add_theme_font_size_override("font_size", 9);
	review_selected->add_theme_color_override("font_color", kAgentMuted);
	review_left->add_child(review_selected);

	VBoxContainer *review_right = memnew(VBoxContainer);
	review_right->set_name("ReviewDiffPane");
	review_right->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	review_right->add_theme_constant_override("separation", 4);
	review_split->add_child(review_right);

	Label *review_diff_hint = memnew(Label);
	review_diff_hint->set_name("ReviewDiffHint");
	review_diff_hint->set_text(String::utf8("选中上方文件查看真实差异；改动已暂存，应用后才会写入项目文件。"));
	review_diff_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	review_diff_hint->add_theme_font_size_override("font_size", 9);
	review_diff_hint->add_theme_color_override("font_color", kAgentMuted);
	review_right->add_child(review_diff_hint);

	Button *manual_toggle_button = memnew(Button);
	manual_toggle_button->set_name("DiffManualToggle");
	manual_toggle_button->set_text(String::utf8("手动补丁 ▾"));
	manual_toggle_button->set_flat(true);
	manual_toggle_button->set_focus_mode(Control::FOCUS_ALL);
	manual_toggle_button->add_theme_font_size_override("font_size", 9);
	manual_toggle_button->set_tooltip_text(String::utf8("需要精确控制时，粘贴补丁预览再接受或拒绝"));
	review_right->add_child(manual_toggle_button);
	this->review_manual_toggle = manual_toggle_button;

	VBoxContainer *review_manual = memnew(VBoxContainer);
	review_manual->set_name("ReviewManualPatch");
	review_manual->set_visible(false);
	review_manual->add_theme_constant_override("separation", 4);
	review_right->add_child(review_manual);
	review_manual_patch = review_manual;
	manual_toggle_button->connect("pressed", callable_mp(this, &AgentDock::_toggle_review_manual_patch));

	diff_input = memnew(TextEdit);
	diff_input->set_name("DiffInput");
	diff_input->set_placeholder(String::utf8("粘贴补丁差异"));
	diff_input->set_custom_minimum_size(Size2(0, 80));
	review_manual->add_child(diff_input);

	HBoxContainer *diff_row = memnew(HBoxContainer);
	diff_row->add_theme_constant_override("separation", 4);
	review_manual->add_child(diff_row);

	diff_preview = memnew(Button);
	diff_preview->set_name("DiffPreview");
	diff_preview->set_text(String::utf8("预览"));
	diff_preview->set_focus_mode(Control::FOCUS_ALL);
	diff_preview->connect("pressed", callable_mp(this, &AgentDock::_preview_diff));
	diff_row->add_child(diff_preview);

	diff_accept = memnew(Button);
	diff_accept->set_name("DiffAccept");
	diff_accept->set_text(String::utf8("接受"));
	diff_accept->set_focus_mode(Control::FOCUS_ALL);
	diff_accept->connect("pressed", callable_mp(this, &AgentDock::_accept_diff));
	diff_row->add_child(diff_accept);

	diff_reject = memnew(Button);
	diff_reject->set_name("DiffReject");
	diff_reject->set_text(String::utf8("拒绝"));
	diff_reject->set_focus_mode(Control::FOCUS_ALL);
	diff_reject->connect("pressed", callable_mp(this, &AgentDock::_reject_diff));
	diff_row->add_child(diff_reject);

	diff_status = memnew(Label);
	diff_status->set_name("DiffStatus");
	diff_status->set_text(String::utf8("—"));
	diff_status->add_theme_font_size_override("font_size", 11);
	diff_status->set_modulate(Color(1, 1, 1, 0.75f));
	diff_row->add_child(diff_status);

	diff_view = memnew(RichTextLabel);
	diff_view->set_name("DiffLog");
	diff_view->set_selection_enabled(true);
	diff_view->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	diff_view->set_custom_minimum_size(Size2(0, 180));
	review_right->add_child(diff_view);

	review_meta = memnew(Label);
	review_meta->set_name("ReviewMeta");
	review_meta->set_text(String::utf8("改动已暂存；应用后才会写入项目文件，撤销只丢弃暂存。"));
	review_meta->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	review_meta->add_theme_font_size_override("font_size", 9);
	review_meta->add_theme_color_override("font_color", kAgentMuted);
	review_right->add_child(review_meta);

	HBoxContainer *review_actions = memnew(HBoxContainer);
	review_actions->set_name("ReviewActions");
	review_actions->add_theme_constant_override("separation", 5);
	diff_tab->add_child(review_actions);

	Button *review_back = memnew(Button);
	review_back->set_name("ReviewBack");
	review_back->set_text(String::utf8("← 对话"));
	review_back->set_flat(true);
	review_back->set_focus_mode(Control::FOCUS_ALL);
	review_back->connect("pressed", callable_mp(this, &AgentDock::_select_workbench_tab).bind(0));
	review_actions->add_child(review_back);

	Control *review_actions_spacer = memnew(Control);
	review_actions_spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	review_actions->add_child(review_actions_spacer);

	Button *review_revert = memnew(Button);
	review_revert->set_name("ReviewRevert");
	review_revert->set_text(String::utf8("全部撤销"));
	review_revert->set_focus_mode(Control::FOCUS_ALL);
	review_revert->connect("pressed", callable_mp(this, &AgentDock::_revert_changes));
	review_actions->add_child(review_revert);

	review_ask = memnew(Button);
	review_ask->set_name("ReviewAsk");
	review_ask->set_text(String::utf8("对差异提问"));
	review_ask->set_focus_mode(Control::FOCUS_ALL);
	review_ask->set_disabled(true);
	review_ask->connect("pressed", callable_mp(this, &AgentDock::_ask_about_review_diff));
	review_actions->add_child(review_ask);

	review_keep = memnew(Button);
	review_keep->set_name("ReviewKeep");
	review_keep->set_text(String::utf8("应用 0 个文件"));
	review_keep->set_focus_mode(Control::FOCUS_ALL);
	review_keep->set_disabled(true);
	review_keep->connect("pressed", callable_mp(this, &AgentDock::_apply_review_changes));
	review_actions->add_child(review_keep);

	_set_diff_buttons_enabled(false);

	// G208: full-height workbench surface. The eight TabContainer pages remain
	// the stable contract, but the user-facing workbench is one vertical work
	// line: task → team → queue → activity, with a single back-to-chat action.
	workbench_surface = memnew(VBoxContainer);
	workbench_surface->set_name("WorkbenchSurface");
	workbench_surface->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_surface->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_surface->add_theme_constant_override("separation", 0);
	workbench_surface->set_visible(false);
	box->add_child(workbench_surface);

	PanelContainer *workbench_head = memnew(PanelContainer);
	workbench_head->set_name("WorkbenchHead");
	Ref<StyleBoxFlat> workbench_head_style = _agent_stylebox(kAgentPanel, kAgentBorder, 0, 7, 0);
	workbench_head_style->set_border_width(SIDE_BOTTOM, 1);
	workbench_head->add_theme_style_override("panel", workbench_head_style);
	workbench_head->set_custom_minimum_size(Size2(0, 42));
	workbench_surface->add_child(workbench_head);

	HBoxContainer *workbench_head_row = memnew(HBoxContainer);
	workbench_head_row->set_name("WorkbenchHeadRow");
	workbench_head_row->add_theme_constant_override("separation", 6);
	workbench_head->add_child(workbench_head_row);

	Button *workbench_back = memnew(Button);
	workbench_back->set_name("WorkbenchBack");
	workbench_back->set_text(String::utf8("← 对话"));
	workbench_back->set_flat(true);
	workbench_back->set_focus_mode(Control::FOCUS_ALL);
	workbench_back->set_custom_minimum_size(Size2(56, 0));
	workbench_back->add_theme_font_size_override("font_size", 10);
	workbench_back->set_tooltip_text(String::utf8("回到对话，保留输入草稿"));
	workbench_back->connect("pressed", callable_mp(this, &AgentDock::_close_workbench));
	workbench_head_row->add_child(workbench_back);

	VBoxContainer *workbench_title_box = memnew(VBoxContainer);
	workbench_title_box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_title_box->add_theme_constant_override("separation", -2);
	workbench_head_row->add_child(workbench_title_box);

	HBoxContainer *workbench_title_line = memnew(HBoxContainer);
	workbench_title_line->set_name("WorkbenchTitleLine");
	workbench_title_line->add_theme_constant_override("separation", 6);
	workbench_title_box->add_child(workbench_title_line);

	Label *workbench_title = memnew(Label);
	workbench_title->set_name("WorkbenchTitle");
	workbench_title->set_text(String::utf8("工作台"));
	workbench_title->add_theme_font_size_override("font_size", 14);
	workbench_title->add_theme_color_override("font_color", kAgentText);
	workbench_title_line->add_child(workbench_title);

	workbench_head_badge = memnew(Label);
	workbench_head_badge->set_name("WorkbenchHeadBadge");
	workbench_head_badge->set_text(String::utf8("待命"));
	workbench_head_badge->set_clip_text(true);
	workbench_head_badge->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_head_badge->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_head_badge->add_theme_font_size_override("font_size", 9);
	workbench_head_badge->add_theme_color_override("font_color", kAgentMuted);
	workbench_title_line->add_child(workbench_head_badge);

	workbench_subtitle = memnew(Label);
	workbench_subtitle->set_name("WorkbenchSubtitle");
	workbench_subtitle->set_text(String::utf8("团队、任务、活动是一条纵向工作线。"));
	workbench_subtitle->set_clip_text(true);
	workbench_subtitle->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_subtitle->add_theme_font_size_override("font_size", 9);
	workbench_subtitle->add_theme_color_override("font_color", kAgentMuted);
	workbench_title_box->add_child(workbench_subtitle);

	workbench_auto_resume = memnew(CheckButton);
	workbench_auto_resume->set_name("WorkbenchAutoResume");
	workbench_auto_resume->set_text(String::utf8("自动续跑"));
	workbench_auto_resume->set_focus_mode(Control::FOCUS_ALL);
	workbench_auto_resume->add_theme_font_size_override("font_size", 9);
	workbench_auto_resume->set_tooltip_text(String::utf8("重启后自动续跑排队中的团队任务"));
	workbench_auto_resume->connect("toggled", callable_mp(this, &AgentDock::_on_workbench_auto_resume_toggled));
	workbench_head_row->add_child(workbench_auto_resume);

	workbench_more = memnew(MenuButton);
	workbench_more->set_name("WorkbenchMore");
	workbench_more->set_text(String::utf8("⋯"));
	workbench_more->set_flat(true);
	workbench_more->set_focus_mode(Control::FOCUS_ALL);
	workbench_more->set_tooltip_text(String::utf8("工作台更多操作"));
	workbench_more->get_popup()->add_item(String::utf8("查看对话历史"), 0);
	workbench_more->get_popup()->add_item(String::utf8("刷新工作台"), 1);
	workbench_more->get_popup()->add_item(String::utf8("回到对话追加目标"), 2);
	workbench_more->get_popup()->connect("id_pressed", callable_mp(this, &AgentDock::_on_workbench_more));
	workbench_head_row->add_child(workbench_more);

	MarginContainer *workbench_scope = memnew(MarginContainer);
	workbench_scope->set_name("WorkbenchScope");
	workbench_scope->add_theme_constant_override("margin_left", 10);
	workbench_scope->add_theme_constant_override("margin_top", 2);
	workbench_scope->add_theme_constant_override("margin_right", 10);
	workbench_scope->add_theme_constant_override("margin_bottom", 2);
	workbench_surface->add_child(workbench_scope);

	workbench_scope_hint = memnew(Label);
	workbench_scope_hint->set_name("WorkbenchScopeHint");
	workbench_scope_hint->set_text(String::utf8("团队、任务、活动是一条纵向工作线 · 状态来自当前会话"));
	workbench_scope_hint->set_clip_text(true);
	workbench_scope_hint->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_scope_hint->add_theme_font_size_override("font_size", 9);
	workbench_scope_hint->add_theme_color_override("font_color", kAgentMuted);
	workbench_scope->add_child(workbench_scope_hint);

	ScrollContainer *workbench_scroll = memnew(ScrollContainer);
	workbench_scroll->set_name("WorkbenchScroll");
	workbench_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_scroll->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	workbench_surface->add_child(workbench_scroll);

	MarginContainer *workbench_margin = memnew(MarginContainer);
	workbench_margin->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_margin->add_theme_constant_override("margin_left", 8);
	workbench_margin->add_theme_constant_override("margin_top", 8);
	workbench_margin->add_theme_constant_override("margin_right", 8);
	workbench_margin->add_theme_constant_override("margin_bottom", 8);
	workbench_scroll->add_child(workbench_margin);

	VBoxContainer *workbench_content = memnew(VBoxContainer);
	workbench_content->set_name("WorkbenchContent");
	workbench_content->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_content->add_theme_constant_override("separation", 8);
	workbench_margin->add_child(workbench_content);

	auto make_workbench_card = [this, workbench_content](const String &p_name, const String &p_title, Label **r_title, Label **r_status, RichTextLabel **r_log, int p_min_height, Button **r_action, const String &p_action_text) -> void {
		PanelContainer *card = memnew(PanelContainer);
		card->set_name(p_name);
		card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		card->add_theme_style_override("panel", _agent_stylebox(kAgentPanel2, kAgentBorder, 6, 7, 1));
		workbench_content->add_child(card);

		VBoxContainer *card_box = memnew(VBoxContainer);
		card_box->add_theme_constant_override("separation", 4);
		card->add_child(card_box);

		HBoxContainer *card_head = memnew(HBoxContainer);
		card_head->add_theme_constant_override("separation", 6);
		card_box->add_child(card_head);

		Label *title = memnew(Label);
		title->set_name(p_name + "Title");
		title->set_text(p_title);
		title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		title->add_theme_font_size_override("font_size", 11);
		title->add_theme_color_override("font_color", kAgentText);
		card_head->add_child(title);
		if (r_title != nullptr) {
			*r_title = title;
		}

		Label *status = memnew(Label);
		status->set_name(p_name + "Status");
		status->set_clip_text(true);
		status->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		status->set_custom_minimum_size(Size2(88, 0));
		status->set_h_size_flags(Control::SIZE_SHRINK_END);
		status->add_theme_font_size_override("font_size", 9);
		status->add_theme_color_override("font_color", kAgentMuted);
		card_head->add_child(status);
		*r_status = status;

		if (r_action != nullptr && !p_action_text.is_empty()) {
			Button *action = memnew(Button);
			action->set_name(p_name + "Action");
			action->set_text(p_action_text);
			action->set_flat(true);
			action->set_focus_mode(Control::FOCUS_ALL);
			action->add_theme_font_size_override("font_size", 8);
			action->add_theme_color_override("font_color", kAgentMuted);
			card_head->add_child(action);
			*r_action = action;
		}

		RichTextLabel *log = memnew(RichTextLabel);
		log->set_name(p_name + "Log");
		log->set_selection_enabled(true);
		log->set_fit_content(true);
		log->set_custom_minimum_size(Size2(0, p_min_height));
		log->add_theme_font_size_override("normal_font_size", 10);
		log->add_theme_color_override("default_color", kAgentText);
		card_box->add_child(log);
		*r_log = log;
	};

	// Section groups are borderless: the mockup keeps one summary card and then
	// reads team / queue / activity as a single vertical work line. The hidden
	// RichTextLabel stays as the text mirror used by older acceptance probes.
	auto make_workbench_section = [this, workbench_content](const String &p_name, const String &p_title, Label **r_status, RichTextLabel **r_log, VBoxContainer **r_rows, Button **r_action, const String &p_action_text) -> void {
		VBoxContainer *section = memnew(VBoxContainer);
		section->set_name(p_name + "Section");
		section->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		section->add_theme_constant_override("separation", 2);
		workbench_content->add_child(section);

		HBoxContainer *head = memnew(HBoxContainer);
		head->set_name(p_name + "Head");
		head->add_theme_constant_override("separation", 6);
		section->add_child(head);

		Label *title = memnew(Label);
		title->set_text(p_title);
		title->add_theme_font_size_override("font_size", 11);
		title->add_theme_color_override("font_color", kAgentText);
		head->add_child(title);

		Label *status = memnew(Label);
		status->set_name(p_name + "Status");
		status->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		status->set_clip_text(true);
		status->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		status->add_theme_font_size_override("font_size", 9);
		status->add_theme_color_override("font_color", kAgentMuted);
		head->add_child(status);
		*r_status = status;

		if (r_action != nullptr && !p_action_text.is_empty()) {
			Button *action = memnew(Button);
			action->set_name(p_name + "Action");
			action->set_text(p_action_text);
			action->set_flat(true);
			action->set_focus_mode(Control::FOCUS_ALL);
			action->add_theme_font_size_override("font_size", 9);
			action->add_theme_color_override("font_color", kAgentMuted);
			head->add_child(action);
			*r_action = action;
		}

		RichTextLabel *log = memnew(RichTextLabel);
		log->set_name(p_name + "Log");
		log->set_selection_enabled(true);
		log->set_fit_content(true);
		log->set_custom_minimum_size(Size2(0, 0));
		log->add_theme_font_size_override("normal_font_size", 9);
		log->add_theme_color_override("default_color", kAgentMuted);
		log->set_visible(false);
		section->add_child(log);
		*r_log = log;

		VBoxContainer *rows = memnew(VBoxContainer);
		String rows_name = p_name;
		if (rows_name.ends_with("Card")) {
			rows_name = rows_name.substr(0, rows_name.length() - 4);
		}
		rows->set_name(rows_name + "Rows");
		rows->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		rows->add_theme_constant_override("separation", 0);
		section->add_child(rows);
		*r_rows = rows;
	};

	make_workbench_card("WorkbenchTaskCard", String::utf8("当前任务"), &workbench_task_title, &workbench_task_status, &workbench_task_log, 36, nullptr, String());
	workbench_task_progress = memnew(ProgressBar);
	workbench_task_progress->set_name("WorkbenchTaskProgress");
	workbench_task_progress->set_show_percentage(false);
	workbench_task_progress->set_custom_minimum_size(Size2(0, 4));
	workbench_task_progress->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_task_progress->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	workbench_task_progress->add_theme_style_override("background", _agent_stylebox(kAgentBg, kAgentBorder, 2, 0, 0));
	workbench_task_progress->add_theme_style_override("fill", _agent_stylebox(kAgentAccent, kAgentAccent, 2, 0, 0));
	workbench_task_progress->set_visible(false);
	workbench_task_log->get_parent()->add_child(workbench_task_progress);
	workbench_task_log->get_parent()->move_child(workbench_task_progress, 1);
	workbench_task_steps = memnew(Button);
	workbench_task_steps->set_name("WorkbenchTaskSteps");
	workbench_task_steps->set_text(String::utf8("步骤"));
	workbench_task_steps->set_flat(true);
	workbench_task_steps->set_focus_mode(Control::FOCUS_ALL);
	workbench_task_steps->add_theme_font_size_override("font_size", 9);
	workbench_task_steps->add_theme_color_override("font_color", kAgentMuted);
	workbench_task_steps->set_tooltip_text(String::utf8("展开或收起全部步骤"));
	workbench_task_steps->connect("pressed", callable_mp(this, &AgentDock::_toggle_workbench_task_steps));
	HBoxContainer *task_head = Object::cast_to<HBoxContainer>(workbench_task_log->get_parent()->get_child(0));
	if (task_head != nullptr) {
		task_head->add_child(workbench_task_steps);
	}
	make_workbench_section("WorkbenchTeamCard", String::utf8("当前班组"), &workbench_team_status, &workbench_team_log, &workbench_team_rows, nullptr, String());
	workbench_team_rows->add_theme_constant_override("separation", 2);
	make_workbench_section("WorkbenchQueueCard", String::utf8("任务队列"), &workbench_queue_status, &workbench_queue_log, &workbench_queue_rows, &workbench_queue_all, String::utf8("查看全部"));
	make_workbench_section("WorkbenchActivityCard", String::utf8("最近活动"), &workbench_activity_status, &workbench_activity_log, &workbench_activity_rows, &workbench_activity_all, String::utf8("查看全部"));
	if (workbench_activity_status != nullptr) {
		workbench_activity_status->set_visible(false);
	}
	if (workbench_queue_all != nullptr) {
		workbench_queue_all->connect("pressed", callable_mp(this, &AgentDock::_toggle_workbench_queue));
	}
	if (workbench_activity_all != nullptr) {
		workbench_activity_all->connect("pressed", callable_mp(this, &AgentDock::_toggle_workbench_activity));
	}

	PanelContainer *workbench_next = memnew(PanelContainer);
	workbench_next->set_name("WorkbenchNextCard");
	workbench_next->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_next->add_theme_style_override("panel", _agent_stylebox(Color(0.15f, 0.22f, 0.33f), Color(0.28f, 0.43f, 0.62f), 6, 7, 1));
	workbench_content->add_child(workbench_next);

	HBoxContainer *workbench_next_box = memnew(HBoxContainer);
	workbench_next_box->add_theme_constant_override("separation", 8);
	workbench_next->add_child(workbench_next_box);

	Label *workbench_next_title = memnew(Label);
	workbench_next_title->set_name("WorkbenchNextTitle");
	workbench_next_title->set_text(String::utf8("下一步"));
	workbench_next_title->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	workbench_next_title->add_theme_font_size_override("font_size", 11);
	workbench_next_title->add_theme_color_override("font_color", kAgentText);
	workbench_next_box->add_child(workbench_next_title);

	workbench_next_log = memnew(RichTextLabel);
	workbench_next_log->set_name("WorkbenchNextLog");
	workbench_next_log->set_selection_enabled(true);
	workbench_next_log->set_fit_content(true);
	workbench_next_log->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_next_log->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	workbench_next_log->set_custom_minimum_size(Size2(0, 28));
	workbench_next_log->add_theme_font_size_override("normal_font_size", 10);
	workbench_next_log->add_theme_color_override("default_color", kAgentText);
	workbench_next_box->add_child(workbench_next_log);

	workbench_next_action = memnew(Button);
	workbench_next_action->set_name("WorkbenchNextAction");
	workbench_next_action->set_text(String::utf8("运行"));
	workbench_next_action->set_focus_mode(Control::FOCUS_ALL);
	workbench_next_action->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	workbench_next_action->add_theme_font_size_override("font_size", 9);
	workbench_next_action->set_tooltip_text(String::utf8("立即发送这条建议并开始执行"));
	workbench_next_action->connect("pressed", callable_mp(this, &AgentDock::_use_workbench_next_step));
	workbench_next_box->add_child(workbench_next_action);

	Ref<StyleBoxEmpty> workbench_empty_log_style;
	workbench_empty_log_style.instantiate();
	workbench_task_log->set_focus_mode(Control::FOCUS_NONE);
	workbench_team_log->set_focus_mode(Control::FOCUS_NONE);
	workbench_queue_log->set_focus_mode(Control::FOCUS_NONE);
	workbench_activity_log->set_focus_mode(Control::FOCUS_NONE);
	workbench_next_log->set_focus_mode(Control::FOCUS_NONE);
	workbench_task_log->add_theme_style_override("normal", workbench_empty_log_style);
	workbench_team_log->add_theme_style_override("normal", workbench_empty_log_style);
	workbench_queue_log->add_theme_style_override("normal", workbench_empty_log_style);
	workbench_activity_log->add_theme_style_override("normal", workbench_empty_log_style);
	workbench_next_log->add_theme_style_override("normal", workbench_empty_log_style);

	PanelContainer *workbench_footer = memnew(PanelContainer);
	workbench_footer->set_name("WorkbenchFooter");
	Ref<StyleBoxFlat> footer_style = _agent_stylebox(kAgentBg, kAgentBorder, 0, 5, 0);
	footer_style->set_border_width(SIDE_TOP, 1);
	workbench_footer->add_theme_style_override("panel", footer_style);
	workbench_footer->set_custom_minimum_size(Size2(0, 34));
	workbench_surface->add_child(workbench_footer);

	HBoxContainer *workbench_footer_row = memnew(HBoxContainer);
	workbench_footer_row->add_theme_constant_override("separation", 6);
	workbench_footer->add_child(workbench_footer_row);

	workbench_footer_hint = memnew(Label);
	workbench_footer_hint->set_name("WorkbenchFooterHint");
	workbench_footer_hint->set_text(String::utf8("团队状态来自当前会话；返回对话可继续追加目标。"));
	workbench_footer_hint->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_footer_hint->set_clip_text(true);
	workbench_footer_hint->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_footer_hint->add_theme_font_size_override("font_size", 9);
	workbench_footer_hint->add_theme_color_override("font_color", kAgentMuted);
	workbench_footer_row->add_child(workbench_footer_hint);

	Button *workbench_chat = memnew(Button);
	workbench_chat->set_name("WorkbenchOpenChat");
	workbench_chat->set_text(String::utf8("回到对话追加目标"));
	workbench_chat->set_focus_mode(Control::FOCUS_ALL);
	workbench_chat->add_theme_font_size_override("font_size", 9);
	workbench_chat->connect("pressed", callable_mp(this, &AgentDock::_close_workbench));
	workbench_footer_row->add_child(workbench_chat);

	workbench_queue_menu = memnew(PopupMenu);
	workbench_queue_menu->set_name("WorkbenchQueueMenu");
	workbench_queue_menu->add_item(String::utf8("查看详情"), 0);
	workbench_queue_menu->add_item(String::utf8("上移"), 1);
	workbench_queue_menu->add_item(String::utf8("下移"), 2);
	workbench_queue_menu->add_separator();
	workbench_queue_menu->add_item(String::utf8("取消任务"), 3);
	workbench_queue_menu->connect("id_pressed", callable_mp(this, &AgentDock::_on_workbench_queue_menu));
	workbench_surface->add_child(workbench_queue_menu);

	workbench_row_details = memnew(AcceptDialog);
	workbench_row_details->set_name("WorkbenchRowDetails");
	workbench_row_details->set_title(String::utf8("工作台详情"));
	workbench_row_details->set_min_size(Size2i(460, 300));
	workbench_row_details->add_cancel_button(String::utf8("关闭"));
	workbench_surface->add_child(workbench_row_details);

	workbench_row_details_text = memnew(RichTextLabel);
	workbench_row_details_text->set_name("WorkbenchRowDetailsText");
	workbench_row_details_text->set_selection_enabled(true);
	workbench_row_details_text->set_custom_minimum_size(Size2(420, 240));
	workbench_row_details_text->add_theme_font_size_override("normal_font_size", 11);
	workbench_row_details_text->add_theme_color_override("default_color", kAgentText);
	workbench_row_details->add_child(workbench_row_details_text);

	// Settings dialog.
	settings_dialog = memnew(AcceptDialog);
	settings_dialog->set_name("LLMSettings");
	settings_dialog->set_title(TTR("Model Settings"));
	settings_dialog->get_ok_button()->set_text(TTR("Save"));
	settings_dialog->add_cancel_button(TTR("Cancel"));
	settings_dialog->connect("confirmed", callable_mp(this, &AgentDock::_save_settings));
	add_child(settings_dialog);

	provider_model_request = memnew(HTTPRequest);
	provider_model_request->set_name("LLMModelRequest");
	provider_model_request->set_timeout(15.0);
	provider_model_request->connect("request_completed", callable_mp(this, &AgentDock::_on_provider_models_fetched));
	add_child(provider_model_request);

	provider_chat_request = memnew(HTTPRequest);
	provider_chat_request->set_name("LLMChatTestRequest");
	provider_chat_request->set_timeout(30.0);
	provider_chat_request->connect("request_completed", callable_mp(this, &AgentDock::_on_provider_chat_tested));
	add_child(provider_chat_request);

	settings_tabs = memnew(TabContainer);
	settings_tabs->set_name("LLMSettingsTabs");
	settings_tabs->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	settings_tabs->set_custom_minimum_size(Size2(0, 540));
	settings_dialog->add_child(settings_tabs);

	auto make_settings_page = [this](const String &p_title) -> VBoxContainer * {
		ScrollContainer *scroll = memnew(ScrollContainer);
		scroll->set_name(p_title + "Page");
		scroll->set_v_size_flags(Control::SIZE_EXPAND_FILL);
		settings_tabs->add_child(scroll);
		VBoxContainer *page = memnew(VBoxContainer);
		page->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		page->add_theme_constant_override("separation", 6);
		scroll->add_child(page);
		// TabContainer's content index includes its internal TabBar, so the
		// just-added page is always the last tab, not the child index.
		settings_tabs->set_tab_title(settings_tabs->get_tab_count() - 1, p_title);
		return page;
	};

	VBoxContainer *model_box = make_settings_page(TTR("Model"));
	VBoxContainer *chat_box = make_settings_page(TTR("Chat"));
	VBoxContainer *advanced_box = make_settings_page(TTR("Mode & Cache"));

	Label *model_hint = memnew(Label);
	model_hint->set_text(TTR("Built-in provider catalog, or Custom Endpoint for any OpenAI / Anthropic-compatible service."));
	model_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	model_hint->add_theme_font_size_override("font_size", 11);
	model_hint->set_modulate(Color(1, 1, 1, 0.65f));
	model_box->add_child(model_hint);

	HBoxContainer *provider_row = memnew(HBoxContainer);
	provider_row->set_name("LLMProviderRow");
	provider_row->add_theme_constant_override("separation", 8);
	Label *provider_label = memnew(Label);
	provider_label->set_text(TTR("Provider"));
	provider_label->set_custom_minimum_size(Size2(48, 0));
	provider_row->add_child(provider_label);

	provider_select = memnew(OptionButton);
	provider_select->set_name("LLMProvider");
	provider_select->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	const Vector<LlmProviderInfo> &providers = llm_provider_catalog();
	for (int i = 0; i < providers.size(); i++) {
		provider_select->add_item(providers[i].label);
		provider_select->set_item_metadata(i, providers[i].id);
	}
	provider_select->add_item(TTR("Custom Endpoint"));
	provider_select->set_item_metadata(provider_select->get_item_count() - 1, "custom");
	provider_select->connect("item_selected", callable_mp(this, &AgentDock::_on_provider_changed));
	provider_row->add_child(provider_select);

	Label *style_label = memnew(Label);
	style_label->set_text(TTR("Protocol"));
	style_label->set_custom_minimum_size(Size2(40, 0));
	provider_row->add_child(style_label);
	provider_api_style_select = memnew(OptionButton);
	provider_api_style_select->set_name("LLMProviderApiStyle");
	provider_api_style_select->add_item(TTR("OpenAI Compatible"));
	provider_api_style_select->add_item(TTR("Anthropic Messages"));
	provider_api_style_select->set_custom_minimum_size(Size2(180, 0));
	provider_api_style_select->set_tooltip_text(TTR("The protocol is fixed for built-in providers; Custom Endpoint can use OpenAI-compatible or Anthropic Messages."));
	provider_api_style_select->connect("item_selected", callable_mp(this, &AgentDock::_on_provider_style_changed));
	provider_row->add_child(provider_api_style_select);
	model_box->add_child(provider_row);

	Label *provider_endpoint_label = memnew(Label);
	provider_endpoint_label->set_text(TTR("Endpoint (base URL or full URL)"));
	provider_endpoint_label->set_tooltip_text(TTR("A base URL ending at /v1 is enough; pasting a full /chat/completions or /messages URL is normalized on save."));
	model_box->add_child(provider_endpoint_label);

	provider_endpoint_edit = memnew(LineEdit);
	provider_endpoint_edit->set_name("LLMProviderEndpoint");
	provider_endpoint_edit->set_placeholder("https://api.openai.com/v1");
	provider_endpoint_edit->set_tooltip_text(TTR("The editor appends the chat and model-catalog paths automatically; pasting a full chat URL is normalized back to the base URL."));
	provider_endpoint_edit->connect("text_changed", callable_mp(this, &AgentDock::_on_provider_endpoint_changed));
	model_box->add_child(provider_endpoint_edit);

	provider_endpoint_hint = memnew(Label);
	provider_endpoint_hint->set_name("LLMEndpointHint");
	provider_endpoint_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	provider_endpoint_hint->add_theme_font_size_override("font_size", 11);
	provider_endpoint_hint->set_modulate(Color(0.6f, 0.78f, 1.0f, 0.85f));
	model_box->add_child(provider_endpoint_hint);

	Label *provider_key_label = memnew(Label);
	provider_key_label->set_text(TTR("API Key"));
	model_box->add_child(provider_key_label);

	provider_key_edit = memnew(LineEdit);
	provider_key_edit->set_name("LLMProviderKey");
	provider_key_edit->set_secret(true);
	provider_key_edit->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	provider_key_edit->connect("text_changed", callable_mp(this, &AgentDock::_on_provider_key_changed));
	model_box->add_child(provider_key_edit);

	provider_key_status = memnew(Label);
	provider_key_status->set_name("LLMProviderKeyStatus");
	provider_key_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	provider_key_status->add_theme_font_size_override("font_size", 11);
	provider_key_status->set_modulate(Color(1, 0.72f, 0.35f));
	model_box->add_child(provider_key_status);

	provider_key_required_check = memnew(CheckButton);
	provider_key_required_check->set_name("LLMKeyRequired");
	provider_key_required_check->set_text(TTR("This endpoint does not require an API key (local service)"));
	provider_key_required_check->set_tooltip_text(TTR("Only shown for Custom Endpoint; built-in provider key requirements come from the catalog."));
	provider_key_required_check->set_visible(false);
	provider_key_required_check->connect("toggled", callable_mp(this, &AgentDock::_on_provider_key_required_toggled));
	model_box->add_child(provider_key_required_check);

	provider_env_hint = memnew(Label);
	provider_env_hint->set_name("LLMProviderEnvHint");
	provider_env_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	provider_env_hint->add_theme_font_size_override("font_size", 11);
	provider_env_hint->set_modulate(Color(1, 1, 1, 0.55f));
	model_box->add_child(provider_env_hint);

	provider_advanced_toggle = memnew(CheckButton);
	provider_advanced_toggle->set_name("LLMProviderAdvancedToggle");
	provider_advanced_toggle->set_text(TTR("Advanced Settings"));
	provider_advanced_toggle->set_tooltip_text(TTR("Fallback model and retry policy; most users can keep the defaults"));
	provider_advanced_toggle->connect("toggled", callable_mp(this, &AgentDock::_toggle_provider_advanced));
	model_box->add_child(provider_advanced_toggle);

	provider_advanced_box = memnew(VBoxContainer);
	provider_advanced_box->set_name("LLMProviderAdvanced");
	provider_advanced_box->add_theme_constant_override("separation", 6);
	provider_advanced_box->set_visible(false);
	model_box->add_child(provider_advanced_box);

	Label *fallback_label = memnew(Label);
	fallback_label->set_text(TTR("Fallback Model (optional)"));
	provider_advanced_box->add_child(fallback_label);
	fallback_edit = memnew(LineEdit);
	fallback_edit->set_name("LLMFallbackModel");
	fallback_edit->set_placeholder(TTR("Retry once if the primary model connection/request fails"));
	fallback_edit->set_tooltip_text(TTR("Fallback model name under the same endpoint; leave empty to disable fallback"));
	provider_advanced_box->add_child(fallback_edit);

	Label *retry_label = memnew(Label);
	retry_label->set_text(TTR("Retry Policy"));
	provider_advanced_box->add_child(retry_label);

	retry_policy_select = memnew(OptionButton);
	retry_policy_select->set_name("LLMRetryPolicy");
	retry_policy_select->add_item(TTR("Default (transient errors only)"), 0);
	retry_policy_select->add_item(TTR("Always (retry same or fallback model)"), 1);
	retry_policy_select->add_item(TTR("Off (no retry on failure)"), 2);
	retry_policy_select->set_tooltip_text(TTR("Only affects connection/streaming failures before the first chunk; requests are not replayed after content arrives"));
	provider_advanced_box->add_child(retry_policy_select);

	HSeparator *provider_separator = memnew(HSeparator);
	model_box->add_child(provider_separator);

	HBoxContainer *model_summary = memnew(HBoxContainer);
	model_summary->set_name("LLMModelSummary");
	model_summary->add_theme_constant_override("separation", 6);
	Label *default_model_caption = memnew(Label);
	default_model_caption->set_text(TTR("Default Model"));
	model_summary->add_child(default_model_caption);
	default_model_label = memnew(Label);
	default_model_label->set_name("LLMDefaultModel");
	default_model_label->set_text(TTR("Not configured"));
	default_model_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	default_model_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	default_model_label->set_tooltip_text(TTR("Chat view can switch models per session from the current provider's catalog."));
	default_model_label->add_theme_color_override("font_color", kAgentMuted);
	model_summary->add_child(default_model_label);
	manage_models_button = memnew(Button);
	manage_models_button->set_name("LLMManageModels");
	manage_models_button->set_text(TTR("Manage Models..."));
	manage_models_button->set_tooltip_text(TTR("Fetch server models, add model IDs manually, test chat"));
	manage_models_button->connect("pressed", callable_mp(this, &AgentDock::_open_models_dialog));
	model_summary->add_child(manage_models_button);
	model_box->add_child(model_summary);

	Label *model_summary_hint = memnew(Label);
	model_summary_hint->set_text(TTR("Settings only handle connectivity; switch models per chat above the composer."));
	model_summary_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	model_summary_hint->add_theme_font_size_override("font_size", 10);
	model_summary_hint->add_theme_color_override("font_color", kAgentMuted);
	model_box->add_child(model_summary_hint);

	models_dialog = memnew(AcceptDialog);
	models_dialog->set_name("LLMModelsDialog");
	models_dialog->set_title(TTR("Manage Models"));
	models_dialog->set_wrap_controls(false);
	models_dialog->get_ok_button()->set_text(TTR("Close"));
	models_dialog->set_min_size(Size2i(560, 480));
	add_child(models_dialog);

	VBoxContainer *models_box = memnew(VBoxContainer);
	models_box->set_custom_minimum_size(Size2(520, 410));
	models_box->add_theme_constant_override("separation", 6);
	models_dialog->add_child(models_box);

	Label *models_hint = memnew(Label);
	models_hint->set_text(TTR("Fetching models replaces the list with the server catalog; manually added IDs are kept. Save settings to make the selected model the default."));
	models_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	models_hint->add_theme_font_size_override("font_size", 10);
	models_hint->add_theme_color_override("font_color", kAgentMuted);
	models_box->add_child(models_hint);

	HBoxContainer *model_header = memnew(HBoxContainer);
	model_header->set_name("LLMModelHeader");
	Label *model_catalog_label = memnew(Label);
	model_catalog_label->set_text(TTR("Model Catalog"));
	model_catalog_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	model_header->add_child(model_catalog_label);
	provider_fetch_models = memnew(Button);
	provider_fetch_models->set_name("LLMFetchModels");
	provider_fetch_models->set_text(TTR("Fetch Models"));
	provider_fetch_models->set_tooltip_text(TTR("Request /models with the current base URL and key; on success, replace the catalog with server models"));
	provider_fetch_models->set_flat(true);
	provider_fetch_models->connect("pressed", callable_mp(this, &AgentDock::_fetch_provider_models));
	model_header->add_child(provider_fetch_models);
	provider_test_chat = memnew(Button);
	provider_test_chat->set_name("LLMTestChat");
	provider_test_chat->set_text(TTR("Test Chat"));
	provider_test_chat->set_tooltip_text(TTR("Send a minimal request to the current chat endpoint to verify the URL, key, and model"));
	provider_test_chat->set_flat(true);
	provider_test_chat->connect("pressed", callable_mp(this, &AgentDock::_test_provider_chat));
	model_header->add_child(provider_test_chat);
	models_box->add_child(model_header);

	provider_model_status = memnew(Label);
	provider_model_status->set_name("LLMModelStatus");
	provider_model_status->set_text(TTR("Select a model, or enter a model ID"));
	provider_model_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	provider_model_status->add_theme_font_size_override("font_size", 11);
	provider_model_status->set_modulate(Color(1, 1, 1, 0.65f));
	models_box->add_child(provider_model_status);

	PanelContainer *model_panel = memnew(PanelContainer);
	model_panel->set_name("LLMModelPanel");
	Ref<StyleBoxFlat> model_panel_style;
	model_panel_style.instantiate();
	model_panel_style->set_bg_color(Color(0.12f, 0.13f, 0.16f, 0.55f));
	model_panel_style->set_border_color(Color(1, 1, 1, 0.16f));
	model_panel_style->set_border_width_all(1);
	model_panel_style->set_corner_radius_all(3);
	model_panel_style->set_content_margin_all(4);
	model_panel->add_theme_style_override("panel", model_panel_style);
	models_box->add_child(model_panel);

	provider_model_list = memnew(ItemList);
	provider_model_list->set_name("LLMModelList");
	provider_model_list->set_custom_minimum_size(Size2(0, 190));
	provider_model_list->set_select_mode(ItemList::SELECT_SINGLE);
	provider_model_list->set_allow_reselect(true);
	provider_model_list->set_tooltip_text(TTR("Select a model; when none is selected, the model ID below is used"));
	provider_model_list->connect("item_selected", callable_mp(this, &AgentDock::_on_provider_model_selected));
	model_panel->add_child(provider_model_list);

	HBoxContainer *add_model_row = memnew(HBoxContainer);
	add_model_row->set_name("LLMAddModelRow");
	add_model_row->add_theme_constant_override("separation", 6);
	Label *model_id_label = memnew(Label);
	model_id_label->set_text(TTR("Model ID"));
	add_model_row->add_child(model_id_label);
	provider_new_model_edit = memnew(LineEdit);
	provider_new_model_edit->set_name("LLMNewModel");
	provider_new_model_edit->set_placeholder(TTR("Select from the list, or enter e.g. gpt-4o"));
	provider_new_model_edit->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	add_model_row->add_child(provider_new_model_edit);
	provider_add_model_confirm = memnew(Button);
	provider_add_model_confirm->set_name("LLMAddModelConfirm");
	provider_add_model_confirm->set_text(TTR("Use"));
	provider_add_model_confirm->set_tooltip_text(TTR("Add the entered model ID to the catalog and select it"));
	provider_add_model_confirm->connect("pressed", callable_mp(this, &AgentDock::_add_provider_model));
	add_model_row->add_child(provider_add_model_confirm);
	models_box->add_child(add_model_row);

	VBoxContainer *settings_box = chat_box;

	Label *steps_label = memnew(Label);
	steps_label->set_text(TTR("Max Steps"));
	settings_box->add_child(steps_label);
	steps_spin = memnew(SpinBox);
	steps_spin->set_name("LLMSteps");
	steps_spin->set_min(1);
	steps_spin->set_max(64);
	steps_spin->set_step(1);
	steps_spin->set_value(8);
	settings_box->add_child(steps_spin);

	Label *context_label = memnew(Label);
	context_label->set_text(TTR("Context Budget (tokens)"));
	settings_box->add_child(context_label);
	context_spin = memnew(SpinBox);
	context_spin->set_name("LLMContextBudget");
	context_spin->set_min(1024);
	context_spin->set_max(128000);
	context_spin->set_step(1024);
	context_spin->set_value(12000);
	settings_box->add_child(context_spin);

	Label *vision_label = memnew(Label);
	vision_label->set_text(TTR("Visual Evidence"));
	settings_box->add_child(vision_label);

	vision_select = memnew(OptionButton);
	vision_select->set_name("LLMVision");
	vision_select->add_item(TTR("Auto (send tool screenshots per model capabilities)"), 0);
	vision_select->add_item(TTR("Always (send even if capabilities do not declare vision)"), 1);
	vision_select->add_item(TTR("Off (do not send images to the model)"), 2);
	vision_select->set_tooltip_text(TTR("Controls whether tool screenshots are sent as image content; off saves tokens but the model cannot see the screen"));
	settings_box->add_child(vision_select);

	Label *vision_hint = memnew(Label);
	vision_hint->set_text(TTR("Auto follows the model capability table; Always ignores the vision flag; this switch only controls the send policy."));
	vision_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	vision_hint->add_theme_font_size_override("font_size", 11);
	vision_hint->set_modulate(Color(1, 1, 1, 0.65f));
	settings_box->add_child(vision_hint);

	Label *images_label = memnew(Label);
	images_label->set_text(TTR("Max Images per Step"));
	settings_box->add_child(images_label);
	images_spin = memnew(SpinBox);
	images_spin->set_name("LLMMaxImages");
	images_spin->set_min(0);
	images_spin->set_max(8);
	images_spin->set_step(1);
	images_spin->set_value(4);
	images_spin->set_tooltip_text(TTR("Maximum tool screenshots attached to one step; 0 disables images without changing the vision switch"));
	settings_box->add_child(images_spin);

	Label *turn_images_label = memnew(Label);
	turn_images_label->set_text(TTR("Max Images per Turn"));
	settings_box->add_child(turn_images_label);
	turn_images_spin = memnew(SpinBox);
	turn_images_spin->set_name("LLMImagesPerTurn");
	turn_images_spin->set_min(0);
	turn_images_spin->set_max(64);
	turn_images_spin->set_step(1);
	turn_images_spin->set_value(0);
	turn_images_spin->set_tooltip_text(TTR("Maximum tool screenshots across all steps of one prompt; 0 means unlimited, bounded only by the per-step limit"));
	settings_box->add_child(turn_images_spin);

	Label *rate_label = memnew(Label);
	rate_label->set_text(TTR("Max Requests per Minute"));
	settings_box->add_child(rate_label);
	rate_spin = memnew(SpinBox);
	rate_spin->set_name("LLMMaxRequests");
	rate_spin->set_min(0);
	rate_spin->set_max(120);
	rate_spin->set_step(1);
	rate_spin->set_value(0);
	rate_spin->set_tooltip_text(TTR("Maximum model requests per session per minute; 0 means unlimited; over the limit the request waits in a rate-limited state"));
	settings_box->add_child(rate_spin);

	Label *budget_label = memnew(Label);
	budget_label->set_text(TTR("Session Cost Budget (USD, 0 = unlimited)"));
	settings_box->add_child(budget_label);
	session_budget_spin = memnew(SpinBox);
	session_budget_spin->set_name("LLMSessionBudget");
	session_budget_spin->set_min(0);
	session_budget_spin->set_max(1000);
	session_budget_spin->set_step(0.01);
	session_budget_spin->set_value(0);
	session_budget_spin->set_tooltip_text(TTR("Estimates cost from input/output prices; once the limit is reached, the next request is blocked without discarding received answers"));
	settings_box->add_child(session_budget_spin);

	settings_box = advanced_box;

	Label *cache_label = memnew(Label);
	cache_label->set_text(TTR("Model Response Cache"));
	settings_box->add_child(cache_label);

	cache_check = memnew(CheckBox);
	cache_check->set_name("LLMCacheEnabled");
	cache_check->set_text(TTR("Enable exact-request cache"));
	cache_check->set_tooltip_text(TTR("Only caches final answers with no tool calls and no images; hits require the same endpoint, key, and request body"));
	settings_box->add_child(cache_check);

	Label *cache_ttl_label = memnew(Label);
	cache_ttl_label->set_text(TTR("Cache TTL (seconds, 0 = never expires)"));
	settings_box->add_child(cache_ttl_label);
	cache_ttl_spin = memnew(SpinBox);
	cache_ttl_spin->set_name("LLMCacheTTL");
	cache_ttl_spin->set_min(0);
	cache_ttl_spin->set_max(86400);
	cache_ttl_spin->set_step(30);
	cache_ttl_spin->set_value(300);
	settings_box->add_child(cache_ttl_spin);

	Label *cache_entries_label = memnew(Label);
	cache_entries_label->set_text(TTR("Max Cache Entries"));
	settings_box->add_child(cache_entries_label);
	cache_entries_spin = memnew(SpinBox);
	cache_entries_spin->set_name("LLMCacheEntries");
	cache_entries_spin->set_min(0);
	cache_entries_spin->set_max(256);
	cache_entries_spin->set_step(1);
	cache_entries_spin->set_value(32);
	settings_box->add_child(cache_entries_spin);

	cache_status = memnew(Label);
	cache_status->set_name("LLMCacheStats");
	cache_status->set_text(TTR("Cache: disabled"));
	cache_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	cache_status->add_theme_font_size_override("font_size", 11);
	cache_status->set_modulate(Color(1, 1, 1, 0.72f));
	settings_box->add_child(cache_status);

	Button *cache_clear = memnew(Button);
	cache_clear->set_name("LLMCacheClear");
	cache_clear->set_text(TTR("Clear Response Cache"));
	cache_clear->set_tooltip_text(TTR("Discard all cached answers immediately; model settings are unchanged"));
	cache_clear->connect("pressed", callable_mp(this, &AgentDock::_clear_llm_cache));
	settings_box->add_child(cache_clear);

	capability_status = memnew(Label);
	capability_status->set_name("LLMCapabilities");
	capability_status->set_text(TTR("Model capabilities: not declared"));
	capability_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	capability_status->add_theme_font_size_override("font_size", 11);
	capability_status->set_modulate(Color(1, 1, 1, 0.72f));
	capability_status->set_tooltip_text(TTR("From the model capability table; when tool capability is off, requests omit tool descriptions"));
	settings_box->add_child(capability_status);

	Label *work_mode_label = memnew(Label);
	work_mode_label->set_text(TTR("Work Mode (team and roles)"));
	settings_box->add_child(work_mode_label);

	work_mode_select = memnew(OptionButton);
	work_mode_select->set_name("WorkMode");
	work_mode_select->add_item(TTR("Game Development (gameplay, levels, narrative, art, QA)"), 0);
	work_mode_select->add_item(TTR("Engine Development (source, rendering, physics, build, patches)"), 1);
	work_mode_select->add_item(TTR("Project Policy (follow .agent/team_policy.json)"), 2);
	settings_box->add_child(work_mode_select);

	Label *work_mode_hint = memnew(Label);
	work_mode_hint->set_text(TTR("Mode determines team roles, responsibilities, and work prompts; the tier separately controls write access. Switching modes resets every session's current role to that mode's default lead."));
	work_mode_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	work_mode_hint->add_theme_font_size_override("font_size", 11);
	work_mode_hint->set_modulate(Color(1, 1, 1, 0.65f));
	settings_box->add_child(work_mode_hint);

	Label *tier_label = memnew(Label);
	tier_label->set_text(TTR("Agent permissions for this editor session"));
	settings_box->add_child(tier_label);

	tier_select = memnew(OptionButton);
	tier_select->set_name("LLMTier");
	tier_select->add_item(TTR("Read-only"), 0);
	tier_select->add_item(TTR("Writable (each tool write needs approval)"), 1);
	tier_select->add_item(TTR("Dangerous (runtime control / input injection)"), 2);
	tier_select->add_item(TTR("Full (no confirmation; subagents also full)"), 3);
	settings_box->add_child(tier_select);

	Label *tier_hint = memnew(Label);
	tier_hint->set_text(TTR("Full mode skips write confirmation and team approval and gives subagents all tools; applies only to this editor process."));
	tier_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	tier_hint->add_theme_font_size_override("font_size", 11);
	tier_hint->set_modulate(Color(1, 1, 1, 0.65f));
	settings_box->add_child(tier_hint);

	Label *team_label = memnew(Label);
	team_label->set_text(TTR("Team Policy (project-level)"));
	settings_box->add_child(team_label);

	team_policy_reload = memnew(Button);
	team_policy_reload->set_name("TeamPolicyReload");
	team_policy_reload->set_text(TTR("Reload Project Policy (switch to Project Policy mode)"));
	team_policy_reload->set_tooltip_text(TTR("Read .agent/team_policy.json and switch work mode to Project Policy; if the file is invalid, all tools are denied"));
	team_policy_reload->connect("pressed", callable_mp(this, &AgentDock::_reload_team_policy));
	settings_box->add_child(team_policy_reload);

	Label *team_hint = memnew(Label);
	team_hint->set_text(TTR("When Work Mode is Project Policy, roles decide which tools this session can see and run; deny overrides allow, and tools not matched by an allow rule are denied by default."));
	team_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	team_hint->add_theme_font_size_override("font_size", 11);
	team_hint->set_modulate(Color(1, 1, 1, 0.65f));
	settings_box->add_child(team_hint);

	// Session rename dialog. Enter submits as well as the OK button, so the
	// Workbench stays usable from the keyboard.
	rename_dialog = memnew(AcceptDialog);
	rename_dialog->set_name("ChatRenameDialog");
	rename_dialog->set_title(TTR("Rename Session"));
	rename_dialog->get_ok_button()->set_text(TTR("Save"));
	rename_dialog->connect("confirmed", callable_mp(this, &AgentDock::_apply_rename_chat));
	add_child(rename_dialog);

	VBoxContainer *rename_box = memnew(VBoxContainer);
	rename_box->add_theme_constant_override("separation", 4);
	rename_dialog->add_child(rename_box);

	Label *rename_label = memnew(Label);
	rename_label->set_text(TTR("Session Title"));
	rename_box->add_child(rename_label);

	rename_edit = memnew(LineEdit);
	rename_edit->set_name("ChatRenameInput");
	rename_edit->set_placeholder(TTR("Enter a session title"));
	rename_edit->connect("text_submitted", callable_mp(this, &AgentDock::_apply_rename_chat).unbind(1));
	rename_box->add_child(rename_edit);

	delete_dialog = memnew(ConfirmationDialog);
	delete_dialog->set_name("ChatDeleteDialog");
	delete_dialog->set_title(TTR("Delete Session"));
	delete_dialog->get_ok_button()->set_text(TTR("Delete"));
	delete_dialog->connect("confirmed", callable_mp(this, &AgentDock::_apply_delete_chat));
	add_child(delete_dialog);

	clear_finished_dialog = memnew(ConfirmationDialog);
	clear_finished_dialog->set_name("ChatClearFinishedDialog");
	clear_finished_dialog->set_title(TTR("Clear Finished Sessions"));
	clear_finished_dialog->get_ok_button()->set_text(TTR("Clear All"));
	clear_finished_dialog->connect("confirmed", callable_mp(this, &AgentDock::_apply_clear_finished_chats));
	add_child(clear_finished_dialog);

	card_dialog = memnew(AcceptDialog);
	card_dialog->set_name("CardDetailsDialog");
	card_dialog->set_title(TTR("Card Details"));
	card_dialog->get_ok_button()->set_text(TTR("Close"));
	add_child(card_dialog);

	VBoxContainer *card_box = memnew(VBoxContainer);
	card_box->add_theme_constant_override("separation", 4);
	card_dialog->add_child(card_box);

	card_detail = memnew(RichTextLabel);
	card_detail->set_name("CardDetailsText");
	card_detail->set_selection_enabled(true);
	card_detail->set_custom_minimum_size(Size2(520, 320));
	card_detail->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	card_box->add_child(card_detail);

	card_retry_edit = memnew(Button);
	card_retry_edit->set_name("CardRetryEdit");
	card_retry_edit->set_text(TTR("Edit Arguments and Retry"));
	card_retry_edit->set_focus_mode(Control::FOCUS_ALL);
	card_retry_edit->set_tooltip_text(TTR("Edit the arguments of this failed call and run it again"));
	card_retry_edit->set_visible(false);
	card_retry_edit->connect("pressed", callable_mp(this, &AgentDock::_open_retry_editor));
	card_box->add_child(card_retry_edit);

	retry_dialog = memnew(AcceptDialog);
	retry_dialog->set_name("ToolRetryDialog");
	retry_dialog->set_title(TTR("Edit Tool Arguments"));
	retry_dialog->get_ok_button()->set_text(TTR("Close"));
	add_child(retry_dialog);

	VBoxContainer *retry_box = memnew(VBoxContainer);
	retry_box->add_theme_constant_override("separation", 6);
	retry_dialog->add_child(retry_box);

	Label *retry_hint = memnew(Label);
	retry_hint->set_text(TTR("Arguments must be an object. Only edit the arguments, not the tool name or call ID."));
	retry_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	retry_box->add_child(retry_hint);

	retry_args_edit = memnew(TextEdit);
	retry_args_edit->set_name("ToolRetryArgs");
	retry_args_edit->set_custom_minimum_size(Size2(540, 220));
	retry_args_edit->set_line_wrapping_mode(TextEdit::LINE_WRAPPING_BOUNDARY);
	retry_box->add_child(retry_args_edit);

	retry_status = memnew(Label);
	retry_status->set_name("ToolRetryStatus");
	retry_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	retry_status->set_modulate(Color(0.95f, 0.55f, 0.45f));
	retry_box->add_child(retry_status);

	Button *retry_submit = memnew(Button);
	retry_submit->set_name("ToolRetrySubmit");
	retry_submit->set_text(TTR("Retry"));
	retry_submit->set_focus_mode(Control::FOCUS_ALL);
	retry_submit->connect("pressed", callable_mp(this, &AgentDock::_submit_retry_args));
	retry_box->add_child(retry_submit);

	// Artifact drop target is a full-dock, drag-only layer. It is invisible
	// until a node/file/property/resource drag enters the editor, so it never
	// blocks normal clicks or text drops; when it is visible, the whole dock is
	// one large "drop to attach" surface.
	artifact_drop_overlay = memnew(Control);
	artifact_drop_overlay->set_name("ArtifactDropOverlay");
	artifact_drop_overlay->set_as_top_level(true);
	artifact_drop_overlay->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	artifact_drop_overlay->set_drag_forwarding(Callable(),
			callable_mp(this, &AgentDock::_can_drop_artifact),
			callable_mp(this, &AgentDock::_drop_artifact));
	artifact_drop_overlay->set_visible(false);
	add_child(artifact_drop_overlay);

	artifact_drop_panel = memnew(PanelContainer);
	artifact_drop_panel->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	artifact_drop_overlay->add_child(artifact_drop_panel);
	artifact_drop_panel->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	Ref<StyleBoxFlat> drop_style = _agent_stylebox(
			Color(kAgentPanel2.r, kAgentPanel2.g, kAgentPanel2.b, 0.985f),
			kAgentAccent, 8, 18, 2);
	artifact_drop_panel->add_theme_style_override("panel", drop_style);

	CenterContainer *drop_center = memnew(CenterContainer);
	drop_center->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	artifact_drop_panel->add_child(drop_center);

	VBoxContainer *drop_box = memnew(VBoxContainer);
	drop_box->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	drop_box->add_theme_constant_override("separation", 5);
	drop_center->add_child(drop_box);

	artifact_drop_icon = memnew(Label);
	artifact_drop_icon->set_text(String::utf8("↓"));
	artifact_drop_icon->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	artifact_drop_icon->add_theme_font_size_override("font_size", 28);
	artifact_drop_icon->add_theme_color_override("font_color", kAgentAccent);
	drop_box->add_child(artifact_drop_icon);

	artifact_drop_title = memnew(Label);
	artifact_drop_title->set_text(String::utf8("把节点 / 文件 / 资源 / 参数交给智能体"));
	artifact_drop_title->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	artifact_drop_title->add_theme_font_size_override("font_size", 16);
	artifact_drop_title->add_theme_color_override("font_color", kAgentText);
	drop_box->add_child(artifact_drop_title);

	artifact_drop_detail = memnew(Label);
	artifact_drop_detail->set_text(String::utf8("松开后填入输入框，不会自动发送"));
	artifact_drop_detail->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	artifact_drop_detail->add_theme_font_size_override("font_size", 11);
	artifact_drop_detail->add_theme_color_override("font_color", kAgentMuted);
	drop_box->add_child(artifact_drop_detail);

	artifact_drop_preview = memnew(Label);
	artifact_drop_preview->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	artifact_drop_preview->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	artifact_drop_preview->set_custom_minimum_size(Size2(380, 0));
	artifact_drop_preview->add_theme_font_size_override("font_size", 11);
	artifact_drop_preview->add_theme_color_override("font_color",
			Color(kAgentText.r, kAgentText.g, kAgentText.b, 0.78f));
	artifact_drop_preview->hide();
	drop_box->add_child(artifact_drop_preview);

	// G199 history drawer: a real left overlay instead of a strip that pushes
	// the conversation down. The scrim closes on click; the drawer keeps the
	// existing session controls, which continue to be the single source of
	// truth for switching, renaming and deleting chats.
	history_overlay = memnew(Control);
	history_overlay->set_name("ChatHistoryOverlay");
	history_overlay->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	history_overlay->set_visible(false);
	add_child(history_overlay);

	history_scrim = memnew(ColorRect);
	history_scrim->set_name("ChatHistoryScrim");
	history_scrim->set_color(Color(0, 0, 0, 0.52f));
	history_scrim->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	history_scrim->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	history_scrim->connect("gui_input", callable_mp(this, &AgentDock::_on_history_scrim_input));
	history_overlay->add_child(history_scrim);

	history_drawer = memnew(PanelContainer);
	history_drawer->set_name("ChatHistoryDrawer");
	Ref<StyleBoxFlat> drawer_style = _agent_stylebox(kAgentPanel, kAgentBorder, 0, 8, 0);
	drawer_style->set_border_width(SIDE_RIGHT, 1);
	history_drawer->add_theme_style_override("panel", drawer_style);
	history_drawer->set_anchors_preset(Control::PRESET_LEFT_WIDE);
	history_drawer->set_offset(SIDE_LEFT, 0);
	history_drawer->set_offset(SIDE_TOP, 0);
	history_drawer->set_offset(SIDE_BOTTOM, 0);
	history_drawer->set_offset(SIDE_RIGHT, 460);
	history_drawer->set_custom_minimum_size(Size2(400, 420));
	history_overlay->add_child(history_drawer);

	chat_sidebar_panel->reparent(history_drawer);
	chat_sidebar_panel->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	chat_sidebar_panel->set_visible(false);

	EditorNode *editor_node = EditorNode::get_singleton();
	if (editor_node != nullptr) {
		editor_node->connect("scene_changed", callable_mp(this, &AgentDock::_refresh_game_context));
		if (editor_node->get_editor_selection() != nullptr) {
			editor_node->get_editor_selection()->connect("selection_changed", callable_mp(this, &AgentDock::_refresh_game_context));
		}
	}
}

void AgentDock::_send_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || chat_input == nullptr) {
		return;
	}
	const String typed_prompt = chat_input->get_text().strip_edges();
	const String attachment_context = _composer_attachment_context();
	const Array attachment_files = _composer_attachment_files();
	const int rejected = _composer_attachment_rejected_count();
	if (typed_prompt.is_empty() && attachment_context.is_empty()) {
		if (rejected > 0) {
			chat_status->set_text(String::utf8("附件格式不支持，未发送；仅支持图片、PDF、WAV/MP3、MP4/WEBM/MOV。"));
		}
		return;
	}
	const String prompt = typed_prompt.is_empty()
			? attachment_context
			: (attachment_context.is_empty() ? typed_prompt : typed_prompt + "\n\n" + attachment_context);
	const Dictionary described = host->llm_describe();
	if (!bool(described.get("configured", false))) {
		// 不要打断对话：只在输入框上方提示，让用户自己点“设置”。
		// 自动弹出整页配置窗会遮住聊天，也让人不知道哪些是必填。
		chat_status->set_text(String::utf8("先配置模型：点“设置”填接口地址、模型名和接口密钥。"));
		return;
	}
	const Dictionary out = host->llm_ask(prompt, String(), attachment_files);
	if (!bool(out.get("ok", false))) {
		chat_view->push_color(Color(1, 0.45f, 0.45f));
		chat_view->add_text(vformat(String::utf8("\n[启动失败] %s: %s\n"),
				String(out.get("code", "error")), _error_message_label(String(out.get("message", "")))));
		chat_view->pop();
		return;
	}
	if (rejected > 0) {
		chat_status->set_text(vformat(String::utf8("已发送；忽略 %d 个不支持的附件。"), rejected));
	}
	chat_input->set_text(String());
	composer_attachment_data.clear();
	_rebuild_composer_attachments();
}

void AgentDock::_open_edit_message(int p_index) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || p_index < 0) {
		return;
	}
	if (edit_message_dialog == nullptr) {
		edit_message_dialog = memnew(ConfirmationDialog);
		edit_message_dialog->set_name("EditMessageDialog");
		edit_message_dialog->set_title(String::utf8("编辑并重发"));
		edit_message_dialog->set_ok_button_text(String::utf8("从这条重发"));
		edit_message_input = memnew(TextEdit);
		edit_message_input->set_name("EditMessageInput");
		edit_message_input->set_custom_minimum_size(Size2(520, 180));
		edit_message_input->set_line_wrapping_mode(TextEdit::LINE_WRAPPING_BOUNDARY);
		edit_message_dialog->add_child(edit_message_input);
		edit_message_dialog->connect("confirmed", callable_mp(this, &AgentDock::_confirm_edit_message));
		add_child(edit_message_dialog);
	}
	const Array history = host->llm_history();
	if (p_index >= history.size() || history[p_index].get_type() != Variant::DICTIONARY) {
		return;
	}
	const Dictionary message = history[p_index];
	if (String(message.get("role", "")) != "user") {
		return;
	}
	String text;
	const Variant content = message.get("content", Variant());
	if (content.get_type() == Variant::STRING) {
		text = String(content);
	} else if (content.get_type() == Variant::ARRAY) {
		const Array parts = content;
		for (int i = 0; i < parts.size(); i++) {
			if (parts[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary part = parts[i];
			if (String(part.get("type", "")) == "text") {
				if (!text.is_empty()) {
					text += "\n";
				}
				text += String(part.get("text", ""));
			}
		}
	}
	edit_message_index = p_index;
	edit_message_input->set_text(text);
	edit_message_dialog->popup_centered(Size2(560, 340));
	edit_message_input->grab_focus();
}

void AgentDock::_confirm_edit_message() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || edit_message_index < 0 || edit_message_input == nullptr) {
		return;
	}
	const String prompt = edit_message_input->get_text().strip_edges();
	if (prompt.is_empty()) {
		if (chat_status != nullptr) {
			chat_status->set_text(String::utf8("编辑后的消息不能为空。"));
		}
		return;
	}
	const Dictionary out = host->llm_fork(String(), edit_message_index, prompt, _composer_attachment_files());
	if (!bool(out.get("ok", false))) {
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(String::utf8("从这条重发失败：%s: %s"),
					String(out.get("code", "error")), _error_message_label(String(out.get("message", "")))));
		}
		return;
	}
	edit_message_index = -1;
	composer_attachment_data.clear();
	_rebuild_composer_attachments();
	if (edit_message_dialog != nullptr) {
		edit_message_dialog->hide();
	}
}

void AgentDock::_retry_failed_steps() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_retry_failed_tools();
	if (!bool(out.get("ok", false))) {
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(String::utf8("重试失败步骤失败：%s: %s"),
					String(out.get("code", "error")), _error_message_label(String(out.get("message", "")))));
		}
	}
}

void AgentDock::_retry_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_retry();
	if (!bool(out.get("ok", false))) {
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(String::utf8("重试失败：%s: %s"),
					String(out.get("code", "error")), _error_message_label(String(out.get("message", "")))));
		}
		return;
	}
	if (chat_status != nullptr) {
		chat_status->set_text(String::utf8("已重试上一条请求。"));
	}
}

void AgentDock::_retry_tool(const String &p_call_id) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_retry_tool(p_call_id);
	if (!bool(out.get("ok", false))) {
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(String::utf8("重试工具失败：%s: %s"),
					String(out.get("code", "error")), _error_message_label(String(out.get("message", "")))));
		}
		return;
	}
	if (chat_status != nullptr) {
		chat_status->set_text(String::utf8("已重新执行失败的工具。"));
	}
}

void AgentDock::_open_retry_editor() {
	if (retry_dialog == nullptr || retry_args_edit == nullptr || retry_status == nullptr || card_retry_payload.is_empty()) {
		return;
	}
	retry_call_id = String(card_retry_payload.get("call_id", ""));
	retry_args_edit->set_text(JSON::stringify(card_retry_payload.get("args", Dictionary()), "\n"));
	retry_status->set_text(String());
	if (card_dialog != nullptr) {
		// AcceptDialog children are exclusive; close the details window before
		// opening the editor or the second popup is refused by the engine.
		card_dialog->hide();
	}
	retry_dialog->popup_centered(Size2i(580, 400));
}

void AgentDock::_submit_retry_args() {
	if (retry_args_edit == nullptr || retry_status == nullptr || retry_call_id.is_empty()) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const String raw = retry_args_edit->get_text().strip_edges();
	if (raw.is_empty()) {
		retry_status->set_text(String::utf8("参数不能为空，至少写 {}。"));
		return;
	}
	JSON json;
	if (json.parse(raw) != OK) {
		retry_status->set_text(vformat(String::utf8("参数解析失败：%s"), json.get_error_message()));
		return;
	}
	if (json.get_data().get_type() != Variant::DICTIONARY) {
		retry_status->set_text(String::utf8("参数必须是对象，例如 {\"path\": \"res://main.gd\"}。"));
		return;
	}
	const Dictionary edited_args = json.get_data();
	const Dictionary out = host->llm_retry_tool(retry_call_id, edited_args, true);
	if (!bool(out.get("ok", false))) {
		retry_status->set_text(vformat(String::utf8("重试失败：%s: %s"),
				String(out.get("code", "error")), _error_message_label(String(out.get("message", "")))));
		return;
	}
	retry_dialog->hide();
	if (chat_status != nullptr) {
		chat_status->set_text(String::utf8("已用编辑后的参数重新执行失败的工具。"));
	}
}

void AgentDock::_cancel_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		host->llm_cancel();
	}
}

void AgentDock::_reset_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_new_chat();
	if (!bool(out.get("ok", false))) {
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(String::utf8("新建会话失败：%s"), _error_message_label(String(out.get("message", "")))));
		}
		return;
	}
	last_chat_list_signature = String();
	if (chat_view != nullptr) {
		chat_view->clear();
	}
	_close_chat_history();
	composer_attachment_data.clear();
	_rebuild_composer_attachments();
	_render_chat(host);
}

void AgentDock::_select_chat(int p_index) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || chat_select == nullptr || p_index < 0) {
		return;
	}
	_select_chat_by_id(String(chat_select->get_item_metadata(p_index)));
}

void AgentDock::_select_chat_by_id(const String &p_chat_id) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || p_chat_id.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_select_chat(p_chat_id);
	if (!bool(out.get("ok", false))) {
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(String::utf8("切换会话失败：%s"), _error_message_label(String(out.get("message", "")))));
		}
		return;
	}
	_close_chat_history();
	last_chat_list_signature = String();
	composer_attachment_data.clear();
	_rebuild_composer_attachments();
	_render_chat(host);
}

void AgentDock::_on_chat_search_changed(const String &p_text) {
	(void)p_text;
	last_chat_list_signature = String();
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		_render_chat_list(host);
	}
}

void AgentDock::_open_rename_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || chat_select == nullptr || rename_dialog == nullptr || rename_edit == nullptr) {
		return;
	}
	const int selected = chat_select->get_selected();
	if (selected < 0) {
		return;
	}
	const String chat_id = String(chat_select->get_item_metadata(selected));
	if (chat_id.is_empty()) {
		return;
	}
	const Dictionary chats_data = host->llm_chats();
	const Array chats = chats_data.get("chats", Array());
	String chat_title;
	for (int i = 0; i < chats.size(); i++) {
		if (chats[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary chat = chats[i];
		if (String(chat.get("id", "")) == chat_id) {
			chat_title = String(chat.get("title", ""));
			break;
		}
	}
	rename_chat_id = chat_id;
	rename_edit->set_text(chat_title);
	rename_dialog->popup_centered(Size2i(380, 140));
	rename_edit->grab_focus();
	rename_edit->select_all();
}

void AgentDock::_apply_rename_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || rename_chat_id.is_empty() || rename_edit == nullptr) {
		return;
	}
	const Dictionary out = host->llm_rename_chat(rename_chat_id, rename_edit->get_text());
	if (!bool(out.get("ok", false))) {
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(String::utf8("重命名失败：%s"), _error_message_label(String(out.get("message", "")))));
		}
		return;
	}
	if (rename_dialog != nullptr) {
		rename_dialog->hide();
	}
	rename_chat_id = String();
	last_chat_list_signature = String();
	_render_chat_list(host);
	if (chat_status != nullptr) {
		chat_status->set_text(vformat(String::utf8("会话已重命名为“%s”"), String(out.get("title", ""))));
	}
}

void AgentDock::_open_delete_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || chat_select == nullptr || delete_dialog == nullptr) {
		return;
	}
	const int selected = chat_select->get_selected();
	if (selected < 0) {
		return;
	}
	const String chat_id = String(chat_select->get_item_metadata(selected));
	if (chat_id.is_empty()) {
		return;
	}
	const Dictionary chats_data = host->llm_chats();
	const Array chats = chats_data.get("chats", Array());
	if (chats.size() <= 1) {
		if (chat_status != nullptr) {
			chat_status->set_text(String::utf8("至少保留一个会话；请先新建会话再删除。"));
		}
		return;
	}
	String chat_title;
	for (int i = 0; i < chats.size(); i++) {
		if (chats[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary chat = chats[i];
		if (String(chat.get("id", "")) == chat_id) {
			chat_title = String(chat.get("title", ""));
			break;
		}
	}
	delete_chat_id = chat_id;
	delete_dialog->set_text(vformat(String::utf8("删除会话“%s”？此操作不可撤销。"), chat_title));
	delete_dialog->popup_centered(Size2i(440, 160));
}

void AgentDock::_apply_delete_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || delete_chat_id.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_delete_chat(delete_chat_id);
	if (!bool(out.get("ok", false))) {
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(String::utf8("删除失败：%s"), _error_message_label(String(out.get("message", "")))));
		}
		return;
	}
	if (delete_dialog != nullptr) {
		delete_dialog->hide();
	}
	delete_chat_id = String();
	last_chat_list_signature = String();
	last_cards_signature = String();
	last_llm_signature = String();
	if (chat_view != nullptr) {
		chat_view->clear();
	}
	_render_chat(host);
	if (chat_status != nullptr) {
		chat_status->set_text(String::utf8("会话已删除。"));
	}
}

void AgentDock::_open_clear_finished_chats() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || clear_finished_dialog == nullptr) {
		return;
	}
	const Dictionary chats_data = host->llm_chats();
	const Array chats = chats_data.get("chats", Array());
	const String active = String(chats_data.get("active_id", ""));
	int finished = 0;
	for (int i = 0; i < chats.size(); i++) {
		if (chats[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary chat = chats[i];
		if (String(chat.get("id", "")) == active || bool(chat.get("busy", false))) {
			continue;
		}
		finished++;
	}
	if (finished == 0) {
		if (chat_status != nullptr) {
			chat_status->set_text(String::utf8("没有可清空的已结束会话。"));
		}
		return;
	}
	clear_finished_dialog->set_text(vformat(
			String::utf8("删除 %d 个不在运行且非当前的会话？此操作不可撤销。"), finished));
	clear_finished_dialog->popup_centered(Size2i(460, 170));
}

void AgentDock::_apply_clear_finished_chats() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary chats_data = host->llm_chats();
	const Array chats = chats_data.get("chats", Array());
	const String active = String(chats_data.get("active_id", ""));
	int deleted = 0;
	for (int i = 0; i < chats.size(); i++) {
		if (chats[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary chat = chats[i];
		const String id = String(chat.get("id", ""));
		if (id.is_empty() || id == active || bool(chat.get("busy", false))) {
			continue;
		}
		const Dictionary out = host->llm_delete_chat(id);
		if (bool(out.get("ok", false))) {
			deleted++;
		}
	}
	if (clear_finished_dialog != nullptr) {
		clear_finished_dialog->hide();
	}
	last_chat_list_signature = String();
	last_cards_signature = String();
	last_llm_signature = String();
	if (chat_status != nullptr) {
		chat_status->set_text(vformat(String::utf8("已清空 %d 个已结束会话。"), deleted));
	}
	_render_chat(host);
}

void AgentDock::_approve_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_approve(true);
	if (!bool(out.get("ok", false))) {
		chat_status->set_text(vformat(String::utf8("批准失败：%s"), _error_message_label(String(out.get("message", "")))));
	}
}

void AgentDock::_reject_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_approve(false, String::utf8("用户在智能体工作台中拒绝了此工具调用"));
	if (!bool(out.get("ok", false))) {
		chat_status->set_text(vformat(String::utf8("拒绝失败：%s"), _error_message_label(String(out.get("message", "")))));
	}
}

void AgentDock::_approve_chat_always() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_approve(true, String(), true, "allow");
	if (!bool(out.get("ok", false))) {
		chat_status->set_text(vformat(String::utf8("批准失败：%s"), _error_message_label(String(out.get("message", "")))));
	}
}

void AgentDock::_reject_chat_always() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_approve(false, String::utf8("用户在智能体工作台中永久拒绝了此工具"), true, "deny");
	if (!bool(out.get("ok", false))) {
		chat_status->set_text(vformat(String::utf8("拒绝失败：%s"), _error_message_label(String(out.get("message", "")))));
	}
}

void AgentDock::_approve_all_chats() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_approve_all(true);
	if (!bool(out.get("ok", false))) {
		chat_status->set_text(vformat(String::utf8("批量批准失败：%s"), _error_message_label(String(out.get("message", "")))));
	} else {
		chat_status->set_text(vformat(String::utf8("已批准 %d 个会话的待办工具。"), int(out.get("approved", 0))));
	}
}

void AgentDock::_reject_all_chats() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_approve_all(false, String::utf8("用户在智能体工作台中批量拒绝了待办工具"));
	if (!bool(out.get("ok", false))) {
		chat_status->set_text(vformat(String::utf8("批量拒绝失败：%s"), _error_message_label(String(out.get("message", "")))));
	} else {
		chat_status->set_text(vformat(String::utf8("已拒绝 %d 个会话的待办工具。"), int(out.get("rejected", 0))));
	}
}

void AgentDock::_remove_preference() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || preference_list == nullptr) {
		return;
	}
	Vector<int> selected = preference_list->get_selected_items();
	if (selected.is_empty()) {
		chat_status->set_text(String::utf8("先选中一条工具偏好。"));
		return;
	}
	const int index = int(selected[0]);
	if (index < 0 || index >= preference_list->get_item_count()) {
		return;
	}
	const String tool = String(preference_list->get_item_metadata(index));
	if (tool.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_forget_preference(tool);
	if (!bool(out.get("ok", false))) {
		chat_status->set_text(vformat(String::utf8("移除偏好失败：%s"), _error_message_label(String(out.get("message", "")))));
	} else {
		chat_status->set_text(vformat(String::utf8("已移除 %s 的审批偏好。"), tool));
	}
	last_preferences_signature = String();
	_render_preferences(host->chat_tool_preferences(String()));
}

void AgentDock::_clear_preferences() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_clear_preferences();
	if (!bool(out.get("ok", false))) {
		chat_status->set_text(vformat(String::utf8("清空偏好失败：%s"), _error_message_label(String(out.get("message", "")))));
	} else {
		chat_status->set_text(vformat(String::utf8("已清空 %d 条工具偏好。"), int(out.get("removed", 0))));
	}
	last_preferences_signature = String();
	_render_preferences(host->chat_tool_preferences(String()));
}

void AgentDock::_render_preferences(const Dictionary &p_preferences) {
	if (approval_preferences == nullptr || preference_panel == nullptr || preference_list == nullptr) {
		return;
	}
	const String signature = JSON::stringify(p_preferences);
	if (signature == last_preferences_signature) {
		return;
	}
	last_preferences_signature = signature;
	preference_list->clear();
	Array keys = p_preferences.keys();
	keys.sort();
	for (int i = 0; i < keys.size(); i++) {
		const String tool = String(keys[i]);
		const String mode = String(p_preferences.get(tool, ""));
		const int index = preference_list->add_item(vformat(String::utf8("%s · %s"), tool, mode));
		preference_list->set_item_metadata(index, tool);
	}
	const bool has_preferences = keys.size() > 0;
	approval_preferences->set_visible(true);
	preference_panel->set_visible(true);
	approval_preferences->set_text(has_preferences
			? vformat(String::utf8("本会话审批偏好 %d 条"), keys.size())
			: String::utf8("本会话还没有审批偏好。"));
	preference_remove->set_disabled(!has_preferences);
	preference_clear->set_disabled(!has_preferences);
}

void AgentDock::_open_preference_popup() {
	if (preference_popup == nullptr) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		last_preferences_signature = String();
		_render_preferences(host->chat_tool_preferences(String()));
	}
	preference_popup->popup_centered(Size2(400, 260));
}

void AgentDock::_set_approval_tray_buttons_enabled(bool p_enabled) {
	if (approval_tray_allow != nullptr) {
		approval_tray_allow->set_disabled(!p_enabled);
	}
	if (approval_tray_reject != nullptr) {
		approval_tray_reject->set_disabled(!p_enabled);
	}
	if (approval_tray_open != nullptr) {
		approval_tray_open->set_disabled(!p_enabled);
	}
}

String AgentDock::_selected_approval_chat() const {
	if (approval_tray_list == nullptr) {
		return String();
	}
	const Vector<int> selected = approval_tray_list->get_selected_items();
	if (selected.is_empty()) {
		return String();
	}
	const int index = int(selected[0]);
	if (index < 0 || index >= approval_tray_list->get_item_count()) {
		return String();
	}
	return String(approval_tray_list->get_item_metadata(index));
}

String AgentDock::_approval_summary(const Dictionary &p_approval) const {
	const String tool = String(p_approval.get("tool", "?"));
	const Dictionary args = p_approval.get("args", Dictionary());
	String path = String(args.get("path", ""));
	if (path.is_empty() && args.get("files", Variant()).get_type() == Variant::ARRAY) {
		const Array files = args.get("files", Array());
		if (!files.is_empty()) {
			path = String(Dictionary(files[0]).get("path", ""));
		}
	}
	if (path.is_empty() && args.get("operations", Variant()).get_type() == Variant::ARRAY) {
		const Array operations = args.get("operations", Array());
		for (int i = 0; i < operations.size(); i++) {
			if (operations[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const String candidate = String(Dictionary(operations[i]).get("path", ""));
			if (!candidate.is_empty()) {
				path = candidate;
				break;
			}
		}
	}
	if (path.is_empty()) {
		const String patch_arg = String(args.get("patch", ""));
		if (!patch_arg.is_empty()) {
			const PackedStringArray patch_lines = patch_arg.split("\n");
			for (int i = 0; i < patch_lines.size(); i++) {
				const String line = patch_lines[i];
				if (line.begins_with("+++ b/")) {
					path = line.substr(6).strip_edges();
					break;
				}
			}
		}
	}

	int files = 1;
	if (args.get("files", Variant()).get_type() == Variant::ARRAY) {
		const Array files_array = args.get("files", Array());
		files = MAX(1, files_array.size());
	} else if (args.get("operations", Variant()).get_type() == Variant::ARRAY) {
		Vector<String> unique_paths;
		const Array operations = args.get("operations", Array());
		for (int i = 0; i < operations.size(); i++) {
			if (operations[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const String candidate = String(Dictionary(operations[i]).get("path", ""));
			if (!candidate.is_empty() && !unique_paths.has(candidate)) {
				unique_paths.push_back(candidate);
			}
		}
		files = MAX(1, unique_paths.size());
	} else {
		const String patch_arg = String(args.get("patch", ""));
		if (!patch_arg.is_empty()) {
			int patch_files = 0;
			const PackedStringArray patch_lines = patch_arg.split("\n");
			for (int i = 0; i < patch_lines.size(); i++) {
				if (patch_lines[i].begins_with("+++ b/")) {
					patch_files++;
				}
			}
			files = MAX(1, patch_files);
		}
	}

	int added = 0;
	int removed = 0;
	const String patch = String(args.get("patch", ""));
	if (!patch.is_empty()) {
		const PackedStringArray lines = patch.split("\n");
		for (int i = 0; i < lines.size(); i++) {
			const String line = lines[i];
			if (line.begins_with("+++") || line.begins_with("---")) {
				continue;
			}
			if (line.begins_with("+")) {
				added++;
			} else if (line.begins_with("-")) {
				removed++;
			}
		}
	} else if (args.get("content", Variant()).get_type() == Variant::STRING) {
		const String content = args.get("content", "");
		added = content.is_empty() ? 0 : content.split("\n").size();
	}

	String summary;
	if (tool.contains("apply_patch") || tool.contains("write") || tool.contains("edit") || tool.contains("batch")) {
		summary = String::utf8("写入");
	} else if (tool.contains("delete") || tool.contains("remove")) {
		summary = String::utf8("删除");
	} else if (tool.contains("run") || tool.contains("exec") || tool.contains("build")) {
		summary = String::utf8("执行");
	} else {
		summary = tool;
	}
	summary += vformat(String::utf8(" %d 个文件"), files);
	if (files == 1 && !path.is_empty()) {
		summary += String::utf8(" · ") + path.get_file();
	}
	if (added > 0 || removed > 0) {
		summary += vformat(String::utf8(" · +%d −%d"), added, removed);
	}
	return summary;
}

void AgentDock::_toggle_review_manual_patch() {
	if (review_manual_patch == nullptr) {
		return;
	}
	const bool show = !review_manual_patch->is_visible();
	review_manual_patch->set_visible(show);
	if (review_manual_toggle != nullptr) {
		review_manual_toggle->set_text(show ? String::utf8("手动补丁 ▴") : String::utf8("手动补丁 ▾"));
	}
}

void AgentDock::_update_review_file_bar() {
	if (review_file_bar == nullptr) {
		return;
	}
	while (review_file_bar->get_child_count() > 0) {
		Node *child = review_file_bar->get_child(0);
		review_file_bar->remove_child(child);
		child->queue_free();
	}
	if (review_files == nullptr || review_files->get_item_count() == 0) {
		Label *empty = memnew(Label);
		empty->set_text(String::utf8("暂无改动文件"));
		empty->add_theme_font_size_override("font_size", 9);
		empty->add_theme_color_override("font_color", kAgentMuted);
		review_file_bar->add_child(empty);
		return;
	}
	const int selected = review_files->get_current();
	for (int i = 0; i < review_files->get_item_count(); i++) {
		Button *chip = memnew(Button);
		chip->set_name(vformat("ReviewFileChip%d", i));
		chip->set_text(review_files->get_item_text(i));
		chip->set_toggle_mode(true);
		chip->set_pressed_no_signal(i == selected);
		chip->set_flat(true);
		chip->set_focus_mode(Control::FOCUS_ALL);
		chip->set_tooltip_text(review_files->get_item_tooltip(i));
		chip->add_theme_font_size_override("font_size", 9);
		chip->connect("pressed", callable_mp(this, &AgentDock::_select_review_file).bind(i));
		review_file_bar->add_child(chip);
	}
}

void AgentDock::_render_resources(AgentHost *p_host) {
	if (resources_list == nullptr || resources_status == nullptr) {
		return;
	}
	const Array items = p_host->llm_resources();
	const String signature = JSON::stringify(items);
	if (signature == last_resources_signature) {
		return;
	}
	last_resources_signature = signature;
	resource_items = items.duplicate(true);
	resources_list->clear();
	for (int i = 0; i < items.size(); i++) {
		if (items[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = items[i];
		const String path = String(item.get("path", ""));
		const bool applied = bool(item.get("applied", false));
		const String text = vformat(String::utf8("[%s] %s\n%s · %s · %d 次%s"),
				_resource_kind_label(String(item.get("kind", "file"))), path,
				String(item.get("tool", "")), _resource_action_label(String(item.get("action", "use"))),
				int(item.get("count", 1)), applied ? String::utf8(" · 已应用") : String());
		resources_list->add_item(text);
	}
	if (items.is_empty()) {
		resources_status->set_text(String::utf8("这个会话还没有触碰文件。"));
	} else {
		resources_status->set_text(vformat(String::utf8("%d 个文件；双击在文件系统中定位。"), items.size()));
	}
	if (review_files != nullptr) {
		const String previous_review_path = review_selected != nullptr
				? review_selected->get_tooltip_text()
				: String();
		review_files->clear();
		int written = 0;
		int staged_written = 0;
		int total_added = 0;
		int total_removed = 0;
		String first_written_path;
		int first_added = 0;
		int first_removed = 0;
		bool first_diff_supported = false;
		String write_signature;
		for (int i = 0; i < items.size(); i++) {
			if (items[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary item = items[i];
			if (String(item.get("action", "")) != "write") {
				continue;
			}
			if (bool(item.get("reverted", false))) {
				continue;
			}
			if (bool(item.get("applied", false))) {
				continue;
			}
			const String path = String(item.get("path", ""));
			if (path.is_empty()) {
				continue;
			}
			if (first_written_path.is_empty()) {
				first_written_path = path;
			}
			const bool diff_supported = bool(item.get("diff_supported", false));
			const bool staged = bool(item.get("staged", false));
			if (staged) {
				staged_written++;
			}
			const int item_added = int(item.get("added", 0));
			const int item_removed = int(item.get("removed", 0));
			total_added += item_added;
			total_removed += item_removed;
			const String change = diff_supported
					? vformat(String::utf8("  +%d −%d"), item_added, item_removed)
					: String();
			write_signature += vformat(String::utf8("%s|%d|%d|%d;"), path,
					int(item.get("count", 1)), int(item.get("added", 0)), int(item.get("removed", 0)));
			if (written == 0) {
				first_added = int(item.get("added", 0));
				first_removed = int(item.get("removed", 0));
				first_diff_supported = diff_supported;
			}
			const String display_path = path.trim_prefix("res://");
			review_files->add_item(display_path + change);
			review_files->set_item_tooltip(review_files->get_item_count() - 1,
					vformat(String::utf8("%s\n%s · %s · %d 次 · %s"), path,
							String(item.get("tool", "")), _resource_action_label(String(item.get("action", "write"))),
							int(item.get("count", 1)),
							staged ? String::utf8("已暂存") : String::utf8("已写入")));
			Dictionary meta;
			meta["path"] = path;
			meta["staged"] = staged;
			meta["diff_available"] = bool(item.get("diff_available", false));
			meta["diff_supported"] = diff_supported;
			meta["diff_reason"] = String(item.get("diff_reason", ""));
			meta["before_exists"] = bool(item.get("before_exists", true));
			meta["after_exists"] = bool(item.get("after_exists", true));
			meta["added"] = int(item.get("added", 0));
			meta["removed"] = int(item.get("removed", 0));
			meta["diff"] = item.get("diff", Array());
			review_files->set_item_metadata(review_files->get_item_count() - 1, meta);
			written++;
		}
		if (review_status != nullptr) {
			if (written == 0) {
				review_status->set_text(String::utf8("本会话没有待审改动；已应用或已撤销的文件不再占用审阅。"));
			} else if (staged_written == written) {
				review_status->set_text(vformat(String::utf8("%d 个文件 · +%d −%d · 改动暂存中"),
						written, total_added, total_removed));
			} else if (staged_written == 0) {
				review_status->set_text(vformat(String::utf8("%d 个文件 · +%d −%d · 已写入磁盘"),
						written, total_added, total_removed));
			} else {
				review_status->set_text(vformat(String::utf8("%d 个文件 · +%d −%d · %d 暂存 / %d 已写入"),
						written, total_added, total_removed, staged_written, written - staged_written));
			}
		}
		if (review_banner_title != nullptr) {
			const Array pending_approvals = p_host->llm_pending_approvals();
			review_banner_title->set_text(pending_approvals.is_empty()
					? String::utf8("本会话改动")
					: vformat(String::utf8("%d 个工具调用等待批准"), pending_approvals.size()));
		}
		if (review_meta != nullptr) {
			if (written == 0) {
				review_meta->set_text(String::utf8("没有待审改动；应用或撤销后这里会清空。"));
			} else if (staged_written == written) {
				review_meta->set_text(String::utf8("改动已暂存；应用后才会写入项目文件，撤销只丢弃暂存。"));
			} else if (staged_written == 0) {
				review_meta->set_text(String::utf8("改动已直接写入项目文件；撤销会尝试恢复写入前内容，无法恢复时保留待审。"));
			} else {
				review_meta->set_text(String::utf8("暂存改动应用后才写入项目文件；已写入的改动在磁盘上，撤销会尝试恢复写入前内容。"));
			}
		}
		if (review_keep != nullptr) {
			if (written == 0) {
				review_keep->set_text(String::utf8("应用 0 个文件"));
			} else if (staged_written == 0) {
				review_keep->set_text(vformat(String::utf8("保留 %d 个已写入文件"), written));
			} else if (staged_written == written) {
				review_keep->set_text(vformat(String::utf8("应用 %d 个文件"), written));
			} else {
				review_keep->set_text(vformat(String::utf8("应用 %d 个暂存文件"), staged_written));
			}
			review_keep->set_disabled(written == 0);
		}
		if (review_ask != nullptr) {
			review_ask->set_disabled(written == 0);
		}
		_update_review_file_bar();
		if (changes_bar != nullptr) {
			if (write_signature != changes_ack_signature) {
				changes_ack_signature = write_signature;
				changes_acknowledged = false;
			}
			changes_bar->set_visible(written > 0 && !changes_acknowledged);
		}
		if (changes_label != nullptr) {
			changes_label->set_text(written > 0
					? vformat(String::utf8("%d 个文件待审"), written)
					: String());
			changes_label->set_tooltip_text(written > 0
					? String::utf8("本会话触碰的文件；暂存改动需应用，已写入的改动可直接保留或尝试撤销")
					: String());
		}
		if (changes_keep != nullptr) {
			changes_keep->set_disabled(written == 0);
		}
		if (changes_revert != nullptr) {
			changes_revert->set_disabled(written == 0);
		}
		if (changes_detail != nullptr) {
			String detail;
			if (written == 1) {
				detail = first_written_path.trim_prefix("res://");
			} else if (written > 1) {
				detail = vformat(String::utf8("%s 等 %d 个"), first_written_path.trim_prefix("res://"), written);
			}
			if (written > 0 && first_diff_supported) {
				detail += vformat(String::utf8("  +%d −%d"), first_added, first_removed);
			}
			changes_detail->set_text(detail);
			changes_detail->set_tooltip_text(detail);
		}
		if (review_selected != nullptr) {
			review_selected->set_text(written == 0
					? String::utf8("暂无改动文件")
					: String::utf8("选中文件后显示路径"));
			if (written == 0) {
				review_selected->set_tooltip_text(String());
			}
		}
		if (written > 0) {
			int selected_index = -1;
			for (int i = 0; i < review_files->get_item_count(); i++) {
				const Variant item_metadata = review_files->get_item_metadata(i);
				if (item_metadata.get_type() == Variant::DICTIONARY &&
						String(Dictionary(item_metadata).get("path", "")) == previous_review_path) {
					selected_index = i;
					break;
				}
			}
			const bool previous_still_present = selected_index >= 0;
			if (!previous_still_present) {
				selected_index = 0;
			}
			review_files->select(selected_index);
			if (!previous_still_present) {
				_select_review_file(selected_index);
			} else if (review_selected != nullptr) {
				// Keep the selected path and counts current without replacing a
				// manual patch preview that the user may be reading.
				const Dictionary meta = review_files->get_item_metadata(selected_index);
				const String path = String(meta.get("path", ""));
				String label = path.trim_prefix("res://");
				if (bool(meta.get("diff_supported", false))) {
					label += vformat(String::utf8("  +%d −%d"),
							int(meta.get("added", 0)), int(meta.get("removed", 0)));
				}
				review_selected->set_text(label);
				review_selected->set_tooltip_text(path);
			}
		}
		_refresh_session_meta();
	}
}

void AgentDock::_open_resource(int p_index) {
	if (resources_list == nullptr || resources_status == nullptr ||
			p_index < 0 || p_index >= resource_items.size()) {
		return;
	}
	if (resource_items[p_index].get_type() != Variant::DICTIONARY) {
		return;
	}
	const String path = String(Dictionary(resource_items[p_index]).get("path", ""));
	if (path.is_empty()) {
		return;
	}
	if (!path.begins_with("res://")) {
		resources_status->set_text(vformat(String::utf8("%s 不在项目资源目录内，无法在文件系统中定位。"), path));
		return;
	}
	FileSystemDock *dock = EditorInterface::get_singleton()->get_file_system_dock();
	if (dock == nullptr) {
		resources_status->set_text(String::utf8("文件系统面板不可用。"));
		return;
	}
	dock->navigate_to_path(path);
	resources_status->set_text(vformat(String::utf8("已定位 %s"), path));
}

void AgentDock::_select_review_file(int p_index) {
	if (review_files == nullptr || review_selected == nullptr ||
			p_index < 0 || p_index >= review_files->get_item_count()) {
		return;
	}
	const Variant item_metadata = review_files->get_item_metadata(p_index);
	Dictionary meta;
	if (item_metadata.get_type() == Variant::DICTIONARY) {
		meta = item_metadata;
	}
	const String path = meta.has("path") ? String(meta.get("path", "")) : String(item_metadata);
	if (path.is_empty()) {
		review_selected->set_text(String::utf8("未选择文件"));
		review_selected->set_tooltip_text(String());
		return;
	}
	String label = path.trim_prefix("res://");
	if (bool(meta.get("diff_supported", false))) {
		label += vformat(String::utf8("  +%d −%d"),
				int(meta.get("added", 0)), int(meta.get("removed", 0)));
	}
	review_selected->set_text(label);
	review_selected->set_tooltip_text(path);
	_render_review_diff(meta);
	if (review_files->get_current() != p_index) {
		review_files->select(p_index);
	}
	_update_review_file_bar();
}

void AgentDock::_render_review_diff(const Dictionary &p_meta) {
	if (diff_view == nullptr) {
		return;
	}
	diff_view->clear();
	if (!bool(p_meta.get("diff_available", false))) {
		diff_view->push_color(kAgentMuted);
		diff_view->add_text(String::utf8("没有写入前基线；从本版本起，新的写入会记录真实差异。\n"));
		diff_view->pop();
		return;
	}
	const String path = String(p_meta.get("path", ""));
	const bool before_exists = bool(p_meta.get("before_exists", true));
	const bool after_exists = bool(p_meta.get("after_exists", true));
	if (!before_exists) {
		diff_view->push_color(Color(0.55f, 0.85f, 0.55f));
		diff_view->add_text(String::utf8("新建文件\n"));
		diff_view->pop();
	} else if (!after_exists) {
		diff_view->push_color(Color(1.0f, 0.45f, 0.45f));
		diff_view->add_text(String::utf8("删除文件\n"));
		diff_view->pop();
	}
	if (!bool(p_meta.get("diff_supported", false))) {
		const String reason = String(p_meta.get("diff_reason", ""));
		diff_view->push_color(kAgentMuted);
		diff_view->add_text(reason == "too_large"
				? String::utf8("文件过大，未生成逐行差异。\n")
				: String::utf8("二进制文件，不显示文本差异。\n"));
		diff_view->pop();
		return;
	}
	const int added = int(p_meta.get("added", 0));
	const int removed = int(p_meta.get("removed", 0));
	diff_view->push_color(Color(0.65f, 0.85f, 1.0f));
	diff_view->add_text(vformat(String::utf8("%s  +%d −%d\n\n"), path.trim_prefix("res://"), added, removed));
	diff_view->pop();
	if (added == 0 && removed == 0) {
		diff_view->push_color(kAgentMuted);
		diff_view->add_text(String::utf8("内容与写入前一致。\n"));
		diff_view->pop();
		return;
	}
	const Array ops = p_meta.get("diff", Array());
	const int max_lines = 300;
	for (int i = 0; i < ops.size(); i++) {
		if (i >= max_lines) {
			diff_view->push_color(kAgentMuted);
			diff_view->add_text(String::utf8("… 差异过长，已截断。\n"));
			diff_view->pop();
			break;
		}
		if (ops[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary op = ops[i];
		const String kind = String(op.get("op", "ctx"));
		const String text = String(op.get("text", ""));
		Color color = kAgentMuted;
		String prefix = " ";
		int line = int(op.get("new", 0));
		if (kind == "add") {
			color = Color(0.55f, 0.85f, 0.55f);
			prefix = "+";
		} else if (kind == "del") {
			color = Color(1.0f, 0.45f, 0.45f);
			prefix = "-";
			line = int(op.get("old", 0));
		}
		diff_view->push_color(color);
		diff_view->add_text(vformat(String::utf8("%s %4d  %s\n"), prefix, line, text));
		diff_view->pop();
	}
}

void AgentDock::_open_review_file(int p_index) {
	if (review_files == nullptr || review_status == nullptr ||
			p_index < 0 || p_index >= review_files->get_item_count()) {
		return;
	}
	const Variant item_metadata = review_files->get_item_metadata(p_index);
	Dictionary meta;
	if (item_metadata.get_type() == Variant::DICTIONARY) {
		meta = item_metadata;
	}
	const String path = meta.has("path") ? String(meta.get("path", "")) : String(item_metadata);
	if (path.is_empty()) {
		return;
	}
	_select_review_file(p_index);
	if (!path.begins_with("res://")) {
		review_status->set_text(vformat(String::utf8("%s 不在项目资源目录内，无法在文件系统中定位。"), path));
		return;
	}
	FileSystemDock *dock = EditorInterface::get_singleton()->get_file_system_dock();
	if (dock == nullptr) {
		review_status->set_text(String::utf8("文件系统面板不可用。"));
		return;
	}
	dock->navigate_to_path(path);
	review_status->set_text(vformat(String::utf8("已定位 %s"), path));
}

String AgentDock::_subagent_roles_text(const Array &p_roles) const {
	String text;
	for (int i = 0; i < p_roles.size(); i++) {
		if (i > 0) {
			text += " + ";
		}
		text += _role_label(String(p_roles[i]));
	}
	return text.is_empty() ? String::utf8("不限") : text;
}

void AgentDock::_render_agents_roster(AgentHost *p_host) {
	if (agents_roster == nullptr || p_host == nullptr) {
		return;
	}
	const Dictionary roster = p_host->llm_team_roster(p_host->chat_active_id());
	if (!bool(roster.get("ok", false))) {
		last_roster_signature = String();
		if (team_approval_bar != nullptr) {
			team_approval_bar->set_visible(false);
		}
		if (agents_roster_cards != nullptr) {
			while (agents_roster_cards->get_child_count() > 0) {
				Node *child = agents_roster_cards->get_child(0);
				agents_roster_cards->remove_child(child);
				child->queue_free();
			}
		}
		agents_roster->set_text(String::utf8("团队策略不可用；请在项目根创建 .agent/team_policy.json 后重试。"));
		agents_roster->set_visible(true);
		if (agents_status != nullptr) {
			agents_status->set_text(String::utf8("团队策略不可用。"));
		}
		return;
	}

	const Dictionary lead = roster.get("lead", Dictionary());
	const Array members = roster.get("members", Array());
	const Array children = roster.get("children", Array());
	const Dictionary summary = roster.get("summary", Dictionary());
	const Array team_queue = roster.get("queue", Array());
	const bool auto_resume = bool(roster.get("auto_resume", true));
	if (agents_auto_resume != nullptr) {
		agents_auto_resume->set_pressed_no_signal(auto_resume);
	}
	const String lead_role = String(lead.get("name", roster.get("lead_role", "")));
	const String lead_label = String(lead.get("label", _role_label(lead_role)));
	const String lead_description = String(lead.get("description", ""));
	const String team_name = String(roster.get("team_name", _team_name(String(roster.get("preset", "")))));

	String pending_role;
	String pending_tool;
	String pending_call;
	int pending_count = 0;
	for (int i = 0; i < children.size(); i++) {
		if (children[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary child = children[i];
		const Dictionary pending_write = child.get("pending_write", Dictionary());
		if (pending_write.is_empty()) {
			continue;
		}
		pending_count++;
		if (pending_role.is_empty()) {
			const Array child_roles = child.get("roles", Array());
			pending_role = child_roles.is_empty() ? String::utf8("成员") : _role_label(String(child_roles[0]));
			pending_tool = String(pending_write.get("tool", ""));
			pending_call = String(pending_write.get("call_id", ""));
		}
	}
	if (team_approval_bar != nullptr) {
		team_approval_bar->set_visible(pending_count > 0);
		if (pending_count > 0 && team_approval_status != nullptr) {
			String text = vformat(String::utf8("写入待批：%s · %s（调用 %s）"), pending_role, pending_tool, pending_call);
			if (pending_count > 1) {
				text += vformat(String::utf8(" · 另有 %d 个"), pending_count - 1);
			}
			team_approval_status->set_text(text);
			team_approval_status->set_tooltip_text(String::utf8("点击批准或拒绝后，成员会继续执行；写入在下一帧落盘。"));
		}
	}

	// Persisted history describes the last known state after a restart; live
	// children below override it for roles that are currently working. Queued
	// work sits between the two: it is not a live child, but it is newer than
	// the last completed result.
	Dictionary role_states;
	for (int i = 0; i < team_queue.size(); i++) {
		if (team_queue[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary task = team_queue[i];
		const String role = String(task.get("role", ""));
		if (role.is_empty()) {
			continue;
		}
		if (role_states.has(role)) {
			Dictionary existing = role_states[role];
			existing["count"] = int(existing.get("count", 0)) + 1;
			role_states[role] = existing;
			continue;
		}
		Dictionary state;
		state["status"] = "queued";
		state["steps"] = 0;
		state["max_steps"] = int(task.get("max_steps", 0));
		state["tool_call_count"] = 0;
		state["elapsed_ms"] = 0;
		state["task"] = String(task.get("task", ""));
		state["write_enabled"] = bool(task.get("write", false));
		state["history"] = false;
		state["queued"] = true;
		state["count"] = 1;
		role_states[role] = state;
	}
	const Array team_history = roster.get("history", Array());
	for (int i = 0; i < team_history.size(); i++) {
		if (team_history[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary task = team_history[i];
		const String role = String(task.get("role", ""));
		if (role.is_empty() || role_states.has(role)) {
			continue;
		}
		Dictionary state;
		state["status"] = String(task.get("status", ""));
		state["steps"] = int(task.get("steps", 0));
		state["max_steps"] = int(task.get("max_steps", 0));
		state["tool_call_count"] = int(task.get("tool_calls", 0));
		state["elapsed_ms"] = int(task.get("elapsed_ms", 0));
		state["task"] = String(task.get("task", ""));
		state["write_enabled"] = bool(task.get("write", false));
		state["history"] = true;
		state["count"] = 1;
		role_states[role] = state;
	}

	// Live state is projected per role. A role can have more than one child;
	// running wins, otherwise the most recent child describes the card.
	for (int i = 0; i < children.size(); i++) {
		if (children[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary child = children[i];
		const Array roles = child.get("roles", Array());
		if (roles.is_empty()) {
			continue;
		}
		const String role = String(roles[0]);
		Dictionary state;
		const Variant existing = role_states.get(role, Variant());
		if (existing.get_type() == Variant::DICTIONARY) {
			state = existing;
		}
		const String status = String(child.get("status", ""));
		const bool running = status == "running";
		const String previous_status = String(state.get("status", ""));
		state["count"] = int(state.get("count", 0)) + 1;
		if (running) {
			state["running_count"] = int(state.get("running_count", 0)) + 1;
		}
		if (previous_status.is_empty() || running || previous_status != "running") {
			state["status"] = status;
			state["steps"] = int(child.get("steps", 0));
			state["max_steps"] = int(child.get("max_steps", 0));
			state["tool_call_count"] = int(child.get("tool_call_count", 0));
			state["elapsed_ms"] = int(child.get("elapsed_ms", 0));
			state["task"] = String(child.get("task", ""));
			state["write_enabled"] = bool(child.get("write_enabled", false));
			state["pending_write"] = child.get("pending_write", Dictionary()).duplicate(true);
		}
		role_states[role] = state;
	}

	// Rebuild only when the roster structure changes; status text is updated in
	// place so the 4x2 cards do not flicker on every polling tick.
	String structure = team_name + "|" + lead_role + "|" + lead_label;
	for (int i = 0; i < members.size(); i++) {
		if (members[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary member = members[i];
		structure += "|" + String(member.get("name", "")) + ":" + String(member.get("label", ""));
	}
	if (structure != last_roster_signature || agents_roster_cards == nullptr ||
			agents_roster_cards->get_child_count() == 0) {
		last_roster_signature = structure;
		if (agents_roster_cards != nullptr) {
			while (agents_roster_cards->get_child_count() > 0) {
				Node *child = agents_roster_cards->get_child(0);
				agents_roster_cards->remove_child(child);
				child->queue_free();
			}
		}

		auto add_card = [&](const String &p_role, const String &p_label, const String &p_description, bool p_lead) {
			if (agents_roster_cards == nullptr) {
				return;
			}
			PanelContainer *card = memnew(PanelContainer);
			card->set_name("RosterCard_" + p_role);
			card->set_custom_minimum_size(Size2(170, 52));
			card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			card->set_meta("role", p_role);
			card->set_meta("lead", p_lead);
			card->set_meta("description", p_description);
			VBoxContainer *box = memnew(VBoxContainer);
			box->set_name("CardBody");
			box->add_theme_constant_override("separation", 1);
			card->add_child(box);
			Label *title = memnew(Label);
			title->set_name("RoleName");
			title->set_text(p_label);
			title->set_clip_text(true);
			title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			title->add_theme_font_size_override("font_size", 12);
			box->add_child(title);
			Label *subtitle = memnew(Label);
			subtitle->set_name("RoleStatus");
			subtitle->set_clip_text(true);
			subtitle->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			subtitle->add_theme_font_size_override("font_size", 9);
			box->add_child(subtitle);
			Label *note = memnew(Label);
			note->set_name("RoleTask");
			note->set_clip_text(true);
			note->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			note->add_theme_font_size_override("font_size", 9);
			note->add_theme_color_override("font_color", kAgentMuted);
			box->add_child(note);
			agents_roster_cards->add_child(card);
		};

		add_card(lead_role, lead_label, lead_description, true);
		for (int i = 0; i < members.size(); i++) {
			if (members[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary member = members[i];
			add_card(String(member.get("name", "")), String(member.get("label", "")),
					String(member.get("description", "")), false);
		}
	}

	if (agents_roster_cards != nullptr) {
		for (int i = 0; i < agents_roster_cards->get_child_count(); i++) {
			PanelContainer *card = Object::cast_to<PanelContainer>(agents_roster_cards->get_child(i));
			if (card == nullptr) {
				continue;
			}
			const bool is_lead = bool(card->get_meta("lead", false));
			const String role = String(card->get_meta("role", ""));
			Label *title_label = Object::cast_to<Label>(card->get_node_or_null(NodePath(String("CardBody/RoleName"))));
			Label *subtitle_label = Object::cast_to<Label>(card->get_node_or_null(NodePath(String("CardBody/RoleStatus"))));
			Label *note_label = Object::cast_to<Label>(card->get_node_or_null(NodePath(String("CardBody/RoleTask"))));
			if (title_label == nullptr || subtitle_label == nullptr) {
				continue;
			}

			String status_text = String::utf8("待命");
			Color status_color = kAgentMuted;
			String detail = String(card->get_meta("description", ""));
			String card_note = detail;
			bool active_state = false;
			if (is_lead) {
				status_text = String::utf8("负责人");
				status_color = kAgentAccent;
				card_note = String::utf8("统一编排 · 批准写入 · 汇总结果");
			} else {
				const Variant state_value = role_states.get(role, Variant());
				if (state_value.get_type() == Variant::DICTIONARY) {
					active_state = true;
					const Dictionary state = state_value;
					const String status = String(state.get("status", ""));
					const int steps = int(state.get("steps", 0));
					const int max_steps = int(state.get("max_steps", 0));
					const int tool_calls = int(state.get("tool_call_count", 0));
					const int elapsed_ms = int(state.get("elapsed_ms", 0));
					const int count = int(state.get("count", 0));
					const Dictionary pending_write = state.get("pending_write", Dictionary());
					if (!pending_write.is_empty()) {
						status_text = vformat(String::utf8("等待批准 · %s"), String(pending_write.get("tool", "")));
						status_color = Color(1.0f, 0.72f, 0.32f);
					} else if (status == "queued") {
						status_text = String::utf8("排队中");
						status_color = Color(0.52f, 0.72f, 1.0f);
					} else if (status == "running") {
						status_text = vformat(String::utf8("运行中 · %d/%d"), steps, max_steps);
						status_color = kAgentAccent;
					} else if (status == "done") {
						status_text = elapsed_ms >= 100 ? vformat(String::utf8("完成 · %.1f 秒"), double(elapsed_ms) / 1000.0) : String::utf8("完成");
						status_color = Color(0.55f, 0.88f, 0.6f);
					} else if (status == "failed" || status == "timeout") {
						status_text = _status_label(status);
						status_color = Color(1.0f, 0.55f, 0.55f);
					} else if (status == "cancelled") {
						status_text = String::utf8("已取消");
						status_color = kAgentMuted;
					} else if (status == "interrupted") {
						status_text = String::utf8("已中断");
						status_color = Color(1.0f, 0.72f, 0.32f);
					}
					detail += vformat(String::utf8("\n状态：%s · %d/%d 步 · %d 次工具 · %.1f 秒 · %d 次派出"),
							_status_label(status), steps, max_steps, tool_calls, double(elapsed_ms) / 1000.0, count);
					if (!pending_write.is_empty()) {
						detail += vformat(String::utf8("\n等待批准：%s（调用 %s）"), String(pending_write.get("tool", "")), String(pending_write.get("call_id", "")));
					}
					if (bool(state.get("write_enabled", false))) {
						detail += String::utf8("\n权限：受控写入（每次写由负责人批准）");
					} else {
						detail += String::utf8("\n权限：只读");
					}
					const String task = String(state.get("task", "")).strip_edges();
					if (!task.is_empty()) {
						detail += String::utf8("\n任务：") + (task.length() > 120 ? task.substr(0, 120) + String::utf8("…") : task);
						card_note = task.replace("\n", " ");
					}
				} else {
					detail += String::utf8("\n状态：待命，尚未派出");
					card_note = String::utf8("待命 · ") + detail;
				}
			}

			title_label->add_theme_color_override("font_color", is_lead ? kAgentAccent : kAgentText);
			subtitle_label->set_text(status_text);
			subtitle_label->add_theme_color_override("font_color", status_color);
			if (note_label != nullptr) {
				if (card_note.length() > 44) {
					card_note = card_note.substr(0, 44) + String::utf8("…");
				}
				note_label->set_text(card_note);
				// Idle roles keep a two-line card; only the lead and roles with
				// live state spend a third line on the task summary.
				note_label->set_visible(!card_note.is_empty() && (is_lead || active_state));
			}
			card->set_tooltip_text(detail);
			card->add_theme_style_override("panel",
					_agent_stylebox(is_lead ? Color(0.09f, 0.13f, 0.20f) : kAgentPanel,
							is_lead ? kAgentAccent : status_color, 7, 6, 1));
		}
	}

	if (agents_active != nullptr) {
		while (agents_active->get_child_count() > 0) {
			Node *child = agents_active->get_child(0);
			agents_active->remove_child(child);
			child->queue_free();
		}
		int running_count = 0;
		int done_count = 0;
		int failed_count = 0;
		for (int i = 0; i < members.size(); i++) {
			if (members[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary member = members[i];
			const String role = String(member.get("name", ""));
			const Variant state_value = role_states.get(role, Variant());
			if (state_value.get_type() != Variant::DICTIONARY) {
				continue;
			}
			const String status = String(Dictionary(state_value).get("status", ""));
			if (status == "running") {
				running_count++;
			} else if (status == "done") {
				done_count++;
			} else if (status == "failed" || status == "timeout") {
				failed_count++;
			}
		}

		Label *active_header = memnew(Label);
		active_header->set_name("AgentsActiveTitle");
		active_header->set_text(vformat(String::utf8("团队动态 · 运行 %d · 完成 %d%s"),
				running_count, done_count, failed_count > 0 ? vformat(String::utf8(" · 失败 %d"), failed_count) : String()));
		active_header->add_theme_font_size_override("font_size", 10);
		active_header->add_theme_color_override("font_color", kAgentMuted);
		agents_active->add_child(active_header);

		auto add_activity_row = [&](const Dictionary &p_member, const Dictionary &p_state) {
			const String role = String(p_member.get("name", ""));
			const String label = String(p_member.get("label", _role_label(role)));
			const String status = String(p_state.get("status", ""));
			const int steps = int(p_state.get("steps", 0));
			const int max_steps = int(p_state.get("max_steps", 0));
			const int tool_calls = int(p_state.get("tool_call_count", 0));
			const int elapsed_ms = int(p_state.get("elapsed_ms", 0));
			const Dictionary pending_write = p_state.get("pending_write", Dictionary());
			const bool pending = !pending_write.is_empty();
			String status_text;
			Color status_color = kAgentMuted;
			if (pending) {
				status_text = String::utf8("待批准");
				status_color = kAgentAmber;
			} else if (status == "queued") {
				status_text = String::utf8("排队中");
				status_color = Color(0.52f, 0.72f, 1.0f);
			} else if (status == "running") {
				status_text = vformat(String::utf8("运行中 %d/%d"), steps, max_steps);
				status_color = kAgentAccent;
			} else if (status == "done") {
				status_text = elapsed_ms >= 100
						? vformat(String::utf8("完成 %.1fs"), double(elapsed_ms) / 1000.0)
						: String::utf8("完成");
				status_color = Color(0.55f, 0.88f, 0.6f);
			} else if (status == "failed" || status == "timeout") {
				status_text = _status_label(status);
				status_color = kAgentRed;
			} else if (status == "cancelled") {
				status_text = String::utf8("已取消");
			} else if (status == "interrupted") {
				status_text = String::utf8("已中断");
				status_color = kAgentAmber;
			} else {
				status_text = status.is_empty() ? String::utf8("待命") : _status_label(status);
			}

			String task = String(p_state.get("task", "")).strip_edges().replace("\n", " ");
			const String member_text = String(p_state.get("text", "")).strip_edges();
			if (status == "done" && !member_text.is_empty()) {
				task = _first_content_line(member_text);
			} else {
				task = _team_task_tail(String(p_state.get("task", ""))).replace("\n", " ");
			}
			if (task.length() > 46) {
				task = task.substr(0, 46) + String::utf8("…");
			}
			if (task.is_empty()) {
				task = String(p_state.get("text", "")).strip_edges().replace("\n", " ");
				if (task.length() > 46) {
					task = task.substr(0, 46) + String::utf8("…");
				}
			}

			HBoxContainer *row = memnew(HBoxContainer);
			row->set_name("AgentsActiveRow_" + role);
			row->add_theme_constant_override("separation", 4);
			row->set_custom_minimum_size(Size2(0, 20));
			agents_active->add_child(row);

			Label *dot = memnew(Label);
			dot->set_text(String::utf8("●"));
			dot->add_theme_font_size_override("font_size", 8);
			dot->add_theme_color_override("font_color", status_color);
			row->add_child(dot);

			Label *name = memnew(Label);
			name->set_text(label);
			name->set_custom_minimum_size(Size2(64, 0));
			name->set_clip_text(true);
			name->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			name->add_theme_font_size_override("font_size", 10);
			name->add_theme_color_override("font_color", kAgentText);
			row->add_child(name);

			Label *state_label = memnew(Label);
			state_label->set_text(status_text);
			state_label->set_custom_minimum_size(Size2(80, 0));
			state_label->add_theme_font_size_override("font_size", 9);
			state_label->add_theme_color_override("font_color", status_color);
			row->add_child(state_label);

			Label *task_label = memnew(Label);
			task_label->set_text(task);
			task_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			task_label->set_clip_text(true);
			task_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			task_label->add_theme_font_size_override("font_size", 9);
			task_label->add_theme_color_override("font_color", kAgentMuted);
			row->add_child(task_label);
			row->set_tooltip_text(vformat(String::utf8("%s · %s\n任务：%s\n步数 %d/%d · 工具 %d 次 · %.1f 秒"),
					label, status_text, String(p_state.get("task", "")), steps, max_steps,
					tool_calls, double(elapsed_ms) / 1000.0));
		};

		// Running and waiting roles first; completed/failed rows are recent
		// history, not the primary action surface.
		int shown = 0;
		for (int pass = 0; pass < 2 && shown < 8; pass++) {
			for (int i = 0; i < members.size() && shown < 8; i++) {
				if (members[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary member = members[i];
				const String role = String(member.get("name", ""));
				const Variant state_value = role_states.get(role, Variant());
				if (state_value.get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary state = state_value;
				const String status = String(state.get("status", ""));
				const bool active = status == "running" || status == "queued" ||
						!Dictionary(state.get("pending_write", Dictionary())).is_empty();
				if (pass == 0 && active) {
					add_activity_row(member, state);
					shown++;
				} else if (pass == 1 && !active &&
						(status == "done" || status == "failed" || status == "timeout" ||
								status == "cancelled" || status == "interrupted")) {
					add_activity_row(member, state);
					shown++;
				}
			}
		}
		if (shown == 0) {
			Label *empty = memnew(Label);
			empty->set_name("AgentsActiveEmpty");
			empty->set_text(String::utf8("暂无运行中的成员；在对话里让项目负责人派工，或展开岗位目录查看角色。"));
			empty->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
			empty->add_theme_font_size_override("font_size", 9);
			empty->add_theme_color_override("font_color", kAgentMuted);
			agents_active->add_child(empty);
		} else if (shown < members.size()) {
			Label *more = memnew(Label);
			more->set_name("AgentsActiveMore");
			more->set_text(vformat(String::utf8("另有 %d 个角色待命，展开岗位目录查看"), members.size() - shown));
			more->add_theme_font_size_override("font_size", 9);
			more->add_theme_color_override("font_color", kAgentMuted);
			agents_active->add_child(more);
		}
	}
	if (agents_roster_toggle != nullptr) {
		agents_roster_toggle->set_text(agents_roster_expanded
				? String::utf8("收起岗位")
				: vformat(String::utf8("岗位目录（%d）"), members.size() + 1));
	}

	String member_names;
	for (int i = 0; i < members.size(); i++) {
		if (members[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary member = members[i];
		const String name = String(member.get("name", ""));
		if (!member_names.is_empty()) {
			member_names += String::utf8("、");
		}
		member_names += String(member.get("label", _role_label(name)));
	}
	const int running = int(summary.get("running", 0));
	const int writes_pending = int(summary.get("writes_pending", 0));
	String pending_line;
	if (writes_pending > 0) {
		pending_line = vformat(String::utf8("\n等待批准：%d 个成员写入"), writes_pending);
	}
	String recent_line;
	if (!team_history.is_empty() && team_history[0].get_type() == Variant::DICTIONARY) {
		const Dictionary recent = team_history[0];
		String recent_text = String(recent.get("text", "")).strip_edges().replace("\n", " ");
		if (recent_text.length() > 90) {
			recent_text = recent_text.substr(0, 90) + String::utf8("…");
		}
		recent_line = vformat(String::utf8("\n上次：%s · %s%s"),
				String(recent.get("role_label", _role_label(String(recent.get("role", ""))))),
				_status_label(String(recent.get("status", ""))),
				recent_text.is_empty() ? String() : String::utf8(" · ") + recent_text);
	}
	agents_roster->set_text(vformat(String::utf8("团队：%s · 负责人：%s\n成员（%d）：%s%s%s"),
			team_name, lead_label, members.size(),
			member_names.is_empty() ? String::utf8("暂无") : member_names, pending_line, recent_line));
	// The dock is narrow; the roster is reference detail, not the primary
	// reading line. Keep the node current for probes and expose it as tooltip.
	agents_roster->set_visible(false);
	if (agents_status != nullptr) {
		agents_status->set_tooltip_text(agents_roster->get_text());
	}
}

void AgentDock::_toggle_agents_roster(bool p_expanded) {
	agents_roster_expanded = p_expanded;
	if (agents_roster_cards != nullptr) {
		agents_roster_cards->set_visible(p_expanded && !agents_report_pinned);
	}
	if (agents_roster_toggle != nullptr) {
		agents_roster_toggle->set_text(p_expanded
				? String::utf8("收起岗位")
				: String::utf8("岗位目录"));
	}
}

void AgentDock::_set_team_auto_resume(bool p_enabled) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary result = host->llm_team_auto_resume(host->chat_active_id(), p_enabled);
	if (agents_status != nullptr) {
		agents_status->set_text(_error_message_label(String(result.get("message", p_enabled ? String::utf8("自动续跑已开启。") : String::utf8("自动续跑已关闭。")))));
	}
	_render_agents_roster(host);
	_render_subagents(host);
}

void AgentDock::_decide_team_write(bool p_approve) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const String chat_id = host->chat_active_id();
	const Dictionary status = host->llm_team_status(chat_id);
	const Array children = status.get("children", Array());
	String child_id;
	String tool;
	for (int i = 0; i < children.size(); i++) {
		if (children[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary child = children[i];
		const Dictionary pending = child.get("pending_write", Dictionary());
		if (pending.is_empty()) {
			continue;
		}
		child_id = String(child.get("child_id", child.get("id", "")));
		tool = String(pending.get("tool", ""));
		break;
	}
	if (child_id.is_empty()) {
		if (agents_status != nullptr) {
			agents_status->set_text(String::utf8("当前没有等待批准的成员写入。"));
		}
		_render_agents_roster(host);
		return;
	}
	const Dictionary out = host->llm_team_approve(
			chat_id, child_id, p_approve,
			p_approve ? String() : String::utf8("用户在团队页拒绝了成员写入"),
			"user");
	if (bool(out.get("ok", false))) {
		if (agents_status != nullptr) {
			agents_status->set_text(p_approve
					? vformat(String::utf8("已批准成员写入 · %s；下一帧执行。"), tool)
					: vformat(String::utf8("已拒绝成员写入 · %s；不会落盘。"), tool));
		}
	} else if (agents_status != nullptr) {
		const String code = String(out.get("code", ""));
		agents_status->set_text(code.is_empty()
				? String::utf8("写入审批失败，请刷新团队页后重试。")
				: vformat(String::utf8("写入审批失败（%s），请刷新团队页后重试。"), code));
	}
	_render_agents_roster(host);
	_render_subagents(host);
}

void AgentDock::_render_team_report(AgentHost *p_host) {
	if (p_host == nullptr || agents_view == nullptr) {
		return;
	}
	const Dictionary result = p_host->llm_team_report(p_host->chat_active_id());
	if (!bool(result.get("ok", false))) {
		if (agents_status != nullptr) {
			agents_status->set_text(String::utf8("汇总失败：团队策略或会话不可用。"));
		}
		return;
	}
	agents_view->clear();
	agents_view->add_text(String(result.get("report", "")));
	agents_view->scroll_to_line(0);
	if (agents_status != nullptr) {
		const Dictionary summary = result.get("summary", Dictionary());
		String status_text = vformat(String::utf8("团队汇总报告 · 完成 %d · 运行中 %d · 排队 %d · 失败 %d"),
				int(summary.get("done", 0)), int(summary.get("running", 0)), int(summary.get("queued", 0)), int(summary.get("failed", 0)));
		const int writes_pending = int(summary.get("writes_pending", 0));
		if (writes_pending > 0) {
			status_text += vformat(String::utf8(" · 待批准写入 %d"), writes_pending);
		}
		agents_status->set_text(status_text);
	}
	if (agents_cancel != nullptr) {
		agents_cancel->set_disabled(true);
		agents_cancel->set_visible(false);
	}
}

void AgentDock::_show_team_report() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	if (agents_report_pinned) {
		// Return to the member list and the selected member's detail.
		agents_report_pinned = false;
		if (agents_report != nullptr) {
			agents_report->set_text(String::utf8("汇总报告"));
		}
		last_subagents_signature = String();
		_render_subagents(host);
		return;
	}
	agents_report_pinned = true;
	selected_subagent_id = String();
	if (agents_list != nullptr) {
		agents_list->deselect_all();
		agents_list->set_visible(false);
		agents_list->set_custom_minimum_size(Size2(0, 0));
	}
	if (agents_roster != nullptr) {
		agents_roster->set_visible(false);
	}
	if (agents_roster_cards != nullptr) {
		agents_roster_cards->set_visible(false);
	}
	if (agents_active != nullptr) {
		agents_active->set_visible(false);
	}
	if (agents_roster_toggle != nullptr) {
		agents_roster_toggle->set_visible(false);
	}
	if (agents_report != nullptr) {
		agents_report->set_text(String::utf8("返回成员"));
	}
	_render_team_report(host);
}

String AgentDock::_recent_chat_summary(AgentHost *p_host) const {
	if (p_host == nullptr) {
		return String::utf8("当前会话还没有消息。");
	}
	const Array history = p_host->llm_history();
	String user_text;
	String assistant_text;
	for (int i = history.size() - 1; i >= 0; i--) {
		if (history[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = history[i];
		const String role = String(message.get("role", ""));
		const String content = String(message.get("content", "")).strip_edges();
		if (content.is_empty()) {
			continue;
		}
		if (role == "user" && user_text.is_empty()) {
			user_text = content;
		} else if (role == "assistant" && assistant_text.is_empty()) {
			assistant_text = content;
		}
		if (!user_text.is_empty() && !assistant_text.is_empty()) {
			break;
		}
	}
	if (user_text.is_empty() && assistant_text.is_empty()) {
		return String::utf8("当前会话还没有消息。");
	}
	String summary;
	if (!user_text.is_empty()) {
		summary += String::utf8("用户：") + _shorten(user_text.replace("\n", " "), 32);
	}
	if (!assistant_text.is_empty()) {
		if (!summary.is_empty()) {
			summary += "\n";
		}
		summary += String::utf8("智能体：") + _shorten(assistant_text.replace("\n", " "), 90);
	}
	return summary;
}

void AgentDock::_open_workbench() {
	if (workbench_surface == nullptr || tabs == nullptr) {
		return;
	}
	_close_chat_history();
	tabs->set_visible(false);
	if (workbench_context_bar != nullptr) {
		workbench_context_bar->set_visible(false);
	}
	workbench_surface->set_visible(true);
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		_update_workbench_surface(host, host->get_snapshot(), host->get_snapshot().get("task", Variant()));
	}
	Control *back = Object::cast_to<Control>(workbench_surface->find_child("WorkbenchBack", true, false));
	if (back != nullptr) {
		back->grab_focus();
	}
}

void AgentDock::_close_workbench() {
	if (workbench_surface == nullptr || tabs == nullptr) {
		return;
	}
	workbench_surface->set_visible(false);
	tabs->set_visible(true);
	_select_workbench_tab(0);
	if (chat_input != nullptr) {
		chat_input->grab_focus();
	}
}

void AgentDock::_on_workbench_auto_resume_toggled(bool p_enabled) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	host->llm_team_auto_resume(host->chat_active_id(), p_enabled);
}

void AgentDock::_toggle_workbench_queue() {
	workbench_queue_expanded = !workbench_queue_expanded;
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		_update_workbench_surface(host, host->get_snapshot(), host->get_snapshot().get("task", Variant()));
	}
}

void AgentDock::_toggle_workbench_activity() {
	workbench_activity_expanded = !workbench_activity_expanded;
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		_update_workbench_surface(host, host->get_snapshot(), host->get_snapshot().get("task", Variant()));
	}
}

void AgentDock::_toggle_workbench_task_steps() {
	workbench_task_steps_expanded = !workbench_task_steps_expanded;
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		_update_workbench_surface(host, host->get_snapshot(), host->get_snapshot().get("task", Variant()));
	}
}

void AgentDock::_on_workbench_more(int p_id) {
	if (p_id == 0) {
		_toggle_chat_history();
		return;
	}
	if (p_id == 1) {
		AgentHost *host = AgentHost::get_singleton();
		if (host != nullptr) {
			_update_workbench_surface(host, host->get_snapshot(), host->get_snapshot().get("task", Variant()));
		}
		return;
	}
	if (p_id == 2) {
		_close_workbench();
	}
}

void AgentDock::_show_workbench_row_details(const String &p_title, const String &p_body) {
	if (workbench_row_details == nullptr || workbench_row_details_text == nullptr) {
		return;
	}
	workbench_row_details->set_title(p_title.is_empty() ? String::utf8("工作台详情") : p_title);
	workbench_row_details_text->clear();
	workbench_row_details_text->add_text(p_body);
	workbench_row_details->popup_centered();
}

void AgentDock::_on_workbench_queue_row_input(const Ref<InputEvent> &p_event, const Dictionary &p_item, Control *p_anchor) {
	const Ref<InputEventMouseButton> mouse = p_event;
	if (mouse.is_valid() && mouse->is_pressed() && mouse->get_button_index() == MouseButton::RIGHT) {
		_open_workbench_queue_menu(p_item, p_anchor);
	}
}

void AgentDock::_open_workbench_queue_menu(const Dictionary &p_item, Control *p_anchor) {
	if (workbench_queue_menu == nullptr || p_anchor == nullptr) {
		return;
	}
	workbench_queue_menu_task_id = String(p_item.get("id", ""));
	workbench_queue_menu_payload = JSON::stringify(p_item);
	const Vector2 screen = p_anchor->get_screen_position() + Vector2(0, p_anchor->get_size().y);
	workbench_queue_menu->set_position(Vector2i(int(screen.x), int(screen.y)));
	workbench_queue_menu->popup();
}

void AgentDock::_on_workbench_queue_menu(int p_id) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	if (p_id == 0) {
		_show_workbench_row_details(String::utf8("队列任务"), workbench_queue_menu_payload);
		return;
	}
	Dictionary out;
	const String chat_id = host->chat_active_id();
	if (p_id == 1 || p_id == 2) {
		out = host->llm_team_queue_move(chat_id, workbench_queue_menu_task_id, p_id == 1 ? -1 : 1);
	} else if (p_id == 3) {
		out = host->llm_team_cancel(chat_id, String(), workbench_queue_menu_task_id);
	}
	if (chat_status != nullptr) {
		if (bool(out.get("ok", false))) {
			chat_status->set_text(p_id == 3 ? String::utf8("已取消排队任务。")
					: (p_id == 1 ? String::utf8("排队任务已上移。") : String::utf8("排队任务已下移。")));
		} else if (!out.is_empty()) {
			chat_status->set_text(vformat(String::utf8("队列操作失败：%s"),
					_error_message_label(String(out.get("message", "")))));
		}
	}
	_update_workbench_surface(host, host->get_snapshot(), host->get_snapshot().get("task", Variant()));
}

void AgentDock::_pause_workbench_member(const String &p_child_id) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || p_child_id.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_subagent_pause(host->chat_active_id(), p_child_id);
	if (chat_status != nullptr) {
		chat_status->set_text(bool(out.get("ok", false))
				? String::utf8("成员会在当前步骤结束后暂停。")
				: vformat(String::utf8("暂停成员失败：%s"), _error_message_label(String(out.get("message", "")))));
	}
	_update_workbench_surface(host, host->get_snapshot(), host->get_snapshot().get("task", Variant()));
}

void AgentDock::_resume_workbench_member(const String &p_child_id) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || p_child_id.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_subagent_resume(host->chat_active_id(), p_child_id);
	if (chat_status != nullptr) {
		chat_status->set_text(bool(out.get("ok", false))
				? String::utf8("成员已继续执行。")
				: vformat(String::utf8("继续成员失败：%s"), _error_message_label(String(out.get("message", "")))));
	}
	_update_workbench_surface(host, host->get_snapshot(), host->get_snapshot().get("task", Variant()));
}

void AgentDock::_stop_workbench_member(const String &p_child_id) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || p_child_id.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_subagent_cancel(host->chat_active_id(), p_child_id,
			String::utf8("stopped from workbench"));
	if (bool(out.get("ok", false))) {
		if (chat_status != nullptr) {
			chat_status->set_text(String::utf8("已停止一个团队成员的当前任务。"));
		}
	} else if (chat_status != nullptr) {
		chat_status->set_text(vformat(String::utf8("停止成员失败：%s"),
				_error_message_label(String(out.get("message", "")))));
	}
	_update_workbench_surface(host, host->get_snapshot(), host->get_snapshot().get("task", Variant()));
}

void AgentDock::_use_workbench_next_step() {
	if (workbench_next_suggestion.strip_edges().is_empty()) {
		return;
	}
	if (chat_input != nullptr) {
		chat_input->set_text(workbench_next_suggestion);
	}
	_close_workbench();
	_send_chat();
}

void AgentDock::_update_workbench_surface(AgentHost *p_host, const Dictionary &p_snapshot, const Variant &p_task) {
	if (workbench_surface == nullptr || p_host == nullptr) {
		return;
	}
	const String chat_id = p_host->chat_active_id();
	const Array members = p_host->llm_subagents(chat_id);
	const Dictionary roster = p_host->llm_team_roster(chat_id);
	const Dictionary summary = roster.get("summary", Dictionary());
	const Array queue = roster.get("queue", Array());
	const int running = int(summary.get("running", 0));
	const int paused = int(summary.get("paused", 0));
	const int approvals = p_host->llm_pending_approvals().size();
	auto reset_rows = [](VBoxContainer *p_rows) {
		if (p_rows == nullptr) {
			return;
		}
		for (int i = p_rows->get_child_count() - 1; i >= 0; i--) {
			Node *row = p_rows->get_child(i);
			p_rows->remove_child(row);
			row->queue_free();
		}
	};
	if (workbench_head_badge != nullptr) {
		String badge;
		if (running > 0) {
			badge = vformat(String::utf8("%d 名成员运行中"), running);
		} else if (paused > 0) {
			badge = vformat(String::utf8("%d 名成员已暂停"), paused);
		} else if (!queue.is_empty()) {
			badge = vformat(String::utf8("待命 · 排队 %d"), queue.size());
		} else {
			badge = String::utf8("待命");
		}
		if (paused > 0 && running > 0) {
			badge += vformat(String::utf8(" · %d 暂停"), paused);
		}
		if (approvals > 0) {
			badge += vformat(String::utf8(" · %d 个待批准"), approvals);
		}
		workbench_head_badge->set_text(badge);
		workbench_head_badge->add_theme_color_override("font_color",
				approvals > 0 ? Color(0.96f, 0.72f, 0.3f) : (running > 0 ? kAgentAccent : kAgentMuted));
	}
	if (workbench_auto_resume != nullptr) {
		workbench_auto_resume->set_pressed_no_signal(bool(roster.get("auto_resume", true)));
	}
	if (workbench_subtitle != nullptr) {
		const int role_count = Array(roster.get("members", Array())).size();
		String task_title;
		int task_done = 0;
		int task_total = 0;
		if (p_task.get_type() == Variant::DICTIONARY && !Dictionary(p_task).is_empty()) {
			const Dictionary task = p_task;
			task_title = String(task.get("title", "")).strip_edges();
			const Array steps = task.get("steps", Array());
			task_total = steps.size();
			for (int i = 0; i < steps.size(); i++) {
				if (steps[i].get_type() == Variant::DICTIONARY &&
						String(Dictionary(steps[i]).get("state", "pending")) == "done") {
					task_done++;
				}
			}
		}
		if (!task_title.is_empty()) {			String detail;
			if (approvals > 0) {
				detail = vformat(String::utf8("%d 个任务等待批准"), approvals);
			} else if (task_total > 0) {
				detail = vformat(String::utf8("%d/%d 步"), task_done, task_total);
			}
			workbench_subtitle->set_text(detail.is_empty() ? task_title : task_title + String::utf8(" · ") + detail);
		} else if (members.is_empty() && queue.is_empty()) {
			workbench_subtitle->set_text(String::utf8("团队、任务、活动是一条纵向工作线。"));
		} else {
			workbench_subtitle->set_text(vformat(String::utf8("%d 个角色 · 运行 %d · 排队 %d"),
					role_count, running, queue.size()));
		}
	}

	if (workbench_task_status != nullptr && workbench_task_log != nullptr) {
		workbench_task_log->clear();
		workbench_next_suggestion = String();
		if (workbench_task_progress != nullptr) {
			workbench_task_progress->set_visible(false);
			workbench_task_progress->set_value(0);
		}
		if (p_task.get_type() != Variant::DICTIONARY || Dictionary(p_task).is_empty()) {
			if (workbench_task_title != nullptr) {
				workbench_task_title->set_text(String::utf8("当前任务"));
			}
			workbench_task_status->set_text(String::utf8("还没有任务计划"));
			workbench_task_log->add_text(String::utf8("让智能体调用 task.plan 后，当前任务与步骤会显示在这里。\n"));
			if (workbench_task_steps != nullptr) {
				workbench_task_steps->set_visible(false);
			}
			workbench_next_suggestion = String::utf8("先帮我规划这个任务，再开始执行。");
		} else {
			const Dictionary task = p_task;
			const String state = String(task.get("state", "planning"));
			const Array steps = task.get("steps", Array());
			int done_steps = 0;
			String next_id;
			String next_intent;
			for (int i = 0; i < steps.size(); i++) {
				if (steps[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary step = steps[i];
				const String step_state = String(step.get("state", "pending"));
				if (step_state == "done") {
					done_steps++;
				} else if (next_intent.is_empty() && step_state != "cancelled") {
					next_id = String(step.get("id", ""));
					next_intent = String(step.get("intent", ""));
				}
			}
			workbench_task_status->set_text(vformat(String::utf8("%s · %d/%d 步"),
					_status_label(state), done_steps, steps.size()));
			if (workbench_task_progress != nullptr) {
				workbench_task_progress->set_visible(!steps.is_empty());
				workbench_task_progress->set_max(MAX(1, steps.size()));
				workbench_task_progress->set_value(done_steps);
			}
			if (workbench_task_steps != nullptr) {
				workbench_task_steps->set_visible(!steps.is_empty());
				workbench_task_steps->set_text(workbench_task_steps_expanded ? String::utf8("收起") : String::utf8("步骤"));
			}
			if (workbench_task_title != nullptr) {
				const String task_title_text = String(task.get("title", String::utf8("未命名任务"))).strip_edges();
				workbench_task_title->set_text(task_title_text.is_empty() ? String::utf8("当前任务") : task_title_text);
			}
			if (!workbench_task_steps_expanded) {
				workbench_task_log->push_color(kAgentMuted);
				if (!next_id.is_empty()) {
					workbench_task_log->add_text(vformat(String::utf8("下一步：%s  %s\n"), next_id, next_intent));
				} else {
					workbench_task_log->add_text(String::utf8("全部步骤已完成\n"));
				}
				workbench_task_log->pop();
				workbench_task_log->push_color(Color(kAgentMuted, 0.9f));
				workbench_task_log->add_text(vformat(String::utf8("共 %d 步 · 已完成 %d\n"), steps.size(), done_steps));
				workbench_task_log->pop();
			} else {
				for (int i = 0; i < steps.size() && i < 12; i++) {
					if (steps[i].get_type() != Variant::DICTIONARY) {
						continue;
					}
					const Dictionary step = steps[i];
					const String step_state = String(step.get("state", "pending"));
					String icon = String::utf8("·");
					if (step_state == "done") {
						icon = String::utf8("✓");
					} else if (step_state == "running") {
						icon = String::utf8("→");
					} else if (step_state == "failed") {
						icon = String::utf8("!");
					}
					workbench_task_log->push_color(_task_state_color(step_state));
					workbench_task_log->add_text(vformat(String::utf8("%s %s  %s\n"), icon,
							String(step.get("id", "?")), String(step.get("intent", ""))));
					workbench_task_log->pop();
				}
			}
			if (!next_intent.is_empty()) {
				workbench_next_suggestion = String::utf8("继续执行下一步：") + next_intent;
			} else {
				workbench_next_suggestion = String::utf8("这个任务已经完成，帮我检查结果并给出下一步建议。");
			}
		}
	}

	if (workbench_team_status != nullptr && workbench_team_log != nullptr) {
		workbench_team_status->set_text(paused > 0
				? vformat(String::utf8("%d 人运行 · %d 暂停"), running, paused)
				: vformat(String::utf8("%d 人运行"), running));
		workbench_team_log->clear();
		const Array roles = roster.get("members", Array());
		Dictionary role_labels;
		for (int i = 0; i < roles.size(); i++) {
			if (roles[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary role_info = roles[i];
			role_labels[String(role_info.get("name", ""))] = String(role_info.get("label", role_info.get("name", "")));
		}
		if (workbench_team_rows != nullptr) {
			for (int i = workbench_team_rows->get_child_count() - 1; i >= 0; i--) {
				Node *row = workbench_team_rows->get_child(i);
				workbench_team_rows->remove_child(row);
				row->queue_free();
			}
			workbench_team_rows->set_visible(!members.is_empty());
		}
		if (members.is_empty()) {
			workbench_team_log->set_visible(true);
			if (!queue.is_empty() && !bool(roster.get("auto_resume", false))) {
				workbench_team_log->add_text(String::utf8("队列已暂停：打开自动续跑后开始执行。\n"));
			} else if (!queue.is_empty()) {
				workbench_team_log->add_text(String::utf8("正在领取队列任务…\n"));
			} else {
				workbench_team_log->add_text(String::utf8("还没有运行中的成员。\n"));
			}
			if (!roles.is_empty()) {
				String names;
				for (int i = 0; i < roles.size(); i++) {
					if (roles[i].get_type() != Variant::DICTIONARY) {
						continue;
					}
					if (!names.is_empty()) {
						names += String::utf8("、");
					}
					names += String(Dictionary(roles[i]).get("label", Dictionary(roles[i]).get("name", "")));
				}
				if (!names.is_empty()) {
					workbench_team_log->add_text(String::utf8("可用角色：") + names + "\n");
				}
			}
		} else {
			workbench_team_log->set_visible(false);
			for (int i = 0; i < members.size() && i < 8; i++) {
				if (members[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary member = members[i];
				const Array member_roles = member.get("roles", Array());
				const String role = member_roles.is_empty() ? String() : String(member_roles[0]);
				const String role_label = String(role_labels.get(role, role.is_empty() ? String::utf8("成员") : role));
				const String status = String(member.get("status", "idle"));
				if (workbench_team_rows == nullptr) {
					continue;
				}

				HBoxContainer *row = memnew(HBoxContainer);
				row->set_name(vformat("WorkbenchMember%d", i + 1));
				row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				row->add_theme_constant_override("separation", 6);
				workbench_team_rows->add_child(row);

				PanelContainer *avatar = memnew(PanelContainer);
				avatar->set_custom_minimum_size(Size2(20, 20));
				avatar->set_v_size_flags(Control::SIZE_SHRINK_BEGIN);
				avatar->add_theme_style_override("panel", _agent_stylebox(kAgentBg, kAgentBorder, 10, 0, 1));
				row->add_child(avatar);
				Label *glyph = memnew(Label);
				glyph->set_text(role_label.substr(0, 1));
				glyph->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
				glyph->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
				glyph->add_theme_font_size_override("font_size", 9);
				glyph->add_theme_color_override("font_color", kAgentMuted);
				avatar->add_child(glyph);

				VBoxContainer *member_text = memnew(VBoxContainer);
				member_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				member_text->add_theme_constant_override("separation", 1);
				row->add_child(member_text);

				HBoxContainer *member_head = memnew(HBoxContainer);
				member_head->add_theme_constant_override("separation", 4);
				member_text->add_child(member_head);
				Label *name = memnew(Label);
				name->set_text(role_label);
				name->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				name->set_clip_text(true);
				name->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				name->add_theme_font_size_override("font_size", 10);
				name->add_theme_color_override("font_color", kAgentText);
				member_head->add_child(name);
				Label *state = memnew(Label);
				state->set_name(vformat("WorkbenchMemberState%d", i + 1));
				state->set_text(_status_label(status));
				state->add_theme_font_size_override("font_size", 9);
				state->add_theme_color_override("font_color", _task_state_color(status));
				member_head->add_child(state);
				Button *detail = memnew(Button);
				detail->set_name(vformat("WorkbenchMemberDetail%d", i + 1));
				detail->set_text(String::utf8("详情"));
				detail->set_flat(true);
				detail->set_focus_mode(Control::FOCUS_ALL);
				detail->set_tooltip_text(String::utf8("查看成员任务、步骤与最近输出"));
				detail->add_theme_font_size_override("font_size", 9);
				detail->add_theme_color_override("font_color", kAgentMuted);
				detail->connect("pressed", callable_mp(this, &AgentDock::_show_workbench_row_details)
						.bind(String::utf8("成员详情"), JSON::stringify(member)));
				member_head->add_child(detail);
				if (status == "running") {
					Button *pause = memnew(Button);
					pause->set_name(vformat("WorkbenchMemberPause%d", i + 1));
					pause->set_text(String::utf8("暂停"));
					pause->set_flat(true);
					pause->set_focus_mode(Control::FOCUS_ALL);
					pause->set_tooltip_text(String::utf8("当前步骤结束后暂停，不丢对话与步骤进度"));
					pause->add_theme_font_size_override("font_size", 9);
					pause->add_theme_color_override("font_color", Color(0.96f, 0.72f, 0.3f));
					pause->connect("pressed", callable_mp(this, &AgentDock::_pause_workbench_member)
							.bind(String(member.get("child_id", ""))));
					member_head->add_child(pause);
				} else if (status == "paused") {
					Button *resume = memnew(Button);
					resume->set_name(vformat("WorkbenchMemberResume%d", i + 1));
					resume->set_text(String::utf8("继续"));
					resume->set_flat(true);
					resume->set_focus_mode(Control::FOCUS_ALL);
					resume->set_tooltip_text(String::utf8("从暂停的步骤继续"));
					resume->add_theme_font_size_override("font_size", 9);
					resume->add_theme_color_override("font_color", kAgentAccent);
					resume->connect("pressed", callable_mp(this, &AgentDock::_resume_workbench_member)
							.bind(String(member.get("child_id", ""))));
					member_head->add_child(resume);
				}
				if (status == "running" || status == "pausing" || status == "paused") {
					Button *stop = memnew(Button);
					stop->set_name(vformat("WorkbenchMemberStop%d", i + 1));
					stop->set_text(TTR("Stop"));
					stop->set_flat(true);
					stop->set_focus_mode(Control::FOCUS_ALL);
					stop->set_tooltip_text(String::utf8("停止这个成员的当前任务"));
					stop->add_theme_font_size_override("font_size", 9);
					stop->add_theme_color_override("font_color", Color(1.0f, 0.55f, 0.55f));
					stop->connect("pressed", callable_mp(this, &AgentDock::_stop_workbench_member).bind(String(member.get("child_id", ""))));
					member_head->add_child(stop);
				}

				Label *task_label = memnew(Label);
				task_label->set_text(_shorten(String(member.get("task", "")).strip_edges(), 80));
				task_label->set_clip_text(true);
				task_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				task_label->add_theme_font_size_override("font_size", 9);
				task_label->add_theme_color_override("font_color", kAgentMuted);
				member_text->add_child(task_label);

				ProgressBar *bar = memnew(ProgressBar);
				bar->set_name(vformat("WorkbenchMemberProgress%d", i + 1));
				bar->set_show_percentage(false);
				bar->set_custom_minimum_size(Size2(0, 2));
				bar->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				bar->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				bar->add_theme_style_override("background", _agent_stylebox(kAgentBg, kAgentBorder, 1, 0, 0));
				bar->add_theme_style_override("fill", _agent_stylebox(kAgentAccent, kAgentAccent, 1, 0, 0));
				const int max_steps = MAX(1, int(member.get("max_steps", 0)));
				bar->set_max(max_steps);
				bar->set_value(MIN(max_steps, int(member.get("steps", 0))));
				member_text->add_child(bar);
			}
		}
	}

	if (workbench_queue_status != nullptr && workbench_queue_log != nullptr) {
		workbench_queue_status->set_text(vformat(String::utf8("排队 %d"), queue.size()));
		workbench_queue_log->clear();
		if (workbench_queue_all != nullptr) {
			workbench_queue_all->set_visible(queue.size() > 4);
			workbench_queue_all->set_text(workbench_queue_expanded ? String::utf8("收起") : String::utf8("查看全部"));
		}
		reset_rows(workbench_queue_rows);
		if (queue.is_empty()) {
			workbench_queue_log->add_text(String::utf8("没有排队任务。\n"));
		} else {
			const int queue_limit = workbench_queue_expanded ? queue.size() : MIN(4, queue.size());
			for (int i = 0; i < queue_limit; i++) {
				if (queue[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary item = queue[i];
				const String role = String(item.get("role_label", item.get("role", String::utf8("成员"))));
				const String task_text = _shorten(String(item.get("task", "")).strip_edges(), 120);
				const uint64_t queued_ms = uint64_t(item.get("queued_ms", item.get("created_ms", 0)));
				const String wait = _elapsed_label(queued_ms);
				workbench_queue_log->add_text(vformat(String::utf8("· %s\n  %s%s · 排队%s\n"), task_text, role,
						int(item.get("resume_count", 0)) > 0 ? String::utf8("（重启续跑）") : String(),
						wait.is_empty() ? String() : String::utf8(" ") + wait));

				if (workbench_queue_rows == nullptr) {
					continue;
				}
				Button *row = memnew(Button);
				row->set_name(vformat("WorkbenchQueueRow%d", i + 1));
				row->set_flat(true);
				row->set_focus_mode(Control::FOCUS_ALL);
				row->set_custom_minimum_size(Size2(0, 38));
				row->set_tooltip_text(String::utf8("点击查看任务详情，右键打开队列操作"));
				row->connect("pressed", callable_mp(this, &AgentDock::_show_workbench_row_details).bind(String::utf8("队列任务"), JSON::stringify(item)));
				row->connect("gui_input", callable_mp(this, &AgentDock::_on_workbench_queue_row_input).bind(item, row));
				workbench_queue_rows->add_child(row);

				HBoxContainer *line = memnew(HBoxContainer);
				line->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
				line->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				line->add_theme_constant_override("separation", 7);
				row->add_child(line);

				PanelContainer *dot = memnew(PanelContainer);
				dot->set_custom_minimum_size(Size2(6, 6));
				dot->set_h_size_flags(Control::SIZE_SHRINK_CENTER);
				dot->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				dot->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				dot->add_theme_style_override("panel", _agent_stylebox(kAgentMuted, kAgentMuted, 3, 0, 0));
				line->add_child(dot);

				VBoxContainer *body = memnew(VBoxContainer);
				body->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				body->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				body->add_theme_constant_override("separation", 0);
				line->add_child(body);

				Label *task_label = memnew(Label);
				task_label->set_text(_shorten(task_text, 42));
				task_label->set_clip_text(true);
				task_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				task_label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				task_label->add_theme_font_size_override("font_size", 10);
				task_label->add_theme_color_override("font_color", kAgentText);
				body->add_child(task_label);

				Label *meta = memnew(Label);
				meta->set_text(vformat(String::utf8("%s · 排队%s"), role,
						int(item.get("resume_count", 0)) > 0 ? String::utf8(" · 重启续跑") : String()));
				meta->set_clip_text(true);
				meta->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				meta->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				meta->add_theme_font_size_override("font_size", 9);
				meta->add_theme_color_override("font_color", kAgentMuted);
				body->add_child(meta);

				Label *time_label = memnew(Label);
				time_label->set_name(vformat("WorkbenchQueueTime%d", i + 1));
				time_label->set_text(wait.is_empty() ? String::utf8("刚刚") : wait);
				time_label->set_custom_minimum_size(Size2(46, 0));
				time_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
				time_label->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				time_label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				time_label->add_theme_font_size_override("font_size", 9);
				time_label->add_theme_color_override("font_color", kAgentMuted);
				line->add_child(time_label);
				row->set_meta("then_ms", int64_t(queued_ms));
				row->set_meta("time_label", row->get_path_to(time_label));
			}
		}
	}

	if (workbench_activity_status != nullptr && workbench_activity_log != nullptr) {
		const Array recent_calls = p_host->get_recent_calls(12, chat_id);
		workbench_activity_status->set_text(vformat(String::utf8("最近 %d 次"), recent_calls.size()));
		workbench_activity_log->clear();
		if (workbench_activity_all != nullptr) {
			workbench_activity_all->set_visible(recent_calls.size() > 3);
			workbench_activity_all->set_text(workbench_activity_expanded ? String::utf8("收起") : String::utf8("查看全部"));
		}
		reset_rows(workbench_activity_rows);
		if (recent_calls.is_empty()) {
			workbench_activity_log->add_text(String::utf8("还没有工具调用。\n"));
		} else {
			const int activity_limit = workbench_activity_expanded ? recent_calls.size() : MIN(3, recent_calls.size());
			for (int i = 0; i < activity_limit; i++) {
				if (recent_calls[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary call = recent_calls[i];
				const bool ok = bool(call.get("ok", false));
				const String ago = _ticks_ago_label(uint64_t(call.get("at_ms", 0)));
				const String tool_name = String(call.get("name", "?"));
				const String result_text = ok ? String::utf8("成功") : _status_label(String(call.get("code", "failed")));
				workbench_activity_log->push_color(ok ? Color(0.55f, 0.86f, 0.6f) : Color(1.0f, 0.55f, 0.55f));
				workbench_activity_log->add_text(vformat(String::utf8("%s %s · %s · %d 毫秒%s\n"),
						ok ? String::utf8("✓") : String::utf8("!"),
						tool_name,
						result_text,
						int64_t(call.get("elapsed_ms", 0)),
						ago.is_empty() ? String() : String::utf8(" · ") + ago));
				workbench_activity_log->pop();

				if (workbench_activity_rows == nullptr) {
					continue;
				}
				Button *row = memnew(Button);
				row->set_name(vformat("WorkbenchActivityRow%d", i + 1));
				row->set_flat(true);
				row->set_focus_mode(Control::FOCUS_ALL);
				row->set_custom_minimum_size(Size2(0, 26));
				row->set_tooltip_text(String::utf8("点击查看调用详情"));
				row->connect("pressed", callable_mp(this, &AgentDock::_show_workbench_row_details).bind(String::utf8("工具调用详情"), JSON::stringify(call)));
				workbench_activity_rows->add_child(row);

				HBoxContainer *line = memnew(HBoxContainer);
				line->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
				line->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				line->add_theme_constant_override("separation", 7);
				row->add_child(line);

				PanelContainer *dot = memnew(PanelContainer);
				dot->set_custom_minimum_size(Size2(6, 6));
				dot->set_h_size_flags(Control::SIZE_SHRINK_CENTER);
				dot->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				dot->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				dot->add_theme_style_override("panel", _agent_stylebox(
						ok ? Color(0.45f, 0.85f, 0.55f) : Color(1.0f, 0.55f, 0.55f),
						ok ? Color(0.45f, 0.85f, 0.55f) : Color(1.0f, 0.55f, 0.55f), 3, 0, 0));
				line->add_child(dot);

				Label *text = memnew(Label);
				text->set_text(vformat(String::utf8("%s · %s · %d 毫秒"), tool_name, result_text, int64_t(call.get("elapsed_ms", 0))));
				text->set_clip_text(true);
				text->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				text->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				text->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				text->add_theme_font_size_override("font_size", 10);
				text->add_theme_color_override("font_color", kAgentText);
				line->add_child(text);

				Label *time_label = memnew(Label);
				time_label->set_name(vformat("WorkbenchActivityTime%d", i + 1));
				time_label->set_text(ago.is_empty() ? String::utf8("刚刚") : ago);
				time_label->set_custom_minimum_size(Size2(46, 0));
				time_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
				time_label->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				time_label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				time_label->add_theme_font_size_override("font_size", 9);
				time_label->add_theme_color_override("font_color", kAgentMuted);
				line->add_child(time_label);
				row->set_meta("then_ms", int64_t(call.get("at_ms", 0)));
				row->set_meta("time_label", row->get_path_to(time_label));
			}
		}
	}

	if (workbench_next_log != nullptr) {
		workbench_next_log->clear();
		if (workbench_next_suggestion.strip_edges().is_empty()) {
			workbench_next_log->add_text(String::utf8("当前没有明确的下一步。\n"));
		} else {
			workbench_next_log->add_text(workbench_next_suggestion + "\n");
		}
	}
	if (workbench_next_action != nullptr) {
		workbench_next_action->set_visible(!workbench_next_suggestion.strip_edges().is_empty());
	}
	if (workbench_footer_hint != nullptr) {
		if (members.is_empty() && queue.is_empty()) {
			workbench_footer_hint->set_text(String::utf8("团队状态来自当前会话；返回对话可继续追加目标。"));
		} else {
			workbench_footer_hint->set_text(vformat(String::utf8("运行 %d · 暂停 %d · 排队 %d · 自动续跑%s"),
					running, paused, queue.size(),
					bool(roster.get("auto_resume", true)) ? String::utf8("开") : String::utf8("关")));
		}
	}
}

void AgentDock::_refresh_workbench_relative_times() {
	auto update_rows = [](VBoxContainer *p_rows, bool p_ticks) {
		if (p_rows == nullptr) {
			return;
		}
		for (int i = 0; i < p_rows->get_child_count(); i++) {
			Button *row = Object::cast_to<Button>(p_rows->get_child(i));
			if (row == nullptr || !row->has_meta("time_label")) {
				continue;
			}
			Label *label = Object::cast_to<Label>(row->get_node_or_null(row->get_meta("time_label")));
			if (label == nullptr) {
				continue;
			}
			const uint64_t then_ms = uint64_t(int64_t(row->get_meta("then_ms", 0)));
			const String text = p_ticks ? _ticks_ago_label(then_ms) : _elapsed_label(then_ms);
			label->set_text(text.is_empty() ? String::utf8("刚刚") : text);
		}
	};
	update_rows(workbench_queue_rows, false);
	update_rows(workbench_activity_rows, true);
}

void AgentDock::_render_workbench_context(AgentHost *p_host) {
	if (p_host == nullptr) {
		return;
	}
	if (workbench_context_text != nullptr) {
		const String summary = _recent_chat_summary(p_host);
		workbench_context_text->set_text(String::utf8("最近对话 · ") + summary);
		workbench_context_text->set_tooltip_text(String::utf8("最近对话\n") + summary);
		// An empty session only needs one line; a real exchange gets the
		// three-line card so the agent's conclusion stays visible.
		workbench_context_text->set_custom_minimum_size(Size2(0, summary.begins_with(String::utf8("当前会话")) ? 18 : 52));
	}
	if (chat_team_badge != nullptr) {
		const Array members = p_host->llm_subagents(p_host->chat_active_id());
		const Dictionary roster = p_host->llm_team_roster(p_host->chat_active_id());
		const Array queue = roster.get("queue", Array());
		int running = 0;
		for (int i = 0; i < members.size(); i++) {
			if (members[i].get_type() == Variant::DICTIONARY &&
					String(Dictionary(members[i]).get("status", "")) == "running") {
				running++;
			}
		}
		if (members.is_empty() && queue.is_empty()) {
			chat_team_badge->set_visible(false);
		} else {
			String badge = vformat(String::utf8("团队 %d · 运行 %d"), members.size(), running);
			if (!queue.is_empty()) {
				badge += vformat(String::utf8(" · 排队 %d"), queue.size());
			}
			chat_team_badge->set_text(badge);
			chat_team_badge->set_tooltip_text(vformat(
					String::utf8("团队 %d 人 · 运行 %d · 排队 %d · 自动续跑%s\n点击打开团队工作台"),
					members.size(), running, queue.size(),
					bool(roster.get("auto_resume", true)) ? String::utf8("开") : String::utf8("关")));
			chat_team_badge->set_visible(true);
		}
	}
}

void AgentDock::_render_subagents(AgentHost *p_host) {
	if (agents_list == nullptr || agents_status == nullptr || agents_view == nullptr) {
		return;
	}
	_render_agents_roster(p_host);
	const Array items = p_host->llm_subagents(p_host->chat_active_id());
	const Dictionary roster = p_host->llm_team_roster(p_host->chat_active_id());
	const Array team_history = roster.get("history", Array());
	const Array team_queue = roster.get("queue", Array());
	const bool auto_resume = bool(roster.get("auto_resume", true));
	if (agents_auto_resume != nullptr) {
		agents_auto_resume->set_pressed_no_signal(auto_resume);
	}
	const bool report_mode = agents_report_pinned && (!items.is_empty() || !team_history.is_empty());
	if (agents_roster != nullptr) {
		agents_roster->set_visible(false);
	}
	if (agents_roster_cards != nullptr) {
		agents_roster_cards->set_visible(!report_mode && agents_roster_expanded);
	}
	if (agents_active != nullptr) {
		agents_active->set_visible(!report_mode);
	}
	if (agents_roster_toggle != nullptr) {
		agents_roster_toggle->set_visible(!report_mode);
	}
	if (agents_report != nullptr) {
		agents_report->set_text(report_mode ? String::utf8("返回成员") : String::utf8("汇总报告"));
	}
	const String signature = JSON::stringify(items) + "|q" + JSON::stringify(team_queue) + (auto_resume ? "|a1" : "|a0");
	if (items.is_empty()) {
		const Dictionary lead = roster.get("lead", Dictionary());
		const String lead_label = String(lead.get("label", String::utf8("负责人")));
		const Array history = team_history;
		const Array queue = team_queue;
		if (agents_report_pinned && !history.is_empty()) {
			agents_status->set_text(vformat(String::utf8("历史汇总 · %d 项团队任务（跨重启保留）"), history.size()));
			agents_list->set_visible(false);
			agents_list->set_custom_minimum_size(Size2(0, 0));
			if (agents_report != nullptr) {
				agents_report->set_disabled(false);
				agents_report->set_visible(true);
				agents_report->set_text(String::utf8("返回成员"));
			}
			if (agents_cancel != nullptr) {
				agents_cancel->set_disabled(true);
				agents_cancel->set_visible(false);
			}
			_render_team_report(p_host);
			last_subagents_signature = signature;
			return;
		}
		String status_text = queue.is_empty()
				? vformat(String::utf8("没有运行中的团队成员 · 等待%s派工"), lead_label)
				: vformat(String::utf8("没有运行中的团队成员 · 排队 %d 项"), queue.size());
		if (!history.is_empty()) {
			status_text += vformat(String::utf8(" · 历史 %d 项（跨重启保留）"), history.size());
		}
		status_text += auto_resume ? String::utf8(" · 自动续跑 开") : String::utf8(" · 自动续跑 关");
		agents_status->set_text(status_text);
		selected_subagent_id = String();
		agents_report_pinned = false;
		agents_list->set_visible(false);
		agents_list->set_custom_minimum_size(Size2(0, 0));
		agents_view->clear();
		agents_view->add_text(vformat(String::utf8("让%s调用 agent.team 组建团队后，成员会出现在这里。\n成员拥有独立上下文，默认只读；负责人可按任务授权受控写入，每次写都会暂停等待负责人批准。\n"), lead_label));
		if (!queue.is_empty()) {
			agents_view->add_text(String::utf8("\n待办队列（跨重启保留）\n"));
			for (int i = 0; i < queue.size() && i < 8; i++) {
				if (queue[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary task = queue[i];
				String task_text = String(task.get("task", "")).strip_edges();
				if (task_text.length() > 220) {
					task_text = task_text.substr(0, 220) + String::utf8("…");
				}
				agents_view->add_text(vformat(String::utf8("· %s · 排队%s\n  任务：%s\n"),
						String(task.get("role_label", _role_label(String(task.get("role", ""))))),
						int(task.get("resume_count", 0)) > 0 ? String::utf8("（重启续跑）") : String(),
						task_text));
			}
		}
		if (!history.is_empty()) {
			agents_view->add_text(String::utf8("\n最近团队历史（跨重启保留）\n"));
			for (int i = 0; i < history.size() && i < 8; i++) {
				if (history[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary task = history[i];
				String task_text = String(task.get("task", "")).strip_edges();
				if (task_text.length() > 220) {
					task_text = task_text.substr(0, 220) + String::utf8("…");
				}
				String result = String(task.get("text", "")).strip_edges();
				if (result.length() > 360) {
					result = result.substr(0, 360) + String::utf8("…");
				}
				agents_view->add_text(vformat(String::utf8("· %s · %s\n  任务：%s\n%s\n"),
						String(task.get("role_label", _role_label(String(task.get("role", ""))))),
						_status_label(String(task.get("status", ""))),
						task_text,
						result.is_empty() ? String() : String::utf8("  结论：") + result));
			}
		}
		agents_view->scroll_to_line(0);
		if (agents_report != nullptr) {
			agents_report->set_disabled(history.is_empty() && queue.is_empty());
			agents_report->set_visible(!history.is_empty() || !queue.is_empty());
		}
		if (agents_cancel != nullptr) {
			agents_cancel->set_disabled(true);
			agents_cancel->set_visible(false);
		}
		last_subagents_signature = signature;
		return;
	}
	if (signature == last_subagents_signature) {
		return;
	}
	last_subagents_signature = signature;
	subagent_items = items.duplicate(true);
	agents_list->clear();
	int running = 0;
	int pending_writes = 0;
	int selected = -1;
	for (int i = 0; i < subagent_items.size(); i++) {
		if (subagent_items[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = subagent_items[i];
		const String child_id = String(item.get("child_id", ""));
		const String status = String(item.get("status", "?"));
		if (status == "running") {
			running++;
		}
		if (!Dictionary(item.get("pending_write", Dictionary())).is_empty()) {
			pending_writes++;
		}
		const int steps = int(item.get("steps", 0));
		const int max_steps = int(item.get("max_steps", 0));
		const int tool_calls = int(item.get("tool_call_count", 0));
		const int depth = MAX(1, int(item.get("depth", 1)));
		String indent;
		for (int d = 1; d < depth; d++) {
			indent += String::utf8("   ");
		}
		const bool write_enabled = bool(item.get("write_enabled", false));
		const bool pending_write = !Dictionary(item.get("pending_write", Dictionary())).is_empty();
		const String line = indent + vformat(String::utf8("成员 %d · %s · %s%s · %d/%d 步 · %d 次工具"),
				i + 1, _status_label(status), _subagent_roles_text(item.get("roles", Array())),
				pending_write ? String::utf8(" · 等待批准") : (write_enabled ? String::utf8(" · 受控写") : String::utf8(" · 只读")),
				steps, max_steps, tool_calls);
		agents_list->add_item(line);
		const int index = agents_list->get_item_count() - 1;
		agents_list->set_item_metadata(index, child_id);
		if (child_id == selected_subagent_id) {
			selected = index;
		}
	}
	agents_list->set_visible(!report_mode);
	agents_list->set_custom_minimum_size(report_mode ? Size2(0, 0) : Size2(0, 74));
	if (agents_report != nullptr) {
		agents_report->set_disabled(false);
		agents_report->set_visible(true);
	}
	if (agents_cancel != nullptr) {
		agents_cancel->set_visible(running > 0);
		agents_cancel->set_disabled(running <= 0);
	}
	const String history_word = (running == 0 && team_queue.is_empty()) ? String::utf8("历史") : String::utf8("任务");
	String status_text = vformat(String::utf8("已派出 %d · 运行 %d · 排队 %d · %s %d 项 · 自动续跑%s"),
			subagent_items.size(), running, team_queue.size(), history_word, team_history.size(), auto_resume ? String::utf8("开") : String::utf8("关"));
	if (pending_writes > 0) {
		status_text += vformat(String::utf8(" · %d 个写入等待批准"), pending_writes);
	}
	agents_status->set_text(status_text);
	if (agents_report_pinned) {
		_render_team_report(p_host);
		return;
	}
	if (selected < 0 && agents_list->get_item_count() > 0) {
		selected = 0;
	}
	if (selected >= 0) {
		agents_list->select(selected);
		_on_subagent_selected(selected);
	}
}

void AgentDock::_on_subagent_selected(int p_index) {
	if (agents_list == nullptr || agents_view == nullptr ||
			p_index < 0 || p_index >= subagent_items.size()) {
		return;
	}
	if (subagent_items[p_index].get_type() != Variant::DICTIONARY) {
		return;
	}
	const Dictionary item = subagent_items[p_index];
	agents_report_pinned = false;
	selected_subagent_id = String(item.get("child_id", ""));
	const String status = String(item.get("status", "?"));
	const String roles = _subagent_roles_text(item.get("roles", Array()));
	const int steps = int(item.get("steps", 0));
	const int max_steps = int(item.get("max_steps", 0));
	const int tool_calls = int(item.get("tool_call_count", 0));
	const int elapsed_ms = int(item.get("elapsed_ms", 0));
	String task = String(item.get("task", ""));
	if (task.length() > 600) {
		task = task.substr(0, 600) + String::utf8("…");
	}
	String result = String(item.get("text", ""));
	if (result.length() > 1200) {
		result = result.substr(0, 1200) + String::utf8("…");
	}
	const String error = String(item.get("error", ""));
	String member_id = selected_subagent_id;
	if (member_id.length() > 8) {
		member_id = member_id.substr(0, 8);
	}
	agents_view->clear();
	agents_view->add_text(vformat(String::utf8("团队成员 %s\n状态 %s · 角色 %s · %s\n步数 %d/%d · 工具调用 %d 次 · 耗时 %.1f 秒\n\n任务\n%s\n\n结果\n%s\n"),
			member_id, _status_label(status), roles,
			bool(item.get("write_enabled", false)) ? String::utf8("受控写入") : String::utf8("只读"),
			steps, max_steps, tool_calls, double(elapsed_ms) / 1000.0,
			task, result.is_empty() ? String::utf8("（还没有结果）") : result));
	const Dictionary pending_write = item.get("pending_write", Dictionary());
	if (!pending_write.is_empty()) {
		agents_view->add_text(vformat(String::utf8("\n等待批准\n工具 %s · 调用 %s\n%s\n负责人执行 agent.team action=approve 后才会执行。\n"),
				String(pending_write.get("tool", "")), String(pending_write.get("call_id", "")),
				JSON::stringify(pending_write.get("args", Dictionary()), "  ")));
	}
	if (!error.is_empty()) {
		agents_view->add_text(String::utf8("\n错误\n") + _error_message_label(error) + "\n");
	}
	agents_view->scroll_to_line(0);
	if (agents_cancel != nullptr) {
		agents_cancel->set_disabled(status != "running");
	}
}

void AgentDock::_cancel_selected_subagent() {
	if (selected_subagent_id.is_empty()) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary result = host->llm_subagent_cancel(
			host->chat_active_id(), selected_subagent_id, String::utf8("在智能体工作台中取消"));
	if (!bool(result.get("ok", false))) {
		if (agents_status != nullptr) {
			agents_status->set_text(vformat(String::utf8("取消失败：%s"), _error_message_label(String(result.get("message", "unknown")))));
		}
		return;
	}
	last_subagents_signature = String();
	_render_subagents(host);
}

void AgentDock::_on_approval_selected(int p_index) {
	if (approval_tray_list == nullptr || p_index < 0 || p_index >= approval_tray_list->get_item_count()) {
		_set_approval_tray_buttons_enabled(false);
		return;
	}
	if (approval_tray_list->is_selected(p_index)) {
		_set_approval_tray_buttons_enabled(true);
	}
}

void AgentDock::_render_approvals(AgentHost *p_host) {
	if (approval_tray_list == nullptr || approval_tray_status == nullptr) {
		return;
	}
	const Array pending = p_host->llm_pending_approvals();
	const String signature = JSON::stringify(pending);
	if (signature == last_approvals_signature) {
		return;
	}
	last_approvals_signature = signature;
	const String previous = _selected_approval_chat();
	approval_tray_list->clear();
	int restored = -1;
	for (int i = 0; i < pending.size(); i++) {
		if (pending[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = pending[i];
		const String chat_id = String(item.get("chat_id", ""));
		if (chat_id.is_empty()) {
			continue;
		}
		const String chat_title = String(item.get("title", String::utf8("新会话"))).strip_edges();
		const String tool = String(item.get("tool", "?"));
		const String args = _shorten(JSON::stringify(item.get("args", Dictionary())), 96);
		const int timeout_ms = int(item.get("expires_in_ms", 0));
		const String expiry = timeout_ms > 0
				? vformat(String::utf8("%d 秒内有效"), MAX(1, (timeout_ms + 999) / 1000))
				: String();
		const int index = approval_tray_list->add_item(
				vformat(String::utf8("%s · %s · %s"), _shorten(chat_title, 34), tool, args));
		approval_tray_list->set_item_metadata(index, chat_id);
		approval_tray_list->set_item_tooltip(index,
				vformat(String::utf8("%s\n工具：%s\n参数：%s\n调用：%s\n有效期：%s，超时自动拒绝"),
						chat_title, tool, args, String(item.get("call_id", "")),
						expiry.is_empty() ? String::utf8("未设置") : expiry));
		if (chat_id == previous) {
			restored = index;
		}
	}
	if (restored >= 0) {
		approval_tray_list->select(restored);
		_set_approval_tray_buttons_enabled(true);
	} else {
		_set_approval_tray_buttons_enabled(false);
	}
	const int count = approval_tray_list->get_item_count();
	approval_tray_status->set_text(count > 0
			? vformat(String::utf8("%d 个会话等待批准；允许/拒绝不会切换当前会话；超时自动拒绝。"), count)
			: String::utf8("没有等待批准的调用。"));
}

void AgentDock::_approve_selected_approval() {
	AgentHost *host = AgentHost::get_singleton();
	const String chat_id = _selected_approval_chat();
	if (host == nullptr || chat_id.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_approve_chat(chat_id, true);
	if (!bool(out.get("ok", false))) {
		approval_tray_status->set_text(vformat(String::utf8("批准失败：%s"), _error_message_label(String(out.get("message", "")))));
		return;
	}
	last_approvals_signature = String();
	_render_approvals(host);
}

void AgentDock::_reject_selected_approval() {
	AgentHost *host = AgentHost::get_singleton();
	const String chat_id = _selected_approval_chat();
	if (host == nullptr || chat_id.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_approve_chat(chat_id, false, String::utf8("用户在审批收件箱中拒绝了此工具调用"));
	if (!bool(out.get("ok", false))) {
		approval_tray_status->set_text(vformat(String::utf8("拒绝失败：%s"), _error_message_label(String(out.get("message", "")))));
		return;
	}
	last_approvals_signature = String();
	_render_approvals(host);
}

void AgentDock::_open_selected_approval() {
	AgentHost *host = AgentHost::get_singleton();
	const String chat_id = _selected_approval_chat();
	if (host == nullptr || chat_id.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_select_chat(chat_id);
	if (!bool(out.get("ok", false))) {
		approval_tray_status->set_text(vformat(String::utf8("切换会话失败：%s"), _error_message_label(String(out.get("message", "")))));
		return;
	}
	last_chat_list_signature = String();
	_render_chat(host);
	if (tabs != nullptr) {
		tabs->set_current_tab(0);
	}
}


void AgentDock::_toggle_context() {
	if (context_panel == nullptr) {
		return;
	}
	const bool opening = !context_panel->is_visible();
	context_panel->set_visible(opening);
	if (opening) {
		AgentHost *host = AgentHost::get_singleton();
		if (host != nullptr) {
			_render_context(host);
		}
	}
}

void AgentDock::_render_context(AgentHost *p_host) {
	if (context_status == nullptr || context_view == nullptr) {
		return;
	}
	const Dictionary context = p_host->llm_context();
	context_view->clear();
	if (!bool(context.get("ok", false))) {
		context_status->set_text(vformat(String::utf8("上下文不可用：%s"), _error_message_label(String(context.get("message", "")))));
		return;
	}
	const int budget = int(context.get("budget_tokens", 0));
	const int used = int(context.get("used_tokens", 0));
	const int history_messages = int(context.get("history_messages", 0));
	const int used_messages = int(context.get("used_messages", 0));
	const int dropped = int(context.get("dropped_messages", 0));
	if (used <= 0) {
		context_status->set_text(vformat(String::utf8("预算 %d 词元 · 历史 %d 条 · 等待首次请求"), budget, history_messages));
	} else {
		context_status->set_text(vformat(String::utf8("预算 %d 词元 · 已用约 %d · 消息 %d/%d · 丢弃 %d"),
				budget, used, used_messages, history_messages, dropped));
	}
	context_view->add_text(vformat(String::utf8("系统提示与工程快照：约 %d 词元\n"), int(context.get("system_tokens", 0))));
	const Dictionary ambient = context.get("ambient", Dictionary());
	if (!ambient.is_empty()) {
		const Array selected_nodes = ambient.get("selected_nodes", Array());
		const String open_script = String(ambient.get("open_script", ""));
		const Array recent_scenes = ambient.get("recent_scenes", Array());
		if (!selected_nodes.is_empty() || !open_script.is_empty() || !recent_scenes.is_empty()) {
			context_view->push_color(Color(0.7f, 0.85f, 1.0f));
			context_view->add_text(String::utf8("编辑器上下文\n"));
			context_view->pop();
			for (int i = 0; i < selected_nodes.size(); i++) {
				if (selected_nodes[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary item = selected_nodes[i];
				context_view->add_text(vformat(String::utf8("  · 选中 %s（%s）\n"),
						String(item.get("path", "?")), String(item.get("type", "?"))));
			}
			if (int(ambient.get("selected_count", 0)) > selected_nodes.size()) {
				context_view->add_text(vformat(String::utf8("  · 另有 %d 个选中节点未展开\n"),
						int(ambient.get("selected_count", 0)) - selected_nodes.size()));
			}
			if (!open_script.is_empty()) {
				context_view->add_text(vformat(String::utf8("  · 当前脚本 %s\n"), open_script));
			}
			if (!recent_scenes.is_empty()) {
				context_view->add_text(vformat(String::utf8("  · 最近场景 %s\n"), String(recent_scenes[0])));
			}
		}
		context_view->push_color(Color(0.7f, 0.85f, 1.0f));
		context_view->add_text(String::utf8("工程快照\n"));
		context_view->pop();
		context_view->add_text(_shorten(JSON::stringify(ambient), 1600) + "\n");
	}
	const Array reasons = context.get("reasons", Array());
	if (!reasons.is_empty()) {
		context_view->push_color(Color(1.0f, 0.82f, 0.45f));
		context_view->add_text(String::utf8("裁剪理由\n"));
		context_view->pop();
		for (int i = 0; i < reasons.size(); i++) {
			if (reasons[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary reason = reasons[i];
			const String reason_kind = String(reason.get("kind", "?"));
			context_view->add_text(vformat(String::utf8("  · %s：%s\n"),
					_context_reason_label(reason_kind), _context_reason_detail(reason_kind, String(reason.get("detail", "")))));
		}
	}
	if (bool(context.get("system_truncated", false)) || bool(context.get("truncated", false))) {
		context_view->push_color(Color(1.0f, 0.6f, 0.5f));
		context_view->add_text(String::utf8("本轮有内容被截断；模型看到的是缩短后的版本。\n"));
		context_view->pop();
	}
}

String AgentDock::_selected_provider_id() const {
	if (provider_select == nullptr || provider_select->get_selected() < 0) {
		return String();
	}
	return String(provider_select->get_item_metadata(provider_select->get_selected()));
}

String AgentDock::_selected_provider_style() const {
	const LlmProviderInfo *provider = find_llm_provider(_selected_provider_id());
	if (provider != nullptr) {
		return provider->api_style;
	}
	if (provider_api_style_select != nullptr && provider_api_style_select->get_selected() == 1) {
		return String("anthropic");
	}
	return String("openai");
}

String AgentDock::_provider_base_url() const {
	if (provider_endpoint_edit == nullptr) {
		return String();
	}
	String base = provider_endpoint_edit->get_text().strip_edges();
	if (base.is_empty()) {
		const LlmProviderInfo *provider = find_llm_provider(_selected_provider_id());
		if (provider != nullptr) {
			base = provider->endpoint;
		}
	}
	return llm_endpoint_base(base);
}

void AgentDock::_on_provider_changed(int p_index) {
	if (syncing_provider_ui || p_index < 0 || provider_select == nullptr) {
		return;
	}
	const String provider_id = String(provider_select->get_item_metadata(p_index));
	const LlmProviderInfo *provider = find_llm_provider(provider_id);
	const bool custom = provider == nullptr || provider_id == "custom";
	provider_key_edit->set_text(String());
	if (provider_id != saved_provider_id) {
		saved_key_set = false;
	}
	saved_provider_id = provider_id;
	if (custom) {
		provider_api_style_select->set_disabled(false);
		provider_api_style_select->select(0);
		provider_endpoint_edit->set_text(String());
		provider_key_required_check->set_visible(true);
		provider_key_required_check->set_pressed(false);
		provider_env_hint->set_text(String::utf8("密钥只保存在本机；本机服务可勾选下方“不需要接口密钥”。"));
	} else {
		provider_api_style_select->set_disabled(true);
		provider_api_style_select->select(provider->api_style == "anthropic" ? 1 : 0);
		provider_endpoint_edit->set_text(llm_endpoint_base(provider->endpoint));
		provider_key_required_check->set_visible(false);
		provider_env_hint->set_text(provider->key_env.is_empty()
				? String::utf8("本机服务，无需接口密钥。")
				: vformat(String::utf8("也可通过环境变量 %s 提供。"), provider->key_env));
	}
	if (provider != nullptr) {
		provider_key_edit->set_placeholder(provider->key_env.is_empty()
				? String::utf8("本机服务不需要密钥")
				: vformat(String::utf8("留空使用环境变量 %s"), provider->key_env));
	} else {
		provider_key_edit->set_placeholder(String::utf8("粘贴接口密钥；本机服务可勾选下方不需要密钥"));
	}
	provider_model_list->clear();
	_load_provider_models(provider_id, String());
	_update_provider_endpoint_hint();
	_update_provider_key_status();
}

void AgentDock::_on_provider_key_changed(const String &p_text) {
	_update_provider_key_status();
}

void AgentDock::_on_provider_key_required_toggled(bool p_pressed) {
	provider_key_edit->set_editable(!p_pressed);
	_update_provider_key_status();
}

void AgentDock::_on_provider_endpoint_changed(const String &p_text) {
	_update_provider_endpoint_hint();
}

void AgentDock::_on_provider_style_changed(int p_index) {
	_update_provider_endpoint_hint();
	_update_provider_key_status();
}

void AgentDock::_on_provider_model_selected(int p_index) {
	if (provider_model_status == nullptr || provider_model_list == nullptr || p_index < 0) {
		return;
	}
	const String model = provider_model_list->get_item_text(p_index);
	if (provider_new_model_edit != nullptr) {
		provider_new_model_edit->set_text(model);
	}
	provider_model_status->set_text(vformat(String::utf8("当前模型：%s"), model));
	if (default_model_label != nullptr) {
		default_model_label->set_text(model);
	}
}

void AgentDock::_sync_provider_ui(const Dictionary &p_described) {
	String endpoint = String(p_described.get("endpoint", ""));
	String model = String(p_described.get("model", ""));
	String provider_id = String(p_described.get("provider", "")).strip_edges();
	bool api_key_set = bool(p_described.get("api_key_set", false));
	// A dock can be built before the host has applied EditorSettings. Never
	// present blank placeholder fields (or a “missing key” warning) when a
	// saved endpoint/model/key is still on disk; saving that blank form is how
	// a user's model access used to disappear.
	EditorSettings *saved_settings = EditorSettings::get_singleton();
	if (saved_settings != nullptr) {
		if (endpoint.is_empty() && saved_settings->has_setting("agent/llm/endpoint")) {
			endpoint = String(saved_settings->get_setting("agent/llm/endpoint"));
		}
		if (model.is_empty() && saved_settings->has_setting("agent/llm/model")) {
			model = String(saved_settings->get_setting("agent/llm/model"));
		}
		if (provider_id.is_empty() && saved_settings->has_setting("agent/llm/provider")) {
			provider_id = String(saved_settings->get_setting("agent/llm/provider")).strip_edges();
		}
		if (!api_key_set && saved_settings->has_setting("agent/llm/api_key")) {
			api_key_set = !String(saved_settings->get_setting("agent/llm/api_key")).strip_edges().is_empty();
		}
	}

	if (provider_id.is_empty()) {
		provider_id = infer_llm_provider_id(endpoint);
	}
	const LlmProviderInfo *provider = find_llm_provider(provider_id);
	const bool custom = provider == nullptr || provider_id == "custom";
	if (custom) {
		provider_id = "custom";
	}
	saved_key_set = api_key_set;
	saved_provider_id = provider_id;

	syncing_provider_ui = true;
	int provider_index = provider_select->get_item_count() - 1;
	for (int i = 0; i < provider_select->get_item_count(); i++) {
		if (String(provider_select->get_item_metadata(i)) == provider_id) {
			provider_index = i;
			break;
		}
	}
	provider_select->select(provider_index);
	provider_key_edit->set_text(String());

	const String base = llm_endpoint_base(endpoint).is_empty() && provider != nullptr
			? llm_endpoint_base(provider->endpoint)
			: llm_endpoint_base(endpoint);
	provider_endpoint_edit->set_text(base);

	if (custom) {
		const String style = String(p_described.get("api_style", "openai"));
		provider_api_style_select->set_disabled(false);
		provider_api_style_select->select(style == "anthropic" ? 1 : 0);
		provider_key_required_check->set_visible(true);
		provider_key_required_check->set_pressed(!bool(p_described.get("api_key_required", true)));
		provider_key_edit->set_editable(bool(p_described.get("api_key_required", true)));
		provider_key_edit->set_placeholder(String::utf8("粘贴接口密钥；本机服务可勾选下方不需要密钥"));
		provider_env_hint->set_text(String::utf8("密钥只保存在本机；本机服务可勾选下方“不需要接口密钥”。"));
	} else {
		provider_api_style_select->set_disabled(true);
		provider_api_style_select->select(provider->api_style == "anthropic" ? 1 : 0);
		provider_key_required_check->set_visible(false);
		provider_key_required_check->set_pressed(false);
		provider_key_edit->set_editable(true);
		provider_key_edit->set_placeholder(provider->key_env.is_empty()
				? String::utf8("本机服务不需要密钥")
				: vformat(String::utf8("留空使用环境变量 %s"), provider->key_env));
		provider_env_hint->set_text(provider->key_env.is_empty()
				? String::utf8("本机服务，无需接口密钥。")
				: vformat(String::utf8("也可通过环境变量 %s 提供。"), provider->key_env));
	}

	if (fallback_edit != nullptr) {
		fallback_edit->set_text(String(p_described.get("fallback_model", "")));
	}
	const String retry_policy = String(p_described.get("retry_policy", "default"));
	if (retry_policy == "never") {
		retry_policy_select->select(2);
	} else if (retry_policy == "always") {
		retry_policy_select->select(1);
	} else {
		retry_policy_select->select(0);
	}
	const bool advanced = (fallback_edit != nullptr && !fallback_edit->get_text().strip_edges().is_empty()) ||
			retry_policy != "default";
	provider_advanced_toggle->set_pressed(advanced);
	provider_advanced_box->set_visible(advanced);
	_load_provider_models(provider_id, model);
	if (default_model_label != nullptr) {
		default_model_label->set_text(model.is_empty() ? String::utf8("未配置") : model);
		default_model_label->set_tooltip_text(model.is_empty()
				? String::utf8("还没有默认模型；打开“管理模型”选择或输入标识")
				: vformat(String::utf8("默认模型：%s\n聊天区可为单个会话切换模型"), model));
	}
	_update_provider_endpoint_hint();
	_update_provider_key_status();
	syncing_provider_ui = false;
}

void AgentDock::_load_provider_models(const String &p_provider_id, const String &p_selected_model) {
	if (provider_model_list == nullptr) {
		return;
	}
	const LlmProviderInfo *provider = find_llm_provider(p_provider_id);
	provider_model_list->clear();
	Array seen;
	auto add_model = [&](const String &p_model) {
		const String model = p_model.strip_edges();
		if (model.is_empty() || seen.has(model)) {
			return;
		}
		seen.push_back(model);
		const int index = provider_model_list->add_item(model);
		provider_model_list->set_item_tooltip(index, model);
	};
	Array base_models;
	if (provider_fetched_models.has(p_provider_id) && provider_fetched_models[p_provider_id].get_type() == Variant::ARRAY) {
		base_models = provider_fetched_models[p_provider_id];
	} else if (provider != nullptr) {
		for (int i = 0; i < provider->models.size(); i++) {
			base_models.push_back(provider->models[i]);
		}
	}
	for (int i = 0; i < base_models.size(); i++) {
		add_model(String(base_models[i]));
	}
	if (provider_model_lists.has(p_provider_id) && provider_model_lists[p_provider_id].get_type() == Variant::ARRAY) {
		const Array saved = provider_model_lists[p_provider_id];
		for (int i = 0; i < saved.size(); i++) {
			add_model(String(saved[i]));
		}
	}
	add_model(p_selected_model);
	String selected = p_selected_model.strip_edges();
	if (selected.is_empty() && provider != nullptr) {
		selected = provider->default_model;
		add_model(selected);
	}

	int selected_index = -1;
	for (int i = 0; i < provider_model_list->get_item_count(); i++) {
		if (provider_model_list->get_item_text(i) == selected) {
			selected_index = i;
			break;
		}
	}
	if (selected_index >= 0) {
		provider_model_list->select(selected_index);
		if (provider_new_model_edit != nullptr) {
			provider_new_model_edit->set_text(selected);
		}
		if (provider_model_status != nullptr) {
			provider_model_status->set_text(vformat(String::utf8("当前模型：%s"), selected));
		}
	} else {
		provider_model_list->deselect_all();
		if (provider_new_model_edit != nullptr) {
			provider_new_model_edit->set_text(String());
		}
		if (provider_model_status != nullptr) {
			provider_model_status->set_text(provider != nullptr
					? vformat(String::utf8("默认模型：%s；也可以直接输入目录外标识。"), provider->default_model)
					: String::utf8("自定义接口：直接输入模型标识，或先获取模型。"));
		}
	}
}

void AgentDock::_update_provider_endpoint_hint() {
	if (provider_endpoint_hint == nullptr) {
		return;
	}
	const String base = _provider_base_url();
	if (base.is_empty()) {
		provider_endpoint_hint->set_text(String::utf8("填写基础地址后，这里会显示实际对话请求和模型目录地址。"));
		return;
	}
	const String style = _selected_provider_style();
	provider_endpoint_hint->set_text(vformat(
			String::utf8("对话请求：%s\n模型目录：%s"),
			llm_chat_endpoint(base, style), llm_models_endpoint(base)));
}

void AgentDock::_update_provider_key_status() {
	if (provider_key_status == nullptr || provider_key_edit == nullptr) {
		return;
	}
	const LlmProviderInfo *provider = find_llm_provider(_selected_provider_id());
	if (provider == nullptr) {
		if (provider_key_required_check != nullptr && provider_key_required_check->is_pressed()) {
			provider_key_status->set_text(String::utf8("已标记为不需要接口密钥。"));
			provider_key_status->set_modulate(Color(0.55f, 0.85f, 0.6f));
			return;
		}
		const String typed = provider_key_edit->get_text().strip_edges();
		if (!typed.is_empty()) {
			provider_key_status->set_text(String::utf8("将使用这次填写的接口密钥。"));
			provider_key_status->set_modulate(Color(0.55f, 0.85f, 0.6f));
			return;
		}
		if (saved_key_set && saved_provider_id == "custom") {
			provider_key_status->set_text(String::utf8("已保存密钥，留空沿用。"));
			provider_key_status->set_modulate(Color(0.55f, 0.85f, 0.6f));
			return;
		}
		provider_key_status->set_text(String::utf8("请填写接口密钥；本机服务可勾选“不需要接口密钥”。"));
		provider_key_status->set_modulate(Color(1, 0.72f, 0.35f));
		return;
	}
	const String typed = provider_key_edit->get_text().strip_edges();
	if (!typed.is_empty()) {
		provider_key_status->set_text(String::utf8("将使用这次填写的接口密钥。"));
		provider_key_status->set_modulate(Color(0.55f, 0.85f, 0.6f));
		return;
	}
	if (saved_key_set && saved_provider_id == provider->id) {
		provider_key_status->set_text(String::utf8("已保存密钥，留空沿用。"));
		provider_key_status->set_modulate(Color(0.55f, 0.85f, 0.6f));
		return;
	}
	if (!provider->key_env.is_empty() && OS::get_singleton() != nullptr &&
			!OS::get_singleton()->get_environment(provider->key_env).is_empty()) {
		provider_key_status->set_text(vformat(String::utf8("已检测到环境变量 %s。"), provider->key_env));
		provider_key_status->set_modulate(Color(0.55f, 0.85f, 0.6f));
		return;
	}
	if (!provider->requires_key) {
		provider_key_status->set_text(String::utf8("本机服务不需要接口密钥。"));
		provider_key_status->set_modulate(Color(0.55f, 0.85f, 0.6f));
		return;
	}
	provider_key_status->set_text(vformat(
			String::utf8("未检测到环境变量。请填写接口密钥，或设置环境变量 %s。"), provider->key_env));
	provider_key_status->set_modulate(Color(1, 0.72f, 0.35f));
}

void AgentDock::_toggle_provider_advanced(bool p_enabled) {
	if (provider_advanced_box != nullptr) {
		provider_advanced_box->set_visible(p_enabled);
	}
}

String AgentDock::_provider_request_key(const LlmProviderInfo *p_provider) const {
	const String typed = provider_key_edit != nullptr ? provider_key_edit->get_text().strip_edges() : String();
	if (!typed.is_empty()) {
		return typed;
	}
	if (p_provider == nullptr) {
		if (saved_key_set && saved_provider_id == "custom") {
			EditorSettings *settings = EditorSettings::get_singleton();
			if (settings != nullptr && settings->has_setting("agent/llm/api_key")) {
				const String saved = String(settings->get_setting("agent/llm/api_key")).strip_edges();
				if (!saved.is_empty()) {
					return saved;
				}
			}
		}
		return String();
	}
	if (saved_key_set && saved_provider_id == p_provider->id) {
		EditorSettings *settings = EditorSettings::get_singleton();
		if (settings != nullptr && settings->has_setting("agent/llm/api_key")) {
			const String saved = String(settings->get_setting("agent/llm/api_key")).strip_edges();
			if (!saved.is_empty()) {
				return saved;
			}
		}
	}
	if (!p_provider->key_env.is_empty() && OS::get_singleton() != nullptr) {
		return OS::get_singleton()->get_environment(p_provider->key_env).strip_edges();
	}
	return String();
}

void AgentDock::_update_provider_request_buttons() {
	const bool busy = provider_model_request_busy || provider_chat_request_busy;
	if (provider_fetch_models != nullptr) {
		provider_fetch_models->set_disabled(busy);
	}
	if (provider_test_chat != nullptr) {
		provider_test_chat->set_disabled(busy);
	}
}

void AgentDock::_fetch_provider_models() {
	const String provider_id = _selected_provider_id();
	const LlmProviderInfo *provider = find_llm_provider(provider_id);
	if (provider_model_request == nullptr) {
		return;
	}
	if (provider_model_request_busy) {
		provider_model_status->set_text(String::utf8("正在获取模型，请稍候…"));
		return;
	}
	const String base = _provider_base_url();
	if (base.is_empty() || (!base.begins_with("http://") && !base.begins_with("https://"))) {
		provider_model_status->set_text(String::utf8("请先填写接口基础地址（http:// 或 https://）。"));
		return;
	}
	const String key = _provider_request_key(provider);
	const bool needs_key = provider != nullptr
			? provider->requires_key
			: (provider_key_required_check == nullptr || !provider_key_required_check->is_pressed());
	if (needs_key && key.is_empty()) {
		provider_model_status->set_text(provider != nullptr
				? vformat(String::utf8("获取模型需要接口密钥：请填写密钥，或设置环境变量 %s。"), provider->key_env)
				: String::utf8("获取模型需要接口密钥；本机服务请勾选“不需要接口密钥”。"));
		return;
	}
	const String url = llm_models_endpoint(base);
	PackedStringArray headers;
	headers.push_back(String::utf8("Accept: application/json"));
	if (_selected_provider_style() == "anthropic") {
		headers.push_back(String::utf8("x-api-key: ") + key);
		headers.push_back(String::utf8("anthropic-version: 2023-06-01"));
	} else if (!key.is_empty()) {
		headers.push_back(String::utf8("Authorization: Bearer ") + key);
	}
	const Error error = provider_model_request->request(url, headers, HTTPClient::METHOD_GET);
	if (error != OK) {
		provider_model_status->set_text(vformat(String::utf8("无法发起模型请求（错误码 %d）。"), int(error)));
		return;
	}
	provider_model_request_busy = true;
	_update_provider_request_buttons();
	provider_model_status->set_text(vformat(String::utf8("正在从 %s 获取模型…"), url));
}

void AgentDock::_on_provider_models_fetched(int p_result, int p_code, const PackedStringArray &p_headers, const PackedByteArray &p_body) {
	provider_model_request_busy = false;
	_update_provider_request_buttons();
	if (provider_model_status == nullptr) {
		return;
	}
	if (p_result != HTTPRequest::RESULT_SUCCESS) {
		provider_model_status->set_text(vformat(String::utf8("获取模型失败：网络错误（%d）。"), p_result));
		return;
	}
	if (p_code < 200 || p_code >= 300) {
		String detail = p_body.is_empty() ? String() : String::utf8((const char *)p_body.ptr(), p_body.size());
		detail = detail.strip_edges();
		if (detail.length() > 160) {
			detail = detail.substr(0, 160) + String::utf8("…");
		}
		provider_model_status->set_text(vformat(String::utf8("获取模型失败：请求返回 %d %s"), p_code, detail));
		return;
	}
	const String body_text = p_body.is_empty() ? String() : String::utf8((const char *)p_body.ptr(), p_body.size());
	const Variant parsed = JSON::parse_string(body_text);
	if (parsed.get_type() != Variant::DICTIONARY) {
		provider_model_status->set_text(String::utf8("获取模型失败：服务端返回的不是有效对象。"));
		return;
	}
	const Dictionary root = parsed;
	Array items;
	if (root.has("data") && root["data"].get_type() == Variant::ARRAY) {
		items = root["data"];
	} else if (root.has("models") && root["models"].get_type() == Variant::ARRAY) {
		items = root["models"];
	}
	Array fetched;
	Array seen;
	for (int i = 0; i < items.size(); i++) {
		String id;
		if (items[i].get_type() == Variant::DICTIONARY) {
			const Dictionary item = items[i];
			if (item.has("id")) {
				id = String(item["id"]);
			} else if (item.has("name")) {
				id = String(item["name"]);
			}
		} else if (items[i].get_type() == Variant::STRING) {
			id = String(items[i]);
		}
		id = id.strip_edges();
		if (id.is_empty() || seen.has(id)) {
			continue;
		}
		seen.push_back(id);
		fetched.push_back(id);
	}
	const String provider_id = _selected_provider_id();
	const LlmProviderInfo *provider = find_llm_provider(provider_id);
	if (fetched.is_empty() || provider_id.is_empty()) {
		provider_model_status->set_text(String::utf8("服务端没有返回任何模型；请检查地址、密钥和权限。"));
		return;
	}
	String selected;
	if (provider_new_model_edit != nullptr) {
		selected = provider_new_model_edit->get_text().strip_edges();
	}
	if (selected.is_empty()) {
		const Vector<int> selected_items = provider_model_list->get_selected_items();
		if (!selected_items.is_empty()) {
			selected = provider_model_list->get_item_text(selected_items[0]);
		}
	}
	Array merged = fetched.duplicate();
	for (int i = 0; i < provider_model_list->get_item_count(); i++) {
		const String current = provider_model_list->get_item_text(i);
		if (!seen.has(current) && (provider == nullptr || !provider->models.has(current))) {
			seen.push_back(current);
			merged.push_back(current);
		}
	}
	provider_fetched_models[provider_id] = fetched.duplicate();
	provider_model_lists[provider_id] = merged;
	_load_provider_models(provider_id, selected);
	provider_model_status->set_text(vformat(
			String::utf8("已从服务端获取 %d 个模型；保存后写入配置。"), fetched.size()));
}

void AgentDock::_show_add_model_row() {
	if (provider_new_model_edit == nullptr) {
		return;
	}
	provider_new_model_edit->set_visible(true);
	provider_add_model_confirm->set_visible(true);
	provider_new_model_edit->grab_focus();
}

void AgentDock::_add_provider_model() {
	const String model = provider_new_model_edit->get_text().strip_edges();
	if (model.is_empty()) {
		provider_model_status->set_text(String::utf8("先输入模型标识，或从上面的列表选择一个模型。"));
		return;
	}
	int index = -1;
	for (int i = 0; i < provider_model_list->get_item_count(); i++) {
		if (provider_model_list->get_item_text(i) == model) {
			index = i;
			break;
		}
	}
	if (index < 0) {
		index = provider_model_list->add_item(model);
		provider_model_list->set_item_tooltip(index, model);
	}
	provider_model_list->select(index);
	provider_model_status->set_text(vformat(String::utf8("当前模型：%s"), model));
	const String provider_id = _selected_provider_id();
	if (!provider_id.is_empty()) {
		Array models;
		for (int i = 0; i < provider_model_list->get_item_count(); i++) {
			models.push_back(provider_model_list->get_item_text(i));
		}
		provider_model_lists[provider_id] = models;
	}
}

void AgentDock::_test_provider_chat() {
	if (provider_chat_request == nullptr || provider_model_status == nullptr) {
		return;
	}
	if (provider_chat_request_busy) {
		provider_model_status->set_text(String::utf8("正在测试对话，请稍候…"));
		return;
	}
	const String base = _provider_base_url();
	if (base.is_empty() || (!base.begins_with("http://") && !base.begins_with("https://"))) {
		provider_model_status->set_text(String::utf8("请先填写接口基础地址（http:// 或 https://）。"));
		return;
	}
	const LlmProviderInfo *provider = find_llm_provider(_selected_provider_id());
	const String style = _selected_provider_style();
	String model = provider_new_model_edit != nullptr ? provider_new_model_edit->get_text().strip_edges() : String();
	if (model.is_empty() && provider_model_list != nullptr) {
		const Vector<int> selected_items = provider_model_list->get_selected_items();
		if (!selected_items.is_empty()) {
			model = provider_model_list->get_item_text(selected_items[0]);
		}
	}
	if (model.is_empty() && provider != nullptr) {
		model = provider->default_model;
	}
	if (model.is_empty()) {
		provider_model_status->set_text(String::utf8("先选择或输入模型标识，再测试对话。"));
		return;
	}
	const String key = _provider_request_key(provider);
	const bool needs_key = provider != nullptr
			? provider->requires_key
			: (provider_key_required_check == nullptr || !provider_key_required_check->is_pressed());
	if (needs_key && key.is_empty()) {
		provider_model_status->set_text(String::utf8("测试对话需要接口密钥；本机服务请勾选“不需要接口密钥”。"));
		return;
	}

	Dictionary body;
	body["model"] = model;
	Array messages;
	Dictionary message;
	message["role"] = "user";
	message["content"] = "ping";
	messages.push_back(message);
	body["messages"] = messages;
	if (style == "anthropic") {
		body["max_tokens"] = 16;
	} else {
		body["max_tokens"] = 16;
		body["stream"] = false;
	}
	const String url = llm_chat_endpoint(base, style);
	PackedStringArray headers;
	headers.push_back(String::utf8("Content-Type: application/json"));
	headers.push_back(String::utf8("Accept: application/json"));
	if (style == "anthropic") {
		headers.push_back(String::utf8("x-api-key: ") + key);
		headers.push_back(String::utf8("anthropic-version: 2023-06-01"));
	} else if (!key.is_empty()) {
		headers.push_back(String::utf8("Authorization: Bearer ") + key);
	}
	const Error error = provider_chat_request->request(url, headers, HTTPClient::METHOD_POST, JSON::stringify(body));
	if (error != OK) {
		provider_model_status->set_text(vformat(String::utf8("无法发起测试请求（错误码 %d）。"), int(error)));
		return;
	}
	provider_chat_request_busy = true;
	_update_provider_request_buttons();
	provider_model_status->set_text(vformat(String::utf8("正在测试 %s（模型 %s）…"), url, model));
}

void AgentDock::_on_provider_chat_tested(int p_result, int p_code, const PackedStringArray &p_headers, const PackedByteArray &p_body) {
	provider_chat_request_busy = false;
	_update_provider_request_buttons();
	if (provider_model_status == nullptr) {
		return;
	}
	if (p_result != HTTPRequest::RESULT_SUCCESS) {
		provider_model_status->set_text(vformat(String::utf8("测试对话失败：网络错误（%d）。"), p_result));
		return;
	}
	const String body_text = p_body.is_empty() ? String() : String::utf8((const char *)p_body.ptr(), p_body.size());
	if (p_code < 200 || p_code >= 300) {
		String detail = body_text.strip_edges();
		if (detail.length() > 240) {
			detail = detail.substr(0, 240) + String::utf8("…");
		}
		provider_model_status->set_text(vformat(
				String::utf8("测试失败：请求返回 %d；请求地址 %s；%s"),
				p_code, llm_chat_endpoint(_provider_base_url(), _selected_provider_style()), detail));
		return;
	}
	const String trimmed_body = body_text.strip_edges();
	const bool looks_stream = trimmed_body.begins_with("event:") || trimmed_body.begins_with("data:");
	Variant parsed;
	if (!looks_stream) {
		parsed = JSON::parse_string(body_text);
	}
	String reply;
	if (looks_stream) {
		reply = String::utf8("(服务端返回流式响应)");
	} else if (parsed.get_type() == Variant::DICTIONARY) {
		const Dictionary root = parsed;
		if (root.has("choices") && root["choices"].get_type() == Variant::ARRAY) {
			const Array choices = root["choices"];
			if (!choices.is_empty() && choices[0].get_type() == Variant::DICTIONARY) {
				const Dictionary choice = choices[0];
				const Dictionary msg = choice.get("message", Dictionary());
				reply = String(msg.get("content", ""));
			}
		} else if (root.has("content") && root["content"].get_type() == Variant::ARRAY) {
			const Array blocks = root["content"];
			for (int i = 0; i < blocks.size(); i++) {
				if (blocks[i].get_type() == Variant::DICTIONARY) {
					const Dictionary block = blocks[i];
					reply += String(block.get("text", ""));
				}
			}
		}
	}
	reply = reply.strip_edges();
	if (reply.is_empty()) {
		reply = String::utf8("(模型返回空正文)");
	}
	if (reply.length() > 80) {
		reply = reply.substr(0, 80) + String::utf8("…");
	}
	provider_model_status->set_text(vformat(
			String::utf8("连接成功：返回 %d；模型返回：%s"), p_code, reply));
}

Dictionary AgentDock::_load_provider_model_lists() const {
	Dictionary out;
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings != nullptr && settings->has_setting("agent/llm/provider_models")) {
		const Variant value = settings->get_setting("agent/llm/provider_models");
		if (value.get_type() == Variant::DICTIONARY) {
			out = value;
		}
	}
	return out;
}

void AgentDock::_save_provider_model_lists() {
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings == nullptr || provider_model_list == nullptr) {
		return;
	}
	const String provider_id = _selected_provider_id();
	if (provider_id.is_empty()) {
		return;
	}
	Array models;
	for (int i = 0; i < provider_model_list->get_item_count(); i++) {
		models.push_back(provider_model_list->get_item_text(i));
	}
	provider_model_lists[provider_id] = models;
	settings->set_setting("agent/llm/provider_models", provider_model_lists);
}

void AgentDock::_open_models_dialog() {
	if (models_dialog == nullptr) {
		return;
	}
	if (provider_model_lists.is_empty()) {
		provider_model_lists = _load_provider_model_lists();
	}
	models_dialog->popup_centered(Size2i(560, 480));
}

Array AgentDock::_chat_model_catalog(const Dictionary &p_described) const {
	Array out;
	Array seen;
	auto add_model = [&](const String &p_model) {
		const String model = p_model.strip_edges();
		if (model.is_empty() || seen.has(model)) {
			return;
		}
		seen.push_back(model);
		out.push_back(model);
	};
	const String provider_id = String(p_described.get("provider", "")).strip_edges();
	const LlmProviderInfo *provider = find_llm_provider(provider_id);
	if (provider != nullptr) {
		for (int i = 0; i < provider->models.size(); i++) {
			add_model(provider->models[i]);
		}
		add_model(provider->default_model);
	}
	if (provider_model_lists.has(provider_id) && provider_model_lists[provider_id].get_type() == Variant::ARRAY) {
		const Array saved = provider_model_lists[provider_id];
		for (int i = 0; i < saved.size(); i++) {
			add_model(String(saved[i]));
		}
	}
	if (provider_fetched_models.has(provider_id) && provider_fetched_models[provider_id].get_type() == Variant::ARRAY) {
		const Array fetched = provider_fetched_models[provider_id];
		for (int i = 0; i < fetched.size(); i++) {
			add_model(String(fetched[i]));
		}
	}
	add_model(String(p_described.get("model", "")));
	return out;
}

void AgentDock::_populate_chat_model_list(const String &p_filter) {
	if (chat_model_list == nullptr || chat_model_status == nullptr) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	chat_model_list->clear();
	const Dictionary described = host->llm_describe();
	const Dictionary state = host->llm_state_chat(host->chat_active_id());
	const String current = String(state.get("model", described.get("model", ""))).strip_edges();
	const String provider = String(state.get("provider", described.get("provider", ""))).strip_edges();
	Array models = _chat_model_catalog(described);
	if (!current.is_empty() && !models.has(current)) {
		models.push_back(current);
	}
	const String filter = p_filter.strip_edges().to_lower();
	int selected_index = -1;
	for (int i = 0; i < models.size(); i++) {
		const String model = String(models[i]);
		if (!filter.is_empty() && !model.to_lower().contains(filter)) {
			continue;
		}
		const int index = chat_model_list->add_item(model);
		chat_model_list->set_item_tooltip(index, model);
		chat_model_list->set_item_metadata(index, model);
		if (model == current) {
			selected_index = index;
		}
	}
	if (selected_index >= 0) {
		chat_model_list->select(selected_index);
		chat_model_list->ensure_current_is_visible();
	}
	if (chat_model_list->get_item_count() == 0) {
		chat_model_status->set_text(filter.is_empty()
				? String::utf8("当前提供商还没有模型目录；打开“管理模型…”获取或手动输入。")
				: String::utf8("没有匹配的模型。"));
	} else if (current.is_empty()) {
		chat_model_status->set_text(String::utf8("当前会话尚未配置模型；选择后只影响这个会话。"));
	} else {
		chat_model_status->set_text(vformat(String::utf8("当前会话使用 %s · 提供商 %s"),
				current, _provider_display_label(provider)));
	}
}

void AgentDock::_open_chat_model_popup() {
	if (chat_model_popup == nullptr || chat_model_button == nullptr) {
		return;
	}
	if (provider_model_lists.is_empty()) {
		provider_model_lists = _load_provider_model_lists();
	}
	if (chat_model_search != nullptr) {
		chat_model_search->set_text(String());
	}
	_populate_chat_model_list(String());
	const Vector2 screen = chat_model_button->get_screen_position();
	const Vector2 button_size = chat_model_button->get_size();
	const int width = MAX(340, int(button_size.x));
	const int height = 380;
	Vector2 popup_pos(screen.x, screen.y - height - 4);
	if (popup_pos.y < 0) {
		popup_pos.y = screen.y + button_size.y + 4;
	}
	chat_model_popup->popup(Rect2i(Vector2i(int(popup_pos.x), int(popup_pos.y)), Size2i(width, height)));
	if (chat_model_search != nullptr) {
		chat_model_search->grab_focus();
	}
}

void AgentDock::_on_chat_model_search_changed(const String &p_text) {
	_populate_chat_model_list(p_text);
}

void AgentDock::_on_chat_model_selected(int p_index) {
	if (p_index < 0 || chat_model_list == nullptr || chat_model_status == nullptr) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const String model = String(chat_model_list->get_item_metadata(p_index)).strip_edges();
	if (model.is_empty()) {
		return;
	}
	const Dictionary reply = host->llm_set_chat_model(host->chat_active_id(), model);
	if (!bool(reply.get("ok", false))) {
		chat_model_status->set_text(String::utf8("切换失败：") + _error_message_label(String(reply.get("message", "未知错误"))));
		return;
	}
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings != nullptr) {
		settings->set_setting("agent/llm/model", model);
	}
	if (default_model_label != nullptr) {
		default_model_label->set_text(model);
	}
	if (chat_model_popup != nullptr) {
		chat_model_popup->hide();
	}
	chat_model_button->set_tooltip_text(vformat(String::utf8("当前会话模型：%s\n点击切换"), model));
	chat_status->set_text(vformat(String::utf8("已把当前会话切换到 %s"), model));
}

void AgentDock::_open_models_from_chat() {
	if (chat_model_popup != nullptr) {
		chat_model_popup->hide();
	}
	_open_settings();
	_open_models_dialog();
}

void AgentDock::_render_chat_model(AgentHost *p_host) {
	if (p_host == nullptr || chat_model_button == nullptr) {
		return;
	}
	const Dictionary described = p_host->llm_describe();
	const Dictionary state = p_host->llm_state_chat(p_host->chat_active_id());
	String model = String(state.get("model", described.get("model", ""))).strip_edges();
	if (model.is_empty()) {
		model = String(described.get("model", "")).strip_edges();
	}
	chat_model_button->set_text(model.is_empty()
			? String::utf8("模型：未配置  ▾")
			: vformat(String::utf8("模型：%s  ▾"), model));
	chat_model_button->set_tooltip_text(model.is_empty()
			? String::utf8("还没有默认模型；点击选择，或打开“管理模型”接入提供商")
			: vformat(String::utf8("当前会话模型：%s\n点击切换；新会话沿用最近一次选择"), model));
	const String phase = String(state.get("phase", "idle"));
	chat_model_button->set_disabled(phase == "streaming" || phase == "waiting_approval");
}

void AgentDock::_open_settings() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || settings_dialog == nullptr) {
		return;
	}
	host->llm_reload_settings();
	const Dictionary described = host->llm_describe();
	provider_model_lists = _load_provider_model_lists();
	_sync_provider_ui(described);
	steps_spin->set_value(int(described.get("max_steps", 8)));
	if (context_spin != nullptr) {
		context_spin->set_value(int(described.get("context_tokens", 12000)));
	}
	if (vision_select != nullptr) {
		const String vision_mode = String(described.get("vision_mode", "auto"));
		vision_select->select(vision_mode == "always" ? 1 : (vision_mode == "never" ? 2 : 0));
	}
	if (images_spin != nullptr) {
		images_spin->set_value(int(described.get("max_images_per_step", 4)));
	}
	if (turn_images_spin != nullptr) {
		turn_images_spin->set_value(int(described.get("max_images_per_turn", 0)));
	}
	if (rate_spin != nullptr) {
		rate_spin->set_value(int(described.get("max_requests_per_minute", 0)));
	}
	if (session_budget_spin != nullptr) {
		session_budget_spin->set_value(double(described.get("max_session_cost_usd", 0.0)));
	}
	if (cache_check != nullptr) {
		cache_check->set_pressed(bool(described.get("cache_enabled", false)));
	}
	if (cache_ttl_spin != nullptr) {
		cache_ttl_spin->set_value(int(described.get("cache_ttl_sec", 300)));
	}
	if (cache_entries_spin != nullptr) {
		cache_entries_spin->set_value(int(described.get("cache_max_entries", 32)));
	}
	if (cache_status != nullptr) {
		const Dictionary cache_reply = host->llm_cache_stats();
		const Dictionary cache_stats = cache_reply.get("cache", Dictionary());
		cache_status->set_text(vformat(
				TTR("Cache entries %d, hits %d, misses %d, stores %d, evictions %d, expired %d"),
				int(cache_stats.get("entries", 0)), int(cache_stats.get("hits", 0)),
				int(cache_stats.get("misses", 0)), int(cache_stats.get("stores", 0)),
				int(cache_stats.get("evictions", 0)), int(cache_stats.get("expired", 0))));
	}
	const Dictionary snapshot = host->get_snapshot();
	if (work_mode_select != nullptr) {
		const Dictionary work_mode = snapshot.get("work_mode", Dictionary());
		const String mode = String(work_mode.get("mode", "project"));
		work_mode_select->select(mode == "game" ? 0 : (mode == "engine" ? 1 : 2));
	}
	const String tier = String(snapshot.get("tier", "read-only"));
	int tier_index = 0;
	if (tier == "write") {
		tier_index = 1;
	} else if (tier == "danger") {
		tier_index = 2;
	} else if (tier == "full") {
		tier_index = 3;
	}
	if (tier_select != nullptr) {
		tier_select->select(tier_index);
	}
	if (capability_status != nullptr) {
		capability_status->set_text(_capability_summary(described));
	}
	if (settings_tabs != nullptr) {
		settings_tabs->set_current_tab(0);
	}
	settings_dialog->popup_centered(Vector2i(760, 760));
}

void AgentDock::_refresh_tier_button(const String &p_tier) {
	if (tier_button == nullptr) {
		return;
	}
	const String label = _tier_label(p_tier);
	tier_button->set_text(label + String::utf8(" ▾"));
	tier_button->add_theme_color_override("font_color", _tier_color(p_tier));
	tier_button->set_tooltip_text(vformat(
			TTR("Current agent permission: %s. Reads run automatically; writes follow the selected policy."), label));
	if (tier_select != nullptr) {
		int tier_index = 0;
		if (p_tier == "write") {
			tier_index = 1;
		} else if (p_tier == "danger") {
			tier_index = 2;
		} else if (p_tier == "full") {
			tier_index = 3;
		}
		tier_select->select(tier_index);
	}
}

void AgentDock::_select_tier(int p_id) {
	if (p_id < 0 || p_id > 3) {
		return;
	}
	if (p_id == 3) {
		if (full_tier_dialog != nullptr) {
			full_tier_dialog->popup_centered(Size2i(460, 180));
		}
		return;
	}
	_apply_tier(p_id);
}

void AgentDock::_confirm_full_tier() {
	if (full_tier_dialog != nullptr) {
		full_tier_dialog->hide();
	}
	_apply_tier(3);
}

void AgentDock::_apply_tier(int p_id) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || p_id < 0 || p_id > 3) {
		return;
	}
	const char *tier_names[] = { "read-only", "write", "danger", "full" };
	const Dictionary result = host->set_host_tier(tier_names[p_id]);
	if (!bool(result.get("ok", false))) {
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(TTR("Failed to change permission: %s"),
					_error_message_label(String(result.get("message", "")))));
		}
		return;
	}
	const String applied = String(result.get("tier", tier_names[p_id]));
	_refresh_tier_button(applied);
	if (chat_status != nullptr) {
		chat_status->set_text(vformat(TTR("Switched to %s permission."), _tier_label(applied)));
	}
	refresh(host->get_snapshot());
}

void AgentDock::_save_settings() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const String provider_id = _selected_provider_id();
	const LlmProviderInfo *provider = find_llm_provider(provider_id);
	const String api_style = _selected_provider_style();
	String base = _provider_base_url();
	if (base.is_empty() || (!base.begins_with("http://") && !base.begins_with("https://"))) {
		chat_status->set_text(TTR("The API base URL cannot be empty and must start with http:// or https://."));
		return;
	}
	const String endpoint = llm_chat_endpoint(base, api_style);
	String model = provider_new_model_edit != nullptr ? provider_new_model_edit->get_text().strip_edges() : String();
	if (model.is_empty() && provider_model_list != nullptr) {
		const Vector<int> selected_items = provider_model_list->get_selected_items();
		if (!selected_items.is_empty()) {
			model = provider_model_list->get_item_text(selected_items[0]).strip_edges();
		}
	}
	if (model.is_empty() && provider != nullptr) {
		model = provider->default_model;
	}
	if (model.is_empty()) {
		chat_status->set_text(TTR("Model ID cannot be empty; select one from the list or enter it."));
		return;
	}
	const String fallback_model = fallback_edit != nullptr ? fallback_edit->get_text().strip_edges() : String();
	const String key = provider_key_edit != nullptr ? provider_key_edit->get_text().strip_edges() : String();
	const String effective_key = key.is_empty() ? _provider_request_key(provider) : key;
	const String api_key_env = provider != nullptr ? provider->key_env : String();
	const bool api_key_required = provider != nullptr
			? provider->requires_key
			: (provider_key_required_check == nullptr || !provider_key_required_check->is_pressed());
	const int retry_index = retry_policy_select != nullptr ? retry_policy_select->get_selected() : 0;
	const String retry_policy = retry_index == 2 ? "never" : (retry_index == 1 ? "always" : "default");
	const bool provider_changed = saved_provider_id != provider_id;
	provider_endpoint_edit->set_text(base);

	Dictionary options;
	options["endpoint"] = endpoint;
	options["model"] = model;
	options["fallback_model"] = fallback_model;
	options["provider"] = provider_id;
	options["api_style"] = api_style;
	options["api_key_env"] = api_key_env;
	options["retry_policy"] = retry_policy;
	options["api_key_required"] = api_key_required;
	options["max_steps"] = int(steps_spin->get_value());
	if (context_spin != nullptr) {
		options["context_tokens"] = int(context_spin->get_value());
	}
	if (vision_select != nullptr) {
		const char *vision_modes[] = { "auto", "always", "never" };
		options["vision_mode"] = vision_modes[CLAMP(vision_select->get_selected(), 0, 2)];
	}
	if (images_spin != nullptr) {
		options["max_images_per_step"] = int(images_spin->get_value());
	}
	if (turn_images_spin != nullptr) {
		options["max_images_per_turn"] = int(turn_images_spin->get_value());
	}
	if (rate_spin != nullptr) {
		options["max_requests_per_minute"] = int(rate_spin->get_value());
	}
	if (session_budget_spin != nullptr) {
		options["max_session_cost_usd"] = double(session_budget_spin->get_value());
	}
	if (cache_check != nullptr) {
		options["cache_enabled"] = cache_check->is_pressed();
	}
	if (cache_ttl_spin != nullptr) {
		options["cache_ttl_sec"] = int(cache_ttl_spin->get_value());
	}
	if (cache_entries_spin != nullptr) {
		options["cache_max_entries"] = int(cache_entries_spin->get_value());
	}
	if (!effective_key.is_empty()) {
		options["api_key"] = effective_key;
	} else if (provider_changed || !api_key_required || (!saved_key_set && !api_key_env.is_empty())) {
		// Switching provider must not silently reuse the previous provider's key.
		// Local providers and env-backed keys explicitly clear the stored key.
		options["api_key"] = String();
	}
	const Dictionary result = host->llm_configure(options);
	if (capability_status != nullptr) {
		capability_status->set_text(_capability_summary(result));
	}
	if (work_mode_select != nullptr) {
		const char *work_modes[] = { "game", "engine", "project" };
		const String mode = work_modes[CLAMP(work_mode_select->get_selected(), 0, 2)];
		const Dictionary before = host->work_mode_state();
		if (String(before.get("mode", "project")) != mode) {
			const Dictionary mode_result = host->set_work_mode(mode);
			if (!bool(mode_result.get("ok", false))) {
				chat_status->set_text(vformat(TTR("Failed to switch work mode: %s"), _error_message_label(String(mode_result.get("message", "")))));
			}
		}
	}
	const int tier_index = tier_select != nullptr ? tier_select->get_selected() : 0;
	const char *tier_names[] = { "read-only", "write", "danger", "full" };
	const String tier = tier_names[CLAMP(tier_index, 0, 3)];
	const Dictionary tier_result = host->set_host_tier(tier);
	if (!bool(tier_result.get("ok", false))) {
		chat_status->set_text(vformat(TTR("Failed to change permission: %s"), _error_message_label(String(tier_result.get("message", "")))));
	} else {
		_refresh_tier_button(String(tier_result.get("tier", tier)));
	}
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings != nullptr) {
		settings->set_setting("agent/llm/endpoint", endpoint);
		settings->set_setting("agent/llm/model", model);
		settings->set_setting("agent/llm/fallback_model", fallback_model);
		settings->set_setting("agent/llm/provider", provider_id);
		settings->set_setting("agent/llm/api_style", api_style);
		settings->set_setting("agent/llm/api_key_env", api_key_env);
		settings->set_setting("agent/llm/retry_policy", retry_policy);
		settings->set_setting("agent/llm/api_key_required", api_key_required);
		settings->set_setting("agent/llm/max_steps", int(steps_spin->get_value()));
		if (context_spin != nullptr) {
			settings->set_setting("agent/llm/context_tokens", int(context_spin->get_value()));
		}
		if (vision_select != nullptr) {
			const char *vision_modes[] = { "auto", "always", "never" };
			settings->set_setting("agent/llm/vision_mode", String(vision_modes[CLAMP(vision_select->get_selected(), 0, 2)]));
		}
		if (images_spin != nullptr) {
			settings->set_setting("agent/llm/max_images_per_step", int(images_spin->get_value()));
		}
		if (turn_images_spin != nullptr) {
			settings->set_setting("agent/llm/max_images_per_turn", int(turn_images_spin->get_value()));
		}
		if (rate_spin != nullptr) {
			settings->set_setting("agent/llm/max_requests_per_minute", int(rate_spin->get_value()));
		}
		if (session_budget_spin != nullptr) {
			settings->set_setting("agent/llm/max_session_cost_usd", double(session_budget_spin->get_value()));
		}
		if (cache_check != nullptr) {
			settings->set_setting("agent/llm/cache_enabled", cache_check->is_pressed());
		}
		if (cache_ttl_spin != nullptr) {
			settings->set_setting("agent/llm/cache_ttl_sec", int(cache_ttl_spin->get_value()));
		}
		if (cache_entries_spin != nullptr) {
			settings->set_setting("agent/llm/cache_max_entries", int(cache_entries_spin->get_value()));
		}
		if (!key.is_empty()) {
			// Plain text on disk, same local-only trust boundary as the editor's
			// other credentials; never written to the project or repository.
			settings->set_setting("agent/llm/api_key", key);
		} else if (provider_changed || !api_key_required) {
			// Do not keep a key that belongs to the previous provider.
			settings->set_setting("agent/llm/api_key", String());
		}
		_save_provider_model_lists();
	}
	const bool configured = bool(result.get("configured", false));
	if (default_model_label != nullptr) {
		default_model_label->set_text(model);
	}
	if (configured) {
		chat_status->set_text(vformat(String::utf8("模型已配置：%s / %s。"), _provider_display_label(provider_id), model));
	} else {
		chat_status->set_text(String::utf8("配置已保存，但还缺少接口密钥或模型；补齐后即可对话。"));
	}
	if (models_dialog != nullptr) {
		models_dialog->hide();
	}
	settings_dialog->hide();
}

void AgentDock::_reload_team_policy() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary mode_result = host->set_work_mode("project");
	Dictionary out = host->team_policy_state();
	if (!bool(mode_result.get("ok", false))) {
		out["ok"] = false;
		out["message"] = _error_message_label(String(mode_result.get("message", String::utf8("工作模式切换失败"))));
	} else if (bool(out.get("policy_loaded", false)) && !bool(out.get("policy_valid", false))) {
		out["ok"] = false;
		out["message"] = _error_message_label(String(out.get("error", String::utf8("团队策略无效"))));
	}
	last_role_signature = String();
	if (chat_status != nullptr) {
		if (bool(out.get("ok", false))) {
			chat_status->set_text(vformat(String::utf8("团队策略已重载：%d 个角色，默认 %s。"),
					int(out.get("role_count", 0)), _role_label(String(out.get("default_role", "")))));
		} else {
			chat_status->set_text(vformat(String::utf8("团队策略重载失败：%s"), _error_message_label(String(out.get("message", out.get("error", ""))))));
		}
	}
	if (settings_dialog != nullptr) {
		settings_dialog->hide();
	}
	last_chat_list_signature = String();
}

void AgentDock::_clear_llm_cache() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary reply = host->llm_cache_clear();
	const Dictionary stats = reply.get("cache", Dictionary());
	if (cache_status != nullptr) {
		cache_status->set_text(vformat(String::utf8("缓存已清空：条目 %d，命中 %d，未命中 %d"),
				int(stats.get("entries", 0)), int(stats.get("hits", 0)), int(stats.get("misses", 0))));
	}
}

void AgentDock::_scan_problems() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	Vector<String> paths;
	const String root = host->project_root_path();
	if (!root.is_empty()) {
		_collect_gd_files(root, String(), paths, 128);
	}
	Dictionary args;
	Array path_array;
	for (int i = 0; i < paths.size(); i++) {
		path_array.push_back(paths[i]);
	}
	args["paths"] = path_array;
	const ToolResult result = host->call_tool("workspace.diagnostics", args, false, false);
	problems_view->clear();
	if (!result.ok) {
		problems_status->set_text(vformat(String::utf8("扫描失败：%s"), result.code));
		problems_view->push_color(Color(1, 0.5f, 0.5f));
		problems_view->add_text(result.message);
		problems_view->pop();
		return;
	}
	const Dictionary diag_data = result.data;
	Array diagnostics;
	if (diag_data.get("diagnostics", Variant()).get_type() == Variant::ARRAY) {
		diagnostics = diag_data["diagnostics"];
	}
	const int errors = int(diag_data.get("error_count", 0));
	const int warnings = int(diag_data.get("warning_count", 0));
	problems_status->set_text(vformat(String::utf8("%d 个错误 / %d 个警告"), errors, warnings));
	if (diagnostics.is_empty()) {
		problems_view->add_text(String::utf8("没有诊断。若当前没有打开场景，先打开一个场景。"));
		return;
	}
	for (int i = 0; i < diagnostics.size(); i++) {
		if (diagnostics[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = diagnostics[i];
		const String path = String(item.get("path", ""));
		const int line = int(item.get("line", 1));
		const String severity = String(item.get("severity", "error"));
		const String meta = path + ":" + itos(line);
		problems_view->push_color(severity == "error" ? Color(1, 0.45f, 0.45f) : Color(1, 0.85f, 0.4f));
		problems_view->append_text("[url=" + meta + "]");
		problems_view->add_text(vformat("%s:%d  %s: %s\n", path, line, _severity_label(severity), String(item.get("message", ""))));
		problems_view->append_text("[/url]");
		problems_view->pop();
	}
}

void AgentDock::_on_problem_clicked(const Variant &p_meta) {
	const String meta = String(p_meta);
	const int colon = meta.rfind(":");
	if (colon <= 0) {
		return;
	}
	const String path = meta.substr(0, colon);
	const int line = meta.substr(colon + 1).to_int();
	EditorInterface *ei = EditorInterface::get_singleton();
	if (ei == nullptr) {
		return;
	}
	Ref<Resource> res = ResourceLoader::load(path);
	if (res.is_valid()) {
		Ref<Script> script;
		script = Ref<Script>(Object::cast_to<Script>(res.ptr()));
		if (script.is_valid()) {
			ei->edit_script(script, line, 0, true);
			ScriptEditor *editor = ei->get_script_editor();
			ScriptEditorBase *base = editor != nullptr ? editor->get_current_editor() : nullptr;
			Ref<Resource> edited = base != nullptr ? base->get_edited_resource() : Ref<Resource>();
			if (edited.is_valid() && edited->get_path() == path) {
				problems_status->set_text(vformat(String::utf8("已跳转 %s:%d"), path, line));
			} else {
				problems_status->set_text(vformat(String::utf8("跳转失败 %s"), path));
			}
			return;
		}
	}
	if (path.ends_with(".tscn") || path.ends_with(".scn")) {
		ei->open_scene_from_path(path);
		problems_status->set_text(vformat(String::utf8("已打开场景 %s"), path));
		return;
	}
	problems_status->set_text(vformat(String::utf8("无法跳转 %s"), path));
}

void AgentDock::_set_diff_buttons_enabled(bool p_pending) {
	if (diff_accept != nullptr) {
		diff_accept->set_disabled(!p_pending);
	}
	if (diff_reject != nullptr) {
		diff_reject->set_disabled(!p_pending);
	}
	if (pending_bar != nullptr) {
		pending_bar->set_visible(p_pending);
	}
	if (pending_keep != nullptr) {
		pending_keep->set_disabled(!p_pending);
	}
	if (pending_revert != nullptr) {
		pending_revert->set_disabled(!p_pending);
	}
}

void AgentDock::_preview_diff() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || diff_input == nullptr) {
		return;
	}
	const String patch = diff_input->get_text();
	if (patch.strip_edges().is_empty()) {
		diff_status->set_text(String::utf8("差异为空。"));
		return;
	}
	Dictionary args;
	args["patch"] = patch;
	const ToolResult result = host->call_tool("workspace.apply_patch", args, true, false);
	diff_view->clear();
	if (!result.ok) {
		diff_status->set_text(vformat(String::utf8("预览失败：%s"), result.code));
		diff_view->push_color(Color(1, 0.45f, 0.45f));
		diff_view->add_text(result.message);
		diff_view->pop();
		has_pending_diff = false;
		pending_patch = String();
		_set_diff_buttons_enabled(false);
		return;
	}
	pending_patch = patch;
	has_pending_diff = true;
	_set_diff_buttons_enabled(true);
	diff_status->set_text(String::utf8("预览通过，尚未写盘。"));
	_render_diff(result.data, result.message, true);
}

void AgentDock::_accept_diff() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || !has_pending_diff) {
		return;
	}
	Dictionary args;
	args["patch"] = pending_patch;
	const ToolResult result = host->call_tool("workspace.apply_patch", args, false, true);
	if (!result.ok) {
		diff_status->set_text(vformat(String::utf8("接受失败：%s"), result.code));
		diff_view->clear();
		diff_view->push_color(Color(1, 0.45f, 0.45f));
		diff_view->add_text(result.message);
		diff_view->pop();
		return;
	}
	has_pending_diff = false;
	pending_patch = String();
	_set_diff_buttons_enabled(false);
	diff_status->set_text(String::utf8("已接受并写盘。"));
	_render_diff(result.data, result.message, true);
	refresh(host->get_snapshot());
}

void AgentDock::_reject_diff() {
	has_pending_diff = false;
	pending_patch = String();
	_set_diff_buttons_enabled(false);
	diff_status->set_text(String::utf8("已拒绝，未写盘。"));
	diff_view->clear();
	diff_view->add_text(String::utf8("未应用任何改动。"));
}

void AgentDock::_acknowledge_changes() {
	if (changes_bar == nullptr) {
		return;
	}
	changes_acknowledged = true;
	changes_bar->set_visible(false);
	if (chat_status != nullptr) {
		chat_status->set_text(String::utf8("已保留本轮改动；之后仍可在审阅页查看。"));
	}
}

void AgentDock::_ask_about_review_diff() {
	String path;
	if (review_selected != nullptr) {
		path = review_selected->get_tooltip_text();
	}
	if (path.is_empty() && review_files != nullptr && review_files->get_item_count() > 0) {
		int index = review_files->get_current();
		if (index < 0) {
			index = 0;
		}
		const Variant item_meta = review_files->get_item_metadata(index);
		if (item_meta.get_type() == Variant::DICTIONARY) {
			path = String(Dictionary(item_meta).get("path", ""));
		}
	}
	const String prompt = path.is_empty()
			? String::utf8("请解释当前审阅里的改动，并指出风险。")
			: vformat(String::utf8("请解释 %s 的改动，并指出风险。"), path);
	if (tabs != nullptr) {
		tabs->set_current_tab(0);
	}
	_insert_composer_text(prompt);
}

void AgentDock::_apply_review_changes() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary result = host->llm_keep_writes();
	const int applied = int(result.get("applied", 0));
	if (!bool(result.get("ok", false))) {
		String message = String(result.get("message", "应用失败")).strip_edges();
		const Array conflicts = result.get("conflicts", Array());
		if (!conflicts.is_empty() && conflicts[0].get_type() == Variant::DICTIONARY) {
			const Dictionary first = conflicts[0];
			message = vformat(String::utf8("%s：%s"), String(first.get("path", "")), String(first.get("reason", message)));
		}
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(String::utf8("应用失败，文件未写入：%s"), message));
		}
		last_resources_signature = String();
		_render_resources(host);
		return;
	}
	changes_acknowledged = true;
	if (changes_bar != nullptr) {
		changes_bar->set_visible(false);
	}
	last_resources_signature = String();
	_render_resources(host);
	if (chat_status != nullptr) {
		if (applied > 0) {
			chat_status->set_text(vformat(String::utf8("已应用 %d 个文件；待审记录已清空。"), applied));
		} else {
			chat_status->set_text(String::utf8("没有待应用的文件。"));
		}
	}
}

void AgentDock::_revert_changes() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary result = host->llm_revert_writes();
	const int reverted = int(result.get("reverted", 0));
	const int skipped = int(result.get("skipped", 0));
	const int failed = int(result.get("failed", 0));
	// Re-render resources because the entries now carry reverted=true for the
	// files that were restored; the pending bar disappears when nothing is left.
	last_resources_signature = String();
	_render_resources(host);
	if (chat_status != nullptr) {
		if (reverted > 0 && skipped == 0 && failed == 0) {
			chat_status->set_text(vformat(String::utf8("已撤销 %d 个文件，恢复到本轮写入前。"), reverted));
		} else if (reverted > 0) {
			chat_status->set_text(vformat(
					String::utf8("已撤销 %d 个文件；%d 个跳过（写入后又被修改或不是文本），仍留在待审条。"),
					reverted, skipped + failed));
		} else {
			chat_status->set_text(vformat(
					String::utf8("没有文件被撤销；%d 个跳过（写入后又被修改、不是文本，或没有写入前基线）。"),
					skipped + failed));
		}
	}
}

void AgentDock::_render_diff(const Dictionary &p_data, const String &p_message, bool p_ok) {
	if (diff_view == nullptr) {
		return;
	}
	if (!p_ok) {
		diff_view->push_color(Color(1, 0.45f, 0.45f));
		diff_view->add_text(p_message);
		diff_view->pop();
		return;
	}
	diff_view->clear();
	Array files;
	if (p_data.get("files", Variant()).get_type() == Variant::ARRAY) {
		files = p_data["files"];
	}
	for (int i = 0; i < files.size(); i++) {
		if (files[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary file = files[i];
		diff_view->push_color(Color(0.65f, 0.85f, 1.0f));
		diff_view->add_text(vformat("%s  %s  +%d -%d\n",
				String(file.get("action", "?")),
				String(file.get("path", "?")),
				int(file.get("added", 0)),
				int(file.get("removed", 0))));
		diff_view->pop();
	}
	if (bool(p_data.get("already_applied", false))) {
		diff_view->push_color(Color(1, 0.85f, 0.4f));
		diff_view->add_text(String::utf8("\n补丁已在此前应用，本次没有变化。\n"));
		diff_view->pop();
	}
	const String preview = String(p_data.get("preview", ""));
	const Vector<String> lines = preview.split("\n");
	for (int i = 0; i < lines.size(); i++) {
		const String line = lines[i];
		Color color(0.82f, 0.82f, 0.82f);
		if (line.begins_with("+") && !line.begins_with("+++")) {
			color = Color(0.45f, 0.85f, 0.45f);
		} else if (line.begins_with("-") && !line.begins_with("---")) {
			color = Color(1, 0.45f, 0.45f);
		} else if (line.begins_with("@@")) {
			color = Color(0.45f, 0.8f, 1.0f);
		}
		diff_view->push_color(color);
		diff_view->add_text(line + "\n");
		diff_view->pop();
	}
}

void AgentDock::_render_chat_list(AgentHost *p_host) {
	if (chat_select == nullptr) {
		return;
	}
	const Dictionary chats_data = p_host->llm_chats();
	if (!bool(chats_data.get("ok", false))) {
		return;
	}
	const String filter = chat_search != nullptr ? chat_search->get_text().strip_edges().to_lower() : String();
	const String signature = JSON::stringify(chats_data) + "|" + filter;
	if (signature == last_chat_list_signature) {
		return;
	}
	last_chat_list_signature = signature;
	chat_select->clear();
	if (history_list != nullptr) {
		while (history_list->get_child_count() > 0) {
			Node *child = history_list->get_child(0);
			history_list->remove_child(child);
			child->queue_free();
		}
	}
	const Array chats = chats_data.get("chats", Array());
	const String active = String(chats_data.get("active_id", ""));
	if (session_title_label != nullptr) {
		String active_title = String(chats_data.get("active_title", "")).strip_edges();
		if (active_title.is_empty()) {
			active_title = String::utf8("新会话");
		}
		session_title_label->set_text(active_title);
	}
	chat_count = chats.size();
	int selected = -1;
	int row_count = 0;
	int finished_count = 0;
	String current_group;
	const int64_t now_sec = int64_t(Time::get_singleton()->get_unix_time_from_system());
	const Dictionary now_dt = Time::get_singleton()->get_datetime_dict_from_unix_time(now_sec);
	const Dictionary yesterday_dt = Time::get_singleton()->get_datetime_dict_from_unix_time(now_sec - 86400);
	for (int i = 0; i < chats.size(); i++) {
		if (chats[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary chat = chats[i];
		const String id = String(chat.get("id", ""));
		if (id.is_empty()) {
			continue;
		}
		String chat_title = String(chat.get("title", String::utf8("新会话"))).strip_edges();
		if (chat_title.is_empty()) {
			chat_title = String::utf8("新会话");
		}
		// Keep the active chat visible even when it does not match the query, so
		// filtering never hides which conversation the next turn will use.
		if (!filter.is_empty() && id != active && chat_title.to_lower().find(filter) < 0) {
			continue;
		}
		chat_select->add_item(_shorten(chat_title, 48) + (bool(chat.get("busy", false)) ? String::utf8(" · 运行中") : String()));
		const int index = chat_select->get_item_count() - 1;
		chat_select->set_item_metadata(index, id);
		if (id == active) {
			selected = index;
		}
		if (history_list != nullptr) {
			const int64_t updated_ms = int64_t(chat.get("updated", 0));
			const Dictionary updated_dt = Time::get_singleton()->get_datetime_dict_from_unix_time(updated_ms / 1000);
			const String group = (updated_dt.get("year", 0) == now_dt.get("year", -1) &&
					updated_dt.get("month", 0) == now_dt.get("month", -1) &&
					updated_dt.get("day", 0) == now_dt.get("day", -1))
					? String::utf8("今天")
					: ((updated_dt.get("year", 0) == yesterday_dt.get("year", -1) &&
							updated_dt.get("month", 0) == yesterday_dt.get("month", -1) &&
							updated_dt.get("day", 0) == yesterday_dt.get("day", -1))
							? String::utf8("昨天")
							: String::utf8("更早"));
			if (group != current_group) {
				current_group = group;
				Label *group_label = memnew(Label);
				group_label->set_name("ChatHistoryGroup");
				group_label->set_text(group);
				group_label->add_theme_font_size_override("font_size", 9);
				group_label->add_theme_color_override("font_color", kAgentMuted);
				group_label->set_custom_minimum_size(Size2(0, 18));
				history_list->add_child(group_label);
			}
			const bool busy = bool(chat.get("busy", false));
			if (!busy && id != active) {
				finished_count++;
			}
			const int hour = int(updated_dt.get("hour", 0));
			const int minute = int(updated_dt.get("minute", 0));
			const int message_count = int(chat.get("message_count", 0));
			const int approval_count = int(chat.get("approval_count", 0));
			String detail = vformat(String::utf8("%02d:%02d · %d 条消息"), hour, minute, message_count);
			if (approval_count > 0) {
				detail += vformat(String::utf8(" · %d 次审批"), approval_count);
			}
			if (busy) {
				detail = String::utf8("运行中 · ") + detail;
			}
			Button *row = memnew(Button);
			row->set_name("ChatHistoryItem");
			row->set_text(String::utf8(id == active ? "● " : "   ") + _shorten(chat_title, 32) + "\n" + detail);
			row->set_flat(true);
			row->set_text_alignment(HORIZONTAL_ALIGNMENT_LEFT);
			row->set_clip_text(false);
			row->set_focus_mode(Control::FOCUS_ALL);
			row->set_custom_minimum_size(Size2(0, 44));
			row->add_theme_font_size_override("font_size", 10);
			row->add_theme_color_override("font_color", id == active ? kAgentAccent : kAgentText);
			row->set_tooltip_text(chat_title);
			row->connect("pressed", callable_mp(this, &AgentDock::_select_chat_by_id).bind(id));
			history_list->add_child(row);
			row_count++;
		}
	}
	if (history_list != nullptr && row_count == 0) {
		Label *empty = memnew(Label);
		empty->set_name("ChatHistoryEmpty");
		empty->set_text(filter.is_empty() ? String::utf8("还没有会话") : String::utf8("没有匹配的会话"));
		empty->add_theme_font_size_override("font_size", 10);
		empty->add_theme_color_override("font_color", kAgentMuted);
		history_list->add_child(empty);
	}
	if (history_clear_done != nullptr) {
		history_clear_done->set_disabled(finished_count == 0);
		history_clear_done->set_tooltip_text(finished_count == 0
				? String::utf8("没有可清空的已结束会话")
				: vformat(String::utf8("删除 %d 个不在运行且非当前的会话；需确认"), finished_count));
	}
	if (selected >= 0) {
		chat_select->select(selected);
	}
}

void AgentDock::_render_roles(AgentHost *p_host) {
	if (role_select == nullptr || role_status == nullptr) {
		return;
	}
	const Dictionary policy = p_host->team_policy_state();
	const String active_id = p_host->chat_active_id();
	const Array active_roles = p_host->chat_team_roles(active_id);
	const String signature = JSON::stringify(policy) + "|" + active_id + "|" + JSON::stringify(active_roles);
	if (signature == last_role_signature) {
		return;
	}
	last_role_signature = signature;
	role_select->clear();
	if (roles_menu != nullptr) {
		roles_menu->get_popup()->clear();
	}
	const bool loaded = bool(policy.get("loaded", false));
	const bool valid = bool(policy.get("valid", false));
	if (!loaded) {
		role_select->add_item(String::utf8("未配置团队策略"));
		role_select->set_disabled(true);
		role_select->set_tooltip_text(String::utf8("项目根目录没有 .agent/team_policy.json；当前不按角色限制工具"));
		if (roles_menu != nullptr) {
			roles_menu->set_disabled(true);
			roles_menu->set_text(String::utf8("多角色"));
		}
		role_status->set_text(String::utf8("不限制"));
		return;
	}
	if (!valid) {
		role_select->add_item(String::utf8("策略无效（全部拒绝）"));
		role_select->set_disabled(true);
		role_select->set_tooltip_text(_error_message_label(String(policy.get("error", ""))));
		if (roles_menu != nullptr) {
			roles_menu->set_disabled(true);
			roles_menu->set_text(String::utf8("多角色"));
		}
		role_status->set_text(String::utf8("全部拒绝"));
		return;
	}
	role_select->set_disabled(false);
	if (roles_menu != nullptr) {
		roles_menu->set_disabled(false);
	}
	const Array roles = policy.get("roles", Array());
	const String default_role = String(policy.get("default_role", ""));
	int selected_index = 0;
	for (int i = 0; i < roles.size(); i++) {
		if (roles[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary role = roles[i];
		const String name = String(role.get("name", ""));
		if (name.is_empty()) {
			continue;
		}
		const bool is_default = name == default_role;
		const int allow_count = int(role.get("allow_count", 0));
		const int deny_count = int(role.get("deny_count", 0));
		const int tool_count = int(role.get("tool_count", allow_count));
		const int shared_count = int(role.get("shared_count", 0));
		const int bundle_count = int(role.get("bundle_count", 0));
		const int exclusive_count = int(role.get("exclusive_count", 0));
		const String label = String(role.get("label", _role_label(name)));
		const bool layered = shared_count > 0 || bundle_count > 0;
		const String scope = layered
				? vformat(String::utf8("共享 %d · 域包 %d · 专属 %d"), shared_count, bundle_count, exclusive_count)
				: vformat(String::utf8("允许 %d / 拒绝 %d"), allow_count, deny_count);
		role_select->add_item(vformat(String::utf8("%s%s · %s"),
				label, is_default ? String::utf8("（默认）") : String(), scope));
		const int index = role_select->get_item_count() - 1;
		role_select->set_item_metadata(index, name);
		const String description = String(role.get("description", ""));
		role_select->set_item_tooltip(index, description.is_empty()
						? (layered
										? vformat(String::utf8("共 %d 个工具；共享 %d，域包 %d，专属 %d；拒绝 %d 条规则"),
												  tool_count, shared_count, bundle_count, exclusive_count, deny_count)
										: vformat(String::utf8("允许 %d 条规则；拒绝 %d 条规则；拒绝优先"), allow_count, deny_count))
						: description);
		if (!active_roles.is_empty() && name == String(active_roles[0])) {
			selected_index = index;
		}
		if (roles_menu != nullptr) {
			roles_menu->get_popup()->add_check_item(vformat("%s%s",
					label, is_default ? String::utf8("（默认）") : String()));
			const int menu_index = roles_menu->get_popup()->get_item_count() - 1;
			roles_menu->get_popup()->set_item_metadata(menu_index, name);
			roles_menu->get_popup()->set_item_tooltip(menu_index, description.is_empty()
							? (layered
											? vformat(String::utf8("共 %d 个工具；共享 %d，域包 %d，专属 %d"), tool_count, shared_count, bundle_count, exclusive_count)
											: vformat(String::utf8("允许 %d / 拒绝 %d；拒绝优先"), allow_count, deny_count))
							: description);
			bool active = false;
			for (int r = 0; r < active_roles.size(); r++) {
				if (String(active_roles[r]) == name) {
					active = true;
					break;
				}
			}
			roles_menu->get_popup()->set_item_checked(menu_index, active);
		}
	}
	role_select->select(selected_index);
	String visible_roles;
	for (int i = 0; i < active_roles.size(); i++) {
		if (!visible_roles.is_empty()) {
			visible_roles += " + ";
		}
		visible_roles += _role_label(String(active_roles[i]));
	}
	if (active_roles.size() > 1) {
		role_status->set_text(vformat(String::utf8("当前 %s（%d 个角色）"), visible_roles, active_roles.size()));
	} else {
		role_status->set_text(vformat(String::utf8("当前 %s"), visible_roles));
	}
	if (role_select->get_item_count() > 0) {
		role_select->set_tooltip_text(vformat(String::utf8("主角色：%s\n策略文件：%s\n默认角色：%s\n切换主角色会清空附加角色；用“多角色”菜单叠加"),
				visible_roles, String(policy.get("path", "")), _role_label(default_role)));
	}
	if (roles_menu != nullptr) {
		if (active_roles.size() > 1) {
			roles_menu->set_text(vformat(String::utf8("多角色（%d）"), active_roles.size()));
		} else {
			roles_menu->set_text(String::utf8("多角色"));
		}
		roles_menu->set_tooltip_text(vformat(String::utf8("当前：%s\n策略：%s\n允许取并集；任一角色拒绝即拒绝"),
				visible_roles, String(policy.get("path", ""))));
	}
}

void AgentDock::_select_role(int p_index) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || role_select == nullptr || p_index < 0) {
		return;
	}
	const String role = String(role_select->get_item_metadata(p_index));
	if (role.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_set_role(host->chat_active_id(), role);
	if (!bool(out.get("ok", false))) {
		if (role_status != nullptr) {
			role_status->set_text(vformat(String::utf8("切换失败：%s"), _error_message_label(String(out.get("message", "")))));
		}
		last_role_signature = String();
		return;
	}
	last_role_signature = String();
	_render_roles(host);
	if (chat_status != nullptr) {
		chat_status->set_text(vformat(String::utf8("会话主角色已切换为 %s；已清空附加角色。"), role));
	}
}

void AgentDock::_toggle_role(int p_index) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || roles_menu == nullptr || p_index < 0) {
		return;
	}
	const String role = String(roles_menu->get_popup()->get_item_metadata(p_index));
	if (role.is_empty()) {
		return;
	}
	const String chat_id = host->chat_active_id();
	const Array current = host->chat_team_roles(chat_id);
	Array next;
	bool found = false;
	for (int i = 0; i < current.size(); i++) {
		if (String(current[i]) == role) {
			found = true;
		} else {
			next.push_back(current[i]);
		}
	}
	if (!found) {
		next.push_back(role);
	}
	if (next.is_empty()) {
		last_role_signature = String();
		_render_roles(host);
		if (role_status != nullptr) {
			role_status->set_text(String::utf8("至少保留一个角色"));
		}
		return;
	}
	const Dictionary out = host->llm_set_roles(chat_id, next);
	if (!bool(out.get("ok", false))) {
		last_role_signature = String();
		_render_roles(host);
		if (role_status != nullptr) {
			role_status->set_text(vformat(String::utf8("切换失败：%s"), _error_message_label(String(out.get("message", "")))));
		}
		return;
	}
	last_role_signature = String();
	_render_roles(host);
	if (chat_status != nullptr) {
		String joined;
		for (int i = 0; i < next.size(); i++) {
			if (!joined.is_empty()) {
				joined += " + ";
			}
			joined += _role_label(String(next[i]));
		}
		chat_status->set_text(vformat(String::utf8("会话角色已设为 %s；下一轮工具面按并集生成，拒绝优先。"), joined));
	}
}

void AgentDock::_toggle_chat_raw() {
	chat_raw_visible = !chat_raw_visible;
	if (chat_view != nullptr) {
		chat_view->set_visible(chat_raw_visible);
	}
	if (chat_cards != nullptr) {
		chat_cards->set_visible(!chat_raw_visible);
	}
	if (chat_cards_margin != nullptr) {
		chat_cards_margin->set_visible(!chat_raw_visible && chat_cards->get_child_count() > 0);
	}
	if (chat_raw_toggle != nullptr) {
		chat_raw_toggle->set_text(chat_raw_visible ? String::utf8("卡片") : String::utf8("原文"));
	}
}

void AgentDock::_open_card_details(Dictionary p_card) {
	if (card_dialog == nullptr || card_detail == nullptr) {
		return;
	}
	const String kind = String(p_card.get("kind", "message"));
	const String status = String(p_card.get("status", "info"));
	const String card_title = String(p_card.get("title", String::utf8("卡片")));
	const String tool = String(p_card.get("tool", ""));
	const String call_id = String(p_card.get("call_id", ""));
	const String content = String(p_card.get("content", ""));
	const Dictionary args = p_card.get("args", Dictionary());

	String text = card_title + "\n";
	text += vformat(String::utf8("类型：%s    状态：%s\n"), _card_kind_label(kind), _status_label(status));
	if (!tool.is_empty()) {
		text += vformat(String::utf8("工具：%s\n"), tool);
	}
	if (!call_id.is_empty()) {
		text += vformat(String::utf8("调用：%s\n"), call_id);
	}
	if (!args.is_empty()) {
		text += String::utf8("\n参数\n") + JSON::stringify(args, "\n") + "\n";
	}
	if (!content.is_empty()) {
		text += String::utf8("\n内容\n") + content + "\n";
	}
	card_detail->set_text(text);
	const String image_path = String(p_card.get("image_path", ""));
	if (!image_path.is_empty()) {
		const Ref<Texture2D> texture = _load_preview_texture_cached(image_path);
		if (texture.is_valid()) {
			const int width = texture->get_width();
			const int height = texture->get_height();
			const int max_width = 480;
			const int draw_width = MIN(width, max_width);
			const int draw_height = width > 0 ? MAX(1, height * draw_width / width) : height;
			card_detail->add_newline();
			card_detail->add_image(texture, draw_width, draw_height);
			card_detail->add_newline();
		}
	}
	card_dialog->set_title(String::utf8("卡片详情 · ") + _shorten(card_title, 40));
	const bool can_edit_args = kind == "tool" && bool(p_card.get("retryable", false)) && !call_id.is_empty();
	if (card_retry_edit != nullptr) {
		card_retry_edit->set_visible(can_edit_args);
	}
	card_retry_payload = can_edit_args ? p_card : Dictionary();
	card_dialog->popup_centered(Size2i(620, 460));
}

void AgentDock::_apply_scroll(RichTextLabel *p_view, int p_line, const String &p_meta_key, const String &p_meta_value) {
	if (p_view == nullptr) {
		return;
	}
	p_view->scroll_to_line(p_line);
	p_view->set_meta(p_meta_key, p_meta_value);
}

void AgentDock::_locate_card(const String &p_kind, const String &p_call_id) {
	if (tabs == nullptr) {
		return;
	}
	if (p_kind == "plan") {
		tabs->set_current_tab(2);
		if (task_view == nullptr || p_call_id.is_empty()) {
			return;
		}
		const int *line = task_step_lines.getptr(p_call_id);
		if (line == nullptr) {
			task_view->set_meta("focused_step", String());
			return;
		}
		task_view->set_meta("focused_step", p_call_id);
		// The tab was hidden until the line above; scrolling before the new
		// layout is applied leaves the scroll bar at zero. Defer one idle step
		// so this is a real pixel scroll, not just a stored line number.
		call_deferred("_apply_scroll", task_view, *line, "focused_step", p_call_id);
	} else if (p_kind == "tool") {
		tabs->set_current_tab(3);
		if (activity_view == nullptr || p_call_id.is_empty()) {
			return;
		}
		const int *line = activity_lines.getptr(p_call_id);
		if (line == nullptr) {
			activity_view->set_meta("focused_call", String());
			return;
		}
		activity_view->set_meta("focused_call", p_call_id);
		call_deferred("_apply_scroll", activity_view, *line, "focused_call", p_call_id);
	}
}

String AgentDock::_first_content_line(const String &p_text) const {
	const PackedStringArray lines = p_text.replace("\r\n", "\n").split("\n");
	for (int i = 0; i < lines.size(); i++) {
		const String line = lines[i].strip_edges();
		if (!line.is_empty()) {
			return line;
		}
	}
	return String();
}

String AgentDock::_markdown_to_bbcode(const String &p_text) const {
	const String text = p_text.replace("\r\n", "\n");
	const PackedStringArray lines = text.split("\n");
	String out;
	bool in_code = false;
	for (int line_index = 0; line_index < lines.size(); line_index++) {
		const String raw_line = lines[line_index];
		if (raw_line.strip_edges().begins_with("```")) {
			if (in_code) {
				out += "[/code]\n";
				in_code = false;
			} else {
				out += "[code]\n";
				in_code = true;
			}
			continue;
		}
		if (in_code) {
			out += raw_line.replace("[", "[lb]") + "\n";
			continue;
		}
		String line = raw_line;
		if (line.begins_with("### ")) {
			line = "[b]" + line.substr(4) + "[/b]";
		} else if (line.begins_with("## ")) {
			line = "[b]" + line.substr(3) + "[/b]";
		} else if (line.begins_with("# ")) {
			line = "[b]" + line.substr(2) + "[/b]";
		} else if (line.begins_with("- ") || line.begins_with("* ")) {
			line = String::utf8("• ") + line.substr(2);
		}
		String formatted;
		bool bold = false;
		bool code = false;
		for (int i = 0; i < line.length(); i++) {
			const char32_t ch = line[i];
			if (ch == '`') {
				formatted += code ? String("[/code]") : String("[code]");
				code = !code;
				continue;
			}
			if (!code && ch == '*' && i + 1 < line.length() && line[i + 1] == '*') {
				formatted += bold ? String("[/b]") : String("[b]");
				bold = !bold;
				i++;
				continue;
			}
			if (ch == '[') {
				formatted += "[lb]";
				continue;
			}
			formatted += String::chr(ch);
		}
		if (bold) {
			formatted += "[/b]";
		}
		if (code) {
			formatted += "[/code]";
		}
		out += formatted + "\n";
	}
	if (in_code) {
		out += "[/code]\n";
	}
	return out.strip_edges();
}

void AgentDock::_on_team_activity_input(const Ref<InputEvent> &p_event, const String &p_key) {
	const Ref<InputEventMouseButton> mouse = p_event;
	if (mouse.is_valid() && mouse->is_pressed() && mouse->get_button_index() == MouseButton::LEFT) {
		accept_event();
		_toggle_card_expanded(p_key);
	}
}

void AgentDock::_toggle_card_expanded(const String &p_key) {
	const bool was_open = expanded_cards.has(p_key) && bool(expanded_cards[p_key]);
	expanded_cards[p_key] = !was_open;
	last_cards_signature = String();
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		_render_chat(host);
	}
}

void AgentDock::_scroll_chat_to_bottom() {
	if (chat_body_scroll == nullptr) {
		return;
	}
	chat_body_scroll->set_deferred("scroll_vertical", 1000000);
}

void AgentDock::_render_tool_group(const Array &p_cards, int p_start, int p_count, int p_ui_index) {
	if (chat_cards == nullptr || p_count < 2) {
		return;
	}
	const Dictionary first = p_cards[p_start];
	const String first_call = String(first.get("call_id", ""));
	const String group_key = String::utf8("tool_group:") +
			(first_call.is_empty() ? itos(p_ui_index) : first_call);
	const bool expanded = expanded_cards.has(group_key) && bool(expanded_cards[group_key]);

	int failed = 0;
	int pending = 0;
	int total_ms = 0;
	int write_count = 0;
	Dictionary tool_counts;
	Array tool_order;
	for (int i = 0; i < p_count; i++) {
		if (p_cards[p_start + i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = p_cards[p_start + i];
		const String status = String(item.get("status", "info"));
		if (status == "failed" || status == "rejected" || status == "expired") {
			failed++;
		} else if (status == "pending" || status == "running" || status == "streaming") {
			pending++;
		}
		total_ms += int(item.get("ms", 0));
		const String tool = String(item.get("tool", ""));
		if (!_tool_row_is_read_only(tool)) {
			write_count++;
		}
		const String label = _tool_row_label(tool);
		if (!tool_counts.has(label)) {
			tool_order.push_back(label);
		}
		tool_counts[label] = int(tool_counts.get(label, 0)) + 1;
	}

	PanelContainer *panel = memnew(PanelContainer);
	panel->set_name("ToolGroup" + itos(p_ui_index));
	panel->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	panel->set_meta("kind", "tool_group");
	panel->set_meta("group_key", group_key);
	const bool all_done = failed == 0 && pending == 0;
	const Color group_accent = failed > 0 ? kAgentRed : all_done ? kAgentGreen : kAgentAccent;
	Ref<StyleBoxFlat> style;
	style.instantiate();
	style->set_bg_color(_card_color("tool", failed > 0 ? "failed" : "ok"));
	style->set_border_width_all(1);
	style->set_border_width(SIDE_LEFT, 3);
	style->set_border_color(Color(group_accent.r, group_accent.g, group_accent.b, 0.62f));
	style->set_corner_radius_all(7);
	style->set_content_margin_all(7);
	panel->add_theme_style_override("panel", style);
	chat_cards->add_child(panel);

	VBoxContainer *inner = memnew(VBoxContainer);
	inner->add_theme_constant_override("separation", 2);
	panel->add_child(inner);

	HBoxContainer *head = memnew(HBoxContainer);
	head->add_theme_constant_override("separation", 6);
	inner->add_child(head);

	Label *group_title = memnew(Label);
	group_title->set_name("ToolGroupTitle");
	group_title->set_text(vformat(String::utf8("运行 %d 个工具"), p_count));
	group_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	group_title->set_tooltip_text(String::utf8("连续工具调用；点任一行查看参数与结果"));
	group_title->add_theme_font_size_override("font_size", 12);
	group_title->add_theme_color_override("font_color", kAgentText);
	head->add_child(group_title);

	Label *summary = memnew(Label);
	summary->set_name("ToolGroupSummary");
	summary->set_text(failed > 0
			? vformat(String::utf8("%d 个失败"), failed)
			: pending > 0 ? String::utf8("运行中")
			: String::utf8("全部完成"));
	summary->add_theme_font_size_override("font_size", 9);
	summary->add_theme_color_override("font_color",
			failed > 0 ? kAgentRed : all_done ? kAgentGreen : kAgentAmber);
	head->add_child(summary);

	if (total_ms > 0) {
		Label *elapsed = memnew(Label);
		elapsed->set_name("ToolGroupTime");
		elapsed->set_text(vformat(String::utf8("%.1fs"), double(total_ms) / 1000.0));
		elapsed->add_theme_font_size_override("font_size", 9);
		elapsed->add_theme_color_override("font_color", kAgentMuted);
		head->add_child(elapsed);
	}

	if (tool_order.size() > 0) {
		String breakdown;
		for (int i = 0; i < tool_order.size(); i++) {
			const String label = String(tool_order[i]);
			if (!breakdown.is_empty()) {
				breakdown += String::utf8(" · ");
			}
			breakdown += vformat(String::utf8("%s %d"), label, int(tool_counts.get(label, 0)));
		}
		if (write_count == 0) {
			breakdown += String::utf8(" · 写入 0");
		}
		Label *breakdown_label = memnew(Label);
		breakdown_label->set_name("ToolGroupBreakdown");
		breakdown_label->set_text(breakdown);
		breakdown_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
		breakdown_label->add_theme_font_size_override("font_size", 9);
		breakdown_label->add_theme_color_override("font_color",
				write_count == 0 ? kAgentAmber : kAgentMuted);
		breakdown_label->set_tooltip_text(String::utf8("按工具类型统计；写入 0 表示这一轮只有检查，没有改动工程"));
		inner->add_child(breakdown_label);
	}

	Button *toggle = memnew(Button);
	toggle->set_name("ToolGroupToggle");
	toggle->set_text(expanded ? String::utf8("收起") : String::utf8("展开"));
	toggle->set_focus_mode(Control::FOCUS_ALL);
	toggle->set_tooltip_text(expanded ? String::utf8("收起工具详情") : String::utf8("展开工具详情"));
	toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_card_expanded).bind(group_key));
	head->add_child(toggle);

	for (int i = 0; i < p_count; i++) {
		if (p_cards[p_start + i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = p_cards[p_start + i];
		const String tool = String(item.get("tool", ""));
		const String status = String(item.get("status", "info"));
		const String call_id = String(item.get("call_id", ""));
		const Dictionary args = item.get("args", Dictionary());
		const String path = _tool_row_path(args);
		const String summary_text = _first_content_line(String(item.get("content", "")));

		HBoxContainer *row = memnew(HBoxContainer);
		row->set_name("ToolGroupRow" + itos(p_start + i));
		row->add_theme_constant_override("separation", 4);
		row->set_custom_minimum_size(Size2(0, 22));
		inner->add_child(row);

		Button *row_button = memnew(Button);
		// Keep the established detail-button name and call metadata so existing
		// probes can still reach a tool row after grouping.
		row_button->set_name("CardDetails" + itos(p_start + i));
		row_button->set_flat(true);
		row_button->set_text_alignment(HORIZONTAL_ALIGNMENT_LEFT);
		row_button->set_clip_text(true);
		row_button->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		row_button->set_custom_minimum_size(Size2(0, 22));
		row_button->set_focus_mode(Control::FOCUS_ALL);
		row_button->set_meta("kind", "tool");
		row_button->set_meta("call_id", call_id);
		String line = vformat(String::utf8("%s  %s"), _tool_row_icon(status), _tool_row_label(tool));
		if (!path.is_empty()) {
			line += String::utf8("  ") + path.trim_prefix("res://");
		}
		const String args_hint = _tool_row_args_hint(tool, args);
		if (!args_hint.is_empty()) {
			line += String::utf8("  ") + args_hint;
		}
		if (!summary_text.is_empty()) {
			line += String::utf8("  ·  ") + _shorten(summary_text, 80);
		}
		row_button->set_text(line);
		row_button->add_theme_font_size_override("font_size", 11);
		row_button->add_theme_color_override("font_color",
				status == "failed" || status == "rejected" || status == "expired"
						? Color(1.0f, 0.62f, 0.62f)
						: status == "pending" || status == "running"
								? Color(1.0f, 0.78f, 0.45f)
								: kAgentText);
		row_button->set_tooltip_text(vformat(String::utf8("%s\n%s\n\n参数\n%s\n\n结果\n%s"),
				tool, path.is_empty() ? String::utf8("无路径参数") : path,
				_shorten(JSON::stringify(args), 600), _shorten(String(item.get("content", "")), 900)));
		row_button->connect("pressed", callable_mp(this, &AgentDock::_open_card_details).bind(item));
		row->add_child(row_button);

		if (expanded) {
			if (bool(item.get("retryable", false)) && !call_id.is_empty()) {
				Button *retry = memnew(Button);
				retry->set_name("CardToolRetry");
				retry->set_text(String::utf8("重试"));
				retry->set_focus_mode(Control::FOCUS_ALL);
				retry->set_tooltip_text(String::utf8("用相同参数重新执行这次失败的工具调用"));
				retry->set_meta("call_id", call_id);
				retry->connect("pressed", callable_mp(this, &AgentDock::_retry_tool).bind(call_id));
				row->add_child(retry);
			}
		}

		if (expanded) {
			const String detail = vformat(String::utf8("参数 %s\n%s"),
					_shorten(JSON::stringify(args), 900),
					_shorten(String(item.get("content", "")), 1800));
			Label *detail_label = memnew(Label);
			detail_label->set_name("ToolGroupDetail" + itos(p_start + i));
			detail_label->set_text(detail.strip_edges());
			detail_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
			detail_label->add_theme_font_size_override("font_size", 10);
			detail_label->add_theme_color_override("font_color", kAgentMuted);
			inner->add_child(detail_label);
		}
	}
}

void AgentDock::_build_execution_stage(VBoxContainer *p_parent) {
	if (p_parent == nullptr) {
		return;
	}
	execution_stage = memnew(PanelContainer);
	execution_stage->set_name("ExecutionStage");
	execution_stage->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	execution_stage->set_visible(false);
	Ref<StyleBoxFlat> stage_style = _agent_stylebox(
			_agent_tinted_surface(kAgentAccent, 0.055f), Color(0.20f, 0.28f, 0.40f), 6, 7, 1);
	stage_style->set_border_width(SIDE_LEFT, 3);
	execution_stage->add_theme_style_override("panel", stage_style);
	p_parent->add_child(execution_stage);

	VBoxContainer *stage_box = memnew(VBoxContainer);
	stage_box->set_name("ExecutionStageBox");
	stage_box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	stage_box->add_theme_constant_override("separation", 4);
	execution_stage->add_child(stage_box);

	HBoxContainer *stage_head = memnew(HBoxContainer);
	stage_head->set_name("ExecutionStageHead");
	stage_head->add_theme_constant_override("separation", 5);
	stage_box->add_child(stage_head);

	Label *stage_title = memnew(Label);
	stage_title->set_name("ExecutionStageTitle");
	stage_title->set_text(String::utf8("执行舞台"));
	stage_title->add_theme_font_size_override("font_size", 11);
	stage_title->add_theme_color_override("font_color", kAgentText);
	stage_title->set_tooltip_text(String::utf8("边聊边看：这里只读展示当前工具、目标、效果和最新画面，不替代对话"));
	stage_head->add_child(stage_title);

	execution_stage_kind = memnew(Label);
	execution_stage_kind->set_name("ExecutionStageKind");
	execution_stage_kind->set_text(String::utf8("事件舞台"));
	execution_stage_kind->add_theme_font_size_override("font_size", 8);
	execution_stage_kind->add_theme_color_override("font_color", kAgentAccent);
	stage_head->add_child(execution_stage_kind);

	execution_stage_status = memnew(Label);
	execution_stage_status->set_name("ExecutionStageStatus");
	execution_stage_status->set_text(String::utf8("待命"));
	execution_stage_status->add_theme_font_size_override("font_size", 9);
	execution_stage_status->add_theme_color_override("font_color", kAgentMuted);
	stage_head->add_child(execution_stage_status);

	execution_stage_meta = memnew(Label);
	execution_stage_meta->set_name("ExecutionStageMeta");
	execution_stage_meta->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	execution_stage_meta->set_text(String::utf8("等待你说要做什么"));
	execution_stage_meta->add_theme_font_size_override("font_size", 9);
	execution_stage_meta->add_theme_color_override("font_color", kAgentMuted);
	execution_stage_meta->set_clip_text(true);
	stage_head->add_child(execution_stage_meta);

	execution_stage_export = memnew(Button);
	execution_stage_export->set_name("ExecutionStageExport");
	execution_stage_export->set_text(String::utf8("证据包"));
	execution_stage_export->set_flat(true);
	execution_stage_export->set_focus_mode(Control::FOCUS_ALL);
	execution_stage_export->set_tooltip_text(String::utf8("导出当前改前/改后截图和只读执行 JSON；不调用任何工具"));
	execution_stage_export->connect("pressed", callable_mp(this, &AgentDock::_on_execution_export_pressed));
	execution_stage_export->set_visible(false);
	stage_head->add_child(execution_stage_export);

	execution_stage_compare = memnew(Button);
	execution_stage_compare->set_name("ExecutionStageCompare");
	execution_stage_compare->set_text(String::utf8("对比"));
	execution_stage_compare->set_flat(true);
	execution_stage_compare->set_focus_mode(Control::FOCUS_ALL);
	execution_stage_compare->set_tooltip_text(String::utf8("在改前 / 改后之间切换；只换纹理，不撤销、不执行任何工具"));
	execution_stage_compare->connect("pressed", callable_mp(this, &AgentDock::_toggle_execution_compare));
	execution_stage_compare->set_visible(false);
	stage_head->add_child(execution_stage_compare);

	execution_stage_toggle = memnew(Button);
	execution_stage_toggle->set_name("ExecutionStageToggle");
	execution_stage_toggle->set_text(String::utf8("收起"));
	execution_stage_toggle->set_flat(true);
	execution_stage_toggle->set_focus_mode(Control::FOCUS_ALL);
	execution_stage_toggle->set_tooltip_text(String::utf8("收起执行舞台，只保留一条状态；对话会立即变高"));
	execution_stage_toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_execution_stage));
	stage_head->add_child(execution_stage_toggle);

	execution_stage_body = memnew(VBoxContainer);
	execution_stage_body->set_name("ExecutionStageBody");
	execution_stage_body->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	execution_stage_body->add_theme_constant_override("separation", 4);
	stage_box->add_child(execution_stage_body);

	execution_stage_content = memnew(HBoxContainer);
	execution_stage_content->set_name("ExecutionStageContent");
	execution_stage_content->add_theme_constant_override("separation", 7);
	execution_stage_body->add_child(execution_stage_content);

	execution_stage_preview = memnew(TextureButton);
	execution_stage_preview->set_name("ExecutionStagePreview");
	execution_stage_preview->set_custom_minimum_size(Size2(148, 86));
	execution_stage_preview->set_ignore_texture_size(true);
	execution_stage_preview->set_stretch_mode(TextureButton::STRETCH_KEEP_ASPECT_CENTERED);
	execution_stage_preview->set_focus_mode(Control::FOCUS_ALL);
	execution_stage_preview->set_tooltip_text(String::utf8("点击查看完整截图"));
	execution_stage_preview->connect("pressed", callable_mp(this, &AgentDock::_on_execution_preview_pressed));
	execution_stage_preview->set_visible(false);
	execution_stage_overlay = memnew(AgentExecutionOverlay);
	execution_stage_overlay->set_name("ExecutionStageOverlay");
	execution_stage_overlay->set_fit_contain(true);
	execution_stage_overlay->set_select_callable(callable_mp(this, &AgentDock::_on_theater_node_box_selected));
	execution_stage_overlay->set_focus_callable(callable_mp(this, &AgentDock::_on_theater_node_box_focused));
	execution_stage_preview->add_child(execution_stage_overlay);
	execution_stage_overlay->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	execution_stage_content->add_child(execution_stage_preview);

	execution_stage_text = memnew(VBoxContainer);
	execution_stage_text->set_name("ExecutionStageText");
	execution_stage_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	execution_stage_text->add_theme_constant_override("separation", 3);
	execution_stage_content->add_child(execution_stage_text);

	execution_stage_tool = memnew(Label);
	execution_stage_tool->set_name("ExecutionStageTool");
	execution_stage_tool->set_text(String::utf8("还没有工具调用"));
	execution_stage_tool->add_theme_font_size_override("font_size", 11);
	execution_stage_tool->add_theme_color_override("font_color", kAgentText);
	execution_stage_tool->set_clip_text(true);
	execution_stage_tool->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	execution_stage_text->add_child(execution_stage_tool);

	execution_stage_detail = memnew(Label);
	execution_stage_detail->set_name("ExecutionStageDetail");
	execution_stage_detail->set_text(String::utf8("目标节点、资源或脚本会显示在这里。"));
	execution_stage_detail->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	execution_stage_detail->add_theme_font_size_override("font_size", 9);
	execution_stage_detail->add_theme_color_override("font_color", kAgentMuted);
	execution_stage_text->add_child(execution_stage_detail);

	execution_stage_effects = memnew(HBoxContainer);
	execution_stage_effects->set_name("ExecutionStageEffects");
	execution_stage_effects->add_theme_constant_override("separation", 3);
	execution_stage_text->add_child(execution_stage_effects);

	execution_stage_evidence = memnew(Label);
	execution_stage_evidence->set_name("ExecutionStageEvidence");
	execution_stage_evidence->set_text(String());
	execution_stage_evidence->add_theme_font_size_override("font_size", 8);
	execution_stage_evidence->add_theme_color_override("font_color", kAgentMuted);
	execution_stage_evidence->set_clip_text(true);
	execution_stage_evidence->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	execution_stage_text->add_child(execution_stage_evidence);

	execution_stage_hint = memnew(Label);
	execution_stage_hint->set_name("ExecutionStageHint");
	execution_stage_hint->set_text(String::utf8("执行截图类工具后，这里会显示最新画面。"));
	execution_stage_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	execution_stage_hint->add_theme_font_size_override("font_size", 9);
	execution_stage_hint->add_theme_color_override("font_color", Color(0.55f, 0.72f, 0.95f));
	execution_stage_text->add_child(execution_stage_hint);

	execution_stage_timeline = memnew(Label);
	execution_stage_timeline->set_name("ExecutionStageTimeline");
	execution_stage_timeline->set_text(String::utf8("最近调用：—"));
	execution_stage_timeline->add_theme_font_size_override("font_size", 9);
	execution_stage_timeline->add_theme_color_override("font_color", kAgentMuted);
	execution_stage_timeline->set_clip_text(true);
	execution_stage_timeline->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	execution_stage_body->add_child(execution_stage_timeline);

	execution_stage_theater = memnew(Button);
	execution_stage_theater->set_name("ExecutionStageTheater");
	execution_stage_theater->set_text(String::utf8("打开执行剧场"));
	execution_stage_theater->set_flat(true);
	execution_stage_theater->set_focus_mode(Control::FOCUS_ALL);
	execution_stage_theater->add_theme_font_size_override("font_size", 9);
	execution_stage_theater->set_tooltip_text(String::utf8("在独立窗口里看大画面、证据、时间线和团队泳道；只读，不抢编辑器输入"));
	execution_stage_theater->connect("pressed", callable_mp(this, &AgentDock::_toggle_execution_theater));
	execution_stage_body->add_child(execution_stage_theater);

	execution_stage_history_row = memnew(HBoxContainer);
	execution_stage_history_row->set_name("ExecutionStageHistoryRow");
	execution_stage_history_row->add_theme_constant_override("separation", 4);
	execution_stage_body->add_child(execution_stage_history_row);

	Label *stage_history_label = memnew(Label);
	stage_history_label->set_name("ExecutionStageHistoryLabel");
	stage_history_label->set_text(String::utf8("历史"));
	stage_history_label->add_theme_font_size_override("font_size", 9);
	stage_history_label->add_theme_color_override("font_color", kAgentMuted);
	execution_stage_history_row->add_child(stage_history_label);

	execution_stage_history = memnew(OptionButton);
	execution_stage_history->set_name("ExecutionStageHistory");
	execution_stage_history->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	execution_stage_history->set_clip_text(true);
	execution_stage_history->add_theme_font_size_override("font_size", 9);
	execution_stage_history->set_tooltip_text(String::utf8("只读回放：切换查看这次会话里历次改前/改后画面，不重跑工具"));
	execution_stage_history->set_visible(false);
	execution_stage_history->connect("item_selected", callable_mp(this, &AgentDock::_on_execution_history_selected));
	execution_stage_history_row->add_child(execution_stage_history);

	execution_stage_team = memnew(Label);
	execution_stage_team->set_name("ExecutionStageTeam");
	execution_stage_team->set_text(String());
	execution_stage_team->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	execution_stage_team->add_theme_font_size_override("font_size", 9);
	execution_stage_team->add_theme_color_override("font_color", kAgentMuted);
	execution_stage_team->set_visible(false);
	execution_stage_body->add_child(execution_stage_team);

	// The dock is usually narrow, but a widened dock has enough room for the
	// same three-column reading order as the floating theater: what changed,
	// the live/static picture, and the timeline/team. Build the columns once and
	// move the same controls between compact and wide layouts on resize; this
	// keeps history selection, focus and screenshot textures intact.
	execution_stage_columns = memnew(HBoxContainer);
	execution_stage_columns->set_name("ExecutionStageColumns");
	execution_stage_columns->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	execution_stage_columns->add_theme_constant_override("separation", 8);
	execution_stage_columns->set_visible(false);
	execution_stage_body->add_child(execution_stage_columns);

	execution_stage_left = memnew(VBoxContainer);
	execution_stage_left->set_name("ExecutionStageLeft");
	execution_stage_left->set_custom_minimum_size(Size2(180, 0));
	execution_stage_left->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	execution_stage_left->add_theme_constant_override("separation", 3);
	execution_stage_columns->add_child(execution_stage_left);

	execution_stage_center = memnew(VBoxContainer);
	execution_stage_center->set_name("ExecutionStageCenter");
	execution_stage_center->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	execution_stage_center->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	execution_stage_center->add_theme_constant_override("separation", 3);
	execution_stage_columns->add_child(execution_stage_center);

	execution_stage_right = memnew(VBoxContainer);
	execution_stage_right->set_name("ExecutionStageRight");
	execution_stage_right->set_custom_minimum_size(Size2(150, 0));
	execution_stage_right->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	execution_stage_right->add_theme_constant_override("separation", 3);
	execution_stage_columns->add_child(execution_stage_right);

	const struct {
		const char *name;
		const char *text;
	} wide_titles[3] = {
		{ "ExecutionStageLeftTitle", "执行" },
		{ "ExecutionStageCenterTitle", "画面" },
		{ "ExecutionStageRightTitle", "轨道" },
	};
	VBoxContainer *wide_boxes[3] = { execution_stage_left, execution_stage_center, execution_stage_right };
	for (int i = 0; i < 3; i++) {
		Label *title = memnew(Label);
		title->set_name(wide_titles[i].name);
		title->set_text(String::utf8(wide_titles[i].text));
		title->add_theme_font_size_override("font_size", 9);
		title->add_theme_color_override("font_color", kAgentMuted);
		wide_boxes[i]->add_child(title);
	}

	HBoxContainer *wide_focus_row = memnew(HBoxContainer);
	wide_focus_row->set_name("ExecutionStageFocusRow");
	wide_focus_row->add_theme_constant_override("separation", 5);
	execution_stage_left->add_child(wide_focus_row);
	execution_stage_focus = memnew(Button);
	execution_stage_focus->set_name("ExecutionStageFocus");
	execution_stage_focus->set_text(String::utf8("选中改动"));
	execution_stage_focus->set_flat(true);
	execution_stage_focus->set_focus_mode(Control::FOCUS_ALL);
	execution_stage_focus->add_theme_font_size_override("font_size", 9);
	execution_stage_focus->set_tooltip_text(String::utf8("在场景树中选中这次写操作涉及的节点；不改场景、不撤销"));
	execution_stage_focus->connect("pressed", callable_mp(this, &AgentDock::_on_theater_focus_pressed));
	wide_focus_row->add_child(execution_stage_focus);
	execution_stage_focus_view = memnew(Button);
	execution_stage_focus_view->set_name("ExecutionStageFocusView");
	execution_stage_focus_view->set_text(String::utf8("定位改动"));
	execution_stage_focus_view->set_flat(true);
	execution_stage_focus_view->set_focus_mode(Control::FOCUS_ALL);
	execution_stage_focus_view->add_theme_font_size_override("font_size", 9);
	execution_stage_focus_view->set_tooltip_text(String::utf8("在场景树中选中并让 2D/3D 编辑器镜头框住这些节点"));
	execution_stage_focus_view->connect("pressed", callable_mp(this, &AgentDock::_on_theater_focus_view_pressed));
	wide_focus_row->add_child(execution_stage_focus_view);
}

void AgentDock::_update_execution_stage_layout() {
	if (execution_stage == nullptr || execution_stage_body == nullptr ||
			execution_stage_content == nullptr || execution_stage_columns == nullptr ||
			execution_stage_text == nullptr || execution_stage_preview == nullptr ||
			execution_stage_timeline == nullptr || execution_stage_history_row == nullptr ||
			execution_stage_theater == nullptr || execution_stage_team == nullptr) {
		return;
	}
	// Keep the compact one-row stage in a normal right-hand dock; switch to the
	// same three-column order as the floating theater only when the dock has
	// actually been widened. Reparenting the existing controls keeps textures,
	// history selection and test probes stable across the switch.
	const float stage_width = execution_stage->get_size().x;
	const bool wide = stage_width >= 640.0f;
	// Below ~340 px the 148 px preview leaves almost no room for the tool name,
	// target and status. Drop the preview in that band and let the text use the
	// full width; the theater still shows the picture.
	const bool narrow = stage_width > 0.0f && stage_width < 340.0f;
	const bool narrow_changed = narrow != execution_stage_narrow;
	execution_stage_narrow = narrow;
	if (!narrow_changed && wide == execution_stage_wide &&
			(wide ? execution_stage_columns->is_visible() : execution_stage_content->is_visible())) {
		return;
	}
	if (narrow_changed) {
		execution_stage_signature = String();
	}
	execution_stage_wide = wide;
	if (wide) {
		execution_stage_content->set_visible(false);
		execution_stage_columns->set_visible(true);
		execution_stage_body->move_child(execution_stage_columns, 0);
		if (execution_stage_text->get_parent() != execution_stage_left) {
			execution_stage_text->reparent(execution_stage_left);
		}
		if (execution_stage_preview->get_parent() != execution_stage_center) {
			execution_stage_preview->reparent(execution_stage_center);
		}
		if (execution_stage_timeline->get_parent() != execution_stage_center) {
			execution_stage_timeline->reparent(execution_stage_center);
		}
		if (execution_stage_history_row->get_parent() != execution_stage_right) {
			execution_stage_history_row->reparent(execution_stage_right);
		}
		if (execution_stage_theater->get_parent() != execution_stage_right) {
			execution_stage_theater->reparent(execution_stage_right);
		}
		if (execution_stage_team->get_parent() != execution_stage_right) {
			execution_stage_team->reparent(execution_stage_right);
		}
		execution_stage_left->move_child(execution_stage_text, 2);
		execution_stage_center->move_child(execution_stage_preview, 1);
		execution_stage_center->move_child(execution_stage_timeline, 2);
		execution_stage_right->move_child(execution_stage_history_row, 1);
		execution_stage_right->move_child(execution_stage_theater, 2);
		execution_stage_right->move_child(execution_stage_team, 3);
		execution_stage_preview->set_custom_minimum_size(Size2(240, 180));
	} else {
		execution_stage_columns->set_visible(false);
		execution_stage_content->set_visible(true);
		execution_stage_body->move_child(execution_stage_content, 0);
		if (execution_stage_preview->get_parent() != execution_stage_content) {
			execution_stage_preview->reparent(execution_stage_content);
		}
		if (execution_stage_text->get_parent() != execution_stage_content) {
			execution_stage_text->reparent(execution_stage_content);
		}
		execution_stage_content->move_child(execution_stage_preview, 0);
		execution_stage_content->move_child(execution_stage_text, 1);
		if (execution_stage_timeline->get_parent() != execution_stage_body) {
			execution_stage_timeline->reparent(execution_stage_body);
		}
		if (execution_stage_history_row->get_parent() != execution_stage_body) {
			execution_stage_history_row->reparent(execution_stage_body);
		}
		if (execution_stage_theater->get_parent() != execution_stage_body) {
			execution_stage_theater->reparent(execution_stage_body);
		}
		if (execution_stage_team->get_parent() != execution_stage_body) {
			execution_stage_team->reparent(execution_stage_body);
		}
		execution_stage_body->move_child(execution_stage_timeline, 1);
		execution_stage_body->move_child(execution_stage_theater, 2);
		execution_stage_body->move_child(execution_stage_history_row, 3);
		execution_stage_body->move_child(execution_stage_team, 4);
		execution_stage_preview->set_custom_minimum_size(
				narrow ? Size2(96, 56) : Size2(148, 86));
	}
}

void AgentDock::_build_execution_theater() {
	if (execution_theater != nullptr) {
		return;
	}
	execution_theater = memnew(Window);
	execution_theater->set_name("ExecutionTheater");
	execution_theater->set_title(String::utf8("执行剧场"));
	execution_theater->set_size(Size2i(980, 680));
	execution_theater->set_min_size(Size2i(680, 480));
	execution_theater->set_transient(true);
	execution_theater->set_exclusive(false);
	execution_theater->hide();
	add_child(execution_theater);

	PanelContainer *panel = memnew(PanelContainer);
	panel->set_name("ExecutionTheaterPanel");
	panel->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	Ref<StyleBoxFlat> panel_style = _agent_stylebox(kAgentBg, kAgentBorder, 0, 0, 0);
	panel->add_theme_style_override("panel", panel_style);
	execution_theater->add_child(panel);

	MarginContainer *margin = memnew(MarginContainer);
	margin->set_name("ExecutionTheaterMargin");
	margin->add_theme_constant_override("margin_left", 14);
	margin->add_theme_constant_override("margin_right", 14);
	margin->add_theme_constant_override("margin_top", 12);
	margin->add_theme_constant_override("margin_bottom", 12);
	panel->add_child(margin);

	VBoxContainer *box = memnew(VBoxContainer);
	box->set_name("ExecutionTheaterBox");
	box->add_theme_constant_override("separation", 7);
	margin->add_child(box);

	HBoxContainer *head = memnew(HBoxContainer);
	head->set_name("ExecutionTheaterHead");
	head->add_theme_constant_override("separation", 8);
	box->add_child(head);

	theater_kind = memnew(Label);
	theater_kind->set_name("ExecutionTheaterKind");
	theater_kind->set_text(String::utf8("事件舞台"));
	theater_kind->add_theme_font_size_override("font_size", 13);
	theater_kind->add_theme_color_override("font_color", kAgentAccent);
	head->add_child(theater_kind);

	theater_status = memnew(Label);
	theater_status->set_name("ExecutionTheaterStatus");
	theater_status->set_text(String::utf8("待命"));
	theater_status->add_theme_font_size_override("font_size", 11);
	head->add_child(theater_status);

	theater_meta = memnew(Label);
	theater_meta->set_name("ExecutionTheaterMeta");
	theater_meta->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	theater_meta->set_clip_text(true);
	theater_meta->add_theme_font_size_override("font_size", 10);
	theater_meta->add_theme_color_override("font_color", kAgentMuted);
	head->add_child(theater_meta);

	theater_live_badge = memnew(Label);
	theater_live_badge->set_name("ExecutionTheaterLiveBadge");
	theater_live_badge->set_text(String::utf8("LIVE 8fps"));
	theater_live_badge->add_theme_font_size_override("font_size", 9);
	theater_live_badge->add_theme_color_override("font_color", kAgentGreen);
	theater_live_badge->set_tooltip_text(String::utf8("执行剧场打开时按约 8fps 抓取当前编辑器视口；不写盘、不调工具"));
	head->add_child(theater_live_badge);

	theater_live_toggle = memnew(Button);
	theater_live_toggle->set_name("ExecutionTheaterLiveToggle");
	theater_live_toggle->set_text(String::utf8("暂停实时"));
	theater_live_toggle->set_flat(true);
	theater_live_toggle->set_focus_mode(Control::FOCUS_ALL);
	theater_live_toggle->add_theme_font_size_override("font_size", 9);
	theater_live_toggle->set_tooltip_text(String::utf8("暂停/恢复实时画面；历史回放和审批冻结时自动暂停"));
	theater_live_toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_theater_live));
	head->add_child(theater_live_toggle);

	theater_compare = memnew(Button);
	theater_compare->set_name("ExecutionTheaterCompare");
	theater_compare->set_text(String::utf8("看改前"));
	theater_compare->set_flat(true);
	theater_compare->set_focus_mode(Control::FOCUS_ALL);
	theater_compare->set_tooltip_text(String::utf8("在改前 / 改后之间切换；只换纹理，不调用工具"));
	theater_compare->connect("pressed", callable_mp(this, &AgentDock::_toggle_execution_compare));
	head->add_child(theater_compare);

	theater_export = memnew(Button);
	theater_export->set_name("ExecutionTheaterExport");
	theater_export->set_text(String::utf8("证据包"));
	theater_export->set_flat(true);
	theater_export->set_focus_mode(Control::FOCUS_ALL);
	theater_export->set_tooltip_text(String::utf8("只读导出当前改前/改后与证据 JSON"));
	theater_export->connect("pressed", callable_mp(this, &AgentDock::_on_execution_export_pressed));
	head->add_child(theater_export);

	theater_tool = memnew(Label);
	theater_tool->set_name("ExecutionTheaterTool");
	theater_tool->set_text(String::utf8("还没有工具调用"));
	theater_tool->add_theme_font_size_override("font_size", 18);
	theater_tool->add_theme_color_override("font_color", kAgentText);
	theater_tool->set_clip_text(true);
	box->add_child(theater_tool);

	theater_detail = memnew(Label);
	theater_detail->set_name("ExecutionTheaterDetail");
	theater_detail->set_text(String::utf8("目标节点、资源或脚本会显示在这里。"));
	theater_detail->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	theater_detail->add_theme_font_size_override("font_size", 10);
	theater_detail->add_theme_color_override("font_color", kAgentMuted);
	box->add_child(theater_detail);

	theater_effects = memnew(HBoxContainer);
	theater_effects->set_name("ExecutionTheaterEffects");
	theater_effects->add_theme_constant_override("separation", 4);
	box->add_child(theater_effects);

	HBoxContainer *theater_history_row = memnew(HBoxContainer);
	theater_history_row->set_name("ExecutionTheaterHistoryRow");
	theater_history_row->add_theme_constant_override("separation", 6);
	box->add_child(theater_history_row);

	Label *theater_history_label = memnew(Label);
	theater_history_label->set_name("ExecutionTheaterHistoryLabel");
	theater_history_label->set_text(String::utf8("历史回放"));
	theater_history_label->add_theme_font_size_override("font_size", 10);
	theater_history_label->add_theme_color_override("font_color", kAgentMuted);
	theater_history_row->add_child(theater_history_label);

	theater_history = memnew(OptionButton);
	theater_history->set_name("ExecutionTheaterHistory");
	theater_history->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	theater_history->set_clip_text(true);
	theater_history->add_theme_font_size_override("font_size", 10);
	theater_history->set_tooltip_text(String::utf8("只读回放：切换历史调用的大画面，不执行、不撤销"));
	theater_history->set_visible(false);
	theater_history->connect("item_selected", callable_mp(this, &AgentDock::_on_execution_history_selected));
	theater_history_row->add_child(theater_history);

	theater_preview = memnew(TextureRect);
	theater_preview->set_name("ExecutionTheaterPreview");
	theater_preview->set_custom_minimum_size(Size2(0, 350));
	theater_preview->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	theater_preview->set_expand_mode(TextureRect::EXPAND_IGNORE_SIZE);
	theater_preview->set_stretch_mode(TextureRect::STRETCH_KEEP_ASPECT_COVERED);
	theater_preview->set_clip_contents(true);
	theater_preview->set_visible(false);
	theater_overlay = memnew(AgentExecutionOverlay);
	theater_overlay->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	theater_overlay->set_select_callable(callable_mp(this, &AgentDock::_on_theater_node_box_selected));
	theater_overlay->set_focus_callable(callable_mp(this, &AgentDock::_on_theater_node_box_focused));
	theater_preview->add_child(theater_overlay);
	theater_preview->connect("resized", callable_mp(theater_overlay, &AgentExecutionOverlay::relayout));
	box->add_child(theater_preview);

	theater_evidence = memnew(Label);
	theater_evidence->set_name("ExecutionTheaterEvidence");
	theater_evidence->set_text(String());
	theater_evidence->add_theme_font_size_override("font_size", 10);
	theater_evidence->add_theme_color_override("font_color", kAgentMuted);
	theater_evidence->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	box->add_child(theater_evidence);

	theater_timeline = memnew(Label);
	theater_timeline->set_name("ExecutionTheaterTimeline");
	theater_timeline->set_text(String());
	theater_timeline->add_theme_font_size_override("font_size", 10);
	theater_timeline->add_theme_color_override("font_color", kAgentMuted);
	theater_timeline->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	box->add_child(theater_timeline);

	theater_team = memnew(Label);
	theater_team->set_name("ExecutionTheaterTeam");
	theater_team->set_text(String());
	theater_team->add_theme_font_size_override("font_size", 10);
	theater_team->add_theme_color_override("font_color", kAgentMuted);
	theater_team->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	box->add_child(theater_team);

	theater_hint = memnew(Label);
	theater_hint->set_name("ExecutionTheaterHint");
	theater_hint->set_text(String::utf8("只读画面：这里不会执行工具，也不会抢编辑器输入。"));
	theater_hint->add_theme_font_size_override("font_size", 10);
	theater_hint->add_theme_color_override("font_color", Color(0.55f, 0.72f, 0.95f));
	theater_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	box->add_child(theater_hint);

	// Wide three-column theater: left = what changed, center = live/static
	// preview, right = timeline/team. The header and hint stay full-width so the
	// existing node names and action rows remain stable for probes.
	HBoxContainer *columns = memnew(HBoxContainer);
	columns->set_name("ExecutionTheaterColumns");
	columns->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	columns->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	columns->add_theme_constant_override("separation", 12);
	box->add_child(columns);
	box->move_child(columns, 1);

	VBoxContainer *left = memnew(VBoxContainer);
	left->set_name("ExecutionTheaterLeft");
	left->set_custom_minimum_size(Size2(300, 0));
	left->set_h_size_flags(Control::SIZE_FILL);
	left->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	left->add_theme_constant_override("separation", 6);
	columns->add_child(left);

	VBoxContainer *center = memnew(VBoxContainer);
	center->set_name("ExecutionTheaterCenter");
	center->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	center->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	center->add_theme_constant_override("separation", 6);
	columns->add_child(center);

	VBoxContainer *right = memnew(VBoxContainer);
	right->set_name("ExecutionTheaterRight");
	right->set_custom_minimum_size(Size2(270, 0));
	right->set_h_size_flags(Control::SIZE_FILL);
	right->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	right->add_theme_constant_override("separation", 6);
	columns->add_child(right);

	const struct {
		const char *name;
		const char *text;
	} column_titles[3] = {
		{ "ExecutionTheaterLeftTitle", "执行" },
		{ "ExecutionTheaterCenterTitle", "画面" },
		{ "ExecutionTheaterRightTitle", "轨道" },
	};
	VBoxContainer *column_boxes[3] = { left, center, right };
	for (int i = 0; i < 3; i++) {
		Label *column_title = memnew(Label);
		column_title->set_name(column_titles[i].name);
		column_title->set_text(String::utf8(column_titles[i].text));
		column_title->add_theme_font_size_override("font_size", 10);
		column_title->add_theme_color_override("font_color", kAgentMuted);
		column_boxes[i]->add_child(column_title);
	}

	theater_tool->reparent(left);
	theater_detail->reparent(left);

	HBoxContainer *focus_row = memnew(HBoxContainer);
	focus_row->set_name("ExecutionTheaterFocusRow");
	focus_row->add_theme_constant_override("separation", 6);
	left->add_child(focus_row);
	theater_focus = memnew(Button);
	theater_focus->set_name("ExecutionTheaterFocus");
	theater_focus->set_text(String::utf8("选中改动"));
	theater_focus->set_flat(true);
	theater_focus->set_focus_mode(Control::FOCUS_ALL);
	theater_focus->add_theme_font_size_override("font_size", 9);
	theater_focus->add_theme_color_override("font_color", kAgentAccent);
	theater_focus->add_theme_color_override("font_hover_color", kAgentText);
	theater_focus->set_tooltip_text(String::utf8("在场景树中选中这次写操作涉及的节点；不改场景、不撤销"));
	theater_focus->connect("pressed", callable_mp(this, &AgentDock::_on_theater_focus_pressed));
	focus_row->add_child(theater_focus);
	theater_focus_view = memnew(Button);
	theater_focus_view->set_name("ExecutionTheaterFocusView");
	theater_focus_view->set_text(String::utf8("定位改动"));
	theater_focus_view->set_flat(true);
	theater_focus_view->set_focus_mode(Control::FOCUS_ALL);
	theater_focus_view->add_theme_font_size_override("font_size", 9);
	theater_focus_view->add_theme_color_override("font_color", kAgentAccent);
	theater_focus_view->add_theme_color_override("font_hover_color", kAgentText);
	theater_focus_view->set_tooltip_text(String::utf8("在场景树中选中并让 2D/3D 编辑器镜头框住这些节点；不改场景、不撤销"));
	theater_focus_view->connect("pressed", callable_mp(this, &AgentDock::_on_theater_focus_view_pressed));
	focus_row->add_child(theater_focus_view);

	theater_effects->reparent(left);
	theater_history_row->reparent(left);
	theater_evidence->reparent(left);

	theater_preview->reparent(center);
	theater_preview->set_custom_minimum_size(Size2(0, 420));
	theater_preview->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	theater_preview->set_v_size_flags(Control::SIZE_EXPAND_FILL);

	theater_timeline->reparent(right);
	theater_team->reparent(right);
}

void AgentDock::_toggle_execution_stage() {
	execution_stage_expanded = !execution_stage_expanded;
	if (execution_stage_body != nullptr) {
		execution_stage_body->set_visible(execution_stage_expanded);
	}
	if (execution_stage_toggle != nullptr) {
		execution_stage_toggle->set_text(execution_stage_expanded ? String::utf8("收起") : String::utf8("展开"));
		execution_stage_toggle->set_tooltip_text(execution_stage_expanded
				? String::utf8("收起执行舞台，只保留一条状态；对话会立即变高")
				: String::utf8("展开执行舞台，查看目标、效果和最新画面"));
	}
	execution_stage_signature = String();
}

void AgentDock::_toggle_execution_compare() {
	if (!bool(execution_stage_model.get("compare_available", false))) {
		return;
	}
	execution_show_before = !execution_show_before;
	const String path = String(execution_stage_model.get(execution_show_before ? "before_path" : "after_path", ""));
	if (execution_stage_preview != nullptr && !path.is_empty()) {
		const Ref<Texture2D> texture = _load_preview_texture_cached(path);
		if (texture.is_valid()) {
			execution_stage_preview->set_texture_normal(texture);
			execution_stage_preview->set_visible(true);
			Dictionary auto_card;
			auto_card["kind"] = "tool";
			auto_card["image_path"] = path;
			auto_card["tool"] = String(execution_stage_model.get("tool", ""));
			auto_card["status"] = "ok";
			auto_card["call_id"] = execution_show_before ? "auto-before" : "auto-after";
			execution_preview_card = auto_card;
			if (execution_stage_hint != nullptr) {
				execution_stage_hint->set_text(String::utf8("点击画面查看大图 · ") +
						(execution_show_before ? String::utf8("改前") : String::utf8("改后")));
				execution_stage_hint->set_tooltip_text(path);
			}
		}
	}
	if (execution_stage_compare != nullptr) {
		execution_stage_compare->set_text(execution_show_before ? String::utf8("看改后") : String::utf8("看改前"));
	}
	if (theater_compare != nullptr) {
		theater_compare->set_text(execution_show_before ? String::utf8("看改后") : String::utf8("看改前"));
	}
	if (execution_theater != nullptr && execution_theater->is_visible()) {
		_render_execution_theater();
	}
	execution_stage_signature = String();
}

void AgentDock::_toggle_execution_theater() {
	if (execution_theater == nullptr) {
		return;
	}
	if (execution_theater->is_visible()) {
		execution_theater->hide();
		return;
	}
	theater_live_next_ms = 0;
	execution_theater->popup_centered(Size2i(1180, 720));
	// Render after the window is visible so the live hint and texture state match
	// the actual theater state on the very first frame.
	_render_execution_theater();
}

bool AgentDock::_theater_live_active() const {
	if (!theater_live || execution_theater == nullptr || !execution_theater->is_visible()) {
		return false;
	}
	if (!bool(execution_stage_model.get("visible", false))) {
		return false;
	}
	if (!execution_history_call_id.is_empty()) {
		return false;
	}
	// “看改前” is a frozen comparison frame; live viewport would silently
	// replace the before image and make the button look broken.
	if (execution_show_before && bool(execution_stage_model.get("compare_available", false))) {
		return false;
	}
	return !bool(execution_stage_model.get("frozen", false));
}

void AgentDock::_update_theater_live_controls() {
	if (theater_live_badge == nullptr || theater_live_toggle == nullptr) {
		return;
	}
	const bool frozen = bool(execution_stage_model.get("frozen", false));
	const bool history = !execution_history_call_id.is_empty();
	const bool before = execution_show_before && bool(execution_stage_model.get("compare_available", false));
	if (history) {
		theater_live_badge->set_text(String::utf8("历史"));
		theater_live_badge->add_theme_color_override("font_color", Color(1.0f, 0.78f, 0.35f));
	} else if (frozen) {
		theater_live_badge->set_text(String::utf8("冻结"));
		theater_live_badge->add_theme_color_override("font_color", Color(1.0f, 0.78f, 0.35f));
	} else if (before) {
		theater_live_badge->set_text(String::utf8("改前"));
		theater_live_badge->add_theme_color_override("font_color", Color(1.0f, 0.78f, 0.35f));
	} else if (theater_live) {
		theater_live_badge->set_text(String::utf8("LIVE 8fps"));
		theater_live_badge->add_theme_color_override("font_color", kAgentGreen);
	} else {
		theater_live_badge->set_text(String::utf8("已暂停"));
		theater_live_badge->add_theme_color_override("font_color", kAgentMuted);
	}
	theater_live_toggle->set_text(theater_live ? String::utf8("暂停实时") : String::utf8("恢复实时"));
	theater_live_toggle->set_disabled(history || frozen || before);
	theater_live_toggle->set_tooltip_text(history
			? String::utf8("历史回放是只读静态画面；切回“最新画面”后恢复实时")
			: frozen
					? String::utf8("审批冻结期间停在改前帧；批准后恢复实时")
					: before
							? String::utf8("改前对比是静态帧；点“看改后”恢复实时")
							: String::utf8("暂停/恢复实时画面；不写盘、不调工具"));
}

void AgentDock::_toggle_theater_live() {
	theater_live = !theater_live;
	theater_live_next_ms = 0;
	_update_theater_live_controls();
	if (execution_theater != nullptr && execution_theater->is_visible()) {
		// Re-render on both pause and resume so the hint switches between
		// "实时画面" and "只读画面" without waiting for the next stage update.
		_render_execution_theater();
	}
}

void AgentDock::_update_theater_overlay(const Ref<Image> &p_image) {
	if (theater_overlay == nullptr) {
		return;
	}
	if (p_image.is_null()) {
		theater_overlay->clear_boxes();
		return;
	}
	const Array paths = execution_stage_model.get("node_paths", Array());
	if (paths.is_empty()) {
		theater_overlay->clear_boxes();
		return;
	}
	const Array boxes = PreviewService::project_editor_nodes(paths);
	theater_overlay->set_boxes(boxes, p_image->get_size());
}

void AgentDock::_tick_theater_live(uint64_t p_now_ms) {
	if (!_theater_live_active() || theater_preview == nullptr) {
		return;
	}
	if (theater_live_next_ms != 0 && p_now_ms < theater_live_next_ms) {
		return;
	}
	String reason;
	Ref<Image> image = PreviewService::capture_editor_image(480, &reason);
	if (image.is_valid()) {
		if (theater_live_texture.is_null() ||
				theater_live_texture->get_width() != image->get_width() ||
				theater_live_texture->get_height() != image->get_height()) {
			theater_live_texture = ImageTexture::create_from_image(image);
		} else {
			theater_live_texture->update(image);
		}
		theater_preview->set_texture(theater_live_texture);
		theater_preview->set_visible(true);
		_update_theater_overlay(image);
		if (theater_live_badge != nullptr) {
			theater_live_badge->set_text(String::utf8("LIVE 8fps"));
			theater_live_badge->add_theme_color_override("font_color", kAgentGreen);
		}
		theater_live_next_ms = p_now_ms + 125;
	} else {
		if (theater_overlay != nullptr) {
			theater_overlay->clear_boxes();
		}
		if (theater_live_badge != nullptr) {
			theater_live_badge->set_text(String::utf8("LIVE 等待画面"));
			theater_live_badge->add_theme_color_override("font_color", kAgentMuted);
			theater_live_badge->set_tooltip_text(reason);
		}
		theater_live_next_ms = p_now_ms + 400;
	}
}

void AgentDock::_on_execution_export_pressed() {
	if (execution_host == nullptr) {
		return;
	}
	const Dictionary out = execution_host->export_execution_evidence(execution_host->chat_active_id());
	if (bool(out.get("ok", false))) {
		const String path = String(out.get("path", ""));
		if (execution_stage_hint != nullptr) {
			execution_stage_hint->set_text(String::utf8("证据包已导出：") + path);
			execution_stage_hint->set_tooltip_text(String(out.get("absolute_path", "")));
		}
		if (theater_hint != nullptr) {
			theater_hint->set_text(String::utf8("证据包已导出：") + path);
		}
	} else {
		if (execution_stage_hint != nullptr) {
			execution_stage_hint->set_text(String::utf8("证据包未导出：") + String(out.get("message", "no evidence")));
		}
		if (theater_hint != nullptr) {
			theater_hint->set_text(String::utf8("证据包未导出：") + String(out.get("message", "no evidence")));
		}
	}
}

void AgentDock::_on_execution_preview_pressed() {
	if (!execution_preview_card.is_empty()) {
		_open_card_details(execution_preview_card);
	}
}

void AgentDock::_select_theater_nodes(const Array &p_paths) {
	String reason;
	const int selected = PreviewService::select_editor_nodes(p_paths, &reason);
	if (theater_hint == nullptr) {
		return;
	}
	if (selected > 0) {
		theater_hint->set_text(vformat(String::utf8("已在场景树中选中 %d 个改动节点。"), selected));
		theater_hint->set_tooltip_text(String::utf8("选中只改变编辑器选择，不改场景、不撤销"));
	} else {
		theater_hint->set_text(String::utf8("没有可定位的改动节点：") + reason);
		theater_hint->set_tooltip_text(reason);
	}
}

void AgentDock::_on_theater_focus_pressed() {
	_select_theater_nodes(execution_stage_model.get("node_paths", Array()));
}

void AgentDock::_on_theater_focus_view_pressed() {
	_focus_theater_nodes(execution_stage_model.get("node_paths", Array()));
}

void AgentDock::_focus_theater_nodes(const Array &p_paths) {
	String reason;
	const int selected = PreviewService::focus_editor_nodes(p_paths, &reason);
	if (theater_hint == nullptr) {
		return;
	}
	if (selected > 0) {
		if (reason.is_empty()) {
			theater_hint->set_text(vformat(String::utf8("已选中 %d 个改动节点，并定位到编辑器视图。"), selected));
			theater_hint->set_tooltip_text(String::utf8("选中和镜头移动都不改场景、不撤销"));
		} else {
			theater_hint->set_text(vformat(String::utf8("已选中 %d 个改动节点；未能定位：%s"), selected, reason));
			theater_hint->set_tooltip_text(reason);
		}
	} else {
		theater_hint->set_text(String::utf8("没有可定位的改动节点：") + reason);
		theater_hint->set_tooltip_text(reason);
	}
}

void AgentDock::_on_theater_node_box_selected(const String &p_path) {
	Array paths;
	paths.push_back(p_path);
	_select_theater_nodes(paths);
}

void AgentDock::_on_theater_node_box_focused(const String &p_path) {
	Array paths;
	paths.push_back(p_path);
	_focus_theater_nodes(paths);
}

void AgentDock::_sync_execution_history_controls() {
	if (execution_stage_history == nullptr || theater_history == nullptr) {
		return;
	}
	const Array history = execution_stage_model.get("history", Array());
	const bool frozen = bool(execution_stage_model.get("frozen", false));
	const String history_chat = String(execution_stage_model.get("chat_id", ""));
	if (history_chat != execution_history_chat) {
		execution_history_chat = history_chat;
		execution_history_call_id = String();
		execution_history_latest_call = String();
	}
	String latest_call;
	for (int i = 0; i < history.size(); i++) {
		if (history[i].get_type() == Variant::DICTIONARY) {
			latest_call = String(Dictionary(history[i]).get("call_id", ""));
		}
	}
	if (latest_call != execution_history_latest_call) {
		// New write: follow the latest frame again instead of leaving the user
		// on an older replay while the world has already moved on.
		execution_history_latest_call = latest_call;
		execution_history_call_id = String();
	}
	if (frozen) {
		execution_history_call_id = String();
	}
	bool found = execution_history_call_id.is_empty();
	if (!found) {
		for (int i = 0; i < history.size(); i++) {
			if (history[i].get_type() == Variant::DICTIONARY &&
					String(Dictionary(history[i]).get("call_id", "")) == execution_history_call_id) {
				found = true;
				break;
			}
		}
	}
	if (!found) {
		execution_history_call_id = String();
	}
	String signature = history_chat + "|" + (frozen ? "1" : "0") + String("|") + execution_history_call_id;
	for (int i = 0; i < history.size(); i++) {
		if (history[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary row = history[i];
		signature += "|" + String(row.get("call_id", "")) + ":" + String(row.get("status", "")) + ":" +
				String(row.get("label", ""));
	}
	if (signature == execution_history_signature) {
		return;
	}
	execution_history_signature = signature;

	OptionButton *const options[2] = { execution_stage_history, theater_history };
	for (int o = 0; o < 2; o++) {
		OptionButton *option = options[o];
		if (option == nullptr) {
			continue;
		}
		option->clear();
		option->add_item(String::utf8("最新画面"));
		option->set_item_metadata(0, String());
		int selected = 0;
		for (int i = 0; i < history.size(); i++) {
			if (history[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary row = history[i];
			const String call_id = String(row.get("call_id", ""));
			String label = String(row.get("label", call_id));
			const String status = String(row.get("status", "pending"));
			if (status == "ok") {
				label += String::utf8(" ✓");
			} else if (status == "failed") {
				label += String::utf8(" ✗");
			} else if (status == "missing") {
				label += String::utf8(" –");
			} else {
				label += String::utf8(" ⏳");
			}
			option->add_item(label);
			const int index = option->get_item_count() - 1;
			option->set_item_metadata(index, call_id);
			if (call_id == execution_history_call_id) {
				selected = index;
			}
		}
		option->select(selected);
		option->set_disabled(frozen || history.is_empty());
		option->set_visible(true);
	}
}

void AgentDock::_apply_execution_history_to_model() {
	if (execution_history_call_id.is_empty()) {
		return;
	}
	const Array history = execution_stage_model.get("history", Array());
	Dictionary selected;
	for (int i = 0; i < history.size(); i++) {
		if (history[i].get_type() == Variant::DICTIONARY &&
				String(Dictionary(history[i]).get("call_id", "")) == execution_history_call_id) {
			selected = history[i];
			break;
		}
	}
	if (selected.is_empty()) {
		execution_history_call_id = String();
		return;
	}
	const String before_path = String(selected.get("before_path", ""));
	const String after_path = String(selected.get("after_path", ""));
	execution_stage_model["before_path"] = before_path;
	execution_stage_model["after_path"] = after_path;
	execution_stage_model["compare_available"] = !before_path.is_empty() && !after_path.is_empty();
	execution_stage_model["preview_path"] = !after_path.is_empty() ? after_path : before_path;
	execution_stage_model["preview_label"] = String::utf8("历史回放 · ") + String(selected.get("label", ""));
	execution_stage_model["preview_tool"] = String(selected.get("tool", ""));
	execution_stage_model["undo_seq"] = int64_t(selected.get("undo_seq", 0));
	execution_stage_model["frozen"] = false;

	Array evidence;
	if (!before_path.is_empty()) {
		Dictionary item;
		item["kind"] = "screenshot";
		item["label"] = String::utf8("历史改前");
		item["path"] = before_path;
		evidence.push_back(item);
	}
	if (!after_path.is_empty()) {
		Dictionary item;
		item["kind"] = "screenshot";
		item["label"] = String::utf8("历史改后");
		item["path"] = after_path;
		evidence.push_back(item);
	}
	const int64_t undo_seq = int64_t(selected.get("undo_seq", 0));
	if (undo_seq > 0) {
		Dictionary item;
		item["kind"] = "undo";
		item["label"] = vformat(String::utf8("撤销 #%d"), int(undo_seq));
		item["undo_seq"] = undo_seq;
		evidence.push_back(item);
	}
	execution_stage_model["evidence"] = evidence;
	if (before_path.is_empty() && after_path.is_empty()) {
		execution_stage_model["preview_missing"] = String::utf8("这次调用没有捕获到可用画面；记录仍然保留。");
	}
}

void AgentDock::_on_execution_history_selected(int p_index) {
	String call_id;
	if (execution_stage_history != nullptr && p_index >= 0 && p_index < execution_stage_history->get_item_count()) {
		call_id = String(execution_stage_history->get_item_metadata(p_index));
	} else if (theater_history != nullptr && p_index >= 0 && p_index < theater_history->get_item_count()) {
		call_id = String(theater_history->get_item_metadata(p_index));
	}
	execution_history_call_id = call_id;
	execution_show_before = false;
	execution_stage_signature = String();
	if (execution_host != nullptr) {
		_render_execution_stage(execution_host, execution_last_state, execution_last_cards);
	}
}

static String _execution_ms_text(int p_ms) {
	if (p_ms >= 1000) {
		return String::num(double(p_ms) / 1000.0, 1) + "s";
	}
	return itos(p_ms) + "ms";
}

void AgentDock::_render_execution_stage(AgentHost *p_host, const Dictionary &p_state, const Array &p_cards) {
	if (execution_stage == nullptr || p_host == nullptr) {
		return;
	}
	execution_last_state = p_state;
	execution_last_cards = p_cards;
	const Dictionary snapshot = p_host->get_snapshot();
	const Dictionary task = snapshot.get("task", Dictionary());
	const Dictionary roster = p_host->llm_team_roster(p_host->chat_active_id());
	const Array queue = roster.get("queue", Array());
	const Array subagents = p_host->llm_subagents(p_host->chat_active_id());
	const Dictionary execution = snapshot.get("execution", Dictionary());
	execution_stage_model = ExecutionPresentation::build(p_state, task, p_cards, subagents, queue, execution);
	_sync_execution_history_controls();
	_apply_execution_history_to_model();

	String preview_path = String(execution_stage_model.get("preview_path", ""));
	const String before_path = String(execution_stage_model.get("before_path", ""));
	const String after_path = String(execution_stage_model.get("after_path", ""));
	const bool can_compare = bool(execution_stage_model.get("compare_available", false));
	if (can_compare && execution_show_before && !before_path.is_empty()) {
		preview_path = before_path;
	}
	const String preview_stamp = preview_path.is_empty() ? String()
			: preview_path + "|" + itos(FileAccess::get_modified_time(preview_path)) +
					"|" + itos(FileAccess::get_size(preview_path));
	const String signature = JSON::stringify(execution_stage_model) + "|" +
			(execution_stage_expanded ? "1" : "0") + "|" + (execution_show_before ? "1" : "0") + "|" +
			execution_history_call_id + "|" + preview_stamp;
	if (signature == execution_stage_signature) {
		return;
	}
	execution_stage_signature = signature;
	const bool stage_visible = bool(execution_stage_model.get("visible", false));
	execution_stage->set_visible(stage_visible);
	if (!stage_visible) {
		execution_preview_card = Dictionary();
		execution_show_before = false;
		if (execution_stage_compare != nullptr) {
			execution_stage_compare->set_visible(false);
		}
		if (execution_stage_export != nullptr) {
			execution_stage_export->set_visible(false);
		}
		return;
	}
	execution_stage_body->set_visible(execution_stage_expanded);
	_update_execution_stage_layout();
	execution_stage_toggle->set_text(execution_stage_expanded ? String::utf8("收起") : String::utf8("展开"));
	execution_host = p_host;
	if (execution_stage_export != nullptr) {
		execution_stage_export->set_visible(!before_path.is_empty() || !after_path.is_empty());
	}

	const String status_kind = String(execution_stage_model.get("status", "idle"));
	execution_stage_status->set_text(String(execution_stage_model.get("status_label", String::utf8("待命"))));
	Color status_color = kAgentMuted;
	if (status_kind == "running") {
		status_color = kAgentAccent;
	} else if (status_kind == "waiting") {
		status_color = Color(1.0f, 0.78f, 0.35f);
	} else if (status_kind == "done") {
		status_color = kAgentGreen;
	} else if (status_kind == "failed") {
		status_color = kAgentRed;
	}
	execution_stage_status->add_theme_color_override("font_color", status_color);
	execution_stage_kind->set_text(String(execution_stage_model.get("stage_label", String::utf8("事件舞台"))));

	const int step = int(execution_stage_model.get("step", 0));
	const int max_steps = int(execution_stage_model.get("max_steps", 0));
	String meta = max_steps > 0 ? vformat(String::utf8("%d/%d 步"), step, max_steps)
			: vformat(String::utf8("%d 步"), step);
	const int elapsed_ms = int(execution_stage_model.get("elapsed_ms", 0));
	if (elapsed_ms > 0) {
		meta += String::utf8(" · ") + _execution_ms_text(elapsed_ms);
	}
	const String role = String(execution_stage_model.get("role", ""));
	if (!role.is_empty()) {
		meta += String::utf8(" · ") + _role_label(role);
	}
	const Dictionary team = execution_stage_model.get("team", Dictionary());
	const int members = int(team.get("members", 0));
	if (members > 0) {
		meta += vformat(String::utf8(" · 团队 %d 人"), members);
	}
	const int read_calls = int(execution_stage_model.get("read_tool_calls", 0));
	const int write_calls = int(execution_stage_model.get("write_ok_calls", 0));
	if (write_calls > 0) {
		meta += vformat(String::utf8(" · 写入 %d 次"), write_calls);
	} else if (read_calls > 0) {
		meta += vformat(String::utf8(" · 读取 %d 次 · 未写入"), read_calls);
	}
	execution_stage_meta->set_text(meta);

	const String tool = String(execution_stage_model.get("tool", ""));
	execution_stage_tool->set_text(tool.is_empty() ? String::utf8("还没有工具调用") : tool);
	execution_stage_tool->set_tooltip_text(tool);

	Array nodes = execution_stage_model.get("nodes", Array());
	String target = String(execution_stage_model.get("target", ""));
	String detail;
	if (!target.is_empty()) {
		detail = target;
	}
	for (int i = 0; i < nodes.size() && i < 3; i++) {
		if (!detail.is_empty()) {
			detail += String::utf8(" · ");
		}
		detail += String(nodes[i]);
	}
	if (detail.is_empty()) {
		detail = String::utf8("等待场景、资源或脚本目标。");
	}
	const String stop_summary = String(execution_stage_model.get("stop_summary", ""));
	if (!stop_summary.is_empty()) {
		detail = stop_summary + String::utf8(" ") + detail;
	}
	const String approval_summary = String(execution_stage_model.get("approval_summary", ""));
	if (!approval_summary.is_empty()) {
		detail = approval_summary + String::utf8(" · ") + detail;
	}
	execution_stage_detail->set_text(detail);
	execution_stage_detail->set_tooltip_text(detail);

	Array effects = execution_stage_model.get("effects", Array());
	_fill_effect_pills(execution_stage_effects, effects, "ExecutionEffect");

	const String preview_missing = String(execution_stage_model.get("preview_missing", ""));
	const Array evidence = execution_stage_model.get("evidence", Array());
	String evidence_text;
	for (int i = 0; i < evidence.size(); i++) {
		if (evidence[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = evidence[i];
		if (!evidence_text.is_empty()) {
			evidence_text += String::utf8(" · ");
		}
		evidence_text += String(item.get("label", ""));
	}
	if (!evidence_text.is_empty()) {
		execution_stage_evidence->set_text(String::utf8("证据：") + evidence_text);
		execution_stage_evidence->set_tooltip_text(evidence_text);
		execution_stage_evidence->set_visible(true);
	} else {
		execution_stage_evidence->set_visible(false);
	}

	execution_preview_card = Dictionary();
	Ref<Texture2D> preview_texture;
	if (!preview_path.is_empty()) {
		preview_texture = _load_preview_texture_cached(preview_path);
		for (int i = p_cards.size() - 1; i >= 0; i--) {
			if (p_cards[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary card = p_cards[i];
			if (String(card.get("image_path", "")) == preview_path) {
				execution_preview_card = card;
				break;
			}
		}
	}
	execution_stage_compare->set_visible(can_compare);
	if (can_compare) {
		execution_stage_compare->set_text(execution_show_before ? String::utf8("看改后") : String::utf8("看改前"));
	}
	if (preview_texture.is_valid()) {
		if (execution_preview_card.is_empty()) {
			Dictionary auto_card;
			auto_card["kind"] = "tool";
			auto_card["image_path"] = preview_path;
			auto_card["tool"] = String(execution_stage_model.get("tool", ""));
			auto_card["status"] = "ok";
			auto_card["call_id"] = "preview";
			execution_preview_card = auto_card;
		}
		const String preview_label = execution_show_before && can_compare
				? String::utf8("改前") : String(execution_stage_model.get("preview_label", String::utf8("最新证据")));
		execution_stage_preview->set_texture_normal(preview_texture);
		execution_stage_preview->set_visible(true);
		if (execution_stage_overlay != nullptr) {
			const Array node_paths = execution_stage_model.get("node_paths", Array());
			const String preview_tool = String(execution_stage_model.get("preview_tool", ""));
			const bool preview_is_editor_view = preview_tool == "editor.view";
			const bool overlay_live = !execution_show_before && execution_history_call_id.is_empty() &&
					!bool(execution_stage_model.get("frozen", false)) &&
					(preview_is_editor_view || (!after_path.is_empty() && preview_path == after_path));
			if (overlay_live && !node_paths.is_empty()) {
				const Array boxes = PreviewService::project_editor_nodes(node_paths);
				execution_stage_overlay->set_boxes(boxes, preview_texture->get_size());
			} else {
				execution_stage_overlay->clear_boxes();
			}
		}
		if (execution_stage_narrow) {
			execution_stage_hint->set_text(String::utf8("窄栏画面较小；点“打开执行剧场”看大图。"));
			execution_stage_hint->set_tooltip_text(preview_path);
		} else {
			execution_stage_hint->set_text(String::utf8("点击画面查看大图 · ") + preview_label +
					(can_compare ? String::utf8(" · 可对比改前/改后") : String()));
			execution_stage_hint->set_tooltip_text(preview_path);
		}
	} else {
		execution_stage_preview->set_visible(false);
		String hint = preview_missing.is_empty()
				? String::utf8("图片文件暂时不可读，但执行记录仍在下方。")
				: preview_missing;
		if (read_calls > 0 && write_calls == 0) {
			hint += vformat(String::utf8(" 本轮已读 %d 次，还没有写入。"), read_calls);
		}
		execution_stage_hint->set_text(hint);
		execution_stage_hint->set_tooltip_text(String());
	}

	const Array timeline = execution_stage_model.get("timeline", Array());
	String timeline_text;
	for (int i = 0; i < timeline.size(); i++) {
		if (timeline[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary row = timeline[i];
		const String row_status = String(row.get("status", "info"));
		const String mark = row_status == "ok" || row_status == "done" ? String::utf8("✓")
				: row_status == "failed" ? String::utf8("✗")
				: row_status == "pending" ? String::utf8("⏳")
				: row_status == "running" ? String::utf8("…")
				: String::utf8("·");
		if (!timeline_text.is_empty()) {
			timeline_text += String::utf8("  ");
		}
		timeline_text += String(row.get("tool", "?")) + String::utf8(" ") + mark;
		const int row_ms = int(row.get("ms", 0));
		if (row_ms > 0) {
			timeline_text += String::utf8(" ") + _execution_ms_text(row_ms);
		}
	}
	execution_stage_timeline->set_text(timeline_text.is_empty()
			? String::utf8("最近调用：—")
			: String::utf8("最近调用：") + timeline_text);
	execution_stage_timeline->set_tooltip_text(timeline_text);

	const Array lanes = execution_stage_model.get("lanes", Array());
	String team_text = _execution_lanes_text(lanes);
	execution_stage_team->set_visible(lanes.size() > 1 && !team_text.is_empty());
	execution_stage_team->set_text(team_text.is_empty() ? String() : String::utf8("团队泳道：\n") + team_text);
	execution_stage_team->set_tooltip_text(team_text);
	if (execution_theater != nullptr && execution_theater->is_visible()) {
		_render_execution_theater();
	}
}

String AgentDock::_execution_lanes_text(const Array &p_lanes) const {
	String team_text;
	for (int i = 0; i < p_lanes.size(); i++) {
		if (p_lanes[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary lane = p_lanes[i];
		const String role = String(lane.get("role", ""));
		const String label = String(lane.get("id", "")) == "root" ? String::utf8("主代理") : _role_label(role);
		const String status = String(lane.get("status", ""));
		const String mark = status == "running" ? String::utf8("●")
				: status == "done" ? String::utf8("✓")
				: status == "failed" || status == "timeout" ? String::utf8("✗")
				: status == "queued" ? String::utf8("⏳")
				: status == "paused" ? String::utf8("‖")
				: String::utf8("·");
		if (!team_text.is_empty()) {
			team_text += String::utf8("\n");
		}
		team_text += String::utf8("  ") + mark + String::utf8(" ") + label;
		const int steps = int(lane.get("steps", 0));
		const int max_steps = int(lane.get("max_steps", 0));
		if (max_steps > 0) {
			team_text += vformat(String::utf8(" %d/%d 步"), steps, max_steps);
		}
		const String lane_tool = String(lane.get("tool", ""));
		if (!lane_tool.is_empty()) {
			team_text += String::utf8(" · ") + lane_tool;
		}
		const String task = String(lane.get("task", ""));
		if (!task.is_empty()) {
			team_text += String::utf8(" · ") + task;
		}
		if (bool(lane.get("waiting_approval", false))) {
			team_text += String::utf8(" · 等待批准");
		}
	}
	return team_text;
}

void AgentDock::_render_execution_theater() {
	if (execution_theater == nullptr) {
		return;
	}
	const bool stage_visible = bool(execution_stage_model.get("visible", false));
	execution_theater->set_title(String::utf8("执行剧场 · ") +
			String(execution_stage_model.get("stage_label", String::utf8("事件舞台"))));
	if (!stage_visible) {
		theater_preview->set_visible(false);
		theater_preview->set_texture(Ref<Texture2D>());
		theater_kind->set_text(String::utf8("执行剧场"));
		theater_status->set_text(String::utf8("待命"));
		theater_meta->set_text(String::utf8("当前会话还没有可展示的执行步骤。"));
		theater_tool->set_text(String::utf8("还没有工具调用"));
		theater_detail->set_text(String::utf8("让 Agent 读场景、改节点或跑运行时，画面和证据会出现在这里。"));
		_fill_effect_pills(theater_effects, Array(), "TheaterEffect");
		theater_evidence->set_text(String());
		theater_timeline->set_text(String());
		theater_team->set_text(String());
		theater_compare->set_visible(false);
		theater_export->set_visible(false);
		if (theater_focus != nullptr) {
			theater_focus->set_visible(false);
			theater_focus->set_disabled(true);
		}
		if (theater_focus_view != nullptr) {
			theater_focus_view->set_visible(false);
			theater_focus_view->set_disabled(true);
		}
		theater_hint->set_text(String::utf8("只读画面：这里不会执行工具，也不会抢编辑器输入。"));
		if (theater_live_badge != nullptr) {
			theater_live_badge->set_text(String::utf8("待命"));
			theater_live_badge->add_theme_color_override("font_color", kAgentMuted);
		}
		return;
	}

	theater_kind->set_text(String(execution_stage_model.get("stage_label", String::utf8("事件舞台"))));
	theater_status->set_text(String(execution_stage_model.get("status_label", String::utf8("待命"))));
	Color status_color = kAgentMuted;
	const String status_kind = String(execution_stage_model.get("status", "idle"));
	if (status_kind == "running") {
		status_color = kAgentAccent;
	} else if (status_kind == "waiting") {
		status_color = Color(1.0f, 0.78f, 0.35f);
	} else if (status_kind == "done") {
		status_color = kAgentGreen;
	} else if (status_kind == "failed") {
		status_color = kAgentRed;
	}
	theater_status->add_theme_color_override("font_color", status_color);

	const int step = int(execution_stage_model.get("step", 0));
	const int max_steps = int(execution_stage_model.get("max_steps", 0));
	String meta = max_steps > 0 ? vformat(String::utf8("%d/%d 步"), step, max_steps)
			: vformat(String::utf8("%d 步"), step);
	const int elapsed_ms = int(execution_stage_model.get("elapsed_ms", 0));
	if (elapsed_ms > 0) {
		meta += String::utf8(" · ") + _execution_ms_text(elapsed_ms);
	}
	const String role = String(execution_stage_model.get("role", ""));
	if (!role.is_empty()) {
		meta += String::utf8(" · ") + _role_label(role);
	}
	const Dictionary team = execution_stage_model.get("team", Dictionary());
	const int members = int(team.get("members", 0));
	if (members > 0) {
		meta += vformat(String::utf8(" · 团队 %d 人"), members);
	}
	theater_meta->set_text(meta);

	const String tool = String(execution_stage_model.get("tool", ""));
	theater_tool->set_text(tool.is_empty() ? String::utf8("还没有工具调用") : tool);
	String detail = String(execution_stage_model.get("target", ""));
	const Array nodes = execution_stage_model.get("nodes", Array());
	for (int i = 0; i < nodes.size() && i < 6; i++) {
		if (!detail.is_empty()) {
			detail += String::utf8(" · ");
		}
		detail += String(nodes[i]);
	}
	const String approval_summary = String(execution_stage_model.get("approval_summary", ""));
	if (!approval_summary.is_empty()) {
		detail = approval_summary + String::utf8(" · ") + detail;
	}
	if (detail.is_empty()) {
		detail = String::utf8("等待场景、资源或脚本目标。");
	}
	theater_detail->set_text(detail);

	_fill_effect_pills(theater_effects, execution_stage_model.get("effects", Array()), "TheaterEffect");

	const Array evidence = execution_stage_model.get("evidence", Array());
	String evidence_text;
	for (int i = 0; i < evidence.size(); i++) {
		if (evidence[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		if (!evidence_text.is_empty()) {
			evidence_text += String::utf8(" · ");
		}
		evidence_text += String(Dictionary(evidence[i]).get("label", ""));
	}
	const String preview_missing = String(execution_stage_model.get("preview_missing", ""));
	theater_evidence->set_text(evidence_text.is_empty()
			? preview_missing
			: String::utf8("证据：") + evidence_text);

	const Array timeline = execution_stage_model.get("timeline", Array());
	String timeline_text;
	for (int i = 0; i < timeline.size(); i++) {
		if (timeline[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary row = timeline[i];
		const String row_status = String(row.get("status", "info"));
		const String mark = row_status == "ok" || row_status == "done" ? String::utf8("✓")
				: row_status == "failed" ? String::utf8("✗")
				: row_status == "pending" ? String::utf8("⏳")
				: row_status == "running" ? String::utf8("…")
				: String::utf8("·");
		if (!timeline_text.is_empty()) {
			timeline_text += String::utf8("  ");
		}
		timeline_text += String(row.get("tool", "?")) + String::utf8(" ") + mark;
		const int row_ms = int(row.get("ms", 0));
		if (row_ms > 0) {
			timeline_text += String::utf8(" ") + _execution_ms_text(row_ms);
		}
	}
	theater_timeline->set_text(timeline_text.is_empty()
			? String::utf8("最近调用：—")
			: String::utf8("最近调用：") + timeline_text);

	const Array lanes = execution_stage_model.get("lanes", Array());
	const String team_text = _execution_lanes_text(lanes);
	theater_team->set_text(lanes.size() > 1 && !team_text.is_empty()
			? String::utf8("团队泳道：\n") + team_text
			: String());

	const bool can_compare = bool(execution_stage_model.get("compare_available", false));
	theater_compare->set_visible(can_compare);
	theater_compare->set_text(execution_show_before ? String::utf8("看改后") : String::utf8("看改前"));
	const bool has_evidence = !String(execution_stage_model.get("before_path", "")).is_empty() ||
			!String(execution_stage_model.get("after_path", "")).is_empty();
	theater_export->set_visible(has_evidence);
	const Array node_paths = execution_stage_model.get("node_paths", Array());
	if (theater_focus != nullptr) {
		const bool history_mode = !execution_history_call_id.is_empty();
		const bool can_focus = !node_paths.is_empty() && !history_mode;
		theater_focus->set_visible(can_focus);
		theater_focus->set_disabled(!can_focus);
		theater_focus->set_tooltip_text(!can_focus
				? (history_mode ? String::utf8("历史回放只读；切回“最新画面”后可选中改动节点")
								: String::utf8("这次调用没有可定位的节点"))
				: vformat(String::utf8("在场景树中选中这次写操作涉及的 %d 个节点"), node_paths.size()));
		if (theater_focus_view != nullptr) {
			theater_focus_view->set_visible(can_focus);
			theater_focus_view->set_disabled(!can_focus);
			theater_focus_view->set_tooltip_text(!can_focus
					? (history_mode ? String::utf8("历史回放只读；切回“最新画面”后可定位改动节点")
									: String::utf8("这次调用没有可定位的节点"))
					: vformat(String::utf8("选中并让编辑器镜头框住这次写操作涉及的 %d 个节点"), node_paths.size()));
		}
	}

	Ref<Texture2D> texture = execution_stage_preview != nullptr
			? execution_stage_preview->get_texture_normal()
			: Ref<Texture2D>();
	const bool live_active = _theater_live_active();
	if (live_active && theater_live_texture.is_valid()) {
		texture = theater_live_texture;
	}
	theater_preview->set_texture(texture);
	theater_preview->set_visible(texture.is_valid());
	const String preview_label = execution_show_before && can_compare
			? String::utf8("改前") : String(execution_stage_model.get("preview_label", String::utf8("最新证据")));
	theater_hint->set_text(String::utf8(live_active ? "实时画面：" : "只读画面：") + preview_label +
			(can_compare ? String::utf8(" · 可对比改前/改后") : String()) +
			String::utf8("。这里不会执行工具。"));
	if (!live_active && theater_overlay != nullptr) {
		theater_overlay->clear_boxes();
	}
	_update_theater_live_controls();
}

void AgentDock::_render_cards(const Array &p_cards) {
	if (chat_cards == nullptr) {
		return;
	}
	const String signature = JSON::stringify(p_cards);
	if (signature == last_cards_signature) {
		return;
	}
	last_cards_signature = signature;
	if (chat_empty != nullptr) {
		chat_empty->set_visible(p_cards.is_empty());
	}
	if (chat_cards != nullptr) {
		chat_cards->set_visible(!p_cards.is_empty() && !chat_raw_visible);
	}
	if (chat_cards_margin != nullptr) {
		chat_cards_margin->set_visible(!p_cards.is_empty() && !chat_raw_visible);
	}
	while (chat_cards->get_child_count() > 0) {
		Node *child = chat_cards->get_child(0);
		chat_cards->remove_child(child);
		child->queue_free();
	}
	for (int i = 0; i < p_cards.size(); i++) {
		if (p_cards[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary card = p_cards[i];
		const String kind = String(card.get("kind", "message"));
		const String role = String(card.get("role", ""));
		const String status = String(card.get("status", "info"));
		const String card_title = String(card.get("title", ""));
		String content = String(card.get("content", ""));
		const Dictionary args = card.get("args", Dictionary());
		const String call_id = String(card.get("call_id", ""));
		const bool collapsed = bool(card.get("collapsed", false));
		if (kind == "team") {
			PanelContainer *team_panel = memnew(PanelContainer);
			team_panel->set_name("TeamActivity");
			team_panel->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			Ref<StyleBoxFlat> team_style = _agent_stylebox(
					_agent_tinted_surface(kAgentPurple, 0.08f), Color(0.28f, 0.24f, 0.42f), 6, 7, 1);
			team_style->set_border_width(SIDE_LEFT, 3);
			team_panel->add_theme_style_override("panel", team_style);
			team_panel->set_tooltip_text(String::utf8("主代理派出的子代理；运行、排队和最近完成都显示在这里"));
			chat_cards->add_child(team_panel);

			VBoxContainer *team_box = memnew(VBoxContainer);
			team_box->add_theme_constant_override("separation", 2);
			team_panel->add_child(team_box);

			HBoxContainer *team_head = memnew(HBoxContainer);
			team_head->add_theme_constant_override("separation", 6);
			team_box->add_child(team_head);

			Label *team_title = memnew(Label);
			team_title->set_name("TeamActivityTitle");
			team_title->set_text(card_title.is_empty() ? String::utf8("团队活动") : card_title);
			team_title->add_theme_font_size_override("font_size", 11);
			team_title->add_theme_color_override("font_color", kAgentText);
			team_head->add_child(team_title);

			Label *team_summary = memnew(Label);
			team_summary->set_name("TeamActivitySummary");
			team_summary->set_text(String(card.get("summary", "")));
			team_summary->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			team_summary->add_theme_font_size_override("font_size", 9);
			team_summary->add_theme_color_override("font_color",
					status == "failed" ? kAgentRed : status == "running" ? kAgentAmber : kAgentMuted);
			team_head->add_child(team_summary);

			Label *team_marker = memnew(Label);
			team_marker->set_text(status == "failed" ? String::utf8("需处理")
					: status == "running" ? String::utf8("进行中") : String::utf8("已收口"));
			team_marker->add_theme_font_size_override("font_size", 8);
			team_marker->add_theme_color_override("font_color",
					status == "failed" ? kAgentRed : status == "running" ? kAgentAmber : kAgentGreen);
			team_head->add_child(team_marker);

			const Array members = card.get("members", Array());
			const int member_limit = MIN(members.size(), 8);
			for (int m = 0; m < member_limit; m++) {
				if (members[m].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary member = members[m];
				const String member_status = String(member.get("status", ""));
				const String team_key = String(member.get("key", "team:row:" + itos(m)));
				const bool team_expanded = expanded_cards.has(team_key) && bool(expanded_cards[team_key]);
				const int steps = int(member.get("steps", 0));
				const int max_steps = int(member.get("max_steps", 0));
				const int tool_calls = int(member.get("tool_call_count", 0));
				const int elapsed_ms = int(member.get("elapsed_ms", 0));
				const bool pending = !Dictionary(member.get("pending_write", Dictionary())).is_empty();
				String state_text;
				Color state_color = kAgentMuted;
				if (pending) {
					state_text = String::utf8("待批准");
					state_color = kAgentAmber;
				} else if (member_status == "running") {
					state_text = vformat(String::utf8("%d/%d 步"), steps, max_steps);
					state_color = kAgentAccent;
				} else if (member_status == "queued") {
					state_text = String::utf8("排队");
					state_color = Color(0.52f, 0.72f, 1.0f);
				} else if (member_status == "done") {
					state_text = elapsed_ms >= 100
							? vformat(String::utf8("完成 %.1fs"), double(elapsed_ms) / 1000.0)
							: String::utf8("完成");
					state_color = Color(0.55f, 0.88f, 0.6f);
				} else if (member_status == "failed" || member_status == "timeout") {
					state_text = _status_label(member_status);
					state_color = kAgentRed;
				} else if (member_status == "cancelled") {
					state_text = String::utf8("已取消");
				} else if (member_status == "interrupted") {
					state_text = String::utf8("已中断");
					state_color = kAgentAmber;
				} else {
					state_text = _status_label(member_status);
				}

				String detail = String(member.get("task", "")).strip_edges().replace("\n", " ");
				const String member_text = String(member.get("text", "")).strip_edges();
				if (member_status == "done" && !member_text.is_empty()) {
					detail = _first_content_line(member_text);
				} else {
					detail = _team_task_tail(String(member.get("task", ""))).replace("\n", " ");
				}
				if (detail.length() > 54) {
					detail = detail.substr(0, 54) + String::utf8("…");
				}
				if (detail.is_empty()) {
					detail = String(member.get("text", "")).strip_edges().replace("\n", " ");
					if (detail.length() > 54) {
						detail = detail.substr(0, 54) + String::utf8("…");
					}
				}

				HBoxContainer *team_row = memnew(HBoxContainer);
				team_row->set_name("TeamActivityRow" + itos(m));
				team_row->add_theme_constant_override("separation", 4);
				team_row->set_custom_minimum_size(Size2(0, 19));
				team_row->set_mouse_filter(Control::MOUSE_FILTER_STOP);
				team_row->set_default_cursor_shape(Control::CURSOR_POINTING_HAND);
				team_row->set_tooltip_text(vformat(String::utf8("%s · %s\n点击查看子代理详情\n任务：%s\n步数 %d/%d · 工具 %d 次 · %.1f 秒"),
						String(member.get("role_label", "")), state_text, String(member.get("task", "")),
						steps, max_steps, tool_calls, double(elapsed_ms) / 1000.0));
				team_row->connect("gui_input", callable_mp(this, &AgentDock::_on_team_activity_input).bind(team_key));
				team_box->add_child(team_row);

				Label *team_dot = memnew(Label);
				team_dot->set_text(String::utf8("●"));
				team_dot->add_theme_font_size_override("font_size", 7);
				team_dot->add_theme_color_override("font_color", state_color);
				team_row->add_child(team_dot);

				Label *team_role = memnew(Label);
				team_role->set_name("TeamActivityRole");
				team_role->set_text(String(member.get("role_label", "")));
				team_role->set_custom_minimum_size(Size2(58, 0));
				team_role->set_clip_text(true);
				team_role->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				team_role->add_theme_font_size_override("font_size", 9);
				team_role->add_theme_color_override("font_color", kAgentText);
				team_row->add_child(team_role);

				Label *team_state = memnew(Label);
				team_state->set_name("TeamActivityState");
				team_state->set_text(state_text);
				team_state->set_custom_minimum_size(Size2(74, 0));
				team_state->add_theme_font_size_override("font_size", 9);
				team_state->add_theme_color_override("font_color", state_color);
				team_row->add_child(team_state);

				Label *team_task = memnew(Label);
				team_task->set_name("TeamActivityTask");
				team_task->set_text(detail);
				team_task->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				team_task->set_clip_text(true);
				team_task->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				team_task->add_theme_font_size_override("font_size", 9);
				team_task->add_theme_color_override("font_color", kAgentMuted);
				team_row->add_child(team_task);

				Button *team_open = memnew(Button);
				team_open->set_name("TeamActivityOpen");
				team_open->set_text(team_expanded ? String::utf8("收起") : String::utf8("详情"));
				team_open->set_flat(true);
				team_open->set_focus_mode(Control::FOCUS_ALL);
				team_open->set_custom_minimum_size(Size2(34, 0));
				team_open->set_tooltip_text(team_expanded ? String::utf8("收起这个子代理的详情") : String::utf8("展开这个子代理的任务和结论"));
				team_open->connect("pressed", callable_mp(this, &AgentDock::_toggle_card_expanded).bind(team_key));
				team_row->add_child(team_open);

				if (team_expanded) {
					PanelContainer *detail_panel = memnew(PanelContainer);
					detail_panel->set_name("TeamMemberDetail");
					detail_panel->set_h_size_flags(Control::SIZE_EXPAND_FILL);
					Ref<StyleBoxFlat> detail_style = _agent_stylebox(
							_agent_tinted_surface(kAgentAccent, 0.06f), Color(0.18f, 0.24f, 0.32f), 5, 7, 1);
					detail_style->set_border_width(SIDE_LEFT, 2);
					detail_panel->add_theme_style_override("panel", detail_style);
					team_box->add_child(detail_panel);

					VBoxContainer *detail_box = memnew(VBoxContainer);
					detail_box->add_theme_constant_override("separation", 3);
					detail_panel->add_child(detail_box);

					HBoxContainer *detail_head = memnew(HBoxContainer);
					detail_head->add_theme_constant_override("separation", 5);
					detail_box->add_child(detail_head);

					Label *detail_title = memnew(Label);
					detail_title->set_name("TeamMemberDetailTitle");
					detail_title->set_text(vformat(String::utf8("子代理 · %s"), String(member.get("role_label", ""))));
					detail_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
					detail_title->add_theme_font_size_override("font_size", 10);
					detail_title->add_theme_color_override("font_color", kAgentText);
					detail_head->add_child(detail_title);

					Label *detail_state = memnew(Label);
					detail_state->set_text(state_text);
					detail_state->add_theme_font_size_override("font_size", 9);
					detail_state->add_theme_color_override("font_color", state_color);
					detail_head->add_child(detail_state);

					Button *detail_close = memnew(Button);
					detail_close->set_name("TeamMemberClose");
					detail_close->set_text(String::utf8("关闭"));
					detail_close->set_flat(true);
					detail_close->set_focus_mode(Control::FOCUS_ALL);
					detail_close->set_tooltip_text(String::utf8("收起这个子代理的详情"));
					detail_close->connect("pressed", callable_mp(this, &AgentDock::_toggle_card_expanded).bind(team_key));
					detail_head->add_child(detail_close);

					const String full_task = _team_task_tail(String(member.get("task", ""))).strip_edges();
					Label *task_caption = memnew(Label);
					task_caption->set_text(String::utf8("任务"));
					task_caption->add_theme_font_size_override("font_size", 8);
					task_caption->add_theme_color_override("font_color", kAgentMuted);
					detail_box->add_child(task_caption);

					Label *task_text = memnew(Label);
					task_text->set_name("TeamMemberTask");
					task_text->set_text(full_task.is_empty() ? String::utf8("（没有任务文本）") : _shorten(full_task, 900));
					task_text->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
					task_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
					task_text->add_theme_font_size_override("font_size", 10);
					task_text->add_theme_color_override("font_color", kAgentText);
					detail_box->add_child(task_text);

					Label *result_caption = memnew(Label);
					result_caption->set_text(String::utf8("结论"));
					result_caption->add_theme_font_size_override("font_size", 8);
					result_caption->add_theme_color_override("font_color", kAgentMuted);
					detail_box->add_child(result_caption);

					const String full_text = String(member.get("text", "")).strip_edges();
					String result = full_text;
					if (result.is_empty()) {
						result = member_status == "running" ? String::utf8("还在执行，完成后显示结论。")
								: member_status == "queued" ? String::utf8("排队中，尚未开始。")
								: String::utf8("（还没有结论）");
					}
					Label *result_text = memnew(Label);
					result_text->set_name("TeamMemberResult");
					result_text->set_text(_shorten(result, 1600));
					result_text->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
					result_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
					result_text->add_theme_font_size_override("font_size", 10);
					result_text->add_theme_color_override("font_color",
							member_status == "failed" || member_status == "timeout" ? Color(1.0f, 0.66f, 0.66f) : kAgentText);
					detail_box->add_child(result_text);

					const String write_label = bool(member.get("write_enabled", false))
							? String::utf8("写权限") : String::utf8("只读");
					Label *stats = memnew(Label);
					stats->set_name("TeamMemberStats");
					stats->set_text(vformat(String::utf8("%s · %d/%d 步 · %d 次工具 · %.1f 秒"),
							write_label, steps, max_steps, tool_calls, double(elapsed_ms) / 1000.0));
					stats->add_theme_font_size_override("font_size", 8);
					stats->add_theme_color_override("font_color", kAgentMuted);
					detail_box->add_child(stats);

					const Array recent_tools = member.get("recent_tools", Array());
					const int tool_total = recent_tools.size();
					const int tool_limit = MIN(5, tool_total);
					Label *tools_caption = memnew(Label);
					tools_caption->set_text(tool_total == 0
							? String::utf8("最近工具")
							: tool_total > tool_limit
							? vformat(String::utf8("最近工具（显示最近 %d 次，共 %d 次）"), tool_limit, tool_total)
							: vformat(String::utf8("最近工具（%d 次）"), tool_total));
					tools_caption->add_theme_font_size_override("font_size", 8);
					tools_caption->add_theme_color_override("font_color", kAgentMuted);
					detail_box->add_child(tools_caption);

					VBoxContainer *tools_box = memnew(VBoxContainer);
					tools_box->set_name("TeamMemberTools");
					tools_box->add_theme_constant_override("separation", 1);
					detail_box->add_child(tools_box);
					if (tool_total == 0) {
						Label *empty_tools = memnew(Label);
						empty_tools->set_name("TeamMemberToolsEmpty");
						empty_tools->set_text(member_status == "running" ? String::utf8("还没有调用工具。")
								: member_status == "queued" ? String::utf8("排队中，尚未调用工具。")
								: String::utf8("没有工具调用。"));
						empty_tools->add_theme_font_size_override("font_size", 9);
						empty_tools->add_theme_color_override("font_color", kAgentMuted);
						tools_box->add_child(empty_tools);
					} else {
						for (int t = tool_total - tool_limit; t < tool_total; t++) {
							if (recent_tools[t].get_type() != Variant::DICTIONARY) {
								continue;
							}
							const Dictionary tool = recent_tools[t];
							const bool tool_ok = bool(tool.get("ok", false));
							const String tool_name = String(tool.get("name", "tool"));
							const String tool_code = String(tool.get("code", ""));
							const String tool_message = String(tool.get("message", ""));
							const int tool_ms = int(tool.get("ms", 0));
							HBoxContainer *tool_row = memnew(HBoxContainer);
							tool_row->set_name("TeamMemberToolRow");
							tool_row->add_theme_constant_override("separation", 4);
							tool_row->set_custom_minimum_size(Size2(0, 14));
							String tool_tip = vformat(String::utf8("%s · %s · %d ms"),
									tool_name, tool_ok ? String::utf8("成功") : String::utf8("失败"), tool_ms);
							if (!tool_code.is_empty() && tool_code != "ok") {
								tool_tip += String::utf8("\n错误码：") + tool_code;
							}
							if (!tool_message.is_empty()) {
								tool_tip += String::utf8("\n") + _shorten(tool_message, 300);
							}
							tool_row->set_tooltip_text(tool_tip);
							tools_box->add_child(tool_row);

							Label *tool_dot = memnew(Label);
							tool_dot->set_name("TeamMemberToolState");
							tool_dot->set_text(String::utf8("●"));
							tool_dot->add_theme_font_size_override("font_size", 6);
							tool_dot->add_theme_color_override("font_color", tool_ok ? Color(0.55f, 0.88f, 0.6f) : kAgentRed);
							tool_row->add_child(tool_dot);

							Label *tool_label = memnew(Label);
							tool_label->set_name("TeamMemberToolName");
							tool_label->set_text(tool_name);
							tool_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
							tool_label->set_clip_text(true);
							tool_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
							tool_label->add_theme_font_size_override("font_size", 9);
							tool_label->add_theme_color_override("font_color", tool_ok ? kAgentText : Color(1.0f, 0.66f, 0.66f));
							tool_row->add_child(tool_label);

							Label *tool_meta = memnew(Label);
							tool_meta->set_name("TeamMemberToolMeta");
							tool_meta->set_text(tool_ms > 0 ? vformat(String::utf8("%d ms"), tool_ms) : String::utf8("<1 ms"));
							tool_meta->set_custom_minimum_size(Size2(48, 0));
							tool_meta->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
							tool_meta->add_theme_font_size_override("font_size", 8);
							tool_meta->add_theme_color_override("font_color", kAgentMuted);
							tool_row->add_child(tool_meta);
						}
					}

					const String error = String(member.get("error", "")).strip_edges();
					if (!error.is_empty()) {
						Label *error_label = memnew(Label);
						error_label->set_name("TeamMemberError");
						error_label->set_text(String::utf8("错误：") + _shorten(error, 600));
						error_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
						error_label->add_theme_font_size_override("font_size", 9);
						error_label->add_theme_color_override("font_color", kAgentRed);
						detail_box->add_child(error_label);
					}
				}
			}
			if (members.size() > member_limit) {
				Label *team_more = memnew(Label);
				team_more->set_name("TeamActivityMore");
				team_more->set_text(vformat(String::utf8("另有 %d 个成员，见工作台团队页"), members.size() - member_limit));
				team_more->add_theme_font_size_override("font_size", 8);
				team_more->add_theme_color_override("font_color", kAgentMuted);
				team_box->add_child(team_more);
			}
			continue;
		}
		if (kind == "tool") {
			const String group_id = String(card.get("group_id", ""));
			if (!group_id.is_empty()) {
				int group_count = 1;
				while (i + group_count < p_cards.size()) {
					if (p_cards[i + group_count].get_type() != Variant::DICTIONARY) {
						break;
					}
					const Dictionary next = p_cards[i + group_count];
					// Merge adjacent tool cards even when they came from separate
					// assistant turns. A message card between them still breaks the
					// run, so separate requests never collapse together.
					if (String(next.get("kind", "")) != "tool" ||
							String(next.get("group_id", "")).is_empty()) {
						break;
					}
					group_count++;
				}
				if (group_count >= 2) {
					_render_tool_group(p_cards, i, group_count, i);
					i += group_count - 1;
					continue;
				}
			}
		}
		const bool is_user_message = kind == "message" && role == "user";
		const bool is_assistant_message = kind == "message" && role == "assistant";
		const String expand_key = call_id.is_empty() ? vformat("%s:%d", kind, i) : call_id;
		const bool expanded = expanded_cards.has(expand_key) && bool(expanded_cards[expand_key]);

		PanelContainer *panel = memnew(PanelContainer);
		panel->set_h_size_flags(is_user_message ? Control::SIZE_SHRINK_END : Control::SIZE_EXPAND_FILL);
		panel->set_meta("kind", kind);
		panel->set_meta("status", status);
		panel->set_meta("tool", card.get("tool", String()));
		panel->set_meta("call_id", call_id);
		Ref<StyleBoxFlat> style;
		style.instantiate();
		const int available_width = (chat_body_scroll != nullptr && chat_body_scroll->get_size().x > 100)
				? int(chat_body_scroll->get_size().x)
				: 520;
		if (is_user_message) {
			panel->set_custom_minimum_size(Size2(CLAMP(120 + content.length() * 8, 180,
					MAX(180, int(available_width * 0.8f))), 0));
			style->set_bg_color(Color(0.16f, 0.38f, 0.68f));
			style->set_border_width_all(1);
			style->set_border_color(Color(0.30f, 0.58f, 0.88f, 0.55f));
			style->set_corner_radius_all(12);
			style->set_content_margin_all(10);
			style->set_shadow_color(Color(0, 0, 0, 0.25f));
			style->set_shadow_size(4);
		} else if (is_assistant_message) {
			style->set_bg_color(Color(0, 0, 0, 0));
			style->set_border_width_all(0);
			style->set_corner_radius_all(0);
			style->set_content_margin_all(2);
		} else {
			style->set_bg_color(_card_color(kind, status));
			Color accent = Color(0.42f, 0.66f, 1.0f);
			if (status == "failed" || status == "rejected" || status == "expired" || kind == "error") {
				accent = kAgentRed;
			} else if (status == "ok" || status == "approved" || status == "done") {
				accent = Color(0.48f, 0.86f, 0.58f);
			} else if (kind == "approval") {
				accent = Color(1.0f, 0.76f, 0.32f);
			}
			style->set_border_width_all(1);
			style->set_border_width(SIDE_LEFT, 3);
			style->set_border_color(Color(accent.r, accent.g, accent.b, 0.55f));
			style->set_corner_radius_all(8);
			style->set_content_margin_all(9);
		}
		panel->add_theme_style_override("panel", style);
		chat_cards->add_child(panel);

		VBoxContainer *inner = memnew(VBoxContainer);
		inner->add_theme_constant_override("separation", 2);
		panel->add_child(inner);

		HBoxContainer *head = memnew(HBoxContainer);
		head->add_theme_constant_override("separation", 6);
		head->set_visible(!is_user_message);
		inner->add_child(head);

		Label *title_label = memnew(Label);
		title_label->set_text(_shorten(is_assistant_message ? String::utf8("智能体") : card_title, 120));
		title_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		title_label->add_theme_font_size_override("font_size", 12);
		title_label->set_modulate(is_assistant_message ? kAgentAccent : _role_color(role));
		head->add_child(title_label);

		if (kind == "plan") {
			Label *plan_dot = memnew(Label);
			plan_dot->set_text(String::utf8("●"));
			plan_dot->add_theme_font_size_override("font_size", 8);
			plan_dot->add_theme_color_override("font_color", _task_state_color(status));
			head->add_child(plan_dot);
			head->move_child(plan_dot, 0);
		}

		if (is_assistant_message) {
			PanelContainer *avatar = memnew(PanelContainer);
			avatar->set_custom_minimum_size(Size2(24, 24));
			avatar->set_h_size_flags(Control::SIZE_SHRINK_BEGIN);
			Ref<StyleBoxFlat> avatar_style;
			avatar_style.instantiate();
			avatar_style->set_bg_color(Color(0.13f, 0.32f, 0.54f));
			avatar_style->set_border_width_all(1);
			avatar_style->set_border_color(Color(0.42f, 0.66f, 1.0f, 0.75f));
			avatar_style->set_corner_radius_all(12);
			avatar_style->set_content_margin_all(2);
			avatar->add_theme_style_override("panel", avatar_style);
			Label *avatar_text = memnew(Label);
			avatar_text->set_text("AI");
			avatar_text->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
			avatar_text->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
			avatar_text->add_theme_font_size_override("font_size", 8);
			avatar_text->add_theme_color_override("font_color", Color(0.86f, 0.94f, 1.0f));
			avatar->add_child(avatar_text);
			head->add_child(avatar);
			head->move_child(avatar, 0);
		}

		Label *status_tag = memnew(Label);
		status_tag->set_text(_status_label(status));
		status_tag->add_theme_font_size_override("font_size", 10);
		status_tag->set_modulate(_task_state_color(status));
		status_tag->set_visible(!is_user_message && !is_assistant_message &&
				!(kind == "tool" && (status == "ok" || status == "done")));
		head->add_child(status_tag);

		if (kind == "plan" || kind == "tool") {
			Button *locate = memnew(Button);
			locate->set_name("CardLocate" + itos(i));
			locate->set_text(kind == "plan" ? (call_id.is_empty() ? String::utf8("任务") : String::utf8("当前步")) : String::utf8("活动"));
			locate->set_focus_mode(Control::FOCUS_ALL);
			locate->set_tooltip_text(kind == "plan" ? (call_id.is_empty() ? String::utf8("跳到任务页") : String::utf8("跳到任务页并定位当前步骤")) : String::utf8("跳到活动页并定位本次调用"));
			locate->set_meta("kind", kind);
			locate->set_meta("call_id", call_id);
			locate->connect("pressed", callable_mp(this, &AgentDock::_locate_card).bind(kind, call_id));
			head->add_child(locate);
		}

		// Plan cards get the design's compact "where is the task" strip: one
		// glance at the steps and progress, without opening the task page.
		if (kind == "plan") {
			const Array plan_steps = card.get("steps", Array());
			int done_steps = 0;
			int passed_acceptance = 0;
			String step_line;
			int shown_steps = 0;
			for (int s = 0; s < plan_steps.size(); s++) {
				if (plan_steps[s].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary step = plan_steps[s];
				const String step_state = String(step.get("state", "pending"));
				if (step_state == "done") {
					done_steps++;
				}
				if (shown_steps < 4) {
					if (!step_line.is_empty()) {
						step_line += String::utf8("  [color=#596170]›[/color]  ");
					}
					String intent = String(step.get("intent", String::utf8("步骤")));
					intent = _shorten(intent, 16);
					intent = intent.replace("[", "[lb]");
					step_line += vformat("[color=#%s]●[/color] %s",
							_task_state_color(step_state).to_html(false), intent);
					shown_steps++;
				}
			}
			if (plan_steps.size() > shown_steps) {
				step_line += vformat(String::utf8("  [color=#596170]› +%d[/color]"),
						plan_steps.size() - shown_steps);
			}
			const Array acceptance = card.get("acceptance", Array());
			for (int a = 0; a < acceptance.size(); a++) {
				if (acceptance[a].get_type() == Variant::DICTIONARY &&
						bool(Dictionary(acceptance[a]).get("passed", false))) {
					passed_acceptance++;
				}
			}
			if (!step_line.is_empty()) {
				RichTextLabel *plan_steps_label = memnew(RichTextLabel);
				plan_steps_label->set_name("CardPlanSteps" + itos(i));
				plan_steps_label->set_use_bbcode(true);
				plan_steps_label->set_text(step_line);
				plan_steps_label->set_fit_content(true);
				plan_steps_label->set_scroll_active(false);
				plan_steps_label->set_selection_enabled(false);
				plan_steps_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
				plan_steps_label->add_theme_font_size_override("normal_font_size", 10);
				plan_steps_label->add_theme_constant_override("line_separation", 1);
				inner->add_child(plan_steps_label);
			}
			ProgressBar *plan_progress = memnew(ProgressBar);
			plan_progress->set_name("CardPlanProgress" + itos(i));
			plan_progress->set_show_percentage(false);
			plan_progress->set_max(MAX(1, plan_steps.size()));
			plan_progress->set_value(done_steps);
			plan_progress->set_custom_minimum_size(Size2(0, 3));
			Ref<StyleBoxFlat> progress_bg;
			progress_bg.instantiate();
			progress_bg->set_bg_color(Color(1, 1, 1, 0.08f));
			progress_bg->set_corner_radius_all(2);
			Ref<StyleBoxFlat> progress_fill;
			progress_fill.instantiate();
			progress_fill->set_bg_color(Color(0.42f, 0.82f, 0.58f));
			progress_fill->set_corner_radius_all(2);
			plan_progress->add_theme_style_override("background", progress_bg);
			plan_progress->add_theme_style_override("fill", progress_fill);
			inner->add_child(plan_progress);

			Label *plan_summary = memnew(Label);
			plan_summary->set_text(vformat(String::utf8("%d/%d 步 · 验收 %d/%d"),
					done_steps, plan_steps.size(), passed_acceptance, acceptance.size()));
			plan_summary->add_theme_font_size_override("font_size", 9);
			plan_summary->add_theme_color_override("font_color", kAgentMuted);
			inner->add_child(plan_summary);
			// The step strip replaces the old text list; full details stay behind
			// the existing "详情" button.
			content = String();
		}

		const bool body_has_more = !content.strip_edges().is_empty() && (kind == "tool" || kind == "plan" || kind == "note" || content.length() > 240);

		if (body_has_more) {
			Button *toggle = memnew(Button);
			toggle->set_name("CardToggle" + itos(i));
			toggle->set_text(expanded ? String::utf8("收起") : String::utf8("展开"));
			toggle->set_focus_mode(Control::FOCUS_ALL);
			toggle->set_tooltip_text(String::utf8("展开或收起这部分内容"));
			toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_card_expanded).bind(expand_key));
			head->add_child(toggle);
		}

		Button *details = memnew(Button);
		details->set_name("CardDetails" + itos(i));
		details->set_text(String::utf8("详情"));
		details->set_focus_mode(Control::FOCUS_ALL);
		details->set_tooltip_text(String::utf8("查看完整参数和结果"));
		details->set_meta("kind", kind);
		details->set_meta("tool", card.get("tool", String()));
		details->set_meta("call_id", call_id);
		details->connect("pressed", callable_mp(this, &AgentDock::_open_card_details).bind(card));
		details->set_visible(!is_user_message && !is_assistant_message);
		head->add_child(details);

		if (kind == "tool" && bool(card.get("retryable", false))) {
			const String call_id = String(card.get("call_id", ""));
			Button *retry = memnew(Button);
			retry->set_name("CardToolRetry");
			retry->set_text(String::utf8("重试工具"));
			retry->set_focus_mode(Control::FOCUS_ALL);
			retry->set_tooltip_text(String::utf8("用相同参数重新执行这次失败的工具调用"));
			retry->set_meta("call_id", call_id);
			retry->connect("pressed", callable_mp(this, &AgentDock::_retry_tool).bind(call_id));
			head->add_child(retry);
		}
		if (kind == "error" && bool(card.get("retryable", false))) {
			Button *retry = memnew(Button);
			retry->set_name("CardRetry");
			retry->set_text(String::utf8("重试"));
			retry->set_focus_mode(Control::FOCUS_ALL);
			retry->set_tooltip_text(String::utf8("重新发送上一条用户请求"));
			retry->connect("pressed", callable_mp(this, &AgentDock::_retry_chat));
			head->add_child(retry);

			Button *retry_failed = memnew(Button);
			retry_failed->set_name("CardRetryFailedSteps");
			retry_failed->set_text(String::utf8("重试失败步骤"));
			retry_failed->set_focus_mode(Control::FOCUS_ALL);
			retry_failed->set_tooltip_text(String::utf8("保留成功结果，只重新执行上一轮失败的工具调用"));
			retry_failed->connect("pressed", callable_mp(this, &AgentDock::_retry_failed_steps));
			head->add_child(retry_failed);
		}

		const bool compact_tool = !is_user_message && !is_assistant_message && !expanded && kind == "tool";
		if (compact_tool) {
			if (status != "ok" && status != "done") {
				String summary = _first_content_line(content);
				if (summary.begins_with("{") || summary.begins_with("[")) {
					summary = String::utf8("调用未成功，展开可查看详情");
				}
				if (!summary.is_empty()) {
					Label *summary_label = memnew(Label);
					summary_label->set_text(_shorten(summary, 140));
					summary_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
					summary_label->add_theme_font_size_override("font_size", 11);
					summary_label->set_modulate(Color(1, 1, 1, 0.68f));
					inner->add_child(summary_label);
				}
			}
		} else {
			String body = content;
			if (kind == "tool" && !args.is_empty()) {
				body = String::utf8("参数 ") + _shorten(JSON::stringify(args), expanded ? 1200 : 360) + "\n" + body;
			}
			if (!body.strip_edges().is_empty()) {
				if (is_user_message || is_assistant_message) {
					RichTextLabel *content_label = memnew(RichTextLabel);
					Ref<StyleBoxEmpty> rich_style;
					rich_style.instantiate();
					content_label->add_theme_style_override("normal", rich_style);
					content_label->add_theme_style_override("focus", rich_style);
					content_label->set_use_bbcode(true);
					content_label->set_text(_markdown_to_bbcode(body));
					content_label->set_fit_content(true);
					content_label->set_scroll_active(false);
					content_label->set_selection_enabled(true);
					content_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
					content_label->add_theme_font_size_override("normal_font_size", 13);
					content_label->add_theme_constant_override("line_separation", 3);
					if (is_user_message) {
						content_label->add_theme_color_override("default_color", Color(1, 1, 1, 0.96f));
					}
					if (is_assistant_message) {
						MarginContainer *content_margin = memnew(MarginContainer);
						content_margin->add_theme_constant_override("margin_left", 32);
						content_margin->add_child(content_label);
						inner->add_child(content_margin);
					} else {
						inner->add_child(content_label);
					}
				} else {
					Label *content_label = memnew(Label);
					content_label->set_text(_shorten(body, expanded ? 6000 : 1800));
					content_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
					content_label->add_theme_font_size_override("font_size", 11);
					content_label->set_modulate(Color(1, 1, 1, 0.84f));
					inner->add_child(content_label);
				}
			}
		}
		if (is_user_message && card.has("message_index")) {
			Button *edit = memnew(Button);
			edit->set_name("CardEditMessage");
			edit->set_text(String::utf8("编辑并重发"));
			edit->set_focus_mode(Control::FOCUS_ALL);
			edit->set_tooltip_text(String::utf8("从这条消息分叉，保留之前的上下文，重发编辑后的内容"));
			edit->connect("pressed", callable_mp(this, &AgentDock::_open_edit_message).bind(int(card.get("message_index", -1))));
			inner->add_child(edit);
		}
		const String image_path = String(card.get("image_path", ""));
		if (!image_path.is_empty()) {
			const Ref<Texture2D> texture = _load_preview_texture_cached(image_path);
			if (texture.is_valid()) {
				TextureButton *preview = memnew(TextureButton);
				preview->set_name("CardImage" + itos(i));
				preview->set_texture_normal(texture);
				preview->set_ignore_texture_size(true);
				preview->set_stretch_mode(TextureButton::STRETCH_KEEP_ASPECT_CENTERED);
				preview->set_custom_minimum_size(Size2(240, 135));
				preview->set_focus_mode(Control::FOCUS_ALL);
				preview->set_tooltip_text(String::utf8("点击查看完整截图\n") + image_path);
				preview->connect("pressed", callable_mp(this, &AgentDock::_open_card_details).bind(card));
				inner->add_child(preview);
			}
		}
	}
	_scroll_chat_to_bottom();
}

void AgentDock::_refresh_chat_team_strip(AgentHost *p_host) {
	if (chat_team_strip == nullptr || chat_team_strip_label == nullptr || p_host == nullptr) {
		return;
	}
	const Array members = p_host->llm_subagents(p_host->chat_active_id());
	const Dictionary roster = p_host->llm_team_roster(p_host->chat_active_id());
	const Array queue = roster.get("queue", Array());
	if (members.is_empty() && queue.is_empty()) {
		chat_team_strip->set_visible(false);
		return;
	}
	int running = 0;
	int done = 0;
	int failed = 0;
	for (int i = 0; i < members.size(); i++) {
		if (members[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const String status = String(Dictionary(members[i]).get("status", ""));
		if (status == "running") {
			running++;
		} else if (status == "done") {
			done++;
		} else if (status == "failed" || status == "timeout") {
			failed++;
		}
	}
	String text = vformat(String::utf8("团队活动 · %d 名成员 · 运行 %d · 完成 %d"), members.size(), running, done);
	if (failed > 0) {
		text += vformat(String::utf8(" · 失败 %d"), failed);
	}
	if (!queue.is_empty()) {
		text += vformat(String::utf8(" · 排队 %d"), queue.size());
	}
	chat_team_strip_label->set_text(text);
	chat_team_strip->set_tooltip_text(String::utf8("对话末尾有团队活动卡；工作台团队页可看完整目录、审批和历史。"));
	chat_team_strip->set_visible(true);
}

void AgentDock::_render_chat(AgentHost *p_host) {
	_render_chat_model(p_host);
	_render_chat_list(p_host);
	_render_roles(p_host);
	_refresh_chat_team_strip(p_host);
	const Dictionary state = p_host->llm_state();
	if (chat_status_meta != nullptr) {
		const Dictionary context = state.get("context", Dictionary());
		const int budget_tokens = int(context.get("budget_tokens", 0));
		const int used_tokens = int(context.get("used_tokens", 0));
		const int context_percent = budget_tokens > 0 ? CLAMP((used_tokens * 100) / budget_tokens, 0, 100) : 0;
		int pending_files = 0;
		const Array resources = state.get("resources", Array());
		for (int i = 0; i < resources.size(); i++) {
			if (resources[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary resource = resources[i];
			if (String(resource.get("action", "")) == "write" && !bool(resource.get("reverted", false))) {
				pending_files++;
			}
		}
		const Dictionary snapshot = p_host->get_snapshot();
		const String edited_scene = String(snapshot.get("edited_scene", ""));
		const String scene_name = edited_scene.is_empty() ? String::utf8("无场景") : edited_scene.get_file();
		chat_status_meta->set_text(vformat(String::utf8("上下文 %d%% · %d 个文件 · %s"),
				context_percent, pending_files, scene_name));
		chat_status_meta->set_tooltip_text(vformat(
				String::utf8("上下文 %d/%d 词元 · %d 个待审文件 · %s"),
				used_tokens, budget_tokens, pending_files, edited_scene));
	}
	const String phase = String(state.get("phase", "idle"));
	if (chat_phase != nullptr) {
		String phase_text = String::utf8("空闲");
		Color phase_color = kAgentMuted;
		if (phase == "streaming") {
			phase_text = String::utf8("生成中");
			phase_color = kAgentAccent;
		} else if (phase == "done" || phase == "completed") {
			phase_text = String::utf8("已完成");
			phase_color = Color(0.55f, 0.88f, 0.6f);
		} else if (phase == "failed" || phase == "error") {
			phase_text = String::utf8("失败");
			phase_color = Color(1.0f, 0.55f, 0.55f);
		} else if (phase == "waiting_approval") {
			phase_text = String::utf8("等待批准");
			phase_color = Color(1.0f, 0.78f, 0.35f);
		}
		chat_phase->set_text(phase_text);
		chat_phase->add_theme_color_override("font_color", phase_color);
	}
	const String streaming_text = String(state.get("assistant_text", ""));
	Array cards = p_host->llm_cards();
	// ChatPresentation builds cards from committed messages, so an in-flight
	// assistant delta is not in the history yet. Keep it visible in card view.
	if (phase == "streaming" && !streaming_text.is_empty()) {
		Dictionary streaming_card;
		streaming_card["kind"] = "message";
		streaming_card["role"] = "assistant";
		streaming_card["title"] = String::utf8("智能体 · 生成中");
		streaming_card["content"] = streaming_text;
		streaming_card["status"] = "streaming";
		streaming_card["tool"] = String();
		streaming_card["args"] = Dictionary();
		streaming_card["call_id"] = String();
		streaming_card["collapsed"] = false;
		cards.push_back(streaming_card);
	}
	// Subagents are part of the conversation, not a separate dashboard. Show
	// the currently running roles plus the most recent results as one compact
	// inline card; idle roster entries stay in the Workbench catalog.
	const Array children = p_host->llm_subagents(p_host->chat_active_id());
	const Dictionary team_roster = p_host->llm_team_roster(p_host->chat_active_id());
	const Array team_queue = team_roster.get("queue", Array());
	const Array team_history = team_roster.get("history", Array());
	Array team_activity;
	int team_running = 0;
	int team_done = 0;
	int team_failed = 0;
	auto append_team_row = [&](const Dictionary &p_child) {
		Dictionary row;
		const Array child_roles = p_child.get("roles", Array());
		row["role"] = !child_roles.is_empty()
				? String(child_roles[0])
				: String(p_child.get("role", ""));
		row["role_label"] = String(p_child.get("role_label", _role_label(String(row["role"]))));
		row["child_id"] = String(p_child.get("child_id", ""));
		row["key"] = !String(p_child.get("child_id", "")).is_empty()
				? String("team:") + String(p_child.get("child_id", ""))
				: String("team:row:") + String(row["role"]);
		row["status"] = String(p_child.get("status", ""));
		row["steps"] = int(p_child.get("steps", 0));
		row["max_steps"] = int(p_child.get("max_steps", 0));
		row["tool_call_count"] = int(p_child.get("tool_call_count", 0));
		row["recent_tools"] = p_child.get("recent_tools", Array());
		row["elapsed_ms"] = int(p_child.get("elapsed_ms", 0));
		row["task"] = String(p_child.get("task", ""));
		row["text"] = String(p_child.get("text", ""));
		row["error"] = String(p_child.get("error", ""));
		row["write_enabled"] = bool(p_child.get("write_enabled", false));
		row["pending_write"] = p_child.get("pending_write", Dictionary());
		team_activity.push_back(row);
	};
	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < children.size(); i++) {
			if (children[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary child = children[i];
			const String status = String(child.get("status", ""));
			const bool active = status == "running" || status == "queued" ||
					!Dictionary(child.get("pending_write", Dictionary())).is_empty();
			const bool recent = status == "done" || status == "failed" || status == "timeout" ||
					status == "cancelled" || status == "interrupted";
			if (pass == 0 && active) {
				append_team_row(child);
			} else if (pass == 1 && recent) {
				append_team_row(child);
			}
		}
	}
	for (int i = 0; team_activity.is_empty() && i < team_history.size() && team_activity.size() < 8; i++) {
		if (team_history[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary task = team_history[i];
		Dictionary row;
		row["role"] = String(task.get("role", ""));
		row["role_label"] = String(task.get("role_label", _role_label(String(row["role"]))));
		row["key"] = String("team:history:") + itos(i);
		row["status"] = String(task.get("status", ""));
		row["steps"] = int(task.get("steps", 0));
		row["max_steps"] = int(task.get("max_steps", 0));
		row["tool_call_count"] = int(task.get("tool_call_count", 0));
		row["recent_tools"] = task.get("recent_tools", Array());
		row["elapsed_ms"] = int(task.get("elapsed_ms", 0));
		row["task"] = String(task.get("task", ""));
		row["text"] = String(task.get("text", ""));
		row["error"] = String(task.get("error", ""));
		row["write_enabled"] = bool(task.get("write", false));
		row["pending_write"] = Dictionary();
		team_activity.push_back(row);
	}
	for (int i = 0; i < team_activity.size(); i++) {
		const String status = String(Dictionary(team_activity[i]).get("status", ""));
		if (status == "running") {
			team_running++;
		} else if (status == "done") {
			team_done++;
		} else if (status == "failed" || status == "timeout") {
			team_failed++;
		}
	}
	if (!team_activity.is_empty()) {
		Dictionary team_card;
		team_card["kind"] = "team";
		team_card["title"] = String::utf8("团队活动");
		team_card["status"] = team_failed > 0 ? "failed" : (team_running > 0 ? "running" : "done");
		team_card["summary"] = vformat(String::utf8("运行 %d · 完成 %d%s%s"),
				team_running, team_done,
				team_failed > 0 ? vformat(String::utf8(" · 失败 %d"), team_failed) : String(),
				team_queue.is_empty() ? String() : vformat(String::utf8(" · 排队 %d"), team_queue.size()));
		team_card["members"] = team_activity;
		team_card["collapsed"] = false;
		cards.push_back(team_card);
	}
	_render_cards(cards);
	_render_execution_stage(p_host, state, cards);
	chat_view->clear();
	const Array history = p_host->llm_history();
	for (int i = 0; i < history.size(); i++) {
		if (history[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = history[i];
		const String role = String(message.get("role", ""));
		if (role == "system") {
			continue;
		}
		const String content = String(message.get("content", ""));
		if (!content.is_empty()) {
			const String message_role = role == "assistant" ? String::utf8("智能体") : role == "user" ? String::utf8("用户") : role == "tool" ? String::utf8("工具") : role;
			chat_view->push_color(_role_color(role));
			chat_view->add_text(vformat("[%s]\n", message_role));
			chat_view->pop();
			chat_view->add_text(_shorten(content, 6000) + "\n\n");
		}
		if (role == "assistant" && message.get("tool_calls", Variant()).get_type() == Variant::ARRAY) {
			const Array calls = message["tool_calls"];
			for (int c = 0; c < calls.size(); c++) {
				if (calls[c].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary call = calls[c];
				const Dictionary function = call.get("function", Dictionary());
				chat_view->push_color(Color(0.7f, 0.7f, 0.95f));
				chat_view->add_text(vformat(String::utf8("  → %s %s\n"),
						String(function.get("name", "?")),
						_shorten(String(function.get("arguments", "")), 500)));
				chat_view->pop();
			}
		}
	}
	if (phase == "streaming" && !streaming_text.is_empty()) {
		chat_view->push_color(Color(0.65f, 0.9f, 0.65f));
		chat_view->add_text(String::utf8("[智能体 · 生成中]\n"));
		chat_view->pop();
		chat_view->add_text(streaming_text + "\n");
	}
	const Variant approval_value = state.get("pending_approval", Variant());
	Dictionary approval;
	if (approval_value.get_type() == Variant::DICTIONARY) {
		approval = approval_value;
	}
	const bool has_approval = !approval.is_empty();
	if (approval_row != nullptr) {
		approval_row->set_visible(false);
	}
	if (approval_card != nullptr) {
		// G220: the legacy pinned card is kept as a node contract only. The
		// transcript card below carries the same decision.
		approval_card->set_visible(false);
	}
	if (flow_approval_card != nullptr) {
		flow_approval_card->set_visible(has_approval && !chat_raw_visible);
		if (has_approval && !chat_raw_visible && chat_body_scroll != nullptr) {
			// The execution stage sits above the transcript, so a new approval can
			// be below the fold. Scroll it into view instead of making the user hunt
			// for the buttons.
			chat_body_scroll->call_deferred("ensure_control_visible", flow_approval_card);
		}
	}
	if (chat_cards_margin != nullptr) {
		chat_cards_margin->set_visible(!chat_raw_visible &&
				(has_approval || (chat_cards != nullptr && chat_cards->get_child_count() > 0)));
	}
	if (chat_empty != nullptr && has_approval) {
		chat_empty->set_visible(false);
	}
	if (has_approval && flow_approval_title != nullptr) {
		const int timeout_ms = int(approval.get("timeout_ms", approval.get("expires_in_ms", 0)));
		const String expiry = timeout_ms > 0
				? vformat(String::utf8(" %d 秒后自动拒绝。"), MAX(1, (timeout_ms + 999) / 1000))
				: String();
		flow_approval_title->set_text(String::utf8("等待你的批准"));
		const String approval_tool = String(approval.get("tool", ""));
		const bool staged_approval = approval_tool == "workspace.apply_patch";
		const bool mixed_batch_approval = approval_tool == "workspace.batch";
		const bool resource_staged_approval = approval_tool == "resource.save";
		const bool project_staged_approval = approval_tool == "project.setting";
		const bool scene_staged_approval = approval_tool == "scene.save";
		String approval_meta_suffix = String::utf8(" · 批准后执行");
		String approval_detail = String::utf8("批准后执行；该工具会直接写入项目文件。");
		if (staged_approval) {
			approval_meta_suffix = String::utf8(" · 批准后暂存");
			approval_detail = String::utf8("批准后先进入暂存；应用时才写入项目文件。");
		} else if (mixed_batch_approval) {
			approval_meta_suffix = String::utf8(" · 文本改动暂存");
			approval_detail = String::utf8("文本写入/复制/移动/删除先进入暂存；二进制与建目录直接执行。");
		} else if (resource_staged_approval) {
			approval_meta_suffix = String::utf8(" · 文本资源暂存");
			approval_detail = String::utf8("文本资源先进入暂存；二进制资源与压缩保存直接写入项目文件。");
		} else if (scene_staged_approval) {
			approval_meta_suffix = String::utf8(" · 当前场景文本暂存");
			approval_detail = String::utf8("当前 .tscn 先进入暂存；另存为、.scn、预览缩略图或存在外部已编辑资源时直接写入。");
		} else if (project_staged_approval) {
			approval_meta_suffix = String::utf8(" · 项目配置");
			approval_detail = String::utf8("新建项目时三份文本文件先进入暂存；改设置/擦除设置直接写入项目文件。");
		}
		if (flow_approval_meta != nullptr) {
			flow_approval_meta->set_text(_approval_summary(approval) + approval_meta_suffix);
		}
		if (flow_approval_detail != nullptr) {
			flow_approval_detail->set_text(approval_detail + expiry);
		}
		if (approval_label != nullptr) {
			approval_label->set_text(vformat(String::utf8("待批准：%s"), String(approval.get("tool", "?"))));
		}
	}
	if (approval_preferences != nullptr) {
		const Dictionary preferences = state.get("tool_preferences", Dictionary());
		_render_preferences(preferences);
	}
	const Array pending_approvals = p_host->llm_pending_approvals();
	if (approval_batch_row != nullptr) {
		const bool show_batch = pending_approvals.size() > 1;
		approval_batch_row->set_visible(show_batch);
		if (show_batch && approval_batch_label != nullptr) {
			Vector<String> names;
			for (int i = 0; i < pending_approvals.size() && i < 4; i++) {
				const Dictionary item = pending_approvals[i];
				names.push_back(String(item.get("title", item.get("chat_id", "?"))));
			}
			approval_batch_label->set_text(vformat(String::utf8("%d 个会话待批准：%s"),
					pending_approvals.size(), String(", ").join(names)));
		}
	}
	if (!String(state.get("last_error", "")).is_empty()) {
		chat_view->push_color(Color(1, 0.45f, 0.45f));
		chat_view->add_text(String::utf8("[错误] ") + _error_message_label(String(state.get("last_error", ""))) + "\n");
		chat_view->pop();
	}

	String status = vformat(String::utf8("%s · 第 %d 步 · 工具 %d 次 · 词元 %d/%d"),
			_status_label(phase),
			int(state.get("step_count", 0)),
			int(state.get("tool_call_count", 0)),
			int(state.get("prompt_tokens", 0)),
			int(state.get("completion_tokens", 0)));
	if (int(state.get("retry_count", 0)) > 0) {
		status += vformat(String::utf8(" · 重试 %d"), int(state.get("retry_count", 0)));
	}
	const String stop_suffix = _status_suffix(String(state.get("status", "")));
	if (!stop_suffix.is_empty()) {
		status += String::utf8(" · ") + stop_suffix;
	}
	chat_status->set_text(status);
	const bool busy = phase == "streaming" || phase == "waiting_approval";
	chat_send->set_disabled(busy);
	chat_cancel->set_disabled(!busy);
	chat_select->set_disabled(false);
	chat_reset->set_disabled(false);
	if (chat_delete != nullptr) {
		chat_delete->set_disabled(busy || chat_count <= 1);
	}
}

void AgentDock::_render_tasks(const Dictionary &p_task) {
	if (task_status == nullptr || task_view == nullptr) {
		return;
	}
	task_view->clear();
	task_step_lines.clear();
	if (p_task.is_empty()) {
		task_status->set_text(String::utf8("还没有任务计划。"));
		task_view->add_text(String::utf8("让智能体调用 task.plan 后，这里会显示计划步骤、失败原因和验收项。\n"));
		return;
	}

	const String task_id = p_task.get("task_id", "?");
	const String plan_title = p_task.get("title", "");
	const String state = p_task.get("state", "planning");
	const Array steps = p_task.get("steps", Array());
	const Array acceptance = p_task.get("acceptance", Array());
	int done_steps = 0;
	int failed_steps = 0;
	for (int i = 0; i < steps.size(); i++) {
		if (steps[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const String step_state = Dictionary(steps[i]).get("state", "pending");
		if (step_state == "done") {
			done_steps++;
		} else if (step_state == "failed") {
			failed_steps++;
		}
	}
	task_status->set_text(vformat(String::utf8("任务 %s · %s · %d/%d 步 · 验收 %d/%d"),
			task_id, _status_label(state), done_steps, steps.size(),
			int(p_task.get("acceptance_passed", 0)), int(p_task.get("acceptance_count", 0))));

	task_view->push_color(_task_state_color(state));
	task_view->add_text(plan_title + "\n");
	task_view->pop();
	task_view->add_text(vformat(String::utf8("状态 %s"), _status_label(state)) +
			(failed_steps > 0 ? vformat(String::utf8(" · 失败步骤 %d"), failed_steps) : String()) + "\n\n");

	task_view->add_text(String::utf8("步骤\n"));
	for (int i = 0; i < steps.size(); i++) {
		if (steps[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary step = steps[i];
		const String step_state = step.get("state", "pending");
		const String step_id = String(step.get("id", ""));
		if (!step_id.is_empty()) {
			task_step_lines[step_id] = task_view->get_line_count();
		}
		String icon = String::utf8("·");
		if (step_state == "done") {
			icon = String::utf8("✓");
		} else if (step_state == "running") {
			icon = String::utf8("→");
		} else if (step_state == "failed") {
			icon = String::utf8("!");
		}
		task_view->push_color(_task_state_color(step_state));
		task_view->add_text(vformat(String::utf8("  %s %s  %s\n"), icon,
				String(step.get("id", "?")), String(step.get("intent", ""))));
		task_view->pop();

		const String tool = step.get("tool", String());
		const Dictionary match = step.get("match", Dictionary());
		String detail = vformat(String::utf8("     %s · %s · 尝试 %d"),
				tool.is_empty() ? String::utf8("（无工具）") : tool,
				_status_label(step_state), int(step.get("attempts", 0)));
		if (!match.is_empty()) {
			detail += String::utf8(" · 匹配 ") + _shorten(JSON::stringify(match), 120);
		}
		task_view->add_text(detail + "\n");
		const String error_code = step.get("error_code", String());
		if (!error_code.is_empty()) {
			task_view->add_text(vformat(String::utf8("     错误 %s · 首次 %s\n"),
					error_code, String(step.get("first_error_code", error_code))));
		}
	}

	if (!acceptance.is_empty()) {
		task_view->add_text(String::utf8("\n验收\n"));
		for (int i = 0; i < acceptance.size(); i++) {
			if (acceptance[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary item = acceptance[i];
			const bool passed = bool(item.get("passed", false));
			task_view->push_color(passed ? Color(0.55f, 0.88f, 0.6f) : Color(0.8f, 0.8f, 0.8f));
			task_view->add_text(vformat(String::utf8("  %s %s\n"),
					passed ? String::utf8("✓") : String::utf8("·"),
					String(item.get("description", ""))));
			task_view->pop();
		}
	}

	const Dictionary last = p_task.get("last_tool", Dictionary());
	if (!last.is_empty()) {
		task_view->add_text(vformat(String::utf8("\n最近工具 %s · %s · %s\n"),
				String(last.get("tool", "?")),
				bool(last.get("ok", false)) ? String::utf8("成功") : String::utf8("失败"),
				String(last.get("code", ""))));
	}
}

void AgentDock::refresh(const Dictionary &p_snapshot) {
	if (status_label == nullptr) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	if (tabs == nullptr || tabs->get_current_tab() == 0) {
		_refresh_game_context();
	}
	const Dictionary llm_state = host->llm_state();
	const Dictionary context_state = llm_state.get("context", Dictionary());
	const Array cards = host->llm_cards();
	const Array pending_approvals = host->llm_pending_approvals();
	const String chats_signature = JSON::stringify(host->llm_chats());
	const String subagents_signature = JSON::stringify(host->llm_subagents(host->chat_active_id()));
	const String team_signature = JSON::stringify(host->team_policy_state()) + "|" +
			JSON::stringify(host->chat_team_roles(host->chat_active_id()));
	const String work_mode_signature = JSON::stringify(host->work_mode_state());
	const String tier_signature = String(p_snapshot.get("tier", "read-only"));
	const String signature = vformat("%s|%d|%d|%d|%d|%d|%s|%s|%s|%d|%d|%d|%s|%s|%s|%s|%s|%s|%s|%s",
			String(llm_state.get("phase", "")),
			int(llm_state.get("step_count", 0)),
			int(llm_state.get("tool_call_count", 0)),
			String(llm_state.get("assistant_text", "")).length(),
			int(llm_state.get("messages", 0)),
			int(llm_state.get("retry_count", 0)),
			String(llm_state.get("status", "")),
			String(llm_state.get("chat_id", "")),
			JSON::stringify(llm_state.get("pending_approval", Dictionary())),
			int(context_state.get("used_tokens", 0)),
			int(context_state.get("dropped_messages", 0)),
			int(context_state.get("budget_tokens", 0)),
			JSON::stringify(cards),
			JSON::stringify(llm_state.get("trace", Array())),
			JSON::stringify(llm_state.get("cost", Dictionary())),
			JSON::stringify(pending_approvals),
			chats_signature,
			team_signature,
			subagents_signature,
			work_mode_signature) + "|" + tier_signature;
	const uint64_t calls = uint64_t(int64_t(p_snapshot.get("call_count", 0)));
	const Variant task_value = p_snapshot.get("task", Variant());
	const String task_signature = task_value.get_type() == Variant::DICTIONARY ? JSON::stringify(task_value) : String();
	if (has_snapshot && calls == shown_calls && signature == last_llm_signature && task_signature == last_task_signature) {
		return;
	}
	has_snapshot = true;
	shown_calls = calls;
	last_llm_signature = signature;
	last_task_signature = task_signature;

	const String mode = p_snapshot.get("mode", "unknown");
	const String mode_label = mode == "editor" ? String::utf8("编辑器") : mode == "game" ? String::utf8("游戏") : String::utf8("未知模式");
	const Variant work_mode_value = p_snapshot.get("work_mode", Variant());
	String work_mode_label = String::utf8("项目策略");
	if (work_mode_value.get_type() == Variant::DICTIONARY) {
		work_mode_label = String(Dictionary(work_mode_value).get("label", work_mode_label));
	}
	status_label->set_text(vformat(String::utf8("● 在线 · %s · %s"), mode_label, work_mode_label));
	status_label->add_theme_color_override("font_color", Color(0.48f, 0.84f, 0.60f));
	const Variant tools_value = p_snapshot.get("tools", Variant());
	if (tools_value.get_type() == Variant::ARRAY) {
		const Array tools = tools_value;
		tools_label->set_text(vformat(String::utf8("工具 %d"), tools.size()));
	}
	_refresh_tier_button(tier_signature);
	if (work_mode_badge != nullptr && work_mode_value.get_type() == Variant::DICTIONARY) {
		const Dictionary work_mode_info = work_mode_value;
		const String label = String(work_mode_info.get("label", String::utf8("项目策略")));
		work_mode_badge->set_text(label);
		const String description = String(work_mode_info.get("description", ""));
		work_mode_badge->set_tooltip_text(description.is_empty() ? label : description);
	}

	_render_chat(host);
	_render_workbench_context(host);
	_render_approvals(host);
	_render_resources(host);
	_render_subagents(host);
	_render_context(host);
	if (task_value.get_type() == Variant::DICTIONARY) {
		const Dictionary task = task_value;
		_render_tasks(task);
	} else {
		_render_tasks(Dictionary());
	}

	if (activity_view != nullptr) {
		activity_view->clear();
		activity_lines.clear();
		const Array trace = llm_state.get("trace", Array());
		const Dictionary cost = llm_state.get("cost", Dictionary());
		if (!trace.is_empty()) {
			activity_view->add_text(vformat(String::utf8("逐轮轨迹 · %d 轮 · 词元 %d/%d · 成本 %.6f 美元\n"),
					trace.size(), int(cost.get("prompt_tokens", 0)), int(cost.get("completion_tokens", 0)),
					double(cost.get("cost_usd", 0.0))));
			for (int i = 0; i < trace.size(); i++) {
				if (trace[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary entry = trace[i];
				activity_view->add_text(vformat(String::utf8("  第%d轮 · %s · %d/%d 词元 · 工具%d · %d 毫秒 · %.6f 美元\n"),
						int(entry.get("round", i + 1)), _status_label(String(entry.get("status", "?"))),
						int(entry.get("prompt_tokens", 0)), int(entry.get("completion_tokens", 0)),
						int(entry.get("tool_calls", 0)), int(entry.get("latency_ms", 0)),
						double(entry.get("cost_usd", 0.0))));
			}
			activity_view->add_text("\n");
		}
		const Array recent_calls = host->get_recent_calls(64, host->chat_active_id());
		activity_view->add_text(vformat(String::utf8("%s · 调用 %d · 最近 %d\n\n"),
				_session_display_label(String(p_snapshot.get("session_id", "?"))), int(p_snapshot.get("call_count", 0)), recent_calls.size()));
		if (!recent_calls.is_empty()) {
			for (int i = 0; i < recent_calls.size(); i++) {
				if (recent_calls[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary call = recent_calls[i];
				const String call_id = String(call.get("call_id", ""));
				const String external_call_id = String(call.get("external_call_id", ""));
				const int line_start = activity_view->get_line_count();
				const String display_id = external_call_id.is_empty() ? call_id : external_call_id;
				const String code = String(call.get("code", ""));
				activity_view->push_color(bool(call.get("ok", false)) ? Color(0.5f, 0.9f, 0.5f) : Color(1, 0.5f, 0.5f));
				activity_view->add_text(vformat(String::utf8("%s · %s · %s · %s · %d 毫秒\n"),
						display_id.is_empty() ? String("-") : display_id,
						String(call.get("name", "?")),
						bool(call.get("ok", false)) ? String::utf8("成功") : String::utf8("失败"),
						code.is_empty() || code == "ok" ? String("-") : code,
						int64_t(call.get("elapsed_ms", 0))));
				activity_view->pop();
				const String args_preview = String(call.get("args_preview", ""));
				if (!args_preview.is_empty()) {
					activity_view->add_text(args_preview + "\n");
				}
				const String message = _error_message_label(String(call.get("message", "")));
				if (!message.is_empty()) {
					activity_view->add_text(message + "\n");
				}
				activity_view->add_text("\n");
				if (!call_id.is_empty()) {
					activity_lines[call_id] = line_start;
				}
				if (!external_call_id.is_empty()) {
					activity_lines[external_call_id] = line_start;
				}
			}
		} else {
			activity_view->add_text(String::utf8("还没有工具调用。\n\n"));
		}
		const Variant runtime_value = p_snapshot.get("runtime", Variant());
		if (runtime_value.get_type() == Variant::DICTIONARY) {
			const Dictionary runtime = runtime_value;
			const Variant runs_value = runtime.get("runs", Variant());
			if (runs_value.get_type() == Variant::ARRAY) {
				const Array runs = runs_value;
				for (int i = 0; i < runs.size(); i++) {
					const Dictionary run = runs[i];
					activity_view->push_color(Color(0.6f, 0.8f, 1.0f));
					activity_view->add_text(vformat(String::utf8("运行 %s · %s · 进程 %d\n"),
							String(run.get("run_id", "?")),
							_status_label(String(run.get("status", "?"))),
							int(run.get("pid", 0))));
					activity_view->pop();
				}
			}
		}
	}
	_update_workbench_surface(host, p_snapshot, task_value);
}

} // namespace agent

#endif // TOOLS_ENABLED
