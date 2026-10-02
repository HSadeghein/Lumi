#pragma once

#include <cstdint>
#include <vector>

namespace lumi {

class buffer_data {
   public:
    buffer_data() = default;
    explicit buffer_data(std::vector<uint8_t> data);
    ~buffer_data() = default;

    buffer_data(const buffer_data&)            = delete;
    buffer_data& operator=(const buffer_data&) = delete;
    buffer_data(buffer_data&&)                 = default;
    buffer_data& operator=(buffer_data&&)      = default;

    const std::vector<uint8_t>& data() const;
    bool                        is_valid() const;

   private:
    std::vector<uint8_t> m_data;
};

}  // namespace lumi
