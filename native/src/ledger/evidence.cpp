// Domain: test-lifecycle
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
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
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
                   {"baseUrl", string()->url()},
                   {"projectId", string()->min(1)},
                   {"sourceProjectKey", string()->min(1)},
                   {"scenarios", record(object({{"scenarioId", string()->min(1)},
                                                {"useCaseId", nullable(string()->min(1))}})
                                            ->strict())},
               })
            ->strict();
    return *instance;
}

Expected<Json> load_mapping(const std::string& repo_path) {
    const std::string path = resolve_path(repo_path, ".augur/praeforma.json");
    if (!file_exists(path))
        return Unexpected(
            because(failed("Praeforma evidence is not configured: " + path), "mapping-missing"));
    const std::string prefix = "invalid Praeforma evidence configuration: ";
    const auto raw = read_json(path);
    if (!raw) return Unexpected(because(failed(prefix + raw.error().message), "mapping-invalid"));
    auto mapping = parse_with(mapping_schema(), raw.value());
    if (!mapping)
        return Unexpected(because(failed(prefix + zod::error_message(mapping.error().issues)),
                                  "mapping-invalid"));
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
        AUGUR_TRY(Json workspace, read_workspace(scenario));
        workspaces_.emplace(scenario, workspace);
        return workspace;
    }

    // 覚えずに聞く。同時に呼んでよい
    [[nodiscard]] Expected<Json> read_workspace(const std::string& scenario,
                                                const HttpLimits& limits = HttpLimits()) const {
        return because(ask_workspace(scenario, limits), "praeforma-bad-output");
    }

    // 登録された証拠の id。同時に呼んでよい
    [[nodiscard]] Expected<std::string> post(const std::string& scenario, const Json& body,
                                             const HttpLimits& limits = HttpLimits()) const {
        return because(send_evidence(scenario, body, limits), "praeforma-bad-output");
    }

