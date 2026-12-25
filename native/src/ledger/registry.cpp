// Domain: test-lifecycle
#include "ledger/registry.hpp"

#include "config/tests_config.hpp"
#include "ledger/fields.hpp"
#include "model/records.hpp"
#include "support/collate.hpp"
#include "support/files.hpp"
#include "support/ids.hpp"
#include "support/js_parse.hpp"
#include "support/js_text.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <functional>
#include <map>
#include <set>

namespace augur {

namespace fs = std::filesystem;
using zod::Json;

namespace {

void sort_by_id(TestRecords& records) {
    std::stable_sort(records.begin(), records.end(), [](const Json& left, const Json& right) {
        return locale_compare(left.at("id").get_ref<const std::string&>(),
                              right.at("id").get_ref<const std::string&>()) < 0;
    });
}

std::string dotted(const std::vector<Json>& path) {
    std::string out;
    for (const Json& part : path)
        out += (out.empty() ? "" : ".") +
               (part.is_string() ? part.get<std::string>() : lapilli::json::stringify(part));
    return out;
}

bool inside(const fs::path& root, const fs::path& target) {
    const fs::path relation = target.lexically_relative(root);
    return !relation.empty() && *relation.begin() != "..";
}

// String#trim で空になる行は読み飛ばす
std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> lines = lapilli::text::split(text, '\n');
    for (std::string& line : lines)
        if (!line.empty() && line.back() == '\r') line.pop_back();
    return lines;
}

std::vector<std::string> validate(const std::string& repo_path, const TestRecords& records) {
    std::vector<std::string> errors;
    std::map<std::string, std::string> names;
    std::set<std::string> ids;
    for (const Json& record : records) {
        const std::string id = record.at("id").get<std::string>(),
                          file = record.at("file").get<std::string>(),
                          name = record.at("name").get<std::string>();
        for (const std::string& error : validate_repository_file(repo_path, file))
            errors.push_back(id + ": " + error);
        if (id != test_id(record.at("repository").get<std::string>(), file, name))
            errors.push_back(id + ": id does not match repository, file, and name");
        if (!ids.insert(id).second) errors.push_back(id + ": duplicate id");
        const auto [prior, first] = names.emplace(file + "\n" + name, id);
        if (!first) errors.push_back(id + ": duplicates (file, name) from " + prior->second);
    }
    std::sort(errors.begin(), errors.end(), lapilli::text::JsLess{});
    return errors;
}

std::string role_of(const Json& record) {
    const Json* role = member(record, "role");
    return role == nullptr ? "test" : role->get<std::string>();
}

std::vector<std::string> requires_of(const Json* record) {
    const Json* list = record == nullptr ? nullptr : member(*record, "requires");
    return list == nullptr ? std::vector<std::string>{} : list->get<std::vector<std::string>>();
}

// 実行宣言のつじつま。tests exec-plan は同じ誤りを契約の符号つきで返す
std::vector<std::string> execution_declaration_errors(const std::string& repo_path,
                                                      const TestRecords& records) {
    std::vector<std::string> errors;
    std::map<std::string, const Json*> by_id;
    std::vector<const Json*> declaring;
    for (const Json& record : records) {
        by_id[text_at(record, "id")] = &record;
        const auto& fields = execution_declaration_fields();
        if (std::any_of(fields.begin(), fields.end(),
                        [&](const std::string& field) { return record.contains(field); }))
            declaring.push_back(&record);
    }
    const auto find = [&](const std::string& id) -> const Json* {
        const auto found = by_id.find(id);
        return found == by_id.end() ? nullptr : found->second;
    };
    if (!declaring.empty()) {
        const auto config = load_tests_config(repo_path);
        if (!config)
            errors.push_back(issue_list(config.error()));
        else if (config->version < 2)
            for (const Json* record : declaring)
                errors.push_back(text_at(*record, "id") +
                                 ": execution declarations need "
                                 "\"version\": 2 in "
                                 ".augur/tests.config.json");
    }
    for (const Json* record : declaring) {
        const std::string &id = text_at(*record, "id"), role = role_of(*record);
        const std::vector<std::string> needs = requires_of(record);
        for (const std::string& required : needs) {
            const Json* target = find(required);
            if (target == nullptr || target->at("status") == "retired")
                errors.push_back(id + ": requires " + required +
                                 ", which is not registered or is retired");
            else if (role_of(*target) == "cleanup")
                errors.push_back(id + ": requires " + required + ", which is a cleanup");
        }
        const Json* cleanup_of = member(*record, "cleanupOf");
        if (role == "cleanup") {
            const Json* setup =
                cleanup_of == nullptr ? nullptr : find(cleanup_of->get<std::string>());
            if (setup == nullptr || role_of(*setup) != "setup")
                errors.push_back(id + ": cleanupOf must name a setup");
            if (!needs.empty()) errors.push_back(id + ": a cleanup must not declare requires");
        } else if (cleanup_of != nullptr) {
            errors.push_back(id + ": cleanupOf is only for role cleanup");
        }
    }
    std::set<std::string> visiting, done;
    const std::function<void(const std::string&, const std::vector<std::string>&)> walk =
        [&](const std::string& id, const std::vector<std::string>& trail) {
            if (done.contains(id)) return;
            if (visiting.contains(id)) {
                std::string cycle;
                for (auto at = std::find(trail.begin(), trail.end(), id); at != trail.end(); ++at)
                    cycle += *at + " -> ";
                errors.push_back(id + ": requires form a cycle: " + cycle + id);
                return;
            }
            visiting.insert(id);
            std::vector<std::string> next = trail;
            next.push_back(id);
            for (const std::string& required : requires_of(find(id)))
                if (find(required) != nullptr) walk(required, next);
            visiting.erase(id);
            done.insert(id);
        };
    for (const Json* record : declaring) walk(text_at(*record, "id"), {});
    return errors;
}

Expected<Done> write_registry(const std::string& repo_path, const TestRecords& records) {
    TestRecords parsed;
    for (const Json& record : records) {
        AUGUR_TRY(Json value, parse_with(*test_record_schema(), record));
        parsed.push_back(std::move(value));
    }
    sort_by_id(parsed);
    std::string body;
    for (const Json& record : parsed) body += stringify(record) + "\n";
    return replace_text(registry_path(repo_path), body);
}

} // namespace

