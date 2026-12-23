#include "ledger/evidence.hpp"

#include "ledger/fields.hpp"
#include "ledger/http.hpp"
#include "support/collate.hpp"
#include "support/files.hpp"
#include "support/ids.hpp"
#include "support/js_text.hpp"

#include "lapilli/ordered.hpp"
#include "lapilli/text.hpp"
#include "lapilli/url.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <vector>

namespace augur {

using zod::Json;

namespace {

struct Target {
    std::string test_id, scenario_id, kind, id;

    [[nodiscard]] std::string key() const { return test_id + "\n" + kind + "\n" + id; }
};

const zod::Schema& mapping_schema() {
    using namespace zod;
    static const SchemaPtr instance =
        object({
                   {"baseUrl", string()->regex(
                                   [](const std::string& text) {
                                       return lapilli::url::parse(text).has_value();
                                   },
                                   "Invalid url")},
                   {"projectId", string()->min(1)},
                   {"sourceProjectKey", string()->min(1)},
                   {"scenarios", record(object({{"scenarioId", string()->min(1)},
                                                {"useCaseId", nullable(string()->min(1))}})
                                            ->strict())},
               })
            ->strict();
    return *instance;
}

// ZodError#message。この schema で出る問題だけを、zod と同じ項目の並びに戻す
std::string zod_error_message(const std::vector<zod::Issue>& issues) {
    constexpr std::string_view unknown = "Unrecognized key(s) in object: '", between = "', '";
    Json out = Json::array();
    for (const zod::Issue& issue : issues) {
        const std::string& message = issue.message;
        const Json path(issue.path);
        if (message == "Invalid url") {
            out.push_back({{"validation", "url"},
                           {"code", "invalid_string"},
                           {"message", message},
                           {"path", path}});
        } else if (message.starts_with("String must contain")) {
            out.push_back({{"code", "too_small"},
                           {"minimum", 1},
                           {"type", "string"},
                           {"inclusive", true},
                           {"exact", false},
                           {"message", message},
                           {"path", path}});
        } else if (message.starts_with(unknown)) {
            const std::string names =
                message.substr(unknown.size(), message.size() - unknown.size() - 1);
            out.push_back({{"code", "unrecognized_keys"},
                           {"keys", lapilli::text::js_split(names, between)},
                           {"path", path},
                           {"message", message}});
        } else {
            //"Expected <型>, received <型>" か "Required"
            const bool container = path.empty() || path.back() == "scenarios" ||
                                   (path.size() == 2 && path.front() == "scenarios");
            const std::size_t comma = message.find(", received ");
            const std::string received =
                comma == std::string::npos ? "undefined" : message.substr(comma + 11);
            out.push_back({{"code", "invalid_type"},
                           {"expected", container ? "object" : "string"},
                           {"received", received},
                           {"path", path},
                           {"message", message}});
        }
    }
    return stringify(out, 2);
}

Expected<Json> load_mapping(const std::string& repo_path) {
    const std::string path = resolve_path(repo_path, ".augur/praeforma.json");
    if (!file_exists(path))
        return Unexpected(failed("Praeforma evidence is not configured: " + path));
    const std::string prefix = "invalid Praeforma evidence configuration: ";
    const auto raw = read_json(path);
    if (!raw) return Unexpected(failed(prefix + raw.error().message));
    auto mapping = parse_with(mapping_schema(), raw.value());
    if (!mapping) return Unexpected(failed(prefix + zod_error_message(mapping.error().issues)));
    return std::move(mapping).value();
}

const TestRecord* find_test(const TestRecords& records, const std::string& id) {
    const auto found = std::find_if(records.begin(), records.end(), [&](const TestRecord& record) {
        return record.at("id") == id;
    });
    return found == records.end() ? nullptr : &*found;
}

std::vector<Target> targets_for(const RunRecord& run, const TestRecords& records,
                                const Json& mapping,
                                std::set<std::string, lapilli::text::JsLess>& unresolved) {
    lapilli::OrderedMap<std::string, Target> targets;
    for (const Json& result : run.at("results")) {
        const std::string id = text_at(result, "testId");
        const TestRecord* test = find_test(records, id);
        const Json* refs = test == nullptr ? nullptr : member(*test, "uxRefs");
        if (refs == nullptr) continue;
        for (const Json& ref : *refs) {
            const Json* place = member(mapping.at("scenarios"), ref.get<std::string>().c_str());
            if (place == nullptr) {
                unresolved.insert(ref.get<std::string>());
                continue;
            }
            const std::string scenario = text_at(*place, "scenarioId");
            const Json& use_case = place->at("useCaseId");
            const Target target =
                use_case.is_null() ? Target{id, scenario, "scenario", scenario}
                                   : Target{id, scenario, "use_case", use_case.get<std::string>()};
            targets.set(target.key(), target);
        }
    }
    std::vector<Target> sorted;
    for (const auto& [key, target] : targets) sorted.push_back(target);
    std::stable_sort(sorted.begin(), sorted.end(), [](const Target& left, const Target& right) {
        return locale_compare(left.test_id + "\n" + left.id, right.test_id + "\n" + right.id) < 0;
    });
    return sorted;
}

// value.key。値が null か無いときの失敗は JS と同じ文にする (failed にそのまま残る)
Expected<Json> read_property(const std::optional<Json>& value, const char* key) {
    if (!value || value->is_null())
        return Unexpected(failed(std::string("Cannot read properties of ") +
                                 (value ? "null" : "undefined") + " (reading '" + key + "')"));
    const Json* found = member(*value, key);
    return found == nullptr ? Json(Json::value_t::discarded) : *found;
}
std::optional<Json> defined(const Json& value) {
    return value.is_discarded() ? std::nullopt : std::optional<Json>(value);
}

bool is_integer(const Json& value) {
    return value.is_number() && std::trunc(value.get<double>()) == value.get<double>();
}

// 届け先の Praeforma と、そこから読んだシナリオの版
class Praeforma {
public:
    explicit Praeforma(const Json& mapping) : mapping_(mapping) {}

