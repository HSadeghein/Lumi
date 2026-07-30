#pragma once

#include <cstdint>
#include <vector>

namespace assets {

class ShaderData {
   public:
    ShaderData() = default;
    explicit ShaderData(std::vector<uint8_t> bytecode);
    ~ShaderData() = default;

    ShaderData(const ShaderData&)            = delete;
    ShaderData& operator=(const ShaderData&) = delete;
    ShaderData(ShaderData&&)                 = default;
    ShaderData& operator=(ShaderData&&)      = default;

    const std::vector<uint8_t>& Bytecode() const;
    bool IsValid() const;

   private:
    std::vector<uint8_t> m_bytecode;
};

}  // namespace assets
