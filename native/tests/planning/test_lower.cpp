// Domain: test-planning-engine
#include "planning/js_space.hpp"
#include "planning/lower.hpp"
#include "support/ids.hpp"

#include "lapilli/test/check.hpp"
#include "lapilli/text.hpp"

#include <string>

namespace {
std::string utf8(char32_t c) {
    std::u16string units;
    if (c < 0x10000) {
        units += static_cast<char16_t>(c);
    } else {
        units += static_cast<char16_t>(0xd800 + ((c - 0x10000) >> 10));
        units += static_cast<char16_t>(0xdc00 + ((c - 0x10000) & 0x3ff));
    }
    return lapilli::text::to_utf8(units);
}
bool surrogate(char32_t c) { return c >= 0xd800 && c < 0xe000; }
} // namespace

// 正解は Node 22.24 (ICU 78) で、全部の文字を 1 つずつ toLowerCase してつないだものの sha256
LAPILLI_TEST("どの文字の小文字も Node と同じ") {
    std::string all;
    for (char32_t c = 0; c <= 0x10ffff; ++c)
        if (!surrogate(c)) all += augur::planning::js_lower(utf8(c));
    LAPILLI_CHECK_EQ(
        augur::sha256_hex(all),
        std::string("9828b44a7387383e98a8c6a39f8fb4d4ba31189fc5e6113a439e72cd33fd9387"));
}

LAPILLI_TEST("文の中でも 1 文字ずつ変わる") {
    LAPILLI_CHECK_EQ(augur::planning::js_lower("API ＡＰＩ École İ 日本語"),
                     std::string("api ａｐｉ école i\u0307 日本語"));
}

LAPILLI_TEST("空白とみなす文字は js_trim と同じ") {
    for (char32_t c = 0; c <= 0xffff; ++c) {
        if (surrogate(c)) continue;
        const std::string text = utf8(c);
        const bool space = lapilli::text::js_trim(text).empty();
        LAPILLI_CHECK_EQ(augur::planning::js_space_length(text, 0), space ? text.size() : 0);
    }
}
