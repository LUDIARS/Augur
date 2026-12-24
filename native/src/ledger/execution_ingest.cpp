// Domain: test-lifecycle
#include "ledger/execution_ingest.hpp"

#include "ledger/fields.hpp"
#include "model/records.hpp"
#include "support/files.hpp"
#include "support/ids.hpp"
#include "support/js_text.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <filesystem>
#include <map>
#include <optional>

namespace augur {

using zod::Json;

namespace {

using lapilli::text::JsLess;

Contracted<Json> read_json_file(const std::string& path, const char* code) {
    auto value = read_json(path);
    if (!value) return contract_error(code, "cannot read " + path + ": " + value.error().message);
    return std::move(value).value();
}

// "path.to.item: 理由" の一覧
Json issue_lines(const std::vector<zod::Issue>& issues) {
    Json lines = Json::array();
    for (const zod::Issue& issue : issues) {
        std::string path;
        for (const Json& part : issue.path)
            path += (path.empty() ? "" : ".") +
                    (part.is_string() ? part.get<std::string>() : stringify(part));
        lines.push_back(path + ": " + issue.message);
    }
    return lines;
}

// max(0, Date.parse(to) - Date.parse(from))。どちらも schema が形を確かめた時刻
double span_ms(const std::string& from, const std::string& to) {
    Millis started{0}, finished{0};
    if (!parse_iso(from, started) || !parse_iso(to, finished)) return 0;
    return static_cast<double>(std::max(Millis(0), finished - started).count());
}

double elapsed(const Json& outcome) {
    return span_ms(text_at(outcome, "startedAt"), text_at(outcome, "finishedAt"));
}

const Json* node_of(const Json& plan, const std::string& node_id) {
    for (const Json& node : plan.at("nodes"))
        if (node.at("nodeId") == node_id) return &node;
    return nullptr;
}

// ログを読み、記録された大きさと hash に合うことを確かめる
Contracted<std::string> read_log(const std::string& directory, const Json& log,
                                 const std::string& node_id) {
    const std::string& file = text_at(log, "file");
    const std::string path = resolve_path(directory, file);
    const std::string relation =
        to_path(path).lexically_relative(to_path(directory)).generic_string();
    if (is_absolute_path(file) || relation.starts_with("..") || is_absolute_path(relation) ||
        !file_exists(path))
        return contract_error(
            "outcome_invalid",
            "node " + node_id + ": log " + file + " is missing or outside the outcomes directory",
            {{"nodeId", node_id}});
    AUGUR_TRY(const std::string bytes, or_internal(read_bytes(path)));
    if (static_cast<double>(bytes.size()) != log.at("size").get<double>() ||
        sha256_hex(bytes) != text_at(log, "sha256"))
        return contract_error(
            "outcome_invalid",
            "node " + node_id + ": log " + file + " does not match its recorded size and hash",
            {{"nodeId", node_id}});
    return lapilli::text::sanitize_utf8(bytes);
}

} // namespace

Contracted<ExecutionPlan> read_plan_file(const std::string& path) {
    AUGUR_TRY(const Json raw, read_json_file(path, "plan_digest_mismatch"));
    const Json* schema = member(raw, "schema");
    if (schema == nullptr || *schema != execution_plan_schema_name)
        return contract_error("schema_unsupported",
                              "execution plan schema " + js_string(schema) + " is not supported",
                              {{"supported", Json::array({execution_plan_schema_name})}});
    zod::Result parsed = zod::safe_parse(*execution_plan_schema(), &raw);
    if (!parsed.success())
        return contract_error("plan_digest_mismatch",
                              "plan file does not match the execution plan schema",
                              {{"issues", issue_lines(parsed.issues)}});
    const std::string actual = plan_digest_of(*parsed.data);
    if (actual != text_at(*parsed.data, "planDigest"))
        return contract_error("plan_digest_mismatch",
                              "plan file content does not match its planDigest",
                              {{"expected", parsed.data->at("planDigest")}, {"actual", actual}});
    return std::move(*parsed.data);
}

Contracted<LoadedOutcome> read_outcome_file(const std::string& path) {
    AUGUR_TRY(const Json raw, read_json_file(path, "outcome_invalid"));
    const Json* schema = member(raw, "schema");
    if (schema != nullptr && schema->is_string() &&
        text_at(raw, "schema").starts_with("revisor.node-outcome/") &&
        *schema != node_outcome_schema_name)
        return contract_error("schema_unsupported",
                              "node outcome schema " + text_at(raw, "schema") + " is not supported",
                              {{"supported", Json::array({node_outcome_schema_name})}});
    zod::Result parsed = zod::safe_parse(*node_outcome_schema(), &raw);
    if (!parsed.success())
        return contract_error("outcome_invalid", "node outcome " + path + " is malformed",
                              {{"issues", issue_lines(parsed.issues)}});
    return LoadedOutcome{std::move(*parsed.data), resolve_path(resolve_path(path), "..")};
}

Contracted<std::vector<RunResult>> ingest_outcome(const ExecutionPlan& plan,
                                                  const LoadedOutcome& loaded) {
    const Json& outcome = loaded.outcome;
    const std::string& node_id = text_at(outcome, "nodeId");
    if (outcome.at("planDigest") != plan.at("planDigest") ||
        outcome.at("executionPlanId") != plan.at("executionPlanId"))
        return contract_error(
            "plan_digest_mismatch", "node outcome " + node_id + " belongs to another plan",
            {{"expected", plan.at("planDigest")}, {"actual", outcome.at("planDigest")}});
    const Json* found = node_of(plan, node_id);
    if (found == nullptr)
        return contract_error("node_unknown", "node " + node_id + " is not in the plan",
                              {{"nodeId", node_id}});
    const Json& node = *found;
    const double duration = elapsed(outcome);
    // ノードの全テストに同じ結果を付ける
    const auto uniform = [&](const std::string& status, const std::string& reason,
                             const std::string& message) {
        std::vector<RunResult> results;
        for (const Json& test_id : node.at("testIds")) {
            RunResult result{
                {"testId", test_id},
                {"status", status},
                {"durationMs", status == "not_run" || status == "cancelled" ? 0.0 : duration},
                {"nodeId", node_id},
                {"reason", reason}};
            if (status == "error") result["failureMessage"] = js_cut(message, 0, 2000);
            if (status == "not_run")
                if (const Json* blocked = member(outcome, "blockedBy"))
                    result["blockedBy"] = *blocked;
            results.push_back(std::move(result));
        }
        return results;
    };
    // 起動したノード: 試したツリーと環境が、計画の言うものだったか。違えば全テストを error にする
    const auto verified = [&]() -> Contracted<std::optional<std::vector<RunResult>>> {
        const Json *start = member(outcome, "treeHashAtStart"),
                   *end = member(outcome, "treeHashAtEnd");
        if (start == nullptr || end == nullptr)
            return contract_error("outcome_invalid",
                                  "node " + node_id + " ran but reports no tree hashes",
                                  {{"nodeId", node_id}});
        const std::string& tree = text_at(plan.at("subject"), "treeHash");
        const auto same = [&](const Json* hash) {
            return lapilli::text::ascii_lower(hash->get<std::string>()) ==
                   lapilli::text::ascii_lower(tree);
        };
        if (!same(start) || !same(end))
            return std::optional(uniform("error", "tree_changed",
                                         "tested tree " + start->get<std::string>() + " -> " +
                                             end->get<std::string>() + " is not the subject tree " +
                                             tree));
        const Json* ran_on = member(outcome, "environment");
        for (const char* field : {"os", "arch", "profile"}) {
            const Json* wanted = member(node.at("environment"), field);
            const Json* actual = ran_on == nullptr ? nullptr : member(*ran_on, field);
            if (wanted != nullptr && (actual == nullptr || *actual != *wanted))
                return std::optional(uniform("error", "environment_mismatch",
                                             std::string("node needs ") + field + " " +
                                                 wanted->get<std::string>() + ", ran on " +
                                                 js_string(actual)));
        }
        return std::optional<std::vector<RunResult>>();
    };

    const std::string& termination = text_at(outcome, "termination");
    if (termination == "not_started") return uniform("not_run", "prerequisite_not_met", "");
    if (termination == "cancelled") return uniform("cancelled", "cancelled", "");
    if (termination == "launch_failed")
        return uniform("error", "launch_failed", "the node could not be launched");
    const bool timed_out = termination == "timed_out", overflow = termination == "output_overflow";
    if (!timed_out && !overflow && termination != "exited")
        return uniform("error", "unknown_termination", "unknown termination " + termination);
    AUGUR_TRY(std::optional<std::vector<RunResult>> mismatch, verified());
    if (mismatch) return std::move(*mismatch);
    if (timed_out) return uniform("error", "timed_out", "runner timed out");
    if (overflow) return uniform("error", "output_overflow", "runner output passed the cap");

    const Json *exit_code = member(outcome, "exitCode"), *out = member(outcome, "stdout"),
               *err = member(outcome, "stderr");
    if (exit_code == nullptr || !exit_code->is_number() || out == nullptr || err == nullptr)
        return contract_error("outcome_invalid",
                              "node " + node_id + " exited but reports no exit code or logs",
                              {{"nodeId", node_id}});
    BusOutput output;
    AUGUR_TRY(output.out, read_log(loaded.directory, *out, node_id));
    AUGUR_TRY(output.err, read_log(loaded.directory, *err, node_id));
    output.exit_code =
        static_cast<int>(std::clamp(exit_code->get<double>(), -2147483648.0, 2147483647.0));
    RunnerCall call{
        text_at(node, "runner"), node.at("launch").at("argv").get<std::vector<std::string>>(), {}};
    for (const Json& test_id : node.at("testIds")) {
        // 台帳の代わりに、計画に写してある { name, file, selector?, role }
        TestRecord test{{"id", test_id}};
        test.update(plan.at("tests").at(test_id.get<std::string>()));
        call.tests.push_back(std::move(test));
    }
    std::map<std::string, RunResult> by_id;
    for (RunResult& result : read_results(call, output)) {
        const std::string id = text_at(result, "testId");
        by_id.insert_or_assign(id, std::move(result));
    }
    std::vector<RunResult> results;
    for (const Json& test_id : node.at("testIds")) {
        const auto result = by_id.find(test_id.get<std::string>());
        if (result == by_id.end()) {
            results.push_back({{"testId", test_id},
                               {"status", "error"},
                               {"durationMs", duration},
                               {"nodeId", node_id},
                               {"reason", "missing_result"},
                               {"failureMessage", "the runner reported no result for this test"}});
            continue;
        }
        // runner が 1 件ごとの時間を出さないときは、ノード全体の時間を使う
        if (result->second.at("durationMs") == 0) result->second["durationMs"] = duration;
        result->second["nodeId"] = node_id;
        results.push_back(result->second);
    }
    return results;
}

std::string sealed_status(const Json& required_test_ids, const std::vector<RunResult>& results) {
    std::map<std::string, std::string> by_id;
    for (const RunResult& result : results)
        by_id.insert_or_assign(text_at(result, "testId"), text_at(result, "status"));
    const auto all = [&](const char* status) {
        return std::all_of(required_test_ids.begin(), required_test_ids.end(), [&](const Json& id) {
            const auto found = by_id.find(id.get<std::string>());
            return found != by_id.end() && found->second == status;
        });
    };
    const bool failed =
        std::any_of(required_test_ids.begin(), required_test_ids.end(), [&](const Json& id) {
            const auto found = by_id.find(id.get<std::string>());
            return found != by_id.end() && found->second == "failed";
        });
    if (failed) return "failed";
    return !required_test_ids.empty() && all("passed") ? "passed" : "error";
}

Contracted<RunRecord> seal_plan(const ExecutionPlan& plan, const std::string& outcomes_directory,
                                const std::string& repo_path, RunStore& store) {
    const std::string directory = resolve_path(outcomes_directory);
    std::error_code error;
    if (!std::filesystem::is_directory(to_path(directory), error))
        return contract_error("outcome_invalid", "outcomes directory not found: " + directory);
    std::vector<std::string> names;
    for (std::filesystem::directory_iterator entry(to_path(directory), error), end;
         !error && entry != end; entry.increment(error))
        if (const std::string name = from_path(entry->path().filename()); name.ends_with(".json"))
            names.push_back(name);
    std::sort(names.begin(), names.end(), JsLess{});

    std::vector<LoadedOutcome> outcomes; // ファイルの名前の順
    std::vector<double> generations;     // 出てきた順、重複なし
    for (const std::string& name : names) {
        const std::string path = resolve_path(directory, name);
        AUGUR_TRY(const Json raw, read_json_file(path, "outcome_invalid"));
        const Json* schema = member(raw, "schema");
        // 結果のファイルではないものは読み飛ばす
        if (schema == nullptr || !schema->is_string() ||
            !text_at(raw, "schema").starts_with("revisor.node-outcome/"))
            continue;
        AUGUR_TRY(LoadedOutcome loaded, read_outcome_file(path));
        const std::string& node_id = text_at(loaded.outcome, "nodeId");
        if (std::any_of(outcomes.begin(), outcomes.end(), [&](const LoadedOutcome& known) {
                return known.outcome.at("nodeId") == node_id;
            }))
            return contract_error("outcome_duplicate",
                                  "node " + node_id + " has more than one outcome",
                                  {{"nodeId", node_id}});
        const double generation = loaded.outcome.at("generation").get<double>();
        if (std::find(generations.begin(), generations.end(), generation) == generations.end())
            generations.push_back(generation);
        outcomes.push_back(std::move(loaded));
    }
    if (generations.size() > 1) {
        // Array#sort の既定の比べ方は、数も文字列として比べる
        std::stable_sort(generations.begin(), generations.end(), [](double left, double right) {
            return JsLess{}(lapilli::json::number_to_js_string(left),
                            lapilli::json::number_to_js_string(right));
        });
        return contract_error("outcome_invalid", "outcomes of more than one generation were given",
                              {{"generations", generations}});
    }

    const auto outcome_of = [&](const Json& node_id) -> const LoadedOutcome* {
        for (const LoadedOutcome& loaded : outcomes)
            if (loaded.outcome.at("nodeId") == node_id) return &loaded;
        return nullptr;
    };
    // 計画に無いノードの結果は、ここで node_unknown (か、別の計画のもの) になる
    for (const LoadedOutcome& loaded : outcomes)
        if (node_of(plan, text_at(loaded.outcome, "nodeId")) == nullptr) {
            AUGUR_TRY([[maybe_unused]] const std::vector<RunResult> unknown,
                      ingest_outcome(plan, loaded));
        }
    std::vector<RunResult> results;
    Json nodes = Json::array();
    for (const Json& node : plan.at("nodes")) {
        const Json& node_id = node.at("nodeId");
        const LoadedOutcome* loaded = outcome_of(node_id);
        if (loaded == nullptr) {
            for (const Json& test_id : node.at("testIds"))
                results.push_back({{"testId", test_id},
                                   {"status", "not_run"},
                                   {"durationMs", 0},
                                   {"nodeId", node_id},
                                   {"reason", "missing_outcome"}});
            nodes.push_back({{"nodeId", node_id},
                             {"nodeRunId", nullptr},
                             {"termination", "missing"},
                             {"durationMs", 0}});
            continue;
        }
        AUGUR_TRY(std::vector<RunResult> ingested, ingest_outcome(plan, *loaded));
        for (RunResult& result : ingested) results.push_back(std::move(result));
        const Json* node_run = member(loaded->outcome, "nodeRunId");
        nodes.push_back({{"nodeId", node_id},
                         {"nodeRunId", node_run == nullptr ? Json() : *node_run},
                         {"termination", loaded->outcome.at("termination")},
                         {"durationMs", elapsed(loaded->outcome)}});
    }

    const Millis at = now();
    std::string started_at = to_iso(at), finished_at = started_at;
    for (std::size_t index = 0; index < outcomes.size(); ++index) {
        const std::string &started = text_at(outcomes[index].outcome, "startedAt"),
                          &finished = text_at(outcomes[index].outcome, "finishedAt");
        if (index == 0 || JsLess{}(started, started_at)) started_at = started;
        if (index == 0 || JsLess{}(finished_at, finished)) finished_at = finished;
    }
    Json ids = Json::array();
    std::map<std::string, int> counts;
    for (const RunResult& result : results) {
        ids.push_back(result.at("testId"));
        ++counts[text_at(result, "status")];
    }
    const Json& subject = plan.at("subject");
    AUGUR_TRY(
        const RunRecord record,
        or_internal(parse_with(*run_record_schema(),
                               {{"runId", run_id(at)},
                                {"repository", plan.at("repository")},
                                {"repoPath", resolve_path(repo_path)},
                                {"headSha", subject.at("prHeadSha")},
                                {"branch", nullptr},
                                {"bundle",
                                 {{"kind", "ids"},
                                  {"selector", nullptr},
                                  {"testIds", ids},
                                  {"reason", plan.at("reason")}}},
                                {"bus", "execution-plan"},
                                {"startedAt", started_at},
                                {"finishedAt", finished_at},
                                {"durationMs", span_ms(started_at, finished_at)},
                                {"results", results},
                                {"summary",
                                 {{"total", results.size()},
                                  {"passed", counts["passed"]},
                                  {"failed", counts["failed"]},
                                  {"skipped", counts["skipped"]},
                                  {"error", counts["error"]},
                                  {"notRun", counts["not_run"]},
                                  {"cancelled", counts["cancelled"]}}},
                                {"status", sealed_status(plan.at("requiredTestIds"), results)},
                                {"plan",
                                 {{"executionPlanId", plan.at("executionPlanId")},
                                  {"planDigest", plan.at("planDigest")},
                                  {"definitionDigest", plan.at("definitionDigest")},
                                  {"generation", generations.empty() ? 0.0 : generations.front()},
                                  {"subject", subject},
                                  {"bundles", plan.at("bundles")},
                                  {"requiredTestIds", plan.at("requiredTestIds")}}},
                                {"nodes", nodes}})));
    AUGUR_TRY([[maybe_unused]] const Done stored, or_internal(store.put(record)));
    return record;
}

} // namespace augur
