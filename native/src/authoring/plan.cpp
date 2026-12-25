// Domain: test-lifecycle
#include "authoring/plan.hpp"

#include "authoring/briefs.hpp"
#include "authoring/incident.hpp"
#include "authoring/patterns.hpp"
#include "authoring/quota.hpp"
#include "ledger/git.hpp"
#include "planning/operations.hpp"
#include "support/files.hpp"
#include "support/js_text.hpp"

#include <algorithm>
#include <atomic>
#include <iterator>
#include <map>
#include <set>
#include <thread>

namespace augur::authoring {

namespace {

Error input_error(std::string message) { return failed(std::move(message), 1); }

const zod::Schema& input_schema() {
    using namespace zod;
    static const SchemaPtr instance = [] {
        const auto text = optional(string());
        const auto flag = optional(boolean());
        const auto pr = object({{"type", literal("pr")},
                                {"analysis", unknown()},
                                {"analysisFile", text},
                                {"analyze", flag},
                                {"noImpact", flag},
                                {"base", text},
                                {"ref", text},
                                {"pr", text},
                                {"title", text},
                                {"body", text},
                                {"request", unknown()}})
                            ->passthrough();
        const auto incident =
            object({{"type", literal("incident")}, {"file", string()->min(1)}, {"noImpact", flag}})
                ->passthrough();
        const auto experience = object({{"type", literal("experience")},
                                        {"ref", string()},
                                        {"request", unknown()},
                                        {"analysis", unknown()},
                                        {"noImpact", flag}})
                                    ->passthrough();
        return SchemaPtr(
            object({{"repoPath", string()},
                    {"source", discriminated_union("type", {{"pr", pr},
                                                            {"incident", incident},
                                                            {"experience", experience}})}})
                ->strict());
    }();
    return *instance;
}

std::string text_or(const Json& object, const char* key, std::string fallback) {
    return object.contains(key) ? text_of(object, key) : std::move(fallback);
}

// 1 つのリポについて、計画の間ずっと使うもの
struct Workspace {
    std::string repo_path;
    TestsConfig config;
    Layout layout;
    TestRecords registry;
    Json program;
};

Expected<Json> parse_analysis(const Json& raw) {
    auto parsed = parse_with(*pr_review_schema(), raw);
    if (!parsed)
        return Unexpected(input_error("analysis does not satisfy the PrDiffReview contract: " +
                                      issue_list(parsed.error())));
    return parsed;
}

bool without_impact(const Json& source) {
    return source.contains("noImpact") && source.at("noImpact").get<bool>();
}

Expected<Json> analysis_for(const Json& source, const Workspace& workspace,
                            const PlanDependencies& dependencies) {
    if (source.contains("analysis")) return parse_analysis(source.at("analysis"));
    if (source.at("type") == "experience")
        return Unexpected(
            input_error("experience planning requires analysis for program-domain placement"));
    if (source.contains("analysisFile")) {
        const auto raw = read_json(resolve_path(text_of(source, "analysisFile")));
        if (!raw)
            return Unexpected(
                input_error("analysis file is not valid JSON: " + raw.error().message));
        return parse_analysis(*raw);
    }
    std::optional<std::string> base;
    if (source.contains("base")) base = text_of(source, "base");
    std::optional<int> caller_depth;
    if (!without_impact(source)) caller_depth = workspace.config.caller_depth;
    return dependencies.analyze(workspace.repo_path, base, caller_depth);
}

using Impact = std::map<std::string, std::vector<std::string>>;

// 変わった関数ごとの呼び出し元。分析に入っていない分だけ聞く。Anatomia は 1 回ごとに起動するので、
// 4 つまで並べる
Expected<Impact> impact_by_anchor(const Json& analysis, const Workspace& workspace, bool no_impact,
                                  const PlanDependencies& dependencies) {
    const std::vector<std::string> pending = changed_anchors(analysis);
    std::map<std::string, double> fan_in;
    for (const Json& metric : analysis.at("quality").at("changedFunctions"))
        fan_in[text_of(metric, "anchor")] = metric.at("fanIn").get<double>();
    const auto reported = reported_callers(analysis, workspace.config.caller_depth);
    std::vector<std::vector<std::string>> found(pending.size());
    std::vector<std::optional<Error>> errors(pending.size());
    std::atomic<std::size_t> cursor = 0;
    std::atomic<bool> stop = false;
    const auto work = [&] {
        for (std::size_t at = cursor++; at < pending.size() && !stop; at = cursor++) {
            const std::string& anchor = pending[at];
            const auto known = fan_in.find(anchor);
            if (no_impact || (known != fan_in.end() && known->second == 0)) continue;
            if (const auto listed = reported.find(anchor); listed != reported.end()) {
                std::copy_if(listed->second.begin(), listed->second.end(),
                             std::back_inserter(found[at]),
                             [&](const std::string& caller) { return caller != anchor; });
                continue;
            }
            const auto hits =
                dependencies.callers(anchor, workspace.repo_path, workspace.config.caller_depth);
            if (!hits) {
                errors[at] = hits.error();
                stop = true;
                continue;
            }
            for (const Json& hit : *hits)
                if (!hit.at("anchor").is_null() && hit.at("anchor") != anchor)
                    found[at].push_back(text_of(hit, "anchor"));
        }
    };
    {
        std::vector<std::jthread> workers;
        for (std::size_t i = 0; i < std::min<std::size_t>(4, pending.size()); ++i)
            workers.emplace_back(work);
    }
    for (std::optional<Error>& error : errors)
        if (error) return Unexpected(std::move(*error));
    Impact out;
    for (std::size_t at = 0; at < pending.size(); ++at) out[pending[at]] = sorted_unique(found[at]);
    return out;
}

// 計画の規則 (planning) に渡す依頼。source に無ければ、分析に入っている体験の目標から組み立てる。
// どちらも無ければ空
std::optional<Json> engine_request(const Json& source, const Json& analysis) {
    if (source.contains("request")) return source.at("request");
    if (!analysis.contains("experienceGoals") || !analysis.at("experienceGoals").is_array() ||
        analysis.at("experienceGoals").empty())
        return std::nullopt;
    Json out{
        {"objective",
         {{"kind", "unknown"}, {"description", "Derive experience guardrails for this change."}}}};
    for (const char* key : {"experienceGoals", "project", "runtimeSignals", "constraints"})
        if (analysis.contains(key)) out[key] = analysis.at(key);
    return out;
}

// 計画の規則が予算を付けた提案ごとに、番人を 1 つ。提案の指すファイルの関数か、最初の関数に置く
Expected<std::vector<Candidate>> experience_guardrails(const Json& source, const Json& analysis,
                                                       const Workspace& workspace) {
    std::vector<Candidate> out;
    const std::optional<Json> request = engine_request(source, analysis);
    if (!request) return out;
    AUGUR_TRY(const Json response, planning::create_plan(*request));
    AUGUR_TRY(std::vector<Candidate> subjects,
              derive_pr_targets({analysis, workspace.program, {}, {}, workspace.config, ""}));
    std::erase_if(subjects, [](const Candidate& item) { return item.kind != "assurance"; });
    if (subjects.empty()) return out;
    for (const Json& suggestion : response.at("testPlan").at("suggestions")) {
        if (!suggestion.contains("budget")) continue;
        const std::vector<std::string> files = suggestion.contains("targetFiles")
                                                   ? texts_of(suggestion, "targetFiles")
                                                   : std::vector<std::string>{};
        const auto named =
            std::find_if(subjects.begin(), subjects.end(),
                         [&](const Candidate& item) { return contains(files, item.subject.file); });
        Candidate guardrail = named == subjects.end() ? subjects.front() : *named;
        std::string number = std::to_string(out.size());
        number.insert(0, number.size() < 3 ? 3 - number.size() : 0, '0');
        guardrail.key = "guardrail:" + guardrail.anchors[0] + ":" + number;
        guardrail.kind = "guardrail";
        guardrail.subject.signature =
            text_of(suggestion, "title") + ": " + stringify(suggestion.at("budget"));
        guardrail.risks = {"contract"};
        guardrail.drop_reason.reset();
        out.push_back(std::move(guardrail));
    }
    return out;
}

struct Selection {
    std::vector<Json> targets, dropped;
};
// 置き場所と依頼文を付け、除く理由のあるものを分ける
Expected<Selection> materialize(const std::vector<Candidate>& candidates,
                                const Workspace& workspace) {
    Selection out;
    for (const Candidate& candidate : candidates) {
        AUGUR_TRY(Json target, materialize_target(candidate, workspace.registry, workspace.layout,
                                                  workspace.program));
        if (candidate.drop_reason)
            out.dropped.push_back({{"target", target}, {"reason", *candidate.drop_reason}});
        else
            out.targets.push_back(std::move(target));
    }
    return out;
}

// 対象が決まった後の、計画の残りの項目
void fill(Json& plan, Selection selection, const Workspace& workspace) {
    QuotaResult quota =
        apply_quota(std::move(selection.targets), workspace.registry, workspace.config);
    std::vector<Json> dropped = std::move(selection.dropped);
    dropped.insert(dropped.end(), quota.dropped.begin(), quota.dropped.end());
    sort_by_target_key(dropped);
    plan["status"] = quota.targets.empty() ? "empty" : "ready";
    plan["blockers"] = Json::array();
    plan["targets"] = quota.targets;
    plan["dropped"] = dropped;
    plan["quota"] = quota.quota;
}

// 計画を作る単位。知らせる先が無ければ、何もしない
struct PlanSteps {
    Step source, impact, guardrails, targets, store;

