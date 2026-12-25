// Domain: test-lifecycle
// 途中の状態を返す操作のうち、テストの計画と作成のもの (spec/interface/test-operations.md)。
#include "app/chain_operation.hpp"
#include "authoring/latency.hpp"
#include "authoring/operations.hpp"
#include "authoring/patterns.hpp"
#include "config/tests_config.hpp"
#include "ledger/fields.hpp"
#include "support/files.hpp"

#include <array>
#include <filesystem>

namespace augur {

namespace {

using authoring::Operations;
using authoring::text_of;
using zod::Json;
using Prepared = BasicExpected<ChainWork, ChainRefusal>;

std::shared_ptr<zod::StringSchema> text() { return zod::string()->min(1); }

template <class T>
BasicUnexpected<ChainRefusal> refused(const Expected<T>& result,
                                      ChainRefusal (*reason)(const Error&)) {
    return BasicUnexpected(reason(result.error()));
}
BasicUnexpected<ChainRefusal> refused(const std::string& message) {
    return BasicUnexpected(bad_request(failed(message, 1)));
}

// Augur の設定。リポの設定と台帳が読めることも確かめる
Expected<AugurConfig> settings(const Io& io, const std::string& repo_path) {
    AUGUR_TRY([[maybe_unused]] const TestsConfig tests, load_tests_config(repo_path));
    AUGUR_TRY([[maybe_unused]] const TestRecords records, load_registry(repo_path));
    return load_config(io.home);
}

Prepared plan_create(const Json& params, const Io& io) {
    static const zod::SchemaPtr schema =
        zod::object({{"repo", text()},
                     {"source", zod::enum_({"analyze", "analysis", "incident"})},
                     {"base", zod::optional(text()->max(256))},
                     {"file", zod::optional(text())},
                     {"impact", zod::optional(zod::boolean())}})
            ->strict();
    const auto checked = parse_with(*schema, params);
    if (!checked) return refused(checked, bad_request);
    const std::string kind = text_at(params, "source");
    const Json *file = member(params, "file"), *base = member(params, "base"),
               *impact = member(params, "impact");
    if ((kind == "analyze") != (file == nullptr))
        return refused(kind == "analyze" ? "file: only for `analysis` and `incident`"
                                         : "file: required for `" + kind + "`");
    if (base != nullptr && kind != "analyze") return refused("base: only for `analyze`");

    Json source{{"type", kind == "incident" ? "incident" : "pr"},
                {"noImpact", impact != nullptr && !impact->get<bool>()}};
    if (kind == "analyze") source["analyze"] = true;
    if (base != nullptr) source["base"] = *base;
    if (file != nullptr) {
        // "run:<実行番号>" はファイルではなく、残っている記録を指す
        std::string path = file->get<std::string>();
        if (kind != "incident" || !path.starts_with("run:")) {
            path = resolve_path(io.cwd, path);
            std::error_code unreadable; // 無いファイルは、読むときの失敗になる
            const auto size = std::filesystem::file_size(to_path(path), unreadable);
            if (!unreadable && size > (64U << 20U)) return refused("file: larger than 64 MiB");
        }
        source[kind == "incident" ? "file" : "analysisFile"] = path;
    }
    const std::string repo = resolve_path(io.cwd, text_at(params, "repo"));
    const auto config = settings(io, repo);
    if (!config) return refused(config, bad_repository);
    return ChainWork([repo, source, config = config.value()](Step& root) -> Expected<Json> {
        AUGUR_TRY(const Json plan,
                  Operations::system(config, root.stop()).plan(repo, source, root));
        return Json{{"planId", plan.at("planId")},
                    {"status", plan.at("status")},
                    {"targets", plan.at("targets").size()}};
    });
}

Prepared author_run(const Json& params, const Io& io) {
    static const zod::SchemaPtr schema =
        zod::object({{"repo", text()},
                     {"plan", authoring::plan_id_schema()},
                     {"author", zod::enum_({"session", "claude-cli"})},
                     {"before", zod::optional(text()->max(64))},
                     {"bus", zod::optional(text())}})
            ->strict();
    const auto checked = parse_with(*schema, params);
    if (!checked) return refused(checked, bad_request);
    authoring::AuthorInput input;
    input.plan_id = text_at(params, "plan");
    input.repo_path = resolve_path(io.cwd, text_at(params, "repo"));
    input.author = text_at(params, "author");
    if (const Json* before = member(params, "before")) input.before = before->get<std::string>();
    if (const Json* bus = member(params, "bus")) input.bus = bus->get<std::string>();
    if (input.before && !authoring::is_commit(*input.before))
        return refused("before: must be a 7-64 character hexadecimal SHA");
    const auto config = settings(io, input.repo_path);
    if (!config) return refused(config, bad_repository);
    return ChainWork([input, config = config.value()](Step& root) -> Expected<Json> {
        AUGUR_TRY(const Json result, Operations::system(config, root.stop()).author(input, root));
        Json failures = Json::array();
        for (const Json& item : result.at("failed")) failures.push_back(item.at("key"));
        Json data{{"written", result.at("authored").size()}, {"failed", failures}};
        for (const char* key : {"runId", "beforeRunId"})
            if (const Json* id = member(result, key)) data[key] = *id;
        return data;
    });
}

Prepared latency_measure(const Json& params, const Io& io) {
    const auto count = [](double most) {
        return zod::optional(zod::number()->int_()->min(1)->max(most));
    };
    static const zod::SchemaPtr schema = zod::object({{"repo", zod::optional(text())},
                                                      {"service", zod::optional(text())},
                                                      {"iterations", count(1000)},
                                                      {"thresholdMs", count(600000)},
                                                      {"requestTimeoutMs", count(60000)}})
                                             ->strict();
    const auto checked = parse_with(*schema, params);
    if (!checked) return refused(checked, bad_request);
    authoring::LatencyOptions options;
    if (const Json* service = member(params, "service"))
        options.service = service->get<std::string>();
    for (const auto& [key, target] : {std::pair{"iterations", &options.iterations},
                                      std::pair{"thresholdMs", &options.threshold_ms},
                                      std::pair{"requestTimeoutMs", &options.request_timeout_ms}})
        if (const Json* value = member(params, key)) *target = value->get<double>();
    const Json* repo = member(params, "repo");
    const std::string path = resolve_path(io.cwd, repo == nullptr ? "." : repo->get<std::string>());
    return ChainWork([path, options, home = io.home](Step& root) -> Expected<Json> {
        Anatomia anatomia = Anatomia::locate(home);
        anatomia.stop = root.stop();
        authoring::LatencyCheckDependencies dependencies;
        dependencies.entrypoints = [&](const std::string& at) { return anatomia.entrypoints(at); };
        dependencies.probe.get = authoring::http_get_until(root.stop());
        dependencies.probe.stop = root.stop();
        AUGUR_TRY(const Json report, authoring::check_latency(path, options, dependencies, root));
        return authoring::latency_counts(report);
    });
}

constexpr std::array operations_table{ChainOperation{.name = "test.plan.create",
                                                     .root = "test-plan",
                                                     .timeout_ms = 1200000,
                                                     .required_units = 6,
                                                     .required_depth = 3,
                                                     .prepare = plan_create},
                                      ChainOperation{.name = "test.author.run",
                                                     .root = "test-author",
                                                     .timeout_ms = 7200000,
                                                     .required_units = 3,
                                                     .required_depth = 2,
                                                     .prepare = author_run},
                                      ChainOperation{.name = "service.latency.measure",
                                                     .root = "latency",
                                                     .timeout_ms = 3600000,
                                                     .read_only = true,
                                                     .required_units = 5,
                                                     .required_depth = 3,
                                                     .prepare = latency_measure}};

} // namespace

std::span<const ChainOperation> authoring_chains() { return operations_table; }

} // namespace augur
