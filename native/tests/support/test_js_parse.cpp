// Domain: native-foundation
// 文は Node 22 の JSON.parse が出したもの。
#include "support/js_parse.hpp"

#include "lapilli/test/check.hpp"

#include <string>
#include <utility>
#include <vector>

namespace {
std::string failure(std::string_view text) {
    std::string why;
    return augur::js_parse(text, &why) ? "OK" : why;
}
std::string round(std::string_view text) {
    return lapilli::json::stringify(augur::js_parse(text).value());
}
} // namespace

LAPILLI_TEST("失敗の文は V8 と同じ") {
    const std::vector<std::pair<std::string, std::string>> cases{
        {"", "Unexpected end of JSON input"},
        {"{", "Expected property name or '}' in JSON at position 1 (line 1 column 2)"},
        {"{\"a\":1,}",
         "Expected double-quoted property name in JSON at position 7 (line 1 column 8)"},
        {"{\"a\" 1}", "Expected ':' after property name in JSON at position 5 (line 1 column 6)"},
        {"{\"a\":1",
         "Expected ',' or '}' after property value in JSON at position 6 (line 1 column 7)"},
        {"[1 2]",
         "Expected ',' or ']' after array element in JSON at position 3 (line 1 column 4)"},
        {"[1,]", "Unexpected token ']', \"[1,]\" is not valid JSON"},
        {"\"abc", "Unterminated string in JSON at position 4 (line 1 column 5)"},
        {"\"a\nb\"",
         "Bad control character in string literal in JSON at position 2 (line 1 column 3)"},
        {"\"\\x\"", "Bad escaped character in JSON at position 2 (line 1 column 3)"},
        {"\"\\u12G4\"", "Bad Unicode escape in JSON at position 5 (line 1 column 6)"},
        {"\"\\", "Unexpected end of JSON input"},
        {"-a", "No number after minus sign in JSON at position 1 (line 1 column 2)"},
        {"1.", "Unterminated fractional number in JSON at position 2 (line 1 column 3)"},
        {"1e+", "Exponent part is missing a number in JSON at position 3 (line 1 column 4)"},
        {"01", "Unexpected number in JSON at position 1 (line 1 column 2)"},
        {"1 2", "Unexpected non-whitespace character after JSON at position 2 (line 1 column 3)"},
        {"tru", "Unexpected end of JSON input"},
        {"not json", "Unexpected token 'o', \"not json\" is not valid JSON"},
        {"[tru-", "Unexpected number in JSON at position 4 (line 1 column 5)"},
        {"tru\"", "Unexpected string in JSON at position 3 (line 1 column 4)"},
        {"undefined", "\"undefined\" is not valid JSON"},
        {std::string(50, 'a'), "Unexpected token 'a', \"aaaaaaaaaa\"... is not valid JSON"},
        {"{\"a\":[1,2,3,4,5,6,7,8,9,10,11,12],\"b\":tru}",
         "Unexpected token '}', ...\"2],\"b\":tru}\" is not valid JSON"},
        {"{\"日本\":x,\"あああああああああああああああああ\":1}",
         "Unexpected token 'x', \"{\"日本\":x,\"あああああああ\"... is not valid JSON"},
        {"{\"a\":1,\n \"b\" 2}",
         "Expected ':' after property name in JSON at position 13 (line 2 column 6)"},
    };
    for (const auto& [text, message] : cases) LAPILLI_CHECK_EQ(failure(text), message);
}

LAPILLI_TEST("値の読み方は JS と同じ") {
    LAPILLI_CHECK_EQ(round(R"({"b":1.0,"a":1e3,"b":2})"), std::string(R"({"b":2,"a":1000})"));
    LAPILLI_CHECK_EQ(round(R"({"b":1,"10":1,"2":1})"), std::string(R"({"2":1,"10":1,"b":1})"));
    LAPILLI_CHECK_EQ(round(R"([12345678901234567890,"\ud83d\ude00","\ud83d"])"),
                     std::string("[12345678901234567000,\"😀\",\"\xEF\xBF\xBD\"]"));
}
