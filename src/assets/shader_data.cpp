#include "assets/shader_data.hpp"

namespace lumi {

shader_data::shader_data(std::vector<uint8_t> bytecode)
    : m_bytecode(std::move(bytecode))
{}

const std::vector<uint8_t>& shader_data::bytecode() const
{
    return m_bytecode;
}

bool shader_data::is_valid() const
{
    return !m_bytecode.empty();
}

}  // namespace lumi
