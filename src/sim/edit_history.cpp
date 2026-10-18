#include "sim/edit_history.hpp"

#include <utility>

namespace lumi {

void edit_history::reset(const world& w)
{
    m_undo.clear();
    m_redo.clear();
    m_steps_since_save = 0;
    rebase(w);
}

void edit_history::rebase(const world& w)
{
    capture_world(w, m_baseline);
    m_baseline_hash = hash_world(w);
}

bool edit_history::track(const world& w, bool idle)
{
    if (!idle)
        return false;
    const uint64_t hash = hash_world(w);
    if (hash == m_baseline_hash)
        return false;

    if (m_undo.size() >= MAX_UNDO_STEPS)
        m_undo.erase(m_undo.begin());
    m_undo.push_back(std::move(m_baseline));
    m_redo.clear();
    m_baseline = {};
    capture_world(w, m_baseline);
    m_baseline_hash = hash;

    // Past an undo of the saved state, the save is now on a dropped branch.
    if (m_steps_since_save < 0 || m_steps_since_save == UNREACHABLE)
        m_steps_since_save = UNREACHABLE;
    else
        ++m_steps_since_save;
    return true;
}

bool edit_history::undo(world& w)
{
    // Anything changed since the last step is a step of its own first.
    track(w, true);
    if (m_undo.empty())
        return false;
    m_redo.push_back(std::move(m_baseline));
    m_baseline = std::move(m_undo.back());
    m_undo.pop_back();
    restore_world(w, m_baseline);
    m_baseline_hash = hash_world(w);
    if (m_steps_since_save != UNREACHABLE)
        --m_steps_since_save;
    return true;
}

bool edit_history::redo(world& w)
{
    track(w, true);
    if (m_redo.empty())
        return false;
    m_undo.push_back(std::move(m_baseline));
    m_baseline = std::move(m_redo.back());
    m_redo.pop_back();
    restore_world(w, m_baseline);
    m_baseline_hash = hash_world(w);
    if (m_steps_since_save != UNREACHABLE)
        ++m_steps_since_save;
    return true;
}

}  // namespace lumi
