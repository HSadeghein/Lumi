#pragma once

#include <cstdint>
#include <vector>

namespace assets {

class BufferData {
   public:
    BufferData() = default;
    explicit BufferData(std::vector<uint8_t> data);
    ~BufferData() = default;

    BufferData(const BufferData&)            = delete;
    BufferData& operator=(const BufferData&) = delete;
    BufferData(BufferData&&)                 = default;
    BufferData& operator=(BufferData&&)      = default;

    const std::vector<uint8_t>& Data() const;
    bool IsValid() const;

   private:
    std::vector<uint8_t> m_data;
};

}  // namespace assets