    explicit PlanSteps(const Step& root)
        : source(root.begin({.name = "source"})),
          impact(source.begin({.name = "impact"})),
          guardrails(root.plan({.name = "guardrails", .after = source.unit(), .required = false})),
          targets(root.plan({.name = "targets", .after = guardrails.unit()})),
          store(root.plan({.name = "store", .after = targets.unit()})) {}

    // 変更を読む間の失敗。Anatomia の失敗は impact に、ほかは渡された入力の失敗として source
    // に付ける
    template <class T>
    Expected<T> reading(Expected<T> result) {
        if (result) return result;
        const Error error = because(result.error(), "input-invalid");
        if (is_stopped(error) || error.reason.starts_with("anatomia-"))
            impact.fail(error);
        else
            impact.done();
        source.fail(error);
        return Unexpected(error);
    }
    void read(const std::string& kind, std::size_t changed, std::size_t impacted) {
        impact.done({{"changed", changed}, {"impacted", impacted}});
        source.done({{"kind", kind}, {"changed", changed}, {"impacted", impacted}});
    }
    // 番人を調べない計画 (障害と、置き場の決まらない変更)
    void without_guardrails() {
        if (guardrails.start())
            guardrails.done({{"webApi", false}, {"guardrails", 0}, {"diagnostics", Json::array()}});
    }
};

// 知らせる対象の一覧。全部は保存した計画から読む
Json target_list(const Json& plan) {
    constexpr std::size_t most = 100;
    Json out = Json::array();
    for (const Json& target : plan.at("targets")) {
        if (out.size() == most) break;
        const Json& program = target.at("domains").at("program");
        out.push_back({{"key", target.at("key")},
                       {"kind", target.at("kind")},
                       {"domain", program.empty() ? Json() : program[0]},
                       {"file", target.at("file")}});
    }
    return out;
}

struct Choice {
    std::vector<Candidate> candidates;
    std::vector<std::string> blockers; // 置き場の決まらない関数。あれば、対象は作らない
    std::optional<Json> guardrail_sources;
};
// 対象を決めて保存する。plan には、対象より前の項目が入っている
Expected<Json> finish_plan(Json plan, Choice choice, const Workspace& workspace,
                           const PlanStore& plans, PlanSteps& steps) {
    if (!steps.targets.start()) return Unexpected(steps.targets.not_started());
    AUGUR_TRY(Selection selection, steps.targets.guard(materialize(choice.candidates, workspace)));
    fill(plan, std::move(selection), workspace);
    if (!choice.blockers.empty()) {
        plan["status"] = "blocked_by_domain";
        plan["blockers"] = choice.blockers;
    }
    if (choice.guardrail_sources) plan["guardrailSources"] = std::move(*choice.guardrail_sources);
    steps.targets.done({{"status", plan.at("status")}, {"targets", target_list(plan)}});
    if (!steps.store.start()) return Unexpected(steps.store.not_started());
    AUGUR_TRY(Json saved,
              steps.store.guard(
                  because(plans.save(std::move(plan), workspace.repo_path), "write-failed", true)));
    steps.store.done({{"planId", saved.at("planId")}}, StepEffect::committed);
    return saved;
}

Expected<Json> plan_incident(const std::string& reference, const Workspace& workspace,
                             const PlanStore& plans, const RunStore& runs,
                             const PlanDependencies& dependencies, PlanSteps& steps) {
    const std::string& repo = workspace.repo_path;
    AUGUR_TRY(
        const std::vector<IncidentAnchor> incidents,
        steps.reading(intake_incident(
            reference, {[&](const std::string& name) { return dependencies.find(name, repo); },
                        [&](const std::string& task) { return dependencies.where(task, repo); },
                        runs, workspace.registry})));
    std::vector<Candidate> candidates;
    std::size_t impacted = 0;
    for (const IncidentAnchor& incident : incidents) {
        AUGUR_TRY(const std::vector<Json> callers,
                  steps.reading(
                      dependencies.callers(incident.anchor, repo, workspace.config.caller_depth)));
        Candidate candidate;
        candidate.key = "regression:" + incident.anchor;
        candidate.kind = "regression";
        if (incident.domains)
            candidate.domains = *incident.domains;
        else {
            AUGUR_TRY(candidate.domains,
                      steps.reading(domains_for(incident.anchor, incident.subject.file, nullptr,
                                                workspace.program)));
        }
        candidate.anchors = {incident.anchor};
        for (const Json& hit : callers)
            if (!hit.at("anchor").is_null()) candidate.impacted.push_back(text_of(hit, "anchor"));
        impacted += candidate.impacted.size();
        candidate.subject = incident.subject;
        candidate.risks = {"boundary", "state_transition"};
        candidate.facts.incident = true;
        candidate.incident = Json{{"log", incident.log},
                                  {"failure", incident.failure},
                                  {"expectedAfterFix", incident.expected_after_fix}};
        candidates.push_back(std::move(candidate));
    }
    AUGUR_TRY(const GitMetadata git, steps.reading(read_git_metadata(repo)));
    steps.read("incident", incidents.size(), impacted);
    steps.without_guardrails();
    Json plan{{"repository", workspace.config.repository},
              {"headSha", git.head_sha},
              {"source", {{"type", "incident"}, {"ref", reference}}}};
    return finish_plan(std::move(plan), {std::move(candidates), {}, std::nullopt}, workspace, plans,
                       steps);
}

// 体験の目標と応答時間の番人を choice に足す。Elegantia に届かなくても、既定の番人で続ける
Expected<Done> add_guardrails(Choice& choice, const Json& source, const Json& analysis,
                              const Workspace& workspace, const LatencyDependencies& sources,
                              Step& step) {
    const std::size_t before = choice.candidates.size();
    AUGUR_TRY(std::vector<Candidate> experience,
              experience_guardrails(source, analysis, workspace));
    std::move(experience.begin(), experience.end(), std::back_inserter(choice.candidates));
    LatencyPlan latency = plan_latency_guardrails(
        {workspace.repo_path, analysis, workspace.program, workspace.registry, choice.candidates},
        sources);
    std::move(latency.candidates.begin(), latency.candidates.end(),
              std::back_inserter(choice.candidates));
    const std::string asked = text_of(latency.sources.at("elegantia"), "status");
    if (asked == "ok" || asked == "not_queried")
        step.done({{"webApi", latency.sources.at("webApi")},
                   {"guardrails", choice.candidates.size() - before},
                   {"diagnostics", latency.sources.at("diagnostics")}});
    else
        step.fail(because(failed("Elegantia " + asked), "catalog-unreachable", true));
    choice.guardrail_sources = std::move(latency.sources);
    return Done{};
}

// repository・headSha・source
Expected<Json> plan_header(const Json& source, const Json& analysis, const Workspace& workspace) {
    const std::string type = text_of(source, "type");
    Json origin{
        {"type", type},
        {"ref", type == "experience"
                    ? text_of(source, "ref")
                    : text_or(source, "pr", text_or(source, "ref", text_or(source, "base", "")))}};
    if (source.contains("analysis") || source.contains("analysisFile"))
        origin["analysis"] = "sha256:" + sha256_hex(stringify(reorder_keys(analysis)));
    const Json& diff = analysis.at("diff");
    std::string head;
    if (diff.contains("head") && !diff.at("head").is_null())
        head = text_of(diff, "head");
    else {
        AUGUR_TRY(const GitMetadata git, read_git_metadata(workspace.repo_path));
        head = git.head_sha;
    }
    return Json{{"repository", workspace.config.repository}, {"headSha", head}, {"source", origin}};
}

} // namespace

PlanDependencies PlanDependencies::system(const std::string& home, const std::atomic<bool>* stop) {
    Anatomia anatomia = Anatomia::locate(home);
    anatomia.stop = stop;
    // 形の合わない答えは、頼み方を変えても直らない
    const auto read = [](auto answer) { return because(std::move(answer), "anatomia-bad-output"); };
    return {
        [=](const std::string& repo, const std::optional<std::string>& base,
            const std::optional<int>& caller_depth) {
            return read(anatomia.pr_review(repo, base, caller_depth));
        },
        [=](const std::string& repo) { return read(anatomia.domains_program(repo)); },
        [=](const std::string& name, const std::string& repo, int depth) {
            return read(anatomia.callers(name, repo, depth));
        },
        [=](const std::string& name, const std::string& repo) {
            return read(anatomia.find(name, repo));
        },
        [=](const std::string& task, const std::string& repo) {
            return read(anatomia.where(task, repo));
        },
        {[=](const std::string& repo) { return read(anatomia.entrypoints(repo)); },
         read_repo_services,
         [home] {
             return fetch_antipatterns(
                 resolve_service_base_url("elegantia", default_ars_root(home)));
         }},
    };
}

Expected<Json> create_test_plan(const std::string& repo_path, const std::optional<Json>& raw_source,
                                const PlanStore& plans, const RunStore& runs,
                                const PlanDependencies& dependencies, const Step& root) {
    Json raw{{"repoPath", repo_path}};
    if (raw_source) raw["source"] = *raw_source;
    const auto parsed = parse_with(input_schema(), raw);
    if (!parsed) return Unexpected(input_error(issue_list(parsed.error())));
    const Json source = parsed->at("source");

    PlanSteps steps(root);
    Workspace workspace;
    workspace.repo_path = resolve_path(repo_path);
    AUGUR_TRY(workspace.config, steps.reading(load_tests_config(workspace.repo_path)));
    workspace.layout = layout_of(workspace.config);
    AUGUR_TRY(workspace.registry, steps.reading(load_registry(workspace.repo_path)));
    AUGUR_TRY(workspace.program, steps.reading(dependencies.domains(workspace.repo_path)));
    if (source.at("type") == "incident")
        return plan_incident(text_of(source, "file"), workspace, plans, runs, dependencies, steps);

    AUGUR_TRY(const Json analysis, steps.reading(analysis_for(source, workspace, dependencies)));
    if (!analysis.at("diff").at("available").get<bool>())
        return steps.reading(
            Expected<Json>(Unexpected(input_error("analysis.diff.available must be true"))));
    AUGUR_TRY(Json plan, steps.reading(plan_header(source, analysis, workspace)));
    Choice choice;
    choice.blockers =
        sorted(texts_of(analysis.at("domain").at("dualLayer"), "unclassifiedAnchors"));
    const std::string kind = source.contains("analysisFile") ? "analysis" : "analyze";
    if (!choice.blockers.empty()) {
        steps.read(kind, changed_anchors(analysis).size(), 0);
        steps.without_guardrails();
        return finish_plan(std::move(plan), std::move(choice), workspace, plans, steps);
    }

    AUGUR_TRY(
        const Impact impacted,
        steps.reading(impact_by_anchor(analysis, workspace, without_impact(source), dependencies)));
    const std::string evidence = source.at("type") == "pr" ? text_or(source, "title", "") + "\n" +
                                                                 text_or(source, "body", "")
                                                           : "";
    AUGUR_TRY(choice.candidates,
              steps.reading(derive_pr_targets({analysis, workspace.program, impacted,
                                               workspace.registry, workspace.config, evidence})));
    std::set<std::string> callers;
    for (const auto& [anchor, found] : impacted) callers.insert(found.begin(), found.end());
    steps.read(kind, impacted.size(), callers.size());

    if (!steps.guardrails.start()) return Unexpected(steps.guardrails.not_started());
    AUGUR_TRY([[maybe_unused]] const Done added,
              steps.guardrails.guard(add_guardrails(choice, source, analysis, workspace,
                                                    dependencies.latency, steps.guardrails)));
    return finish_plan(std::move(plan), std::move(choice), workspace, plans, steps);
}

} // namespace augur::authoring
