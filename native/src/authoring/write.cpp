// Domain: test-lifecycle
#include "authoring/write.hpp"

#include "authoring/guardrails.hpp"
#include "authoring/patterns.hpp"
#include "support/files.hpp"

#include "lapilli/text.hpp"

namespace augur::authoring {

namespace {

Expected<Done> retire_replacement(const std::string& repo_path, const std::string& id,
                                  const std::string& now) {
    return update_registry(repo_path, [&](TestRecords records) -> Expected<TestRecords> {
        for (TestRecord& record : records)
            if (record.at("id") == id) {
                record["status"] = "retired";
                record["retiredAt"] = now;
                record["retiredReason"] = "quota";
            }
        return records;
    });
}

} // namespace

std::string target_test_id(const Json& plan, const Json& target) {
    return test_id(text_of(plan, "repository"), text_of(target, "file"),
                   text_of(target.at("brief"), "title"));
}

Expected<TestRecord> register_target(const Registration& input) {
    const Json &plan = input.plan, &target = input.target;
    Json record{
        {"id", target_test_id(plan, target)},
        {"repository", plan.at("repository")},
        {"name", target.at("brief").at("title")},
        {"file", target.at("file")},
        {"runner", target.at("runner")},
        {"kind", target.at("kind")},
        {"domains", target.at("domains")},
        {"anchors", target.at("anchors")},
        {"origin",
         {{"type", plan.at("source").at("type")},
          {"ref", plan.at("source").at("ref")},
          {"planId", plan.at("planId")},
          {"authoredBy", input.authored_by}}},
        {"runtime", target.at("runtime")},
        {"always", false},
        {"status", "candidate"},
        {"createdAt", input.now},
        {"passStreak", 0},
        {"runs", 0},
    };
    if (!input.ux_refs.empty()) record["uxRefs"] = input.ux_refs;
    if (target.contains("elegantiaRefs") && !target.at("elegantiaRefs").empty())
        record["elegantiaRefs"] = target.at("elegantiaRefs");
    // 同じ予算の番人がもうあることを、次の計画が見分けるための印
    if (const std::string key = text_of(target, "key"); key.starts_with(latency_key_prefix))
        record["tags"] = {std::string(latency_tag_prefix) + key.substr(latency_key_prefix.size())};
    if (input.note) record["note"] = *input.note;
    AUGUR_TRY(TestRecord saved, upsert_test(input.repo_path, record));
    if (target.contains("replaces")) {
        AUGUR_TRY([[maybe_unused]] const Done retired,
                  retire_replacement(input.repo_path, text_of(target, "replaces"), input.now));
    }
    return saved;
}

Expected<TestRecord> write_authored_target(const Registration& input, const std::string& body) {
    AUGUR_TRY(
        const std::string path,
        because(resolve_repository_file(input.repo_path, text_of(input.target, "file"), false),
                "write-refused"));
    std::string text = "// @augur test:" + target_test_id(input.plan, input.target) +
                       " plan:" + text_of(input.plan, "planId") + "\n" +
                       lapilli::text::js_trim(body) + "\n";
    if (file_exists(path)) {
        AUGUR_TRY(std::string current, read_text(path));
        if (!current.empty() && !current.ends_with('\n')) current += '\n';
        text = current + "\n" + text;
    } else {
        AUGUR_TRY([[maybe_unused]] const Done made, make_directories(resolve_path(path, "..")));
    }
    AUGUR_TRY([[maybe_unused]] const Done written,
              because(write_text(path, text), "write-failed", true));
    return because(register_target(input), "write-failed", true);
}

Expected<Done> promote_candidates(const std::string& repo_path, const std::set<std::string>& ids) {
    return update_registry(repo_path, [&](TestRecords records) -> Expected<TestRecords> {
        for (TestRecord& record : records)
            if (record.at("status") == "candidate" && ids.contains(text_of(record, "id")))
                record["status"] = "active";
        return records;
    });
}

} // namespace augur::authoring
