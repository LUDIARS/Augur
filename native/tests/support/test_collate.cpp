// Domain: native-foundation
// 正解は Node 22 (ICU 78) の
// localeCompare。印字文字の全体の順と、長さ・大文字小文字の効き方を見る。
#include "support/collate.hpp"

#include "lapilli/test/check.hpp"

#include <algorithm>
#include <string>
#include <vector>

LAPILLI_TEST("ASCII の 1 文字の順は ICU と同じ") {
    std::vector<std::string> characters;
    for (char c = ' '; c <= '~'; ++c) characters.emplace_back(1, c);
    std::sort(characters.begin(), characters.end(), augur::LocaleLess{});
    std::string joined;
    for (const std::string& c : characters) joined += c;
    LAPILLI_CHECK_EQ(
        joined,
        std::string(
            " _-,;:!?.'\"()[]{}@*/"
            "\\&#%`^+<=>|~$0123456789aAbBcCdDeEfFgGhHiIjJkKlLmMnNoOpPqQrRsStTuUvVwWxXyYzZ"));
}

LAPILLI_TEST("大文字小文字は、文字の違いと長さの後で効く") {
    LAPILLI_CHECK_EQ(augur::locale_compare("a", "B"), -1);
    LAPILLI_CHECK_EQ(augur::locale_compare("a", "A"), -1);
    LAPILLI_CHECK_EQ(augur::locale_compare("Ab", "aa"), 1);
    LAPILLI_CHECK_EQ(augur::locale_compare("A", "ab"), -1);
    LAPILLI_CHECK_EQ(augur::locale_compare("src/a-b.ts", "src/a_b.ts"), 1);
    LAPILLI_CHECK_EQ(augur::locale_compare("", "a"), -1);
    LAPILLI_CHECK_EQ(augur::locale_compare("same", "same"), 0);
}

LAPILLI_TEST("ASCII 以外が混ざっても、順は 1 通りに決まる") {
    std::vector<std::string> names{"a_", "a-", "a-一", "B1", "z", "一", "a\t"};
    std::sort(names.begin(), names.end());
    const std::vector<std::string> expected{"a\t", "a_", "a-", "a-一", "B1", "z", "一"};
    do {
        std::vector<std::string> sorted = names;
        std::sort(sorted.begin(), sorted.end(), augur::LocaleLess{});
        LAPILLI_CHECK(sorted == expected);
    } while (std::next_permutation(names.begin(), names.end()));
}
