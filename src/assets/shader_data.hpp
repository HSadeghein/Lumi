#pragma once

#include <cstdint>
#include <vector>

namespace lumi {

class shader_data {
   public:
    shader_data() = default;
    explicit shader_data(std::vector<uint8_t> bytecode);
    ~shader_data() = default;

    shader_data(const shader_data&)            = delete;
    shader_data& operator=(const shader_data&) = delete;
    shader_data(shader_data&&)                 = default;
    shader_data& operator=(shader_data&&)      = default;

    const std::vector<uint8_t>& bytecode() const;
    bool                        is_valid() const;

   private:
    std::vector<uint8_t> m_bytecode;
};

}  // namespace lumi
