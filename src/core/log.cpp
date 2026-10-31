#include "core/log.hpp"

#include <cstdio>
#include <cstdlib>
#include <mutex>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace lumi {

namespace {

// ANSI SGR sequences, one per level: green tag for info, yellow line for
// warnings, bold red line for errors. Info text stays the terminal's own colour
// so the usual flood of load-time messages is easy on the eyes.
struct level_style {
    const char* tag_color;
    const char* text_color;
};
constexpr level_style LEVEL_STYLES[LOG_LEVEL_COUNT] = {
    {"\x1b[32m", ""},
    {"\x1b[33m", "\x1b[33m"},
    {"\x1b[1;31m", "\x1b[31m"},
};
constexpr const char* COLOR_RESET = "\x1b[0m";

// One lock for the sink, the colour decision and the output, so concurrent
// messages (the Vulkan validation callback may run on a driver thread) never
// interleave.
std::mutex g_mutex;
log_sink   g_sink = nullptr;

enum class color_mode : uint8_t { undecided, off, on };
color_mode g_color = color_mode::undecided;

bool env_is_set(const char* name)
{
#ifdef _WIN32
    // The size including the terminator: 0 when unset, 1 when set but empty.
    return GetEnvironmentVariableA(name, nullptr, 0) > 1;
#else
    const char* value = std::getenv(name);
    return value != nullptr && value[0] != '\0';
#endif
}

// Whether stderr is a terminal that understands ANSI colour. On Windows that
// means a console, switched to virtual terminal mode (off by default in a
// classic console host).
bool terminal_supports_color()
{
#ifdef _WIN32
    const HANDLE handle = GetStdHandle(STD_ERROR_HANDLE);
    DWORD        mode   = 0;
    if (handle == INVALID_HANDLE_VALUE || !GetConsoleMode(handle, &mode))
        return false;
    return SetConsoleMode(handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) !=
           0;
#else
    return isatty(fileno(stderr)) != 0;
#endif
}

// The colour decision follows the NO_COLOR / FORCE_COLOR conventions, then the
// terminal check. Taken on the first message, with g_mutex held.
bool use_color()
{
    if (g_color == color_mode::undecided) {
        bool on = false;
        if (env_is_set("NO_COLOR"))
            on = false;
        else if (env_is_set("FORCE_COLOR"))
            on = true;
        else
            on = terminal_supports_color();
        g_color = on ? color_mode::on : color_mode::off;
    }
    return g_color == color_mode::on;
}

void write_to_stderr(log_level level, std::string_view message)
{
    const uint32_t index = static_cast<uint32_t>(level);
    const char*    name  = LOG_LEVEL_NAMES[index];
    if (use_color()) {
        const level_style& style = LEVEL_STYLES[index];
        std::fprintf(stderr, "%s[%s]%s %s%.*s%s\n", style.tag_color, name,
                     COLOR_RESET, style.text_color,
                     static_cast<int>(message.size()), message.data(),
                     COLOR_RESET);
    } else {
        std::fprintf(stderr, "[%s] %.*s\n", name,
                     static_cast<int>(message.size()), message.data());
    }
    // Flushed per message so the log stays in step with anything else writing
    // to stderr, and survives a crash mid-frame.
    std::fflush(stderr);
}

}  // namespace

void log_set_sink(log_sink sink)
{
    const std::lock_guard lock(g_mutex);
    g_sink = sink;
}

void log_set_color(bool enabled)
{
    const std::lock_guard lock(g_mutex);
    g_color = enabled ? color_mode::on : color_mode::off;
}

void log_write(log_level level, std::string_view message)
{
    const std::lock_guard lock(g_mutex);
    if (g_sink != nullptr)
        g_sink(level, message);
    else
        write_to_stderr(level, message);
}

}  // namespace lumi
