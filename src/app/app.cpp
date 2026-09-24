#include "app/app.hpp"

#include <algorithm>
#include <cmath>
#include <string>

#include "render/imgui_overlay.hpp"
#include "render/renderer.hpp"
#include "sim/extract_render_list.hpp"
#include "sim/schedule.hpp"

namespace {

// The simulation always advances in steps of this size, never in whatever time
// the last frame happened to take. Gameplay then behaves identically on every
// machine: integration error scales with the step, so a variable step makes
// jump height, acceleration and fall speed depend on the display rate.
constexpr float FIXED_DELTA_SECONDS = 1.0f / 60.0f;

// Upper bound on the real time one frame may contribute. A breakpoint, a window
// drag or a display sleep can stall the process for seconds; without this the
// next frame would try to simulate all of it and objects would jump far enough
// to pass straight through geometry.
constexpr float MAX_FRAME_SECONDS = 0.25f;

// Cap on simulation steps per frame. If the machine cannot keep up, the
// simulation is allowed to fall behind real time rather than queueing ever more
// work into each frame, which would make the next frame slower still.
constexpr int MAX_STEPS_PER_FRAME = 5;

// How much the scene may draw in one frame. The renderer's per-frame buffers
// are sized from this, so it is the one place to raise when a busier level
// starts logging dropped draws.
constexpr lumi::frame_config FRAME_CONFIG{};

// The starting level, expressed as spawn calls rather than as a struct the
// renderer knows how to read. All of it is simulation data; the renderer only
// finds out about it through extract_render_list.
constexpr lumi::world_bounds LEVEL_BOUNDS{0.0f, 2400.0f};
constexpr lumi::float3       FLOOR_POSITION{0.0f, -80.0f, -100.0f};
constexpr lumi::float3       FLOOR_SIZE{2400.0f, 80.0f, 200.0f};
constexpr lumi::float4       FLOOR_COLOR{0.31373f, 0.31373f, 0.31373f, 1.0f};
constexpr lumi::float3       PLAYER_POSITION{120.0f, 336.0f, -12.0f};
// Sized to the hero sprite's body rather than its whole 64x64 frame: the
// frame has empty margins, and collision should follow the character.
constexpr lumi::float3       PLAYER_SIZE{32.0f, 56.0f, 48.0f};
constexpr lumi::float4       PLAYER_COLOR{0.86275f, 0.31373f, 0.31373f, 1.0f};

// The hero sheet made by scripts/gen_hero_sprite.py: 32x32 frames, one
// animation per row, facing right. Its hero.json records the same layout; the
// clips are spelled out here rather than parsed from it, since this is the
// only sheet the game has. Walk (row 1) and attack (row 4) are on the sheet
// but nothing plays them yet.
constexpr const char* HERO_TEXTURE_NAME  = "hero";
constexpr const char* HERO_TEXTURE_PATH  = "art/sprites/hero.png";
constexpr float       HERO_FRAME_PIXELS  = 32.0f;
// World units per sheet pixel. The fixed camera maps one world unit to one
// screen pixel, so this is an exact 2x and the art stays pixel-crisp.
constexpr float HERO_PIXEL_SCALE = 2.0f;

constexpr lumi::player_animation_set HERO_ANIMATIONS{
    .idle = {.row = 0, .first_column = 0, .frame_count = 4, .fps = 6.0f},
    .run  = {.row = 2, .first_column = 0, .frame_count = 8, .fps = 14.0f},
    // Jump row: 0 crouch, 1 rise, 2 tuck, 3 fall. The crouch has no
    // wind-up to play in, since a jump leaves the ground on the press.
    .rise = {.row = 3, .first_column = 1, .frame_count = 1},
    .apex = {.row = 3, .first_column = 2, .frame_count = 1},
    .fall = {.row = 3, .first_column = 3, .frame_count = 1},
};

// Scenery palette. Deliberately dark and desaturated so it reads as background,
// and far enough from the floor's grey that panning is unmistakable.
constexpr lumi::float4 BACKDROP_COLOR_DARK{0.13725f, 0.15294f, 0.21961f, 1.0f};
constexpr lumi::float4 BACKDROP_COLOR_LIGHT{0.20392f, 0.23529f, 0.31373f, 1.0f};
constexpr lumi::float4 PLATFORM_COLOR{0.44314f, 0.40784f, 0.35294f, 1.0f};

// A static piece of scenery. `position` is the box's min corner, matching
// transform/spawn_box, and `size` its full extent.
struct scenery_box {
    lumi::float3 position;
    lumi::float3 size;
    lumi::float4 color;
};

// Why the level has scenery at all: the camera tracks the player 1:1 once they
// clear the level's left edge, and the floor is one flat, untextured slab.
// With no landmarks the viewport renders pixel-identical frames while it pans,
// so the player looks stuck even though their position keeps increasing. These
// are the landmarks that make the camera's motion legible.
//
// Backdrop: buildings well behind the play plane (z = -300, beyond the floor's
// -100..100). Non-solid, so the collision system never sees them.
//
// Note the projection is orthographic, so depth does NOT change how fast
// something slides across the screen - there is no true parallax here, and a
// building at z = -300 tracks the player at exactly the same rate as a platform
// at z = -12. What sells the depth is vertical: the camera's 25 degree tilt maps
// a more distant object to a higher screen position, so this row reads as a
// skyline sitting above the floor's horizon.
//
// The bases are sunk to y = -140 rather than rested on y = 0. Measured against
// the real projection, a base at y = 0 lands ~55 px ABOVE the floor's back
// horizon and the buildings look like they are floating in the sky; at -140 the
// base falls below that horizon and the floor occludes it, so the landscape
// reads as rooted. Heights are held to ~300 so the tops stay on screen (the
// tallest reaches roughly a third of the way down from the top edge).
constexpr scenery_box BACKDROP_BOXES[] = {
    {{110.0f, -140.0f, -300.0f}, {150.0f, 170.0f, 60.0f}, BACKDROP_COLOR_DARK},
    {{320.0f, -140.0f, -300.0f}, {120.0f, 260.0f, 60.0f}, BACKDROP_COLOR_LIGHT},
    {{500.0f, -140.0f, -300.0f}, {170.0f, 130.0f, 60.0f}, BACKDROP_COLOR_DARK},
    {{730.0f, -140.0f, -300.0f}, {140.0f, 215.0f, 60.0f}, BACKDROP_COLOR_LIGHT},
    {{950.0f, -140.0f, -300.0f}, {130.0f, 300.0f, 60.0f}, BACKDROP_COLOR_DARK},
    {{1180.0f, -140.0f, -300.0f},
     {180.0f, 150.0f, 60.0f},
     BACKDROP_COLOR_LIGHT},
    {{1420.0f, -140.0f, -300.0f}, {150.0f, 240.0f, 60.0f}, BACKDROP_COLOR_DARK},
    {{1640.0f, -140.0f, -300.0f},
     {130.0f, 185.0f, 60.0f},
     BACKDROP_COLOR_LIGHT},
    {{1860.0f, -140.0f, -300.0f}, {160.0f, 275.0f, 60.0f}, BACKDROP_COLOR_DARK},
    {{2100.0f, -140.0f, -300.0f},
     {170.0f, 160.0f, 60.0f},
     BACKDROP_COLOR_LIGHT},
    {{2320.0f, -140.0f, -300.0f}, {140.0f, 230.0f, 60.0f}, BACKDROP_COLOR_DARK},
};

// Foreground: solid ledges on the play plane, which the player can stand on and
// has to climb over. Every top is kept under the jump apex
// (jump_speed^2 / 2*gravity = 520^2 / 2800 = ~97 units) so none of them can
// corner the player - a solid box taller than a jump would be an impassable
// wall, since collision resolves x and there is no way around it.
constexpr scenery_box PLATFORM_BOXES[] = {
    {{300.0f, 0.0f, -12.0f}, {110.0f, 48.0f, 48.0f}, PLATFORM_COLOR},
    {{520.0f, 0.0f, -12.0f}, {110.0f, 72.0f, 48.0f}, PLATFORM_COLOR},
    {{880.0f, 0.0f, -12.0f}, {140.0f, 56.0f, 48.0f}, PLATFORM_COLOR},
    {{1250.0f, 0.0f, -12.0f}, {120.0f, 64.0f, 48.0f}, PLATFORM_COLOR},
    {{1600.0f, 0.0f, -12.0f}, {140.0f, 48.0f, 48.0f}, PLATFORM_COLOR},
    {{1950.0f, 0.0f, -12.0f}, {160.0f, 72.0f, 48.0f}, PLATFORM_COLOR},
};

// Real seconds since the previous frame, and the new timestamp to compare
// against next time. Reading the clock once per frame and passing the elapsed
// time down keeps simulation and rendering agreed on how much time passed.
[[nodiscard]] float get_frame_delta_seconds(Uint64& previous_ticks)
{
    const Uint64 now     = lumi::sdl_backend::get_ticks();
    const Uint64 elapsed = now - previous_ticks;
    previous_ticks       = now;
    return static_cast<float>(elapsed) / 1000.0f;
}

}  // namespace

