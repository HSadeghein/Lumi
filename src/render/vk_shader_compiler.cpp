// HLSL to SPIR-V through DXC (the Vulkan SDK's dxcompiler.dll), and the
// on-disk SPIR-V cache in get_shader_cache_dir().
//
// A cache entry is one file per (shader file, entry point, stage). It
// records the hash of every file the compile read - the shader and each
// header it #included, found by watching DXC's include callbacks - and the
// hash of the compiler version and options. At startup an entry is used when
// all of those still match, so a cold start compiles every shader once and
// every later start compiles only what changed. Hot reload (Y) goes through
// the same path.

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include <SDL3/SDL.h>

// The full windows.h, not the lean one: dxcapi.h needs COM (IUnknown, BSTR).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <dxc/dxcapi.h>

#include "core/hash.hpp"
#include "core/log.hpp"
#include "core/shader_cache_entry.hpp"
#include "platform/platform.hpp"
#include "render/vk_internal.hpp"

namespace lumi {

namespace {

// The arguments every compile shares, and why: SPIR-V for Vulkan 1.3 (the
// bindless heap's runtime arrays), and every interface variable kept, so a
// vertex stage's outputs always match what its fragment stage reads. Unused
// resources are dropped: the heap's layout is fixed, not reflected.
constexpr const wchar_t* COMMON_ARGUMENTS[] = {
    L"-spirv",
    L"-fspv-target-env=vulkan1.3",
    L"-fspv-preserve-interface",
};
// Bump when the arguments above change: it invalidates every cache entry.
constexpr uint32_t ARGUMENTS_VERSION = 2;

// A COM reference released when it goes out of scope.
template <typename T>
class com_ptr {
   public:
    com_ptr()                          = default;
    com_ptr(const com_ptr&)            = delete;
    com_ptr& operator=(const com_ptr&) = delete;
    com_ptr(com_ptr&& other) noexcept
        : m_ptr(std::exchange(other.m_ptr, nullptr))
    {}
    com_ptr& operator=(com_ptr&& other) noexcept
    {
        if (this != &other) {
            reset();
            m_ptr = std::exchange(other.m_ptr, nullptr);
        }
        return *this;
    }
    ~com_ptr() { reset(); }
    void reset()
    {
        if (m_ptr)
            m_ptr->Release();
        m_ptr = nullptr;
    }
    T*  get() const { return m_ptr; }
    T*  operator->() const { return m_ptr; }
    T** put()
    {
        reset();
        return &m_ptr;
    }
    explicit operator bool() const { return m_ptr != nullptr; }

