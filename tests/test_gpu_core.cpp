// The GPU-free halves of the Vulkan backend: SPIR-V reflection (which builds
// every pipeline layout), the shader cache's file format, and the profiler's
// bookkeeping.

#include <doctest.h>

#include <cstring>
#include <vector>

#include "core/hash.hpp"
#include "core/profiler.hpp"
#include "core/shader_cache_entry.hpp"
#include "core/spirv_reflect.hpp"

using namespace lumi;

namespace {

// Builds a SPIR-V module word by word: just enough of the format for the
// instructions reflection reads.
struct spirv_builder {
    std::vector<uint32_t> words{0x07230203, 0x00010000, 0, 64, 0};

    void op(uint32_t opcode, std::initializer_list<uint32_t> operands)
    {
        words.push_back(static_cast<uint32_t>(operands.size() + 1) << 16 |
                        opcode);
        words.insert(words.end(), operands);
    }
    // OpEntryPoint with the name "main" packed into two words.
    void entry_point(uint32_t model, uint32_t id)
    {
        uint32_t name = 0;
        std::memcpy(&name, "main", 4);
        op(15, {model, id, name, 0});
    }
    void decorate_binding(uint32_t id, uint32_t set, uint32_t binding)
    {
        op(71, {id, 34, set});
        op(71, {id, 33, binding});
    }
};

constexpr uint32_t OP_TYPE_FLOAT   = 22;
constexpr uint32_t OP_TYPE_IMAGE   = 25;
constexpr uint32_t OP_TYPE_SAMPLER = 26;
constexpr uint32_t OP_TYPE_STRUCT  = 30;
constexpr uint32_t OP_TYPE_POINTER = 32;
constexpr uint32_t OP_VARIABLE     = 59;
constexpr uint32_t OP_DECORATE     = 71;

constexpr uint32_t UNIFORM_CONSTANT = 0;
constexpr uint32_t UNIFORM          = 2;

}  // namespace

TEST_CASE("reflect_spirv merges a texture and sampler into one combined slot")
{
    spirv_builder b;
    b.entry_point(4, 1);  // Fragment
    b.op(OP_TYPE_FLOAT, {2, 32});
    // Texture2D at set 2 binding 0, SamplerState at the same binding.
    b.op(OP_TYPE_IMAGE, {3, 2, 1, 0, 0, 0, 1, 0});
    b.op(OP_TYPE_POINTER, {4, UNIFORM_CONSTANT, 3});
    b.op(OP_VARIABLE, {4, 5, UNIFORM_CONSTANT});
    b.decorate_binding(5, 2, 0);
    b.op(OP_TYPE_SAMPLER, {6});
    b.op(OP_TYPE_POINTER, {7, UNIFORM_CONSTANT, 6});
    b.op(OP_VARIABLE, {7, 8, UNIFORM_CONSTANT});
    b.decorate_binding(8, 2, 0);
    // A cbuffer (Block struct in Uniform) at set 3 binding 1, and a
    // StructuredBuffer (BufferBlock struct in Uniform) at set 2 binding 1.
    b.op(OP_TYPE_STRUCT, {9, 2});
    b.op(OP_DECORATE, {9, 2});
    b.op(OP_TYPE_POINTER, {10, UNIFORM, 9});
    b.op(OP_VARIABLE, {10, 11, UNIFORM});
    b.decorate_binding(11, 3, 1);
    b.op(OP_TYPE_STRUCT, {12, 2});
    b.op(OP_DECORATE, {12, 3});
    b.op(OP_TYPE_POINTER, {13, UNIFORM, 12});
    b.op(OP_VARIABLE, {13, 14, UNIFORM});
    b.decorate_binding(14, 2, 1);

    spirv_reflection r;
    REQUIRE(reflect_spirv(b.words.data(), b.words.size(), r));
    CHECK(r.stage == spirv_stage::fragment);
    REQUIRE(r.binding_count == 3);
    // Sorted by set, then binding.
    CHECK(r.bindings[0].set == 2);
    CHECK(r.bindings[0].binding == 0);
    CHECK(r.bindings[0].kind == spirv_resource_kind::combined_image_sampler);
    CHECK(r.bindings[1].set == 2);
    CHECK(r.bindings[1].binding == 1);
    CHECK(r.bindings[1].kind == spirv_resource_kind::storage_buffer);
    CHECK(r.bindings[2].set == 3);
    CHECK(r.bindings[2].kind == spirv_resource_kind::uniform_buffer);
}

TEST_CASE("reflect_spirv reads a compute shader's group size and storage image")
{
    spirv_builder b;
    b.entry_point(5, 1);         // GLCompute
    b.op(16, {1, 17, 8, 4, 2});  // OpExecutionMode LocalSize 8 4 2
    b.op(OP_TYPE_FLOAT, {2, 32});
    b.op(OP_TYPE_IMAGE, {3, 2, 2, 0, 0, 0, 2, 1});  // 3D, sampled = 2
    b.op(OP_TYPE_POINTER, {4, UNIFORM_CONSTANT, 3});
    b.op(OP_VARIABLE, {4, 5, UNIFORM_CONSTANT});
    b.decorate_binding(5, 1, 0);

    spirv_reflection r;
    REQUIRE(reflect_spirv(b.words.data(), b.words.size(), r));
    CHECK(r.stage == spirv_stage::compute);
    CHECK(r.local_size[0] == 8);
    CHECK(r.local_size[1] == 4);
    CHECK(r.local_size[2] == 2);
    REQUIRE(r.binding_count == 1);
    CHECK(r.bindings[0].kind == spirv_resource_kind::storage_image);
}

