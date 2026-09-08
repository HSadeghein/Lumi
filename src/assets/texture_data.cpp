#include "assets/texture_data.hpp"

namespace lumi {

texture_data::texture_data(uint32_t width, uint32_t height, uint8_t channels,
                           std::vector<uint8_t> pixels)
    : m_width(width),
      m_height(height),
      m_channels(channels),
      m_pixels(std::move(pixels))
{}

uint32_t texture_data::width() const
{
    return m_width;
}
uint32_t texture_data::height() const
{
    return m_height;
}
uint8_t texture_data::channels() const
{
    return m_channels;
}

const std::vector<uint8_t>& texture_data::pixels() const
{
    return m_pixels;
}

bool texture_data::is_valid() const
{
    return !m_pixels.empty();
}

}  // namespace lumi
