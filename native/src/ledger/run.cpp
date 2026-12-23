#include "ledger/run.hpp"

#include "anatomia/anatomia.hpp"
#include "config/tests_config.hpp"
#include "ledger/bundle.hpp"
#include "ledger/bus.hpp"
#include "ledger/fields.hpp"
#include "ledger/git.hpp"
#include "ledger/registry.hpp"
#include "ledger/retirement.hpp"
#include "ledger/runners.hpp"
#include "model/records.hpp"
#include "support/collate.hpp"
#include "support/files.hpp"
#include "support/ids.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <map>

namespace augur {

using zod::Json;

namespace {

double elapsed(Millis from, Millis to) {
    return static_cast<double>(std::max(Millis(0), to - from).count());
}

Expected<Bundle> choose(const RunInput& input, const std::string& repo_path,
                        const AugurConfig& config, const TestsConfig& tests,
                        const TestRecords& registry) {
    AUGUR_TRY(const BundleRequest request, parse_bundle(input.bundle));
    std::vector<std::string> anchors;
    if (request.kind == "pr") {
        AUGUR_TRY(const PrImpact impact, analyze_pr(Anatomia::locate(config.home), repo_path,
                                                    request.selector, tests.caller_depth));
        anchors = impact.changed_anchors;
        anchors.insert(anchors.end(), impact.impacted_anchors.begin(),
                       impact.impacted_anchors.end());
    }
    Bundle bundle = select_bundle(registry, request, anchors);
    if (bundle.tests.empty()) return Unexpected(failed("test bundle is empty", 3));
    // run は 1 件ずつ順に動かすだけで、setup・cleanup・前提の順を守れない (RunNeedsPlanError)
    std::string ordered;
    for (const TestRecord& test : bundle.tests) {
        const Json *role = member(test, "role"), *needs = member(test, "requires");
        if ((role != nullptr && *role != "test") || (needs != nullptr && !needs->empty()) ||
            test.contains("cleanupOf"))
            ordered += (ordered.empty() ? "" : ", ") + text_at(test, "id");
    }
    if (!ordered.empty())
        return Unexpected(
            failed("tests with requires / setup / cleanup declarations run through "
                   "`tests exec-plan`, not `tests run`: " +
                       ordered,
                   1));
    return bundle;
}

// 同じリポ・同じ HEAD・同じ bus で、同じテストを動かした記録
Expected<std::optional<RunRecord>> cached_run(const RunStore& store, const std::string& repository,
                                              const std::string& head_sha, const std::string& bus,
                                              const std::vector<std::string>& ids) {
    RunQuery query;
    query.repository = repository;
    query.head_sha = head_sha;
    AUGUR_TRY(const std::vector<RunRecord> runs, store.list(query));
    for (const RunRecord& run : runs)
        if (text_at(run, "bus") == bus && run.at("bundle").at("testIds") == Json(ids))
            return std::optional<RunRecord>(run);
    return std::optional<RunRecord>();
}

// runner ごとにまとめて動かし、ids の順に返す
Expected<std::vector<RunResult>> run_tests(const Bundle& bundle, const std::string& repo_path,
                                           const TestsConfig& tests, const BusConfig& bus,
                                           const std::vector<std::string>& ids) {
    std::map<std::string, TestRecords, LocaleLess> groups;
    for (const TestRecord& test : bundle.tests) groups[text_at(test, "runner")].push_back(test);
    BusInput input{repo_path,
                   {},
                   allowed_environment(bus.env, lapilli::process::current_environment()),
                   tests.timeout_ms};
    std::map<std::string, RunResult> by_id;
    for (const auto& [runner, members] : groups) {
        const auto configured = tests.runners.find(runner);
        const RunnerConfig config =
            configured == tests.runners.end() ? RunnerConfig{} : configured->second;
        for (const RunnerCall& call : build_calls(runner, members, config)) {
            input.argv = call.argv;
            const Millis started = now();
            AUGUR_TRY(const BusOutput output, run_on_bus(bus, input));
            const double duration = elapsed(started, now());
            for (RunResult& result : read_results(call, output)) {
                // runner が 1 件ごとの時間を出さないときは、起動全体の時間を使う
                if (result.at("durationMs") == 0) result["durationMs"] = duration;
                const std::string id = text_at(result, "testId");
                by_id.emplace(id, std::move(result));
            }
        }
    }
    std::vector<RunResult> results;
    for (const std::string& id : ids) results.push_back(std::move(by_id.at(id)));
    return results;
}

Json summarize(const std::vector<RunResult>& results) {
    Json summary{
        {"total", results.size()}, {"passed", 0}, {"failed", 0}, {"skipped", 0}, {"error", 0}};
    for (const RunResult& result : results) {
        Json& count = summary[text_at(result, "status")];
        count = count.get<int>() + 1;
    }
    return summary;
}

std::string status_of(const Json& summary) {
    for (const char* status : {"failed", "error", "passed"})
        if (summary.at(status) != 0) return status;
    return "error";
}

// 結果を台帳の履歴に足す
void apply_results(TestRecords& records, const std::vector<RunResult>& results,
                   const std::string& at, bool promote) {
    for (TestRecord& record : records) {
        const auto result = std::find_if(
            results.begin(), results.end(),
            [&](const RunResult& candidate) { return candidate.at("testId") == record.at("id"); });
        if (result == results.end()) continue;
        const std::string& status = text_at(*result, "status");
        const bool passed = status == "passed", broken = status == "failed" || status == "error";
        record["lastRunAt"] = at;
        if (broken) record["lastFailedAt"] = at;
        if (passed) record["passStreak"] = record.at("passStreak").get<double>() + 1;
        if (broken) record["passStreak"] = 0;
        record["runs"] = record.at("runs").get<double>() + 1;
        if (promote && passed && record.at("status") == "candidate") record["status"] = "active";
    }
}

} // namespace

Expected<RunRecord> execute_run(const RunInput& input, const AugurConfig& config, RunStore& store) {
    const std::string repo_path = resolve_path(input.repo_path);
    AUGUR_TRY(const TestsConfig tests, load_tests_config(repo_path));
    AUGUR_TRY(const TestRecords registry, load_validated_registry(repo_path));
    AUGUR_TRY(const Bundle bundle, choose(input, repo_path, config, tests, registry));
    const std::vector<std::string> ids = bundle.test_ids();

    AUGUR_TRY(const GitMetadata git, read_git_metadata(repo_path));
    if (input.head &&
        lapilli::text::ascii_lower(*input.head) != lapilli::text::ascii_lower(git.head_sha))
        return Unexpected(failed(
            "requested head " + *input.head + " does not match repository HEAD " + git.head_sha,
            1));
    const std::string bus_name = input.bus.value_or(tests.default_bus);
    AUGUR_TRY(const BusConfig bus, resolve_bus(config, bus_name, tests.buses));
    if (input.cached) {
        AUGUR_TRY(std::optional<RunRecord> cached,
                  cached_run(store, tests.repository, git.head_sha, bus_name, ids));
        if (cached) return std::move(*cached);
    }

    const Millis started = now();
    AUGUR_TRY(const std::vector<RunResult> results, run_tests(bundle, repo_path, tests, bus, ids));
    const Millis finished = now();
    const std::string finished_at = to_iso(finished);
    const Json summary = summarize(results);
    AUGUR_TRY(
        const RunRecord record,
        parse_with(
            *run_record_schema(),
            {{"runId", run_id(started)},
             {"repository", tests.repository},
             {"repoPath", repo_path},
             {"headSha", git.head_sha},
             {"branch", git.branch ? Json(*git.branch) : Json()},
             {"bundle",
              {{"kind", bundle.request.kind},
               {"selector", bundle.request.selector ? Json(*bundle.request.selector) : Json()},
               {"testIds", ids},
               {"reason", bundle.reason}}},
             {"bus", bus_name},
             {"startedAt", to_iso(started)},
             {"finishedAt", finished_at},
             {"durationMs", elapsed(started, finished)},
             {"results", results},
             {"summary", summary},
             {"status", status_of(summary)}}));

    if (!input.for_revisor) {
        AUGUR_TRY([[maybe_unused]] const Done updated,
                  update_registry(repo_path, [&](TestRecords records) -> Expected<TestRecords> {
                      apply_results(records, results, finished_at, input.promote);
                      AUGUR_TRY(Retirement retirement,
                                evaluate_retirement(std::move(records), tests, finished_at));
                      return std::move(retirement.records);
                  }));
    }
    AUGUR_TRY([[maybe_unused]] const Done stored, store.put(record));
    return record;
}

} // namespace augur
