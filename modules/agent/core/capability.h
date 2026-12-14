#pragma once

#include "core/string/string_name.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"

#include <cstdint>

namespace agent {

enum class Capability : uint32_t {
	WORKSPACE_READ = 1u << 0,
	WORKSPACE_WRITE = 1u << 1,
	SCENE_READ = 1u << 2,
	SCENE_WRITE = 1u << 3,
	RESOURCE_READ = 1u << 4,
	RESOURCE_WRITE = 1u << 5,
	EDITOR_READ = 1u << 6,
	EDITOR_CONTROL = 1u << 7,
	RUNTIME_READ = 1u << 8,
	RUNTIME_CONTROL = 1u << 9,
	GIT_WRITE = 1u << 10,
	TASK_WRITE = 1u << 11,
	MCP_READ = 1u << 12,
	MCP_WRITE = 1u << 13,
	NET_READ = 1u << 14,
	EXEC_RUN = 1u << 15,
	GOAL_WRITE = 1u << 16,
};

struct CapabilitySet {
	uint32_t bits = 0;

	bool has(Capability p_cap) const { return (bits & uint32_t(p_cap)) != 0; }
	bool has_name(const String &p_name) const;
	bool has_all(const Vector<String> &p_names) const;
	void grant(Capability p_cap) { bits |= uint32_t(p_cap); }
	CapabilitySet intersect(const CapabilitySet &p_other) const;
	Array names() const;
	bool is_empty() const { return bits == 0; }

	static bool valid_name(const String &p_name);
	static bool has_name_static(const String &p_name);
	static int tier_rank(const String &p_tier);
	static int effective_tier_rank(const String &p_requested, const String &p_host);
	static CapabilitySet from_tier(const String &p_tier);
	static CapabilitySet read_only();
	static CapabilitySet write();
	static CapabilitySet danger();
	static CapabilitySet full();
	static const char *name(Capability p_cap);
};

} // namespace agent
