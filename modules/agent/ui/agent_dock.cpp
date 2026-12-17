#include "ui/agent_dock.h"

#ifdef TOOLS_ENABLED

#include "agent_host.h"
#include "llm/message_content_util.h"
#include "core/agent_prompt.h"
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
#include "core/string/translation_server.h"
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
#include "editor/gui/editor_bottom_panel.h"
#include "editor/inspector/editor_inspector.h"
#include "editor/inspector/editor_property_name_processor.h"
#include "editor/inspector/editor_resource_picker.h"
#include "editor/script/script_editor_base.h"
#include "editor/script/script_editor_plugin.h"
#include "editor/settings/editor_settings.h"
#include "editor/themes/editor_atmosphere.h"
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
#include "scene/gui/margin_container.h"
#include "scene/gui/menu_button.h"
#include "scene/gui/option_button.h"
#include "scene/gui/panel.h"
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
#include "scene/main/canvas_layer.h"
#include "scene/resources/animation.h"
#include "scene/resources/gradient.h"
#include "scene/resources/gradient_texture.h"
#include "scene/resources/image_texture.h"
#include "scene/resources/style_box_flat.h"
#include "scene/resources/theme.h"
#include "servers/audio/audio_server.h"
#include "servers/display/display_server.h"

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
	// The slash menu owns Arrow/Enter/Escape while it is open. The composer
	// still owns plain typing, so the dock only sees keys it asked to intercept.
	Callable command_callable;

public:
	void set_command_callable(const Callable &p_callable) {
		command_callable = p_callable;
	}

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
		if (command_callable.is_valid() && bool(command_callable.call(p_event))) {
			accept_event();
			return;
		}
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


static String _shorten(const String &p_text, int p_limit) {
	if (p_text.length() <= p_limit) {
		return p_text;
	}
	return p_text.substr(0, p_limit) + TTR("...");
}

// dsh keeps the token cost compact enough to sit in one message header row.
static String _format_token_count(int p_tokens) {
	if (p_tokens >= 1000000) {
		return vformat("%.1fM", p_tokens / 1000000.0);
	}
	if (p_tokens >= 1000) {
		return vformat("%.1fk", p_tokens / 1000.0);
	}
	return itos(p_tokens);
}

// Same clock the transcript chrome shows: local wall time, minutes only.
static String _format_message_clock(double p_unix_time) {
	if (p_unix_time <= 0.0 || Time::get_singleton() == nullptr) {
		return String();
	}
	const Dictionary datetime = Time::get_singleton()->get_datetime_dict_from_unix_time((int64_t)p_unix_time);
	return vformat("%02d:%02d", int(datetime.get("hour", 0)), int(datetime.get("minute", 0)));
}

// Team members receive a long role brief followed by the actual delegated task.
// The dock should show the task/result, not the repeated role boilerplate.
static String _team_task_tail(const String &p_task) {
	const String marker = TTR("Task:\n");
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

// A running turn's elapsed time: dsh updates it every whole second, and switches
// to minutes once the wait passes a minute.
static String _run_elapsed_label(uint64_t p_ms) {
	const uint64_t seconds = p_ms / 1000;
	if (seconds < 60) {
		return vformat("%ds", int(seconds));
	}
	return vformat("%dm %02ds", int(seconds / 60), int(seconds % 60));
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
		return TTR("Chat ") + id.substr(1);
	}
	return id.is_empty() ? TTR("Chat") : TTR("Chat ") + id;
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
		return TTR("Stopped: repair budget exhausted");
	}
	if (p_status == "max_steps") {
		return TTR("Stopped: step limit reached");
	}
	return String();
}

String AgentDock::_role_label(const String &p_role) {
	if (p_role == "viewer") {
		return TTR("Inspector Role");
	}
	if (p_role == "orchestrator") {
		return TTR("Orchestrator");
	}
	if (p_role == "engine-core") {
		return TTR("Engine Core");
	}
	if (p_role == "renderer") {
		return TTR("Rendering");
	}
	if (p_role == "physics") {
		return TTR("Physics");
	}
	if (p_role == "build") {
		return TTR("Build");
	}
	if (p_role == "module") {
		return TTR("Modules");
	}
	if (p_role == "patch-docs") {
		return TTR("Patch Docs");
	}
	if (p_role == "designer") {
		return TTR("Lead Designer");
	}
	if (p_role == "level") {
		return TTR("Level Designer");
	}
	if (p_role == "narrative") {
		return TTR("Narrative Designer");
	}
	if (p_role == "art") {
		return TTR("Art Lead");
	}
	if (p_role == "audio") {
		return TTR("Audio Designer");
	}
	if (p_role == "engineer") {
		return TTR("Lead Programmer");
	}
	if (p_role == "scene") {
		return TTR("Scene");
	}
	if (p_role == "script") {
		return TTR("Script");
	}
	if (p_role == "resource") {
		return TTR("Resource");
	}
	if (p_role == "ui") {
		return TTR("UI and UX Design");
	}
	if (p_role == "qa") {
		return TTR("QA");
	}
	if (p_role == "docs") {
		return TTR("Docs");
	}
	if (p_role == "combat") {
		return TTR("Combat Designer");
	}
	if (p_role == "numeric") {
		return TTR("Numeric Designer");
	}
	if (p_role == "concept") {
		return TTR("Concept Art");
	}
	if (p_role == "model-3d") {
		return TTR("3D Character");
	}
	if (p_role == "environment") {
		return TTR("3D Environment");
	}
	if (p_role == "animation") {
		return TTR("Animation");
	}
	if (p_role == "vfx") {
		return TTR("VFX");
	}
	if (p_role == "tech-art") {
		return TTR("Technical Art (TA)");
	}
	if (p_role == "performance") {
		return TTR("Performance and Compatibility QA");
	}
	if (p_role == "release") {
		return TTR("Build and Release");
	}
	if (p_role == "localization") {
		return TTR("Localization");
	}
	if (p_role == "program-lead") {
		return TTR("Lead Programmer");
	}
	if (p_role == "godot") {
		return TTR("Godot Game Development");
	}
	if (p_role == "engine-dev") {
		return TTR("Engine and Graphics Development");
	}
	if (p_role == "server") {
		return TTR("Server Development");
	}
	if (p_role == "admin") {
		return TTR("Admin");
	}
	if (p_role == "editor") {
		return TTR("Editor Role");
	}
	return p_role;
}

String AgentDock::_status_label(const String &p_status) {
	if (p_status == "queued") {
		return TTR("Queued");
	}
	if (p_status == "running") {
		return TTR("Running");
	}
	if (p_status == "planning") {
		return TTR("Planning");
	}
	if (p_status == "executing") {
		return TTR("Executing");
	}
	if (p_status == "verifying") {
		return TTR("Verifying");
	}
	if (p_status == "repairing") {
		return TTR("Repairing");
	}
	if (p_status == "streaming") {
		return TTR("Streaming");
	}
	if (p_status == "pausing") {
		return TTR("Pausing");
	}
	if (p_status == "paused") {
		return TTR("Paused");
	}
	if (p_status == "retrying") {
		return TTR("Retrying");
	}
	if (p_status == "rate_limited") {
		return TTR("Rate Limited");
	}
	if (p_status == "starting") {
		return TTR("Starting");
	}
	if (p_status == "exited") {
		return TTR("Exited");
	}
	if (p_status == "stopped") {
		return TTR("Stopped");
	}
	if (p_status == "done" || p_status == "ok" || p_status == "completed") {
		return TTR("Done");
	}
	if (p_status == "failed" || p_status == "error") {
		return TTR("Failed");
	}
	if (p_status == "timeout") {
		return TTR("Timed Out");
	}
	if (p_status == "cancelled") {
		return TTR("Cancelled");
	}
	if (p_status == "interrupted") {
		return TTR("Interrupted");
	}
	if (p_status == "waiting") {
		return TTR("Waiting");
	}
	if (p_status == "waiting_approval") {
		return TTR("Waiting for Approval");
	}
	if (p_status == "idle") {
		return TTR("Idle");
	}
	if (p_status == "pending") {
		return TTR("Pending");
	}
	if (p_status == "approved") {
		return TTR("Approved");
	}
	if (p_status == "rejected") {
		return TTR("Rejected");
	}
	if (p_status == "expired") {
		return TTR("Expired");
	}
	if (p_status == "skipped") {
		return TTR("Skipped");
	}
	if (p_status == "paused") {
		return TTR("Paused");
	}
	if (p_status == "blocked") {
		return TTR("Blocked");
	}
	if (p_status == "info") {
		return TTR("Info");
	}
	if (p_status == "unknown") {
		return TTR("Unknown");
	}
	return TTR("Unknown");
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
		return TTR("Message");
	}
	if (p_kind == "tool") {
		return TTR("Tool");
	}
	if (p_kind == "approval") {
		return TTR("Approval");
	}
	if (p_kind == "plan") {
		return TTR("Plan");
	}
	if (p_kind == "error") {
		return TTR("Error");
	}
	if (p_kind == "note") {
		return TTR("Info");
	}
	if (p_kind == "artifact") {
		return TTR("Artifact");
	}
	return TTR("Other");
}

// Compact names for the tool-run rows. Unknown tools keep their wire name so
// the user can still copy it into a bug report.
static String _tool_row_label(const String &p_tool) {
	const String tool = p_tool.to_lower();
	if (tool == "workspace.read" || tool == "workspace_read") {
		return TTR("Read File");
	}
	if (tool == "workspace.list" || tool == "workspace_list") {
		return TTR("List Directory");
	}
	if (tool == "workspace.apply_patch" || tool == "workspace_apply_patch") {
		return TTR("Apply Patch");
	}
	if (tool == "workspace.write" || tool == "workspace_write") {
		return TTR("Write File");
	}
	if (tool == "scene.mutate" || tool == "scene_mutate") {
		return TTR("Mutate Scene");
	}
	if (tool == "scene.query" || tool == "scene_query") {
		return TTR("Query Scene");
	}
	if (tool == "scene.list" || tool == "scene_list") {
		return TTR("List Scenes");
	}
	if (tool == "scene.batch" || tool == "scene_batch") {
		return TTR("Batch Scene");
	}
	if (tool == "scene.tree.get" || tool == "scene_tree_get") {
		return TTR("Read Scene");
	}
	if (tool == "scene.node.get" || tool == "scene_node_get") {
		return TTR("Read Node");
	}
	if (tool == "scene.node.find" || tool == "scene_node_find") {
		return TTR("Find Node");
	}
	if (tool == "task.plan" || tool == "task_plan") {
		return TTR("Update Plan");
	}
	if (tool == "task.verify" || tool == "task_verify") {
		return TTR("Verify Task");
	}
	if (tool == "runtime.play" || tool == "runtime_play") {
		return TTR("Run Playtest");
	}
	if (tool == "editor.scene.open" || tool == "editor_scene_open") {
		return TTR("Open Scene");
	}
	if (tool == "logs.read" || tool == "logs_read") {
		return TTR("Read Logs");
	}
	if (tool == "workspace.search" || tool == "workspace_search") {
		return TTR("Search Files");
	}
	if (tool == "workspace.edit" || tool == "workspace_edit") {
		return TTR("Edit File");
	}
	if (tool == "script.read" || tool == "script_read") {
		return TTR("Read Script");
	}
	if (tool == "script.write" || tool == "script_write") {
		return TTR("Write Script");
	}
	if (tool == "script.edit" || tool == "script_edit") {
		return TTR("Edit Script");
	}
	if (tool == "script.search" || tool == "script_search") {
		return TTR("Search Scripts");
	}
	if (tool == "editor.ui_query" || tool == "editor_ui_query" || tool == "editor.ui.query") {
		return TTR("Inspect Editor");
	}
	if (tool == "editor.ui.snapshot" || tool == "editor_ui_snapshot") {
		return TTR("Snapshot Editor");
	}
	if (tool == "editor.ui_edit" || tool == "editor_ui_edit" ||
			tool == "editor.ui_act" || tool == "editor_ui_act") {
		return TTR("Operate Editor");
	}
	if (tool == "editor.view" || tool == "editor_view") {
		return TTR("View Editor");
	}
	if (tool == "resource.query" || tool == "resource_query") {
		return TTR("Query Resource");
	}
	if (tool == "resource.list" || tool == "resource_list") {
		return TTR("List Resources");
	}
	if (tool == "resource.get" || tool == "resource_get") {
		return TTR("Read Resource");
	}
	if (tool == "project.get" || tool == "project_get") {
		return TTR("Read Project");
	}
	if (tool == "project.query" || tool == "project_query") {
		return TTR("Query Project");
	}
	if (tool == "engine.object" || tool == "engine_object") {
		return TTR("Inspect Object");
	}
	if (tool == "logs.query" || tool == "logs_query") {
		return TTR("Query Logs");
	}
	if (tool == "font.query" || tool == "font_query") {
		return TTR("Query Fonts");
	}
	if (tool == "font.list" || tool == "font_list") {
		return TTR("List Fonts");
	}
	if (tool == "asset.query" || tool == "asset_query") {
		return TTR("Query Assets");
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

static void _append_readable_arg_lines(const Dictionary &p_args, const String &p_prefix, PackedStringArray &r_lines, int p_depth) {
	const Array keys = p_args.keys();
	for (int i = 0; i < keys.size(); i++) {
		const String key = String(keys[i]);
		const String name = p_prefix.is_empty() ? key : p_prefix + "." + key;
		const Variant value = p_args[keys[i]];
		const Variant::Type type = value.get_type();
		if (type == Variant::DICTIONARY) {
			const Dictionary nested = value;
			if (nested.is_empty()) {
				r_lines.push_back(name + ": {}");
			} else if (p_depth < 2) {
				_append_readable_arg_lines(nested, name, r_lines, p_depth + 1);
			} else {
				r_lines.push_back(name + ": " + vformat(TTR("%d fields"), nested.size()));
			}
		} else if (type == Variant::ARRAY) {
			const Array array = value;
			if (array.is_empty()) {
				r_lines.push_back(name + ": []");
				continue;
			}
			PackedStringArray parts;
			for (int j = 0; j < array.size() && j < 4; j++) {
				const Variant &item = array[j];
				parts.push_back(item.get_type() == Variant::ARRAY || item.get_type() == Variant::DICTIONARY
						? String::utf8("…")
						: String(item));
			}
			String value_text = String(", ").join(parts);
			if (array.size() > 4) {
				value_text += String::utf8(" …");
			}
			r_lines.push_back(name + ": " + value_text);
		} else if (type == Variant::NIL) {
			r_lines.push_back(name + ": " + TTR("none"));
		} else {
			String value_text = String(value);
			if (type == Variant::FLOAT) {
				const double d = value;
				if (Math::is_equal_approx(d, Math::round(d))) {
					value_text = itos(int64_t(Math::round(d)));
				}
			}
			r_lines.push_back(name + ": " + value_text);
		}
	}
}

static String _format_tool_args_readable(const Dictionary &p_args) {
	PackedStringArray lines;
	_append_readable_arg_lines(p_args, String(), lines, 0);
	return String("\n").join(lines);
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
			tool == "scene.list" || tool == "scene_list" ||
			tool == "editor.ui_query" || tool == "editor_ui_query" ||
			tool == "editor.ui.snapshot" || tool == "editor_ui_snapshot" ||
			tool == "editor.ui.query" || tool == "ui.query" || tool == "ui_query" ||
			tool == "font.query" || tool == "font_query" ||
			tool == "video.query" || tool == "video_query" ||
			tool == "resource.get" || tool == "resource_get" ||
			tool == "resource.list" || tool == "resource_list" ||
			tool == "resource.query" || tool == "resource_query" ||
			tool == "script.read" || tool == "script_read" ||
			tool == "script.search" || tool == "script_search" ||
			tool == "project.get" || tool == "project_get" ||
			tool == "project.query" || tool == "project_query" ||
			tool == "engine.object" || tool == "engine_object" ||
			tool == "logs.query" || tool == "logs_query" ||
			tool == "font.list" || tool == "font_list" ||
			tool == "font.query" || tool == "font_query" ||
			tool == "asset.query" || tool == "asset_query" ||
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

// dsh summarizes a run of calls with a category sentence instead of the wire
// names, because a header is skimmed, not read. The engine needs two categories
// dsh never had: browsing the editor and operating it — in a game task that is
// most of what actually happens.
static String _tool_category(const String &p_tool) {
	const String tool = p_tool.to_lower().replace(".", "_");
	if (tool == "editor_ui_query" || tool == "editor_ui_snapshot" || tool == "ui_query" ||
			tool == "scene_query" || tool == "scene_tree_get" || tool == "scene_node_get" ||
			tool == "scene_node_find" || tool == "editor_view") {
		return "inspect";
	}
	if (tool == "editor_ui_edit" || tool == "editor_ui_act" || tool == "ui_edit" || tool == "ui_act") {
		return "operate";
	}
	if (tool == "scene_mutate" || tool == "scene_batch" || tool == "scene_node_set") {
		return "scene";
	}
	if (tool == "runtime_play") {
		return "play";
	}
	if (tool == "workspace_read" || tool == "script_read" || tool == "resource_read" ||
			tool == "logs_read" || tool == "file_read") {
		return "read";
	}
	if (tool == "workspace_list" || tool == "workspace_search" || tool == "script_search" ||
			tool == "scene_list" || tool == "resource_list") {
		return "search";
	}
	if (tool == "workspace_write" || tool == "script_write" || tool == "file_write") {
		return "write";
	}
	if (tool == "workspace_apply_patch" || tool == "workspace_edit" || tool == "script_edit") {
		return "edit";
	}
	if (tool == "task_plan") {
		return "plan";
	}
	if (tool == "task_verify") {
		return "verify";
	}
	return "tools";
}

static String _tool_category_phrase(const String &p_category, bool p_running) {
	if (p_category == "inspect") {
		return p_running ? "Inspecting editor" : "Inspected editor";
	}
	if (p_category == "operate") {
		return p_running ? "Operating editor" : "Operated editor";
	}
	if (p_category == "scene") {
		return p_running ? "Editing scene" : "Edited scene";
	}
	if (p_category == "play") {
		return p_running ? "Running the game" : "Ran the game";
	}
	if (p_category == "read") {
		return p_running ? "Reading files" : "Read files";
	}
	if (p_category == "search") {
		return p_running ? "Searching project" : "Searched project";
	}
	if (p_category == "write") {
		return p_running ? "Writing files" : "Wrote files";
	}
	if (p_category == "edit") {
		return p_running ? "Editing files" : "Edited files";
	}
	if (p_category == "plan") {
		return p_running ? "Updating plan" : "Updated plan";
	}
	if (p_category == "verify") {
		return p_running ? "Verifying result" : "Verified result";
	}
	return p_running ? "Calling tools" : "Called tools";
}

static String _lower_first_letter(const String &p_text) {
	if (p_text.is_empty()) {
		return p_text;
	}
	return p_text.substr(0, 1).to_lower() + p_text.substr(1);
}

// "Read files and searched project": dsh joins the busiest categories, lowercases
// the tail, and stops at three plus "and more".
static String _tool_category_summary(const Dictionary &p_counts, const Array &p_order) {
	Vector<String> cats;
	for (int i = 0; i < p_order.size(); i++) {
		cats.push_back(String(p_order[i]));
	}
	for (int i = 1; i < cats.size(); i++) {
		for (int j = i; j > 0; j--) {
			const int left = int(p_counts.get(cats[j - 1], 0));
			const int right = int(p_counts.get(cats[j], 0));
			if (left >= right) {
				break;
			}
			const String tmp = cats[j - 1];
			cats.write[j - 1] = cats[j];
			cats.write[j] = tmp;
		}
	}
	String out;
	const int limit = MIN(3, cats.size());
	for (int i = 0; i < limit; i++) {
		const String phrase = _tool_category_phrase(cats[i], false);
		if (i == 0) {
			out = phrase;
		} else if (i == limit - 1 && limit == 2) {
			out += " and " + _lower_first_letter(phrase);
		} else {
			out += ", " + _lower_first_letter(phrase);
		}
	}
	if (cats.size() > 3) {
		out += " and more";
	}
	return out;
}

static String _tool_row_icon(const String &p_status) {
	if (p_status == "ok" || p_status == "done" || p_status == "approved") {
		return String::utf8("✓");
	}
	if (p_status == "failed" || p_status == "rejected" || p_status == "expired") {
		return String::utf8("✕");
	}
	if (p_status == "pending" || p_status == "running" || p_status == "streaming") {
		return TTR("...");
	}
	return String::utf8("·");
}

static String _provider_display_label(const String &p_provider) {
	if (p_provider.is_empty() || p_provider == "custom") {
		return TTR("Custom Endpoint");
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
	const String translated = TTR(p_message);
	if (translated != p_message) {
		return translated;
	}
	if (p_message.begins_with("LLM budget exhausted")) {
		return TTR("Model budget is exhausted; raise the budget or start a new chat");
	}
	if (_has_cjk(p_message)) {
		return p_message;
	}
	return TTR("Operation failed; check the run log");
}

static String _context_reason_label(const String &p_kind) {
	if (p_kind == "system_truncated") {
		return TTR("System prompt truncated");
	}
	if (p_kind == "newest_turn_truncated") {
		return TTR("Newest turn truncated");
	}
	if (p_kind == "context_budget") {
		return TTR("Context budget");
	}
	if (p_kind == "truncated_turn") {
		return TTR("Turn truncated");
	}
	return TTR("Context adjusted");
}

static String _context_reason_detail(const String &p_kind, const String &p_detail) {
	if (p_kind == "system_truncated" && p_detail == "editor snapshot was shortened to fit the context budget") {
		return TTR("Editor snapshot was shortened to fit the context budget");
	}
	if (p_kind == "newest_turn_truncated" && p_detail == "the newest turn alone exceeded the budget and was shortened") {
		return TTR("The newest turn alone exceeded the budget and was shortened");
	}
	if (p_kind == "context_budget" && p_detail == "oldest turns omitted") {
		return TTR("Oldest turns omitted");
	}
	if (p_kind == "truncated_turn" && p_detail == "tool output or assistant text was shortened") {
		return TTR("Tool output or assistant text was shortened");
	}
	return TTR("Context was adjusted automatically");
}

static String _resource_kind_label(const String &p_kind) {
	if (p_kind == "scene") {
		return TTR("Scene");
	}
	if (p_kind == "script") {
		return TTR("Script");
	}
	if (p_kind == "image") {
		return TTR("Image");
	}
	if (p_kind == "resource") {
		return TTR("Resource");
	}
	if (p_kind == "file") {
		return TTR("File");
	}
	return TTR("Resource");
}

static String _resource_action_label(const String &p_action) {
	if (p_action == "open") {
		return TTR("Open");
	}
	if (p_action == "read") {
		return TTR("Read");
	}
	if (p_action == "write") {
		return TTR("Write");
	}
	if (p_action == "use") {
		return TTR("Use");
	}
	return TTR("Use");
}

static String _severity_label(const String &p_severity) {
	if (p_severity == "error") {
		return TTR("Error");
	}
	if (p_severity == "warning") {
		return TTR("Warning");
	}
	if (p_severity == "info") {
		return TTR("Info");
	}
	return TTR("Info");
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
		return Color(0.20f, 0.135f, 0.14f);
	}
	if (p_kind == "tool") {
		// Tool calls sit inline in the conversation; keep the surface neutral so
		// a long run of successful calls does not turn the thread green.
		return Color(0.132f, 0.142f, 0.158f);
	}
	if (p_status == "ok" || p_status == "approved" || p_status == "done") {
		return Color(0.125f, 0.175f, 0.145f);
	}
	if (p_kind == "approval") {
		return Color(0.205f, 0.178f, 0.115f);
	}
	if (p_kind == "plan") {
		return Color(0.125f, 0.155f, 0.195f);
	}
	if (p_kind == "note") {
		return Color(0.152f, 0.155f, 0.165f);
	}
	return Color(0.142f, 0.152f, 0.170f);
}

// The dock sits inside the editor, so its base surfaces follow the editor's
// neutral dark gray instead of a saturated navy. Accent color is reserved for
// the current action and live state, not for every surface at once.
static const Color kAgentBg(0.094f, 0.101f, 0.114f);
static const Color kAgentPanel(0.118f, 0.126f, 0.141f);
static const Color kAgentPanel2(0.146f, 0.156f, 0.174f);
static const Color kAgentBorder(0.224f, 0.238f, 0.263f);
static const Color kAgentText(0.905f, 0.914f, 0.933f);
static const Color kAgentMuted(0.615f, 0.647f, 0.705f);
static const Color kAgentAccent(0.392f, 0.654f, 1.0f);

// Right-dock sizing mirrors the approved single-scheme prototype: default
// 424px, draggable between 360 and 520px, double-click to reset.
static const int kAgentDockWidthMin = 360;
static const int kAgentDockWidthMax = 520;
static const int kAgentDockWidthDefault = 424;

// Drawn on the dock's left edge. The editor's native split dragger also works,
// but this handle gives a predictable hit target plus double-click reset.
class AgentDockResizeHandle : public Control {
public:
	bool hovered = false;
	bool dragging = false;

	void _notification(int p_what) {
		if (p_what == NOTIFICATION_DRAW) {
			const Color line = dragging ? kAgentAccent
					: (hovered ? Color(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 0.82f)
							: Color(kAgentBorder.r, kAgentBorder.g, kAgentBorder.b, 0.72f));
			const float width = dragging ? 3.0f : (hovered ? 2.0f : 1.0f);
			draw_rect(Rect2(0, 0, width, get_size().y), line);
			if (hovered || dragging) {
				const float cy = get_size().y * 0.5f;
				draw_rect(Rect2(1, cy - 18, width, 36), Color(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 0.28f));
			}
		} else if (p_what == NOTIFICATION_MOUSE_ENTER) {
			hovered = true;
			queue_redraw();
		} else if (p_what == NOTIFICATION_MOUSE_EXIT) {
			if (!dragging) {
				hovered = false;
				queue_redraw();
			}
		}
	}
};

// dsh fades the edges of a clamped process group instead of cutting the last
// row mid-glyph. A dark shadow gradient reads as a fade on every dock theme;
// matching the panel color exactly would only work on one of them.
static Ref<Texture2D> _tool_group_fade_texture(bool p_top) {
	Ref<Gradient> gradient;
	gradient.instantiate();
	PackedFloat32Array offsets;
	offsets.push_back(0.0f);
	offsets.push_back(1.0f);
	PackedColorArray colors;
	const Color clear(0.0f, 0.0f, 0.0f, 0.0f);
	const Color solid(0.0f, 0.0f, 0.0f, 0.55f);
	if (p_top) {
		colors.push_back(solid);
		colors.push_back(clear);
	} else {
		colors.push_back(clear);
		colors.push_back(solid);
	}
	gradient->set_offsets(offsets);
	gradient->set_colors(colors);
	Ref<GradientTexture2D> texture;
	texture.instantiate();
	texture->set_gradient(gradient);
	texture->set_width(8);
	texture->set_height(32);
	texture->set_fill_from(Vector2(0, 0));
	texture->set_fill_to(Vector2(0, 1));
	return texture;
}

// The atmosphere themes keep the neutral editor surfaces readable while also
// changing the shape language and animated art. Graphite is the same static
// dock users already know; sakura is the legacy id for the anime theme.
static const char *kAgentThemeIds[] = { "graphite", "starry", "ocean", "sakura" };

static int _agent_theme_index(const String &p_id) {
	for (int i = 0; i < 4; i++) {
		if (p_id == kAgentThemeIds[i]) {
			return i;
		}
	}
	return 0;
}

static String _agent_theme_id(int p_index) {
	return kAgentThemeIds[CLAMP(p_index, 0, 3)];
}

// Semantic colors from the cockpit mockup. The empty state and composer use
// them to break up the neutral editor chrome; they are deliberately brighter
// than the panel surfaces so a glance finds the next action.
static const Color kAgentAmber(0.93f, 0.69f, 0.28f);
static const Color kAgentGreen(0.36f, 0.80f, 0.52f);
static const Color kAgentPurple(0.67f, 0.54f, 1.0f);
static const Color kAgentRed(0.95f, 0.45f, 0.45f);

static Color _agent_tinted_surface(const Color &p_accent, float p_strength = 0.10f) {
	const String style = EditorAtmosphere::current_style();
	if (style != "graphite") {
		const EditorAtmosphere::Palette palette = EditorAtmosphere::get_palette(style);
		// Cards are neutral surfaces with a faint accent temperature, not
		// colored glass. One accent is enough; the icon and label carry meaning.
		return palette.surface_alt.lerp(p_accent, MIN(p_strength, 0.24f));
	}
	return Color(0.118f + p_accent.r * p_strength * 0.45f,
			0.126f + p_accent.g * p_strength * 0.45f,
			0.141f + p_accent.b * p_strength * 0.45f);
}

static Color _agent_tinted_border(const Color &p_accent, float p_alpha = 0.55f) {
	return Color(p_accent.r, p_accent.g, p_accent.b, p_alpha);
}

// Card, chip and bubble accents follow the editor atmosphere. Semantic status
// colors stay visible, but they are mixed into the theme surface instead of
// becoming a flat gray block that ignores the rest of the editor.
static Color _agent_chip_accent(int p_index) {
	static const Color defaults[] = { kAgentAccent, kAgentAmber, kAgentGreen, kAgentPurple };
	const int index = CLAMP(p_index, 0, 3);
	const String style = EditorAtmosphere::current_style();
	if (style == "graphite") {
		return defaults[index];
	}
	const EditorAtmosphere::Palette palette = EditorAtmosphere::get_palette(style);
	const Color base = style == "sakura" ? palette.glow : palette.accent;
	switch (index) {
		case 0:
			return base;
		case 1:
			return base.lerp(Color(1, 1, 1), 0.16f);
		case 2:
			return base.lerp(palette.border, 0.28f);
		default:
			return base.lerp(Color(1, 1, 1), 0.28f);
	}
}

static Color _agent_card_surface(const String &p_kind, const String &p_status) {
	const Color neutral = _card_color(p_kind, p_status);
	const String style = EditorAtmosphere::current_style();
	if (style == "graphite") {
		return neutral;
	}
	const EditorAtmosphere::Palette palette = EditorAtmosphere::get_palette(style);
	const bool quiet = p_kind == "tool" || p_kind == "note";
	Color surface = quiet ? palette.surface_alt : palette.surface_alt.lerp(palette.surface, 0.35f);
	// Keep most of the neutral card tone; status is a small temperature shift,
	// not a different colored sticky note for every message kind.
	const float neutral_mix = style == "sakura" ? 0.58f : 0.52f;
	Color tinted = surface.lerp(neutral, neutral_mix);
	if (p_status == "failed" || p_status == "rejected" || p_status == "expired" || p_kind == "error") {
		tinted = surface.lerp(kAgentRed, 0.14f);
	} else if (p_status == "ok" || p_status == "approved" || p_status == "done") {
		tinted = surface.lerp(kAgentGreen, 0.10f);
	} else if (p_kind == "approval") {
		tinted = surface.lerp(kAgentAmber, 0.14f);
	}
	tinted.a = 1.0f;
	return tinted;
}

static Color _agent_user_surface() {
	const String style = EditorAtmosphere::current_style();
	if (style == "graphite") {
		return Color(0.172f, 0.270f, 0.415f);
	}
	const EditorAtmosphere::Palette palette = EditorAtmosphere::get_palette(style);
	Color surface = palette.surface_alt.lerp(palette.accent, 0.22f);
	surface.a = 1.0f;
	return surface;
}

static Ref<StyleBoxFlat> _agent_stylebox(const Color &p_bg, const Color &p_border, int p_radius = 8,
		int p_margin = 10, int p_border_width = 1) {
	Ref<StyleBoxFlat> style;
	style.instantiate();
	style->set_bg_color(p_bg);
	style->set_border_width_all(p_border_width);
	style->set_border_color(p_border);
	const String atmosphere = EditorAtmosphere::current_style();
	if (atmosphere == "ocean") {
		p_radius = MIN(p_radius, 6);
	} else if (atmosphere == "sakura") {
		// Anime panels are cut paper: no rounding, even when a call site asked
		// for the generic soft card radius.
		p_radius = 0;
	}
	style->set_corner_radius_all(p_radius);
	style->set_content_margin_all(p_margin);
	return style;
}

// Conversation bubbles are the one surface that stays soft in every atmosphere.
// The cut-paper rule belongs to panels and tool cards; applying it to a chat
// message turns the transcript into a stack of hard rectangles.
static Ref<StyleBoxFlat> _agent_message_stylebox(const Color &p_bg, int p_radius = 11, int p_margin = 12) {
	Ref<StyleBoxFlat> style;
	style.instantiate();
	style->set_bg_color(p_bg);
	style->set_border_width_all(0);
	style->set_corner_radius_all(p_radius);
	style->set_content_margin_all(p_margin);
	return style;
}

// DSH's composer and model menu are built from quiet, borderless rows: the
// surface supplies the card, a row only lights up under the pointer. Keeping
// that vocabulary in one helper is what stops the picker from drifting back
// into a stack of native buttons with mismatched paddings.
static Ref<StyleBoxFlat> _agent_menu_row_style(const Color &p_bg, int p_radius = 9) {
	Ref<StyleBoxFlat> style = _agent_stylebox(p_bg, Color(0, 0, 0, 0), p_radius, 0, 0);
	return style;
}

static Button *_make_agent_menu_button(const Size2 &p_min_size, const Color &p_normal,
		const Color &p_hover, const Color &p_pressed) {
	Button *row = memnew(Button);
	row->set_text(String());
	row->set_flat(false);
	row->set_focus_mode(Control::FOCUS_ALL);
	row->set_custom_minimum_size(p_min_size);
	row->add_theme_style_override("normal", _agent_menu_row_style(p_normal));
	row->add_theme_style_override("hover", _agent_menu_row_style(p_hover));
	row->add_theme_style_override("pressed", _agent_menu_row_style(p_pressed));
	row->add_theme_style_override("focus", _agent_menu_row_style(Color(0, 0, 0, 0)));
	return row;
}

static HBoxContainer *_make_agent_menu_row_line(Button *p_row) {
	MarginContainer *pad = memnew(MarginContainer);
	pad->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	pad->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	pad->add_theme_constant_override("margin_left", 10);
	pad->add_theme_constant_override("margin_right", 8);
	p_row->add_child(pad);

	HBoxContainer *line = memnew(HBoxContainer);
	line->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	line->add_theme_constant_override("separation", 8);
	pad->add_child(line);
	return line;
}

static HBoxContainer *_make_workbench_row_line(Button *p_row) {
	HBoxContainer *line = memnew(HBoxContainer);
	line->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	line->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	line->add_theme_constant_override("separation", 7);
	p_row->add_child(line);
	return line;
}

static Button *_make_agent_menu_row(const String &p_title, const String &p_value, bool p_chevron, Label **r_value) {
	Button *row = _make_agent_menu_button(Size2(0, 40), Color(0, 0, 0, 0),
			Color(1, 1, 1, 0.055f), Color(1, 1, 1, 0.09f));
	HBoxContainer *line = _make_agent_menu_row_line(row);

	Label *title = memnew(Label);
	title->set_text(p_title);
	title->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	title->add_theme_font_size_override("font_size", 15);
	title->add_theme_color_override("font_color", kAgentText);
	line->add_child(title);

	Label *value = memnew(Label);
	value->set_text(p_value);
	value->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	value->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
	value->set_clip_text(true);
	value->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	value->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	value->add_theme_font_size_override("font_size", 14);
	value->add_theme_color_override("font_color", kAgentMuted);
	line->add_child(value);
	if (r_value != nullptr) {
		*r_value = value;
	}

	if (p_chevron) {
		Label *chevron = memnew(Label);
		chevron->set_text(String::utf8("›"));
		chevron->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		chevron->add_theme_font_size_override("font_size", 16);
		chevron->add_theme_color_override("font_color", kAgentMuted);
		line->add_child(chevron);
	}
	return row;
}

static Button *_make_agent_menu_model_row(const String &p_name, bool p_selected) {
	Button *row = memnew(Button);
	row->set_text(String());
	row->set_flat(false);
	row->set_focus_mode(Control::FOCUS_ALL);
	row->set_custom_minimum_size(Size2(0, 38));
	row->set_tooltip_text(p_name);
	// DSH's option row carries no selected fill: selection is signalled by the
	// 18px check on the right, and only the pointer paints a background.
	row->add_theme_style_override("normal", _agent_menu_row_style(Color(0, 0, 0, 0)));
	row->add_theme_style_override("hover", _agent_menu_row_style(Color(1, 1, 1, 0.065f)));
	row->add_theme_style_override("pressed", _agent_menu_row_style(Color(1, 1, 1, 0.10f)));
	row->add_theme_style_override("focus", _agent_menu_row_style(Color(0, 0, 0, 0)));

	MarginContainer *pad = memnew(MarginContainer);
	pad->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	pad->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	pad->add_theme_constant_override("margin_left", 8);
	pad->add_theme_constant_override("margin_right", 8);
	row->add_child(pad);

	HBoxContainer *line = memnew(HBoxContainer);
	line->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	line->add_theme_constant_override("separation", 8);
	pad->add_child(line);

	Label *name = memnew(Label);
	name->set_text(p_name);
	name->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	name->set_clip_text(true);
	name->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	name->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	name->add_theme_font_size_override("font_size", 15);
	name->add_theme_color_override("font_color", kAgentText);
	line->add_child(name);

	Label *check = memnew(Label);
	check->set_text(p_selected ? String::utf8("✓") : String());
	check->set_custom_minimum_size(Size2(18, 0));
	check->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	check->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	check->add_theme_font_size_override("font_size", 14);
	check->add_theme_color_override("font_color", kAgentText);
	line->add_child(check);
	return row;
}

static String _artifact_code_for_path(const String &p_path) {
	const String ext = p_path.get_extension().to_lower();
	if (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "webp" || ext == "svg") {
		return "IMG";
	}
	if (ext == "tscn" || ext == "scn") {
		return "SCN";
	}
	if (ext == "gd" || ext == "cs" || ext == "shader" || ext == "gdshader") {
		return "GD";
	}
	if (ext == "tres" || ext == "res") {
		return "RES";
	}
	if (ext == "txt" || ext == "md" || ext == "json" || ext == "cfg" || ext == "ini") {
		return "TXT";
	}
	return "FILE";
}

static Color _artifact_color_for_path(const String &p_path) {
	const String code = _artifact_code_for_path(p_path);
	if (code == "IMG") {
		return Color(0.94f, 0.58f, 0.78f);
	}
	if (code == "SCN") {
		return Color(0.70f, 0.58f, 1.0f);
	}
	if (code == "GD") {
		return Color(0.42f, 0.68f, 1.0f);
	}
	if (code == "RES") {
		return Color(0.92f, 0.72f, 0.36f);
	}
	if (code == "TXT") {
		return Color(0.42f, 0.82f, 0.74f);
	}
	return kAgentMuted;
}

static void _apply_artifact_badge(PanelContainer *p_badge, const String &p_path) {
	if (p_badge == nullptr) {
		return;
	}
	Label *label = p_badge->get_child_count() > 0
			? Object::cast_to<Label>(p_badge->get_child(0))
			: nullptr;
	if (label == nullptr) {
		label = memnew(Label);
		label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
		label->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
		label->add_theme_font_size_override("font_size", 12);
		p_badge->add_child(label);
	}
	const Color color = _artifact_color_for_path(p_path);
	label->set_text(_artifact_code_for_path(p_path));
	label->add_theme_color_override("font_color", Color(color.r, color.g, color.b, 0.95f));
	p_badge->set_custom_minimum_size(Size2(38, 19));
	p_badge->add_theme_style_override("panel",
			_agent_stylebox(Color(color.r, color.g, color.b, 0.12f),
					Color(color.r, color.g, color.b, 0.34f), 4, 4, 1));
}

static PanelContainer *_make_artifact_badge(const String &p_path) {
	PanelContainer *badge = memnew(PanelContainer);
	badge->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	_apply_artifact_badge(badge, p_path);
	return badge;
}

static String _reasoning_label(const String &p_effort) {
	const String effort = p_effort.strip_edges().to_lower();
	if (effort == "minimal") {
		return TTR("Minimal");
	}
	if (effort == "low") {
		return TTR("Low");
	}
	if (effort == "medium") {
		return TTR("Medium");
	}
	if (effort == "high") {
		return TTR("High");
	}
	if (effort == "xhigh") {
		return TTR("Extra high");
	}
	if (effort == "max") {
		return TTR("Max");
	}
	if (effort == "none" || effort == "off" || effort == "disabled") {
		return TTR("Off");
	}
	return TTR("Default");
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
		label->add_theme_font_size_override("font_size", 12);
		label->add_theme_color_override("font_color", color);
		pill->add_child(label);
	}
}

// A small repeated page intro. It gives non-chat tabs the same hierarchy as the
// conversation and team surfaces without adding another widget to every tab.
static PanelContainer *_make_page_header(const String &p_title, const String &p_subtitle, const String &p_key) {
	PanelContainer *panel = memnew(PanelContainer);
	panel->set_name("PageHeader_" + p_key);
	Ref<StyleBoxFlat> style = _agent_stylebox(kAgentPanel, kAgentAccent, 8, 12, 0);
	style->set_border_width(SIDE_LEFT, 3);
	style->set_content_margin(SIDE_TOP, 10);
	style->set_content_margin(SIDE_BOTTOM, 10);
	panel->add_theme_style_override("panel", style);

	VBoxContainer *box = memnew(VBoxContainer);
	box->set_name("PageHeaderBody");
	box->add_theme_constant_override("separation", 2);
	panel->add_child(box);

	Label *title = memnew(Label);
	title->set_name("PageTitle_" + p_key);
	title->set_text(p_title);
	title->add_theme_font_size_override("font_size", 17);
	title->add_theme_color_override("font_color", kAgentText);
	box->add_child(title);

	Label *subtitle = memnew(Label);
	subtitle->set_name("PageSubtitle_" + p_key);
	subtitle->set_text(p_subtitle);
	subtitle->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	subtitle->add_theme_font_size_override("font_size", 13);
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
	caption->add_theme_font_size_override("font_size", 12);
	caption->add_theme_color_override("font_color",
			Color(p_accent.r, p_accent.g, p_accent.b, 0.92f));
	row->add_child(caption);

	Label *value = memnew(Label);
	value->set_name(p_value_name);
	value->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	value->set_clip_text(true);
	value->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	value->add_theme_font_size_override("font_size", 13);
	value->add_theme_color_override("font_color", kAgentText);
	row->add_child(value);
	r_value = value;
	return chip;
}

static Ref<Theme> _make_agent_theme(const String &p_style_id = String()) {
	Ref<Theme> theme;
	theme.instantiate();

	theme->set_color("font_color", "Label", kAgentText);
	theme->set_font_size("font_size", "Label", 15);
	theme->set_color("font_shadow_color", "Label", Color(0, 0, 0, 0));

	Ref<StyleBoxFlat> button_normal = _agent_stylebox(kAgentPanel2, kAgentBorder, 6, 8, 1);
	Ref<StyleBoxFlat> button_hover = _agent_stylebox(Color(0.176f, 0.188f, 0.208f),
			Color(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 0.55f), 6, 8, 1);
	Ref<StyleBoxFlat> button_pressed = _agent_stylebox(Color(0.137f, 0.147f, 0.164f), kAgentAccent, 6, 8, 1);
	Ref<StyleBoxFlat> button_disabled = _agent_stylebox(Color(0.111f, 0.118f, 0.129f), Color(0.145f, 0.153f, 0.169f), 6, 8, 1);
	Ref<StyleBoxFlat> button_focus = _agent_stylebox(Color(0, 0, 0, 0), kAgentAccent, 6, 8, 1);
	theme->set_stylebox("normal", "Button", button_normal);
	theme->set_stylebox("hover", "Button", button_hover);
	theme->set_stylebox("pressed", "Button", button_pressed);
	theme->set_stylebox("disabled", "Button", button_disabled);
	theme->set_stylebox("focus", "Button", button_focus);
	theme->set_color("font_color", "Button", kAgentText);
	theme->set_color("font_hover_color", "Button", Color(1, 1, 1));
	theme->set_color("font_pressed_color", "Button", Color(1, 1, 1));
	theme->set_color("font_disabled_color", "Button", kAgentMuted);
	theme->set_font_size("font_size", "Button", 15);

	Ref<StyleBoxFlat> input_normal = _agent_stylebox(kAgentPanel2, kAgentBorder, 6, 9, 1);
	Ref<StyleBoxFlat> input_focus = _agent_stylebox(Color(0.137f, 0.147f, 0.164f),
			Color(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 0.7f), 6, 9, 1);
	theme->set_stylebox("normal", "LineEdit", input_normal);
	theme->set_stylebox("focus", "LineEdit", input_focus);
	theme->set_stylebox("read_only", "LineEdit", input_normal);
	theme->set_color("font_color", "LineEdit", kAgentText);
	theme->set_color("font_placeholder_color", "LineEdit", kAgentMuted);
	theme->set_color("caret_color", "LineEdit", kAgentAccent);
	theme->set_font_size("font_size", "LineEdit", 15);

	theme->set_stylebox("normal", "TextEdit", input_normal);
	theme->set_stylebox("focus", "TextEdit", input_focus);
	theme->set_color("font_color", "TextEdit", kAgentText);
	theme->set_color("font_placeholder_color", "TextEdit", kAgentMuted);
	theme->set_color("caret_color", "TextEdit", kAgentAccent);
	theme->set_font_size("font_size", "TextEdit", 15);

	theme->set_stylebox("panel", "PanelContainer", _agent_stylebox(kAgentPanel, kAgentBorder, 8, 10, 1));

	Ref<StyleBoxFlat> tab_panel = _agent_stylebox(kAgentBg, kAgentBorder, 0, 0, 1);
	tab_panel->set_border_width(SIDE_TOP, 0);
	tab_panel->set_border_width(SIDE_LEFT, 0);
	tab_panel->set_border_width(SIDE_RIGHT, 0);
	theme->set_stylebox("panel", "TabContainer", tab_panel);

	Ref<StyleBoxFlat> tab_selected = _agent_stylebox(kAgentPanel2, kAgentBorder, 6, 8, 1);
	tab_selected->set_border_width(SIDE_BOTTOM, 2);
	tab_selected->set_border_color(kAgentAccent);
	Ref<StyleBoxFlat> tab_unselected = _agent_stylebox(Color(0, 0, 0, 0), Color(0, 0, 0, 0), 6, 8, 0);
	Ref<StyleBoxFlat> tab_hovered = _agent_stylebox(Color(0.137f, 0.147f, 0.164f), kAgentBorder, 6, 8, 1);
	theme->set_stylebox("tab_selected", "TabContainer", tab_selected);
	theme->set_stylebox("tab_unselected", "TabContainer", tab_unselected);
	theme->set_stylebox("tab_hovered", "TabContainer", tab_hovered);
	theme->set_stylebox("tabbar_background", "TabContainer", _agent_stylebox(Color(0, 0, 0, 0), Color(0, 0, 0, 0), 0, 0, 0));
	theme->set_color("font_selected_color", "TabContainer", Color(1, 1, 1));
	theme->set_color("font_unselected_color", "TabContainer", kAgentMuted);
	theme->set_color("font_hovered_color", "TabContainer", kAgentText);
	theme->set_font_size("font_size", "TabContainer", 15);

	theme->set_stylebox("panel", "ItemList", _agent_stylebox(kAgentPanel, kAgentBorder, 8, 6, 1));
	theme->set_stylebox("selected", "ItemList", _agent_stylebox(kAgentPanel2, kAgentAccent, 6, 6, 1));
	theme->set_stylebox("selected_focus", "ItemList", _agent_stylebox(kAgentPanel2, kAgentAccent, 6, 6, 1));
	theme->set_stylebox("hovered", "ItemList", _agent_stylebox(Color(0.164f, 0.176f, 0.196f), kAgentBorder, 6, 6, 1));
	theme->set_color("font_color", "ItemList", kAgentText);
	theme->set_color("font_selected_color", "ItemList", Color(1, 1, 1));
	theme->set_font_size("font_size", "ItemList", 15);

	theme->set_color("default_color", "RichTextLabel", kAgentText);
	theme->set_font_size("normal_font_size", "RichTextLabel", 15);
	theme->set_stylebox("normal", "RichTextLabel", _agent_stylebox(kAgentBg, kAgentBorder, 8, 8, 1));

	theme->set_color("font_color", "CheckBox", kAgentText);
	theme->set_color("font_disabled_color", "CheckBox", kAgentMuted);
	theme->set_stylebox("separator", "HSeparator", _agent_stylebox(kAgentBorder, kAgentBorder, 0, 0, 0));
	theme->set_constant("separation", "HSeparator", 1);

	theme->set_color("title_color", "Window", kAgentText);
	theme->set_stylebox("panel", "PopupPanel", _agent_stylebox(kAgentPanel, kAgentBorder, 10, 8, 1));
	theme->set_stylebox("panel", "AcceptDialog", _agent_stylebox(kAgentPanel, kAgentBorder, 10, 10, 1));
	theme->set_color("font_color", "AcceptDialog", kAgentText);

	const String style_id = p_style_id.is_empty() ? EditorAtmosphere::current_style() :
			EditorAtmosphere::normalize_style(p_style_id);
	EditorAtmosphere::apply_to_theme(theme, style_id);
	if (style_id != "graphite") {
		const EditorAtmosphere::Palette palette = EditorAtmosphere::get_palette(style_id);
		theme->set_color("caret_color", "LineEdit", palette.accent);
		theme->set_color("caret_color", "TextEdit", palette.accent);
		theme->set_color("font_selected_color", "ItemList", Color(1, 1, 1));
		theme->set_color("font_selected_color", "TabContainer", Color(1, 1, 1));
	}
	return theme;
}

// The dock's animated atmosphere is deliberately a separate Control: it owns
// no layout and never takes input. The dock inserts it into the content stack
// after the page box, while the history drawer and native popups are added
// later and therefore stay above it.
class AgentAtmosphere : public Control {
public:
	enum Mode {
		MODE_NONE = 0,
		MODE_STARRY = 1,
		MODE_OCEAN = 2,
		MODE_SAKURA = 3,
	};

private:
	struct Star {
		Vector2 position;
		float phase = 0.0f;
		float speed = 1.0f;
		float radius = 1.0f;
		Color color;
	};
	struct Bubble {
		float x = 0.0f;
		float phase = 0.0f;
		float speed = 0.1f;
		float radius = 2.0f;
	};
	struct Petal {
		float x = 0.0f;
		float phase = 0.0f;
		float speed = 0.1f;
		float size = 4.0f;
	};

	int mode = MODE_NONE;
	float elapsed = 0.0f;
	Vector<Star> stars;
	Vector<Bubble> bubbles;
	Vector<Petal> petals;

	static float _hash01(int p_index, int p_salt) {
		return float(Math::fposmod(Math::sin(p_index * 12.9898f + p_salt * 78.233f) * 43758.5453f, 1.0f));
	}

	void _regenerate() {
		stars.clear();
		bubbles.clear();
		petals.clear();
		if (mode == MODE_STARRY) {
			const Color palette[4] = {
				Color(0.78f, 0.86f, 1.0f),
				Color(1.0f, 0.88f, 0.70f),
				Color(0.72f, 0.62f, 1.0f),
				Color(0.88f, 0.96f, 1.0f),
			};
			for (int i = 0; i < 48; i++) {
				Star star;
				star.position = Vector2(_hash01(i, 1), _hash01(i, 2));
				star.phase = _hash01(i, 3) * float(Math::TAU);
				star.speed = 0.45f + _hash01(i, 4) * 1.35f;
				star.radius = 0.5f + _hash01(i, 5) * 1.4f;
				star.color = palette[i % 4];
				stars.push_back(star);
			}
		} else if (mode == MODE_OCEAN) {
			for (int i = 0; i < 12; i++) {
				Bubble bubble;
				bubble.x = _hash01(i, 11);
				bubble.phase = _hash01(i, 12) * 1.3f;
				bubble.speed = 0.035f + _hash01(i, 13) * 0.085f;
				bubble.radius = 1.2f + _hash01(i, 14) * 3.4f;
				bubbles.push_back(bubble);
			}
		} else if (mode == MODE_SAKURA) {
			for (int i = 0; i < 18; i++) {
				Petal petal;
				petal.x = _hash01(i, 21);
				petal.phase = _hash01(i, 22) * 1.4f;
				petal.speed = 0.022f + _hash01(i, 23) * 0.055f;
				petal.size = 3.0f + _hash01(i, 24) * 5.0f;
				petals.push_back(petal);
			}
		}
		queue_redraw();
	}

	void _draw_vertical_gradient(const Color &p_top, const Color &p_bottom) {
		const Size2 s = get_size();
		if (s.x <= 0 || s.y <= 0) {
			return;
		}
		PackedVector2Array points;
		points.push_back(Vector2(0, 0));
		points.push_back(Vector2(s.x, 0));
		points.push_back(Vector2(s.x, s.y));
		points.push_back(Vector2(0, s.y));
		PackedColorArray colors;
		colors.push_back(p_top);
		colors.push_back(p_top);
		colors.push_back(p_bottom);
		colors.push_back(p_bottom);
		draw_polygon(points, colors);
	}

	void _draw_stars() {
		const Size2 s = get_size();
		if (s.x <= 0 || s.y <= 0) {
			return;
		}
		// A quiet wash and a handful of stars. The conversation stays the
		// brightest layer; the sky is a watermark, not a poster.
		_draw_vertical_gradient(Color(0.010f, 0.014f, 0.035f, 0.20f),
				Color(0.010f, 0.014f, 0.035f, 0.0f));

		const Vector2 constellation[4] = {
			Vector2(s.x * 0.12f, s.y * 0.10f),
			Vector2(s.x * 0.22f, s.y * 0.15f),
			Vector2(s.x * 0.18f, s.y * 0.26f),
			Vector2(s.x * 0.31f, s.y * 0.23f),
		};
		for (int i = 0; i < 3; i++) {
			draw_line(constellation[i], constellation[i + 1],
					Color(0.55f, 0.78f, 1.0f, 0.075f), 0.8f, true);
		}
		for (int i = 0; i < 4; i++) {
			draw_circle(constellation[i], i == 0 ? 1.8f : 1.2f,
					Color(0.78f, 0.90f, 1.0f, 0.42f));
		}

		for (int i = 0; i < stars.size(); i++) {
			const Star &star = stars[i];
			const float twinkle = 0.5f + 0.5f * float(Math::sin(elapsed * star.speed + star.phase));
			Color c = star.color;
			c.a = 0.05f + 0.20f * twinkle;
			draw_circle(star.position * s, star.radius * 0.85f, c);
		}
	}

	void _draw_ocean() {
		const Size2 s = get_size();
		if (s.x <= 0 || s.y <= 0) {
			return;
		}
		// A dark-water wash, two surface lines and a few rising bubbles. The
		// old version read as an aquarium; this reads as a calm dock at depth.
		_draw_vertical_gradient(Color(0.010f, 0.045f, 0.055f, 0.18f),
				Color(0.010f, 0.045f, 0.055f, 0.0f));

		for (int band = 0; band < 2; band++) {
			PackedVector2Array wave;
			for (int i = 0; i <= 30; i++) {
				const float x = s.x * float(i) / 30.0f;
				const float y = s.y * (0.075f + band * 0.028f) +
						float(Math::sin(x * 0.025f + elapsed * (0.55f + band * 0.12f) + band * 1.6f)) *
								(1.8f + band * 1.0f);
				wave.push_back(Vector2(x, y));
			}
			draw_polyline(wave, Color(0.55f, 0.92f, 0.95f, 0.075f - band * 0.025f),
					band == 0 ? 1.2f : 0.8f, true);
		}

		for (int ribbon = 0; ribbon < 4; ribbon++) {
			PackedVector2Array line;
			for (int i = 0; i <= 28; i++) {
				const float x = s.x * float(i) / 28.0f;
				const float y = s.y * (0.16f + ribbon * 0.075f) +
						float(Math::sin(x * 0.020f + elapsed * (0.12f + ribbon * 0.02f) + ribbon * 2.1f)) *
								(5.0f + ribbon * 2.0f);
				line.push_back(Vector2(x, y));
			}
			draw_polyline(line, Color(0.42f, 0.88f, 0.92f, 0.022f), 3.0f, true);
		}

		for (int i = 0; i < bubbles.size(); i++) {
			const Bubble &bubble = bubbles[i];
			const float cycle = Math::fposmod(bubble.phase + elapsed * bubble.speed, 1.25f);
			const Vector2 p(s.x * (bubble.x + float(Math::sin(elapsed * 0.8f + bubble.phase * 6.0f)) * 0.014f),
					s.y * (1.08f - cycle));
			if (p.y < -8.0f || p.y > s.y + 8.0f) {
				continue;
			}
			draw_circle(p, bubble.radius * 0.8f, Color(0.55f, 0.94f, 1.0f, 0.055f));
			draw_arc(p, bubble.radius * 0.8f, 0, float(Math::TAU), 14,
					Color(0.78f, 1.0f, 1.0f, 0.14f), 0.8f, true);
		}
	}

	void _draw_sakura() {
		const Size2 s = get_size();
		if (s.x <= 0 || s.y <= 0) {
			return;
		}
		// One magenta wash, one hard panel edge and a few petals. The manga
		// language lives in the shape and accent, not in art under the text.
		_draw_vertical_gradient(Color(0.065f, 0.015f, 0.055f, 0.18f),
				Color(0.065f, 0.015f, 0.055f, 0.0f));

		PackedVector2Array panel;
		panel.push_back(Vector2(s.x * 0.68f, 0));
		panel.push_back(Vector2(s.x, 0));
		panel.push_back(Vector2(s.x, s.y * 0.28f));
		draw_colored_polygon(panel, Color(0.16f, 0.86f, 1.0f, 0.020f));

		const Vector2 slash_a(s.x * 0.55f, 0);
		const Vector2 slash_b(s.x, s.y * 0.34f);
		draw_line(slash_a, slash_b, Color(1.0f, 0.16f, 0.48f, 0.055f), 1.0f, true);
		draw_line(slash_a + Vector2(0, 3), slash_b + Vector2(0, 3),
				Color(0.14f, 0.86f, 1.0f, 0.035f), 1.0f, true);

		for (int gy = 0; gy < 7; gy++) {
			for (int gx = 0; gx < 8; gx++) {
				const float px = s.x * (0.03f + gx * 0.035f) +
						float(Math::sin(gy * 0.9f + elapsed * 0.15f)) * 1.0f;
				const float py = s.y * (0.80f + gy * 0.024f);
				draw_circle(Vector2(px, py), 0.7f, Color(1.0f, 0.30f, 0.66f, 0.022f));
			}
		}

		for (int i = 0; i < petals.size(); i++) {
			const Petal &petal = petals[i];
			const float cycle = Math::fposmod(petal.phase + elapsed * petal.speed, 1.25f);
			const Vector2 center(
					s.x * (petal.x + float(Math::sin(elapsed * 0.55f + petal.phase * 5.0f)) * 0.035f),
					s.y * (cycle - 0.12f));
			if (center.y < -20.0f || center.y > s.y + 20.0f) {
				continue;
			}
			const float angle = elapsed * 0.7f + petal.phase * 4.0f;
			const Vector2 dir(Math::cos(angle), Math::sin(angle));
			const Vector2 perp(-dir.y, dir.x);
			PackedVector2Array shape;
			shape.push_back(center + dir * petal.size * 0.7f);
			shape.push_back(center + perp * petal.size * 0.44f);
			shape.push_back(center - dir * petal.size * 0.55f);
			shape.push_back(center - perp * petal.size * 0.44f);
			Color c(1.0f, 0.44f, 0.68f, 0.16f + 0.10f * (0.5f + 0.5f * float(Math::sin(elapsed + i))));
			draw_colored_polygon(shape, c);
		}
	}

	void _draw_atmosphere() {
		switch (mode) {
			case MODE_STARRY:
				_draw_stars();
				break;
			case MODE_OCEAN:
				_draw_ocean();
				break;
			case MODE_SAKURA:
				_draw_sakura();
				break;
			default:
				break;
		}
	}

protected:
	void _notification(int p_what) {
		if (p_what == NOTIFICATION_PROCESS && mode != MODE_NONE && is_visible_in_tree()) {
			elapsed += float(get_process_delta_time());
			queue_redraw();
		}
	}

public:
	AgentAtmosphere() {
		set_name("AgentAtmosphere");
		set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		set_clip_contents(true);
		set_process(true);
		set_visible(false);
		connect("draw", callable_mp(this, &AgentAtmosphere::_draw_atmosphere));
	}

	void set_mode(int p_mode) {
		mode = CLAMP(p_mode, int(MODE_NONE), int(MODE_SAKURA));
		elapsed = 0.0f;
		_regenerate();
		set_visible(mode != MODE_NONE);
		queue_redraw();
	}
};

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
	if (card_dialog != nullptr) {
		card_dialog->hide();
	}
	_hide_artifact_preview();
	_close_workbench();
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
		// it instead of toggling an invisible strip behind another surface.
		_close_workbench();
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

void AgentDock::_on_team_scrim_input(const Ref<InputEvent> &p_event) {
	Ref<InputEventMouseButton> mouse_button = p_event;
	if (mouse_button.is_valid() && mouse_button->is_pressed() &&
			mouse_button->get_button_index() == MouseButton::LEFT) {
		_close_workbench();
	}
}

void AgentDock::unhandled_key_input(const Ref<InputEvent> &p_event) {
	Ref<InputEventKey> key = p_event;
	if (!key.is_valid() || !key->is_pressed() || key->is_echo() ||
			key->get_keycode() != Key::ESCAPE) {
		return;
	}
	if (history_overlay != nullptr && history_overlay->is_visible()) {
		_close_chat_history();
		get_viewport()->set_input_as_handled();
		return;
	}
	if (team_overlay != nullptr && team_overlay->is_visible()) {
		_close_workbench();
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
		case 9:
			_open_workbench();
			break;
		case 3:
			_review_changes_in_editor();
			break;
		case 4:
			_open_workbench();
			break;
		case 8:
			_open_preference_popup();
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
		case 11:
			_toggle_region_labels();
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
	bool scene_open = false;
	String scene_label = TTR("No scene open");
	String selection_short;
	String selection_full;
	String script_path;
	String script_label = String::utf8("—");

	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor != nullptr) {
		Node *root = editor->get_edited_scene_root();
		if (root != nullptr) {
			scene_open = true;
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
		game_context_scene->set_tooltip_text(!scene_open
				? TTR("No scene is currently open")
				: TTR("Unsaved scene: ") + scene_label);
	} else {
		game_context_scene->set_tooltip_text(scene_path);
	}
	if (selection_short.is_empty()) {
		selection_short = String::utf8("—");
	}
	if (selection_full.is_empty()) {
		selection_full = TTR("No node selected");
	}
	game_context_selection->set_text(selection_short);
	game_context_selection->set_tooltip_text(selection_full);
	game_context_script->set_text(script_label);
	game_context_script->set_tooltip_text(script_path.is_empty()
			? TTR("No script open")
			: script_path);
	game_context_detail->set_text(vformat(TTR("Selection %s | Script %s"), selection_short, script_label));
	game_context_detail->set_tooltip_text(vformat(TTR("Selected node: %s\nCurrent script: %s"),
			selection_full, script_path.is_empty() ? TTR("No script open") : script_path));
	_sync_game_context_chips();
	_refresh_session_meta();
}

void AgentDock::_sync_game_context_chips() {
	if (game_context_scene_chip != nullptr) {
		game_context_scene_chip->set_visible(game_context_show_scene);
	}
	if (game_context_selection_chip != nullptr) {
		game_context_selection_chip->set_visible(game_context_show_selection);
	}
	if (game_context_script_chip != nullptr) {
		game_context_script_chip->set_visible(game_context_show_script);
	}
	if (game_context_add != nullptr) {
		PopupMenu *popup = game_context_add->get_popup();
		if (popup != nullptr) {
			for (int i = 0; i < 3 && i < popup->get_item_count(); i++) {
				const bool active = i == 0 ? game_context_show_scene
						: i == 1   ? game_context_show_selection
								   : game_context_show_script;
				popup->set_item_checked(i, active);
			}
		}
	}
}

void AgentDock::_set_game_context_visible(int p_kind, bool p_visible) {
	switch (p_kind) {
		case 0: game_context_show_scene = p_visible; break;
		case 1: game_context_show_selection = p_visible; break;
		case 2: game_context_show_script = p_visible; break;
		default: return;
	}
	_sync_game_context_chips();
}

void AgentDock::_on_game_context_toggle(int p_kind) {
	bool next = false;
	switch (p_kind) {
		case 0: next = game_context_show_scene; break;
		case 1: next = game_context_show_selection; break;
		case 2: next = game_context_show_script; break;
		default: return;
	}
	_set_game_context_visible(p_kind, !next);
}

void AgentDock::_focus_game_context(int p_kind) {
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor == nullptr) {
		return;
	}
	if (p_kind == 0) {
		Node *root = editor->get_edited_scene_root();
		if (root == nullptr) {
			if (chat_status != nullptr) {
				chat_status->set_text(TTR("No scene is currently open"));
			}
			return;
		}
		editor->set_main_screen_editor(root->is_class("Node3D") ? "3D" : "2D");
		editor->edit_node(root);
		if (chat_status != nullptr) {
			chat_status->set_text(TTR("Located the current scene in the editor"));
		}
		return;
	}
	if (p_kind == 1) {
		EditorSelection *selection = editor->get_selection();
		if (selection == nullptr) {
			return;
		}
		const List<Node *> nodes = selection->get_full_selected_node_list();
		const List<Node *>::Element *first = nodes.front();
		Node *node = first != nullptr ? first->get() : nullptr;
		if (node == nullptr) {
			if (chat_status != nullptr) {
				chat_status->set_text(TTR("No node selected"));
			}
			return;
		}
		editor->set_main_screen_editor(node->is_class("Node3D") ? "3D" : "2D");
		editor->edit_node(node);
		if (chat_status != nullptr) {
			chat_status->set_text(TTR("Located the selected node in the editor"));
		}
		return;
	}
	if (p_kind == 2) {
		ScriptEditor *script_editor = ScriptEditor::get_singleton();
		ScriptEditorBase *current = script_editor != nullptr ? script_editor->get_current_editor() : nullptr;
		Ref<Resource> resource = current != nullptr ? current->get_edited_resource() : Ref<Resource>();
		Ref<Script> script = Ref<Script>(Object::cast_to<Script>(resource.ptr()));
		if (script.is_valid()) {
			editor->set_main_screen_editor("Script");
			editor->edit_script(script, -1, 0, true);
			if (chat_status != nullptr) {
				chat_status->set_text(TTR("Located the current script in the editor"));
			}
			return;
		}
		if (chat_status != nullptr) {
			chat_status->set_text(TTR("No script open"));
		}
	}
}

void AgentDock::_on_game_context_chip_input(const Ref<InputEvent> &p_event, int p_kind) {
	const Ref<InputEventMouseButton> mouse_button = p_event;
	if (mouse_button.is_valid() && mouse_button->is_pressed() &&
			mouse_button->get_button_index() == MouseButton::LEFT) {
		_focus_game_context(p_kind);
		if (get_viewport() != nullptr) {
			get_viewport()->set_input_as_handled();
		}
	}
}

void AgentDock::_refresh_session_meta() {
	if (session_meta_label == nullptr) {
		return;
	}
	const String scene = game_context_scene != nullptr
			? game_context_scene->get_text()
			: TTR("No scene open");
	String changes;
	if (changes_label != nullptr) {
		changes = changes_label->get_text().strip_edges();
	}
	if (changes.is_empty()) {
		changes = TTR("No changes yet");
	}
	session_meta_label->set_text(scene);
	session_meta_label->set_tooltip_text(scene + String::utf8(" · ") + changes);
}

void AgentDock::_refresh_chat_view_button() {
	if (chat_view_button == nullptr) {
		return;
	}
	const String view_label = chat_view_mode == "compact" ? TTR("Compact")
			: chat_view_mode == "detailed" ? TTR("Detailed")
			: chat_view_mode == "verbose" ? TTR("Verbose")
										 : TTR("Standard");
	chat_view_button->set_text(view_label);
	chat_view_button->set_tooltip_text(vformat(
			TTR("Transcript detail: %s. Click to cycle Compact, Standard, Detailed, Verbose. Verbose shows thinking and every tool step."),
			view_label));
}

void AgentDock::_relocalize_static_chrome() {
	// Some labels are created before the editor translation catalog is ready.
	// Reapply the composed labels once the dock is in the tree so they do not
	// stay in English while the rest of the editor is Chinese.
	_refresh_chat_view_button();
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		Dictionary snapshot = host->get_snapshot();
		_refresh_tier_button(String(snapshot.get("tier", "read-only")));
	}
	_refresh_game_context();
	_refresh_session_meta();
}

String AgentDock::_game_context_block() const {
	const String project_name = String(ProjectSettings::get_singleton()->get_setting("application/config/name", ""));
	String scene = game_context_scene != nullptr ? game_context_scene->get_text() : TTR("No scene open");
	if (game_context_scene != nullptr) {
		const String scene_path = game_context_scene->get_tooltip_text();
		if (!scene_path.is_empty() && scene_path != TTR("No scene is currently open")) {
			scene = scene_path;
		}
	}
	const String selection = game_context_selection != nullptr ? game_context_selection->get_text() : String::utf8("—");
	const String script = game_context_script != nullptr ? game_context_script->get_text() : String::utf8("—");
	const String detail = game_context_detail != nullptr ? game_context_detail->get_text() : TTR("Selection - | Script -");
	String block = TTR("(Project context: ");
	if (!project_name.is_empty()) {
		block += vformat(TTR("Project %s; "), project_name);
	}
	if (game_context_show_scene && game_context_show_selection && game_context_show_script) {
		block += vformat(TTR("Scene %s; %s)"), scene, detail);
		return block;
	}
	bool wrote = false;
	if (game_context_show_scene) {
		block += vformat(TTR("Scene %s"), scene);
		wrote = true;
	}
	if (game_context_show_selection) {
		if (wrote) {
			block += String::utf8("; ");
		}
		block += vformat(TTR("Selection %s"), selection);
		wrote = true;
	}
	if (game_context_show_script) {
		if (wrote) {
			block += String::utf8("; ");
		}
		block += vformat(TTR("Script %s"), script);
		wrote = true;
	}
	if (!wrote) {
		block += TTR("No attached context");
	}
	block += String::utf8(")");
	return block;
}

String AgentDock::_game_action_prompt(int p_index) const {
	String prompt;
	switch (p_index) {
		case 0:
			prompt = TTR("Inspect the current scene's node tree, script attachments, signal connections, collision/navigation/material references. Report only issues that cause runtime errors, broken references, or obvious performance problems, and give directly actionable fixes.");
			break;
		case 1:
			prompt = TTR("Check the current script and scene for compile/runtime errors. Reproduce first, find the root cause and fix it, then run the relevant tests or launch the game to verify.");
			break;
		case 2:
			prompt = TTR("Build a minimal playable slice in the current scene: player control, collision, goal, win/lose conditions, restart. Modify the scene and scripts directly and make it work in the running game.");
			break;
		case 3:
			prompt = TTR("Run the main/current scene and collect console errors, warnings, frame time, and screenshots. Run for 10 seconds, then list the problems and suggest fixes.");
			break;
		case 4:
			prompt = TTR("Scan project resources for missing references, unused resources, abnormal import settings, and circular dependencies. List them by severity and give fix actions.");
			break;
		case 5:
			prompt = TTR("Check the export preset and build a Windows executable. Launch it once in a clean directory and confirm there are no missing resources, script errors, or startup crashes.");
			break;
		default:
			prompt = TTR("Read the current project and scene first, then tell me the three most important issues to address.");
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

static Vector<String> _string_paths_from_variant(const Variant &p_value) {
	Vector<String> paths;
	if (p_value.get_type() == Variant::PACKED_STRING_ARRAY) {
		const PackedStringArray packed = p_value;
		for (int i = 0; i < packed.size(); i++) {
			paths.push_back(packed[i]);
		}
	} else if (p_value.get_type() == Variant::ARRAY) {
		const Array array = p_value;
		for (int i = 0; i < array.size(); i++) {
			paths.push_back(String(array[i]));
		}
	}
	return paths;
}

static String _review_file_path(ItemList *p_review_files, int p_index, Dictionary *r_meta = nullptr) {
	Dictionary meta;
	String path;
	if (p_review_files != nullptr && p_index >= 0 && p_index < p_review_files->get_item_count()) {
		const Variant item_metadata = p_review_files->get_item_metadata(p_index);
		if (item_metadata.get_type() == Variant::DICTIONARY) {
			meta = item_metadata;
			path = String(meta.get("path", ""));
		} else if (item_metadata.get_type() == Variant::STRING) {
			path = String(item_metadata);
		}
	}
	if (r_meta != nullptr) {
		*r_meta = meta;
	}
	return path;
}

static void _reveal_in_filesystem(const String &p_path, Label *p_status) {
	if (p_status == nullptr) {
		return;
	}
	if (!p_path.begins_with("res://")) {
		p_status->set_text(vformat(TTR("%s is outside the project resource directory and cannot be revealed in the file system."), p_path));
		return;
	}
	FileSystemDock *dock = EditorInterface::get_singleton()->get_file_system_dock();
	if (dock == nullptr) {
		p_status->set_text(TTR("The FileSystem panel is unavailable."));
		return;
	}
	dock->navigate_to_path(p_path);
	p_status->set_text(vformat(TTR("Revealed %s"), p_path));
}

static String _artifact_kind_label(const String &p_path) {
	const String extension = p_path.get_extension().to_lower();
	if (extension == "tscn" || extension == "scn") {
		return "Scene";
	}
	if (extension == "gd" || extension == "cs" || extension == "shader" || extension == "gdshader") {
		return TTR("Script");
	}
	if (extension == "png" || extension == "jpg" || extension == "jpeg" || extension == "webp" || extension == "svg") {
		return TTR("Image");
	}
	if (extension == "tres" || extension == "res") {
		return TTR("Resource");
	}
	return TTR("File");
}

static Dictionary _artifact_card_result(const Array &p_files, int p_staged_count) {
	Dictionary out;
	const int total_files = p_files.size();
	Array shown_files;
	for (int i = 0; i < MIN(6, total_files); i++) {
		shown_files.push_back(p_files[i]);
	}
	out["kind"] = "artifacts";
	out["title"] = TTR("Artifacts from this run");
	out["files"] = shown_files;
	out["summary"] = p_staged_count > 0
			? vformat(TTR("%d files | %d waiting for review"), total_files, p_staged_count)
			: vformat(TTR("%d files written"), total_files);
	return out;
}

Dictionary AgentDock::_artifact_attachment_info(const Variant &p_data) const {
	Dictionary info;
	String attachment_title = TTR("Dropped data");
	String subtitle;
	String icon = "File";
	Array attachment_paths;
	Array unsupported_paths;
	Ref<Texture2D> icon_texture;
	String clean = _artifact_context_text(p_data);
	const String context_prefix = TTR("(Dropped data: ");
	if (clean.begins_with(context_prefix)) {
		clean = clean.substr(context_prefix.length());
	}
	if (clean.ends_with(TTR(")"))) {
		clean = clean.substr(0, clean.length() - 1);
	}
	subtitle = clean.strip_edges();
	auto apply_path_attachment = [&](const Vector<String> &p_paths, const String &p_dir_label, const String &p_file_label, const String &p_subtitle) {
		const bool first_is_dir = _artifact_path_is_dir(p_paths[0]);
		attachment_title = p_paths[0].get_file();
		if (attachment_title.is_empty()) {
			attachment_title = first_is_dir ? p_dir_label : p_file_label;
		}
		if (p_paths.size() > 1) {
			attachment_title = vformat(TTR("%s and %d more"), attachment_title, p_paths.size());
		}
		subtitle = p_subtitle;
		icon = first_is_dir ? "Folder" : "File";
		if (!first_is_dir) {
			for (int i = 0; i < p_paths.size(); i++) {
				if (DirAccess::dir_exists_absolute(p_paths[i])) {
					continue;
				}
				if (_is_user_attachment_path(p_paths[i])) {
					attachment_paths.push_back(p_paths[i]);
				} else {
					unsupported_paths.push_back(p_paths[i]);
				}
			}
		}
	};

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
					attachment_title = "Scene nodes";
				}
				if (nodes.size() > 1) {
					attachment_title = vformat(TTR("%d nodes"), nodes.size());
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
				attachment_title = "Scene nodes";
			}
			icon = "Node3D";
		} else if (type == "files" || type == "files_and_dirs") {
			const Vector<String> paths = _string_paths_from_variant(payload.get("files", Variant()));
			if (!paths.is_empty()) {
				apply_path_attachment(paths, TTR("Folder"), TTR("File"), paths[0]);
			}
		} else if (type == "os_files") {
			const Vector<String> paths = _string_paths_from_variant(payload.get("os_files", PackedStringArray()));
			const Array originals = payload.get("os_originals", Array());
			if (!paths.is_empty()) {
				apply_path_attachment(paths, TTR("Local folder"), TTR("Local file"), !originals.is_empty() ? String(originals[0]) : paths[0]);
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
					subtitle += vformat(TTR(" | frame %d"), frame + 1);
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
					? TTR("Inspector property")
					: _localized_property_name(property, object != nullptr ? object->get_class() : String());
			subtitle = _artifact_object_reference(object);
			icon = "Edit";
		} else if (type == "property_array_element") {
			const String array_prefix = String(payload.get("property_array_prefix", ""));
			const int index = int(payload.get("index", -1));
			attachment_title = array_prefix.is_empty()
					? vformat(TTR("Item %d"), index + 1)
					: vformat(String::utf8("%s[%d]"), array_prefix, index);
			subtitle = _artifact_object_reference(payload.get("object", Variant()));
			icon = "Edit";
		} else if (type == "audio_bus_effect" || type == "move_audio_bus") {
			attachment_title = _artifact_audio_bus_text(int(payload.get("bus", payload.get("index", -1))));
			subtitle = type == "audio_bus_effect" ? TTR("Audio effect") : TTR("Audio bus");
			icon = type == "audio_bus_effect" ? "AudioEffect" : "AudioBusLayout";
		} else if (type == "animation_track") {
			const String track_path = String(payload.get("track_path", ""));
			const String group = String(payload.get("group", ""));
			attachment_title = !track_path.is_empty() ? track_path : (!group.is_empty() ? group : TTR("Animation track"));
			subtitle = TTR("Animation track");
			icon = "Animation";
		} else if (type == "skeleton_bone") {
			const String bone = _artifact_tree_item_text(payload.get("source", Variant()));
			attachment_title = bone.is_empty() ? TTR("Bone") : bone;
			subtitle = TTR("Bone");
			icon = "Skeleton3D";
		} else if (type == "script_list_element") {
			attachment_title = _artifact_script_text(payload.get("script_list_element", Variant()));
			subtitle = TTR("Script");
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
			subtitle = TTR("Autoload");
			icon = "Node";
		} else if (type.is_empty() && payload.has("input_type")) {
			attachment_title = _artifact_action_text(payload);
			subtitle = TTR("Input map");
			icon = "Keyboard";
		} else if (type == "localization_editor_translation_item" || type == "localization_editor_pot_item") {
			const String item = _artifact_tree_item_text(payload.get("item", Variant()));
			attachment_title = item.is_empty() ? TTR("Translation entry") : item;
			subtitle = type == "localization_editor_translation_item" ? TTR("Translation") : TTR("Translation template");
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
			if (attachment_title == TTR("Dropped data")) {
				attachment_title = TTR("Export preset");
			}
			subtitle = TTR("Export preset");
			icon = "GodotFile";
		} else if (type == "export_patch") {
			attachment_title = vformat(TTR("Patch %d"), int(payload.get("patch", 0)) + 1);
			subtitle = TTR("Export patch");
			icon = "GodotFile";
		} else if (type == "create_favorite_drag") {
			const String class_name = String(payload.get("class", ""));
			attachment_title = class_name.is_empty() ? TTR("Create node") : class_name;
			subtitle = TTR("Create node");
			if (!class_name.is_empty()) {
				icon_texture = _class_icon(class_name, "Add");
			}
			icon = "Add";
		} else if (type.is_empty() && payload.has("id")) {
			const String name = String(payload.get("name", ""));
			attachment_title = name.is_empty() ? vformat(TTR("Node %d"), int(payload.get("id", -1))) : name;
			subtitle = TTR("Visual shader");
			icon = "Shader";
		}
	} else if (p_data.get_type() == Variant::STRING) {
		String path = p_data;
		if (path.begins_with("\"") && path.ends_with("\"") && path.length() > 1) {
			path = path.substr(1, path.length() - 2);
		}
		attachment_title = path == "." ? TTR("Scene root") : path.get_file();
		if (attachment_title.is_empty()) {
			attachment_title = TTR("Remote node");
		}
		subtitle = TTR("Remote scene node");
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
		attachment_title = vformat(TTR("%d items"), array.size());
		icon = "FileList";
	} else if (p_data.get_type() == Variant::PACKED_STRING_ARRAY) {
		const PackedStringArray paths = p_data;
		if (!paths.is_empty()) {
			const bool first_is_dir = _artifact_path_is_dir(paths[0]);
			attachment_title = paths[0].get_file();
			if (attachment_title.is_empty()) {
				attachment_title = first_is_dir ? TTR("Folder") : TTR("File");
			}
			if (paths.size() > 1) {
				attachment_title = vformat(TTR("%s and %d more"), attachment_title, paths.size());
			}
			subtitle = paths[0];
			icon = first_is_dir ? "Folder" : "File";
		}
	}

	if (attachment_title.strip_edges().is_empty()) {
		attachment_title = TTR("Dropped data");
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
				TTR("%d files are not supported; supported: images, PDF, WAV/MP3, MP4/WEBM/MOV"),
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
	item["title"] = String(info.get("title", TTR("Dropped data")));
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
		title_label->set_text(String(item.get("title", TTR("Dropped data"))));
		title_label->set_clip_text(true);
		title_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		title_label->add_theme_font_size_override("font_size", 14);
		title_label->add_theme_color_override("font_color", kAgentText);
		texts->add_child(title_label);

		Label *subtitle_label = memnew(Label);
		subtitle_label->set_name("ComposerAttachmentSubtitle" + itos(i));
		subtitle_label->set_text(has_rejected ? attachment_note : String(item.get("subtitle", "")));
		subtitle_label->set_clip_text(true);
		subtitle_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		subtitle_label->add_theme_font_size_override("font_size", 12);
		subtitle_label->add_theme_color_override("font_color", has_rejected ? kAgentAmber : kAgentMuted);
		texts->add_child(subtitle_label);

		Button *remove = memnew(Button);
		remove->set_name("ComposerAttachmentClose" + itos(i));
		remove->set_text(String::utf8("×"));
		remove->set_flat(true);
		remove->set_tooltip_text(TTR("Remove attachment"));
		remove->set_focus_mode(Control::FOCUS_ALL);
		remove->add_theme_font_size_override("font_size", 15);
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
		chat_status->set_text(TTR("Attachment removed."));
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
		return TTR("Unknown object");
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
		return TTR("Cannot read");
	}
	String text = vformat(String::utf8("%s（%s）"), _artifact_object_reference(resource), resource->get_class());
	const int frame = int(p_payload.get("frame", -1));
	if (frame >= 0) {
		text += vformat(TTR(", frame %d"), frame + 1);
	}
	const String animation = String(p_payload.get("animation", ""));
	if (!animation.is_empty()) {
		text += vformat(TTR(", animation %s"), animation);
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
		return TTR("Empty");
	}
	if (p_value.get_type() == Variant::OBJECT) {
		Object *object = p_value;
		if (object == nullptr) {
			return TTR("Empty object");
		}
		Node *node = Object::cast_to<Node>(object);
		if (node != nullptr) {
			return vformat(TTR("Node %s (%s)"), _artifact_object_reference(node), node->get_class());
		}
		Resource *resource = Object::cast_to<Resource>(object);
		if (resource != nullptr) {
			return vformat(TTR("Resource %s (%s)"), _artifact_object_reference(resource), resource->get_class());
		}
		TreeItem *tree_item = Object::cast_to<TreeItem>(object);
		if (tree_item != nullptr) {
			const String text = tree_item->get_text(0);
			return text.is_empty() ? TTR("Tree item") : text;
		}
		return vformat(TTR("%s object"), object->get_class());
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
		text = text.substr(0, 220) + TTR("...");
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
			text += String::utf8("（") + path + TTR(")");
		}
	}
	return text;
}

String AgentDock::_artifact_script_text(Object *p_object) const {
	if (p_object == nullptr) {
		return TTR("Unknown script");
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
		return vformat(TTR("Bus %d"), p_bus);
	}
	return vformat(TTR("%s (bus %d)"), server->get_bus_name(p_bus), p_bus);
}

String AgentDock::_artifact_audio_effect_text(int p_bus, int p_effect) const {
	const String bus = _artifact_audio_bus_text(p_bus);
	AudioServer *server = AudioServer::get_singleton();
	if (server == nullptr || p_bus < 0 || p_bus >= server->get_bus_count() ||
			p_effect < 0 || p_effect >= server->get_bus_effect_count(p_bus)) {
		return vformat(TTR("%s effect %d"), bus, p_effect + 1);
	}
	Ref<AudioEffect> effect = server->get_bus_effect(p_bus, p_effect);
	const String effect_class = effect.is_valid() ? effect->get_class() : TTR("Unknown effect");
	return vformat(TTR("%s effect %d: %s"), bus, p_effect + 1, effect_class);
}

String AgentDock::_artifact_animation_track_type(int p_type) const {
	switch (p_type) {
		case Animation::TYPE_VALUE:
			return TTR("Property value");
		case Animation::TYPE_POSITION_3D:
			return TTR("Position 3D");
		case Animation::TYPE_ROTATION_3D:
			return TTR("Rotation 3D");
		case Animation::TYPE_SCALE_3D:
			return TTR("Scale 3D");
		case Animation::TYPE_BLEND_SHAPE:
			return TTR("Blend shape");
		case Animation::TYPE_METHOD:
			return TTR("Method");
		case Animation::TYPE_BEZIER:
			return TTR("Bezier");
		case Animation::TYPE_AUDIO:
			return TTR("Audio");
		case Animation::TYPE_ANIMATION:
			return TTR("Animation");
		default:
			return vformat(TTR("Unknown (%d)"), p_type);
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
		return input_type == "event" ? TTR("Input event") : TTR("Input action");
	}
	const String label = item->get_text(0);
	if (input_type == "event") {
		String action_name;
		if (item->get_parent() != nullptr) {
			action_name = String(item->get_parent()->get_meta("__name", ""));
		}
		return action_name.is_empty()
				? vformat(TTR("Event %s"), label)
				: vformat(TTR("Event %s (action %s)"), label, action_name);
	}
	String text = vformat(TTR("Action %s"), label);
	const Variant action_value = item->get_meta("__action", Variant());
	if (action_value.get_type() == Variant::DICTIONARY) {
		const Array events = Dictionary(action_value).get("events", Array());
		text += vformat(TTR(" (%d events)"), events.size());
	}
	return text;
}

String AgentDock::_artifact_node_text(Node *p_node, Node *p_scene_root) const {
	if (p_node == nullptr) {
		return TTR("Unknown node");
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
		text += TTR(", scene root");
	}
	Ref<Script> script = p_node->get_script();
	if (script.is_valid()) {
		const String script_path = script->get_path();
		if (!script_path.is_empty()) {
			text += vformat(TTR(", script %s"), script_path);
		}
	}
	text += TTR(")");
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
					items.push_back(TTR("Node ") + String(path));
				}
			}
			if (nodes.size() > limit) {
				items.push_back(vformat(TTR("%d more nodes"), nodes.size() - limit));
			}
			prefix = scene_path.is_empty()
					? TTR("Node: ")
					: vformat(TTR("Nodes (scene %s):"), scene_path);
		} else if (type == "os_files" || (type.is_empty() && payload.has("os_files"))) {
			const PackedStringArray paths = payload.get("os_files", PackedStringArray());
			const Array originals = payload.get("os_originals", Array());
			const int limit = MIN(paths.size(), 12);
			for (int i = 0; i < limit; i++) {
				const String path = paths[i];
				const bool is_dir = DirAccess::dir_exists_absolute(
						path.begins_with("user://") ? ProjectSettings::get_singleton()->globalize_path(path) : path);
				String text = (is_dir ? TTR("Local folder ") : TTR("Local file ")) + path;
				if (i < originals.size()) {
					const String original = String(originals[i]);
					if (!original.is_empty() && original != path) {
						text += vformat(TTR(" (from %s)"), original);
					}
				}
				items.push_back(text);
			}
			if (paths.size() > limit) {
				items.push_back(vformat(TTR("%d more local files"), paths.size() - limit));
			}
			prefix.clear();
		} else if (type == "files" || type == "files_and_dirs" || (type.is_empty() && payload.has("files"))) {
			const Vector<String> paths = _string_paths_from_variant(payload.get("files", Variant()));
			const int limit = MIN(paths.size(), 12);
			for (int i = 0; i < limit; i++) {
				const String path = paths[i];
				const bool is_dir = path.ends_with("/");
				const String resource_type = is_dir ? String() : ResourceLoader::get_resource_type(path);
				String text = is_dir ? TTR("Folder ") : TTR("File ");
				text += path;
				if (!resource_type.is_empty()) {
					text += String::utf8("（") + resource_type + TTR(")");
				}
				items.push_back(text);
			}
			if (paths.size() > limit) {
				items.push_back(vformat(TTR("%d more files"), paths.size() - limit));
			}
			prefix = payload.has("favorite") ? TTR("Favorite: ") : String();
		} else if (type == "resource" || (type.is_empty() && payload.has("resource"))) {
			items.push_back(_artifact_resource_text(payload));
			prefix = payload.has("frame") ? TTR("Sprite frame: ") : TTR("Resource: ");
		} else if (type == "obj_property" || (type.is_empty() && payload.has("property"))) {
			Object *object = payload.get("object", Variant());
			const String property = String(payload.get("property", ""));
			const Variant value = payload.get("value", Variant());
			String scene_hint;
			Node *node = Object::cast_to<Node>(object);
			if (node != nullptr && get_tree() != nullptr && get_tree()->get_edited_scene_root() != nullptr) {
				const String scene_path = get_tree()->get_edited_scene_root()->get_scene_file_path();
				if (!scene_path.is_empty()) {
					scene_hint = vformat(TTR(" (scene %s)"), scene_path);
				}
			}
			items.push_back(vformat(String::utf8("%s%s:%s = %s（%s）"),
					scene_hint, _artifact_object_reference(object), property,
					_artifact_value_text(value), Variant::get_type_name(value.get_type())));
			prefix = TTR("Property: ");
		} else if (type == "property_array_element") {
			const String array_prefix = String(payload.get("property_array_prefix", ""));
			const int index = int(payload.get("index", -1));
			String element = array_prefix.is_empty()
					? vformat(TTR("Item %d"), index + 1)
					: vformat(String::utf8("%s[%d]"), array_prefix, index);
			Object *object = payload.get("object", Variant());
			if (object != nullptr) {
				element = _artifact_object_reference(object) + String::utf8("：") + element;
			}
			items.push_back(element);
			prefix = TTR("Array element: ");
		} else if (type == "audio_bus_effect") {
			items.push_back(_artifact_audio_effect_text(
					int(payload.get("bus", -1)), int(payload.get("effect", -1))));
			prefix = TTR("Audio effect: ");
		} else if (type == "move_audio_bus") {
			items.push_back(_artifact_audio_bus_text(int(payload.get("index", -1))));
			prefix = TTR("Audio bus: ");
		} else if (type == "animation_track") {
			const String group = String(payload.get("group", ""));
			const int index = int(payload.get("index", -1));
			const int track_type = int(payload.get("track_type", -1));
			const String track_path = String(payload.get("track_path", ""));
			Ref<Animation> animation = payload.get("animation", Variant());
			String track = group.is_empty()
					? vformat(TTR("Index %d"), index)
					: vformat(TTR("%s (index %d)"), group, index);
			if (!track_path.is_empty()) {
				track = track_path + TTR(" (index ") + itos(index) + TTR(")");
			}
			String detail = track;
			if (track_type >= 0) {
				detail += vformat(TTR(", type %s"), _artifact_animation_track_type(track_type));
			}
			if (animation.is_valid()) {
				detail = _artifact_object_reference(animation.ptr()) + String::utf8("：") + detail;
			}
			items.push_back(detail);
			prefix = TTR("Animation track: ");
		} else if (type == "skeleton_bone") {
			const String bone = _artifact_tree_item_text(payload.get("source", Variant()));
			items.push_back(bone.is_empty() ? TTR("Unknown bone") : bone);
			prefix = TTR("Bone: ");
		} else if (type == "script_list_element") {
			items.push_back(_artifact_script_text(payload.get("script_list_element", Variant())));
			prefix = TTR("Script: ");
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
				items.push_back(vformat(TTR("%d more autoloads"), autoloads.size() - limit));
			}
			prefix = TTR("Autoload: ");
		} else if (type == "localization_editor_translation_item" || type == "localization_editor_pot_item") {
			Object *item_object = payload.get("item", Variant());
			TreeItem *item = Object::cast_to<TreeItem>(item_object);
			String text = _artifact_tree_item_text(payload.get("item", Variant()));
			if (text.is_empty()) {
				text = TTR("Unknown entry");
			} else if (item != nullptr) {
				const int index = int(item->get_metadata(0));
				if (index >= 0) {
					text += vformat(TTR(" (item %d)"), index);
				}
			}
			items.push_back(text);
			prefix = type == "localization_editor_translation_item"
					? TTR("Translation: ")
					: TTR("Translation template: ");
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
				items.push_back(vformat(TTR("Preset %d"), index + 1));
			}
			prefix = TTR("Export preset: ");
		} else if (type == "export_patch") {
			items.push_back(vformat(TTR("Patch %d"), int(payload.get("patch", 0)) + 1));
			prefix = TTR("Export patch: ");
		} else if (type.is_empty() && payload.has("input_type")) {
			items.push_back(_artifact_action_text(payload));
			prefix = TTR("Input map: ");
		} else if (type == "create_favorite_drag") {
			const String class_name = String(payload.get("class", ""));
			items.push_back(class_name.is_empty() ? TTR("Unknown node type") : class_name);
			prefix = TTR("Create node: ");
		} else if (type.is_empty() && payload.has("id")) {
			const int id = int(payload.get("id", -1));
			const String name = String(payload.get("name", ""));
			const String category = String(payload.get("category", ""));
			String detail = name.is_empty() ? vformat(TTR("ID %d"), id) : name;
			if (!category.is_empty() && !name.is_empty()) {
				detail = category + String::utf8("/") + name;
			}
			if (!name.is_empty()) {
				detail += vformat(TTR(" (ID %d)"), id);
			}
			items.push_back(detail);
			prefix = TTR("Visual shader node: ");
		} else {
			const String label = type.is_empty() ? TTR("Data") : vformat(TTR("Data %s"), type);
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
		items.push_back(path == "." ? TTR("Scene root") : path);
		prefix = TTR("Remote scene node: ");
	} else if (p_data.get_type() == Variant::OBJECT) {
		Object *object = p_data;
		if (object == nullptr) {
			return String();
		}
		Node *node = Object::cast_to<Node>(object);
		if (node != nullptr) {
			Node *scene_root = get_tree() != nullptr ? get_tree()->get_edited_scene_root() : nullptr;
			items.push_back(_artifact_node_text(node, scene_root));
			prefix = TTR("Node: ");
		} else {
			Resource *resource = Object::cast_to<Resource>(object);
			if (resource != nullptr) {
				items.push_back(vformat(String::utf8("%s（%s）"), _artifact_object_reference(resource), resource->get_class()));
				prefix = TTR("Resource: ");
			} else {
				items.push_back(vformat(TTR("%s object"), object->get_class()));
				prefix = TTR("Object: ");
			}
		}
	} else if (p_data.get_type() == Variant::PACKED_STRING_ARRAY) {
		const PackedStringArray paths = p_data;
		const int limit = MIN(paths.size(), 12);
		for (int i = 0; i < limit; i++) {
			items.push_back(paths[i]);
		}
		if (paths.size() > limit) {
			items.push_back(vformat(TTR("%d more items"), paths.size() - limit));
		}
		prefix = TTR("Files: ");
	} else if (p_data.get_type() == Variant::ARRAY) {
		const Array array = p_data;
		const int limit = MIN(array.size(), 12);
		for (int i = 0; i < limit; i++) {
			items.push_back(_artifact_value_text(array[i]));
		}
		if (array.size() > limit) {
			items.push_back(vformat(TTR("%d more items"), array.size() - limit));
		}
		prefix = TTR("Data: ");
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
	String block = TTR("(Dropped data: ") + prefix + body + TTR(")");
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
				preview = preview.substr(0, 220) + TTR("...");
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
		chat_status->set_text(vformat(TTR("Added %d attachments; add your request and press Enter to send."),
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
		chat_status->set_text(TTR("Action inserted into the input; add your request and press Enter to send."));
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
	const Color accent = _agent_chip_accent(p_index);
	Color bg;
	if (p_hover) {
		const String style = EditorAtmosphere::current_style();
		if (style != "graphite") {
			const EditorAtmosphere::Palette palette = EditorAtmosphere::get_palette(style);
			bg = palette.surface_alt.lerp(accent, 0.20f);
		} else {
			bg = Color(0.095f + accent.r * 0.16f, 0.110f + accent.g * 0.16f, 0.140f + accent.b * 0.16f);
		}
	} else {
		bg = _agent_tinted_surface(accent, 0.05f);
	}
	const Color border = p_hover ? accent : _agent_tinted_border(accent, 0.18f);
	// Keep the hover style's corner and padding identical to the resting chip:
	// changing either one on hover makes the label jump under the cursor, which
	// reads as a broken click.
	p_chip->add_theme_style_override("panel", _agent_stylebox(bg, border, 0, 10, 1));
}

void AgentDock::_attach_game_context() {
	_insert_composer_text(_game_context_block());
}

void AgentDock::_notification(int p_what) {
	EditorDock::_notification(p_what);
	if (p_what == NOTIFICATION_READY) {
		callable_mp(this, &AgentDock::_relocalize_static_chrome).call_deferred();
		callable_mp(this, &AgentDock::_restore_dock_width).call_deferred();
	}
	if (p_what == NOTIFICATION_TRANSLATION_CHANGED) {
		chrome_localized = false;
	}
	if (p_what == NOTIFICATION_PROCESS) {
		if (!chrome_localized && TTR("Auto Approve") != "Auto Approve") {
			chrome_localized = true;
			_relocalize_static_chrome();
		}
		// Relative queue/activity times are a live surface. Rebuild nothing;
		// only repaint the existing time labels once per second so scroll,
		// focus and open menus stay where the user left them.
		const uint64_t now_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
		// The running indicator's clock is the only part that must move while a
		// turn streams: repaint the elapsed suffix in place, never the transcript.
		if (chat_status_live && chat_status != nullptr && chat_run_started_ms != 0 && now_ms >= status_hold_ms &&
				(chat_status_tick_ms == 0 || now_ms >= chat_status_tick_ms + 1000)) {
			chat_status_tick_ms = now_ms;
			chat_status->set_text(chat_status_base + String::utf8(" · ") +
					_run_elapsed_label(now_ms - chat_run_started_ms));
		}
		if (workbench_surface != nullptr && workbench_surface->is_visible() &&
				(workbench_time_refresh_ms == 0 || now_ms >= workbench_time_refresh_ms + 1000)) {
			workbench_time_refresh_ms = now_ms;
			_refresh_workbench_relative_times();
		}
		_update_dock_resize_handle_rect();
		if (region_labels_overlay != nullptr && region_labels_overlay->is_visible() &&
				(region_labels_refresh_ms == 0 || now_ms >= region_labels_refresh_ms + 150)) {
			region_labels_refresh_ms = now_ms;
			_update_region_labels();
		}
	}
	if (p_what == NOTIFICATION_RESIZED) {
		const bool compact = get_size().x < 320;
		if (chat_model_button != nullptr) {
			chat_model_button->set_visible(!compact);
		}
		if (game_context_bar != nullptr) {
			game_context_bar->set_visible(!compact);
		}
		Control *action_menu = Object::cast_to<Control>(find_child("ChatActionMenu", true, false));
		if (action_menu != nullptr) {
			action_menu->set_visible(!compact);
		}
		if (chat_empty != nullptr) {
			Node *grid_node = chat_empty->find_child("ChatEmptyGrid", true, false);
			GridContainer *empty_grid = Object::cast_to<GridContainer>(grid_node);
			if (empty_grid != nullptr) {
				empty_grid->set_columns(get_size().x < 460 ? 1 : 2);
			}
		}
		if (artifact_drop_overlay != nullptr && artifact_drop_overlay->is_visible()) {
			_update_artifact_drop_overlay();
		}
		if (chat_model_popup != nullptr && chat_model_popup->is_visible()) {
			callable_mp(this, &AgentDock::_place_chat_model_popup).call_deferred();
		}
		if (region_labels_overlay != nullptr && region_labels_overlay->is_visible()) {
			_update_region_labels();
		}
	}
	if (p_what == NOTIFICATION_DRAG_BEGIN) {
		const Variant drag_data = get_viewport() != nullptr ? get_viewport()->gui_get_drag_data() : Variant();
		_show_artifact_drop_overlay(_can_drop_artifact(Vector2(), drag_data), drag_data);
	}
	if (p_what == NOTIFICATION_DRAG_END) {
		_show_artifact_drop_overlay(false);
	}
	if (p_what == EditorSettings::NOTIFICATION_EDITOR_SETTINGS_CHANGED) {
		EditorSettings *settings = EditorSettings::get_singleton();
		if (settings != nullptr &&
				settings->check_changed_settings_in_group("interface/theme/atmosphere")) {
			// Changing the global theme in Editor Settings must also release the
			// legacy agent-only key, otherwise the migration fallback would keep
			// restoring the old animated theme on the next launch.
			const String global_style = EditorAtmosphere::normalize_style(
					String(settings->get_setting("interface/theme/atmosphere")));
			if (global_style == "graphite") {
				settings->set_setting("agent/ui/theme", "graphite");
			}
		}
		if (settings != nullptr &&
				(settings->check_changed_settings_in_group("interface/theme/atmosphere") ||
						settings->check_changed_settings_in_group("agent/ui/theme"))) {
			const String style_id = EditorAtmosphere::current_style();
			if (_agent_theme_id(ui_theme_id) != style_id) {
				_apply_ui_theme(_agent_theme_index(style_id), false);
			}
		}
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

void AgentDock::_update_dock_resize_handle_rect() {
	if (dock_resize_handle == nullptr) {
		return;
	}
	const bool should_show = is_visible_in_tree();
	if (dock_resize_handle->is_visible() != should_show) {
		dock_resize_handle->set_visible(should_show);
	}
	if (!should_show) {
		return;
	}
	const Vector2 target_pos = get_global_rect().position;
	const Size2 target_size(6.0f, MAX(24.0f, get_size().y));
	if (dock_resize_handle->get_position() != target_pos) {
		dock_resize_handle->set_position(target_pos);
	}
	if (dock_resize_handle->get_size() != target_size) {
		dock_resize_handle->set_size(target_size);
	}
}

void AgentDock::_on_dock_resize_handle_input(const Ref<InputEvent> &p_event) {
	Ref<InputEventMouseButton> button = p_event;
	if (button.is_valid() && button->get_button_index() == MouseButton::LEFT) {
		AgentDockResizeHandle *handle = static_cast<AgentDockResizeHandle *>(dock_resize_handle);
		if (button->is_pressed()) {
			if (button->is_double_click()) {
				dock_resize_dragging = false;
				if (handle != nullptr) {
					handle->dragging = false;
					handle->queue_redraw();
				}
				_apply_dock_width(float(kAgentDockWidthDefault));
				return;
			}
			dock_resize_dragging = true;
			dock_resize_start_x = button->get_global_position().x;
			dock_resize_start_width = get_size().x;
			if (handle != nullptr) {
				handle->dragging = true;
				handle->queue_redraw();
			}
		} else if (dock_resize_dragging) {
			dock_resize_dragging = false;
			if (handle != nullptr) {
				handle->dragging = false;
				handle->queue_redraw();
			}
		}
		return;
	}
	Ref<InputEventMouseMotion> motion = p_event;
	if (dock_resize_dragging && motion.is_valid()) {
		const float moved = dock_resize_start_x - motion->get_global_position().x;
		_apply_dock_width(dock_resize_start_width + moved);
	}
}

void AgentDock::_apply_dock_width(float p_width, bool p_persist) {
	const int target = CLAMP(int(Math::round(p_width)), kAgentDockWidthMin, kAgentDockWidthMax);
	SplitContainer *main_hsplit = nullptr;
	Node *cursor = get_parent();
	while (cursor != nullptr) {
		if (String(cursor->get_name()) == "DockHSplitMain") {
			main_hsplit = Object::cast_to<SplitContainer>(cursor);
			break;
		}
		cursor = cursor->get_parent();
	}
	if (main_hsplit != nullptr) {
		Node *branch = this;
		while (branch->get_parent() != nullptr && branch->get_parent() != main_hsplit) {
			branch = branch->get_parent();
		}
		int dragger = -1;
		Control *branch_control = Object::cast_to<Control>(branch);
		if (branch_control != nullptr) {
			PackedInt32Array offsets = main_hsplit->get_split_offsets();
			// The right dock column is the final slot; its split offset is always
			// the last boundary, even when the left dock column is hidden.
			dragger = offsets.size() - 1;
			if (dragger >= 0) {
				// Move the boundary by the observed delta so the right column lands
				// on the requested width regardless of the other dock slots.
				Control *slot = Object::cast_to<Control>(get_parent());
				const int chrome = slot != nullptr ? MAX(0, int(Math::round(slot->get_size().x - get_size().x))) : 0;
				const int current_column = int(Math::round(branch_control->get_size().x));
				const int delta = (target + chrome) - current_column;
				offsets.write[dragger] = offsets[dragger] - delta;
				main_hsplit->set_split_offsets(offsets);
				main_hsplit->clamp_split_offset(dragger);
			}
		}
	}
	if (p_persist) {
		EditorSettings *settings = EditorSettings::get_singleton();
		if (settings != nullptr) {
			settings->set_setting("agent/ui/dock_width", target);
		}
	}
}

void AgentDock::_restore_dock_width() {
	int width = kAgentDockWidthDefault;
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings != nullptr && settings->has_setting("agent/ui/dock_width")) {
		width = int(settings->get_setting("agent/ui/dock_width"));
	}
	_apply_dock_width(float(width), false);
	_update_dock_resize_handle_rect();
}

void AgentDock::_ensure_region_labels_overlay() {
	if (region_labels_overlay != nullptr) {
		return;
	}
	EditorNode *editor = EditorNode::get_singleton();
	if (editor == nullptr || editor->get_gui_base() == nullptr) {
		return;
	}
	Control *gui = editor->get_gui_base();
	Control *overlay = memnew(Control);
	overlay->set_name("AgentRegionLabelsOverlay");
	overlay->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	overlay->set_z_index(50);
	gui->add_child(overlay);
	overlay->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	overlay->set_visible(false);
	region_labels_overlay = overlay;

	const String panel_names[4] = {
		"RegionLabelEditorLeft",
		"RegionLabelEditorCenter",
		"RegionLabelEditorBottom",
		"RegionLabelAgentRight",
	};
	const String badge_names[4] = {
		"RegionLabelTextEditorLeft",
		"RegionLabelTextEditorCenter",
		"RegionLabelTextEditorBottom",
		"RegionLabelTextAgentRight",
	};
	const String badge_texts[4] = {
		TTR("Editor region - Scene / Files"),
		TTR("Editor region - 3D / Script / Game"),
		TTR("Editor region - Output / Debugger"),
		TTR("Agent dock - Chat / Approval / Input"),
	};
	const Color outline = Color(0.36f, 0.61f, 1.0f);
	const Color agent_outline(0.89f, 0.29f, 0.49f);
	for (int i = 0; i < 4; i++) {
		const Color tint = i == 3 ? agent_outline : outline;
		Panel *panel = memnew(Panel);
		panel->set_name(panel_names[i]);
		panel->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		panel->add_theme_style_override("panel",
				_agent_stylebox(Color(tint.r, tint.g, tint.b, 0.045f), Color(tint.r, tint.g, tint.b, 0.72f), 0, 0, 2));
		overlay->add_child(panel);
		region_label_panels.push_back(panel);

		Panel *badge_bg = memnew(Panel);
		badge_bg->set_name(badge_names[i] + "Bg");
		badge_bg->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		badge_bg->add_theme_style_override("panel",
				_agent_stylebox(Color(0.045f, 0.052f, 0.065f, 0.92f), Color(tint.r, tint.g, tint.b, 0.86f), 4, 0, 1));
		overlay->add_child(badge_bg);
		region_label_badge_bgs.push_back(badge_bg);

		Label *badge = memnew(Label);
		badge->set_name(badge_names[i]);
		badge->set_text(badge_texts[i]);
		badge->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		badge->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		badge->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
		badge->add_theme_font_size_override("font_size", 12);
		badge->add_theme_color_override("font_color", Color(tint.r, tint.g, tint.b, 0.98f).lerp(Color(1, 1, 1), 0.55f));
		overlay->add_child(badge);
		region_label_badges.push_back(badge);
	}
}

void AgentDock::_set_region_labels_visible(bool p_visible) {
	if (p_visible) {
		_ensure_region_labels_overlay();
		if (region_labels_overlay == nullptr) {
			return;
		}
	}
	region_labels_visible = p_visible;
	if (region_labels_overlay != nullptr) {
		region_labels_overlay->set_visible(p_visible);
		if (p_visible) {
			region_labels_refresh_ms = 0;
			_update_region_labels();
		}
	}
	if (region_labels_toggle != nullptr) {
		region_labels_toggle->set_pressed_no_signal(p_visible);
		region_labels_toggle->set_tooltip_text(p_visible ? TTR("Hide region labels") : TTR("Show region labels"));
	}
	if (header_more != nullptr) {
		PopupMenu *popup = header_more->get_popup();
		const int index = popup->get_item_index(11);
		if (index >= 0) {
			popup->set_item_checked(index, p_visible);
		}
	}
}

void AgentDock::_toggle_region_labels() {
	_set_region_labels_visible(!region_labels_visible);
}

void AgentDock::_update_region_labels() {
	if (region_labels_overlay == nullptr || !region_labels_overlay->is_visible()) {
		return;
	}
	Control *parent = Object::cast_to<Control>(region_labels_overlay->get_parent());
	if (parent == nullptr) {
		return;
	}
	region_labels_overlay->set_position(Vector2());
	region_labels_overlay->set_size(parent->get_size());
	const Vector2 origin = region_labels_overlay->get_global_position();

	Rect2 rects[4];
	bool has_rect[4] = { false, false, false, false };

	Node *main_hsplit = parent->find_child("DockHSplitMain", true, false);
	if (main_hsplit != nullptr) {
		Rect2 left_union;
		bool left_any = false;
		const char *left_names[2] = { "DockVSplitLeftL", "DockVSplitLeftR" };
		for (int i = 0; i < 2; i++) {
			Control *left = Object::cast_to<Control>(main_hsplit->find_child(left_names[i], true, false));
			if (left == nullptr || !left->is_visible_in_tree()) {
				continue;
			}
			const Rect2 r = left->get_global_rect();
			if (r.size.x < 20.0f || r.size.y < 20.0f) {
				continue;
			}
			if (!left_any) {
				left_union = r;
				left_any = true;
			} else {
				const float min_x = MIN(left_union.position.x, r.position.x);
				const float min_y = MIN(left_union.position.y, r.position.y);
				const float max_x = MAX(left_union.position.x + left_union.size.x, r.position.x + r.size.x);
				const float max_y = MAX(left_union.position.y + left_union.size.y, r.position.y + r.size.y);
				left_union = Rect2(min_x, min_y, max_x - min_x, max_y - min_y);
			}
		}
		if (left_any) {
			rects[0] = Rect2(left_union.position - origin, left_union.size);
			has_rect[0] = true;
		}

		Control *center = Object::cast_to<Control>(main_hsplit->find_child("DockVSplitCenter", true, false));
		Control *bottom = nullptr;
		if (EditorNode::get_singleton() != nullptr && EditorNode::get_singleton()->get_bottom_panel() != nullptr) {
			bottom = Object::cast_to<Control>(EditorNode::get_singleton()->get_bottom_panel());
		}
		Rect2 bottom_rect;
		bool bottom_valid = bottom != nullptr && bottom->is_visible_in_tree() &&
				bottom->get_global_rect().size.y > 20.0f && bottom->get_global_rect().size.x > 20.0f;
		if (bottom_valid) {
			bottom_rect = bottom->get_global_rect();
			rects[2] = Rect2(bottom_rect.position - origin, bottom_rect.size);
			has_rect[2] = true;
		}
		if (center != nullptr && center->is_visible_in_tree()) {
			Rect2 center_rect = center->get_global_rect();
			if (bottom_valid && bottom_rect.position.y > center_rect.position.y &&
					bottom_rect.position.y < center_rect.position.y + center_rect.size.y) {
				center_rect.size.y = bottom_rect.position.y - center_rect.position.y;
			}
			if (center_rect.size.x > 20.0f && center_rect.size.y > 20.0f) {
				rects[1] = Rect2(center_rect.position - origin, center_rect.size);
				has_rect[1] = true;
			}
		}
	}
	if (is_visible_in_tree()) {
		const Rect2 self_rect = get_global_rect();
		rects[3] = Rect2(self_rect.position - origin, self_rect.size);
		has_rect[3] = self_rect.size.x > 20.0f && self_rect.size.y > 20.0f;
	}

	for (int i = 0; i < 4 && i < region_label_panels.size() && i < region_label_badges.size() && i < region_label_badge_bgs.size(); i++) {
		Control *panel = region_label_panels[i];
		Control *badge_bg = region_label_badge_bgs[i];
		Label *badge = region_label_badges[i];
		if (panel == nullptr || badge_bg == nullptr || badge == nullptr) {
			continue;
		}
		if (!has_rect[i] || rects[i].size.x < 30.0f || rects[i].size.y < 24.0f) {
			panel->set_visible(false);
			badge_bg->set_visible(false);
			badge->set_visible(false);
			continue;
		}
		panel->set_visible(true);
		panel->set_position(rects[i].position);
		panel->set_size(rects[i].size);
		const Ref<Font> badge_font = badge->get_theme_font("font");
		const float text_width = badge_font.is_valid()
				? badge_font->get_string_size(badge->get_text(), HORIZONTAL_ALIGNMENT_LEFT, -1, 10).x
				: 180.0f;
		const float max_width = MAX(60.0f, rects[i].size.x - 20.0f);
		const float badge_width = MIN(MAX(140.0f, text_width * 1.2f + 24.0f), max_width);
		const Vector2 badge_pos = rects[i].position + Vector2(10, 8);
		badge_bg->set_visible(true);
		badge_bg->set_position(badge_pos);
		badge_bg->set_size(Size2(badge_width, 24.0f));
		badge->set_visible(true);
		badge->set_position(badge_pos + Vector2(8, 2));
		badge->set_size(Size2(badge_width - 16.0f, 20.0f));
	}
}

AgentDock::AgentDock() {
	set_name("Agent");
	set_title(TTR("Agent"));
	// The dock follows the editor language. Text is authored as English
	// msgids with TTR(), and Godot re-translates labels when the locale changes.
	set_auto_translate_mode(AUTO_TRANSLATE_MODE_ALWAYS);
	set_icon_name("Node3D");
	// The agent is part of the editor, not a popup tool. Keep it in the
	// right-hand dock stack; no floating window, no auto-promoted sidecar.
	set_default_slot(EditorDock::DOCK_SLOT_RIGHT_UL);
	set_side_locked(true);
	set_closable(false);
	set_available_layouts(EditorDock::DOCK_LAYOUT_VERTICAL | EditorDock::DOCK_LAYOUT_HORIZONTAL);
	set_custom_minimum_size(Size2(kAgentDockWidthMin, 300));
	set_theme(_make_agent_theme());
	set_process_unhandled_key_input(true);
	set_process(true);

	VBoxContainer *box = memnew(VBoxContainer);
	box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	box->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	box->add_theme_constant_override("separation", 0);

	// Keep the page stack and the animated atmosphere in one regular child of
	// the dock. The atmosphere is painted above the box but below the artifact
	// drop and history overlays that are added later, so opening those layers
	// never leaves particles floating on top of their controls.
	MarginContainer *content_root = memnew(MarginContainer);
	content_root->set_name("AgentContentRoot");
	add_child(content_root);
	content_root->add_child(box);

	header_panel = memnew(PanelContainer);
	header_panel->set_name("AgentHeader");
	Ref<StyleBoxFlat> header_style = _agent_stylebox(kAgentPanel, kAgentBorder, 0, 0, 0);
	header_style->set_border_width(SIDE_BOTTOM, 1);
	header_style->set_border_color(kAgentBorder);
	header_panel->add_theme_style_override("panel", header_style);
	header_panel->set_custom_minimum_size(Size2(0, 48));
	box->add_child(header_panel);

	HBoxContainer *header_row = memnew(HBoxContainer);
	header_row->add_theme_constant_override("separation", 6);
	header_panel->add_child(header_row);

	history_button = memnew(Button);
	history_button->set_name("ChatHistoryButton");
	history_button->set_text(String::utf8("☰"));
	history_button->set_flat(true);
	history_button->set_focus_mode(Control::FOCUS_ALL);
	history_button->set_tooltip_text(TTR("Chat History"));
	history_button->set_custom_minimum_size(Size2(24, 24));
	history_button->add_theme_font_size_override("font_size", 16);
	history_button->connect("pressed", callable_mp(this, &AgentDock::_toggle_chat_history));
	header_row->add_child(history_button);

	new_chat_button = memnew(Button);
	new_chat_button->set_name("ChatNewButton");
	new_chat_button->set_text(String::utf8("＋"));
	new_chat_button->set_flat(true);
	new_chat_button->set_focus_mode(Control::FOCUS_ALL);
	new_chat_button->set_tooltip_text(TTR("New Chat"));
	new_chat_button->set_custom_minimum_size(Size2(24, 24));
	new_chat_button->add_theme_font_size_override("font_size", 17);
	new_chat_button->connect("pressed", callable_mp(this, &AgentDock::_reset_chat));
	header_row->add_child(new_chat_button);

	VBoxContainer *title_box = memnew(VBoxContainer);
	title_box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	title_box->add_theme_constant_override("separation", -6);
	header_row->add_child(title_box);

	HBoxContainer *title_line = memnew(HBoxContainer);
	title_line->add_theme_constant_override("separation", 6);
	title_box->add_child(title_line);

	session_title_label = memnew(Label);
	session_title_label->set_name("ChatSessionTitle");
	session_title_label->set_text(TTR("New Chat"));
	// A shrunken Label reports almost no minimum width once ellipsis is enabled,
	// so the title was allocated 21 px and the overrun trimmer erased the text.
	// Reserve a real column and clip at the end instead.
	session_title_label->set_custom_minimum_size(Size2(130, 0));
	session_title_label->set_h_size_flags(Control::SIZE_FILL);
	session_title_label->set_clip_text(true);
	session_title_label->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	session_title_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	session_title_label->add_theme_font_size_override("font_size", 14);
	session_title_label->add_theme_color_override("font_color", kAgentText);
	title_line->add_child(session_title_label);

	// A one-glance team status. It stays hidden until a team is active and
	// intentionally sits on the session title line instead of consuming a row.
	chat_team_badge = memnew(Button);
	chat_team_badge->set_name("ChatTeamBadge");
	chat_team_badge->set_text(TTR("Team -"));
	chat_team_badge->set_flat(true);
	chat_team_badge->set_focus_mode(Control::FOCUS_NONE);
	chat_team_badge->set_tooltip_text(TTR("Team running and queue status; click to open the workbench"));
	chat_team_badge->add_theme_font_size_override("font_size", 12);
	chat_team_badge->add_theme_color_override("font_color", Color(0.55f, 0.76f, 1.0f));
	chat_team_badge->set_custom_minimum_size(Size2(64, 20));
	// The badge sits on the same line as the title and the header meta group, so
	// it keeps a fixed column and clips instead of claiming its full text width
	// and pushing the jobs chip off the dock's right edge.
	chat_team_badge->set_clip_text(true);
	chat_team_badge->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_team_badge->set_visible(false);
	chat_team_badge->connect("pressed", callable_mp(this, &AgentDock::_open_workbench));
	title_line->add_child(chat_team_badge);

	status_label = memnew(Label);
	status_label->set_name("AgentStatus");
	status_label->set_text(TTR("Agent host initializing..."));
	status_label->set_autowrap_mode(TextServer::AUTOWRAP_OFF);
	status_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	// A clipped Label reports almost no minimum width, so the header meta group
	// (jobs, settings, more) keeps its own column instead of being pushed past
	// the dock's right edge when the title and team badge are wide.
	status_label->set_clip_text(true);
	status_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	status_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
	status_label->add_theme_font_size_override("font_size", 12);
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
	session_meta_label->add_theme_font_size_override("font_size", 12);
	session_meta_label->add_theme_constant_override("line_spacing", -4);
	session_meta_label->add_theme_color_override("font_color", kAgentMuted);
	// The second line owns the whole width, so the background-work chip lives
	// here instead of competing with the title line for the header's right edge.
	HBoxContainer *meta_line = memnew(HBoxContainer);
	meta_line->add_theme_constant_override("separation", 6);
	session_meta_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	meta_line->add_child(session_meta_label);
	title_box->add_child(meta_line);

	// Keep the old brand/tool labels for compatibility with layout probes and
	// existing status refreshes, but do not spend header space on them.
	Label *brand = memnew(Label);
	brand->set_name("AgentBrand");
	brand->set_text(TTR("Agent"));
	brand->add_theme_font_size_override("font_size", 16);
	brand->add_theme_color_override("font_color", kAgentText);
	brand->set_visible(false);
	header_row->add_child(brand);

	Label *brand_kicker = memnew(Label);
	brand_kicker->set_name("AgentKicker");
	brand_kicker->set_text(TTR("Game Development"));
	brand_kicker->set_visible(false);
	header_row->add_child(brand_kicker);

	tools_label = memnew(Label);
	tools_label->set_name("AgentTools");
	tools_label->set_text(String::utf8("—"));
	tools_label->set_visible(false);
	header_row->add_child(tools_label);

	HBoxContainer *header_meta = memnew(HBoxContainer);
	header_meta->set_alignment(BoxContainer::ALIGNMENT_CENTER);
	header_meta->set_h_size_flags(Control::SIZE_SHRINK_END);
	header_meta->add_theme_constant_override("separation", 2);
	header_row->add_child(header_meta);

	// DSH ui-jobs trigger. dsh puts it on the session header; the local header is
	// already at its minimum width, so the chip lives in the composer toolbar
	// where the running count stays visible instead of being clipped.
	chat_jobs_button = nullptr;

	region_labels_toggle = memnew(Button);
	region_labels_toggle->set_name("RegionLabelsToggle");
	region_labels_toggle->set_text(TTR("Labels"));
	region_labels_toggle->set_flat(true);
	region_labels_toggle->set_toggle_mode(true);
	region_labels_toggle->set_focus_mode(Control::FOCUS_ALL);
	region_labels_toggle->set_tooltip_text(TTR("Show region labels"));
	region_labels_toggle->set_custom_minimum_size(Size2(28, 24));
	region_labels_toggle->add_theme_font_size_override("font_size", 12);
	region_labels_toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_region_labels));
	header_meta->add_child(region_labels_toggle);

	header_settings = memnew(Button);
	header_settings->set_name("AgentHeaderSettings");
	header_settings->set_text(String::utf8("⚙"));
	header_settings->set_flat(true);
	header_settings->set_focus_mode(Control::FOCUS_ALL);
	header_settings->set_tooltip_text(TTR("Settings"));
	header_settings->set_custom_minimum_size(Size2(24, 24));
	header_settings->add_theme_font_size_override("font_size", 15);
	header_settings->connect("pressed", callable_mp(this, &AgentDock::_open_settings));
	header_meta->add_child(header_settings);

	header_more = memnew(MenuButton);
	header_more->set_name("AgentHeaderMore");
	header_more->set_text(String::utf8("⋯"));
	header_more->set_flat(true);
	header_more->set_focus_mode(Control::FOCUS_ALL);
	header_more->set_tooltip_text(TTR("More"));
	header_more->set_custom_minimum_size(Size2(24, 24));
	header_more->add_theme_font_size_override("font_size", 15);
	PopupMenu *header_popup = header_more->get_popup();
	header_popup->set_name("AgentHeaderMorePopup");
	header_popup->add_item(TTR("New Chat"), 0);
	header_popup->add_item(TTR("Session History"), 1);
	header_popup->add_separator();
	header_popup->add_item(TTR("Team"), 2);
	header_popup->add_item(TTR("Approval Preferences"), 8);
	header_popup->add_item(TTR("Read-only Lock"), 10);
	header_popup->add_separator();
	header_popup->add_item(TTR("Context"), 6);
	header_popup->add_item(TTR("Source Text"), 7);
	header_popup->add_check_item(TTR("Region Labels"), 11);
	header_popup->add_separator();
	header_popup->add_item(TTR("Settings"), 5);
	header_popup->connect("id_pressed", callable_mp(this, &AgentDock::_on_header_more_pressed));
	header_meta->add_child(header_more);

	// Single right-dock scheme: no workspace tab strip, no movable rail. The
	// hidden WorkbenchNav below remains only for legacy deep links and probes.
	dock_body = memnew(HBoxContainer);
	dock_body->set_name("AgentDockBody");
	dock_body->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	dock_body->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	dock_body->add_theme_constant_override("separation", 0);
	box->add_child(dock_body);

	dock_page_column = memnew(VBoxContainer);
	dock_page_column->set_name("AgentDockPageColumn");
	dock_page_column->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	dock_page_column->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	dock_page_column->add_theme_constant_override("separation", 0);
	dock_body->add_child(dock_page_column);

	tabs = memnew(TabContainer);
	tabs->set_name("WorkbenchTabs");
	tabs->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	tabs->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	tabs->set_tabs_visible(false);
	tabs->connect("tab_changed", callable_mp(this, &AgentDock::_on_workbench_tab_changed));
	dock_page_column->add_child(tabs);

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
		nav_button->add_theme_font_size_override("font_size", 13);
		nav_button->connect("pressed", callable_mp(this, &AgentDock::_select_workbench_tab).bind(i));
		workbench_nav->add_child(nav_button);
		workbench_nav_buttons.push_back(nav_button);
	}
	// Keep the eight-page TabContainer hidden as a compatibility contract for
	// deep links, while the visible dock is one conversation surface.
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
	dock_page_column->add_child(workbench_context_bar);
	dock_page_column->move_child(workbench_context_bar, 0);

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
	workbench_context_text->set_max_lines_visible(2);
	workbench_context_text->set_clip_text(true);
	workbench_context_text->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_context_text->set_custom_minimum_size(Size2(0, 26));
	workbench_context_text->add_theme_font_size_override("font_size", 12);
	workbench_context_text->add_theme_color_override("font_color", kAgentMuted);
	context_row->add_child(workbench_context_text);

	Button *context_action = memnew(Button);
	context_action->set_name("WorkbenchContextAction");
	context_action->set_text(TTR("Chat"));
	context_action->set_focus_mode(Control::FOCUS_ALL);
	context_action->set_custom_minimum_size(Size2(34, 0));
	context_action->add_theme_font_size_override("font_size", 12);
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
	sidebar_title->add_theme_font_size_override("font_size", 14);
	sidebar_title->add_theme_color_override("font_color", kAgentText);
	chat_session_row->add_child(sidebar_title);

	Button *history_new = memnew(Button);
	history_new->set_name("ChatHistoryNew");
	history_new->set_text(String::utf8("＋"));
	history_new->set_flat(true);
	history_new->set_focus_mode(Control::FOCUS_ALL);
	history_new->set_tooltip_text(TTR("New Chat"));
	history_new->add_theme_font_size_override("font_size", 15);
	history_new->connect("pressed", callable_mp(this, &AgentDock::_reset_chat));
	chat_session_row->add_child(history_new);

	chat_select = memnew(OptionButton);
	chat_select->set_name("ChatSelect");
	chat_select->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_select->set_fit_to_longest_item(false);
	chat_select->set_clip_text(true);
	chat_select->set_tooltip_text(TTR("Switch chats; other chats keep running in the background, and you can switch even while this chat is busy"));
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
	history_close->set_tooltip_text(TTR("Close Chat History"));
	history_close->add_theme_font_size_override("font_size", 15);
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
	role_label->set_text(TTR("Role"));
	role_label->add_theme_font_size_override("font_size", 13);
	role_label->add_theme_color_override("font_color", kAgentMuted);
	role_row->add_child(role_label);

	role_select = memnew(OptionButton);
	role_select->set_name("ChatRoleSelect");
	role_select->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	role_select->set_fit_to_longest_item(false);
	role_select->set_clip_text(true);
	role_select->set_tooltip_text(TTR("Role assigned to this chat by the project team policy; affects tool visibility and execution permission only"));
	role_select->connect("item_selected", callable_mp(this, &AgentDock::_select_role));
	role_row->add_child(role_select);

	roles_menu = memnew(MenuButton);
	roles_menu->set_name("ChatRolesMenu");
	roles_menu->set_text(TTR("Multi-role"));
	roles_menu->set_tooltip_text(TTR("Select multiple project roles for this chat; tool permissions are combined, and any role can deny"));
	roles_menu->get_popup()->set_hide_on_checkable_item_selection(false);
	roles_menu->get_popup()->connect("index_pressed", callable_mp(this, &AgentDock::_toggle_role));
	role_row->add_child(roles_menu);

	role_status = memnew(Label);
	role_status->set_name("ChatRoleStatus");
	role_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	role_status->add_theme_font_size_override("font_size", 12);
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
	history_clear_done->set_text(TTR("Clear Finished"));
	history_clear_done->set_flat(true);
	history_clear_done->set_focus_mode(Control::FOCUS_ALL);
	history_clear_done->set_tooltip_text(TTR("Delete all chats that are not running or current; confirmation required"));
	history_clear_done->add_theme_font_size_override("font_size", 12);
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
	chat_phase->set_text(TTR("Idle"));
	chat_phase->add_theme_font_size_override("font_size", 13);
	chat_phase->add_theme_color_override("font_color", kAgentAccent);
	phase_panel->add_child(chat_phase);

	work_mode_badge = memnew(Label);
	work_mode_badge->set_name("WorkModeBadge");
	work_mode_badge->set_text(TTR("Project Policy"));
	work_mode_badge->add_theme_font_size_override("font_size", 12);
	work_mode_badge->add_theme_color_override("font_color", kAgentMuted);
	work_mode_badge->set_tooltip_text(TTR("Current work mode: sets team roles, duties, and work hints; the permission tier controls tool scope separately"));
	chat_header->add_child(work_mode_badge);

	Control *header_spacer = memnew(Control);
	header_spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_header->add_child(header_spacer);

	context_toggle = memnew(Button);
	context_toggle->set_name("ContextToggle");
	context_toggle->set_text(TTR("Context"));
	context_toggle->set_focus_mode(Control::FOCUS_ALL);
	context_toggle->set_tooltip_text(TTR("View token budget, truncation, and project snapshot for this request"));
	context_toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_context));
	chat_header->add_child(context_toggle);

	chat_raw_toggle = memnew(Button);
	chat_raw_toggle->set_name("ChatRawToggle");
	chat_raw_toggle->set_text(TTR("Raw"));
	chat_raw_toggle->set_focus_mode(Control::FOCUS_ALL);
	chat_raw_toggle->set_tooltip_text(TTR("Switch between card view and the raw transcript"));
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

	game_context_scene_chip = _make_context_chip(
			"Scene", "GameContextSceneChip", "GameContextScene", game_context_scene,
			"PackedScene", kAgentAccent);
	game_context_scene_chip->set_tooltip_text(TTR("Current edited scene; click to locate in the editor"));
	game_context_scene_chip->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	game_context_scene_chip->connect("gui_input", callable_mp(this, &AgentDock::_on_game_context_chip_input).bind(0));
	game_context_row->add_child(game_context_scene_chip);

	game_context_selection_chip = _make_context_chip(
			TTR("Selection"), "GameContextSelectionChip", "GameContextSelection", game_context_selection,
			"Node3D", kAgentGreen);
	game_context_selection_chip->set_tooltip_text(TTR("Node selected in the scene tree; click to locate in the editor"));
	game_context_selection_chip->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	game_context_selection_chip->connect("gui_input", callable_mp(this, &AgentDock::_on_game_context_chip_input).bind(1));
	game_context_row->add_child(game_context_selection_chip);

	game_context_script_chip = _make_context_chip(
			TTR("Script"), "GameContextScriptChip", "GameContextScript", game_context_script,
			"Script", kAgentPurple);
	game_context_script_chip->set_tooltip_text(TTR("File open in the script editor; click to locate in the editor"));
	game_context_script_chip->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	game_context_script_chip->connect("gui_input", callable_mp(this, &AgentDock::_on_game_context_chip_input).bind(2));
	game_context_row->add_child(game_context_script_chip);

	auto add_context_remove = [this](PanelContainer *p_chip, const String &p_name, int p_kind) {
		HBoxContainer *chip_row = Object::cast_to<HBoxContainer>(p_chip->get_child(0));
		if (chip_row == nullptr) {
			return;
		}
		Button *remove = memnew(Button);
		remove->set_name(p_name);
		remove->set_text(String::utf8("×"));
		remove->set_flat(true);
		remove->set_focus_mode(Control::FOCUS_NONE);
		remove->set_custom_minimum_size(Size2(16, 16));
		remove->add_theme_font_size_override("font_size", 12);
		remove->add_theme_color_override("font_color", kAgentMuted);
		remove->set_tooltip_text(TTR("Remove from context"));
		remove->connect("pressed", callable_mp(this, &AgentDock::_set_game_context_visible).bind(p_kind, false));
		chip_row->add_child(remove);
	};
	add_context_remove(game_context_scene_chip, "GameContextSceneRemove", 0);
	add_context_remove(game_context_selection_chip, "GameContextSelectionRemove", 1);
	add_context_remove(game_context_script_chip, "GameContextScriptRemove", 2);

	game_context_add = memnew(MenuButton);
	game_context_add->set_name("GameContextAdd");
	game_context_add->set_text(String::utf8("+"));
	game_context_add->set_flat(true);
	game_context_add->set_focus_mode(Control::FOCUS_ALL);
	game_context_add->set_custom_minimum_size(Size2(24, 24));
	game_context_add->set_tooltip_text(TTR("Add or remove editor context"));
	PopupMenu *context_add_popup = game_context_add->get_popup();
	context_add_popup->set_name("GameContextAddPopup");
	context_add_popup->add_check_item(TTR("Scene"), 0);
	context_add_popup->add_check_item(TTR("Selection"), 1);
	context_add_popup->add_check_item(TTR("Script"), 2);
	context_add_popup->set_item_checked(0, true);
	context_add_popup->set_item_checked(1, true);
	context_add_popup->set_item_checked(2, true);
	context_add_popup->set_hide_on_checkable_item_selection(false);
	context_add_popup->connect("id_pressed", callable_mp(this, &AgentDock::_on_game_context_toggle));
	game_context_row->add_child(game_context_add);

	game_context_refresh = memnew(Button);
	game_context_refresh->set_name("GameContextRefresh");
	game_context_refresh->set_button_icon(_editor_icon("Reload"));
	game_context_refresh->set_flat(true);
	game_context_refresh->set_focus_mode(Control::FOCUS_ALL);
	game_context_refresh->set_custom_minimum_size(Size2(24, 24));
	game_context_refresh->set_tooltip_text(TTR("Refresh the current scene, selected node, and open script"));
	game_context_refresh->connect("pressed", callable_mp(this, &AgentDock::_refresh_game_context));
	game_context_row->add_child(game_context_refresh);

	// Kept as a hidden backing label for the full context block copied into the
	// composer; the chip values above are the only visible part.
	game_context_detail = memnew(Label);
	game_context_detail->set_name("GameContextDetail");
	game_context_detail->set_text(TTR("Selection - | Script -"));
	game_context_detail->set_visible(false);
	game_context_bar->add_child(game_context_detail);

	game_context_attach = memnew(Button);
	game_context_attach->set_name("GameContextAttach");
	game_context_attach->set_text(TTR("@ Context"));
	game_context_attach->set_button_icon(_editor_icon("Forward"));
	game_context_attach->set_custom_minimum_size(Size2(54, 0));
	game_context_attach->add_theme_font_size_override("font_size", 12);
	game_context_attach->set_tooltip_text(TTR("Attach the current scene, selected node, and script to the input"));
	game_context_attach->connect("pressed", callable_mp(this, &AgentDock::_attach_game_context));
	chat_main->add_child(game_context_attach);

	// The execution stage is deliberately outside ChatBodyScroll: it is the
	// "边聊边看" surface, so it must stay visible while the conversation
	// scrolls underneath it. It hides itself when the chat has no activity.

	// The thread and its status strips scroll as one page; the composer stays
	// pinned to the bottom. This keeps the primary input visible at any dock
	// height and avoids a second nested scroll area around the cards.
	chat_split = memnew(VSplitContainer);
	chat_split->set_name("ChatSplit");
	chat_split->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_split->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_main->add_child(chat_split);

	HBoxContainer *chat_scroll_row = memnew(HBoxContainer);
	chat_scroll_row->set_name("ChatScrollRow");
	chat_scroll_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_scroll_row->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_scroll_row->add_theme_constant_override("separation", 0);
	chat_split->add_child(chat_scroll_row);

	chat_body_scroll = memnew(ScrollContainer);
	chat_body_scroll->set_name("ChatBodyScroll");
	chat_body_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_body_scroll->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_body_scroll->set_custom_minimum_size(Size2(0, 120));
	chat_body_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	chat_scroll_row->add_child(chat_body_scroll);

	// dsh TurnNavigator: a rail of ticks beside the transcript, one per turn,
	// that jumps back without scrolling through the whole run. It stays hidden
	// until a thread has more than one turn to navigate.
	chat_turn_rail = memnew(VBoxContainer);
	chat_turn_rail->set_name("ChatTurnRail");
	chat_turn_rail->set_h_size_flags(Control::SIZE_SHRINK_END);
	chat_turn_rail->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_turn_rail->set_custom_minimum_size(Size2(12, 0));
	chat_turn_rail->add_theme_constant_override("separation", 2);
	chat_turn_rail->set_mouse_filter(Control::MOUSE_FILTER_PASS);
	chat_turn_rail->set_clip_contents(true);
	chat_turn_rail->set_visible(false);
	chat_scroll_row->add_child(chat_turn_rail);

	if (chat_body_scroll->get_v_scroll_bar() != nullptr) {
		chat_body_scroll->get_v_scroll_bar()->connect("changed", callable_mp(this, &AgentDock::_on_chat_scroll_changed));
		chat_body_scroll->get_v_scroll_bar()->connect("value_changed", callable_mp(this, &AgentDock::_on_chat_scroll_value_changed));
	}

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
	context_status->set_text(TTR("Context has not been built yet."));
	context_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	context_status->add_theme_font_size_override("font_size", 14);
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

	// First-run readiness is a task-level state, not a status-bar footnote.
	// Keep one clear action here; the full provider form stays in Settings.
	model_setup_banner = memnew(PanelContainer);
	model_setup_banner->set_name("ModelSetupBanner");
	model_setup_banner->set_visible(false);
	Ref<StyleBoxFlat> model_setup_style = _agent_stylebox(
			_agent_tinted_surface(Color(0.85f, 0.65f, 0.32f), 0.05f),
			Color(0.85f, 0.65f, 0.32f, 0.34f), 6, 9, 1);
	model_setup_style->set_border_width(SIDE_LEFT, 3);
	model_setup_banner->add_theme_style_override("panel", model_setup_style);
	chat_body->add_child(model_setup_banner);

	HBoxContainer *model_setup_row = memnew(HBoxContainer);
	model_setup_row->add_theme_constant_override("separation", 10);
	model_setup_banner->add_child(model_setup_row);

	VBoxContainer *model_setup_copy = memnew(VBoxContainer);
	model_setup_copy->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	model_setup_copy->add_theme_constant_override("separation", 1);
	model_setup_row->add_child(model_setup_copy);

	Label *model_setup_title = memnew(Label);
	model_setup_title->set_text(TTR("Connect a model to start"));
	model_setup_title->add_theme_font_size_override("font_size", 15);
	model_setup_title->add_theme_color_override("font_color", Color(0.96f, 0.86f, 0.66f));
	model_setup_copy->add_child(model_setup_title);

	model_setup_detail = memnew(Label);
	model_setup_detail->set_text(TTR("No API key is configured yet. Add an endpoint, model, and key once; the Agent will remember them for this editor."));
	model_setup_detail->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	model_setup_detail->add_theme_font_size_override("font_size", 14);
	model_setup_detail->add_theme_color_override("font_color", kAgentMuted);
	model_setup_copy->add_child(model_setup_detail);

	model_setup_action = memnew(Button);
	model_setup_action->set_name("ModelSetupAction");
	model_setup_action->set_text(TTR("Configure Model"));
	model_setup_action->set_focus_mode(Control::FOCUS_ALL);
	model_setup_action->set_tooltip_text(TTR("Open provider settings; endpoint, model, and API key are required"));
	model_setup_action->connect("pressed", callable_mp(this, &AgentDock::_open_settings));
	model_setup_row->add_child(model_setup_action);

	chat_empty = memnew(VBoxContainer);
	chat_empty->set_name("ChatEmpty");
	chat_empty->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_empty->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_empty->set_alignment(BoxContainer::ALIGNMENT_CENTER);
	chat_empty->add_theme_constant_override("separation", 4);
	chat_body->add_child(chat_empty);

	// The mockup gives the first screen a focal point instead of another gray
	// paragraph. A rounded badge carries the product color; the four prompt
	// cards below each get their own semantic accent so the panel reads as a
	// cockpit rather than a settings list.
	PanelContainer *empty_badge = memnew(PanelContainer);
	empty_badge->set_name("ChatEmptyBadge");
	empty_badge->set_custom_minimum_size(Size2(56, 56));
	empty_badge->set_h_size_flags(Control::SIZE_SHRINK_CENTER);
	Ref<StyleBoxFlat> empty_badge_style = _agent_stylebox(
			Color(0.13f, 0.19f, 0.28f), Color(0.32f, 0.52f, 0.80f), 28, 0, 1);
	empty_badge->add_theme_style_override("panel", empty_badge_style);
	chat_empty->add_child(empty_badge);

	Label *empty_badge_text = memnew(Label);
	empty_badge_text->set_text("AI");
	empty_badge_text->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	empty_badge_text->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	empty_badge_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	empty_badge_text->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	empty_badge_text->add_theme_font_size_override("font_size", 18);
	empty_badge_text->add_theme_color_override("font_color", Color(0.78f, 0.89f, 1.0f));
	empty_badge->add_child(empty_badge_text);

	Label *empty_title = memnew(Label);
	empty_title->set_text(TTR("Start with the Current Project"));
	empty_title->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	empty_title->add_theme_font_size_override("font_size", 22);
	empty_title->add_theme_color_override("font_color", kAgentText);
	chat_empty->add_child(empty_title);

	Label *empty_hint = memnew(Label);
	empty_hint->set_text(TTR("I can read scenes, edit scripts, run the game, and leave changes and verification as cards."));
	empty_hint->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	empty_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	empty_hint->set_custom_minimum_size(Size2(0, 0));
	empty_hint->add_theme_font_size_override("font_size", 14);
	empty_hint->add_theme_color_override("font_color", Color(0.70f, 0.74f, 0.80f));
	chat_empty->add_child(empty_hint);

	Label *empty_examples = memnew(Label);
	empty_examples->set_text(TTR("Ready | Pick an action or describe the gameplay you want."));
	empty_examples->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	empty_examples->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	empty_examples->set_custom_minimum_size(Size2(0, 0));
	empty_examples->add_theme_font_size_override("font_size", 12);
	empty_examples->add_theme_color_override("font_color", Color(0.48f, 0.78f, 0.56f));
	chat_empty->add_child(empty_examples);

	GridContainer *empty_grid = memnew(GridContainer);
	empty_grid->set_name("ChatEmptyGrid");
	empty_grid->set_columns(2);
	empty_grid->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	empty_grid->set_custom_minimum_size(Size2(0, 0));
	empty_grid->add_theme_constant_override("h_separation", 10);
	empty_grid->add_theme_constant_override("v_separation", 10);
	chat_empty->add_child(empty_grid);

	const String chip_titles[] = { TTR("What Is Wrong with the Scene"), TTR("Script Error"), TTR("Add Gameplay"), TTR("Run and See") };
	const String chip_hints[] = { TTR("Nodes / Signals / References"), TTR("Reproduce / Locate / Fix"), TTR("Player / Goal / Win Condition"), TTR("Logs / FPS / Screenshots") };
	const char *chip_icons[] = { "Node3D", "Script", "Play", "Camera3D" };
	const bool custom_atmosphere = EditorAtmosphere::current_style() != "graphite";
	const float chip_tint = custom_atmosphere ? 0.03f : 0.05f;
	const float chip_border = custom_atmosphere ? 0.16f : 0.16f;
	for (int i = 0; i < 4; i++) {
		const Color accent = _agent_chip_accent(i);
		PanelContainer *chip = memnew(PanelContainer);
		chip->set_name("ChatEmptyChip" + itos(i));
		chip->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		chip->set_custom_minimum_size(Size2(0, 64));
		chip->add_theme_style_override("panel",
				_agent_stylebox(_agent_tinted_surface(accent, chip_tint),
						_agent_tinted_border(accent, chip_border), 0, 10, 1));
		chip->set_mouse_filter(Control::MOUSE_FILTER_STOP);
		chip->set_focus_mode(Control::FOCUS_ALL);
		chip->set_tooltip_text(TTR("Fill in a request with the current project context"));
		chip->connect("gui_input", callable_mp(this, &AgentDock::_on_chat_empty_chip_input).bind(i));
		chip->connect("mouse_entered", callable_mp(this, &AgentDock::_set_chat_empty_chip_hover).bind(chip, true, i));
		chip->connect("mouse_exited", callable_mp(this, &AgentDock::_set_chat_empty_chip_hover).bind(chip, false, i));
		empty_grid->add_child(chip);

		HBoxContainer *chip_row = memnew(HBoxContainer);
		chip_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		chip_row->add_theme_constant_override("separation", 8);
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
			icon_rect->set_custom_minimum_size(Size2(18, 18));
			icon_rect->set_stretch_mode(TextureRect::STRETCH_KEEP_ASPECT_CENTERED);
			icon_rect->set_modulate(accent);
			icon_rect->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
			icon_rect->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			chip_row->add_child(icon_rect);
		}

		VBoxContainer *chip_box = memnew(VBoxContainer);
		chip_box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		chip_box->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
		chip_box->add_theme_constant_override("separation", 1);
		chip_box->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		chip_row->add_child(chip_box);

		Label *chip_title = memnew(Label);
		chip_title->set_text(chip_titles[i]);
		chip_title->set_clip_text(true);
		chip_title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		chip_title->add_theme_font_size_override("font_size", 15);
		chip_title->add_theme_color_override("font_color", kAgentText);
		chip_title->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		chip_box->add_child(chip_title);

		Label *chip_hint = memnew(Label);
		chip_hint->set_text(chip_hints[i]);
		chip_hint->set_clip_text(true);
		chip_hint->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		chip_hint->add_theme_font_size_override("font_size", 12);
		chip_hint->add_theme_color_override("font_color", Color(0.64f, 0.68f, 0.75f));
		chip_hint->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		chip_box->add_child(chip_hint);
	}

	chat_cards_margin = memnew(MarginContainer);
	chat_cards_margin->set_name("ChatCardsMargin");
	chat_cards_margin->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_cards_margin->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_cards_margin->add_theme_constant_override("margin_left", 14);
	chat_cards_margin->add_theme_constant_override("margin_right", 14);
	chat_cards_margin->add_theme_constant_override("margin_top", 14);
	chat_cards_margin->add_theme_constant_override("margin_bottom", 0);
	chat_cards_margin->set_visible(false);
	chat_body->add_child(chat_cards_margin);

	// The preview is a compact inspector below the transcript: type badge,
	// one metadata line, then a framed image stage. It never replaces the
	// conversation, and the splitter above it can be dragged for a larger view.
	artifact_preview = memnew(PanelContainer);
	artifact_preview->set_name("ArtifactPreviewPanel");
	artifact_preview->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	artifact_preview->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	artifact_preview->set_visible(false);
	Ref<StyleBoxFlat> artifact_preview_style = _agent_stylebox(
			Color(0.055f, 0.075f, 0.112f), Color(0.28f, 0.52f, 0.82f, 0.48f), 8, 9, 1);
	artifact_preview_style->set_border_width(SIDE_LEFT, 3);
	artifact_preview->add_theme_style_override("panel", artifact_preview_style);
	chat_split->add_child(artifact_preview);

	VBoxContainer *artifact_preview_box = memnew(VBoxContainer);
	artifact_preview_box->add_theme_constant_override("separation", 4);
	artifact_preview->add_child(artifact_preview_box);

	HBoxContainer *artifact_preview_head = memnew(HBoxContainer);
	artifact_preview_head->add_theme_constant_override("separation", 7);
	artifact_preview_box->add_child(artifact_preview_head);

	artifact_preview_kind = _make_artifact_badge(String());
	artifact_preview_head->add_child(artifact_preview_kind);

	artifact_preview_title = memnew(Label);
	artifact_preview_title->set_name("ArtifactPreviewTitle");
	artifact_preview_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	artifact_preview_title->set_clip_text(true);
	artifact_preview_title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	artifact_preview_title->add_theme_font_size_override("font_size", 15);
	artifact_preview_title->add_theme_color_override("font_color", Color(0.82f, 0.92f, 1.0f));
	artifact_preview_head->add_child(artifact_preview_title);

	artifact_preview_reveal = memnew(Button);
	artifact_preview_reveal->set_name("ArtifactPreviewReveal");
	artifact_preview_reveal->set_text(TTR("Reveal"));
	artifact_preview_reveal->set_focus_mode(Control::FOCUS_ALL);
	artifact_preview_reveal->set_flat(true);
	artifact_preview_reveal->add_theme_font_size_override("font_size", 12);
	artifact_preview_reveal->add_theme_color_override("font_color", kAgentMuted);
	artifact_preview_reveal->set_tooltip_text(TTR("Reveal this file in the FileSystem panel"));
	artifact_preview_reveal->connect("pressed", callable_mp(this, &AgentDock::_reveal_current_artifact));
	artifact_preview_head->add_child(artifact_preview_reveal);

	artifact_preview_expand = memnew(Button);
	artifact_preview_expand->set_name("ArtifactPreviewExpand");
	artifact_preview_expand->set_text(TTR("Expand"));
	artifact_preview_expand->set_focus_mode(Control::FOCUS_ALL);
	artifact_preview_expand->set_flat(true);
	artifact_preview_expand->add_theme_font_size_override("font_size", 12);
	artifact_preview_expand->add_theme_color_override("font_color", kAgentMuted);
	artifact_preview_expand->set_tooltip_text(TTR("Show the image at full panel height; the conversation returns when you collapse it"));
	artifact_preview_expand->connect("pressed", callable_mp(this, &AgentDock::_toggle_artifact_expanded));
	artifact_preview_head->add_child(artifact_preview_expand);

	Button *artifact_preview_close = memnew(Button);
	artifact_preview_close->set_name("ArtifactPreviewClose");
	artifact_preview_close->set_text(TTR("Close"));
	artifact_preview_close->set_focus_mode(Control::FOCUS_ALL);
	artifact_preview_close->set_flat(true);
	artifact_preview_close->add_theme_font_size_override("font_size", 12);
	artifact_preview_close->add_theme_color_override("font_color", kAgentMuted);
	artifact_preview_close->connect("pressed", callable_mp(this, &AgentDock::_hide_artifact_preview));
	artifact_preview_head->add_child(artifact_preview_close);

	artifact_preview_meta = memnew(Label);
	artifact_preview_meta->set_name("ArtifactPreviewMeta");
	artifact_preview_meta->set_clip_text(true);
	artifact_preview_meta->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	artifact_preview_meta->add_theme_font_size_override("font_size", 12);
	artifact_preview_meta->add_theme_color_override("font_color", kAgentMuted);
	artifact_preview_box->add_child(artifact_preview_meta);

	artifact_preview_path = memnew(Label);
	artifact_preview_path->set_name("ArtifactPreviewPath");
	artifact_preview_path->set_visible(false);
	artifact_preview_path->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	artifact_preview_path->add_theme_font_size_override("font_size", 12);
	artifact_preview_path->add_theme_color_override("font_color", kAgentMuted);
	artifact_preview_box->add_child(artifact_preview_path);

	PanelContainer *artifact_preview_stage = memnew(PanelContainer);
	artifact_preview_stage->set_name("ArtifactPreviewStage");
	artifact_preview_stage->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	artifact_preview_stage->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	Ref<StyleBoxFlat> artifact_stage_style = _agent_stylebox(
			Color(0.022f, 0.032f, 0.052f), Color(0.26f, 0.42f, 0.64f, 0.28f), 6, 4, 1);
	artifact_preview_stage->add_theme_style_override("panel", artifact_stage_style);
	artifact_preview_stage->set_custom_minimum_size(Size2(0, 104));
	artifact_preview_box->add_child(artifact_preview_stage);

	Control *artifact_preview_image_frame = memnew(Control);
	artifact_preview_image_frame->set_name("ArtifactPreviewImageFrame");
	artifact_preview_image_frame->set_custom_minimum_size(Size2(0, 144));
	artifact_preview_image_frame->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	artifact_preview_image_frame->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	artifact_preview_image_frame->set_clip_contents(true);
	artifact_preview_image_frame->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	artifact_preview_stage->add_child(artifact_preview_image_frame);

	artifact_preview_image = memnew(TextureRect);
	artifact_preview_image->set_name("ArtifactPreviewImage");
	artifact_preview_image->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	artifact_preview_image->set_expand_mode(TextureRect::EXPAND_IGNORE_SIZE);
	artifact_preview_image->set_stretch_mode(TextureRect::STRETCH_KEEP_ASPECT_CENTERED);
	artifact_preview_image->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	artifact_preview_image_frame->add_child(artifact_preview_image);

	chat_cards = memnew(VBoxContainer);
	chat_cards->set_name("ChatCards");
	chat_cards->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_cards->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	chat_cards->add_theme_constant_override("separation", 14);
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
	flow_approval_title->set_text(TTR("Waiting for Your Approval"));
	flow_approval_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	flow_approval_title->add_theme_font_size_override("font_size", 15);
	flow_approval_title->add_theme_color_override("font_color", Color(1.0f, 0.84f, 0.45f));
	flow_approval_head->add_child(flow_approval_title);

	flow_approval_meta = memnew(Label);
	flow_approval_meta->set_name("ChatApprovalMeta");
	flow_approval_meta->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	flow_approval_meta->add_theme_font_size_override("font_size", 12);
	flow_approval_meta->add_theme_color_override("font_color", Color(0.86f, 0.76f, 0.55f));
	flow_approval_box->add_child(flow_approval_meta);

	Label *flow_detail_label = memnew(Label);
	flow_detail_label->set_name("ChatApprovalDetail");
	flow_detail_label->set_text(TTR("Runs after approval; write tools write directly to project files."));
	flow_detail_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	flow_detail_label->add_theme_font_size_override("font_size", 13);
	flow_detail_label->add_theme_color_override("font_color", kAgentMuted);
	flow_approval_box->add_child(flow_detail_label);
	this->flow_approval_detail = flow_detail_label;

	HBoxContainer *flow_approval_buttons = memnew(HBoxContainer);
	flow_approval_buttons->set_name("ChatApprovalButtons");
	flow_approval_buttons->add_theme_constant_override("separation", 5);
	flow_approval_box->add_child(flow_approval_buttons);

	flow_approval_allow = memnew(Button);
	flow_approval_allow->set_name("ChatApprovalAllow");
	flow_approval_allow->set_text(TTR("Allow Once"));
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
	flow_approval_allow_always->set_text(TTR("Always Allow"));
	flow_approval_allow_always->set_focus_mode(Control::FOCUS_ALL);
	flow_approval_allow_always->add_theme_color_override("font_color", kAgentGreen);
	flow_approval_allow_always->add_theme_style_override("normal",
			_agent_stylebox(Color(0.10f, 0.17f, 0.12f), Color(0.30f, 0.62f, 0.38f), 4, 7, 1));
	flow_approval_allow_always->add_theme_style_override("hover",
			_agent_stylebox(Color(0.14f, 0.26f, 0.17f), kAgentGreen, 4, 7, 1));
	flow_approval_allow_always->set_tooltip_text(TTR("Remember this tool for this chat and skip approval next time"));
	flow_approval_allow_always->connect("pressed", callable_mp(this, &AgentDock::_approve_chat_always));
	flow_approval_buttons->add_child(flow_approval_allow_always);

	flow_approval_reject = memnew(Button);
	flow_approval_reject->set_name("ChatApprovalReject");
	flow_approval_reject->set_text(TTR("Reject"));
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
	chat_status->set_text(TTR("No model configured. Open Settings to set the endpoint, model name, and API key."));
	chat_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	chat_status->add_theme_font_size_override("font_size", 14);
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
	approval_label->set_text(TTR("Waiting for Approval"));
	approval_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	approval_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	approval_label->add_theme_font_size_override("font_size", 14);
	approval_label->set_modulate(Color(1, 0.85f, 0.4f));
	approval_row->add_child(approval_label);

	approval_approve = memnew(Button);
	approval_approve->set_name("ApprovalAllow");
	approval_approve->set_text(TTR("Allow"));
	approval_approve->set_focus_mode(Control::FOCUS_ALL);
	approval_approve->connect("pressed", callable_mp(this, &AgentDock::_approve_chat));
	approval_row->add_child(approval_approve);

	approval_reject = memnew(Button);
	approval_reject->set_name("ApprovalReject");
	approval_reject->set_text(TTR("Reject"));
	approval_reject->set_focus_mode(Control::FOCUS_ALL);
	approval_reject->connect("pressed", callable_mp(this, &AgentDock::_reject_chat));
	approval_row->add_child(approval_reject);

	approval_allow_always = memnew(Button);
	approval_allow_always->set_name("ApprovalAllowAlways");
	approval_allow_always->set_text(TTR("Always Allow"));
	approval_allow_always->set_focus_mode(Control::FOCUS_ALL);
	approval_allow_always->set_tooltip_text(TTR("Remember this tool for this chat and skip approval next time"));
	approval_allow_always->connect("pressed", callable_mp(this, &AgentDock::_approve_chat_always));
	approval_row->add_child(approval_allow_always);

	approval_reject_always = memnew(Button);
	approval_reject_always->set_name("ApprovalRejectAlways");
	approval_reject_always->set_text(TTR("Always Reject"));
	approval_reject_always->set_focus_mode(Control::FOCUS_ALL);
	approval_reject_always->set_tooltip_text(TTR("Remember this tool for this chat and reject it automatically next time"));
	approval_reject_always->connect("pressed", callable_mp(this, &AgentDock::_reject_chat_always));
	approval_row->add_child(approval_reject_always);

	approval_preferences = memnew(Label);
	approval_preferences->set_name("ApprovalPreferences");
	approval_preferences->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	approval_preferences->add_theme_font_size_override("font_size", 13);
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
	preference_remove->set_text(TTR("Remove Selected"));
	preference_remove->set_focus_mode(Control::FOCUS_ALL);
	preference_remove->set_tooltip_text(TTR("Remove this tool's allow or deny preference in this chat"));
	preference_remove->connect("pressed", callable_mp(this, &AgentDock::_remove_preference));
	preference_actions->add_child(preference_remove);

	preference_clear = memnew(Button);
	preference_clear->set_name("PreferenceClear");
	preference_clear->set_text(TTR("Clear Preferences"));
	preference_clear->set_focus_mode(Control::FOCUS_ALL);
	preference_clear->set_tooltip_text(TTR("Clear all tool preferences in this chat"));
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
	preference_title->set_text(TTR("Approval Preferences"));
	preference_title->add_theme_font_size_override("font_size", 15);
	preference_title->add_theme_color_override("font_color", kAgentText);
	preference_popup_body->add_child(preference_title);

	Label *preference_hint = memnew(Label);
	preference_hint->set_text(TTR("Tool-level allow or deny preferences for this chat; the permission tier is unchanged."));
	preference_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	preference_hint->add_theme_font_size_override("font_size", 12);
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
	approval_batch_label->add_theme_font_size_override("font_size", 13);
	approval_batch_label->set_modulate(Color(1, 0.75f, 0.35f));
	approval_batch_row->add_child(approval_batch_label);

	approval_allow_all = memnew(Button);
	approval_allow_all->set_name("ApprovalAllowAll");
	approval_allow_all->set_text(TTR("Allow All"));
	approval_allow_all->set_focus_mode(Control::FOCUS_ALL);
	approval_allow_all->set_tooltip_text(TTR("Approve all pending tool calls in every chat"));
	approval_allow_all->connect("pressed", callable_mp(this, &AgentDock::_approve_all_chats));
	approval_batch_row->add_child(approval_allow_all);

	approval_reject_all = memnew(Button);
	approval_reject_all->set_name("ApprovalRejectAll");
	approval_reject_all->set_text(TTR("Reject All"));
	approval_reject_all->set_focus_mode(Control::FOCUS_ALL);
	approval_reject_all->set_tooltip_text(TTR("Reject all pending tool calls in every chat"));
	approval_reject_all->connect("pressed", callable_mp(this, &AgentDock::_reject_all_chats));
	approval_batch_row->add_child(approval_reject_all);

	approval_row->set_visible(false);

	HBoxContainer *chat_model_bar = memnew(HBoxContainer);
	chat_model_bar->set_name("ChatModelBar");
	chat_model_bar->add_theme_constant_override("separation", 4);
	chat_main->add_child(chat_model_bar);

	Label *chat_model_caption = memnew(Label);
	chat_model_caption->set_text(TTR("Model"));
	chat_model_caption->add_theme_font_size_override("font_size", 13);
	chat_model_caption->add_theme_color_override("font_color", kAgentMuted);
	chat_model_bar->add_child(chat_model_caption);

	chat_model_button = memnew(Button);
	chat_model_button->set_name("ChatModelButton");
	chat_model_button->set_text(TTR("Model: Not Configured"));
	chat_model_button->set_flat(true);
	chat_model_button->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_model_button->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_model_button->set_tooltip_text(TTR("Switch the model for this chat; new chats reuse the last choice"));
	chat_model_button->connect("pressed", callable_mp(this, &AgentDock::_open_chat_model_popup));
	chat_model_bar->add_child(chat_model_button);
	// G199: the model picker belongs in the composer toolbar, not on its own
	// row above the input. The row stays as a stable parent until the composer
	// exists, then the button is reparented and the row hidden.
	chat_model_bar->set_visible(false);

	chat_model_popup = memnew(PanelContainer);
	chat_model_popup->set_name("ChatModelPopup");
	chat_model_popup->set_visible(false);
	chat_model_popup->set_z_index(100);
	chat_model_popup->set_clip_contents(true);
	Ref<StyleBoxFlat> model_popup_style = _agent_stylebox(
			Color(0.052f, 0.060f, 0.075f, 0.985f), Color(0.34f, 0.48f, 0.66f, 0.45f), 12, 4, 1);
	model_popup_style->set_corner_radius_all(12);
	model_popup_style->set_shadow_color(Color(0, 0, 0, 0.52f));
	model_popup_style->set_shadow_size(14);
	chat_model_popup->add_theme_style_override("panel", model_popup_style);
	VBoxContainer *model_popup_box = memnew(VBoxContainer);
	model_popup_box->add_theme_constant_override("separation", 2);
	chat_model_popup->add_child(model_popup_box);

	// DSH ModelSelect root: two drill-in rows (Model / Effort). The model and
	// effort lists are panes in the same card, never separate popups.
	chat_model_menu_root = memnew(VBoxContainer);
	chat_model_menu_root->set_name("ChatModelMenuRoot");
	chat_model_menu_root->add_theme_constant_override("separation", 2);
	model_popup_box->add_child(chat_model_menu_root);

	Button *chat_model_menu_model = _make_agent_menu_row(TTR("Model"), TTR("Select model"), true, &chat_model_menu_model_value);
	chat_model_menu_model->set_name("ChatModelMenuModel");
	chat_model_menu_model->connect("pressed", callable_mp(this, &AgentDock::_set_chat_model_menu_pane).bind(1));
	chat_model_menu_root->add_child(chat_model_menu_model);

	Button *chat_model_menu_effort = _make_agent_menu_row(TTR("Effort"), TTR("Default"), true, &chat_model_menu_effort_value);
	chat_model_menu_effort->set_name("ChatModelMenuEffort");
	chat_model_menu_effort->connect("pressed", callable_mp(this, &AgentDock::_set_chat_model_menu_pane).bind(2));
	chat_model_menu_root->add_child(chat_model_menu_effort);
	chat_model_menu_effort_row = chat_model_menu_effort;

	HSeparator *model_menu_separator = memnew(HSeparator);
	chat_model_menu_root->add_child(model_menu_separator);

	chat_manage_models = memnew(Button);
	chat_manage_models->set_name("ChatManageModels");
	chat_manage_models->set_text(TTR("Manage Models..."));
	chat_manage_models->set_flat(false);
	chat_manage_models->set_focus_mode(Control::FOCUS_ALL);
	chat_manage_models->set_custom_minimum_size(Size2(0, 34));
	chat_manage_models->add_theme_style_override("normal", _agent_menu_row_style(Color(0, 0, 0, 0)));
	chat_manage_models->add_theme_style_override("hover", _agent_menu_row_style(Color(1, 1, 1, 0.055f)));
	chat_manage_models->add_theme_style_override("pressed", _agent_menu_row_style(Color(1, 1, 1, 0.09f)));
	chat_manage_models->add_theme_font_size_override("font_size", 14);
	chat_manage_models->add_theme_color_override("font_color", kAgentMuted);
	chat_manage_models->set_tooltip_text(TTR("Open provider settings to fetch the model catalog or add a model id manually"));
	chat_manage_models->connect("pressed", callable_mp(this, &AgentDock::_open_models_from_chat));
	chat_model_menu_root->add_child(chat_manage_models);

	// Model pane: a back row, a compact search, then provider-grouped models.
	chat_model_menu_models = memnew(VBoxContainer);
	chat_model_menu_models->set_name("ChatModelMenuModels");
	chat_model_menu_models->set_visible(false);
	chat_model_menu_models->add_theme_constant_override("separation", 4);
	model_popup_box->add_child(chat_model_menu_models);

	HBoxContainer *model_pane_head = memnew(HBoxContainer);
	model_pane_head->add_theme_constant_override("separation", 4);
	chat_model_menu_models->add_child(model_pane_head);

	Button *model_pane_back = memnew(Button);
	model_pane_back->set_name("ChatModelMenuBack");
	model_pane_back->set_text(String::utf8("‹"));
	model_pane_back->set_flat(true);
	model_pane_back->set_focus_mode(Control::FOCUS_ALL);
	model_pane_back->set_custom_minimum_size(Size2(26, 26));
	model_pane_back->add_theme_font_size_override("font_size", 19);
	model_pane_back->add_theme_color_override("font_color", kAgentMuted);
	model_pane_back->set_tooltip_text(TTR("Back"));
	model_pane_back->connect("pressed", callable_mp(this, &AgentDock::_set_chat_model_menu_pane).bind(0));
	model_pane_head->add_child(model_pane_back);

	Label *model_pane_title = memnew(Label);
	model_pane_title->set_text(TTR("Models"));
	model_pane_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	model_pane_title->add_theme_font_size_override("font_size", 15);
	model_pane_title->add_theme_color_override("font_color", kAgentText);
	model_pane_head->add_child(model_pane_title);

	chat_model_search = memnew(LineEdit);
	chat_model_search->set_name("ChatModelSearch");
	chat_model_search->set_placeholder(TTR("Search models..."));
	chat_model_search->set_clear_button_enabled(true);
	chat_model_search->set_custom_minimum_size(Size2(0, 30));
	chat_model_search->add_theme_font_size_override("font_size", 14);
	chat_model_search->connect("text_changed", callable_mp(this, &AgentDock::_on_chat_model_search_changed));
	chat_model_menu_models->add_child(chat_model_search);

	chat_model_status = memnew(Label);
	chat_model_status->set_name("ChatModelStatus");
	chat_model_status->set_text(TTR("Choose from the current provider's catalog."));
	chat_model_status->set_autowrap_mode(TextServer::AUTOWRAP_OFF);
	chat_model_status->set_clip_text(true);
	chat_model_status->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_model_status->set_custom_minimum_size(Size2(240, 0));
	chat_model_status->add_theme_font_size_override("font_size", 12);
	chat_model_status->add_theme_color_override("font_color", kAgentMuted);
	chat_model_menu_models->add_child(chat_model_status);

	ScrollContainer *model_menu_scroll = memnew(ScrollContainer);
	model_menu_scroll->set_name("ChatModelMenuScroll");
	model_menu_scroll->set_custom_minimum_size(Size2(0, 224));
	model_menu_scroll->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	model_menu_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	model_menu_scroll->set_vertical_scroll_mode(ScrollContainer::SCROLL_MODE_AUTO);
	chat_model_menu_models->add_child(model_menu_scroll);

	chat_model_group_list = memnew(VBoxContainer);
	chat_model_group_list->set_name("ChatModelGroupList");
	chat_model_group_list->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_model_group_list->add_theme_constant_override("separation", 1);
	model_menu_scroll->add_child(chat_model_group_list);

	// Compatibility mirror for older probes and for the selection callbacks:
	// it is never shown, but it still owns the filtered catalog indices.
	chat_model_list = memnew(ItemList);
	chat_model_list->set_name("ChatModelList");
	chat_model_list->set_visible(false);
	chat_model_list->set_select_mode(ItemList::SELECT_SINGLE);
	chat_model_list->connect("item_selected", callable_mp(this, &AgentDock::_on_chat_model_selected));
	chat_model_menu_models->add_child(chat_model_list);

	// Effort pane: the same drill-in geometry, with descriptions because
	// "auto / low / medium / high" alone does not tell a user what changes.
	chat_model_menu_efforts = memnew(VBoxContainer);
	chat_model_menu_efforts->set_name("ChatModelMenuEfforts");
	chat_model_menu_efforts->set_visible(false);
	chat_model_menu_efforts->add_theme_constant_override("separation", 2);
	model_popup_box->add_child(chat_model_menu_efforts);

	HBoxContainer *effort_pane_head = memnew(HBoxContainer);
	effort_pane_head->add_theme_constant_override("separation", 4);
	chat_model_menu_efforts->add_child(effort_pane_head);

	Button *effort_pane_back = memnew(Button);
	effort_pane_back->set_name("ChatEffortMenuBack");
	effort_pane_back->set_text(String::utf8("‹"));
	effort_pane_back->set_flat(true);
	effort_pane_back->set_focus_mode(Control::FOCUS_ALL);
	effort_pane_back->set_custom_minimum_size(Size2(26, 26));
	effort_pane_back->add_theme_font_size_override("font_size", 19);
	effort_pane_back->add_theme_color_override("font_color", kAgentMuted);
	effort_pane_back->set_tooltip_text(TTR("Back"));
	effort_pane_back->connect("pressed", callable_mp(this, &AgentDock::_set_chat_model_menu_pane).bind(0));
	effort_pane_head->add_child(effort_pane_back);

	Label *effort_pane_title = memnew(Label);
	effort_pane_title->set_text(TTR("Effort"));
	effort_pane_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	effort_pane_title->add_theme_font_size_override("font_size", 15);
	effort_pane_title->add_theme_color_override("font_color", kAgentText);
	effort_pane_head->add_child(effort_pane_title);

	chat_model_effort_list = memnew(VBoxContainer);
	chat_model_effort_list->set_name("ChatModelEffortList");
	chat_model_effort_list->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_model_effort_list->add_theme_constant_override("separation", 1);
	chat_model_menu_efforts->add_child(chat_model_effort_list);

	// Backing controls kept for existing settings/callback code. The visible
	// effort rows forward their index here; programmatic select() emits nothing.
	chat_reasoning_select = memnew(OptionButton);
	chat_reasoning_select->set_name("ChatReasoningSelect");
	chat_reasoning_select->set_visible(false);
	chat_reasoning_select->add_item(TTR("Default"), 0);
	chat_reasoning_select->set_item_metadata(0, "auto");
	chat_reasoning_select->add_item(TTR("Low"), 1);
	chat_reasoning_select->set_item_metadata(1, "low");
	chat_reasoning_select->add_item(TTR("Medium"), 2);
	chat_reasoning_select->set_item_metadata(2, "medium");
	chat_reasoning_select->add_item(TTR("High"), 3);
	chat_reasoning_select->set_item_metadata(3, "high");
	chat_reasoning_select->connect("item_selected", callable_mp(this, &AgentDock::_on_chat_reasoning_selected));
	chat_model_menu_efforts->add_child(chat_reasoning_select);

	// dsh lists effort levels as plain names and leaves the provider default
	// unexplained in the menu; the hint only adds a second line of chrome.
	chat_reasoning_hint = memnew(Label);
	chat_reasoning_hint->set_name("ChatReasoningHint");
	chat_reasoning_hint->set_visible(false);
	chat_reasoning_hint->set_text(String());
	chat_reasoning_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	chat_reasoning_hint->set_custom_minimum_size(Size2(240, 0));
	chat_reasoning_hint->add_theme_font_size_override("font_size", 12);
	chat_reasoning_hint->add_theme_color_override("font_color", kAgentMuted);
	chat_model_menu_efforts->add_child(chat_reasoning_hint);

	// A CanvasLayer keeps this overlay out of the dock's MarginContainer
	// layout, so it stays a compact floating card instead of stretching to
	// the full dock height.
	CanvasLayer *model_popup_layer = memnew(CanvasLayer);
	model_popup_layer->set_layer(100);
	add_child(model_popup_layer);
	model_popup_layer->add_child(chat_model_popup);

	// DSH ui-commands popupSelect: one card anchored to the composer that lists
	// the '/' catalogue, filters it locally (the provider is never re-queried),
	// ranks plain-prefix matches first, and closes on Escape.
	chat_command_popup = memnew(PanelContainer);
	chat_command_popup->set_name("ChatCommandPopup");
	chat_command_popup->set_visible(false);
	chat_command_popup->set_z_index(120);
	chat_command_popup->set_clip_contents(true);
	Ref<StyleBoxFlat> command_style = _agent_stylebox(
			Color(0.052f, 0.060f, 0.075f, 0.985f), Color(0.34f, 0.48f, 0.66f, 0.45f), 12, 6, 1);
	command_style->set_corner_radius_all(12);
	command_style->set_shadow_color(Color(0, 0, 0, 0.52f));
	command_style->set_shadow_size(14);
	chat_command_popup->add_theme_style_override("panel", command_style);
	VBoxContainer *command_box = memnew(VBoxContainer);
	command_box->add_theme_constant_override("separation", 3);
	chat_command_popup->add_child(command_box);

	Label *command_title = memnew(Label);
	command_title->set_name("ChatCommandTitle");
	command_title->set_text(TTR("Commands"));
	command_title->add_theme_font_size_override("font_size", 13);
	command_title->add_theme_color_override("font_color", kAgentMuted);
	command_box->add_child(command_title);

	chat_command_rows = memnew(VBoxContainer);
	chat_command_rows->set_name("ChatCommandRows");
	chat_command_rows->add_theme_constant_override("separation", 1);
	command_box->add_child(chat_command_rows);

	chat_command_hint = memnew(Label);
	chat_command_hint->set_name("ChatCommandHint");
	chat_command_hint->set_text(TTR("Up/Down move, Enter run, Esc close"));
	chat_command_hint->set_clip_text(true);
	chat_command_hint->add_theme_font_size_override("font_size", 12);
	chat_command_hint->add_theme_color_override("font_color", kAgentMuted);
	command_box->add_child(chat_command_hint);

	model_popup_layer->add_child(chat_command_popup);

	// DSH ui-reference: one '@' popup with a files section and a sessions
	// section. Picking a file inserts an '@path' mention at the caret; a folder
	// keeps the quote open so completion can descend one level.
	chat_reference_popup = memnew(PanelContainer);
	chat_reference_popup->set_name("ChatReferencePopup");
	chat_reference_popup->set_visible(false);
	chat_reference_popup->set_z_index(120);
	chat_reference_popup->set_clip_contents(true);
	Ref<StyleBoxFlat> reference_style = _agent_stylebox(
			Color(0.052f, 0.060f, 0.075f, 0.985f), Color(0.34f, 0.48f, 0.66f, 0.45f), 12, 6, 1);
	reference_style->set_corner_radius_all(12);
	reference_style->set_shadow_color(Color(0, 0, 0, 0.52f));
	reference_style->set_shadow_size(14);
	chat_reference_popup->add_theme_style_override("panel", reference_style);
	VBoxContainer *reference_box = memnew(VBoxContainer);
	reference_box->add_theme_constant_override("separation", 3);
	chat_reference_popup->add_child(reference_box);

	Label *reference_title = memnew(Label);
	reference_title->set_name("ChatReferenceTitle");
	reference_title->set_text(TTR("Reference"));
	reference_title->add_theme_font_size_override("font_size", 13);
	reference_title->add_theme_color_override("font_color", kAgentMuted);
	reference_box->add_child(reference_title);

	chat_reference_rows = memnew(VBoxContainer);
	chat_reference_rows->set_name("ChatReferenceRows");
	chat_reference_rows->add_theme_constant_override("separation", 1);
	reference_box->add_child(chat_reference_rows);

	Label *reference_hint = memnew(Label);
	reference_hint->set_name("ChatReferenceHint");
	reference_hint->set_text(TTR("Up/Down move, Enter insert, Esc close"));
	reference_hint->set_clip_text(true);
	reference_hint->add_theme_font_size_override("font_size", 12);
	reference_hint->add_theme_color_override("font_color", kAgentMuted);
	reference_box->add_child(reference_hint);

	model_popup_layer->add_child(chat_reference_popup);

	// DSH ui-jobs panel: one row per live job with a status dot, its label, the
	// status word and its progress. Local jobs are subagents, so progress is
	// steps taken rather than wall-clock time.
	chat_jobs_popup = memnew(PanelContainer);
	chat_jobs_popup->set_name("ChatJobsPopup");
	chat_jobs_popup->set_visible(false);
	chat_jobs_popup->set_z_index(120);
	chat_jobs_popup->set_clip_contents(true);
	Ref<StyleBoxFlat> jobs_style = _agent_stylebox(
			Color(0.052f, 0.060f, 0.075f, 0.985f), Color(0.34f, 0.48f, 0.66f, 0.45f), 12, 6, 1);
	jobs_style->set_corner_radius_all(12);
	jobs_style->set_shadow_color(Color(0, 0, 0, 0.52f));
	jobs_style->set_shadow_size(14);
	chat_jobs_popup->add_theme_style_override("panel", jobs_style);
	VBoxContainer *jobs_box = memnew(VBoxContainer);
	jobs_box->add_theme_constant_override("separation", 3);
	chat_jobs_popup->add_child(jobs_box);

	Label *jobs_title = memnew(Label);
	jobs_title->set_text(TTR("Background work"));
	jobs_title->add_theme_font_size_override("font_size", 13);
	jobs_title->add_theme_color_override("font_color", kAgentMuted);
	jobs_box->add_child(jobs_title);

	chat_jobs_rows = memnew(VBoxContainer);
	chat_jobs_rows->set_name("ChatJobsRows");
	chat_jobs_rows->add_theme_constant_override("separation", 1);
	jobs_box->add_child(chat_jobs_rows);

	model_popup_layer->add_child(chat_jobs_popup);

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
	changes_caption->set_text(TTR("Pending Review"));
	changes_caption->add_theme_font_size_override("font_size", 12);
	changes_caption->add_theme_color_override("font_color", kAgentAccent);
	changes_row->add_child(changes_caption);

	changes_label = memnew(Label);
	changes_label->set_name("ChatChangesLabel");
	changes_label->set_h_size_flags(Control::SIZE_SHRINK_BEGIN);
	changes_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	changes_label->add_theme_font_size_override("font_size", 12);
	changes_label->add_theme_color_override("font_color", kAgentText);
	changes_row->add_child(changes_label);

	changes_detail = memnew(Label);
	changes_detail->set_name("ChatChangesDetail");
	changes_detail->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	changes_detail->set_clip_text(true);
	changes_detail->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	changes_detail->add_theme_font_size_override("font_size", 12);
	changes_detail->add_theme_color_override("font_color", kAgentMuted);
	changes_row->add_child(changes_detail);

	changes_review = memnew(Button);
	changes_review->set_name("ChatChangesReview");
	changes_review->set_text(TTR("View Changes"));
	changes_review->set_flat(true);
	changes_review->set_focus_mode(Control::FOCUS_ALL);
	changes_review->add_theme_font_size_override("font_size", 12);
	changes_review->add_theme_color_override("font_color", Color(0.58f, 0.78f, 1.0f));
	changes_review->set_tooltip_text(TTR("Locate the changed files in the editor"));
	changes_review->connect("pressed", callable_mp(this, &AgentDock::_review_changes_in_editor));
	changes_row->add_child(changes_review);

	changes_revert = memnew(Button);
	changes_revert->set_name("ChatChangesRevertAll");
	changes_revert->set_text(TTR("Revert All"));
	changes_revert->set_flat(true);
	changes_revert->set_focus_mode(Control::FOCUS_ALL);
	changes_revert->add_theme_font_size_override("font_size", 12);
	changes_revert->add_theme_color_override("font_color", kAgentRed);
	changes_revert->set_tooltip_text(TTR("Restore files written in this chat to their pre-write state; files changed afterward are skipped"));
	changes_revert->connect("pressed", callable_mp(this, &AgentDock::_revert_changes));
	changes_row->add_child(changes_revert);

	changes_keep = memnew(Button);
	changes_keep->set_name("ChatChangesKeepAll");
	changes_keep->set_text(TTR("Keep All"));
	changes_keep->set_flat(true);
	changes_keep->set_focus_mode(Control::FOCUS_ALL);
	changes_keep->add_theme_font_size_override("font_size", 12);
	changes_keep->add_theme_color_override("font_color", Color(0.56f, 0.84f, 0.60f));
	changes_keep->set_tooltip_text(TTR("Confirm this round of changes is kept; you can still review them later"));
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
	pending_caption->set_text(TTR("Pending Review"));
	pending_caption->add_theme_font_size_override("font_size", 12);
	pending_caption->add_theme_color_override("font_color", kAgentAmber);
	pending_row->add_child(pending_caption);

	pending_label = memnew(Label);
	pending_label->set_name("PendingChangesLabel");
	pending_label->set_text(TTR("1 patch pending review"));
	pending_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	pending_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	pending_label->add_theme_font_size_override("font_size", 12);
	pending_label->add_theme_color_override("font_color", kAgentText);
	pending_row->add_child(pending_label);

	pending_revert = memnew(Button);
	pending_revert->set_name("PendingRevertAll");
	pending_revert->set_text(TTR("Revert All"));
	pending_revert->set_flat(true);
	pending_revert->set_focus_mode(Control::FOCUS_ALL);
	pending_revert->add_theme_font_size_override("font_size", 12);
	pending_revert->add_theme_color_override("font_color", kAgentRed);
	pending_revert->set_tooltip_text(TTR("Reject the current patch without writing to disk"));
	pending_revert->connect("pressed", callable_mp(this, &AgentDock::_reject_diff));
	pending_row->add_child(pending_revert);

	pending_keep = memnew(Button);
	pending_keep->set_name("PendingKeepAll");
	pending_keep->set_text(TTR("Keep All"));
	pending_keep->set_flat(true);
	pending_keep->set_focus_mode(Control::FOCUS_ALL);
	pending_keep->add_theme_font_size_override("font_size", 12);
	pending_keep->add_theme_color_override("font_color", Color(0.56f, 0.84f, 0.60f));
	pending_keep->set_tooltip_text(TTR("Accept the current patch and write it to disk"));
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
	team_strip_dot->add_theme_font_size_override("font_size", 12);
	team_strip_dot->add_theme_color_override("font_color", Color(0.68f, 0.62f, 1.0f));
	team_strip_row->add_child(team_strip_dot);

	chat_team_strip_label = memnew(Label);
	chat_team_strip_label->set_name("ChatTeamStripLabel");
	chat_team_strip_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_team_strip_label->set_clip_text(true);
	chat_team_strip_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_team_strip_label->add_theme_font_size_override("font_size", 12);
	chat_team_strip_label->add_theme_color_override("font_color", Color(0.82f, 0.78f, 1.0f));
	team_strip_row->add_child(chat_team_strip_label);

	Button *team_strip_open = memnew(Button);
	team_strip_open->set_name("ChatTeamStripOpen");
	team_strip_open->set_text(TTR("Workbench >"));
	team_strip_open->set_flat(true);
	team_strip_open->set_focus_mode(Control::FOCUS_ALL);
	team_strip_open->add_theme_font_size_override("font_size", 12);
	team_strip_open->add_theme_color_override("font_color", Color(0.72f, 0.66f, 1.0f));
	team_strip_open->connect("pressed", callable_mp(this, &AgentDock::_open_workbench));
	team_strip_row->add_child(team_strip_open);

	chat_composer = memnew(PanelContainer);
	chat_composer->set_name("ChatComposer");
	Ref<StyleBoxFlat> composer_style = _agent_stylebox(kAgentPanel, kAgentBorder, 4, 8, 1);
	// The composer follows the editor's dock chrome: squared corners and a
	// tight one-pixel edge instead of a floating web-chat card.
	composer_style->set_corner_radius_all(4);
	composer_style->set_shadow_color(Color(0, 0, 0, 0.14f));
	composer_style->set_shadow_size(2);
	composer_style->set_shadow_offset(Vector2(0, 1));
	chat_composer->add_theme_style_override("panel", composer_style);
	chat_main->add_child(chat_composer);

	VBoxContainer *composer_box = memnew(VBoxContainer);
	composer_box->add_theme_constant_override("separation", 6);
	chat_composer->add_child(composer_box);

	// Vercel's chat UI only follows new tokens while the reader is already at
	// the bottom, and floats a way back when they are not. The button lives
	// just above the composer so it never scrolls out of reach.
	chat_jump_row = memnew(HBoxContainer);
	chat_jump_row->set_name("ChatJumpRow");
	chat_jump_row->set_alignment(BoxContainer::ALIGNMENT_END);
	chat_jump_row->set_visible(false);
	composer_box->add_child(chat_jump_row);

	chat_jump_latest = memnew(Button);
	chat_jump_latest->set_name("ChatJumpLatest");
	chat_jump_latest->set_text(String::utf8("Jump to latest"));
	chat_jump_latest->set_focus_mode(Control::FOCUS_ALL);
	chat_jump_latest->set_tooltip_text(String::utf8("Scroll the transcript to the newest message"));
	chat_jump_latest->add_theme_font_size_override("font_size", 12);
	chat_jump_latest->add_theme_color_override("font_color", kAgentMuted);
	chat_jump_latest->add_theme_color_override("font_hover_color", kAgentText);
	chat_jump_latest->add_theme_style_override("normal", _agent_stylebox(Color(0, 0, 0, 0), kAgentBorder, 0, 8, 1));
	chat_jump_latest->add_theme_style_override("hover", _agent_stylebox(Color(1, 1, 1, 0.07f), kAgentAccent, 0, 8, 1));
	chat_jump_latest->add_theme_style_override("pressed", _agent_stylebox(Color(1, 1, 1, 0.12f), kAgentAccent, 0, 8, 1));
	chat_jump_latest->connect("pressed", callable_mp(this, &AgentDock::_jump_to_latest));
	chat_jump_row->add_child(chat_jump_latest);

	composer_attachments = memnew(VBoxContainer);
	composer_attachments->set_name("ComposerAttachments");
	composer_attachments->add_theme_constant_override("separation", 4);
	composer_attachments->set_visible(false);
	composer_box->add_child(composer_attachments);

	AgentComposerInput *composer_input = memnew(AgentComposerInput);
	chat_input = composer_input;
	chat_input->set_name("ChatInput");
	chat_input->set_placeholder(TTR("Describe a gameplay task, / for actions, @ to reference nodes..."));
	chat_input->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_input->set_custom_minimum_size(Size2(0, 52));
	chat_input->set_fit_content_height_enabled(true);
	chat_input->set_line_wrapping_mode(TextEdit::LINE_WRAPPING_BOUNDARY);
	chat_input->add_theme_font_size_override("font_size", 15);
	Ref<StyleBoxEmpty> composer_input_style;
	composer_input_style.instantiate();
	composer_input_style->set_content_margin(SIDE_LEFT, 6);
	composer_input_style->set_content_margin(SIDE_RIGHT, 6);
	composer_input_style->set_content_margin(SIDE_TOP, 4);
	composer_input_style->set_content_margin(SIDE_BOTTOM, 0);
	chat_input->add_theme_style_override("normal", composer_input_style);
	chat_input->add_theme_style_override("focus", composer_input_style);
	chat_input->add_theme_style_override("read_only", composer_input_style);
	composer_input->set_submit_callable(callable_mp(this, &AgentDock::_send_chat));
	composer_input->set_command_callable(callable_mp(this, &AgentDock::_handle_composer_popup_key));
	chat_input->connect("text_changed", callable_mp(this, &AgentDock::_on_chat_input_changed));
	composer_box->add_child(chat_input);

	// DSH composer: the textarea is the card; a single bottom row carries the
	// tools on the left and the model / send cluster on the right. Anything
	// that reads like a settings form above the input is deliberately gone.
	HBoxContainer *composer_toolbar = memnew(HBoxContainer);
	composer_toolbar->set_name("ChatComposerToolbar");
	composer_toolbar->add_theme_constant_override("separation", 4);
	composer_box->add_child(composer_toolbar);

	// DSH ui-plan seat: a pill that exists only while the conversation plans,
	// and whose click is exactly the '/plan off' command.
	chat_plan_chip = memnew(Button);
	chat_plan_chip->set_name("ChatPlanChip");
	chat_plan_chip->set_visible(false);
	chat_plan_chip->set_text(TTR("Plan"));
	chat_plan_chip->set_tooltip_text(TTR("Plan mode is on - click to turn off (/plan off)"));
	chat_plan_chip->set_focus_mode(Control::FOCUS_ALL);
	chat_plan_chip->set_custom_minimum_size(Size2(0, 22));
	chat_plan_chip->add_theme_font_size_override("font_size", 14);
	chat_plan_chip->add_theme_color_override("font_color", Color(0.98f, 0.80f, 0.42f));
	chat_plan_chip->add_theme_color_override("font_hover_color", Color(1.0f, 0.90f, 0.64f));
	Ref<StyleBoxFlat> plan_normal = _agent_stylebox(Color(0.36f, 0.26f, 0.09f, 0.55f), Color(0.76f, 0.55f, 0.22f, 0.60f), 999, 8, 1);
	plan_normal->set_corner_radius_all(999);
	chat_plan_chip->add_theme_style_override("normal", plan_normal);
	Ref<StyleBoxFlat> plan_hover = _agent_stylebox(Color(0.46f, 0.33f, 0.11f, 0.70f), Color(0.88f, 0.64f, 0.26f, 0.75f), 999, 8, 1);
	plan_hover->set_corner_radius_all(999);
	chat_plan_chip->add_theme_style_override("hover", plan_hover);
	Ref<StyleBoxFlat> plan_pressed = _agent_stylebox(Color(0.30f, 0.22f, 0.08f, 0.80f), Color(0.76f, 0.55f, 0.22f, 0.85f), 999, 8, 1);
	plan_pressed->set_corner_radius_all(999);
	chat_plan_chip->add_theme_style_override("pressed", plan_pressed);
	chat_plan_chip->connect("pressed", callable_mp(this, &AgentDock::_on_chat_plan_chip_pressed));
	composer_toolbar->add_child(chat_plan_chip);

	// The transcript has four detail levels; without a visible chip the reader
	// never finds the one that shows thinking and every tool step.
	chat_view_button = memnew(Button);
	chat_view_button->set_name("ChatViewMode");
	chat_view_button->set_text(TTR("Standard"));
	chat_view_button->set_tooltip_text(TTR("Transcript detail. Click to cycle: Compact, Standard, Detailed, Verbose. Verbose shows thinking and every tool step."));
	chat_view_button->set_focus_mode(Control::FOCUS_ALL);
	chat_view_button->set_custom_minimum_size(Size2(0, 22));
	chat_view_button->add_theme_font_size_override("font_size", 12);
	chat_view_button->add_theme_color_override("font_color", kAgentMuted);
	chat_view_button->add_theme_color_override("font_hover_color", kAgentText);
	chat_view_button->add_theme_color_override("font_pressed_color", kAgentText);
	Ref<StyleBoxFlat> view_normal = _agent_stylebox(Color(0, 0, 0, 0), kAgentBorder, 999, 8, 1);
	view_normal->set_corner_radius_all(999);
	chat_view_button->add_theme_style_override("normal", view_normal);
	Ref<StyleBoxFlat> view_hover = _agent_stylebox(Color(1, 1, 1, 0.06f), kAgentAccent, 999, 8, 1);
	view_hover->set_corner_radius_all(999);
	chat_view_button->add_theme_style_override("hover", view_hover);
	Ref<StyleBoxFlat> view_pressed = _agent_stylebox(Color(1, 1, 1, 0.10f), kAgentAccent, 999, 8, 1);
	view_pressed->set_corner_radius_all(999);
	chat_view_button->add_theme_style_override("pressed", view_pressed);
	chat_view_button->connect("pressed", callable_mp(this, &AgentDock::_cycle_chat_view_mode));
	composer_toolbar->add_child(chat_view_button);

	// dsh ui-jobs trigger, same tertiary treatment as the plan pill: it only
	// exists while this conversation has running or queued background work.
	chat_jobs_button = memnew(Button);
	chat_jobs_button->set_name("ChatJobsButton");
	chat_jobs_button->set_visible(false);
	chat_jobs_button->set_flat(true);
	chat_jobs_button->set_focus_mode(Control::FOCUS_ALL);
	chat_jobs_button->set_custom_minimum_size(Size2(0, 22));
	chat_jobs_button->add_theme_font_size_override("font_size", 13);
	chat_jobs_button->add_theme_color_override("font_color", Color(0.62f, 0.80f, 1.0f));
	chat_jobs_button->add_theme_color_override("font_hover_color", Color(0.78f, 0.89f, 1.0f));
	chat_jobs_button->set_tooltip_text(TTR("Background work in this conversation"));
	chat_jobs_button->connect("pressed", callable_mp(this, &AgentDock::_toggle_chat_jobs_popup));
	composer_toolbar->add_child(chat_jobs_button);


	game_context_attach->set_text(String::utf8("@"));
	game_context_attach->set_button_icon(Ref<Texture2D>());
	game_context_attach->set_custom_minimum_size(Size2(28, 28));
	game_context_attach->set_flat(true);
	game_context_attach->add_theme_font_size_override("font_size", 16);
	game_context_attach->set_tooltip_text(TTR("Attach the current scene, selected node, and script to the input"));
	game_context_attach->reparent(composer_toolbar);

	MenuButton *action_menu = memnew(MenuButton);
	action_menu->set_name("ChatActionMenu");
	action_menu->set_text(String::utf8("+"));
	action_menu->set_flat(true);
	action_menu->set_focus_mode(Control::FOCUS_ALL);
	action_menu->set_tooltip_text(TTR("Insert a common action; you can still edit it before sending"));
	action_menu->set_custom_minimum_size(Size2(28, 28));
	action_menu->add_theme_font_size_override("font_size", 18);
	PopupMenu *action_popup = action_menu->get_popup();
	const String action_titles[] = { "Scene Diagnosis", "Fix Script", "Generate Gameplay", "Run Playtest", "Asset Check", "Export Build" };
	const String action_tooltips[] = {
		TTR("Inspect the current scene's node tree, script attachments, signals, and resource references"),
		TTR("Reproduce script compile or runtime errors, locate the root cause, and fix it"),
		TTR("Build a minimal playable slice in the current scene"),
		TTR("Run the game and collect logs, warnings, frame times, and screenshots"),
		TTR("Scan for missing references, unused resources, and import settings"),
		TTR("Check export presets and build an executable package"),
	};
	for (int i = 0; i < 6; i++) {
		action_popup->add_item(action_titles[i], i);
		action_popup->set_item_tooltip(action_popup->get_item_index(i), action_tooltips[i]);
	}
	action_popup->connect("id_pressed", callable_mp(this, &AgentDock::_on_game_action));
	composer_toolbar->add_child(action_menu);

	tier_button = memnew(MenuButton);
	tier_button->set_name("AgentTierButton");
	tier_button->set_text(TTR("Ask Every Time"));
	tier_button->set_flat(true);
	tier_button->set_focus_mode(Control::FOCUS_ALL);
	tier_button->set_tooltip_text(TTR("Current agent permission; click to switch. Reads run automatically; writes follow the selected policy."));
	tier_button->set_custom_minimum_size(Size2(0, 28));
	tier_button->add_theme_font_size_override("font_size", 13);
	tier_button->add_theme_color_override("font_color", Color(0.80f, 0.82f, 0.86f));
	PopupMenu *tier_popup = tier_button->get_popup();
	tier_popup->set_name("AgentTierPopup");
	tier_popup->add_item(TTR("Ask Every Time"), 1);
	tier_popup->set_item_tooltip(tier_popup->get_item_index(1), TTR("Ask before changing scenes, writing scripts, or running the game; reads run automatically."));
	tier_popup->add_item(TTR("Auto Approve"), 2);
	tier_popup->set_item_tooltip(tier_popup->get_item_index(2), TTR("Ask only for high-risk operations; routine changes run automatically."));
	tier_popup->add_item(TTR("Allow All"), 3);
	tier_popup->set_item_tooltip(tier_popup->get_item_index(3), TTR("No more confirmations; recommended only for controlled local projects."));
	tier_popup->connect("id_pressed", callable_mp(this, &AgentDock::_select_tier));
	composer_toolbar->add_child(tier_button);

	full_tier_dialog = memnew(ConfirmationDialog);
	full_tier_dialog->set_name("FullTierDialog");
	full_tier_dialog->set_title(TTR("Allow All?"));
	full_tier_dialog->set_text(TTR("The agent will no longer ask before writing scenes, editing scripts, or running the game.\nUse this only in controlled local projects."));
	full_tier_dialog->get_ok_button()->set_text(TTR("Allow All"));
	full_tier_dialog->connect("confirmed", callable_mp(this, &AgentDock::_confirm_full_tier));
	add_child(full_tier_dialog);

	Control *composer_spacer = memnew(Control);
	composer_spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	composer_toolbar->add_child(composer_spacer);

	chat_model_button->reparent(composer_toolbar);
	chat_model_button->set_text(String());
	chat_model_button->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_model_button->set_stretch_ratio(0.5f);
	chat_model_button->set_custom_minimum_size(Size2(170, 28));
	chat_model_button->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	chat_model_button->set_clip_text(true);
	chat_model_button->add_theme_font_size_override("font_size", 14);
	Ref<StyleBoxFlat> model_chip_normal = _agent_stylebox(Color(0, 0, 0, 0), Color(0, 0, 0, 0), 14, 0, 0);
	model_chip_normal->set_corner_radius_all(14);
	model_chip_normal->set_content_margin(SIDE_LEFT, 8);
	model_chip_normal->set_content_margin(SIDE_RIGHT, 6);
	model_chip_normal->set_content_margin(SIDE_TOP, 3);
	model_chip_normal->set_content_margin(SIDE_BOTTOM, 3);
	Ref<StyleBoxFlat> model_chip_hover = _agent_stylebox(Color(1, 1, 1, 0.065f), Color(0, 0, 0, 0), 14, 0, 0);
	model_chip_hover->set_corner_radius_all(14);
	model_chip_hover->set_content_margin(SIDE_LEFT, 8);
	model_chip_hover->set_content_margin(SIDE_RIGHT, 6);
	model_chip_hover->set_content_margin(SIDE_TOP, 3);
	model_chip_hover->set_content_margin(SIDE_BOTTOM, 3);
	chat_model_button->add_theme_style_override("normal", model_chip_normal);
	chat_model_button->add_theme_style_override("hover", model_chip_hover);
	chat_model_button->add_theme_style_override("pressed", model_chip_hover);
	chat_model_button->add_theme_style_override("focus", model_chip_normal);

	// DSH's model seat is one 28px trigger: the model label ellipsizes, the
	// effort sits beside it as a non-shrinking caption, and a chevron closes
	// the line. Stacking the two lines doubled the seat height in a dock.
	MarginContainer *model_chip_pad = memnew(MarginContainer);
	model_chip_pad->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	model_chip_pad->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	model_chip_pad->add_theme_constant_override("margin_left", 4);
	model_chip_pad->add_theme_constant_override("margin_right", 2);
	model_chip_pad->add_theme_constant_override("margin_top", 0);
	model_chip_pad->add_theme_constant_override("margin_bottom", 0);
	chat_model_button->add_child(model_chip_pad);

	HBoxContainer *model_chip_line = memnew(HBoxContainer);
	model_chip_line->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	model_chip_line->add_theme_constant_override("separation", 4);
	model_chip_pad->add_child(model_chip_line);

	chat_model_chip_name = memnew(Label);
	chat_model_chip_name->set_name("ChatModelChipName");
	chat_model_chip_name->set_text(TTR("Select model"));
	chat_model_chip_name->set_custom_minimum_size(Size2(0, 0));
	chat_model_chip_name->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	chat_model_chip_name->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	chat_model_chip_name->set_clip_text(true);
	chat_model_chip_name->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_model_chip_name->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	chat_model_chip_name->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	chat_model_chip_name->add_theme_font_size_override("font_size", 14);
	chat_model_chip_name->add_theme_color_override("font_color", Color(0.82f, 0.85f, 0.90f));
	model_chip_line->add_child(chat_model_chip_name);

	chat_model_chip_effort = memnew(Label);
	chat_model_chip_effort->set_name("ChatModelChipEffort");
	chat_model_chip_effort->set_text(TTR("Default"));
	chat_model_chip_effort->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	chat_model_chip_effort->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	chat_model_chip_effort->set_h_size_flags(Control::SIZE_SHRINK_END);
	chat_model_chip_effort->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	chat_model_chip_effort->add_theme_font_size_override("font_size", 12);
	chat_model_chip_effort->add_theme_color_override("font_color", Color(0.55f, 0.59f, 0.66f));
	model_chip_line->add_child(chat_model_chip_effort);

	Label *model_chip_chevron = memnew(Label);
	model_chip_chevron->set_text(String::utf8("⌄"));
	model_chip_chevron->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
	model_chip_chevron->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	model_chip_chevron->add_theme_font_size_override("font_size", 12);
	model_chip_chevron->add_theme_color_override("font_color", Color(0.55f, 0.59f, 0.66f));
	model_chip_line->add_child(model_chip_chevron);

	chat_cancel = memnew(Button);
	chat_cancel->set_name("ChatCancel");
	// Same slot and the same circle as the send button: Stream Chat and Vercel
	// both swap Send for Stop in place, so the eye never has to hunt for a
	// second control while a run is in flight.
	chat_cancel->set_text(String::utf8("■"));
	chat_cancel->set_focus_mode(Control::FOCUS_ALL);
	chat_cancel->set_tooltip_text(TTR("Stop this run"));
	chat_cancel->set_custom_minimum_size(Size2(34, 34));
	chat_cancel->add_theme_font_size_override("font_size", 14);
	chat_cancel->connect("pressed", callable_mp(this, &AgentDock::_cancel_chat));
	chat_cancel->set_visible(false);
	composer_toolbar->add_child(chat_cancel);

	chat_send = memnew(Button);
	chat_send->set_name("ChatSend");
	chat_send->set_text(String::utf8("↑"));
	chat_send->set_focus_mode(Control::FOCUS_ALL);
	chat_send->set_tooltip_text(TTR("Send message"));
	chat_send->connect("pressed", callable_mp(this, &AgentDock::_send_chat));
	composer_toolbar->add_child(chat_send);

	// The left tools are quiet glyphs, not a row of colored settings labels.
	game_context_attach->add_theme_color_override("font_color", Color(0.78f, 0.81f, 0.86f));
	game_context_attach->add_theme_color_override("font_hover_color", kAgentText);
	action_menu->add_theme_color_override("font_color", Color(0.78f, 0.81f, 0.86f));
	action_menu->add_theme_color_override("font_hover_color", kAgentText);
	chat_model_button->add_theme_color_override("font_color", Color(0, 0, 0, 0));
	chat_model_button->add_theme_color_override("font_hover_color", Color(0, 0, 0, 0));
	chat_cancel->add_theme_color_override("font_color", Color(0.88f, 0.68f, 0.68f));

	// DSH's send control is a 34px circle with a single upward arrow. It stays
	// the only filled control in the composer, so the eye lands there.
	Ref<StyleBoxFlat> send_normal = _agent_stylebox(
			Color(0.2549f, 0.4431f, 0.9020f), Color(0.4157f, 0.6000f, 0.9647f, 0.55f), 17, 0, 1);
	Ref<StyleBoxFlat> send_hover = _agent_stylebox(
			Color(0.3451f, 0.5333f, 0.9608f), Color(0.5176f, 0.6784f, 1.0f, 0.65f), 17, 0, 0);
	Ref<StyleBoxFlat> send_pressed = _agent_stylebox(
			Color(0.1922f, 0.3569f, 0.7608f), Color(0.3529f, 0.5216f, 0.8784f, 0.60f), 17, 0, 0);
	Ref<StyleBoxFlat> send_disabled = _agent_stylebox(
			Color(0.2000f, 0.2196f, 0.2588f), Color(0.2392f, 0.2588f, 0.3098f), 17, 0, 0);
	send_normal->set_corner_radius_all(17);
	send_hover->set_corner_radius_all(17);
	send_pressed->set_corner_radius_all(17);
	send_disabled->set_corner_radius_all(17);
	chat_send->add_theme_style_override("normal", send_normal);
	chat_send->add_theme_style_override("hover", send_hover);
	chat_send->add_theme_style_override("pressed", send_pressed);
	chat_send->add_theme_style_override("disabled", send_disabled);
	chat_send->add_theme_color_override("font_color", Color(0.98f, 0.99f, 1.0f));
	chat_send->add_theme_color_override("font_hover_color", Color(1, 1, 1));
	chat_send->add_theme_color_override("font_pressed_color", Color(1, 1, 1));
	chat_send->add_theme_color_override("font_disabled_color", Color(0.55f, 0.58f, 0.64f));
	chat_send->add_theme_font_size_override("font_size", 19);
	chat_send->set_custom_minimum_size(Size2(34, 34));

	// The stop disc mirrors the send disc in size and shape; only the hue says
	// "this ends the run instead of starting one".
	Ref<StyleBoxFlat> stop_normal = _agent_stylebox(
			Color(0.5647f, 0.2353f, 0.2549f), Color(0.8902f, 0.4549f, 0.4549f, 0.55f), 17, 0, 1);
	Ref<StyleBoxFlat> stop_hover = _agent_stylebox(
			Color(0.6941f, 0.2941f, 0.3137f), Color(0.9686f, 0.5333f, 0.5333f, 0.65f), 17, 0, 0);
	Ref<StyleBoxFlat> stop_pressed = _agent_stylebox(
			Color(0.4510f, 0.1882f, 0.2039f), Color(0.7608f, 0.3725f, 0.3725f, 0.60f), 17, 0, 0);
	chat_cancel->add_theme_style_override("normal", stop_normal);
	chat_cancel->add_theme_style_override("hover", stop_hover);
	chat_cancel->add_theme_style_override("pressed", stop_pressed);
	chat_cancel->add_theme_color_override("font_color", Color(1, 0.95f, 0.95f));
	chat_cancel->add_theme_color_override("font_hover_color", Color(1, 1, 1));

	HBoxContainer *chat_actions = memnew(HBoxContainer);
	chat_actions->set_name("ChatActions");
	chat_actions->add_theme_constant_override("separation", 4);
	composer_box->add_child(chat_actions);
	chat_actions->set_visible(false);

	chat_reset = memnew(Button);
	chat_reset->set_name("ChatReset");
	chat_reset->set_text(TTR("New Chat"));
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
	composer_hint->set_text(TTR("Enter to send | Shift+Enter for a new line"));
	composer_hint->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
	composer_hint->add_theme_font_size_override("font_size", 12);
	composer_hint->add_theme_color_override("font_color", kAgentMuted);
	// DSH keeps the composer to one card. The hint remains in the tree for
	// keyboard discoverability and probes, but it does not add a second row.
	composer_hint->set_visible(false);
	composer_box->add_child(composer_hint);

	// G202: the run state belongs below the composer, like a status bar in a
	// chat client. It used to sit inside the scrolling thread, where it competed
	// with the transcript and disappeared when the user scrolled back.
	PanelContainer *status_bar = memnew(PanelContainer);
	status_bar->set_name("ChatStatusBar");
	Ref<StyleBoxFlat> status_style = _agent_stylebox(kAgentBg, kAgentBorder, 0, 4, 0);
	status_style->set_border_width(SIDE_TOP, 1);
	status_bar->add_theme_style_override("panel", status_style);
	status_bar->set_custom_minimum_size(Size2(0, 26));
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
	chat_status->add_theme_font_size_override("font_size", 12);

	chat_status_meta = memnew(Label);
	chat_status_meta->set_name("ChatStatusMeta");
	chat_status_meta->set_text(TTR("Context 0% | 0 files | No Scene"));
	chat_status_meta->set_h_size_flags(Control::SIZE_SHRINK_END);
	chat_status_meta->set_custom_minimum_size(Size2(150, 0));
	chat_status_meta->set_clip_text(true);
	chat_status_meta->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	chat_status_meta->add_theme_font_size_override("font_size", 12);
	chat_status_meta->add_theme_color_override("font_color", kAgentMuted);
	status_row->add_child(chat_status_meta);

	Button *view_output = memnew(Button);
	view_output->set_name("ChatViewOutput");
	view_output->set_text(TTR("View Output"));
	view_output->set_flat(true);
	view_output->set_focus_mode(Control::FOCUS_ALL);
	view_output->add_theme_font_size_override("font_size", 12);
	view_output->add_theme_color_override("font_color", kAgentMuted);
	view_output->add_theme_color_override("font_hover_color", kAgentText);
	view_output->add_theme_color_override("font_pressed_color", kAgentText);
	view_output->set_tooltip_text(TTR("Open the editor's Output panel"));
	view_output->connect("pressed", callable_mp(this, &AgentDock::_view_output));
	status_row->add_child(view_output);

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
	Ref<StyleBoxFlat> team_hero_style = _agent_stylebox(kAgentPanel, kAgentAccent, 8, 12, 0);
	team_hero_style->set_border_width(SIDE_LEFT, 3);
	team_hero->add_theme_style_override("panel", team_hero_style);
	agents_tab->add_child(team_hero);

	VBoxContainer *team_hero_box = memnew(VBoxContainer);
	team_hero_box->set_name("PageHeaderBody");
	team_hero_box->add_theme_constant_override("separation", 2);
	team_hero->add_child(team_hero_box);

	Label *team_title = memnew(Label);
	team_title->set_name("PageTitle_Team");
	team_title->set_text(TTR("Team Workbench"));
	team_title->add_theme_font_size_override("font_size", 17);
	team_title->add_theme_color_override("font_color", kAgentText);
	team_hero_box->add_child(team_title);

	Label *team_subtitle = memnew(Label);
	team_subtitle->set_name("PageSubtitle_Team");
	team_subtitle->set_text(TTR("Lead orchestrates | members have separate contexts | every write is approved"));
	team_subtitle->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	team_subtitle->add_theme_font_size_override("font_size", 13);
	team_subtitle->add_theme_color_override("font_color", kAgentMuted);
	team_hero_box->add_child(team_subtitle);

	agents_status = memnew(Label);
	agents_status->set_name("AgentsStatus");
	agents_status->set_text(TTR("Team is not ready yet."));
	agents_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	agents_status->add_theme_font_size_override("font_size", 13);
	agents_status->add_theme_color_override("font_color", Color(0.82f, 0.90f, 1.0f));
	team_hero_box->add_child(agents_status);

	agents_roster = memnew(Label);
	agents_roster->set_name("AgentsRoster");
	agents_roster->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	agents_roster->add_theme_font_size_override("font_size", 13);
	agents_roster->add_theme_color_override("font_color", kAgentMuted);
	team_hero_box->add_child(agents_roster);

	HBoxContainer *agents_actions = memnew(HBoxContainer);
	agents_actions->set_name("AgentsActions");
	agents_actions->add_theme_constant_override("separation", 6);
	agents_tab->add_child(agents_actions);

	agents_auto_resume = memnew(CheckBox);
	agents_auto_resume->set_name("AgentsAutoResume");
	agents_auto_resume->set_text(TTR("Auto-resume"));
	agents_auto_resume->set_focus_mode(Control::FOCUS_ALL);
	agents_auto_resume->set_tooltip_text(TTR("When enabled, idle members automatically pick up queued tasks; after an editor restart, interrupted tasks are requeued. Turning it off only stops automatic pickup; existing queues are kept."));
	agents_auto_resume->connect("toggled", callable_mp(this, &AgentDock::_set_team_auto_resume));
	agents_actions->add_child(agents_auto_resume);

	agents_roster_toggle = memnew(Button);
	agents_roster_toggle->set_name("AgentsRosterToggle");
	agents_roster_toggle->set_text(TTR("Role catalog"));
	agents_roster_toggle->set_toggle_mode(true);
	agents_roster_toggle->set_focus_mode(Control::FOCUS_ALL);
	agents_roster_toggle->set_tooltip_text(TTR("By default only running or recently finished members are shown; expand to see all roles"));
	agents_roster_toggle->connect("toggled", callable_mp(this, &AgentDock::_toggle_agents_roster));
	agents_actions->add_child(agents_roster_toggle);

	Control *agents_actions_spacer = memnew(Control);
	agents_actions_spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	agents_actions->add_child(agents_actions_spacer);

	agents_report = memnew(Button);
	agents_report->set_name("AgentsReport");
	agents_report->set_text(TTR("Summary report"));
	agents_report->set_focus_mode(Control::FOCUS_ALL);
	agents_report->set_tooltip_text(TTR("Summarize team conclusions, evidence, and errors; read-only, no files changed"));
	agents_report->set_disabled(true);
	agents_report->connect("pressed", callable_mp(this, &AgentDock::_show_team_report));
	agents_actions->add_child(agents_report);

	agents_cancel = memnew(Button);
	agents_cancel->set_name("AgentsCancel");
	agents_cancel->set_text(TTR("Cancel Selected"));
	agents_cancel->set_focus_mode(Control::FOCUS_ALL);
	agents_cancel->set_tooltip_text(TTR("Cancel the selected running team member; the lead and finished members are unaffected"));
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
	team_approval_status->add_theme_font_size_override("font_size", 13);
	team_approval_status->add_theme_color_override("font_color", Color(1.0f, 0.72f, 0.32f));
	team_approval_bar->add_child(team_approval_status);

	HBoxContainer *team_approval_actions = memnew(HBoxContainer);
	team_approval_actions->set_name("TeamApprovalActions");
	team_approval_actions->add_theme_constant_override("separation", 4);
	team_approval_bar->add_child(team_approval_actions);

	team_approval_allow = memnew(Button);
	team_approval_allow->set_name("TeamWriteApprove");
	team_approval_allow->set_text(TTR("Approve Write"));
	team_approval_allow->set_focus_mode(Control::FOCUS_ALL);
	team_approval_allow->set_tooltip_text(TTR("Approve this member's pending write as the current user; affects one call only"));
	team_approval_allow->connect("pressed", callable_mp(this, &AgentDock::_decide_team_write).bind(true));
	team_approval_actions->add_child(team_approval_allow);

	team_approval_deny = memnew(Button);
	team_approval_deny->set_name("TeamWriteReject");
	team_approval_deny->set_text(TTR("Reject Write"));
	team_approval_deny->set_focus_mode(Control::FOCUS_ALL);
	team_approval_deny->set_tooltip_text(TTR("Reject this member's pending write as the current user; the member continues but nothing is written"));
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
	team_content->add_theme_constant_override("separation", 10);
	MarginContainer *team_margin = memnew(MarginContainer);
	team_margin->set_name("TeamMargin");
	team_margin->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	team_margin->add_theme_constant_override("margin_left", 12);
	team_margin->add_theme_constant_override("margin_top", 12);
	team_margin->add_theme_constant_override("margin_right", 12);
	team_margin->add_theme_constant_override("margin_bottom", 12);
	team_margin->add_child(team_content);
	team_scroll->add_child(team_margin);

	agents_active = memnew(VBoxContainer);
	agents_active->set_name("AgentsActive");
	agents_active->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	agents_active->add_theme_constant_override("separation", 2);
	team_content->add_child(agents_active);

	agents_roster_cards = memnew(GridContainer);
	agents_roster_cards->set_name("AgentsRosterCards");
	agents_roster_cards->set_columns(2);
	agents_roster_cards->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	agents_roster_cards->add_theme_constant_override("h_separation", 8);
	agents_roster_cards->add_theme_constant_override("v_separation", 8);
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
			TTR("Approval Inbox"),
			TTR("Handle write requests from background chats here without switching back."),
			"Approvals"));

	approval_tray_status = memnew(Label);
	approval_tray_status->set_name("ApprovalsStatus");
	approval_tray_status->set_text(TTR("No calls waiting for approval."));
	approval_tray_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	approval_tray_status->add_theme_font_size_override("font_size", 14);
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
	approval_tray_allow->set_text(TTR("Allow"));
	approval_tray_allow->set_focus_mode(Control::FOCUS_ALL);
	approval_tray_allow->set_tooltip_text(TTR("Approve the selected chat's pending call without switching chats"));
	approval_tray_allow->connect("pressed", callable_mp(this, &AgentDock::_approve_selected_approval));
	approval_tray_actions->add_child(approval_tray_allow);

	approval_tray_reject = memnew(Button);
	approval_tray_reject->set_name("ApprovalsReject");
	approval_tray_reject->set_text(TTR("Reject"));
	approval_tray_reject->set_focus_mode(Control::FOCUS_ALL);
	approval_tray_reject->set_tooltip_text(TTR("Reject the selected chat's pending call without switching chats"));
	approval_tray_reject->connect("pressed", callable_mp(this, &AgentDock::_reject_selected_approval));
	approval_tray_actions->add_child(approval_tray_reject);

	approval_tray_open = memnew(Button);
	approval_tray_open->set_name("ApprovalsOpen");
	approval_tray_open->set_text(TTR("Open Chat"));
	approval_tray_open->set_focus_mode(Control::FOCUS_ALL);
	approval_tray_open->set_tooltip_text(TTR("Switch to the selected chat and return to the conversation"));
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
			TTR("Chat Resources"),
			TTR("Files read, written, opened, or exported by tools, sorted by recent use."),
			"Resources"));

	resources_status = memnew(Label);
	resources_status->set_name("ResourcesStatus");
	resources_status->set_text(TTR("This chat has not touched any files yet."));
	resources_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	resources_status->add_theme_font_size_override("font_size", 14);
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
			TTR("Task Plan"),
			TTR("Plan, execution steps, and verification evidence; a read-only projection, not a replacement for the conversation."),
			"Tasks"));

	task_status = memnew(Label);
	task_status->set_name("TaskStatus");
	task_status->set_text(TTR("No task plan yet."));
	task_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	task_status->add_theme_font_size_override("font_size", 14);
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
			TTR("Activity"),
			TTR("Review tool calls, results, and key state changes over time."),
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
			TTR("Project Check"),
			TTR("Scan scripts in the current scene for errors; click an item to jump to it."),
			"Problems"));

	HBoxContainer *problems_row = memnew(HBoxContainer);
	problems_tab->add_child(problems_row);

	problems_scan = memnew(Button);
	problems_scan->set_name("ProblemsScan");
	problems_scan->set_text(TTR("Scan Current Scene Scripts"));
	problems_scan->set_focus_mode(Control::FOCUS_ALL);
	problems_scan->connect("pressed", callable_mp(this, &AgentDock::_scan_problems));
	problems_row->add_child(problems_scan);

	problems_status = memnew(Label);
	problems_status->set_name("ProblemsStatus");
	problems_status->set_text(String::utf8("—"));
	problems_status->add_theme_font_size_override("font_size", 14);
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
			TTR("Review Changes"),
			TTR("Start with files written in this chat; paste a patch when you need precise control."),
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
	review_banner_title->set_text(TTR("Changes in this chat"));
	review_banner_title->add_theme_font_size_override("font_size", 14);
	review_banner_title->add_theme_color_override("font_color", Color(1.0f, 0.84f, 0.45f));
	review_banner_box->add_child(review_banner_title);

	review_status = memnew(Label);
	review_status->set_name("ReviewStatus");
	review_status->set_text(TTR("No files have been written in this chat yet."));
	review_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	review_status->add_theme_font_size_override("font_size", 12);
	review_status->add_theme_color_override("font_color", kAgentMuted);
	review_banner_box->add_child(review_status);

	Label *review_files_title = memnew(Label);
	review_files_title->set_name("ReviewFileBarTitle");
	review_files_title->set_text(TTR("Changed Files"));
	review_files_title->add_theme_font_size_override("font_size", 12);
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
	review_files->set_tooltip_text(TTR("Files written or modified in this chat; double-click to reveal in the file system"));
	review_files->connect("item_selected", callable_mp(this, &AgentDock::_select_review_file));
	review_files->connect("item_activated", callable_mp(this, &AgentDock::_open_review_file));
	review_left->add_child(review_files);

	review_selected = memnew(Label);
	review_selected->set_name("ReviewSelected");
	review_selected->set_text(TTR("Select a file to show its path"));
	review_selected->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	review_selected->set_custom_minimum_size(Size2(0, 34));
	review_selected->add_theme_font_size_override("font_size", 12);
	review_selected->add_theme_color_override("font_color", kAgentMuted);
	review_left->add_child(review_selected);

	VBoxContainer *review_right = memnew(VBoxContainer);
	review_right->set_name("ReviewDiffPane");
	review_right->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	review_right->add_theme_constant_override("separation", 4);
	review_split->add_child(review_right);

	Label *review_diff_hint = memnew(Label);
	review_diff_hint->set_name("ReviewDiffHint");
	review_diff_hint->set_text(TTR("Select a file above to see the real diff; changes are staged and only written to project files after you apply them."));
	review_diff_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	review_diff_hint->add_theme_font_size_override("font_size", 12);
	review_diff_hint->add_theme_color_override("font_color", kAgentMuted);
	review_right->add_child(review_diff_hint);

	Button *manual_toggle_button = memnew(Button);
	manual_toggle_button->set_name("DiffManualToggle");
	manual_toggle_button->set_text(TTR("Manual Patch (down)"));
	manual_toggle_button->set_flat(true);
	manual_toggle_button->set_focus_mode(Control::FOCUS_ALL);
	manual_toggle_button->add_theme_font_size_override("font_size", 12);
	manual_toggle_button->set_tooltip_text(TTR("Paste a patch to preview, then accept or reject it"));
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
	diff_input->set_placeholder(TTR("Paste a patch diff"));
	diff_input->set_custom_minimum_size(Size2(0, 80));
	review_manual->add_child(diff_input);

	HBoxContainer *diff_row = memnew(HBoxContainer);
	diff_row->add_theme_constant_override("separation", 4);
	review_manual->add_child(diff_row);

	diff_preview = memnew(Button);
	diff_preview->set_name("DiffPreview");
	diff_preview->set_text(TTR("Preview"));
	diff_preview->set_focus_mode(Control::FOCUS_ALL);
	diff_preview->connect("pressed", callable_mp(this, &AgentDock::_preview_diff));
	diff_row->add_child(diff_preview);

	diff_accept = memnew(Button);
	diff_accept->set_name("DiffAccept");
	diff_accept->set_text(TTR("Accept"));
	diff_accept->set_focus_mode(Control::FOCUS_ALL);
	diff_accept->connect("pressed", callable_mp(this, &AgentDock::_accept_diff));
	diff_row->add_child(diff_accept);

	diff_reject = memnew(Button);
	diff_reject->set_name("DiffReject");
	diff_reject->set_text(TTR("Reject"));
	diff_reject->set_focus_mode(Control::FOCUS_ALL);
	diff_reject->connect("pressed", callable_mp(this, &AgentDock::_reject_diff));
	diff_row->add_child(diff_reject);

	diff_status = memnew(Label);
	diff_status->set_name("DiffStatus");
	diff_status->set_text(String::utf8("—"));
	diff_status->add_theme_font_size_override("font_size", 14);
	diff_status->set_modulate(Color(1, 1, 1, 0.75f));
	diff_row->add_child(diff_status);

	diff_view = memnew(RichTextLabel);
	diff_view->set_name("DiffLog");
	diff_view->set_selection_enabled(true);
	diff_view->set_use_bbcode(true);
	diff_view->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	diff_view->set_custom_minimum_size(Size2(0, 180));
	diff_view->append_text(vformat("[center][color=#8f98a6]%s\n%s[/color][/center]",
			TTR("No files have been written in this chat yet."),
			TTR("Select a file above to see the real diff; changes are staged and only written to project files after you apply them.")));
	review_right->add_child(diff_view);

	review_meta = memnew(Label);
	review_meta->set_name("ReviewMeta");
	review_meta->set_text(TTR("Changes are staged; they are written to project files only after Apply. Revert discards the staging."));
	review_meta->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	review_meta->add_theme_font_size_override("font_size", 12);
	review_meta->add_theme_color_override("font_color", kAgentMuted);
	review_right->add_child(review_meta);

	HBoxContainer *review_actions = memnew(HBoxContainer);
	review_actions->set_name("ReviewActions");
	review_actions->add_theme_constant_override("separation", 5);
	diff_tab->add_child(review_actions);

	Button *review_back = memnew(Button);
	review_back->set_name("ReviewBack");
	review_back->set_text(TTR("Back to Chat"));
	review_back->set_flat(true);
	review_back->set_focus_mode(Control::FOCUS_ALL);
	review_back->connect("pressed", callable_mp(this, &AgentDock::_select_workbench_tab).bind(0));
	review_actions->add_child(review_back);

	Control *review_actions_spacer = memnew(Control);
	review_actions_spacer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	review_actions->add_child(review_actions_spacer);

	Button *review_revert = memnew(Button);
	review_revert->set_name("ReviewRevert");
	review_revert->set_text(TTR("Revert All"));
	review_revert->set_focus_mode(Control::FOCUS_ALL);
	review_revert->connect("pressed", callable_mp(this, &AgentDock::_revert_changes));
	review_actions->add_child(review_revert);

	review_ask = memnew(Button);
	review_ask->set_name("ReviewAsk");
	review_ask->set_text(TTR("Ask About the Diff"));
	review_ask->set_focus_mode(Control::FOCUS_ALL);
	review_ask->set_disabled(true);
	review_ask->connect("pressed", callable_mp(this, &AgentDock::_ask_about_review_diff));
	review_actions->add_child(review_ask);

	review_keep = memnew(Button);
	review_keep->set_name("ReviewKeep");
	review_keep->set_text(TTR("Apply 0 files"));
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
	Ref<StyleBoxFlat> workbench_head_style = _agent_stylebox(kAgentPanel, kAgentBorder, 0, 8, 0);
	workbench_head_style->set_border_width(SIDE_BOTTOM, 1);
	workbench_head->add_theme_style_override("panel", workbench_head_style);
	workbench_head->set_custom_minimum_size(Size2(0, 50));
	workbench_surface->add_child(workbench_head);

	HBoxContainer *workbench_head_row = memnew(HBoxContainer);
	workbench_head_row->set_name("WorkbenchHeadRow");
	workbench_head_row->add_theme_constant_override("separation", 6);
	workbench_head->add_child(workbench_head_row);

	Button *workbench_back = memnew(Button);
	workbench_back->set_name("WorkbenchBack");
	workbench_back->set_text(TTR("Back to Chat"));
	workbench_back->set_flat(true);
	workbench_back->set_focus_mode(Control::FOCUS_ALL);
	workbench_back->set_custom_minimum_size(Size2(56, 0));
	workbench_back->add_theme_font_size_override("font_size", 13);
	workbench_back->set_tooltip_text(TTR("Return to the chat and keep the input draft"));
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
	workbench_title->set_text(TTR("Team"));
	workbench_title->add_theme_font_size_override("font_size", 17);
	workbench_title->add_theme_color_override("font_color", kAgentText);
	workbench_title_line->add_child(workbench_title);

	workbench_head_badge = memnew(Label);
	workbench_head_badge->set_name("WorkbenchHeadBadge");
	workbench_head_badge->set_text(TTR("Standby"));
	workbench_head_badge->set_clip_text(true);
	workbench_head_badge->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_head_badge->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_head_badge->add_theme_font_size_override("font_size", 12);
	workbench_head_badge->add_theme_color_override("font_color", kAgentMuted);
	workbench_title_line->add_child(workbench_head_badge);

	workbench_subtitle = memnew(Label);
	workbench_subtitle->set_name("WorkbenchSubtitle");
	workbench_subtitle->set_text(TTR("Team, task, and activity form one vertical work line."));
	workbench_subtitle->set_clip_text(true);
	workbench_subtitle->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_subtitle->add_theme_font_size_override("font_size", 12);
	workbench_subtitle->add_theme_color_override("font_color", kAgentMuted);
	workbench_title_box->add_child(workbench_subtitle);

	workbench_auto_resume = memnew(CheckButton);
	workbench_auto_resume->set_name("WorkbenchAutoResume");
	workbench_auto_resume->set_text(TTR("Auto-resume"));
	workbench_auto_resume->set_focus_mode(Control::FOCUS_ALL);
	workbench_auto_resume->add_theme_font_size_override("font_size", 12);
	workbench_auto_resume->set_tooltip_text(TTR("Automatically resume queued team tasks after a restart"));
	workbench_auto_resume->connect("toggled", callable_mp(this, &AgentDock::_on_workbench_auto_resume_toggled));
	workbench_head_row->add_child(workbench_auto_resume);

	workbench_more = memnew(MenuButton);
	workbench_more->set_name("WorkbenchMore");
	workbench_more->set_text(String::utf8("⋯"));
	workbench_more->set_flat(true);
	workbench_more->set_focus_mode(Control::FOCUS_ALL);
	workbench_more->set_tooltip_text(TTR("More Workbench Actions"));
	workbench_more->get_popup()->add_item(TTR("View Chat History"), 0);
	workbench_more->get_popup()->add_item(TTR("Refresh Workbench"), 1);
	workbench_more->get_popup()->add_item(TTR("Back to Chat and Add a Goal"), 2);
	workbench_more->get_popup()->connect("id_pressed", callable_mp(this, &AgentDock::_on_workbench_more));
	workbench_head_row->add_child(workbench_more);

	MarginContainer *workbench_scope = memnew(MarginContainer);
	workbench_scope->set_name("WorkbenchScope");
	workbench_scope->add_theme_constant_override("margin_left", 12);
	workbench_scope->add_theme_constant_override("margin_top", 4);
	workbench_scope->add_theme_constant_override("margin_right", 12);
	workbench_scope->add_theme_constant_override("margin_bottom", 4);
	workbench_surface->add_child(workbench_scope);

	workbench_scope_hint = memnew(Label);
	workbench_scope_hint->set_name("WorkbenchScopeHint");
	workbench_scope_hint->set_text(TTR("Team, tasks, and activity form one vertical work line | state comes from the current chat"));
	workbench_scope_hint->set_clip_text(true);
	workbench_scope_hint->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_scope_hint->add_theme_font_size_override("font_size", 12);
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
	workbench_margin->add_theme_constant_override("margin_left", 12);
	workbench_margin->add_theme_constant_override("margin_top", 12);
	workbench_margin->add_theme_constant_override("margin_right", 12);
	workbench_margin->add_theme_constant_override("margin_bottom", 12);
	workbench_scroll->add_child(workbench_margin);

	VBoxContainer *workbench_content = memnew(VBoxContainer);
	workbench_content->set_name("WorkbenchContent");
	workbench_content->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_content->add_theme_constant_override("separation", 12);
	workbench_margin->add_child(workbench_content);

	auto add_workbench_status = [](const String &p_name, bool p_expand, Control *p_parent) -> Label * {
		Label *status = memnew(Label);
		status->set_name(p_name + "Status");
		status->set_clip_text(true);
		status->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		if (p_expand) {
			status->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		} else {
			status->set_custom_minimum_size(Size2(96, 0));
			status->set_h_size_flags(Control::SIZE_SHRINK_END);
		}
		status->add_theme_font_size_override("font_size", 12);
		status->add_theme_color_override("font_color", kAgentMuted);
		p_parent->add_child(status);
		return status;
	};
	auto add_workbench_action = [](const String &p_name, Control *p_parent, const String &p_action_text) -> Button * {
		Button *action = memnew(Button);
		action->set_name(p_name + "Action");
		action->set_text(p_action_text);
		action->set_flat(true);
		action->set_focus_mode(Control::FOCUS_ALL);
		action->add_theme_font_size_override("font_size", 12);
		action->add_theme_color_override("font_color", kAgentMuted);
		p_parent->add_child(action);
		return action;
	};

	auto make_workbench_card = [this, workbench_content, &add_workbench_status, &add_workbench_action](const String &p_name, const String &p_title, Label **r_title, Label **r_status, RichTextLabel **r_log, int p_min_height, Button **r_action, const String &p_action_text) -> void {
		PanelContainer *card = memnew(PanelContainer);
		card->set_name(p_name);
		card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		card->add_theme_style_override("panel", _agent_stylebox(kAgentPanel2, kAgentBorder, 8, 12, 1));
		workbench_content->add_child(card);

		VBoxContainer *card_box = memnew(VBoxContainer);
		card_box->add_theme_constant_override("separation", 6);
		card->add_child(card_box);

		HBoxContainer *card_head = memnew(HBoxContainer);
		card_head->add_theme_constant_override("separation", 6);
		card_box->add_child(card_head);

		Label *title = memnew(Label);
		title->set_name(p_name + "Title");
		title->set_text(p_title);
		title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		title->add_theme_font_size_override("font_size", 15);
		title->add_theme_color_override("font_color", kAgentText);
		card_head->add_child(title);
		if (r_title != nullptr) {
			*r_title = title;
		}

		*r_status = add_workbench_status(p_name, false, card_head);
		if (r_action != nullptr && !p_action_text.is_empty()) {
			*r_action = add_workbench_action(p_name, card_head, p_action_text);
		}

		RichTextLabel *log = memnew(RichTextLabel);
		log->set_name(p_name + "Log");
		log->set_selection_enabled(true);
		log->set_fit_content(true);
		log->set_custom_minimum_size(Size2(0, p_min_height));
		log->add_theme_font_size_override("normal_font_size", 13);
		log->add_theme_color_override("default_color", kAgentText);
		card_box->add_child(log);
		*r_log = log;
	};

	// Section groups are quiet cards: one summary card, then team / queue /
	// activity as a single vertical work line. The hidden RichTextLabel stays as
	// the text mirror used by older acceptance probes.
	auto make_workbench_section = [this, workbench_content, &add_workbench_status, &add_workbench_action](const String &p_name, const String &p_title, Label **r_status, RichTextLabel **r_log, VBoxContainer **r_rows, Button **r_action, const String &p_action_text) -> void {
		PanelContainer *section_panel = memnew(PanelContainer);
		section_panel->set_name(p_name + "SectionPanel");
		section_panel->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		section_panel->add_theme_style_override("panel", _agent_stylebox(kAgentPanel, kAgentBorder, 8, 12, 1));
		workbench_content->add_child(section_panel);

		VBoxContainer *section = memnew(VBoxContainer);
		section->set_name(p_name + "Section");
		section->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		section->add_theme_constant_override("separation", 8);
		section_panel->add_child(section);

		HBoxContainer *head = memnew(HBoxContainer);
		head->set_name(p_name + "Head");
		head->add_theme_constant_override("separation", 8);
		section->add_child(head);

		Label *title = memnew(Label);
		title->set_text(p_title);
		title->add_theme_font_size_override("font_size", 15);
		title->add_theme_color_override("font_color", kAgentText);
		head->add_child(title);

		*r_status = add_workbench_status(p_name, true, head);
		if (r_action != nullptr && !p_action_text.is_empty()) {
			*r_action = add_workbench_action(p_name, head, p_action_text);
		}

		RichTextLabel *log = memnew(RichTextLabel);
		log->set_name(p_name + "Log");
		log->set_selection_enabled(true);
		log->set_fit_content(true);
		log->set_custom_minimum_size(Size2(0, 0));
		log->add_theme_font_size_override("normal_font_size", 12);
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
		rows->add_theme_constant_override("separation", 4);
		section->add_child(rows);
		*r_rows = rows;
	};

	make_workbench_card("WorkbenchTaskCard", TTR("Current task"), &workbench_task_title, &workbench_task_status, &workbench_task_log, 36, nullptr, String());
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
	workbench_task_steps->set_text(TTR("Steps"));
	workbench_task_steps->set_flat(true);
	workbench_task_steps->set_focus_mode(Control::FOCUS_ALL);
	workbench_task_steps->add_theme_font_size_override("font_size", 12);
	workbench_task_steps->add_theme_color_override("font_color", kAgentMuted);
	workbench_task_steps->set_tooltip_text(TTR("Expand or collapse all steps"));
	workbench_task_steps->connect("pressed", callable_mp(this, &AgentDock::_toggle_workbench_task_steps));
	HBoxContainer *task_head = Object::cast_to<HBoxContainer>(workbench_task_log->get_parent()->get_child(0));
	if (task_head != nullptr) {
		task_head->add_child(workbench_task_steps);
	}
	make_workbench_section("WorkbenchTeamCard", TTR("Current Team"), &workbench_team_status, &workbench_team_log, &workbench_team_rows, nullptr, String());
	workbench_team_rows->add_theme_constant_override("separation", 2);
	make_workbench_section("WorkbenchQueueCard", TTR("Task Queue"), &workbench_queue_status, &workbench_queue_log, &workbench_queue_rows, &workbench_queue_all, "View all");
	make_workbench_section("WorkbenchActivityCard", TTR("Recent Activity"), &workbench_activity_status, &workbench_activity_log, &workbench_activity_rows, &workbench_activity_all, "View all");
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
	workbench_next->add_theme_style_override("panel", _agent_stylebox(
			_agent_tinted_surface(kAgentAccent, 0.12f),
			_agent_tinted_border(kAgentAccent, 0.32f), 8, 12, 1));
	workbench_content->add_child(workbench_next);

	HBoxContainer *workbench_next_box = memnew(HBoxContainer);
	workbench_next_box->add_theme_constant_override("separation", 8);
	workbench_next->add_child(workbench_next_box);

	Label *workbench_next_title = memnew(Label);
	workbench_next_title->set_name("WorkbenchNextTitle");
	workbench_next_title->set_text(TTR("Next Step"));
	workbench_next_title->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	workbench_next_title->add_theme_font_size_override("font_size", 14);
	workbench_next_title->add_theme_color_override("font_color", kAgentText);
	workbench_next_box->add_child(workbench_next_title);

	workbench_next_log = memnew(RichTextLabel);
	workbench_next_log->set_name("WorkbenchNextLog");
	workbench_next_log->set_selection_enabled(true);
	workbench_next_log->set_fit_content(true);
	workbench_next_log->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_next_log->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	workbench_next_log->set_custom_minimum_size(Size2(0, 28));
	workbench_next_log->add_theme_font_size_override("normal_font_size", 13);
	workbench_next_log->add_theme_color_override("default_color", kAgentText);
	workbench_next_box->add_child(workbench_next_log);

	workbench_next_action = memnew(Button);
	workbench_next_action->set_name("WorkbenchNextAction");
	workbench_next_action->set_text(TTR("Run"));
	workbench_next_action->set_focus_mode(Control::FOCUS_ALL);
	workbench_next_action->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	workbench_next_action->add_theme_font_size_override("font_size", 12);
	workbench_next_action->set_tooltip_text(TTR("Send this suggestion now and start executing"));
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
	workbench_footer->set_custom_minimum_size(Size2(0, 40));
	workbench_surface->add_child(workbench_footer);

	HBoxContainer *workbench_footer_row = memnew(HBoxContainer);
	workbench_footer_row->add_theme_constant_override("separation", 6);
	workbench_footer->add_child(workbench_footer_row);

	workbench_footer_hint = memnew(Label);
	workbench_footer_hint->set_name("WorkbenchFooterHint");
	workbench_footer_hint->set_text(TTR("Team state comes from the current chat; return to chat to add more goals."));
	workbench_footer_hint->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	workbench_footer_hint->set_clip_text(true);
	workbench_footer_hint->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	workbench_footer_hint->add_theme_font_size_override("font_size", 12);
	workbench_footer_hint->add_theme_color_override("font_color", kAgentMuted);
	workbench_footer_row->add_child(workbench_footer_hint);

	Button *workbench_chat = memnew(Button);
	workbench_chat->set_name("WorkbenchOpenChat");
	workbench_chat->set_text(TTR("Back to Chat and Add a Goal"));
	workbench_chat->set_focus_mode(Control::FOCUS_ALL);
	workbench_chat->add_theme_font_size_override("font_size", 12);
	workbench_chat->connect("pressed", callable_mp(this, &AgentDock::_close_workbench));
	workbench_footer_row->add_child(workbench_chat);

	workbench_queue_menu = memnew(PopupMenu);
	workbench_queue_menu->set_name("WorkbenchQueueMenu");
	workbench_queue_menu->add_item(TTR("View Details"), 0);
	workbench_queue_menu->add_item(TTR("Move Up"), 1);
	workbench_queue_menu->add_item(TTR("Move Down"), 2);
	workbench_queue_menu->add_separator();
	workbench_queue_menu->add_item(TTR("Cancel Task"), 3);
	workbench_queue_menu->connect("id_pressed", callable_mp(this, &AgentDock::_on_workbench_queue_menu));
	workbench_surface->add_child(workbench_queue_menu);

	workbench_row_details = memnew(AcceptDialog);
	workbench_row_details->set_name("WorkbenchRowDetails");
	workbench_row_details->set_title(TTR("Workbench details"));
	workbench_row_details->set_min_size(Size2i(460, 300));
	workbench_row_details->add_cancel_button("Close");
	workbench_surface->add_child(workbench_row_details);

	workbench_row_details_text = memnew(RichTextLabel);
	workbench_row_details_text->set_name("WorkbenchRowDetailsText");
	workbench_row_details_text->set_selection_enabled(true);
	workbench_row_details_text->set_custom_minimum_size(Size2(420, 240));
	workbench_row_details_text->add_theme_font_size_override("normal_font_size", 14);
	workbench_row_details_text->add_theme_color_override("default_color", kAgentText);
	workbench_row_details->add_child(workbench_row_details_text);

	// Settings dialog.
	settings_dialog = memnew(AcceptDialog);
	settings_dialog->set_name("LLMSettings");
	settings_dialog->set_title(TTR("Models"));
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

	VBoxContainer *model_page = make_settings_page(TTR("Model"));
	VBoxContainer *model_box = model_page;
	VBoxContainer *chat_box = make_settings_page(TTR("Chat"));
	VBoxContainer *advanced_box = make_settings_page(TTR("Mode & Cache"));
	VBoxContainer *appearance_box = make_settings_page(TTR("Appearance"));
	VBoxContainer *mcp_box = make_settings_page(TTR("MCP"));

	Label *mcp_hint = memnew(Label);
	mcp_hint->set_text(TTR("MCP servers come from .agent/mcp.json in this project, or user://agent_mcp.json as a fallback. Edit the JSON here; Save & Reload validates it before writing and restarting the servers."));
	mcp_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	mcp_hint->add_theme_font_size_override("font_size", 14);
	mcp_hint->add_theme_color_override("font_color", kAgentMuted);
	mcp_box->add_child(mcp_hint);

	mcp_config_path_label = memnew(Label);
	mcp_config_path_label->set_name("McpConfigPath");
	mcp_config_path_label->set_autowrap_mode(TextServer::AUTOWRAP_ARBITRARY);
	mcp_config_path_label->add_theme_font_size_override("font_size", 13);
	mcp_config_path_label->add_theme_color_override("font_color", kAgentMuted);
	mcp_box->add_child(mcp_config_path_label);

	mcp_status_label = memnew(Label);
	mcp_status_label->set_name("McpSettingsStatus");
	mcp_status_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	mcp_status_label->add_theme_font_size_override("font_size", 14);
	mcp_box->add_child(mcp_status_label);

	HBoxContainer *mcp_actions = memnew(HBoxContainer);
	mcp_actions->add_theme_constant_override("separation", 8);
	mcp_box->add_child(mcp_actions);
	Button *mcp_edit_button = memnew(Button);
	mcp_edit_button->set_name("McpConfigEditButton");
	mcp_edit_button->set_text(TTR("Edit config"));
	mcp_edit_button->connect("pressed", callable_mp(this, &AgentDock::_on_mcp_config_open));
	mcp_actions->add_child(mcp_edit_button);
	Button *mcp_reload_button = memnew(Button);
	mcp_reload_button->set_name("McpReloadButton");
	mcp_reload_button->set_text(TTR("Reload MCP servers"));
	mcp_reload_button->connect("pressed", callable_mp(this, &AgentDock::_on_mcp_reload));
	mcp_actions->add_child(mcp_reload_button);

	mcp_server_list = memnew(VBoxContainer);
	mcp_server_list->set_name("McpServerList");
	mcp_server_list->add_theme_constant_override("separation", 4);
	mcp_box->add_child(mcp_server_list);

	mcp_config_dialog = memnew(AcceptDialog);
	mcp_config_dialog->set_name("McpConfigDialog");
	mcp_config_dialog->set_title(TTR("MCP configuration"));
	mcp_config_dialog->set_hide_on_ok(false);
	mcp_config_dialog->get_ok_button()->set_name("McpConfigSaveButton");
	mcp_config_dialog->get_ok_button()->set_text(TTR("Save & Reload"));
	mcp_config_dialog->add_cancel_button(TTR("Cancel"));
	mcp_config_dialog->connect("confirmed", callable_mp(this, &AgentDock::_on_mcp_config_save));
	VBoxContainer *mcp_config_box = memnew(VBoxContainer);
	mcp_config_box->set_custom_minimum_size(Size2(680, 480));
	mcp_config_box->add_theme_constant_override("separation", 8);
	mcp_config_dialog->add_child(mcp_config_box);
	Label *mcp_config_hint = memnew(Label);
	mcp_config_hint->set_text(TTR("Either { \"servers\": [...] } or Claude Desktop's { \"mcpServers\": {...} } is accepted. Invalid JSON or missing names/commands are rejected without touching the file."));
	mcp_config_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	mcp_config_hint->add_theme_font_size_override("font_size", 14);
	mcp_config_hint->add_theme_color_override("font_color", kAgentMuted);
	mcp_config_box->add_child(mcp_config_hint);
	mcp_config_dialog_path = memnew(Label);
	mcp_config_dialog_path->set_name("McpConfigDialogPath");
	mcp_config_dialog_path->set_autowrap_mode(TextServer::AUTOWRAP_ARBITRARY);
	mcp_config_dialog_path->add_theme_font_size_override("font_size", 13);
	mcp_config_dialog_path->add_theme_color_override("font_color", kAgentMuted);
	mcp_config_box->add_child(mcp_config_dialog_path);
	mcp_config_edit = memnew(TextEdit);
	mcp_config_edit->set_name("McpConfigText");
	mcp_config_edit->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	mcp_config_edit->set_custom_minimum_size(Size2(0, 360));
	mcp_config_edit->set_line_wrapping_mode(TextEdit::LINE_WRAPPING_BOUNDARY);
	mcp_config_edit->add_theme_font_size_override("font_size", 14);
	mcp_config_box->add_child(mcp_config_edit);
	mcp_config_error = memnew(Label);
	mcp_config_error->set_name("McpConfigError");
	mcp_config_error->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	mcp_config_error->add_theme_font_size_override("font_size", 14);
	mcp_config_error->add_theme_color_override("font_color", Color(0.92f, 0.42f, 0.38f));
	mcp_config_error->set_visible(false);
	mcp_config_box->add_child(mcp_config_error);
	// Parent the editor under the settings window: two sibling exclusive
	// dialogs under /root would fight over the same transient parent.
	settings_dialog->add_child(mcp_config_dialog);

	Label *theme_hint = memnew(Label);
	theme_hint->set_text(TTR("Applies to the entire editor: docks, menus, the main workspace and this panel. Graphite keeps the static neutral theme."));
	theme_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	theme_hint->add_theme_font_size_override("font_size", 14);
	theme_hint->add_theme_color_override("font_color", kAgentMuted);
	appearance_box->add_child(theme_hint);

	Label *theme_label = memnew(Label);
	theme_label->set_text(TTR("Theme"));
	theme_label->set_tooltip_text(TTR("Theme changes apply immediately."));
	appearance_box->add_child(theme_label);

	ui_theme_select = memnew(OptionButton);
	ui_theme_select->set_name("AgentUiTheme");
	ui_theme_select->set_tooltip_text(TTR("Theme changes apply immediately."));
	ui_theme_select->add_item(TTR("Graphite"), 0);
	ui_theme_select->add_item(TTR("Starry Night"), 1);
	ui_theme_select->add_item(TTR("Deep Ocean"), 2);
	ui_theme_select->add_item(TTR("Sakura Night"), 3);
	ui_theme_select->connect("item_selected", callable_mp(this, &AgentDock::_on_ui_theme_selected));
	appearance_box->add_child(ui_theme_select);

	theme_preview_panel = memnew(PanelContainer);
	theme_preview_panel->set_name("AgentUiThemePreview");
	theme_preview_panel->set_custom_minimum_size(Size2(0, 190));
	appearance_box->add_child(theme_preview_panel);

	Control *theme_preview_canvas = memnew(Control);
	theme_preview_canvas->set_clip_contents(true);
	theme_preview_panel->add_child(theme_preview_canvas);

	theme_preview_atmosphere = memnew(AgentAtmosphere);
	theme_preview_atmosphere->set_z_index(0);
	theme_preview_atmosphere->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	theme_preview_canvas->add_child(theme_preview_atmosphere);

	MarginContainer *theme_preview_margin = memnew(MarginContainer);
	theme_preview_margin->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	theme_preview_margin->add_theme_constant_override("margin_left", 16);
	theme_preview_margin->add_theme_constant_override("margin_right", 16);
	theme_preview_margin->add_theme_constant_override("margin_top", 14);
	theme_preview_margin->add_theme_constant_override("margin_bottom", 14);
	theme_preview_canvas->add_child(theme_preview_margin);

	VBoxContainer *theme_preview_text = memnew(VBoxContainer);
	theme_preview_text->add_theme_constant_override("separation", 5);
	theme_preview_margin->add_child(theme_preview_text);

	Label *theme_preview_kicker = memnew(Label);
	theme_preview_kicker->set_text(TTR("Live theme preview"));
	theme_preview_kicker->add_theme_font_size_override("font_size", 12);
	theme_preview_kicker->add_theme_color_override("font_color", kAgentMuted);
	theme_preview_text->add_child(theme_preview_kicker);

	theme_preview_title = memnew(Label);
	theme_preview_title->set_name("AgentUiThemePreviewTitle");
	theme_preview_title->add_theme_font_size_override("font_size", 25);
	theme_preview_text->add_child(theme_preview_title);

	theme_preview_desc = memnew(Label);
	theme_preview_desc->set_name("AgentUiThemePreviewDescription");
	theme_preview_desc->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	theme_preview_desc->add_theme_font_size_override("font_size", 14);
	theme_preview_desc->add_theme_color_override("font_color", kAgentMuted);
	theme_preview_text->add_child(theme_preview_desc);

	Label *model_page_title = memnew(Label);
	model_page_title->set_name("LLMModelsPageTitle");
	model_page_title->set_text(TTR("Models"));
	model_page_title->add_theme_font_size_override("font_size", 23);
	model_page_title->add_theme_color_override("font_color", kAgentText);
	model_page->add_child(model_page_title);

	Label *model_hint = memnew(Label);
	model_hint->set_text(TTR("Connect a provider once, then switch models and reasoning effort right above the composer."));
	model_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	model_hint->add_theme_font_size_override("font_size", 14);
	model_hint->add_theme_color_override("font_color", kAgentMuted);
	model_page->add_child(model_hint);

	// DSH Models page: one provider card owns connection details. The model
	// catalog is a second surface, not another wall of labels on this page.
	PanelContainer *provider_card = memnew(PanelContainer);
	provider_card->set_name("LLMProviderCard");
	Ref<StyleBoxFlat> provider_card_style = _agent_stylebox(
			Color(0.070f, 0.082f, 0.104f, 0.94f), Color(1, 1, 1, 0.075f), 12, 12, 1);
	provider_card_style->set_corner_radius_all(12);
	provider_card->add_theme_style_override("panel", provider_card_style);
	model_page->add_child(provider_card);

	VBoxContainer *provider_card_box = memnew(VBoxContainer);
	provider_card_box->set_name("LLMProviderCardBody");
	provider_card_box->add_theme_constant_override("separation", 7);
	provider_card->add_child(provider_card_box);

	HBoxContainer *provider_card_head = memnew(HBoxContainer);
	provider_card_head->add_theme_constant_override("separation", 8);
	provider_card_box->add_child(provider_card_head);

	Label *provider_card_title = memnew(Label);
	provider_card_title->set_text(TTR("Connection"));
	provider_card_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	provider_card_title->add_theme_font_size_override("font_size", 15);
	provider_card_title->add_theme_color_override("font_color", kAgentText);
	provider_card_head->add_child(provider_card_title);

	Label *provider_card_badge = memnew(Label);
	provider_card_badge->set_text(TTR("ACTIVE PROVIDER"));
	provider_card_badge->add_theme_font_size_override("font_size", 12);
	provider_card_badge->add_theme_color_override("font_color", Color(0.55f, 0.76f, 1.0f));
	provider_card_head->add_child(provider_card_badge);

	model_box = provider_card_box;

	// G-DSH2: the dsh CustomProviderCard surface. Saved routes are rows above a
	// single shared form; editing a row loads it, saving writes a fresh profile.
	Label *profiles_title = memnew(Label);
	profiles_title->set_text(TTR("Saved providers"));
	profiles_title->add_theme_font_size_override("font_size", 13);
	profiles_title->add_theme_color_override("font_color", kAgentMuted);
	model_box->add_child(profiles_title);

	profiles_rows_box = memnew(VBoxContainer);
	profiles_rows_box->set_name("LLMProfiles");
	profiles_rows_box->add_theme_constant_override("separation", 2);
	model_box->add_child(profiles_rows_box);

	HBoxContainer *profiles_actions = memnew(HBoxContainer);
	profiles_actions->add_theme_constant_override("separation", 8);
	Button *profiles_new_button = memnew(Button);
	profiles_new_button->set_name("LLMProfileNew");
	profiles_new_button->set_text(TTR("Add provider"));
	profiles_new_button->connect("pressed", callable_mp(this, &AgentDock::_on_profile_new_pressed));
	profiles_actions->add_child(profiles_new_button);
	model_box->add_child(profiles_actions);

	profile_form = memnew(VBoxContainer);
	profile_form->set_name("LLMProfileForm");
	profile_form->set_visible(false);
	profile_form->add_theme_constant_override("separation", 6);
	model_box->add_child(profile_form);

	auto add_profile_row = [&](const String &p_label, Control *p_field) {
		HBoxContainer *row = memnew(HBoxContainer);
		row->add_theme_constant_override("separation", 8);
		Label *label = memnew(Label);
		label->set_text(p_label);
		label->set_custom_minimum_size(Size2(76, 0));
		row->add_child(label);
		p_field->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		row->add_child(p_field);
		profile_form->add_child(row);
	};

	profile_route_edit = memnew(LineEdit);
	profile_route_edit->set_name("LLMProfileRoute");
	profile_route_edit->set_placeholder("my-gateway");
	profile_route_edit->set_tooltip_text(TTR("Lowercase letters, digits and single dashes: ^[a-z][a-z0-9]*(-[a-z0-9]+)*$"));
	add_profile_row(TTR("Route"), profile_route_edit);

	profile_name_edit = memnew(LineEdit);
	profile_name_edit->set_name("LLMProfileName");
	profile_name_edit->set_placeholder(TTR("Display name"));
	add_profile_row(TTR("Name"), profile_name_edit);

	profile_endpoint_edit = memnew(LineEdit);
	profile_endpoint_edit->set_name("LLMProfileEndpoint");
	profile_endpoint_edit->set_placeholder("https://api.example.com/v1");
	add_profile_row(TTR("Endpoint"), profile_endpoint_edit);

	profile_style_select = memnew(OptionButton);
	profile_style_select->set_name("LLMProfileStyle");
	profile_style_select->add_item(TTR("OpenAI Compatible"));
	profile_style_select->add_item(TTR("Anthropic Messages"));
	add_profile_row(TTR("Protocol"), profile_style_select);

	profile_key_edit = memnew(LineEdit);
	profile_key_edit->set_name("LLMProfileKey");
	profile_key_edit->set_secret(true);
	profile_key_edit->set_placeholder(TTR("API key (or leave empty to inherit the key env var)"));
	add_profile_row(TTR("API key"), profile_key_edit);

	profile_model_edit = memnew(LineEdit);
	profile_model_edit->set_name("LLMProfileModel");
	profile_model_edit->set_placeholder(TTR("Default model id"));
	add_profile_row(TTR("Model"), profile_model_edit);

	HBoxContainer *profile_buttons = memnew(HBoxContainer);
	profile_buttons->add_theme_constant_override("separation", 8);
	profile_save_button = memnew(Button);
	profile_save_button->set_name("LLMProfileSave");
	profile_save_button->set_text(TTR("Save provider"));
	profile_save_button->connect("pressed", callable_mp(this, &AgentDock::_on_profile_save_pressed));
	profile_buttons->add_child(profile_save_button);
	profile_delete_button = memnew(Button);
	profile_delete_button->set_name("LLMProfileDelete");
	profile_delete_button->set_text(TTR("Delete"));
	profile_delete_button->connect("pressed", callable_mp(this, &AgentDock::_on_profile_delete_pressed));
	profile_buttons->add_child(profile_delete_button);
	profile_status_label = memnew(Label);
	profile_status_label->set_name("LLMProfileStatus");
	profile_status_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	profile_status_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	profile_status_label->add_theme_font_size_override("font_size", 12);
	profile_status_label->add_theme_color_override("font_color", kAgentMuted);
	profile_buttons->add_child(profile_status_label);
	profile_form->add_child(profile_buttons);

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
	provider_endpoint_hint->add_theme_font_size_override("font_size", 14);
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
	provider_key_status->add_theme_font_size_override("font_size", 14);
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
	provider_env_hint->add_theme_font_size_override("font_size", 14);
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
	model_page->add_child(provider_separator);
	model_box = model_page;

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
	model_summary_hint->add_theme_font_size_override("font_size", 13);
	model_summary_hint->add_theme_color_override("font_color", kAgentMuted);
	model_box->add_child(model_summary_hint);

	models_dialog = memnew(AcceptDialog);
	models_dialog->set_name("LLMModelsDialog");
	models_dialog->set_title(TTR("Model Catalog"));
	models_dialog->set_wrap_controls(false);
	models_dialog->get_ok_button()->set_text(TTR("Close"));
	models_dialog->set_min_size(Size2i(620, 560));
	add_child(models_dialog);

	MarginContainer *models_margin = memnew(MarginContainer);
	models_margin->set_name("LLMModelsMargin");
	models_margin->add_theme_constant_override("margin_left", 18);
	models_margin->add_theme_constant_override("margin_right", 18);
	models_margin->add_theme_constant_override("margin_top", 16);
	models_margin->add_theme_constant_override("margin_bottom", 14);
	models_dialog->add_child(models_margin);

	VBoxContainer *models_box = memnew(VBoxContainer);
	models_box->set_custom_minimum_size(Size2(570, 470));
	models_box->add_theme_constant_override("separation", 8);
	models_margin->add_child(models_box);

	Label *models_page_title = memnew(Label);
	models_page_title->set_name("LLMModelsPageTitle");
	models_page_title->set_text(TTR("Model Catalog"));
	models_page_title->add_theme_font_size_override("font_size", 21);
	models_page_title->add_theme_color_override("font_color", kAgentText);
	models_box->add_child(models_page_title);

	Label *models_hint = memnew(Label);
	models_hint->set_text(TTR("A catalog belongs to the current provider. Fetching replaces server entries and keeps ids you added by hand."));
	models_hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	models_hint->add_theme_font_size_override("font_size", 13);
	models_hint->add_theme_color_override("font_color", kAgentMuted);
	models_box->add_child(models_hint);

	HBoxContainer *model_header = memnew(HBoxContainer);
	model_header->set_name("LLMModelHeader");
	model_header->add_theme_constant_override("separation", 6);
	Label *model_catalog_label = memnew(Label);
	model_catalog_label->set_text(TTR("Available Models"));
	model_catalog_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	model_catalog_label->add_theme_font_size_override("font_size", 15);
	model_catalog_label->add_theme_color_override("font_color", kAgentText);
	model_header->add_child(model_catalog_label);
	provider_fetch_models = memnew(Button);
	provider_fetch_models->set_name("LLMFetchModels");
	provider_fetch_models->set_text(TTR("Fetch Models"));
	provider_fetch_models->set_tooltip_text(TTR("Request /models with the current base URL and key; on success, replace the catalog with server models"));
	provider_fetch_models->set_flat(true);
	provider_fetch_models->add_theme_font_size_override("font_size", 13);
	provider_fetch_models->connect("pressed", callable_mp(this, &AgentDock::_fetch_provider_models));
	model_header->add_child(provider_fetch_models);
	provider_test_chat = memnew(Button);
	provider_test_chat->set_name("LLMTestChat");
	provider_test_chat->set_text(TTR("Test Chat"));
	provider_test_chat->set_tooltip_text(TTR("Send a minimal request to the current chat endpoint to verify the URL, key, and model"));
	provider_test_chat->set_flat(true);
	provider_test_chat->add_theme_font_size_override("font_size", 13);
	provider_test_chat->connect("pressed", callable_mp(this, &AgentDock::_test_provider_chat));
	model_header->add_child(provider_test_chat);
	models_box->add_child(model_header);

	provider_model_status = memnew(Label);
	provider_model_status->set_name("LLMModelStatus");
	provider_model_status->set_text(TTR("Select a model, or enter a model ID"));
	provider_model_status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	provider_model_status->add_theme_font_size_override("font_size", 13);
	provider_model_status->add_theme_color_override("font_color", kAgentMuted);
	models_box->add_child(provider_model_status);

	PanelContainer *model_panel = memnew(PanelContainer);
	model_panel->set_name("LLMModelPanel");
	Ref<StyleBoxFlat> model_panel_style;
	model_panel_style.instantiate();
	model_panel_style->set_bg_color(Color(0, 0, 0, 0));
	model_panel_style->set_border_width_all(0);
	model_panel_style->set_content_margin_all(0);
	model_panel->add_theme_style_override("panel", model_panel_style);
	models_box->add_child(model_panel);

	provider_model_list = memnew(ItemList);
	provider_model_list->set_name("LLMModelList");
	provider_model_list->set_custom_minimum_size(Size2(0, 268));
	provider_model_list->set_select_mode(ItemList::SELECT_SINGLE);
	provider_model_list->set_allow_reselect(true);
	provider_model_list->add_theme_font_size_override("font_size", 15);
	provider_model_list->add_theme_constant_override("v_separation", 8);
	provider_model_list->add_theme_constant_override("item_margin", 12);
	Ref<StyleBoxFlat> model_list_style = _agent_stylebox(
			Color(0.045f, 0.054f, 0.070f, 0.92f), Color(1, 1, 1, 0.10f), 9, 5, 1);
	model_list_style->set_corner_radius_all(9);
	provider_model_list->add_theme_style_override("panel", model_list_style);
	Ref<StyleBoxFlat> model_selected_style = _agent_stylebox(Color(1, 1, 1, 0.07f), Color(0, 0, 0, 0), 6, 6, 0);
	model_selected_style->set_corner_radius_all(6);
	model_selected_style->set_border_width(SIDE_LEFT, 2);
	model_selected_style->set_border_color(kAgentAccent);
	provider_model_list->add_theme_style_override("selected", model_selected_style);
	provider_model_list->add_theme_style_override("selected_focus", model_selected_style);
	provider_model_list->add_theme_color_override("font_selected_color", Color(0.96f, 0.97f, 1.0f));
	provider_model_list->set_tooltip_text(TTR("Select a model; when none is selected, the model ID below is used"));
	provider_model_list->connect("item_selected", callable_mp(this, &AgentDock::_on_provider_model_selected));
	provider_model_list->set_visible(false);
	model_panel->add_child(provider_model_list);

	// DSH's catalog surface: borderless rows inside the card, a 10px hover wash
	// and an 18px check for the current entry. The native ItemList above is kept
	// hidden only as the index-addressable model the tests and dialogs drive.
	PanelContainer *model_rows_panel = memnew(PanelContainer);
	model_rows_panel->set_name("LLMModelRowsPanel");
	Ref<StyleBoxFlat> rows_panel_style = _agent_stylebox(
			Color(0.045f, 0.054f, 0.070f, 0.92f), Color(1, 1, 1, 0.10f), 9, 5, 1);
	rows_panel_style->set_corner_radius_all(9);
	model_rows_panel->add_theme_style_override("panel", rows_panel_style);
	model_panel->add_child(model_rows_panel);

	provider_model_rows = memnew(ScrollContainer);
	provider_model_rows->set_name("LLMModelRows");
	provider_model_rows->set_custom_minimum_size(Size2(0, 268));
	provider_model_rows->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	model_rows_panel->add_child(provider_model_rows);

	provider_model_rows_box = memnew(VBoxContainer);
	provider_model_rows_box->set_name("LLMModelRowsBox");
	provider_model_rows_box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	provider_model_rows_box->add_theme_constant_override("separation", 0);
	provider_model_rows->add_child(provider_model_rows_box);

	HBoxContainer *add_model_row = memnew(HBoxContainer);
	add_model_row->set_name("LLMAddModelRow");
	add_model_row->add_theme_constant_override("separation", 8);
	Label *model_id_label = memnew(Label);
	model_id_label->set_text(TTR("Model ID"));
	model_id_label->add_theme_font_size_override("font_size", 13);
	model_id_label->add_theme_color_override("font_color", kAgentMuted);
	add_model_row->add_child(model_id_label);
	provider_new_model_edit = memnew(LineEdit);
	provider_new_model_edit->set_name("LLMNewModel");
	provider_new_model_edit->set_placeholder(TTR("Select from the list, or enter e.g. gpt-4o"));
	provider_new_model_edit->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	provider_new_model_edit->set_custom_minimum_size(Size2(0, 34));
	add_model_row->add_child(provider_new_model_edit);
	provider_add_model_confirm = memnew(Button);
	provider_add_model_confirm->set_name("LLMAddModelConfirm");
	provider_add_model_confirm->set_text(TTR("Add"));
	provider_add_model_confirm->set_custom_minimum_size(Size2(52, 34));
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
	vision_hint->add_theme_font_size_override("font_size", 14);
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
	cache_status->add_theme_font_size_override("font_size", 14);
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
	capability_status->add_theme_font_size_override("font_size", 14);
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
	work_mode_hint->add_theme_font_size_override("font_size", 14);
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
	tier_hint->add_theme_font_size_override("font_size", 14);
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
	team_hint->add_theme_font_size_override("font_size", 14);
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

	card_dialog = memnew(PanelContainer);
	card_dialog->set_name("CardDetailsDialog");
	card_dialog->set_z_index(100);
	card_dialog->set_visible(false);
	card_dialog->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	card_dialog->add_theme_style_override("panel",
			_agent_stylebox(Color(kAgentPanel.r, kAgentPanel.g, kAgentPanel.b, 0.985f),
					Color(kAgentBorder.r, kAgentBorder.g, kAgentBorder.b, 0.95f), 8, 10, 1));
	add_child(card_dialog);
	card_dialog->set_anchors_preset(Control::PRESET_BOTTOM_WIDE);
	card_dialog->set_offset(SIDE_LEFT, 6);
	card_dialog->set_offset(SIDE_RIGHT, -6);
	card_dialog->set_offset(SIDE_TOP, -310);
	card_dialog->set_offset(SIDE_BOTTOM, -6);

	VBoxContainer *card_box = memnew(VBoxContainer);
	card_box->add_theme_constant_override("separation", 6);
	card_dialog->add_child(card_box);

	HBoxContainer *card_head = memnew(HBoxContainer);
	card_head->add_theme_constant_override("separation", 6);
	card_box->add_child(card_head);

	card_detail_title = memnew(Label);
	card_detail_title->set_name("CardDetailsTitle");
	card_detail_title->set_text(TTR("Card Details"));
	card_detail_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	card_detail_title->set_clip_text(true);
	card_detail_title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	card_detail_title->add_theme_font_size_override("font_size", 14);
	card_detail_title->add_theme_color_override("font_color", kAgentText);
	card_head->add_child(card_detail_title);

	Button *card_close = memnew(Button);
	card_close->set_name("CardDetailsClose");
	card_close->set_text(TTR("Close"));
	card_close->set_flat(true);
	card_close->set_focus_mode(Control::FOCUS_ALL);
	card_close->connect("pressed", callable_mp(this, &AgentDock::_close_card_details));
	card_head->add_child(card_close);

	card_detail = memnew(RichTextLabel);
	card_detail->set_name("CardDetailsText");
	card_detail->set_selection_enabled(true);
	card_detail->set_scroll_active(true);
	card_detail->set_custom_minimum_size(Size2(0, 210));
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
	artifact_drop_icon->add_theme_font_size_override("font_size", 29);
	artifact_drop_icon->add_theme_color_override("font_color", kAgentAccent);
	drop_box->add_child(artifact_drop_icon);

	artifact_drop_title = memnew(Label);
	artifact_drop_title->set_text(TTR("Hand Nodes / Files / Resources / Parameters to the Agent"));
	artifact_drop_title->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	artifact_drop_title->add_theme_font_size_override("font_size", 17);
	artifact_drop_title->add_theme_color_override("font_color", kAgentText);
	drop_box->add_child(artifact_drop_title);

	artifact_drop_detail = memnew(Label);
	artifact_drop_detail->set_text(TTR("Drop to insert into the input; it will not send automatically"));
	artifact_drop_detail->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	artifact_drop_detail->add_theme_font_size_override("font_size", 14);
	artifact_drop_detail->add_theme_color_override("font_color", kAgentMuted);
	drop_box->add_child(artifact_drop_detail);

	artifact_drop_preview = memnew(Label);
	artifact_drop_preview->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	artifact_drop_preview->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	artifact_drop_preview->set_custom_minimum_size(Size2(380, 0));
	artifact_drop_preview->add_theme_font_size_override("font_size", 14);
	artifact_drop_preview->add_theme_color_override("font_color",
			Color(kAgentText.r, kAgentText.g, kAgentText.b, 0.78f));
	artifact_drop_preview->hide();
	drop_box->add_child(artifact_drop_preview);

	// Atmosphere sits behind the page stack but inside the content root. Keeping
	// it behind the pages lets the translucent dock surfaces act as glass over
	// the moving scene instead of painting particles across labels and cards.
	atmosphere = memnew(AgentAtmosphere);
	content_root->add_child(atmosphere);
	content_root->move_child(atmosphere, 0);
	_sync_theme_from_settings();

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

	// G232 team drawer: team/task/queue detail overlays the right dock instead
	// of replacing the conversation or taking a permanent page tab. Scripts,
	// scenes, diffs, and run logs stay in the editor's own panels.
	team_overlay = memnew(Control);
	team_overlay->set_name("TeamOverlay");
	team_overlay->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	team_overlay->set_visible(false);
	add_child(team_overlay);

	team_scrim = memnew(ColorRect);
	team_scrim->set_name("TeamOverlayScrim");
	team_scrim->set_color(Color(0, 0, 0, 0.52f));
	team_scrim->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	team_scrim->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	team_scrim->connect("gui_input", callable_mp(this, &AgentDock::_on_team_scrim_input));
	team_overlay->add_child(team_scrim);

	team_drawer = memnew(PanelContainer);
	team_drawer->set_name("TeamDrawer");
	Ref<StyleBoxFlat> team_drawer_style = _agent_stylebox(kAgentPanel, kAgentBorder, 0, 8, 1);
	team_drawer_style->set_corner_radius_all(8);
	team_drawer->add_theme_style_override("panel", team_drawer_style);
	team_drawer->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	team_drawer->set_offset(SIDE_LEFT, 8);
	team_drawer->set_offset(SIDE_TOP, 8);
	team_drawer->set_offset(SIDE_RIGHT, -8);
	team_drawer->set_offset(SIDE_BOTTOM, -8);
	team_drawer->set_custom_minimum_size(Size2(300, 360));
	team_overlay->add_child(team_drawer);

	workbench_surface->reparent(team_drawer);
	workbench_surface->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
	workbench_surface->set_visible(false);

	AgentDockResizeHandle *resize_handle = memnew(AgentDockResizeHandle);
	resize_handle->set_name("AgentDockResizeHandle");
	resize_handle->set_mouse_filter(Control::MOUSE_FILTER_STOP);
	resize_handle->set_default_cursor_shape(Control::CURSOR_HSIZE);
	resize_handle->set_tooltip_text(TTR("Drag to resize the Agent dock (360-520px). Double-click to reset."));
	add_child(resize_handle);
	resize_handle->set_as_top_level(true);
	resize_handle->connect("gui_input", callable_mp(this, &AgentDock::_on_dock_resize_handle_input));
	dock_resize_handle = resize_handle;

	EditorNode *editor_node = EditorNode::get_singleton();
	if (editor_node != nullptr) {
		editor_node->connect("scene_changed", callable_mp(this, &AgentDock::_refresh_game_context));
		if (editor_node->get_editor_selection() != nullptr) {
			editor_node->get_editor_selection()->connect("selection_changed", callable_mp(this, &AgentDock::_refresh_game_context));
		}
	}
}

void AgentDock::_capture_run_resource_baseline(const Dictionary &p_state) {
	run_resource_baseline.clear();
	const Array resources = p_state.get("resources", Array());
	for (int i = 0; i < resources.size(); i++) {
		if (resources[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary resource = resources[i];
		if (String(resource.get("action", "")) == "write") {
			run_resource_baseline[String(resource.get("path", ""))] = int(resource.get("count", 1));
		}
	}
}

void AgentDock::_send_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || chat_input == nullptr) {
		return;
	}
	_hide_artifact_preview();
	const String typed_prompt = chat_input->get_text().strip_edges();
	// dsh routes every '/' command through the popupSelect catalogue, so the
	// send path must not special-case one name. A bare leading token opens the
	// same card the composer already showed, and Enter picks the highlight.
	// '/plan off' is the one command that takes an argument: it is the exact
	// line the plan chip submits, so it must resolve without the menu.
	if (typed_prompt == "/plan off") {
		AgentHost *plan_host = AgentHost::get_singleton();
		const Dictionary plan_out = plan_host->llm_set_chat_plan_mode(plan_host->chat_active_id(), false);
		chat_input->set_text(String());
		_close_chat_command_popup();
		_refresh_chat_plan_chip();
		if (chat_status != nullptr) {
			chat_status->set_text(bool(plan_out.get("ok", false))
					? TTR("Plan mode off. The next message executes.")
					: vformat(TTR("Could not exit plan mode: %s"), _error_message_label(String(plan_out.get("message", "")))));
		}
		return;
	}
	if (typed_prompt.begins_with("/") && !typed_prompt.contains(" ") && !typed_prompt.contains("\n")) {
		const String command_body = typed_prompt.substr(1);
		chat_input->set_text(String());
		_open_chat_command_popup(command_body);
		if (chat_status != nullptr) {
			chat_status->set_text(TTR("Pick a command, or press Enter to run the highlighted one."));
		}
		return;
	}
	const String attachment_context = _composer_attachment_context();
	const Array attachment_files = _composer_attachment_files();
	const int rejected = _composer_attachment_rejected_count();
	if (typed_prompt.is_empty() && attachment_context.is_empty()) {
		if (rejected > 0) {
			chat_status->set_text(TTR("Unsupported attachment format; nothing was sent. Supported: images, PDF, WAV/MP3, MP4/WEBM/MOV."));
		}
		return;
	}
	const String prompt = typed_prompt.is_empty()
			? attachment_context
			: (attachment_context.is_empty() ? typed_prompt : typed_prompt + "\n\n" + attachment_context);
	Dictionary described = host->llm_describe();
	if (!bool(described.get("configured", false))) {
		// The host may have been created before EditorSettings was ready. Retry
		// the saved endpoint/key on the first send instead of rejecting a user
		// who already configured the model in a previous editor session.
		host->llm_reload_settings();
		described = host->llm_describe();
	}
	if (!bool(described.get("configured", false))) {
		// 不要打断对话：只在输入框上方提示，让用户自己点“设置”。
		// 自动弹出整页配置窗会遮住聊天，也让人不知道哪些是必填。
		chat_status->set_text(TTR("Configure a model first: open Settings and enter the endpoint, model name, and API key."));
		return;
	}
	// dsh blocks a conversation whose route cannot route; sending anyway would
	// only produce a guaranteed failure the user has to decode.
	const Dictionary route_state = host->llm_route_status(String(described.get("provider", "")));
	if (bool(route_state.get("ok", false)) && !bool(route_state.get("routable", true))) {
		chat_status->set_text(vformat(TTR("This provider cannot send requests: %s"), String(route_state.get("reason", ""))));
		return;
	}
	// dsh `steer`: a message typed while a turn is running is appended after the
	// current tool round and before the next model request. It is different from
	// next-turn queueing: the model can still change its plan for this turn.
	const Dictionary live_state = host->llm_state();
	const String live_phase = String(live_state.get("phase", ""));
	if (live_phase == "streaming" || live_phase == "waiting_approval") {
		const Dictionary steer_out = host->llm_steer(prompt, String(), attachment_files, host->chat_active_id());
		if (!bool(steer_out.get("ok", false))) {
			chat_status->set_text(vformat(TTR("Steer failed: %s: %s"),
					String(steer_out.get("code", "error")), _error_message_label(String(steer_out.get("message", "")))));
			return;
		}
		Dictionary item;
		item["prompt"] = prompt;
		item["input"] = typed_prompt;
		item["attachments"] = attachment_files;
		if (bool(steer_out.get("queued", false))) {
			chat_steer_queue.push_back(item);
			chat_input->set_text(String());
			composer_attachment_data.clear();
			_rebuild_composer_attachments();
			if (chat_status != nullptr) {
				chat_status->set_text(vformat(TTR("Next step | %d steering. It joins after the current tool round."), chat_steer_queue.size()));
			}
			last_cards_signature = String();
			last_llm_signature = String();
			_render_chat(host);
			return;
		}
		// The turn ended between the check and the steer call; it was sent as a
		// normal ask instead, so just clear the composer and re-render.
		chat_input->set_text(String());
		composer_attachment_data.clear();
		_rebuild_composer_attachments();
		last_cards_signature = String();
		last_llm_signature = String();
		_render_chat(host);
		return;
	}
	_start_chat_request(prompt, attachment_files, typed_prompt, rejected);
}

bool AgentDock::_start_chat_request(const String &p_prompt, const Array &p_attachments, const String &p_title_seed, int p_rejected) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return false;
	}
	// Snapshot write counts before the run so the receipt below the final answer
	// only lists files touched by this request, not every file in the session.
	_capture_run_resource_baseline(host->llm_state());
	const Dictionary out = host->llm_ask(p_prompt, String(), p_attachments);
	if (!bool(out.get("ok", false))) {
		// A failed start used to land only in the hidden raw log; the panel then
		// looked frozen while the user waited for a reply that never came.
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(TTR("Send failed: %s: %s"),
					String(out.get("code", "error")), _error_message_label(String(out.get("message", "")))));
		}
		chat_view->push_color(Color(1, 0.45f, 0.45f));
		chat_view->add_text(vformat(TTR("\n[Startup Failed] %s: %s\n"),
				String(out.get("code", "error")), _error_message_label(String(out.get("message", "")))));
		chat_view->pop();
		return false;
	}
	// A substantial run should not stay labelled "New Chat" in the header and
	// history drawer. Name it from the first request, but never overwrite a
	// title the user already chose.
	const String active_chat = host->chat_active_id();
	const String current_title = host->chat_title(active_chat);
	if (!active_chat.is_empty() && (current_title.is_empty() ||
			current_title == "New Chat" || current_title == "New Chat" || current_title == "新会话")) {
		String derived = p_title_seed.strip_edges().replace("\r", " ").replace("\n", " ");
		if (derived.length() > 24) {
			derived = derived.substr(0, 24) + String::utf8("…");
		}
		if (!derived.is_empty()) {
			host->llm_rename_chat(active_chat, derived);
		}
	}
	if (p_rejected > 0) {
		chat_status->set_text(vformat(TTR("Sent; ignored %d unsupported attachments."), p_rejected));
	}
	chat_input->set_text(String());
	composer_attachment_data.clear();
	_rebuild_composer_attachments();
	// A new request always belongs at the tail: re-enable following even if the
	// user was reading history before pressing send.
	chat_follow_bottom = true;
	// The transcript is normally rebuilt by the refresh tick. A send must not
	// wait for it: if the signature guard still matches the previous turn the
	// panel sits on the old transcript while tokens are already burning.
	last_cards_signature = String();
	last_llm_signature = String();
	_render_chat(host);
	return true;
}

void AgentDock::_flush_chat_queue() {
	chat_queue_flush_pending = false;
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || (chat_queue.is_empty() && chat_steer_queue.is_empty())) {
		return;
	}
	const Dictionary state = host->llm_state();
	const String phase = String(state.get("phase", ""));
	if (phase == "streaming" || phase == "waiting_approval" || phase == "paused") {
		return;
	}
	if (chat_queue.is_empty() && !chat_steer_queue.is_empty()) {
		// A steering message that never reached a tool round (step budget, pause,
		// or a failed stream) must not be silently stranded in the agent queue.
		// Take it out and send it as the next normal turn.
		Dictionary item = chat_steer_queue[0];
		const Dictionary removed = host->llm_steer_remove(host->chat_active_id(), 0);
		if (bool(removed.get("ok", false))) {
			item["prompt"] = String(removed.get("prompt", String(item.get("prompt", ""))));
		}
		chat_steer_queue.remove_at(0);
		const bool started = _start_chat_request(String(item.get("prompt", "")), item.get("attachments", Array()),
				String(item.get("input", "")), 0);
		if (!started) {
			chat_steer_queue.insert(0, item);
		}
		last_cards_signature = String();
		last_llm_signature = String();
		_render_chat(host);
		return;
	}
	if (chat_queue.is_empty()) {
		return;
	}
	const Dictionary item = chat_queue[0];
	chat_queue.remove_at(0);
	const bool started = _start_chat_request(String(item.get("prompt", "")), item.get("attachments", Array()),
			String(item.get("input", "")), 0);
	if (!started) {
		chat_queue.insert(0, item);
	}
	last_cards_signature = String();
	last_llm_signature = String();
	_render_chat(host);
}

void AgentDock::_cancel_queued(int p_index) {
	AgentHost *host = AgentHost::get_singleton();
	if (p_index < 0) {
		const int steer_index = -p_index - 1;
		if (host == nullptr || steer_index >= chat_steer_queue.size()) {
			return;
		}
		host->llm_steer_remove(host->chat_active_id(), steer_index);
		chat_steer_queue.remove_at(steer_index);
		last_cards_signature = String();
		last_llm_signature = String();
		_render_chat(host);
		if (chat_status != nullptr) {
			chat_status->set_text(chat_steer_queue.is_empty()
					? TTR("Next-step queue cleared.")
					: vformat(TTR("Next step | %d steering."), chat_steer_queue.size()));
		}
		return;
	}
	if (p_index >= chat_queue.size()) {
		return;
	}
	chat_queue.remove_at(p_index);
	last_cards_signature = String();
	last_llm_signature = String();
	if (host != nullptr) {
		_render_chat(host);
	}
	if (chat_status != nullptr) {
		chat_status->set_text(chat_queue.is_empty()
				? TTR("Queue cleared.")
				: vformat(TTR("Queued | %d waiting."), chat_queue.size()));
	}
}

void AgentDock::_edit_queued(int p_index) {
	AgentHost *host = AgentHost::get_singleton();
	if (p_index < 0) {
		const int steer_index = -p_index - 1;
		if (host == nullptr || steer_index >= chat_steer_queue.size() || chat_input == nullptr) {
			return;
		}
		const Dictionary removed = host->llm_steer_remove(host->chat_active_id(), steer_index);
		if (!bool(removed.get("ok", false))) {
			return;
		}
		chat_steer_queue.remove_at(steer_index);
		chat_input->set_text(String(removed.get("prompt", "")));
		chat_input->grab_focus();
		if (chat_status != nullptr) {
			chat_status->set_text(TTR("Editing a next-step message. Send again to put it back."));
		}
		last_cards_signature = String();
		last_llm_signature = String();
		_render_chat(host);
		return;
	}
	if (p_index >= chat_queue.size() || chat_input == nullptr) {
		return;
	}
	const Dictionary item = chat_queue[p_index];
	chat_queue.remove_at(p_index);
	const String input = String(item.get("input", ""));
	chat_input->set_text(input.is_empty() ? String(item.get("prompt", "")) : input);
	chat_input->grab_focus();
	if (chat_status != nullptr) {
		chat_status->set_text(TTR("Editing a queued message. Send again to put it back."));
	}
	last_cards_signature = String();
	last_llm_signature = String();
	if (host != nullptr) {
		_render_chat(host);
	}
}

void AgentDock::_open_edit_message(int p_index) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || p_index < 0) {
		return;
	}
	if (edit_message_dialog == nullptr) {
		edit_message_dialog = memnew(ConfirmationDialog);
		edit_message_dialog->set_name("EditMessageDialog");
		edit_message_dialog->set_title("Edit and Resend");
		edit_message_dialog->set_ok_button_text("Resend from Here");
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
	const String text = message_content_text(message.get("content", Variant()));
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
			chat_status->set_text(TTR("The edited message cannot be empty."));
		}
		return;
	}
	const Dictionary out = host->llm_fork(String(), edit_message_index, prompt, _composer_attachment_files());
	if (!bool(out.get("ok", false))) {
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(TTR("Resend from here failed: %s: %s"),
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
			chat_status->set_text(vformat(TTR("Retrying the failed step failed: %s: %s"),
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
			chat_status->set_text(vformat(TTR("Retry failed: %s: %s"),
					String(out.get("code", "error")), _error_message_label(String(out.get("message", "")))));
		}
		return;
	}
	if (chat_status != nullptr) {
		chat_status->set_text(TTR("Retried the previous request."));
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
			chat_status->set_text(vformat(TTR("Retrying the tool failed: %s: %s"),
					String(out.get("code", "error")), _error_message_label(String(out.get("message", "")))));
		}
		return;
	}
	if (chat_status != nullptr) {
		chat_status->set_text(TTR("Re-ran the failed tool."));
	}
}

void AgentDock::_open_retry_editor() {
	if (retry_dialog == nullptr || retry_args_edit == nullptr || retry_status == nullptr || card_retry_payload.is_empty()) {
		return;
	}
	retry_call_id = String(card_retry_payload.get("call_id", ""));
	retry_args_edit->set_text(JSON::stringify(card_retry_payload.get("args", Dictionary()), "  "));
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
		retry_status->set_text(TTR("Arguments cannot be empty; use at least {}."));
		return;
	}
	JSON json;
	if (json.parse(raw) != OK) {
		retry_status->set_text(vformat(TTR("Failed to parse arguments: %s"), json.get_error_message()));
		return;
	}
	if (json.get_data().get_type() != Variant::DICTIONARY) {
		retry_status->set_text(TTR("Arguments must be a JSON object value."));
		return;
	}
	const Dictionary edited_args = json.get_data();
	const Dictionary out = host->llm_retry_tool(retry_call_id, edited_args, true);
	if (!bool(out.get("ok", false))) {
		retry_status->set_text(vformat(TTR("Retry failed: %s: %s"),
				String(out.get("code", "error")), _error_message_label(String(out.get("message", "")))));
		return;
	}
	retry_dialog->hide();
	if (chat_status != nullptr) {
		chat_status->set_text(TTR("Re-ran the failed tool with the edited arguments."));
	}
}

void AgentDock::_cancel_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		host->llm_cancel();
		// The cancelled run is already idle, but the panel repaints on the next
		// host event. Without this the Stop button looks ignored and the sliding
		// answer keeps saying Streaming until something else happens.
		last_cards_signature = String();
		last_llm_signature = String();
		_render_chat(host);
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
			chat_status->set_text(vformat(TTR("Failed to create chat: %s"), _error_message_label(String(out.get("message", "")))));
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
			chat_status->set_text(vformat(TTR("Failed to switch chat: %s"), _error_message_label(String(out.get("message", "")))));
		}
		return;
	}
	_close_chat_history();
	_hide_artifact_preview();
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

static String _chat_title_from_list(const Array &p_chats, const String &p_chat_id) {
	for (int i = 0; i < p_chats.size(); i++) {
		if (p_chats[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary chat = p_chats[i];
		if (String(chat.get("id", "")) == p_chat_id) {
			return String(chat.get("title", ""));
		}
	}
	return String();
}

static String _selected_chat_id(AgentHost *p_host, OptionButton *p_chat_select) {
	if (p_host == nullptr || p_chat_select == nullptr) {
		return String();
	}
	const int selected = p_chat_select->get_selected();
	if (selected < 0) {
		return String();
	}
	return String(p_chat_select->get_item_metadata(selected));
}

void AgentDock::_open_rename_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (rename_dialog == nullptr || rename_edit == nullptr) {
		return;
	}
	const String chat_id = _selected_chat_id(host, chat_select);
	if (chat_id.is_empty()) {
		return;
	}
	const Dictionary chats_data = host->llm_chats();
	const Array chats = chats_data.get("chats", Array());
	rename_chat_id = chat_id;
	rename_edit->set_text(_chat_title_from_list(chats, chat_id));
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
			chat_status->set_text(vformat(TTR("Rename failed: %s"), _error_message_label(String(out.get("message", "")))));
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
		chat_status->set_text(vformat(TTR("Chat renamed to %s"), String(out.get("title", ""))));
	}
}

void AgentDock::_open_delete_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (delete_dialog == nullptr) {
		return;
	}
	const String chat_id = _selected_chat_id(host, chat_select);
	if (chat_id.is_empty()) {
		return;
	}
	const Dictionary chats_data = host->llm_chats();
	const Array chats = chats_data.get("chats", Array());
	if (chats.size() <= 1) {
		if (chat_status != nullptr) {
			chat_status->set_text(TTR("Keep at least one chat; create a new chat before deleting this one."));
		}
		return;
	}
	delete_chat_id = chat_id;
	delete_dialog->set_text(vformat(TTR("Delete chat %s? This cannot be undone."), _chat_title_from_list(chats, chat_id)));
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
			chat_status->set_text(vformat(TTR("Delete failed: %s"), _error_message_label(String(out.get("message", "")))));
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
		chat_status->set_text(TTR("Chat deleted."));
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
			chat_status->set_text(TTR("No finished chats to clear."));
		}
		return;
	}
	clear_finished_dialog->set_text(vformat(
			TTR("Delete %d chats that are not running or current? This cannot be undone."), finished));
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
		chat_status->set_text(vformat(TTR("Cleared %d finished chats."), deleted));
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
		chat_status->set_text(vformat(TTR("Approval failed: %s"), _error_message_label(String(out.get("message", "")))));
	}
}

void AgentDock::_reject_chat() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_approve(false, TTR("User rejected this tool call in the agent workbench"));
	if (!bool(out.get("ok", false))) {
		chat_status->set_text(vformat(TTR("Rejection failed: %s"), _error_message_label(String(out.get("message", "")))));
	}
}

void AgentDock::_approve_chat_always() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_approve(true, String(), true, "allow");
	if (!bool(out.get("ok", false))) {
		chat_status->set_text(vformat(TTR("Approval failed: %s"), _error_message_label(String(out.get("message", "")))));
	}
}

void AgentDock::_reject_chat_always() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_approve(false, TTR("User permanently rejected this tool in the agent workbench"), true, "deny");
	if (!bool(out.get("ok", false))) {
		chat_status->set_text(vformat(TTR("Rejection failed: %s"), _error_message_label(String(out.get("message", "")))));
	}
}

void AgentDock::_approve_all_chats() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_approve_all(true);
	if (!bool(out.get("ok", false))) {
		chat_status->set_text(vformat(TTR("Bulk approval failed: %s"), _error_message_label(String(out.get("message", "")))));
	} else {
		chat_status->set_text(vformat(TTR("Approved pending tools in %d chats."), int(out.get("approved", 0))));
	}
}

void AgentDock::_reject_all_chats() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_approve_all(false, TTR("User rejected all pending tools in the agent workbench"));
	if (!bool(out.get("ok", false))) {
		chat_status->set_text(vformat(TTR("Bulk rejection failed: %s"), _error_message_label(String(out.get("message", "")))));
	} else {
		chat_status->set_text(vformat(TTR("Rejected pending tools in %d chats."), int(out.get("rejected", 0))));
	}
}

void AgentDock::_remove_preference() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || preference_list == nullptr) {
		return;
	}
	Vector<int> selected = preference_list->get_selected_items();
	if (selected.is_empty()) {
		chat_status->set_text(TTR("Select a tool preference first."));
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
		chat_status->set_text(vformat(TTR("Failed to remove preference: %s"), _error_message_label(String(out.get("message", "")))));
	} else {
		chat_status->set_text(vformat(TTR("Removed the approval preference for %s."), tool));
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
		chat_status->set_text(vformat(TTR("Failed to clear preferences: %s"), _error_message_label(String(out.get("message", "")))));
	} else {
		chat_status->set_text(vformat(TTR("Cleared %d tool preferences."), int(out.get("removed", 0))));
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
			? vformat(TTR("%d approval preferences in this chat"), keys.size())
			: TTR("No approval preferences in this chat yet."));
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
		summary = TTR("Write");
	} else if (tool.contains("delete") || tool.contains("remove")) {
		summary = TTR("Delete");
	} else if (tool.contains("run") || tool.contains("exec") || tool.contains("build")) {
		summary = TTR("Execute");
	} else {
		summary = tool;
	}
	summary += vformat(TTR(" %d files"), files);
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
		review_manual_toggle->set_text(show ? TTR("Manual Patch (up)") : TTR("Manual Patch (down)"));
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
		empty->set_text(TTR("No changed files"));
		empty->add_theme_font_size_override("font_size", 12);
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
		chip->add_theme_font_size_override("font_size", 12);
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
		const String text = vformat(TTR("[%s] %s\n%s | %s | %d times%s"),
				_resource_kind_label(String(item.get("kind", "file"))), path,
				String(item.get("tool", "")), _resource_action_label(String(item.get("action", "use"))),
				int(item.get("count", 1)), applied ? TTR(" | applied") : String());
		resources_list->add_item(text);
	}
	if (items.is_empty()) {
		resources_status->set_text(TTR("This chat has not touched any files yet."));
	} else {
		resources_status->set_text(vformat(TTR("%d files; double-click to reveal in the file system."), items.size()));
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
		int current_run_written = 0;
		String current_run_first_path;
		String current_run_signature;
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
			const bool in_current_run = !run_resource_baseline.has(path) ||
					int(item.get("count", 1)) > int(run_resource_baseline[path]);
			if (in_current_run) {
				current_run_written++;
				if (current_run_first_path.is_empty()) {
					current_run_first_path = path;
				}
				current_run_signature += vformat(String::utf8("%s|%d;"), path, int(item.get("count", 1)));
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
					vformat(TTR("%s\n%s | %s | %d times | %s"), path,
							String(item.get("tool", "")), _resource_action_label(String(item.get("action", "write"))),
							int(item.get("count", 1)),
							staged ? TTR("Staged") : TTR("Written")));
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
				review_status->set_text(TTR("No pending changes in this chat; applied or reverted files no longer need review."));
			} else if (staged_written == written) {
				review_status->set_text(vformat(TTR("%d files | +%d -%d | changes staged"),
						written, total_added, total_removed));
			} else if (staged_written == 0) {
				review_status->set_text(vformat(TTR("%d files | +%d -%d | written to disk"),
						written, total_added, total_removed));
			} else {
				review_status->set_text(vformat(TTR("%d files | +%d -%d | %d staged / %d written"),
						written, total_added, total_removed, staged_written, written - staged_written));
			}
		}
		if (review_banner_title != nullptr) {
			const Array pending_approvals = p_host->llm_pending_approvals();
			review_banner_title->set_text(pending_approvals.is_empty()
					? TTR("Changes in this chat")
					: vformat(TTR("%d tool calls awaiting approval"), pending_approvals.size()));
		}
		if (review_meta != nullptr) {
			if (written == 0) {
				review_meta->set_text(TTR("No pending changes; this clears after you apply or revert."));
			} else if (staged_written == written) {
				review_meta->set_text(TTR("Changes are staged; they are written to project files only after Apply. Revert discards the staging."));
			} else if (staged_written == 0) {
				review_meta->set_text(TTR("Changes were written directly to project files; Revert tries to restore the previous content and keeps them pending if it cannot."));
			} else {
				review_meta->set_text(TTR("Staged changes are written only after Apply; written changes are already on disk, and Revert tries to restore the previous content."));
			}
		}
		if (review_keep != nullptr) {
			if (written == 0) {
				review_keep->set_text(TTR("Apply 0 files"));
			} else if (staged_written == 0) {
				review_keep->set_text(vformat(TTR("Keep %d written files"), written));
			} else if (staged_written == written) {
				review_keep->set_text(vformat(TTR("Apply %d files"), written));
			} else {
				review_keep->set_text(vformat(TTR("Apply %d staged files"), staged_written));
			}
			review_keep->set_disabled(written == 0);
		}
		if (review_ask != nullptr) {
			review_ask->set_disabled(written == 0);
		}
		_update_review_file_bar();
		if (changes_bar != nullptr) {
			if (current_run_signature != changes_ack_signature) {
				changes_ack_signature = current_run_signature;
				changes_acknowledged = false;
			}
			changes_bar->set_visible(current_run_written > 0 && !changes_acknowledged);
		}
		if (changes_label != nullptr) {
			changes_label->set_text(current_run_written > 0
					? vformat(TTR("%d files pending review"), current_run_written)
					: String());
			changes_label->set_tooltip_text(current_run_written > 0
					? TTR("Files touched by this run; staged changes need Apply, written changes can be kept or reverted")
					: String());
		}
		if (changes_keep != nullptr) {
			changes_keep->set_disabled(current_run_written == 0);
		}
		if (changes_revert != nullptr) {
			changes_revert->set_disabled(current_run_written == 0);
		}
		if (changes_detail != nullptr) {
			String detail;
			if (current_run_written == 1) {
				detail = current_run_first_path.trim_prefix("res://");
			} else if (current_run_written > 1) {
				detail = vformat(TTR("%s and %d more"), current_run_first_path.trim_prefix("res://"), current_run_written);
			}
			if (written > 0 && first_diff_supported) {
				detail += vformat(String::utf8("  +%d −%d"), first_added, first_removed);
			}
			changes_detail->set_text(detail);
			changes_detail->set_tooltip_text(detail);
		}
		if (review_selected != nullptr) {
			review_selected->set_text(written == 0
					? TTR("No changed files")
					: TTR("Select a file to show its path"));
			if (written == 0) {
				review_selected->set_tooltip_text(String());
			}
		}
		if (written == 0 && diff_view != nullptr && !has_pending_diff) {
			diff_view->clear();
			diff_view->append_text(vformat("[center][color=#8f98a6]%s\n%s[/color][/center]",
					TTR("No files have been written in this chat yet."),
					TTR("Select a file above to see the real diff; changes are staged and only written to project files after you apply them.")));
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

void AgentDock::_open_artifact(const String &p_path) {
	if (p_path.is_empty()) {
		return;
	}
	EditorInterface *ei = EditorInterface::get_singleton();
	if (ei == nullptr) {
		return;
	}
	if (chat_status != nullptr) {
		// The confirmation must survive the next poll; otherwise the status line
		// snaps back to the turn numbers before the tab has even opened.
		status_hold_ms = (OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0) + 2500;
	}
	const String extension = p_path.get_extension().to_lower();
	if (extension == "tscn" || extension == "scn") {
		ei->open_scene_from_path(p_path);
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(TTR("Opened scene %s"), p_path));
		}
		return;
	}
	if (extension == "gd" || extension == "cs" || extension == "shader" || extension == "gdshader") {
		const Ref<Resource> resource = ResourceLoader::load(p_path);
		const Ref<Script> script = Ref<Script>(Object::cast_to<Script>(resource.ptr()));
		if (script.is_valid()) {
			ei->edit_script(script, 0, 0, true);
			if (chat_status != nullptr) {
				chat_status->set_text(vformat(TTR("Opened script %s"), p_path));
			}
			return;
		}
	}
	// Text-like artifacts belong in the editor too. Godot's script editor can
	// host TextFile tabs for .txt/.md/.json and other editable text formats, so
	// do not send the user to an external app just because the file is not a
	// .gd script. The OS viewer remains the fallback for images and binaries.
	ScriptEditor *script_editor = ei->get_script_editor();
	DocumentEditorContainer *document_editor = script_editor != nullptr ? script_editor->get_script_container() : nullptr;
	if (document_editor != nullptr && document_editor->can_open_file(p_path)) {
		ei->set_main_screen_editor("Script");
		document_editor->open_file(p_path);
		script_editor->focus_editor();
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(TTR("Opened in editor: %s"), p_path));
		}
		return;
	}
	// Images expand inline in the conversation, so the user never loses the
	// surrounding chat or gets sent to a desktop image viewer.
	if (extension == "png" || extension == "jpg" || extension == "jpeg" || extension == "webp") {
		_show_artifact_preview(p_path);
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(TTR("Previewing %s"), p_path));
		}
		return;
	}
	const String absolute = ProjectSettings::get_singleton()->globalize_path(p_path);
	const Error opened = OS::get_singleton()->shell_open(absolute);
	if (chat_status != nullptr) {
		chat_status->set_text(opened == OK
				? vformat(TTR("Opened %s"), p_path)
				: vformat(TTR("Cannot open %s"), p_path));
	}
}

void AgentDock::_reveal_artifact(const String &p_path) {
	if (p_path.is_empty()) {
		return;
	}
	FileSystemDock *dock = EditorInterface::get_singleton()->get_file_system_dock();
	if (dock == nullptr) {
		if (chat_status != nullptr) {
			chat_status->set_text(TTR("The FileSystem panel is unavailable."));
		}
		return;
	}
	dock->navigate_to_path(p_path);
	if (chat_status != nullptr) {
		chat_status->set_text(vformat(TTR("Revealed %s"), p_path));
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
	_reveal_in_filesystem(path, resources_status);
}

void AgentDock::_select_review_file(int p_index) {
	if (review_files == nullptr || review_selected == nullptr ||
			p_index < 0 || p_index >= review_files->get_item_count()) {
		return;
	}
	Dictionary meta;
	const String path = _review_file_path(review_files, p_index, &meta);
	if (path.is_empty()) {
		review_selected->set_text(TTR("No file selected"));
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
		diff_view->add_text(TTR("No pre-write baseline; new writes record real diffs starting with this version.\n"));
		diff_view->pop();
		return;
	}
	const String path = String(p_meta.get("path", ""));
	const bool before_exists = bool(p_meta.get("before_exists", true));
	const bool after_exists = bool(p_meta.get("after_exists", true));
	if (!before_exists) {
		diff_view->push_color(Color(0.55f, 0.85f, 0.55f));
		diff_view->add_text(TTR("New file\n"));
		diff_view->pop();
	} else if (!after_exists) {
		diff_view->push_color(Color(1.0f, 0.45f, 0.45f));
		diff_view->add_text(TTR("Deleted file\n"));
		diff_view->pop();
	}
	if (!bool(p_meta.get("diff_supported", false))) {
		const String reason = String(p_meta.get("diff_reason", ""));
		diff_view->push_color(kAgentMuted);
		diff_view->add_text(reason == "too_large"
				? TTR("File too large; no line-by-line diff was generated.\n")
				: TTR("Binary file; text diff is not shown.\n"));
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
		diff_view->add_text(TTR("Content is identical to the pre-write version.\n"));
		diff_view->pop();
		return;
	}
	const Array ops = p_meta.get("diff", Array());
	const int max_lines = 300;
	for (int i = 0; i < ops.size(); i++) {
		if (i >= max_lines) {
			diff_view->push_color(kAgentMuted);
			diff_view->add_text(TTR("... diff too long; truncated.\n"));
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

void AgentDock::_review_changes_in_editor() {
	String path;
	if (review_files != nullptr && review_files->get_item_count() > 0) {
		int index = review_files->get_current();
		if (index < 0) {
			index = 0;
		}
		path = _review_file_path(review_files, index);
	}
	if (path.is_empty() && review_selected != nullptr) {
		const String selected_path = review_selected->get_tooltip_text();
		if (selected_path.begins_with("res://")) {
			path = selected_path;
		}
	}
	if (path.is_empty()) {
		if (chat_status != nullptr) {
			chat_status->set_text(TTR("No changed files to locate in the editor yet."));
		}
		return;
	}
	_open_artifact(path);
	if (chat_status != nullptr) {
		chat_status->set_text(TTR("Located the changed file in the editor"));
	}
}

void AgentDock::_view_artifact_in_editor(const String &p_path) {
	if (p_path.is_empty()) {
		_review_changes_in_editor();
		return;
	}
	_open_artifact(p_path);
	if (chat_status != nullptr) {
		chat_status->set_text(TTR("Located the changed file in the editor"));
	}
}

void AgentDock::_open_editor_bottom_panel(const String &p_name) {
	EditorBottomPanel *panel = EditorNode::get_bottom_panel();
	if (panel != nullptr) {
		const String raw = p_name;
		const String translated = TTR(p_name);
		for (int i = 0; i < panel->get_tab_count(); i++) {
			const String title = String(panel->get_tab_title(i)).strip_edges();
			if (title == raw || title == translated || title.find(raw) >= 0 || title.find(translated) >= 0) {
				panel->set_current_tab(i);
				panel->show();
				if (chat_status != nullptr) {
					chat_status->set_text(vformat(TTR("Opened the editor's %s panel."), translated));
				}
				return;
			}
		}
	}
	if (chat_status != nullptr) {
		chat_status->set_text(vformat(TTR("The editor's %s panel is not available."), TTR(p_name)));
	}
}

void AgentDock::_view_output() {
	_open_editor_bottom_panel("Output");
}

void AgentDock::_open_review_file(int p_index) {
	if (review_files == nullptr || review_status == nullptr ||
			p_index < 0 || p_index >= review_files->get_item_count()) {
		return;
	}
	const String path = _review_file_path(review_files, p_index);
	if (path.is_empty()) {
		return;
	}
	_select_review_file(p_index);
	_reveal_in_filesystem(path, review_status);
}

String AgentDock::_subagent_roles_text(const Array &p_roles) const {
	String text;
	for (int i = 0; i < p_roles.size(); i++) {
		if (i > 0) {
			text += " + ";
		}
		text += _role_label(String(p_roles[i]));
	}
	return text.is_empty() ? TTR("Any") : text;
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
		agents_roster->set_text(TTR("Team policy is unavailable; create .agent/team_policy.json at the project root and retry."));
		agents_roster->set_visible(true);
		if (agents_status != nullptr) {
			agents_status->set_text(TTR("Team policy is unavailable."));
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
	const String team_name = String(roster.get("team_name", team_name_for_preset(String(roster.get("preset", "")))));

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
			pending_role = child_roles.is_empty() ? TTR("Member") : _role_label(String(child_roles[0]));
			pending_tool = String(pending_write.get("tool", ""));
			pending_call = String(pending_write.get("call_id", ""));
		}
	}
	if (team_approval_bar != nullptr) {
		team_approval_bar->set_visible(pending_count > 0);
		if (pending_count > 0 && team_approval_status != nullptr) {
			String text = vformat(TTR("Write pending: %s | %s (call %s)"), pending_role, pending_tool, pending_call);
			if (pending_count > 1) {
				text += vformat(TTR(" | %d more"), pending_count - 1);
			}
			team_approval_status->set_text(text);
			team_approval_status->set_tooltip_text(TTR("After you approve or reject, the member continues; the write lands on the next frame."));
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
		state["task"] = String(task.get("display_task", task.get("task", "")));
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
		state["task"] = String(task.get("display_task", task.get("task", "")));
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
			state["task"] = String(child.get("display_task", child.get("task", "")));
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
			card->set_custom_minimum_size(Size2(170, 64));
			card->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			card->set_meta("role", p_role);
			card->set_meta("lead", p_lead);
			card->set_meta("description", p_description);
			VBoxContainer *box = memnew(VBoxContainer);
			box->set_name("CardBody");
			box->add_theme_constant_override("separation", 2);
			card->add_child(box);
			Label *title = memnew(Label);
			title->set_name("RoleName");
			title->set_text(p_label);
			title->set_clip_text(true);
			title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			title->add_theme_font_size_override("font_size", 15);
			box->add_child(title);
			Label *subtitle = memnew(Label);
			subtitle->set_name("RoleStatus");
			subtitle->set_clip_text(true);
			subtitle->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			subtitle->add_theme_font_size_override("font_size", 12);
			box->add_child(subtitle);
			Label *note = memnew(Label);
			note->set_name("RoleTask");
			note->set_clip_text(true);
			note->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			note->add_theme_font_size_override("font_size", 12);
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

			String status_text = TTR("Standby");
			Color status_color = kAgentMuted;
			String detail = String(card->get_meta("description", ""));
			String card_note = detail;
			bool active_state = false;
			if (is_lead) {
				status_text = TTR("Lead");
				status_color = kAgentAccent;
				card_note = TTR("Orchestration | Write approval | Result summary");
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
						status_text = vformat(TTR("Awaiting approval | %s"), String(pending_write.get("tool", "")));
						status_color = Color(1.0f, 0.72f, 0.32f);
					} else if (status == "queued") {
						status_text = TTR("Queued");
						status_color = Color(0.52f, 0.72f, 1.0f);
					} else if (status == "running") {
						status_text = vformat(TTR("Running | %d/%d"), steps, max_steps);
						status_color = kAgentAccent;
					} else if (status == "done") {
						status_text = elapsed_ms >= 100 ? vformat(TTR("Done | %.1f s"), double(elapsed_ms) / 1000.0) : TTR("Done");
						status_color = Color(0.55f, 0.88f, 0.6f);
					} else if (status == "failed" || status == "timeout") {
						status_text = _status_label(status);
						status_color = Color(1.0f, 0.55f, 0.55f);
					} else if (status == "cancelled") {
						status_text = TTR("Cancelled");
						status_color = kAgentMuted;
					} else if (status == "interrupted") {
						status_text = TTR("Interrupted");
						status_color = Color(1.0f, 0.72f, 0.32f);
					}
					detail += vformat(TTR("\nStatus: %s | %d/%d steps | %d tool calls | %.1f s | %d dispatches"),
							_status_label(status), steps, max_steps, tool_calls, double(elapsed_ms) / 1000.0, count);
					if (!pending_write.is_empty()) {
						detail += vformat(TTR("\nAwaiting approval: %s (call %s)"), String(pending_write.get("tool", "")), String(pending_write.get("call_id", "")));
					}
					if (bool(state.get("write_enabled", false))) {
						detail += TTR("\nPermission: controlled write (each write is approved by the lead)");
					} else {
						detail += TTR("\nPermission: read-only");
					}
					const String task = String(state.get("task", "")).strip_edges();
					if (!task.is_empty()) {
						detail += TTR("\nTask: ") + (task.length() > 120 ? task.substr(0, 120) + TTR("...") : task);
						card_note = task.replace("\n", " ");
					}
				} else {
					detail += TTR("\nStatus: standby, not dispatched");
					card_note = TTR("Standby | ") + detail;
				}
			}

			title_label->add_theme_color_override("font_color", is_lead ? kAgentAccent : kAgentText);
			subtitle_label->set_text(status_text);
			subtitle_label->add_theme_color_override("font_color", status_color);
			if (note_label != nullptr) {
				if (card_note.length() > 44) {
					card_note = card_note.substr(0, 44) + TTR("...");
				}
				note_label->set_text(card_note);
				// Idle roles keep a two-line card; only the lead and roles with
				// live state spend a third line on the task summary.
				note_label->set_visible(!card_note.is_empty() && (is_lead || active_state));
			}
			card->set_tooltip_text(detail);
			card->add_theme_style_override("panel",
					_agent_stylebox(is_lead ? _agent_tinted_surface(kAgentAccent, 0.10f) : kAgentPanel,
							is_lead ? kAgentAccent : status_color, 8, 9, 1));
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
		active_header->set_text(vformat(TTR("Team activity | running %d | done %d%s"),
				running_count, done_count, failed_count > 0 ? vformat(TTR(" | failed %d"), failed_count) : String()));
		active_header->add_theme_font_size_override("font_size", 13);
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
				status_text = "Pending approval";
				status_color = kAgentAmber;
			} else if (status == "queued") {
				status_text = TTR("Queued");
				status_color = Color(0.52f, 0.72f, 1.0f);
			} else if (status == "running") {
				status_text = vformat(TTR("Running %d/%d"), steps, max_steps);
				status_color = kAgentAccent;
			} else if (status == "done") {
				status_text = elapsed_ms >= 100
						? vformat(TTR("Done %.1fs"), double(elapsed_ms) / 1000.0)
						: TTR("Done");
				status_color = Color(0.55f, 0.88f, 0.6f);
			} else if (status == "failed" || status == "timeout") {
				status_text = _status_label(status);
				status_color = kAgentRed;
			} else if (status == "cancelled") {
				status_text = TTR("Cancelled");
			} else if (status == "interrupted") {
				status_text = TTR("Interrupted");
				status_color = kAgentAmber;
			} else {
				status_text = status.is_empty() ? TTR("Standby") : _status_label(status);
			}

			String task = String(p_state.get("task", "")).strip_edges().replace("\n", " ");
			const String member_text = String(p_state.get("text", "")).strip_edges();
			if (status == "done" && !member_text.is_empty()) {
				task = _first_content_line(member_text);
			} else {
				task = _team_task_tail(String(p_state.get("task", ""))).replace("\n", " ");
			}
			if (task.length() > 46) {
				task = task.substr(0, 46) + TTR("...");
			}
			if (task.is_empty()) {
				task = String(p_state.get("text", "")).strip_edges().replace("\n", " ");
				if (task.length() > 46) {
					task = task.substr(0, 46) + TTR("...");
				}
			}

			HBoxContainer *row = memnew(HBoxContainer);
			row->set_name("AgentsActiveRow_" + role);
			row->add_theme_constant_override("separation", 4);
			row->set_custom_minimum_size(Size2(0, 20));
			agents_active->add_child(row);

			Label *dot = memnew(Label);
			dot->set_text(String::utf8("●"));
			dot->add_theme_font_size_override("font_size", 12);
			dot->add_theme_color_override("font_color", status_color);
			row->add_child(dot);

			Label *name = memnew(Label);
			name->set_text(label);
			name->set_custom_minimum_size(Size2(64, 0));
			name->set_clip_text(true);
			name->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			name->add_theme_font_size_override("font_size", 13);
			name->add_theme_color_override("font_color", kAgentText);
			row->add_child(name);

			Label *state_label = memnew(Label);
			state_label->set_text(status_text);
			state_label->set_custom_minimum_size(Size2(80, 0));
			state_label->add_theme_font_size_override("font_size", 12);
			state_label->add_theme_color_override("font_color", status_color);
			row->add_child(state_label);

			Label *task_label = memnew(Label);
			task_label->set_text(task);
			task_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			task_label->set_clip_text(true);
			task_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			task_label->add_theme_font_size_override("font_size", 12);
			task_label->add_theme_color_override("font_color", kAgentMuted);
			row->add_child(task_label);
			row->set_tooltip_text(vformat(TTR("%s | %s\nTask: %s\nSteps %d/%d | tools %d | %.1f s"),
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
			empty->set_text(TTR("No running members; ask the project lead to dispatch work in chat, or expand the role catalog."));
			empty->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
			empty->add_theme_font_size_override("font_size", 12);
			empty->add_theme_color_override("font_color", kAgentMuted);
			agents_active->add_child(empty);
		} else if (shown < members.size()) {
			Label *more = memnew(Label);
			more->set_name("AgentsActiveMore");
			more->set_text(vformat(TTR("%d more roles on standby; expand the role catalog to view them"), members.size() - shown));
			more->add_theme_font_size_override("font_size", 12);
			more->add_theme_color_override("font_color", kAgentMuted);
			agents_active->add_child(more);
		}
	}
	if (agents_roster_toggle != nullptr) {
		agents_roster_toggle->set_text(agents_roster_expanded
				? TTR("Collapse roles")
				: vformat(TTR("Role catalog (%d)"), members.size() + 1));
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
		pending_line = vformat(TTR("\nAwaiting approval: %d member writes"), writes_pending);
	}
	String recent_line;
	if (!team_history.is_empty() && team_history[0].get_type() == Variant::DICTIONARY) {
		const Dictionary recent = team_history[0];
		String recent_text = String(recent.get("text", "")).strip_edges().replace("\n", " ");
		if (recent_text.length() > 90) {
			recent_text = recent_text.substr(0, 90) + TTR("...");
		}
		recent_line = vformat(TTR("\nLast: %s | %s%s"),
				String(recent.get("role_label", _role_label(String(recent.get("role", ""))))),
				_status_label(String(recent.get("status", ""))),
				recent_text.is_empty() ? String() : String::utf8(" · ") + recent_text);
	}
	agents_roster->set_text(vformat(TTR("Team: %s | Lead: %s\nMembers (%d): %s%s%s"),
			team_name, lead_label, members.size(),
			member_names.is_empty() ? TTR("None") : member_names, pending_line, recent_line));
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
				? TTR("Collapse roles")
				: TTR("Role catalog"));
	}
}

void AgentDock::_set_team_auto_resume(bool p_enabled) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary result = host->llm_team_auto_resume(host->chat_active_id(), p_enabled);
	if (agents_status != nullptr) {
		agents_status->set_text(_error_message_label(String(result.get("message", p_enabled ? TTR("Auto-resume is on.") : TTR("Auto-resume is off.")))));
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
			agents_status->set_text(TTR("No member writes are awaiting approval."));
		}
		_render_agents_roster(host);
		return;
	}
	const Dictionary out = host->llm_team_approve(
			chat_id, child_id, p_approve,
			p_approve ? String() : TTR("User rejected the member write on the Team page"),
			"user");
	if (bool(out.get("ok", false))) {
		if (agents_status != nullptr) {
			agents_status->set_text(p_approve
					? vformat(TTR("Approved member write | %s; it runs on the next frame."), tool)
					: vformat(TTR("Rejected member write | %s; it will not be written."), tool));
		}
	} else if (agents_status != nullptr) {
		const String code = String(out.get("code", ""));
		agents_status->set_text(code.is_empty()
				? TTR("Write approval failed; refresh the team page and retry.")
				: vformat(TTR("Write approval failed (%s); refresh the team page and retry."), code));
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
			agents_status->set_text(TTR("Summary failed: team policy or chat is unavailable."));
		}
		return;
	}
	agents_view->clear();
	agents_view->add_text(String(result.get("report", "")));
	agents_view->scroll_to_line(0);
	if (agents_status != nullptr) {
		const Dictionary summary = result.get("summary", Dictionary());
		String status_text = vformat(TTR("Team summary | done %d | running %d | queued %d | failed %d"),
				int(summary.get("done", 0)), int(summary.get("running", 0)), int(summary.get("queued", 0)), int(summary.get("failed", 0)));
		const int writes_pending = int(summary.get("writes_pending", 0));
		if (writes_pending > 0) {
			status_text += vformat(TTR(" | pending writes %d"), writes_pending);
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
			agents_report->set_text(TTR("Summary report"));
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
		agents_report->set_text(TTR("Back to members"));
	}
	_render_team_report(host);
}

String AgentDock::_recent_chat_summary(AgentHost *p_host) const {
	if (p_host == nullptr) {
		return TTR("This chat has no messages yet.");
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
		return TTR("This chat has no messages yet.");
	}
	String summary;
	if (!user_text.is_empty()) {
		summary += TTR("User: ") + _shorten(user_text.replace("\n", " "), 32);
	}
	if (!assistant_text.is_empty()) {
		if (!summary.is_empty()) {
			summary += "\n";
		}
		summary += TTR("Agent: ") + _shorten(assistant_text.replace("\n", " "), 90);
	}
	return summary;
}

void AgentDock::_open_workbench() {
	if (workbench_surface == nullptr || team_overlay == nullptr) {
		return;
	}
	_close_card_details();
	_hide_artifact_preview();
	_close_chat_history();
	team_overlay->set_visible(true);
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
	if (workbench_surface == nullptr) {
		return;
	}
	workbench_surface->set_visible(false);
	if (team_overlay != nullptr) {
		team_overlay->set_visible(false);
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
	workbench_row_details->set_title(p_title.is_empty() ? TTR("Workbench details") : p_title);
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
		_show_workbench_row_details(TTR("Queued task"), workbench_queue_menu_payload);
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
			chat_status->set_text(p_id == 3 ? TTR("Queued task cancelled.")
					: (p_id == 1 ? TTR("Queued task moved up.") : TTR("Queued task moved down.")));
		} else if (!out.is_empty()) {
			chat_status->set_text(vformat(TTR("Queue operation failed: %s"),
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
				? TTR("The member pauses after the current step.")
				: vformat(TTR("Failed to pause member: %s"), _error_message_label(String(out.get("message", "")))));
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
				? TTR("Member resumed.")
				: vformat(TTR("Failed to resume member: %s"), _error_message_label(String(out.get("message", "")))));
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
			chat_status->set_text(TTR("Stopped the current task of one team member."));
		}
	} else if (chat_status != nullptr) {
		chat_status->set_text(vformat(TTR("Failed to stop member: %s"),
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
			badge = vformat(TTR("%d members running"), running);
		} else if (paused > 0) {
			badge = vformat(TTR("%d members paused"), paused);
		} else if (!queue.is_empty()) {
			badge = vformat(TTR("Standby | queued %d"), queue.size());
		} else {
			badge = TTR("Standby");
		}
		if (paused > 0 && running > 0) {
			badge += vformat(TTR(" | %d paused"), paused);
		}
		if (approvals > 0) {
			badge += vformat(TTR(" | %d awaiting approval"), approvals);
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
				detail = vformat(TTR("%d tasks awaiting approval"), approvals);
			} else if (task_total > 0) {
				detail = vformat(TTR("%d/%d steps"), task_done, task_total);
			}
			workbench_subtitle->set_text(detail.is_empty() ? task_title : task_title + String::utf8(" · ") + detail);
		} else if (members.is_empty() && queue.is_empty()) {
			workbench_subtitle->set_text(TTR("Team, task, and activity form one vertical work line."));
		} else {
			workbench_subtitle->set_text(vformat(TTR("%d roles | running %d | queued %d"),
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
				workbench_task_title->set_text(TTR("Current task"));
			}
			workbench_task_status->set_text(TTR("No task plan yet"));
			workbench_task_log->add_text(TTR("After the agent calls task.plan, the current task and steps appear here.\n"));
			if (workbench_task_steps != nullptr) {
				workbench_task_steps->set_visible(false);
			}
			workbench_next_suggestion = TTR("Plan this task first, then start executing.");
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
			workbench_task_status->set_text(vformat(TTR("%s | %d/%d steps"),
					_status_label(state), done_steps, steps.size()));
			if (workbench_task_progress != nullptr) {
				workbench_task_progress->set_visible(!steps.is_empty());
				workbench_task_progress->set_max(MAX(1, steps.size()));
				workbench_task_progress->set_value(done_steps);
			}
			if (workbench_task_steps != nullptr) {
				workbench_task_steps->set_visible(!steps.is_empty());
				workbench_task_steps->set_text(workbench_task_steps_expanded ? "Collapse" : "Steps");
			}
			if (workbench_task_title != nullptr) {
				const String task_title_text = String(task.get("title", TTR("Untitled task"))).strip_edges();
				workbench_task_title->set_text(task_title_text.is_empty() ? TTR("Current task") : task_title_text);
			}
			if (!workbench_task_steps_expanded) {
				workbench_task_log->push_color(kAgentMuted);
				if (!next_id.is_empty()) {
					workbench_task_log->add_text(vformat(TTR("Next: %s  %s\n"), next_id, next_intent));
				} else {
					workbench_task_log->add_text(TTR("All steps are complete\n"));
				}
				workbench_task_log->pop();
				workbench_task_log->push_color(Color(kAgentMuted, 0.9f));
				workbench_task_log->add_text(vformat(TTR("%d steps | %d done\n"), steps.size(), done_steps));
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
				workbench_next_suggestion = TTR("Continue with the next step: ") + next_intent;
			} else {
				workbench_next_suggestion = TTR("This task is complete; review the result and suggest the next step.");
			}
		}
	}

	if (workbench_team_status != nullptr && workbench_team_log != nullptr) {
		workbench_team_status->set_text(paused > 0
				? vformat(TTR("%d running | %d paused"), running, paused)
				: vformat(TTR("%d running"), running));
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
				workbench_team_log->add_text(TTR("Queue is paused; turn on auto-resume to start.\n"));
			} else if (!queue.is_empty()) {
				workbench_team_log->add_text(TTR("Claiming a queued task...\n"));
			} else {
				workbench_team_log->add_text(TTR("No members are running.\n"));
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
					workbench_team_log->add_text(TTR("Available roles: ") + names + "\n");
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
				const String role_label = String(role_labels.get(role, role.is_empty() ? TTR("Member") : role));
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
				glyph->add_theme_font_size_override("font_size", 12);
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
				name->add_theme_font_size_override("font_size", 13);
				name->add_theme_color_override("font_color", kAgentText);
				member_head->add_child(name);
				Label *state = memnew(Label);
				state->set_name(vformat("WorkbenchMemberState%d", i + 1));
				state->set_text(_status_label(status));
				state->add_theme_font_size_override("font_size", 12);
				state->add_theme_color_override("font_color", _task_state_color(status));
				member_head->add_child(state);
				Button *detail = memnew(Button);
				detail->set_name(vformat("WorkbenchMemberDetail%d", i + 1));
				detail->set_text(TTR("Details"));
				detail->set_flat(true);
				detail->set_focus_mode(Control::FOCUS_ALL);
				detail->set_tooltip_text(TTR("View member task, steps, and recent output"));
				detail->add_theme_font_size_override("font_size", 12);
				detail->add_theme_color_override("font_color", kAgentMuted);
				detail->connect("pressed", callable_mp(this, &AgentDock::_show_workbench_row_details)
						.bind(TTR("Member details"), JSON::stringify(member)));
				member_head->add_child(detail);
				if (status == "running") {
					Button *pause = memnew(Button);
					pause->set_name(vformat("WorkbenchMemberPause%d", i + 1));
					pause->set_text(TTR("Pause"));
					pause->set_flat(true);
					pause->set_focus_mode(Control::FOCUS_ALL);
					pause->set_tooltip_text(TTR("Pause after the current step without losing the chat or step progress"));
					pause->add_theme_font_size_override("font_size", 12);
					pause->add_theme_color_override("font_color", Color(0.96f, 0.72f, 0.3f));
					pause->connect("pressed", callable_mp(this, &AgentDock::_pause_workbench_member)
							.bind(String(member.get("child_id", ""))));
					member_head->add_child(pause);
				} else if (status == "paused") {
					Button *resume = memnew(Button);
					resume->set_name(vformat("WorkbenchMemberResume%d", i + 1));
					resume->set_text(TTR("Resume"));
					resume->set_flat(true);
					resume->set_focus_mode(Control::FOCUS_ALL);
					resume->set_tooltip_text(TTR("Resume from the paused step"));
					resume->add_theme_font_size_override("font_size", 12);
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
					stop->set_tooltip_text(TTR("Stop this member's current task"));
					stop->add_theme_font_size_override("font_size", 12);
					stop->add_theme_color_override("font_color", Color(1.0f, 0.55f, 0.55f));
					stop->connect("pressed", callable_mp(this, &AgentDock::_stop_workbench_member).bind(String(member.get("child_id", ""))));
					member_head->add_child(stop);
				}

				Label *task_label = memnew(Label);
				task_label->set_text(_shorten(String(member.get("task", "")).strip_edges(), 80));
				task_label->set_clip_text(true);
				task_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				task_label->add_theme_font_size_override("font_size", 12);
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
		workbench_queue_status->set_text(vformat(TTR("Queued %d"), queue.size()));
		workbench_queue_log->clear();
		if (workbench_queue_all != nullptr) {
			workbench_queue_all->set_visible(queue.size() > 4);
			workbench_queue_all->set_text(workbench_queue_expanded ? "Collapse" : "View all");
		}
		reset_rows(workbench_queue_rows);
		if (queue.is_empty()) {
			workbench_queue_log->add_text(TTR("No queued tasks.\n"));
		} else {
			const int queue_limit = workbench_queue_expanded ? queue.size() : MIN(4, queue.size());
			for (int i = 0; i < queue_limit; i++) {
				if (queue[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary item = queue[i];
				const String role = String(item.get("role_label", item.get("role", TTR("Member"))));
				const String task_text = _shorten(String(item.get("task", "")).strip_edges(), 120);
				const uint64_t queued_ms = uint64_t(item.get("queued_ms", item.get("created_ms", 0)));
				const String wait = _elapsed_label(queued_ms);
				workbench_queue_log->add_text(vformat(TTR("- %s\n  %s%s | queued%s\n"), task_text, role,
						int(item.get("resume_count", 0)) > 0 ? TTR(" (resumed after restart)") : String(),
						wait.is_empty() ? String() : String::utf8(" ") + wait));

				if (workbench_queue_rows == nullptr) {
					continue;
				}
				Button *row = memnew(Button);
				row->set_name(vformat("WorkbenchQueueRow%d", i + 1));
				row->set_flat(true);
				row->set_focus_mode(Control::FOCUS_ALL);
				row->set_custom_minimum_size(Size2(0, 38));
				row->set_tooltip_text(TTR("Click for task details; right-click for queue actions"));
				row->connect("pressed", callable_mp(this, &AgentDock::_show_workbench_row_details).bind(TTR("Queued task"), JSON::stringify(item)));
				row->connect("gui_input", callable_mp(this, &AgentDock::_on_workbench_queue_row_input).bind(item, row));
				workbench_queue_rows->add_child(row);

				HBoxContainer *line = _make_workbench_row_line(row);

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
				task_label->add_theme_font_size_override("font_size", 13);
				task_label->add_theme_color_override("font_color", kAgentText);
				body->add_child(task_label);

				Label *meta = memnew(Label);
				meta->set_text(vformat(TTR("%s | queued%s"), role,
						int(item.get("resume_count", 0)) > 0 ? TTR(" | resumed after restart") : String()));
				meta->set_clip_text(true);
				meta->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				meta->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				meta->add_theme_font_size_override("font_size", 12);
				meta->add_theme_color_override("font_color", kAgentMuted);
				body->add_child(meta);

				Label *time_label = memnew(Label);
				time_label->set_name(vformat("WorkbenchQueueTime%d", i + 1));
				time_label->set_text(wait.is_empty() ? TTR("Just now") : wait);
				time_label->set_custom_minimum_size(Size2(46, 0));
				time_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
				time_label->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				time_label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				time_label->add_theme_font_size_override("font_size", 12);
				time_label->add_theme_color_override("font_color", kAgentMuted);
				line->add_child(time_label);
				row->set_meta("then_ms", int64_t(queued_ms));
				row->set_meta("time_label", row->get_path_to(time_label));
			}
		}
	}

	if (workbench_activity_status != nullptr && workbench_activity_log != nullptr) {
		const Array recent_calls = p_host->get_recent_calls(12, chat_id);
		workbench_activity_status->set_text(vformat(TTR("Last %d calls"), recent_calls.size()));
		workbench_activity_log->clear();
		if (workbench_activity_all != nullptr) {
			workbench_activity_all->set_visible(recent_calls.size() > 3);
			workbench_activity_all->set_text(workbench_activity_expanded ? "Collapse" : "View all");
		}
		reset_rows(workbench_activity_rows);
		if (recent_calls.is_empty()) {
			workbench_activity_log->add_text(TTR("No tool calls yet.\n"));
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
				const String result_text = ok ? TTR("Success") : _status_label(String(call.get("code", "failed")));
				workbench_activity_log->push_color(ok ? Color(0.55f, 0.86f, 0.6f) : Color(1.0f, 0.55f, 0.55f));
				workbench_activity_log->add_text(vformat(TTR("%s %s | %s | %d ms%s\n"),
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
				row->set_tooltip_text(TTR("Click for call details"));
				row->connect("pressed", callable_mp(this, &AgentDock::_show_workbench_row_details).bind(TTR("Tool call details"), JSON::stringify(call)));
				workbench_activity_rows->add_child(row);

				HBoxContainer *line = _make_workbench_row_line(row);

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
				text->set_text(vformat(TTR("%s | %s | %d ms"), tool_name, result_text, int64_t(call.get("elapsed_ms", 0))));
				text->set_clip_text(true);
				text->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				text->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				text->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				text->add_theme_font_size_override("font_size", 13);
				text->add_theme_color_override("font_color", kAgentText);
				line->add_child(text);

				Label *time_label = memnew(Label);
				time_label->set_name(vformat("WorkbenchActivityTime%d", i + 1));
				time_label->set_text(ago.is_empty() ? TTR("Just now") : ago);
				time_label->set_custom_minimum_size(Size2(46, 0));
				time_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
				time_label->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
				time_label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
				time_label->add_theme_font_size_override("font_size", 12);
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
			workbench_next_log->add_text(TTR("No clear next step right now.\n"));
		} else {
			workbench_next_log->add_text(workbench_next_suggestion + "\n");
		}
	}
	if (workbench_next_action != nullptr) {
		workbench_next_action->set_visible(!workbench_next_suggestion.strip_edges().is_empty());
	}
	if (workbench_footer_hint != nullptr) {
		if (members.is_empty() && queue.is_empty()) {
			workbench_footer_hint->set_text(TTR("Team state comes from the current chat; return to chat to add more goals."));
		} else {
			workbench_footer_hint->set_text(vformat(TTR("Running %d | paused %d | queued %d | auto-resume %s"),
					running, paused, queue.size(),
					bool(roster.get("auto_resume", true)) ? TTR("On") : TTR("Off")));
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
			label->set_text(text.is_empty() ? TTR("Just now") : text);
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
		workbench_context_text->set_text(TTR("Recent chat | ") + summary);
		workbench_context_text->set_tooltip_text(TTR("Recent chat\n") + summary);
		// An empty session only needs one line; a real exchange gets the
		// three-line card so the agent's conclusion stays visible.
		workbench_context_text->set_custom_minimum_size(Size2(0, summary.begins_with(TTR("Current chat")) ? 18 : 52));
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
			String badge = vformat(TTR("Team %d | running %d"), members.size(), running);
			if (!queue.is_empty()) {
				badge += vformat(TTR(" | queued %d"), queue.size());
			}
			chat_team_badge->set_text(badge);
			chat_team_badge->set_tooltip_text(vformat(
					TTR("Team %d people | running %d | queued %d | auto-resume %s\nClick to open the team workbench"),
					members.size(), running, queue.size(),
					bool(roster.get("auto_resume", true)) ? TTR("On") : TTR("Off")));
			chat_team_badge->set_visible(true);
		}
	}
}

void AgentDock::_render_subagents(AgentHost *p_host) {
	if (agents_list == nullptr || agents_status == nullptr || agents_view == nullptr) {
		return;
	}
	_render_agents_roster(p_host);
	_refresh_chat_jobs(p_host);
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
		agents_report->set_text(report_mode ? TTR("Back to members") : TTR("Summary report"));
	}
	const String signature = JSON::stringify(items) + "|q" + JSON::stringify(team_queue) + (auto_resume ? "|a1" : "|a0");
	if (items.is_empty()) {
		const Dictionary lead = roster.get("lead", Dictionary());
		const String lead_label = String(lead.get("label", TTR("Lead")));
		const Array history = team_history;
		const Array queue = team_queue;
		if (agents_report_pinned && !history.is_empty()) {
			agents_status->set_text(vformat(TTR("History | %d team tasks (kept across restarts)"), history.size()));
			agents_list->set_visible(false);
			agents_list->set_custom_minimum_size(Size2(0, 0));
			if (agents_report != nullptr) {
				agents_report->set_disabled(false);
				agents_report->set_visible(true);
				agents_report->set_text(TTR("Back to members"));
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
				? vformat(TTR("No running team members | waiting for %s to assign work"), lead_label)
				: vformat(TTR("No running team members | %d queued"), queue.size());
		if (!history.is_empty()) {
			status_text += vformat(TTR(" | history %d (kept across restarts)"), history.size());
		}
		status_text += auto_resume ? TTR(" | auto-resume on") : TTR(" | auto-resume off");
		agents_status->set_text(status_text);
		selected_subagent_id = String();
		agents_report_pinned = false;
		agents_list->set_visible(false);
		agents_list->set_custom_minimum_size(Size2(0, 0));
		agents_view->clear();
		agents_view->add_text(vformat(TTR("After %s calls agent.team to form a team, members appear here.\nMembers have separate contexts and are read-only by default; the lead can grant controlled writes per task, and every write pauses for approval.\n"), lead_label));
		if (!queue.is_empty()) {
			agents_view->add_text(TTR("\nTask Queue (kept across restarts)\n"));
			for (int i = 0; i < queue.size() && i < 8; i++) {
				if (queue[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary task = queue[i];
				String task_text = String(task.get("task", "")).strip_edges();
				if (task_text.length() > 220) {
					task_text = task_text.substr(0, 220) + TTR("...");
				}
				agents_view->add_text(vformat(TTR("- %s | queued %s\n  Task: %s\n"),
						String(task.get("role_label", _role_label(String(task.get("role", ""))))),
						int(task.get("resume_count", 0)) > 0 ? TTR(" (resumed after restart)") : String(),
						task_text));
			}
		}
		if (!history.is_empty()) {
			agents_view->add_text(TTR("\nRecent Team History (kept across restarts)\n"));
			for (int i = 0; i < history.size() && i < 8; i++) {
				if (history[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary task = history[i];
				String task_text = String(task.get("task", "")).strip_edges();
				if (task_text.length() > 220) {
					task_text = task_text.substr(0, 220) + TTR("...");
				}
				String result = String(task.get("text", "")).strip_edges();
				if (result.length() > 360) {
					result = result.substr(0, 360) + TTR("...");
				}
				agents_view->add_text(vformat(TTR("- %s | %s\n  Task: %s\n%s\n"),
						String(task.get("role_label", _role_label(String(task.get("role", ""))))),
						_status_label(String(task.get("status", ""))),
						task_text,
						result.is_empty() ? String() : TTR("  Result: ") + result));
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
		const String line = indent + vformat(TTR("Member %d | %s | %s%s | %d/%d steps | %d tool calls"),
				i + 1, _status_label(status), _subagent_roles_text(item.get("roles", Array())),
				pending_write ? TTR(" | waiting for approval") : (write_enabled ? TTR(" | controlled write") : TTR(" | read-only")),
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
	const String history_word = (running == 0 && team_queue.is_empty()) ? TTR("History") : TTR("Tasks");
	String status_text = vformat(TTR("Dispatched %d | running %d | queued %d | %s %d | auto-resume %s"),
			subagent_items.size(), running, team_queue.size(), history_word, team_history.size(), auto_resume ? TTR("On") : TTR("Off"));
	if (pending_writes > 0) {
		status_text += vformat(TTR(" | %d writes waiting for approval"), pending_writes);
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
		task = task.substr(0, 600) + TTR("...");
	}
	String result = String(item.get("text", ""));
	if (result.length() > 1200) {
		result = result.substr(0, 1200) + TTR("...");
	}
	const String error = String(item.get("error", ""));
	String member_id = selected_subagent_id;
	if (member_id.length() > 8) {
		member_id = member_id.substr(0, 8);
	}
	agents_view->clear();
	agents_view->add_text(vformat(TTR("Team member %s\nStatus %s | role %s | %s\nSteps %d/%d | tool calls %d | %.1f s\n\nTask\n%s\n\nResult\n%s\n"),
			member_id, _status_label(status), roles,
			bool(item.get("write_enabled", false)) ? TTR("Controlled Write") : TTR("Read-only"),
			steps, max_steps, tool_calls, double(elapsed_ms) / 1000.0,
			task, result.is_empty() ? TTR("(no result yet)") : result));
	const Dictionary pending_write = item.get("pending_write", Dictionary());
	if (!pending_write.is_empty()) {
		agents_view->add_text(vformat(TTR("\nWaiting for approval\nTool %s | call %s\n%s\nThe lead must run agent.team action=approve before it executes.\n"),
				String(pending_write.get("tool", "")), String(pending_write.get("call_id", "")),
				JSON::stringify(pending_write.get("args", Dictionary()), "  ")));
	}
	if (!error.is_empty()) {
		agents_view->add_text(TTR("\nError\n") + _error_message_label(error) + "\n");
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
			host->chat_active_id(), selected_subagent_id, TTR("Cancelled in the agent workbench"));
	if (!bool(result.get("ok", false))) {
		if (agents_status != nullptr) {
			agents_status->set_text(vformat(TTR("Cancel failed: %s"), _error_message_label(String(result.get("message", "unknown")))));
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
		const String chat_title = String(item.get("title", "New Chat")).strip_edges();
		const String tool = String(item.get("tool", "?"));
		const String args = _shorten(JSON::stringify(item.get("args", Dictionary())), 96);
		const int timeout_ms = int(item.get("expires_in_ms", 0));
		const String expiry = timeout_ms > 0
				? vformat(TTR("valid for %d seconds"), MAX(1, (timeout_ms + 999) / 1000))
				: String();
		const int index = approval_tray_list->add_item(
				vformat(String::utf8("%s · %s · %s"), _shorten(chat_title, 34), tool, args));
		approval_tray_list->set_item_metadata(index, chat_id);
		approval_tray_list->set_item_tooltip(index,
				vformat(TTR("%s\nTool: %s\nArguments: %s\nCall: %s\nValid: %s; denied automatically on timeout"),
						chat_title, tool, args, String(item.get("call_id", "")),
						expiry.is_empty() ? TTR("Not set") : expiry));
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
			? vformat(agent_prompt("%d 个会话等待批准；允许/拒绝不会切换当前会话；超时自动拒绝。", "%d chats are waiting for approval; allow/deny does not switch chats; denied automatically on timeout."), count)
			: TTR("No calls waiting for approval."));
}

void AgentDock::_approve_selected_approval() {
	AgentHost *host = AgentHost::get_singleton();
	const String chat_id = _selected_approval_chat();
	if (host == nullptr || chat_id.is_empty()) {
		return;
	}
	const Dictionary out = host->llm_approve_chat(chat_id, true);
	if (!bool(out.get("ok", false))) {
		approval_tray_status->set_text(vformat(TTR("Approval failed: %s"), _error_message_label(String(out.get("message", "")))));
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
	const Dictionary out = host->llm_approve_chat(chat_id, false, TTR("User rejected this tool call in the approval inbox"));
	if (!bool(out.get("ok", false))) {
		approval_tray_status->set_text(vformat(TTR("Rejection failed: %s"), _error_message_label(String(out.get("message", "")))));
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
		approval_tray_status->set_text(vformat(TTR("Failed to switch chat: %s"), _error_message_label(String(out.get("message", "")))));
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
		context_status->set_text(vformat(TTR("Context unavailable: %s"), _error_message_label(String(context.get("message", "")))));
		return;
	}
	const int budget = int(context.get("budget_tokens", 0));
	const int used = int(context.get("used_tokens", 0));
	const int history_messages = int(context.get("history_messages", 0));
	const int used_messages = int(context.get("used_messages", 0));
	const int dropped = int(context.get("dropped_messages", 0));
	if (used <= 0) {
		context_status->set_text(vformat(TTR("Budget %d tokens | %d history entries | waiting for the first request"), budget, history_messages));
	} else {
		context_status->set_text(vformat(TTR("Budget %d tokens | used about %d | messages %d/%d | dropped %d"),
				budget, used, used_messages, history_messages, dropped));
	}
	context_view->add_text(vformat(TTR("System prompt and project snapshot: about %d tokens\n"), int(context.get("system_tokens", 0))));
	const Dictionary ambient = context.get("ambient", Dictionary());
	if (!ambient.is_empty()) {
		const Array selected_nodes = ambient.get("selected_nodes", Array());
		const String open_script = String(ambient.get("open_script", ""));
		const Array recent_scenes = ambient.get("recent_scenes", Array());
		if (!selected_nodes.is_empty() || !open_script.is_empty() || !recent_scenes.is_empty()) {
			context_view->push_color(Color(0.7f, 0.85f, 1.0f));
			context_view->add_text(TTR("Editor Context\n"));
			context_view->pop();
			for (int i = 0; i < selected_nodes.size(); i++) {
				if (selected_nodes[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary item = selected_nodes[i];
				context_view->add_text(vformat(TTR("  | selected %s (%s)\n"),
						String(item.get("path", "?")), String(item.get("type", "?"))));
			}
			if (int(ambient.get("selected_count", 0)) > selected_nodes.size()) {
				context_view->add_text(vformat(TTR("  | %d more selected nodes not expanded\n"),
						int(ambient.get("selected_count", 0)) - selected_nodes.size()));
			}
			if (!open_script.is_empty()) {
				context_view->add_text(vformat(TTR("  | current script %s\n"), open_script));
			}
			if (!recent_scenes.is_empty()) {
				context_view->add_text(vformat(TTR("  | recent scene %s\n"), String(recent_scenes[0])));
			}
		}
		context_view->push_color(Color(0.7f, 0.85f, 1.0f));
		context_view->add_text(TTR("Project Snapshot\n"));
		context_view->pop();
		context_view->add_text(_shorten(JSON::stringify(ambient), 1600) + "\n");
	}
	const Array reasons = context.get("reasons", Array());
	if (!reasons.is_empty()) {
		context_view->push_color(Color(1.0f, 0.82f, 0.45f));
		context_view->add_text(TTR("Truncation Reasons\n"));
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
		context_view->add_text(TTR("Some content was truncated this round; the model saw a shortened version.\n"));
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
		provider_env_hint->set_text(TTR("The key is stored only on this machine; local services can enable the option below."));
	} else {
		provider_api_style_select->set_disabled(true);
		provider_api_style_select->select(provider->api_style == "anthropic" ? 1 : 0);
		provider_endpoint_edit->set_text(llm_endpoint_base(provider->endpoint));
		provider_key_required_check->set_visible(false);
		provider_env_hint->set_text(provider->key_env.is_empty()
				? TTR("Local service; no API key needed.")
				: vformat(TTR("You can also provide it with the environment variable %s."), provider->key_env));
	}
	if (provider != nullptr) {
		provider_key_edit->set_placeholder(provider->key_env.is_empty()
				? TTR("Local service does not need a key")
				: vformat(TTR("Leave empty to use the environment variable %s"), provider->key_env));
	} else {
		provider_key_edit->set_placeholder(TTR("Paste the API key; local services can enable the option below"));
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
	provider_model_status->set_text(vformat(TTR("Current model: %s"), model));
	if (default_model_label != nullptr) {
		default_model_label->set_text(model);
	}
	provider_model_list->select(p_index);
	_rebuild_provider_model_rows(model);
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
		provider_key_edit->set_placeholder(TTR("Paste the API key; local services can enable the option below"));
		provider_env_hint->set_text(TTR("The key is stored only on this machine; local services can enable the option below."));
	} else {
		provider_api_style_select->set_disabled(true);
		provider_api_style_select->select(provider->api_style == "anthropic" ? 1 : 0);
		provider_key_required_check->set_visible(false);
		provider_key_required_check->set_pressed(false);
		provider_key_edit->set_editable(true);
		provider_key_edit->set_placeholder(provider->key_env.is_empty()
				? TTR("Local service does not need a key")
				: vformat(TTR("Leave empty to use the environment variable %s"), provider->key_env));
		provider_env_hint->set_text(provider->key_env.is_empty()
				? TTR("Local service; no API key needed.")
				: vformat(TTR("You can also provide it with the environment variable %s."), provider->key_env));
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
		default_model_label->set_text(model.is_empty() ? TTR("Not configured") : model);
		default_model_label->set_tooltip_text(model.is_empty()
				? TTR("No default model yet; open Manage Models to choose or enter an id")
				: vformat(TTR("Default model: %s\nChats can switch models per conversation"), model));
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
			provider_model_status->set_text(vformat(TTR("Current model: %s"), selected));
		}
	} else {
		provider_model_list->deselect_all();
		if (provider_new_model_edit != nullptr) {
			provider_new_model_edit->set_text(String());
		}
		if (provider_model_status != nullptr) {
			provider_model_status->set_text(provider != nullptr
					? vformat(TTR("Default model: %s; you can also enter an id outside the catalog."), provider->default_model)
					: TTR("Custom endpoint: enter a model id directly, or fetch models first."));
		}
	}
	_rebuild_provider_model_rows(selected);
}

void AgentDock::_rebuild_provider_model_rows(const String &p_selected) {
	if (provider_model_rows_box == nullptr || provider_model_list == nullptr) {
		return;
	}
	while (provider_model_rows_box->get_child_count() > 0) {
		Node *child = provider_model_rows_box->get_child(0);
		provider_model_rows_box->remove_child(child);
		child->queue_free();
	}
	for (int i = 0; i < provider_model_list->get_item_count(); i++) {
		const String model = provider_model_list->get_item_text(i);
		const bool selected = model == p_selected;
		Button *row = _make_agent_menu_model_row(model, selected);
		row->set_name("LLMModelRow" + itos(i));
		row->connect("pressed", callable_mp(this, &AgentDock::_on_provider_model_selected).bind(i));
		provider_model_rows_box->add_child(row);
	}
}

void AgentDock::_rebuild_profile_rows() {
	if (profiles_rows_box == nullptr) {
		return;
	}
	while (profiles_rows_box->get_child_count() > 0) {
		Node *child = profiles_rows_box->get_child(0);
		profiles_rows_box->remove_child(child);
		child->queue_free();
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary info = host->llm_providers();
	const Array routes = info.get("routes", Array());
	const String active = String(info.get("active", String())).strip_edges();
	if (routes.is_empty()) {
		Label *empty = memnew(Label);
		empty->set_name("LLMProfilesEmpty");
		empty->set_text(TTR("No providers saved yet; add one below or keep using the form underneath."));
		empty->add_theme_font_size_override("font_size", 12);
		empty->add_theme_color_override("font_color", kAgentMuted);
		profiles_rows_box->add_child(empty);
		return;
	}
	for (int i = 0; i < routes.size(); i++) {
		if (routes[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary route = routes[i];
		const String route_id = String(route.get("route", "")).strip_edges();
		if (route_id.is_empty()) {
			continue;
		}
		const bool routable = bool(route.get("routable", false));
		const bool is_active = route_id == active;
		Button *row = memnew(Button);
		row->set_name("LLMProfileRow" + itos(i));
		row->set_flat(false);
		// A narrow-string "·" would render as Â·; keep the separator UTF-8.
		const String marker = is_active ? String::utf8("● ") : String();
		const String separator = String::utf8("  ·  ");
		row->set_text(marker + String(route.get("display_name", route_id)) + separator + route_id);
		row->set_tooltip_text(routable ? String(route.get("endpoint", "")) : String(route.get("reason", "")));
		row->add_theme_style_override("normal", _agent_menu_row_style(is_active ? Color(1, 1, 1, 0.04f) : Color(0, 0, 0, 0)));
		row->add_theme_style_override("hover", _agent_menu_row_style(Color(1, 1, 1, 0.065f)));
		row->add_theme_style_override("pressed", _agent_menu_row_style(Color(1, 1, 1, 0.10f)));
		row->set_custom_minimum_size(Size2(0, 32));
		row->set_text_alignment(HORIZONTAL_ALIGNMENT_LEFT);
		if (!routable) {
			row->add_theme_color_override("font_color", Color(1.0f, 0.72f, 0.45f));
		}
		row->connect("pressed", callable_mp(this, &AgentDock::_on_profile_row_pressed).bind(route_id));
		profiles_rows_box->add_child(row);
	}
}

void AgentDock::_fill_profile_form(const String &p_route) {
	profile_editing_route = p_route;
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	if (p_route.is_empty()) {
		if (profile_route_edit != nullptr) {
			profile_route_edit->set_text(String());
			profile_route_edit->set_editable(true);
		}
		if (profile_name_edit != nullptr) {
			profile_name_edit->set_text(String());
		}
		if (profile_endpoint_edit != nullptr) {
			profile_endpoint_edit->set_text(String());
		}
		if (profile_style_select != nullptr) {
			profile_style_select->select(0);
		}
		if (profile_key_edit != nullptr) {
			profile_key_edit->set_text(String());
		}
		if (profile_model_edit != nullptr) {
			profile_model_edit->set_text(String());
		}
		if (profile_delete_button != nullptr) {
			profile_delete_button->set_visible(false);
		}
		return;
	}
	const Dictionary status = host->llm_route_status(p_route);
	if (!bool(status.get("ok", false))) {
		return;
	}
	if (profile_route_edit != nullptr) {
		profile_route_edit->set_text(p_route);
		// Route is the identity of a saved profile; renaming it would fork the
		// conversation pins that point at it, so it stays read-only once saved.
		profile_route_edit->set_editable(false);
	}
	if (profile_name_edit != nullptr) {
		profile_name_edit->set_text(String(status.get("display_name", p_route)));
	}
	if (profile_endpoint_edit != nullptr) {
		profile_endpoint_edit->set_text(String(status.get("endpoint", String())));
	}
	if (profile_style_select != nullptr) {
		profile_style_select->select(String(status.get("api_style", "openai")) == "anthropic" ? 1 : 0);
	}
	if (profile_key_edit != nullptr) {
		profile_key_edit->set_text(String());
		profile_key_edit->set_placeholder(bool(status.get("has_key", false))
				? TTR("Key already saved; leave empty to keep it")
				: TTR("API key"));
	}
	if (profile_model_edit != nullptr) {
		profile_model_edit->set_text(String(status.get("model", String())));
	}
	if (profile_delete_button != nullptr) {
		profile_delete_button->set_visible(true);
	}
}

void AgentDock::_on_profile_row_pressed(const String &p_route) {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary applied = host->llm_set_active_route(p_route);
	if (profile_status_label != nullptr) {
		profile_status_label->set_text(bool(applied.get("ok", false))
				? vformat(TTR("Current provider: %s"), p_route)
				: String(applied.get("message", TTR("Could not switch provider"))));
	}
	if (profile_form != nullptr) {
		profile_form->set_visible(true);
	}
	_fill_profile_form(p_route);
	_rebuild_profile_rows();
	_sync_provider_ui(host->llm_describe());
}

void AgentDock::_on_profile_new_pressed() {
	profile_editing_route = String();
	_fill_profile_form(String());
	if (profile_form != nullptr) {
		profile_form->set_visible(true);
	}
	if (profile_status_label != nullptr) {
		profile_status_label->set_text(TTR("Fill in the route and endpoint, then save."));
	}
	if (profile_route_edit != nullptr) {
		profile_route_edit->grab_focus();
	}
}

void AgentDock::_on_profile_save_pressed() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || profile_status_label == nullptr) {
		return;
	}
	Dictionary profile;
	profile["route"] = profile_route_edit != nullptr ? profile_route_edit->get_text().strip_edges().to_lower() : profile_editing_route;
	profile["display_name"] = profile_name_edit != nullptr ? profile_name_edit->get_text().strip_edges() : String();
	profile["endpoint"] = profile_endpoint_edit != nullptr ? profile_endpoint_edit->get_text().strip_edges() : String();
	profile["api_style"] = profile_style_select != nullptr && profile_style_select->get_selected() == 1 ? String("anthropic") : String("openai");
	if (profile_key_edit != nullptr && !profile_key_edit->get_text().strip_edges().is_empty()) {
		profile["api_key"] = profile_key_edit->get_text().strip_edges();
	}
	profile["model"] = profile_model_edit != nullptr ? profile_model_edit->get_text().strip_edges() : String();
	profile["activate"] = true;
	const Dictionary saved = host->llm_upsert_provider(profile);
	if (!bool(saved.get("ok", false))) {
		profile_status_label->set_text(String(saved.get("message", TTR("Could not save this provider."))));
		return;
	}
	const String route = String(saved.get("route", profile["route"]));
	profile_editing_route = route;
	profile_status_label->set_text(bool(saved.get("routable", false))
			? vformat(TTR("Saved %s"), route)
			: vformat(TTR("Saved %s, but it cannot route yet: %s"), route, String(saved.get("reason", ""))));
	_fill_profile_form(route);
	_rebuild_profile_rows();
	provider_model_lists = _load_provider_model_lists();
	_sync_provider_ui(host->llm_describe());
}

void AgentDock::_on_profile_delete_pressed() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || profile_status_label == nullptr) {
		return;
	}
	if (profile_editing_route.is_empty()) {
		profile_status_label->set_text(TTR("Select a saved provider first."));
		return;
	}
	const Dictionary removed = host->llm_delete_provider(profile_editing_route);
	profile_status_label->set_text(bool(removed.get("ok", false))
			? vformat(TTR("Deleted %s"), profile_editing_route)
			: String(removed.get("message", TTR("Could not delete this provider"))));
	profile_editing_route = String();
	_fill_profile_form(String());
	if (profile_form != nullptr) {
		profile_form->set_visible(false);
	}
	_rebuild_profile_rows();
	provider_model_lists = _load_provider_model_lists();
	_sync_provider_ui(host->llm_describe());
}

void AgentDock::_update_provider_endpoint_hint() {
	if (provider_endpoint_hint == nullptr) {
		return;
	}
	const String base = _provider_base_url();
	if (base.is_empty()) {
		provider_endpoint_hint->set_text(TTR("After you enter a base URL, the actual chat and model catalog URLs appear here."));
		return;
	}
	const String style = _selected_provider_style();
	provider_endpoint_hint->set_text(vformat(
			TTR("Chat request: %s\nModel catalog: %s"),
			llm_chat_endpoint(base, style), llm_models_endpoint(base)));
}

void AgentDock::_update_provider_key_status() {
	if (provider_key_status == nullptr || provider_key_edit == nullptr) {
		return;
	}
	const LlmProviderInfo *provider = find_llm_provider(_selected_provider_id());
	if (provider == nullptr) {
		if (provider_key_required_check != nullptr && provider_key_required_check->is_pressed()) {
			provider_key_status->set_text(TTR("Marked as not requiring an API key."));
			provider_key_status->set_modulate(Color(0.55f, 0.85f, 0.6f));
			return;
		}
		const String typed = provider_key_edit->get_text().strip_edges();
		if (!typed.is_empty()) {
			provider_key_status->set_text(TTR("The API key entered here will be used."));
			provider_key_status->set_modulate(Color(0.55f, 0.85f, 0.6f));
			return;
		}
		if (saved_key_set && saved_provider_id == "custom") {
			provider_key_status->set_text(TTR("A key is saved; leave empty to reuse it."));
			provider_key_status->set_modulate(Color(0.55f, 0.85f, 0.6f));
			return;
		}
		provider_key_status->set_text(TTR("Enter an API key; local services can enable No API Key."));
		provider_key_status->set_modulate(Color(1, 0.72f, 0.35f));
		return;
	}
	const String typed = provider_key_edit->get_text().strip_edges();
	if (!typed.is_empty()) {
		provider_key_status->set_text(TTR("The API key entered here will be used."));
		provider_key_status->set_modulate(Color(0.55f, 0.85f, 0.6f));
		return;
	}
	if (saved_key_set && saved_provider_id == provider->id) {
		provider_key_status->set_text(TTR("A key is saved; leave empty to reuse it."));
		provider_key_status->set_modulate(Color(0.55f, 0.85f, 0.6f));
		return;
	}
	if (!provider->key_env.is_empty() && OS::get_singleton() != nullptr &&
			!OS::get_singleton()->get_environment(provider->key_env).is_empty()) {
		provider_key_status->set_text(vformat(TTR("Detected the environment variable %s."), provider->key_env));
		provider_key_status->set_modulate(Color(0.55f, 0.85f, 0.6f));
		return;
	}
	if (!provider->requires_key) {
		provider_key_status->set_text(TTR("Local service does not need an API key."));
		provider_key_status->set_modulate(Color(0.55f, 0.85f, 0.6f));
		return;
	}
	provider_key_status->set_text(vformat(
			TTR("Environment variable not found. Enter an API key or set %s."), provider->key_env));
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
		provider_model_status->set_text(TTR("Fetching models..."));
		return;
	}
	const String base = _provider_base_url();
	if (base.is_empty() || (!base.begins_with("http://") && !base.begins_with("https://"))) {
		provider_model_status->set_text(TTR("Enter the API base URL first (http:// or https://)."));
		return;
	}
	const String key = _provider_request_key(provider);
	const bool needs_key = provider != nullptr
			? provider->requires_key
			: (provider_key_required_check == nullptr || !provider_key_required_check->is_pressed());
	if (needs_key && key.is_empty()) {
		provider_model_status->set_text(provider != nullptr
				? vformat(TTR("Fetching models requires an API key: enter one or set %s."), provider->key_env)
				: TTR("Fetching models requires an API key; local services can enable No API Key."));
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
		provider_model_status->set_text(vformat(TTR("Could not start the model request (error %d)."), int(error)));
		return;
	}
	provider_model_request_busy = true;
	_update_provider_request_buttons();
	provider_model_status->set_text(vformat(TTR("Fetching models from %s..."), url));
}

void AgentDock::_on_provider_models_fetched(int p_result, int p_code, const PackedStringArray &p_headers, const PackedByteArray &p_body) {
	provider_model_request_busy = false;
	_update_provider_request_buttons();
	if (provider_model_status == nullptr) {
		return;
	}
	if (p_result != HTTPRequest::RESULT_SUCCESS) {
		provider_model_status->set_text(vformat(TTR("Failed to fetch models: network error (%d)."), p_result));
		return;
	}
	if (p_code < 200 || p_code >= 300) {
		String detail = p_body.is_empty() ? String() : String::utf8((const char *)p_body.ptr(), p_body.size());
		detail = detail.strip_edges();
		if (detail.length() > 160) {
			detail = detail.substr(0, 160) + TTR("...");
		}
		provider_model_status->set_text(vformat(TTR("Failed to fetch models: request returned %d %s"), p_code, detail));
		return;
	}
	const String body_text = p_body.is_empty() ? String() : String::utf8((const char *)p_body.ptr(), p_body.size());
	const Variant parsed = JSON::parse_string(body_text);
	if (parsed.get_type() != Variant::DICTIONARY) {
		provider_model_status->set_text(TTR("Failed to fetch models: the server returned an invalid object."));
		return;
	}
	const Dictionary root = parsed;
	Array items;
	if (root.has("data") && root["data"].get_type() == Variant::ARRAY) {
		items = root["data"];
	} else if (root.has("models") && root["models"].get_type() == Variant::ARRAY) {
		items = root["models"];
	}
	const String provider_id = _selected_provider_id();
	Array fetched;
	Array seen;
	Dictionary learned_reasoning;
	for (int i = 0; i < items.size(); i++) {
		String id;
		if (items[i].get_type() == Variant::DICTIONARY) {
			const Dictionary item = items[i];
			if (item.has("id")) {
				id = String(item["id"]);
			} else if (item.has("name")) {
				id = String(item["name"]);
			}
			// Non-standard, but some gateways do publish reasoning levels on
			// /v1/models. Accept the shapes seen in the wild instead of assuming
			// every provider hides it.
			Array efforts;
			String default_effort;
			auto read_efforts = [&](const Variant &p_value) {
				if (p_value.get_type() == Variant::ARRAY) {
					const Array levels = p_value;
					for (int level = 0; level < levels.size(); level++) {
						String effort;
						if (levels[level].get_type() == Variant::DICTIONARY) {
							const Dictionary entry = levels[level];
							effort = String(entry.get("id", entry.get("name", String()))).strip_edges();
						} else {
							effort = String(levels[level]).strip_edges();
						}
						if (!effort.is_empty() && !efforts.has(effort)) {
							efforts.push_back(effort);
						}
					}
				} else if (p_value.get_type() == Variant::STRING) {
					const String packed = String(p_value);
					for (const String &part : packed.split(",")) {
						const String trimmed = part.strip_edges();
						if (!trimmed.is_empty() && !efforts.has(trimmed)) {
							efforts.push_back(trimmed);
						}
					}
				}
			};
			read_efforts(item.get("reasoning_efforts", Variant()));
			read_efforts(item.get("reasoningEfforts", Variant()));
			if (item.has("reasoning") && item["reasoning"].get_type() == Variant::DICTIONARY) {
				const Dictionary reasoning = item["reasoning"];
				read_efforts(reasoning.get("efforts", Variant()));
				default_effort = String(reasoning.get("defaultEffort", reasoning.get("default_effort", String()))).strip_edges();
			}
			if (item.has("capabilities") && item["capabilities"].get_type() == Variant::DICTIONARY) {
				const Dictionary capabilities = item["capabilities"];
				if (capabilities.has("reasoning") && capabilities["reasoning"].get_type() == Variant::DICTIONARY) {
					const Dictionary reasoning = capabilities["reasoning"];
					read_efforts(reasoning.get("efforts", Variant()));
					if (default_effort.is_empty()) {
						default_effort = String(reasoning.get("defaultEffort", reasoning.get("default_effort", String()))).strip_edges();
					}
				}
			}
			if (default_effort.is_empty()) {
				default_effort = String(item.get("default_reasoning_effort", item.get("defaultReasoningEffort", String()))).strip_edges();
			}
			if (!efforts.is_empty()) {
				Dictionary reasoning_entry;
				reasoning_entry["efforts"] = efforts;
				reasoning_entry["default"] = default_effort;
				const String catalog_key = provider_id.is_empty() ? id : provider_id + String::utf8("/") + id;
				model_reasoning_catalog[catalog_key] = reasoning_entry;
				learned_reasoning[catalog_key] = reasoning_entry;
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
	if (!learned_reasoning.is_empty()) {
		EditorSettings *reasoning_settings = EditorSettings::get_singleton();
		if (reasoning_settings != nullptr) {
			Dictionary stored = reasoning_settings->has_setting("agent/llm/model_reasoning")
					? Dictionary(reasoning_settings->get_setting("agent/llm/model_reasoning"))
					: Dictionary();
			for (const KeyValue<Variant, Variant> &entry : learned_reasoning) {
				stored[entry.key] = entry.value;
			}
			reasoning_settings->set_setting("agent/llm/model_reasoning", stored);
		}
	}
	const LlmProviderInfo *provider = find_llm_provider(provider_id);
	if (fetched.is_empty() || provider_id.is_empty()) {
		provider_model_status->set_text(TTR("The server returned no models; check the URL, key, and permissions."));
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
			TTR("Fetched %d models; save to write them to the configuration."), fetched.size()));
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
		provider_model_status->set_text(TTR("Enter a model id first, or choose a model from the list above."));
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
	provider_model_status->set_text(vformat(TTR("Current model: %s"), model));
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
		provider_model_status->set_text(TTR("Testing the chat..."));
		return;
	}
	const String base = _provider_base_url();
	if (base.is_empty() || (!base.begins_with("http://") && !base.begins_with("https://"))) {
		provider_model_status->set_text(TTR("Enter the API base URL first (http:// or https://)."));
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
		provider_model_status->set_text(TTR("Choose or enter a model id before testing the chat."));
		return;
	}
	const String key = _provider_request_key(provider);
	const bool needs_key = provider != nullptr
			? provider->requires_key
			: (provider_key_required_check == nullptr || !provider_key_required_check->is_pressed());
	if (needs_key && key.is_empty()) {
		provider_model_status->set_text(TTR("Testing the chat requires an API key; local services can enable No API Key."));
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
		provider_model_status->set_text(vformat(TTR("Could not start the test request (error %d)."), int(error)));
		return;
	}
	provider_chat_request_busy = true;
	_update_provider_request_buttons();
	provider_model_status->set_text(vformat(TTR("Testing %s (model %s)..."), url, model));
}

void AgentDock::_on_provider_chat_tested(int p_result, int p_code, const PackedStringArray &p_headers, const PackedByteArray &p_body) {
	provider_chat_request_busy = false;
	_update_provider_request_buttons();
	if (provider_model_status == nullptr) {
		return;
	}
	if (p_result != HTTPRequest::RESULT_SUCCESS) {
		provider_model_status->set_text(vformat(TTR("Chat test failed: network error (%d)."), p_result));
		return;
	}
	const String body_text = p_body.is_empty() ? String() : String::utf8((const char *)p_body.ptr(), p_body.size());
	if (p_code < 200 || p_code >= 300) {
		String detail = body_text.strip_edges();
		if (detail.length() > 240) {
			detail = detail.substr(0, 240) + TTR("...");
		}
		provider_model_status->set_text(vformat(
				TTR("Test failed: request returned %d; URL %s; %s"),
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
		reply = TTR("(server returned a streaming response)");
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
		reply = TTR("(the model returned an empty body)");
	}
	if (reply.length() > 80) {
		reply = reply.substr(0, 80) + TTR("...");
	}
	provider_model_status->set_text(vformat(
			TTR("Connected: returned %d; model reply: %s"), p_code, reply));
}

Dictionary AgentDock::_load_provider_model_lists() const {
	Dictionary out;
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		const Dictionary info = host->llm_providers();
		const Array groups = info.get("groups", Array());
		for (int i = 0; i < groups.size(); i++) {
			if (groups[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary group = groups[i];
			const String route = String(group.get("route", "")).strip_edges();
			if (route.is_empty()) {
				continue;
			}
			out[route] = Array(group.get("models", Array())).duplicate(true);
		}
		if (!out.is_empty()) {
			return out;
		}
	}
	// Pre-migration fallback: the legacy provider_models dictionary.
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
	// G-DSH2: keep the profile store in sync so the cross-provider picker sees
	// the same catalog the manager dialog just saved.
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		Dictionary profile;
		profile["route"] = provider_id;
		profile["models"] = models;
		profile["activate"] = false;
		host->llm_upsert_provider(profile);
	}
}

void AgentDock::_open_models_dialog() {
	if (models_dialog == nullptr) {
		return;
	}
	if (provider_model_lists.is_empty()) {
		provider_model_lists = _load_provider_model_lists();
	}
	models_dialog->popup_centered(Size2i(640, 600));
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
	const String filter = p_filter.strip_edges().to_lower();
	int selected_index = -1;
	// G-DSH2: dsh's ModelDirectory is cross-provider: it renders every route's
	// models in one list, each entry carrying its provider. Doing the same here
	// makes one click a complete {provider, model} choice.
	const Dictionary providers_info = host->llm_providers();
	Array provider_groups = providers_info.get("groups", Array());
	int group_count = 0;
	Array counted_routes;
	if (!provider_groups.is_empty()) {
		for (int g = 0; g < provider_groups.size(); g++) {
			if (provider_groups[g].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary group = provider_groups[g];
			const String route = String(group.get("route", "")).strip_edges();
			if (route.is_empty()) {
				continue;
			}
			const Array models = group.get("models", Array());
			for (int i = 0; i < models.size(); i++) {
				if (models[i].get_type() != Variant::STRING) {
					continue;
				}
				const String model = String(models[i]).strip_edges();
				if (model.is_empty() || (!filter.is_empty() && !model.to_lower().contains(filter))) {
					continue;
				}
				// Only providers that actually contribute a visible model count,
				// so an empty migrated profile does not inflate the header.
				if (!counted_routes.has(route)) {
					counted_routes.push_back(route);
					group_count++;
				}
				Dictionary meta;
				meta["provider"] = route;
				meta["model"] = model;
				const int index = chat_model_list->add_item(model);
				chat_model_list->set_item_tooltip(index, vformat("%s | %s", String(group.get("display_name", route)), model));
				chat_model_list->set_item_metadata(index, meta);
				if (model == current && route == provider) {
					selected_index = index;
				}
			}
		}
	} else {
		// No saved profiles yet (first run before migration): fall back to the
		// single active provider's catalog so the picker never comes up empty.
		Array models = _chat_model_catalog(described);
		if (!current.is_empty() && !models.has(current)) {
			models.push_back(current);
		}
		for (int i = 0; i < models.size(); i++) {
			const String model = String(models[i]);
			if (!filter.is_empty() && !model.to_lower().contains(filter)) {
				continue;
			}
			Dictionary meta;
			meta["provider"] = provider;
			meta["model"] = model;
			const int index = chat_model_list->add_item(model);
			chat_model_list->set_item_tooltip(index, model);
			chat_model_list->set_item_metadata(index, meta);
			if (model == current) {
				selected_index = index;
			}
		}
	}
	if (selected_index >= 0) {
		chat_model_list->select(selected_index);
		chat_model_list->ensure_current_is_visible();
	}
	if (chat_model_list->get_item_count() == 0) {
		chat_model_status->set_text(filter.is_empty()
				? TTR("This provider has no model catalog yet; open Manage Models... to fetch or enter one.")
				: TTR("No matching models."));
	} else if (filter.is_empty()) {
		chat_model_status->set_text(group_count > 1
				? vformat(TTR("%d models across %d providers"), chat_model_list->get_item_count(), group_count)
				: vformat("%s | %s", _provider_display_label(provider), vformat(TTR("%d models"), chat_model_list->get_item_count())));
	} else {
		chat_model_status->set_text(vformat(TTR("%d matching models"), chat_model_list->get_item_count()));
	}
	// G-DSH: the composer menu shows the conversation's own effort first and
	// only falls back to the saved global default for chats that never picked.
	EditorSettings *settings = EditorSettings::get_singleton();
	String effort = settings != nullptr && settings->has_setting("agent/llm/reasoning_effort")
			? String(settings->get_setting("agent/llm/reasoning_effort"))
			: String("auto");
	AgentHost *effort_host = AgentHost::get_singleton();
	if (effort_host != nullptr) {
		const Dictionary chat_state = effort_host->llm_state_chat(effort_host->chat_active_id());
		const String chat_effort = String(chat_state.get("reasoning_effort", String())).strip_edges();
		if (!chat_effort.is_empty()) {
			effort = chat_effort;
		}
	}
	if (chat_reasoning_select != nullptr) {
		for (int i = 0; i < chat_reasoning_select->get_item_count(); i++) {
			if (String(chat_reasoning_select->get_item_metadata(i)) == effort) {
				chat_reasoning_select->select(i);
				break;
			}
		}
	}
	_rebuild_chat_model_menu();
	_rebuild_chat_model_effort_menu();
}

void AgentDock::_rebuild_chat_model_menu() {
	if (chat_model_group_list == nullptr || chat_model_list == nullptr) {
		return;
	}
	while (chat_model_group_list->get_child_count() > 0) {
		Node *child = chat_model_group_list->get_child(0);
		chat_model_group_list->remove_child(child);
		child->queue_free();
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary described = host->llm_describe();
	const Dictionary state = host->llm_state_chat(host->chat_active_id());
	const String current = String(state.get("model", described.get("model", ""))).strip_edges();
	const String provider = String(state.get("provider", described.get("provider", ""))).strip_edges();

	Dictionary route_meta;
	const Array routes = host->llm_providers().get("routes", Array());
	for (int i = 0; i < routes.size(); i++) {
		if (routes[i].get_type() == Variant::DICTIONARY) {
			const Dictionary route = routes[i];
			route_meta[String(route.get("route", ""))] = route;
		}
	}

	String last_provider = String();
	for (int i = 0; i < chat_model_list->get_item_count(); i++) {
		const Variant meta = chat_model_list->get_item_metadata(i);
		String item_provider = provider;
		String model = String(meta);
		if (meta.get_type() == Variant::DICTIONARY) {
			const Dictionary dict = meta;
			item_provider = String(dict.get("provider", provider)).strip_edges();
			model = String(dict.get("model", "")).strip_edges();
		}
		if (i == 0 || item_provider != last_provider) {
			MarginContainer *group_head = memnew(MarginContainer);
			group_head->set_custom_minimum_size(Size2(0, 26));
			group_head->add_theme_constant_override("margin_left", 8);
			group_head->add_theme_constant_override("margin_right", 8);
			group_head->add_theme_constant_override("margin_top", 5);
			chat_model_group_list->add_child(group_head);

			Label *group_title = memnew(Label);
			group_title->set_name("ChatModelGroupTitle" + itos(i));
			group_title->set_text(_provider_display_label(item_provider).to_upper());
			group_title->add_theme_font_size_override("font_size", 13);
			group_title->add_theme_color_override("font_color", kAgentMuted);
			group_title->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
			group_head->add_child(group_title);

			// dsh blocks a conversation whose route is not routable instead of
			// letting the picker pretend the entry works.
			const Dictionary route = route_meta.get(item_provider, Dictionary());
			if (!route.is_empty() && !bool(route.get("routable", true))) {
				Label *blocked = memnew(Label);
				blocked->set_name("ChatModelGroupBlocked" + itos(i));
				blocked->set_text(String(route.get("reason", TTR("This provider is not routable."))));
				blocked->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
				blocked->add_theme_font_size_override("font_size", 12);
				blocked->add_theme_color_override("font_color", Color(1.0f, 0.72f, 0.45f));
				chat_model_group_list->add_child(blocked);
			}
			last_provider = item_provider;
		}
		Button *row = _make_agent_menu_model_row(model, model == current && (!last_provider.is_empty() ? last_provider == provider : true));
		row->set_name("ChatModelMenuItem" + itos(i));
		row->connect("pressed", callable_mp(this, &AgentDock::_on_chat_model_selected).bind(i));
		chat_model_group_list->add_child(row);
	}
	if (chat_model_list->get_item_count() == 0) {
		Label *empty = memnew(Label);
		empty->set_text(TTR("No models to show"));
		empty->set_custom_minimum_size(Size2(0, 48));
		empty->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
		empty->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
		empty->add_theme_font_size_override("font_size", 13);
		empty->add_theme_color_override("font_color", kAgentMuted);
		chat_model_group_list->add_child(empty);
	}

	if (chat_model_menu_model_value != nullptr) {
		chat_model_menu_model_value->set_text(current.is_empty() ? TTR("Select model") : current);
	}
}

void AgentDock::_load_model_reasoning_metadata() {
	if (model_reasoning_catalog_loaded) {
		return;
	}
	model_reasoning_catalog_loaded = true;
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings != nullptr && settings->has_setting("agent/llm/model_reasoning")) {
		const Variant configured = settings->get_setting("agent/llm/model_reasoning");
		if (configured.get_type() == Variant::DICTIONARY) {
			const Dictionary entries = configured;
			for (const KeyValue<Variant, Variant> &entry : entries) {
				if (entry.value.get_type() != Variant::DICTIONARY) {
					continue;
				}
				model_reasoning_catalog[String(entry.key)] = entry.value;
			}
		}
	}
	// Optional import from a DeepSeek Harness install: its per-provider
	// catalogs carry the exact reasoningEfforts/defaultReasoningEffort the
	// upstream exposes, which /v1/models does not return. Missing installs
	// simply fall back to the generic levels below.
	String home = OS::get_singleton() != nullptr ? OS::get_singleton()->get_environment("USERPROFILE").strip_edges() : String();
	if (home.is_empty() && OS::get_singleton() != nullptr) {
		home = OS::get_singleton()->get_environment("HOME").strip_edges();
	}
	if (home.is_empty()) {
		return;
	}
	const String catalog_dir = home.path_join(".dsh").path_join("storages");
	Ref<DirAccess> dir = DirAccess::open(catalog_dir);
	if (dir.is_null()) {
		return;
	}
	for (const String &file : dir->get_files()) {
		if (!file.ends_with("-catalog.json")) {
			continue;
		}
		const String text = FileAccess::get_file_as_string(catalog_dir.path_join(file));
		if (text.is_empty()) {
			continue;
		}
		const Variant parsed = JSON::parse_string(text);
		if (parsed.get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Array models = Dictionary(parsed).get("models", Array());
		for (int i = 0; i < models.size(); i++) {
			if (models[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary model = models[i];
			const String id = String(model.get("id", "")).strip_edges();
			if (id.is_empty() || model_reasoning_catalog.has(id)) {
				continue;
			}
			Dictionary entry;
			entry["efforts"] = model.get("reasoningEfforts", Array());
			entry["default"] = String(model.get("defaultReasoningEffort", String())).strip_edges();
			model_reasoning_catalog[id] = entry;
		}
	}
}

Dictionary AgentDock::_reasoning_metadata_for_model(const String &p_model, const String &p_provider) const {
	const String model = p_model.strip_edges();
	const String bare = model.get_slice("/", model.get_slice_count("/") - 1);
	const String provider = p_provider.strip_edges();
	if (!provider.is_empty() && model_reasoning_catalog.has(provider + String::utf8("/") + bare)) {
		return model_reasoning_catalog[provider + String::utf8("/") + bare];
	}
	if (model_reasoning_catalog.has(bare)) {
		return model_reasoning_catalog[bare];
	}
	if (model_reasoning_catalog.has(model)) {
		return model_reasoning_catalog[model];
	}
	if (model_reasoning_catalog.has(String("*"))) {
		return model_reasoning_catalog[String("*")];
	}
	if (bare.to_lower().contains("mock")) {
		// Test doubles answer verbatim and have no reasoning channel; dsh also
		// hides the effort seat for models whose catalog advertises none.
		Dictionary empty;
		empty["efforts"] = Array();
		empty["default"] = String();
		return empty;
	}
	Dictionary generic;
	generic["efforts"] = Array({ "low", "medium", "high" });
	generic["default"] = String();
	return generic;
}

void AgentDock::_sync_chat_reasoning_for_model(const String &p_model, const String &p_effort, const String &p_provider) {
	if (chat_reasoning_select == nullptr) {
		return;
	}
	_load_model_reasoning_metadata();
	const Dictionary meta = _reasoning_metadata_for_model(p_model, p_provider);
	Array efforts = meta.get("efforts", Array());
	const String provider_default = String(meta.get("default", String())).strip_edges();
	const String signature = p_provider + String::utf8("|") + p_model + String::utf8("|") + JSON::stringify(efforts) + String::utf8("|") + provider_default;
	const bool rebuild = signature != chat_reasoning_signature;
	const bool has_efforts = efforts.size() > 0;
	if (rebuild) {
		chat_reasoning_select->clear();
		if (has_efforts && provider_default.is_empty()) {
			chat_reasoning_select->add_item(TTR("Default"), 0);
			chat_reasoning_select->set_item_metadata(0, "auto");
		}
		for (int i = 0; has_efforts && i < efforts.size(); i++) {
			const String effort = String(efforts[i]).strip_edges();
			if (effort.is_empty()) {
				continue;
			}
			const int index = chat_reasoning_select->get_item_count();
			chat_reasoning_select->add_item(_reasoning_label(effort), index);
			chat_reasoning_select->set_item_metadata(index, effort);
		}
		chat_reasoning_signature = signature;
	}
	if (chat_model_menu_effort_row != nullptr) {
		chat_model_menu_effort_row->set_visible(has_efforts);
	}
	if (!has_efforts) {
		chat_reasoning_select->select(-1);
		return;
	}
	EditorSettings *settings = EditorSettings::get_singleton();
	String stored = p_effort.strip_edges();
	if (stored.is_empty() || stored == "auto") {
		stored = settings != nullptr && settings->has_setting("agent/llm/reasoning_effort")
				? String(settings->get_setting("agent/llm/reasoning_effort")).strip_edges()
				: String();
	}
	int selected = 0;
	bool matched_stored = false;
	for (int i = 0; i < chat_reasoning_select->get_item_count(); i++) {
		if (!stored.is_empty() && String(chat_reasoning_select->get_item_metadata(i)) == stored) {
			selected = i;
			matched_stored = true;
			break;
		}
	}
	if (!matched_stored) {
		const String fallback = provider_default.is_empty() ? String("auto") : provider_default;
		for (int i = 0; i < chat_reasoning_select->get_item_count(); i++) {
			if (String(chat_reasoning_select->get_item_metadata(i)) == fallback) {
				selected = i;
				break;
			}
		}
	}
	chat_reasoning_select->select(selected);
	if (chat_model_menu_effort_value != nullptr) {
		chat_model_menu_effort_value->set_text(_reasoning_label(String(chat_reasoning_select->get_item_metadata(selected))));
	}
	if (rebuild) {
		_rebuild_chat_model_effort_menu();
	}
}

void AgentDock::_rebuild_chat_model_effort_menu() {
	if (chat_model_effort_list == nullptr || chat_reasoning_select == nullptr) {
		return;
	}
	while (chat_model_effort_list->get_child_count() > 0) {
		Node *child = chat_model_effort_list->get_child(0);
		chat_model_effort_list->remove_child(child);
		child->queue_free();
	}
	const String current = chat_reasoning_select->get_item_count() > 0
			? String(chat_reasoning_select->get_item_metadata(MAX(0, chat_reasoning_select->get_selected()))).strip_edges()
			: String();
	for (int i = 0; i < chat_reasoning_select->get_item_count(); i++) {
		const String effort = String(chat_reasoning_select->get_item_metadata(i)).strip_edges();
		const bool selected = effort == current;
		Button *row = _make_agent_menu_button(Size2(0, 32),
				selected ? Color(1, 1, 1, 0.04f) : Color(0, 0, 0, 0),
				Color(1, 1, 1, 0.065f), Color(1, 1, 1, 0.10f));
		row->set_name("ChatEffortMenuItem" + itos(i));
		HBoxContainer *line = _make_agent_menu_row_line(row);

		Label *option_title = memnew(Label);
		option_title->set_text(_reasoning_label(effort));
		option_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		option_title->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
		option_title->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		option_title->add_theme_font_size_override("font_size", 14);
		option_title->add_theme_color_override("font_color", kAgentText);
		line->add_child(option_title);

		Label *check = memnew(Label);
		check->set_text(selected ? String::utf8("✓") : String());
		check->set_custom_minimum_size(Size2(16, 0));
		check->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
		check->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
		check->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		check->add_theme_font_size_override("font_size", 14);
		check->add_theme_color_override("font_color", Color(0.55f, 0.76f, 1.0f));
		line->add_child(check);

		row->connect("pressed", callable_mp(this, &AgentDock::_on_chat_reasoning_selected).bind(i));
		chat_model_effort_list->add_child(row);
	}
	if (chat_model_menu_effort_value != nullptr) {
		chat_model_menu_effort_value->set_text(_reasoning_label(current));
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
	_set_chat_model_menu_pane(0);
	chat_model_popup->set_visible(true);
	chat_model_popup->move_to_front();
	_place_chat_model_popup();
	callable_mp(this, &AgentDock::_place_chat_model_popup).call_deferred();
}

void AgentDock::_set_chat_model_menu_pane(int p_pane) {
	if (chat_model_menu_root == nullptr || chat_model_menu_models == nullptr || chat_model_menu_efforts == nullptr) {
		return;
	}
	chat_model_menu_root->set_visible(p_pane == 0);
	chat_model_menu_models->set_visible(p_pane == 1);
	chat_model_menu_efforts->set_visible(p_pane == 2);
	if (p_pane == 1 && chat_model_search != nullptr) {
		chat_model_search->grab_focus();
	}
	callable_mp(this, &AgentDock::_place_chat_model_popup).call_deferred();
}

void AgentDock::_place_chat_model_popup() {
	if (chat_model_popup == nullptr || chat_model_button == nullptr) {
		return;
	}
	const Rect2 viewport_rect = get_viewport_rect();
	// DSH sizes the menu at min(240px, 100vw-32px) with a 360px ceiling. Godot's
	// editor font and the gateway's `route/model` ids both run wider than the
	// browser's plain model names, so the card is laid out at 320px and still
	// keeps DSH's 8px gap above the trigger.
	int width = 320;
	int height = 136;
	if (chat_model_menu_models != nullptr && chat_model_menu_models->is_visible()) {
		height = 344;
	} else if (chat_model_menu_efforts != nullptr && chat_model_menu_efforts->is_visible()) {
		height = 268;
	}
	height = MIN(height, MAX(120, int(viewport_rect.size.y) - 24));
	const Vector2 button_pos = chat_model_button->get_global_transform().get_origin();
	const Size2 button_size = chat_model_button->get_size();
	Vector2 popup_pos(button_pos.x + button_size.x - width, button_pos.y - height - 8);
	popup_pos.x = CLAMP(popup_pos.x, 8.0f, MAX(8.0f, viewport_rect.size.x - width - 8));
	if (popup_pos.y < 8) {
		popup_pos.y = button_pos.y + button_size.y + 8;
	}
	chat_model_popup->set_position(popup_pos);
	chat_model_popup->set_size(Size2(width, height));
}

void AgentDock::_refresh_chat_plan_chip() {
	if (chat_plan_chip == nullptr) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	const bool active = host != nullptr && bool(host->llm_plan_state(host->chat_active_id()).get("active", false));
	chat_plan_chip->set_visible(active);
	chat_plan_chip->set_text(active ? String::utf8("Plan  ✕") : String("Plan"));
}

void AgentDock::_on_chat_plan_chip_pressed() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_set_chat_plan_mode(host->chat_active_id(), false);
	if (!bool(out.get("ok", false)) && chat_status != nullptr) {
		chat_status->set_text(vformat(TTR("Could not exit plan mode: %s"), _error_message_label(String(out.get("message", "")))));
		return;
	}
	_refresh_chat_plan_chip();
	if (chat_status != nullptr) {
		chat_status->set_text(TTR("Plan mode off. The next message executes."));
	}
}

void AgentDock::_refresh_chat_jobs(AgentHost *p_host) {
	if (chat_jobs_button == nullptr || p_host == nullptr) {
		return;
	}
	const Array items = p_host->llm_subagents(p_host->chat_active_id());
	chat_jobs_items.clear();
	for (int i = 0; i < items.size(); i++) {
		if (items[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = items[i];
		const String status = String(item.get("status", ""));
		// dsh counts running and stopping as live; local subagents settle
		// straight to a terminal status, so 'running' is the live set.
		if (status != "running") {
			continue;
		}
		Dictionary entry = item.duplicate(true);
		entry["group"] = "running";
		chat_jobs_items.push_back(entry);
	}
	const int running = chat_jobs_items.size();
	// dsh ui-schedule reads a durable catalog in the header; the local durable
	// catalog is the team dispatch queue, so it rides the same panel instead of
	// inventing a scheduler the editor cannot honour while closed.
	const Dictionary roster = p_host->llm_team_roster(p_host->chat_active_id());
	const Array queue = roster.get("queue", Array());
	for (int i = 0; i < queue.size(); i++) {
		if (queue[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		Dictionary entry = Dictionary(queue[i]).duplicate(true);
		entry["group"] = "queued";
		if (!entry.has("status") || String(entry.get("status", "")).is_empty()) {
			entry["status"] = "queued";
		}
		// The chip reports the real backlog; the popup still lists the first
		// rows only, otherwise a long queue would grow past the screen.
		chat_jobs_items.push_back(entry);
	}
	const int queued = chat_jobs_items.size() - running;
	chat_jobs_button->set_visible(!chat_jobs_items.is_empty());
	if (!chat_jobs_items.is_empty()) {
		if (running > 0 && queued > 0) {
			chat_jobs_button->set_text(vformat(TTR("%d running, %d queued"), running, queued));
		} else if (running > 0) {
			chat_jobs_button->set_text(vformat(TTR("%d running"), running));
		} else {
			chat_jobs_button->set_text(vformat(TTR("%d queued"), queued));
		}
	} else if (chat_jobs_popup != nullptr) {
		chat_jobs_popup->hide();
	}
	_rebuild_chat_jobs_rows();
}

void AgentDock::_rebuild_chat_jobs_rows() {
	if (chat_jobs_rows == nullptr) {
		return;
	}
	while (chat_jobs_rows->get_child_count() > 0) {
		Node *child = chat_jobs_rows->get_child(0);
		chat_jobs_rows->remove_child(child);
		child->queue_free();
	}
	// The chip carries the true backlog; the popup keeps a readable height.
	const int shown_limit = 12;
	for (int i = 0; i < MIN(chat_jobs_items.size(), shown_limit); i++) {
		const Dictionary item = chat_jobs_items[i];
		const String group = String(item.get("group", "running"));
		const String previous_group = i == 0 ? String() : String(Dictionary(chat_jobs_items[i - 1]).get("group", "running"));
		if (group != previous_group) {
			Label *divider = memnew(Label);
			divider->set_name(vformat("ChatJobsGroup%d", i));
			divider->set_text(group == "queued" ? TTR("Queued") : TTR("Running"));
			divider->add_theme_font_size_override("font_size", 12);
			divider->add_theme_color_override("font_color", kAgentMuted);
			chat_jobs_rows->add_child(divider);
		}
		HBoxContainer *line = memnew(HBoxContainer);
		line->set_name(vformat("ChatJobRow%d", i));
		line->add_theme_constant_override("separation", 7);
		chat_jobs_rows->add_child(line);

		Label *dot = memnew(Label);
		dot->set_text(String::utf8("●"));
		dot->set_custom_minimum_size(Size2(10, 0));
		dot->add_theme_font_size_override("font_size", 12);
		dot->add_theme_color_override("font_color",
				String(item.get("group", "running")) == "queued"
						? Color(0.52f, 0.72f, 1.0f)
						: Color(0.42f, 0.86f, 0.62f));
		dot->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		line->add_child(dot);

		Label *label = memnew(Label);
		const String child_id = String(item.get("child_id", ""));
		label->set_text(vformat(TTR("Member %d"), i + 1));
		label->set_tooltip_text(child_id);
		label->set_custom_minimum_size(Size2(72, 0));
		label->add_theme_font_size_override("font_size", 13);
		label->add_theme_color_override("font_color", kAgentText);
		label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		line->add_child(label);

		Label *status = memnew(Label);
		status->set_text(_status_label(String(item.get("status", ""))));
		status->add_theme_font_size_override("font_size", 12);
		status->add_theme_color_override("font_color", kAgentMuted);
		status->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		line->add_child(status);

		Label *progress = memnew(Label);
		if (String(item.get("group", "running")) == "queued") {
			progress->set_text(String(item.get("task", String(item.get("key", "")))).strip_edges().replace("\n", " "));
			progress->set_tooltip_text(progress->get_text());
		} else {
			progress->set_text(vformat(TTR("%d/%d steps"), int(item.get("steps", 0)), int(item.get("max_steps", 0))));
		}
		progress->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		progress->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
		progress->add_theme_font_size_override("font_size", 12);
		progress->add_theme_color_override("font_color", kAgentMuted);
		progress->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		line->add_child(progress);
	}
	if (chat_jobs_items.size() > shown_limit) {
		Label *more = memnew(Label);
		more->set_name("ChatJobsMore");
		more->set_text(vformat(TTR("+%d more"), chat_jobs_items.size() - shown_limit));
		more->add_theme_font_size_override("font_size", 12);
		more->add_theme_color_override("font_color", kAgentMuted);
		more->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		chat_jobs_rows->add_child(more);
	}
}

void AgentDock::_toggle_chat_jobs_popup() {
	if (chat_jobs_popup == nullptr) {
		return;
	}
	if (chat_jobs_popup->is_visible()) {
		chat_jobs_popup->hide();
		return;
	}
	_rebuild_chat_jobs_rows();
	chat_jobs_popup->set_visible(true);
	chat_jobs_popup->move_to_front();
	_place_chat_jobs_popup();
	callable_mp(this, &AgentDock::_place_chat_jobs_popup).call_deferred();
}

void AgentDock::_place_chat_jobs_popup() {
	if (chat_jobs_popup == nullptr || chat_jobs_button == nullptr) {
		return;
	}
	const Rect2 viewport_rect = get_viewport_rect();
	const int rows = MAX(1, MIN(chat_jobs_items.size(), 12));
	int width = 300;
	int height = 30 + rows * 24 + 14;
	height = MIN(height, MAX(90, int(viewport_rect.size.y) - 24));
	const Vector2 button_pos = chat_jobs_button->get_global_transform().get_origin();
	const Size2 button_size = chat_jobs_button->get_size();
	Vector2 popup_pos(button_pos.x + button_size.x - width, button_pos.y + button_size.y + 6);
	popup_pos.x = CLAMP(popup_pos.x, 8.0f, MAX(8.0f, viewport_rect.size.x - width - 8));
	// The chip sits in the composer toolbar at the bottom of the dock, so a panel
	// that always opens downward would be cut off by the window edge. Flip above
	// the chip when the space below is too small.
	if (popup_pos.y + height > viewport_rect.size.y - 8.0f) {
		popup_pos.y = MAX(8.0f, button_pos.y - height - 6.0f);
	}
	chat_jobs_popup->set_position(popup_pos);
	chat_jobs_popup->set_size(Size2(width, height));
}

void AgentDock::_close_chat_model_popup() {
	if (chat_model_popup != nullptr) {
		chat_model_popup->hide();
	}
}

void AgentDock::_on_chat_input_changed() {
	if (chat_input == nullptr) {
		return;
	}
	// dsh inputTriggers work on the token under the caret, not the whole draft:
	// a leading '/' is a command, a leading '@' is a reference, and the first
	// whitespace ends either candidate.
	const String text = chat_input->get_text();
	int cut = MAX(text.rfind(" "), MAX(text.rfind("\t"), text.rfind("\n")));
	const String tail = cut >= 0 ? text.substr(cut + 1) : text;
	const int tail_start = cut + 1;
	if (tail.begins_with("/")) {
		_close_chat_reference_popup();
		_open_chat_command_popup(tail.substr(1));
		return;
	}
	if (tail.begins_with("@")) {
		_close_chat_command_popup();
		_open_chat_reference_popup(tail.substr(1), tail_start);
		return;
	}
	_close_chat_command_popup();
	_close_chat_reference_popup();
}

String AgentDock::_chat_reference_mention(const String &p_path, bool p_directory) const {
	// dsh formatFileMention: a plain '@path', quoted only when the path holds
	// whitespace; a quoted folder keeps the quote open for deeper completion.
	const String path = p_directory ? p_path + "/" : p_path;
	if (!path.contains(" ") && !path.contains("\t")) {
		return p_directory ? "@" + path : "@" + path;
	}
	return p_directory ? "@\"" + path : "@\"" + path + "\"";
}

Array AgentDock::_chat_reference_candidates() {
	Array candidates;
	// Workspace files: the editor grammar is a path, so res:// is the root.
	// Depth and count are capped because a popup must open in one frame.
	Vector<String> pending;
	pending.push_back("res://");
	int files = 0;
	while (!pending.is_empty() && files < 400) {
		const String dir_path = pending[pending.size() - 1];
		pending.remove_at(pending.size() - 1);
		const int depth = dir_path.count("/") - 1;
		if (depth > 4) {
			continue;
		}
		Ref<DirAccess> dir = DirAccess::open(dir_path);
		if (dir.is_null()) {
			continue;
		}
		dir->list_dir_begin();
		Vector<String> entries;
		String entry = dir->get_next();
		while (entry != "") {
			if (!entry.begins_with(".")) {
				entries.push_back(entry);
			}
			entry = dir->get_next();
		}
		dir->list_dir_end();
		entries.sort();
		for (int e = 0; e < entries.size(); e++) {
			const String path = dir_path.path_join(entries[e]);
			if (dir->dir_exists(path)) {
				Dictionary folder;
				folder["kind"] = "folder";
				folder["path"] = path;
				folder["label"] = String(path).get_file();
				candidates.push_back(folder);
				pending.push_back(path);
			} else if (files < 400) {
				Dictionary file;
				file["kind"] = "file";
				file["path"] = path;
				file["label"] = String(path).get_file();
				candidates.push_back(file);
				files++;
			}
		}
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		const Dictionary chats = host->llm_chats();
		const Array list = chats.get("chats", Array());
		for (int i = 0; i < list.size() && i < 60; i++) {
			if (list[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary chat = list[i];
			const String id = String(chat.get("id", ""));
			if (id.is_empty()) {
				continue;
			}
			Dictionary session;
			session["kind"] = "session";
			session["path"] = "@session:" + id;
			session["label"] = String(chat.get("title", id));
			candidates.push_back(session);
		}
	}
	return candidates;
}

void AgentDock::_open_chat_reference_popup(const String &p_query, int p_anchor) {
	if (chat_reference_popup == nullptr || chat_reference_rows == nullptr) {
		return;
	}
	chat_reference_query = p_query;
	chat_reference_anchor = p_anchor;
	chat_reference_selected = 0;
	if (chat_reference_catalog.is_empty()) {
		chat_reference_catalog = _chat_reference_candidates();
	}
	_filter_chat_references(p_query);
	chat_reference_popup->set_visible(true);
	chat_reference_popup->move_to_front();
	_place_chat_reference_popup();
	callable_mp(this, &AgentDock::_place_chat_reference_popup).call_deferred();
}

void AgentDock::_close_chat_reference_popup() {
	if (chat_reference_popup != nullptr) {
		chat_reference_popup->hide();
	}
}

void AgentDock::_place_chat_reference_popup() {
	if (chat_reference_popup == nullptr || chat_input == nullptr) {
		return;
	}
	const Rect2 viewport_rect = get_viewport_rect();
	const int rows = MIN(8, MAX(1, chat_reference_filtered.size()));
	int width = 400;
	int height = 34 + rows * 33 + 20;
	height = MIN(height, MAX(120, int(viewport_rect.size.y) - 24));
	const Vector2 input_pos = chat_input->get_global_transform().get_origin();
	const Size2 input_size = chat_input->get_size();
	Vector2 popup_pos(input_pos.x, input_pos.y - height - 8);
	popup_pos.x = CLAMP(popup_pos.x, 8.0f, MAX(8.0f, viewport_rect.size.x - width - 8));
	if (popup_pos.y < 8) {
		popup_pos.y = input_pos.y + input_size.y + 8;
	}
	chat_reference_popup->set_position(popup_pos);
	chat_reference_popup->set_size(Size2(width, height));
}

void AgentDock::_filter_chat_references(const String &p_query) {
	if (chat_reference_rows == nullptr) {
		return;
	}
	while (chat_reference_rows->get_child_count() > 0) {
		Node *child = chat_reference_rows->get_child(0);
		chat_reference_rows->remove_child(child);
		child->queue_free();
	}
	chat_reference_filtered.clear();
	const String query = p_query.strip_edges().to_lower();
	// dsh concatenates the file candidates then the session candidates, so the
	// two sections keep their order and only the query narrows them.
	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < chat_reference_catalog.size(); i++) {
			if (chat_reference_catalog[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary candidate = chat_reference_catalog[i];
			const String kind = String(candidate.get("kind", ""));
			const bool wants_session = kind == "session";
			if (wants_session != (pass == 1)) {
				continue;
			}
			const String path = String(candidate.get("path", ""));
			const String label = String(candidate.get("label", ""));
			if (!query.is_empty() && !path.to_lower().contains(query) && !label.to_lower().contains(query)) {
				continue;
			}
			chat_reference_filtered.push_back(candidate);
			if (chat_reference_filtered.size() >= 8) {
				break;
			}
		}
		if (chat_reference_filtered.size() >= 8) {
			break;
		}
	}
	chat_reference_selected = CLAMP(chat_reference_selected, 0, MAX(0, chat_reference_filtered.size() - 1));

	for (int i = 0; i < chat_reference_filtered.size(); i++) {
		const Dictionary candidate = chat_reference_filtered[i];
		const String kind = String(candidate.get("kind", "file"));
		PanelContainer *row = memnew(PanelContainer);
		row->set_name(vformat("ChatReferenceRow%d", i));
		HBoxContainer *line = memnew(HBoxContainer);
		line->add_theme_constant_override("separation", 8);
		row->add_child(line);

		Label *kind_label = memnew(Label);
		kind_label->set_text(kind == "folder" ? TTR("Folder") : (kind == "session" ? TTR("Session") : TTR("File")));
		kind_label->set_custom_minimum_size(Size2(44, 0));
		kind_label->add_theme_font_size_override("font_size", 12);
		kind_label->add_theme_color_override("font_color", kAgentMuted);
		kind_label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		line->add_child(kind_label);

		Label *name_label = memnew(Label);
		const String label = String(candidate.get("label", ""));
		name_label->set_text(kind == "folder" ? label + "/" : label);
		name_label->set_custom_minimum_size(Size2(110, 0));
		name_label->set_clip_text(true);
		name_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		name_label->add_theme_font_size_override("font_size", 14);
		name_label->add_theme_color_override("font_color", kAgentText);
		name_label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		line->add_child(name_label);

		Label *path_label = memnew(Label);
		path_label->set_text(String(candidate.get("path", "")));
		path_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		path_label->set_clip_text(true);
		path_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		path_label->add_theme_font_size_override("font_size", 12);
		path_label->add_theme_color_override("font_color", kAgentMuted);
		path_label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		line->add_child(path_label);

		row->set_mouse_filter(Control::MOUSE_FILTER_STOP);
		row->connect("gui_input", callable_mp(this, &AgentDock::_on_chat_reference_row_input).bind(i));
		row->connect("mouse_entered", callable_mp(this, &AgentDock::_hover_chat_reference).bind(i));
		chat_reference_rows->add_child(row);
	}
	_apply_chat_reference_selection();
	if (chat_reference_popup != nullptr && chat_reference_popup->is_visible()) {
		_place_chat_reference_popup();
	}
}

void AgentDock::_apply_chat_reference_selection() {
	if (chat_reference_rows == nullptr) {
		return;
	}
	for (int i = 0; i < chat_reference_rows->get_child_count(); i++) {
		PanelContainer *row = Object::cast_to<PanelContainer>(chat_reference_rows->get_child(i));
		if (row == nullptr) {
			continue;
		}
		const bool selected = i == chat_reference_selected;
		Ref<StyleBoxFlat> style = _agent_stylebox(
				selected ? Color(0.14f, 0.22f, 0.34f, 0.72f) : Color(0, 0, 0, 0),
				selected ? Color(0.42f, 0.62f, 0.9f, 0.5f) : Color(0, 0, 0, 0),
				8, 7, selected ? 1 : 0);
		row->add_theme_style_override("panel", style);
	}
}

void AgentDock::_move_chat_reference(int p_step) {
	if (chat_reference_filtered.is_empty()) {
		return;
	}
	const int count = chat_reference_filtered.size();
	chat_reference_selected = (chat_reference_selected + p_step + count) % count;
	_apply_chat_reference_selection();
}

void AgentDock::_hover_chat_reference(int p_index) {
	if (p_index < 0 || p_index >= chat_reference_filtered.size() || p_index == chat_reference_selected) {
		return;
	}
	chat_reference_selected = p_index;
	_apply_chat_reference_selection();
}

void AgentDock::_on_chat_reference_row_input(const Ref<InputEvent> &p_event, int p_index) {
	const Ref<InputEventMouseButton> button = p_event;
	if (button.is_valid() && button->is_pressed() && button->get_button_index() == MouseButton::LEFT) {
		_run_chat_reference(p_index);
	}
}

void AgentDock::_run_chat_reference(int p_index) {
	if (p_index < 0 || p_index >= chat_reference_filtered.size() || chat_input == nullptr) {
		return;
	}
	const Dictionary candidate = chat_reference_filtered[p_index];
	const String kind = String(candidate.get("kind", "file"));
	const String path = String(candidate.get("path", ""));
	const bool directory = kind == "folder";
	const String mention = kind == "session" ? path : _chat_reference_mention(path, directory);
	const String text = chat_input->get_text();
	const int anchor = chat_reference_anchor >= 0 ? chat_reference_anchor : text.rfind("@");
	// Replace the in-progress '@query' token with the mention; a folder keeps
	// the popup open so the next level can be picked.
	const String replaced = anchor >= 0 ? text.substr(0, anchor) + mention : text + mention;
	chat_input->set_text(replaced);
	chat_input->set_caret_column(replaced.length());
	chat_input->grab_focus();
	if (directory) {
		_close_chat_reference_popup();
		_open_chat_reference_popup(String(), replaced.length());
		return;
	}
	_close_chat_reference_popup();
}

void AgentDock::_open_chat_command_popup(const String &p_query) {
	if (chat_command_popup == nullptr || chat_command_rows == nullptr) {
		return;
	}
	if (chat_command_catalog.is_empty()) {
		Dictionary model_command;
		model_command["name"] = "model";
		model_command["detail"] = TTR("Choose model and reasoning effort");
		chat_command_catalog.push_back(model_command);

		Dictionary models_command;
		models_command["name"] = "models";
		models_command["detail"] = TTR("Manage the provider model catalog");
		chat_command_catalog.push_back(models_command);

		Dictionary settings_command;
		settings_command["name"] = "settings";
		settings_command["detail"] = TTR("Open provider connection settings");
		chat_command_catalog.push_back(settings_command);

		Dictionary new_command;
		new_command["name"] = "new";
		new_command["detail"] = TTR("Start a new conversation");
		chat_command_catalog.push_back(new_command);

		Dictionary plan_command;
		plan_command["name"] = "plan";
		plan_command["detail"] = TTR("Toggle plan mode: plan first, execute after");
		chat_command_catalog.push_back(plan_command);

		Dictionary view_command;
		view_command["name"] = "view";
		view_command["detail"] = TTR("Transcript detail: compact, standard, detailed, verbose");
		chat_command_catalog.push_back(view_command);
	}
	chat_command_query = p_query;
	chat_command_selected = 0;
	_filter_chat_commands(p_query);
	chat_command_popup->set_visible(true);
	chat_command_popup->move_to_front();
	_place_chat_command_popup();
	callable_mp(this, &AgentDock::_place_chat_command_popup).call_deferred();
}

void AgentDock::_close_chat_command_popup() {
	if (chat_command_popup != nullptr) {
		chat_command_popup->hide();
	}
}

void AgentDock::_place_chat_command_popup() {
	if (chat_command_popup == nullptr || chat_input == nullptr) {
		return;
	}
	const Rect2 viewport_rect = get_viewport_rect();
	const int rows = MAX(1, chat_command_filtered.size());
	int width = 360;
	int height = 34 + rows * 33 + 20;
	height = MIN(height, MAX(120, int(viewport_rect.size.y) - 24));
	const Vector2 input_pos = chat_input->get_global_transform().get_origin();
	const Size2 input_size = chat_input->get_size();
	Vector2 popup_pos(input_pos.x, input_pos.y - height - 8);
	popup_pos.x = CLAMP(popup_pos.x, 8.0f, MAX(8.0f, viewport_rect.size.x - width - 8));
	if (popup_pos.y < 8) {
		popup_pos.y = input_pos.y + input_size.y + 8;
	}
	chat_command_popup->set_position(popup_pos);
	chat_command_popup->set_size(Size2(width, height));
}

void AgentDock::_filter_chat_commands(const String &p_query) {
	if (chat_command_rows == nullptr) {
		return;
	}
	while (chat_command_rows->get_child_count() > 0) {
		// Detach first so the row count tracks the filtered list immediately;
		// queue_free alone leaves the old rows in the tree until the next frame.
		// Always take index 0: removing a child shifts later indices down, so a
		// forward counting loop would leave half of the stale rows behind.
		Node *child = chat_command_rows->get_child(0);
		chat_command_rows->remove_child(child);
		child->queue_free();
	}
	chat_command_filtered.clear();

	const String query = p_query.strip_edges().to_lower();
	// dsh filterOptions matches on label and detail with a case-insensitive
	// substring test; fuzzyCandidates then ranks plain prefix hits first and
	// keeps equal scores in catalogue order.
	Array prefix_hits;
	Array other_hits;
	for (int i = 0; i < chat_command_catalog.size(); i++) {
		if (chat_command_catalog[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary command = chat_command_catalog[i];
		const String name = String(command.get("name", "")).to_lower();
		const String detail = String(command.get("detail", "")).to_lower();
		if (!query.is_empty() && !name.contains(query) && !detail.contains(query)) {
			continue;
		}
		if (!query.is_empty() && name.begins_with(query)) {
			prefix_hits.push_back(chat_command_catalog[i]);
		} else {
			other_hits.push_back(chat_command_catalog[i]);
		}
	}
	for (int i = 0; i < prefix_hits.size(); i++) {
		chat_command_filtered.push_back(prefix_hits[i]);
	}
	for (int i = 0; i < other_hits.size(); i++) {
		chat_command_filtered.push_back(other_hits[i]);
	}

	if (chat_command_selected >= chat_command_filtered.size()) {
		chat_command_selected = 0;
	}
	if (chat_command_hint != nullptr) {
		chat_command_hint->set_visible(!chat_command_filtered.is_empty());
	}

	for (int i = 0; i < chat_command_filtered.size(); i++) {
		const Dictionary command = chat_command_filtered[i];
		// A flat button keeps the row clickable by a mouse and drivable by the
		// agent's press action, which a bare PanelContainer is not.
		Button *row = memnew(Button);
		row->set_name(vformat("ChatCommandRow%d", i));
		row->set_flat(true);
		row->set_focus_mode(Control::FOCUS_NONE);
		row->set_clip_text(true);
		row->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
		row->set_text(vformat("/%s   %s", String(command.get("name", "")), String(command.get("detail", ""))));
		row->set_mouse_filter(Control::MOUSE_FILTER_STOP);
		row->connect("pressed", callable_mp(this, &AgentDock::_run_chat_command).bind(i));
		row->connect("gui_input", callable_mp(this, &AgentDock::_on_chat_command_row_input).bind(i));
		row->connect("mouse_entered", callable_mp(this, &AgentDock::_hover_chat_command).bind(i));
		chat_command_rows->add_child(row);
	}
	_apply_chat_command_selection();
	if (chat_command_popup != nullptr && chat_command_popup->is_visible()) {
		_place_chat_command_popup();
	}
}

void AgentDock::_apply_chat_command_selection() {
	if (chat_command_rows == nullptr) {
		return;
	}
	for (int i = 0; i < chat_command_rows->get_child_count(); i++) {
		BaseButton *row = Object::cast_to<BaseButton>(chat_command_rows->get_child(i));
		if (row == nullptr) {
			continue;
		}
		const bool selected = i == chat_command_selected;
		Ref<StyleBoxFlat> style = _agent_stylebox(
				selected ? Color(0.14f, 0.22f, 0.34f, 0.72f) : Color(0, 0, 0, 0),
				selected ? Color(0.42f, 0.62f, 0.9f, 0.5f) : Color(0, 0, 0, 0),
				8, 7, selected ? 1 : 0);
		row->add_theme_style_override("normal", style);
		row->add_theme_style_override("hover", style);
		row->add_theme_style_override("pressed", style);
		row->add_theme_style_override("focus", memnew(StyleBoxEmpty));
	}
}

void AgentDock::_move_chat_command(int p_step) {
	if (chat_command_filtered.is_empty()) {
		return;
	}
	const int count = chat_command_filtered.size();
	chat_command_selected = (chat_command_selected + p_step + count) % count;
	_apply_chat_command_selection();
}

void AgentDock::_hover_chat_command(int p_index) {
	if (p_index < 0 || p_index >= chat_command_filtered.size() || p_index == chat_command_selected) {
		return;
	}
	chat_command_selected = p_index;
	_apply_chat_command_selection();
}

void AgentDock::_on_chat_command_row_input(const Ref<InputEvent> &p_event, int p_index) {
	const Ref<InputEventMouseButton> button = p_event;
	if (button.is_valid() && button->is_pressed() && button->get_button_index() == MouseButton::LEFT) {
		_run_chat_command(p_index);
	}
}

bool AgentDock::_handle_composer_popup_key(const Ref<InputEvent> &p_event) {
	// Reference wins when both are somehow up: it was opened last by typing.
	if (chat_reference_popup != nullptr && chat_reference_popup->is_visible()) {
		const Ref<InputEventKey> key = p_event;
		if (!key.is_valid() || !key->is_pressed() || key->is_echo()) {
			return false;
		}
		switch (key->get_keycode()) {
			case Key::UP:
				_move_chat_reference(-1);
				return true;
			case Key::DOWN:
				_move_chat_reference(1);
				return true;
			case Key::ESCAPE:
				_close_chat_reference_popup();
				return true;
			case Key::ENTER:
			case Key::KP_ENTER:
			case Key::TAB:
				_run_chat_reference(chat_reference_selected);
				return true;
			default:
				return false;
		}
	}
	return _handle_chat_command_key(p_event);
}

bool AgentDock::_handle_chat_command_key(const Ref<InputEvent> &p_event) {
	if (chat_command_popup == nullptr || !chat_command_popup->is_visible()) {
		return false;
	}
	const Ref<InputEventKey> key = p_event;
	if (!key.is_valid() || !key->is_pressed() || key->is_echo()) {
		return false;
	}
	switch (key->get_keycode()) {
		case Key::UP:
			_move_chat_command(-1);
			return true;
		case Key::DOWN:
			_move_chat_command(1);
			return true;
		case Key::ESCAPE:
			_close_chat_command_popup();
			return true;
		case Key::ENTER:
		case Key::KP_ENTER:
		case Key::TAB:
			_run_chat_command(chat_command_selected);
			return true;
		default:
			return false;
	}
}

void AgentDock::_cycle_chat_view_mode() {
	const char *modes[] = { "compact", "standard", "detailed", "verbose" };
	int next = 0;
	for (int i = 0; i < 4; i++) {
		if (chat_view_mode == String(modes[i])) {
			next = (i + 1) % 4;
			break;
		}
	}
	chat_view_mode = String(modes[next]);
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings != nullptr) {
		settings->set_setting("agent/llm/view_mode", chat_view_mode);
	}
	// Fold state belongs to the previous mode; keeping stale turn/step
	// expansions would show rows the new mode says are closed.
	expanded_cards.clear();
	last_cards_signature = String();
	AgentHost *host = AgentHost::get_singleton();
	if (host != nullptr) {
		_render_chat(host);
	}
	if (chat_status != nullptr) {
		status_hold_ms = OS::get_singleton()->get_ticks_msec() + 2000;
		chat_status->set_text(vformat("Transcript view: %s", chat_view_mode));
	}
}

void AgentDock::_run_chat_command(int p_index) {
	if (p_index < 0 || p_index >= chat_command_filtered.size()) {
		return;
	}
	const Dictionary command = chat_command_filtered[p_index];
	const String name = String(command.get("name", ""));
	if (chat_input != nullptr) {
		chat_input->set_text(String());
	}
	_close_chat_command_popup();
	if (name == "model") {
		_open_chat_model_popup();
	} else if (name == "models") {
		_open_models_dialog();
	} else if (name == "settings") {
		_open_settings();
	} else if (name == "new") {
		_reset_chat();
	} else if (name == "plan") {
		AgentHost *host = AgentHost::get_singleton();
		if (host != nullptr) {
			const bool active = bool(host->llm_plan_state(host->chat_active_id()).get("active", false));
			const Dictionary out = host->llm_set_chat_plan_mode(host->chat_active_id(), !active);
			if (bool(out.get("ok", false))) {
				_refresh_chat_plan_chip();
				if (chat_status != nullptr) {
					chat_status->set_text(active ? TTR("Plan mode off. The next message executes.")
												 : TTR("Plan mode on. The next message only plans."));
				}
			} else if (chat_status != nullptr) {
				chat_status->set_text(vformat(TTR("Could not toggle plan mode: %s"), _error_message_label(String(out.get("message", "")))));
			}
		}
	} else if (name == "view") {
		_cycle_chat_view_mode();
	}
}

void AgentDock::_on_chat_model_search_changed(const String &p_text) {
	_populate_chat_model_list(p_text);
}

void AgentDock::_on_chat_reasoning_selected(int p_index) {
	if (chat_reasoning_select == nullptr || p_index < 0) {
		return;
	}
	const String effort = String(chat_reasoning_select->get_item_metadata(p_index)).strip_edges();
	if (effort.is_empty()) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	// G-DSH: pick effort the way dsh does it — as part of one conversation's
	// model selection. Other chats keep their own choice instead of being
	// silently reconfigured.
	const Dictionary applied = host->llm_set_chat_effort(host->chat_active_id(), effort);
	if (!bool(applied.get("ok", false))) {
		if (chat_status != nullptr) {
			chat_status->set_text(String(applied.get("message", TTR("Could not change reasoning effort"))));
		}
		return;
	}
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings != nullptr) {
		// Remember the last pick so fresh conversations start from it; the
		// conversation itself already owns the value applied above.
		settings->set_setting("agent/llm/reasoning_effort", effort);
	}
	if (chat_status != nullptr) {
		chat_status->set_text(vformat(TTR("Effort: %s"), _reasoning_label(effort)));
	}
	_rebuild_chat_model_effort_menu();
	if (chat_model_menu_effort_value != nullptr) {
		chat_model_menu_effort_value->set_text(_reasoning_label(effort));
	}
	_close_chat_model_popup();
	_render_chat_model(host);
}

void AgentDock::_on_chat_model_selected(int p_index) {
	if (p_index < 0 || chat_model_list == nullptr || chat_model_status == nullptr) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	String model = String(chat_model_list->get_item_metadata(p_index)).strip_edges();
	String route;
	const Variant raw_meta = chat_model_list->get_item_metadata(p_index);
	if (raw_meta.get_type() == Variant::DICTIONARY) {
		const Dictionary meta = raw_meta;
		route = String(meta.get("provider", "")).strip_edges();
		model = String(meta.get("model", "")).strip_edges();
	}
	if (model.is_empty()) {
		return;
	}
	// One commit per click: provider + model (+ the conversation's effort), the
	// way dsh's select({provider, model, reasoningEffort}) behaves.
	Dictionary selection;
	selection["model"] = model;
	if (!route.is_empty()) {
		selection["provider"] = route;
	}
	// A model switch carries the effort too: if the target model does not offer
	// the conversation's previous level, fall back to its own default instead of
	// sending an unsupported value upstream.
	_load_model_reasoning_metadata();
	const String target_route = route.is_empty()
			? String(host->llm_state_chat(host->chat_active_id()).get("provider", String())).strip_edges()
			: route;
	const Dictionary target_reasoning = _reasoning_metadata_for_model(model, target_route);
	const Array target_efforts = target_reasoning.get("efforts", Array());
	String target_effort = String(host->llm_state_chat(host->chat_active_id()).get("reasoning_effort", String())).strip_edges();
	bool target_effort_known = false;
	for (int i = 0; i < target_efforts.size(); i++) {
		if (String(target_efforts[i]) == target_effort) {
			target_effort_known = true;
			break;
		}
	}
	if (!target_efforts.is_empty() && !target_effort_known) {
		target_effort = String(target_reasoning.get("default", String())).strip_edges();
		if (target_effort.is_empty()) {
			target_effort = String(target_efforts[0]);
		}
	}
	if (!target_effort.is_empty() && !target_efforts.is_empty()) {
		selection["reasoning_effort"] = target_effort;
	}
	const Dictionary reply = host->llm_select_chat_selection(host->chat_active_id(), selection);
	if (!bool(reply.get("ok", false))) {
		chat_model_status->set_text(TTR("Switch failed: ") + _error_message_label(String(reply.get("message", "unknown error"))));
		return;
	}
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings != nullptr) {
		settings->set_setting("agent/llm/model", model);
	}
	if (default_model_label != nullptr) {
		default_model_label->set_text(model);
	}
	_close_chat_model_popup();
	_rebuild_chat_model_menu();
	if (chat_model_menu_model_value != nullptr) {
		chat_model_menu_model_value->set_text(model);
	}
	chat_status->set_text(vformat(TTR("Switched this chat to %s"), model));
	_render_chat_model(host);
}

void AgentDock::_open_models_from_chat() {
	if (chat_model_popup != nullptr) {
		chat_model_popup->hide();
	}
	_open_settings();
	_open_models_dialog();
}

void AgentDock::_render_chat_model(AgentHost *p_host) {
	_refresh_chat_plan_chip();
	if (p_host == nullptr || chat_model_button == nullptr) {
		return;
	}
	const Dictionary described = p_host->llm_describe();
	const Dictionary state = p_host->llm_state_chat(p_host->chat_active_id());
	String model = String(state.get("model", described.get("model", ""))).strip_edges();
	if (model.is_empty()) {
		model = String(described.get("model", "")).strip_edges();
	}
	// G-DSH: effort is per conversation, so the live chat state wins over the
	// global default and only the latter is used as a fallback.
	const String effort = String(state.get("reasoning_effort", described.get("reasoning_effort", "auto"))).strip_edges();
	const String active_route = String(state.get("provider", described.get("provider", ""))).strip_edges();
	_sync_chat_reasoning_for_model(model, effort, active_route);
	const Dictionary reasoning_meta = _reasoning_metadata_for_model(model, active_route);
	const Array reasoning_efforts = reasoning_meta.get("efforts", Array());
	const String reasoning_default = String(reasoning_meta.get("default", String())).strip_edges();
	String effective_effort = effort;
	bool effort_known = false;
	for (int i = 0; i < reasoning_efforts.size(); i++) {
		if (String(reasoning_efforts[i]) == effective_effort) {
			effort_known = true;
			break;
		}
	}
	if (!effort_known) {
		effective_effort = reasoning_default.is_empty() ? String("auto") : reasoning_default;
	}
	const bool has_reasoning_efforts = reasoning_efforts.size() > 0;
	const String effort_label = has_reasoning_efforts ? _reasoning_label(effective_effort) : String();
	String chip_model = model;
	const int chip_slash = chip_model.rfind("/");
	if (chip_slash >= 0 && chip_slash + 1 < chip_model.length()) {
		chip_model = chip_model.substr(chip_slash + 1);
	}
	const String model_label = chip_model.is_empty() ? TTR("Select model") : _shorten(chip_model, 22);
	// The chip's visible text lives in its child labels; letting the Button keep
	// its own text too drew a second copy underneath and made the name and the
	// effort caption look superimposed.
	chat_model_button->set_text(String());
	if (chat_model_chip_name != nullptr) {
		chat_model_chip_name->set_text(model_label);
	}
	if (chat_model_chip_effort != nullptr) {
		chat_model_chip_effort->set_text(effort_label);
		chat_model_chip_effort->set_visible(has_reasoning_efforts);
	}
	String model_tooltip = model.is_empty()
			? TTR("No default model yet; click to choose or open Manage Models to add a provider")
			: vformat(TTR("Current chat model: %s\nClick to switch; new chats reuse the last choice"), model);
	if (has_reasoning_efforts) {
		model_tooltip = model.is_empty()
				? TTR("No default model yet; click to choose or open Manage Models to add a provider")
				: vformat(TTR("Current chat model: %s | thinking %s\nClick to switch; new chats reuse the last choice"), model, effort_label);
	}
	chat_model_button->set_tooltip_text(model_tooltip);
	if (chat_model_menu_model_value != nullptr) {
		chat_model_menu_model_value->set_text(model.is_empty() ? TTR("Select model") : model);
	}
	if (chat_model_menu_effort_value != nullptr && has_reasoning_efforts) {
		chat_model_menu_effort_value->set_text(effort_label);
	}
	const String phase = String(state.get("phase", "idle"));
	chat_model_button->set_disabled(phase == "streaming" || phase == "waiting_approval");
	// dsh surfaces an unroutable route right where the user would read it, and
	// keeps the seat clickable so the fix is one click away.
	const Dictionary route_state = p_host->llm_route_status(active_route);
	if (bool(route_state.get("ok", false)) && !bool(route_state.get("routable", true)) && chat_status != nullptr) {
		chat_status->set_text(vformat(TTR("Provider %s is not routable: %s"),
				String(route_state.get("display_name", active_route)), String(route_state.get("reason", ""))));
	}
}

void AgentDock::_sync_theme_from_settings() {
	const String theme_id = EditorAtmosphere::current_style();
	_apply_ui_theme(_agent_theme_index(theme_id), false);
}

void AgentDock::_apply_ui_theme(int p_theme, bool p_persist) {
	const int next_theme = CLAMP(p_theme, 0, 3);
	const bool style_changed = next_theme != ui_theme_id;
	ui_theme_id = next_theme;
	const String style_id = _agent_theme_id(ui_theme_id);
	const bool custom = ui_theme_id != 0;
	const EditorAtmosphere::Palette palette = EditorAtmosphere::get_palette(style_id);
	const Color accent = custom ? (style_id == "sakura" ? palette.glow : palette.accent) : kAgentAccent;
	const Color surface = custom ? palette.surface : kAgentPanel;
	const Color surface_alt = custom ? palette.surface_alt : kAgentPanel2;

	// Rebuild the dock theme so every inherited surface, not only the header
	// and composer, follows the same palette as the rest of the editor.
	set_theme(_make_agent_theme(style_id));

	if (atmosphere != nullptr) {
		atmosphere->set_mode(ui_theme_id);
	}
	if (ui_theme_select != nullptr && ui_theme_select->get_selected() != ui_theme_id) {
		ui_theme_select->select(ui_theme_id);
	}
	if (theme_preview_atmosphere != nullptr) {
		theme_preview_atmosphere->set_mode(ui_theme_id);
	}
	if (theme_preview_panel != nullptr) {
		Ref<StyleBoxFlat> preview_style = _agent_stylebox(
				custom ? surface_alt : kAgentPanel2,
				custom ? Color(accent.r, accent.g, accent.b, 0.62f) : kAgentBorder,
				10, 0, 1);
		theme_preview_panel->add_theme_style_override("panel", preview_style);
	}
	if (theme_preview_title != nullptr) {
		switch (ui_theme_id) {
			case 1:
				theme_preview_title->set_text(TTR("Starry Night"));
				break;
			case 2:
				theme_preview_title->set_text(TTR("Deep Ocean"));
				break;
			case 3:
				theme_preview_title->set_text(TTR("Sakura Night"));
				break;
			default:
				theme_preview_title->set_text(TTR("Graphite"));
				break;
		}
	}
	if (theme_preview_desc != nullptr) {
		switch (ui_theme_id) {
			case 1:
				theme_preview_desc->set_text(TTR("Quiet midnight chrome, a sparse star field and one cool accent. Opaque docks keep every label readable."));
				break;
			case 2:
				theme_preview_desc->set_text(TTR("Deep-water slate with a soft surface line, faint caustics and sparse bubbles. Opaque docks keep labels readable."));
				break;
			case 3:
				theme_preview_desc->set_text(TTR("Ink-black manga paper with a hot-magenta accent, a hard panel edge, sparse screentone and drifting petals."));
				break;
			default:
				theme_preview_desc->set_text(TTR("Static surfaces for long editing sessions; the action accent stays blue."));
				break;
		}
	}

	if (header_panel != nullptr) {
		Color header_bg = custom ? surface : kAgentPanel;
		header_bg.a = 1.0f;
		Ref<StyleBoxFlat> header_style = _agent_stylebox(
				header_bg,
				custom ? Color(accent.r, accent.g, accent.b, 0.36f) : kAgentBorder, 0, 2, 0);
		header_style->set_border_width(SIDE_BOTTOM, 1);
		header_style->set_border_color(custom
				? Color(accent.r, accent.g, accent.b, 0.58f) : kAgentBorder);
		header_panel->add_theme_style_override("panel", header_style);
	}

	if (chat_composer != nullptr) {
		Color composer_bg = custom ? surface_alt : kAgentPanel;
		composer_bg.a = 1.0f;
		Ref<StyleBoxFlat> composer_style = _agent_stylebox(
				composer_bg,
				custom ? Color(accent.r, accent.g, accent.b, 0.42f) : kAgentBorder,
				4, 8, 1);
		composer_style->set_corner_radius_all(4);
		composer_style->set_shadow_color(custom
				? Color(accent.r, accent.g, accent.b, 0.10f) : Color(0, 0, 0, 0.14f));
		composer_style->set_shadow_size(2);
		composer_style->set_shadow_offset(Vector2(0, 1));
		chat_composer->add_theme_style_override("panel", composer_style);
	}

	if (chat_send != nullptr) {
		const Color send_bg = custom ? accent.darkened(0.52f) : Color(0.2549f, 0.4431f, 0.9020f);
		const Color send_bg_hover = custom ? accent.darkened(0.34f) : Color(0.3451f, 0.5333f, 0.9608f);
		const Color send_bg_pressed = custom ? accent.darkened(0.64f) : Color(0.1922f, 0.3569f, 0.7608f);
		const Color send_border = custom ? accent.lightened(0.12f) : Color(0.4157f, 0.6000f, 0.9647f, 0.55f);
		Ref<StyleBoxFlat> send_normal = _agent_stylebox(send_bg, send_border, 17, 0, 1);
		send_normal->set_shadow_color(Color(accent.r, accent.g, accent.b, 0.16f));
		send_normal->set_shadow_size(3);
		Ref<StyleBoxFlat> send_hover = _agent_stylebox(send_bg_hover, send_border.lightened(0.15f), 17, 0, 1);
		send_hover->set_shadow_color(Color(accent.r, accent.g, accent.b, 0.24f));
		send_hover->set_shadow_size(4);
		Ref<StyleBoxFlat> send_pressed = _agent_stylebox(send_bg_pressed, send_border.darkened(0.12f), 17, 0, 1);
		Ref<StyleBoxFlat> send_disabled = _agent_stylebox(
				Color(0.20f, 0.22f, 0.26f), Color(0.24f, 0.26f, 0.31f), 17, 0, 1);
		send_normal->set_corner_radius_all(17);
		send_hover->set_corner_radius_all(17);
		send_pressed->set_corner_radius_all(17);
		send_disabled->set_corner_radius_all(17);
		chat_send->add_theme_style_override("normal", send_normal);
		chat_send->add_theme_style_override("hover", send_hover);
		chat_send->add_theme_style_override("pressed", send_pressed);
		chat_send->add_theme_style_override("disabled", send_disabled);
	}

	if (chat_team_badge != nullptr) {
		chat_team_badge->add_theme_color_override("font_color",
				custom ? accent.lightened(0.42f) : Color(0.55f, 0.76f, 1.0f));
	}

	if (p_persist) {
		EditorSettings *settings = EditorSettings::get_singleton();
		if (settings != nullptr) {
			// The global key is authoritative; publish it first so the settings
			// notification sees a consistent style before the legacy key follows.
			settings->set_setting("interface/theme/atmosphere", EditorAtmosphere::display_name(style_id));
			settings->set_setting("agent/ui/theme", style_id);
		}
	}

	if (style_changed) {
		// Cards carry per-instance styleboxes, so they must be rebuilt after the
		// new palette is fully published, not while the old theme is still current.
		callable_mp(this, &AgentDock::_refresh_cards_after_theme).call_deferred();
	}
}

void AgentDock::_refresh_cards_after_theme() {
	AgentHost *host = AgentHost::get_singleton();
	if (chat_cards != nullptr) {
		last_cards_signature = String();
		if (host != nullptr) {
			_render_chat(host);
		}
	}
	if (chat_empty != nullptr) {
		const bool custom_atmosphere = EditorAtmosphere::current_style() != "graphite";
		const float chip_tint = custom_atmosphere ? 0.03f : 0.22f;
		const float chip_border = custom_atmosphere ? 0.16f : 0.34f;
		for (int i = 0; i < 4; i++) {
			Node *chip_node = chat_empty->find_child("ChatEmptyChip" + itos(i), true, false);
			PanelContainer *chip = Object::cast_to<PanelContainer>(chip_node);
			if (chip == nullptr) {
				continue;
			}
			const Color accent = _agent_chip_accent(i);
			chip->add_theme_style_override("panel",
					_agent_stylebox(_agent_tinted_surface(accent, chip_tint),
							_agent_tinted_border(accent, chip_border), 8, 10, 1));
		}
		Node *badge_node = chat_empty->find_child("ChatEmptyBadge", true, false);
		PanelContainer *badge = Object::cast_to<PanelContainer>(badge_node);
		if (badge != nullptr) {
			const Color badge_accent = _agent_chip_accent(0);
			badge->add_theme_style_override("panel",
					_agent_stylebox(_agent_tinted_surface(badge_accent, custom_atmosphere ? 0.06f : 0.18f),
							_agent_tinted_border(badge_accent, custom_atmosphere ? 0.22f : 0.42f), 28, 0, 1));
			if (badge->get_child_count() > 0) {
				Label *badge_text = Object::cast_to<Label>(badge->get_child(0));
				if (badge_text != nullptr) {
					badge_text->add_theme_color_override("font_color", badge_accent.lightened(0.42f));
				}
			}
		}
	}
}

void AgentDock::_on_ui_theme_selected(int p_index) {
	_apply_ui_theme(p_index, true);
}

void AgentDock::_refresh_mcp_page() {
	if (mcp_status_label == nullptr || mcp_server_list == nullptr) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		mcp_status_label->set_text(TTR("Agent host is not available."));
		return;
	}
	const Dictionary config = host->mcp_config_text();
	if (mcp_config_path_label != nullptr) {
		const String path = String(config.get("path", ""));
		mcp_config_path_label->set_text(bool(config.get("exists", false))
				? vformat(TTR("Config: %s"), path)
				: vformat(TTR("Config: %s (not created yet)"), path));
	}
	const Dictionary status = host->mcp_status();
	const Array servers = status.get("servers", Array());
	const bool loaded = bool(status.get("loaded", false));
	int running = 0;
	int tool_count = 0;
	for (int i = 0; i < servers.size(); i++) {
		if (servers[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary server = servers[i];
		if (bool(server.get("running", false))) {
			running += 1;
		}
		tool_count += int(server.get("tools", 0));
	}
	mcp_status_label->set_text(loaded ? vformat(TTR("Loaded: %d server(s), %d remote tool(s)."), running, tool_count) : TTR("Not loaded yet. The first agent turn loads MCP servers."));
	for (int i = mcp_server_list->get_child_count() - 1; i >= 0; i--) {
		Node *child = mcp_server_list->get_child(i);
		mcp_server_list->remove_child(child);
		child->queue_free();
	}
	for (int i = 0; i < servers.size(); i++) {
		if (servers[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary server = servers[i];
		const String server_name = String(server.get("name", "mcp"));
		const String transport = String(server.get("transport", "stdio"));
		const int tools = int(server.get("tools", 0));
		const String error = String(server.get("error", ""));
		const bool is_running = bool(server.get("running", false));
		Label *row = memnew(Label);
		row->set_name("McpServerRow");
		row->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
		row->add_theme_font_size_override("font_size", 14);
		if (is_running && error.is_empty()) {
			row->set_text(vformat(TTR("%s · %s · %d tool(s) · running"), server_name, transport, tools));
			row->add_theme_color_override("font_color", kAgentText);
		} else {
			row->set_text(vformat(TTR("%s · %s · %d tool(s) · %s"), server_name, transport, tools, error.is_empty() ? TTR("stopped") : error));
			row->add_theme_color_override("font_color", kAgentMuted);
		}
		mcp_server_list->add_child(row);
	}
}

void AgentDock::_on_mcp_reload() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	host->mcp_reload();
	_refresh_mcp_page();
}

void AgentDock::_on_mcp_config_open() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || mcp_config_dialog == nullptr || mcp_config_edit == nullptr) {
		return;
	}
	const Dictionary config = host->mcp_config_text();
	mcp_config_edit->set_text(String(config.get("text", "")));
	if (mcp_config_dialog_path != nullptr) {
		mcp_config_dialog_path->set_text(String(config.get("path", "")));
	}
	if (mcp_config_error != nullptr) {
		mcp_config_error->set_text(String());
		mcp_config_error->set_visible(false);
	}
	mcp_config_dialog->popup_centered(Vector2i(720, 600));
	mcp_config_edit->grab_focus();
}

void AgentDock::_on_mcp_config_save() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr || mcp_config_edit == nullptr || mcp_config_dialog == nullptr) {
		return;
	}
	const Dictionary saved = host->mcp_save_config(mcp_config_edit->get_text());
	if (!bool(saved.get("ok", false))) {
		if (mcp_config_error != nullptr) {
			mcp_config_error->set_text(String(saved.get("message", TTR("Could not save the MCP config."))));
			mcp_config_error->set_visible(true);
		}
		mcp_config_dialog->popup_centered(Vector2i(720, 600));
		return;
	}
	if (mcp_config_error != nullptr) {
		mcp_config_error->set_text(String());
		mcp_config_error->set_visible(false);
	}
	mcp_config_dialog->hide();
	_refresh_mcp_page();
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
	_rebuild_profile_rows();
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
	if (ui_theme_select != nullptr) {
		ui_theme_select->select(ui_theme_id);
	}
	_refresh_mcp_page();
	settings_dialog->popup_centered(Vector2i(760, 760));
}

void AgentDock::_refresh_tier_button(const String &p_tier) {
	if (tier_button == nullptr) {
		return;
	}
	const String label = _tier_label(p_tier);
	// MenuButton's flat style draws no arrow on its own, so restore the explicit
	// affordance the tier used to carry. The glyph is decoration outside the
	// translated label; the popup itself is still the menu.
	const String display = label + "  " + String::utf8("⌄");
	if (tier_button->get_text() != display) {
		tier_button->set_text(display);
	}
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
		chat_status->set_text(vformat(TTR("Model configured: %s / %s."), _provider_display_label(provider_id), model));
	} else {
		chat_status->set_text(TTR("Configuration saved, but an API key or model is still missing; complete it to start chatting."));
	}
	if (models_dialog != nullptr) {
		models_dialog->hide();
	}
	settings_dialog->hide();
	_render_chat(host);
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
		out["message"] = _error_message_label(String(mode_result.get("message", TTR("Failed to switch work mode"))));
	} else if (bool(out.get("policy_loaded", false)) && !bool(out.get("policy_valid", false))) {
		out["ok"] = false;
		out["message"] = _error_message_label(String(out.get("error", TTR("Team policy is invalid"))));
	}
	last_role_signature = String();
	if (chat_status != nullptr) {
		if (bool(out.get("ok", false))) {
			chat_status->set_text(vformat(TTR("Team policy reloaded: %d roles, default %s."),
					int(out.get("role_count", 0)), _role_label(String(out.get("default_role", "")))));
		} else {
			chat_status->set_text(vformat(TTR("Team policy reload failed: %s"), _error_message_label(String(out.get("message", out.get("error", ""))))));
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
		cache_status->set_text(vformat(TTR("Cache cleared: %d entries, %d hits, %d misses"),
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
		problems_status->set_text(vformat(TTR("Scan failed: %s"), result.code));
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
	problems_status->set_text(vformat(TTR("%d errors / %d warnings"), errors, warnings));
	if (diagnostics.is_empty()) {
		problems_view->add_text(TTR("No diagnostics. If no scene is open, open one first."));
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
				problems_status->set_text(vformat(TTR("Jumped to %s:%d"), path, line));
			} else {
				problems_status->set_text(vformat(TTR("Jump failed: %s"), path));
			}
			return;
		}
	}
	if (path.ends_with(".tscn") || path.ends_with(".scn")) {
		ei->open_scene_from_path(path);
		problems_status->set_text(vformat(TTR("Opened scene %s"), path));
		return;
	}
	problems_status->set_text(vformat(TTR("Cannot jump to %s"), path));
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
		diff_status->set_text(TTR("The diff is empty."));
		return;
	}
	Dictionary args;
	args["patch"] = patch;
	const ToolResult result = host->call_tool("workspace.apply_patch", args, true, false);
	diff_view->clear();
	if (!result.ok) {
		diff_status->set_text(vformat(TTR("Preview failed: %s"), result.code));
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
	diff_status->set_text(TTR("Preview passed; nothing has been written."));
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
		diff_status->set_text(vformat(TTR("Accept failed: %s"), result.code));
		diff_view->clear();
		diff_view->push_color(Color(1, 0.45f, 0.45f));
		diff_view->add_text(result.message);
		diff_view->pop();
		return;
	}
	has_pending_diff = false;
	pending_patch = String();
	_set_diff_buttons_enabled(false);
	diff_status->set_text(TTR("Accepted and written to disk."));
	_render_diff(result.data, result.message, true);
	refresh(host->get_snapshot());
}

void AgentDock::_reject_diff() {
	has_pending_diff = false;
	pending_patch = String();
	_set_diff_buttons_enabled(false);
	diff_status->set_text(TTR("Rejected; nothing was written."));
	diff_view->clear();
	diff_view->add_text(TTR("No changes were applied."));
}

void AgentDock::_acknowledge_changes() {
	if (changes_bar == nullptr) {
		return;
	}
	changes_acknowledged = true;
	changes_bar->set_visible(false);
	if (chat_status != nullptr) {
		chat_status->set_text(TTR("This round of changes is kept; you can still review it later."));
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
			? TTR("Explain the changes in the current review and point out the risks.")
			: vformat(TTR("Explain the changes in %s and point out the risks."), path);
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
		String message = String(result.get("message", TTR("Apply failed"))).strip_edges();
		const Array conflicts = result.get("conflicts", Array());
		if (!conflicts.is_empty() && conflicts[0].get_type() == Variant::DICTIONARY) {
			const Dictionary first = conflicts[0];
			message = vformat(TTR("%s: %s"), String(first.get("path", "")), String(first.get("reason", message)));
		}
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(TTR("Apply failed; no files were written: %s"), message));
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
			chat_status->set_text(vformat(TTR("Applied %d files; pending records cleared."), applied));
		} else {
			chat_status->set_text(TTR("No files to apply."));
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
			chat_status->set_text(vformat(TTR("Reverted %d files to their pre-write state."), reverted));
		} else if (reverted > 0) {
			chat_status->set_text(vformat(
					TTR("Reverted %d files; %d skipped (changed after writing or not text) and remain pending."),
					reverted, skipped + failed));
		} else {
			chat_status->set_text(vformat(
					TTR("No files were reverted; %d skipped (changed after writing, not text, or no pre-write baseline)."),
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
		diff_view->add_text(TTR("\nThe patch was already applied; nothing changed this time.\n"));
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
			active_title = "New Chat";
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
		String chat_title = String(chat.get("title", "New Chat")).strip_edges();
		if (chat_title.is_empty()) {
			chat_title = "New Chat";
		}
		// Keep the active chat visible even when it does not match the query, so
		// filtering never hides which conversation the next turn will use.
		if (!filter.is_empty() && id != active && chat_title.to_lower().find(filter) < 0) {
			continue;
		}
		chat_select->add_item(_shorten(chat_title, 48) + (bool(chat.get("busy", false)) ? TTR(" | Running") : String()));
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
					? TTR("Today")
					: ((updated_dt.get("year", 0) == yesterday_dt.get("year", -1) &&
							updated_dt.get("month", 0) == yesterday_dt.get("month", -1) &&
							updated_dt.get("day", 0) == yesterday_dt.get("day", -1))
							? TTR("Yesterday")
							: TTR("Earlier"));
			if (group != current_group) {
				current_group = group;
				Label *group_label = memnew(Label);
				group_label->set_name("ChatHistoryGroup");
				group_label->set_text(group);
				group_label->add_theme_font_size_override("font_size", 12);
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
			String detail = vformat(TTR("%02d:%02d | %d messages"), hour, minute, message_count);
			if (approval_count > 0) {
				detail += vformat(TTR(" | %d approvals"), approval_count);
			}
			if (busy) {
				detail = TTR("Running | ") + detail;
			}
			Button *row = memnew(Button);
			row->set_name("ChatHistoryItem");
			row->set_text(String::utf8(id == active ? "● " : "   ") + _shorten(chat_title, 32) + "\n" + detail);
			row->set_flat(true);
			row->set_text_alignment(HORIZONTAL_ALIGNMENT_LEFT);
			row->set_clip_text(false);
			row->set_focus_mode(Control::FOCUS_ALL);
			row->set_custom_minimum_size(Size2(0, 44));
			row->add_theme_font_size_override("font_size", 13);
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
		empty->set_text(filter.is_empty() ? TTR("No chats yet") : TTR("No matching chats"));
		empty->add_theme_font_size_override("font_size", 13);
		empty->add_theme_color_override("font_color", kAgentMuted);
		history_list->add_child(empty);
	}
	if (history_clear_done != nullptr) {
		history_clear_done->set_disabled(finished_count == 0);
		history_clear_done->set_tooltip_text(finished_count == 0
				? TTR("No finished chats to clear")
				: vformat(TTR("Delete %d chats that are not running or current; confirmation required"), finished_count));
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
		role_select->add_item(TTR("No team policy configured"));
		role_select->set_disabled(true);
		role_select->set_tooltip_text(TTR("The project root has no .agent/team_policy.json; tools are not restricted by role"));
		if (roles_menu != nullptr) {
			roles_menu->set_disabled(true);
			roles_menu->set_text(TTR("Multi-role"));
		}
		role_status->set_text(TTR("Unrestricted"));
		return;
	}
	if (!valid) {
		role_select->add_item(TTR("Invalid policy (deny all)"));
		role_select->set_disabled(true);
		role_select->set_tooltip_text(_error_message_label(String(policy.get("error", ""))));
		if (roles_menu != nullptr) {
			roles_menu->set_disabled(true);
			roles_menu->set_text(TTR("Multi-role"));
		}
		role_status->set_text(TTR("Deny All"));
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
				? vformat(TTR("Shared %d | domain %d | exclusive %d"), shared_count, bundle_count, exclusive_count)
				: vformat(TTR("Allow %d / deny %d"), allow_count, deny_count);
		role_select->add_item(vformat(String::utf8("%s%s · %s"),
				label, is_default ? TTR(" (default)") : String(), scope));
		const int index = role_select->get_item_count() - 1;
		role_select->set_item_metadata(index, name);
		const String description = String(role.get("description", ""));
		role_select->set_item_tooltip(index, description.is_empty()
						? (layered
										? vformat(TTR("%d tools; shared %d, domain %d, exclusive %d; %d deny rules"),
												  tool_count, shared_count, bundle_count, exclusive_count, deny_count)
										: vformat(TTR("%d allow rules; %d deny rules; deny wins"), allow_count, deny_count))
						: description);
		if (!active_roles.is_empty() && name == String(active_roles[0])) {
			selected_index = index;
		}
		if (roles_menu != nullptr) {
			roles_menu->get_popup()->add_check_item(vformat("%s%s",
					label, is_default ? TTR(" (default)") : String()));
			const int menu_index = roles_menu->get_popup()->get_item_count() - 1;
			roles_menu->get_popup()->set_item_metadata(menu_index, name);
			roles_menu->get_popup()->set_item_tooltip(menu_index, description.is_empty()
							? (layered
											? vformat(TTR("%d tools; shared %d, domain %d, exclusive %d"), tool_count, shared_count, bundle_count, exclusive_count)
											: vformat(TTR("Allow %d / deny %d; deny wins"), allow_count, deny_count))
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
		role_status->set_text(vformat(TTR("Current %s (%d roles)"), visible_roles, active_roles.size()));
	} else {
		role_status->set_text(vformat(TTR("Current %s"), visible_roles));
	}
	if (role_select->get_item_count() > 0) {
		role_select->set_tooltip_text(vformat(TTR("Primary role: %s\nPolicy file: %s\nDefault role: %s\nSwitching the primary role clears additional roles; use the Multi-role menu to add them"),
				visible_roles, String(policy.get("path", "")), _role_label(default_role)));
	}
	if (roles_menu != nullptr) {
		if (active_roles.size() > 1) {
			roles_menu->set_text(vformat(TTR("Multi-role (%d)"), active_roles.size()));
		} else {
			roles_menu->set_text(TTR("Multi-role"));
		}
		roles_menu->set_tooltip_text(vformat(TTR("Current: %s\nPolicy: %s\nAllow sets are combined; any role can deny"),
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
			role_status->set_text(vformat(TTR("Switch failed: %s"), _error_message_label(String(out.get("message", "")))));
		}
		last_role_signature = String();
		return;
	}
	last_role_signature = String();
	_render_roles(host);
	if (chat_status != nullptr) {
		chat_status->set_text(vformat(TTR("Chat primary role switched to %s; additional roles cleared."), role));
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
			role_status->set_text(TTR("Keep at least one role"));
		}
		return;
	}
	const Dictionary out = host->llm_set_roles(chat_id, next);
	if (!bool(out.get("ok", false))) {
		last_role_signature = String();
		_render_roles(host);
		if (role_status != nullptr) {
			role_status->set_text(vformat(TTR("Switch failed: %s"), _error_message_label(String(out.get("message", "")))));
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
		chat_status->set_text(vformat(TTR("Chat roles set to %s; the next tool surface uses the combined set, with deny taking priority."), joined));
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
		chat_raw_toggle->set_text(chat_raw_visible ? TTR("Cards") : TTR("Raw"));
	}
}

void AgentDock::_close_card_details() {
	if (card_dialog != nullptr) {
		card_dialog->hide();
	}
}

void AgentDock::_show_artifact_preview(const String &p_path) {
	if (artifact_preview == nullptr || artifact_preview_image == nullptr) {
		return;
	}
	const Ref<Texture2D> texture = _load_preview_texture_cached(p_path);
	if (texture.is_null()) {
		if (chat_status != nullptr) {
			chat_status->set_text(vformat(TTR("Cannot preview %s"), p_path));
		}
		return;
	}
	artifact_preview_current_path = p_path;
	_apply_artifact_badge(artifact_preview_kind, p_path);
	const String extension = p_path.get_extension().to_upper();
	const int64_t size = int64_t(FileAccess::get_size(p_path));
	String meta = size > 0 ? String::humanize_size(uint64_t(size)) : String();
	if (texture->get_width() > 0 && texture->get_height() > 0) {
		if (!meta.is_empty()) {
			meta += String::utf8("  ·  ");
		}
		meta += vformat("%d × %d", texture->get_width(), texture->get_height());
	}
	if (!extension.is_empty()) {
		if (!meta.is_empty()) {
			meta += String::utf8("  ·  ");
		}
		meta += extension;
	}
	artifact_preview_title->set_text(p_path.get_file());
	artifact_preview_meta->set_text(meta);
	artifact_preview_path->set_text(p_path);
	artifact_preview->set_tooltip_text(p_path);
	artifact_preview_image->set_texture(texture);
	artifact_preview->set_visible(true);
	if (artifact_receipt_card != nullptr) {
		// The receipt repeats what the preview already shows; hiding it frees
		// transcript space while the image is open.
		artifact_receipt_card->set_visible(false);
	}
	if (chat_split != nullptr) {
		// Bias the split toward the transcript. The preview gets a stable
		// inspector-sized pane while the conversation keeps the majority.
		chat_split->call_deferred("set_split_offset", 0);
	}
}

void AgentDock::_hide_artifact_preview() {
	if (artifact_preview != nullptr) {
		artifact_preview->set_visible(false);
	}
	if (artifact_receipt_card != nullptr) {
		artifact_receipt_card->set_visible(true);
	}
	if (artifact_preview_expanded) {
		artifact_preview_expanded = false;
		if (chat_body_scroll != nullptr) {
			chat_body_scroll->set_visible(true);
		}
		if (artifact_preview_expand != nullptr) {
			artifact_preview_expand->set_text(TTR("Expand"));
		}
	}
	chat_follow_bottom = true;
}

void AgentDock::_toggle_artifact_expanded() {
	if (artifact_preview == nullptr || artifact_preview_expand == nullptr) {
		return;
	}
	artifact_preview_expanded = !artifact_preview_expanded;
	if (chat_body_scroll != nullptr) {
		chat_body_scroll->set_visible(!artifact_preview_expanded);
	}
	artifact_preview_expand->set_text(artifact_preview_expanded ? TTR("Back to Chat") : "Expand");
	if (chat_split != nullptr) {
		chat_split->call_deferred("set_split_offset", 0);
	}
}

void AgentDock::_reveal_current_artifact() {
	if (!artifact_preview_current_path.is_empty()) {
		_reveal_artifact(artifact_preview_current_path);
	}
}

void AgentDock::_open_card_details(Dictionary p_card) {
	if (card_dialog == nullptr || card_detail == nullptr) {
		return;
	}
	const String kind = String(p_card.get("kind", "message"));
	const String status = String(p_card.get("status", "info"));
	const String card_title = String(p_card.get("title", TTR("Cards")));
	const String tool = String(p_card.get("tool", ""));
	const String call_id = String(p_card.get("call_id", ""));
	const String content = String(p_card.get("content", ""));
	const Dictionary args = p_card.get("args", Dictionary());

	String text = card_title + "\n";
	text += vformat(TTR("Type: %s    Status: %s\n"), _card_kind_label(kind), _status_label(status));
	if (!tool.is_empty()) {
		text += vformat(TTR("Tool: %s\n"), tool);
	}
	if (!call_id.is_empty()) {
		text += vformat(TTR("Call: %s\n"), call_id);
	}
	if (!args.is_empty()) {
		text += TTR("\nArguments\n") + JSON::stringify(args, "  ") + "\n";
	}
	if (!content.is_empty()) {
		text += TTR("\nContent\n") + content + "\n";
	}
	const String result_text = String(p_card.get("result_text", ""));
	if (!result_text.is_empty() && result_text != content) {
		text += TTR("\nResult\n") + result_text + "\n";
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
	card_detail_title->set_text(kind == "artifact" && !image_path.is_empty()
			? vformat(TTR("Artifact Preview: %s"), _shorten(card_title, 40))
			: TTR("Card Details | ") + _shorten(card_title, 40));
	const bool can_edit_args = kind == "tool" && bool(p_card.get("retryable", false)) && !call_id.is_empty();
	if (card_retry_edit != nullptr) {
		card_retry_edit->set_visible(can_edit_args);
	}
	card_retry_payload = can_edit_args ? p_card : Dictionary();
	card_dialog->set_visible(true);
	card_dialog->move_to_front();
}

void AgentDock::_apply_scroll(RichTextLabel *p_view, int p_line, const String &p_meta_key, const String &p_meta_value) {
	if (p_view == nullptr) {
		return;
	}
	p_view->scroll_to_line(p_line);
	p_view->set_meta(p_meta_key, p_meta_value);
}

void AgentDock::_retry_last_turn() {
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary out = host->llm_retry_chat(host->chat_active_id());
	if (!bool(out.get("ok", false)) && chat_status != nullptr) {
		chat_status->set_text(vformat(String::utf8("Retry failed: %s"),
				_error_message_label(String(out.get("message", "")))));
	}
}

void AgentDock::_jump_to_latest() {
	if (chat_body_scroll == nullptr) {
		return;
	}
	VScrollBar *bar = chat_body_scroll->get_v_scroll_bar();
	if (bar == nullptr) {
		return;
	}
	chat_scroll_guard = true;
	bar->set_value(MAX(0.0, bar->get_max() - bar->get_page()));
	chat_follow_bottom = true;
	chat_scroll_guard = false;
	if (chat_jump_row != nullptr) {
		chat_jump_row->set_visible(false);
	}
}

void AgentDock::_copy_card_message(Button *p_button, const String &p_content) {
	// Clipboard is the only place this text is useful after the fact; the
	// button reports what happened and the next rebuild puts the label back.
	if (!p_content.is_empty()) {
		DisplayServer::get_singleton()->clipboard_set(p_content);
	}
	if (p_button != nullptr) {
		p_button->set_text(TTR("Copied"));
	}
}

void AgentDock::_locate_card(const String &p_kind, const String &p_call_id) {
	// Task and activity detail belong to the team drawer. Never switch to a
	// hidden legacy workspace tab from a transcript card.
	(void)p_kind;
	(void)p_call_id;
	_open_workbench();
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

static bool _md_table_separator(const String &p_line) {
	// A pipe row only becomes a table when the next line is the markdown
	// separator (`| --- | :--: |`); prose that happens to contain a pipe stays
	// prose, and a half-streamed table falls back to text until it is complete.
	const String line = p_line.strip_edges();
	if (line.find("|") < 0 || line.find("-") < 0) {
		return false;
	}
	const PackedStringArray cells = line.split("|");
	int ruled = 0;
	for (int i = 0; i < cells.size(); i++) {
		String cell = cells[i].strip_edges();
		if (cell.is_empty()) {
			continue;
		}
		if (cell.begins_with(":")) {
			cell = cell.substr(1);
		}
		if (cell.ends_with(":")) {
			cell = cell.substr(0, cell.length() - 1);
		}
		if (cell.is_empty()) {
			return false;
		}
		for (int c = 0; c < cell.length(); c++) {
			if (cell[c] != '-') {
				return false;
			}
		}
		ruled++;
	}
	return ruled >= 1;
}

static PackedStringArray _md_table_cells(const String &p_line) {
	String line = p_line.strip_edges();
	if (line.begins_with("|")) {
		line = line.substr(1);
	}
	if (line.ends_with("|")) {
		line = line.substr(0, line.length() - 1);
	}
	PackedStringArray cells = line.split("|");
	for (int i = 0; i < cells.size(); i++) {
		cells.set(i, cells[i].strip_edges());
	}
	return cells;
}

static int _md_widest_token(const String &p_text) {
	// Column width should fit the longest unbreakable token, not the whole cell:
	// a column of prose can wrap, an identifier like CharacterBody2D can not.
	int widest = 0;
	int run = 0;
	for (int i = 0; i < p_text.length(); i++) {
		const char32_t ch = p_text[i];
		if (ch == ' ' || ch == '\t') {
			widest = MAX(widest, run);
			run = 0;
		} else if (ch >= 0x2E80) {
			widest = MAX(widest, run);
			widest = MAX(widest, 2);
			run = 0;
		} else {
			run++;
		}
	}
	return MAX(widest, run);
}

Array AgentDock::_markdown_blocks(const String &p_text, const Array &p_mentions) {
	// Prose and tables are separate blocks: a table is built through the
	// RichTextLabel table API so its columns can claim width by content, which
	// bbcode's fixed `[table=N]` equal split can not do in a narrow dock.
	const String text = p_text.replace("\r\n", "\n");
	const PackedStringArray lines = text.split("\n");
	Array blocks;
	String out;
	bool in_code = false;
	auto flush_text = [&]() {
		if (out.is_empty()) {
			return;
		}
		Dictionary block;
		block["type"] = "text";
		block["bbcode"] = out;
		blocks.push_back(block);
		out = String();
	};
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
		if (raw_line.find("|") >= 0 && line_index + 1 < lines.size() &&
				_md_table_separator(lines[line_index + 1])) {
			const PackedStringArray header = _md_table_cells(raw_line);
			const int cols = header.size();
			int end = line_index + 2;
			while (end < lines.size()) {
				const String row = lines[end];
				if (row.strip_edges().is_empty() || row.find("|") < 0) {
					break;
				}
				end++;
			}
			if (end > line_index + 2 && cols > 0) {
				flush_text();
				Array weights;
				for (int c = 0; c < cols; c++) {
					weights.push_back(4);
				}
				Array header_cells;
				for (int c = 0; c < cols; c++) {
					const String cell = c < header.size() ? header[c] : String();
					weights.set(c, MIN(28, MAX(int(weights[c]), _md_widest_token(cell))));
					header_cells.push_back(_markdown_inline_to_bbcode(cell, p_mentions, true));
				}
				Array rows;
				for (int r = line_index + 2; r < end; r++) {
					const PackedStringArray cells = _md_table_cells(lines[r]);
					Array row_cells;
					for (int c = 0; c < cols; c++) {
						const String cell = c < cells.size() ? cells[c] : String();
						weights.set(c, MIN(28, MAX(int(weights[c]), _md_widest_token(cell))));
						row_cells.push_back(_markdown_inline_to_bbcode(cell, p_mentions, false));
					}
					rows.push_back(row_cells);
				}
				Dictionary table;
				table["type"] = "table";
				table["cols"] = cols;
				table["header"] = header_cells;
				table["rows"] = rows;
				table["weights"] = weights;
				blocks.push_back(table);
				line_index = end - 1;
				continue;
			}
		}
		String line = raw_line;
		if (line.begins_with("### ") || line.begins_with("## ") || line.begins_with("# ")) {
			const int prefix = line.begins_with("### ") ? 4 : (line.begins_with("## ") ? 3 : 2);
			out += _markdown_inline_to_bbcode(line.substr(prefix), p_mentions, true) + "\n";
			continue;
		}
		if (line.begins_with("- ") || line.begins_with("* ")) {
			line = String::utf8("• ") + line.substr(2);
		}
		out += _markdown_inline_to_bbcode(line, p_mentions) + "\n";
	}
	if (in_code) {
		out += "[/code]\n";
	}
	flush_text();
	return blocks;
}

void AgentDock::_render_markdown(RichTextLabel *p_label, const String &p_text, const Array &p_mentions) {
	const Array blocks = _markdown_blocks(p_text, p_mentions);
	p_label->clear();
	for (int b = 0; b < blocks.size(); b++) {
		if (blocks[b].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary block = blocks[b];
		if (String(block.get("type", "")) == "text") {
			p_label->append_text(String(block.get("bbcode", "")));
			continue;
		}
		const int cols = int(block.get("cols", 0));
		if (cols <= 0) {
			continue;
		}
		const Array header = block.get("header", Array());
		const Array rows = block.get("rows", Array());
		const int available = chat_body_scroll != nullptr ? int(chat_body_scroll->get_size().x) : 520;
		if (cols >= 3 && available < 460) {
			// A three-column CJK table can not keep its columns apart in a narrow
			// dock; stacking each row as a labelled mini-card stays readable.
			for (int r = 0; r < rows.size(); r++) {
				const Array cells = rows[r];
				for (int c = 0; c < cols; c++) {
					const String cell = c < cells.size() ? String(cells[c]) : String();
					if (c == 0) {
						p_label->append_text(cell.is_empty() ? String("[b]—[/b]") : "[b]" + cell + "[/b]");
					} else {
						const String head = c < header.size() ? String(header[c]) : String();
						if (!head.is_empty()) {
							p_label->append_text("[color=#" + kAgentMuted.to_html() + "]" + head + "[/color] ");
						}
						p_label->append_text(cell);
					}
					p_label->add_newline();
				}
				p_label->add_newline();
			}
			continue;
		}
		p_label->push_table(cols);
		const Array weights = block.get("weights", Array());
		for (int c = 0; c < cols; c++) {
			p_label->set_table_column_expand(c, true, c < weights.size() ? MAX(1, int(weights[c])) : 1);
		}
		auto draw_cell = [&](const String &p_cell, bool p_header) {
			p_label->push_cell();
			p_label->set_cell_padding(Rect2(7, 4, 7, 4));
			p_label->set_cell_border_color(kAgentBorder);
			p_label->set_cell_row_background_color(p_header ? Color(1, 1, 1, 0.05f) : Color(1, 1, 1, 0.025f),
					p_header ? Color(1, 1, 1, 0.05f) : Color(0, 0, 0, 0));
			p_label->append_text(p_cell);
			p_label->pop();
		};
		for (int c = 0; c < cols; c++) {
			draw_cell(c < header.size() ? String(header[c]) : String(), true);
		}
		for (int r = 0; r < rows.size(); r++) {
			const Array cells = rows[r];
			for (int c = 0; c < cols; c++) {
				draw_cell(c < cells.size() ? String(cells[c]) : String(), false);
			}
		}
		p_label->pop();
		p_label->add_newline();
	}
}

String AgentDock::_markdown_inline_to_bbcode(const String &p_line, const Array &p_mentions, bool p_bold_all) {
	// Inline escaping is shared by prose and table cells: the model writes
	// markdown brackets literally, while the bubble speaks bbcode.
	String line = p_line;
	String formatted;
	bool bold = p_bold_all;
	if (p_bold_all) {
		formatted += "[b]";
	}
	bool code = false;
	bool mention = false;
	for (int i = 0; i < line.length(); i++) {
		const char32_t ch = line[i];
		if (ch == '`') {
			if (!code && !p_mentions.is_empty()) {
				// dsh ui-deliverables resolves an inline-code token only when
				// it is exactly a produced path, or exactly the basename of
				// exactly one produced path; a shared basename stays inert
				// rather than opening the wrong file. The bbcode carries an
				// index so no path character can break the markup.
				const int close = line.find(String("`"), i + 1);
				const String token = close > i ? line.substr(i + 1, close - i - 1) : String();
				const int target = _mention_target(token, p_mentions);
				if (target >= 0) {
					const int index = chat_mention_targets.size();
					chat_mention_targets.push_back(String(p_mentions[target]));
					formatted += "[url=" + itos(index) + "]";
					mention = true;
					code = true;
					continue;
				}
			}
			if (mention) {
				formatted += "[/url]";
				mention = false;
				code = false;
			} else {
				formatted += code ? String("[/code]") : String("[code]");
				code = !code;
			}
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
	if (mention) {
		formatted += "[/url]";
	} else if (code) {
		formatted += "[/code]";
	}
	return formatted;
}

int AgentDock::_mention_target(const String &p_token, const Array &p_paths) const {
	if (p_token.is_empty()) {
		return -1;
	}
	const int exact = p_paths.find(p_token);
	if (exact >= 0) {
		return exact;
	}
	int basename_match = -1;
	for (int i = 0; i < p_paths.size(); i++) {
		if (String(p_paths[i]).get_file() != p_token) {
			continue;
		}
		if (basename_match >= 0) {
			// Two produced paths share this basename; a mention that guessed
			// between them could open the wrong file, so it stays inert.
			return -1;
		}
		basename_match = i;
	}
	return basename_match;
}

void AgentDock::_on_chat_mention_clicked(const Variant &p_meta) {
	const int index = int(p_meta);
	if (index < 0 || index >= chat_mention_targets.size()) {
		return;
	}
	_open_artifact(chat_mention_targets[index]);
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

void AgentDock::_toggle_think_row(const String &p_key, Label *p_body, Label *p_preview, Button *p_toggle) {
	if (p_body == nullptr) {
		return;
	}
	const bool open = !p_body->is_visible();
	p_body->set_visible(open);
	if (p_preview != nullptr) {
		p_preview->set_visible(!open);
	}
	if (p_toggle != nullptr) {
		String text = TTR("Think");
		if (bool(p_toggle->get_meta("live", false))) {
			text = TTR("thinking");
		}
		p_toggle->set_text(text);
	}
	expanded_cards[p_key] = open;
}

void AgentDock::_on_chat_scroll_value_changed(double p_value) {
	if (chat_scroll_guard || chat_body_scroll == nullptr) {
		return;
	}
	VScrollBar *bar = chat_body_scroll->get_v_scroll_bar();
	if (bar == nullptr) {
		return;
	}
	const double max_scroll = bar->get_max() - bar->get_page();
	chat_follow_bottom = max_scroll <= 0.0 || p_value >= max_scroll - 4.0;
	if (chat_jump_row != nullptr) {
		chat_jump_row->set_visible(!chat_follow_bottom && max_scroll > 0.0);
	}
}

void AgentDock::_on_chat_scroll_changed() {
	if (chat_body_scroll == nullptr) {
		return;
	}
	VScrollBar *bar = chat_body_scroll->get_v_scroll_bar();
	if (bar == nullptr) {
		return;
	}
	const int max_value = int(bar->get_max());
	const int page = int(bar->get_page());
	if (max_value == chat_scroll_last_max && page == chat_scroll_last_page) {
		return;
	}
	chat_scroll_last_max = max_value;
	chat_scroll_last_page = page;
	if (chat_follow_bottom) {
		_snap_chat_to_bottom();
	}
}

void AgentDock::_snap_chat_to_bottom() {
	if (chat_body_scroll == nullptr) {
		return;
	}
	VScrollBar *bar = chat_body_scroll->get_v_scroll_bar();
	if (bar == nullptr) {
		return;
	}
	const int target = MAX(0, int(bar->get_max() - bar->get_page()));
	chat_scroll_guard = true;
	chat_body_scroll->set_v_scroll(target);
	chat_scroll_guard = false;
}

void AgentDock::_scroll_chat_to_bottom(bool p_force) {
	if (chat_body_scroll == nullptr) {
		return;
	}
	if (!p_force && !chat_follow_bottom) {
		// The user scrolled up to read history; a rebuild must not yank the
		// transcript back to the tail. Only a new turn, an explicit jump or
		// returning from the artifact preview re-enables following.
		return;
	}
	// Keep following layout changes until the new receipt/approval rows are
	// sized. If the user scrolls up, value_changed turns following off.
	chat_follow_bottom = true;
	chat_scroll_last_max = -1;
	chat_scroll_last_page = -1;
	_snap_chat_to_bottom();
	chat_body_scroll->set_deferred("scroll_vertical", 1000000);
}

void AgentDock::_render_tool_group(const Array &p_cards, int p_start, int p_count, int p_ui_index) {
	if (chat_cards == nullptr || p_count < 1) {
		return;
	}
	const Dictionary first = p_cards[p_start];
	const String first_call = String(first.get("call_id", ""));
	const String group_key = String::utf8("tool_group:") +
			(first_call.is_empty() ? itos(p_ui_index) : first_call);
	const bool expanded = expanded_cards.has(group_key)
			? bool(expanded_cards[group_key])
			: chat_view_mode == "verbose";

	int failed = 0;
	int pending = 0;
	int total_ms = 0;
	int write_count = 0;
	Dictionary category_counts;
	Array category_order;
	Vector<String> target_paths;
	String running_category;
	String running_hint;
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
		const String category = _tool_category(tool);
		if (!category_counts.has(category)) {
			category_order.push_back(category);
		}
		category_counts[category] = int(category_counts.get(category, 0)) + 1;
		const String path = _tool_row_path(Dictionary(item.get("args", Dictionary())));
		if (!path.is_empty() && !target_paths.has(path)) {
			target_paths.push_back(path);
		}
		if (status == "running" || status == "streaming" || status == "pending") {
			running_category = category;
			running_hint = path;
		}
	}

	// Claude Code prints a run of tool calls as one sentence instead of a card:
	// the transcript keeps its reading rhythm and a thirty-call run still reads
	// as one line. Details stay one click away.
	VBoxContainer *panel = memnew(VBoxContainer);
	panel->set_name("ToolGroup" + itos(p_ui_index));
	panel->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	panel->set_meta("kind", "tool_group");
	panel->set_meta("group_key", group_key);
	panel->add_theme_constant_override("separation", 2);
	const bool all_done = failed == 0 && pending == 0;
	const String tool_style = EditorAtmosphere::current_style();
	Color group_accent = failed > 0 ? kAgentRed : all_done ? kAgentGreen : kAgentAccent;
	if (tool_style != "graphite" && failed == 0) {
		group_accent = EditorAtmosphere::get_palette(tool_style).accent;
	}
	chat_cards->add_child(panel);

	HBoxContainer *head = memnew(HBoxContainer);
	head->add_theme_constant_override("separation", 6);
	panel->add_child(head);

	Label *group_title = memnew(Label);
	group_title->set_name("ToolGroupTitle");
	String phrase;
	if (pending > 0 && !running_category.is_empty()) {
		phrase = _tool_category_phrase(running_category, true);
	} else if (!category_order.is_empty()) {
		phrase = _tool_category_summary(category_counts, category_order);
	} else {
		phrase = vformat("%d tool calls", p_count);
	}
	// One target in the run reads as the run's object ("Edited files · player.gd");
	// several targets would turn the header into a file list, which is what the
	// expanded rows are for.
	String full_target = !running_hint.is_empty() ? running_hint : (target_paths.size() == 1 ? String(target_paths[0]) : String());
	String target = full_target;
	if (!target.is_empty()) {
		phrase += String::utf8(" · ") + _shorten(target.trim_prefix("res://"), 38);
	}
	const String mark = failed > 0 ? String::utf8("✕ ") : pending > 0 ? String::utf8("… ") : String::utf8("✓ ");
	group_title->set_text(mark + phrase);
	group_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	group_title->set_tooltip_text(TTR("Consecutive tool calls; click any row to see arguments and results"));
	group_title->add_theme_font_size_override("font_size", 14);
	group_title->add_theme_color_override("font_color", group_accent);
	head->add_child(group_title);

	// A header that names a file is also the fastest way back into it: one click
	// opens the script or scene the run just touched, without hunting the tree.
	const String target_ext = full_target.get_extension().to_lower();
	if (!target_ext.is_empty() &&
			(target_ext == "tscn" || target_ext == "scn" || target_ext == "gd" || target_ext == "cs" ||
					target_ext == "shader" || target_ext == "gdshader" || target_ext == "txt" ||
					target_ext == "md" || target_ext == "json" || target_ext == "cfg")) {
		Button *anchor = memnew(Button);
		anchor->set_name("ToolGroupAnchor");
		anchor->set_text(String::utf8("↗"));
		anchor->set_flat(true);
		anchor->set_focus_mode(Control::FOCUS_ALL);
		anchor->set_tooltip_text(vformat(TTR("Open %s in the editor"), full_target));
		anchor->add_theme_font_size_override("font_size", 13);
		anchor->add_theme_color_override("font_color", kAgentMuted);
		anchor->add_theme_color_override("font_hover_color", kAgentAccent);
		anchor->connect("pressed", callable_mp(this, &AgentDock::_open_artifact).bind(full_target));
		head->add_child(anchor);
	}

	if (total_ms > 0) {
		Label *elapsed = memnew(Label);
		elapsed->set_name("ToolGroupTime");
		elapsed->set_text(vformat(String::utf8("%.1fs"), double(total_ms) / 1000.0));
		elapsed->add_theme_font_size_override("font_size", 12);
		elapsed->add_theme_color_override("font_color", kAgentMuted);
		head->add_child(elapsed);
	}

	Label *summary = memnew(Label);
	summary->set_name("ToolGroupSummary");
	summary->set_text(failed > 0
			? vformat("%d failed", failed)
			: pending > 0 ? "Running"
			: write_count > 0 ? vformat("%d writes", write_count)
			: "Read-only");
	summary->add_theme_font_size_override("font_size", 12);
	summary->add_theme_color_override("font_color",
			failed > 0 ? kAgentRed : pending > 0 ? kAgentAmber : kAgentMuted);
	head->add_child(summary);

	if (failed > 0) {
		// The group can recover without the reader hunting the one red row: keep
		// the successful calls and re-run only the failed ones.
		Button *retry = memnew(Button);
		retry->set_name("ToolGroupRetry");
		retry->set_text(TTR("Retry"));
		retry->set_flat(true);
		retry->set_focus_mode(Control::FOCUS_ALL);
		retry->set_tooltip_text(TTR("Keep the successful calls and re-run only the failed ones"));
		retry->add_theme_font_size_override("font_size", 12);
		retry->add_theme_color_override("font_color", kAgentRed);
		retry->add_theme_color_override("font_hover_color", kAgentText);
		retry->connect("pressed", callable_mp(this, &AgentDock::_retry_failed_steps));
		head->add_child(retry);
	}

	Button *toggle = memnew(Button);
	toggle->set_name("ToolGroupToggle");
	toggle->set_text(expanded ? "Collapse" : "Details");
	toggle->set_flat(true);
	toggle->set_focus_mode(Control::FOCUS_ALL);
	toggle->add_theme_font_size_override("font_size", 12);
	toggle->add_theme_color_override("font_color", kAgentMuted);
	toggle->add_theme_color_override("font_hover_color", kAgentText);
	toggle->set_tooltip_text(expanded ? TTR("Collapse tool details") : TTR("Expand tool details"));
	toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_card_expanded).bind(group_key));
	head->add_child(toggle);

	VBoxContainer *group_rows = memnew(VBoxContainer);
	group_rows->set_name("ToolGroupRows");
	group_rows->add_theme_constant_override("separation", 2);
	group_rows->set_visible(expanded);
	group_rows->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	// dsh clamps an expanded group to min(400px, 50vh) with faded edges: a thirty
	// call run must not push the answer out of the panel. The viewport is always
	// created and fitted to the measured content, so a short group never reserves
	// empty space and a long one scrolls inside itself.
	{
		Control *group_viewport = memnew(Control);
		group_viewport->set_name("ToolGroupViewport");
		group_viewport->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		group_viewport->set_clip_contents(true);
		group_viewport->set_custom_minimum_size(Size2(0,
				chat_view_mode == "verbose" ? 0.0f : _tool_group_max_height()));
		group_viewport->set_visible(expanded);
		panel->add_child(group_viewport);

		ScrollContainer *group_scroll = memnew(ScrollContainer);
		group_scroll->set_name("ToolGroupScroll");
		group_scroll->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
		group_scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
		group_viewport->add_child(group_scroll);
		group_scroll->add_child(group_rows);

		TextureRect *fade_top = memnew(TextureRect);
		fade_top->set_name("ToolGroupFadeTop");
		fade_top->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		fade_top->set_anchors_preset(Control::PRESET_TOP_WIDE);
		fade_top->set_offset(SIDE_BOTTOM, 14);
		fade_top->set_expand_mode(TextureRect::EXPAND_IGNORE_SIZE);
		fade_top->set_stretch_mode(TextureRect::STRETCH_SCALE);
		fade_top->set_texture(_tool_group_fade_texture(true));
		fade_top->set_visible(false);
		group_viewport->add_child(fade_top);

		TextureRect *fade_bottom = memnew(TextureRect);
		fade_bottom->set_name("ToolGroupFadeBottom");
		fade_bottom->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
		fade_bottom->set_anchors_preset(Control::PRESET_BOTTOM_WIDE);
		fade_bottom->set_offset(SIDE_TOP, -22);
		fade_bottom->set_expand_mode(TextureRect::EXPAND_IGNORE_SIZE);
		fade_bottom->set_stretch_mode(TextureRect::STRETCH_SCALE);
		fade_bottom->set_texture(_tool_group_fade_texture(false));
		fade_bottom->set_visible(false);
		group_viewport->add_child(fade_bottom);

		group_rows->connect("minimum_size_changed",
				callable_mp(this, &AgentDock::_fit_tool_group).bind(
						group_viewport->get_instance_id(), group_rows->get_instance_id(),
						fade_top->get_instance_id(), fade_bottom->get_instance_id(),
						p_count >= 5 && chat_view_mode != "verbose"));
		callable_mp(this, &AgentDock::_fit_tool_group)
				.bind(group_viewport->get_instance_id(), group_rows->get_instance_id(),
						fade_top->get_instance_id(), fade_bottom->get_instance_id(),
						p_count >= 5 && chat_view_mode != "verbose")
				.call_deferred();
	}

	for (int i = 0; i < p_count; i++) {
		if (p_cards[p_start + i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = p_cards[p_start + i];
		const String tool = String(item.get("tool", ""));
		const String status = String(item.get("status", "info"));
		const String call_id = String(item.get("call_id", ""));
		const String row_key = String::utf8("tool_row:") +
				(call_id.is_empty() ? group_key + ":" + itos(i) : call_id);
		const bool row_open = expanded_cards.has(row_key) && bool(expanded_cards[row_key]);
		const Dictionary args = item.get("args", Dictionary());
		const String path = _tool_row_path(args);
		const String raw_summary = _first_content_line(String(item.get("content", "")));
		// "已完成" carries no information the ✓ and the row itself do not already
		// say; the timeline reads better when a row only adds what it learned.
		const String summary_probe = raw_summary.strip_edges();
		const String summary_text = (summary_probe.contains(String::utf8("已完成")) || summary_probe.contains("Completed") ||
				summary_probe.contains("Done") || summary_probe.contains("done"))
				? String()
				: raw_summary;

		HBoxContainer *row = memnew(HBoxContainer);
		row->set_name("ToolGroupRow" + itos(p_start + i));
		row->add_theme_constant_override("separation", 4);
		row->set_custom_minimum_size(Size2(0, 26));
		group_rows->add_child(row);

		Button *row_button = memnew(Button);
		// Keep the established detail-button name and call metadata so existing
		// probes can still reach a tool row after grouping.
		row_button->set_name("CardDetails" + itos(p_start + i));
		row_button->set_flat(true);
		row_button->set_text_alignment(HORIZONTAL_ALIGNMENT_LEFT);
		row_button->set_clip_text(true);
		row_button->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		row_button->set_custom_minimum_size(Size2(0, 26));
		row_button->set_focus_mode(Control::FOCUS_ALL);
		row_button->set_meta("kind", "tool");
		row_button->set_meta("call_id", call_id);
		// The rail glyph is what makes this read as a timeline rather than a list
		// of buttons; it is plain text so nothing has to be themed.
		String line = vformat(String::utf8("│ %s  %s"), _tool_row_icon(status), _tool_row_label(tool));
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
		// The result line belongs on the row itself, not only inside the opened
		// group: a reader scanning the run wants "2 items" without a click.
		const String row_detail = String(item.get("detail", ""));
		if (!row_detail.is_empty()) {
			line += String::utf8("  ·  ") + _shorten(row_detail, 60);
		}
		row_button->set_text(line + (row_open ? String::utf8("  ▴") : String::utf8("  ▾")));
		row_button->add_theme_font_size_override("font_size", 14);
		row_button->add_theme_color_override("font_color",
				status == "failed" || status == "rejected" || status == "expired"
						? Color(1.0f, 0.62f, 0.62f)
						: status == "pending" || status == "running"
								? Color(1.0f, 0.78f, 0.45f)
								: kAgentText);
		row_button->set_tooltip_text(vformat(TTR("%s\n%s\n\nClick to expand details inline"),
				tool, path.is_empty() ? TTR("No path argument") : path));
		row_button->connect("pressed", callable_mp(this, &AgentDock::_toggle_card_expanded).bind(row_key));
		row->add_child(row_button);

		if (expanded && row_open) {
			PanelContainer *detail_panel = memnew(PanelContainer);
			detail_panel->set_name("ToolRowDetail" + itos(p_start + i));
			detail_panel->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			detail_panel->add_theme_style_override("panel",
					_agent_stylebox(kAgentPanel2, kAgentBorder, 6, 8, 1));
			RichTextLabel *detail_text = memnew(RichTextLabel);
			detail_text->set_name("ToolRowDetailText" + itos(p_start + i));
			detail_text->set_fit_content(true);
			detail_text->set_scroll_active(false);
			detail_text->set_selection_enabled(true);
			detail_text->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
			detail_text->add_theme_font_size_override("normal_font_size", 13);
			detail_text->add_theme_constant_override("line_separation", 2);
			String detail_body;
			const String args_text = _format_tool_args_readable(args);
			if (!args_text.is_empty()) {
				detail_body += TTR("Arguments") + "\n" + args_text;
			}
			String result_body = String(item.get("result_text", "")).strip_edges();
			if (result_body.is_empty()) {
				result_body = String(item.get("content", "")).strip_edges();
			}
			if (!result_body.is_empty()) {
				if (!detail_body.is_empty()) {
					detail_body += "\n\n";
				}
				detail_body += TTR("Result") + "\n" + _shorten(result_body, 1800);
			}
			detail_text->set_text(detail_body.strip_edges());
			detail_panel->add_child(detail_text);
			group_rows->add_child(detail_panel);
		}

		if (expanded) {
			// One failed call already has a group-level Retry in the header; a
			// second identical button on the row only adds noise. Multi-failure
			// runs keep per-row retries because each kind of call may need a
			// different decision.
			if (failed > 1 && bool(item.get("retryable", false)) && !call_id.is_empty()) {
				Button *retry = memnew(Button);
				retry->set_name("CardToolRetry");
				retry->set_text(TTR("Retry"));
				retry->set_focus_mode(Control::FOCUS_ALL);
				retry->set_tooltip_text(TTR("Re-run this failed tool call with the same arguments"));
				retry->set_meta("call_id", call_id);
				retry->connect("pressed", callable_mp(this, &AgentDock::_retry_tool).bind(call_id));
				row->add_child(retry);
			}
		}

		if (expanded && !row_open) {
			// A raw JSON dump turns one expanded tool group into a wall of text and
			// buries the result. Show the few scalar arguments that identify the
			// call, then a bounded head of the result.
			String args_brief;
			const Array keys = args.keys();
			int shown = 0;
			for (int k = 0; k < keys.size() && shown < 3; k++) {
				const String key = String(keys[k]);
				const Variant value = args[keys[k]];
				if (value.get_type() == Variant::ARRAY || value.get_type() == Variant::DICTIONARY) {
					continue;
				}
				// The model often emits whole numbers as floats; "400.0" reads like a
				// unit it never had, so integral floats print as integers.
				String value_text = String(value);
				if (value.get_type() == Variant::FLOAT) {
					const double d = value;
					if (Math::is_equal_approx(d, Math::round(d))) {
						value_text = itos(int64_t(Math::round(d)));
					}
				}
				if (!args_brief.is_empty()) {
					args_brief += ", ";
				}
				args_brief += key + "=" + value_text;
				shown++;
			}
			// The row already shows where it pointed; this line only adds the
			// arguments, and the full result stays in the tooltip and the card
			// dialog so one expanded group can not fill the whole panel.
			const String detail = args_brief.is_empty()
					? "(no arguments)"
					: vformat("Arguments %s", args_brief);
			Label *detail_label = memnew(Label);
			detail_label->set_name("ToolGroupDetail" + itos(p_start + i));
			detail_label->set_text(String::utf8("   ") + detail);
			detail_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
			detail_label->add_theme_font_size_override("font_size", 13);
			detail_label->add_theme_color_override("font_color", kAgentMuted);
			group_rows->add_child(detail_label);
			// dsh reads each tool family by its own fields (path, exit code,
			// churn); that line belongs under the call it describes.
			const String card_detail = String(Dictionary(p_cards[p_start + i]).get("detail", ""));
			if (!card_detail.is_empty() && card_detail != row_detail) {
				Label *result_label = memnew(Label);
				result_label->set_name("ToolGroupResult" + itos(p_start + i));
				result_label->set_text(String::utf8("   ") + card_detail);
				result_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
				result_label->add_theme_font_size_override("font_size", 13);
				result_label->add_theme_color_override("font_color", kAgentText);
				group_rows->add_child(result_label);
			}
			// Grouping is how tool results reach the transcript now, so a screenshot
			// result has to keep its thumbnail here as well; the standalone card path
			// is no longer where these rows land.
			const String row_image_path = String(item.get("image_path", ""));
			if (!row_image_path.is_empty()) {
				const Ref<Texture2D> row_texture = _load_preview_texture_cached(row_image_path);
				if (row_texture.is_valid()) {
					TextureButton *row_preview = memnew(TextureButton);
					row_preview->set_name("CardImage" + itos(p_start + i));
					row_preview->set_texture_normal(row_texture);
					row_preview->set_ignore_texture_size(true);
					row_preview->set_stretch_mode(TextureButton::STRETCH_KEEP_ASPECT_CENTERED);
					row_preview->set_custom_minimum_size(Size2(240, 135));
					row_preview->set_focus_mode(Control::FOCUS_ALL);
					row_preview->set_tooltip_text(TTR("Click to view the full screenshot\n") + row_image_path);
					row_preview->connect("pressed", callable_mp(this, &AgentDock::_open_card_details).bind(item));
					group_rows->add_child(row_preview);
				}
			}
			// Verbose exists to answer "what did it actually do?" A one-line
			// churn summary cannot answer that for a file read, a diff or a log,
			// so show the head of the real result in place. It stays bounded and
			// the card dialog still has the whole payload.
			if (chat_view_mode == "verbose") {
				const String result_payload = String(item.get("result_text", item.get("content", "")));
				String result_body = result_payload.strip_edges();
				if (result_body.length() > 1600) {
					result_body = result_body.substr(0, 1600) + String::utf8("\n…");
				}
				if (!result_body.is_empty() && result_body != card_detail) {
					Label *body_label = memnew(Label);
					body_label->set_name("ToolGroupBody" + itos(p_start + i));
					body_label->set_text(String::utf8("   ") + result_body);
					body_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
					body_label->add_theme_font_size_override("font_size", 13);
					body_label->add_theme_color_override("font_color", kAgentMuted);
					group_rows->add_child(body_label);
				}
			}
		}
	}
}

float AgentDock::_tool_group_max_height() const {
	// Verbose is the "show me everything" mode: the group grows to its content
	// instead of hiding behind a half-screen window with fade edges.
	if (chat_view_mode == "verbose") {
		return 100000.0f;
	}
	// dsh caps at min(400px, 50vh) of the transcript's own viewport. An editor
	// dock is tall while its chat area is not, so the chat body is the viewport
	// that matters: a group has to fit behind its header without hiding the
	// composer or the answer.
	if (chat_body_scroll != nullptr && chat_body_scroll->get_size().y > 0) {
		return MIN(400.0f, chat_body_scroll->get_size().y * 0.5f);
	}
	return MIN(400.0f, get_viewport_rect().size.y * 0.5f);
}

void AgentDock::_fit_tool_group(ObjectID p_viewport, ObjectID p_rows, ObjectID p_fade_top, ObjectID p_fade_bottom, bool p_force_max) {
	Control *viewport = Object::cast_to<Control>(ObjectDB::get_instance(p_viewport));
	VBoxContainer *rows = Object::cast_to<VBoxContainer>(ObjectDB::get_instance(p_rows));
	if (viewport == nullptr || rows == nullptr) {
		return;
	}
	const float max_h = _tool_group_max_height();
	const float content_h = rows->get_combined_minimum_size().y;
	// Autowrapped labels report a minimum height only once they have a width, so
	// a long group is sized to the cap directly instead of trusting an early
	// measurement that would leave it smaller than its content.
	const float target = p_force_max ? max_h : MIN(max_h, MAX(12.0f, content_h));
	if (Math::abs(viewport->get_custom_minimum_size().y - target) > 0.5f) {
		viewport->set_custom_minimum_size(Size2(0, target));
	}
	const bool clamped = p_force_max || content_h > max_h + 2.0f;
	Control *fade_top = Object::cast_to<Control>(ObjectDB::get_instance(p_fade_top));
	Control *fade_bottom = Object::cast_to<Control>(ObjectDB::get_instance(p_fade_bottom));
	if (fade_top != nullptr) {
		fade_top->set_visible(clamped);
	}
	if (fade_bottom != nullptr) {
		fade_bottom->set_visible(clamped);
	}
}

void AgentDock::_render_turn_row(int p_turn_id, const Dictionary &p_stats, bool p_open, int p_index) {
	// The folded form of one settled turn: same chrome as the Think row — a
	// quiet line, the transcript only when the reader opens it.
	HBoxContainer *row = memnew(HBoxContainer);
	row->set_name("TurnRow" + itos(p_turn_id));
	row->add_theme_constant_override("separation", 6);
	chat_cards->add_child(row);

	Button *toggle = memnew(Button);
	toggle->set_name("TurnToggle" + itos(p_turn_id));
	const int steps = int(p_stats.get("steps", 0));
	const int tools = int(p_stats.get("tools", 0));
	const int tokens = int(p_stats.get("tokens", 0));
	String line = vformat("Turn %d", p_turn_id);
	if (p_stats.has("prompt")) {
		line += String::utf8(" · “") + String(p_stats.get("prompt", "")) + String::utf8("”");
	}
	if (steps > 0) {
		line += String::utf8(" · ") + itos(steps) + (steps == 1 ? " step" : " steps");
	}
	if (tools > 0) {
		line += String::utf8(" · ") + itos(tools) + (tools == 1 ? " tool" : " tools");
	}
	if (tokens > 0) {
		line += String::utf8(" · ") + _format_token_count(tokens) + " tok";
	}
	const double started = double(p_stats.get("started", 0.0));
	const double ended = double(p_stats.get("ended", 0.0));
	if (started > 0.0 && ended > started) {
		line += String::utf8(" · ") + _run_elapsed_label(uint64_t((ended - started) * 1000.0));
	}
	if (bool(p_stats.get("failed", false))) {
		line += " · failed";
	}
	if (bool(p_stats.get("stopped", false))) {
		line += " · stopped";
	}
	toggle->set_text((p_open ? String::utf8("▾ ") : String::utf8("▸ ")) + line);
	toggle->set_flat(true);
	toggle->set_focus_mode(Control::FOCUS_ALL);
	toggle->add_theme_font_size_override("font_size", 13);
	toggle->add_theme_color_override("font_color", kAgentMuted);
	toggle->add_theme_color_override("font_hover_color", kAgentText);
	toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_card_expanded).bind(vformat("turn:%d", p_turn_id)));
	row->add_child(toggle);

	HSeparator *rule = memnew(HSeparator);
	rule->set_name("TurnRule" + itos(p_turn_id));
	rule->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	row->add_child(rule);

	const String copy_text = String(p_stats.get("copy", ""));
	if (!copy_text.is_empty()) {
		Button *copy = memnew(Button);
		copy->set_name("TurnCopy" + itos(p_turn_id));
		copy->set_text(TTR("Copy"));
		copy->set_flat(true);
		copy->set_focus_mode(Control::FOCUS_NONE);
		copy->add_theme_font_size_override("font_size", 12);
		copy->add_theme_color_override("font_color", kAgentMuted);
		copy->add_theme_color_override("font_hover_color", kAgentText);
		copy->connect("pressed", callable_mp(this, &AgentDock::_copy_card_message).bind(copy, copy_text));
		row->add_child(copy);
	}
}

void AgentDock::_add_turn_anchor(int p_turn) {
	if (chat_cards == nullptr) {
		return;
	}
	Control *anchor = memnew(Control);
	anchor->set_name("TurnAnchor" + itos(p_turn));
	anchor->set_custom_minimum_size(Size2(0, 0));
	anchor->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
	chat_cards->add_child(anchor);
}

void AgentDock::_scroll_to_turn(int p_turn) {
	if (chat_cards == nullptr || chat_body_scroll == nullptr) {
		return;
	}
	Control *anchor = Object::cast_to<Control>(chat_cards->find_child("TurnAnchor" + itos(p_turn), true, false));
	VScrollBar *bar = chat_body_scroll->get_v_scroll_bar();
	if (anchor == nullptr || bar == nullptr) {
		return;
	}
	// The anchor's offset inside the scroll content is stable no matter where the
	// transcript is currently scrolled; screen positions are not.
	Control *content = Object::cast_to<Control>(chat_body_scroll->find_child("ChatBody", true, false));
	if (anchor == nullptr || bar == nullptr || content == nullptr) {
		return;
	}
	const double target = anchor->get_global_position().y - content->get_global_position().y;
	chat_scroll_guard = true;
	bar->set_value(MAX(0.0, target - 6.0));
	chat_scroll_guard = false;
	chat_follow_bottom = false;
	if (chat_jump_row != nullptr) {
		chat_jump_row->set_visible(false);
	}
}

void AgentDock::_render_turn_rail(const Array &p_cards) {
	if (chat_turn_rail == nullptr) {
		return;
	}
	Array turn_ids;
	Array prompts;
	for (int i = 0; i < p_cards.size(); i++) {
		if (p_cards[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary card = p_cards[i];
		if (String(card.get("kind", "")) != "message" || String(card.get("role", "")) != "user") {
			continue;
		}
		const int tid = int(card.get("turn_id", 0));
		if (tid <= 0) {
			continue;
		}
		turn_ids.push_back(tid);
		prompts.push_back(_shorten(String(card.get("content", "")).replace("\n", " ").strip_edges(), 40));
	}
	String signature;
	for (int i = 0; i < turn_ids.size(); i++) {
		signature += itos(int(turn_ids[i])) + ":" + String(prompts[i]) + "|";
	}
	if (signature == chat_turn_rail_signature) {
		return;
	}
	chat_turn_rail_signature = signature;
	while (chat_turn_rail->get_child_count() > 0) {
		Node *child = chat_turn_rail->get_child(0);
		chat_turn_rail->remove_child(child);
		child->queue_free();
	}
	if (turn_ids.size() < 2) {
		chat_turn_rail->set_visible(false);
		return;
	}
	chat_turn_rail->set_visible(true);
	for (int i = 0; i < turn_ids.size(); i++) {
		const int tid = int(turn_ids[i]);
		Button *tick = memnew(Button);
		tick->set_name("TurnTick" + itos(tid));
		tick->set_custom_minimum_size(Size2(0, 2));
		tick->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		tick->set_v_size_flags(Control::SIZE_EXPAND_FILL);
		tick->set_flat(true);
		tick->set_focus_mode(Control::FOCUS_NONE);
		tick->set_tooltip_text(vformat("Turn %d · %s", tid, String(prompts[i])));
		const bool latest = i == turn_ids.size() - 1;
		const Color accent(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, latest ? 0.95f : 0.38f);
		const Color hover(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 1.0f);
		tick->add_theme_style_override("normal", _agent_stylebox(accent, Color(0, 0, 0, 0), 0, 0, 0));
		tick->add_theme_style_override("hover", _agent_stylebox(hover, Color(0, 0, 0, 0), 0, 0, 0));
		tick->add_theme_style_override("pressed", _agent_stylebox(hover, Color(0, 0, 0, 0), 0, 0, 0));
		tick->connect("pressed", callable_mp(this, &AgentDock::_scroll_to_turn).bind(tid));
		chat_turn_rail->add_child(tick);
	}
}

Dictionary AgentDock::_artifact_receipt(const Dictionary &p_state, const Array &p_cards) const {	Dictionary out;
	const String phase = String(p_state.get("phase", "idle"));
	if (phase != "done" && phase != "completed" && phase != "idle") {
		return out;
	}
	const Array resources = p_state.get("resources", Array());
	Array files;
	Vector<String> seen;
	if (resources.is_empty()) {
		// The live resource list is intentionally transient. After reopening a
		// chat, rebuild the latest run's receipt from its tool cards instead of
		// dropping the only durable evidence that files were produced.
		int last_user = -1;
		for (int i = 0; i < p_cards.size(); i++) {
			if (p_cards[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary card = p_cards[i];
			if (String(card.get("kind", "")) == "message" && String(card.get("role", "")) == "user") {
				last_user = i;
			}
		}
		for (int i = last_user + 1; i < p_cards.size(); i++) {
			if (p_cards[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary card = p_cards[i];
			if (String(card.get("kind", "")) != "tool" || String(card.get("status", "")) != "ok") {
				continue;
			}
			const String tool = String(card.get("tool", card.get("function", "")));
			const bool write_tool = tool.find("write") >= 0 || tool.find("create") >= 0 ||
					tool.find("save") >= 0 || tool.find("apply") >= 0 ||
					tool.find("mutate") >= 0 || tool.find("import") >= 0 ||
					tool.find("export") >= 0 || tool == "workspace.batch";
			if (!write_tool) {
				continue;
			}
			const Dictionary args = card.get("args", Dictionary());
			String path = String(args.get("path", ""));
			if (path.is_empty()) {
				path = String(args.get("scene_path", ""));
			}
			if (path.is_empty() && tool == "workspace.batch") {
				// Batch operations keep their outputs in an array. The receipt
				// only needs one representative destination, so use the first
				// copy/move target instead of dropping the whole run.
				for (const String &key : { String("operations"), String("ops"), String("items") }) {
					const Array operations = args.get(key, Array());
					for (int op_index = 0; op_index < operations.size(); op_index++) {
						if (operations[op_index].get_type() != Variant::DICTIONARY) {
							continue;
						}
						const Dictionary operation = operations[op_index];
						for (const String &field : { String("destination"), String("dest"), String("path"), String("target"), String("to") }) {
							const String candidate = String(operation.get(field, ""));
							if (!candidate.is_empty()) {
								path = candidate;
								break;
							}
						}
						if (!path.is_empty()) {
							break;
						}
					}
					if (!path.is_empty()) {
						break;
					}
				}
			}
			if (path.is_empty()) {
				const String patch = String(args.get("patch", ""));
				const PackedStringArray lines = patch.split("\n");
				for (int line_index = 0; line_index < lines.size(); line_index++) {
					const String line = lines[line_index].strip_edges();
					if (line.begins_with("*** Update File: ")) {
						path = line.trim_prefix("*** Update File: ").strip_edges();
						break;
					}
					if (line.begins_with("*** Add File: ")) {
						path = line.trim_prefix("*** Add File: ").strip_edges();
						break;
					}
				}
			}
			if (path.is_empty()) {
				continue;
			}
			if (!path.begins_with("res://") && !path.begins_with("user://")) {
				path = String("res://") + path.trim_prefix("./");
			}
			if (!path.begins_with("res://") || seen.has(path) || !FileAccess::exists(path)) {
				continue;
			}
			seen.push_back(path);
			Dictionary item;
			item["path"] = path;
			item["kind"] = _artifact_kind_label(path);
			item["staged"] = false;
			item["added"] = 0;
			item["removed"] = 0;
			const int64_t size = int64_t(FileAccess::get_size(path));
			if (size > 0) {
				item["size"] = String::humanize_size(uint64_t(size));
			}
			files.push_back(item);
		}
		if (files.is_empty()) {
			return out;
		}
		return _artifact_card_result(files, 0);
	}
	for (int i = 0; i < resources.size(); i++) {
		if (resources[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary resource = resources[i];
		if (String(resource.get("action", "")) != "write" || bool(resource.get("reverted", false))) {
			continue;
		}
		const String path = String(resource.get("path", ""));
		if (!path.begins_with("res://") || seen.has(path)) {
			continue;
		}
		if (run_resource_baseline.has(path) &&
				int(resource.get("count", 1)) <= int(run_resource_baseline[path])) {
			continue;
		}
		seen.push_back(path);
		Dictionary item;
		item["path"] = path;
		item["kind"] = _artifact_kind_label(path);
		item["staged"] = bool(resource.get("staged", false));
		item["added"] = int(resource.get("added", 0));
		item["removed"] = int(resource.get("removed", 0));
		if (!bool(item["staged"]) && bool(resource.get("after_exists", false))) {
			const int64_t size = int64_t(FileAccess::get_size(path));
			if (size > 0) {
				item["size"] = String::humanize_size(uint64_t(size));
			}
		}
		files.push_back(item);
	}
	if (files.is_empty()) {
		return out;
	}
	int staged_count = 0;
	for (int i = 0; i < files.size(); i++) {
		if (bool(Dictionary(files[i]).get("staged", false))) {
			staged_count++;
		}
	}
	// Same rule as the row below the answer: six rows, true count in the badge.
	return _artifact_card_result(files, staged_count);
}

static uint64_t _cards_fingerprint(const Array &p_cards);

static bool _is_live_stream_card(const Variant &p_card) {
	if (p_card.get_type() != Variant::DICTIONARY) {
		return false;
	}
	const Dictionary card = p_card;
	if (String(card.get("status", "")) != "streaming") {
		return false;
	}
	const String kind = String(card.get("kind", ""));
	return kind == "reasoning" || (kind == "message" && String(card.get("role", "")) == "assistant");
}

// A live turn can own two adjacent cards: the reasoning block and the answer
// draft. The answer starts while the reasoning card is still present, so only
// updating the last card left the thinking text frozen at its first chunk.
// Return the whole trailing run and let the caller update every card in it.
static bool _streaming_card_span(const Array &p_cards, int &r_start, int &r_end) {
	r_start = p_cards.size();
	r_end = p_cards.size();
	for (int i = p_cards.size() - 1; i >= 0; i--) {
		if (!_is_live_stream_card(p_cards[i])) {
			break;
		}
		r_start = i;
	}
	if (r_start == p_cards.size()) {
		return false;
	}
	r_end = p_cards.size();
	return true;
}

bool AgentDock::_try_incremental_stream_update(const Array &p_cards) {
	if (chat_cards == nullptr || p_cards.size() != last_cards_count || last_cards_count <= 0) {
		return false;
	}
	int live_start = 0;
	int live_end = 0;
	if (!_streaming_card_span(p_cards, live_start, live_end)) {
		return false;
	}
	const Array prefix = live_start > 0 ? p_cards.slice(0, live_start) : Array();
	if (_cards_fingerprint(prefix) != last_cards_prefix_hash) {
		return false;
	}
	const Array suffix = live_end < p_cards.size() ? p_cards.slice(live_end, p_cards.size()) : Array();
	if (_cards_fingerprint(suffix) != last_cards_suffix_hash) {
		return false;
	}
	for (int index = live_start; index < live_end; index++) {
		const Dictionary live = p_cards[index];
		const String kind = String(live.get("kind", ""));
		if (kind == "reasoning") {
			Label *body = Object::cast_to<Label>(chat_cards->find_child("ThinkBody" + itos(index), true, false));
			if (body == nullptr) {
				continue;
			}
			const String think_text = String(live.get("content", ""));
			const String placeholder = String(live.get("placeholder", "")).strip_edges();
			body->set_text(think_text.strip_edges().is_empty() ? placeholder : think_text);
			Label *preview = Object::cast_to<Label>(chat_cards->find_child("ThinkPreview" + itos(index), true, false));
			if (preview != nullptr) {
				String preview_body = think_text.strip_edges();
				if (preview_body.is_empty()) {
					preview_body = placeholder;
				}
				String preview_text;
				if (preview_body.length() > 72) {
					preview_text = preview_body.substr(preview_body.length() - 72);
				} else {
					preview_text = preview_body;
				}
				const int preview_limit = chat_view_mode == "compact" ? 0
						: (chat_view_mode == "detailed" || chat_view_mode == "verbose") ? 200 : 72;
				if (preview_limit > 0 && preview_text.length() > preview_limit) {
					preview_text = preview_text.substr(0, preview_limit) + String::utf8("…");
				}
				preview->set_text(preview_text.strip_edges());
			}
			continue;
		}
		if (kind == "message" && String(live.get("role", "")) == "assistant") {
			RichTextLabel *body = Object::cast_to<RichTextLabel>(chat_cards->find_child("CardStream" + itos(index), true, false));
			if (body == nullptr) {
				body = Object::cast_to<RichTextLabel>(chat_cards->find_child("CardText" + itos(index), true, false));
			}
			if (body == nullptr) {
				continue;
			}
			_render_markdown(body, String(live.get("content", "")), Array());
			body->set_meta_underline(false);
		}
	}
	return true;
}

void AgentDock::_render_cards(const Array &p_cards) {
	if (chat_cards == nullptr) {
		return;
	}
	// dsh's work-details mode: verbosity is a chat-level preference, so read it
	// before deciding whether settled turns fold.
	EditorSettings *chat_view_settings = EditorSettings::get_singleton();
	if (chat_view_settings != nullptr && chat_view_settings->has_setting("agent/llm/view_mode")) {
		const String stored_view_mode = String(chat_view_settings->get_setting("agent/llm/view_mode")).strip_edges();
		if (!stored_view_mode.is_empty()) {
			chat_view_mode = stored_view_mode;
		}
	}
	// Same fields the refresh guard hashes: see _cards_fingerprint.
	const String signature = String::num_uint64(_cards_fingerprint(p_cards));
	if (signature == last_cards_signature) {
		return;
	}
	if (_try_incremental_stream_update(p_cards)) {
		last_cards_signature = signature;
		return;
	}
	last_cards_signature = signature;
	last_cards_count = p_cards.size();
	int live_start = 0;
	int live_end = 0;
	if (_streaming_card_span(p_cards, live_start, live_end)) {
		last_cards_prefix_hash = live_start > 0 ? _cards_fingerprint(p_cards.slice(0, live_start)) : uint64_t(0);
		last_cards_suffix_hash = live_end < p_cards.size() ? _cards_fingerprint(p_cards.slice(live_end, p_cards.size())) : uint64_t(0);
	} else {
		last_cards_prefix_hash = p_cards.size() > 1
				? _cards_fingerprint(p_cards.slice(0, p_cards.size() - 1))
				: uint64_t(0);
		last_cards_suffix_hash = 0;
	}
	if (chat_empty != nullptr) {
		chat_empty->set_visible(p_cards.is_empty());
	}
	if (chat_cards != nullptr) {
		chat_cards->set_visible(!p_cards.is_empty() && !chat_raw_visible);
	}
	if (chat_cards_margin != nullptr) {
		chat_cards_margin->set_visible(!p_cards.is_empty() && !chat_raw_visible);
	}
	// Rebuilding every row resets the scroll range, so capture the reader's
	// position first: a streaming refresh must not move a transcript the user
	// scrolled up to read.
	int keep_scroll = 0;
	if (chat_body_scroll != nullptr) {
		VScrollBar *keep_bar = chat_body_scroll->get_v_scroll_bar();
		if (keep_bar != nullptr) {
			keep_scroll = int(keep_bar->get_value());
		}
	}
	const bool keep_following = chat_follow_bottom;
	while (chat_cards->get_child_count() > 0) {
		Node *child = chat_cards->get_child(0);
		chat_cards->remove_child(child);
		child->queue_free();
	}
	artifact_receipt_card = nullptr;
	// dsh ui-deliverables closes the answer with one scannable row of the files
	// this turn produced, separate from the receipt card. The declaration rides
	// each tool card (intent + locations), so a read, a delete and a failed call
	// contribute nothing, and a file written and then edited is one entry.
	Array produced_paths;
	Vector<String> produced_seen;
	for (int i = 0; i < p_cards.size(); i++) {
		if (p_cards[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary card = p_cards[i];
		if (String(card.get("kind", "")) != "tool" || String(card.get("intent", "")) != "edit" ||
				String(card.get("status", "")) != "ok") {
			continue;
		}
		const Array locations = card.get("locations", Array());
		for (int location_index = 0; location_index < locations.size(); location_index++) {
			const String path = String(locations[location_index]);
			if (path.is_empty() || produced_seen.has(path) || !FileAccess::exists(path)) {
				continue;
			}
			produced_seen.push_back(path);
			produced_paths.push_back(path);
		}
	}
	// Transcripts written before the declaration existed carry no intent or
	// locations. Rebuilding a receipt from the artifact card keeps those turns
	// readable instead of dropping the only evidence that files were produced.
	chat_mention_targets.clear();
	// dsh resolves a mention inside one turn's closing answer against that turn
	// only, so a token cannot open a file a different turn wrote. A user card
	// opens the group here.
	HashMap<int, Array> turn_produced;
	HashMap<int, bool> turn_tool_activity;
	{
		int turn = 0;
		for (int i = 0; i < p_cards.size(); i++) {
			if (p_cards[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary card = p_cards[i];
			const String kind = String(card.get("kind", ""));
			if (kind == "message" && String(card.get("role", "")) == "user") {
				turn++;
				continue;
			}
			if (kind == "tool") {
				turn_tool_activity[turn] = true;
			}
			if (kind != "tool" || String(card.get("intent", "")) != "edit" ||
					String(card.get("status", "")) != "ok") {
				continue;
			}
			const Array locations = card.get("locations", Array());
			if (locations.is_empty()) {
				continue;
			}
			Array &bucket = turn_produced[turn];
			for (int location_index = 0; location_index < locations.size(); location_index++) {
				const String path = String(locations[location_index]);
				if (!path.is_empty() && !bucket.has(path) && FileAccess::exists(path)) {
					bucket.push_back(path);
				}
			}
		}
	}
	Array receipt_paths;
	int render_turn = 0;
	// dsh folds settled turns: the live turn stays open, older ones sit behind
	// one summary row unless the view mode is verbose or the reader opened it.
	const bool fold_turns = chat_view_mode != "verbose";
	Dictionary turn_stats;
	int max_turn_id = 0;
	for (int t = 0; t < p_cards.size(); t++) {
		if (p_cards[t].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary turn_card = p_cards[t];
		const int tid = int(turn_card.get("turn_id", 0));
		if (tid <= 0) {
			continue;
		}
		max_turn_id = MAX(max_turn_id, tid);
		Dictionary stats = turn_stats.has(tid) ? Dictionary(turn_stats[tid]) : Dictionary();
		// The prompt opens the turn; counting it as a step would report
		// "4 steps" for a run the model finished in 3.
		if (String(turn_card.get("role", "")) != "user") {
			stats["steps"] = int(stats.get("steps", 0)) + 1;
		} else if (!stats.has("prompt")) {
			// A folded turn is skimmed, so its header carries the ask, not just
			// numbers: "Turn 2 · "lock the camera" · 3 steps".
			const String prompt = String(turn_card.get("content", "")).replace("\n", " ").strip_edges();
			if (!prompt.is_empty()) {
				stats["prompt"] = _shorten(prompt, 26);
			}
		}
		// The settled header also carries the turn's wall time and a one-click
		// copy of what the turn said, the way dsh's turn footer does.
		const String card_kind = String(turn_card.get("kind", ""));
		const String card_role = String(turn_card.get("role", ""));
		const String card_content = String(turn_card.get("content", ""));
		if (card_role == "user" && !card_content.is_empty()) {
			const String prior = String(stats.get("copy", ""));
			stats["copy"] = prior.is_empty() ? card_content : prior + "\n\n" + card_content;
		} else if (card_kind == "message" && card_role == "assistant" && !card_content.is_empty()) {
			const String prior = String(stats.get("copy", ""));
			stats["copy"] = prior.is_empty() ? card_content : prior + "\n\n" + card_content;
		}
		const double card_time = double(turn_card.get("unix_time", 0.0));
		if (card_time > 0.0) {
			if (card_role == "user" && !stats.has("started")) {
				stats["started"] = card_time;
			}
			stats["ended"] = MAX(double(stats.get("ended", 0.0)), card_time);
		}
		if (String(turn_card.get("kind", "")) == "tool") {
			stats["tools"] = int(stats.get("tools", 0)) + 1;
		}
		stats["tokens"] = int(stats.get("tokens", 0)) + int(Dictionary(turn_card.get("usage", Dictionary())).get("total", 0));
		if (String(turn_card.get("status", "")) == "failed" || String(turn_card.get("kind", "")) == "error") {
			stats["failed"] = true;
		}
		if (bool(turn_card.get("interrupted", false))) {
			stats["stopped"] = true;
		}
		turn_stats[tid] = stats;
	}
	int folded_turn = 0;
	bool turn_open = true;
	HashMap<int, bool> anchored_turns;
	int last_assistant_card_index = -1;
	for (int t = 0; t < p_cards.size(); t++) {
		if (p_cards[t].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary candidate = p_cards[t];
		if (String(candidate.get("kind", "")) == "message" &&
				String(candidate.get("role", "")) == "assistant" &&
				!String(candidate.get("content", "")).strip_edges().is_empty()) {
			last_assistant_card_index = t;
		}
	}
	for (int i = 0; i < p_cards.size(); i++) {
		if (p_cards[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary card = p_cards[i];
		const int card_turn = int(card.get("turn_id", 0));
		const String kind = String(card.get("kind", "message"));
		const String role = String(card.get("role", ""));
		if (fold_turns && card_turn > 0 && card_turn < max_turn_id) {
			const Dictionary stats = turn_stats.has(card_turn) ? Dictionary(turn_stats[card_turn]) : Dictionary();
			// dsh keeps failed and stopped turns open: the failure is part of the
			// answer, and a header cannot summarize a run that did not finish.
			if (!bool(stats.get("failed", false)) && !bool(stats.get("stopped", false))) {
				if (card_turn != folded_turn) {
					folded_turn = card_turn;
					const String turn_key = vformat("turn:%d", card_turn);
					turn_open = expanded_cards.has(turn_key) && bool(expanded_cards[turn_key]);
					_add_turn_anchor(card_turn);
					anchored_turns[card_turn] = true;
					_render_turn_row(card_turn, stats, turn_open, i);
				}
				// dsh folds the process, not the replies: the stage answers stay
				// in the transcript so the reader can follow what the run reported
				// without opening the turn.
				if (!turn_open && (kind == "tool" || kind == "tool_group" || kind == "reasoning")) {
					continue;
				}
			}
		}
		if (card_turn > 0 && !anchored_turns.has(card_turn)) {
			_add_turn_anchor(card_turn);
			anchored_turns[card_turn] = true;
		}
		const String status = String(card.get("status", "info"));
		const String card_title = String(card.get("title", ""));
		String content = String(card.get("content", ""));
		const Dictionary args = card.get("args", Dictionary());
		const String call_id = String(card.get("call_id", ""));
		const bool collapsed = bool(card.get("collapsed", false));
		if (kind == "message" && role == "user") {
			render_turn++;
		}
		if (kind == "queued") {
			const int queue_index = int(card.get("queue_index", 0));
			PanelContainer *queued_row = memnew(PanelContainer);
			queued_row->set_name("QueuedRow" + itos(queue_index));
			queued_row->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			Ref<StyleBoxFlat> queued_style = _agent_stylebox(_agent_tinted_surface(kAgentAmber, 0.05f),
					Color(kAgentAmber.r, kAgentAmber.g, kAgentAmber.b, 0.28f), 6, 7, 1);
			queued_style->set_border_width(SIDE_LEFT, 3);
			queued_row->add_theme_style_override("panel", queued_style);
			chat_cards->add_child(queued_row);

			HBoxContainer *queued_box = memnew(HBoxContainer);
			queued_box->add_theme_constant_override("separation", 6);
			queued_row->add_child(queued_box);

			Label *queued_mark = memnew(Label);
			queued_mark->set_text(String::utf8("◷"));
			queued_mark->add_theme_font_size_override("font_size", 12);
			queued_mark->add_theme_color_override("font_color", kAgentAmber);
			queued_box->add_child(queued_mark);

			Label *queued_text = memnew(Label);
			queued_text->set_name("QueuedText" + itos(queue_index));
			queued_text->set_text(vformat("%s%s%s", String(card.get("queue_label", TTR("Queued"))), String::utf8(" · "), String(card.get("summary", ""))));
			queued_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			queued_text->set_clip_text(true);
			queued_text->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			queued_text->add_theme_font_size_override("font_size", 13);
			queued_text->add_theme_color_override("font_color", kAgentMuted);
			queued_box->add_child(queued_text);

			Button *queued_edit = memnew(Button);
			queued_edit->set_name("QueuedEdit" + itos(queue_index));
			queued_edit->set_text(TTR("Edit"));
			queued_edit->set_flat(true);
			queued_edit->set_focus_mode(Control::FOCUS_ALL);
			queued_edit->add_theme_font_size_override("font_size", 12);
			queued_edit->add_theme_color_override("font_color", kAgentMuted);
			queued_edit->add_theme_color_override("font_hover_color", kAgentText);
			queued_edit->set_visible(!bool(card.get("has_attachments", false)));
			queued_edit->connect("pressed", callable_mp(this, &AgentDock::_edit_queued).bind(queue_index));
			queued_box->add_child(queued_edit);

			Button *queued_cancel = memnew(Button);
			queued_cancel->set_name("QueuedCancel" + itos(queue_index));
			queued_cancel->set_text(TTR("Cancel"));
			queued_cancel->set_flat(true);
			queued_cancel->set_focus_mode(Control::FOCUS_ALL);
			queued_cancel->add_theme_font_size_override("font_size", 12);
			queued_cancel->add_theme_color_override("font_color", kAgentMuted);
			queued_cancel->add_theme_color_override("font_hover_color", kAgentRed);
			queued_cancel->connect("pressed", callable_mp(this, &AgentDock::_cancel_queued).bind(queue_index));
			queued_box->add_child(queued_cancel);
			continue;
		}
		if (kind == "context") {
			// A quiet process row, like dsh's context-injection row: the history
			// compaction happened, it is not an error, and it stays out of the
			// answer path.
			HBoxContainer *context_row = memnew(HBoxContainer);
			context_row->set_name("ContextRow");
			context_row->add_theme_constant_override("separation", 5);
			chat_cards->add_child(context_row);

			Label *context_mark = memnew(Label);
			context_mark->set_text(String::utf8("▤"));
			context_mark->add_theme_font_size_override("font_size", 12);
			context_mark->add_theme_color_override("font_color", kAgentMuted);
			context_mark->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			context_row->add_child(context_mark);

			Label *context_text = memnew(Label);
			context_text->set_name("ContextRowText");
			context_text->set_text(String(card.get("summary", "")));
			context_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			context_text->set_clip_text(true);
			context_text->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			context_text->add_theme_font_size_override("font_size", 13);
			context_text->add_theme_color_override("font_color", kAgentMuted);
			context_row->add_child(context_text);
			continue;
		}
		if (kind == "artifacts") {
			PanelContainer *artifact_panel = memnew(PanelContainer);
			artifact_panel->set_name("ArtifactReceipt");
			artifact_panel->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			Ref<StyleBoxFlat> artifact_style = _agent_stylebox(
					_agent_tinted_surface(kAgentAccent, 0.045f),
					Color(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 0.22f), 6, 9, 1);
			artifact_style->set_border_width(SIDE_LEFT, 3);
			artifact_panel->add_theme_style_override("panel", artifact_style);
			artifact_panel->set_tooltip_text(TTR("Files written by this run. Open scenes/scripts/text in the editor, preview images here, or reveal any resource in the FileSystem panel."));
			chat_cards->add_child(artifact_panel);
			artifact_receipt_card = artifact_panel;

			VBoxContainer *artifact_box = memnew(VBoxContainer);
			artifact_box->add_theme_constant_override("separation", 3);
			artifact_panel->add_child(artifact_box);

			HBoxContainer *artifact_head = memnew(HBoxContainer);
			artifact_head->add_theme_constant_override("separation", 7);
			artifact_box->add_child(artifact_head);

			Label *artifact_mark = memnew(Label);
			artifact_mark->set_text(String::utf8("◆"));
			artifact_mark->add_theme_font_size_override("font_size", 12);
			artifact_mark->add_theme_color_override("font_color", Color(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 0.92f));
			artifact_mark->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			artifact_head->add_child(artifact_mark);

			Label *artifact_title = memnew(Label);
			artifact_title->set_text(String(card.get("title", TTR("Artifacts from this run"))));
			artifact_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			artifact_title->set_clip_text(true);
			artifact_title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			artifact_title->add_theme_font_size_override("font_size", 14);
			artifact_title->add_theme_color_override("font_color", kAgentText);
			artifact_head->add_child(artifact_title);

			PanelContainer *artifact_summary_badge = memnew(PanelContainer);
			artifact_summary_badge->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			artifact_summary_badge->set_custom_minimum_size(Size2(108, 0));
			artifact_summary_badge->add_theme_style_override("panel",
					_agent_stylebox(Color(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 0.10f),
							Color(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 0.24f), 9, 5, 1));
			Label *artifact_summary = memnew(Label);
			artifact_summary->set_text(String(card.get("summary", "")));
			artifact_summary->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
			artifact_summary->set_clip_text(true);
			artifact_summary->add_theme_font_size_override("font_size", 12);
			artifact_summary->add_theme_color_override("font_color", Color(kAgentAccent.r, kAgentAccent.g, kAgentAccent.b, 0.94f));
			artifact_summary_badge->add_child(artifact_summary);
			artifact_head->add_child(artifact_summary_badge);

			const Array files = card.get("files", Array());
			for (int f = 0; f < files.size(); f++) {
				if (files[f].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary file = files[f];
				const String path = String(file.get("path", ""));
				if (!path.is_empty() && !receipt_paths.has(path)) {
					receipt_paths.push_back(path);
				}
				HBoxContainer *file_row = memnew(HBoxContainer);
				file_row->add_theme_constant_override("separation", 7);
				artifact_box->add_child(file_row);

				PanelContainer *kind = _make_artifact_badge(path);
				file_row->add_child(kind);

				VBoxContainer *file_copy = memnew(VBoxContainer);
				file_copy->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				file_copy->add_theme_constant_override("separation", 0);
				file_row->add_child(file_copy);

				Label *path_label = memnew(Label);
				path_label->set_text(path.get_file());
				path_label->set_tooltip_text(path);
				path_label->set_clip_text(true);
				path_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				path_label->add_theme_font_size_override("font_size", 14);
				path_label->add_theme_color_override("font_color", Color(1, 1, 1, 0.90f));
				file_copy->add_child(path_label);

				Label *dir_label = memnew(Label);
				const String directory = path.get_base_dir().trim_prefix("res://");
				dir_label->set_text(directory.is_empty() ? String("res://") : directory);
				dir_label->set_tooltip_text(path.get_base_dir());
				dir_label->set_clip_text(true);
				dir_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				dir_label->add_theme_font_size_override("font_size", 12);
				dir_label->add_theme_color_override("font_color", Color(kAgentMuted.r, kAgentMuted.g, kAgentMuted.b, 0.78f));
				file_copy->add_child(dir_label);

				String detail;
				if (bool(file.get("staged", false))) {
					detail = TTR("waiting for review");
				} else {
					const int added = int(file.get("added", 0));
					const int removed = int(file.get("removed", 0));
					if (added > 0 || removed > 0) {
						detail = vformat(String::utf8("+%d −%d"), added, removed);
					} else {
						detail = String(file.get("size", ""));
					}
				}
				if (!detail.is_empty()) {
					Label *detail_label = memnew(Label);
					detail_label->set_text(detail);
					detail_label->add_theme_font_size_override("font_size", 12);
					detail_label->add_theme_color_override("font_color",
							bool(file.get("staged", false)) ? kAgentAmber : kAgentMuted);
					file_row->add_child(detail_label);
				}

				Button *open = memnew(Button);
				open->set_text(TTR("Open"));
				open->set_flat(true);
				open->set_focus_mode(Control::FOCUS_ALL);
				open->set_tooltip_text(TTR("Open scenes, scripts, and text files in the editor; preview images in this panel"));
				open->add_theme_font_size_override("font_size", 12);
				open->add_theme_color_override("font_color", Color(0.62f, 0.80f, 1.0f));
				open->set_custom_minimum_size(Size2(34, 0));
				open->connect("pressed", callable_mp(this, &AgentDock::_open_artifact).bind(path));
				file_row->add_child(open);

				Button *reveal = memnew(Button);
				reveal->set_text(TTR("Reveal"));
				reveal->set_flat(true);
				reveal->set_focus_mode(Control::FOCUS_ALL);
				reveal->set_tooltip_text(TTR("Reveal this file in the FileSystem panel"));
				reveal->add_theme_font_size_override("font_size", 12);
				reveal->add_theme_color_override("font_color", kAgentMuted);
				reveal->set_custom_minimum_size(Size2(34, 0));
				reveal->connect("pressed", callable_mp(this, &AgentDock::_reveal_artifact).bind(path));
				file_row->add_child(reveal);

				if (f + 1 < files.size()) {
					ColorRect *divider = memnew(ColorRect);
					divider->set_custom_minimum_size(Size2(0, 1));
					divider->set_color(Color(1, 1, 1, 0.055f));
					divider->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
					artifact_box->add_child(divider);
				}
			}
			continue;
		}
		if (kind == "team") {
			PanelContainer *team_panel = memnew(PanelContainer);
			team_panel->set_name("TeamActivity");
			team_panel->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			Color team_bg = _agent_tinted_surface(kAgentPurple, 0.08f);
			Color team_border = Color(0.28f, 0.24f, 0.42f);
			const String team_style_id = EditorAtmosphere::current_style();
			if (team_style_id != "graphite") {
				const EditorAtmosphere::Palette team_palette = EditorAtmosphere::get_palette(team_style_id);
				team_bg = team_palette.surface_alt.lerp(team_palette.accent, 0.10f);
				team_bg.a = 0.74f;
				team_border = Color(team_palette.accent.r, team_palette.accent.g, team_palette.accent.b, 0.32f);
			}
			Ref<StyleBoxFlat> team_style = _agent_stylebox(
					team_bg, team_border, 6, 7, 1);
			team_style->set_border_width(SIDE_LEFT, 3);
			team_panel->add_theme_style_override("panel", team_style);
			team_panel->set_tooltip_text(TTR("Sub-agents dispatched by the main agent; running, queued, and recently finished appear here"));
			chat_cards->add_child(team_panel);

			VBoxContainer *team_box = memnew(VBoxContainer);
			team_box->add_theme_constant_override("separation", 2);
			team_panel->add_child(team_box);

			HBoxContainer *team_head = memnew(HBoxContainer);
			team_head->add_theme_constant_override("separation", 6);
			team_box->add_child(team_head);

			Label *team_title = memnew(Label);
			team_title->set_name("TeamActivityTitle");
			team_title->set_text(card_title.is_empty() ? TTR("Team Activity") : card_title);
			team_title->add_theme_font_size_override("font_size", 14);
			team_title->add_theme_color_override("font_color", kAgentText);
			team_head->add_child(team_title);

			Label *team_summary = memnew(Label);
			team_summary->set_name("TeamActivitySummary");
			team_summary->set_text(String(card.get("summary", "")));
			team_summary->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			team_summary->add_theme_font_size_override("font_size", 12);
			team_summary->add_theme_color_override("font_color",
					status == "failed" ? kAgentRed : status == "running" ? kAgentAmber : kAgentMuted);
			team_head->add_child(team_summary);

			Label *team_marker = memnew(Label);
			team_marker->set_text(status == "failed" ? TTR("Needs Attention")
					: status == "running" ? TTR("In Progress") : TTR("Finished"));
			team_marker->add_theme_font_size_override("font_size", 12);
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
					state_text = "Pending approval";
					state_color = kAgentAmber;
				} else if (member_status == "running") {
					state_text = vformat(TTR("%d/%d steps"), steps, max_steps);
					state_color = kAgentAccent;
				} else if (member_status == "queued") {
					state_text = TTR("Queued");
					state_color = Color(0.52f, 0.72f, 1.0f);
				} else if (member_status == "done") {
					state_text = elapsed_ms >= 100
							? vformat(TTR("Done %.1fs"), double(elapsed_ms) / 1000.0)
							: TTR("Done");
					state_color = Color(0.55f, 0.88f, 0.6f);
				} else if (member_status == "failed" || member_status == "timeout") {
					state_text = _status_label(member_status);
					state_color = kAgentRed;
				} else if (member_status == "cancelled") {
					state_text = TTR("Cancelled");
				} else if (member_status == "interrupted") {
					state_text = TTR("Interrupted");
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
					detail = detail.substr(0, 54) + TTR("...");
				}
				if (detail.is_empty()) {
					detail = String(member.get("text", "")).strip_edges().replace("\n", " ");
					if (detail.length() > 54) {
						detail = detail.substr(0, 54) + TTR("...");
					}
				}

				HBoxContainer *team_row = memnew(HBoxContainer);
				team_row->set_name("TeamActivityRow" + itos(m));
				team_row->add_theme_constant_override("separation", 4);
				team_row->set_custom_minimum_size(Size2(0, 24));
				team_row->set_mouse_filter(Control::MOUSE_FILTER_STOP);
				team_row->set_default_cursor_shape(Control::CURSOR_POINTING_HAND);
				team_row->set_tooltip_text(vformat(TTR("%s | %s\nClick to view sub-agent details\nTask: %s\nSteps %d/%d | tools %d | %.1f s"),
						String(member.get("role_label", "")), state_text, String(member.get("task", "")),
						steps, max_steps, tool_calls, double(elapsed_ms) / 1000.0));
				team_row->connect("gui_input", callable_mp(this, &AgentDock::_on_team_activity_input).bind(team_key));
				team_box->add_child(team_row);

				Label *team_dot = memnew(Label);
				team_dot->set_text(String::utf8("●"));
				team_dot->add_theme_font_size_override("font_size", 10);
				team_dot->add_theme_color_override("font_color", state_color);
				team_row->add_child(team_dot);

				Label *team_role = memnew(Label);
				team_role->set_name("TeamActivityRole");
				team_role->set_text(String(member.get("role_label", "")));
				team_role->set_custom_minimum_size(Size2(58, 0));
				team_role->set_clip_text(true);
				team_role->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				team_role->add_theme_font_size_override("font_size", 12);
				team_role->add_theme_color_override("font_color", kAgentText);
				team_row->add_child(team_role);

				Label *team_state = memnew(Label);
				team_state->set_name("TeamActivityState");
				team_state->set_text(state_text);
				team_state->set_custom_minimum_size(Size2(74, 0));
				team_state->add_theme_font_size_override("font_size", 12);
				team_state->add_theme_color_override("font_color", state_color);
				team_row->add_child(team_state);

				Label *team_task = memnew(Label);
				team_task->set_name("TeamActivityTask");
				team_task->set_text(detail);
				team_task->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				team_task->set_clip_text(true);
				team_task->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
				team_task->add_theme_font_size_override("font_size", 12);
				team_task->add_theme_color_override("font_color", kAgentMuted);
				team_row->add_child(team_task);

				Button *team_open = memnew(Button);
				team_open->set_name("TeamActivityOpen");
				team_open->set_text(team_expanded ? "Collapse" : TTR("Details"));
				team_open->set_flat(true);
				team_open->set_focus_mode(Control::FOCUS_ALL);
				team_open->set_custom_minimum_size(Size2(34, 0));
				team_open->set_tooltip_text(team_expanded ? TTR("Collapse this sub-agent's details") : TTR("Expand this sub-agent's task and result"));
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
					detail_title->set_text(vformat(TTR("Sub-agent | %s"), String(member.get("role_label", ""))));
					detail_title->set_h_size_flags(Control::SIZE_EXPAND_FILL);
					detail_title->add_theme_font_size_override("font_size", 13);
					detail_title->add_theme_color_override("font_color", kAgentText);
					detail_head->add_child(detail_title);

					Label *detail_state = memnew(Label);
					detail_state->set_text(state_text);
					detail_state->add_theme_font_size_override("font_size", 12);
					detail_state->add_theme_color_override("font_color", state_color);
					detail_head->add_child(detail_state);

					Button *detail_close = memnew(Button);
					detail_close->set_name("TeamMemberClose");
					detail_close->set_text(TTR("Close"));
					detail_close->set_flat(true);
					detail_close->set_focus_mode(Control::FOCUS_ALL);
					detail_close->set_tooltip_text(TTR("Collapse this sub-agent's details"));
					detail_close->connect("pressed", callable_mp(this, &AgentDock::_toggle_card_expanded).bind(team_key));
					detail_head->add_child(detail_close);

					const String full_task = _team_task_tail(String(member.get("task", ""))).strip_edges();
					Label *task_caption = memnew(Label);
					task_caption->set_text(TTR("Task"));
					task_caption->add_theme_font_size_override("font_size", 12);
					task_caption->add_theme_color_override("font_color", kAgentMuted);
					detail_box->add_child(task_caption);

					Label *task_text = memnew(Label);
					task_text->set_name("TeamMemberTask");
					task_text->set_text(full_task.is_empty() ? TTR("(no task text)") : _shorten(full_task, 900));
					task_text->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
					task_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
					task_text->add_theme_font_size_override("font_size", 13);
					task_text->add_theme_color_override("font_color", kAgentText);
					detail_box->add_child(task_text);

					Label *result_caption = memnew(Label);
					result_caption->set_text(TTR("Result"));
					result_caption->add_theme_font_size_override("font_size", 12);
					result_caption->add_theme_color_override("font_color", kAgentMuted);
					detail_box->add_child(result_caption);

					const String full_text = String(member.get("text", "")).strip_edges();
					String result = full_text;
					if (result.is_empty()) {
						result = member_status == "running" ? TTR("Still running; the result appears when it finishes.")
								: member_status == "queued" ? TTR("Queued; not started yet.")
								: TTR("(no result yet)");
					}
					Label *result_text = memnew(Label);
					result_text->set_name("TeamMemberResult");
					result_text->set_text(_shorten(result, 1600));
					result_text->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
					result_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
					result_text->add_theme_font_size_override("font_size", 13);
					result_text->add_theme_color_override("font_color",
							member_status == "failed" || member_status == "timeout" ? Color(1.0f, 0.66f, 0.66f) : kAgentText);
					detail_box->add_child(result_text);

					const String write_label = bool(member.get("write_enabled", false))
							? TTR("Write Access") : TTR("Read-only");
					Label *stats = memnew(Label);
					stats->set_name("TeamMemberStats");
					stats->set_text(vformat(TTR("%s | %d/%d steps | %d tools | %.1f s"),
							write_label, steps, max_steps, tool_calls, double(elapsed_ms) / 1000.0));
					stats->add_theme_font_size_override("font_size", 12);
					stats->add_theme_color_override("font_color", kAgentMuted);
					detail_box->add_child(stats);

					const Array recent_tools = member.get("recent_tools", Array());
					const int tool_total = recent_tools.size();
					const int tool_limit = MIN(5, tool_total);
					Label *tools_caption = memnew(Label);
					tools_caption->set_text(tool_total == 0
							? TTR("Recent Tools")
							: tool_total > tool_limit
							? vformat(TTR("Recent Tools (latest %d of %d)"), tool_limit, tool_total)
							: vformat(TTR("Recent Tools (%d)"), tool_total));
					tools_caption->add_theme_font_size_override("font_size", 12);
					tools_caption->add_theme_color_override("font_color", kAgentMuted);
					detail_box->add_child(tools_caption);

					VBoxContainer *tools_box = memnew(VBoxContainer);
					tools_box->set_name("TeamMemberTools");
					tools_box->add_theme_constant_override("separation", 1);
					detail_box->add_child(tools_box);
					if (tool_total == 0) {
						Label *empty_tools = memnew(Label);
						empty_tools->set_name("TeamMemberToolsEmpty");
						empty_tools->set_text(member_status == "running" ? TTR("No tools called yet.")
								: member_status == "queued" ? TTR("Queued; no tools called yet.")
								: TTR("No tool calls."));
						empty_tools->add_theme_font_size_override("font_size", 12);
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
									tool_name, tool_ok ? TTR("Success") : TTR("Failed"), tool_ms);
							if (!tool_code.is_empty() && tool_code != "ok") {
								tool_tip += TTR("\nError code: ") + tool_code;
							}
							if (!tool_message.is_empty()) {
								tool_tip += String::utf8("\n") + _shorten(tool_message, 300);
							}
							tool_row->set_tooltip_text(tool_tip);
							tools_box->add_child(tool_row);

							Label *tool_dot = memnew(Label);
							tool_dot->set_name("TeamMemberToolState");
							tool_dot->set_text(String::utf8("●"));
							tool_dot->add_theme_font_size_override("font_size", 9);
							tool_dot->add_theme_color_override("font_color", tool_ok ? Color(0.55f, 0.88f, 0.6f) : kAgentRed);
							tool_row->add_child(tool_dot);

							Label *tool_label = memnew(Label);
							tool_label->set_name("TeamMemberToolName");
							tool_label->set_text(tool_name);
							tool_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
							tool_label->set_clip_text(true);
							tool_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
							tool_label->add_theme_font_size_override("font_size", 12);
							tool_label->add_theme_color_override("font_color", tool_ok ? kAgentText : Color(1.0f, 0.66f, 0.66f));
							tool_row->add_child(tool_label);

							Label *tool_meta = memnew(Label);
							tool_meta->set_name("TeamMemberToolMeta");
							tool_meta->set_text(tool_ms > 0 ? vformat(String::utf8("%d ms"), tool_ms) : String::utf8("<1 ms"));
							tool_meta->set_custom_minimum_size(Size2(48, 0));
							tool_meta->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
							tool_meta->add_theme_font_size_override("font_size", 12);
							tool_meta->add_theme_color_override("font_color", kAgentMuted);
							tool_row->add_child(tool_meta);
						}
					}

					const String error = String(member.get("error", "")).strip_edges();
					if (!error.is_empty()) {
						Label *error_label = memnew(Label);
						error_label->set_name("TeamMemberError");
						error_label->set_text(TTR("Error: ") + _shorten(error, 600));
						error_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
						error_label->add_theme_font_size_override("font_size", 12);
						error_label->add_theme_color_override("font_color", kAgentRed);
						detail_box->add_child(error_label);
					}
				}
			}
			if (members.size() > member_limit) {
				Label *team_more = memnew(Label);
				team_more->set_name("TeamActivityMore");
				team_more->set_text(vformat(TTR("%d more members; see the Team tab in the workbench"), members.size() - member_limit));
				team_more->add_theme_font_size_override("font_size", 12);
				team_more->add_theme_color_override("font_color", kAgentMuted);
				team_box->add_child(team_more);
			}
			continue;
		}
		if (kind == "retry") {
			// dsh's ModelRetryItem: one quiet line that says which attempt is
			// running, how long until it fires and why the last one died.
			HBoxContainer *retry_row = memnew(HBoxContainer);
			retry_row->set_name("RetryRow" + itos(i));
			retry_row->add_theme_constant_override("separation", 6);
			chat_cards->add_child(retry_row);

			Label *retry_dot = memnew(Label);
			retry_dot->set_text(String::utf8("↻"));
			retry_dot->add_theme_font_size_override("font_size", 13);
			retry_dot->add_theme_color_override("font_color", Color(1.0f, 0.76f, 0.32f));
			retry_row->add_child(retry_dot);

			Label *retry_text = memnew(Label);
			retry_text->set_name("RetryText" + itos(i));
			retry_text->set_text(String(card.get("content", "")));
			retry_text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			retry_text->set_clip_text(true);
			retry_text->add_theme_font_size_override("font_size", 13);
			retry_text->add_theme_color_override("font_color", kAgentMuted);
			retry_row->add_child(retry_text);
			continue;
		}
		if (kind == "error") {
			// dsh keeps a dead turn in the transcript with its own error surface
			// and a retry, instead of leaving only a line in the status bar.
			PanelContainer *err_panel = memnew(PanelContainer);
			err_panel->set_name("ErrorCard" + itos(i));
			err_panel->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			Ref<StyleBoxFlat> err_style;
			err_style.instantiate();
			err_style->set_bg_color(Color(0.16f, 0.075f, 0.085f));
			err_style->set_border_width_all(1);
			err_style->set_border_color(kAgentRed);
			err_style->set_corner_radius_all(0);
			err_style->set_content_margin_all(10);
			err_panel->add_theme_style_override("panel", err_style);
			chat_cards->add_child(err_panel);

			VBoxContainer *err_box = memnew(VBoxContainer);
			err_box->add_theme_constant_override("separation", 6);
			err_panel->add_child(err_box);

			Label *err_title = memnew(Label);
			err_title->set_name("ErrorTitle" + itos(i));
			err_title->set_text(TTR("Turn failed"));
			err_title->add_theme_font_size_override("font_size", 13);
			err_title->add_theme_color_override("font_color", kAgentRed);
			err_box->add_child(err_title);

			Label *err_body = memnew(Label);
			err_body->set_name("ErrorBody" + itos(i));
			err_body->set_text(String(card.get("content", "")));
			err_body->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
			err_body->add_theme_font_size_override("font_size", 13);
			err_body->add_theme_color_override("font_color", kAgentText);
			err_box->add_child(err_body);

			Button *err_retry = memnew(Button);
			err_retry->set_name("ErrorRetry" + itos(i));
			err_retry->set_text(TTR("Retry"));
			err_retry->set_h_size_flags(Control::SIZE_SHRINK_BEGIN);
			err_retry->add_theme_font_size_override("font_size", 12);
			err_retry->connect("pressed", callable_mp(this, &AgentDock::_retry_last_turn));
			err_box->add_child(err_retry);
			continue;
		}
		if (kind == "reasoning") {
			// dsh models the deliberation as a disclosure row above the answer:
			// a "Think" title, a one-line preview while it is folded, and the full
			// reasoning only after the reader opens it. It is not a bubble; it
			// must never compete with the answer for attention. Both labels exist
			// at all times and the toggle only flips visibility, because rebuilding
			// the transcript to fold one row moves the reader's scroll and steals
			// focus from the composer.
			const String expand_key = vformat("think:%d", i);
			// dsh's verbose mode opens the deliberation by default, compact hides
			// the preview entirely, and the two middle modes keep it one line.
			const bool think_open = expanded_cards.has(expand_key)
					? bool(expanded_cards[expand_key])
					: chat_view_mode == "verbose";
			const bool think_live = bool(card.get("live", false)) || String(card.get("status", "")) == "streaming";
			VBoxContainer *think_box = memnew(VBoxContainer);
			think_box->set_name("ThinkRow" + itos(i));
			think_box->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			think_box->add_theme_constant_override("separation", 2);
			chat_cards->add_child(think_box);

			HBoxContainer *think_head = memnew(HBoxContainer);
			think_head->add_theme_constant_override("separation", 6);
			think_box->add_child(think_head);

			// dsh hangs the deliberation off a quiet rail so it reads as a note
			// about the answer rather than as another message in the thread.
			Panel *think_rail = memnew(Panel);
			think_rail->set_name("ThinkRail" + itos(i));
			think_rail->set_custom_minimum_size(Size2(2, 0));
			think_rail->set_h_size_flags(Control::SIZE_SHRINK_BEGIN);
			Ref<StyleBoxFlat> think_rail_style;
			think_rail_style.instantiate();
			think_rail_style->set_bg_color(kAgentBorder);
			think_rail_style->set_corner_radius_all(0);
			think_rail->add_theme_style_override("panel", think_rail_style);
			think_head->add_child(think_rail);

			Button *think_toggle = memnew(Button);
			think_toggle->set_name("ThinkToggle" + itos(i));
			think_toggle->set_text(think_live ? TTR("thinking") : TTR("Think"));
	think_toggle->set_meta("live", think_live);
			think_toggle->set_flat(true);
			think_toggle->set_focus_mode(Control::FOCUS_ALL);
			think_toggle->set_tooltip_text(TTR("Show the model's reasoning for this turn"));
			think_toggle->add_theme_font_size_override("font_size", 13);
			think_toggle->add_theme_color_override("font_color", kAgentMuted);
			think_toggle->add_theme_color_override("font_hover_color", kAgentText);
			think_head->add_child(think_toggle);

			const String think_text = String(card.get("content", ""));
			const String think_placeholder = String(card.get("placeholder", "")).strip_edges();
			String preview_body = think_text.strip_edges();
			if (preview_body.is_empty()) {
				preview_body = think_placeholder;
			}
			// dsh shows where the model is right now. Models usually emit the
			// deliberation as one long line, so a first-line preview froze for
			// the whole stream; the tail keeps moving as tokens arrive.
			String preview;
			if (think_live && preview_body.length() > 72) {
				preview = preview_body.substr(preview_body.length() - 72);
			} else if (think_live) {
				preview = preview_body;
			} else {
				preview = preview_body.get_slice("\n", 0).strip_edges();
			}
			preview = preview.strip_edges();
			// Each transcript mode states its own appetite for deliberation text.
			const int preview_limit = chat_view_mode == "compact" ? 0
					: (chat_view_mode == "detailed" || chat_view_mode == "verbose") ? 200 : 72;
			if (preview_limit > 0 && preview.length() > preview_limit) {
				preview = preview.substr(0, preview_limit) + String::utf8("…");
			}
			Label *think_preview = memnew(Label);
			think_preview->set_name("ThinkPreview" + itos(i));
			think_preview->set_text(preview);
			think_preview->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			think_preview->set_clip_text(true);
			think_preview->set_visible(!think_open && preview_limit > 0);
			think_preview->add_theme_font_size_override("font_size", 12);
			think_preview->add_theme_color_override("font_color", kAgentMuted);
			think_head->add_child(think_preview);


			Label *think_body = memnew(Label);
			think_body->set_name("ThinkBody" + itos(i));
			const bool think_placeholder_only = think_text.strip_edges().is_empty() && !think_placeholder.is_empty();
			String think_display = think_text;
			if (think_placeholder_only) {
				think_display = think_placeholder;
			}
			think_body->set_text(think_display);
			if (think_placeholder_only) {
				think_body->add_theme_color_override("font_color", kAgentMuted);
			}
			think_body->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
			think_body->set_visible(think_open);
			think_body->add_theme_font_size_override("font_size", 13);
			think_body->add_theme_color_override("font_color", kAgentMuted);
			// Indent the deliberation under the toggle so the 2px rail reads as
			// the note's spine instead of a line running through the text.
			MarginContainer *think_body_margin = memnew(MarginContainer);
			think_body_margin->add_theme_constant_override("margin_left", 10);
			think_body_margin->add_theme_constant_override("margin_right", 4);
			think_body_margin->add_child(think_body);
			think_box->add_child(think_body_margin);

			think_toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_think_row).bind(expand_key, think_body, think_preview, think_toggle));
			continue;
		}
		if (kind == "tool") {
			// Group any adjacent tool calls, including conversations restored
			// from disk. Older stored cards may not carry group_id, and a model
			// can split one logical run across several assistant messages; the
			// transcript should still collapse into one quiet run row.
			int group_count = 1;
			while (i + group_count < p_cards.size()) {
				if (p_cards[i + group_count].get_type() != Variant::DICTIONARY) {
					break;
				}
				const Dictionary next = p_cards[i + group_count];
				// A message card between tool calls still breaks the run, so
				// separate requests never collapse together.
				if (String(next.get("kind", "")) != "tool") {
					break;
				}
				group_count++;
			}
			// A single call also belongs to the run timeline: one row with the
			// result line beats a lone card that repeats the same summary.
			if (group_count >= 1) {
				_render_tool_group(p_cards, i, group_count, i);
				i += group_count - 1;
				continue;
			}
		}
		const bool is_user_message = kind == "message" && role == "user";
		const bool is_assistant_message = kind == "message" && role == "assistant";
		const String expand_key = call_id.is_empty() ? vformat("%s:%d", kind, i) : call_id;
		const bool expanded = expanded_cards.has(expand_key) && bool(expanded_cards[expand_key]);

		PanelContainer *panel = memnew(PanelContainer);
		VBoxContainer *user_block = nullptr;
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
			const int max_width = MAX(220, int(available_width * 0.76f));
			panel->set_custom_minimum_size(Size2(CLAMP(150 + content.length() * 6, 200, max_width), 0));
			Color user_bg = _agent_user_surface().lerp(kAgentPanel, 0.42f);
			style = _agent_message_stylebox(user_bg, 12, 12);
			// A squared top-right corner reads as the speaker's edge, the way a
			// chat bubble points back at the person who typed it.
			style->set_corner_radius(CORNER_TOP_RIGHT, 4);
			style->set_content_margin(SIDE_LEFT, 16);
			style->set_content_margin(SIDE_RIGHT, 16);
		} else if (is_assistant_message) {
			// Replies read as transcript, not as another form field: the avatar
			// and byline carry the role, while the text sits directly on the
			// panel. A filled card around every short answer made the thread a
			// stack of boxes and stole width from the prose.
			style = _agent_message_stylebox(Color(0, 0, 0, 0), 0, 0);
		} else {
			style->set_bg_color(_agent_card_surface(kind, status));
			Color accent = Color(0.42f, 0.66f, 1.0f);
			const String card_style = EditorAtmosphere::current_style();
			if (card_style != "graphite") {
				accent = EditorAtmosphere::get_palette(card_style).accent;
			}
			if (status == "failed" || status == "rejected" || status == "expired" || kind == "error") {
				accent = kAgentRed;
			} else if ((status == "ok" || status == "approved" || status == "done") && kind != "tool") {
				accent = Color(0.48f, 0.86f, 0.58f);
			} else if (kind == "approval") {
				accent = Color(1.0f, 0.76f, 0.32f);
			}
			style->set_border_width_all(1);
			style->set_border_width(SIDE_LEFT, 3);
			style->set_border_color(Color(accent.r, accent.g, accent.b, 0.55f));
			style->set_corner_radius_all(0);
			style->set_content_margin_all(10);
		}
		panel->add_theme_style_override("panel", style);
		if (is_user_message) {
			user_block = memnew(VBoxContainer);
			user_block->set_name("CardBlock" + itos(i));
			user_block->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			user_block->add_theme_constant_override("separation", 4);
			user_block->add_child(panel);
			chat_cards->add_child(user_block);
		} else {
			chat_cards->add_child(panel);
		}

		VBoxContainer *inner = memnew(VBoxContainer);
		inner->add_theme_constant_override("separation", 6);
		panel->add_child(inner);

		HBoxContainer *head = memnew(HBoxContainer);
		head->add_theme_constant_override("separation", 8);
		head->set_visible(!is_user_message);
		inner->add_child(head);

		Label *title_label = memnew(Label);
		title_label->set_text(is_assistant_message ? TTR("Agent") : _shorten(card_title, 120));
		title_label->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		title_label->add_theme_font_size_override("font_size", is_assistant_message ? 10 : 12);
		title_label->set_modulate(is_assistant_message ? kAgentMuted : _role_color(role));
		head->add_child(title_label);

		if (kind == "plan") {
			Label *plan_dot = memnew(Label);
			plan_dot->set_text(String::utf8("●"));
			plan_dot->add_theme_font_size_override("font_size", 12);
			plan_dot->add_theme_color_override("font_color", _task_state_color(status));
			head->add_child(plan_dot);
			head->move_child(plan_dot, 0);
		}

		if (is_assistant_message) {
			PanelContainer *avatar = memnew(PanelContainer);
			avatar->set_custom_minimum_size(Size2(22, 22));
			avatar->set_h_size_flags(Control::SIZE_SHRINK_BEGIN);
			avatar->set_tooltip_text(TTR("Agent"));
			Ref<StyleBoxFlat> avatar_style;
			avatar_style.instantiate();
			avatar_style->set_bg_color(Color(0.16f, 0.25f, 0.36f));
			avatar_style->set_border_width_all(0);
			avatar_style->set_corner_radius_all(11);
			avatar_style->set_content_margin_all(1);
			avatar->add_theme_style_override("panel", avatar_style);
			Label *avatar_text = memnew(Label);
			avatar_text->set_text("AI");
			avatar_text->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
			avatar_text->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
			avatar_text->add_theme_font_size_override("font_size", 11);
			avatar_text->add_theme_color_override("font_color", Color(0.86f, 0.94f, 1.0f));
			avatar->add_child(avatar_text);
			head->add_child(avatar);
			head->move_child(avatar, 0);
		}

		// The per-reply token pill is useful when the panel is wide, but at the
		// default dock width it turned the header into a dashboard. Keep it as a
		// quiet, width-gated detail; the status bar still carries turn spend.
		if (is_assistant_message) {
			const Dictionary usage = card.get("usage", Dictionary());
			const int usage_total = int(usage.get("total", 0));
			if (usage_total > 0) {
				Label *usage_pill = memnew(Label);
				usage_pill->set_name("CardUsage" + itos(i));
				usage_pill->set_text(_format_token_count(usage_total) + " tok");
				usage_pill->add_theme_font_size_override("font_size", 12);
				usage_pill->add_theme_color_override("font_color", kAgentMuted);
				usage_pill->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
				usage_pill->set_visible(available_width >= 420);
				usage_pill->set_tooltip_text(vformat("%d prompt + %d completion",
						int(usage.get("prompt", 0)), int(usage.get("completion", 0))));
				head->add_child(usage_pill);
			}
		}

		const double card_unix_time = double(card.get("unix_time", 0.0));
		if (card_unix_time > 0.0 && !is_user_message) {
			Label *clock_label = memnew(Label);
			clock_label->set_name("CardClock" + itos(i));
			clock_label->set_text(_format_message_clock(card_unix_time));
			clock_label->add_theme_font_size_override("font_size", 12);
			clock_label->add_theme_color_override("font_color", kAgentMuted);
			clock_label->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
			clock_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_RIGHT);
			head->add_child(clock_label);
		}

		Label *status_tag = memnew(Label);
		status_tag->set_text(_status_label(status));
		status_tag->add_theme_font_size_override("font_size", 13);
		status_tag->set_modulate(_task_state_color(status));
		status_tag->set_visible(!is_user_message && !is_assistant_message &&
				!(kind == "tool" && (status == "ok" || status == "done")));
		head->add_child(status_tag);

		if (kind == "plan" || kind == "tool") {
			Button *locate = memnew(Button);
			locate->set_name("CardLocate" + itos(i));
			locate->set_text(kind == "plan" ? (call_id.is_empty() ? TTR("Task") : TTR("Current Step")) : TTR("Activity"));
			locate->set_focus_mode(Control::FOCUS_ALL);
			locate->set_tooltip_text(kind == "plan" ? TTR("Open the team drawer for this task") : TTR("Open the team drawer for recent activity"));
			locate->set_meta("kind", kind);
			locate->set_meta("call_id", call_id);
			locate->add_theme_font_size_override("font_size", 13);
			locate->add_theme_color_override("font_color", kAgentMuted);
			locate->add_theme_color_override("font_hover_color", kAgentText);
			locate->add_theme_color_override("font_pressed_color", kAgentText);
			locate->add_theme_style_override("normal", _agent_stylebox(Color(0, 0, 0, 0), kAgentBorder, 0, 6, 1));
			locate->add_theme_style_override("hover", _agent_stylebox(Color(1, 1, 1, 0.07f), kAgentAccent, 0, 6, 1));
			locate->add_theme_style_override("pressed", _agent_stylebox(Color(1, 1, 1, 0.12f), kAgentAccent, 0, 6, 1));
			locate->connect("pressed", callable_mp(this, &AgentDock::_locate_card).bind(kind, call_id));
			head->add_child(locate);
		}

		if (is_assistant_message) {
			const bool streaming_reply = status == "streaming";
			if (streaming_reply) {
				// A reply still being written has nothing to retry or copy yet; the
				// header says so in one quiet word instead of two dead buttons.
				Label *live_tag = memnew(Label);
				live_tag->set_name("CardStreamingTag" + itos(i));
				live_tag->set_text(TTR("Streaming"));
				live_tag->add_theme_font_size_override("font_size", 12);
				live_tag->add_theme_color_override("font_color", kAgentAccent);
				live_tag->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
				head->add_child(live_tag);
			}
			// Frame names Retry as the escape hatch for "the model misread me".
			// It re-runs the same turn through the host instead of making the
			// user retype the prompt.
			Button *retry = memnew(Button);
			retry->set_name("CardRetryReply" + itos(i));
			retry->set_text(TTR("Retry"));
			retry->set_focus_mode(Control::FOCUS_ALL);
			retry->set_visible(!streaming_reply);
			retry->set_flat(true);
			retry->set_tooltip_text(TTR("Ask again with the same prompt"));
			retry->add_theme_font_size_override("font_size", 12);
			retry->add_theme_color_override("font_color", kAgentMuted);
			retry->add_theme_color_override("font_hover_color", kAgentText);
			retry->add_theme_color_override("font_pressed_color", kAgentText);
			retry->add_theme_style_override("normal", _agent_stylebox(Color(0, 0, 0, 0), Color(0, 0, 0, 0), 6, 4, 0));
			retry->add_theme_style_override("hover", _agent_stylebox(Color(1, 1, 1, 0.06f), Color(0, 0, 0, 0), 6, 4, 0));
			retry->add_theme_style_override("pressed", _agent_stylebox(Color(1, 1, 1, 0.10f), Color(0, 0, 0, 0), 6, 4, 0));
			retry->connect("pressed", callable_mp(this, &AgentDock::_retry_last_turn));
			head->add_child(retry);

			// Frame and Cline both put copy on the assistant reply itself; a
			// transcript you can not lift text out of forces a screenshot.
			Button *copy = memnew(Button);
			copy->set_name("CardCopy" + itos(i));
			copy->set_text(TTR("Copy"));
			copy->set_focus_mode(Control::FOCUS_ALL);
			copy->set_visible(!streaming_reply);
			copy->set_flat(true);
			copy->set_tooltip_text(TTR("Copy this reply"));
			copy->add_theme_font_size_override("font_size", 12);
			copy->add_theme_color_override("font_color", kAgentMuted);
			copy->add_theme_color_override("font_hover_color", kAgentText);
			copy->add_theme_color_override("font_pressed_color", kAgentText);
			copy->add_theme_style_override("normal", _agent_stylebox(Color(0, 0, 0, 0), Color(0, 0, 0, 0), 6, 4, 0));
			copy->add_theme_style_override("hover", _agent_stylebox(Color(1, 1, 1, 0.06f), Color(0, 0, 0, 0), 6, 4, 0));
			copy->add_theme_style_override("pressed", _agent_stylebox(Color(1, 1, 1, 0.10f), Color(0, 0, 0, 0), 6, 4, 0));
			copy->connect("pressed", callable_mp(this, &AgentDock::_copy_card_message).bind(copy, String(card.get("content", ""))));
			head->add_child(copy);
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
					String intent = String(step.get("intent", "Steps"));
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
				plan_steps_label->add_theme_font_size_override("normal_font_size", 13);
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
			plan_summary->set_text(vformat(TTR("%d/%d steps | verification %d/%d"),
					done_steps, plan_steps.size(), passed_acceptance, acceptance.size()));
			plan_summary->add_theme_font_size_override("font_size", 12);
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
			toggle->set_text(expanded ? "Collapse" : "Expand");
			toggle->set_focus_mode(Control::FOCUS_ALL);
			toggle->set_tooltip_text(TTR("Expand or collapse this section"));
			toggle->connect("pressed", callable_mp(this, &AgentDock::_toggle_card_expanded).bind(expand_key));
			head->add_child(toggle);
		}

		Button *details = memnew(Button);
		details->set_name("CardDetails" + itos(i));
		details->set_text(TTR("Details"));
		details->set_focus_mode(Control::FOCUS_ALL);
		details->set_tooltip_text(TTR("View full arguments and result"));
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
			retry->set_text(TTR("Retry Tool"));
			retry->set_focus_mode(Control::FOCUS_ALL);
			retry->set_tooltip_text(TTR("Re-run this failed tool call with the same arguments"));
			retry->set_meta("call_id", call_id);
			retry->connect("pressed", callable_mp(this, &AgentDock::_retry_tool).bind(call_id));
			head->add_child(retry);
		}
		if (kind == "error" && bool(card.get("retryable", false))) {
			Button *retry = memnew(Button);
			retry->set_name("CardRetry");
			retry->set_text(TTR("Retry"));
			retry->set_focus_mode(Control::FOCUS_ALL);
			retry->set_tooltip_text(TTR("Resend the previous user request"));
			retry->connect("pressed", callable_mp(this, &AgentDock::_retry_chat));
			head->add_child(retry);

			Button *retry_failed = memnew(Button);
			retry_failed->set_name("CardRetryFailedSteps");
			retry_failed->set_text(TTR("Retry Failed Step"));
			retry_failed->set_focus_mode(Control::FOCUS_ALL);
			retry_failed->set_tooltip_text(TTR("Keep successful results and re-run only the failed tool calls from the previous round"));
			retry_failed->connect("pressed", callable_mp(this, &AgentDock::_retry_failed_steps));
			head->add_child(retry_failed);
		}

		const bool compact_tool = !is_user_message && !is_assistant_message && !expanded && kind == "tool";
		if (compact_tool) {
			if (status != "ok" && status != "done") {
				String summary = _first_content_line(content);
				if (summary.begins_with("{") || summary.begins_with("[")) {
					summary = TTR("The call did not succeed; expand to see details");
				}
				if (!summary.is_empty()) {
					Label *summary_label = memnew(Label);
					summary_label->set_text(_shorten(summary, 140));
					summary_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
					summary_label->add_theme_font_size_override("font_size", 14);
					summary_label->set_modulate(Color(1, 1, 1, 0.68f));
					inner->add_child(summary_label);
				}
			}
		} else {
			String body = content;
			if (kind == "tool" && !args.is_empty()) {
				body = TTR("Arguments ") + _shorten(JSON::stringify(args), expanded ? 1200 : 360) + "\n" + body;
			}
			if (!body.strip_edges().is_empty()) {
				if (is_user_message || is_assistant_message) {
					RichTextLabel *content_label = memnew(RichTextLabel);
					// An in-flight answer gets its own name: probes and the stop path
					// need to tell "the model is still writing" from "the reader just
					// sent a prompt", and both are CardText once committed.
					content_label->set_name(String(status == "streaming" ? "CardStream" : "CardText") + itos(i));
					Ref<StyleBoxEmpty> rich_style;
					rich_style.instantiate();
					content_label->add_theme_style_override("normal", rich_style);
					content_label->add_theme_style_override("focus", rich_style);
					content_label->set_use_bbcode(true);
					// dsh chatFileMentions: an inline-code token in the closing
					// answer opens the file it names. Only assistant prose
					// resolves mentions, and only against this turn's files.
					Array turn_mentions;
					if (is_assistant_message) {
						const Array *bucket = turn_produced.getptr(render_turn);
						if (bucket != nullptr) {
							turn_mentions = *bucket;
						}
					}
					_render_markdown(content_label, body, turn_mentions);					content_label->set_meta_underline(false);
					content_label->connect("meta_clicked", callable_mp(this, &AgentDock::_on_chat_mention_clicked));
					content_label->set_fit_content(true);
					content_label->set_scroll_active(false);
					content_label->set_selection_enabled(true);
					content_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
					content_label->add_theme_font_size_override("normal_font_size", 15);
					content_label->add_theme_constant_override("line_separation", 5);
					if (is_user_message) {
						content_label->add_theme_color_override("default_color", Color(1, 1, 1, 0.96f));
					}
					if (is_assistant_message) {
						MarginContainer *content_margin = memnew(MarginContainer);
						// Align the prose with the byline, leaving the avatar in its
						// own gutter instead of letting text run underneath it.
						content_margin->add_theme_constant_override("margin_left", 30);
						content_margin->add_child(content_label);
						inner->add_child(content_margin);
					} else {
						inner->add_child(content_label);
					}
					} else {
						Label *content_label = memnew(Label);
					content_label->set_name("CardText" + itos(i));
					content_label->set_text(_shorten(body, expanded ? 6000 : 1800));
					content_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
					content_label->add_theme_font_size_override("font_size", 14);
					content_label->set_modulate(Color(1, 1, 1, 0.84f));
					inner->add_child(content_label);
				}
			}
		}
		if (is_assistant_message && bool(card.get("interrupted", false))) {
			// A stop is a state of the answer, not a separate error card: keep the
			// partial text and say plainly that it was cut short.
			Label *stopped = memnew(Label);
			stopped->set_name("CardStopped" + itos(i));
			stopped->set_text(TTR("Stopped by you; this answer is partial"));
			stopped->add_theme_font_size_override("font_size", 12);
			stopped->add_theme_color_override("font_color", kAgentAmber);
			inner->add_child(stopped);
		}
		if (is_assistant_message && status != "streaming") {
			// Closing answer actions mirror the right-dock split: changes and
			// run logs open in the editor, while a stopped run can be retried
			// without retyping the prompt.
			const bool *had_tools_ptr = turn_tool_activity.getptr(render_turn);
			const bool had_tools = had_tools_ptr != nullptr && *had_tools_ptr;
			const Array *files = turn_produced.getptr(render_turn);
			const bool had_files = files != nullptr && !files->is_empty();
			const bool interrupted = bool(card.get("interrupted", false));
			if (had_files || had_tools || interrupted) {
				HBoxContainer *card_actions = memnew(HBoxContainer);
				card_actions->set_name("CardActions" + itos(i));
				card_actions->set_h_size_flags(Control::SIZE_EXPAND_FILL);
				card_actions->add_theme_constant_override("separation", 6);
				MarginContainer *actions_margin = memnew(MarginContainer);
				actions_margin->add_theme_constant_override("margin_left", 30);
				actions_margin->add_child(card_actions);
				inner->add_child(actions_margin);

				auto add_action_button = [this, card_actions](const String &p_name, const String &p_text,
						const String &p_tooltip, const Color &p_color) -> Button * {
					Button *button = memnew(Button);
					button->set_name(p_name);
					button->set_text(p_text);
					button->set_focus_mode(Control::FOCUS_ALL);
					button->set_tooltip_text(p_tooltip);
					button->add_theme_font_size_override("font_size", 12);
					button->add_theme_color_override("font_color", p_color);
					button->add_theme_color_override("font_hover_color", kAgentText);
					button->add_theme_color_override("font_pressed_color", kAgentText);
					button->add_theme_style_override("normal", _agent_stylebox(Color(0, 0, 0, 0), kAgentBorder, 5, 6, 1));
					button->add_theme_style_override("hover", _agent_stylebox(_agent_tinted_surface(kAgentAccent, 0.12f), kAgentAccent, 5, 6, 1));
					button->add_theme_style_override("pressed", _agent_stylebox(_agent_tinted_surface(kAgentAccent, 0.20f), kAgentAccent, 5, 6, 1));
					card_actions->add_child(button);
					return button;
				};

				if (had_files) {
					const String first_path = String((*files)[0]);
					Button *view_changes = add_action_button("CardViewChanges", TTR("View Changes"),
							TTR("Locate the changed files in the editor"), Color(0.58f, 0.78f, 1.0f));
					view_changes->connect("pressed", callable_mp(this, &AgentDock::_view_artifact_in_editor).bind(first_path));
				}
				if (had_tools) {
					Button *view_output = add_action_button("CardViewOutput", TTR("View Output"),
							TTR("Open the editor's Output panel"), kAgentMuted);
					view_output->connect("pressed", callable_mp(this, &AgentDock::_view_output));
				}
				if (interrupted) {
					Button *rerun = add_action_button("CardRerun", TTR("Run Again"),
							TTR("Rerun the last request"), kAgentAmber);
					rerun->connect("pressed", callable_mp(this, &AgentDock::_retry_last_turn));
				}
			}
		}
		if (is_user_message) {
			// The prompt's chrome belongs under the bubble, not inside it: a clock
			// and a quiet text action. Keeping the action out of the typed area
			// stops the message from reading like a form field.
			HBoxContainer *footer = memnew(HBoxContainer);
			footer->set_name("CardFooter" + itos(i));
			footer->set_alignment(BoxContainer::ALIGNMENT_END);
			footer->add_theme_constant_override("separation", 8);
			footer->set_h_size_flags(Control::SIZE_EXPAND_FILL);
			if (card_unix_time > 0.0) {
				Label *clock = memnew(Label);
				clock->set_name("CardClock" + itos(i));
				clock->set_text(_format_message_clock(card_unix_time));
				clock->add_theme_font_size_override("font_size", 12);
				clock->add_theme_color_override("font_color", kAgentMuted);
				clock->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
				footer->add_child(clock);
			}
			if (card.has("message_index")) {
				Button *edit = memnew(Button);
				edit->set_name("CardEditMessage");
				edit->set_text(TTR("Edit and Resend"));
				edit->set_focus_mode(Control::FOCUS_ALL);
				edit->set_flat(true);
				edit->set_tooltip_text(TTR("Branch from this message, keep the earlier context, and resend the edited content"));
				edit->add_theme_font_size_override("font_size", 12);
				edit->add_theme_color_override("font_color", kAgentMuted);
				edit->add_theme_color_override("font_hover_color", kAgentText);
				edit->add_theme_color_override("font_pressed_color", kAgentText);
				edit->add_theme_style_override("normal", _agent_stylebox(Color(0, 0, 0, 0), Color(0, 0, 0, 0), 6, 4, 0));
				edit->add_theme_style_override("hover", _agent_stylebox(Color(1, 1, 1, 0.06f), Color(0, 0, 0, 0), 6, 4, 0));
				edit->add_theme_style_override("pressed", _agent_stylebox(Color(1, 1, 1, 0.10f), Color(0, 0, 0, 0), 6, 4, 0));
				edit->set_h_size_flags(Control::SIZE_SHRINK_END);
				edit->connect("pressed", callable_mp(this, &AgentDock::_open_edit_message).bind(int(card.get("message_index", -1))));
				footer->add_child(edit);
			}
			if (footer->get_child_count() > 0) {
				if (user_block != nullptr) {
					user_block->add_child(footer);
				} else {
					inner->add_child(footer);
				}
			}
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
				preview->set_tooltip_text(TTR("Click to view the full screenshot\n") + image_path);
				preview->connect("pressed", callable_mp(this, &AgentDock::_open_card_details).bind(card));
				inner->add_child(preview);
			}
		}
	}
	if (produced_paths.is_empty()) {
		produced_paths = receipt_paths;
	}
	// DSH ui-deliverables turn tail: "Produced" plus one chip per file, capped
	// at six with an overflow count, each chip opening the file like the card
	// rows do.
	if (!produced_paths.is_empty() && !chat_raw_visible) {
		HBoxContainer *deliverable_row = memnew(HBoxContainer);
		deliverable_row->set_name("ChatDeliverablesRow");
		deliverable_row->add_theme_constant_override("separation", 8);
		deliverable_row->set_alignment(BoxContainer::ALIGNMENT_BEGIN);
		chat_cards->add_child(deliverable_row);

		Label *deliverable_label = memnew(Label);
		deliverable_label->set_name("ChatDeliverablesLabel");
		deliverable_label->set_text(TTR("Produced"));
		deliverable_label->add_theme_font_size_override("font_size", 14);
		deliverable_label->add_theme_color_override("font_color", kAgentMuted);
		deliverable_label->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
		deliverable_row->add_child(deliverable_label);

		HBoxContainer *chip_row = memnew(HBoxContainer);
		chip_row->add_theme_constant_override("separation", 6);
		deliverable_row->add_child(chip_row);

		const int shown = MIN(6, produced_paths.size());
		for (int p = 0; p < shown; p++) {
			const String path = String(produced_paths[p]);
			Button *chip = memnew(Button);
			chip->set_name(vformat("ChatDeliverable%d", p));
			// dsh caps each chip at 320px and ellipsizes the tail, so one long
			// filename cannot push the row past the dock. Buttons have no max
			// width here, so the same cap is applied to the text.
			const String file_name = path.get_file();
			const int kChipChars = 34;
			chip->set_text(file_name.length() > kChipChars
					? file_name.substr(0, kChipChars - 1) + String::utf8("…")
					: file_name);
			chip->set_tooltip_text(path);
			chip->set_clip_text(true);
			chip->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
			chip->set_flat(true);
			chip->set_focus_mode(Control::FOCUS_ALL);
			chip->set_custom_minimum_size(Size2(0, 22));
			chip->add_theme_font_size_override("font_size", 13);
			chip->add_theme_color_override("font_color", kAgentMuted);
			chip->add_theme_color_override("font_hover_color", kAgentText);
			Ref<StyleBoxFlat> chip_style = _agent_stylebox(Color(0.16f, 0.20f, 0.26f, 0.55f),
					Color(0.30f, 0.40f, 0.52f, 0.30f), 6, 6, 1);
			chip->add_theme_style_override("normal", chip_style);
			Ref<StyleBoxFlat> chip_hover = _agent_stylebox(Color(0.22f, 0.28f, 0.36f, 0.75f),
					Color(0.42f, 0.56f, 0.72f, 0.50f), 6, 6, 1);
			chip->add_theme_style_override("hover", chip_hover);
			chip->connect("pressed", callable_mp(this, &AgentDock::_open_artifact).bind(path));
			chip_row->add_child(chip);
		}
		if (produced_paths.size() > shown) {
			Label *more = memnew(Label);
			more->set_name("ChatDeliverablesMore");
			more->set_text(vformat(TTR("+%d more"), produced_paths.size() - shown));
			more->add_theme_font_size_override("font_size", 13);
			more->add_theme_color_override("font_color", kAgentMuted);
			more->set_vertical_alignment(VERTICAL_ALIGNMENT_CENTER);
			chip_row->add_child(more);
		}
	}
	if (chat_body_scroll != nullptr) {
		if (keep_following) {
			_scroll_chat_to_bottom(true);
		} else {
			chat_body_scroll->set_deferred("scroll_vertical", keep_scroll);
		}
	}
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
	String text = vformat(TTR("Team Activity | %d members | running %d | done %d"), members.size(), running, done);
	if (failed > 0) {
		text += vformat(TTR(" | failed %d"), failed);
	}
	if (!queue.is_empty()) {
		text += vformat(TTR(" | queued %d"), queue.size());
	}
	chat_team_strip_label->set_text(text);
	chat_team_strip->set_tooltip_text(TTR("A team activity card appears at the end of the chat; the workbench Team tab has the full roster, approvals, and history."));
	chat_team_strip->set_visible(true);
}

void AgentDock::_sync_steer_queue(AgentHost *p_host) {
	const Array pending = p_host->llm_state().get("steer_pending_items", Array());
	Array rebuilt;
	for (int i = 0; i < pending.size(); i++) {
		if (pending[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = pending[i];
		const String prompt = String(item.get("prompt", ""));
		Dictionary row;
		row["prompt"] = prompt;
		Dictionary previous;
		if (i < chat_steer_queue.size() && chat_steer_queue[i].get_type() == Variant::DICTIONARY) {
			previous = chat_steer_queue[i];
		}
		row["input"] = String(previous.get("prompt", "")) == prompt && !previous.is_empty()
				? String(previous.get("input", prompt))
				: prompt;
		row["attachments"] = item.get("attachments", Array());
		rebuilt.push_back(row);
	}
	chat_steer_queue = rebuilt;
}

void AgentDock::_render_chat(AgentHost *p_host) {
	_sync_steer_queue(p_host);
	_render_chat_model(p_host);
	_render_chat_list(p_host);
	_render_roles(p_host);
	_refresh_chat_team_strip(p_host);
	const Dictionary state = p_host->llm_state();
	if (model_setup_banner != nullptr) {
		const bool model_ready = bool(state.get("configured", false));
		model_setup_banner->set_visible(!model_ready);
		if (!model_ready && model_setup_detail != nullptr) {
			const bool has_endpoint = !String(state.get("endpoint", "")).is_empty();
			const bool has_key = bool(state.get("api_key_set", false));
			if (has_endpoint && !has_key) {
				model_setup_detail->set_text(TTR("The endpoint is saved, but no API key is set. Add the key once to start a conversation."));
			} else {
				model_setup_detail->set_text(TTR("No API key is configured yet. Add an endpoint, model, and key once; the Agent will remember them for this editor."));
			}
		}
	}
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
		const String scene_name = edited_scene.is_empty() ? TTR("No Scene") : edited_scene.get_file();
		chat_status_meta->set_text(vformat(TTR("Context %d%% | %d files | %s"),
				context_percent, pending_files, scene_name));
		// A near-full window is the quiet quota notice an editor needs: amber,
		// not a modal, and it clears itself once the run ends.
		chat_status_meta->add_theme_color_override("font_color",
				context_percent >= 85 ? kAgentAmber : kAgentMuted);
		chat_status_meta->set_tooltip_text(vformat(
				TTR("Context %d/%d tokens | %d files pending review | %s"),
				used_tokens, budget_tokens, pending_files, edited_scene));
	}
	const String phase = String(state.get("phase", "idle"));
	const String previous_phase = last_render_phase;
	if (phase == "streaming" &&
			(last_render_phase.is_empty() || last_render_phase == "idle" ||
					last_render_phase == "done" || last_render_phase == "completed" ||
					last_render_phase == "failed" || last_render_phase == "error")) {
		_capture_run_resource_baseline(state);
	}
	last_render_phase = phase;
	if (chat_phase != nullptr) {
		String phase_text = TTR("Idle");
		Color phase_color = kAgentMuted;
		if (phase == "streaming") {
			phase_text = TTR("Streaming");
			phase_color = kAgentAccent;
		} else if (phase == "done" || phase == "completed") {
			phase_text = TTR("Completed");
			phase_color = Color(0.55f, 0.88f, 0.6f);
		} else if (phase == "failed" || phase == "error") {
			phase_text = TTR("Failed");
			phase_color = Color(1.0f, 0.55f, 0.55f);
		} else if (phase == "waiting_approval") {
			phase_text = TTR("Waiting for Approval");
			phase_color = Color(1.0f, 0.78f, 0.35f);
		}
		chat_phase->set_text(phase_text);
		chat_phase->add_theme_color_override("font_color", phase_color);
	}

	// Make the dock's own tab carry the run state, so Agent activity is
	// visible from the editor's dock strip without opening the panel. Approval
	// is the one blocking state that also brings the workspace to the front.
	String dock_phase_text = TTR("Idle");
	Color dock_title_color = kAgentText;
	if (phase == "streaming") {
		dock_phase_text = TTR("Streaming");
		dock_title_color = kAgentAccent;
	} else if (phase == "done" || phase == "completed") {
		dock_phase_text = TTR("Completed");
		dock_title_color = Color(0.55f, 0.88f, 0.6f);
	} else if (phase == "failed" || phase == "error") {
		dock_phase_text = TTR("Failed");
		dock_title_color = Color(1.0f, 0.55f, 0.55f);
	} else if (phase == "waiting_approval") {
		dock_phase_text = TTR("Waiting for Approval");
		dock_title_color = Color(1.0f, 0.78f, 0.35f);
	}
	set_title_color(dock_title_color);
	set_tooltip_text(vformat(TTR("Agent — %s. Editor views follow approved scene, script and file actions."),
			dock_phase_text));
	if (phase == "waiting_approval" && previous_phase != "waiting_approval") {
		make_visible();
	}
	const String streaming_text = String(state.get("assistant_text", ""));
	Array cards = p_host->llm_cards();
	// ChatPresentation builds cards from committed messages, so an in-flight
	// assistant delta is not in the history yet. Grow the last assistant bubble
	// in place when the committed text is already a prefix of the delta; only a
	// genuinely new answer earns its own streaming bubble. Otherwise a step
	// boundary that reports streaming while the message is on disk paints the
	// same answer twice.
	if (phase == "streaming" && !streaming_text.is_empty()) {
		int last_user_card = -1;
		for (int i = cards.size() - 1; i >= 0; i--) {
			if (cards[i].get_type() == Variant::DICTIONARY && String(Dictionary(cards[i]).get("role", "")) == "user") {
				last_user_card = i;
				break;
			}
		}
		bool merged = false;
		for (int i = cards.size() - 1; i > last_user_card; i--) {
			if (cards[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			Dictionary card = cards[i];
			if (String(card.get("kind", "")) != "message" || String(card.get("role", "")) != "assistant") {
				continue;
			}
			const String committed = String(card.get("content", "")).strip_edges();
			const String live = streaming_text.strip_edges();
			if (live.begins_with(committed) || committed.begins_with(live)) {
				if (live.length() > committed.length()) {
					card["content"] = streaming_text;
				}
				card["status"] = "streaming";
				cards[i] = card;
				merged = true;
			}
			break;
		}
		if (!merged) {
			Dictionary streaming_card;
			streaming_card["kind"] = "message";
			streaming_card["role"] = "assistant";
			streaming_card["title"] = "Agent | Streaming";
			streaming_card["content"] = streaming_text;
			streaming_card["status"] = "streaming";
			streaming_card["tool"] = String();
			streaming_card["args"] = Dictionary();
			streaming_card["call_id"] = String();
			streaming_card["collapsed"] = false;
			cards.push_back(streaming_card);
		}
	}
	// Messages typed while a run is in flight are not in the host history yet;
	// they sit here as queued rows until the current turn settles.
	for (int qi = 0; qi < chat_queue.size(); qi++) {
		if (chat_queue[qi].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = chat_queue[qi];
		String summary = String(item.get("input", ""));
		if (summary.is_empty()) {
			summary = String(item.get("prompt", ""));
		}
		Dictionary queued;
		queued["kind"] = "queued";
		queued["status"] = "queued";
		queued["queue_label"] = TTR("Queued");
		queued["summary"] = _shorten(summary.replace("\n", " ").strip_edges(), 90);
		queued["queue_index"] = qi;
		queued["has_attachments"] = !Array(item.get("attachments", Array())).is_empty();
		cards.push_back(queued);
	}
	// Next-step steering is not a next-turn queue: it is already inside the
	// running agent and will join after the current tool round. Show it
	// separately with a negative index so the same Edit/Cancel controls can be
	// routed to the agent's steering queue.
	for (int qi = 0; qi < chat_steer_queue.size(); qi++) {
		if (chat_steer_queue[qi].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = chat_steer_queue[qi];
		String summary = String(item.get("input", ""));
		if (summary.is_empty()) {
			summary = String(item.get("prompt", ""));
		}
		Dictionary queued;
		queued["kind"] = "queued";
		queued["status"] = "next_step";
		queued["queue_label"] = TTR("Next step");
		queued["summary"] = _shorten(summary.replace("\n", " ").strip_edges(), 90);
		queued["queue_index"] = -qi - 1;
		queued["has_attachments"] = !Array(item.get("attachments", Array())).is_empty();
		cards.push_back(queued);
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
		team_card["title"] = TTR("Team Activity");
		team_card["status"] = team_failed > 0 ? "failed" : (team_running > 0 ? "running" : "done");
		team_card["summary"] = vformat(TTR("Running %d | done %d%s%s"),
				team_running, team_done,
				team_failed > 0 ? vformat(TTR(" | failed %d"), team_failed) : String(),
				team_queue.is_empty() ? String() : vformat(TTR(" | queued %d"), team_queue.size()));
		team_card["members"] = team_activity;
		team_card["collapsed"] = false;
		cards.push_back(team_card);
	}
	// Resolved approvals are history, not live conversation. Keeping them in the
	// transcript pushes the actual result and the artifact receipt below the
	// fold; the Approvals workbench still holds the full decision log.
	Array visible_cards;
	for (int i = 0; i < cards.size(); i++) {
		if (cards[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary card = cards[i];
		if (String(card.get("kind", "")) == "approval" &&
				String(card.get("status", "")) != "pending" &&
				String(card.get("status", "")) != "waiting") {
			continue;
		}
		visible_cards.push_back(card);
	}
	cards = visible_cards;
	const Dictionary artifact_receipt = _artifact_receipt(state, cards);
	if (!artifact_receipt.is_empty()) {
		cards.push_back(artifact_receipt);
	}
	// dsh keeps a compaction visible as a transcript row instead of a silent
	// drop; the host already knows how many earlier messages left the window.
	const Dictionary context_state = p_host->llm_context();
	const int dropped_messages = int(context_state.get("dropped_messages", 0));
	if (dropped_messages > 0) {
		Dictionary context_card;
		context_card["kind"] = "context";
		context_card["status"] = "info";
		context_card["summary"] = vformat(String::utf8("Context compacted · %d earlier messages dropped"), dropped_messages);
		cards.push_back(context_card);
	}
	_render_cards(cards);
	_render_turn_rail(cards);
	if ((!chat_queue.is_empty() || !chat_steer_queue.is_empty()) && !chat_queue_flush_pending) {
		const String queue_phase = String(state.get("phase", ""));
		if (queue_phase == "idle" || queue_phase == "done" || queue_phase == "completed" ||
				queue_phase == "failed" || queue_phase == "cancelled") {
			chat_queue_flush_pending = true;
			callable_mp(this, &AgentDock::_flush_chat_queue).call_deferred();
		}
	}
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
			const String message_role = role == "assistant" ? TTR("Agent") : role == "user" ? TTR("User") : role == "tool" ? TTR("Tool") : role;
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
		chat_view->add_text(TTR("[Agent | Streaming]\n"));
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
				? vformat(TTR(" auto-deny after %d seconds."), MAX(1, (timeout_ms + 999) / 1000))
				: String();
		flow_approval_title->set_text(TTR("Waiting for Your Approval"));
		const String approval_tool = String(approval.get("tool", ""));
		const bool staged_approval = approval_tool == "workspace.apply_patch";
		const bool mixed_batch_approval = approval_tool == "workspace.batch";
		const bool resource_staged_approval = approval_tool == "resource.save";
		const bool project_staged_approval = approval_tool == "project.setting";
		const bool scene_staged_approval = approval_tool == "scene.save";
		String approval_meta_suffix = TTR(" | runs after approval");
		String approval_detail = TTR("Runs after approval; this tool writes directly to project files.");
		if (staged_approval) {
			approval_meta_suffix = TTR(" | staged after approval");
			approval_detail = TTR("After approval it is staged; project files are written when applied.");
		} else if (mixed_batch_approval) {
			approval_meta_suffix = TTR(" | text changes staged");
			approval_detail = TTR("Text writes, copies, moves, and deletes are staged; binary writes and directory creation run directly.");
		} else if (resource_staged_approval) {
			approval_meta_suffix = TTR(" | text resources staged");
			approval_detail = TTR("Text resources are staged; binary resources and compressed saves write directly to project files.");
		} else if (scene_staged_approval) {
			approval_meta_suffix = TTR(" | current scene text staged");
			approval_detail = TTR("The current .tscn is staged; Save As, .scn, preview thumbnails, or externally edited resources write directly.");
		} else if (project_staged_approval) {
			approval_meta_suffix = TTR(" | project configuration");
			approval_detail = TTR("For new projects, the three text files are staged; settings changes and erases write directly to project files.");
		}
		if (flow_approval_meta != nullptr) {
			flow_approval_meta->set_text(_approval_summary(approval) + approval_meta_suffix);
		}
		if (flow_approval_detail != nullptr) {
			flow_approval_detail->set_text(approval_detail + expiry);
		}
		if (approval_label != nullptr) {
			approval_label->set_text(vformat(TTR("Pending approval: %s"), String(approval.get("tool", "?"))));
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
			approval_batch_label->set_text(vformat(TTR("%d chats pending approval: %s"),
					pending_approvals.size(), String(", ").join(names)));
		}
	}
	if (!String(state.get("last_error", "")).is_empty()) {
		chat_view->push_color(Color(1, 0.45f, 0.45f));
		chat_view->add_text("[Error] " + _error_message_label(String(state.get("last_error", ""))) + "\n");
		chat_view->pop();
	}

	const uint64_t status_now_ms = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_msec() : 0;
	const bool busy = phase == "streaming" || phase == "waiting_approval";
	const String status_phase = _status_label(phase);
	const int status_step = int(state.get("step_count", 0));
	const int status_tools = int(state.get("tool_call_count", 0));
	const int status_prompt_tokens = int(state.get("prompt_tokens", 0));
	const int status_completion_tokens = int(state.get("completion_tokens", 0));
	String status;
	if (phase == "idle" && status_step == 0 && status_tools == 0 && status_prompt_tokens == 0 && status_completion_tokens == 0) {
		status = status_phase;
	} else {
		status = vformat(TTR("%s | step %d | %d tools | tokens %d/%d"),
				status_phase, status_step, status_tools, status_prompt_tokens, status_completion_tokens);
	}
	if (int(state.get("retry_count", 0)) > 0) {
		status += String::utf8("  ·  retries ") + itos(int(state.get("retry_count", 0)));
	}
	const Dictionary retry_state = state.get("retry", Dictionary());
	if (bool(retry_state.get("active", false))) {
		const int wait_s = MAX(0, int(retry_state.get("delay_ms", 0)) / 1000);
		status += String::utf8("  ·  retrying ") +
				vformat("%d/%d in %ds", int(retry_state.get("attempt", 1)), int(retry_state.get("max", 1)), wait_s);
	}
	const String stop_suffix = _status_suffix(String(state.get("status", "")));
	if (!chat_queue.is_empty()) {
		status += String::utf8(" · ") + vformat(TTR("%d queued"), chat_queue.size());
	}
	if (!chat_steer_queue.is_empty()) {
		status += String::utf8(" · ") + vformat(TTR("%d next step"), chat_steer_queue.size());
	}
	if (!stop_suffix.is_empty()) {
		status += String::utf8(" · ") + stop_suffix;
	}
	// dsh puts a live clock next to the running indicator. The dock keeps the
	// base line so the frame loop can repaint only the elapsed part.
	if (busy) {
		if (chat_run_started_ms == 0) {
			chat_run_started_ms = status_now_ms;
		}
		chat_status_base = status;
		chat_status_live = true;
		status += String::utf8(" · ") + _run_elapsed_label(status_now_ms - chat_run_started_ms);
	} else {
		chat_run_started_ms = 0;
		chat_status_live = false;
	}
	if (status_now_ms >= status_hold_ms) {
		chat_status->set_text(status);
	}
	_refresh_chat_view_button();
	// Stream Chat and Vercel both swap Send for Stop in the same slot, so the
	// controls never sit side by side and the eye never has to move. A draft
	// typed during a run brings Send back: pressing it queues the ask instead of
	// being a dead button next to Stop.
	const bool has_draft = chat_input != nullptr && !chat_input->get_text().strip_edges().is_empty();
	chat_send->set_visible(!busy || has_draft);
	chat_send->set_disabled(false);
	chat_send->set_tooltip_text(busy ? TTR("Queue this message for when the run ends") : TTR("Send message"));
	chat_cancel->set_disabled(!busy);
	chat_cancel->set_visible(busy);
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
		task_status->set_text(TTR("No task plan yet."));
		task_view->add_text(TTR("After the agent calls task.plan, plan steps, failure reasons, and acceptance items appear here.\n"));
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
	task_status->set_text(vformat(TTR("Task %s | %s | %d/%d steps | verification %d/%d"),
			task_id, _status_label(state), done_steps, steps.size(),
			int(p_task.get("acceptance_passed", 0)), int(p_task.get("acceptance_count", 0))));

	task_view->push_color(_task_state_color(state));
	task_view->add_text(plan_title + "\n");
	task_view->pop();
	task_view->add_text(vformat(TTR("Status %s"), _status_label(state)) +
			(failed_steps > 0 ? vformat(TTR(" | failed steps %d"), failed_steps) : String()) + "\n\n");

	task_view->add_text(TTR("Steps\n"));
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
		String detail = vformat(TTR("     %s | %s | attempt %d"),
				tool.is_empty() ? TTR("(no tool)") : tool,
				_status_label(step_state), int(step.get("attempts", 0)));
		if (!match.is_empty()) {
			detail += TTR(" | match ") + _shorten(JSON::stringify(match), 120);
		}
		task_view->add_text(detail + "\n");
		const String error_code = step.get("error_code", String());
		if (!error_code.is_empty()) {
			task_view->add_text(vformat(TTR("     Error %s | first %s\n"),
					error_code, String(step.get("first_error_code", error_code))));
		}
	}

	if (!acceptance.is_empty()) {
		task_view->add_text(TTR("\nVerification\n"));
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
		task_view->add_text(vformat(TTR("\nRecent tools %s | %s | %s\n"),
				String(last.get("tool", "?")),
				bool(last.get("ok", false)) ? TTR("Success") : TTR("Failed"),
				String(last.get("code", ""))));
	}
}

// Folding the whole transcript through JSON on every refresh costs more than the
// repaint it guards: the cards array carries every message body and tool result.
// The fields the renderer actually reads collapse into one cheap value instead.
// An edit that keeps the same length and hash is not visible to the renderer, and
// the next revision recomputes this anyway.
static uint64_t _cards_fingerprint(const Array &p_cards) {
	uint64_t h = 1469598103934665603ULL;
	const uint64_t prime = 1099511628211ULL;
	const auto mix = [&h, prime](uint64_t p_value) {
		h ^= p_value;
		h *= prime;
	};
	mix(uint64_t(p_cards.size()));
	for (int i = 0; i < p_cards.size(); i++) {
		if (p_cards[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary card = p_cards[i];
		mix(uint64_t(String(card.get("kind", "")).hash()));
		mix(uint64_t(String(card.get("status", "")).hash()));
		mix(uint64_t(String(card.get("intent", "")).hash()));
		mix(uint64_t(String(card.get("call_id", "")).hash()));
		const Array locations = card.get("locations", Array());
		mix(uint64_t(locations.size()));
		for (int j = 0; j < locations.size(); j++) {
			mix(uint64_t(String(locations[j]).hash()));
		}
		const String text = String(card.get("text", ""));
		const String result = String(card.get("result", ""));
		mix(uint64_t(text.length()));
		mix(uint64_t(text.hash()));
		mix(uint64_t(result.length()));
		mix(uint64_t(result.hash()));
		// `content` is the field the transcript actually renders (answer text,
		// reasoning text, tool output). Leaving it out of the fingerprint made
		// every streaming update hash the same as the previous frame, so the
		// panel sat on the old transcript while tokens were already arriving.
		const String content = String(card.get("content", ""));
		mix(uint64_t(content.length()));
		mix(uint64_t(content.hash()));
	}
	return h;
}

// Chats, subagents, the team policy and the task are folded here only to decide
// whether anything moved. Subagent items carry each child prompt in full, so
// serializing them on every streaming refresh is the same cost the cards
// fingerprint above just removed. Hash the structure instead of the text.
static void _variant_fingerprint_mix(uint64_t &r_hash, const Variant &p_value, int p_depth) {
	const uint64_t prime = 1099511628211ULL;
	const auto mix = [&r_hash, prime](uint64_t p_v) {
		r_hash ^= p_v;
		r_hash *= prime;
	};
	mix(uint64_t(p_value.get_type()));
	if (p_depth > 10) {
		return;
	}
	if (p_value.get_type() == Variant::ARRAY) {
		const Array array = p_value;
		mix(uint64_t(array.size()));
		for (int i = 0; i < array.size(); i++) {
			_variant_fingerprint_mix(r_hash, array[i], p_depth + 1);
		}
	} else if (p_value.get_type() == Variant::DICTIONARY) {
		const Dictionary dict = p_value;
		mix(uint64_t(dict.size()));
		for (const KeyValue<Variant, Variant> &E : dict) {
			_variant_fingerprint_mix(r_hash, E.key, p_depth + 1);
			_variant_fingerprint_mix(r_hash, E.value, p_depth + 1);
		}
	} else {
		mix(uint64_t(p_value.hash()));
	}
}

static uint64_t _variant_fingerprint(const Variant &p_value) {
	uint64_t h = 1469598103934665603ULL;
	_variant_fingerprint_mix(h, p_value, 0);
	return h;
}

void AgentDock::refresh(const Dictionary &p_snapshot) {
	if (status_label == nullptr) {
		return;
	}
	AgentHost *host = AgentHost::get_singleton();
	if (host == nullptr) {
		return;
	}
	const Dictionary llm_state = host->llm_state();
	const Dictionary context_state = llm_state.get("context", Dictionary());
	// A streaming refresh only needs the transcript. Snapshotting the whole
	// edited scene every 100 ms would cost more than the tokens it displays.
	const bool streaming_refresh = String(llm_state.get("phase", "")) == "streaming";
	if (!streaming_refresh && (tabs == nullptr || tabs->get_current_tab() == 0)) {
		_refresh_game_context();
	}
	const Array cards = host->llm_cards();
	const Array pending_approvals = host->llm_pending_approvals();
	const String chats_signature = String::num_uint64(_variant_fingerprint(host->llm_chats()));
	const String subagents_signature = String::num_uint64(_variant_fingerprint(host->llm_subagents(host->chat_active_id())));
	const String team_signature = String::num_uint64(_variant_fingerprint(host->team_policy_state())) + "|" +
			String::num_uint64(_variant_fingerprint(host->chat_team_roles(host->chat_active_id())));
	const String work_mode_signature = String::num_uint64(_variant_fingerprint(host->work_mode_state()));
	// The "Recent chat" line is read from llm_history(), but nothing in the state
	// counters tracks a committed message: the assistant reply lands in history
	// after the run flips to idle, so a signature built from phase/counters alone
	// can miss it and leave the bar showing the user's goal forever. Length of the
	// tail message is enough to notice the append without hashing the transcript.
	const Array history_now = host->llm_history();
	int history_tail_chars = 0;
	if (!history_now.is_empty() && history_now[history_now.size() - 1].get_type() == Variant::DICTIONARY) {
		history_tail_chars = String(Dictionary(history_now[history_now.size() - 1]).get("content", "")).length();
	}
	const String history_signature = vformat("%d|%d", history_now.size(), history_tail_chars);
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
			String::num_uint64(_variant_fingerprint(llm_state.get("pending_approval", Dictionary()))),
			int(context_state.get("used_tokens", 0)),
			int(context_state.get("dropped_messages", 0)),
			int(context_state.get("budget_tokens", 0)),
			String::num_uint64(_cards_fingerprint(cards)),
			String::num_uint64(_variant_fingerprint(llm_state.get("trace", Array()))),
			String::num_uint64(_variant_fingerprint(llm_state.get("cost", Dictionary()))),
			String::num_uint64(_variant_fingerprint(pending_approvals)),
			chats_signature,
			team_signature,
			subagents_signature,
			work_mode_signature) + "|" + tier_signature + "|" + history_signature;
	// The permission label is built from TTR at refresh time, so it has to be
	// re-applied even when the snapshot itself is unchanged; otherwise a locale
	// switch leaves the first (possibly English) rendering in place forever.
	_refresh_tier_button(tier_signature);
	const uint64_t calls = uint64_t(int64_t(p_snapshot.get("call_count", 0)));
	const Variant task_value = p_snapshot.get("task", Variant());
	const String task_signature = task_value.get_type() == Variant::DICTIONARY ? String::num_uint64(_variant_fingerprint(task_value)) : String();
	if (has_snapshot && calls == shown_calls && signature == last_llm_signature && task_signature == last_task_signature) {
		return;
	}
	has_snapshot = true;
	shown_calls = calls;
	last_llm_signature = signature;
	last_task_signature = task_signature;

	const String mode = p_snapshot.get("mode", "unknown");
	const String mode_label = mode == "editor" ? TTR("Editor") : mode == "game" ? TTR("Game") : TTR("Unknown Mode");
	const Variant work_mode_value = p_snapshot.get("work_mode", Variant());
	String work_mode_label = TTR("Project Policy");
	if (work_mode_value.get_type() == Variant::DICTIONARY) {
		work_mode_label = String(Dictionary(work_mode_value).get("label", work_mode_label));
	}
	status_label->set_text(vformat(TTR("Online | %s | %s"), mode_label, work_mode_label));
	status_label->add_theme_color_override("font_color", Color(0.48f, 0.84f, 0.60f));
	const Variant tools_value = p_snapshot.get("tools", Variant());
	if (tools_value.get_type() == Variant::ARRAY) {
		const Array tools = tools_value;
		tools_label->set_text(vformat(TTR("Tools %d"), tools.size()));
	}
	if (work_mode_badge != nullptr && work_mode_value.get_type() == Variant::DICTIONARY) {
		const Dictionary work_mode_info = work_mode_value;
		const String label = String(work_mode_info.get("label", TTR("Project Policy")));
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
		const Array journal_events = host->llm_journal(120, host->chat_active_id());
		const Dictionary journal_state = host->llm_journal_state(host->chat_active_id());
		if (!journal_events.is_empty()) {
			activity_view->add_text(vformat(TTR("Turn Journal | %d events | %d turns\n"),
					int(journal_state.get("records", journal_events.size())),
					int(journal_state.get("latest_turn", 0))));
			for (int i = 0; i < journal_events.size(); i++) {
				if (journal_events[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary record = journal_events[i];
				const String type = String(record.get("type", ""));
				const Dictionary data = record.get("data", Dictionary());
				String label = type;
				String detail;
				Color color = Color(0.68f, 0.72f, 0.78f);
				const String call_id = String(data.get("call_id", ""));
				if (type == "turn/start") {
					label = TTR("Turn start");
					detail = vformat(TTR("prompt %d chars | images %d | plan %s"),
							int(data.get("prompt_chars", 0)), int(data.get("images", 0)),
							bool(data.get("plan_only", false)) ? TTR("yes") : TTR("no"));
				} else if (type == "request/start") {
					label = TTR("Request");
					detail = vformat(TTR("%s | messages %d | tools %d | ~%d tokens"),
							String(data.get("model", "?")), int(data.get("messages", 0)),
							int(data.get("tools", 0)),
							int(Dictionary(data.get("context", Dictionary())).get("used_tokens", 0)));
					color = Color(0.58f, 0.78f, 1.0f);
				} else if (type == "assistant/message") {
					label = TTR("Assistant");
					detail = vformat(TTR("%d chars | think %d | tool calls %d"),
							int(data.get("chars", 0)), int(data.get("reasoning_chars", 0)),
							int(data.get("tool_calls", 0)));
				} else if (type == "tool/call") {
					label = TTR("Tool call");
					detail = String(data.get("name", "?"));
					const String preview = String(data.get("args_preview", ""));
					if (!preview.is_empty()) {
						detail += " | " + _shorten(preview.replace("\n", " "), 120);
					}
					color = Color(0.62f, 0.84f, 0.68f);
				} else if (type == "tool/result") {
					label = TTR("Tool result");
					detail = vformat(TTR("%s | %s | %s | %d ms"),
							String(data.get("tool", "?")),
							bool(data.get("ok", false)) ? TTR("Success") : TTR("Failed"),
							String(data.get("code", "-")), int64_t(data.get("elapsed_ms", 0)));
					color = bool(data.get("ok", false)) ? Color(0.5f, 0.9f, 0.5f) : Color(1, 0.5f, 0.5f);
				} else if (type == "approval/asked") {
					label = TTR("Approval asked");
					detail = vformat(TTR("%s | %s | expires %d ms"), String(data.get("tool", "?")),
							String(data.get("action", "write")), int(data.get("expires_in_ms", 0)));
					color = Color(1.0f, 0.75f, 0.35f);
				} else if (type == "approval/decided") {
					label = TTR("Approval decided");
					detail = vformat(TTR("%s | %s | %s"), String(data.get("tool", "?")),
							bool(data.get("approved", false)) ? TTR("approved") : TTR("rejected"),
							String(data.get("actor", "user")));
					color = bool(data.get("approved", false)) ? Color(0.5f, 0.9f, 0.5f) : Color(1, 0.5f, 0.5f);
				} else if (type == "retry/scheduled" || type == "retry/started") {
					label = type == "retry/scheduled" ? TTR("Retry scheduled") : TTR("Retry started");
					detail = type == "retry/scheduled"
							? vformat(TTR("attempt %d | %d ms | %s"), int(data.get("attempt", 0)),
									int(data.get("delay_ms", 0)), _error_message_label(String(data.get("reason", ""))))
							: vformat(TTR("attempt %d | %s"), int(data.get("attempt", 0)), String(data.get("model", "?")));
					color = Color(1.0f, 0.72f, 0.36f);
				} else if (type == "context/runtime") {
					label = TTR("Runtime context");
					detail = vformat(TTR("%d chars | %d sections"), int(data.get("chars", 0)),
							Array(data.get("sections", Array())).size());
					color = Color(0.62f, 0.72f, 0.9f);
				} else if (type == "context/compacted") {
					label = TTR("Compacted");
					detail = vformat(TTR("%d messages | %d pruned | %d pinned | digest %d chars"),
							int(data.get("dropped_messages", 0)), int(data.get("pruned_tools", 0)),
							int(data.get("pinned_messages", 0)), int(data.get("digest_chars", 0)));
					color = Color(0.72f, 0.64f, 0.92f);
				} else if (type == "step/end") {
					label = TTR("Step end");
					detail = vformat(TTR("%s | %d/%d tokens | %d ms"), String(data.get("status", "?")),
							int(data.get("prompt_tokens", 0)), int(data.get("completion_tokens", 0)),
							int64_t(data.get("latency_ms", 0)));
				} else if (type == "turn/end") {
					label = TTR("Turn end");
					detail = vformat(TTR("%s | %d steps | %d tools"), String(data.get("status", "?")),
							int(data.get("steps", 0)), int(data.get("tool_calls", 0)));
					color = Color(0.68f, 0.74f, 0.84f);
				} else if (type == "session/repair") {
					label = TTR("Recovered");
					detail = vformat(TTR("%d tool results closed as outcome_unknown"), int(data.get("results", 0)));
					color = Color(1.0f, 0.65f, 0.35f);
				}
				const int line_start = activity_view->get_line_count();
				activity_view->push_color(color);
				activity_view->add_text(vformat(TTR("#%d T%d.S%d | %s | %s\n"),
						int(record.get("seq", 0)), int(record.get("turn", 0)),
						int(record.get("step", 0)), label, detail));
				activity_view->pop();
				if (!call_id.is_empty()) {
					activity_lines[call_id] = line_start;
				}
			}
			activity_view->add_text("\n");
		} else {
			activity_view->add_text(TTR("Turn Journal | no events persisted yet\n\n"));
		}
		const Array trace = llm_state.get("trace", Array());
		const Dictionary cost = llm_state.get("cost", Dictionary());
		if (!trace.is_empty()) {
			activity_view->add_text(vformat(TTR("Turn Trace | %d turns | tokens %d/%d | cost $%.6f\n"),
					trace.size(), int(cost.get("prompt_tokens", 0)), int(cost.get("completion_tokens", 0)),
					double(cost.get("cost_usd", 0.0))));
			for (int i = 0; i < trace.size(); i++) {
				if (trace[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary entry = trace[i];
				activity_view->add_text(vformat(TTR("  Turn %d | %s | %d/%d tokens | tools %d | %d ms | $%.6f\n"),
						int(entry.get("round", i + 1)), _status_label(String(entry.get("status", "?"))),
						int(entry.get("prompt_tokens", 0)), int(entry.get("completion_tokens", 0)),
						int(entry.get("tool_calls", 0)), int(entry.get("latency_ms", 0)),
						double(entry.get("cost_usd", 0.0))));
			}
			activity_view->add_text("\n");
		}
		const Array recent_calls = host->get_recent_calls(64, host->chat_active_id());
		activity_view->add_text(vformat(TTR("%s | calls %d | recent %d\n\n"),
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
				activity_view->add_text(vformat(TTR("%s | %s | %s | %s | %d ms\n"),
						display_id.is_empty() ? String("-") : display_id,
						String(call.get("name", "?")),
						bool(call.get("ok", false)) ? TTR("Success") : TTR("Failed"),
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
			activity_view->add_text(TTR("No tool calls yet.\n\n"));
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
					activity_view->add_text(vformat(TTR("Running %s | %s | process %d\n"),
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
