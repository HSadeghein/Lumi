#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <entt/entity/registry.hpp>

#include "core/key_repeat.hpp"
#include "editor/entity_inspector.hpp"
#include "editor/scene_command.hpp"
#include "editor/scene_hierarchy.hpp"
#include "render/camera.hpp"
#include "sim/edit_history.hpp"
#include "sim/prefab.hpp"
#include "sim/prefab_io.hpp"
#include "sim/world.hpp"

namespace lumi {

// The level editor. In Edit mode (play_mode not playing, the world frozen):
//   - click an object in the scene (or a light's icon, or an entity's marker)
//     to select it, then drag its gizmo: T moves, R resizes, G toggles grid
//     snapping (Ctrl while dragging inverts it);
//   - drag a prefab from the Prefabs window into the scene to place it
//     against whatever surface is under the mouse;
//   - the Hierarchy window lists every entity, the Inspector edits the
//     selected one;
//   - Del deletes, Ctrl+D duplicates, Ctrl+C / Ctrl+V copy and paste,
//     Ctrl+Z / Ctrl+Y undo and redo (held, they repeat ever faster),
//     Esc deselects, double-click frames;
//   - Ctrl+S saves the level as a scene file (assets/scenes), Ctrl+Shift+S
//     under a new name, Ctrl+N starts an empty one, File > Open loads one.
// F3 shows or hides the editor windows and the menu bar (shown in Edit,
// hidden in Play by default). Undo covers every change made in Edit mode,
// from any panel, through edit_history.
//
// Like the other editors, this file may call ImGui and ImGuizmo directly.
class scene_editor {
   public:
    // Scene files are listed from and saved to `scene_dir`; prefabs the
    // inspector saves go to `prefab_dir`.
    scene_editor(std::filesystem::path scene_dir,
                 std::filesystem::path prefab_dir);

    // Takes the level as built at startup as the saved state. `scene_path`
    // is the file it was loaded from, or empty for a level built in code
    // (the first save then asks for a name).
    void begin(const world& w, std::filesystem::path scene_path);

    // Mirrors play_mode once per frame, before draw: whether it is in Edit
    // mode, and its generation, which changes whenever Play, Stop or Reset
    // changed the world behind the editor's back (taken in, not undoable).
    void set_mode(const world& w, bool editing, uint32_t play_generation);

    // The frame's editor: menu bar, hierarchy and inspector windows,
    // selection outline and gizmo, drag-and-drop placement, shortcuts and
    // dialogs; then records any edit for undo. Call after light_editor::draw
    // (which starts ImGuizmo's frame), passing whether a light icon is under
    // the mouse so a click on it is not also a pick here.
    void draw(world& w, camera& cam, const prefab_asset_names& names,
              bool light_hovered);

    void                       select(entt::entity entity);
    [[nodiscard]] entt::entity selected() const { return m_selected; }

    // Whether the editor windows (and the Prefabs palette, which the app
    // draws) are shown this frame.
    [[nodiscard]] bool windows_visible() const;

    // Escape was pressed: returns true when the editor used it - a dialog,
    // menu or text field had it, or it cleared the selection - so the app
    // must not quit.
    bool consume_escape();

    // The user asked to quit. Returns true when the app may quit now; with
    // unsaved changes it asks first, and take_quit() turns true once the
    // user agrees.
    bool               request_quit();
    [[nodiscard]] bool take_quit();

    // Whether the level was replaced (a scene opened, a new one started)
    // since the last call: the app then clears the GPU particles and
    // play_mode's Reset point, which belong to the old level.
    [[nodiscard]] bool take_level_replaced();

    // Whether prefab files were written since the last call, so the prefab
    // browser rescans.
    [[nodiscard]] bool take_prefabs_changed();

   private:
    enum class gizmo_tool : uint32_t { move, resize };
    // What to do once unsaved changes have been saved or discarded.
    enum class pending_action : uint32_t { none, new_scene, open_scene, quit };

    void draw_menu_bar(world& w, camera& cam, const prefab_asset_names& names,
                       scene_command& command);
    // Handles this frame's keys; returns the command one asked for.
    scene_command read_shortcuts(world& w, const prefab_asset_names& names);
    // Markers, selection outline, gizmo, drop preview and picking.
    void draw_viewport(world& w, const camera& cam, bool light_hovered);
    void draw_dialogs(world& w, const prefab_asset_names& names);
    void run(world& w, camera& cam, scene_command command);

    // Spawns `p` with its box's min corner at `position`, selects it and
    // reports `what` in the status line.
    void place(world& w, const prefab& p, const float3& position,
               const char* what);
    // Where a box of `size` goes when placed under screen point `screen`:
    // against the surface there, or on the play plane. Snapped if on.
    [[nodiscard]] float3 placement(const world& w, const camera& cam,
                                   float screen_x, float screen_y,
                                   const float3& size) const;

    // Scene files. Each that would lose unsaved changes asks first.
    void save(world& w, const prefab_asset_names& names);
    bool save_to(const world& w, const std::filesystem::path& path,
                 const prefab_asset_names& names);
    void open(world& w, const std::filesystem::path& path,
              const prefab_asset_names& names);
    void new_scene(world& w);
    void ask_to_save(pending_action action);
    void finish_pending(world& w, const prefab_asset_names& names);
    void rescan_scene_files();

    void set_status(std::string message, bool is_error = false);

    std::filesystem::path m_scene_dir;
    std::filesystem::path m_prefab_dir;
    // The scene file being edited; empty until the level is first saved.
    std::filesystem::path m_scene_path;

    bool         m_editing         = false;
    uint32_t     m_play_generation = UINT32_MAX;
    entt::entity m_selected        = entt::null;
    gizmo_tool   m_tool            = gizmo_tool::move;
    bool         m_snap            = false;
    float        m_snap_step       = 8.0f;
    // Held Ctrl+Z / Ctrl+Y step through the history, slowly and then fast.
    key_repeat m_undo_repeat{};
    key_repeat m_redo_repeat{};

    // Ctrl+C keeps the entity as a prefab, so it pastes even once deleted.
    prefab m_clipboard{};
    float3 m_clipboard_position{};
    bool   m_has_clipboard = false;

    edit_history     m_history;
    scene_hierarchy  m_hierarchy;
    entity_inspector m_inspector;

    bool m_show_in_edit = true;
    bool m_show_in_play = false;
    bool m_show_help    = false;

    // Dialogs: opened by a flag on the next draw, since ImGui opens a popup
    // from the ID stack it is drawn in.
    bool                               m_open_save_as = false;
    bool                               m_open_unsaved = false;
    pending_action                     m_pending      = pending_action::none;
    std::filesystem::path              m_pending_path;
    char                               m_save_as_name[64] = {};
    std::vector<std::filesystem::path> m_scene_files;

    // Read by the app through the take_* calls.
    bool m_quit            = false;
    bool m_level_replaced  = false;
    bool m_prefabs_changed = false;
    // Whether ImGui owned the keyboard when the frame began, for Escape.
    bool m_ui_owns_escape = false;

    // A prefab dropped on the hierarchy this frame, by library name.
    std::string m_dropped_prefab;

    std::string m_status;
    double      m_status_time     = 0.0;
    bool        m_status_is_error = false;
};

}  // namespace lumi
