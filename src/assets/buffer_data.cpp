#include "assets/buffer_data.hpp"

namespace lumi {

buffer_data::buffer_data(std::vector<uint8_t> data) : m_data(std::move(data)) {}

const std::vector<uint8_t>& buffer_data::data() const
{
    return m_data;
}

bool buffer_data::is_valid() const
{
    return !m_data.empty();
}

}  // namespace lumi
