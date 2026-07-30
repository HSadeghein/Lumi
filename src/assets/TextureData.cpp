#include "assets/TextureData.hpp"

namespace assets {

TextureData::TextureData(uint32_t width, uint32_t height, uint8_t channels,
                         std::vector<uint8_t> pixels)
    : m_width(width)
    , m_height(height)
    , m_channels(channels)
    , m_pixels(std::move(pixels))
{}

uint32_t TextureData::Width()    const { return m_width; }
uint32_t TextureData::Height()   const { return m_height; }
uint8_t  TextureData::Channels() const { return m_channels; }

const std::vector<uint8_t>& TextureData::Pixels() const { return m_pixels; }

bool TextureData::IsValid() const { return !m_pixels.empty(); }

}  // namespace assets
