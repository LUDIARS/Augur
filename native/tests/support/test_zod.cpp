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

// 正解は Node 版 (zod 3.25) の ZodError#message
LAPILLI_TEST("error_message は問題の一覧を ZodError と同じ JSON にする") {
    const auto schema =
        zod::object({
                        {"version", zod::union_({zod::literal(1), zod::literal(2)})},
                        {"name", zod::string()->min(1)},
                        {"kind", zod::enum_({"a", "b"})},
                        {"count", zod::number()->int_()},
                    })
            ->strict();
    const Json good = augur::js_parse(R"({"version":2,"name":"x","kind":"b","count":3})").value();
    LAPILLI_CHECK(zod::safe_parse(*schema, &good).success());
    const Json value = augur::js_parse(R"({"version":0,"name":"","kind":"x","extra":1})").value();
    LAPILLI_CHECK_EQ(zod::error_message(zod::safe_parse(*schema, &value).issues),
                     std::string(R"json([
  {
    "code": "invalid_union",
    "unionErrors": [
      {
        "issues": [
          {
            "received": 0,
            "code": "invalid_literal",
            "expected": 1,
            "path": [
              "version"
            ],
            "message": "Invalid literal value, expected 1"
          }
        ],
        "name": "ZodError"
      },
      {
        "issues": [
          {
            "received": 0,
            "code": "invalid_literal",
            "expected": 2,
            "path": [
              "version"
            ],
            "message": "Invalid literal value, expected 2"
          }
        ],
        "name": "ZodError"
      }
    ],
    "path": [
      "version"
    ],
    "message": "Invalid input"
  },
  {
    "code": "too_small",
    "minimum": 1,
    "type": "string",
    "inclusive": true,
    "exact": false,
    "message": "String must contain at least 1 character(s)",
    "path": [
      "name"
    ]
  },
  {
    "received": "x",
    "code": "invalid_enum_value",
    "options": [
      "a",
      "b"
    ],
    "path": [
      "kind"
    ],
    "message": "Invalid enum value. Expected 'a' | 'b', received 'x'"
  },
  {
    "code": "invalid_type",
    "expected": "number",
    "received": "undefined",
    "path": [
      "count"
    ],
    "message": "Required"
  },
  {
    "code": "unrecognized_keys",
    "keys": [
      "extra"
    ],
    "path": [],
    "message": "Unrecognized key(s) in object: 'extra'"
  }
])json"));
}
