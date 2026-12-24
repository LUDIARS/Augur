// Domain: test-lifecycle
#pragma once
// 障害の記録から、再現テストを書く場所を決める (src/tests/plan/incident.ts)。受けるのは 3 通り:
// run:<実行番号>、前書きのある Markdown (Praeforma の障害記録)、Vestigium の JSONL。
#include "authoring/targets.hpp"
#include "ledger/run_store.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace augur::authoring {

struct IncidentAnchor {
    std::string anchor;
    Subject subject;
    std::string log, failure, expected_after_fix;
    std::optional<Domains> domains;
};

struct IncidentDependencies {
    std::function<Expected<std::vector<Json>>(const std::string& name)> find;
    std::function<Expected<Json>(const std::string& task)> where;
    const RunStore& runs;
    const TestRecords& registry;
};

// anchor の順
Expected<std::vector<IncidentAnchor>> intake_incident(const std::string& reference,
                                                      const IncidentDependencies& dependencies);

} // namespace augur::authoring
