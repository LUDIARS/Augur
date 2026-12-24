// Domain: test-planning-engine
#include "planning/evidence.hpp"
#include "planning/operations.hpp"
#include "planning/schema.hpp"
#include "planning/suggestions.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <utility>

namespace augur::planning {

using zod::Json;

namespace {

constexpr double confidence_floor = 0.2;

const char* phrase_for(std::string_view strategy) {
    constexpr std::array<std::pair<std::string_view, const char*>, 4> phrases{{
        {"minimal", "apply a minimal, narrowly scoped fix"},
        {"behavior_preserving", "refactor in behavior-preserving steps"},
        {"contract_first", "define and enforce the contract first"},
        {"test_first", "write the failing test first, then fix"},
    }};
    for (const auto& [name, phrase] : phrases)
        if (name == strategy) return phrase;
    return "investigate before changing code";
}

std::vector<Suggestion> rank(std::vector<Suggestion> candidates, const Evidence& evidence) {
    std::erase_if(candidates, [](const Suggestion& candidate) {
        return candidate.confidence < confidence_floor;
    });
    if (candidates.empty()) {
        Suggestion& only = candidates.emplace_back();
        only.title = "Investigate before testing: evidence is too weak to plan against";
        only.kind = "unit";
        only.confidence = 0.3;
        only.rationale =
            "No candidate cleared the confidence floor; gather a diff, failure log, "
            "or measurement first.";
        only.draft =
            "Given the objective, when the missing signals are collected, then a concrete "
            "test plan can be derived from them.";
        only.evidence = {evidence.objective};
    }
    std::stable_sort(
        candidates.begin(), candidates.end(), [](const Suggestion& a, const Suggestion& b) {
            return a.priority != b.priority ? a.priority < b.priority : a.confidence > b.confidence;
        });
    return candidates;
}

Json suggestion_json(const Suggestion& item, std::size_t number, const Facts& facts) {
    Json draft = Json::object();
    if (!facts.test_runners.empty()) draft["framework"] = facts.test_runners.front();
    draft["description"] = item.draft;
    if (!item.outline.empty()) draft["outline"] = item.outline;

    Json out{{"id", "test-" + padded(number)},
             {"title", item.title},
             {"kind", item.kind},
             {"priority", name_of(item.priority)},
             {"confidence", item.confidence}};
    if (!item.target_files.empty()) out["targetFiles"] = item.target_files;
    out["rationale"] = item.rationale;
    out["draft"] = std::move(draft);
    if (item.budget) out["budget"] = item.budget->to_json();
    if (item.proposed_budget) out["proposedBudget"] = true;
    out["evidenceIds"] = item.evidence;
    return out;
}

Json step_json(const FixStep& step, std::size_t number) {
    Json out{
        {"id", "fix-" + padded(number)}, {"title", step.title}, {"description", step.description}};
    if (!step.target_files.empty()) out["targetFiles"] = step.target_files;
    if (step.after_previous) out["dependsOn"] = Json::array({"fix-" + padded(number - 1)});
    out["evidenceIds"] = step.evidence;
    return out;
}

std::vector<Risk> all_risks(std::vector<Risk> risks, const Facts& facts,
                            const std::vector<Suggestion>& suggestions) {
    for (const ExemptionConflict& conflict : facts.exemption_conflicts)
        risks.push_back({Priority::medium,
                         "The exemption for scope \"" + conflict.exemption->scope +
                             "\" overlaps a caller-explicit budget (" + conflict.target.metric +
                             " <= " + js_text(conflict.target.threshold) + conflict.target.unit +
                             "); explicit intent wins and the exemption was not applied to it."});
    for (const std::string& description : facts.conflicting_signals)
        risks.push_back({Priority::medium, description});
    if (std::all_of(suggestions.begin(), suggestions.end(),
                    [](const Suggestion& item) { return item.confidence <= 0.5; }))
        risks.push_back({Priority::low,
                         "Evidence is weak across the whole plan; prefer reversible "
                         "steps until stronger signals exist."});
    return risks;
}

std::string counted(std::size_t count, const std::string& noun) {
    return std::to_string(count) + " " + noun + (count == 1 ? "" : "s");
}

} // namespace

Expected<Json> create_plan(const Json& input, const PlanOptions& options) {
    AUGUR_TRY(const Json request, parse_with(plan_request_schema(), input));
    AUGUR_TRY(const Facts facts, normalize(request, options));
    const Evidence evidence = extract_evidence(facts);
    RulePlan rule = plan_for_objective(facts, evidence);

    // 優先度と確からしさが同じなら、この順に並ぶ
    std::vector<Suggestion> candidates = focused_suggestions(facts, evidence);
    for (auto&& more : {landing_suggestions(facts, evidence), budget_guardrails(facts, evidence),
                        std::move(rule.suggestions)})
        std::copy(more.begin(), more.end(), std::back_inserter(candidates));
    const std::vector<Suggestion> suggestions = rank(std::move(candidates), evidence);

    Json tests = Json::array(), steps = Json::array(), risks = Json::array();
    for (const Suggestion& item : suggestions)
        tests.push_back(suggestion_json(item, tests.size() + 1, facts));
    for (const FixStep& step : rule.steps) steps.push_back(step_json(step, steps.size() + 1));
    for (const Risk& risk : all_risks(std::move(rule.risks), facts, suggestions))
        risks.push_back(Json{{"id", "risk-" + padded(risks.size() + 1)},
                             {"severity", name_of(risk.severity)},
                             {"description", risk.description}});

    const Suggestion& lead = suggestions.front();
    const std::string summary = "Lead with \"" + lead.title + "\" (" + name_of(lead.priority) +
                                "), then " + phrase_for(rule.strategy) + ". " +
                                counted(suggestions.size(), "test suggestion") + ", " +
                                counted(rule.steps.size(), "fix step") + ".";
    Json policy{{"strategy", rule.strategy}, {"steps", steps}, {"risks", risks}};
    if (rule.rollback) policy["rollback"] = *rule.rollback;
    return Json{{"summary", summary},
                {"testPlan", Json{{"suggestions", tests}}},
                {"fixPolicy", policy},
                {"evidence", evidence.list}};
}

} // namespace augur::planning
