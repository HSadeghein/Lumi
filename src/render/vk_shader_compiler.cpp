// HLSL to SPIR-V through Slang (the Vulkan SDK's slang.dll), and the
// on-disk SPIR-V cache in get_shader_cache_dir().
//
// A cache entry is one file per (shader file, entry point, stage). It
// records the hash of every file the compile read - the shader and each
// header it #included, found by giving Slang a file system that watches
// every load - and the hash of the compiler version and options. At startup
// an entry is used when all of those still match, so a cold start compiles
// every shader once and every later start compiles only what changed. Hot
// reload (Y) goes through the same path.

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include <slang/slang-com-ptr.h>
#include <slang/slang.h>

#include "core/hash.hpp"
#include "core/log.hpp"
#include "core/shader_cache_entry.hpp"
#include "platform/platform.hpp"
#include "render/vk_internal.hpp"

namespace lumi {

namespace {

// SPIR-V 1.6, the version Vulkan 1.3 guarantees (the bindless heap's runtime
// arrays need nothing newer).
constexpr const char* SPIRV_PROFILE = "spirv_1_6";
// Bump when the options in make_session change: it invalidates every cache
// entry.
constexpr uint32_t OPTIONS_VERSION = 1;

bool read_file(const std::filesystem::path& path, std::vector<uint8_t>& bytes)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;
    bytes.assign(std::istreambuf_iterator<char>(file),
                 std::istreambuf_iterator<char>());
    return true;
}

uint64_t hash_file_bytes(const std::vector<uint8_t>& bytes)
{
    return hash_bytes(bytes.data(), bytes.size());
}

SlangStage slang_stage(gpu_shader_stage stage)
{
    switch (stage) {
        case gpu_shader_stage::vertex:
            return SLANG_STAGE_VERTEX;
        case gpu_shader_stage::fragment:
            return SLANG_STAGE_FRAGMENT;
        case gpu_shader_stage::compute:
            return SLANG_STAGE_COMPUTE;
    }
    return SLANG_STAGE_COMPUTE;
}

const char* stage_tag(gpu_shader_stage stage)
{
    switch (stage) {
        case gpu_shader_stage::vertex:
            return "vs";
        case gpu_shader_stage::fragment:
            return "ps";
        case gpu_shader_stage::compute:
            return "cs";
    }
    return "cs";
}

// Slang's diagnostics, which can be long: written whole, minus the newline
// they end with.
void log_diagnostics(ISlangBlob* diagnostics, log_level level)
{
    if (!diagnostics)
        return;
    std::string_view text(
        static_cast<const char*>(diagnostics->getBufferPointer()),
        diagnostics->getBufferSize());
    while (!text.empty() &&
           (text.back() == '\n' || text.back() == '\r' || text.back() == '\0'))
        text.remove_suffix(1);
    if (!text.empty())
        log_write(level, text);
}

// The file system a compile reads through: every #include Slang resolves
// lands here, and each file it finds is recorded with the hash of its bytes,
// which is what the cache entry depends on.
class recording_file_system final : public ISlangFileSystem {
   public:
    explicit recording_file_system(
        std::vector<shader_cache_dependency>& dependencies)
        : m_dependencies(dependencies)
    {}

    // Only std::bad_alloc can escape; the engine uses no exceptions, so that
    // ends the process either way.
    // NOLINTNEXTLINE(bugprone-exception-escape)
    SLANG_NO_THROW SlangResult SLANG_MCALL loadFile(char const*  path,
                                                    ISlangBlob** out) override
    {
        *out = nullptr;
        std::vector<uint8_t> bytes;
        if (!read_file(std::filesystem::path(path), bytes))
            return SLANG_E_NOT_FOUND;  // Slang tries the next search path
        bool seen = false;
        for (const shader_cache_dependency& d : m_dependencies)
            seen = seen || d.path == path;
        if (!seen)
            m_dependencies.push_back({path, hash_file_bytes(bytes)});
        // slang_createBlob refuses zero bytes; an empty header reads as one
        // blank line, which compiles the same.
        if (bytes.empty())
            bytes.push_back('\n');
        *out = slang_createBlob(bytes.data(), bytes.size());
        return *out ? SLANG_OK : SLANG_FAIL;
    }

    // Lives on the stack for one compile, past the session that uses it:
    // reference counting is a formality.
    SLANG_NO_THROW SlangResult SLANG_MCALL
    queryInterface(SlangUUID const& id, void** object) override
    {
        *object = castAs(id);
        return *object ? SLANG_OK : SLANG_E_NO_INTERFACE;
    }
    SLANG_NO_THROW uint32_t SLANG_MCALL addRef() override { return 1; }
    SLANG_NO_THROW uint32_t SLANG_MCALL release() override { return 1; }
    SLANG_NO_THROW void* SLANG_MCALL    castAs(const SlangUUID& id) override
    {
        if (id == ISlangFileSystem::getTypeGuid() ||
            id == ISlangCastable::getTypeGuid() ||
            id == ISlangUnknown::getTypeGuid())
            return static_cast<ISlangFileSystem*>(this);
        return nullptr;
    }

