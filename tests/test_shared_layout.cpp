// Compile-time checks on the structs src/shared/ declares for both C++ and
// HLSL. HLSL packs constant and structured buffers in 16-byte rows; a struct
// whose C++ size is not a whole number of rows will read shifted data on the
// GPU with no error anywhere. Adding a shared struct means adding it here.
#include <doctest.h>

#include <type_traits>

#include "shared/camera_constants.h"
#include "shared/composite_constants.h"
#include "shared/light_constants.h"
#include "shared/object_constants.h"
#include "shared/particle_constants.h"
#include "shared/pixel_art.h"
#include "shared/post_constants.h"
#include "shared/shader_shared.h"
#include "shared/shadow_constants.h"
#include "shared/smoke_constants.h"
#include "shared/sprite_constants.h"

namespace {

template <typename T>
constexpr bool GPU_LAYOUT_OK =
    std::is_trivially_copyable_v<T> && sizeof(T) % 16 == 0;

static_assert(GPU_LAYOUT_OK<camera_constants>);
static_assert(GPU_LAYOUT_OK<composite_constants>);
static_assert(GPU_LAYOUT_OK<gpu_light>);
static_assert(GPU_LAYOUT_OK<object_constants>);
static_assert(GPU_LAYOUT_OK<pixel_art_constants>);
static_assert(GPU_LAYOUT_OK<post_constants>);
static_assert(GPU_LAYOUT_OK<palette_constants>);
static_assert(GPU_LAYOUT_OK<sprite_instance>);
static_assert(GPU_LAYOUT_OK<sprite_batch_constants>);
static_assert(GPU_LAYOUT_OK<shadow_pass_constants>);
static_assert(GPU_LAYOUT_OK<shadow_constants>);
static_assert(GPU_LAYOUT_OK<gpu_particle>);
static_assert(GPU_LAYOUT_OK<gpu_particle_render>);
static_assert(GPU_LAYOUT_OK<gpu_effect_params>);
static_assert(GPU_LAYOUT_OK<gpu_spawn_batch>);
static_assert(GPU_LAYOUT_OK<gpu_particle_event>);
static_assert(GPU_LAYOUT_OK<gpu_force_field>);
static_assert(GPU_LAYOUT_OK<particle_frame_constants>);
static_assert(GPU_LAYOUT_OK<particle_resolve_constants>);
static_assert(GPU_LAYOUT_OK<particle_sort_constants>);
static_assert(GPU_LAYOUT_OK<particle_light_constants>);
static_assert(GPU_LAYOUT_OK<particle_draw_constants>);
static_assert(GPU_LAYOUT_OK<gpu_smoke_obstacle>);
static_assert(GPU_LAYOUT_OK<gpu_smoke_impulse>);
static_assert(GPU_LAYOUT_OK<gpu_smoke_carve>);
static_assert(GPU_LAYOUT_OK<smoke_step_constants>);
static_assert(GPU_LAYOUT_OK<smoke_light_constants>);
static_assert(GPU_LAYOUT_OK<smoke_march_constants>);
static_assert(GPU_LAYOUT_OK<smoke_resolve_constants>);
static_assert(GPU_LAYOUT_OK<smoke_volume_constants>);
static_assert(GPU_LAYOUT_OK<gpu_stage_bindings>);
static_assert(GPU_LAYOUT_OK<gpu_bindless_push>);
// The table slots the bind_* calls fill, four to a row.
static_assert(sizeof(gpu_stage_bindings) ==
              16 * (BINDLESS_UNIFORM_SLOTS / 4 +
                    2 * (BINDLESS_TEXTURE_SLOTS / 4) +
                    2 * (BINDLESS_BUFFER_SLOTS / 4) +
                    BINDLESS_STORAGE_TEXTURE_SLOTS / 4));

}  // namespace

TEST_CASE("shared GPU structs are whole 16-byte rows")
{
    // The real checks are the static_asserts above; this case only makes the
    // file show up in the test list.
    CHECK(sizeof(object_constants) % 16 == 0);
}
