#include "model/records.hpp"

#include "lapilli/text.hpp"

#include <algorithm>

namespace augur {

using zod::Json;

const std::vector<std::string>& runner_ids() {
    static const std::vector<std::string> values{"vitest", "cargo", "gtest", "unity", "command"};
    return values;
}
const std::vector<std::string>& test_kinds() {
    static const std::vector<std::string> values{"regression", "assurance", "guardrail"};
    return values;
}
const std::vector<std::string>& test_statuses() {
    static const std::vector<std::string> values{"candidate", "active", "probation", "retired"};
    return values;
}

zod::SchemaPtr repository_file_schema() {
    static const zod::SchemaPtr instance =
        zod::super_refine(zod::string()->min(1), [](const Json& value, zod::Context& ctx) {
            const std::string file = value.get<std::string>();
            const auto letter = [](char c) {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
            };
            const auto separator = [](char c) { return c == '/' || c == '\\'; };
            if ((!file.empty() && separator(file[0])) ||
                (file.size() > 2 && letter(file[0]) && file[1] == ':' && separator(file[2])))
                ctx.add("must be repo-relative");
            if (file.find('\\') != std::string::npos) ctx.add("must use POSIX separators");
            const auto parts = lapilli::text::split(file, '/');
            if (std::find(parts.begin(), parts.end(), "..") != parts.end())
                ctx.add("must not contain ..");
        });
    return instance;
}

zod::SchemaPtr test_record_schema() {
    static const zod::SchemaPtr instance = [] {
        using namespace zod;
        const auto text = string();
        const auto name = string()->min(1);
        const auto time = string()->datetime();
        const auto count = number()->int_()->min(0);
        const auto id = string()->regex([](const std::string& s) {
            return s.size() > 2 && s.starts_with("t-") &&
                   std::all_of(s.begin() + 2, s.end(), [](char c) {
                       return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                              (c >= '0' && c <= '9') || c == '-';
                   });
        });
        const auto record =
            object(
                {
                    {"id", id},
                    {"repository", name},
                    {"name", name},
                    {"file", repository_file_schema()},
                    {"selector", optional(name)},
                    {"runner", enum_(runner_ids())},
                    {"command", optional(array(text, 1))},
                    {"kind", enum_(test_kinds())},
                    {"domains",
                     object({{"business", array(text)}, {"program", array(text, 1)}})->strict()},
                    {"anchors", array(text)},
                    {"uxRefs", optional(array(name))},
                    {"elegantiaRefs", optional(array(name))},
                    {"origin",
                     object({
                                {"type", enum_({"pr", "incident", "experience", "manual"})},
                                {"ref", text},
                                {"planId", optional(text)},
                                {"authoredBy", optional(enum_({"session", "claude-cli", "human"}))},
                            })
                         ->strict()},
                    {"runtime", boolean()},
                    {"always", boolean()},
                    {"status", enum_(test_statuses())},
                    {"createdAt", time},
                    {"lastRunAt", optional(time)},
                    {"lastFailedAt", optional(time)},
                    {"passStreak", count},
                    {"runs", count},
                    {"retiredAt", optional(time)},
                    {"retiredReason", optional(text)},
                    {"tags", optional(array(text))},
                    {"note", optional(text)},
                })
                ->strict();
        return super_refine(record, [](const Json& value, Context& ctx) {
            if (value.at("runner") != "command" || value.contains("command")) return;
            ctx.push("command");
            ctx.add_located("is required when runner is command");
            ctx.pop();
        });
    }();
    return instance;
}

zod::SchemaPtr run_record_schema() {
    static const zod::SchemaPtr instance = [] {
        using namespace zod;
        const auto text = string();
        const auto name = string()->min(1);
        const auto time = string()->datetime();
        const auto duration = number()->min(0);
        const auto count = number()->int_()->min(0);
        return SchemaPtr(
            object(
                {
                    {"runId", string()->starts_with("r-")},
                    {"repository", text},
                    {"repoPath", text},
                    {"headSha", text},
                    {"branch", nullable(text)},
                    {"bundle", object({
                                          {"kind", enum_({"pr", "domain", "all", "ids"})},
                                          {"selector", nullable(text)},
                                          {"testIds", array(text)},
                                          {"reason", record(text)},
                                      })
                                   ->strict()},
                    {"bus", text},
                    {"startedAt", time},
                    {"finishedAt", time},
                    {"durationMs", duration},
                    {"results",
                     array(object({
                                      {"testId", text},
                                      {"status", enum_({"passed", "failed", "skipped", "error"})},
                                      {"durationMs", duration},
                                      {"failureMessage", optional(string()->max(2000))},
                                      {"outputTail", optional(string()->max(4000))},
                                  })
                               ->strict())},
                    {"summary", object({{"total", count},
                                        {"passed", count},
                                        {"failed", count},
                                        {"skipped", count},
                                        {"error", count}})
                                    ->strict()},
                    {"status", enum_({"passed", "failed", "error"})},
                    {"verdict", optional(object({
                                                    {"decision", enum_({"accept", "reject"})},
                                                    {"by", name},
                                                    {"at", time},
                                                    {"note", optional(text)},
                                                })
                                             ->strict())},
                    {"flag", optional(object({
                                                 {"target", literal("revisor")},
                                                 {"pullRequestId", name},
                                                 {"at", time},
                                                 {"outcome", enum_({"ok", "not_supported",
                                                                    "rejected", "error"})},
                                                 {"detail", optional(text)},
                                             })
                                          ->strict())},
                    {"evidence",
                     optional(array(object({
                                               {"testId", text},
                                               {"targetKind", enum_({"scenario", "use_case"})},
                                               {"targetId", text},
                                               {"evidenceId", text},
                                               {"at", time},
                                           })
                                        ->strict()))},
                    {"unresolvedUxRefs", optional(array(name))},
                })
                ->strict());
    }();
    return instance;
}

} // namespace augur
