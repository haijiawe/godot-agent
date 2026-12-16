#include "core/editor_scene_util.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#endif

namespace agent {

Node *edited_scene_root() {
#ifdef TOOLS_ENABLED
	EditorInterface *editor = EditorInterface::get_singleton();
	return editor != nullptr ? editor->get_edited_scene_root() : nullptr;
#else
	return nullptr;
#endif
}

} // namespace agent