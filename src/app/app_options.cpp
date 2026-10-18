#include "app/app_options.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core/shadow_cascades.hpp"
#include "shared/composite_constants.h"

namespace {

constexpr const char* USAGE =
    "usage: TestSDL [options]\n"
    "  --frames N           exit after N frames (exit code 0 on success)\n"
    "  --fixed-frame        one simulation step per frame (deterministic)\n"
    "  --hidden             do not show the window\n"
    "  --edit               start in Edit mode (--frames/--replay runs start\n"
    "                       playing; interactive runs always start in Edit)\n"
    "  --screenshot FILE    write the last frame to FILE (PNG, no overlay);\n"
    "                       requires --frames\n"
    "  --record FILE        save per-step input to FILE on exit\n"
    "  --replay FILE        drive the simulation from a --record file\n"
    "  --bench              print average timings as JSON on exit\n"
    "  --tonemap NAME       tonemap operator: none, agx\n"
    "  --look NAME          AgX look: base, golden, punchy\n"
    "  --exposure EV        exposure in stops (0 = unchanged)\n"
    "  --palette NAME       snap to art/palettes/NAME.hex\n"
    "  --cascades N         sun shadow cascades, 0 (off) to 4\n"
    "  --view N             start in G-buffer view N (0 final, 7 particle\n"
    "                       light, 8 particle overdraw, 9-12 smoke; see the\n"
    "                       View tab)\n"
    "  --no-smoke           volumetric smoke off\n"
    "  --validate           Vulkan validation + synchronization validation;\n"
    "                       a run that logged an error exits with code 4\n"
    "  --present NAME       swapchain mode: vsync, mailbox, immediate\n"
    "  --profiler           open the profiler window (F2) at startup\n"
    "  --screenshot-ui      include the ImGui overlay in --screenshot\n"
    "  --scene NAME         load assets/scenes/NAME.scene (or a .scene path)\n"
    "                       instead of the demo level\n"
    "  --save-scene FILE    write the level, once built, to a scene file\n"
    "  --help              show this text\n";

// Index of `name` in `names`, or -1 if it is missing or not there.
int find_name(const char* name, const char* const* names, uint32_t count)
{
    for (uint32_t i = 0; name && i < count; ++i)
        if (std::strcmp(name, names[i]) == 0)
            return static_cast<int>(i);
    return -1;
}

}  // namespace