private:
    [[nodiscard]] Expected<Json> ask_workspace(const std::string& scenario,
                                               const HttpLimits& limits) const {
        AUGUR_TRY(const HttpReply reply, call("GET", scenario, "workspace", std::nullopt, limits));
        AUGUR_TRY(const Json answer, reply.json());
        AUGUR_TRY(const Json workspace, read_property(answer, "workspace"));
        if (workspace.is_discarded())
            return Unexpected(failed("Praeforma workspace response lacks workspace configuration"));
        AUGUR_TRY(const Json current, read_property(workspace, "scenario"));
        AUGUR_TRY(const Json revision, read_property(defined(current), "revision"));
        const Json* use_cases = member(workspace, "useCases");
        if (!is_integer(revision) || use_cases == nullptr || !use_cases->is_array())
            return Unexpected(failed("Praeforma workspace response is invalid"));
        return workspace;
    }

    [[nodiscard]] Expected<std::string> send_evidence(const std::string& scenario, const Json& body,
                                                      const HttpLimits& limits) const {
        AUGUR_TRY(const HttpReply reply, call("POST", scenario, "evidence", body, limits));
        AUGUR_TRY(const Json answer, reply.json());
        AUGUR_TRY(const Json evidence, read_property(answer, "evidence"));
        const Json* id = member(evidence, "id");
        if (id == nullptr || !id->is_string())
            return Unexpected(failed("Praeforma response lacks evidence id"));
        return id->get<std::string>();
    }

    [[nodiscard]] Expected<HttpReply> call(const std::string& method, const std::string& scenario,
                                           const std::string& what, const std::optional<Json>& body,
                                           const HttpLimits& limits) const {
        const std::string origin = text_at(mapping_, "baseUrl");
        const std::string base =
            origin.ends_with('/') ? origin.substr(0, origin.size() - 1) : origin;
        AUGUR_TRY(
            HttpReply reply,
            because(
                http_fetch(method,
                           base + "/api/projects/" +
                               lapilli::url::encode_uri_component(text_at(mapping_, "projectId")) +
                               "/ux-design/scenarios/" +
                               lapilli::url::encode_uri_component(scenario) + "/" + what,
                           body, {{"Origin", origin}}, limits),
                "praeforma-unavailable", true));
        if (!reply.ok()) {
            const bool busy = reply.status >= 500 || reply.status == 429;
            return Unexpected(because(failed("Praeforma " + method + " " +
                                             std::to_string(reply.status) + ": " + reply.body),
                                      busy ? "praeforma-unavailable" : "praeforma-refused", busy));
        }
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
            return Unexpected(
                because(failed("use case is absent from scenario workspace: " + target.id),
                        "target-missing"));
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

Json place_of(const Target& target) {
    return {{"testId", target.test_id}, {"targetKind", target.kind}, {"targetId", target.id}};
}

// もう登録してある行き先
std::set<std::string> registered_keys(const Json& evidence) {
    std::set<std::string> out;
    for (const Json& item : evidence)
        out.insert(Target{text_at(item, "testId"), "", text_at(item, "targetKind"),
                          text_at(item, "targetId")}
                       .key());
    return out;
}

// work(0) から work(count - 1) までを、4 つまで並べて呼ぶ。偽を返したら、残りは始めない
void in_parallel(std::size_t count, const std::function<bool(std::size_t)>& work) {
    std::atomic<std::size_t> cursor = 0;
    std::atomic<bool> stopped = false;
    std::vector<std::jthread> workers;
    for (std::size_t i = 0; i < std::min<std::size_t>(4, count); ++i)
        workers.emplace_back([&] {
            for (std::size_t at = cursor++; at < count && !stopped; at = cursor++)
                if (!work(at)) stopped = true;
        });
}

Error too_many(const char* what, std::size_t count, std::size_t most) {
    return because(failed(std::to_string(count) + " " + what + "; at most " + std::to_string(most)),
                   "unit-limit");
}

constexpr std::chrono::seconds each_request{30};

// シナリオごとの今の版。読めなかったシナリオは入らない
Expected<std::map<std::string, Json>> read_workspaces(const Praeforma& praeforma,
                                                      const std::vector<Target>& targets,
                                                      Step& step) {
    std::vector<std::string> scenarios;
    for (const Target& target : targets) scenarios.push_back(target.scenario_id);
    std::sort(scenarios.begin(), scenarios.end());
    scenarios.erase(std::unique(scenarios.begin(), scenarios.end()), scenarios.end());
    constexpr std::size_t most = 32;
    if (scenarios.size() > most)
        return Unexpected(too_many("scenarios to read", scenarios.size(), most));

    std::map<std::string, Json> found;
    std::optional<Error> refused;
    std::mutex mutex;
    in_parallel(scenarios.size(), [&](std::size_t at) {
        const std::string& scenario = scenarios[at];
        Step one = step.plan({.name = "workspace", .key = step_key(scenario), .required = false});
        if (!one.start()) {
            const std::scoped_lock lock(mutex);
            refused = one.not_started();
            return false;
        }
        auto workspace = praeforma.read_workspace(scenario, {each_request, step.stop()});
        if (!workspace) {
            one.fail(workspace.error());
            return true;
        }
        one.done({{"revision", workspace->at("scenario").at("revision")},
                  {"useCases", workspace->at("useCases").size()}});
        const std::scoped_lock lock(mutex);
        found.emplace(scenario, std::move(workspace).value());
        return true;
    });
    if (step.stop_requested()) return Unexpected(stopped_error());
    if (refused) return Unexpected(std::move(*refused));
    if (found.empty() && !scenarios.empty())
        return Unexpected(because(failed("no scenario could be read"), "child-failed"));
    return found;
}

} // namespace

