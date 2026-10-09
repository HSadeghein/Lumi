// Prefab files: the text format, its errors, and the files shipped in
// assets/prefabs.
#include <doctest.h>

#include <filesystem>
#include <string>

#include "sim/component_fields.hpp"
#include "sim/prefab_io.hpp"
#include "sim/world.hpp"

using namespace lumi;

namespace {

// Two loaded textures, "hero" (handle 0) and "crate" (handle 1).
prefab_asset_names test_names()
{
    static const std::string TEXTURE_NAMES[] = {"hero", "crate"};
    return {TEXTURE_NAMES, {}};
}

// Parses `text`, failing the test with the parser's message if it does not.
prefab parse(std::string_view text)
{
    std::string                 error;
    const std::optional<prefab> p = read_prefab_text(text, test_names(), error);
    INFO(error);
    REQUIRE(p.has_value());
    return *p;
}

// The parser's error for `text`, which must not parse.
std::string parse_error(std::string_view text)
{
    std::string error;
    CHECK_FALSE(read_prefab_text(text, test_names(), error).has_value());
    return error;
}

}  // namespace

TEST_CASE("every component has a field table under its own name")
{
    for (uint32_t i = 0; i < COMPONENT_COUNT; ++i) {
        const auto            id   = static_cast<component_id>(i);
        const component_info& info = get_component_info(id);
        CHECK(find_component(info.name) == id);
    }
    CHECK(static_cast<uint32_t>(find_component("nope")) == COMPONENT_COUNT);
}

TEST_CASE("a prefab file reads components, fields, enums and assets")
{
    const prefab p = parse(R"(
# comment line
transform
    size = 10 20 30   # trailing comment
box_sprite
    color = 0.5 0.25 0 1
    material = pixel_art
sprite
    texture = crate
    flip_x = true
sprite_animation
    clip = 2 1 4 12.5 false
player_tag
light
    type = point
)");

    CHECK(prefab_has<transform>(p));
    CHECK(p.transform_value.size.y == 20.0f);
    CHECK(p.box_sprite_value.color.y == 0.25f);
    CHECK(p.box_sprite_value.material == surface_material::pixel_art);
    CHECK(p.sprite_value.texture.index == 1);
    CHECK(p.sprite_value.flip_x);
    // Fields not written keep their defaults.
    CHECK(p.sprite_value.size.x == 1.0f);
    CHECK(p.sprite_animation_value.clip.row == 2);
    CHECK(p.sprite_animation_value.clip.fps == 12.5f);
    CHECK_FALSE(p.sprite_animation_value.clip.loop);
    CHECK(prefab_has<player_tag>(p));
    // Enum names match regardless of case ("Point" in the table).
    CHECK(prefab_has<light>(p));
    CHECK_FALSE(prefab_has<collider>(p));
}

TEST_CASE("writing then reading a prefab gives the same prefab")
{
    prefab p = make_player_prefab({32.0f, 56.0f, 48.0f}, {0.1f, 0.2f, 0.3f, 1});
    prefab_set<sprite>(p).texture            = texture_handle{0};
    prefab_set<light>(p).range               = 123.25f;
    prefab_set<player_animation_set>(p).run  = {.row = 2, .frame_count = 8};
    prefab_set<sprite_animation>(p).clip.fps = 7.0f;
    prefab_set<mesh_sprite>(p);  // invalid handle: written as `none`

    const std::string text = write_prefab_text(p, test_names());
    const prefab      back = parse(text);

    CHECK(back.present == p.present);
    CHECK(write_prefab_text(back, test_names()) == text);
    CHECK(back.box_sprite_value.color.y == 0.2f);
    CHECK(back.light_value.range == 123.25f);
    CHECK(back.sprite_value.texture.index == 0);
    CHECK_FALSE(back.mesh_sprite_value.mesh.valid());
    CHECK(back.player_animation_set_value.run.frame_count == 8);
}

TEST_CASE("prefab file errors name the line and the problem")
{
    CHECK(parse_error("transform\n  size = 1 2\n").find("line 2") !=
          std::string::npos);
    CHECK(parse_error("transfrom\n").find("unknown component") !=
          std::string::npos);
    CHECK(parse_error("transform\n  colour = 1 1 1\n").find("no field") !=
          std::string::npos);
    CHECK(parse_error("size = 1 1 1\n").find("before any component") !=
          std::string::npos);
    CHECK(parse_error("collider\n  solid = yes\n").find("true or false") !=
          std::string::npos);
    CHECK(parse_error("box_sprite\n  material = shiny\n")
              .find("surface material") != std::string::npos);
    CHECK(parse_error("sprite\n  texture = missing\n").find("missing") !=
          std::string::npos);
    CHECK(parse_error("transform\n  size = 1 x 3\n").find("not a number") !=
          std::string::npos);
}

TEST_CASE("every prefab shipped in assets/prefabs loads and spawns")
{
    namespace fs        = std::filesystem;
    const fs::path root = LUMI_PREFAB_SOURCE_DIR;
    REQUIRE(fs::is_directory(root));

    int count = 0;
    for (const auto& item : fs::recursive_directory_iterator(root)) {
        if (item.path().extension() != PREFAB_EXTENSION)
            continue;
        ++count;
        std::string error;
        // Shipped prefabs may only name textures the demo level loads.
        const std::optional<prefab> p =
            load_prefab_file(item.path(), test_names(), error);
        INFO(item.path().string(), ": ", error);
        REQUIRE(p.has_value());

        world              w;
        const entt::entity e = spawn_prefab(w, *p, {0, 0, 0});
        CHECK(w.registry.valid(e));
    }
    CHECK(count > 0);
}
