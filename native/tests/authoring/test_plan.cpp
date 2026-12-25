// Domain: test-lifecycle
// 計画の本体 (test/tests/plan/{plan,latency-guardrail,incident}.test.ts) と、計画の保存
#include "authoring/incident.hpp"
#include "authoring/plan.hpp"
#include "authoring/write.hpp"
#include "fixtures.hpp"

#include "lapilli/test/check.hpp"

using namespace augur;
using namespace augur::authoring;
using fixtures::analysis;
using fixtures::column;
using fixtures::json;
using fixtures::offline;
using fixtures::record;
using fixtures::Repo;
using Strings = std::vector<std::string>;

namespace {

const std::string default_key = "guardrail:latency:api_latency:p95:<=1000ms:*";

Expected<Json> try_plan(const Repo& repo, const Json& review,
                        const PlanDependencies& dependencies = offline()) {
    return create_test_plan(repo.path, Json{{"type", "pr"}, {"analysis", review}}, repo.plans,
                            repo.runs(), dependencies);
}
Json plan(const Repo& repo, const Json& review, const PlanDependencies& dependencies = offline()) {
    return try_plan(repo, review, dependencies).value();
}

// 経路が 1 つあり、Elegantia が budgets を返す
PlanDependencies web_api(const ElegantiaSource& elegantia) {
    PlanDependencies out = offline();
    out.latency.entrypoints = [](const std::string&) {
        return Expected<Json>(json(R"({"entries":[{"id":"anchor-a","classes":["http-route"],
            "symbol":{"anchor":"anchor-a","name":"calculate","path":"src/example.ts","line":1},
            "reasons":["GET /v1/calc → calculate() in src/example.ts"]}]})"));
    };
    out.latency.antipatterns = [elegantia] { return elegantia; };
    return out;
}
ElegantiaSource budgets() {
    return {"ok",
            std::nullopt,
            "http://127.0.0.1:17860",
            {json(R"({"id":"AP01","augur":{"metric":"api_latency","threshold":1000,"unit":"ms",
                "percentile":95,"scope":"*"}})"),
             json(R"({"id":"AP03","augur":null})"),
             json(R"({"id":"AP-G-1","augur":{"metric":"api_latency","threshold":300,"unit":"ms",
                "percentile":95,"scope":"/v1/calc"}})")}};
}

} // namespace

LAPILLI_TEST("分類されていない anchor があれば、対象を作らずに止まる") {
    const Repo repo;
    Json review = analysis();
    review["domain"]["dualLayer"]["unclassifiedAnchors"] = {"anchor-a"};
    const Json result = plan(repo, review);
    LAPILLI_CHECK(result.at("status") == "blocked_by_domain");
    LAPILLI_CHECK(result.at("blockers") == Json({"anchor-a"}));
    LAPILLI_CHECK(result.at("targets").empty());
    LAPILLI_CHECK(!result.contains("guardrailSources"));
}

LAPILLI_TEST("active のテストが見ている関数は covered で外す") {
    const Repo repo("", {record("covers", R"({"anchors":["anchor-a"]})")});
    const Json result = plan(repo, analysis());
    LAPILLI_CHECK(result.at("status") == "empty");
    LAPILLI_CHECK_EQ(column(result.at("dropped"), "reason"), Strings{"covered"});
}

LAPILLI_TEST("一番近い同じドメインのテストに置き、手本を付ける") {
    const Repo repo("", {record("far"), record("near", R"({"file":"src/example.test.ts"})")});
    repo.write("src/example.test.ts", "");
    const Json target = plan(repo, analysis()).at("targets").at(0);
    LAPILLI_CHECK(target.at("file") == "src/example.test.ts");
    LAPILLI_CHECK_EQ(column(target.at("brief").at("exemplars"), "name"), (Strings{"near", "far"}));
    LAPILLI_CHECK(target.at("brief").at("mustAssert").at(0) ==
                  "observable behavior for parameter value");
}

LAPILLI_TEST("体験の目標からは、計画の規則の予算ごとに番人を作る") {
    const Repo repo;
    Json review = analysis();
    review["experienceGoals"] = json(R"([{"quality":"responsiveness",
        "targets":[{"metric":"api_latency","threshold":20,"unit":"ms"}]}])");
    const Json result = plan(repo, review);
    const Json& guardrail = result.at("targets").at(1);
    LAPILLI_CHECK(guardrail.at("key") == "guardrail:anchor-a:000");
    LAPILLI_CHECK(guardrail.at("brief")
                      .at("subject")
                      .at("signature")
                      .get<std::string>()
                      .ends_with(R"(: {"metric":"api_latency","threshold":20,"unit":"ms"})"));
}

