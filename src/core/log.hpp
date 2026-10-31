#pragma once

// The engine's one log. Every message goes through log_info / log_warn /
// log_error with a std::format string (checked at compile time):
//
//     log_info("Loaded {} prefab(s) from '{}'", count, dir);
//     log_error("vmaCreateImage ({} {}x{}): {}", name, w, h, reason);
//
// Output is one line per message on stderr, tagged with its level and
// coloured when stderr is a terminal (NO_COLOR turns that off, FORCE_COLOR on).
// Messages are formatted into a fixed stack buffer, so logging never
// allocates; for text that can be longer, use log_write directly.
//
// Nothing here knows SDL or the GPU, so every layer can use it. SDL's own
// messages are routed into it by the platform layer (render/vk_device.cpp).

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string_view>
#include <utility>

namespace lumi {

// How serious a message is.
//
// Adding a value touches: LOG_LEVEL_NAMES below and the colour table in
// core/log.cpp.
enum class log_level : uint32_t { info, warning, error };
inline constexpr uint32_t    LOG_LEVEL_COUNT                  = 3;
inline constexpr const char* LOG_LEVEL_NAMES[LOG_LEVEL_COUNT] = {"INFO", "WARN",
                                                                 "ERROR"};

// Longest message log_info & co. format; the rest is cut off with "...".
inline constexpr size_t LOG_FORMAT_BUFFER_BYTES = 2048;

// Receives every message instead of stderr (tests capture with it; an in-game
// console could). nullptr restores stderr. The text has no level tag, no colour
// and no trailing newline.
using log_sink = void (*)(log_level level, std::string_view message);
void log_set_sink(log_sink sink);

// Forces colour on or off for stderr output, overriding the terminal check.
void log_set_color(bool enabled);

// Writes one message as is (no formatting). Safe to call from any thread.
void log_write(log_level level, std::string_view message);

// Formats into a stack buffer and writes. Use the log_info / log_warn /
// log_error wrappers below.
template <class... ARGS>
void log_format(log_level level, std::format_string<ARGS...> fmt,
                ARGS&&... args)
{
    char       buffer[LOG_FORMAT_BUFFER_BYTES];
    const auto result = std::format_to_n(buffer, LOG_FORMAT_BUFFER_BYTES, fmt,
                                         std::forward<ARGS>(args)...);
    size_t     length = static_cast<size_t>(result.size);
    if (length > LOG_FORMAT_BUFFER_BYTES) {
        length = LOG_FORMAT_BUFFER_BYTES;
        std::fill_n(buffer + length - 3, 3, '.');
    }
    log_write(level, std::string_view(buffer, length));
}

// Progress and facts worth knowing ("Loaded 12 prefabs").
template <class... ARGS>
void log_info(std::format_string<ARGS...> fmt, ARGS&&... args)
{
    log_format(log_level::info, fmt, std::forward<ARGS>(args)...);
}

// Something went wrong but the engine carries on (a fallback was used).
template <class... ARGS>
void log_warn(std::format_string<ARGS...> fmt, ARGS&&... args)
{
    log_format(log_level::warning, fmt, std::forward<ARGS>(args)...);
}

// An operation failed.
template <class... ARGS>
void log_error(std::format_string<ARGS...> fmt, ARGS&&... args)
{
    log_format(log_level::error, fmt, std::forward<ARGS>(args)...);
}

}  // namespace lumi
