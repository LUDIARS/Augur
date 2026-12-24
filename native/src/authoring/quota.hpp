// Domain: test-lifecycle
#pragma once
// business ドメインごとの上限 (src/tests/plan/quota.ts)。優先度の高い順に席を取り、
// 足りなければ probation の古いものと入れ替える。
#include "config/tests_config.hpp"
#include "ledger/registry.hpp"

#include <vector>

namespace augur::authoring {

struct QuotaResult {
    std::vector<zod::Json> targets; // key の順
    std::vector<zod::Json> dropped; // {target, reason}。target.key の順
    zod::Json quota;                // ドメイン → {max, active, planned}
};

QuotaResult apply_quota(std::vector<zod::Json> targets, const TestRecords& registry,
                        const TestsConfig& config);
void sort_by_target_key(std::vector<zod::Json>& dropped);

} // namespace augur::authoring
