#pragma once

#include "assets/assets.hpp"
#include "sim/world.hpp"

namespace lumi {

// Builds the test level: a floor, a backdrop skyline, solid ledges, a lamp,
// the player (with the hero sprite when it loads) and a particle showcase.
// Loads the textures and particle effects it needs into `asset_store`. The
// level is plain spawn calls - the place to edit, or to copy when making
// another level.
void spawn_demo_level(world& w, assets& asset_store);

}  // namespace lumi
