// Domain: native-foundation
// 文と順は zod 3.25 のもの。
#include "support/error.hpp"
#include "support/js_parse.hpp"
#include "support/zod.hpp"

#include "lapilli/test/check.hpp"

#include <string>

namespace zod = augur::zod;
using zod::Json;

namespace {
std::string problems(const zod::Schema& schema, std::string_view text) {
    const Json value = augur::js_parse(text).value();
    std::string out;
    for (const zod::Issue& issue : zod::safe_parse(schema, &value).issues)
        out += lapilli::json::stringify(Json(issue.path)) + issue.message + ";";
    return out;
}
} // namespace

LAPILLI_TEST("strict は形の問題の後に知らないキーを出す") {
    const auto schema =
        zod::object({{"a", zod::string()->min(1)}, {"b", zod::number()->int_()->min(0)}})->strict();
    LAPILLI_CHECK_EQ(
        problems(*schema, R"({"x":1,"b":-1.5,"y":2})"),
        std::string("[\"a\"]Required;[\"b\"]Expected integer, received float;[\"b\"]Number must be "
                    "greater than or equal to 0;[]Unrecognized key(s) in object: 'x', 'y';"));
}

LAPILLI_TEST("passthrough は知らないキーを後ろに残す") {
    const auto schema = zod::object({{"a", zod::string()}, {"b", zod::string()}})->passthrough();
    const Json value = augur::js_parse(R"({"z":1,"b":"2","y":3,"a":"1"})").value();
    LAPILLI_CHECK_EQ(lapilli::json::stringify(*zod::safe_parse(*schema, &value).data),
                     std::string(R"({"a":"1","b":"2","z":1,"y":3})"));
}

LAPILLI_TEST("datetime は暦どおりで Z だけ") {
    const auto schema = zod::string()->datetime();
    for (const char* good : {"\"2026-01-01T00:00:00.000Z\"", "\"2024-02-29T23:59:59Z\"",
                             "\"2026-01-01T00:00Z\"", "\"2026-01-01T00:00:00.123456789Z\""})
        LAPILLI_CHECK_EQ(problems(*schema, good), std::string());
    for (const char* bad :
         {"\"2026-02-29T00:00:00Z\"", "\"2026-01-01T24:00:00Z\"", "\"2026-01-01T00:00:00+09:00\"",
          "\"2026-01-01\"", "\"2026-01-01T00:00:00.Z\"", "\"2026-01-01T00:00:00Z \""})
        LAPILLI_CHECK_EQ(problems(*schema, bad), std::string("[]Invalid datetime;"));
}

LAPILLI_TEST("CLI に出す文は最初の 1 件") {
    const auto parsed =
        augur::parse_with(*zod::object({{"a", zod::array(zod::object({{"id", zod::string()}}))}}),
                          augur::js_parse(R"({"a":[{"id":"x"},{}]})").value());
    LAPILLI_CHECK_EQ(parsed.error().message, std::string("a.1.id: Required"));
    LAPILLI_CHECK_EQ(parsed.error().exit_code, 1);
}

