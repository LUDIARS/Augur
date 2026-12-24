// Domain: native-foundation
#include "support/js_text.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>

namespace augur {

namespace {

unsigned byte_at(std::string_view text, std::size_t at) {
    return static_cast<unsigned char>(text[at]);
}

// at から始まる 1 文字のバイト数。4 バイトの文字だけが UTF-16 で 2 単位になる
std::size_t bytes_of(std::string_view text, std::size_t at) {
    const unsigned lead = byte_at(text, at);
    const std::size_t size = lead < 0xC0 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
    return std::min(size, text.size() - at);
}
std::size_t units_of(std::size_t bytes) { return bytes == 4 ? 2 : 1; }

// at に WTF-8 のサロゲートがあるか。正しい UTF-8 には出てこない並び
bool surrogate_at(std::string_view text, std::size_t at) {
    return at + 2 < text.size() && byte_at(text, at) == 0xED && byte_at(text, at + 1) >= 0xA0;
}

// 4 バイトの文字の、上か下のサロゲートを WTF-8 で返す
std::string half(std::string_view character, bool high) {
    const unsigned point =
        ((byte_at(character, 0) & 0x07U) << 18U) | ((byte_at(character, 1) & 0x3FU) << 12U) |
        ((byte_at(character, 2) & 0x3FU) << 6U) | (byte_at(character, 3) & 0x3FU);
    const unsigned offset = point - 0x10000U;
    const unsigned unit = high ? 0xD800U + (offset >> 10U) : 0xDC00U + (offset & 0x3FFU);
    return {static_cast<char>(0xE0U | (unit >> 12U)),
            static_cast<char>(0x80U | ((unit >> 6U) & 0x3FU)),
            static_cast<char>(0x80U | (unit & 0x3FU))};
}

template <class Replace>
std::string replace_surrogates(std::string text, Replace replace) {
    std::size_t at = text.find('\xED');
    while (at != std::string::npos && !surrogate_at(text, at)) at = text.find('\xED', at + 1);
    if (at == std::string::npos) return text;
    std::string out = text.substr(0, at);
    while (at < text.size()) {
        if (surrogate_at(text, at)) {
            out += replace(0xD000U | ((byte_at(text, at + 1) & 0x3FU) << 6U) |
                           (byte_at(text, at + 2) & 0x3FU));
            at += 3;
        } else {
            out += text[at++];
        }
    }
    return out;
}

} // namespace

std::size_t js_length(std::string_view text) {
    std::size_t units = 0;
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t bytes = bytes_of(text, at);
        units += units_of(bytes);
        at += bytes;
    }
    return units;
}

std::string js_cut(std::string_view text, long long start, long long end) {
    const auto length = static_cast<long long>(js_length(text));
    const auto position = [length](long long index) {
        return index < 0 ? std::max(0LL, length + index) : std::min(index, length);
    };
    const long long from = position(start), to = position(end);
    std::string out;
    long long unit = 0;
    for (std::size_t at = 0; at < text.size() && unit < to;) {
        const std::size_t bytes = bytes_of(text, at);
        const std::string_view character = text.substr(at, bytes);
        const auto units = static_cast<long long>(units_of(bytes));
        const bool first = unit >= from, last = unit + units <= to;
        if (first && last)
            out += character;
        else if (units == 2 && first)
            out += half(character, true);
        else if (units == 2 && last && unit + 1 >= from)
            out += half(character, false);
        unit += units;
        at += bytes;
    }
    return out;
}

std::string js_cut(std::string_view text, long long start) {
    return js_cut(text, start, std::numeric_limits<long long>::max());
}

std::string stringify(const zod::Json& value, int indent) {
    return replace_surrogates(lapilli::json::stringify(value, indent), [](unsigned unit) {
        std::array<char, 8> escape{};
        std::snprintf(escape.data(), escape.size(), "\\u%04x", unit);
        return std::string(escape.data());
    });
}

std::string to_well_formed(std::string text) {
    return replace_surrogates(std::move(text),
                              [](unsigned) { return std::string("\xEF\xBF\xBD"); });
}

} // namespace augur
