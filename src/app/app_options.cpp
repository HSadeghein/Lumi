#include "app/app_options.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

constexpr const char* USAGE =
    "usage: TestSDL [options]\n"
    "  --frames N           exit after N frames (exit code 0 on success)\n"
    "  --fixed-frame        one simulation step per frame (deterministic)\n"
    "  --hidden             do not show the window\n"
    "  --screenshot FILE    write the last frame to FILE (PNG, no overlay);\n"
    "                       requires --frames\n"
    "  --record FILE        save per-step input to FILE on exit\n"
    "  --replay FILE        drive the simulation from a --record file\n"
    "  --bench              print average timings as JSON on exit\n"
    "  --help               show this text\n";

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
