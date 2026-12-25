// Domain: test-lifecycle
#include "ledger/operations.hpp"

#include "config/tests_config.hpp"
#include "contracts/summary.hpp"
#include "ledger/bundle.hpp"
#include "ledger/evidence.hpp"
#include "ledger/execution_ingest.hpp"
#include "ledger/fields.hpp"
#include "ledger/flag.hpp"
#include "ledger/retirement.hpp"
#include "model/records.hpp"
#include "support/collate.hpp"
#include "support/files.hpp"
#include "support/ids.hpp"

#include "lapilli/process.hpp"
#include "lapilli/text.hpp"

#include <algorithm>
#include <filesystem>
#include <map>
#include <set>

namespace augur::operations {

using zod::Json;

namespace {

using StringSet = std::set<std::string, lapilli::text::JsLess>;

Json strings(const StringSet& values) {
    return std::vector<std::string>(values.begin(), values.end());
}

// <リポ>/spec/domains/*.domain.json の説明。読めないものは説明なしにする
std::map<std::string, std::string> domain_descriptions(const std::string& repo_path) {
    std::map<std::string, std::string> out;
    StringSet files;
    std::error_code error;
    for (std::filesystem::directory_iterator
             entry(to_path(resolve_path(repo_path, "spec/domains")), error),
         end;
         !error && entry != end; entry.increment(error))
        if (const std::string path = from_path(entry->path()); path.ends_with(".domain.json"))
            files.insert(path);
    for (const std::string& file : files) {
        const auto value = read_json(file);
        if (!value) continue;
        const Json *name = member(value.value(), "name"),
                   *description = member(value.value(), "description");
        if (name != nullptr && name->is_string() && description != nullptr &&
            description->is_string())
            out[name->get<std::string>()] = description->get<std::string>();
    }
    return out;
}

Json catalog_test(const TestRecord& test) {
    Json out = Json::object();
    for (const char* key : {"id", "name", "kind", "status", "runtime", "always", "file",
                            "lastRunAt", "lastFailedAt", "passStreak"})
        if (const Json* value = member(test, key)) out[key] = *value;
    return out;
}

Json catalog_domain(const std::string& business, const TestRecords& tests,
                    const std::vector<RunRecord>& runs, const TestsConfig& config,
                    const std::map<std::string, std::string>& descriptions) {
    StringSet programs;
    Json listed = Json::array();
    std::map<std::string, int> counts;
    for (const TestRecord& test : tests) {
        const Json& domains = test.at("domains");
        const bool member_of = business == "(unowned)" ? domains.at("business").empty()
                                                       : includes(domains.at("business"), business);
        if (!member_of) continue;
        for (const Json& program : domains.at("program"))
            programs.insert(program.get<std::string>());
        ++counts[text_at(test, "status")];
        listed.push_back(catalog_test(test)); // tests は番号の順
    }
    Json out{{"business", business}};
    if (const auto found = descriptions.find(business); found != descriptions.end())
        out["description"] = found->second;
    out["quota"] = {{"max", config.quota.for_domain(business)},
                    {"active", counts["active"]},
                    {"probation", counts["probation"]},
                    {"retired", counts["retired"]}};
    out["programDomains"] = strings(programs);
    const auto last = std::find_if(runs.begin(), runs.end(), [&](const RunRecord& run) {
        const Json& ids = run.at("bundle").at("testIds");
        return std::any_of(listed.begin(), listed.end(),
                           [&](const Json& test) { return includes(ids, text_at(test, "id")); });
    });
    out["tests"] = std::move(listed);
    if (last != runs.end())
        out["lastRun"] = {{"runId", last->at("runId")},
                          {"at", last->at("finishedAt")},
                          {"status", last->at("status")}};
    return out;
}

// key を足した (か置き換えた) 記録を書き戻す
Expected<Done> store_with(const AugurConfig& config, RunRecord run,
                          std::initializer_list<std::pair<const char*, Json>> fields) {
    for (const auto& [key, value] : fields) run[key] = value;
    AUGUR_TRY(RunStore store, RunStore::open(config));
    return store.put(run);
}

// url が無ければ AUGUR_REVISOR_URL、それも無ければ既定の場所
RevisorAddress revisor_address(const std::optional<std::string>& url) {
    const auto setting = [](const char* name) {
        return lapilli::process::env_get(lapilli::process::current_environment(), name);
    };
    return {url ? *url : setting("AUGUR_REVISOR_URL").value_or("http://127.0.0.1:4240"),
            setting("AUGUR_REVISOR_TOKEN").value_or("")};
}

// 実行の間に観測した契約の件数
std::optional<Json> contract_totals(const RunRecord& run) {
    const auto contracts = contracts_for_run(text_at(run, "repoPath"), text_at(run, "startedAt"),
                                             text_at(run, "finishedAt"));
    return contracts ? std::optional<Json>(contracts->at("totals")) : std::nullopt;
}

Json sweep_result(const std::vector<Retirement::Change>& changes, bool applied) {
    Json list = Json::array();
    for (const auto& change : changes)
        list.push_back({{"id", change.id},
                        {"from", change.from},
                        {"to", change.to},
                        {"reason", change.reason}});
    return {{"changes", list}, {"applied", applied}};
}

// 退役したテストだけが使うファイル
StringSet prunable_files(const TestRecords& records) {
    StringSet files;
    for (const TestRecord& record : records)
        if (record.at("status") == "retired") files.insert(text_at(record, "file"));
    for (const TestRecord& record : records)
        if (record.at("status") != "retired") files.erase(text_at(record, "file"));
    return files;
}

Expected<Done> remove_file(const std::string& path) {
    std::error_code error;
    std::filesystem::remove(to_path(path), error);
    if (error) return Unexpected(failed(error.message() + ", unlink '" + path + "'"));
    return Done{};
}

} // namespace

Expected<std::string> resolve_repository(const AugurConfig& config,
                                         const std::optional<std::string>& repository,
                                         const std::optional<std::string>& repo_path) {
    if (repo_path) return resolve_path(*repo_path);
    if (!repository) return Unexpected(failed("repository or repoPath is required"));
    if (const std::string* path = config.repositories.get(*repository)) return *path;
    return Unexpected(failed("repository is not configured: " + *repository, 1));
}

Expected<TestRecords> list_tests(const std::string& repo_path, const TestQuery& query) {
    if (query.kind) {
        AUGUR_TRY([[maybe_unused]] const Json checked,
                  parse_with(*zod::enum_(test_kinds()), Json(*query.kind)));
    }
    if (query.status) {
        AUGUR_TRY([[maybe_unused]] const Json checked,
                  parse_with(*zod::enum_(test_statuses()), Json(*query.status)));
    }
    AUGUR_TRY(TestRecords records, load_registry(repo_path));
    std::erase_if(records, [&](const TestRecord& record) {
        const Json& domains = record.at("domains");
        return (query.domain && !includes(domains.at("business"), *query.domain) &&
                !includes(domains.at("program"), *query.domain)) ||
               (query.kind && record.at("kind") != *query.kind) ||
               (query.status && record.at("status") != *query.status);
    });
    return records;
}

Expected<Json> catalog(const AugurConfig& config, const std::string& repo_path) {
    AUGUR_TRY(const TestRecords tests, load_registry(repo_path));
    AUGUR_TRY(const TestsConfig tests_config, load_tests_config(repo_path));
    RunQuery query;
    query.repository = tests_config.repository;
    AUGUR_TRY(const std::vector<RunRecord> runs, list_runs(config, query));
    const auto descriptions = domain_descriptions(repo_path);
    StringSet names;
    for (const TestRecord& test : tests) {
        const Json& business = test.at("domains").at("business");
        if (business.empty()) names.insert("(unowned)");
        for (const Json& name : business) names.insert(name.get<std::string>());
    }
    Json domains = Json::array();
    for (const std::string& name : names)
        domains.push_back(catalog_domain(name, tests, runs, tests_config, descriptions));
    return Json{{"repository", tests_config.repository},
                {"generatedAt", to_iso(now())},
                {"domains", domains}};
}

Expected<RunRecord> run(const AugurConfig& config, const RunInput& input, const Step& root,
                        bool* reused) {
    AUGUR_TRY(RunStore store, RunStore::open(config));
    return execute_run(input, config, store, root, reused);
}

Contracted<std::optional<ExecutionPlan>> exec_plan(const AugurConfig& config,
                                                   const ExecPlanInput& input, const Step& root) {
    AUGUR_TRY(const RunStore store, or_internal(RunStore::open(config)));
    return build_execution_plan(input, config, store, root);
}

Contracted<Json> ingest(const std::string& plan_path, const std::string& outcome_path) {
    // Node 版と同じく、結果のファイルを先に読む
    AUGUR_TRY(const LoadedOutcome loaded, read_outcome_file(outcome_path));
    AUGUR_TRY(const ExecutionPlan plan, read_plan_file(plan_path));
    AUGUR_TRY(const std::vector<RunResult> results, ingest_outcome(plan, loaded));
    return Json{{"nodeId", loaded.outcome.at("nodeId")}, {"results", results}};
}

Contracted<RunRecord> seal(const AugurConfig& config, const std::string& plan_path,
                           const std::string& outcomes_directory, const std::string& repo_path) {
    AUGUR_TRY(const ExecutionPlan plan, read_plan_file(plan_path));
    AUGUR_TRY(RunStore store, or_internal(RunStore::open(config)));
    return seal_plan(plan, outcomes_directory, repo_path, store);
}

Expected<RunRecord> find_run(const AugurConfig& config, const std::string& run_id) {
    AUGUR_TRY(const RunStore store, RunStore::open(config));
    AUGUR_TRY(std::optional<RunRecord> run, store.get(run_id));
    if (!run) return Unexpected(because(failed("run not found: " + run_id, 1), "run-not-found"));
    return std::move(*run);
}

Expected<std::vector<RunRecord>> list_runs(const AugurConfig& config, const RunQuery& query) {
    if (query.status) {
        AUGUR_TRY([[maybe_unused]] const Json checked,
                  parse_with(*zod::enum_({"passed", "failed", "error"}), Json(*query.status)));
    }
    if (query.since) {
        AUGUR_TRY([[maybe_unused]] const Json checked,
                  parse_with(*zod::string()->datetime(), Json(*query.since)));
    }
    AUGUR_TRY(const RunStore store, RunStore::open(config));
    return store.list(query);
}

Expected<Report> report(const AugurConfig& config, const std::string& run_id) {
    AUGUR_TRY(const RunRecord run, find_run(config, run_id));
    const std::string repo_path = text_at(run, "repoPath");
    AUGUR_TRY(const TestRecords records, load_registry(repo_path));
    return create_report(
        run, records,
        contracts_for_run(repo_path, text_at(run, "startedAt"), text_at(run, "finishedAt")));
}

Expected<RunRecord> verdict(const AugurConfig& config, const std::string& run_id,
                            const Json& verdict) {
    AUGUR_TRY(RunRecord run, find_run(config, run_id));
    static const zod::SchemaPtr schema =
        zod::object({{"decision", zod::enum_({"accept", "reject"})},
                     {"by", zod::string()->min(1)},
                     {"at", zod::string()->datetime()},
                     {"note", zod::optional(zod::string())}})
            ->strict();
    AUGUR_TRY(run["verdict"], parse_with(*schema, verdict));
    AUGUR_TRY([[maybe_unused]] const Done stored, store_with(config, run, {}));
    return run;
}

Expected<Json> flag(const AugurConfig& config, const std::string& run_id,
                    const std::string& pull_request, const std::optional<std::string>& url) {
    AUGUR_TRY(const RunRecord run, find_run(config, run_id));
    // 届けられない記録のために、リポとログを読み歩かない
    AUGUR_TRY([[maybe_unused]] const Done allowed, check_flaggable(run));
    const Json result = flag_run(run, pull_request, revisor_address(url), contract_totals(run));
    AUGUR_TRY([[maybe_unused]] const Done stored, store_with(config, run, {{"flag", result}}));
    return result;
}

Expected<std::string> flag_in_steps(const AugurConfig& config, const std::string& run_id,
                                    const std::string& pull_request, const Step& root) {
    Step check = root.begin({.name = "check"});
    AUGUR_TRY(const RunRecord run, check.guard(find_run(config, run_id)));
    AUGUR_TRY([[maybe_unused]] const Done allowed, check.guard(check_flaggable(run)));
    // C++ 以外の契約の数は Node 版でしか出せない。数の欠けた保証は届けない
    if (has_script_contracts(text_at(run, "repoPath"))) {
        const Error error =
            because(failed("the repository has contracts outside C++; use `augur tests flag`"),
                    "script-contracts");
        check.fail(error);
        return Unexpected(error);
    }
    AUGUR_TRY(std::string id, deliver_flag(run, pull_request, revisor_address(std::nullopt),
                                           contract_totals(run), root, check));
    // 取り消された後でも、届けた印は残す
    Step record = root.begin({.name = "record", .required = false});
    const Json flag{
        {"target", "revisor"}, {"pullRequestId", id}, {"at", to_iso(now())}, {"outcome", "ok"}};
    if (const auto stored = store_with(config, run, {{"flag", flag}}); stored)
        record.done(Json::object(), StepEffect::committed);
    else
        record.fail(because(stored.error(), "write-failed", true));
    return id;
}

Expected<Json> evidence(const AugurConfig& config, const std::string& run_id,
                        const std::string& repo_path, bool dry_run) {
    AUGUR_TRY(const RunRecord run, find_run(config, run_id));
    if (repo_path != text_at(run, "repoPath"))
        return Unexpected(failed("evidence repository must match the run repository", 1));
    AUGUR_TRY(const TestRecords records, load_registry(repo_path));
    AUGUR_TRY(const Json result, publish_evidence(run, records, repo_path, dry_run));
    if (!dry_run) {
        AUGUR_TRY([[maybe_unused]] const Done stored,
                  store_with(config, run,
                             {{"evidence", result.at("evidence")},
                              {"unresolvedUxRefs", result.at("unresolvedUxRefs")}}));
    }
    return result;
}

Expected<Json> evidence_in_steps(const AugurConfig& config, const std::string& run_id,
                                 const std::optional<std::string>& repo_path, bool dry_run,
                                 const Step& root) {
    Step resolve = root.begin({.name = "resolve"});
    AUGUR_TRY(const RunRecord run, resolve.guard(find_run(config, run_id)));
    const std::string recorded = text_at(run, "repoPath");
    if (repo_path && *repo_path != recorded) {
        const Error error = because(failed("evidence repository must match the run repository", 1),
                                    "repository-mismatch");
        resolve.fail(error);
        return Unexpected(error);
    }
    AUGUR_TRY(const TestRecords records,
              resolve.guard(because(load_registry(recorded), "ledger-invalid")));
    AUGUR_TRY(RunStore store, resolve.guard(RunStore::open(config)));
    // 登録の間に付いた判定などを消さないよう、書くたびに読み直す
    const auto save = [&](const Json& evidence, const Json& unresolved) -> Expected<Done> {
        AUGUR_TRY(std::optional<RunRecord> latest, store.get(run_id));
        RunRecord next = latest ? std::move(*latest) : run;
        next["evidence"] = evidence;
        next["unresolvedUxRefs"] = unresolved;
        return store.put(next);
    };
    return publish_evidence_in_steps(run, records, recorded, dry_run, save, root, resolve);
}

Expected<Json> sweep(const std::string& repo_path, const std::optional<std::string>& at,
                     bool apply) {
    std::string today = at.value_or("");
    if (at) {
        AUGUR_TRY([[maybe_unused]] const Json checked,
                  parse_with(*zod::string()->datetime(), Json(today)));
    } else {
        today = to_iso(now());
    }
    const auto evaluate = [&](TestRecords records) -> Expected<Retirement> {
        AUGUR_TRY(const TestsConfig config, load_tests_config(repo_path));
        return evaluate_retirement(std::move(records), config, today);
    };
    if (!apply) {
        AUGUR_TRY(TestRecords records, load_registry(repo_path));
        AUGUR_TRY(const Retirement retirement, evaluate(std::move(records)));
        return sweep_result(retirement.changes, false);
    }
    std::vector<Retirement::Change> changes;
    AUGUR_TRY([[maybe_unused]] const Done updated,
              update_registry(repo_path, [&](TestRecords records) -> Expected<TestRecords> {
                  AUGUR_TRY(Retirement retirement, evaluate(std::move(records)));
                  changes = std::move(retirement.changes);
                  return std::move(retirement.records);
              }));
    return sweep_result(changes, true);
}

Expected<TestRecord> revive(const std::string& repo_path, const std::string& test_id) {
    TestRecord revived;
    AUGUR_TRY([[maybe_unused]] const Done updated,
              update_registry(repo_path, [&](TestRecords records) -> Expected<TestRecords> {
                  const auto test = std::find_if(
                      records.begin(), records.end(),
                      [&](const TestRecord& record) { return record.at("id") == test_id; });
                  if (test == records.end())
                      return Unexpected(failed("test not found: " + test_id, 1));
                  if (test->at("status") != "retired")
                      return Unexpected(failed(test_id + " is not retired", 1));
                  (*test)["status"] = "active";
                  (*test)["passStreak"] = 0;
                  test->erase("retiredAt");
                  test->erase("retiredReason");
                  revived = *test;
                  return records;
              }));
    return revived;
}

Expected<Json> prune(const std::string& repo_path, bool apply) {
    if (!apply) {
        AUGUR_TRY(const TestRecords records, load_registry(repo_path));
        const StringSet files = prunable_files(records);
        for (const std::string& file : files) {
            AUGUR_TRY([[maybe_unused]] const std::string path,
                      resolve_repository_file(repo_path, file));
        }
        return Json{{"files", strings(files)}, {"applied", false}};
    }
    StringSet files;
    AUGUR_TRY([[maybe_unused]] const Done updated,
              update_registry(repo_path, [&](TestRecords records) -> Expected<TestRecords> {
                  files = prunable_files(records);
                  for (const std::string& file : files) {
                      AUGUR_TRY(const std::string path, resolve_repository_file(repo_path, file));
                      AUGUR_TRY([[maybe_unused]] const Done removed, remove_file(path));
                  }
                  std::erase_if(records, [&](const TestRecord& record) {
                      return record.at("status") == "retired" &&
                             files.contains(text_at(record, "file"));
                  });
                  return records;
              }));
    return Json{{"files", strings(files)}, {"applied", true}};
}

} // namespace augur::operations
