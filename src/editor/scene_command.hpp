#pragma once

#include <cstdint>

namespace lumi {

// What the user asked the scene editor to do, from a menu, a key, the
// hierarchy's context menu or the inspector's buttons: one value names it
// wherever it was asked, and scene_editor::run does it. Commands on an entity
// apply to the selection.
//
// A new value touches this file and its case in scene_editor::run
// (scene_editor.cpp), plus wherever it is offered: the menu bar and key
// bindings (scene_editor.cpp), the context menu (scene_hierarchy.cpp).
enum class scene_command : uint32_t {
    none,
    frame,
    duplicate,
    copy,
    paste,
    remove,
    deselect,
    undo,
    redo,
};

}  // namespace lumi
