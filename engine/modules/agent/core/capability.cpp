#include "core/capability.h"

#include "core/variant/variant.h"

namespace agent {

const char *CapabilitySet::name(Capability p_cap) {
	switch (p_cap) {
		case Capability::WORKSPACE_READ:
			return "workspace.read";
		case Capability::WORKSPACE_WRITE:
			return "workspace.write";
		case Capability::SCENE_READ:
			return "scene.read";
		case Capability::SCENE_WRITE:
			return "scene.write";
		case Capability::RESOURCE_READ:
			return "resource.read";
		case Capability::RESOURCE_WRITE:
			return "resource.write";
		case Capability::EDITOR_READ:
			return "editor.read";
		case Capability::EDITOR_CONTROL:
			return "editor.control";
		case Capability::RUNTIME_READ:
			return "runtime.read";
		case Capability::RUNTIME_CONTROL:
			return "runtime.control";
		case Capability::GIT_WRITE:
			return "git.write";
		case Capability::TASK_WRITE:
			return "task.write";
	}
	return "unknown";
}

bool CapabilitySet::has_name(const String &p_name) const {
	if (p_name == "workspace.read") return has(Capability::WORKSPACE_READ);
	if (p_name == "workspace.write") return has(Capability::WORKSPACE_WRITE);
	if (p_name == "scene.read") return has(Capability::SCENE_READ);
	if (p_name == "scene.write") return has(Capability::SCENE_WRITE);
	if (p_name == "resource.read") return has(Capability::RESOURCE_READ);
	if (p_name == "resource.write") return has(Capability::RESOURCE_WRITE);
	if (p_name == "editor.read") return has(Capability::EDITOR_READ);
	if (p_name == "editor.control") return has(Capability::EDITOR_CONTROL);
	if (p_name == "runtime.read") return has(Capability::RUNTIME_READ);
	if (p_name == "runtime.control") return has(Capability::RUNTIME_CONTROL);
	if (p_name == "git.write") return has(Capability::GIT_WRITE);
	if (p_name == "task.write") return has(Capability::TASK_WRITE);
	return false;
}

void CapabilitySet::grant_name(const String &p_name) {
	if (p_name == "workspace.read") grant(Capability::WORKSPACE_READ);
	else if (p_name == "workspace.write") grant(Capability::WORKSPACE_WRITE);
	else if (p_name == "scene.read") grant(Capability::SCENE_READ);
	else if (p_name == "scene.write") grant(Capability::SCENE_WRITE);
	else if (p_name == "resource.read") grant(Capability::RESOURCE_READ);
	else if (p_name == "resource.write") grant(Capability::RESOURCE_WRITE);
	else if (p_name == "editor.read") grant(Capability::EDITOR_READ);
	else if (p_name == "editor.control") grant(Capability::EDITOR_CONTROL);
	else if (p_name == "runtime.read") grant(Capability::RUNTIME_READ);
	else if (p_name == "runtime.control") grant(Capability::RUNTIME_CONTROL);
	else if (p_name == "git.write") grant(Capability::GIT_WRITE);
	else if (p_name == "task.write") grant(Capability::TASK_WRITE);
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
	for (uint32_t i = 0; i < 12; i++) {
		const Capability cap = Capability(1u << i);
		if (has(cap)) {
			out.push_back(Variant(String(name(cap))));
		}
	}
	return out;
}

bool CapabilitySet::valid_name(const String &p_name) {
	return has_name_static(p_name);
}

bool CapabilitySet::has_name_static(const String &p_name) {
	return p_name == "workspace.read" || p_name == "workspace.write" ||
			p_name == "scene.read" || p_name == "scene.write" ||
			p_name == "resource.read" || p_name == "resource.write" ||
			p_name == "editor.read" || p_name == "editor.control" ||
			p_name == "runtime.read" || p_name == "runtime.control" ||
			p_name == "git.write" || p_name == "task.write";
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
	return s;
}

CapabilitySet CapabilitySet::write() {
	CapabilitySet s = read_only();
	s.grant(Capability::WORKSPACE_WRITE);
	s.grant(Capability::SCENE_WRITE);
	s.grant(Capability::RESOURCE_WRITE);
	s.grant(Capability::EDITOR_CONTROL);
	return s;
}

CapabilitySet CapabilitySet::danger() {
	CapabilitySet s = write();
	s.grant(Capability::RUNTIME_CONTROL);
	s.grant(Capability::GIT_WRITE);
	return s;
}

CapabilitySet CapabilitySet::full() {
	CapabilitySet s = danger();
	s.bits = (1u << 12) - 1u;
	return s;
}

} // namespace agent