Expected<Json> publish_evidence(const RunRecord& run, const TestRecords& records,
                                const std::string& repo_path, bool dry_run) {
    AUGUR_TRY(const Json mapping, load_mapping(repo_path));
    std::set<std::string, lapilli::text::JsLess> unresolved;
    const std::vector<Target> targets = targets_for(run, records, mapping, unresolved);
    Json evidence = run.value("evidence", Json::array());
    const std::set<std::string> completed = registered_keys(evidence);
    Json failures = Json::array(), planned = Json::array();
    int registered = 0, skipped = 0;
    Praeforma praeforma(mapping);

    // 登録したときは、evidence か planned に 1 件足す
    const auto publish = [&](const Target& target) -> Expected<Done> {
        const Json place = place_of(target);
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

Expected<Json> publish_evidence_in_steps(const RunRecord& run, const TestRecords& records,
                                         const std::string& repo_path, bool dry_run,
                                         const SaveEvidence& save, const Step& root,
                                         Step& resolve) {
    AUGUR_TRY(const Json mapping, resolve.guard(load_mapping(repo_path)));
    std::set<std::string, lapilli::text::JsLess> missing;
    std::vector<Target> targets = targets_for(run, records, mapping, missing);
    const Json unresolved = std::vector<std::string>(missing.begin(), missing.end());
    Json evidence = run.value("evidence", Json::array());
    const std::set<std::string> completed = registered_keys(evidence);
    const std::size_t already = std::erase_if(
        targets, [&](const Target& target) { return completed.contains(target.key()); });
    resolve.done(
        {{"targets", targets.size() + already}, {"already", already}, {"unresolved", unresolved}});

    Step reading = root.plan({.name = "workspaces", .after = resolve.unit()});
    Step posting = dry_run ? Step() : root.plan({.name = "posts", .after = reading.unit()});
    if (!reading.start()) return Unexpected(reading.not_started());
    const Praeforma praeforma(mapping);
    AUGUR_TRY(const auto workspaces, reading.guard(read_workspaces(praeforma, targets, reading)));
    reading.done();
    const auto answer = [&](std::size_t posted) {
        return Json{{"posted", posted}, {"already", already}, {"unresolved", unresolved}};
    };
    if (dry_run) return answer(0);

    if (!posting.start()) return Unexpected(posting.not_started());
    constexpr std::size_t most = 200;
    if (targets.size() > most) {
        const Error error = too_many("pieces of evidence to post", targets.size(), most);
        posting.fail(error);
        return Unexpected(error);
    }
    std::size_t posted = 0;
    std::optional<Error> broken; // 記録に残せない、単位を足せない
    std::mutex mutex;
    in_parallel(targets.size(), [&](std::size_t at) {
        const Target& target = targets[at];
        const auto workspace = workspaces.find(target.scenario_id);
        if (workspace == workspaces.end()) return true; // 理由は workspace の行に出ている
        Step one = posting.plan(
            {.name = "post", .key = sha256_hex(target.key()).substr(0, 24), .required = false});
        if (!one.start()) {
            const std::scoped_lock lock(mutex);
            broken = one.not_started();
            return false;
        }
        const auto body =
            body_for(run, find_test(records, target.test_id), target, mapping, workspace->second);
        if (!body) {
            one.fail(body.error());
            return true;
        }
        // 送り始めた 1 件は、取り消されても答えを待つ。待たないと、記録に残せず二重になる
        const auto id = praeforma.post(target.scenario_id, body.value(), {each_request});
        if (!id) {
            const bool refused = id.error().reason == "praeforma-refused";
            one.fail(id.error(), refused ? StepEffect::none : StepEffect::unknown);
            return true;
        }
        Json entry = place_of(target);
        entry["evidenceId"] = id.value();
        entry["at"] = to_iso(now());
        const std::scoped_lock lock(mutex);
        evidence.push_back(std::move(entry));
        if (const auto saved = save(evidence, unresolved); !saved) {
            const Error error = because(saved.error(), "write-failed", true);
            one.fail(error, StepEffect::partial);
            broken = error;
            return false;
        }
        one.done({{"evidenceId", id.value()}}, StepEffect::committed);
        ++posted;
        return true;
    });
    const StepEffect effect = posted == 0                ? StepEffect::none
                              : posted == targets.size() ? StepEffect::committed
                                                         : StepEffect::partial;
    if (!broken && posting.stop_requested()) broken = stopped_error();
    if (!broken && posted == 0 && !targets.empty())
        broken = because(failed("no evidence could be posted"), "child-failed", true);
    // 登録するものが無くても、行き先の無い参照は残す
    if (!broken && targets.empty())
        if (const auto saved = save(evidence, unresolved); !saved)
            broken = because(saved.error(), "write-failed", true);
    if (broken) {
        posting.fail(*broken, effect);
        return Unexpected(std::move(*broken));
    }
    posting.done({{"posted", posted}}, effect);
    if (posted < targets.size())
        return Unexpected(because(failed(std::to_string(targets.size() - posted) +
                                         " pieces of evidence could not be posted"),
                                  "posts-incomplete", true));
    return answer(posted);
}

} // namespace augur
