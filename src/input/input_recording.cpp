#include "input/input_recording.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string_view>
#include <type_traits>

namespace lumi::input {

namespace {

constexpr char     RECORDING_TAG[8]  = {'L', 'U', 'M', 'I', 'A', 'C', 'T', 'N'};
constexpr uint32_t RECORDING_VERSION = 1;

static_assert(std::is_trivially_copyable_v<action_frame>,
              "a recording is a plain array of action_frame");

template <typename T>
void write_value(std::ofstream& file, T value)
{
    file.write(reinterpret_cast<const char*>(&value), sizeof(value));
}

void write_name(std::ofstream& file, std::string_view name)
{
    file.write(name.data(), static_cast<std::streamsize>(name.size()));
    file.put('\0');
}

// Reads from a byte span, failing (and staying failed) past its end.
struct reader {
    std::span<const char> bytes;
    size_t                at = 0;
    bool                  ok = true;

    template <typename T>
    T value()
    {
        T out{};
        if (!ok || bytes.size() - at < sizeof(T)) {
            ok = false;
            return out;
        }
        std::memcpy(&out, bytes.data() + at, sizeof(T));
        at += sizeof(T);
        return out;
    }

    std::string_view name()
    {
        if (!ok)
            return {};
        const char* begin = bytes.data() + at;
        const void* end   = std::memchr(begin, '\0', bytes.size() - at);
        if (!end) {
            ok = false;
            return {};
        }
        const size_t length = static_cast<const char*>(end) - begin;
        at += length + 1;
        return {begin, length};
    }
};

constexpr uint32_t UNMAPPED = UINT32_MAX;

// The current index of each name in the file, or UNMAPPED.
template <size_t COUNT>
uint32_t map_name(const std::array<std::string_view, COUNT>& names,
                  std::string_view name, const char* kind)
{
    const uint32_t index = find_name(names, name);
    if (index < COUNT)
        return index;
    std::fprintf(stderr, "input recording: unknown %s '%.*s' dropped\n", kind,
                 static_cast<int>(name.size()), name.data());
    return UNMAPPED;
}

// Plenty for any recording; a corrupt header cannot make the loader allocate
// gigabytes.
constexpr uint32_t MAX_RECORDED_NAMES = 64;

}  // namespace

bool save_input_recording(const std::string&            path,
                          std::span<const action_frame> steps)
{
    std::ofstream file(path, std::ios::binary);
    if (!file)
        return false;

    file.write(RECORDING_TAG, sizeof(RECORDING_TAG));
    write_value(file, RECORDING_VERSION);
    write_value(file, GAME_ACTION_COUNT);
    write_value(file, GAME_AXIS_COUNT);
    for (const std::string_view name : GAME_ACTION_NAMES)
        write_name(file, name);
    for (const std::string_view name : GAME_AXIS_NAMES)
        write_name(file, name);
    write_value(file, static_cast<uint32_t>(steps.size()));
    for (const action_frame& frame : steps) {
        write_value(file, frame.held);
        write_value(file, frame.pressed);
        write_value(file, frame.released);
        for (const int16_t axis : frame.axes)
            write_value(file, axis);
    }
    return static_cast<bool>(file);
}

bool parse_input_recording(std::span<const char>      bytes,
                           std::vector<action_frame>& steps)
{
    steps.clear();
    reader in{bytes};
    if (bytes.size() < sizeof(RECORDING_TAG) ||
        std::memcmp(bytes.data(), RECORDING_TAG, sizeof(RECORDING_TAG)) != 0)
        return false;
    in.at = sizeof(RECORDING_TAG);

    const auto version      = in.value<uint32_t>();
    const auto action_count = in.value<uint32_t>();
    const auto axis_count   = in.value<uint32_t>();
    if (!in.ok || version != RECORDING_VERSION || action_count > 32 ||
        action_count + axis_count > MAX_RECORDED_NAMES)
        return false;

    std::array<uint32_t, MAX_RECORDED_NAMES> action_map{};
    std::array<uint32_t, MAX_RECORDED_NAMES> axis_map{};
    for (uint32_t i = 0; i < action_count; ++i)
        action_map[i] = map_name(GAME_ACTION_NAMES, in.name(), "action");
    for (uint32_t i = 0; i < axis_count; ++i)
        axis_map[i] = map_name(GAME_AXIS_NAMES, in.name(), "axis");

    const auto   step_count = in.value<uint32_t>();
    const size_t frame_size =
        3 * sizeof(uint32_t) + axis_count * sizeof(int16_t);
    if (!in.ok || (bytes.size() - in.at) / frame_size < step_count)
        return false;

    // A file bit mask, in the current enum's bits.
    const auto remap = [&](uint32_t file_bits) {
        uint32_t bits = 0;
        for (uint32_t i = 0; i < action_count; ++i)
            if ((file_bits >> i & 1u) != 0 && action_map[i] != UNMAPPED)
                bits |= 1u << action_map[i];
        return bits;
    };

    steps.resize(step_count);
    for (action_frame& frame : steps) {
        frame.held     = remap(in.value<uint32_t>());
        frame.pressed  = remap(in.value<uint32_t>());
        frame.released = remap(in.value<uint32_t>());
        for (uint32_t i = 0; i < axis_count; ++i) {
            const auto value = in.value<int16_t>();
            if (axis_map[i] != UNMAPPED)
                frame.axes[axis_map[i]] = value;
        }
    }
    if (!in.ok) {
        steps.clear();
        return false;
    }
    return true;
}

bool load_input_recording(const std::string&         path,
                          std::vector<action_frame>& steps)
{
    steps.clear();
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;
    const std::vector<char> bytes((std::istreambuf_iterator<char>(file)),
                                  std::istreambuf_iterator<char>());
    return parse_input_recording(bytes, steps);
}

}  // namespace lumi::input
