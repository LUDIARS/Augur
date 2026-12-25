// Domain: test-lifecycle
#pragma once
// 使い捨てのリポと、小さな分析・計画。test/tests/plan/fixtures.ts と同じもの。
#include "authoring/plan.hpp"
#include "authoring/plan_store.hpp"
#include "ledger/registry.hpp"
#include "support/files.hpp"
#include "support/ids.hpp"
#include "support/js_parse.hpp"

#include "lapilli/test/check.hpp"

#include <filesystem>
#include <string>
#include <string_view>

namespace augur::authoring::fixtures {

inline const std::string plan_number = "plan_00000000000000000000000000";
inline Millis fixed_time() { return Millis(1787443200000); } // 2026-08-23T00:00:00.000Z

inline Json json(std::string_view text) { return js_parse(text).value(); }

struct Repo {
    std::string root =
        from_path(std::filesystem::temp_directory_path() / ("augur-authoring-" + run_id(now())));
    std::string path = root + "/repo";
    AugurConfig config;
    PlanStore plans{root + "/data", fixed_time, [](Millis) { return plan_number; }};

    explicit Repo(const std::string& settings = "", const TestRecords& records = {}) {
        config.data_dir = root + "/data";
        write("test/example.test.ts", "export {};\n");
        write("src/example.ts", "export function calculate(value: number) { return value + 1; }\n");
        write(
            ".augur/tests.config.json",
            R"({"version":1,"repository":"Example/Repo","runners":{"vitest":{}})" + settings + "}");
        std::string ledger;
        for (const TestRecord& record : records) ledger += lapilli::json::stringify(record) + "\n";
        write(".augur/tests.jsonl", ledger);
    }
    Repo(const Repo&) = delete;
    Repo& operator=(const Repo&) = delete;
    ~Repo() {
        std::error_code ignored;
        std::filesystem::remove_all(to_path(root), ignored);
    }

    void write(const std::string& file, const std::string& text) const {
        const std::string full = resolve_path(path, file);
        LAPILLI_CHECK(make_directories(resolve_path(full, "..")).has_value());
        LAPILLI_CHECK(write_text(full, text).has_value());
    }
    [[nodiscard]] std::string read(const std::string& file) const {
        return read_text(resolve_path(path, file)).value();
    }
    [[nodiscard]] RunStore runs() const { return RunStore::open(config).value(); }
};

// 台帳の 1 行。番号は名前から決まる
inline TestRecord record(const std::string& name, const std::string& overrides = "{}") {
    Json out = json(R"({"repository":"Example/Repo","file":"test/example.test.ts","runner":"vitest",
        "kind":"assurance","domains":{"business":["feature"],"program":["domain-logic:src"]},
        "anchors":[],"origin":{"type":"manual","ref":""},"runtime":false,"always":false,
        "status":"active","createdAt":"2026-01-01T00:00:00.000Z","passStreak":0,"runs":0})");
    const Json changes = json(overrides);
    for (const auto& [key, value] : changes.items()) out[key] = value;
    out["name"] = name;
    out["id"] = test_id("Example/Repo", out.at("file").get<std::string>(), name);
    return out;
}

// src/example.ts の calculate が変わった
inline Json analysis() {
    return json(R"({"temporary":true,
        "diff":{"available":true,"head":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
            "files":[{"path":"src/example.ts","status":"modified","added":[],"removed":[],
                "changed":[{"anchor":"anchor-a","name":"calculate","line":10,
                    "signature":"function calculate(value: number): number"}]}],
            "anchors":{"added":[],"changed":["anchor-a"],"all":["anchor-a"]}},
        "domain":{"targetDomains":[{"name":"feature","changedAnchors":["anchor-a"]}],
            "dualLayer":{"unclassifiedAnchors":[]}},
        "quality":{"changedFunctions":[{"anchor":"anchor-a","cyclomatic":1,"fanIn":0,"fanOut":0}]},
        "architecture":{"changedViolations":[]}})");
}
inline Json program() {
    return json(R"({"modules":[{"moduleId":"src","layer":"domain-logic",
        "files":["src/example.ts"]}],"totals":{"unclassifiedModules":0}})");
}

// どこにも問い合わせない
inline PlanDependencies offline() {
    PlanDependencies out;
    out.analyze = [](const std::string&, const std::optional<std::string>&,
                     const std::optional<int>&) { return Expected<Json>(analysis()); };
    out.domains = [](const std::string&) { return Expected<Json>(program()); };
    out.callers = [](const std::string&, const std::string&, int) {
        return Expected<std::vector<Json>>(std::vector<Json>{});
    };
    out.find = [](const std::string&, const std::string&) {
        return Expected<std::vector<Json>>(std::vector<Json>{});
    };
    out.where = [](const std::string&, const std::string&) {
        return Expected<Json>(Json::object());
    };
    out.latency.entrypoints = [](const std::string&) {
        return Expected<Json>(json(R"({"entries":[]})"));
    };
    out.latency.services = [](const std::string&) {
        return Expected<std::vector<CatalogService>>(std::vector<CatalogService>{});
    };
    out.latency.antipatterns = [] {
        return ElegantiaSource{"unresolved", "not queried in tests", std::nullopt, {}};
    };
    return out;
}

inline Json target(const std::string& key, const std::string& file = "test/generated.test.ts") {
    Json out = json(R"({"kind":"assurance","priority":"medium",
        "domains":{"business":["feature"],"program":["domain-logic:src"]},"anchors":["anchor-a"],
        "impacted":[],"runner":"vitest","runtime":false,
        "brief":{"title":"Assurance: calculate","purpose":"Prove calculate.",
            "subject":{"symbol":"calculate","file":"src/example.ts","line":0},"risks":["contract"],
            "exemplars":[],"mustAssert":["return value"],
            "mustNot":["network","real database","sleep"]}})");
    out["key"] = key;
    out["file"] = file;
    return out;
}
// targets だけの計画を保存する
inline void save_plan(const Repo& repo, const std::vector<Json>& targets) {
    Json plan = json(R"({"repository":"Example/Repo","headSha":"a","source":{"type":"pr","ref":"1"},
        "status":"ready","blockers":[],"dropped":[],"quota":{}})");
    plan["targets"] = targets;
    LAPILLI_CHECK(repo.plans.save(plan, repo.path).has_value());
}

inline std::vector<std::string> column(const Json& items, const char* key) {
    std::vector<std::string> out;
    for (const Json& item : items) out.push_back(item.at(key).get<std::string>());
    return out;
}

} // namespace augur::authoring::fixtures
