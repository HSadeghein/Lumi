#pragma once

#include <cstdint>
#include <vector>

#include "sim/world.hpp"
#include "sim/world_snapshot.hpp"

namespace lumi {

// Most undo steps kept; the oldest is dropped past this.
inline constexpr uint32_t MAX_UNDO_STEPS = 100;

// Undo and redo for Edit mode, by whole-world snapshots. Nothing has to
// report its edits: track() hashes the world every frame (hash_world, which
// skips runtime state) and, once no widget or gizmo is mid-drag, records the
// state before the change as one step. So a gizmo drag, a slider drag, a
// delete or a change made in any panel each undo in one go.
//
// Also counts the steps since the scene was last saved, which is what
// "unsaved changes" means. World changes that are not edits - playing,
// Reset, loading a scene - are taken in with rebase() or reset() instead,
// so they neither become steps nor count as unsaved.
//
// Editor-only, kept in sim/ so it can be unit-tested: recording a step
// copies the world (allocates); tracking an unchanged world does not.
class edit_history {
   public:
    // Forgets every step and starts from `w`, as saved.
    void reset(const world& w);

    // Takes `w` as the state edits start from, without recording a step.
    void rebase(const world& w);

    // Call once per Edit-mode frame. When `idle` (no widget or gizmo held)
    // and `w` differs from the last state, records that state as an undo
    // step and drops the redo steps. Returns whether a step was recorded.
    bool track(const world& w, bool idle);

    // Steps back or forward. Return false, changing nothing, when there is no
    // step to take. Entity ids survive (see restore_world) as far as the
    // registry allows.
    bool undo(world& w);
    bool redo(world& w);

    [[nodiscard]] bool can_undo() const { return !m_undo.empty(); }
    [[nodiscard]] bool can_redo() const { return !m_redo.empty(); }

    // Whether the world differs from the state last passed to mark_saved (or
    // reset) by any edit.
    [[nodiscard]] bool modified() const { return m_steps_since_save != 0; }
    void               mark_saved() { m_steps_since_save = 0; }

   private:
    // Undo steps taken from the saved state: negative after undoing past it,
    // UNREACHABLE once an edit branched off from before it.
    static constexpr int32_t UNREACHABLE = INT32_MAX;

    std::vector<world_snapshot> m_undo;
    std::vector<world_snapshot> m_redo;
    // The state the next step would return to, and its hash.
    world_snapshot m_baseline{};
    uint64_t       m_baseline_hash    = 0;
    int32_t        m_steps_since_save = 0;
};

}  // namespace lumi