LAPILLI_TEST("呼び出し元の失敗は、計画の失敗になる") {
    const Repo repo;
    Json review = analysis();
    review["quality"]["changedFunctions"][0]["fanIn"] = 3;
    PlanDependencies dependencies = offline();
    dependencies.callers = [](const std::string&, const std::string&, int) {
        return Expected<std::vector<Json>>(Unexpected(failed("Anatomia exited 3: x")));
    };
    LAPILLI_CHECK_EQ(try_plan(repo, review, dependencies).error().message,
                     std::string("Anatomia exited 3: x"));
}

LAPILLI_TEST("呼び出し元は分析に入っているものを使い、無いときだけ聞く") {
    int asked = 0;
    std::optional<int> depth;
    const auto impacted = [&](const char* impact, const char* source) {
        const Repo repo;
        PlanDependencies dependencies = offline();
        dependencies.analyze = [&](const std::string&, const std::optional<std::string>&,
                                   const std::optional<int>& caller_depth) {
            depth = caller_depth;
            Json review = analysis();
            review["quality"]["changedFunctions"][0]["fanIn"] = 2;
            if (impact != nullptr) review["impact"] = json(impact);
            return Expected<Json>(std::move(review));
        };
        dependencies.callers = [&](const std::string&, const std::string&, int) {
            ++asked;
            return Expected<std::vector<Json>>(std::vector<Json>{json(R"({"anchor":"z"})"),
                                                                 json(R"({"anchor":"c"})"),
                                                                 json(R"({"anchor":"anchor-a"})")});
        };
        const Json made =
            create_test_plan(repo.path, json(source), repo.plans, repo.runs(), dependencies)
                .value();
        return made.at("targets")[0].at("impacted").get<Strings>();
    };
    const Strings both{"c", "z"};
    const char* pr = R"({"type":"pr","base":"main"})";
    LAPILLI_CHECK(
        impacted(R"({"callerDepth":2,"callers":{"anchor-a":["c","anchor-a","z"]}})", pr) == both);
    LAPILLI_CHECK_EQ(asked, 0);
    LAPILLI_CHECK(depth == 2);
    LAPILLI_CHECK(impacted(nullptr, pr) == both);
    LAPILLI_CHECK_EQ(asked, 1);
    LAPILLI_CHECK(impacted(R"({"callerDepth":1,"callers":{"anchor-a":[]}})", pr) == both);
    LAPILLI_CHECK_EQ(asked, 2);
    LAPILLI_CHECK(impacted(nullptr, R"({"type":"pr","base":"main","noImpact":true})").empty());
    LAPILLI_CHECK_EQ(asked, 2);
    LAPILLI_CHECK(!depth);
}

LAPILLI_TEST("Web/API には既定の番人と、Elegantia の予算ごとの番人を置く") {
    const Repo repo;
    const Json result = plan(repo, analysis(), web_api(budgets()));
    LAPILLI_CHECK_EQ(column(result.at("targets"), "key"),
                     (Strings{"assurance:anchor-a", default_key,
                              "guardrail:latency:api_latency:p95:<=300ms:/v1/calc"}));
    const Json& guardrail = result.at("targets").at(1);
    LAPILLI_CHECK(guardrail.at("brief").at("title") ==
                  "Guardrail: calculate api_latency p95 <= 1000ms");
    LAPILLI_CHECK(guardrail.at("elegantiaRefs") == Json({"AP01"}));
    LAPILLI_CHECK(result.at("guardrailSources").at("elegantia").at("refs") ==
                  Json({"AP-G-1", "AP01"}));

    // 台帳に移すと、次の計画が見分けられる印が付く
    const TestRecord saved =
        register_target(
            {repo.path, result, guardrail, "session", "2026-10-17T00:00:00.000Z", std::nullopt, {}})
            .value();
    LAPILLI_CHECK(saved.at("tags") == Json({"latency:api_latency:p95:<=1000ms:*"}));
    LAPILLI_CHECK(saved.at("status") == "candidate");
    const Json again = plan(repo, analysis(), web_api(budgets()));
    LAPILLI_CHECK(again.at("dropped").at(0).at("target").at("key") == default_key);
}

