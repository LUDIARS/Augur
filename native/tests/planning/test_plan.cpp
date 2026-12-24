// Domain: test-planning-engine
// 計画の中身。test/golden と test/unit/{acceptance,anatomia-domains,media}.test.ts から。
#include "planning/operations.hpp"
#include "support/files.hpp"
#include "support/js_parse.hpp"

#include "lapilli/test/check.hpp"

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <string>

using augur::zod::Json;

namespace {

Json parse(std::string_view text) { return augur::js_parse(text).value(); }

Json plan(const Json& request, const augur::planning::PlanOptions& options = {}) {
    return augur::planning::create_plan(request, options).value();
}

const Json& suggestions(const Json& plan) { return plan.at("testPlan").at("suggestions"); }

// 当たるものだけ
template <class Test>
Json matching(const Json& list, Test test) {
    Json out = Json::array();
    std::copy_if(list.begin(), list.end(), std::back_inserter(out), test);
    return out;
}
Json evidence_of(const Json& plan, const std::string& type) {
    return matching(plan.at("evidence"), [&](const Json& item) { return item.at("type") == type; });
}
Json of_kind(const Json& plan, const std::string& kind) {
    return matching(suggestions(plan), [&](const Json& item) { return item.at("kind") == kind; });
}
Json with_metric(const Json& plan, const std::string& metric) {
    return matching(suggestions(plan), [&](const Json& item) {
        return item.contains("budget") && item.at("budget").at("metric") == metric;
    });
}
Json titled(const Json& plan, std::string_view start) {
    return matching(suggestions(plan), [&](const Json& item) {
        return item.at("title").get<std::string>().starts_with(start);
    });
}

const Json bug_fix = parse(R"({
    "objective": {"kind": "bug_fix", "description": "Fix search returning stale results."},
    "change": {"changedFiles": ["src/search.ts", "src/search.test.ts"]},
    "failure": {"command": "npm run test", "exitCode": 1, "stderr": "expected [] to equal [...]"}})");

const Json explicit_budget = parse(R"({
    "objective": {"kind": "performance", "description": "The app should feel instant."},
    "experienceGoals": [{"quality": "responsiveness", "targets": [
        {"metric": "api_latency", "threshold": 20, "unit": "ms", "percentile": 95}]}]})");

Json landing(std::string_view domains) {
    Json request = parse(R"({
        "objective": {"kind": "new_feature", "description": "Add session export."},
        "change": {"changedFiles": ["src/session/export.ts", "src/storage/writer.ts"]}})");
    request["anatomiaDomains"] = parse(domains);
    return request;
}

} // namespace

LAPILLI_TEST("test/golden の正解と、キーの順まで同じ") {
    std::size_t count = 0;
    for (const auto& file : std::filesystem::directory_iterator(AUGUR_ROOT "/test/golden/cases")) {
        const Json item = augur::read_json(augur::from_path(file.path())).value();
        LAPILLI_CHECK_EQ(lapilli::json::stringify(plan(item.at("request")), 2),
                         lapilli::json::stringify(item.at("expected"), 2));
        ++count;
    }
    LAPILLI_CHECK(count >= 10);
}

LAPILLI_TEST("ST-001 バグ直しは、失敗するテストが先") {
    const Json result = plan(bug_fix);
    LAPILLI_CHECK(result.at("fixPolicy").at("strategy") == "test_first");
    LAPILLI_CHECK(!of_kind(result, "regression").empty());
}

LAPILLI_TEST("ST-002 作り直しは動きを変えない") {
    const Json result = plan(parse(R"({
        "objective": {"kind": "refactor", "description": "Extract the pricing module."},
        "change": {"changedFiles": ["src/pricing.ts", "src/cart.ts"]}})"));
    LAPILLI_CHECK(result.at("fixPolicy").at("strategy") == "behavior_preserving");
    LAPILLI_CHECK(!of_kind(result, "contract").empty());
}

