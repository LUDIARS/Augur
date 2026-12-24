// Domain: test-lifecycle
#include "authoring/targets.hpp"

#include "authoring/patterns.hpp"
#include "support/collate.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <set>

namespace augur::authoring {

namespace {

constexpr std::array<std::string_view, 4> priorities{"critical", "high", "medium", "low"};

// 知らない項目は形が決まっていないので、欲しい型のときだけ返す
const Json* member(const Json* value, const char* key) {
    if (value == nullptr || !value->is_object()) return nullptr;
    const auto it = value->find(key);
    return it == value->end() ? nullptr : &*it;
}
const Json* record_member(const Json* value, const char* key) {
    const Json* found = member(value, key);
    return found != nullptr && found->is_object() ? found : nullptr;
}
std::vector<const Json*> items_member(const Json* value, const char* key) {
    std::vector<const Json*> out;
    const Json* found = member(value, key);
    if (found != nullptr && found->is_array())
        for (const Json& item : *found) out.push_back(&item);
    return out;
}

std::optional<double> distance_of(const Json* value) {
    for (const char* key : {"distance", "depth", "hops"})
        if (const Json* found = member(value, key); found != nullptr && found->is_number())
            if (const double number = found->get<double>(); std::isfinite(number)) return number;
    return std::nullopt;
}

using Distances = std::map<std::string, double>;

// 分析のどこにあっても、anchor と入口までの距離を持つ所を拾う。同じ anchor は一番近いもの
void collect_distances(const Json& value, Distances& out) {
    if (value.is_array()) {
        for (const Json& child : value) collect_distances(child, out);
        return;
    }
    if (!value.is_object()) return;
    if (const Json* anchor = member(&value, "anchor"); anchor != nullptr && anchor->is_string()) {
        const auto add = [&](const Json* item) {
            if (const auto distance = distance_of(item)) {
                const auto [it, first] = out.emplace(anchor->get<std::string>(), *distance);
                if (!first) it->second = std::min(it->second, *distance);
            }
        };
        add(&value);
        for (const Json* entry : items_member(&value, "nearestEntries")) add(entry);
    }
    for (const auto& [key, child] : value.items()) collect_distances(child, out);
}

struct AnchoredSubject {
    std::string anchor;
    Subject subject;
};

std::vector<AnchoredSubject> changed_subjects(const Json& analysis) {
    std::vector<AnchoredSubject> out;
    for (const Json& file : analysis.at("diff").at("files"))
        for (const char* key : {"added", "changed"})
            for (const Json& item : file.at(key)) {
                if (item.at("anchor").is_null()) continue;
                Subject subject{text_of(item, "name"), normalize_path(text_of(file, "path")),
                                item.at("line").get<double>(), std::nullopt};
                if (item.contains("signature")) subject.signature = text_of(item, "signature");
                out.push_back({text_of(item, "anchor"), std::move(subject)});
            }
    std::stable_sort(out.begin(), out.end(), [](const auto& left, const auto& right) {
        return locale_compare(left.anchor, right.anchor) < 0;
    });
    return out;
}

std::optional<std::string> domain_priority(const TestsConfig& config,
                                           const std::vector<std::string>& domains) {
    std::optional<std::string> best;
    for (const std::string& domain : domains) {
        const auto it = config.quota.domains.find(domain);
        if (it == config.quota.domains.end() || !it->second.priority) continue;
        if (!best || priority_rank(*it->second.priority) < priority_rank(*best))
            best = it->second.priority;
    }
    return best;
}

std::vector<std::string> risks_for(const Json& analysis, const Subject& subject) {
    static const std::vector<std::string> allowed{"boundary",      "memory_safety",
                                                  "authorization", "state_transition",
                                                  "concurrency",   "contract"};
    std::vector<std::string> risks;
    for (const Json* domain : items_member(record_member(&analysis, "focusedTesting"), "domains")) {
        const std::vector<const Json*> targets = items_member(domain, "targets");
        const bool about_subject =
            std::any_of(targets.begin(), targets.end(), [&](const Json* target) {
                if (!target->is_object()) return false;
                const Json *symbol = member(target, "symbol"), *file = member(target, "file");
                return (symbol != nullptr && *symbol == subject.symbol) ||
                       (file != nullptr && file->is_string() &&
                        normalize_path(file->get<std::string>()) == subject.file);
            });
        if (!about_subject) continue;
        for (const char* key : {"risks", "inferredRisks"})
            for (const Json* risk : items_member(domain, key))
                if (risk->is_string() && contains(allowed, risk->get<std::string>()))
                    risks.push_back(risk->get<std::string>());
    }
    if (risks.empty()) risks.emplace_back("contract");
    return sorted_unique(risks);
}

// /\b(?:fix(?:e[ds])?|bug|defect|regression|issue|incident)\b|problem[_/-]logs?/i
bool mentions_bug_fix(std::string_view original) {
    const std::string text = lapilli::text::ascii_lower(original);
    for (const char* phrase : {"problem_log", "problem/log", "problem-log"})
        if (text.find(phrase) != std::string::npos) return true;
    static const std::set<std::string, std::less<>> words{
        "fix", "fixed", "fixes", "bug", "defect", "regression", "issue", "incident"};
    for (std::size_t at = 0; at < text.size();) {
        std::size_t end = at;
        while (end < text.size() && is_word(text[end])) ++end;
        if (words.contains(std::string_view(text).substr(at, end - at))) return true;
        at = end + 1;
    }
    return false;
}

} // namespace

Domains domains_of(const Json& record) {
    const Json& domains = record.at("domains");
    return {texts_of(domains, "business"), texts_of(domains, "program")};
}

Json Subject::json() const {
    Json out{{"symbol", symbol}, {"file", file}, {"line", line}};
    if (signature) out["signature"] = *signature;
    return out;
}

int priority_rank(const std::string& priority) {
    return static_cast<int>(std::find(priorities.begin(), priorities.end(), priority) -
                            priorities.begin());
}

PriorityDecision priority_for(const PriorityFacts& facts, const std::string& kind) {
    const bool near_entry = facts.nearest_entry_distance && *facts.nearest_entry_distance <= 1;
    int score = facts.incident ? 60 : 0;
    score += facts.fan_in >= 5 ? 25 : facts.fan_in >= 2 ? 10 : 0;
    score += near_entry ? 20 : 0;
    score += facts.cyclomatic >= 10 ? 15 : facts.cyclomatic >= 5 ? 8 : 0;
    score += facts.touches_error_violation ? 15 : 0;
    score += facts.domain_priority == "critical" ? 15 : facts.domain_priority == "high" ? 8 : 0;
    score += facts.added ? 5 : 0;
    return {score,
            score >= 60   ? "critical"
            : score >= 40 ? "high"
            : score >= 20 ? "medium"
                          : "low",
            near_entry || (kind == "assurance" && facts.fan_in >= 5)};
}

bool has_bug_fix_evidence(const Json& analysis, const std::string& additional) {
    if (mentions_bug_fix(additional)) return true;
    const Json* pull_request = record_member(&analysis, "pullRequest");
    if (pull_request == nullptr) pull_request = record_member(&analysis, "pr");
    for (const Json* source : {&analysis, pull_request})
        for (const char* key : {"title", "body", "description", "ref"})
            if (const Json* text = member(source, key); text != nullptr && text->is_string())
                if (mentions_bug_fix(text->get<std::string>())) return true;
    return false;
}

Expected<Domains> domains_for(const std::string& anchor, const std::string& file,
                              const Json* analysis, const Json& program) {
    Domains out;
    const Json normalized(normalize_path(file));
    for (const Json& module : program.at("modules")) {
        const Json& files = module.at("files");
        if (!module.at("layer").is_null() &&
            std::find(files.begin(), files.end(), normalized) != files.end())
            out.program.push_back(text_of(module, "layer") + ":" + text_of(module, "moduleId"));
    }
    if (out.program.empty())
        return Unexpected(
            failed("Anatomia did not return a program domain for " + anchor + " (" + file + ")"));
    out.program = sorted_unique(out.program);
    if (analysis != nullptr)
        for (const Json& domain : analysis->at("domain").at("targetDomains"))
            if (contains(texts_of(domain, "changedAnchors"), anchor))
                out.business.push_back(text_of(domain, "name"));
    out.business = sorted(std::move(out.business));
    return out;
}

Expected<std::vector<Candidate>> derive_pr_targets(const TargetInput& input) {
    std::map<std::string, const Json*> metrics;
    for (const Json& metric : input.analysis.at("quality").at("changedFunctions"))
        metrics[text_of(metric, "anchor")] = &metric;
    const std::vector<std::string> added =
        texts_of(input.analysis.at("diff").at("anchors"), "added");
    std::set<std::string> covered, violations;
    for (const TestRecord& test : input.registry)
        if (test.at("status") == "active")
            for (const std::string& anchor : texts_of(test, "anchors")) covered.insert(anchor);
    for (const Json& violation : input.analysis.at("architecture").at("changedViolations"))
        if (violation.at("severity") == "error")
            for (const Json& location : violation.at("locations"))
                violations.insert(text_of(location, "anchor"));
    const bool bug_fix = has_bug_fix_evidence(input.analysis, input.bug_fix_evidence);
    Distances distances;
    collect_distances(input.analysis, distances);

    std::vector<Candidate> out;
    for (const auto& [anchor, subject] : changed_subjects(input.analysis)) {
        Candidate candidate;
        candidate.kind = "assurance";
        candidate.key = "assurance:" + anchor;
        AUGUR_TRY(candidate.domains,
                  domains_for(anchor, subject.file, &input.analysis, input.program));
        candidate.anchors = {anchor};
        if (const auto it = input.impacted.find(anchor); it != input.impacted.end())
            candidate.impacted = sorted_unique(it->second);
        candidate.subject = subject;
        candidate.risks = risks_for(input.analysis, subject);
        PriorityFacts& facts = candidate.facts;
        if (const auto it = metrics.find(anchor); it != metrics.end()) {
            facts.fan_in = it->second->at("fanIn").get<double>();
            facts.cyclomatic = it->second->at("cyclomatic").get<double>();
        }
        if (const auto it = distances.find(anchor); it != distances.end())
            facts.nearest_entry_distance = it->second;
        facts.touches_error_violation = violations.contains(anchor);
        facts.domain_priority = domain_priority(input.config, candidate.domains.business);
        facts.added = contains(added, anchor);
        if (bug_fix) {
            out.push_back(candidate);
            out.back().kind = "regression";
            out.back().key = "regression:" + anchor;
        }
        if (covered.contains(anchor)) candidate.drop_reason = "covered";
        out.push_back(std::move(candidate));
    }
    std::stable_sort(out.begin(), out.end(), [](const Candidate& left, const Candidate& right) {
        return locale_compare(left.key, right.key) < 0;
    });
    return out;
}

} // namespace augur::authoring
