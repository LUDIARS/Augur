// Domain: native-foundation
#include "support/js_parse.hpp"
#include "support/js_text.hpp"

#include "lapilli/test/check.hpp"

#include <string>

using augur::js_cut;
using augur::stringify;

// 正解は Node で JSON.stringify("😀あ😀".slice(…)) を動かしたもの
LAPILLI_TEST("絵文字の途中で切ると、片方のサロゲートが残る") {
    const std::string text = "😀あ😀";
    LAPILLI_CHECK_EQ(augur::js_length(text), std::size_t{5});
    LAPILLI_CHECK_EQ(stringify(js_cut(text, -4)), std::string(R"("\ude00あ😀")"));
    LAPILLI_CHECK_EQ(stringify(js_cut(text, 0, 4)), std::string(R"("😀あ\ud83d")"));
    LAPILLI_CHECK_EQ(stringify(js_cut(text, 1, 4)), std::string(R"("\ude00あ\ud83d")"));
    LAPILLI_CHECK_EQ(stringify(js_cut(text, 0, 1)), std::string(R"("\ud83d")"));
    LAPILLI_CHECK_EQ(stringify(js_cut(text, 4, 4)), std::string(R"("")"));
    LAPILLI_CHECK_EQ(js_cut(text, -3), std::string("あ😀"));
    LAPILLI_CHECK_EQ(js_cut(text, -99, 99), text);
    LAPILLI_CHECK_EQ(js_cut(js_cut(text, 1), 0, 2), js_cut(text, 1, 3));
    LAPILLI_CHECK_EQ(augur::js_length(js_cut(text, 1, 4)), std::size_t{3});
}

LAPILLI_TEST("画面に出すときは U+FFFD、読み戻すときは選べる") {
    const std::string cut = js_cut("😀あ", 1);
    LAPILLI_CHECK_EQ(augur::to_well_formed(cut), std::string("\xEF\xBF\xBDあ"));
    LAPILLI_CHECK_EQ(augur::to_well_formed("퟿あ"),
                     std::string("퟿あ")); // ED で始まる正しい文字
    const std::string json = stringify(cut);
    LAPILLI_CHECK_EQ(augur::js_parse(json)->get<std::string>(), std::string("\xEF\xBF\xBDあ"));
    LAPILLI_CHECK_EQ(
        augur::js_parse(json, nullptr, augur::LoneSurrogates::keep)->get<std::string>(), cut);
}

LAPILLI_TEST("長さの検査は、残ったサロゲートも 1 と数える") {
    const auto schema = augur::zod::string()->max(2);
    const augur::zod::Json value(js_cut("😀あ", 1));
    LAPILLI_CHECK(augur::zod::safe_parse(*schema, &value).success());
}