LAPILLI_TEST("ST-004 提案と手順は、どれもある根拠を指す") {
    const Json result = plan(bug_fix);
    Json known = Json::array();
    for (const Json& item : result.at("evidence")) known.push_back(item.at("id"));
    for (const Json* list : {&suggestions(result), &result.at("fixPolicy").at("steps")})
        for (const Json& item : *list) {
            LAPILLI_CHECK(!item.at("evidenceIds").empty());
            for (const Json& id : item.at("evidenceIds"))
                LAPILLI_CHECK(std::find(known.begin(), known.end(), id) != known.end());
        }
}

LAPILLI_TEST("ST-006 いつも起こせない不安定さは、調べるのが先") {
    const Json result = plan(parse(R"({
        "objective": {"kind": "stability", "description": "CI fails intermittently."},
        "failure": {"command": "npm run test", "exitCode": 1, "stderr": "Timeout"}})"));
    LAPILLI_CHECK(result.at("fixPolicy").at("strategy") == "investigate_first");
    LAPILLI_CHECK(!of_kind(result, "flaky").empty());
}

LAPILLI_TEST("ST-008 頼み手の上限は、そのまま提案に載る") {
    const Json found = with_metric(plan(explicit_budget), "api_latency");
    LAPILLI_CHECK_EQ(found.size(), std::size_t{1});
    LAPILLI_CHECK_EQ(lapilli::json::stringify(found[0].at("budget")),
                     std::string(R"({"metric":"api_latency","threshold":20,"unit":"ms",)"
                                 R"("percentile":95})"));
    LAPILLI_CHECK(!found[0].contains("proposedBudget"));
}

LAPILLI_TEST("ST-009 目録の上限は、提案だと書いて 0.6 までにする") {
    const Json result = plan(parse(R"({
        "objective": {"kind": "performance", "description": "Search should feel instant."},
        "experienceGoals": [{"quality": "responsiveness"}]})"));
    LAPILLI_CHECK_EQ(suggestions(result).size(), std::size_t{3});
    for (const Json& item : suggestions(result)) {
        LAPILLI_CHECK(item.at("proposedBudget") == true);
        LAPILLI_CHECK(item.at("confidence") <= 0.6);
        LAPILLI_CHECK(item.at("rationale").get<std::string>().contains("proposal"));
    }
}

LAPILLI_TEST("ST-010 上限を超えていれば critical") {
    Json request = explicit_budget;
    request["runtimeSignals"] = parse(R"([{"type": "api_latency", "name": "search p95",
        "value": 42, "unit": "ms", "percentile": 95, "scope": "/search"}])");
    const Json result = plan(request);
    LAPILLI_CHECK_EQ(evidence_of(result, "budget_violation").size(), std::size_t{1});
    LAPILLI_CHECK(with_metric(result, "api_latency")[0].at("priority") == "critical");
}

LAPILLI_TEST("ST-011 免除した範囲は、ゆるめた上限とだけ比べる") {
    const Json result = plan(parse(R"json({
        "objective": {"kind": "performance", "description": "The app should feel instant."},
        "experienceGoals": [{"quality": "responsiveness",
            "targets": [{"metric": "api_latency", "threshold": 20, "unit": "ms"}],
            "exemptions": [{"scope": "auth (login, registration)", "reason": "Users wait.",
                "relaxedTarget": {"metric": "api_latency", "threshold": 3000, "unit": "ms"}}]}],
        "runtimeSignals": [
            {"type": "api_latency", "name": "search", "value": 42, "unit": "ms", "scope": "/search"},
            {"type": "api_latency", "name": "login", "value": 800, "unit": "ms", "scope": "/login"}
        ]})json"));
    const Json violations = evidence_of(result, "budget_violation");
    LAPILLI_CHECK_EQ(violations.size(), std::size_t{1});
    LAPILLI_CHECK(violations[0].at("detail").get<std::string>().contains("search"));
    const Json relaxed = matching(with_metric(result, "api_latency"), [](const Json& item) {
        return item.at("budget").at("threshold") == 3000;
    });
    LAPILLI_CHECK_EQ(relaxed.size(), std::size_t{1});
    LAPILLI_CHECK(relaxed[0].at("rationale").get<std::string>().contains("exempted"));
}

