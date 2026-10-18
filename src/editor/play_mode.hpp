#pragma once

#include <cstdint>

#include "render/camera.hpp"
#include "sim/world.hpp"
#include "sim/world_snapshot.hpp"

namespace lumi {

// Unity-style Edit / Play, plus Reset. In Edit the simulation is frozen, the
// free camera is on and objects and lights can be picked and moved; the player
// receives no input. Play (F5) switches to the game camera and runs the
// simulation with the player reading input. Stop (F5 again) only pauses: the
// world stays as play left it, and the next Play carries on from there.
//
// Reset (Shift+F5) puts the world back to the start of the run: how it was at
// the first Play after the level loaded or after the last Reset. Edits made
// before that first Play are part of the start; edits made while paused
// mid-run are undone by Reset.
//
// Pause (Space) freezes in-game time while staying in Play: the game camera,
// the HUD and the free camera keep working, but the simulation, GPU particles
// and smoke stand still until Space is pressed again. Stop and Play clear it.
//
// Like the other editors, this file may call ImGui directly.
class play_mode {
   public:
    // `start_playing` skips Edit: unattended runs (--frames, --replay) need
    // the game running from the first frame.
    explicit play_mode(bool start_playing) : m_playing(start_playing) {}

    // Puts the camera in the starting mode's state and, when starting in Play,
    // records the start point. Call once, before the first frame.
    void begin(world& w, camera& cam);

    // Draws the Play/Stop/Reset toolbar at the top of the screen and handles
    // F5 and Shift+F5. Call once per frame between renderer::begin_frame and
    // renderer::draw, with the camera begin_frame placed. Safe with the tools
    // window hidden.
    void draw_toolbar(world& w, camera& cam);

    // Pauses or resumes in-game time; ignored outside Play, where the world
    // is frozen already. Call before draw_toolbar so it shows this frame.
    void toggle_pause();

    // Whether the game is running; the app steps the simulation only then.
    [[nodiscard]] bool playing() const { return m_playing; }

    // Whether in-game time advances: playing and not paused. The app steps
    // the simulation only then.
    [[nodiscard]] bool running() const { return m_playing && !m_paused; }

    // Edit mode proper: frozen world, free camera, picking and gizmos.
    [[nodiscard]] bool editing() const { return !m_playing; }

    // Counts Play, Stop and Reset: changes whenever this changed the world
    // or the mode, so the scene editor knows such changes are not edits.
    [[nodiscard]] uint32_t generation() const { return m_generation; }

    // Forgets the Reset point: the level was replaced (a scene was opened),
    // so the start of the old run no longer applies.
    void forget_start() { m_has_start = false; }

   private:
    void play(world& w, camera& cam);
    void stop(camera& cam);
    void reset(world& w);

    bool m_playing;
    // Paused mid-play (Space). Only meaningful while m_playing.
    bool m_paused = false;
    // Whether m_snapshot holds the start of the current run, i.e. Reset has
    // somewhere to go back to.
    bool m_has_start = false;
    // The world at the start of the run; its arrays are reused across runs.
    world_snapshot m_snapshot{};
    uint32_t       m_generation = 0;
};

}  // namespace lumi
