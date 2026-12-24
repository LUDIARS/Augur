// Domain: test-lifecycle
#pragma once
// 分析 (Anatomia の pr-review) から、テストを書く相手を選ぶ
// (src/tests/plan/targets.ts、priority.ts)。
#include "config/tests_config.hpp"
#include "ledger/registry.hpp"
#include "support/error.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace augur::authoring {

using zod::Json;

struct Domains {
    std::vector<std::string> business, program;
    [[nodiscard]] Json json() const { return {{"business", business}, {"program", program}}; }
};
Domains domains_of(const Json& record); // 台帳か計画の対象の domains

struct Subject {
    std::string symbol, file;
    double line = 0;
    std::optional<std::string> signature;
    [[nodiscard]] Json json() const;
};

struct PriorityFacts {
    bool incident = false;
    double fan_in = 0;
    std::optional<double> nearest_entry_distance;
    double cyclomatic = 0;
    bool touches_error_violation = false;
    std::optional<std::string> domain_priority;
    bool added = false;
};
struct PriorityDecision {
    int score = 0;
    std::string priority;
    bool runtime = false;
};
PriorityDecision priority_for(const PriorityFacts& facts, const std::string& kind);
//"critical" が 0
int priority_rank(const std::string& priority);

// 計画の対象の候補。置き場所と文面は、後で briefs が決める
struct Candidate {
    std::string key;
    std::string kind; // assurance・regression・guardrail
    Domains domains;
    std::vector<std::string> anchors, impacted;
    Subject subject;
    std::vector<std::string> risks;
    PriorityFacts facts;
    std::optional<Json> incident; // {log, failure, expectedAfterFix}
    std::optional<Json> budget;   // {metric, threshold, unit, percentile?, scope?}
    std::vector<std::string> elegantia_refs;
    std::optional<std::string> drop_reason;
};

struct TargetInput {
    const Json& analysis;
    const Json& program;
    const std::map<std::string, std::vector<std::string>>& impacted; // anchor → 呼び出し元
    const TestRecords& registry;
    const TestsConfig& config;
    std::string bug_fix_evidence;
};
// key の順。変わった関数ごとに assurance、直しの印があれば regression も
Expected<std::vector<Candidate>> derive_pr_targets(const TargetInput& input);

// file を持つ program ドメイン。1 つも無ければ失敗。analysis が無ければ business は空
Expected<Domains> domains_for(const std::string& anchor, const std::string& file,
                              const Json* analysis, const Json& program);
bool has_bug_fix_evidence(const Json& analysis, const std::string& additional);

} // namespace augur::authoring
