#include "authoring/guardrails.hpp"

#include "authoring/briefs.hpp"
#include "authoring/patterns.hpp"
#include "support/collate.hpp"

#include "lapilli/ordered.hpp"
#include "lapilli/text.hpp"

#include <algorithm>
#include <optional>

namespace augur::authoring {

namespace {

const Json& default_budget() {
    static const Json budget{
        {"metric", "api_latency"}, {"threshold", 1000}, {"unit", "ms"}, {"percentile", 95}};
    return budget;
}

Json budget_of(const Json& augur) {
    Json out{{"metric", augur.at("metric")},
             {"threshold", augur.at("threshold")},
             {"unit", augur.at("unit")}};
    if (augur.contains("percentile")) out["percentile"] = augur.at("percentile");
    if (augur.contains("scope"))
        if (const std::string scope = lapilli::text::js_trim(text_of(augur, "scope"));
            !scope.empty() && scope != "*")
            out["scope"] = scope;
    return out;
}

struct Placement {
    std::string anchor;
    Subject subject;
    Domains domains;
    bool on_route = false;
};

std::optional<Placement> place_guardrail(const std::vector<HttpRoute>& routes,
                                         const LatencyInput& input) {
    for (const HttpRoute& route : routes)
        if (auto domains = domains_for(route.anchor, route.file, &input.analysis, input.program))
            return Placement{route.anchor,
                             {route.symbol, route.file, route.line, std::nullopt},
                             std::move(domains).value(),
                             true};
    const auto first = std::find_if(input.candidates.begin(), input.candidates.end(),
                                    [](const Candidate& item) { return item.kind == "assurance"; });
    if (first == input.candidates.end() || first->anchors.empty()) return std::nullopt;
    Placement out{first->anchors[0], first->subject, first->domains, false};
    out.subject.signature.reset();
    return out;
}

bool is_covered(const TestRecords& registry, const std::string& budget) {
    return std::any_of(registry.begin(), registry.end(), [&](const TestRecord& test) {
        return test.at("status") != "retired" && test.at("kind") == "guardrail" &&
               test.contains("tags") &&
               contains(texts_of(test, "tags"), std::string(latency_tag_prefix) + budget);
    });
}

Candidate guardrail_candidate(const BudgetGroup& group, const Placement& placement,
                              const std::vector<std::string>& impacted,
                              const TestRecords& registry) {
    Candidate out;
    out.key = std::string(latency_key_prefix) + group.key;
    out.kind = "guardrail";
    out.domains = placement.domains;
    out.anchors = {placement.anchor};
    out.impacted = impacted;
    out.subject = placement.subject;
    out.subject.signature = "Latency guardrail (" +
                            std::string(group.is_default ? "EG-C01/KR-C01a" : "Elegantia") +
                            "): " + describe_budget(group.budget) +
                            (group.elegantia_refs.empty()
                                 ? ""
                                 : " [" + lapilli::text::js_join(group.elegantia_refs, ", ") + "]");
    out.risks = {"contract"};
    if (placement.on_route) out.facts.nearest_entry_distance = 0;
    out.budget = group.budget;
    out.elegantia_refs = group.elegantia_refs;
    if (is_covered(registry, group.key)) out.drop_reason = "covered";
    return out;
}

// Anatomia の入口の schema が落ちたとき、Node 版は ZodError#message をそのまま書く
std::string message_of(const Error& error) {
    return error.issues.empty() ? error.message : zod_error_message(error.issues, Json::object());
}

} // namespace

std::string budget_key(const Json& budget) {
    return text_of(budget, "metric") + ":" +
           (budget.contains("percentile") ? "p" + number_text(budget.at("percentile").get<double>())
                                          : "any") +
           ":<=" + number_text(budget.at("threshold").get<double>()) + text_of(budget, "unit") +
           ":" + (budget.contains("scope") ? text_of(budget, "scope") : "*");
}

std::vector<BudgetGroup> merge_latency_budgets(const ElegantiaSource& source) {
    lapilli::OrderedMap<std::string, BudgetGroup> groups;
    const auto add = [&](const Json& budget, bool is_default) -> BudgetGroup& {
        const std::string key = budget_key(budget);
        if (!groups.has(key)) groups.set(key, {key, budget, {}, is_default});
        return *groups.get(key);
    };
    add(default_budget(), true);
    for (const Json& item : source.items) {
        if (!item.contains("augur") || item.at("augur").is_null()) continue;
        BudgetGroup& group = add(budget_of(item.at("augur")), false);
        group.elegantia_refs.push_back(text_of(item, "id"));
    }
    std::vector<BudgetGroup> out;
    for (auto& [key, group] : groups) {
        group.elegantia_refs = sorted_unique(group.elegantia_refs);
        out.push_back(group);
    }
    std::stable_sort(out.begin() + 1, out.end(), [](const BudgetGroup& left, const auto& right) {
        return locale_compare(left.key, right.key) < 0;
    });
    return out;
}

LatencyPlan plan_latency_guardrails(const LatencyInput& input, const LatencyDependencies& sources) {
    std::vector<std::string> diagnostics, reasons;
    std::vector<HttpRoute> routes;
    if (const auto graph = sources.entrypoints(input.repo_path))
        routes = http_routes_from(*graph, repo_source_reader(input.repo_path));
    else
        diagnostics.push_back("Anatomia entrypoints unavailable; HTTP routes not detected: " +
                              message_of(graph.error()));
    if (!routes.empty())
        reasons.push_back("Anatomia http-route entries: " + std::to_string(routes.size()));
    if (const auto services = sources.services(input.repo_path)) {
        for (const CatalogService& service : *services)
            if (service.port)
                reasons.push_back("Excubitor catalog service " + service.code + " declares port " +
                                  std::to_string(*service.port));
    } else {
        diagnostics.push_back("Excubitor catalog fragment unreadable: " + services.error().message);
    }

    const bool web_api = !reasons.empty();
    const ElegantiaSource elegantia =
        web_api ? sources.antipatterns()
                : ElegantiaSource{"not_queried", "not a Web/API service", std::nullopt, {}};
    if (web_api && elegantia.status != "ok")
        diagnostics.push_back(
            "Elegantia " + elegantia.status +
            "; planned with the default latency guardrail only: " + elegantia.detail.value_or(""));

    LatencyPlan out;
    const std::vector<BudgetGroup> groups = merge_latency_budgets(elegantia);
    if (web_api) {
        if (const auto placement = place_guardrail(routes, input)) {
            std::vector<std::string> impacted;
            for (const HttpRoute& route : routes)
                if (route.anchor != placement->anchor) impacted.push_back(route.anchor);
            impacted = sorted_unique(impacted);
            for (const BudgetGroup& group : groups)
                out.candidates.push_back(
                    guardrail_candidate(group, *placement, impacted, input.registry));
        } else {
            diagnostics.emplace_back(
                "latency guardrail could not be placed: no HTTP route or "
                "changed subject has a program domain");
        }
    }
    std::vector<std::string> refs;
    for (const BudgetGroup& group : groups)
        refs.insert(refs.end(), group.elegantia_refs.begin(), group.elegantia_refs.end());
    Json asked{{"status", elegantia.status}, {"refs", sorted_unique(refs)}};
    if (elegantia.detail) asked["detail"] = *elegantia.detail;
    if (elegantia.base_url) asked["baseUrl"] = *elegantia.base_url;
    out.sources = {{"webApi", web_api},
                   {"reasons", reasons},
                   {"diagnostics", diagnostics},
                   {"elegantia", asked}};
    return out;
}

} // namespace augur::authoring
