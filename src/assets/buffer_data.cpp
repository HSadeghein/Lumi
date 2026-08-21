#include "assets/buffer_data.hpp"

namespace lumi {

buffer_data::buffer_data(std::vector<uint8_t> data)
    : data_(std::move(data))
{}

const std::vector<uint8_t>& buffer_data::data() const { return data_; }

bool buffer_data::is_valid() const { return !data_.empty(); }

}  // namespace lumi
