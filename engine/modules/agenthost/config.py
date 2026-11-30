# agenthost 的 SCons 入口。
#
# 上游 modules/SCsub 会遍历 modules/*/config.py，只有 can_build() 返回 True 的
# 模块才会把该目录下的源码加进编译。这里无条件返回 True：
# 宿主模块只用引擎自带的 core/ 与 OS API，不依赖任何可选第三方库，
# 因此每个平台都能编；平台差异（socket、线程）落在 OS 实现里，不在本模块里分支。


def can_build(env, platform):
	return True


def configure(env):
	# 没有额外的头文件目录、宏或链接库要加。
	pass