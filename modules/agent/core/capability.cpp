#include "core/capability.h"

#include "core/variant/variant.h"

namespace agent {

namespace {

struct CapabilityInfo {
	Capability cap;
	const char *name;
};

const CapabilityInfo CAPABILITIES[] = {
	{ Capability::WORKSPACE_READ, "workspace.read" },
	{ Capability::WORKSPACE_WRITE, "workspace.write" },
	{ Capability::SCENE_READ, "scene.read" },
	{ Capability::SCENE_WRITE, "scene.write" },
	{ Capability::RESOURCE_READ, "resource.read" },
	{ Capability::RESOURCE_WRITE, "resource.write" },
	{ Capability::EDITOR_READ, "editor.read" },
	{ Capability::EDITOR_CONTROL, "editor.control" },
	{ Capability::RUNTIME_READ, "runtime.read" },
	{ Capability::RUNTIME_CONTROL, "runtime.control" },
	{ Capability::GIT_WRITE, "git.write" },
	{ Capability::TASK_WRITE, "task.write" },
	{ Capability::MCP_READ, "mcp.read" },
	{ Capability::MCP_WRITE, "mcp.write" },
	{ Capability::NET_READ, "net.read" },
	{ Capability::EXEC_RUN, "exec.run" },
	{ Capability::GOAL_WRITE, "goal.write" },
};

const CapabilityInfo *_find_capability(const String &p_name) {
	for (const CapabilityInfo &info : CAPABILITIES) {
		if (p_name == info.name) {
			return &info;
		}
	}
	return nullptr;
}

} // namespace

const char *CapabilitySet::name(Capability p_cap) {
	for (const CapabilityInfo &info : CAPABILITIES) {
		if (info.cap == p_cap) {
			return info.name;
		}
	}
	return "unknown";
}

bool CapabilitySet::has_name(const String &p_name) const {
	const CapabilityInfo *info = _find_capability(p_name);
	return info != nullptr && has(info->cap);
}

bool CapabilitySet::has_all(const Vector<String> &p_names) const {
	for (int i = 0; i < p_names.size(); i++) {
		if (!has_name(p_names[i])) {
			return false;
		}
	}
	return true;
}

CapabilitySet CapabilitySet::intersect(const CapabilitySet &p_other) const {
	CapabilitySet out;
	out.bits = bits & p_other.bits;
	return out;
}

Array CapabilitySet::names() const {
	Array out;
	for (const CapabilityInfo &info : CAPABILITIES) {
		if (has(info.cap)) {
			out.push_back(Variant(String(info.name)));
		}
	}
	return out;
}

bool CapabilitySet::valid_name(const String &p_name) {
	return has_name_static(p_name);
}

bool CapabilitySet::has_name_static(const String &p_name) {
	return _find_capability(p_name) != nullptr;
}

int CapabilitySet::tier_rank(const String &p_tier) {
	if (p_tier == "read-only" || p_tier == "T1") {
		return 1;
	}
	if (p_tier == "write" || p_tier == "T2") {
		return 2;
	}
	if (p_tier == "danger" || p_tier == "T3") {
		return 3;
	}
	if (p_tier == "full") {
		return 4;
	}
	return 0;
}

int CapabilitySet::effective_tier_rank(const String &p_requested, const String &p_host) {
	const int requested = tier_rank(p_requested);
	const int host = tier_rank(p_host);
	return requested < host ? requested : host;
}

CapabilitySet CapabilitySet::from_tier(const String &p_tier) {
	if (p_tier == "read-only") {
		return read_only();
	}
	if (p_tier == "write") {
		return write();
	}
	if (p_tier == "danger") {
		return danger();
	}
	if (p_tier == "full") {
		return full();
	}
	return CapabilitySet();
}

CapabilitySet CapabilitySet::read_only() {
	CapabilitySet s;
	s.grant(Capability::WORKSPACE_READ);
	s.grant(Capability::SCENE_READ);
	s.grant(Capability::RESOURCE_READ);
	s.grant(Capability::EDITOR_READ);
	s.grant(Capability::RUNTIME_READ);
	s.grant(Capability::TASK_WRITE);
	s.grant(Capability::MCP_READ);
	return s;
}

CapabilitySet CapabilitySet::write() {
	CapabilitySet s = read_only();
	s.grant(Capability::WORKSPACE_WRITE);
	// Network egress is granted from the write tier up: a strict read-only run
	// must never be able to send project content out.
	s.grant(Capability::NET_READ);
	// The goal tools only write journal rows, but a goal is the operator handing
	// the loop a spending budget, so it still needs a write-tier session.
	s.grant(Capability::GOAL_WRITE);
	s.grant(Capability::SCENE_WRITE);
	s.grant(Capability::RESOURCE_WRITE);
	s.grant(Capability::EDITOR_CONTROL);
	s.grant(Capability::MCP_WRITE);
	return s;
}

CapabilitySet CapabilitySet::danger() {
	CapabilitySet s = write();
	s.grant(Capability::RUNTIME_CONTROL);
	s.grant(Capability::GIT_WRITE);
	// A shell can do anything the user can, so it is a danger-tier capability,
	// never something a write session could reach by accident.
	s.grant(Capability::EXEC_RUN);
	return s;
}

CapabilitySet CapabilitySet::full() {
	CapabilitySet s = danger();
	s.bits = (1u << 17) - 1u;
	return s;
}

} // namespace agent