LAPILLI_TEST("Elegantia に届かなければ、既定の番人だけを置いてそう書く") {
    const Repo repo;
    const Json result = plan(
        repo, analysis(), web_api({"unreachable", "GET x failed: fetch failed", "http://x", {}}));
    LAPILLI_CHECK_EQ(column(result.at("targets"), "key"),
                     (Strings{"assurance:anchor-a", default_key}));
    LAPILLI_CHECK(result.at("guardrailSources").at("diagnostics") ==
                  Json({"Elegantia unreachable; planned with the default latency guardrail only: "
                        "GET x failed: fetch failed"}));
}

LAPILLI_TEST("Web/API でなければ Elegantia に聞かない") {
    const Repo repo;
    PlanDependencies dependencies = offline();
    dependencies.latency.antipatterns = []() -> ElegantiaSource {
        throw lapilli::test::Failure("Elegantia was queried");
    };
    const Json result = plan(repo, analysis(), dependencies);
    LAPILLI_CHECK(result.at("guardrailSources").at("elegantia").at("status") == "not_queried");
}

LAPILLI_TEST("保存した計画は同じ中身で読める。壊れた番号と、無い計画は空") {
    const Repo repo;
    const Json result = plan(repo, analysis());
    LAPILLI_CHECK(result.at("planId") == fixtures::plan_number);
    const Json stored = repo.plans.get(fixtures::plan_number).value().value();
    LAPILLI_CHECK(stored.at("plan") == result);
    LAPILLI_CHECK(stored.at("createdAt") == "2026-08-23T00:00:00.000Z");
    LAPILLI_CHECK(!repo.plans.get("plan_0000000000000000000000000Z").value());
    LAPILLI_CHECK(!repo.plans.get("../secrets").value());
}

LAPILLI_TEST("障害の記録の affected を、名前で探して anchor にする") {
    const Repo repo;
    const RunStore runs = repo.runs();
    const TestRecords registry;
    const IncidentDependencies dependencies{
        [](const std::string& name) {
            Json hit = json(R"({"signature":"calculate","filePath":"./src/example.ts",
                "startLine":10,"anchor":"anchor-a"})");
            hit["name"] = name;
            return Expected<std::vector<Json>>(std::vector<Json>{hit});
        },
        [](const std::string&) {
            return Expected<Json>(json(R"({"landings":[{"anchorId":"w"}]})"));
        },
        runs, registry};
    const auto intake = [&](const std::string& text) {
        repo.write("incident", text);
        return intake_incident(resolve_path(repo.path, "incident"), dependencies).value();
    };
    const auto problem = intake(
        "---\nsymptoms:\n  - stale\naffected:\n  - src/example.ts\n    symbol: calculate\n"
        "root_cause: cache\n---\nObserved twice.\n");
    LAPILLI_CHECK_EQ(problem.size(), std::size_t{1});
    LAPILLI_CHECK_EQ(problem[0].anchor, std::string("anchor-a"));
    LAPILLI_CHECK_EQ(problem[0].log, std::string("Observed twice."));
    LAPILLI_CHECK_EQ(problem[0].failure, std::string("stale"));
    LAPILLI_CHECK(problem[0].expected_after_fix.ends_with("after correcting: cache"));

    // ファイルが合わない候補は使わず、where で探す
    const auto elsewhere = intake("---\naffected: src/other.ts:7#calculate\n---\n");
    LAPILLI_CHECK_EQ(elsewhere[0].anchor, std::string("w"));
    LAPILLI_CHECK_EQ(elsewhere[0].subject.file, std::string("src/other.ts"));
    LAPILLI_CHECK_EQ(elsewhere[0].subject.line, 7.0);

    const auto markers = intake(
        "{\"marker\":\"calculate\",\"site\":\"src/example.ts:10\"}\n"
        "{\"marker\":\"calculate\",\"site\":\"src/example.ts:10\"}\n");
    LAPILLI_CHECK_EQ(markers.size(), std::size_t{1});
    LAPILLI_CHECK_EQ(markers[0].failure,
                     std::string("Vestigium marker calculate occurred at src/example.ts:10."));
}
