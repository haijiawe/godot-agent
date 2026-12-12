# agent module SCons entry.
#
# The module uses only engine APIs (core/, scene/, editor/ when TOOLS_ENABLED).
# No third-party dependency and no platform-specific source outside this module.
#
# It is an editor feature: the agent dock, the tool registry and the team policy
# all live behind TOOLS_ENABLED and use editor translation macros. Export
# templates therefore skip the module, which is also what a shipped game wants.

def can_build(env, platform):
	return env.editor_build


def configure(env):
	pass
