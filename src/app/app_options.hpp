#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "core/tonemap_operator.hpp"
#include "render/vulkan_backend.hpp"

// How this run was asked to behave, from the command line. The defaults are a
// normal interactive session; every flag exists so a script (or an AI agent)
// can run the game unattended and check what it did. See CLAUDE.md.
struct app_options {
    // Stop after this many rendered frames; 0 runs until the window closes.
    uint32_t frame_limit = 0;
    // Advance exactly one fixed simulation step per frame, regardless of real
    // time, so two runs with the same input produce the same frames.
    bool fixed_frame = false;
    // Create the window hidden.
    bool hidden = false;
    // Start in Edit mode (frozen world, free camera) even for a --frames or
    // --replay run, which otherwise start playing. Interactive runs always
    // start in Edit.
    bool edit = false;
    // Print average per-system and per-pass timings as JSON on exit.
    bool bench = false;
    // Write the final frame to this PNG (scene only, no debug overlay).
    std::string screenshot_path;
    // Include the ImGui overlay in that PNG.
    bool screenshot_ui = false;
    // Save every simulation step's input to this file on exit.
    std::string record_path;
    // Feed the simulation from this recording instead of the keyboard.
    std::string replay_path;

    // Tonemap overrides; unset keeps the renderer's defaults. Names are those
    // in core/tonemap_operator.hpp.
    std::optional<lumi::tonemap_operator> tonemap;
    std::optional<lumi::agx_look>         look;
    std::optional<float>                  exposure_ev;
    // Snap to the palette loaded under this name (a file in art/palettes
    // without its .hex extension). Checked once palettes are loaded.
    std::string palette;
    // Sun shadow cascades, 0..MAX_SHADOW_CASCADES; 0 turns shadows off.
    // Unset keeps the renderer's default.
    std::optional<uint32_t> cascades;
    // Turns the volumetric smoke off, for comparing --bench with and without.
    bool no_smoke = false;
    // Runs under the Vulkan validation layer with synchronization validation;
    // the run exits with code 4 when it logged a validation error.
    bool validate = false;
    // Opens the profiler window (F2) from the first frame.
    bool profiler = false;
    // How the swapchain presents; --bench runs want immediate.
    lumi::present_mode present = lumi::present_mode::vsync;
    // Load this scene instead of building the demo level: a name in
    // assets/scenes (without .scene) or a path to a .scene file.
    std::string scene;
    // Write the level, once built or loaded, to this scene file.
    std::string save_scene_path;
    // Start in this G-buffer debug view (a GBUFFER_VIEW_* value, 0 = the
    // final image), so a view can be screenshotted unattended.
    std::optional<uint32_t> view;
};

// Parses argv. Prints usage and returns empty on --help or a malformed
// command line, in which case the caller exits.
[[nodiscard]] std::optional<app_options> parse_app_options(int    argc,
                                                           char** argv);
