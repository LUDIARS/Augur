// Domain: test-planning-engine
// 計画から点検の要否への読み替えは、ここに置く。点検の段は Revisor の言葉で、計画の規則
// (create_plan) には持ち込まない。
#include "planning/operations.hpp"
#include "support/js_parse.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <array>

namespace augur::planning {

using lapilli::text::js_join;
using zod::Json;

namespace {

constexpr double contract_version = 1;

// 呼び出し側が必ず行う段。省く提案をしても断られる
constexpr std::array<std::string_view, 4> mandatory{"leakage_scan", "anatomia_domain_review",
                                                    "spec_requirements", "reviewer_autofix"};
constexpr std::array<std::string_view, 4> executable_kinds{"code", "infra", "config", "test"};
constexpr std::array<std::string_view, 4> runtime_surfaces{"migration", "entrypoint", "ui",
                                                           "infra"};

template <class List, class Item>
bool contains(const List& list, const Item& item) {
    return std::find(list.begin(), list.end(), item) != list.end();
}

const zod::Schema& request_schema() {
    static const zod::SchemaPtr instance = [] {
        using namespace zod;
        const auto texts = array(string());
        const auto flag = optional(boolean());
        const auto stage =
            object({{"id", string()}, {"run", boolean()}, {"reason", optional(string())}});
        const auto test_case = object({{"name", string()},
                                       {"kinds", optional(nullable(texts))},
                                       {"runtime", flag},
                                       {"always", flag}});
        const auto profile = object({{"kinds", texts},
                                     {"counts", optional(record(number(), string()))},
                                     {"changedFiles", number()},
                                     {"changedLines", number()},
                                     {"docsOnly", boolean()},
                                     {"dependencyOnly", flag},
                                     {"touchesSpec", flag},
                                     {"runtimeSurfaces", texts}});
        const auto pull_request =
            object({{"number", number()}, {"title", optional(nullable(string()))}});
        return SchemaPtr(object({{"version", number()},
                                 {"repository", string()},
                                 {"pullRequest", pull_request},
                                 {"changeProfile", profile},
                                 {"stages", array(stage)},
                                 {"testCases", array(test_case)},
                                 {"stageIds", texts}}));
    }();
    return *instance;
}

struct TestCase {
    std::string name;
    std::optional<std::vector<std::string>> kinds; // 無ければ、動くもの全部
    bool runtime = false;
    bool always = false;
};

struct ReviewRequest {
    std::string repository;
    std::string number;
    std::vector<std::string> kinds;
    std::string changed_files;
    std::string changed_lines;
    bool docs_only = false;
    bool dependency_only = false;
    std::vector<std::string> surfaces; // 動くものに関わるものだけ
    std::vector<TestCase> test_cases;
    std::vector<std::string> stage_ids;
};

std::string number_text(const Json& value) {
    return js_text(lapilli::json::js_number_value(value));
}

Expected<ReviewRequest> parse_request(std::string_view text) {
    const auto value = js_parse(text);
    if (!value) return Unexpected(usage("stdin must contain one JSON object"));
    AUGUR_TRY(const Json request, parse_with(request_schema(), *value));
    // 知らない版の依頼を推し量って答えない
    if (lapilli::json::js_number_value(request.at("version")) != contract_version)
        return Unexpected(usage("unsupported request version " +
                                number_text(request.at("version")) +
                                "; this build speaks version " + js_text(contract_version)));

    const Json& profile = request.at("changeProfile");
    ReviewRequest out;
    out.repository = request.at("repository").get<std::string>();
    out.number = number_text(request.at("pullRequest").at("number"));
    out.kinds = profile.at("kinds").get<std::vector<std::string>>();
    out.changed_files = number_text(profile.at("changedFiles"));
    out.changed_lines = number_text(profile.at("changedLines"));
    out.docs_only = profile.at("docsOnly").get<bool>();
    out.dependency_only = profile.value("dependencyOnly", false);
    for (const Json& surface : profile.at("runtimeSurfaces"))
        if (contains(runtime_surfaces, surface.get<std::string>()))
            out.surfaces.push_back(surface.get<std::string>());
    for (const Json& item : request.at("testCases")) {
        TestCase& test_case = out.test_cases.emplace_back();
        test_case.name = item.at("name").get<std::string>();
        if (const auto kinds = item.find("kinds"); kinds != item.end() && !kinds->is_null())
            test_case.kinds = kinds->get<std::vector<std::string>>();
        test_case.runtime = item.value("runtime", false);
        test_case.always = item.value("always", false);
    }
    out.stage_ids = request.at("stageIds").get<std::vector<std::string>>();
    return out;
}

// 差分もファイル名も届かないので、動いたものの種類と関わる面だけから目的を決める
Json plan_request(const ReviewRequest& request) {
    const char* kind =
        request.docs_only ? "unknown" : (request.surfaces.empty() ? "refactor" : "stability");
    const std::string subject = " in " + request.repository + "#" + request.number,
                      size = ": " + request.changed_files + " file(s), " + request.changed_lines +
                             " line(s)",
                      surfaces = request.surfaces.empty()
                                     ? ""
                                     : ", runtime surfaces: " + js_join(request.surfaces, ", ");
    return Json{
        {"objective",
         {{"kind", kind},
          {"description", request.docs_only
                              ? "Documentation-only change" + subject + size + "."
                              : "Change" + subject + " touching " + js_join(request.kinds, ", ") +
                                    size + surfaces + "."},
          {"desiredOutcome", "Decide which review checks this change needs."}}},
        {"project", {{"name", request.repository}}},
    };
}

bool security_relevant(const Json& plan) {
    const Json& suggestions = plan.at("testPlan").at("suggestions");
    return std::any_of(suggestions.begin(), suggestions.end(), [](const Json& suggestion) {
        return suggestion.at("kind") == "security" || suggestion.at("priority") == "critical";
    });
}

// 呼び出し側が選んだものは減らさない。動くものが変わったなら、動かして確かめるものを全部足す
Json select_cases(const ReviewRequest& request, bool executable) {
    std::vector<std::string> selected, added;
    for (const TestCase& test_case : request.test_cases) {
        const auto touched = [&](const auto& kind) { return contains(request.kinds, kind); };
        const bool covers =
            test_case.kinds ? std::any_of(test_case.kinds->begin(), test_case.kinds->end(), touched)
                            : executable;
        if (test_case.always || covers)
            selected.push_back(test_case.name);
        else if (executable && test_case.runtime)
            added.push_back(test_case.name);
    }
    selected.insert(selected.end(), added.begin(), added.end());
    return selected;
}

} // namespace

Expected<Json> review_plan(std::string_view text) {
    AUGUR_TRY(const ReviewRequest request, parse_request(text));
    AUGUR_TRY(const Json plan, create_plan(plan_request(request)));
    const bool executable =
        std::any_of(request.kinds.begin(), request.kinds.end(),
                    [](const std::string& kind) { return contains(executable_kinds, kind); });

    Json stages = Json::array();
    const auto propose = [&](std::string_view id, bool run, const std::string& reason) {
        if (contains(request.stage_ids, id) && !contains(mandatory, id))
            stages.push_back(Json{{"id", id}, {"run", run}, {"reason", reason}});
    };
    if (!executable) {
        const std::string kinds = js_join(request.kinds, "/");
        propose("anatomia_code_analysis", false,
                "実行コードを含まない変更 (" + (kinds.empty() ? "なし" : kinds) +
                    ") なので、コード解析が報告できる対象がありません");
        // lock ファイルは generated に分かれるが、上げれば配るコードが入れ替わる。kinds からは
        // 分からないので、脆弱性の点検を行うかは頼む側に任せる
        if (!request.dependency_only) {
            const bool relevant = security_relevant(plan);
            propose("security_review", relevant,
                    relevant
                        ? "実行コードを含まない変更ですが、計画が security 観点の確認を挙げています"
                        : "実行されるコードが動いていないため攻撃面が変化しません");
        }
    }
    return Json{{"stages", stages}, {"testCases", select_cases(request, executable)}};
}

} // namespace augur::planning
