#pragma once

#include <cstdint>
namespace render {
class Backend {
   public:
    struct BackendContext {
        uint32_t windowWidth;
        uint32_t windowHeight;
    };

   public:
    virtual ~Backend() = default;

    virtual bool Init(BackendContext context) = 0;
    virtual void Shutdown() = 0;
};
};  // namespace render