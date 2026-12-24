// Domain: test-planning-engine
#include "planning/experience.hpp"

#include "planning/lower.hpp"

#include "lapilli/text.hpp"

#include <algorithm>

namespace augur::planning {

using lapilli::text::js_trim;
using zod::Json;

namespace {

std::string folded(std::string_view text) { return js_lower(js_trim(text)); }

bool contains(std::string_view text, std::string_view part) {
    return text.find(part) != std::string_view::npos;
}

// 測った値と上限を比べてよいか。単位は換算しない
bool signal_matches(const RuntimeSignal& signal, const ExperienceTarget& target) {
    const std::string metric = folded(target.metric);
    const bool same_metric =
        (signal.type != "custom" && signal.type == metric) || contains(folded(signal.name), metric);
    if (!same_metric || folded(signal.unit) != folded(target.unit)) return false;
    if (signal.percentile && target.percentile && *signal.percentile != *target.percentile)
        return false;
    return !target.scope || !signal.scope || scope_matches(*target.scope, *signal.scope);
}

// 頼み手の上限があればそれだけ。無ければ目録の既定値。"custom" には既定値が無い
std::vector<Budget> pending_budgets(const Json& goal) {
    const std::string quality = goal.at("quality").get<std::string>();
    std::vector<Budget> out;
    if (const auto targets = goal.find("targets"); targets != goal.end())
        for (const Json& target : *targets) {
            Budget& budget = out.emplace_back();
            budget.quality = quality;
            budget.target = ExperienceTarget::from(target);
        }
    const CatalogEntry* entry = out.empty() ? entry_for_quality(quality) : nullptr;
    if (entry == nullptr) return out;
    for (const KeyResult& key_result : entry->key_results) {
        Budget& budget = out.emplace_back();
        budget.quality = quality;
        budget.target = key_result.target;
        budget.proposed = true;
        budget.entry = entry;
        budget.key_result = &key_result;
    }
    return out;
}

Budget relaxed(Budget budget, const ExemptionPtr& exemption) {
    budget.target = *exemption->relaxed_target;
    if (!budget.target.scope) budget.target.scope = exemption->scope;
    budget.relaxed = true;
    budget.exemption = exemption;
    return budget;
}

class Resolver {
public:
    void add(const Budget& budget, const std::vector<ExemptionPtr>& exemptions) {
        if (budget.target.scope)
            add_scoped(budget, exemptions);
        else
            add_everywhere(budget, exemptions);
    }
    // 免除された範囲の値は、ゆるめた上限とだけ比べる。LLM の提案は、超えたことを隠さない
    void compare(const std::vector<RuntimeSignal>& signals) {
        for (std::size_t index = 0; index < signals.size(); ++index) {
            const RuntimeSignal& signal = signals[index];
            const bool exempted =
                signal.scope &&
                std::any_of(out.applied.begin(), out.applied.end(), [&](const ExemptionPtr& item) {
                    return item->proposed_by != "llm" && scope_matches(item->scope, *signal.scope);
                });
            for (Budget& budget : out.budgets)
                if (exempted == budget.relaxed && signal_matches(signal, budget.target) &&
                    signal.value > budget.target.threshold)
                    budget.violations.push_back(index);
        }
    }

    ExperienceResolution out;

private:
    void mark(const ExemptionPtr& exemption) {
        if (std::find(out.applied.begin(), out.applied.end(), exemption) == out.applied.end())
            out.applied.push_back(exemption);
    }

    void add_scoped(Budget budget, const std::vector<ExemptionPtr>& exemptions) {
        const auto found =
            std::find_if(exemptions.begin(), exemptions.end(), [&](const ExemptionPtr& item) {
                return scope_matches(item->scope, *budget.target.scope);
            });
        if (found == exemptions.end()) {
            out.budgets.push_back(std::move(budget));
            return;
        }
        const ExemptionPtr& governing = *found;
        if (!budget.proposed) {
            // 頼み手がはっきり書いた上限は、免除では消えない。食い違いは危険として知らせる
            out.conflicts.push_back({.exemption = governing, .target = budget.target});
            out.budgets.push_back(std::move(budget));
            return;
        }
        mark(governing);
        if (governing->proposed_by == "llm") {
            budget.downgraded_by = governing;
            out.budgets.push_back(std::move(budget));
        } else if (governing->relaxed_target) {
            out.budgets.push_back(relaxed(std::move(budget), governing));
        } // ほかは、この範囲では上限なし
    }

    // 範囲の無い上限は、免除された範囲のほか全部に効く
    void add_everywhere(const Budget& budget, const std::vector<ExemptionPtr>& exemptions) {
        Budget& strict = out.budgets.emplace_back(budget);
        for (const ExemptionPtr& exemption : exemptions)
            if (strict.downgraded_by == nullptr && exemption->proposed_by == "llm")
                strict.downgraded_by = exemption;
        for (const ExemptionPtr& exemption : exemptions) {
            mark(exemption);
            if (exemption->proposed_by != "llm" && exemption->relaxed_target)
                out.budgets.push_back(relaxed(budget, exemption));
        }
    }
};

} // namespace

bool scope_matches(std::string_view exemption_scope, std::string_view other) {
    const std::string a = folded(exemption_scope), b = folded(other);
    if (a.empty() || b.empty()) return false;
    if (contains(a, b) || contains(b, a)) return true;
    for (std::size_t start = 0; start <= a.size();) {
        const std::size_t end = std::min(a.find_first_of("(),/", start), a.size());
        const std::string token = js_trim(std::string_view(a).substr(start, end - start));
        if (lapilli::text::js_length(token) > 2 && contains(b, token)) return true;
        start = end + 1;
    }
    return false;
}

Expected<ExperienceResolution> resolve_experience(const Json& goals,
                                                  const std::vector<RuntimeSignal>& signals,
                                                  const std::vector<Exemption>& proposals) {
    std::vector<ExemptionPtr> shared;
    for (const Exemption& proposal : proposals) {
        if (proposal.proposed_by != "llm")
            return Unexpected(failed("proposedExemptions must be labeled proposedBy: \"llm\""));
        shared.push_back(std::make_shared<const Exemption>(proposal));
    }

    Resolver resolver;
    for (const Json& goal : goals) {
        std::vector<ExemptionPtr> exemptions;
        if (const auto own = goal.find("exemptions"); own != goal.end())
            for (const Json& item : *own) {
                Exemption exemption{.scope = item.at("scope").get<std::string>(),
                                    .reason = item.at("reason").get<std::string>(),
                                    .relaxed_target = {},
                                    .proposed_by = text_at(item, "proposedBy").value_or("caller")};
                if (item.contains("relaxedTarget"))
                    exemption.relaxed_target = ExperienceTarget::from(item.at("relaxedTarget"));
                exemptions.push_back(std::make_shared<const Exemption>(std::move(exemption)));
            }
        exemptions.insert(exemptions.end(), shared.begin(), shared.end());
        for (const Budget& budget : pending_budgets(goal)) resolver.add(budget, exemptions);
    }
    resolver.compare(signals);
    return std::move(resolver.out);
}

} // namespace augur::planning
