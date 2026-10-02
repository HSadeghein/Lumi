#pragma once

#include <cstdint>
#include <optional>
#include <string>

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
    // Print average per-system and per-pass timings as JSON on exit.
    bool bench = false;
    // Write the final frame to this PNG (scene only, no debug overlay).
    std::string screenshot_path;
    // Save every simulation step's input to this file on exit.
    std::string record_path;
    // Feed the simulation from this recording instead of the keyboard.
    std::string replay_path;
};

// Parses argv. Prints usage and returns empty on --help or a malformed
// command line, in which case the caller exits.
[[nodiscard]] std::optional<app_options> parse_app_options(int    argc,
                                                           char** argv);
