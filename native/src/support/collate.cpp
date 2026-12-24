// Domain: native-foundation
#include "support/collate.hpp"

#include <algorithm>
#include <array>
#include <cstdint>

namespace augur {

namespace {

// ICU の root 照合での ASCII の印字文字の順。英字は大文字と小文字で第 1 段の重みが同じ
constexpr std::string_view order =
    " _-,;:!?.'\"()[]{}@*/\\&#%`^+<=>|~$0123456789abcdefghijklmnopqrstuvwxyz";

// UTF-8 の 1 バイトごとの第 1 段の重み。制御文字は空白より前、ASCII 以外はどの英字よりも後ろ
constexpr std::array<int, 256> weights = [] {
    std::array<int, 256> table{};
    for (std::size_t byte = 0; byte < table.size(); ++byte)
        table[byte] = static_cast<int>(byte < 0x80 ? byte : byte + 0x100);
    for (std::size_t i = 0; i < order.size(); ++i) {
        const char c = order[i];
        const int weight = 0x80 + static_cast<int>(i);
        table[static_cast<unsigned char>(c)] = weight;
        if (c >= 'a' && c <= 'z') table[static_cast<unsigned char>(c - 'a' + 'A')] = weight;
    }
    return table;
}();

} // namespace

int locale_compare(std::string_view left, std::string_view right) {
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
