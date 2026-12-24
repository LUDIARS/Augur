// Domain: test-planning-engine
#include "planning/evidence.hpp"

#include "lapilli/text.hpp"

#include <algorithm>

namespace augur::planning {

using lapilli::text::js_join;
using zod::Json;

namespace {

class List {
public:
    std::string push(const char* type, const std::string& detail,
                     const std::optional<std::string>& file = std::nullopt) {
        std::string id = "ev-" + padded(items.size() + 1);
        Json entry{{"id", id}, {"type", type}};
        if (file) entry["file"] = *file;
        entry["detail"] = detail;
        items.push_back(std::move(entry));
        return id;
    }
    Json items = Json::array();
};

// 空白だけでない最初の行
std::string first_line(const std::string& text) {
    for (const std::string& line : lapilli::text::split(text, '\n'))
        if (std::string trimmed = lapilli::text::js_trim(line); !trimmed.empty()) return trimmed;
    return {};
}

std::string project_detail(const Facts& facts) {
    std::vector<std::string> parts;
    if (facts.project_domain) parts.push_back("domain " + *facts.project_domain);
    if (!facts.frameworks.empty()) parts.push_back("frameworks " + js_join(facts.frameworks, ", "));
    if (!facts.test_runners.empty())
        parts.push_back("test runners " + js_join(facts.test_runners, ", "));
    return parts.empty() ? "" : "Project context: " + js_join(parts, "; ") + ".";
}

std::string focused_detail(const Json& domain) {
    std::vector<std::string> variables;
    for (const Json& target : domain.at("targets"))
        for (const Json& variable : target.at("variables"))
            variables.push_back(variable.at("name").get<std::string>() + " (" +
                                variable.at("priority").get<std::string>() + ")");
    return "Anatomia focused domain \"" + domain.at("domain").get<std::string>() + "\" at " +
           domain.at("priority").get<std::string>() + " priority with risks " +
           js_join(domain.at("risks").get<std::vector<std::string>>(), ", ") +
           (domain.contains("inferredRisks") ? " (mechanically inferred)" : " (caller-selected)") +
           " across " + std::to_string(domain.at("targets").size()) + " analyzed target(s)." +
           (variables.empty() ? "" : " Important variables: " + js_join(variables, ", ") + ".");
}

std::string anatomia_detail(const Json& domain) {
    const auto side = [&](const char* name) {
        return domain.at("membership").at(name).get<bool>() ? "yes" : "no";
    };
    const auto files = domain.value("files", std::vector<std::string>{});
    return "Change lands in Anatomia " + domain.at("layer").get<std::string>() + " domain \"" +
           domain.at("name").get<std::string>() + "\" (src membership " + side("src") +
           ", tests membership " + side("tests") + ")." +
           (files.empty() ? "" : " Changed files: " + js_join(files, ", ") + ".");
}

std::string failure_detail(const Failure& failure) {
    std::string line = first_line(failure.stderr_text);
    if (line.empty()) line = first_line(failure.stdout_text);
    return (failure.command ? *failure.command + " " : "") +
           (failure.exit_code ? "exited with code " + js_text(*failure.exit_code) : "failed") +
           (line.empty() ? "" : ": " + line);
}

std::string signal_detail(const RuntimeSignal& signal) {
    return signal.name + (signal.percentile ? " p" + js_text(*signal.percentile) : "") +
           (signal.scope ? " on " + *signal.scope : "") + " measured at " + js_text(signal.value) +
           signal.unit + (signal.source ? " (" + *signal.source + ")" : "");
}

std::string budget_detail(const Budget& budget) {
    return budget.quality + " budget" + (budget.relaxed ? " (relaxed by exemption)" : "") + ": " +
           budget.target.describe() + ", " +
           (budget.proposed ? "proposed from the experience goal catalog" : "set by the caller") +
           (budget.entry ? " (" + budget.entry->id + " " + budget.key_result->id + ")" : "") + ".";
}

std::string exemption_detail(const Exemption& exemption) {
    const auto& target = exemption.relaxed_target;
    return "Scope \"" + exemption.scope + "\" " +
           (target ? "relaxed to " + js_text(target->threshold) + target->unit : "waived") + " (" +
           exemption.proposed_by + "): " + exemption.reason;
}

std::string violation_detail(const RuntimeSignal& signal, const Budget& budget) {
    return signal.name + (signal.scope ? " on " + *signal.scope : "") + " measured " +
           js_text(signal.value) + signal.unit + ", exceeding the " + budget.quality +
           " budget of " + js_text(budget.target.threshold) + budget.target.unit + ".";
}

} // namespace

std::string padded(std::size_t number) {
    std::string text = std::to_string(number);
    return text.size() < 3 ? std::string(3 - text.size(), '0') + text : text;
}

std::string spaced(std::string text) {
    std::replace(text.begin(), text.end(), '_', ' ');
    return text;
}

std::vector<std::string> Evidence::change() const {
    std::vector<std::string> ids;
    if (diff) ids.push_back(*diff);
    ids.insert(ids.end(), changed_files.begin(), changed_files.end());
    return ids;
}

std::vector<std::string> Evidence::failure() const {
    std::vector<std::string> ids;
    if (failure_log) ids.push_back(*failure_log);
    if (stack_trace) ids.push_back(*stack_trace);
    return ids;
}

Evidence extract_evidence(const Facts& facts) {
    List list;
    Evidence out;
    out.objective = list.push("objective", "Caller requested " + spaced(facts.objective.kind) +
                                               ": " + facts.objective.description);
    if (const std::string detail = project_detail(facts); !detail.empty())
        list.push("project_metadata", detail);
    for (const Json& domain : facts.focused_domains)
        out.focused_domains.push_back(list.push("focused_test_focus", focused_detail(domain)));
    for (const Json& domain : facts.anatomia_domains)
        out.anatomia_domains.push_back(list.push("anatomia_domain", anatomia_detail(domain)));
    if (facts.has_diff) out.diff = list.push("diff", "A code diff was supplied with the request.");
    for (const std::string& file : facts.changed_files)
        out.changed_files.push_back(list.push("changed_file", "Changed file: " + file, file));
    if (facts.failure) {
        out.failure_log = list.push("failure_log", failure_detail(*facts.failure));
        const auto& frames = facts.failure->frames;
        if (facts.failure->stack_trace)
            out.stack_trace = list.push(
                "stack_trace",
                "Stack trace supplied" + (frames.empty() ? "" : "; top frame " + frames.front()));
    }
    if (facts.coverage_format)
        list.push("coverage", "Coverage data supplied (" + *facts.coverage_format + ").");
    for (const RuntimeSignal& signal : facts.runtime)
        out.runtime.push_back(list.push("runtime_signal", signal_detail(signal)));
    for (const Budget& budget : facts.budgets)
        out.budgets.push_back(list.push("experience_goal", budget_detail(budget)));
    for (const ExemptionPtr& exemption : facts.applied_exemptions)
        out.exemptions.emplace(exemption.get(),
                               list.push("budget_exemption", exemption_detail(*exemption)));
    // 同じ値がいくつもの上限を超えても、根拠は最初の 1 件だけ
    for (const Budget& budget : facts.budgets)
        for (const std::size_t index : budget.violations)
            if (!out.violations.contains(index))
                out.violations.emplace(
                    index,
                    list.push("budget_violation", violation_detail(facts.runtime[index], budget)));
    out.list = std::move(list.items);
    return out;
}

} // namespace augur::planning
