// Domain: test-lifecycle
#pragma once
// 台帳の試験で使う、正しい 1 件 (test/tests/fixtures.ts)
#include "ledger/registry.hpp"
#include "support/js_parse.hpp"

#include <initializer_list>
#include <string>
#include <utility>

namespace augur::testing {

using Fields = std::initializer_list<std::pair<const char*, zod::Json>>;

inline TestRecord record(Fields fields = {}) {
    TestRecord value =
        js_parse(
            R"({"id":"t-000000000001","repository":"Example/Repo","name":"suite works","file":"test/example.test.ts",
		"runner":"vitest","kind":"assurance","domains":{"business":["feature"],"program":["domain-logic/example"]},
		"anchors":["anchor-a"],"origin":{"type":"manual","ref":""},"runtime":false,"always":false,"status":"active",
		"createdAt":"2026-01-01T00:00:00.000Z","passStreak":0,"runs":0})")
            .value();
    for (const auto& [key, field] : fields) value[key] = field;
    return value;
}

} // namespace augur::testing
