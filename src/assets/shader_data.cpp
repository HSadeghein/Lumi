#include "assets/shader_data.hpp"

namespace lumi {

shader_data::shader_data(std::vector<uint8_t> bytecode)
    : bytecode_(std::move(bytecode))
{}

const std::vector<uint8_t>& shader_data::bytecode() const { return bytecode_; }

bool shader_data::is_valid() const { return !bytecode_.empty(); }

}  // namespace lumi
