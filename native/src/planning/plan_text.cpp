// Domain: test-planning-engine
#include "planning/operations.hpp"

#include "lapilli/js_math.hpp"
#include "lapilli/text.hpp"

#include <algorithm>

namespace augur::planning {

using zod::Json;

namespace {

// 計画の中の、いつもある文字列
std::string at(const Json& object, const char* key) { return object.at(key).get<std::string>(); }

std::string joined(const Json& list) {
    return lapilli::text::js_join(list.get<std::vector<std::string>>(), ", ");
}

// String#padEnd (ASCII の語だけに使う)
std::string pad(std::string text, std::size_t width) {
    if (text.size() < width) text.resize(width, ' ');
    return text;
}

std::string budget_text(const Json& suggestion) {
    const auto budget = suggestion.find("budget");
    if (budget == suggestion.end()) return {};
    const auto target = ExperienceTarget::from(*budget);
    return "   " + (target.percentile ? "p" + js_text(*target.percentile) + " " : "") +
           target.metric + " <= " + js_text(target.threshold) + target.unit +
           (target.scope ? " [" + *target.scope + "]" : "") +
           (suggestion.value("proposedBudget", false) ? " (proposed)" : "");
}

std::string suggestion_text(const Json& suggestion) {
    constexpr std::size_t label_width = 11; //"[critical]" と空白 1 つ
    const Json &draft = suggestion.at("draft"), &evidence = suggestion.at("evidenceIds");
    const double confidence = suggestion.at("confidence").get<double>();
    std::string out = "  " + pad("[" + at(suggestion, "priority") + "]", label_width) +
                      at(suggestion, "title") + "   (" + at(suggestion, "kind") + ", " +
                      lapilli::js_math::js_to_fixed(confidence, 2) + ")" + budget_text(suggestion) +
                      "\n             -> " + at(draft, "description") + "\n";
    if (const auto outline = draft.find("outline"); outline != draft.end())
        for (const Json& step : *outline)
            out += "                - " + step.get<std::string>() + "\n";
    if (!evidence.empty()) out += "             evidence: " + joined(evidence) + "\n";
    return out;
}

} // namespace

std::string plan_text(const Json& plan, const std::string& kind) {
    const Json &suggestions = plan.at("testPlan").at("suggestions"), &policy = plan.at("fixPolicy"),
               &evidence = plan.at("evidence");
    std::string out = "Augur plan — " + kind + "\nSummary: " + at(plan, "summary") + "\n\nTests\n";
    if (suggestions.empty()) out += "  (no suggestions)\n";
    for (const char* priority : {"critical", "high", "medium", "low"})
        for (const Json& suggestion : suggestions)
            if (suggestion.at("priority") == priority) out += suggestion_text(suggestion);

    out += "\nFix policy: " + at(policy, "strategy") + "\n";
    std::size_t number = 0;
    for (const Json& step : policy.at("steps")) {
        const Json& ids = step.at("evidenceIds");
        const auto after = step.find("dependsOn");
        out += "  " + std::to_string(++number) + ". " + at(step, "title") +
               (after == step.end() || after->empty() ? "" : "  (after " + joined(*after) + ")") +
               (ids.empty() ? "" : "  [" + joined(ids) + "]") + "\n";
    }
    if (policy.contains("rollback")) out += "  rollback: " + at(policy, "rollback") + "\n";

    if (const Json& risks = policy.at("risks"); !risks.empty()) {
        out += "\nRisks\n";
        for (const Json& risk : risks)
            out += "  [" + at(risk, "severity") + "] " + at(risk, "description") + "\n";
    }
    if (!evidence.empty()) {
        out += "\nEvidence\n";
        std::size_t width = 0;
        for (const Json& entry : evidence) width = std::max(width, at(entry, "type").size());
        for (const Json& entry : evidence)
            out += "  " + at(entry, "id") + "  " + pad(at(entry, "type"), width) + "  " +
                   at(entry, "detail") + "\n";
    }
    return out;
}

} // namespace augur::planning