// コマンドからは渡せないので、突き合わせでは見られない
LAPILLI_TEST("ST-012 LLM の提案は、名乗らせて、優先度だけを下げる") {
    const augur::planning::Exemption unlabeled{
        .scope = "auth", .reason = "slow is fine", .relaxed_target = {}, .proposed_by = ""};
    const auto refused =
        augur::planning::create_plan(explicit_budget, {.proposed_exemptions = {unlabeled}});
    LAPILLI_CHECK_EQ(refused.error().message,
                     std::string("proposedExemptions must be labeled proposedBy: \"llm\""));

    augur::planning::Exemption labeled = unlabeled;
    labeled.proposed_by = "llm";
    const Json result = plan(explicit_budget, {.proposed_exemptions = {labeled}});
    LAPILLI_CHECK_EQ(evidence_of(result, "budget_exemption")[0].at("detail").get<std::string>(),
                     std::string("Scope \"auth\" waived (llm): slow is fine"));
    const Json kept = with_metric(result, "api_latency");
    LAPILLI_CHECK_EQ(kept.size(), std::size_t{1});
    LAPILLI_CHECK(kept[0].at("priority") == "medium");
}

LAPILLI_TEST("範囲の当たり方") {
    using augur::planning::scope_matches;
    LAPILLI_CHECK(scope_matches("auth (login, registration)", "/LOGIN"));
    LAPILLI_CHECK(scope_matches("Search", "/search/results"));
    LAPILLI_CHECK(!scope_matches("ab, cd", "x cd y")); // 2 文字の語では当てない
    LAPILLI_CHECK(!scope_matches(" ", "anything"));
}

LAPILLI_TEST("テストの無い領域に入る変更は、組になるテストを求める") {
    const Json result = plan(landing(R"([{"name": "storage", "layer": "program",
        "files": ["src/storage/writer.ts"], "membership": {"src": true, "tests": false}}])"));
    const Json found = titled(result, "storage: pair the change");
    LAPILLI_CHECK_EQ(found.size(), std::size_t{1});
    LAPILLI_CHECK(found[0].at("kind") == "unit");
    LAPILLI_CHECK(found[0].at("priority") == "high");
    LAPILLI_CHECK(found[0].at("evidenceIds")[0] ==
                  evidence_of(result, "anatomia_domain")[0].at("id"));
}

LAPILLI_TEST("同じ層の領域をまたぐ変更は、間のテストを求める") {
    const Json two = titled(plan(landing(R"([
        {"name": "storage", "layer": "program", "membership": {"src": true, "tests": true}},
        {"name": "session", "layer": "program", "membership": {"src": true, "tests": true}},
        {"name": "export", "layer": "business", "membership": {"src": true, "tests": true}}])")),
                            "Cross-domain change");
    LAPILLI_CHECK_EQ(two.size(), std::size_t{1});
    LAPILLI_CHECK(two[0].at("title") == "Cross-domain change: session / storage");
    LAPILLI_CHECK(two[0].at("priority") == "medium");
    const Json three = titled(plan(landing(R"([
        {"name": "a", "layer": "program", "membership": {"src": true, "tests": true}},
        {"name": "b", "layer": "program", "membership": {"src": true, "tests": true}},
        {"name": "c", "layer": "program", "membership": {"src": true, "tests": true}}])")),
                              "Cross-domain change");
    LAPILLI_CHECK(three[0].at("priority") == "high");
}

LAPILLI_TEST("画面の解析の結果も、同じ上限の仕組みで見る") {
    const Json result = plan(parse(R"({
        "objective": {"kind": "regression", "description": "Lighting rework."},
        "project": {"domain": "game"},
        "experienceGoals": [{"quality": "visual_fidelity"}],
        "runtimeSignals": [{"type": "media_analysis", "name": "golden_image_diff", "value": 7.5,
            "unit": "%", "scope": "chapter 3 vista"}]})"));
    // 目録の数は見込みなので、超えていても high まで
    LAPILLI_CHECK(with_metric(result, "golden_image_diff")[0].at("priority") == "high");
    LAPILLI_CHECK_EQ(evidence_of(result, "budget_violation").size(), std::size_t{1});
}