bool app_init(app_state& app)
{
    lumi::backend::backend_context context;
    context.window_title  = "SDL3 Platformer";
    context.window_width  = static_cast<uint32_t>(app.window_width);
    context.window_height = static_cast<uint32_t>(app.window_height);

    if (!app.backend.init(context))
        return false;

    if (!lumi::imgui_overlay_init(app.backend)) {
        SDL_Log("imgui_overlay_init failed");
        return false;
    }

    if (!lumi::renderer_init(app.backend, app.render_state, FRAME_CONFIG)) {
        SDL_Log("renderer_init failed");
        return false;
    }

    // Resolved against the executable's directory rather than the working
    // directory, since CMake stages art/ next to the binary and the game may
    // be launched from anywhere.
    const std::string hero_path =
        lumi::sdl_backend::get_base_path() + HERO_TEXTURE_PATH;
    const lumi::texture_handle hero_texture =
        app.assets.load_texture(HERO_TEXTURE_NAME, hero_path);
    if (hero_texture == lumi::INVALID_HANDLE) {
        SDL_Log("Could not load hero sprite '%s'; falling back to a box",
                hero_path.c_str());
    }

    // Sum of every static mesh's vertex/index counts. The level loads none
    // today - boxes use render_resources' built-in cube - but a mesh added
    // here must be counted, or it will not fit the arena.
    const uint32_t vertex_capacity = 0;
    const uint32_t index_capacity  = 0;

    // render_resources acquires the GPU device here; destructor releases all handles.
    app.resources = std::make_unique<lumi::render_resources>(
        app.backend, vertex_capacity, index_capacity);

    // The level itself: entities instead of the fields the renderer used to
    // read directly. The floor is a solid box; the scenery around it is what
    // makes camera movement visible; the player is a box that the
    // control/gravity/integrate/collision systems pick up by its components.
    app.world.bounds = LEVEL_BOUNDS;
    lumi::spawn_box(app.world, FLOOR_POSITION, FLOOR_SIZE, FLOOR_COLOR);

    for (const scenery_box& box : BACKDROP_BOXES)
        lumi::spawn_box(app.world, box.position, box.size, box.color,
                        /*solid=*/false);

    for (const scenery_box& box : PLATFORM_BOXES)
        lumi::spawn_box(app.world, box.position, box.size, box.color);

    const entt::entity player = lumi::spawn_player(app.world, PLAYER_POSITION,
                                                   PLAYER_SIZE, PLAYER_COLOR);
    if (const lumi::texture_data* sheet = app.assets.get_texture(hero_texture)) {
        lumi::sprite hero{};
        hero.texture       = hero_texture;
        hero.frame_uv_size = {HERO_FRAME_PIXELS / static_cast<float>(sheet->width()),
                              HERO_FRAME_PIXELS / static_cast<float>(sheet->height())};
        hero.size = {HERO_FRAME_PIXELS * HERO_PIXEL_SCALE,
                     HERO_FRAME_PIXELS * HERO_PIXEL_SCALE};
        lumi::set_sprite(app.world, player, hero);
        lumi::set_player_animations(app.world, player, HERO_ANIMATIONS);
    }

    SDL_Log("Using GPU driver: %s", app.backend.get_device_driver());
    return true;
}

