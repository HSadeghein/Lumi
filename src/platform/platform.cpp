#include "platform/platform.hpp"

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