std::optional<app_options> parse_app_options(int argc, char** argv)
{
    app_options options;

    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        // The flags that take a value read it from the next argument.
        const auto value = [&]() -> const char* {
            return i + 1 < argc ? argv[++i] : nullptr;
        };

        if (std::strcmp(arg, "--frames") == 0) {
            const char* count = value();
            char*       end   = nullptr;
            const long  n     = count ? std::strtol(count, &end, 10) : 0;
            if (!count || *end != '\0' || n <= 0) {
                std::fprintf(stderr, "--frames needs a positive number\n");
                return std::nullopt;
            }
            options.frame_limit = static_cast<uint32_t>(n);
        } else if (std::strcmp(arg, "--fixed-frame") == 0) {
            options.fixed_frame = true;
        } else if (std::strcmp(arg, "--hidden") == 0) {
            options.hidden = true;
        } else if (std::strcmp(arg, "--edit") == 0) {
            options.edit = true;
        } else if (std::strcmp(arg, "--bench") == 0) {
            options.bench = true;
        } else if (std::strcmp(arg, "--screenshot") == 0 ||
                   std::strcmp(arg, "--record") == 0 ||
                   std::strcmp(arg, "--replay") == 0) {
            const char* path = value();
            if (!path) {
                std::fprintf(stderr, "%s needs a file name\n", arg);
                return std::nullopt;
            }
            if (std::strcmp(arg, "--screenshot") == 0)
                options.screenshot_path = path;
            else if (std::strcmp(arg, "--record") == 0)
                options.record_path = path;
            else
                options.replay_path = path;
        } else if (std::strcmp(arg, "--tonemap") == 0) {
            const char* name  = value();
            const int   index = find_name(name, lumi::TONEMAP_OPERATOR_NAMES,
                                          lumi::TONEMAP_OPERATOR_COUNT);
            if (index < 0) {
                std::fprintf(stderr, "--tonemap needs one of:");
                for (const char* known : lumi::TONEMAP_OPERATOR_NAMES)
                    std::fprintf(stderr, " %s", known);
                std::fprintf(stderr, "\n");
                return std::nullopt;
            }
            options.tonemap = static_cast<lumi::tonemap_operator>(index);
        } else if (std::strcmp(arg, "--look") == 0) {
            const char* name = value();
            const int   index =
                find_name(name, lumi::AGX_LOOK_NAMES, lumi::AGX_LOOK_COUNT);
            if (index < 0) {
                std::fprintf(stderr, "--look needs one of:");
                for (const char* known : lumi::AGX_LOOK_NAMES)
                    std::fprintf(stderr, " %s", known);
                std::fprintf(stderr, "\n");
                return std::nullopt;
            }
            options.look = static_cast<lumi::agx_look>(index);
        } else if (std::strcmp(arg, "--exposure") == 0) {
            const char* ev  = value();
            char*       end = nullptr;
            const float n   = ev ? std::strtof(ev, &end) : 0.0f;
            if (!ev || *end != '\0') {
                std::fprintf(stderr, "--exposure needs a number of stops\n");
                return std::nullopt;
            }
            options.exposure_ev = n;
        } else if (std::strcmp(arg, "--no-smoke") == 0) {
            options.no_smoke = true;
        } else if (std::strcmp(arg, "--screenshot-ui") == 0) {
            options.screenshot_ui = true;
        } else if (std::strcmp(arg, "--profiler") == 0) {
            options.profiler = true;
        } else if (std::strcmp(arg, "--validate") == 0) {
            options.validate = true;
        } else if (std::strcmp(arg, "--present") == 0) {
            const char* name  = value();
            const int   index = find_name(name, lumi::PRESENT_MODE_NAMES,
                                          lumi::PRESENT_MODE_COUNT);
            if (index < 0) {
                std::fprintf(stderr, "--present needs one of:");
                for (const char* known : lumi::PRESENT_MODE_NAMES)
                    std::fprintf(stderr, " %s", known);
                std::fprintf(stderr, "\n");
                return std::nullopt;
            }
            options.present = static_cast<lumi::present_mode>(index);
        } else if (std::strcmp(arg, "--cascades") == 0) {
            const char* count = value();
            char*       end   = nullptr;
            const long  n     = count ? std::strtol(count, &end, 10) : -1;
            if (!count || *end != '\0' || n < 0 ||
                n > static_cast<long>(lumi::MAX_SHADOW_CASCADES)) {
                std::fprintf(stderr, "--cascades needs a number from 0 to %u\n",
                             lumi::MAX_SHADOW_CASCADES);
                return std::nullopt;
            }
            options.cascades = static_cast<uint32_t>(n);
        } else if (std::strcmp(arg, "--view") == 0) {
            const char* index = value();
            char*       end   = nullptr;
            const long  n     = index ? std::strtol(index, &end, 10) : -1;
            if (!index || *end != '\0' || n < 0 ||
                n >= static_cast<long>(GBUFFER_VIEW_COUNT)) {
                std::fprintf(stderr, "--view needs a number from 0 to %u\n",
                             GBUFFER_VIEW_COUNT - 1);
                return std::nullopt;
            }
            options.view = static_cast<uint32_t>(n);
        } else if (std::strcmp(arg, "--palette") == 0) {
            const char* name = value();
            if (!name) {
                std::fprintf(stderr, "--palette needs a palette name\n");
                return std::nullopt;
            }
            options.palette = name;
        } else if (std::strcmp(arg, "--scene") == 0 ||
                   std::strcmp(arg, "--save-scene") == 0) {
            const bool  load = std::strcmp(arg, "--scene") == 0;
            const char* name = value();
            if (!name) {
                std::fprintf(stderr, "%s needs a scene name or file\n", arg);
                return std::nullopt;
            }
            (load ? options.scene : options.save_scene_path) = name;
        } else {
            if (std::strcmp(arg, "--help") != 0)
                std::fprintf(stderr, "unknown option '%s'\n", arg);
            std::fputs(USAGE, stderr);
            return std::nullopt;
        }
    }

    if (!options.screenshot_path.empty() && options.frame_limit == 0) {
        std::fprintf(stderr, "--screenshot requires --frames\n");
        return std::nullopt;
    }
    return options;
}