    // シナリオの今の版。同じシナリオは 1 回だけ聞く
    Expected<Json> workspace(const std::string& scenario) {
        if (const auto known = workspaces_.find(scenario); known != workspaces_.end())
            return known->second;
        AUGUR_TRY(const HttpReply reply, call("GET", scenario, "workspace", std::nullopt));
        AUGUR_TRY(const Json answer, reply.json());
        AUGUR_TRY(const Json workspace, read_property(answer, "workspace"));
        if (workspace.is_discarded())
            return Unexpected(failed("Praeforma workspace response lacks workspace configuration"));
        AUGUR_TRY(const Json current, read_property(workspace, "scenario"));
        AUGUR_TRY(const Json revision, read_property(defined(current), "revision"));
        const Json* use_cases = member(workspace, "useCases");
        if (!is_integer(revision) || use_cases == nullptr || !use_cases->is_array())
            return Unexpected(failed("Praeforma workspace response is invalid"));
        workspaces_.emplace(scenario, workspace);
        return workspace;
    }

    // 登録された証拠の id
    Expected<std::string> post(const std::string& scenario, const Json& body) const {
        AUGUR_TRY(const HttpReply reply, call("POST", scenario, "evidence", body));
        AUGUR_TRY(const Json answer, reply.json());
        AUGUR_TRY(const Json evidence, read_property(answer, "evidence"));
        const Json* id = member(evidence, "id");
        if (id == nullptr || !id->is_string())
            return Unexpected(failed("Praeforma response lacks evidence id"));
        return id->get<std::string>();
    }

private:
    [[nodiscard]] Expected<HttpReply> call(const std::string& method, const std::string& scenario,
                                           const std::string& what,
                                           const std::optional<Json>& body) const {
        const std::string origin = text_at(mapping_, "baseUrl");
        const std::string base =
            origin.ends_with('/') ? origin.substr(0, origin.size() - 1) : origin;
        AUGUR_TRY(
            HttpReply reply,
            http_fetch(method,
                       base + "/api/projects/" +
                           lapilli::url::encode_uri_component(text_at(mapping_, "projectId")) +
                           "/ux-design/scenarios/" + lapilli::url::encode_uri_component(scenario) +
                           "/" + what,
                       body, {{"Origin", origin}}));
        if (!reply.ok())
            return Unexpected(failed("Praeforma " + method + " " + std::to_string(reply.status) +
                                     ": " + reply.body));
        return reply;
    }

