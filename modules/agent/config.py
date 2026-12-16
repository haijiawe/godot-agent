# agent module SCons entry.
#
# The module uses only engine APIs (core/, scene/, editor/ when TOOLS_ENABLED).
# No third-party dependency and no platform-specific source outside this module.
#
# Editor-only surfaces (dock, scene/resource mutation, provider profiles) stay
# behind TOOLS_ENABLED. Export templates still build the runtime bridge and the
# runtime tool set so an exported game can expose a localhost Agent bridge
# (g81_export_agent); editor-only tools report unsupported there.

def can_build(env, platform):
	return True


def configure(env):
	pass
