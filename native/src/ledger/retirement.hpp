// Domain: test-lifecycle
#pragma once
// 長く落ちていないテストを、active → probation → retired と退かせる (src/tests/retirement.ts)。
#include "config/tests_config.hpp"
#include "ledger/registry.hpp"
#include "support/error.hpp"

#include <string>
#include <vector>

namespace augur {

struct Retirement {
    struct Change {
        std::string id, from, to, reason;
    };
    TestRecords records;
    std::vector<Change> changes;
};

// now は ISO 8601
Expected<Retirement> evaluate_retirement(TestRecords records, const TestsConfig& config,
                                         const std::string& now);

} // namespace augur
