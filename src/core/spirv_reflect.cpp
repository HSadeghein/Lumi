#include "core/spirv_reflect.hpp"

#include <algorithm>
#include <vector>

namespace lumi {

namespace {

// The opcodes, decorations and storage classes reflection reads; numbers from
// the SPIR-V specification.
constexpr uint32_t SPIRV_MAGIC = 0x07230203;

constexpr uint32_t OP_ENTRY_POINT        = 15;
constexpr uint32_t OP_EXECUTION_MODE     = 16;
constexpr uint32_t OP_TYPE_IMAGE         = 25;
constexpr uint32_t OP_TYPE_SAMPLER       = 26;
constexpr uint32_t OP_TYPE_SAMPLED_IMAGE = 27;
constexpr uint32_t OP_TYPE_ARRAY         = 28;
constexpr uint32_t OP_TYPE_RUNTIME_ARRAY = 29;
constexpr uint32_t OP_TYPE_STRUCT        = 30;
constexpr uint32_t OP_TYPE_POINTER       = 32;
constexpr uint32_t OP_VARIABLE           = 59;
constexpr uint32_t OP_DECORATE           = 71;

constexpr uint32_t DECORATION_BLOCK          = 2;
constexpr uint32_t DECORATION_BUFFER_BLOCK   = 3;
constexpr uint32_t DECORATION_BINDING        = 33;
constexpr uint32_t DECORATION_DESCRIPTOR_SET = 34;

constexpr uint32_t STORAGE_CLASS_UNIFORM_CONSTANT = 0;
constexpr uint32_t STORAGE_CLASS_UNIFORM          = 2;
constexpr uint32_t STORAGE_CLASS_STORAGE_BUFFER   = 12;

constexpr uint32_t EXECUTION_MODEL_VERTEX    = 0;
constexpr uint32_t EXECUTION_MODEL_FRAGMENT  = 4;
constexpr uint32_t EXECUTION_MODEL_GLCOMPUTE = 5;
constexpr uint32_t EXECUTION_MODE_LOCAL_SIZE = 17;

constexpr uint32_t IMAGE_SAMPLED_STORAGE = 2;
constexpr uint32_t DIM_3D                = 2;

constexpr uint32_t NONE = UINT32_MAX;

// What reflection learns about one result id.
struct id_info {
    uint32_t opcode        = 0;
    uint32_t type          = NONE;  // pointee, element or image type
    uint32_t storage_class = NONE;
    uint32_t image_sampled = 0;
    uint32_t image_dim     = 0;  // SPIR-V Dim: 1 = 2D, 2 = 3D
    uint32_t set           = NONE;
    uint32_t binding       = NONE;
    bool     block         = false;
    bool     buffer_block  = false;
};

}  // namespace

bool reflect_spirv(const uint32_t* words, size_t word_count,
                   spirv_reflection& out)
{
    out = {};
    if (!words || word_count < 5 || words[0] != SPIRV_MAGIC)
        return false;
    const uint32_t bound = words[3];
    // A module's id bound is a few thousand at most; anything absurd is
    // corruption, not a shader.
    if (bound == 0 || bound > (1u << 22))
        return false;
    std::vector<id_info> ids(bound);

    for (size_t at = 5; at < word_count;) {
        const uint32_t count  = words[at] >> 16;
        const uint32_t opcode = words[at] & 0xffffu;
        if (count == 0 || at + count > word_count)
            return false;
        const uint32_t* op = words + at;

        switch (opcode) {
            case OP_ENTRY_POINT:
                if (count >= 2) {
                    if (op[1] == EXECUTION_MODEL_VERTEX)
                        out.stage = spirv_stage::vertex;
                    else if (op[1] == EXECUTION_MODEL_FRAGMENT)
                        out.stage = spirv_stage::fragment;
                    else if (op[1] == EXECUTION_MODEL_GLCOMPUTE)
                        out.stage = spirv_stage::compute;
                }
                break;
            case OP_EXECUTION_MODE:
                if (count >= 6 && op[2] == EXECUTION_MODE_LOCAL_SIZE) {
                    out.local_size[0] = op[3];
                    out.local_size[1] = op[4];
                    out.local_size[2] = op[5];
                }
                break;
            case OP_DECORATE:
                if (count >= 3 && op[1] < bound) {
                    id_info& info = ids[op[1]];
                    if (op[2] == DECORATION_BLOCK)
                        info.block = true;
                    else if (op[2] == DECORATION_BUFFER_BLOCK)
                        info.buffer_block = true;
                    else if (op[2] == DECORATION_BINDING && count >= 4)
                        info.binding = op[3];
                    else if (op[2] == DECORATION_DESCRIPTOR_SET && count >= 4)
                        info.set = op[3];
                }
                break;
            case OP_TYPE_IMAGE:
                if (count >= 9 && op[1] < bound) {
                    ids[op[1]].opcode        = opcode;
                    ids[op[1]].image_dim     = op[3];
                    ids[op[1]].image_sampled = op[7];
                }
                break;
            case OP_TYPE_SAMPLER:
            case OP_TYPE_STRUCT:
                if (count >= 2 && op[1] < bound)
                    ids[op[1]].opcode = opcode;
                break;
            case OP_TYPE_SAMPLED_IMAGE:
            case OP_TYPE_ARRAY:
            case OP_TYPE_RUNTIME_ARRAY:
                if (count >= 3 && op[1] < bound) {
                    ids[op[1]].opcode = opcode;
                    ids[op[1]].type   = op[2];
                }
                break;
            case OP_TYPE_POINTER:
                if (count >= 4 && op[1] < bound) {
                    ids[op[1]].opcode        = opcode;
                    ids[op[1]].storage_class = op[2];
                    ids[op[1]].type          = op[3];
                }
                break;
            case OP_VARIABLE:
                if (count >= 4 && op[2] < bound) {
                    ids[op[2]].opcode        = opcode;
                    ids[op[2]].type          = op[1];
                    ids[op[2]].storage_class = op[3];
                }
                break;
            default:
                break;
        }
        at += count;
    }

    // Every decorated variable becomes one binding.
    for (uint32_t id = 0; id < bound; ++id) {
        const id_info& var = ids[id];
        if (var.opcode != OP_VARIABLE || var.set == NONE ||
            var.binding == NONE || var.type >= bound)
            continue;
        const id_info& pointer = ids[var.type];
        uint32_t       type    = pointer.type;
        // Arrays of resources: the element decides the kind (DXC flattens
        // them with -fspv-flatten-resource-arrays anyway).
        while (type < bound && (ids[type].opcode == OP_TYPE_ARRAY ||
                                ids[type].opcode == OP_TYPE_RUNTIME_ARRAY))
            type = ids[type].type;
        if (type >= bound)
            continue;
        const id_info& base = ids[type];

        spirv_resource_kind kind{};
        uint32_t            dimensions = 2;
        switch (base.opcode) {
            case OP_TYPE_STRUCT:
                if (var.storage_class == STORAGE_CLASS_STORAGE_BUFFER ||
                    base.buffer_block)
                    kind = spirv_resource_kind::storage_buffer;
                else if (var.storage_class == STORAGE_CLASS_UNIFORM &&
                         base.block)
                    kind = spirv_resource_kind::uniform_buffer;
                else
                    continue;
                break;
            case OP_TYPE_IMAGE:
                kind       = base.image_sampled == IMAGE_SAMPLED_STORAGE
                                 ? spirv_resource_kind::storage_image
                                 : spirv_resource_kind::sampled_image;
                dimensions = base.image_dim == DIM_3D ? 3 : 2;
                break;
            case OP_TYPE_SAMPLER:
                kind = spirv_resource_kind::sampler;
                break;
            case OP_TYPE_SAMPLED_IMAGE:
                kind = spirv_resource_kind::combined_image_sampler;
                if (base.type < bound && ids[base.type].image_dim == DIM_3D)
                    dimensions = 3;
                break;
            default:
                continue;
        }
        if (var.storage_class != STORAGE_CLASS_UNIFORM_CONSTANT &&
            var.storage_class != STORAGE_CLASS_UNIFORM &&
            var.storage_class != STORAGE_CLASS_STORAGE_BUFFER)
            continue;

        // A texture and a sampler sharing a binding are one combined slot.
        bool merged = false;
        for (uint32_t i = 0; i < out.binding_count; ++i) {
            spirv_binding& existing = out.bindings[i];
            if (existing.set != var.set || existing.binding != var.binding)
                continue;
            const bool image_and_sampler =
                (existing.kind == spirv_resource_kind::sampled_image &&
                 kind == spirv_resource_kind::sampler) ||
                (existing.kind == spirv_resource_kind::sampler &&
                 kind == spirv_resource_kind::sampled_image);
            if (image_and_sampler)
                existing.kind = spirv_resource_kind::combined_image_sampler;
            // The sampler half carries no dimension; keep the image's.
            if (kind == spirv_resource_kind::sampled_image)
                existing.dimensions = dimensions;
            merged = true;
            break;
        }
        if (merged)
            continue;
        if (out.binding_count >= SPIRV_MAX_BINDINGS)
            return false;
        out.bindings[out.binding_count++] = {var.set, var.binding, kind,
                                             dimensions};
    }

    std::sort(out.bindings, out.bindings + out.binding_count,
              [](const spirv_binding& a, const spirv_binding& b) {
                  return a.set != b.set ? a.set < b.set : a.binding < b.binding;
              });
    return out.stage != spirv_stage::unknown;
}

}  // namespace lumi