   private:
    std::vector<shader_cache_dependency>& m_dependencies;
};

}  // namespace

// The Slang global session, created once (it loads Slang's core module,
// the slow part), and what makes a cache entry valid.
struct shader_compiler {
    Slang::ComPtr<slang::IGlobalSession> global;
    SlangProfileID                       profile = SLANG_PROFILE_UNKNOWN;
    // Hash of Slang's build tag and the options every compile shares.
    uint64_t              options_hash = 0;
    std::filesystem::path cache_dir;
};

shader_compiler* create_shader_compiler()
{
    auto                   compiler = std::make_unique<shader_compiler>();
    SlangGlobalSessionDesc desc     = {};
    if (SLANG_FAILED(
            slang::createGlobalSession(&desc, compiler->global.writeRef()))) {
        log_error(
            "slang::createGlobalSession failed: are slang.dll and "
            "slang-compiler.dll next to the executable?");
        return nullptr;
    }
    compiler->profile = compiler->global->findProfile(SPIRV_PROFILE);
    if (compiler->profile == SLANG_PROFILE_UNKNOWN) {
        log_error("Slang does not know the profile '{}'", SPIRV_PROFILE);
        return nullptr;
    }

    // A different Slang build may produce different SPIR-V for the same
    // source, so its build tag is part of every entry's key.
    const std::string_view tag  = compiler->global->getBuildTagString();
    uint64_t               hash = hash_bytes(tag.data(), tag.size());
    hash = hash_bytes(&OPTIONS_VERSION, sizeof(OPTIONS_VERSION), hash);
    compiler->options_hash = hash;
    compiler->cache_dir    = get_shader_cache_dir();

    std::error_code error;
    std::filesystem::create_directories(compiler->cache_dir, error);
    log_info("shaders: Slang {}, SPIR-V cache in '{}'", tag,
             compiler->cache_dir.string().c_str());
    return compiler.release();
}

void destroy_shader_compiler(shader_compiler* compiler)
{
    delete compiler;
}

namespace {

// The cached SPIR-V for this compile, when every file it depends on still
// hashes the same.
bool load_cached(const shader_compiler&       compiler,
                 const std::filesystem::path& file,
                 std::vector<uint32_t>&       spirv)
{
    std::vector<uint8_t> bytes;
    if (!read_file(file, bytes))
        return false;
    shader_cache_entry entry;
    if (!decode_shader_cache_entry(bytes.data(), bytes.size(), entry) ||
        entry.options_hash != compiler.options_hash)
        return false;
    std::vector<uint8_t> source;
    for (const shader_cache_dependency& dependency : entry.dependencies)
        if (!read_file(dependency.path, source) ||
            hash_file_bytes(source) != dependency.hash)
            return false;
    spirv = std::move(entry.spirv);
    return true;
}

void store_cached(const shader_compiler&               compiler,
                  const std::filesystem::path&         file,
                  std::vector<shader_cache_dependency> dependencies,
                  const std::vector<uint32_t>&         spirv)
{
    shader_cache_entry entry;
    entry.options_hash               = compiler.options_hash;
    entry.dependencies               = std::move(dependencies);
    entry.spirv                      = spirv;
    const std::vector<uint8_t> bytes = encode_shader_cache_entry(entry);
    std::ofstream              out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
}

// A session for one compile. Slang caches every module a session loads, so
// a fresh one per compile is what makes a hot reload see edited files; the
// global session, the expensive part, is shared.
//
// The options, and why: SPIR-V straight from Slang (no GLSL step);
// column-major matrices, which is how float4x4 is stored on the C++ side
// (SessionDesc defaults to row-major); each entry point keeps its own name
// in the module, since the pipelines ask for "vertex_main", not "main"; and
// no warning for overlapping bindings, because aliasing one heap binding
// with several resource types is how the bindless model works
// (shader_shared.h).
Slang::ComPtr<slang::ISession> make_session(const shader_compiler& compiler,
                                            ISlangFileSystem&      files,
                                            const char*            include_dir)
{
    slang::CompilerOptionEntry options[] = {
        {.name  = slang::CompilerOptionName::VulkanUseEntryPointName,
         .value = {.intValue0 = 1}},
        {.name  = slang::CompilerOptionName::DisableWarning,
         .value = {.kind         = slang::CompilerOptionValueKind::String,
                   .stringValue0 = "39001"}},
    };
    const slang::TargetDesc target = {
        .format  = SLANG_SPIRV,
        .profile = compiler.profile,
    };
    const slang::SessionDesc desc = {
        .targets                  = &target,
        .targetCount              = 1,
        .defaultMatrixLayoutMode  = SLANG_MATRIX_LAYOUT_COLUMN_MAJOR,
        .searchPaths              = &include_dir,
        .searchPathCount          = 1,
        .fileSystem               = &files,
        .compilerOptionEntries    = options,
        .compilerOptionEntryCount = static_cast<uint32_t>(std::size(options)),
    };
    Slang::ComPtr<slang::ISession> session;
    if (SLANG_FAILED(compiler.global->createSession(desc, session.writeRef())))
        return {};
    return session;
}

}  // namespace

