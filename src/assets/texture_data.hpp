#pragma once

#include <cstdint>
#include <vector>

namespace lumi {

class texture_data {
   public:
    texture_data() = default;
    texture_data(uint32_t width, uint32_t height, uint8_t channels,
                 std::vector<uint8_t> pixels);
    ~texture_data() = default;

    texture_data(const texture_data&)            = delete;
    texture_data& operator=(const texture_data&) = delete;
    texture_data(texture_data&&)                 = default;
    texture_data& operator=(texture_data&&)      = default;

    uint32_t                    width() const;
    uint32_t                    height() const;
    uint8_t                     channels() const;
    const std::vector<uint8_t>& pixels() const;
    bool                        is_valid() const;

   private:
    uint32_t             m_width    = 0;
    uint32_t             m_height   = 0;
    uint8_t              m_channels = 0;
    std::vector<uint8_t> m_pixels;
};

}  // namespace lumi
