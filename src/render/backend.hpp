#pragma once

#include <cstdint>
#include <string>
namespace lumi {
class backend {
   public:
    struct backend_context {
        std::string window_title  = "SDL3 Platformer";
        uint32_t    window_width  = 800;
        uint32_t    window_height = 600;
    };

   public:
    virtual ~backend() = default;

    virtual bool init(backend_context context) = 0;
    virtual void shutdown() = 0;
};
}  // namespace lumi
