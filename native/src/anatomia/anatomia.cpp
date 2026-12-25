// Domain: test-lifecycle
#include "anatomia/anatomia.hpp"

#include "config/augur_config.hpp"
#include "support/collate.hpp"
#include "support/files.hpp"
#include "support/js_parse.hpp"

#include "lapilli/process.hpp"
#include "lapilli/text.hpp"

#include <algorithm>
#include <set>

namespace augur {

using zod::Json;

namespace {

using StringSet = std::set<std::string, lapilli::text::JsLess>;

zod::SchemaPtr count() { return zod::number()->int_()->min(0); }

const zod::Schema& hits_schema() {
    using namespace zod;
    static const SchemaPtr instance =
        object({{"hits", array(object({
                                          {"name", string()},
                                          {"signature", string()},
                                          {"filePath", string()},
                                          {"startLine", count()},
                                          {"endLine", count()},
                                          {"anchor", nullable(string())},
                                          {"fanIn", count()},
                                          {"fanOut", count()},
                                      })
                                   ->passthrough())}})
            ->passthrough();
    return *instance;
}

const zod::Schema& program_schema() {
    using namespace zod;
    static const SchemaPtr instance =
        object({
                   {"modules", array(object({{"moduleId", string()},
                                             {"layer", nullable(string())},
                                             {"files", array(string())}})
                                         ->passthrough())},
                   {"totals", object({{"unclassifiedModules", count()}})->passthrough()},
               })
            ->passthrough();
    return *instance;
}

const zod::Schema& entrypoints_schema() {
    using namespace zod;
    static const SchemaPtr instance =
        object({{"entries", array(object({
                                             {"id", string()},
                                             {"classes", array(string())},
                                             {"symbol", object({{"anchor", string()},
                                                                {"name", string()},
                                                                {"path", string()},
                                                                {"line", count()}})
                                                            ->passthrough()},
                                             {"reasons", optional(array(string()))},
                                         })
                                      ->passthrough())}})
            ->passthrough();
    return *instance;
}

// String#slice(-2000)
std::string tail(const std::string& text) { return lapilli::text::js_slice(text, -2000); }

} // namespace

zod::SchemaPtr pr_review_schema() {
    static const zod::SchemaPtr instance = [] {
        using namespace zod;
        const auto text = string();
        const auto functions = array(object({{"anchor", nullable(text)},
                                             {"name", text},
                                             {"line", count()},
                                             {"signature", optional(text)}})
                                         ->passthrough());
        return SchemaPtr(
            object(
                {
                    {"temporary", literal(true)},
                    {"diff",
                     object({
                                {"available", boolean()},
                                {"head", optional(nullable(text))},
                                {"files", array(object({
                                                           {"path", text},
                                                           {"status", enum_({"added", "deleted",
                                                                             "modified"})},
                                                           {"added", functions},
                                                           {"changed", functions},
                                                           {"removed", functions},
                                                       })
                                                    ->passthrough())},
                                {"anchors", object({{"added", array(text)},
                                                    {"changed", array(text)},
                                                    {"all", array(text)}})
                                                ->passthrough()},
                            })
                         ->passthrough()},
                    {"domain",
                     object({
                                {"targetDomains",
                                 array(object({{"name", text}, {"changedAnchors", array(text)}})
                                           ->passthrough())},
                                {"dualLayer",
                                 object({{"unclassifiedAnchors", array(text)}})->passthrough()},
                            })
                         ->passthrough()},
                    {"quality",
                     object({{"changedFunctions", array(object({
                                                                   {"anchor", text},
                                                                   {"cyclomatic", number()->min(0)},
                                                                   {"fanIn", count()},
                                                                   {"fanOut", count()},
                                                               })
                                                            ->passthrough())}})
                         ->passthrough()},
                    {"architecture",
                     object({{"changedViolations",
                              array(object({
                                               {"severity", text},
                                               {"locations",
                                                array(object({{"anchor", text}})->passthrough())},
                                           })
                                        ->passthrough())}})
                         ->passthrough()},
                })
                ->passthrough());
    }();
    return instance;
}

std::vector<std::string> changed_anchors(const Json& review) {
    StringSet unique;
    for (const char* key : {"added", "changed"})
        for (const Json& anchor : review.at("diff").at("anchors").at(key))
            unique.insert(anchor.get<std::string>());
    return {unique.begin(), unique.end()};
}

std::map<std::string, std::vector<std::string>> reported_callers(const Json& review,
                                                                 int caller_depth) {
    static const zod::SchemaPtr impact = [] {
        using namespace zod;
        return SchemaPtr(object({{"callerDepth", count()}, {"callers", record(array(string()))}}));
    }();
    if (!review.contains("impact")) return {};
    const auto parsed = parse_with(*impact, review.at("impact"));
    if (!parsed || parsed->at("callerDepth").get<double>() != caller_depth) return {};
    return parsed->at("callers").get<std::map<std::string, std::vector<std::string>>>();
}

Anatomia Anatomia::locate(const std::string& home) {
    const std::string configured = environment("AUGUR_ANATOMIA_DIR");
    return {.directory =
                configured.empty() ? resolve_path(home, "../Anatomia") : resolve_path(configured)};
}

Expected<Json> Anatomia::run(const std::vector<std::string>& arguments) const {
    const std::string cli = resolve_path(directory, "bin/anatomia.mjs");
    if (!file_exists(cli))
        return Unexpected(
            because(failed("Anatomia CLI not found: " + cli), "anatomia-unavailable"));
    lapilli::process::Spec spec;
    spec.argv = {"node", cli};
    spec.argv.insert(spec.argv.end(), arguments.begin(), arguments.end());
    spec.timeout = timeout;
    spec.max_stdout = 512U << 20U;
    spec.stderr_tail_only = true;
    const auto result = lapilli::process::run(spec, stop);
    if (result.cancelled) return Unexpected(stopped_error());
    if (result.spawn_error)
        return Unexpected(
            because(failed("Anatomia failed to start: " + result.spawn_error->message),
                    "anatomia-unavailable"));
    if (result.timed_out)
        return Unexpected(
            because(failed("Anatomia timed out after " + std::to_string(timeout.count()) + "ms"),
                    "anatomia-failed", true));
    if (result.output_overflow)
        return Unexpected(because(failed("Anatomia output is too large"), "anatomia-bad-output"));
    if (result.exit_code != 0) {
        const std::string code =
            result.signal != 0 ? "by signal" : std::to_string(result.exit_code);
        return Unexpected(because(failed("Anatomia exited " + code + ": " +
                                         tail(lapilli::text::sanitize_utf8(result.err))),
                                  "anatomia-failed", true));
    }
    std::string why;
    auto value = js_parse(lapilli::text::sanitize_utf8(result.out), &why);
    if (!value)
        return Unexpected(
            because(failed("Anatomia returned invalid JSON: " + why), "anatomia-bad-output"));
    return std::move(*value);
}

Expected<Json> Anatomia::pr_review(const std::string& repo_path,
                                   const std::optional<std::string>& base,
                                   const std::optional<int>& caller_depth) const {
    std::vector<std::string> arguments{"pr-review", "--repo", resolve_path(repo_path), "--json"};
    if (base && !base->empty()) arguments.insert(arguments.end(), {"--base", *base});
    if (caller_depth)
        arguments.insert(arguments.end(), {"--caller-depth", std::to_string(*caller_depth)});
    AUGUR_TRY(const Json value, run(arguments));
    return parse_with(*pr_review_schema(), value);
}

Expected<Json> Anatomia::domains_program(const std::string& repo_path) const {
    AUGUR_TRY(const Json value,
              run({"domains", "program", "--repo", resolve_path(repo_path), "--json"}));
    return parse_with(program_schema(), value);
}

Expected<Json> Anatomia::entrypoints(const std::string& repo_path) const {
    AUGUR_TRY(const Json value, run({"entrypoints", "--repo", resolve_path(repo_path), "--json"}));
    return parse_with(entrypoints_schema(), value);
}

Expected<Json> Anatomia::where(const std::string& task, const std::string& repo_path) const {
    return run({"where", "--task", task, "--repo", resolve_path(repo_path), "--json"});
}

Expected<std::vector<Json>> Anatomia::find(const std::string& name,
                                           const std::string& repo_path) const {
    AUGUR_TRY(const Json value,
              run({"find", name, "--repo", resolve_path(repo_path), "--limit", "1000", "--json"}));
    AUGUR_TRY(const Json parsed, parse_with(hits_schema(), value));
    return parsed.at("hits").get<std::vector<Json>>();
}

Expected<std::vector<Json>> Anatomia::callers(const std::string& name, const std::string& repo_path,
                                              int depth) const {
    std::set<std::string> seen;
    std::vector<Json> output;
    std::vector<std::string> frontier{name};
    for (int level = 0; level < depth && !frontier.empty(); ++level) {
        std::sort(frontier.begin(), frontier.end(), lapilli::text::JsLess{});
        std::vector<std::string> next;
        for (const std::string& symbol : frontier) {
            AUGUR_TRY(const Json value, run({"callers", symbol, "--repo", resolve_path(repo_path),
                                             "--limit", "1000", "--json"}));
            AUGUR_TRY(const Json parsed, parse_with(hits_schema(), value));
            for (const Json& hit : parsed.at("hits")) {
                if (hit.at("anchor").is_null() ||
                    !seen.insert(hit.at("anchor").get<std::string>()).second)
                    continue;
                output.push_back(hit);
                if (hit.at("fanIn").get<double>() > 0)
                    next.push_back(hit.at("anchor").get<std::string>());
            }
        }
        frontier = std::move(next);
    }
    std::stable_sort(output.begin(), output.end(), [](const Json& left, const Json& right) {
        return locale_compare(left.at("anchor").get_ref<const std::string&>(),
                              right.at("anchor").get_ref<const std::string&>()) < 0;
    });
    return output;
}

Expected<std::vector<std::string>> Anatomia::collect_callers(
    const std::string& repo_path, const std::vector<std::string>& anchors, int depth) const {
    std::vector<std::string> sorted = anchors;
    std::sort(sorted.begin(), sorted.end(), lapilli::text::JsLess{});
    const std::set<std::string> direct(anchors.begin(), anchors.end());
    StringSet impacted;
    for (const std::string& anchor : sorted) {
        AUGUR_TRY(const std::vector<Json> hits, callers(anchor, repo_path, depth));
        for (const Json& hit : hits)
            if (const auto name = hit.at("anchor").get<std::string>(); !direct.contains(name))
                impacted.insert(name);
    }
    return std::vector<std::string>(impacted.begin(), impacted.end());
}

Expected<PrImpact> analyze_pr(Anatomia anatomia, const std::string& repo_path,
                              const std::optional<std::string>& base, int caller_depth,
                              const Step& parent) {
    anatomia.stop = parent.stop();
    Step step = parent.begin({.name = "impact"});
    PrImpact impact;
    // 形の合わない答えは、頼み方を変えても直らない
    AUGUR_TRY(impact.analysis, step.guard(because(anatomia.pr_review(repo_path, base, caller_depth),
                                                  "anatomia-bad-output")));
    impact.changed_anchors = changed_anchors(impact.analysis);
    const auto reported = reported_callers(impact.analysis, caller_depth);
    StringSet impacted;
    std::vector<std::string> unknown;
    for (const std::string& anchor : impact.changed_anchors) {
        const auto known = reported.find(anchor);
        if (known == reported.end())
            unknown.push_back(anchor);
        else
            impacted.insert(known->second.begin(), known->second.end());
    }
    AUGUR_TRY(const std::vector<std::string> asked,
              step.guard(because(anatomia.collect_callers(repo_path, unknown, caller_depth),
                                 "anatomia-bad-output")));
    impacted.insert(asked.begin(), asked.end());
    for (const std::string& anchor : impact.changed_anchors) impacted.erase(anchor);
    impact.impacted_anchors.assign(impacted.begin(), impacted.end());
    step.done(
        {{"changed", impact.changed_anchors.size()}, {"impacted", impact.impacted_anchors.size()}});
    return impact;
}

} // namespace augur
