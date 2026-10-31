#include "platform/platform.hpp"

#include <algorithm>
#include <filesystem>

#include <SDL3/SDL.h>

namespace lumi {

namespace {

// Prefers the in-tree directory CMake baked in, so editing a shader takes
// effect on the next reload without a rebuild re-staging it (and a prefab
// saved from the editor lands in the project). Falls back to the staged copy
// next to the executable whenever that path is not there - an installed
// build, or the tree moved since it was compiled.
std::string resolve_shader_dir(const char*        source_dir,
                               const std::string& staged_dir)
{
    std::error_code error;
    if (source_dir && std::filesystem::is_directory(source_dir, error))
        return source_dir;
    return staged_dir;
}

}  // namespace

uint64_t get_ticks_ms()
{
    return SDL_GetTicks();
}

std::string get_base_path()
{
    // SDL owns the returned string; it stays valid for the process lifetime.
    const char* base = SDL_GetBasePath();
    return base ? std::string(base) : std::string();
}

std::string get_shader_dir()
{
    // CMake stages assets/shaders next to the executable as a post-build step.
#ifdef LUMI_SHADER_SOURCE_DIR
    return resolve_shader_dir(LUMI_SHADER_SOURCE_DIR,
                              get_base_path() + "shaders");
#else
    return get_base_path() + "shaders";
#endif
}

std::string get_prefab_dir()
{
#ifdef LUMI_PREFAB_SOURCE_DIR
    return resolve_shader_dir(LUMI_PREFAB_SOURCE_DIR,
                              get_base_path() + "prefabs");
#else
    return get_base_path() + "prefabs";
#endif
}

std::string get_scene_dir()
{
#ifdef LUMI_SCENE_SOURCE_DIR
    return resolve_shader_dir(LUMI_SCENE_SOURCE_DIR,
                              get_base_path() + "scenes");
#else
    return get_base_path() + "scenes";
#endif
}

std::string get_particle_dir()
{
#ifdef LUMI_PARTICLE_SOURCE_DIR
    return resolve_shader_dir(LUMI_PARTICLE_SOURCE_DIR,
                              get_base_path() + "particles");
#else
    return get_base_path() + "particles";
#endif
}

std::string get_input_dir()
{
#ifdef LUMI_INPUT_SOURCE_DIR
    return resolve_shader_dir(LUMI_INPUT_SOURCE_DIR, get_base_path() + "input");
#else
    return get_base_path() + "input";
#endif
}

std::string get_user_bindings_path()
{
    char* pref = SDL_GetPrefPath("lumi", "TestSDL");
    if (!pref)
        return {};
    std::string path = std::string(pref) + "input.bindings";
    SDL_free(pref);
    return path;
}

std::string get_shader_cache_dir()
{
    return get_base_path() + "shader_cache";
}

int64_t get_shader_write_time(const char* file)
{
    std::error_code error;
    const auto      stamp = std::filesystem::last_write_time(
        std::filesystem::path(get_shader_dir()) / file, error);
    return error ? 0 : static_cast<int64_t>(stamp.time_since_epoch().count());
}

int64_t get_shared_header_write_time()
{
    // The whole directory is folded together rather than parsing #include
    // lines: those headers are shared with the C++ side, so editing one
    // changes what the shaders compile to without any .hlsl being touched.
    std::error_code error;
    int64_t         newest = 0;

    std::filesystem::directory_iterator include_dir(get_shader_include_dir(),
                                                    error);
    if (error)
        return 0;

    for (const auto& entry : include_dir) {
        const auto stamp =
            std::filesystem::last_write_time(entry.path(), error);
        if (!error)
            newest = std::max(
                newest, static_cast<int64_t>(stamp.time_since_epoch().count()));
    }
    return newest;
}

std::string get_shader_include_dir()
{
    // CMake stages src/shared here as a post-build step, so shaders resolve
    // their #includes against the same headers the C++ side compiled.
#ifdef LUMI_SHADER_INCLUDE_SOURCE_DIR
    return resolve_shader_dir(LUMI_SHADER_INCLUDE_SOURCE_DIR,
                              get_base_path() + "shaders/include");
#else
    return get_base_path() + "shaders/include";
#endif
}

}  // namespace lumi
