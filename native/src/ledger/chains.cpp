// Domain: test-lifecycle
// 途中の状態を返す操作のうち、台帳と実行記録のもの (spec/interface/test-operations.md)。
#include "app/chain_operation.hpp"
#include "config/augur_config.hpp"
#include "ledger/fields.hpp"
#include "ledger/git.hpp"
#include "ledger/operations.hpp"
#include "model/records.hpp"
#include "support/files.hpp"

#include "lapilli/text.hpp"

#include <array>

namespace augur {

using zod::Json;

namespace {

using Prepared = BasicExpected<ChainWork, ChainRefusal>;

std::shared_ptr<zod::StringSchema> text() { return zod::string()->min(1); }

zod::SchemaPtr texts() { return zod::array(text()); }

std::optional<std::string> text_if(const Json& params, const char* key) {
    const Json* value = member(params, key);
    return value == nullptr ? std::nullopt : std::optional(value->get<std::string>());
}

bool flag_of(const Json& params, const char* key, bool fallback) {
    const Json* value = member(params, key);
    return value == nullptr ? fallback : value->get<bool>();
}

template <class T>
BasicUnexpected<ChainRefusal> refused(const Expected<T>& result,
                                      ChainRefusal (*reason)(const Error&)) {
    return BasicUnexpected(reason(result.error()));
}

// 始める前に分かる誤り: 台帳か設定が読めない、渡された commit と HEAD が違う
std::optional<ChainRefusal> check_worktree(const std::string& repo_path,
                                           const std::optional<std::string>& head) {
    if (const auto tests = load_tests_config(repo_path); !tests)
        return bad_repository(tests.error());
    if (const auto records = load_validated_registry(repo_path); !records)
        return bad_repository(records.error());
    const auto git = read_git_metadata(repo_path);
    if (!git) return bad_repository(git.error());
    if (head && lapilli::text::ascii_lower(*head) != lapilli::text::ascii_lower(git->head_sha))
        return ChainRefusal{
            "AUGUR_HEAD_MISMATCH",
            "requested head " + *head + " does not match repository HEAD " + git->head_sha};
    return std::nullopt;
}

Json run_data(const RunRecord& record, bool cached) {
    Json data{{"runId", record.at("runId")}, {"status", record.at("status")}};
    data.update(record.at("summary"));
    data["cached"] = cached;
    return data;
}

// Revisor は、選ばれた試験が無いことを失敗と数えない
Json empty_run() {
    return {{"runId", nullptr}, {"status", "empty"}, {"total", 0}, {"passed", 0},
            {"failed", 0},      {"skipped", 0},      {"error", 0}, {"cached", false}};
}

Prepared test_run(const Json& params, const Io& io) {
    static const zod::SchemaPtr schema =
        zod::object({{"repo", text()},
                     {"bundle", text()},
                     {"head", zod::optional(text())},
                     {"bus", zod::optional(text())},
                     {"cached", zod::optional(zod::boolean())},
                     {"promote", zod::optional(zod::boolean())},
                     {"forRevisor", zod::optional(zod::boolean())}})
            ->strict();
    const auto checked = parse_with(*schema, params);
    if (!checked) return refused(checked, bad_request);
    const auto bundle = parse_bundle(text_at(params, "bundle"));
    if (!bundle) return refused(bundle, bad_request);
    const auto config = load_config(io.home);
    if (!config) return refused(config, bad_repository);
    RunInput input;
    input.repo_path = resolve_path(io.cwd, text_at(params, "repo"));
    input.bundle = bundle.value();
    input.head = text_if(params, "head");
    input.bus = text_if(params, "bus");
    input.cached = flag_of(params, "cached", false);
    input.promote = flag_of(params, "promote", true);
    input.for_revisor = flag_of(params, "forRevisor", false);
    if (auto problem = check_worktree(input.repo_path, input.head))
        return BasicUnexpected(std::move(*problem));
    return ChainWork([input, config = config.value()](Step& root) -> Expected<Json> {
        bool cached = false;
        const auto record = operations::run(config, input, root, &cached);
        if (record) return run_data(record.value(), cached);
        if (input.for_revisor && record.error().reason == "bundle-empty") return empty_run();
        return Unexpected(record.error());
    });
}

Prepared execution_plan(const Json& params, const Io& io) {
    static const zod::SchemaPtr schema =
        zod::object({{"repo", text()},
                     {"bundles", zod::array(text(), 1)},
                     {"subject", run_subject_schema()},
                     {"policy", zod::optional(test_policy_schema())},
                     {"baseLedger", zod::optional(zod::array(zod::unknown()))},
                     {"baseConfig", zod::optional(zod::unknown())},
                     {"changedAnchors", zod::optional(texts())},
                     {"changedPaths", zod::optional(texts())},
                     {"bus", zod::optional(text())},
                     {"out", zod::optional(text())}})
            ->strict();
    auto checked = parse_with(*schema, params);
    if (!checked) return refused(checked, bad_request);
    const Json fields = std::move(checked).value();
    const auto config = load_config(io.home);
    if (!config) return refused(config, bad_repository);
    ExecPlanInput input;
    input.repo_path = resolve_path(io.cwd, text_at(fields, "repo"));
    input.bundles = fields.at("bundles").get<std::vector<std::string>>();
    for (const std::string& bundle : input.bundles)
        if (const auto request = parse_bundle(bundle); !request)
            return refused(request, bad_request);
    input.subject = fields.at("subject");
    if (const Json* policy = member(fields, "policy")) input.policy = *policy;
    if (const Json* lines = member(fields, "baseLedger"))
        input.base_ledger = lines->get<std::vector<Json>>();
    if (const Json* base = member(fields, "baseConfig")) input.base_config = *base;
    if (const Json* anchors = member(fields, "changedAnchors"))
        input.changed_anchors = anchors->get<std::vector<std::string>>();
    if (const Json* paths = member(fields, "changedPaths"))
        input.changed_paths = paths->get<std::vector<std::string>>();
    input.bus = text_if(fields, "bus");
    std::optional<std::string> out = text_if(fields, "out");
    if (out) out = resolve_path(io.cwd, *out);
    if (auto problem = check_worktree(input.repo_path, text_at(input.subject, "prHeadSha")))
        return BasicUnexpected(std::move(*problem));
    return ChainWork([input, out, config = config.value()](Step& root) -> Expected<Json> {
        const auto plan = operations::exec_plan(config, input, root);
        // 失敗の理由は、単位の行に出ている
        if (!plan) return Unexpected(failed(plan.error().message, plan.error().exit_code()));
        if (!plan.value()) return Unexpected(failed("test bundle is empty", 3));
        const ExecutionPlan& value = *plan.value();
        Json data{{"executionPlanId", value.at("executionPlanId")},
                  {"nodes", value.at("nodes").size()},
                  {"planDigest", value.at("planDigest")}};
        const std::string body = lapilli::json::stringify(value, 2) + "\n";
        if (out) {
            AUGUR_TRY([[maybe_unused]] const Done written,
                      because(write_text(*out, body), "write-failed", true));
            data["planFile"] = *out;
            return data;
        }
        // 計画には小数があり、封筒の値にはできないので、JSON の文のまま運ぶ
        constexpr std::size_t most = 128 * 1024;
        if (body.size() > most)
            return Unexpected(because(
                failed("the plan is too large for the answer; pass `out` to write it to a file"),
                "plan-too-large"));
        data["plan"] = body;
        return data;
    });
}

Prepared flag_send(const Json& params, const Io& io) {
    static const zod::SchemaPtr schema =
        zod::object({{"run", text()}, {"pullRequest", text()->max(256)}})->strict();
    const auto checked = parse_with(*schema, params);
    if (!checked) return refused(checked, bad_request);
    const auto config = load_config(io.home);
    if (!config) return refused(config, bad_repository);
    return ChainWork([run = text_at(params, "run"), pull_request = text_at(params, "pullRequest"),
                      config = config.value()](Step& root) -> Expected<Json> {
        AUGUR_TRY(const std::string id, operations::flag_in_steps(config, run, pull_request, root));
        return Json{{"pullRequest", id}};
    });
}

Prepared evidence_publish(const Json& params, const Io& io) {
    static const zod::SchemaPtr schema = zod::object({{"run", text()},
                                                      {"repo", zod::optional(text())},
                                                      {"dryRun", zod::optional(zod::boolean())}})
                                             ->strict();
    const auto checked = parse_with(*schema, params);
    if (!checked) return refused(checked, bad_request);
    const auto config = load_config(io.home);
    if (!config) return refused(config, bad_repository);
    std::optional<std::string> repo = text_if(params, "repo");
    if (repo) repo = resolve_path(io.cwd, *repo);
    return ChainWork([run = text_at(params, "run"), repo,
                      dry_run = flag_of(params, "dryRun", false),
                      config = config.value()](Step& root) {
        return operations::evidence_in_steps(config, run, repo, dry_run, root);
    });
}

constexpr std::array operations_table{ChainOperation{.name = "test.run",
                                                     .root = "test-run",
                                                     .timeout_ms = 14400000,
                                                     .required_units = 2,
                                                     .required_depth = 2,
                                                     .prepare = test_run},
                                      ChainOperation{.name = "test.execution.plan",
                                                     .root = "execution-plan",
                                                     .timeout_ms = 1200000,
                                                     .read_only = true,
                                                     .required_units = 3,
                                                     .required_depth = 2,
                                                     .prepare = execution_plan},
                                      ChainOperation{.name = "test.flag.send",
                                                     .root = "test-flag",
                                                     .timeout_ms = 120000,
                                                     .required_units = 4,
                                                     .required_depth = 2,
                                                     .prepare = flag_send},
                                      ChainOperation{.name = "test.evidence.publish",
                                                     .root = "test-evidence",
                                                     .timeout_ms = 900000,
                                                     .required_units = 3,
                                                     .required_depth = 2,
                                                     .prepare = evidence_publish}};

} // namespace

std::span<const ChainOperation> ledger_chains() { return operations_table; }

} // namespace augur
