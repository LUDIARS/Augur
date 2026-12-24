// Domain: test-planning-engine
#pragma once
// 依頼を読みやすい形にそろえたもの。規則はこれだけを見て、元の依頼は見ない
// (spec/feature/planning-engine.md)。
#include "planning/catalog.hpp"
#include "planning/target.hpp"
#include "support/error.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace augur::planning {

struct Objective {
    std::string kind;
    std::string description;
    std::optional<std::string> desired_outcome;
};

struct RuntimeSignal {
    std::string type;
    std::string name;
    double value = 0;
    std::string unit;
    std::optional<double> percentile;
    std::optional<std::string> scope;
    std::optional<std::string> source;
};

struct Failure {
    std::optional<std::string> command;
    std::optional<double> exit_code;
    std::string stdout_text;
    std::string stderr_text;
    std::optional<std::string> stack_trace;
    std::vector<std::string> frames; //"at …" の行
};

struct Exemption {
    std::string scope;
    std::string reason;
    std::optional<ExperienceTarget> relaxed_target;
    std::string proposed_by; //"caller" か "llm"
};
// 同じ中身でも別の目標のものは別に数えるので、中身ではなく実体で見分ける
using ExemptionPtr = std::shared_ptr<const Exemption>;

struct Budget {
    std::string quality;
    ExperienceTarget target;
    bool proposed = false; // 頼み手ではなく目録の既定値
    // 目録から来たとき
    const CatalogEntry* entry = nullptr;
    const KeyResult* key_result = nullptr;
    bool relaxed = false;       // 免除でゆるめた上限
    ExemptionPtr exemption;     // ゆるめた元
    ExemptionPtr downgraded_by; // LLM の提案。上限は消さず、優先度だけ下げる
    std::vector<std::size_t> violations; // 上限を超えた runtime の位置
};

struct ExemptionConflict {
    ExemptionPtr exemption;
    ExperienceTarget target; // 頼み手がはっきり書いた上限
};

struct Facts {
    Objective objective;
    std::optional<std::string> project_domain;
    std::vector<std::string> changed_files;
    bool has_diff = false;
    std::optional<Failure> failure;
    std::optional<std::string> coverage_format;
    std::vector<RuntimeSignal> runtime;
    std::vector<Budget> budgets;
    std::vector<ExemptionPtr> applied_exemptions;
    std::vector<ExemptionConflict> exemption_conflicts;
    zod::Json focused_domains;  // schema を通した形のまま
    zod::Json anatomia_domains; // 同じ
    std::vector<std::string> conflicting_signals;
    std::vector<std::string> frameworks;
    std::vector<std::string> test_runners;
};

// 先に作っておいた LLM の免除の提案。ここから外へは何も呼ばない
struct PlanOptions {
    std::vector<Exemption> proposed_exemptions;
};

// request は plan_request_schema を通したもの
Expected<Facts> normalize(const zod::Json& request, const PlanOptions& options);

// 免除の範囲がもう一方の範囲に当たるか。どちらかがもう一方を含むか、免除の範囲を ( ) , /
// で分けた語のどれかを含めば当たる
bool scope_matches(std::string_view exemption_scope, std::string_view other);

} // namespace augur::planning
