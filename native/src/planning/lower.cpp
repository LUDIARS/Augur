// Domain: test-planning-engine
#include "planning/lower.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <array>
#include <cstdint>

namespace augur::planning {

namespace {

// first から last まで step おきの文字に delta を足すと小文字になる
struct Range {
    char32_t first, last;
    std::uint8_t step;
    std::int32_t delta;
};
constexpr std::array ranges{
    Range{0xc0, 0xd6, 1, 32},         Range{0xd8, 0xde, 1, 32},
    Range{0x100, 0x12e, 2, 1},        Range{0x132, 0x136, 2, 1},
    Range{0x139, 0x147, 2, 1},        Range{0x14a, 0x176, 2, 1},
    Range{0x178, 0x178, 1, -121},     Range{0x179, 0x17d, 2, 1},
    Range{0x181, 0x181, 1, 210},      Range{0x182, 0x184, 2, 1},
    Range{0x186, 0x186, 1, 206},      Range{0x187, 0x187, 1, 1},
    Range{0x189, 0x18a, 1, 205},      Range{0x18b, 0x18b, 1, 1},
    Range{0x18e, 0x18e, 1, 79},       Range{0x18f, 0x18f, 1, 202},
    Range{0x190, 0x190, 1, 203},      Range{0x191, 0x191, 1, 1},
    Range{0x193, 0x193, 1, 205},      Range{0x194, 0x194, 1, 207},
    Range{0x196, 0x196, 1, 211},      Range{0x197, 0x197, 1, 209},
    Range{0x198, 0x198, 1, 1},        Range{0x19c, 0x19c, 1, 211},
    Range{0x19d, 0x19d, 1, 213},      Range{0x19f, 0x19f, 1, 214},
    Range{0x1a0, 0x1a4, 2, 1},        Range{0x1a6, 0x1a6, 1, 218},
    Range{0x1a7, 0x1a7, 1, 1},        Range{0x1a9, 0x1a9, 1, 218},
    Range{0x1ac, 0x1ac, 1, 1},        Range{0x1ae, 0x1ae, 1, 218},
    Range{0x1af, 0x1af, 1, 1},        Range{0x1b1, 0x1b2, 1, 217},
    Range{0x1b3, 0x1b5, 2, 1},        Range{0x1b7, 0x1b7, 1, 219},
    Range{0x1b8, 0x1b8, 1, 1},        Range{0x1bc, 0x1bc, 1, 1},
    Range{0x1c4, 0x1c4, 1, 2},        Range{0x1c5, 0x1c5, 1, 1},
    Range{0x1c7, 0x1c7, 1, 2},        Range{0x1c8, 0x1c8, 1, 1},
    Range{0x1ca, 0x1ca, 1, 2},        Range{0x1cb, 0x1db, 2, 1},
    Range{0x1de, 0x1ee, 2, 1},        Range{0x1f1, 0x1f1, 1, 2},
    Range{0x1f2, 0x1f4, 2, 1},        Range{0x1f6, 0x1f6, 1, -97},
    Range{0x1f7, 0x1f7, 1, -56},      Range{0x1f8, 0x21e, 2, 1},
    Range{0x220, 0x220, 1, -130},     Range{0x222, 0x232, 2, 1},
    Range{0x23a, 0x23a, 1, 10795},    Range{0x23b, 0x23b, 1, 1},
    Range{0x23d, 0x23d, 1, -163},     Range{0x23e, 0x23e, 1, 10792},
    Range{0x241, 0x241, 1, 1},        Range{0x243, 0x243, 1, -195},
    Range{0x244, 0x244, 1, 69},       Range{0x245, 0x245, 1, 71},
    Range{0x246, 0x24e, 2, 1},        Range{0x370, 0x372, 2, 1},
    Range{0x376, 0x376, 1, 1},        Range{0x37f, 0x37f, 1, 116},
    Range{0x386, 0x386, 1, 38},       Range{0x388, 0x38a, 1, 37},
    Range{0x38c, 0x38c, 1, 64},       Range{0x38e, 0x38f, 1, 63},
    Range{0x391, 0x3a1, 1, 32},       Range{0x3a3, 0x3ab, 1, 32},
    Range{0x3cf, 0x3cf, 1, 8},        Range{0x3d8, 0x3ee, 2, 1},
    Range{0x3f4, 0x3f4, 1, -60},      Range{0x3f7, 0x3f7, 1, 1},
    Range{0x3f9, 0x3f9, 1, -7},       Range{0x3fa, 0x3fa, 1, 1},
    Range{0x3fd, 0x3ff, 1, -130},     Range{0x400, 0x40f, 1, 80},
    Range{0x410, 0x42f, 1, 32},       Range{0x460, 0x480, 2, 1},
    Range{0x48a, 0x4be, 2, 1},        Range{0x4c0, 0x4c0, 1, 15},
    Range{0x4c1, 0x4cd, 2, 1},        Range{0x4d0, 0x52e, 2, 1},
    Range{0x531, 0x556, 1, 48},       Range{0x10a0, 0x10c5, 1, 7264},
    Range{0x10c7, 0x10c7, 1, 7264},   Range{0x10cd, 0x10cd, 1, 7264},
    Range{0x13a0, 0x13ef, 1, 38864},  Range{0x13f0, 0x13f5, 1, 8},
    Range{0x1c89, 0x1c89, 1, 1},      Range{0x1c90, 0x1cba, 1, -3008},
    Range{0x1cbd, 0x1cbf, 1, -3008},  Range{0x1e00, 0x1e94, 2, 1},
    Range{0x1e9e, 0x1e9e, 1, -7615},  Range{0x1ea0, 0x1efe, 2, 1},
    Range{0x1f08, 0x1f0f, 1, -8},     Range{0x1f18, 0x1f1d, 1, -8},
    Range{0x1f28, 0x1f2f, 1, -8},     Range{0x1f38, 0x1f3f, 1, -8},
    Range{0x1f48, 0x1f4d, 1, -8},     Range{0x1f59, 0x1f5f, 2, -8},
    Range{0x1f68, 0x1f6f, 1, -8},     Range{0x1f88, 0x1f8f, 1, -8},
    Range{0x1f98, 0x1f9f, 1, -8},     Range{0x1fa8, 0x1faf, 1, -8},
    Range{0x1fb8, 0x1fb9, 1, -8},     Range{0x1fba, 0x1fbb, 1, -74},
    Range{0x1fbc, 0x1fbc, 1, -9},     Range{0x1fc8, 0x1fcb, 1, -86},
    Range{0x1fcc, 0x1fcc, 1, -9},     Range{0x1fd8, 0x1fd9, 1, -8},
    Range{0x1fda, 0x1fdb, 1, -100},   Range{0x1fe8, 0x1fe9, 1, -8},
    Range{0x1fea, 0x1feb, 1, -112},   Range{0x1fec, 0x1fec, 1, -7},
    Range{0x1ff8, 0x1ff9, 1, -128},   Range{0x1ffa, 0x1ffb, 1, -126},
    Range{0x1ffc, 0x1ffc, 1, -9},     Range{0x2126, 0x2126, 1, -7517},
    Range{0x212a, 0x212a, 1, -8383},  Range{0x212b, 0x212b, 1, -8262},
    Range{0x2132, 0x2132, 1, 28},     Range{0x2160, 0x216f, 1, 16},
    Range{0x2183, 0x2183, 1, 1},      Range{0x24b6, 0x24cf, 1, 26},
    Range{0x2c00, 0x2c2f, 1, 48},     Range{0x2c60, 0x2c60, 1, 1},
    Range{0x2c62, 0x2c62, 1, -10743}, Range{0x2c63, 0x2c63, 1, -3814},
    Range{0x2c64, 0x2c64, 1, -10727}, Range{0x2c67, 0x2c6b, 2, 1},
    Range{0x2c6d, 0x2c6d, 1, -10780}, Range{0x2c6e, 0x2c6e, 1, -10749},
    Range{0x2c6f, 0x2c6f, 1, -10783}, Range{0x2c70, 0x2c70, 1, -10782},
    Range{0x2c72, 0x2c72, 1, 1},      Range{0x2c75, 0x2c75, 1, 1},
    Range{0x2c7e, 0x2c7f, 1, -10815}, Range{0x2c80, 0x2ce2, 2, 1},
    Range{0x2ceb, 0x2ced, 2, 1},      Range{0x2cf2, 0x2cf2, 1, 1},
    Range{0xa640, 0xa66c, 2, 1},      Range{0xa680, 0xa69a, 2, 1},
    Range{0xa722, 0xa72e, 2, 1},      Range{0xa732, 0xa76e, 2, 1},
    Range{0xa779, 0xa77b, 2, 1},      Range{0xa77d, 0xa77d, 1, -35332},
    Range{0xa77e, 0xa786, 2, 1},      Range{0xa78b, 0xa78b, 1, 1},
    Range{0xa78d, 0xa78d, 1, -42280}, Range{0xa790, 0xa792, 2, 1},
    Range{0xa796, 0xa7a8, 2, 1},      Range{0xa7aa, 0xa7aa, 1, -42308},
    Range{0xa7ab, 0xa7ab, 1, -42319}, Range{0xa7ac, 0xa7ac, 1, -42315},
    Range{0xa7ad, 0xa7ad, 1, -42305}, Range{0xa7ae, 0xa7ae, 1, -42308},
    Range{0xa7b0, 0xa7b0, 1, -42258}, Range{0xa7b1, 0xa7b1, 1, -42282},
    Range{0xa7b2, 0xa7b2, 1, -42261}, Range{0xa7b3, 0xa7b3, 1, 928},
    Range{0xa7b4, 0xa7c2, 2, 1},      Range{0xa7c4, 0xa7c4, 1, -48},
    Range{0xa7c5, 0xa7c5, 1, -42307}, Range{0xa7c6, 0xa7c6, 1, -35384},
    Range{0xa7c7, 0xa7c9, 2, 1},      Range{0xa7cb, 0xa7cb, 1, -42343},
    Range{0xa7cc, 0xa7da, 2, 1},      Range{0xa7dc, 0xa7dc, 1, -42561},
    Range{0xa7f5, 0xa7f5, 1, 1},      Range{0xff21, 0xff3a, 1, 32},
    Range{0x10400, 0x10427, 1, 40},   Range{0x104b0, 0x104d3, 1, 40},
    Range{0x10570, 0x1057a, 1, 39},   Range{0x1057c, 0x1058a, 1, 39},
    Range{0x1058c, 0x10592, 1, 39},   Range{0x10594, 0x10595, 1, 39},
    Range{0x10c80, 0x10cb2, 1, 64},   Range{0x10d50, 0x10d65, 1, 32},
    Range{0x118a0, 0x118bf, 1, 32},   Range{0x16e40, 0x16e5f, 1, 32},
    Range{0x16ea0, 0x16eb8, 1, 27},   Range{0x1e900, 0x1e921, 1, 34},
};

char32_t lower(char32_t c) {
    if (c < 0x80) return c >= U'A' && c <= U'Z' ? c + 32 : c;
    const auto found =
        std::lower_bound(ranges.begin(), ranges.end(), c,
                         [](const Range& range, char32_t value) { return range.last < value; });
    if (found == ranges.end() || c < found->first || (c - found->first) % found->step != 0)
        return c;
    return static_cast<char32_t>(static_cast<std::int64_t>(c) + found->delta);
}

} // namespace

std::string js_lower(std::string_view text) {
    if (std::all_of(text.begin(), text.end(), [](char c) { return (c & 0x80) == 0; }))
        return lapilli::text::ascii_lower(text);
    std::u16string out;
    const std::u16string units = lapilli::text::to_utf16(text);
    for (std::size_t i = 0; i < units.size(); ++i) {
        char32_t c = units[i];
        // to_utf16 が返すサロゲートは、いつも対になっている
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < units.size())
            c = 0x10000 + ((c - 0xd800) << 10) + (units[++i] - 0xdc00U);
        if (c == 0x130) { // İ だけは 2 文字になる
            out += u"i\u0307";
            continue;
        }
        c = lower(c);
        if (c >= 0x10000) {
            out += static_cast<char16_t>(0xd800 + ((c - 0x10000) >> 10));
            out += static_cast<char16_t>(0xdc00 + ((c - 0x10000) & 0x3ff));
        } else {
            out += static_cast<char16_t>(c);
        }
    }
    return lapilli::text::to_utf8(out);
}

} // namespace augur::planning
