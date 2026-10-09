#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include "core/math.hpp"

namespace lumi {

// Most colours one palette may hold. The post pass matches every pixel
// against each of them, so this also bounds that loop. Matches
// POST_MAX_PALETTE_COLORS in shared/post_constants.h.
inline constexpr uint32_t MAX_PALETTE_COLORS = 64;

// A fixed set of colours the post pass can snap the final image to, sRGB as
// authored (0..1 per channel). Fixed-size storage: no heap, copyable.
class palette_data {
   public:
    palette_data() = default;

    // Parses Lospec's .hex format: one RRGGBB per line, '#' optional; blank
    // lines and lines starting with ';' are skipped. Returns empty for a
    // malformed line, no colours, or more than MAX_PALETTE_COLORS.
    [[nodiscard]] static std::optional<palette_data> parse_hex(
        std::string_view text);

    uint32_t      count() const { return m_count; }
    const float3& color(uint32_t index) const { return m_colors[index]; }
    bool          is_valid() const { return m_count > 0; }

   private:
    std::array<float3, MAX_PALETTE_COLORS> m_colors{};
    uint32_t                               m_count = 0;
};

}  // namespace lumi
