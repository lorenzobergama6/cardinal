#pragma once
#include <stdexcept>
#include <string>
#include <string_view>

namespace unicode {
constexpr bool scalar(char32_t c) {
    return c <= 0x10ffff && !(c >= 0xd800 && c <= 0xdfff);
}

// Advance only on success. A malformed sequence never consumes a following ASCII byte.
constexpr char32_t next(std::string_view text, size_t &pos) {
    const auto first = static_cast<unsigned char>(text.at(pos));
    if (first < 0x80) {
        ++pos;
        return first;
    }
    const size_t n = first < 0xe0 ? 2 : first < 0xf0 ? 3 : 4;
    if (first < 0xc2 || first > 0xf4 || text.size() - pos < n)
        throw std::invalid_argument("Invalid UTF-8");
    char32_t c = first & (0x7f >> n);
    for (size_t i = 1; i < n; ++i) {
        auto b = static_cast<unsigned char>(text[pos + i]);
        if ((b & 0xc0) != 0x80)
            throw std::invalid_argument("Invalid UTF-8");
        c = (c << 6) | (b & 63);
    }
    if (!scalar(c) || (n == 3 && c < 0x800) || (n == 4 && c < 0x10000))
        throw std::invalid_argument("Invalid UTF-8");
    pos += n;
    return c;
}

constexpr void append(std::string &out, char32_t c) {
    if (!scalar(c))
        throw std::invalid_argument("Invalid Unicode scalar");
    if (c < 0x80) {
        out += char(c);
        return;
    }
    if (c < 0x800)
        out += char(0xc0 | (c >> 6));
    else {
        if (c < 0x10000)
            out += char(0xe0 | (c >> 12));
        else {
            out += char(0xf0 | (c >> 18));
            out += char(0x80 | ((c >> 12) & 63));
        }
        out += char(0x80 | ((c >> 6) & 63));
    }
    out += char(0x80 | (c & 63));
}

constexpr char32_t pair(char32_t high, char32_t low) {
    if (high < 0xd800 || high > 0xdbff || low < 0xdc00 || low > 0xdfff)
        throw std::invalid_argument("Invalid UTF-16 surrogate pair");
    return 0x10000 + ((high - 0xd800) << 10) + (low - 0xdc00);
}
} // namespace unicode
