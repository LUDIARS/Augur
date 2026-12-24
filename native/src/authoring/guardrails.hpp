// Domain: test-lifecycle
#pragma once
// 応答時間の番人 (src/tests/latency/{budgets,guardrails,plan-sources}.ts)。Web/API のサービスには、
// 頼まれなくても EG-C01 (api_latency p95 <= 1000ms) を 1 つ置き、Elegantia の予算ごとに足す。
#include "authoring/elegantia.hpp"
#include "authoring/routes.hpp"
#include "authoring/service_catalog.hpp"
#include "authoring/targets.hpp"

#include <functional>
#include <string>
#include <vector>

namespace augur::authoring {

inline constexpr std::string_view latency_key_prefix = "guardrail:latency:";
inline constexpr std::string_view latency_tag_prefix = "latency:";

struct BudgetGroup {
    std::string key; // "api_latency:p95:<=1000ms:*"
    Json budget;
    std::vector<std::string> elegantia_refs;
    bool is_default = false;
};
std::string budget_key(const Json& budget);
// 既定の予算が先頭、残りは key の順
std::vector<BudgetGroup> merge_latency_budgets(const ElegantiaSource& source);

struct LatencyDependencies {
    std::function<Expected<Json>(const std::string& repo_path)> entrypoints;
    std::function<Expected<std::vector<CatalogService>>(const std::string& repo_path)> services;
    std::function<ElegantiaSource()> antipatterns;
};
struct LatencyInput {
    std::string repo_path;
    const Json& analysis;
    const Json& program;
    const TestRecords& registry;
    const std::vector<Candidate>& candidates; // 経路が見つからないとき、最初の assurance に置く
};
struct LatencyPlan {
    std::vector<Candidate> candidates;
    Json sources; // TestPlan の guardrailSources。集められなかった事実も書く
};
LatencyPlan plan_latency_guardrails(const LatencyInput& input, const LatencyDependencies& sources);

} // namespace augur::authoring
