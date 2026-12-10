#pragma once

// Project-scoped team policy for the native agent.
//
// The policy is a small, auditable JSON file committed with the project:
//
//   {
//     "version": 1,
//     "default_role": "viewer",
//     "roles": {
//       "viewer":  { "allow": ["scene.query", "workspace.*"] },
//       "editor":  { "allow": ["*"], "deny": ["runtime.script"] },
//       "admin":   { "allow": ["*"] }
//     }
//   }
//
// A role with no `allow` list allows nothing. `deny` wins over `allow`.
// A session may combine several roles: allows are unioned, while a deny in
// any selected role blocks the tool. Patterns are exact names, `prefix*`, or
// `*`. A missing policy file means "no team restriction" for backward
// compatibility; an invalid policy file fails closed (every tool is denied)
// rather than silently granting access.
//
// A policy may also opt into a built-in role pack:
//
//   { "version": 1, "preset": "godot-team", "default_role": "viewer" }
//   { "version": 1, "preset": "godot-engine-team", "default_role": "viewer" }
//   { "version": 1, "preset": "godot-game-team", "default_role": "orchestrator" }
//
// `godot-team` is for game-project production (scene/script/resource/ui/qa).
// `godot-engine-team` is for engine and module development (core/renderer/
// physics/build/module/patch-docs). `godot-game-team` is the job-based game
// team: 22 delivery members in four reporting lines (project lead, design,
// art, programming) around an orchestrator. A local `roles` object is merged
// on top: a same-name role replaces the preset role, new names append.

#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/dictionary.h"

namespace agent {

class TeamPolicy {
public:
	// Optional, per-tool argument scope. A rule only applies to a matching tool
	// and only inspects the declared argument names; this keeps path checks
	// explicit instead of guessing which string in an arbitrary tool call is a
	// path. `allow_paths` is a whitelist; `deny_paths` wins across roles.
	struct Rule {
		String tool;
		Vector<String> path_args;
		Vector<String> allow_paths;
		Vector<String> deny_paths;
	};

	struct Role {
		String name;
		String label;
		String description;
		// One compact, role-specific quality gate. Built-in job packs fill this
		// so child prompts say what a finished deliverable must contain, not
		// only which area the role owns. Custom JSON policies may set it too.
		String standard;
		// Built-in pack roles keep their standard as a bilingual prompt pair and
		// resolve it on every read, because the editor locale may initialize
		// after the policy is loaded. Custom JSON roles store literal text.
		bool builtin = false;
		// `allow` is the composed runtime whitelist. The three fields below keep
		// the authoring layers visible: every game-team job gets `shared`, then
		// the bundles it named, and `exclusive` lists tools its owned bundles
		// reserved for this job. Custom JSON policies leave them empty.
		Vector<String> allow;
		Vector<String> shared;
		Vector<String> bundles;
		Vector<String> exclusive;
		Vector<String> deny;
		Vector<Rule> rules;
	};

private:
	bool loaded = false;
	bool valid = true;
	String path;
	String preset;
	String default_role;
	String error;
	Vector<Role> roles;

	const Role *_find_role(const String &p_name) const;
	static String _label_for(const String &p_name);
	static bool _matches(const String &p_pattern, const String &p_tool);
	static bool _read_patterns(const Variant &p_value, Vector<String> &r_out, String &r_error);
	static bool _read_rules(const Variant &p_value, Vector<Rule> &r_out, String &r_error);
	static bool _load_preset(const String &p_name, Vector<Role> &r_out, String &r_error);
	static bool _load_engine_preset(Vector<Role> &r_out);
	static bool _load_game_preset(Vector<Role> &r_out);
	static void _upsert_role(Vector<Role> &r_roles, const Role &p_role);

public:
	void clear();
	Error load_from_file(const String &p_path);
	// G163: switch the live policy to a built-in work-mode preset without
	// touching the project's .agent/team_policy.json. Used by Workbench modes;
	// selecting the project mode reloads the file instead.
	bool apply_builtin_preset(const String &p_name, String &r_error);
	Dictionary describe() const;

	bool is_loaded() const { return loaded; }
	bool is_valid() const { return loaded && valid; }
	const String &get_error() const { return error; }
	const String &get_path() const { return path; }
	const String &get_preset() const { return preset; }
	const String &get_default_role() const { return default_role; }
	const Vector<Role> &get_roles() const { return roles; }

	// Unknown/empty roles are ignored. If no selected role exists, the default
	// role is used. With no policy loaded this returns an empty array and
	// allows() is a no-op.
	Array resolve_roles(const Array &p_roles) const;
	String resolve_role(const String &p_role) const;
	bool has_role(const String &p_role) const;
	String role_label(const String &p_role) const;
	// Role-specific "definition of done" used by child task prompts. Empty when
	// the active policy does not declare one.
	String role_standard(const String &p_role) const;
	bool allows(const Array &p_roles, const String &p_tool) const;
	bool allows(const String &p_role, const String &p_tool) const;
	// Check declared path arguments for a matching tool rule. Returns true when
	// no rule applies. On denial, r_bad_path names the first offending value.
	bool allows_args(const Array &p_roles, const String &p_tool, const Dictionary &p_args, String &r_bad_path) const;
	Dictionary role_summary(const String &p_role) const;
};

} // namespace agent
