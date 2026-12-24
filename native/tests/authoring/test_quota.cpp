// Domain: test-lifecycle
// 優先度の点数と、business ドメインの上限 (test/tests/plan/{priority,quota}.test.ts)
#include "authoring/quota.hpp"
#include "authoring/targets.hpp"
#include "fixtures.hpp"

#include "lapilli/test/check.hpp"

using namespace augur;
using namespace augur::authoring;
using fixtures::json;
using fixtures::record;

namespace {

PriorityFacts plain() {
    PriorityFacts facts;
    facts.cyclomatic = 1;
    return facts;
}
PriorityFacts with(const std::function<void(PriorityFacts&)>& change) {
    PriorityFacts facts = plain();
    change(facts);
    return facts;
}

Json planned(const std::string& key, const std::vector<std::string>& business = {"feature"}) {
    Json out = fixtures::target(key);
    out["priority"] = "high";
    out["domains"]["business"] = business;
    return out;
}
TestsConfig limit(double max) {
    TestsConfig config;
    config.quota.fallback = max;
    return config;
}
const std::string probation = R"({"status":"probation","createdAt":")";

} // namespace

LAPILLI_TEST("事実ごとの点数") {
    using Change = std::function<void(PriorityFacts&)>;
    const std::vector<std::pair<Change, int>> table{
        {[](auto& f) { f.incident = true; }, 60},
        {[](auto& f) { f.fan_in = 5; }, 25},
        {[](auto& f) { f.fan_in = 2; }, 10},
        {[](auto& f) { f.nearest_entry_distance = 1; }, 20},
        {[](auto& f) { f.nearest_entry_distance = 2; }, 0},
        {[](auto& f) { f.cyclomatic = 10; }, 15},
        {[](auto& f) { f.cyclomatic = 5; }, 8},
        {[](auto& f) { f.touches_error_violation = true; }, 15},
        {[](auto& f) { f.domain_priority = "critical"; }, 15},
        {[](auto& f) { f.domain_priority = "high"; }, 8},
        {[](auto& f) { f.added = true; }, 5},
    };
    for (const auto& [change, score] : table)
        LAPILLI_CHECK_EQ(priority_for(with(change), "assurance").score, score);
}

LAPILLI_TEST("60・40・20 点で優先度が変わる") {
    const auto level = [](const std::function<void(PriorityFacts&)>& change) {
        return priority_for(with(change), "assurance").priority;
    };
    LAPILLI_CHECK_EQ(level([](auto& f) { f.incident = true; }), std::string("critical"));
    LAPILLI_CHECK_EQ(level([](auto& f) { f.fan_in = 5, f.touches_error_violation = true; }),
                     std::string("high"));
    LAPILLI_CHECK_EQ(level([](auto& f) { f.nearest_entry_distance = 1; }), std::string("medium"));
    LAPILLI_CHECK_EQ(level([](auto& f) { f.fan_in = 2, f.cyclomatic = 5; }), std::string("low"));
}

LAPILLI_TEST("いつも動かすのは、入口の近くか、呼び出しの多い assurance") {
    const auto runtime = [](const std::function<void(PriorityFacts&)>& change, const char* kind) {
        return priority_for(with(change), kind).runtime;
    };
    LAPILLI_CHECK(runtime([](auto& f) { f.nearest_entry_distance = 1; }, "regression"));
    LAPILLI_CHECK(runtime([](auto& f) { f.fan_in = 5; }, "assurance"));
    LAPILLI_CHECK(!runtime([](auto& f) { f.fan_in = 5; }, "regression"));
    LAPILLI_CHECK(!runtime([](auto& f) { f.nearest_entry_distance = 2; }, "assurance"));
}

LAPILLI_TEST("落とす前に、probation の古いものから入れ替える") {
    const TestRecords registry{record("newer", probation + "2026-01-01T00:00:00.000Z\"}"),
                               record("older", probation + "2025-01-01T00:00:00.000Z\"}")};
    const QuotaResult result =
        apply_quota({planned("two"), planned("one"), planned("zero")}, registry, limit(2));
    LAPILLI_CHECK_EQ(result.targets.size(), std::size_t{2});
    LAPILLI_CHECK(result.targets[0].at("replaces") == registry[1].at("id"));
    LAPILLI_CHECK(result.targets[1].at("replaces") == registry[0].at("id"));
    LAPILLI_CHECK(result.dropped[0].at("target").at("key") == "zero");
    LAPILLI_CHECK(result.dropped[0].at("reason") == "quota");
}

LAPILLI_TEST("障害の再現は上限を超えても入り、probation を 1 つ退かせる") {
    const TestRecords registry{record("old", probation + "2025-01-01T00:00:00.000Z\"}")};
    Json incident = planned("incident");
    incident["kind"] = "regression";
    incident["priority"] = "critical";
    incident["brief"]["incident"] =
        json(R"({"log":"log","failure":"failed","expectedAfterFix":"passes"})");
    const QuotaResult result = apply_quota({incident}, registry, limit(1));
    LAPILLI_CHECK(result.targets.at(0).at("replaces") == registry[0].at("id"));
    LAPILLI_CHECK(result.quota.at("feature") == json(R"({"max":1,"active":1,"planned":1})"));
}

LAPILLI_TEST("ほかのドメインが上限を超えたままになる入れ替えはしない") {
    const TestRecords registry{
        record("feature", probation + "2025-01-01T00:00:00.000Z\"}"),
        record("billing", R"({"domains":{"business":["billing"],"program":["p"]}})")};
    const QuotaResult result =
        apply_quota({planned("both", {"feature", "billing"})}, registry, limit(1));
    LAPILLI_CHECK(result.targets.empty());
    LAPILLI_CHECK_EQ(result.dropped.size(), std::size_t{1});
}

LAPILLI_TEST("応答時間の番人は上限で落とさない") {
    const QuotaResult result =
        apply_quota({planned("guardrail:latency:x")}, {record("full"), record("over")}, limit(1));
    LAPILLI_CHECK_EQ(result.targets.size(), std::size_t{1});
}

LAPILLI_TEST("直しの印は語の区切りで見る") {
    const auto bug = [](const std::string& title) {
        return has_bug_fix_evidence(Json{{"title", title}}, "");
    };
    for (const char* title : {"Fix it", "a (FIXED) b", "bug", "see problem-logs/3", "PROBLEM_LOG"})
        LAPILLI_CHECK(bug(title));
    for (const char* title : {"prefix", "fixture", "debug", "bug_1", "issues", "problem logs", ""})
        LAPILLI_CHECK(!bug(title));
    LAPILLI_CHECK(has_bug_fix_evidence(json(R"({"pr":{"body":"incident"}})"), ""));
    LAPILLI_CHECK(!has_bug_fix_evidence(json(R"({"other":{"body":"incident"}})"), ""));
    LAPILLI_CHECK(has_bug_fix_evidence(json("{}"), "regression"));
}