bool compile_hlsl_to_spirv(shader_compiler& compiler, const char* file_name,
                           const char* entry_point, gpu_shader_stage stage,
                           std::vector<uint32_t>& spirv, bool& from_cache)
{
    from_cache = false;
    const std::filesystem::path source_path =
        std::filesystem::path(get_shader_dir()) / file_name;
    // Shaders sit in folders ("smoke/render/march.hlsl"); the cache is one flat
    // directory, so the folders become part of the name.
    char cache_name[256];
    std::snprintf(cache_name, sizeof(cache_name), "%s.%s.%s.spv", file_name,
                  entry_point, stage_tag(stage));
    for (char* c = cache_name; *c; ++c)
        if (*c == '/' || *c == '\\')
            *c = '.';
    const std::filesystem::path cache_path = compiler.cache_dir / cache_name;

    if (load_cached(compiler, cache_path, spirv)) {
        from_cache = true;
        return true;
    }

    std::vector<uint8_t> source;
    if (!read_file(source_path, source)) {
        log_error("Failed to open shader '{}'", source_path.string().c_str());
        return false;
    }
    // Logged per file rather than per pipeline so a reload shows exactly
    // which shaders were recompiled, and a compile error is preceded by the
    // name of the file that produced it.
    log_info("Compiling shader '{}' ({})", file_name, entry_point);

    std::vector<shader_cache_dependency> dependencies;
    const std::string                    path = source_path.string();
    dependencies.push_back({path, hash_file_bytes(source)});
    // Declared before the session, which reads through it: destroyed after.
    recording_file_system          files(dependencies);
    const std::string              include_dir = get_shader_include_dir();
    Slang::ComPtr<slang::ISession> session =
        make_session(compiler, files, include_dir.c_str());
    if (!session) {
        log_error("{}: Slang could not create a session", file_name);
        return false;
    }

    // The source's own path names it in diagnostics and is where quoted
    // #includes are looked for first; the shared headers come from the
    // include directory.
    const std::string             text(source.begin(), source.end());
    Slang::ComPtr<ISlangBlob>     diagnostics;
    Slang::ComPtr<slang::IModule> module(session->loadModuleFromSourceString(
        file_name, path.c_str(), text.c_str(), diagnostics.writeRef()));
    log_diagnostics(diagnostics,
                    module ? log_level::warning : log_level::error);
    Slang::ComPtr<slang::IEntryPoint> entry;
    if (module) {
        diagnostics.setNull();
        module->findAndCheckEntryPoint(entry_point, slang_stage(stage),
                                       entry.writeRef(),
                                       diagnostics.writeRef());
        log_diagnostics(diagnostics,
                        entry ? log_level::warning : log_level::error);
    }
    Slang::ComPtr<slang::IComponentType> linked;
    Slang::ComPtr<ISlangBlob>            code;
    if (entry) {
        slang::IComponentType*               parts[] = {module, entry};
        Slang::ComPtr<slang::IComponentType> program;
        diagnostics.setNull();
        if (SLANG_SUCCEEDED(session->createCompositeComponentType(
                parts, static_cast<SlangInt>(std::size(parts)),
                program.writeRef(), diagnostics.writeRef()))) {
            log_diagnostics(diagnostics, log_level::warning);
            diagnostics.setNull();
            program->link(linked.writeRef(), diagnostics.writeRef());
        }
        log_diagnostics(diagnostics,
                        linked ? log_level::warning : log_level::error);
    }
    if (linked) {
        diagnostics.setNull();
        linked->getEntryPointCode(0, 0, code.writeRef(),
                                  diagnostics.writeRef());
        log_diagnostics(diagnostics,
                        code ? log_level::warning : log_level::error);
    }
    if (!code) {
        log_error("Shader '{}' ({}) failed to compile", file_name, entry_point);
        return false;
    }
    if (code->getBufferSize() % 4 != 0 || code->getBufferSize() == 0) {
        log_error("{}: Slang produced no SPIR-V", file_name);
        return false;
    }
    const auto* words = static_cast<const uint32_t*>(code->getBufferPointer());
    spirv.assign(words, words + code->getBufferSize() / 4);
    store_cached(compiler, cache_path, std::move(dependencies), spirv);
    return true;
}

}  // namespace lumi