    const Json& mapping_;
    std::map<std::string, Json> workspaces_;
};

Expected<Json> body_for(const RunRecord& run, const TestRecord* test, const Target& target,
                        const Json& mapping, const Json& workspace) {
    const Json& results = run.at("results");
    const Json& result = *std::find_if(results.begin(), results.end(), [&](const Json& item) {
        return item.at("testId") == target.test_id;
    });
    Json use_case_revision;
    if (target.kind == "use_case") {
        for (const Json& item : workspace.at("useCases")) {
            const Json* id = member(item, "id");
            if (id == nullptr || *id != target.id) continue;
            if (const Json* revision = member(item, "revision")) use_case_revision = *revision;
            break;
        }
        if (!is_integer(use_case_revision))
            return Unexpected(failed("use case is absent from scenario workspace: " + target.id));
    }
    const std::string repository = text_at(run, "repository"), head = text_at(run, "headSha"),
                      run_id = text_at(run, "runId");
    Json payload{{"runId", run_id},
                 {"testId", target.test_id},
                 {"name", test == nullptr ? target.test_id : text_at(*test, "name")},
                 {"bundle", run.at("bundle")},
                 {"durationMs", result.at("durationMs")}};
    if (result.contains("failureMessage")) payload["failureMessage"] = result.at("failureMessage");
    return Json{
        {"targetKind", target.kind},
        {"targetId", target.id},
        {"kind", "test"},
        {"sourceProjectKey", mapping.at("sourceProjectKey")},
        {"sourceRevision", head},
        {"sourceRef", repository + "@" + head + " run:" + run_id + " test:" + target.test_id},
        {"status", result.at("status")},
        {"expectedScenarioRevision", workspace.at("scenario").at("revision")},
        {"expectedUseCaseRevision", use_case_revision},
        {"payload", payload}};
}

} // namespace

Expected<Json> publish_evidence(const RunRecord& run, const TestRecords& records,
                                const std::string& repo_path, bool dry_run) {
    AUGUR_TRY(const Json mapping, load_mapping(repo_path));
    std::set<std::string, lapilli::text::JsLess> unresolved;
    const std::vector<Target> targets = targets_for(run, records, mapping, unresolved);
    Json evidence = run.value("evidence", Json::array());
    std::set<std::string> completed;
    for (const Json& item : evidence)
        completed.insert(Target{text_at(item, "testId"), "", text_at(item, "targetKind"),
                                text_at(item, "targetId")}
                             .key());
    Json failures = Json::array(), planned = Json::array();
    int registered = 0, skipped = 0;
    Praeforma praeforma(mapping);

    // 登録したときは、evidence か planned に 1 件足す
    const auto publish = [&](const Target& target) -> Expected<Done> {
        const Json place{
            {"testId", target.test_id}, {"targetKind", target.kind}, {"targetId", target.id}};
        AUGUR_TRY(const Json workspace, praeforma.workspace(target.scenario_id));
        AUGUR_TRY(const Json body,
                  body_for(run, find_test(records, target.test_id), target, mapping, workspace));
        Json entry = place;
        if (dry_run) {
            entry["body"] = body;
            planned.push_back(std::move(entry));
            return Done{};
        }
        AUGUR_TRY(entry["evidenceId"], praeforma.post(target.scenario_id, body));
        entry["at"] = to_iso(now());
        evidence.push_back(std::move(entry));
        return Done{};
    };
    for (const Target& target : targets) {
        if (completed.contains(target.key())) {
            ++skipped;
            continue;
        }
        if (const auto published = publish(target); published)
            ++registered;
        else
            failures.push_back({{"testId", target.test_id},
                                {"targetId", target.id},
                                {"message", published.error().message}});
    }
    return Json{
        {"attempted", targets.size()},
        {"registered", registered},
        {"skipped", skipped},
        {"failed", failures},
        {"unresolvedUxRefs", std::vector<std::string>(unresolved.begin(), unresolved.end())},
        {"evidence", evidence},
        {"planned", planned},
        {"dryRun", dry_run}};
}

} // namespace augur
