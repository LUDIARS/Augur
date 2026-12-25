// Domain: test-lifecycle
#include "ledger/execution_plan.hpp"

#include "anatomia/anatomia.hpp"
#include "config/tests_config.hpp"
#include "ledger/bundle.hpp"
#include "ledger/bus.hpp"
#include "ledger/fields.hpp"
#include "ledger/git.hpp"
#include "ledger/runners.hpp"
#include "model/records.hpp"
#include "support/collate.hpp"
#include "support/files.hpp"
#include "support/ids.hpp"
#include "support/js_text.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <utility>

namespace augur {

using zod::Json;

namespace {

using Strings = std::vector<std::string>;
using lapilli::text::JsLess;

// 仮の値 (spec §5.1)。影運転の記録で見直す
constexpr std::size_t predictability_window = 20, min_samples = 3, duration_samples = 5;
constexpr int volatile_flips = 2;
constexpr double stable_pass_rate = 0.9;
// 早く始める順
constexpr std::array<std::string_view, 5> classes{"failing", "unknown", "volatile", "exposed",
                                                  "stable"};

int class_rank(std::string_view value) {
    return static_cast<int>(std::find(classes.begin(), classes.end(), value) - classes.begin());
}

std::string role_of(const Json& record) {
    const Json* role = member(record, "role");
    return role == nullptr ? "test" : role->get<std::string>();
}

Strings requires_of(const Json& record) {
    const Json* list = member(record, "requires");
    return list == nullptr ? Strings{} : list->get<Strings>();
}

std::optional<std::string> text_of(const Json& record, const char* key) {
    const Json* value = member(record, key);
    return value == nullptr ? std::nullopt : std::optional(value->get<std::string>());
}

// 新しい順に、テストごと。skipped・not_run・cancelled は通るかどうかを語らないので数えない
std::map<std::string, std::vector<HistorySample>> collect_history(
    std::vector<RunRecord> runs, const std::set<std::string>& test_ids) {
    std::stable_sort(runs.begin(), runs.end(), [](const RunRecord& left, const RunRecord& right) {
        const int by_time = locale_compare(text_at(right, "startedAt"), text_at(left, "startedAt"));
        if (by_time != 0) return by_time < 0;
        return locale_compare(text_at(right, "runId"), text_at(left, "runId")) < 0;
    });
    std::map<std::string, std::vector<HistorySample>> history;
    for (const RunRecord& run : runs)
        for (const Json& result : run.at("results")) {
            const std::string &id = text_at(result, "testId"), &status = text_at(result, "status");
            if (!test_ids.contains(id)) continue;
            if (status != "passed" && status != "failed" && status != "error") continue;
            std::vector<HistorySample>& samples = history[id];
            if (samples.size() < predictability_window)
                samples.push_back({status, result.at("durationMs").get<double>()});
        }
    return history;
}

std::optional<double> median(std::vector<double> values) {
    if (values.empty()) return std::nullopt;
    std::sort(values.begin(), values.end());
    const std::size_t middle = values.size() / 2;
    return values.size() % 2 == 1 ? values[middle] : (values[middle - 1] + values[middle]) / 2;
}

Contracted<TestRecords> load_ledger(const std::string& repo_path) {
    auto records = read_validated_registry(repo_path);
    if (records) return std::move(records).value();
    const RegistryProblem& problem = records.error();
    if (!problem.validation) return contract_error("internal", problem.message);
    const bool duplicate = std::any_of(
        problem.errors.begin(), problem.errors.end(),
        [](const std::string& error) { return error.find("duplicate id") != std::string::npos; });
    return contract_error(duplicate ? "plan_duplicate_id" : "ledger_invalid", problem.message,
                          {{"errors", problem.errors}});
}

Contracted<Done> check_policy(const Json& record, const std::optional<Json>& policy) {
    if (!policy) return Done{};
    const std::string& id = text_at(record, "id");
    if (const Json* resources = member(record, "resources"))
        for (const Json& resource : *resources) {
            const Json& known = policy->at("resources");
            const auto found = std::find_if(known.begin(), known.end(), [&](const Json& item) {
                return item.at("id") == resource.at("id");
            });
            if (found == known.end() || found->at("scope") != resource.at("scope") ||
                !includes(found->at("modes"), text_at(resource, "mode")))
                return contract_error("policy_unknown_resource",
                                      id + ": resource " + text_at(resource, "id") + " (" +
                                          text_at(resource, "mode") + ", " +
                                          text_at(resource, "scope") +
                                          ") is not in the host policy",
                                      {{"testId", id}, {"resource", resource}});
        }
    const Json* environment = member(record, "environment");
    const Json* profile = environment == nullptr ? nullptr : member(*environment, "profile");
    if (profile == nullptr) return Done{};
    const Json& known = policy->at("environments");
    if (std::none_of(known.begin(), known.end(),
                     [&](const Json& item) { return item.at("profile") == *profile; }))
        return contract_error("policy_unknown_environment",
                              id + ": environment profile " + profile->get<std::string>() +
                                  " is not in the host policy",
                              {{"testId", id}, {"profile", *profile}});
    return Done{};
}

// record[key] ?? fallback: 無いときと null のとき
Json value_or(const Json& record, const char* key, Json fallback) {
    const Json* value = member(record, key);
    return value == nullptr || value->is_null() ? fallback : *value;
}

// 実行宣言を 1 つの文字列にしたもの。record は台帳の 1 件か、base 側の検査していない 1 行
std::string declaration_of(const Json& record, const std::string& bus) {
    Json needs = Json::array();
    if (const Json* list = member(record, "requires"); list != nullptr && list->is_array()) {
        std::vector<Json> items(list->begin(), list->end());
        std::stable_sort(items.begin(), items.end(), [](const Json& left, const Json& right) {
            // Array#sort の既定の比べ方: 文字列にして比べる
            return JsLess{}(js_string(&left), js_string(&right));
        });
        needs = std::move(items);
    }
    Json out{{"role", value_or(record, "role", "test")},
             {"requires", std::move(needs)},
             {"resources", value_or(record, "resources", Json::array())},
             {"isolation", value_or(record, "isolation", "unknown")},
             {"bus", bus}};
    for (const char* key : {"cleanupOf", "environment", "cost", "runner", "command", "selector"})
        if (const Json* value = member(record, key)) out[key] = *value;
    return canonical_json(out);
}

Json runner_value(const TestsConfig& config, const std::string& runner) {
    const RunnerConfig* found = config.runners.get(runner);
    return found == nullptr ? Json::object() : found->value;
}

Json bus_value(const TestsConfig& config, const std::string& bus) {
    const BusConfig* found = config.buses.get(bus);
    return found == nullptr ? Json() : bus_json(*found);
}

// base と比べて実行宣言が違うもの、base に無いもの
std::set<std::string> declaration_changes(const std::vector<const Json*>& records,
                                          const TestsConfig& config,
                                          const std::function<std::string(const Json&)>& bus_of,
                                          const ExecPlanInput& input) {
    std::set<std::string> all, changed;
    for (const Json* record : records) all.insert(text_at(*record, "id"));
    if (!input.base_ledger || !input.base_config) return all;
    const auto base_config = parse_tests_config(*input.base_config);
    if (!base_config || base_config->timeout_ms != config.timeout_ms) return all;
    std::map<std::string, const Json*> base;
    for (const Json& line : *input.base_ledger)
        if (const Json* id = member(line, "id"); id != nullptr && id->is_string())
            base[id->get<std::string>()] = &line;
    const auto base_bus_of = [&](const Json& record) {
        Json tags = Json::array();
        if (const Json* list = member(record, "tags"); list != nullptr && list->is_array())
            for (const Json& tag : *list)
                if (tag.is_string()) tags.push_back(tag);
        return tagged_bus({{"tags", tags}}).value_or(base_config->default_bus);
    };
    for (const Json* record : records) {
        const std::string &id = text_at(*record, "id"), &runner = text_at(*record, "runner");
        const std::string bus = bus_of(*record);
        const auto before = base.find(id);
        if (before == base.end() ||
            declaration_of(*before->second, base_bus_of(*before->second)) !=
                declaration_of(*record, bus) ||
            canonical_json(runner_value(*base_config, runner)) !=
                canonical_json(runner_value(config, runner)) ||
            canonical_json(bus_value(*base_config, bus)) != canonical_json(bus_value(config, bus)))
            changed.insert(id);
    }
    return changed;
}

// 束ねたテストの資源の和。shared と exclusive が混じれば exclusive
Json merged_resources(const std::vector<const Json*>& tests) {
    std::vector<Json> merged;
    for (const Json* test : tests) {
        const Json* resources = member(*test, "resources");
        if (resources == nullptr) continue;
        for (const Json& resource : *resources) {
            const auto prior = std::find_if(merged.begin(), merged.end(), [&](const Json& item) {
                return item.at("id") == resource.at("id");
            });
            if (prior == merged.end())
                merged.push_back(resource);
            else if (prior->at("mode") != "exclusive")
                *prior = resource;
        }
    }
    std::stable_sort(merged.begin(), merged.end(), [](const Json& left, const Json& right) {
        return locale_compare(text_at(left, "id"), text_at(right, "id")) < 0;
    });
    return merged;
}

Json node_environment(const Json& record, const std::optional<Json>& policy) {
    const Json* declared = member(record, "environment");
    const auto own = [&](const char* key) -> const Json* {
        return declared == nullptr ? nullptr : member(*declared, key);
    };
    const Json* profile = own("profile");
    const Json* host = nullptr;
    if (profile != nullptr && policy)
        for (const Json& candidate : policy->at("environments"))
            if (host == nullptr && candidate.at("profile") == *profile) host = &candidate;
    Json out = Json::object();
    if (profile != nullptr) out["profile"] = *profile;
    for (const char* key : {"os", "arch"}) {
        const Json* value = own(key);
        if (value == nullptr && host != nullptr) value = member(*host, key);
        if (value != nullptr) out[key] = *value;
    }
    // v1 では Cloud への配置を決めない。どのノードも審査のホストで走る
    out["cloud"] = false;
    return out;
}

Json node_cost(const std::vector<const Json*>& tests, const Json& predictability,
               const std::optional<Json>& policy) {
    const Json fallback = policy
                              ? policy->at("cost").at("default")
                              : Json{{"cpu", 1}, {"ramMb", 0}, {"gpu", 0}, {"expectedMs", 60000}};
    const auto declared = [](const Json& test, const char* key) -> std::optional<double> {
        const Json* cost = member(test, "cost");
        const Json* value = cost == nullptr ? nullptr : member(*cost, key);
        return value == nullptr ? std::nullopt : std::optional(value->get<double>());
    };
    const auto largest = [&](const char* key) {
        double value = declared(*tests.front(), key).value_or(fallback.at(key).get<double>());
        for (const Json* test : tests)
            value = std::max(value, declared(*test, key).value_or(fallback.at(key).get<double>()));
        const Json* limit = policy ? member(policy->at("cost").at("max"), key) : nullptr;
        return limit == nullptr ? value : std::min(value, limit->get<double>());
    };
    double expected = 0;
    bool defaulted = false, stated = false;
    for (const Json* test : tests) {
        const Json& measured = predictability.at(text_at(*test, "id")).at("expectedMs");
        if (!measured.is_null()) {
            expected += measured.get<double>();
        } else if (const auto own = declared(*test, "expectedMs")) {
            expected += *own;
            stated = true;
        } else {
            expected += fallback.at("expectedMs").get<double>();
            defaulted = true;
        }
    }
    return {{"cpu", largest("cpu")},
            {"ramMb", largest("ramMb")},
            {"gpu", largest("gpu")},
            {"expectedMs", expected},
            {"expectedMsSource", defaulted ? "default"
                                 : stated  ? "declared"
                                           : "history"}};
}

// 1 回の起動
struct Draft {
    std::string node_id, role, runner, bus;
    Strings test_ids;
    std::vector<const Json*> records;
    Json resources;
    std::string isolation;
    bool changed = false;
    std::string predictability;
    Json environment, cost, launch;
};

// 読めないものから先に、同じクラスの中では短いものから先に。前提のノードは、それを待つノードの
// うち最も急ぐものと同じ鍵を持ち、cleanup は setup に依存するもの全部の後に置く
Contracted<std::map<std::string, std::size_t>> start_order(
    const std::vector<Draft>& drafts, const std::map<std::string, Strings>& needs,
    const std::map<std::string, std::string>& cleanup_of) {
    std::map<std::string, Strings> dependents;
    for (const Draft& draft : drafts) dependents[draft.node_id];
    for (const Draft& draft : drafts)
        for (const std::string& prerequisite : needs.at(draft.node_id))
            dependents[prerequisite].push_back(draft.node_id);
    const auto transitive_dependents = [&](const std::string& node) {
        std::set<std::string> seen;
        Strings stack = dependents.at(node);
        while (!stack.empty()) {
            const std::string current = stack.back();
            stack.pop_back();
            if (!seen.insert(current).second) continue;
            const Strings& next = dependents.at(current);
            stack.insert(stack.end(), next.begin(), next.end());
        }
        return seen;
    };

    // (クラス、単独で走るものを先、短いものを先、同じ資源の組を隣に、番号)。単独で走るノードを
    // 先に置くと、並列に走れるノードの途中で枠が空かない。資源の組が同じものを隣に置くと、
    // shared 同士が重なって走れる
    struct Key {
        double rank = 0, serial = 0, expected_ms = 0;
        std::string leases, node_id;
    };
    constexpr double last = 9007199254740991.0; // Number.MAX_SAFE_INTEGER
    const auto own_key = [&](const Draft& draft) -> Key {
        if (draft.role == "cleanup") return {last, 0, 0, "", draft.node_id};
        std::string leases;
        for (const Json& resource : draft.resources)
            leases += (leases.empty() ? "" : ",") + text_at(resource, "id") + ":" +
                      text_at(resource, "mode");
        return {draft.role == "test" ? class_rank(draft.predictability) : last - 1,
                draft.isolation == "unknown" ? 0.0 : 1.0, draft.cost.at("expectedMs").get<double>(),
                leases, draft.node_id};
    };
    const auto less = [](const Key& left, const Key& right) {
        if (left.rank != right.rank) return left.rank < right.rank;
        if (left.serial != right.serial) return left.serial < right.serial;
        if (left.expected_ms != right.expected_ms) return left.expected_ms < right.expected_ms;
        if (left.leases != right.leases) return JsLess{}(left.leases, right.leases);
        return JsLess{}(left.node_id, right.node_id);
    };
    std::map<std::string, const Draft*> by_id;
    for (const Draft& draft : drafts) by_id[draft.node_id] = &draft;
    std::map<std::string, Key> keys;
    for (const Draft& draft : drafts) {
        Key best = own_key(draft);
        if (draft.role != "cleanup")
            for (const std::string& dependent : transitive_dependents(draft.node_id)) {
                const Key theirs = own_key(*by_id.at(dependent));
                const Key candidate{theirs.rank, theirs.serial, theirs.expected_ms, best.leases,
                                    draft.node_id};
                if (less(candidate, best)) best = candidate;
            }
        keys[draft.node_id] = best;
    }

    // 順を決める辺: 前提と、「cleanup は setup とそれに依存するものの後」
    std::map<std::string, std::set<std::string>> before;
    for (const Draft& draft : drafts) {
        const Strings& own = needs.at(draft.node_id);
        before[draft.node_id] = {own.begin(), own.end()};
    }
    for (const auto& [cleanup, setup] : cleanup_of) {
        before[cleanup].insert(setup);
        for (const std::string& dependent : transitive_dependents(setup))
            if (dependent != cleanup) before[cleanup].insert(dependent);
    }
    std::map<std::string, std::size_t> order;
    Strings pending;
    for (const Draft& draft : drafts) pending.push_back(draft.node_id);
    while (!pending.empty()) {
        auto next = pending.end();
        for (auto node = pending.begin(); node != pending.end(); ++node) {
            const auto& waits = before.at(*node);
            const bool ready = std::all_of(waits.begin(), waits.end(), [&](const std::string& id) {
                return order.contains(id);
            });
            if (ready && (next == pending.end() || less(keys.at(*node), keys.at(*next))))
                next = node;
        }
        if (next == pending.end()) {
            std::sort(pending.begin(), pending.end(), JsLess{});
            return contract_error("plan_cycle", "node dependencies form a cycle",
                                  {{"nodes", pending}});
        }
        order.emplace(*next, order.size());
        pending.erase(next);
    }
    return order;
}

// テストが何として走るか。実行のたびに変わる履歴の項目は除く
Json definition_of(Json record) {
    for (const char* key : {"lastRunAt", "lastFailedAt", "passStreak", "runs", "note"})
        record.erase(key);
    return record;
}

// \ を / にし、先頭の ./ を 1 つ落とす
std::string posix_path(std::string value) {
    std::replace(value.begin(), value.end(), '\\', '/');
    return value.starts_with("./") ? value.substr(2) : value;
}

} // namespace

std::optional<std::string> tagged_bus(const Json& record) {
    const Json* tags = member(record, "tags");
    if (tags == nullptr) return std::nullopt;
    for (const Json& tag : *tags) {
        const std::string text = tag.get<std::string>();
        if (!text.starts_with("bus:")) continue;
        const std::string name = text.substr(4);
        // /^[A-Za-z0-9_.-]{1,64}$/
        if (!name.empty() && name.size() <= 64 && std::all_of(name.begin(), name.end(), [](char c) {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                       c == '_' || c == '.' || c == '-';
            }))
            return name;
    }
    return std::nullopt;
}

Json assess_predictability(const TestRecord& test, const std::vector<HistorySample>& samples,
                           const PredictabilityContext& context) {
    const auto passed = [](const HistorySample& sample) { return sample.status == "passed"; };
    const auto passes = std::count_if(samples.begin(), samples.end(), passed);
    const std::optional<double> pass_rate =
        samples.empty()
            ? std::nullopt
            : std::optional(static_cast<double>(passes) / static_cast<double>(samples.size()));
    int flips = 0;
    for (std::size_t index = 1; index < samples.size(); ++index)
        if (passed(samples[index]) != passed(samples[index - 1])) ++flips;
    const std::string last = samples.empty() ? "" : samples.front().status;
    std::string proximity = "unknown";
    if (context.changed_anchors) {
        const Json& anchors = test.at("anchors");
        proximity =
            std::any_of(anchors.begin(), anchors.end(),
                        [&](const Json& anchor) {
                            return context.changed_anchors->contains(anchor.get<std::string>());
                        })
                ? "changed"
                : "unrelated";
    }
    const bool self_changed =
        context.changed_paths && context.changed_paths->contains(text_at(test, "file"));

    std::string assessed = "stable";
    if (last == "failed" || last == "error")
        assessed = "failing";
    else if (samples.size() < min_samples || context.declaration_changed || self_changed ||
             test.at("status") == "candidate")
        assessed = "unknown";
    else if (flips >= volatile_flips || pass_rate.value_or(0) < stable_pass_rate)
        assessed = "volatile";
    else if (proximity == "changed")
        assessed = "exposed";

    std::vector<double> durations;
    for (const HistorySample& sample : samples)
        if (sample.duration_ms > 0 && durations.size() < duration_samples)
            durations.push_back(sample.duration_ms);
    const std::optional<double> expected = median(std::move(durations));
    return {{"class", assessed},
            {"passRate", pass_rate ? Json(*pass_rate) : Json()},
            {"samples", samples.size()},
            {"flips", flips},
            {"lastStatus", last.empty() ? Json() : Json(last)},
            {"proximity", proximity},
            {"expectedMs", expected ? Json(*expected) : Json()}};
}

std::string plan_digest_of(Json plan) {
    for (const char* key : {"executionPlanId", "createdAt", "planDigest"}) plan.erase(key);
    return digest_of(plan);
}

namespace {

// select は束を選び終えるまで、order は計画ができるまで
Contracted<std::optional<ExecutionPlan>> build(const ExecPlanInput& input,
                                               const AugurConfig& config, const RunStore& store,
                                               Step& select, Step& order_step) {
    if (input.plan_schema && *input.plan_schema != 1)
        return contract_error("schema_unsupported",
                              "execution plan schema " +
                                  lapilli::json::number_to_js_string(*input.plan_schema) +
                                  " is not available",
                              {{"supported", Json::array({1})}});
    if (input.bundles.empty())
        return contract_error("ledger_invalid", "at least one --bundle is required");
    const std::string repo_path = resolve_path(input.repo_path);
    AUGUR_TRY(const TestsConfig tests, or_ledger_fault(load_tests_config(repo_path)));
    AUGUR_TRY(const TestRecords registry, load_ledger(repo_path));
    if (tests.version < 2) {
        Strings declaring;
        const auto& fields = execution_declaration_fields();
        for (const TestRecord& record : registry)
            if (std::any_of(fields.begin(), fields.end(),
                            [&](const std::string& field) { return record.contains(field); }))
                declaring.push_back(text_at(record, "id"));
        if (!declaring.empty())
            return contract_error(
                "ledger_version_unsupported",
                "execution declarations need \"version\": 2 in .augur/tests.config.json",
                {{"testIds", declaring}});
    }

    AUGUR_TRY(const GitMetadata git, or_internal(read_git_metadata(repo_path)));
    const std::string& wanted_head = text_at(input.subject, "prHeadSha");
    if (lapilli::text::ascii_lower(git.head_sha) != lapilli::text::ascii_lower(wanted_head))
        return contract_error(
            "subject_head_mismatch",
            "worktree HEAD " + git.head_sha + " is not subject.prHeadSha " + wanted_head,
            {{"expected", wanted_head}, {"actual", git.head_sha}});

    // 1. 選ぶ: 束の和集合。同じテストは 1 回だけ
    std::map<std::string, const Json*> by_id;
    for (const TestRecord& record : registry) by_id[text_at(record, "id")] = &record;
    std::map<std::string, Strings> selected_by;
    std::map<std::string, std::string> reason;
    std::optional<Strings> analyzed_anchors;
    for (const std::string& bundle : input.bundles) {
        AUGUR_TRY(const BundleRequest request, or_ledger_fault(parse_bundle(bundle)));
        Strings anchors;
        if (request.kind == "pr") {
            AUGUR_TRY(const PrImpact impact,
                      or_internal(analyze_pr(Anatomia::locate(config.home), repo_path,
                                             request.selector, tests.caller_depth, select)));
            anchors = impact.changed_anchors;
            anchors.insert(anchors.end(), impact.impacted_anchors.begin(),
                           impact.impacted_anchors.end());
            if (!analyzed_anchors) analyzed_anchors.emplace();
            analyzed_anchors->insert(analyzed_anchors->end(), impact.changed_anchors.begin(),
                                     impact.changed_anchors.end());
        }
        const Bundle selection = select_bundle(registry, request, anchors);
        for (const TestRecord& test : selection.tests) {
            // setup と cleanup は requires と cleanupOf からだけ入る
            if (role_of(test) != "test") continue;
            const std::string& id = text_at(test, "id");
            selected_by[id].push_back(bundle);
            reason.try_emplace(id, text_at(selection.reason, id.c_str()));
        }
    }
    if (selected_by.empty()) return std::optional<ExecutionPlan>();
    select.done({{"tests", selected_by.size()}});
    if (!order_step.start()) return contract_error("internal", stopped_error().message);

    // 2. requires をたどって閉じ、入った setup の cleanup を足す
    Strings included; // 入った順
    std::set<std::string> present, settled;
    const std::function<Contracted<Done>(const std::string&, const std::string*, const Strings&)>
        visit = [&](const std::string& id, const std::string* dependent,
                    const Strings& trail) -> Contracted<Done> {
        if (const auto at = std::find(trail.begin(), trail.end(), id); at != trail.end()) {
            Strings cycle(at, trail.end());
            cycle.push_back(id);
            return contract_error("plan_cycle",
                                  "requires form a cycle: " + lapilli::text::js_join(cycle, " -> "),
                                  {{"cycle", cycle}});
        }
        const std::string& owner = dependent == nullptr ? id : *dependent;
        const auto found = by_id.find(id);
        const bool retired = found != by_id.end() && found->second->at("status") == "retired";
        if (found == by_id.end() || retired)
            return contract_error("plan_unknown_requirement",
                                  owner + " requires " + id + ", which is " +
                                      (retired ? "retired" : "not registered"),
                                  {{"testId", owner}, {"requires", id}});
        const Json& record = *found->second;
        if (role_of(record) == "cleanup" && dependent != nullptr)
            return contract_error("plan_invalid_role",
                                  *dependent + " requires " + id + ", which is a cleanup",
                                  {{"testId", *dependent}, {"requires", id}});
        if (present.insert(id).second) {
            included.push_back(id);
            if (dependent != nullptr) reason.try_emplace(id, "requires:" + *dependent);
        }
        // 先まで見終えたものは、もう一度たどっても同じ結果になる
        if (settled.contains(id)) return Done{};
        Strings next = trail;
        next.push_back(id);
        for (const std::string& required : requires_of(record)) {
            AUGUR_TRY([[maybe_unused]] const Done visited, visit(required, &id, next));
        }
        settled.insert(id);
        return Done{};
    };
    Strings selected;
    for (const auto& [id, bundles] : selected_by) selected.push_back(id);
    std::sort(selected.begin(), selected.end(), JsLess{});
    for (const std::string& id : selected) {
        AUGUR_TRY([[maybe_unused]] const Done visited, visit(id, nullptr, {}));
    }
    for (const TestRecord& record : registry) {
        if (role_of(record) != "cleanup" || record.at("status") == "retired") continue;
        const std::string& id = text_at(record, "id");
        const auto target = text_of(record, "cleanupOf");
        const auto setup = target ? by_id.find(*target) : by_id.end();
        if (setup == by_id.end() || role_of(*setup->second) != "setup") {
            if (target && present.contains(*target))
                return contract_error("plan_invalid_role",
                                      id + " is a cleanup of " + *target + ", which is not a setup",
                                      {{"testId", id}});
            continue;
        }
        if (!present.contains(*target)) continue;
        if (!requires_of(record).empty())
            return contract_error("plan_invalid_role",
                                  id + " is a cleanup and must not declare requires",
                                  {{"testId", id}});
        if (present.insert(id).second) included.push_back(id);
        reason[id] = "cleanup-of:" + *target;
    }
    for (const std::string& id : included) {
        const Json& record = *by_id.at(id);
        if (role_of(record) != "cleanup" && record.contains("cleanupOf"))
            return contract_error("plan_invalid_role",
                                  id + " declares cleanupOf but its role is " + role_of(record),
                                  {{"testId", id}});
    }
    std::vector<const Json*> records;
    for (const std::string& id : included) records.push_back(by_id.at(id));
    std::stable_sort(records.begin(), records.end(), [](const Json* left, const Json* right) {
        return locale_compare(text_at(*left, "id"), text_at(*right, "id")) < 0;
    });

    // 3. ホストの方針、bus、実行宣言の変化
    const std::function<std::string(const Json&)> bus_of = [&](const Json& record) {
        if (auto tagged = tagged_bus(record)) return *tagged;
        return input.bus.value_or(tests.default_bus);
    };
    std::map<std::string, BusConfig> buses;
    for (const Json* record : records) {
        const std::string name = bus_of(*record);
        if (!buses.contains(name)) {
            AUGUR_TRY(BusConfig bus, or_ledger_fault(resolve_bus(config, name, tests.buses)));
            buses.emplace(name, std::move(bus));
        }
        AUGUR_TRY([[maybe_unused]] const Done allowed, check_policy(*record, input.policy));
    }
    const std::set<std::string> changed = declaration_changes(records, tests, bus_of, input);

    // 4. 実行の履歴から、予測可能性
    RunQuery query;
    query.repository = tests.repository;
    AUGUR_TRY(std::vector<RunRecord> runs, or_internal(store.list(query)));
    std::set<std::string> ids;
    for (const Json* record : records) ids.insert(text_at(*record, "id"));
    const auto history = collect_history(std::move(runs), ids);
    const auto as_set = [](const std::optional<Strings>& values, bool paths) {
        std::optional<std::set<std::string>> out;
        if (!values) return out;
        out.emplace();
        for (const std::string& value : *values) out->insert(paths ? posix_path(value) : value);
        return out;
    };
    PredictabilityContext context;
    context.changed_anchors =
        as_set(input.changed_anchors ? input.changed_anchors : analyzed_anchors, false);
    context.changed_paths = as_set(input.changed_paths, true);
    Json predictability = Json::object();
    for (const Json* record : records) {
        const std::string& id = text_at(*record, "id");
        const auto samples = history.find(id);
        context.declaration_changed = changed.contains(id);
        predictability[id] = assess_predictability(
            *record, samples == history.end() ? std::vector<HistorySample>{} : samples->second,
            context);
    }

    // 5. ノード: 1 回の起動につき 1 つ
    const auto isolation_of = [&](const Json& record) -> std::string {
        const Json* declared = member(record, "isolation");
        return declared != nullptr && *declared == "declared" &&
                       !changed.contains(text_at(record, "id"))
                   ? "declared"
                   : "unknown";
    };
    std::map<std::string, std::vector<const Json*>, JsLess> groups;
    for (const Json* record : records) {
        const std::string& id = text_at(*record, "id");
        const bool bundled = role_of(*record) == "test" && record->at("runner") == "vitest" &&
                             !record->contains("selector");
        Strings needs = requires_of(*record);
        std::sort(needs.begin(), needs.end(), JsLess{});
        Json key{{"role", role_of(*record)},
                 {"runner", record->at("runner")},
                 {"bus", bus_of(*record)},
                 {"requires", needs},
                 {"resources", merged_resources({record})},
                 {"isolation", isolation_of(*record)},
                 {"changed", changed.contains(id)},
                 {"single", bundled ? "" : id}};
        for (const char* field : {"cleanupOf", "environment"})
            if (const Json* value = member(*record, field)) key[field] = *value;
        groups[canonical_json(key)].push_back(record);
    }
    std::vector<Draft> drafts;
    for (const auto& [key, group] : groups) {
        const Json& first = *group.front();
        const std::string role = role_of(first), runner = text_at(first, "runner"),
                          bus_name = bus_of(first);
        const BusConfig& bus = buses.at(bus_name);
        TestRecords members;
        for (const Json* record : group) members.push_back(*record);
        for (const RunnerCall& call : build_calls(
                 runner, members, tests.runners.get_copy(runner).value_or(RunnerConfig{}))) {
            Draft draft;
            for (const TestRecord& test : call.tests)
                draft.records.push_back(by_id.at(text_at(test, "id")));
            std::stable_sort(draft.records.begin(), draft.records.end(),
                             [](const Json* left, const Json* right) {
                                 return locale_compare(text_at(*left, "id"),
                                                       text_at(*right, "id")) < 0;
                             });
            for (const Json* test : draft.records) draft.test_ids.push_back(text_at(*test, "id"));
            draft.node_id =
                "n-" + digest_of({{"role", role}, {"testIds", draft.test_ids}}).substr(0, 12);
            draft.role = role;
            draft.runner = runner;
            draft.bus = bus_name;
            draft.resources = merged_resources(draft.records);
            draft.isolation = "declared";
            draft.predictability = "stable";
            for (const Json* test : draft.records) {
                const std::string& id = text_at(*test, "id");
                if (isolation_of(*test) != "declared") draft.isolation = "unknown";
                draft.changed = draft.changed || changed.contains(id);
                const std::string& assessed = text_at(predictability.at(id), "class");
                if (class_rank(assessed) < class_rank(draft.predictability))
                    draft.predictability = assessed;
            }
            draft.environment = node_environment(first, input.policy);
            draft.cost = node_cost(draft.records, predictability, input.policy);
            // 決まった名前と bus の env。AUGUR_ で始まるものは通さない
            std::set<std::string, JsLess> allowed;
            for (const std::string_view name : essential_environment()) allowed.emplace(name);
            for (const std::string& name : bus.env) allowed.insert(name);
            std::erase_if(allowed,
                          [](const std::string& name) { return name.starts_with("AUGUR_"); });
            draft.launch = {{"argv", bus.type == BusConfig::Type::wrapper
                                         ? expand_wrapper(bus.command, call.argv, repo_path)
                                         : call.argv},
                            {"cwd", "."},
                            {"envAllow", Strings(allowed.begin(), allowed.end())},
                            {"timeoutMs", tests.timeout_ms},
                            {"stop", {{"mode", "kill-tree"}}}};
            drafts.push_back(std::move(draft));
        }
    }

    // 6. ノードの間の依存、それから始める順
    std::map<std::string, std::string> node_of_test;
    for (const Draft& draft : drafts)
        for (const std::string& id : draft.test_ids) node_of_test[id] = draft.node_id;
    std::map<std::string, Strings> needs;
    std::map<std::string, std::string> cleanup_of;
    for (const Draft& draft : drafts) {
        std::set<std::string, JsLess> prerequisites;
        for (const Json* record : draft.records)
            for (const std::string& required : requires_of(*record))
                if (const std::string& node = node_of_test.at(required); node != draft.node_id)
                    prerequisites.insert(node);
        needs[draft.node_id] = Strings(prerequisites.begin(), prerequisites.end());
        const auto setup = text_of(*draft.records.front(), "cleanupOf");
        if (draft.role == "cleanup" && setup) cleanup_of[draft.node_id] = node_of_test.at(*setup);
    }
    AUGUR_TRY(const auto order, start_order(drafts, needs, cleanup_of));
    std::stable_sort(drafts.begin(), drafts.end(), [&](const Draft& left, const Draft& right) {
        return order.at(left.node_id) < order.at(right.node_id);
    });
    Json nodes = Json::array();
    for (const Draft& draft : drafts) {
        Json node{{"nodeId", draft.node_id},
                  {"order", order.at(draft.node_id)},
                  {"role", draft.role},
                  {"runner", draft.runner},
                  {"bus", draft.bus},
                  {"testIds", draft.test_ids},
                  {"requires", needs.at(draft.node_id)}};
        if (const auto setup = cleanup_of.find(draft.node_id); setup != cleanup_of.end())
            node["cleanupOf"] = setup->second;
        node["resources"] = draft.resources;
        node["isolation"] = draft.isolation;
        node["declarationChanged"] = draft.changed;
        node["predictability"] = draft.predictability;
        node["environment"] = draft.environment;
        node["cost"] = draft.cost;
        node["launch"] = draft.launch;
        nodes.push_back(std::move(node));
    }

    Json definitions = Json::array(), runners = Json::object(), bus_definitions = Json::object();
    Json required = Json::array(), selections = Json::object(), reasons = Json::object(),
         copies = Json::object();
    for (const Json* record : records) {
        const std::string& id = text_at(*record, "id");
        definitions.push_back(definition_of(*record));
        runners[text_at(*record, "runner")] = runner_value(tests, text_at(*record, "runner"));
        if (role_of(*record) == "test") required.push_back(id);
        const auto chosen = selected_by.find(id);
        selections[id] = chosen == selected_by.end() ? Strings{} : chosen->second;
        const auto why = reason.find(id);
        reasons[id] = why == reason.end() ? "" : why->second;
        Json copy{{"name", record->at("name")}, {"file", record->at("file")}};
        if (const Json* selector = member(*record, "selector")) copy["selector"] = *selector;
        copy["role"] = role_of(*record);
        copies[id] = std::move(copy);
    }
    for (const auto& [name, bus] : buses) bus_definitions[name] = bus_json(bus);
    Json plan{{"schema", execution_plan_schema_name},
              {"repository", tests.repository},
              {"subject", input.subject},
              {"definitionDigest", digest_of({{"records", definitions},
                                              {"runners", runners},
                                              {"buses", bus_definitions},
                                              {"timeoutMs", tests.timeout_ms}})},
              {"bundles", input.bundles},
              {"requiredTestIds", required},
              {"selectedBy", selections},
              {"reason", reasons},
              {"ordering", {{"policy", ordering_policy}}},
              {"tests", copies},
              {"predictability", predictability},
              {"nodes", nodes}};
    const Millis at = now();
    const std::string digest = plan_digest_of(plan);
    plan["executionPlanId"] = execution_plan_id(at);
    plan["createdAt"] = to_iso(at);
    plan["planDigest"] = digest;
    AUGUR_TRY(ExecutionPlan parsed, or_internal(parse_with(*execution_plan_schema(), plan)));
    return std::optional<ExecutionPlan>(std::move(parsed));
}

// 途中の状態を知らせるときの理由。符号の _ を - に替えたもの
Error reason_of(const ContractError& error) {
    std::string reason = error.code == "internal" ? "internal-error" : error.code;
    std::replace(reason.begin(), reason.end(), '_', '-');
    return because(failed(error.message, error.exit_code()), reason);
}

} // namespace

Contracted<std::optional<ExecutionPlan>> build_execution_plan(const ExecPlanInput& input,
                                                              const AugurConfig& config,
                                                              const RunStore& store,
                                                              const Step& root) {
    Step select = root.begin({.name = "select"});
    Step order = root.plan({.name = "order", .after = select.unit()});
    auto plan = build(input, config, store, select, order);
    if (plan && *plan) {
        order.done({{"nodes", (*plan)->at("nodes").size()}});
        return plan;
    }
    // 動いている方だけに知らせる
    const Error why = root.stop_requested() ? stopped_error()
                      : plan ? because(failed("test bundle is empty", 3), "bundle-empty")
                             : reason_of(plan.error());
    select.fail(why);
    order.fail(why);
    return plan;
}

} // namespace augur
