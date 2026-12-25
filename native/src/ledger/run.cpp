// Domain: test-lifecycle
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
#include "support/js_text.hpp"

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
                        const TestRecords& registry, const Step& step) {
    const BundleRequest& request = input.bundle;
    std::vector<std::string> anchors;
    if (request.kind == "pr") {
        AUGUR_TRY(const PrImpact impact, analyze_pr(Anatomia::locate(config.home), repo_path,
                                                    request.selector, tests.caller_depth, step));
        anchors = impact.changed_anchors;
        anchors.insert(anchors.end(), impact.impacted_anchors.begin(),
                       impact.impacted_anchors.end());
    }
    Bundle bundle = select_bundle(registry, request, anchors);
    if (bundle.tests.empty())
        return Unexpected(because(failed("test bundle is empty", 3), "bundle-empty"));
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
            because(failed("tests with requires / setup / cleanup declarations run through "
                           "`tests exec-plan`, not `tests run`: " +
                               ordered,
                           1),
                    "needs-plan"));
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

Json summarize(const std::vector<RunResult>& results) {
    Json summary{
        {"total", results.size()}, {"passed", 0}, {"failed", 0}, {"skipped", 0}, {"error", 0}};
    for (const RunResult& result : results) {
        Json& count = summary[text_at(result, "status")];
        count = count.get<int>() + 1;
    }
    return summary;
}

// 1 回の起動の結果を数える
Json count_results(const std::string& runner, const std::vector<RunResult>& results,
                   double duration) {
    Json counts = summarize(results);
    counts["runner"] = runner;
    counts["durationMs"] = duration;
    return counts;
}

// 起動そのものの失敗。試験が落ちたことは失敗ではないので、無ければ空
std::optional<Error> call_failure(const BusOutput& output) {
    if (output.stopped) return stopped_error();
    if (const auto why = stop_reason(output))
        return because(failed(*why), output.timed_out ? "time-limit" : "output-limit");
    if (output.exit_code && *output.exit_code >= 0) return std::nullopt;
    return because(
        failed(output.err.empty() ? "runner failed to start" : js_cut(output.err, 0, 2000)),
        output.exit_code ? "runner-unavailable" : "bus-failed", !output.exit_code);
}

// runner ごとにまとめて動かし、ids の順に返す
Expected<std::vector<RunResult>> run_tests(const Bundle& bundle, const std::string& repo_path,
                                           const TestsConfig& tests, const BusConfig& bus,
                                           const std::vector<std::string>& ids, Step& step) {
    std::map<std::string, TestRecords, LocaleLess> groups;
    for (const TestRecord& test : bundle.tests) groups[text_at(test, "runner")].push_back(test);
    std::vector<std::pair<RunnerCall, Step>> calls;
    for (const auto& [runner, members] : groups) {
        const RunnerConfig config = tests.runners.get_copy(runner).value_or(RunnerConfig{});
        int number = 0;
        for (RunnerCall& call : build_calls(runner, members, config)) {
            const std::string key = runner + "-" + std::to_string(++number);
            Step planned = step.plan({.name = "call", .key = key, .required = false});
            calls.emplace_back(std::move(call), std::move(planned));
        }
    }
    constexpr std::size_t most_calls = 128;
    if (step.stop() != nullptr && calls.size() > most_calls)
        return Unexpected(because(failed("the bundle needs " + std::to_string(calls.size()) +
                                         " runner calls; at most " + std::to_string(most_calls)),
                                  "unit-limit"));
    BusInput input{repo_path,
                   {},
                   allowed_environment(bus.env, lapilli::process::current_environment()),
                   tests.timeout_ms,
                   step.stop()};
    std::map<std::string, RunResult> by_id;
    for (auto& [call, running] : calls) {
        if (!running.start()) return Unexpected(running.not_started());
        input.argv = call.argv;
        const Millis started = now();
        const BusOutput output = run_on_bus(bus, input);
        const double duration = elapsed(started, now());
        const std::optional<Error> failure = call_failure(output);
        if (failure && is_stopped(*failure)) {
            running.fail(*failure, StepEffect::unknown);
            return Unexpected(*failure);
        }
        std::vector<RunResult> results = read_results(call, output);
        if (failure)
            running.fail(*failure, StepEffect::unknown);
        else
            running.done(count_results(call.runner, results, duration), StepEffect::unknown);
        for (RunResult& result : results) {
            // runner が 1 件ごとの時間を出さないときは、起動全体の時間を使う
            if (result.at("durationMs") == 0) result["durationMs"] = duration;
            const std::string id = text_at(result, "testId");
            by_id.emplace(id, std::move(result));
        }
    }
    step.done({{"calls", calls.size()}}, StepEffect::unknown);
    std::vector<RunResult> results;
    for (const std::string& id : ids) results.push_back(std::move(by_id.at(id)));
    return results;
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

// 束を選ぶ単位の結果
Json selection(const Bundle& bundle, const Json& cached_run) {
    const BundleRequest& request = bundle.request;
    return {{"tests", bundle.tests.size()},
            {"reason", request.kind + (request.selector ? ":" + *request.selector : "")},
            {"cachedRun", cached_run}};
}

// 記録の単位に入れる失敗の一覧。多ければ途中までにし、全部は記録から読む
Json failures_of(const std::vector<RunResult>& results) {
    constexpr std::size_t most = 200, most_bytes = 48 * 1024;
    Json out = Json::array();
    std::size_t bytes = 0;
    for (const RunResult& result : results) {
        const Json* message = member(result, "failureMessage");
        if (message == nullptr) continue;
        bytes += message->get_ref<const std::string&>().size() + 100;
        if (out.size() == most || bytes > most_bytes) break;
        out.push_back({{"testId", result.at("testId")}, {"message", *message}});
    }
    return out;
}

} // namespace

