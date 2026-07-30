#include "assets/BufferData.hpp"

namespace assets {

BufferData::BufferData(std::vector<uint8_t> data)
    : m_data(std::move(data))
{}

const std::vector<uint8_t>& BufferData::Data() const { return m_data; }

bool BufferData::IsValid() const { return !m_data.empty(); }

}  // namespace assets