TEST_CASE("reflect_spirv rejects what is not a whole SPIR-V module")
{
    spirv_reflection r;
    const uint32_t   garbage[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK_FALSE(reflect_spirv(garbage, 8, r));
    CHECK_FALSE(reflect_spirv(nullptr, 0, r));

    spirv_builder b;
    b.entry_point(0, 1);
    b.words.pop_back();  // truncate the last instruction
    CHECK_FALSE(reflect_spirv(b.words.data(), b.words.size(), r));
}

TEST_CASE("shader cache entries round-trip and reject damage")
{
    shader_cache_entry entry;
    entry.options_hash = hash_string("slang spirv");
    entry.dependencies = {{"lighting/composite.hlsl", 11}, {"lighting.h", 22}};
    entry.spirv        = {0x07230203, 1, 2, 3, 4, 5};

    const std::vector<uint8_t> bytes = encode_shader_cache_entry(entry);
    shader_cache_entry         back;
    REQUIRE(decode_shader_cache_entry(bytes.data(), bytes.size(), back));
    CHECK(back.options_hash == entry.options_hash);
    REQUIRE(back.dependencies.size() == 2);
    CHECK(back.dependencies[1].path == "lighting.h");
    CHECK(back.dependencies[1].hash == 22);
    CHECK(back.spirv == entry.spirv);

    // Truncated, or with a trailing byte: both refused.
    CHECK_FALSE(
        decode_shader_cache_entry(bytes.data(), bytes.size() - 1, back));
    std::vector<uint8_t> longer = bytes;
    longer.push_back(0);
    CHECK_FALSE(decode_shader_cache_entry(longer.data(), longer.size(), back));
    std::vector<uint8_t> wrong_magic = bytes;
    wrong_magic[0] ^= 0xff;
    CHECK_FALSE(decode_shader_cache_entry(wrong_magic.data(),
                                          wrong_magic.size(), back));
}

TEST_CASE("hash_bytes chains like hashing the concatenation")
{
    const char     a[]     = "shader";
    const char     b[]     = "cache";
    const uint64_t chained = hash_bytes(b, 5, hash_bytes(a, 6));
    CHECK(chained == hash_string("shadercache"));
    CHECK(hash_string("a") != hash_string("b"));
}

TEST_CASE("profiler nests zones and sums each name per frame")
{
    profiler prof;
    prof.begin_frame();
    prof.begin_zone("Frame");
    prof.begin_zone("Sort");
    prof.end_zone();
    prof.begin_zone("Sort");
    prof.end_zone();
    prof.end_zone();
    prof.add_zone("Gravity", 1, 1.0, 1.5);
    prof.end_frame();

    const profiler_frame& frame = prof.latest(profiler_timeline::cpu);
    REQUIRE(frame.zone_count == 4);
    CHECK(frame.zones[0].depth == 0);
    CHECK(frame.zones[1].depth == 1);
    CHECK(frame.zones[1].track == frame.zones[2].track);
    // Frame, Sort, Gravity.
    CHECK(prof.track_count() == 3);
    CHECK(prof.history_size(profiler_timeline::cpu) == 1);
    CHECK(prof.track_ms(frame.zones[3].track, 0) == doctest::Approx(0.5f));
}

TEST_CASE("profiler keeps a fixed window of GPU history, newest first")
{
    profiler       prof;
    profiler_frame frame;
    frame.zone_count = 1;
    frame.zones[0]   = {"Shadow", 0, 0, 0.0, 0.0};
    for (uint32_t i = 0; i < PROFILER_HISTORY + 10; ++i) {
        frame.index           = i;
        frame.duration_ms     = static_cast<double>(i);
        frame.zones[0].end_ms = static_cast<double>(i) * 0.5;
        prof.add_gpu_frame(frame);
    }
    CHECK(prof.history_size(profiler_timeline::gpu) == PROFILER_HISTORY);
    CHECK(prof.frame_ms(profiler_timeline::gpu, 0) ==
          doctest::Approx(PROFILER_HISTORY + 9));
    CHECK(prof.frame_ms(profiler_timeline::gpu, 1) ==
          doctest::Approx(PROFILER_HISTORY + 8));
    const profiler_stats stats = prof.frame_stats(profiler_timeline::gpu, 10);
    CHECK(stats.maximum == doctest::Approx(PROFILER_HISTORY + 9));
    CHECK(stats.minimum == doctest::Approx(PROFILER_HISTORY));
    CHECK(prof.track_stats(0, 1).last ==
          doctest::Approx((PROFILER_HISTORY + 9) * 0.5f));
    // The CPU timeline is untouched.
    CHECK(prof.history_size(profiler_timeline::cpu) == 0);

    // Paused: nothing new lands.
    prof.set_paused(true);
    frame.duration_ms = 999.0;
    prof.add_gpu_frame(frame);
    CHECK(prof.frame_ms(profiler_timeline::gpu, 0) ==
          doctest::Approx(PROFILER_HISTORY + 9));
}
