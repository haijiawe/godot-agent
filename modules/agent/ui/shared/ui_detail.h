/**************************************************************************/
/*  ui_detail.h                                                           */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#pragma once

// Shared UI detail helpers extracted from ui/agent_dock.cpp.
// Constants are design tokens (start of ui_tokens.h migration); functions are
// formatting / factory helpers consumed by the dock and its panes.

#include "ui/shared/ui_names.h"

#include "core/object/object.h"
#include "core/object/ref_counted.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

class Button;
class ColorRect;
class Control;
class HBoxContainer;
class Image;
class ItemList;
class Label;
class LineEdit;
class OptionButton;
class PanelContainer;
class StyleBoxFlat;
class TabContainer;
class Texture2D;
class Theme;
class VBoxContainer;

namespace agent {

class AgentHost;

namespace ui_detail {

// --- Constants ---
inline const int kPreviewMaxDimension = 1024;
inline const int kPreviewCacheMaxEntries = 24;
// The dock sits inside the editor, so its base surfaces follow the editor's
// neutral dark gray instead of a saturated navy. Accent color is reserved for
// the current action and live state, not for every surface at once.
inline const Color kAgentBg(0.094f, 0.101f, 0.114f);
inline const Color kAgentPanel(0.118f, 0.126f, 0.141f);
inline const Color kAgentPanel2(0.146f, 0.156f, 0.174f);
inline const Color kAgentBorder(0.224f, 0.238f, 0.263f);
inline const Color kAgentText(0.905f, 0.914f, 0.933f);
inline const Color kAgentMuted(0.615f, 0.647f, 0.705f);
inline const Color kAgentAccent(0.392f, 0.654f, 1.0f);
// Right-dock sizing mirrors the approved layout: the Agent column opens at
// roughly 24% of the editor width (about 460px at 1920), stays draggable
// from 400px up to 720px, and double-click resets to that preferred width.
inline const int kAgentDockWidthMin = 400;
inline const int kAgentDockWidthMax = 720;
inline const int kAgentDockWidthDefault = 460;
// The atmosphere themes keep the neutral editor surfaces readable while also
// changing the shape language and animated art. Graphite is the same static
// dock users already know.
inline const char *const kAgentThemeIds[] = {
	"graphite", "starry", "ocean", "arcade", "ember", "frost", "kyoto"
};
inline constexpr int kAgentThemeCount = 7;
// Semantic colors from the cockpit mockup. The empty state and composer use
// them to break up the neutral editor chrome; they are deliberately brighter
// than the panel surfaces so a glance finds the next action.
inline const Color kAgentAmber(0.93f, 0.69f, 0.28f);
inline const Color kAgentGreen(0.36f, 0.80f, 0.52f);
inline const Color kAgentPurple(0.67f, 0.54f, 1.0f);
inline const Color kAgentRed(0.95f, 0.45f, 0.45f);
// Drawers and floating layers; retargeted to EditorSpec::surface_overlay.
inline const Color kAgentOverlay(0.1216f, 0.1333f, 0.1608f);

// Shared shape, spacing and type scale for the dock. Curated themes retarget
// colors through EditorSpec, while geometry stays on these tokens so the whole
// surface reads as one system across every atmosphere.
inline constexpr int kRadiusXs = 4;
inline constexpr int kRadiusSm = 6;
inline constexpr int kRadiusMd = 10;
inline constexpr int kRadiusLg = 14;
inline constexpr int kRadiusPill = 999;
inline constexpr int kSpaceXs = 4;
inline constexpr int kSpaceSm = 8;
inline constexpr int kSpaceMd = 12;
inline constexpr int kSpaceLg = 16;
inline constexpr int kFontMeta = 12;
inline constexpr int kFontBody = 14;
inline constexpr int kFontTitle = 15;
inline constexpr int kFontHeading = 17;
inline constexpr int kControlSm = 24;
inline constexpr int kControlMd = 28;
inline constexpr int kControlLg = 34;
inline constexpr int kListRowMinHeight = 44;

// --- Functions ---
String _shorten(const String &p_text, int p_limit);

// dsh keeps the token cost compact enough to sit in one message header row.
String _format_token_count(int p_tokens);

// Same clock the transcript chrome shows: local wall time, minutes only.
String _format_message_clock(double p_unix_time);

// Team members receive a long role brief followed by the actual delegated task.
// The dock should show the task/result, not the repeated role boilerplate.
String _team_task_tail(const String &p_task);

String _clock_label(int64_t p_seconds);

String _elapsed_label(uint64_t p_then_ms);

String _ticks_ago_label(uint64_t p_then_ticks);

// A running turn's elapsed time: dsh updates it every whole second, and switches
// to minutes once the wait passes a minute.
String _run_elapsed_label(uint64_t p_ms);

// Borrow the running editor's own icon set. A hand-drawn icon would read as a
// plugin bolted onto Godot; these read as part of the editor.
Ref<Texture2D> _editor_icon(const String &p_name);

Ref<Texture2D> _class_icon(const String &p_class, const String &p_fallback);

String _localized_property_name(const String &p_property, const String &p_class);

Ref<Texture2D> _resize_preview(const Ref<Image> &p_image, bool &r_resized);

Ref<Texture2D> _read_preview_texture(const String &p_path, bool &r_resized);

String _session_display_label(const String &p_session_id);

String _format_context_window(int p_tokens);

String _status_suffix(const String &p_status);

String _tier_label(const String &p_tier);

Color _tier_color(const String &p_tier);

String _card_kind_label(const String &p_kind);

// Compact names for the tool-run rows. Unknown tools keep their wire name so
// the user can still copy it into a bug report.
String _tool_row_label(const String &p_tool);

String _tool_row_path(const Dictionary &p_args);

void _append_readable_arg_lines(const Dictionary &p_args, const String &p_prefix, PackedStringArray &r_lines, int p_depth);

String _format_tool_args_readable(const Dictionary &p_args);

// The group header must say whether the run changed anything. A green
// "全部完成" on a run of 33 reads is technically true but misleading: the task
// may have produced no change at all. Unknown tools count as writes so an
// unrecognized read-only tool never gets the stronger claim.
bool _tool_row_is_read_only(const String &p_tool);

String _tool_row_args_hint(const String &p_tool, const Dictionary &p_args);

// dsh summarizes a run of calls with a category sentence instead of the wire
// names, because a header is skimmed, not read. The engine needs two categories
// dsh never had: browsing the editor and operating it — in a game task that is
// most of what actually happens.
String _tool_category(const String &p_tool);

String _tool_category_phrase(const String &p_category, bool p_running);

String _lower_first_letter(const String &p_text);

// "Read files and searched project": dsh joins the busiest categories, lowercases
// the tail, and stops at three plus "and more".
String _tool_category_summary(const Dictionary &p_counts, const Array &p_order);

String _tool_row_icon(const String &p_status);

String _provider_display_label(const String &p_provider);

// The host and LLM loop keep English messages as their internal contract. The
// Workbench translates the messages a user can actually hit, and leaves tool
// names, paths, model ids and protocol codes untouched.
bool _has_cjk(const String &p_text);

String _error_message_label(const String &p_message);

String _context_reason_label(const String &p_kind);

String _context_reason_detail(const String &p_kind, const String &p_detail);

String _resource_kind_label(const String &p_kind);

String _resource_action_label(const String &p_action);

String _severity_label(const String &p_severity);

String _capability_summary(const Dictionary &p_described);

Color _role_color(const String &p_role);

Color _task_state_color(const String &p_state);

Color _card_color(const String &p_kind, const String &p_status);

// dsh fades the edges of a clamped process group instead of cutting the last
// row mid-glyph. A dark shadow gradient reads as a fade on every dock theme;
// matching the panel color exactly would only work on one of them.
Ref<Texture2D> _tool_group_fade_texture(bool p_top);

int _agent_theme_index(const String &p_id);

String _agent_theme_id(int p_index);

Color _agent_tinted_surface(const Color &p_accent, float p_strength = 0.10f);

Color _agent_tinted_border(const Color &p_accent, float p_alpha = 0.55f);

// Card, chip and bubble accents follow the editor atmosphere. Semantic status
// colors stay visible, but they are mixed into the theme surface instead of
// becoming a flat gray block that ignores the rest of the editor.
Color _agent_chip_accent(int p_index);

Color _agent_card_surface(const String &p_kind, const String &p_status);

Color _agent_user_surface();

// Shared, cached StyleBoxFlat (S3-D2 ui_theme cache). The returned box is
// immutable: callers must never mutate it, since the same instance is handed to
// every node asking for the same colors + geometry under the same atmosphere.
// The cache key folds the resolved palette and geometry, so a theme switch
// misses stale entries automatically; _ui_theme_cache_clear() drops them eagerly.
Ref<StyleBoxFlat> _agent_stylebox(const Color &p_bg, const Color &p_border, int p_radius = 8,
		int p_margin = 10, int p_border_width = 1);
// Fresh, unshared box for call sites that tweak the result after creation
// (per-side border widths, shadows, extra margins). Bypasses the cache.
Ref<StyleBoxFlat> _agent_stylebox_unique(const Color &p_bg, const Color &p_border, int p_radius = 8,
		int p_margin = 10, int p_border_width = 1);
// Drops cached StyleBoxFlat instances and cached Themes (call on theme/language
// switch and when the dock is torn down).
void _ui_theme_cache_clear();

// Conversation bubbles are the one surface that stays soft in every atmosphere.
// The cut-paper rule belongs to panels and tool cards; applying it to a chat
// message turns the transcript into a stack of hard rectangles.
Ref<StyleBoxFlat> _agent_message_stylebox(const Color &p_bg, int p_radius = 11, int p_margin = 12);

// Flat button style presets shared by card footers and composer chips. Each
// preset fills the normal / hover / pressed boxes with one geometry so the
// states cannot drift apart.
void _agent_apply_ghost_button_styles(Button *p_button);
void _agent_apply_outline_chip_styles(Button *p_button, int p_radius, int p_margin);
void _agent_apply_accent_chip_styles(Button *p_button);

// DSH's composer and model menu are built from quiet, borderless rows: the
// surface supplies the card, a row only lights up under the pointer. Keeping
// that vocabulary in one helper is what stops the picker from drifting back
// into a stack of native buttons with mismatched paddings.
Ref<StyleBoxFlat> _agent_menu_row_style(const Color &p_bg, int p_radius = 9);

Button *_make_agent_menu_button(const Size2 &p_min_size, const Color &p_normal,
		const Color &p_hover, const Color &p_pressed);

HBoxContainer *_make_agent_menu_row_line(Button *p_row);

HBoxContainer *_make_workbench_row_line(Button *p_row);

Button *_make_agent_menu_row(const String &p_title, const String &p_value, bool p_chevron, Label **r_value);

Button *_make_agent_menu_model_row(const String &p_name, bool p_selected);

String _artifact_code_for_path(const String &p_path);

Color _artifact_color_for_path(const String &p_path);

void _apply_artifact_badge(PanelContainer *p_badge, const String &p_path);

PanelContainer *_make_artifact_badge(const String &p_path);

String _reasoning_label(const String &p_effort);

// Shared by the inline stage and the floating theater so effect pills keep the
// same visual language without rebuilding the same labels twice.
void _fill_effect_pills(HBoxContainer *p_box, const Array &p_effects, const String &p_prefix);

// A small repeated page intro. It gives non-chat tabs the same hierarchy as the
// conversation and team surfaces without adding another widget to every tab.
PanelContainer *_make_page_header(const String &p_title, const String &p_subtitle, const String &p_key);

// Shared panel shell pieces: a compact back/title/subtitle header and an empty
// state card used by the workbench sub-panels so every page has the same
// hierarchy and spacing without rebuilding labels per call site.
struct PanelHeaderParts {
	Button *back = nullptr;
	Label *title = nullptr;
	Label *subtitle = nullptr;
};

PanelContainer *_make_panel_header(const String &p_title, const String &p_subtitle,
		const String &p_title_name, const String &p_back_name, PanelHeaderParts *r_parts = nullptr);

PanelContainer *_make_panel_empty(const String &p_name, const String &p_title, const String &p_message);

// A single-line context chip: muted caption plus one truncating value. Three of
// these replace the old two-line context block so the conversation header stays
// as dense as the editor's own title bars.
PanelContainer *_make_context_chip(const String &p_caption, const String &p_chip_name,
		const String &p_value_name, Label *&r_value, const String &p_icon = String(),
		const Color &p_accent = kAgentAccent);

Ref<Theme> _make_agent_theme(const String &p_style_id = String());

void _collect_gd_files(const String &p_dir, const String &p_relative, Vector<String> &r_paths, int p_limit);

bool _is_user_attachment_path(const String &p_path);
bool _artifact_path_is_dir(const String &p_path);
Vector<String> _string_paths_from_variant(const Variant &p_value);
String _review_file_path(ItemList *p_review_files, int p_index, Dictionary *r_meta = nullptr);
void _reveal_in_filesystem(const String &p_path, Label *p_status);
String _artifact_kind_label(const String &p_path);
Dictionary _artifact_card_result(const Array &p_files, int p_staged_count);
String _chat_title_from_list(const Array &p_chats, const String &p_chat_id);
String _selected_chat_id(AgentHost *p_host, OptionButton *p_chat_select);
bool _md_table_separator(const String &p_line);
PackedStringArray _md_table_cells(const String &p_line);
int _md_widest_token(const String &p_text);
uint64_t _cards_fingerprint(const Array &p_cards);
bool _is_live_stream_card(const Variant &p_card);
bool _streaming_card_span(const Array &p_cards, int &r_start, int &r_end);
uint64_t _cards_fingerprint(const Array &p_cards);
void _variant_fingerprint_mix(uint64_t &r_hash, const Variant &p_value, int p_depth);
uint64_t _variant_fingerprint(const Variant &p_value);

} // namespace ui_detail
} // namespace agent