   private:
    T* m_ptr = nullptr;
};

std::wstring widen(const std::string& text)
{
    if (text.empty())
        return {};
    const int length = MultiByteToWideChar(
        CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                        wide.data(), length);
    return wide;
}

std::string narrow(const wchar_t* text)
{
    const int length =
        WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(std::max(length - 1, 0)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), length, nullptr,
                        nullptr);
    return out;
}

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

const wchar_t* target_profile(gpu_shader_stage stage)
{
    switch (stage) {
        case gpu_shader_stage::vertex:
            return L"vs_6_0";
        case gpu_shader_stage::fragment:
            return L"ps_6_0";
        case gpu_shader_stage::compute:
            return L"cs_6_0";
    }
    return L"cs_6_0";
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

// DXC's include callback: loads each #include through DXC's default
// handler and records the file and the hash of its bytes, which is what the
// cache entry depends on.
class recording_include_handler final : public IDxcIncludeHandler {
   public:
    recording_include_handler(
        IDxcUtils* utils, std::vector<shader_cache_dependency>& dependencies)
        : m_utils(utils), m_dependencies(dependencies)
    {}

    HRESULT STDMETHODCALLTYPE LoadSource(LPCWSTR    filename,
                                         IDxcBlob** include_source) override
    {
        const std::string    path = narrow(filename);
        std::vector<uint8_t> bytes;
        if (!read_file(std::filesystem::path(filename), bytes)) {
            *include_source = nullptr;
            return E_FAIL;  // DXC tries the next include directory
        }
        IDxcBlobEncoding* blob   = nullptr;
        const HRESULT     result = m_utils->CreateBlob(
            bytes.data(), static_cast<UINT32>(bytes.size()), CP_UTF8, &blob);
        if (FAILED(result))
            return result;
        bool seen = false;
        for (const shader_cache_dependency& d : m_dependencies)
            seen = seen || d.path == path;
        if (!seen)
            m_dependencies.push_back({path, hash_file_bytes(bytes)});
        *include_source = blob;
        return S_OK;
    }

    // Lives on the stack for one compile: reference counting is a formality.
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** object) override
    {
        if (id == __uuidof(IDxcIncludeHandler) || id == __uuidof(IUnknown)) {
            *object = static_cast<IDxcIncludeHandler*>(this);
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }

   private:
    IDxcUtils*                            m_utils;
    std::vector<shader_cache_dependency>& m_dependencies;
};

}  // namespace

// The DXC instances, loaded once, and what makes a cache entry valid.
struct shader_compiler {
    com_ptr<IDxcUtils>     utils;
    com_ptr<IDxcCompiler3> compiler;
    // Hash of the compiler's version and the arguments every compile
    // shares.
    uint64_t              options_hash = 0;
    std::filesystem::path cache_dir;
};

shader_compiler* create_shader_compiler()
{
    auto compiler = std::make_unique<shader_compiler>();
    if (FAILED(DxcCreateInstance(CLSID_DxcUtils,
                                 IID_PPV_ARGS(compiler->utils.put()))) ||
        FAILED(DxcCreateInstance(CLSID_DxcCompiler,
                                 IID_PPV_ARGS(compiler->compiler.put())))) {
        log_error(
            "DxcCreateInstance failed: is dxcompiler.dll next to "
            "the executable?");
        return nullptr;
    }

    // A different DXC build may produce different SPIR-V for the same
    // source, so its version is part of every entry's key.
    uint32_t                 major = 0, minor = 0;
    com_ptr<IDxcVersionInfo> version;
    if (SUCCEEDED(
            compiler->compiler->QueryInterface(IID_PPV_ARGS(version.put()))))
        version->GetVersion(&major, &minor);
    uint64_t hash = hash_bytes(&major, sizeof(major));
    hash          = hash_bytes(&minor, sizeof(minor), hash);
    hash = hash_bytes(&ARGUMENTS_VERSION, sizeof(ARGUMENTS_VERSION), hash);
    for (const wchar_t* argument : COMMON_ARGUMENTS)
        hash = hash_bytes(argument, wcslen(argument) * sizeof(wchar_t), hash);
    compiler->options_hash = hash;
    compiler->cache_dir    = get_shader_cache_dir();

    std::error_code error;
    std::filesystem::create_directories(compiler->cache_dir, error);
    log_info("shaders: DXC {}.{}, SPIR-V cache in '{}'", major, minor,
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
    dependencies.push_back({source_path.string(), hash_file_bytes(source)});
    recording_include_handler includes(compiler.utils.get(), dependencies);

    // Passed as the bare file name, as SDL_shadercross did: DXC treats it as
    // the source's own location when resolving quoted #includes, and the
    // shared headers are meant to come from the include directory.
    const std::wstring          entry       = widen(entry_point);
    const std::wstring          include_dir = widen(get_shader_include_dir());
    const std::wstring          name        = widen(file_name);
    std::vector<const wchar_t*> arguments   = {
        name.c_str(),          L"-E", entry.c_str(),       L"-T",
        target_profile(stage), L"-I", include_dir.c_str(),
    };
    arguments.insert(arguments.end(), std::begin(COMMON_ARGUMENTS),
                     std::end(COMMON_ARGUMENTS));

    const DxcBuffer     buffer{source.data(), source.size(), DXC_CP_UTF8};
    com_ptr<IDxcResult> result;
    if (FAILED(compiler.compiler->Compile(
            &buffer, arguments.data(), static_cast<UINT32>(arguments.size()),
            &includes, IID_PPV_ARGS(result.put())))) {
        log_error("{}: DXC did not run", file_name);
        return false;
    }

    com_ptr<IDxcBlobUtf8> errors;
    result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(errors.put()), nullptr);
    HRESULT status = E_FAIL;
    result->GetStatus(&status);
    if (errors && errors->GetStringLength() > 0) {
        // DXC's own diagnostics, which can be long: written whole, minus the
        // newline it ends with.
        std::string_view diagnostics(errors->GetStringPointer(),
                                     errors->GetStringLength());
        while (!diagnostics.empty() &&
               (diagnostics.back() == '\n' || diagnostics.back() == '\r'))
            diagnostics.remove_suffix(1);
        log_write(FAILED(status) ? log_level::error : log_level::warning,
                  diagnostics);
    }
    if (FAILED(status)) {
        log_error("Shader '{}' ({}) failed to compile", file_name, entry_point);
        return false;
    }

    com_ptr<IDxcBlob> object;
    result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(object.put()), nullptr);
    if (!object || object->GetBufferSize() % 4 != 0 ||
        object->GetBufferSize() == 0) {
        log_error("{}: DXC produced no SPIR-V", file_name);
        return false;
    }
    const auto* words =
        static_cast<const uint32_t*>(object->GetBufferPointer());
    spirv.assign(words, words + object->GetBufferSize() / 4);
    store_cached(compiler, cache_path, std::move(dependencies), spirv);
    return true;
}

}  // namespace lumi
