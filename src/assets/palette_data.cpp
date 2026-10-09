#include "assets/palette_data.hpp"

#include <cstdio>

namespace lumi {

namespace {

// Value of one hex digit, or -1 if `c` is not one.
int hex_digit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

std::string_view trim(std::string_view s)
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
        s.remove_prefix(1);
    while (!s.empty() &&
           (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
        s.remove_suffix(1);
    return s;
}

}  // namespace

std::optional<palette_data> palette_data::parse_hex(std::string_view text)
{
    palette_data palette;
    uint32_t     line_number = 0;

    while (!text.empty()) {
        const size_t     end  = text.find('\n');
        std::string_view line = trim(text.substr(0, end));
        text.remove_prefix(end == std::string_view::npos ? text.size()
                                                         : end + 1);
        ++line_number;

        if (line.empty() || line.front() == ';')
            continue;
        if (line.front() == '#')
            line.remove_prefix(1);

        int  digits[6] = {};
        bool ok        = line.size() == 6;
        for (size_t i = 0; ok && i < 6; ++i)
            ok = (digits[i] = hex_digit(line[i])) >= 0;
        if (!ok) {
            fprintf(stderr, "palette: line %u is not an RRGGBB colour\n",
                    line_number);
            return std::nullopt;
        }
        if (palette.m_count >= MAX_PALETTE_COLORS) {
            fprintf(stderr, "palette: more than %u colours\n",
                    MAX_PALETTE_COLORS);
            return std::nullopt;
        }

        palette.m_colors[palette.m_count++] = {
            static_cast<float>(digits[0] * 16 + digits[1]) / 255.0f,
            static_cast<float>(digits[2] * 16 + digits[3]) / 255.0f,
            static_cast<float>(digits[4] * 16 + digits[5]) / 255.0f};
    }

    if (palette.m_count == 0) {
        fprintf(stderr, "palette: no colours\n");
        return std::nullopt;
    }
    return palette;
}

}  // namespace lumi