// 正解は Node で同じ schema を通した ZodError#message から、空白と改行を除いたもの
LAPILLI_TEST("問題の一覧の欄と並びは zod と同じ") {
    using namespace zod;
    const auto schema =
        object({{"a", string()->min(2)->max(3)->starts_with("x")},
                {"b", number()->int_()->positive()->max(5)},
                {"c", enum_({"p", "q"})},
                {"d", enum_({"p", "q"})},
                {"e", literal(1)},
                {"f", literal(1)},
                {"g", array(string(), 1)},
                {"h", array(string(), std::nullopt, std::nullopt, 2)},
                {"i", string()->url()},
                {"j", string()->datetime()},
                {"k", refine(
                          string()->regex([](const std::string&) { return false; }),
                          [](const Json&) { return false; }, "no")},
                {"l", discriminated_union("t", {{"m", object({{"t", literal("m")}})}})},
                {"m", boolean()}})
            ->strict();
    const Json value = augur::js_parse(R"({"a":"y","b":-1.5,"c":"z","d":1,"e":2,"g":[],
        "h":["1","2","3"],"i":"u","j":"t","k":"k","l":{"t":"n"},"z":0})")
                           .value();
    LAPILLI_CHECK_EQ(
        lapilli::json::stringify(
            augur::js_parse(error_message(safe_parse(*schema, &value).issues)).value()),
        std::string(
            R"json([{"code":"too_small","minimum":2,"type":"string","inclusive":true,"exact":false,"message":"String must contain at least 2 character(s)","path":["a"]},{"code":"invalid_string","validation":{"startsWith":"x"},"message":"Invalid input: must start with \"x\"","path":["a"]},{"code":"invalid_type","expected":"integer","received":"float","message":"Expected integer, received float","path":["b"]},{"code":"too_small","minimum":0,"type":"number","inclusive":false,"exact":false,"message":"Number must be greater than 0","path":["b"]},{"received":"z","code":"invalid_enum_value","options":["p","q"],"path":["c"],"message":"Invalid enum value. Expected 'p' | 'q', received 'z'"},{"expected":"'p' | 'q'","received":"number","code":"invalid_type","path":["d"],"message":"Expected 'p' | 'q', received number"},{"received":2,"code":"invalid_literal","expected":1,"path":["e"],"message":"Invalid literal value, expected 1"},{"code":"invalid_literal","expected":1,"path":["f"],"message":"Invalid literal value, expected 1"},{"code":"too_small","minimum":1,"type":"array","inclusive":true,"exact":false,"message":"Array must contain at least 1 element(s)","path":["g"]},{"code":"too_big","maximum":2,"type":"array","inclusive":true,"exact":true,"message":"Array must contain exactly 2 element(s)","path":["h"]},{"validation":"url","code":"invalid_string","message":"Invalid url","path":["i"]},{"code":"invalid_string","validation":"datetime","message":"Invalid datetime","path":["j"]},{"validation":"regex","code":"invalid_string","message":"Invalid","path":["k"]},{"code":"custom","message":"no","path":["k"]},{"code":"invalid_union_discriminator","options":["m"],"path":["l","t"],"message":"Invalid discriminator value. Expected 'm'"},{"code":"invalid_type","expected":"boolean","received":"undefined","path":["m"],"message":"Required"},{"code":"unrecognized_keys","keys":["z"],"path":[],"message":"Unrecognized key(s) in object: 'z'"}])json"));
}

// 正解は Node で同じ schema を通したもの (空白と改行を除く)
LAPILLI_TEST("union は通った最初の選択肢を採り、どれも通らなければ選択肢ごとの問題を持つ") {
    using namespace zod;
    const auto schema = object({{"version", union_({literal(1), literal(2)})},
                                {"size", union_({string()->min(3), number()})}});
    const Json good = augur::js_parse(R"({"version":2,"size":4})").value();
    LAPILLI_CHECK_EQ(lapilli::json::stringify(*safe_parse(*schema, &good).data),
                     std::string(R"({"version":2,"size":4})"));
    // size は、型は合うが検査で落ちた最初の選択肢の問題になる
    const Json bad = augur::js_parse(R"({"version":0,"size":"a"})").value();
    LAPILLI_CHECK_EQ(
        lapilli::json::stringify(
            augur::js_parse(error_message(safe_parse(*schema, &bad).issues)).value()),
        std::string(
            R"json([{"code":"invalid_union","unionErrors":[{"issues":[{"received":0,"code":"invalid_literal","expected":1,"path":["version"],"message":"Invalid literal value, expected 1"}],"name":"ZodError"},{"issues":[{"received":0,"code":"invalid_literal","expected":2,"path":["version"],"message":"Invalid literal value, expected 2"}],"name":"ZodError"}],"path":["version"],"message":"Invalid input"},{"code":"too_small","minimum":3,"type":"string","inclusive":true,"exact":false,"message":"String must contain at least 3 character(s)","path":["size"]}])json"));
}