Expected<RunRecord> execute_run(const RunInput& input, const AugurConfig& config, RunStore& store,
                                const Step& root, bool* reused) {
    const std::string repo_path = resolve_path(input.repo_path);
    AUGUR_TRY(const TestsConfig tests, load_tests_config(repo_path));
    AUGUR_TRY(const TestRecords registry, load_validated_registry(repo_path));
    Step select = root.begin({.name = "select"});
    auto chosen = choose(input, repo_path, config, tests, registry, select);
    // Revisor は、選ばれた試験が無いことを失敗と数えない (CLI でも終了コード 0)
    if (!chosen && input.for_revisor && chosen.error().reason == "bundle-empty")
        select.done(selection({input.bundle, {}, Json::object()}, Json()));
    AUGUR_TRY(const Bundle bundle, select.guard(std::move(chosen)));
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
        if (cached) {
            select.done(selection(bundle, text_at(*cached, "runId")));
            if (reused != nullptr) *reused = true;
            return std::move(*cached);
        }
    }

    select.done(selection(bundle, Json()));
    // 先に並べておくので、途中で止まったら、残りは「始めなかった」になる
    Step execute = root.plan({.name = "execute", .after = select.unit()});
    Step record_step = root.plan({.name = "record", .after = execute.unit()});
    Step registry_step =
        input.for_revisor
            ? Step()
            : root.plan({.name = "registry", .after = record_step.unit(), .required = false});
    if (!execute.start()) return Unexpected(execute.not_started());
    const Millis started = now();
    AUGUR_TRY(const std::vector<RunResult> results,
              execute.guard(run_tests(bundle, repo_path, tests, bus, ids, execute)));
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

    const auto put_record = [&] { return store.put(record); };
    const auto update = [&]() -> Expected<Done> {
        if (input.for_revisor) return Done{};
        AUGUR_TRY([[maybe_unused]] const Done updated,
                  update_registry(repo_path, [&](TestRecords records) -> Expected<TestRecords> {
                      apply_results(records, results, finished_at, input.promote);
                      AUGUR_TRY(Retirement retirement,
                                evaluate_retirement(std::move(records), tests, finished_at));
                      return std::move(retirement.records);
                  }));
        return Done{};
    };
    if (root.stop() == nullptr) {
        AUGUR_TRY([[maybe_unused]] const Done updated, update());
        AUGUR_TRY([[maybe_unused]] const Done stored, put_record());
        return record;
    }
    if (!record_step.start()) return Unexpected(record_step.not_started());
    AUGUR_TRY([[maybe_unused]] const Done stored,
              record_step.guard(because(put_record(), "write-failed", true)));
    record_step.done({{"runId", record.at("runId")},
                      {"status", record.at("status")},
                      {"failures", failures_of(results)}},
                     StepEffect::committed);
    if (input.for_revisor || !registry_step.start()) return record;
    if (const auto updated = update(); updated)
        registry_step.done(Json::object(), StepEffect::committed);
    else
        registry_step.fail(because(updated.error(), "write-failed", true));
    return record;
}

} // namespace augur
