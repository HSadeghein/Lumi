#pragma once

#include <cstdint>
#include <vector>

namespace assets {

class TextureData {
   public:
    TextureData() = default;
    TextureData(uint32_t width, uint32_t height, uint8_t channels,
                std::vector<uint8_t> pixels);
    ~TextureData() = default;

    TextureData(const TextureData&)            = delete;
    TextureData& operator=(const TextureData&) = delete;
    TextureData(TextureData&&)                 = default;
    TextureData& operator=(TextureData&&)      = default;

    uint32_t Width()    const;
    uint32_t Height()   const;
    uint8_t  Channels() const;
    const std::vector<uint8_t>& Pixels() const;
    bool IsValid() const;

   private:
    uint32_t             m_width    = 0;
    uint32_t             m_height   = 0;
    uint8_t              m_channels = 0;
    std::vector<uint8_t> m_pixels;
};

}  // namespace assets
