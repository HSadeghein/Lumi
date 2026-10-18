#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <entt/entity/registry.hpp>

#include "render/camera.hpp"
#include "sim/prefab.hpp"
#include "sim/prefab_io.hpp"
#include "sim/world.hpp"

namespace lumi {

// In-game prefab tools: a panel (a tab of the tools window) with a folder
// tree of the prefab files under one root (assets/prefabs), an inspector for
// the selected prefab's components, and buttons to create, save and spawn
// prefabs. The last spawned entity gets a translate gizmo so it can be put in
// place while playing (in Edit mode the scene editor's gizmo does that).
//
// The same tree is also the Prefabs palette window: each prefab can be dragged
// into the scene to place it, and an entity dragged onto it from the
// hierarchy is saved as a new prefab.
//
// Files are read when picked and written on Save; the tree is read when the
// window first opens and on Refresh, never per frame. Like light_editor,
// this calls ImGui directly so app.cpp does not have to.
class prefab_browser {
   public:
    // Browses `root`, which need not exist yet: creating the first prefab or
    // folder makes it.
    explicit prefab_browser(std::filesystem::path root);

    // Validates the placed entity and, while `active` (the tools window is
    // open), draws its gizmo. Call after light_editor::draw (which starts
    // ImGuizmo's frame), with the camera begin_frame placed, and before
    // draw_panel.
    void draw(world& w, const camera& cam, bool active);

    // The panel's widgets, for the caller's tab. The tree is read on the first
    // call, so nothing touches the disk while the tab is never opened.
    void draw_panel(world& w, const camera& cam,
                    const prefab_asset_names& names);

    // The Prefabs palette window, in the left column under the hierarchy.
    // Dropping an entity (ENTITY_PAYLOAD) on a folder, or anywhere on the
    // tree, saves it as a prefab there and links the entity to it.
    void draw_palette(world& w, const prefab_asset_names& names);

    // Rescans the files and reopens the prefab being edited, unless it has
    // unsaved edits: for when something else wrote prefab files.
    void reload(const prefab_asset_names& names);

    // Whether a prefab was double-clicked since the last call, asking to be
    // edited: the app then shows the Prefabs tab, where it is open.
    [[nodiscard]] bool take_edit_request();

    // The entity Spawn created since the last call, or null, so the scene
    // editor can select it.
    [[nodiscard]] entt::entity take_spawned();

    // Drops every entity it remembers: the level was replaced, and the same
    // ids may now name other entities.
    void forget_entities()
    {
        m_placed = m_spawned = m_dropped_entity = entt::null;
    }

   private:
    // One file or folder in the tree, flattened depth first with folders
    // before files, so drawing it is one loop.
    struct entry {
        std::filesystem::path path;
        std::string           label;
        std::string           id;
        uint32_t              depth     = 0;
        bool                  is_folder = false;
    };

    void rescan();
    // Draws the folder tree `height` pixels tall (negative: all but that
    // much of the window); returns the prefab file clicked this frame, if
    // any. A clicked folder becomes m_folder directly. Files are drag
    // sources, folders entity drop targets.
    std::filesystem::path draw_tree(float height);
    // Opens a file clicked in the tree, unless that would lose edits.
    void pick_file(const std::filesystem::path& clicked,
                   const prefab_asset_names&    names);
    void draw_status();
    // Makes the last item a drop target for entities, saved into `folder`.
    void accept_entity_drop(const std::filesystem::path& folder);
    // Saves the entity dropped this frame, if any, as a prefab.
    void take_entity_drop(world& w, const prefab_asset_names& names);
    void save_entity_as_prefab(world& w, entt::entity entity,
                               const std::filesystem::path& folder,
                               const prefab_asset_names&    names);
    void draw_create_controls(world& w, const prefab_asset_names& names);
    void draw_selected(world& w, const camera& cam,
                       const prefab_asset_names& names);
    void open_file(const std::filesystem::path& path,
                   const prefab_asset_names&    names);
    void set_status(std::string message, bool is_error);

    std::filesystem::path m_root;
    std::vector<entry>    m_entries;
    bool                  m_scanned = false;

    // Where New prefab / New folder create things: the picked folder, or the
    // folder of the picked file.
    std::filesystem::path m_folder;

    // The prefab file being edited, and its contents as edited so far.
    std::filesystem::path m_file;
    prefab                m_draft{};
    bool                  m_dirty = false;

    std::string m_status;
    bool        m_status_is_error = false;
    char        m_new_name[64]    = {};

    // The entity Spawn last created: it carries the gizmo until it is
    // deleted or another one is spawned.
    entt::entity m_placed = entt::null;
    // What take_spawned and take_edit_request hand out.
    entt::entity m_spawned      = entt::null;
    bool         m_edit_request = false;

    // An entity dropped on the tree this frame, and the folder it landed on.
    entt::entity          m_dropped_entity = entt::null;
    std::filesystem::path m_dropped_folder;
};

}  // namespace lumi
