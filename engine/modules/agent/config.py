# agent module SCons entry.
#
# The module uses only engine APIs (core/, scene/, editor/ when TOOLS_ENABLED).
# No third-party dependency and no platform-specific source outside this module.

def can_build(env, platform):
	return True


def configure(env):
	pass
