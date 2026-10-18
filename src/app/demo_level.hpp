#pragma once

#include "assets/assets.hpp"
#include "sim/world.hpp"

namespace lumi {

// Loads what the game's content needs into `asset_store` - the hero sheet,
// every particle effect - and registers the prefabs built in code (floor,
// building, ledge, lamp, hero) in w.prefabs. Call once at startup, before
// spawn_demo_level or loading a scene file.
void load_demo_content(world& w, assets& asset_store);

// Builds the test level: a floor, a backdrop skyline, solid ledges, a lamp,
// the player (with the hero sprite when it loads) and a particle showcase.
// The level is plain spawn calls - the place to edit in code. Levels made in
// the editor are scene files instead (sim/scene_io.hpp, --scene).
void spawn_demo_level(world& w, const assets& asset_store);

}  // namespace lumi
