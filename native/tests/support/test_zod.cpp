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
