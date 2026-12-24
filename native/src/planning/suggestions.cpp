// Domain: test-planning-engine
#include "planning/suggestions.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <array>
#include <set>

namespace augur::planning {

using lapilli::text::js_join;
using zod::Json;

namespace {

// [...new Set(items)].sort()
using SortedSet = std::set<std::string, lapilli::text::JsLess>;
std::vector<std::string> listed(const SortedSet& items) { return {items.begin(), items.end()}; }

Priority priority_from(const Json& name) {
    for (const Priority value : {Priority::critical, Priority::high, Priority::medium})
        if (name == name_of(value)) return value;
    return Priority::low;
}

const TestPattern* pattern_for(const Budget& budget) {
    if (budget.entry == nullptr) return nullptr;
    for (const TestPattern& pattern : budget.entry->patterns) {
        const auto& ids = pattern.verifies_key_results;
        if (std::find(ids.begin(), ids.end(), budget.key_result->id) != ids.end()) return &pattern;
    }
    return nullptr;
}

void rate(Suggestion& suggestion, const Budget& budget) {
    if (!budget.violations.empty()) {
        // 目録の数は Augur の見込みなので、超えていても critical にはしない
        suggestion.priority = budget.proposed ? Priority::high : Priority::critical;
        suggestion.confidence = budget.proposed ? 0.6 : 0.85;
    } else if (!budget.proposed) {
        suggestion.priority = budget.relaxed ? Priority::medium : Priority::high;
        suggestion.confidence = 0.7;
    } else {
        suggestion.priority = budget.relaxed ? Priority::low : Priority::medium;
        suggestion.confidence = 0.55;
    }
    if (budget.downgraded_by && suggestion.priority != Priority::low)
        suggestion.priority = static_cast<Priority>(static_cast<int>(suggestion.priority) + 1);
}

std::string guardrail_rationale(const Budget& budget, const TestPattern* pattern) {
    std::vector<std::string> parts;
    if (pattern != nullptr)
        parts.push_back(budget.entry->id + " --realized-by--> " + budget.key_result->id +
                        " --verified-by--> " + pattern->id + ".");
    if (!budget.violations.empty())
        parts.emplace_back("A supplied measurement already exceeds this budget.");
    else if (!budget.proposed)
        parts.emplace_back(
            "The caller set this budget explicitly; establish the external "
            "measurement first, then enforce it.");
    if (budget.proposed)
        parts.emplace_back(
            "This budget is a proposal from the experience goal catalog, not a "
            "caller decision; confirm or replace the number.");
    if (budget.relaxed)
        parts.push_back("Scope \"" + budget.exemption->scope +
                        "\" is exempted with a relaxed budget: " + budget.exemption->reason);
    if (budget.downgraded_by)
        parts.push_back("An LLM-proposed exemption suggests relaxing scope \"" +
                        budget.downgraded_by->scope + "\" (" + budget.downgraded_by->reason +
                        "); the guardrail is kept at reduced priority pending caller "
                        "confirmation.");
    return js_join(parts, " ");
}

struct RiskPlan {
    const char* risk;
    const char* title;
    const char* kind;
    const char* assertion;
};
constexpr std::array risk_plans{
    RiskPlan{"boundary", "Boundary values and invalid inputs", "unit",
             "Exercise empty, minimum, maximum, just-outside, malformed, and repeated values "
             "without corrupting state."},
    RiskPlan{"memory_safety", "Memory ownership and lifetime protection", "security",
             "Exercise allocation, release, bounds, replacement, and early-return paths with no "
             "leak, overrun, or use-after-release."},
    RiskPlan{"authorization", "Authority and trust-boundary enforcement", "security",
             "Submit unauthorized, forged, stale, and malformed actions and assert rejection "
             "before any state change."},
    RiskPlan{"state_transition", "State-transition invariants", "regression",
             "Cover every valid transition and reject invalid ordering while preserving the "
             "domain invariants."},
    RiskPlan{"concurrency", "Concurrent ordering and race exposure", "flaky",
             "Repeat competing operations under controlled order permutations and assert "
             "deterministic, race-free outcomes."},
    RiskPlan{"contract", "Focused contract compatibility", "contract",
             "Lock the public preconditions, postconditions, errors, and compatibility behavior "
             "for the focused domain."},
};
// schema が 6 つのどれかに絞っている
const RiskPlan& plan_for_risk(const std::string& risk) {
    return *std::find_if(risk_plans.begin(), risk_plans.end() - 1,
                         [&](const RiskPlan& plan) { return risk == plan.risk; });
}

void add_focused(std::vector<Suggestion>& out, const Json& domain, const std::string& evidence) {
    const std::string name = domain.at("domain").get<std::string>();
    const Json& targets = domain.at("targets");
    Priority priority = priority_from(domain.at("priority"));
    SortedSet files, variables;
    std::vector<std::string> symbols;
    for (const Json& target : targets) {
        files.insert(target.at("file").get<std::string>());
        symbols.push_back(target.at("symbol").get<std::string>());
        for (const Json& variable : target.at("variables")) {
            variables.insert(variable.at("name").get<std::string>());
            priority = std::min(priority, priority_from(variable.at("priority")));
        }
    }
    const auto rationale = text_at(domain, "rationale");
    const std::string reason =
        (rationale ? "Caller focus: " + *rationale
                   : "Caller marked the Anatomia domain \"" + name + "\" as " +
                         domain.at("priority").get<std::string>() + " priority.") +
        " Anatomia resolved " + std::to_string(targets.size()) + " concrete target(s). ";
    const auto inferred = domain.value("inferredRisks", std::vector<std::string>{});

    for (const Json& item : domain.at("risks")) {
        const std::string risk = item.get<std::string>();
        const RiskPlan& plan = plan_for_risk(risk);
        std::vector<std::string> outline{"Drive analyzed symbols: " + js_join(symbols, ", "),
                                         plan.assertion};
        if (!variables.empty())
            outline.push_back("Include focused variables in the test matrix: " +
                              js_join(listed(variables), ", "));
        const bool mechanical = std::find(inferred.begin(), inferred.end(), risk) != inferred.end();
        out.push_back({.title = name + ": " + plan.title,
                       .kind = plan.kind,
                       .priority = priority,
                       .confidence = variables.empty() ? 0.85 : 0.95,
                       .target_files = listed(files),
                       .rationale = reason + (mechanical ? "Anatomia inferred this risk "
                                                           "mechanically from the analyzed code."
                                                         : "The caller requested this risk "
                                                           "explicitly."),
                       .draft = "Given the analyzed " + name + " targets, when " + spaced(risk) +
                                " cases are exercised, then the focused behavior remains safe "
                                "and deterministic.",
                       .outline = std::move(outline),
                       .budget = {},
                       .evidence = {evidence}});
    }
}

void add_files(SortedSet& out, const Json& domain) {
    if (const auto files = domain.find("files"); files != domain.end())
        for (const Json& file : *files) out.insert(file.get<std::string>());
}

Suggestion untested_domain(const Json& domain, const std::string& evidence) {
    const std::string name = domain.at("name").get<std::string>(),
                      layer = domain.at("layer").get<std::string>();
    SortedSet files;
    add_files(files, domain);
    return {.title = name + ": pair the change with a " + layer + " domain test",
            .kind = layer == "business" ? "integration" : "unit",
            .priority = Priority::high,
            .confidence = 0.9,
            .target_files = listed(files),
            .rationale = "Anatomia reports src members but no tests members for the " + layer +
                         " domain \"" + name +
                         "\" the change lands in, so no existing test covers it.",
            .draft = "Given the " + name +
                     " domain, when the changed behavior runs, then its observable result is "
                     "asserted by a test that is a member of the same domain.",
            .outline = {"Place the test so Anatomia assigns it to the " + layer + " domain \"" +
                            name + "\"",
                        "Assert the changed behavior through the domain's public entry points"},
            .budget = {},
            .evidence = {evidence}};
}

Suggestion cross_domain(const std::string& layer, std::vector<std::string> names,
                        const SortedSet& files, std::vector<std::string> evidence) {
    std::sort(names.begin(), names.end(), lapilli::text::JsLess{});
    const std::string list = js_join(names, ", ");
    return {.title = "Cross-domain change: " + js_join(names, " / "),
            .kind = "integration",
            .priority = names.size() >= 3 ? Priority::high : Priority::medium,
            .confidence = 0.8,
            .target_files = listed(files),
            .rationale = "The change lands in " + std::to_string(names.size()) + " " + layer +
                         " domains (" + list +
                         "); each domain's own tests do not exercise the hand-off between them.",
            .draft = "Given the " + list +
                     " domains, when a request crosses their boundary, then the data and errors "
                     "passed between them keep their contract.",
            .outline = {"Drive one flow that passes through: " + js_join(names, " -> "),
                        "Assert the values and failures that cross each domain boundary"},
            .budget = {},
            .evidence = std::move(evidence)};
}

} // namespace

const char* name_of(Priority priority) {
    constexpr std::array names{"critical", "high", "medium", "low"};
    return names.at(static_cast<std::size_t>(priority));
}

std::vector<Suggestion> budget_guardrails(const Facts& facts, const Evidence& evidence) {
    std::vector<Suggestion> out;
    for (std::size_t index = 0; index < facts.budgets.size(); ++index) {
        const Budget& budget = facts.budgets[index];
        const TestPattern* pattern = pattern_for(budget);
        Suggestion& suggestion = out.emplace_back();
        rate(suggestion, budget);
        suggestion.title =
            (pattern ? pattern->title : "Performance guardrail") + ": " + budget.target.describe();
        suggestion.kind = pattern ? pattern->kind : "performance";
        suggestion.rationale = guardrail_rationale(budget, pattern);
        suggestion.draft = pattern
                               ? pattern->draft
                               : "Given the flow in scope, when " + budget.target.metric +
                                     " is measured externally, then it must stay within " +
                                     js_text(budget.target.threshold) + budget.target.unit + ".";
        suggestion.budget = budget.target;
        suggestion.proposed_budget = budget.proposed;
        suggestion.evidence = {evidence.budgets[index]};
        for (const std::size_t signal : budget.violations)
            suggestion.evidence.push_back(evidence.violations.at(signal));
        for (const ExemptionPtr& exemption : {budget.exemption, budget.downgraded_by})
            if (exemption) suggestion.evidence.push_back(evidence.exemptions.at(exemption.get()));
    }
    return out;
}

std::vector<Suggestion> focused_suggestions(const Facts& facts, const Evidence& evidence) {
    std::vector<Suggestion> out;
    for (std::size_t index = 0; index < facts.focused_domains.size(); ++index)
        add_focused(out, facts.focused_domains[index], evidence.focused_domains[index]);
    return out;
}

std::vector<Suggestion> landing_suggestions(const Facts& facts, const Evidence& evidence) {
    const Json& domains = facts.anatomia_domains;
    std::vector<Suggestion> out;
    for (std::size_t index = 0; index < domains.size(); ++index) {
        const Json& membership = domains[index].at("membership");
        if (membership.at("src").get<bool>() && !membership.at("tests").get<bool>())
            out.push_back(untested_domain(domains[index], evidence.anatomia_domains[index]));
    }
    // 同じ層の 2 つ以上の領域にまたがる変更は、間をつなぐテストが要る
    for (const char* layer : {"program", "business"}) {
        std::vector<std::string> names, ids;
        SortedSet files;
        for (std::size_t index = 0; index < domains.size(); ++index) {
            if (domains[index].at("layer") != layer) continue;
            names.push_back(domains[index].at("name").get<std::string>());
            ids.push_back(evidence.anatomia_domains[index]);
            add_files(files, domains[index]);
        }
        if (names.size() >= 2)
            out.push_back(cross_domain(layer, std::move(names), files, std::move(ids)));
    }
    return out;
}

} // namespace augur::planning
