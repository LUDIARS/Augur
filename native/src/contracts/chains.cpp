// Domain: contract-observation
// 途中の状態を返す操作のうち、契約のもの (spec/interface/contract-operations.md)。
#include "anatomia/anatomia.hpp"
#include "app/chain_operation.hpp"
#include "contracts/inject_project.hpp"
#include "contracts/operations.hpp"
#include "contracts/project.hpp"
#include "contracts/report.hpp"
#include "contracts/summary.hpp"
#include "support/files.hpp"
#include "support/js_text.hpp"
#include "support/parallel.hpp"

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace augur {

using zod::Json;

namespace {

using Prepared = BasicExpected<ChainWork, ChainRefusal>;

std::shared_ptr<zod::StringSchema> text() { return zod::string()->min(1); }

BasicUnexpected<ChainRefusal> refused(const Error& error) {
    return BasicUnexpected(bad_request(error));
}
BasicUnexpected<ChainRefusal> refused(const std::string& message) {
    return refused(failed(message, 1));
}

std::string text_of(const Json& value) { return value.get<std::string>(); }

// ---- contract.report.read

// 契約ごとの判定。理由の文は、合わせてこの大きさまで載せる (値は 256 KiB までしか運べない)
constexpr std::size_t most_reason_bytes = 128 * 1024;

Json judged(const Json& summary) {
    constexpr std::size_t most_contracts = 500;
    std::size_t bytes = 0;
    Json out = Json::array();
    for (const Json& entry : summary.at("contracts")) {
        if (out.size() == most_contracts) break;
        Json reasons = Json::array();
        for (const Json& reason : entry.at("latestReasons")) {
            const std::string line = to_well_formed(
                js_cut(text_of(reason.at("phase")) + ": " + text_of(reason.at("reason")), 0, 300));
            bytes += line.size();
            if (bytes <= most_reason_bytes) reasons.push_back(line);
        }
        out.push_back({{"id", entry.at("id")},
                       {"state", entry.at("state")},
                       {"calls", entry.at("calls")},
                       {"violations", entry.at("violationTotal")},
                       {"reasons", std::move(reasons)}});
    }
    return out;
}

Expected<Json> accepted(const Json& summary) {
    AUGUR_TRY(Json items, contracts::to_acceptance_report(summary));
    for (Json& item : items) item["note"] = to_well_formed(js_cut(text_of(item["note"]), 0, 1000));
    return items;
}

Prepared report_read(const Json& params, const Io& io) {
    static const zod::SchemaPtr schema =
        zod::object({{"project", zod::optional(text())},
                     {"logs", zod::optional(text())},
                     {"since", zod::nullable(zod::string())},
                     {"acceptance", zod::optional(zod::boolean())}})
            ->strict();
    const auto checked = parse_with(*schema, params);
    if (!checked) return refused(checked.error());
    const auto path = [&](const char* key) -> std::optional<std::string> {
        if (!params.contains(key)) return std::nullopt;
        return resolve_path(io.cwd, text_of(params.at(key)));
    };
    const bool acceptance = params.contains("acceptance") && params.at("acceptance").get<bool>();
    contracts::ContractWindow window;
    if (const Json& since = params.at("since"); !since.is_null()) {
        window.since = contracts::normalize_contract_timestamp(since);
        if (!window.since) return refused("since: not an ISO 8601 instant");
    } else if (acceptance) {
        return refused("acceptance: needs `since`");
    }
    const std::string project = path("project").value_or(io.cwd);
    const std::string logs = contracts::resolve_logs_dir(project, path("logs"));
    return ChainWork([project, logs, window, acceptance](Step& root) -> Expected<Json> {
        std::optional<Step> judging;
        AUGUR_TRY(const contracts::ContractCollection collected,
                  contracts::collect_contracts_in_steps(project, logs, window, acceptance, root,
                                                        judging));
        const Json& summary = collected.summary;
        if (!judging->start()) return Unexpected(judging->not_started());
        Json data = summary.at("totals");
        data["undated"] = summary.at("diagnostics").at("undated");
        data["acceptance"] = Json();
        if (acceptance) {
            AUGUR_TRY(data["acceptance"], judging->guard(accepted(summary)));
        }
        judging->done({{"contracts", judged(summary)}});
        return data;
    });
}

// ---- contract.log.inject

struct InjectJob {
    std::string home;
    contracts::InjectAction action = contracts::InjectAction::scan;
    std::vector<std::string> projects;
    contracts::InjectOptions options;
    contracts::ContractSelection selection;
};

contracts::InjectAction action_of(const std::string& mode) {
    using contracts::InjectAction;
    if (mode == "apply") return InjectAction::apply;
    if (mode == "check") return InjectAction::check;
    if (mode == "remove") return InjectAction::remove;
    return InjectAction::scan;
}

// project ごとの、Anatomia から見た差分。宣言の無い project では聞かない
Expected<std::vector<std::optional<Json>>> ask_reviews(const InjectJob& job, const Step& root,
                                                       std::string& after) {
    std::vector<std::optional<Json>> reviews(job.projects.size());
    if (!job.selection.diff_base || job.selection.include_existing) return reviews;
    Step selection = root.begin({.name = "selection"});
    after = selection.unit();
    Anatomia anatomia = Anatomia::locate(job.home);
    anatomia.stop = root.stop();
    std::vector<std::optional<Error>> problems(job.projects.size());
    in_parallel(job.projects.size(), 4, [&](std::size_t at) {
        const std::string& project = job.projects[at];
        Step review = selection.plan({.name = "review", .key = std::to_string(at)});
        if (!review.start()) {
            problems[at] = review.not_started();
            return false;
        }
        if (!file_exists(contracts::manifest_path(project))) {
            review.done({{"changed", 0}});
            return true;
        }
        auto answer = review.guard(
            because(anatomia.pr_review(project, job.selection.diff_base), "anatomia-bad-output"));
        if (!answer) {
            problems[at] = answer.error();
            return false;
        }
        review.done({{"changed", changed_anchors(answer.value()).size()}});
        reviews[at] = std::move(answer).value();
        return true;
    });
    for (std::optional<Error>& problem : problems)
        if (problem) {
            selection.fail(*problem);
            return Unexpected(std::move(*problem));
        }
    selection.done();
    return reviews;
}

Expected<Json> inject_project(const InjectJob& job, const std::string& project,
                              const std::optional<Json>& review) {
    // C++ 以外の差し込みは、TypeScript の構文解析を持つ Node 版でしかできない
    if (has_script_contracts(project) || contracts::injects_scripts(project))
        return Unexpected(
            because(failed(project + " has injection targets outside C++; use `augur inject`"),
                    "script-contracts"));
    contracts::ContractSelection selection = job.selection;
    if (review) selection.review = &*review;
    AUGUR_TRY(const std::vector<contracts::ContractTarget> targets,
              contracts::load_contract_targets(job.home, project, selection));
    return contracts::run_inject(project, job.action, targets, job.options);
}

// 1 つの project の結果。files は 500 件まで載せ、filesChanged に全部の数を入れる
Json project_result(const std::string& project, const Json& result) {
    constexpr std::size_t most = 500;
    const Json& changed = result.at("filesChanged");
    Json out = result.at("summary");
    out["project"] = project;
    out["filesChanged"] = changed.size();
    out["files"] = Json::array();
    for (const Json& file : changed)
        if (out["files"].size() < most) out["files"].push_back(file);
    return out;
}

Expected<Json> inject_in_steps(const InjectJob& job, Step& root) {
    std::string after;
    AUGUR_TRY(const auto reviews, ask_reviews(job, root, after));
    Step projects = root.plan({.name = "projects", .after = after});
    if (!projects.start()) return Unexpected(projects.not_started());
    constexpr std::array counts{"applied", "pending", "orphaned", "unresolved", "staleModule"};
    std::array<std::size_t, counts.size()> totals{};
    std::size_t files = 0;
    std::optional<Error> problem;
    for (std::size_t at = 0; at < job.projects.size(); ++at) {
        const std::string& project = job.projects[at];
        Step one = projects.plan({.name = "project", .key = std::to_string(at)});
        if (!one.start()) return projects.guard(Expected<Json>(Unexpected(one.not_started())));
        const auto result = because(inject_project(job, project, reviews[at]), "config-invalid");
        if (!result) { // ほかの project は続ける
            const bool partial = result.error().reason == "write-failed";
            one.fail(result.error(), partial ? StepEffect::partial : StepEffect::none);
            problem = result.error();
            continue;
        }
        const Json row = project_result(project, result.value());
        for (std::size_t i = 0; i < counts.size(); ++i)
            totals.at(i) += row.at(counts.at(i)).get<std::size_t>();
        const std::size_t changed = row.at("filesChanged").get<std::size_t>();
        files += changed;
        one.done(row, job.options.write && changed > 0 ? StepEffect::committed : StepEffect::none);
    }
    const StepEffect effect = !job.options.write || files == 0 ? StepEffect::none
                              : problem                        ? StepEffect::partial
                                                               : StepEffect::committed;
    if (problem) {
        projects.fail(*problem, effect);
        return Unexpected(std::move(*problem));
    }
    projects.done({{"filesChanged", files}}, effect);
    Json data = Json::object();
    for (std::size_t i = 0; i < counts.size(); ++i) data[counts.at(i)] = totals.at(i);
    data["filesChanged"] = files;
    return data;
}

Prepared log_inject(const Json& params, const Io& io) {
    static const zod::SchemaPtr schema =
        zod::object(
            {{"mode", zod::enum_({"scan", "apply", "check", "remove"})},
             {"projects", zod::array(text(), 1)},
             {"rules", zod::optional(zod::array(zod::enum_(
                           {contracts::inject_rules.begin(), contracts::inject_rules.end()})))},
             {"dryRun", zod::optional(zod::boolean())},
             {"diffBase", zod::optional(text()->max(256))},
             {"analysis", zod::optional(text())},
             {"includeExisting", zod::optional(zod::boolean())}})
            ->strict();
    const auto checked = parse_with(*schema, params);
    if (!checked) return refused(checked.error());
    const auto flag = [&](const char* key) {
        return params.contains(key) && params.at(key).get<bool>();
    };
    if (params.contains("diffBase") && params.contains("analysis"))
        return refused("diffBase: cannot be combined with `analysis`");
    const std::size_t most = params.contains("diffBase") ? 4 : 32;
    if (params.at("projects").size() > most)
        return refused("projects: at most " + std::to_string(most));
    InjectJob job;
    job.home = io.home;
    job.action = action_of(text_of(params.at("mode")));
    for (const Json& project : params.at("projects"))
        job.projects.push_back(resolve_path(io.cwd, text_of(project)));
    job.options.write = (job.action == contracts::InjectAction::apply ||
                         job.action == contracts::InjectAction::remove) &&
                        !flag("dryRun");
    if (params.contains("rules"))
        job.options.rules = params.at("rules").get<std::vector<std::string>>();
    if (params.contains("diffBase")) job.selection.diff_base = text_of(params.at("diffBase"));
    if (params.contains("analysis"))
        job.selection.analysis_file = resolve_path(io.cwd, text_of(params.at("analysis")));
    job.selection.include_existing = flag("includeExisting");
    return ChainWork([job](Step& root) { return inject_in_steps(job, root); });
}

constexpr std::array operations_table{ChainOperation{.name = "contract.report.read",
                                                     .root = "contract-report",
                                                     .timeout_ms = 300000,
                                                     .read_only = true,
                                                     .required_units = 4,
                                                     .required_depth = 2,
                                                     .prepare = report_read},
                                      ChainOperation{.name = "contract.log.inject",
                                                     .root = "contract-inject",
                                                     .timeout_ms = 1800000,
                                                     .required_units = 3,
                                                     .required_depth = 3,
                                                     .prepare = log_inject}};

} // namespace

std::span<const ChainOperation> contracts_chains() { return operations_table; }

} // namespace augur
