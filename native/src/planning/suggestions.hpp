// Domain: test-planning-engine
#pragma once
// テストの提案と直し方。目的ごとの規則 (rules.cpp) と、どの目的にも足すもの (suggestions.cpp)。
#include "planning/evidence.hpp"
#include "planning/facts.hpp"

#include <optional>
#include <string>
#include <vector>

namespace augur::planning {

enum class Priority { critical, high, medium, low }; // 先のものほど上に並ぶ
const char* name_of(Priority priority);

struct Suggestion {
    std::string title;
    std::string kind;
    Priority priority = Priority::medium;
    double confidence = 0;
    std::vector<std::string> target_files; // 空なら出力に書かない
    std::string rationale;
    std::string draft;
    std::vector<std::string> outline; // 空なら出力に書かない
    std::optional<ExperienceTarget> budget;
    bool proposed_budget = false;
    std::vector<std::string> evidence;
};

struct FixStep {
    std::string title;
    std::string description;
    std::vector<std::string> target_files; // 空なら出力に書かない
    std::vector<std::string> evidence;
    bool after_previous = false;
};

struct Risk {
    Priority severity = Priority::medium;
    std::string description;
};

struct RulePlan {
    std::vector<Suggestion> suggestions;
    std::string strategy;
    std::vector<FixStep> steps;
    std::vector<Risk> risks;
    std::optional<std::string> rollback;
};

// 目的の種類ごとの規則
RulePlan plan_for_objective(const Facts& facts, const Evidence& evidence);

// どの目的にも付くもの
std::vector<Suggestion> budget_guardrails(const Facts& facts, const Evidence& evidence);
std::vector<Suggestion> focused_suggestions(const Facts& facts, const Evidence& evidence);
std::vector<Suggestion> landing_suggestions(const Facts& facts, const Evidence& evidence);

} // namespace augur::planning
