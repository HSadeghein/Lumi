#include "assets/texture_data.hpp"

namespace lumi {

texture_data::texture_data(uint32_t width, uint32_t height, uint8_t channels,
                           std::vector<uint8_t> pixels)
    : width_(width)
    , height_(height)
    , channels_(channels)
    , pixels_(std::move(pixels))
{}

uint32_t texture_data::width()    const { return width_; }
uint32_t texture_data::height()   const { return height_; }
uint8_t  texture_data::channels() const { return channels_; }

const std::vector<uint8_t>& texture_data::pixels() const { return pixels_; }

bool texture_data::is_valid() const { return !pixels_.empty(); }

}  // namespace lumi
