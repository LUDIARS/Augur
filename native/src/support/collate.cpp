#include "support/collate.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <array>
#include <cstdint>

namespace augur {

namespace {

// ICU の root 照合での ASCII の印字文字の順。英字は大文字と小文字で第 1 段の重みが同じ
constexpr std::string_view order =
    " _-,;:!?.'\"()[]{}@*/\\&#%`^+<=>|~$0123456789abcdefghijklmnopqrstuvwxyz";

constexpr std::array<std::uint8_t, 128> weights = [] {
    std::array<std::uint8_t, 128> table{};
    for (std::size_t i = 0; i < order.size(); ++i) {
        const char c = order[i];
        table[static_cast<unsigned char>(c)] = static_cast<std::uint8_t>(i + 1);
        if (c >= 'a' && c <= 'z')
            table[static_cast<unsigned char>(c - 'a' + 'A')] = static_cast<std::uint8_t>(i + 1);
    }
    return table;
}();

bool printable_ascii(std::string_view text) {
    return std::all_of(text.begin(), text.end(), [](char c) { return c >= ' ' && c <= '~'; });
}

} // namespace

int locale_compare(std::string_view left, std::string_view right) {
    if (!printable_ascii(left) || !printable_ascii(right))
        return lapilli::text::js_compare(left, right);
    const std::size_t shared = std::min(left.size(), right.size());
    for (std::size_t i = 0; i < shared; ++i) {
        const int difference = weights[static_cast<unsigned char>(left[i])] -
                               weights[static_cast<unsigned char>(right[i])];
        if (difference != 0) return difference < 0 ? -1 : 1;
    }
    if (left.size() != right.size()) return left.size() < right.size() ? -1 : 1;
    // 第 1 段が同じなら、最初に食い違う文字で小文字が先
    for (std::size_t i = 0; i < shared; ++i)
        if (left[i] != right[i]) return left[i] >= 'a' ? -1 : 1;
    return 0;
}

} // namespace augur
