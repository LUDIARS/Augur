// Domain: test-planning-engine
#pragma once
// JS の \s。正規表現の部品を使わずに、同じ文字を空白とみなす。
#include <cstddef>
#include <string_view>

namespace augur::planning {

// text[at] から始まる 1 文字が \s なら、そのバイト数。違えば 0
inline std::size_t js_space_length(std::string_view text, std::size_t at) {
    const char c = text[at];
    if (c == ' ' || (c >= '\t' && c <= '\r')) return 1;
    if ((c & 0x80) == 0) return 0;
    const std::string_view rest = text.substr(at);
    for (const std::string_view space :
         {"\u00a0", "\u1680", "\u2000", "\u2001", "\u2002", "\u2003", "\u2004", "\u2005", "\u2006",
          "\u2007", "\u2008", "\u2009", "\u200a", "\u2028", "\u2029", "\u202f", "\u205f", "\u3000",
          "\ufeff"})
        if (rest.starts_with(space)) return space.size();
    return 0;
}

} // namespace augur::planning
