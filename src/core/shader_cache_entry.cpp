#include "core/shader_cache_entry.hpp"

#include <cstring>

namespace lumi {

namespace {

// "LSPV" and the layout version; bump the version when the layout changes.
constexpr uint32_t CACHE_MAGIC   = 0x5650534c;
constexpr uint32_t CACHE_VERSION = 1;
// A path longer than this, or more dependencies than this, is corruption.
constexpr uint32_t MAX_PATH_BYTES   = 4096;
constexpr uint32_t MAX_DEPENDENCIES = 256;

void put_u32(std::vector<uint8_t>& out, uint32_t value)
{
    for (int i = 0; i < 4; ++i)
        out.push_back(static_cast<uint8_t>(value >> (8 * i)));
}

void put_u64(std::vector<uint8_t>& out, uint64_t value)
{
    for (int i = 0; i < 8; ++i)
        out.push_back(static_cast<uint8_t>(value >> (8 * i)));
}

// Reads little-endian values off a byte range, failing once it runs out.
struct reader {
    const uint8_t* data;
    size_t         size;
    size_t         at = 0;

    bool u32(uint32_t& value)
    {
        if (size - at < 4)
            return false;
        value = 0;
        for (int i = 0; i < 4; ++i)
            value |= static_cast<uint32_t>(data[at + i]) << (8 * i);
        at += 4;
        return true;
    }
    bool u64(uint64_t& value)
    {
        if (size - at < 8)
            return false;
        value = 0;
        for (int i = 0; i < 8; ++i)
            value |= static_cast<uint64_t>(data[at + i]) << (8 * i);
        at += 8;
        return true;
    }
    bool bytes(void* destination, size_t count)
    {
        if (size - at < count)
            return false;
        std::memcpy(destination, data + at, count);
        at += count;
        return true;
    }
};

}  // namespace

std::vector<uint8_t> encode_shader_cache_entry(const shader_cache_entry& entry)
{
    std::vector<uint8_t> out;
    out.reserve(64 + entry.spirv.size() * 4);
    put_u32(out, CACHE_MAGIC);
    put_u32(out, CACHE_VERSION);
    put_u64(out, entry.options_hash);
    put_u32(out, static_cast<uint32_t>(entry.dependencies.size()));
    for (const shader_cache_dependency& dependency : entry.dependencies) {
        put_u32(out, static_cast<uint32_t>(dependency.path.size()));
        out.insert(out.end(), dependency.path.begin(), dependency.path.end());
        put_u64(out, dependency.hash);
    }
    put_u32(out, static_cast<uint32_t>(entry.spirv.size()));
    for (const uint32_t word : entry.spirv)
        put_u32(out, word);
    return out;
}

bool decode_shader_cache_entry(const uint8_t* data, size_t size,
                               shader_cache_entry& out)
{
    if (!data)
        return false;
    reader   in{data, size};
    uint32_t magic = 0, version = 0, dependency_count = 0;
    if (!in.u32(magic) || magic != CACHE_MAGIC || !in.u32(version) ||
        version != CACHE_VERSION || !in.u64(out.options_hash) ||
        !in.u32(dependency_count) || dependency_count > MAX_DEPENDENCIES)
        return false;

    out.dependencies.resize(dependency_count);
    for (shader_cache_dependency& dependency : out.dependencies) {
        uint32_t length = 0;
        if (!in.u32(length) || length > MAX_PATH_BYTES)
            return false;
        dependency.path.resize(length);
        if (!in.bytes(dependency.path.data(), length) ||
            !in.u64(dependency.hash))
            return false;
    }

    uint32_t word_count = 0;
    if (!in.u32(word_count) || word_count == 0 ||
        static_cast<size_t>(word_count) * 4 != size - in.at)
        return false;
    out.spirv.resize(word_count);
    for (uint32_t& word : out.spirv)
        if (!in.u32(word))
            return false;
    return true;
}

}  // namespace lumi
