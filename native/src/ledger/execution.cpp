// Domain: test-lifecycle
#include "ledger/execution.hpp"

#include "model/records.hpp"
#include "support/ids.hpp"
#include "support/js_text.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <vector>

namespace augur {

using zod::Json;

namespace {

// /^[0-9a-f]{64}$/
bool is_sha256(const std::string& s) {
    return s.size() == 64 && std::all_of(s.begin(), s.end(), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

// /^n-[0-9a-f]{12}$/
bool is_node_id(const std::string& s) {
    return s.size() == 14 && s.starts_with("n-") && std::all_of(s.begin() + 2, s.end(), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

} // namespace

zod::SchemaPtr execution_plan_schema() {
    static const zod::SchemaPtr instance = [] {
        using namespace zod;
        const auto text = string();
        const auto name = string()->min(1);
        const auto digest = string()->regex(is_sha256);
        const auto count = number()->int_()->min(0);
        const auto duration = number()->min(0);
        const auto roles = enum_({"test", "setup", "cleanup"});
        const auto classes = enum_({"failing", "unknown", "volatile", "exposed", "stable"});
        const auto predictability =
            object({
                       {"class", classes},
                       {"passRate", nullable(number()->min(0)->max(1))},
                       {"samples", count},
                       {"flips", count},
                       {"lastStatus", nullable(enum_({"passed", "failed", "error"}))},
                       {"proximity", enum_({"changed", "unrelated", "unknown"})},
                       {"expectedMs", nullable(duration)},
                   })
                ->strict();
        const auto stop = discriminated_union(
            "mode", {
                        {"kill-tree", object({{"mode", literal("kill-tree")}})->strict()},
                        {"command", object({{"mode", literal("command")},
                                            {"argv", array(text, 1)},
                                            {"graceMs", count}})
                                        ->strict()},
                        {"none", object({{"mode", literal("none")}})->strict()},
                    });
        const auto node =
            object({
                       {"nodeId", string()->regex(is_node_id)},
                       {"order", count},
                       {"role", roles},
                       {"runner", enum_(runner_ids())},
                       {"bus", text},
                       {"testIds", array(text, 1)},
                       {"requires", array(text)},
                       {"cleanupOf", optional(text)},
                       {"resources", array(test_resource_schema())},
                       {"isolation", enum_({"declared", "unknown"})},
                       {"declarationChanged", boolean()},
                       {"predictability", classes},
                       {"environment", object({
                                                  {"profile", optional(text)},
                                                  {"os", optional(text)},
                                                  {"arch", optional(text)},
                                                  {"cloud", boolean()},
                                              })
                                           ->strict()},
                       {"cost",
                        object({
                                   {"cpu", number()->int_()->positive()},
                                   {"ramMb", count},
                                   {"gpu", count},
                                   {"expectedMs", duration},
                                   {"expectedMsSource", enum_({"history", "declared", "default"})},
                               })
                            ->strict()},
                       {"launch", object({
                                             {"argv", array(text, 1)},
                                             {"cwd", name},
                                             {"envAllow", array(text)},
                                             {"timeoutMs", number()->int_()->positive()},
                                             {"stop", stop},
                                         })
                                      ->strict()},
                   })
                ->strict();
        return SchemaPtr(
            object({
                       {"schema", literal(execution_plan_schema_name)},
                       {"executionPlanId", string()->starts_with("xp_")},
                       {"createdAt", string()->datetime()},
                       {"planDigest", digest},
                       {"repository", name},
                       {"subject", run_subject_schema()},
                       {"definitionDigest", digest},
                       {"bundles", array(text, 1)},
                       {"requiredTestIds", array(text)},
                       {"selectedBy", record(array(text))},
                       {"reason", record(text)},
                       {"ordering", object({{"policy", literal(ordering_policy)}})->strict()},
                       {"tests", record(object({
                                                   {"name", text},
                                                   {"file", text},
                                                   {"selector", optional(text)},
                                                   {"role", roles},
                                               })
                                            ->strict())},
                       {"predictability", record(predictability)},
                       {"nodes", array(node)},
                   })
                ->strict());
    }();
    return instance;
}

zod::SchemaPtr node_outcome_schema() {
    static const zod::SchemaPtr instance = [] {
        using namespace zod;
        const auto text = string();
        const auto time = string()->datetime();
        const auto log = object({
                                    {"file", string()->min(1)},
                                    {"sha256", string()->regex(is_sha256)},
                                    {"size", number()->int_()->min(0)},
                                })
                             ->strict();
        return SchemaPtr(object({
                                    {"schema", literal(node_outcome_schema_name)},
                                    {"executionPlanId", text},
                                    {"planDigest", text},
                                    {"nodeId", text},
                                    {"nodeRunId", optional(nullable(text))},
                                    {"generation", number()->int_()->min(0)},
                                    {"termination", string()->min(1)},
                                    {"exitCode", optional(nullable(number()->int_()))},
                                    {"blockedBy", optional(array(text))},
                                    {"startedAt", time},
                                    {"finishedAt", time},
                                    {"treeHashAtStart", optional(text)},
                                    {"treeHashAtEnd", optional(text)},
                                    {"environment", optional(object({
                                                                        {"os", optional(text)},
                                                                        {"arch", optional(text)},
                                                                        {"profile", optional(text)},
                                                                    })
                                                                 ->passthrough())},
                                    {"stdout", optional(log)},
                                    {"stderr", optional(log)},
                                })
                             ->passthrough());
    }();
    return instance;
}

zod::SchemaPtr test_policy_schema() {
    static const zod::SchemaPtr instance = [] {
        using namespace zod;
        const auto name = string()->min(1);
        const auto count = number()->int_()->min(0);
        const auto positive = number()->int_()->positive();
        const auto resource = object({
                                         {"id", name},
                                         {"scope", enum_({"worktree", "host", "service"})},
                                         {"modes", array(enum_({"shared", "exclusive"}), 1)},
                                     })
                                  ->strict();
        const auto environment = object({
                                            {"profile", name},
                                            {"os", optional(string())},
                                            {"arch", optional(string())},
                                            {"cloud", default_(boolean(), false)},
                                        })
                                     ->strict();
        const auto fallback = object({
                                         {"cpu", default_(positive, 1)},
                                         {"ramMb", default_(count, 0)},
                                         {"gpu", default_(count, 0)},
                                         {"expectedMs", default_(positive, 60000)},
                                     })
                                  ->strict();
        const auto limit = object({
                                      {"cpu", optional(positive)},
                                      {"ramMb", optional(count)},
                                      {"gpu", optional(count)},
                                  })
                               ->strict();
        return SchemaPtr(
            object({
                       {"schema", literal(test_policy_schema_name)},
                       {"resources", default_(array(resource), Json::array())},
                       {"environments", default_(array(environment), Json::array())},
                       {"cost", default_(object({
                                                    {"default", default_(fallback, Json::object())},
                                                    {"max", default_(limit, Json::object())},
                                                })
                                             ->strict(),
                                         Json::object())},
                   })
                ->strict());
    }();
    return instance;
}

std::string js_string(const Json* value) {
    if (value == nullptr) return "undefined";
    if (value->is_string()) return value->get<std::string>();
    if (value->is_object()) return "[object Object]";
    if (!value->is_array()) return stringify(*value);
    // Array#toString: 要素を , でつなぐ。null は空
    std::string out;
    for (std::size_t index = 0; index < value->size(); ++index)
        out += (index == 0 ? "" : ",") +
               ((*value)[index].is_null() ? "" : js_string(&(*value)[index]));
    return out;
}

std::string canonical_json(const Json& value) {
    if (value.is_array()) {
        std::string out = "[";
        for (const Json& item : value) out += (out.size() > 1 ? "," : "") + canonical_json(item);
        return out + "]";
    }
    if (!value.is_object()) return stringify(value);
    std::vector<std::string> keys;
    for (auto it = value.begin(); it != value.end(); ++it) keys.push_back(it.key());
    std::sort(keys.begin(), keys.end(), lapilli::text::JsLess{});
    std::string out = "{";
    for (const std::string& key : keys)
        out += (out.size() > 1 ? "," : "") + stringify(Json(key)) + ":" +
               canonical_json(value.at(key));
    return out + "}";
}

std::string digest_of(const Json& value) { return sha256_hex(canonical_json(value)); }

} // namespace augur