std::string registry_path(const std::string& repo_path) {
    return resolve_path(resolve_path(repo_path), ".augur/tests.jsonl");
}

std::string test_id(const std::string& repository, const std::string& file,
                    const std::string& name) {
    return "t-" + sha1_hex(to_well_formed(repository + "\n" + file + "\n" + name)).substr(0, 12);
}

RegistryExpected<TestRecords> read_registry(const std::string& repo_path) {
    const std::string path = registry_path(repo_path);
    if (!file_exists(path)) return TestRecords{};
    const auto text = read_text(path);
    if (!text)
        return BasicUnexpected(
            RegistryProblem{text.error().message, {text.error().message}, false});
    TestRecords records;
    std::vector<std::string> errors;
    const std::vector<std::string> lines = lines_of(text.value());
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (lapilli::text::js_trim(lines[index]).empty()) continue;
        const std::string line = "line " + std::to_string(index + 1) + ":";
        std::string why;
        const auto value = js_parse(lines[index], &why, LoneSurrogates::keep);
        if (!value) {
            errors.push_back(line + " invalid JSON: " + why);
            continue;
        }
        zod::Result result = zod::safe_parse(*test_record_schema(), &*value);
        for (const zod::Issue& issue : result.issues)
            errors.push_back(line + (issue.path.empty() ? "" : " " + dotted(issue.path)) + " " +
                             issue.message);
        if (result.success()) records.push_back(std::move(*result.data));
    }
    if (!errors.empty())
        return BasicUnexpected(RegistryProblem{"test registry is invalid", std::move(errors)});
    sort_by_id(records);
    return records;
}

Expected<TestRecords> load_registry(const std::string& repo_path) {
    auto records = read_registry(repo_path);
    if (!records) return Unexpected(failed(records.error().message));
    return std::move(records).value();
}

Expected<TestRecords> load_validated_registry(const std::string& repo_path) {
    auto records = read_validated_registry(repo_path);
    if (!records) return Unexpected(failed(records.error().message));
    return std::move(records).value();
}

RegistryExpected<TestRecords> read_validated_registry(const std::string& repo_path) {
    AUGUR_TRY(TestRecords records, read_registry(repo_path));
    std::vector<std::string> errors = validate(repo_path, records);
    if (!errors.empty())
        return BasicUnexpected(RegistryProblem{"test registry is invalid", std::move(errors)});
    return records;
}

