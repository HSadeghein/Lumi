#include "input/input_recording.hpp"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <type_traits>

namespace lumi {

namespace {

constexpr char     RECORDING_TAG[8]  = {'L', 'U', 'M', 'I', 'I', 'N', 'P', 'T'};
constexpr uint32_t RECORDING_VERSION = 1;

static_assert(std::is_trivially_copyable_v<input_state>,
              "recordings store input_state as raw bytes");
// scripts/make_input_recording.py writes this layout by hand.
static_assert(sizeof(input_state) == 24,
              "input_state changed size: update STEP_FORMAT in "
              "scripts/make_input_recording.py");

struct recording_header {
    char     tag[8];
    uint32_t version;
    uint32_t step_size;
    uint32_t step_count;
};

}  // namespace

bool save_input_recording(const std::string&           path,
                          std::span<const input_state> steps)
{
    std::ofstream file(path, std::ios::binary);
    if (!file)
        return false;

    recording_header header{};
    std::memcpy(header.tag, RECORDING_TAG, sizeof(RECORDING_TAG));
    header.version    = RECORDING_VERSION;
    header.step_size  = sizeof(input_state);
    header.step_count = static_cast<uint32_t>(steps.size());

    file.write(reinterpret_cast<const char*>(&header), sizeof(header));
    file.write(reinterpret_cast<const char*>(steps.data()),
               static_cast<std::streamsize>(steps.size_bytes()));
    return static_cast<bool>(file);
}

bool load_input_recording(const std::string&        path,
                          std::vector<input_state>& steps)
{
    steps.clear();
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;

    recording_header header{};
    file.read(reinterpret_cast<char*>(&header), sizeof(header));
    if (!file ||
        std::memcmp(header.tag, RECORDING_TAG, sizeof(RECORDING_TAG)) != 0 ||
        header.version != RECORDING_VERSION ||
        header.step_size != sizeof(input_state))
        return false;

    steps.resize(header.step_count);
    file.read(reinterpret_cast<char*>(steps.data()),
              static_cast<std::streamsize>(steps.size() * sizeof(input_state)));
    if (!file) {
        steps.clear();
        return false;
    }
    return true;
}

}  // namespace lumi
