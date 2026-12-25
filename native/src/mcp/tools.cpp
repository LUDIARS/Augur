// Domain: test-lifecycle
#include "mcp/tools.hpp"

#include "authoring/operations.hpp"
#include "contracts/summary.hpp"
#include "ledger/bundle.hpp"
#include "ledger/fields.hpp"
#include "ledger/operations.hpp"
#include "support/files.hpp"
#include "support/ids.hpp"
#include "support/js_text.hpp"

#include "lapilli/process.hpp"
#include "lapilli/text.hpp"
#include "lapilli/url.hpp"

#include <algorithm>
#include <functional>
#include <memory>
#include <vector>

namespace augur::mcp {

namespace {

// 道具が受け取る欄 1 つ: 検査と、tools/list に載せる JSON Schema
struct Field {
    std::string name;
    zod::SchemaPtr schema;
    Json description;
    bool required;
};

Field text(std::string name, bool required = false) {
    zod::SchemaPtr schema = zod::string();
    return {
        std::move(name), required ? schema : zod::optional(schema), {{"type", "string"}}, required};
}
Field choice(std::string name, const std::vector<std::string>& values, bool required = false) {
    zod::SchemaPtr schema = zod::enum_(values);
    return {std::move(name),
            required ? schema : zod::optional(schema),
            {{"type", "string"}, {"enum", values}},
            required};
}

const std::vector<std::string>& bundle_kinds() {
    static const std::vector<std::string> kinds{"pr", "domain", "all", "ids"};
    return kinds;
}

Field bundle() {
    const Field kind = choice("kind", bundle_kinds(), true);
    return {"bundle",
            zod::union_({zod::string(),
                         zod::object({{"kind", kind.schema},
                                      {"selector", zod::optional(zod::nullable(zod::string()))}})}),
            {{"anyOf",
              {{{"type", "string"}},
               {{"type", "object"},
                {"properties",
                 {{"kind", kind.description}, {"selector", {{"type", {"string", "null"}}}}}},
                {"required", {"kind"}},
                {"additionalProperties", false}}}}},
            true};
}

struct Tool {
    std::string name, description;
    std::vector<Field> fields;
    // 文字列ならそのまま、ほかは 2 字下げの JSON にして返す
    std::function<Expected<Json>(const Json& input)> run;
};

Json describe(const Tool& tool) {
    Json properties = Json::object(), required = Json::array();
    for (const Field& field : tool.fields) {
        properties[field.name] = field.description;
        if (field.required) required.push_back(field.name);
    }
    Json input{{"type", "object"}, {"properties", properties}};
    if (!required.empty()) input["required"] = required;
    input["additionalProperties"] = false;
    input["$schema"] = "http://json-schema.org/draft-07/schema#";
    return {{"name", tool.name},
            {"description", tool.description},
            {"inputSchema", input},
            {"execution", {{"taskSupport", "forbidden"}}}};
}

Json tool_result(const std::string& text, bool failed) {
    Json out{{"content", {{{"type", "text"}, {"text", text}}}}};
    if (failed) out["isError"] = true;
    return out;
}

// SDK が例外の文の頭に付ける形
std::string protocol_error(const std::string& message) {
    return "MCP error " + std::to_string(invalid_params) + ": " + message;
}

Json call(const std::vector<Tool>& tools, const std::string& name, const Json* arguments) {
    const auto tool = std::find_if(tools.begin(), tools.end(),
                                   [&](const Tool& item) { return item.name == name; });
    if (tool == tools.end())
        return tool_result(protocol_error("Tool " + name + " not found"), true);
    zod::ObjectSchema::Shape shape;
    for (const Field& field : tool->fields) shape.emplace_back(field.name, field.schema);
    const zod::Result input = zod::safe_parse(*zod::object(std::move(shape)), arguments);
    if (!input.success()) {
        std::vector<std::string> problems;
        for (const zod::Issue& issue : input.issues)
            problems.push_back(
                issue.message +
                (issue.path.empty() ? "" : " at " + issue.path.front().get<std::string>()));
        return tool_result(protocol_error("Input validation error: Invalid arguments for tool " +
                                          name + ": " + lapilli::text::js_join(problems, "\n")),
                           true);
    }
    const auto result = tool->run(*input.data);
    if (!result) return tool_result(issue_list(result.error()), true);
    return tool_result(result->is_string() ? result->get<std::string>() : stringify(*result, 2),
                       false);
}

std::optional<std::string> optional_text(const Json& input, const char* key) {
    const Json* value = member(input, key);
    return value == nullptr ? std::nullopt : std::optional(value->get<std::string>());
}

// 記録を送り終えるまで。1 件ずつ送るので長めに取る
constexpr std::chrono::seconds node_timeout{900};

// 記録のリポに TS/JS の契約があるときは、契約を数えられる Node 版の CLI に任せる。任せないなら空
std::optional<Expected<std::string>> through_node(const AugurConfig& config,
                                                  const std::string& run_id,
                                                  std::vector<std::string> arguments) {
    if (!environment("AUGUR_NO_HANDOVER").empty()) return std::nullopt;
    const auto run = operations::find_run(config, run_id);
    if (!run || !has_script_contracts(text_at(run.value(), "repoPath"))) return std::nullopt;
    lapilli::process::Spec spec;
    spec.argv = {"node", resolve_path(config.home, "bin/augur-node.mjs"), "tests"};
    spec.argv.insert(spec.argv.end(), arguments.begin(), arguments.end());
    spec.env = {{"AUGUR_HOME", config.home}};
    spec.timeout = node_timeout;
    const lapilli::process::Result result = lapilli::process::run(spec);
    if (result.spawn_error)
        return Unexpected(failed("cannot start the Node edition: " + result.spawn_error->message));
    if (result.timed_out)
        return Unexpected(failed("the Node edition did not finish within " +
                                 std::to_string(node_timeout.count()) + " seconds"));
    // flag は、断られても結果を書いてから 0 以外で終わる
    if (!result.out.empty()) return lapilli::text::sanitize_utf8(result.out);
    const std::string problem = lapilli::text::sanitize_utf8(result.err);
    const std::size_t at = problem.find("error: ");
    return Unexpected(
        failed(lapilli::text::js_trim(at == std::string::npos ? problem : problem.substr(at + 7))));
}

std::string without_last_newline(std::string text) {
    if (text.ends_with('\n')) text.pop_back();
    return text;
}

std::vector<Tool> tools(const AugurConfig& config, const std::string& cwd) {
    // 引数にあるリポの絶対パス
    const auto repository = [&config, cwd](const Json& input) -> Expected<std::string> {
        AUGUR_TRY(const std::string path,
                  operations::resolve_repository(config, optional_text(input, "repository"),
                                                 optional_text(input, "repoPath")));
        return resolve_path(cwd, path);
    };
    const Field owner = text("repository"), folder = text("repoPath"), run_id = text("runId", true),
                plan_id = text("planId", true), here = text("repoPath", true);

    return {
        {"augur_tests_catalog",
         "List business-domain features and their registered tests.",
         {owner, folder},
         [=, &config](const Json& input) -> Expected<Json> {
             AUGUR_TRY(const std::string repo, repository(input));
             return operations::catalog(config, repo);
         }},
        {"augur_tests_list",
         "List registered tests.",
         {owner, folder, text("domain"), text("kind"), text("status")},
         [=](const Json& input) -> Expected<Json> {
             AUGUR_TRY(const std::string repo, repository(input));
             AUGUR_TRY(const TestRecords found,
                       operations::list_tests(
                           repo, {optional_text(input, "domain"), optional_text(input, "kind"),
                                  optional_text(input, "status")}));
             return Json(found);
         }},
        {"augur_tests_plan",
         "Create a deterministic test plan (Phase T2).",
         {owner, folder, {"source", zod::unknown(), Json::object(), false}},
         [=, &config](const Json& input) -> Expected<Json> {
             AUGUR_TRY(const std::string repo, repository(input));
             const Json* source = member(input, "source");
             return authoring::Operations::system(config).plan(
                 repo, source == nullptr ? std::nullopt : std::optional(*source));
         }},
        {"augur_tests_register_from_plan",
         "Register session-authored tests from a stored plan.",
         {here, plan_id},
         [=, &config](const Json& input) -> Expected<Json> {
             return authoring::Operations::system(config).register_from_plan(
                 resolve_path(cwd, text_at(input, "repoPath")), text_at(input, "planId"));
         }},
        {"augur_tests_author",
         "Author tests from a stored plan (Phase T2).",
         {here, plan_id, choice("author", {"session", "claude-cli"}, true), text("bus"),
          text("before")},
         [=, &config](const Json& input) -> Expected<Json> {
             return authoring::Operations::system(config).author(
                 {text_at(input, "planId"), resolve_path(cwd, text_at(input, "repoPath")),
                  text_at(input, "author"), optional_text(input, "bus"),
                  optional_text(input, "before")});
         }},
        {"augur_tests_run",
         "Run a registered test bundle.",
         {owner,
          folder,
          bundle(),
          text("head"),
          text("bus"),
          {"cached", zod::optional(zod::boolean()), {{"type", "boolean"}}, false}},
         [=, &config](const Json& input) -> Expected<Json> {
             RunInput run;
             if (const Json& asked = input.at("bundle"); asked.is_string()) {
                 AUGUR_TRY(run.bundle, parse_bundle(asked.get<std::string>()));
             } else {
                 const Json* selector = member(asked, "selector");
                 run.bundle.kind = text_at(asked, "kind");
                 if (selector != nullptr && selector->is_string())
                     run.bundle.selector = selector->get<std::string>();
             }
             AUGUR_TRY(run.repo_path, repository(input));
             run.head = optional_text(input, "head");
             run.bus = optional_text(input, "bus");
             const Json* cached = member(input, "cached");
             run.cached = cached != nullptr && cached->get<bool>();
             return operations::run(config, run);
         }},
        {"augur_tests_report",
         "Render a run report; markdown is the default for agent readers.",
         {run_id, choice("format", {"json", "markdown"})},
         [=, &config](const Json& input) -> Expected<Json> {
             const std::string id = text_at(input, "runId");
             const bool json = optional_text(input, "format") == "json";
             if (auto told =
                     through_node(config, id, {"report", id, json ? "--json" : "--markdown"})) {
                 AUGUR_TRY(std::string told_text, std::move(*told));
                 return Json(json ? without_last_newline(std::move(told_text)) : told_text);
             }
             AUGUR_TRY(const Report report, operations::report(config, id));
             return json ? Json(report) : Json(report_markdown(report));
         }},
        {"augur_tests_verdict",
         "Attach a human or session verdict to a run.",
         {run_id, choice("decision", {"accept", "reject"}, true), text("by", true), text("note")},
         [=, &config](const Json& input) -> Expected<Json> {
             Json value{
                 {"decision", input.at("decision")}, {"by", input.at("by")}, {"at", to_iso(now())}};
             if (const Json* note = member(input, "note")) value["note"] = *note;
             return operations::verdict(config, text_at(input, "runId"), value);
         }},
        {"augur_tests_flag",
         "Push an accepted passing run to Revisor as external verification.",
         {run_id, text("pullRequestId", true)},
         [=, &config](const Json& input) -> Expected<Json> {
             const std::string id = text_at(input, "runId"),
                               pull_request = text_at(input, "pullRequestId");
             if (auto told =
                     through_node(config, id, {"flag", id, "--pr=" + pull_request, "--json"})) {
                 AUGUR_TRY(std::string told_text, std::move(*told));
                 return Json(without_last_newline(std::move(told_text)));
             }
             return operations::flag(config, id, pull_request);
         }},
        {"augur_tests_runs",
         "List cached test runs.",
         {owner, text("headSha"), text("since"), choice("status", {"passed", "failed", "error"}),
          choice("bundleKind", bundle_kinds())},
         [=, &config](const Json& input) -> Expected<Json> {
             AUGUR_TRY(
                 const std::vector<RunRecord> runs,
                 operations::list_runs(
                     config, {optional_text(input, "repository"), optional_text(input, "headSha"),
                              optional_text(input, "bundleKind"), optional_text(input, "since"),
                              optional_text(input, "status")}));
             return Json(runs);
         }},
    };
}

// new URL(uri).href。augur: のように特別でない scheme でも、パスは http と同じに畳んで書き直す
std::optional<std::string> normalize_uri(const std::string& uri) {
    const auto url = lapilli::url::parse(uri);
    if (!url) return std::nullopt;
    if (url->special || !url->opaque.starts_with("//")) return url->href();
    const std::string rest = url->opaque.substr(2);
    const std::size_t end = std::min(rest.find_first_of("/?#"), rest.size());
    const auto path = lapilli::url::parse("http://host" + rest.substr(end));
    if (!path) return std::nullopt;
    const bool bare = end == rest.size() || rest[end] != '/'; // パスの無いものに / は付かない
    return url->protocol + "//" + rest.substr(0, end) + (bare ? "" : path->pathname) +
           path->search + path->hash;
}

// augur://tests/{repository}/catalog
Reply read_catalog(const AugurConfig& config, const std::string& cwd, const std::string& asked) {
    constexpr std::string_view head = "augur://tests/", tail = "/catalog";
    const auto uri = normalize_uri(asked);
    if (!uri) return Failure{internal_error, "Invalid URL"};
    const bool shaped =
        uri->starts_with(head) && uri->ends_with(tail) && uri->size() > head.size() + tail.size();
    const std::string name =
        shaped ? uri->substr(head.size(), uri->size() - head.size() - tail.size()) : "";
    if (name.empty() || name.find_first_of("/,") != std::string::npos)
        return Failure{invalid_params, protocol_error("Resource " + *uri + " not found")};
    const auto repository = lapilli::url::decode_uri_component(name);
    if (!repository) return Failure{internal_error, "URI malformed"};
    const auto path = operations::resolve_repository(config, *repository, std::nullopt);
    if (!path) return Failure{internal_error, issue_list(path.error())};
    const auto catalog = operations::catalog(config, resolve_path(cwd, path.value()));
    if (!catalog) return Failure{internal_error, issue_list(catalog.error())};
    return Json{{"contents",
                 {{{"uri", *uri},
                   {"mimeType", "application/json"},
                   {"text", stringify(catalog.value(), 2)}}}}};
}

} // namespace

Handlers test_tools(const AugurConfig& config, const std::string& cwd) {
    const auto table = std::make_shared<const std::vector<Tool>>(tools(config, cwd));
    Json listed = Json::array();
    for (const Tool& tool : *table) listed.push_back(describe(tool));
    return {listed,
            {{{"name", "augur-tests-catalog"},
              {"uriTemplate", "augur://tests/{repository}/catalog"},
              {"mimeType", "application/json"},
              {"description", "Augur service feature and test catalog."}}},
            [table](const std::string& name, const Json* arguments) {
                return call(*table, name, arguments);
            },
            [&config, cwd](const std::string& uri) { return read_catalog(config, cwd, uri); }};
}

} // namespace augur::mcp