std::vector<std::string> lint_registry(const std::string& repo_path) {
    const auto records = read_registry(repo_path);
    if (!records) return records.error().errors;
    std::vector<std::string> errors = validate(repo_path, records.value());
    for (std::string& error : execution_declaration_errors(repo_path, records.value()))
        errors.push_back(std::move(error));
    std::sort(errors.begin(), errors.end(), lapilli::text::JsLess{});
    return errors;
}

Expected<Done> update_registry(const std::string& repo_path,
                               const std::function<Expected<TestRecords>(TestRecords)>& update) {
    const std::string path = registry_path(repo_path);
    AUGUR_TRY([[maybe_unused]] const Done made, make_directories(resolve_path(path, "..")));
    AUGUR_TRY(
        [[maybe_unused]] const ExclusiveLock lock,
        ExclusiveLock::acquire(path + ".lock", std::chrono::seconds(2),
                               because(failed("test registry is busy"), "registry-changed", true)));
    AUGUR_TRY(TestRecords current, load_registry(repo_path));
    AUGUR_TRY(const TestRecords records, update(std::move(current)));
    return write_registry(repo_path, records);
}

Expected<TestRecord> upsert_test(const std::string& repo_path, const TestRecord& input) {
    constexpr std::array history{"createdAt", "lastRunAt", "lastFailedAt", "passStreak",
                                 "runs",      "status",    "retiredAt",    "retiredReason"};
    TestRecord saved;
    const auto updated =
        update_registry(repo_path, [&](TestRecords records) -> Expected<TestRecords> {
            const auto existing =
                std::find_if(records.begin(), records.end(),
                             [&](const Json& record) { return record.at("id") == input.at("id"); });
            Json merged = input;
            if (existing != records.end())
                for (const char* field : history)
                    if (existing->contains(field)) merged[field] = existing->at(field);
            AUGUR_TRY(saved, parse_with(*test_record_schema(), merged));
            if (existing != records.end())
                *existing = saved;
            else
                records.push_back(saved);
            return records;
        });
    if (!updated) return Unexpected(updated.error());
    return saved;
}

std::vector<std::string> validate_repository_file(const std::string& repo_path,
                                                  const std::string& file, bool require_existing) {
    std::vector<std::string> errors;
    const zod::Json value(file);
    // 台帳の schema と同じ 3 つの決まり。文は "must …" が "file must …" になるだけ
    // (空の文字列はここでは見ない)
    for (const zod::Issue& issue : zod::safe_parse(*repository_file_schema(), &value).issues)
        if (issue.message.starts_with("must ")) errors.push_back("file " + issue.message);
    if (!errors.empty()) return errors;

    std::error_code error;
    const fs::path root = fs::canonical(to_path(resolve_path(repo_path)), error);
    if (error) return {"file cannot be inspected: " + error.message()};
    const fs::path target = to_path(resolve_path(from_path(root), file));
    if (!inside(root, target)) errors.emplace_back("file escapes repository");
    if (!fs::exists(target, error)) {
        if (require_existing) {
            errors.emplace_back("file does not exist");
            return errors;
        }
        fs::path ancestor = target.parent_path();
        while (!fs::exists(ancestor, error) && ancestor != ancestor.parent_path())
            ancestor = ancestor.parent_path();
        const fs::path real = fs::canonical(ancestor, error);
        if (error)
            errors.push_back("file parent cannot be inspected: " + error.message());
        else if (!inside(root, real))
            errors.emplace_back("file resolves outside repository through a symlink");
        return errors;
    }
    const fs::path real = fs::canonical(target, error);
    if (error) return {"file cannot be inspected: " + error.message()};
    if (!inside(root, real))
        errors.emplace_back("file resolves outside repository through a symlink");
    if (!fs::is_regular_file(fs::symlink_status(target, error)))
        errors.emplace_back("file is not a regular file");
    return errors;
}

Expected<std::string> resolve_repository_file(const std::string& repo_path, const std::string& file,
                                              bool require_existing) {
    if (!validate_repository_file(repo_path, file, require_existing).empty())
        return Unexpected(failed("unsafe repository path"));
    return resolve_path(repo_path, file);
}

} // namespace augur
