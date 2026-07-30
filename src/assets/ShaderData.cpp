#include "assets/ShaderData.hpp"

namespace assets {

ShaderData::ShaderData(std::vector<uint8_t> bytecode)
    : m_bytecode(std::move(bytecode))
{}

const std::vector<uint8_t>& ShaderData::Bytecode() const { return m_bytecode; }

bool ShaderData::IsValid() const { return !m_bytecode.empty(); }

}  // namespace assets
