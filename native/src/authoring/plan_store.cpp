// Domain: test-lifecycle
#include "authoring/plan_store.hpp"

#include "authoring/patterns.hpp"
#include "model/records.hpp"
#include "support/files.hpp"
#include "support/js_text.hpp"

#include <algorithm>

namespace augur::authoring {

using zod::Json;

namespace {

bool is_plan_id(const std::string& id, bool any_case) {
    if (id.size() != 31 || !id.starts_with("plan_")) return false;
    return std::all_of(id.begin() + 5, id.end(), [any_case](char c) {
        if (any_case && c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        return (c >= '0' && c <= '9') ||
               (c >= 'A' && c <= 'Z' && c != 'I' && c != 'L' && c != 'O' && c != 'U');
    });
}

const zod::Schema& stored_schema() {
    using namespace zod;
    static const SchemaPtr instance = object({
                                                 {"kind", literal("test-plan")},
                                                 {"planId", string()->starts_with("plan_")},
                                                 {"createdAt", string()->datetime()},
                                                 {"repoPath", string()->min(1)},
                                                 {"plan", test_plan_schema()},
                                             })
                                          ->strict();
    return *instance;
}

std::string text_or(const Json& object, const char* key, std::string fallback) {
    if (!object.is_object()) return fallback;
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::move(fallback);
}

Json unwrap_legacy(const Json& raw) {
    const auto record = [&raw](const char* key) {
        return raw.is_object() && raw.contains(key) && raw.at(key).is_object();
    };
    if (text_or(raw, "kind", "") == "test-plan" && record("plan")) return raw;
    const Json& plan = record("response") ? raw.at("response") : raw;
    if (!plan.is_object() || !plan.contains("planId") || !plan.at("planId").is_string()) return raw;
    return {{"kind", "test-plan"},
            {"planId", plan.at("planId")},
            {"createdAt", text_or(raw, "createdAt", to_iso(Millis(0)))},
            {"repoPath", text_or(raw, "repoPath", ".")},
            {"plan", plan}};
}

zod::SchemaPtr target_schema() {
    using namespace zod;
    const auto text = string();
    const auto name = string()->min(1);
    const auto file = repository_file_schema();
    const auto brief =
        object({
                   {"title", name},
                   {"purpose", name},
                   {"subject", object({{"symbol", name},
                                       {"file", file},
                                       {"line", number()->int_()->min(0)},
                                       {"signature", optional(name)}})
                                   ->strict()},
                   {"risks", array(enum_({"boundary", "memory_safety", "authorization",
                                          "state_transition", "concurrency", "contract"}))},
                   {"exemplars",
                    array(object({{"file", file}, {"name", name}})->strict(), std::nullopt, 2)},
                   {"mustAssert", array(name, 1)},
                   {"mustNot", array(name, 1)},
                   {"incident",
                    optional(object({{"log", text}, {"failure", text}, {"expectedAfterFix", text}})
                                 ->strict())},
               })
            ->strict();
    return object({
                      {"key", name},
                      {"kind", enum_(test_kinds())},
                      {"priority", enum_({"critical", "high", "medium", "low"})},
                      {"domains",
                       object({{"business", array(text)}, {"program", array(text, 1)}})->strict()},
                      {"anchors", array(text, 1)},
                      {"impacted", array(text)},
                      {"file", file},
                      {"runner", enum_(runner_ids())},
                      {"runtime", boolean()},
                      {"brief", brief},
                      {"replaces", optional(text)},
                      {"budget", optional(object({{"metric", name},
                                                  {"threshold", number()},
                                                  {"unit", name},
                                                  {"percentile", optional(number())},
                                                  {"scope", optional(text)}})
                                              ->strict())},
                      {"elegantiaRefs", optional(array(name))},
                  })
        ->strict();
}

} // namespace

zod::SchemaPtr plan_id_schema() {
    static const zod::SchemaPtr instance = zod::string()->regex(
        [](const std::string& id) { return is_plan_id(id, false); }, "must be a plan_ ULID");
    return instance;
}

zod::SchemaPtr test_plan_schema() {
    static const zod::SchemaPtr instance = [] {
        using namespace zod;
        const auto text = string();
        const auto count = number()->int_()->min(0);
        const auto target = target_schema();
        return SchemaPtr(
            object({
                       {"planId", string()->starts_with("plan_")},
                       {"repository", string()->min(1)},
                       {"headSha", text},
                       {"source", object({{"type", enum_({"pr", "incident", "experience"})},
                                          {"ref", text},
                                          {"analysis", optional(text)}})
                                      ->strict()},
                       {"status", enum_({"ready", "blocked_by_domain", "empty"})},
                       {"blockers", array(text)},
                       {"targets", array(target)},
                       {"dropped",
                        array(object({{"target", target},
                                      {"reason", enum_({"quota", "covered", "retired_equivalent",
                                                        "author_failed"})}})
                                  ->strict())},
                       {"quota", record(object({{"max", number()->int_()->positive()},
                                                {"active", count},
                                                {"planned", count}})
                                            ->strict())},
                       {"guardrailSources",
                        optional(
                            object({
                                       {"webApi", boolean()},
                                       {"reasons", array(text)},
                                       {"diagnostics", array(text)},
                                       {"elegantia",
                                        object({{"status", enum_({"ok", "unresolved", "unreachable",
                                                                  "invalid", "not_queried"})},
                                                {"detail", optional(text)},
                                                {"baseUrl", optional(text)},
                                                {"refs", array(text)}})
                                            ->strict()},
                                   })
                                ->strict())},
                   })
                ->strict());
    }();
    return instance;
}

Expected<Json> PlanStore::save(Json plan, const std::string& repo_path) const {
    const Millis at = clock();
    plan["planId"] = new_id(at);
    AUGUR_TRY(const Json stamped, parse_with(*test_plan_schema(), plan));
    const std::string id = stamped.at("planId").get<std::string>();
    AUGUR_TRY(const Json record, parse_with(stored_schema(), {{"kind", "test-plan"},
                                                              {"planId", id},
                                                              {"createdAt", to_iso(at)},
                                                              {"repoPath", resolve_path(repo_path)},
                                                              {"plan", stamped}}));
    const std::string directory = resolve_path(data_dir, "test-plans");
    AUGUR_TRY([[maybe_unused]] const Done made, make_directories(directory));
    if (!is_plan_id(id, true)) return Unexpected(failed("invalid test plan id: " + id));
    AUGUR_TRY([[maybe_unused]] const Done written,
              write_text(resolve_path(directory, id + ".json"), stringify(record, 2) + "\n"));
    return stamped;
}

Expected<std::optional<Json>> PlanStore::get(const std::string& id) const {
    if (!is_plan_id(id, true)) return std::optional<Json>();
    for (const char* folder : {"test-plans/", "plans/"}) {
        const std::string path = resolve_path(data_dir, folder + id + ".json");
        if (!file_exists(path)) continue;
        AUGUR_TRY(const Json raw, read_json(path));
        AUGUR_TRY(Json record, parse_with(stored_schema(), unwrap_legacy(raw)));
        return std::optional<Json>(std::move(record));
    }
    return std::optional<Json>();
}

} // namespace augur::authoring
