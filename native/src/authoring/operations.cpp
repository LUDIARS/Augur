// Domain: test-lifecycle
#include "authoring/operations.hpp"

#include "authoring/patterns.hpp"
#include "authoring/write.hpp"
#include "model/records.hpp"
#include "support/files.hpp"

#include "lapilli/text.hpp"

namespace augur::authoring {

namespace {

const zod::Schema& register_schema() {
    using namespace zod;
    static const SchemaPtr instance = [] {
        const auto texts = default_(array(string()), Json::array());
        return SchemaPtr(object({
                                    {"file", string()},
                                    {"name", string()->min(1)},
                                    {"runner", enum_(runner_ids())},
                                    {"selector", optional(string())},
                                    {"command", optional(array(string(), 1))},
                                    {"kind", default_(enum_(test_kinds()), "assurance")},
                                    {"program", array(string(), 1)},
                                    {"business", texts},
                                    {"anchors", texts},
                                    {"uxRefs", default_(array(string()->min(1)), Json::array())},
                                    {"runtime", default_(boolean(), false)},
                                    {"always", default_(boolean(), false)},
                                })
                             ->strict());
    }();
    return *instance;
}

// /@augur ux:\s*([^\r\n]+)/g の中身を , で分けたもの
std::vector<std::string> ux_refs_in(const std::string& source) {
    constexpr std::string_view mark = "@augur ux:";
    std::vector<std::string> refs;
    for (std::size_t at = 0; (at = source.find(mark, at)) != std::string::npos;) {
        const std::size_t start = skip_space(source, at + mark.size());
        const std::size_t end = std::min(source.find_first_of("\r\n", start), source.size());
        for (const std::string& ref : lapilli::text::split(source.substr(start, end - start), ','))
            if (std::string trimmed = lapilli::text::js_trim(ref); !trimmed.empty())
                refs.push_back(std::move(trimmed));
        at = end;
    }
    return sorted_unique(refs);
}

} // namespace

Operations Operations::system(const AugurConfig& config, const std::atomic<bool>* stop) {
    ClaudeOptions claude;
    claude.stop = stop;
    return {config,
            {config.data_dir},
            PlanDependencies::system(config.home, stop),
            {[&config](const RunInput& input, const Step& step) -> Expected<RunRecord> {
                 AUGUR_TRY(RunStore store, RunStore::open(config));
                 return execute_run(input, config, store, step);
             },
             claude}};
}

Expected<Json> Operations::plan(const std::string& repo_path, const std::optional<Json>& source,
                                const Step& root) const {
    AUGUR_TRY(const RunStore runs, RunStore::open(config));
    return create_test_plan(repo_path, source, plans, runs, planning, root);
}

Expected<Json> Operations::stored_plan(const std::string& plan_id) const {
    AUGUR_TRY([[maybe_unused]] const Json checked, parse_with(*plan_id_schema(), Json(plan_id)));
    AUGUR_TRY(auto stored, plans.get(plan_id));
    if (!stored)
        return Unexpected(because(failed("test plan not found: " + plan_id, 1), "plan-not-found"));
    return std::move(*stored);
}

Expected<Json> Operations::get_plan(const std::string& plan_id) const {
    AUGUR_TRY(const Json stored, stored_plan(plan_id));
    return stored.at("plan");
}

Expected<Json> Operations::register_test(const std::string& repo_path, const Json& raw) const {
    AUGUR_TRY(const Json input, parse_with(register_schema(), raw));
    const std::string repo = resolve_path(repo_path), file = text_of(input, "file"),
                      name = text_of(input, "name");
    AUGUR_TRY([[maybe_unused]] const std::string path, resolve_repository_file(repo, file));
    AUGUR_TRY(const TestsConfig tests, load_tests_config(repo));
    Json record{
        {"id", test_id(tests.repository, file, name)},
        {"repository", tests.repository},
        {"name", name},
        {"file", file},
        {"runner", input.at("runner")},
        {"kind", input.at("kind")},
        {"domains", {{"business", input.at("business")}, {"program", input.at("program")}}},
        {"anchors", input.at("anchors")},
        {"origin", {{"type", "manual"}, {"ref", ""}, {"authoredBy", "human"}}},
        {"runtime", input.at("runtime")},
        {"always", input.at("always")},
        {"status", "active"},
        {"createdAt", to_iso(clock())},
        {"passStreak", 0},
        {"runs", 0},
    };
    for (const char* key : {"selector", "command"})
        if (input.contains(key)) record[key] = input.at(key);
    if (!input.at("uxRefs").empty()) record["uxRefs"] = input.at("uxRefs");
    return upsert_test(repo, record);
}

Expected<Json> Operations::register_from_plan(const std::string& repo_path,
                                              const std::string& plan_id) const {
    const std::string repo = resolve_path(repo_path);
    AUGUR_TRY(const Json stored, stored_plan(plan_id));
    const Json& plan = stored.at("plan");
    AUGUR_TRY(const TestsConfig tests, load_tests_config(repo));
    if (tests.repository != text_of(plan, "repository"))
        return Unexpected(failed(
            "test plan belongs to " + text_of(plan, "repository") + ", not " + tests.repository,
            1));
    Json registered = Json::array(), unmatched = Json::array();
    const std::string at = to_iso(clock());
    for (const Json& target : plan.at("targets")) {
        const std::string file = text_of(target, "file"),
                          title = text_of(target.at("brief"), "title");
        const auto skip = [&](const char* reason) {
            unmatched.push_back(
                {{"key", target.at("key")}, {"file", file}, {"title", title}, {"reason", reason}});
        };
        const auto path = resolve_repository_file(repo, file);
        if (!path) {
            skip("planned file does not exist");
            continue;
        }
        AUGUR_TRY(const std::string source, read_text(*path));
        if (source.find("@augur test:" + target_test_id(plan, target)) == std::string::npos &&
            source.find(title) == std::string::npos) {
            skip("no matching @augur header or title");
            continue;
        }
        AUGUR_TRY(Json test, register_target({repo, plan, target, "session", at, std::nullopt,
                                              ux_refs_in(source)}));
        registered.push_back(std::move(test));
    }
    return Json{{"registered", registered}, {"unmatched", unmatched}};
}

Expected<Json> Operations::author(const AuthorInput& input, const Step& root) const {
    Step load = root.begin({.name = "load"});
    AUGUR_TRY(const Json stored, load.guard(stored_plan(input.plan_id)));
    return author_tests(input, stored, config.authoring_model, clock, authoring, root, load);
}

} // namespace augur::authoring
