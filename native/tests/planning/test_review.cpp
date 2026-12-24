// Domain: test-planning-engine
// Revisor との約束 (test/cli/reviewPlan.test.ts から)。必ず行う段には何も言わない。
#include "planning/operations.hpp"
#include "support/js_parse.hpp"

#include "lapilli/test/check.hpp"

#include <string>

using augur::zod::Json;

namespace {

Json request(std::string_view kinds, bool docs_only) {
    Json out = augur::js_parse(R"({
        "version": 1, "repository": "Example/Repo", "pullRequest": {"number": 8, "title": null},
        "changeProfile": {"changedFiles": 3, "changedLines": 84, "touchesSpec": true,
            "runtimeSurfaces": []},
        "stages": [],
        "testCases": [
            {"name": "unit", "kinds": null, "runtime": false, "always": false},
            {"name": "check", "kinds": null, "runtime": false, "always": true},
            {"name": "docs-lint", "kinds": ["docs"], "runtime": false, "always": false},
            {"name": "smoke", "kinds": ["test"], "runtime": true, "always": false}],
        "stageIds": ["leakage_scan", "registered_tests", "anatomia_code_analysis",
            "anatomia_domain_review", "spec_requirements", "security_review", "reviewer_autofix"]})")
                   .value();
    out["changeProfile"]["kinds"] = augur::js_parse(kinds).value();
    out["changeProfile"]["docsOnly"] = docs_only;
    return out;
}

Json answer(const Json& request) {
    return augur::planning::review_plan(lapilli::json::stringify(request)).value();
}

} // namespace

LAPILLI_TEST("文書だけの変更は、解析と脆弱性の点検を省く") {
    const Json result = answer(request(R"(["docs"])", true));
    LAPILLI_CHECK_EQ(result.at("stages").size(), std::size_t{2});
    LAPILLI_CHECK(result.at("stages")[0].at("id") == "anatomia_code_analysis");
    LAPILLI_CHECK(result.at("stages")[1].at("id") == "security_review");
    for (const Json& stage : result.at("stages")) LAPILLI_CHECK(stage.at("run") == false);
    LAPILLI_CHECK(result.at("testCases") == Json({"check", "docs-lint"}));
}

LAPILLI_TEST("依存の更新だけの変更は、脆弱性の点検を頼む側に任せる") {
    Json asked = request(R"(["generated"])", false);
    LAPILLI_CHECK_EQ(answer(asked).at("stages").size(), std::size_t{2});
    asked["changeProfile"]["dependencyOnly"] = true;
    const Json stages = answer(asked).at("stages");
    LAPILLI_CHECK_EQ(stages.size(), std::size_t{1});
    LAPILLI_CHECK(stages[0].at("id") == "anatomia_code_analysis");
}

LAPILLI_TEST("動くものが変われば何も省かず、動かして確かめるものを足す") {
    const Json result = answer(request(R"(["code"])", false));
    LAPILLI_CHECK(result.at("stages").empty());
    LAPILLI_CHECK(result.at("testCases") == Json({"unit", "check", "smoke"}));
}

LAPILLI_TEST("聞かれていない段には答えない") {
    Json asked = request(R"(["docs"])", true);
    asked["stageIds"] = Json::array({"leakage_scan", "reviewer_autofix"});
    LAPILLI_CHECK(answer(asked).at("stages").empty());
}

LAPILLI_TEST("読めない依頼は、頼み方の誤り") {
    Json newer = request(R"(["docs"])", true);
    newer["version"] = 99;
    for (const std::string& text : {std::string("not json"), lapilli::json::stringify(newer)}) {
        const auto refused = augur::planning::review_plan(text);
        LAPILLI_CHECK(!refused);
        LAPILLI_CHECK_EQ(refused.error().exit_code, 1);
    }
}