void app_run(app_state& app)
{
    Uint64 previous_ticks = lumi::sdl_backend::get_ticks();

    // Real time observed but not yet simulated. Whatever is left over after the
    // step loop says how far the current frame falls between two steps.
    float accumulator = 0.0f;

    while (app.running) {
        const float frame_delta_seconds = std::min(
            get_frame_delta_seconds(previous_ticks), MAX_FRAME_SECONDS);
        accumulator += frame_delta_seconds;

        lumi::input_begin_frame(app.input);

        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            lumi::imgui_overlay_process_event(event);
            lumi::input_handle_event(app.input, event);
        }

        lumi::input_update_keyboard_state(app.input);

        if (app.input.quit_requested || app.input.escape_pressed)
            app.running = false;

        // Between the event pump and the draw, so no command buffer is being
        // recorded when a pipeline is swapped.
        if (app.input.reload_shaders_pressed)
            lumi::renderer_reload_shaders(app.backend, app.render_state);

        // Toggled here, before the step loop, so the same frame that enters
        // free-fly mode also stops feeding WASD/space to the player - those
        // keys fly the camera instead once free_mode is on.
        if (app.input.free_camera_toggled) {
            app.render_state.camera.free_mode =
                !app.render_state.camera.free_mode;
            app.backend.set_relative_mouse_mode(
                app.render_state.camera.free_mode);
        }

        // A copy rather than editing app.input directly: the free camera still
        // needs move_left/move_right (it doubles them as strafe) and the real
        // jump_pressed edge must still be consumed below so a press made while
        // flying doesn't carry over into normal mode later.
        lumi::input_state sim_input = app.input;
        if (app.render_state.camera.free_mode) {
            sim_input.move_left    = false;
            sim_input.move_right   = false;
            sim_input.jump_pressed = false;
        }

        int steps = 0;
        while (accumulator >= FIXED_DELTA_SECONDS &&
               steps < MAX_STEPS_PER_FRAME) {
            lumi::simulate(app.world, sim_input, FIXED_DELTA_SECONDS);
            // Consumed here rather than per frame so a press is seen by exactly
            // one step: the first one to run after it arrived.
            lumi::input_end_simulation_step(app.input);
            accumulator -= FIXED_DELTA_SECONDS;
            ++steps;
        }

        // Reached only when the step cap was hit. Discard the backlog that could
        // not be simulated, so the accumulator cannot grow without bound and
        // alpha below stays within [0, 1).
        if (accumulator >= FIXED_DELTA_SECONDS)
            accumulator = std::fmod(accumulator, FIXED_DELTA_SECONDS);

        // The frame's draw data, built from the world rather than by the
        // renderer: it owns no game logic, so anything that can fill a
        // render_list can be drawn by it. `alpha` interpolates between the last
        // two simulation steps, making motion smooth when the display rate is
        // not a multiple of the fixed step.
        const float alpha = accumulator / FIXED_DELTA_SECONDS;
        lumi::extract_render_list(app.world.registry, app.world.bounds, alpha,
                                  app.render_list);

        lumi::renderer_draw_game(app.backend, app.render_state, *app.resources,
                                 app.assets, app.render_list, app.input,
                                 frame_delta_seconds);
    }
}

void app_shutdown(app_state& app)
{
    // Destroy all GPU texture/shader handles before the device is destroyed.
    app.resources.reset();

    lumi::renderer_shutdown(app.backend, app.render_state);
    lumi::imgui_overlay_shutdown();

    app.backend.shutdown();
}
